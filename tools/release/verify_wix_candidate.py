"""Independently verify a Wallpaper HUD installer without running setup or the app."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import mmap
import os
from pathlib import Path, PurePosixPath
import re
import stat
import struct
import subprocess
import sys
import tempfile
import uuid
import xml.etree.ElementTree as ET


MAX_ARTIFACT = 512 * 1024 * 1024
MAX_METADATA = 2 * 1024 * 1024
MAX_FILES = 256
MAX_IMPORTS = 4096
BURN_NS = "{http://wixtoolset.org/schemas/v4/2008/Burn}"
BA_NAME = "WallpaperHUDBootstrapper.exe"
REQUIRED_FILES = {"WallpaperHUD.exe", "WallpaperHUDUninstall.exe", "ThirdParty-WiX.txt",
                  "THIRD-PARTY-NOTICES.txt", "ThirdParty-Minisign.txt"}
REPO = Path(__file__).resolve().parents[2]
IDENTITY_PATH = REPO / "installer/wix/identities.json"
IDENTITIES = json.loads(IDENTITY_PATH.read_text(encoding="utf-8"))
GUID = re.compile(r"\{[0-9A-Fa-f]{8}(?:-[0-9A-Fa-f]{4}){3}-[0-9A-Fa-f]{12}\}")
SHA256 = re.compile(r"[0-9a-f]{64}")
DLL = re.compile(r"[a-z0-9_.-]+\.dll")
CRT = re.compile(r"(?:msvcp|msvcr|vcruntime|vccorlib|concrt|vcomp|mfc|mfcm|vcamp)\d.*\.dll|ucrtbased\.dll")


class InvalidCandidate(ValueError):
    """The supplied files do not establish the installer contract."""


def require(condition, message):
    if not condition:
        raise InvalidCandidate(message)


def safe_path(path: Path) -> Path:
    absolute = path.absolute()
    require(".." not in absolute.parts, f"Path traversal: {path}")
    for parent in [*reversed(absolute.parents), absolute]:
        attributes = parent.lstat()
        require(not stat.S_ISLNK(attributes.st_mode) and
                not (getattr(attributes, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT),
                f"Reparse point in candidate path: {parent}")
    return absolute


def record(path, algorithm="sha256"):
    path = safe_path(path)
    before = path.stat()
    require(stat.S_ISREG(before.st_mode) and 0 < before.st_size <= MAX_ARTIFACT,
            f"Unexpected candidate member size/type: {path}")
    with path.open("rb") as stream:
        require(os.path.samestat(before, os.fstat(stream.fileno())), f"Member replaced while opening: {path}")
        digest = hashlib.file_digest(stream, algorithm).hexdigest()
        after = os.fstat(stream.fileno())
    require((after.st_size, after.st_mtime_ns) == (before.st_size, before.st_mtime_ns) and
            os.path.samestat(after, path.stat()), f"Member changed during hashing: {path}")
    return {"sizeBytes": after.st_size, algorithm: digest}


def read_metadata(path):
    path = safe_path(path)
    require(path.is_file() and path.stat().st_size <= MAX_METADATA, f"Bad metadata file: {path}")
    with path.open("rb") as source:
        data = source.read(MAX_METADATA + 1)
    require(len(data) <= MAX_METADATA, f"Metadata limit exceeded: {path}")
    return data


def read_json(path):
    def unique(pairs):
        result = dict(pairs)
        require(len(result) == len(pairs), f"Duplicate metadata keys: {path.name}")
        return result

    return json.loads(read_metadata(path), object_pairs_hook=unique)


def load_installer_module(name):
    require(name in ("release_environment", "wix_toolchain", "msi"), "Unexpected installer helper")
    path = safe_path(IDENTITY_PATH.parent / f"{name}.py")
    spec = importlib.util.spec_from_file_location(f"_wallpaper_hud_verify_{name}", path)
    require(spec is not None, f"Cannot load installer helper: {name}")
    module = importlib.util.module_from_spec(spec)
    # Execute the approved source path even under Python -I -S. Do not extend
    # sys.path to include the caller's working directory or load cached bytecode.
    sys.modules[spec.name] = module
    try:
        exec(compile(read_metadata(path), str(path), "exec"), module.__dict__)
    except BaseException:
        sys.modules.pop(spec.name, None)
        raise
    return module


def relative_name(value):
    require(isinstance(value, str) and 0 < len(value) <= 512 and "\\" not in value and
            ":" not in value and all(ord(character) >= 32 for character in value), "Unsafe member name")
    path = PurePosixPath(value)
    require(path.as_posix() == value and not path.is_absolute() and
            all(part not in (".", "..") and not part.endswith((".", " ")) for part in path.parts),
            f"Unsafe relative member: {value}")
    return path


def match_record(path, expected):
    require(isinstance(expected, dict) and type(expected.get("sizeBytes")) is int and
            SHA256.fullmatch(str(expected.get("sha256", ""))), f"Bad file receipt: {path}")
    actual = record(path)
    require(all(actual[key] == expected[key] for key in actual), f"Bytes differ from receipt: {path}")
    return actual


def inspect_pe_bytes(data):
    def unpack(format, offset):
        require(0 <= offset <= len(data) - struct.calcsize(format), "Truncated PE field")
        return struct.unpack_from(format, data, offset)

    require(len(data) >= 64 and data[:2] == b"MZ", "Missing DOS header")
    (pe_offset,) = unpack("<I", 0x3C)
    require(64 <= pe_offset <= len(data) - 24 and data[pe_offset:pe_offset + 4] == b"PE\0\0",
            "Missing PE signature")
    machine, count, _, _, _, optional_size, _ = unpack("<HHIIIHH", pe_offset + 4)
    optional = pe_offset + 24
    require(machine == 0x8664 and optional_size >= 112 and 0 < count <= 96 and
            unpack("<H", optional)[0] == 0x20B and optional + optional_size + 40 * count <= len(data),
            "Expected AMD64 PE32+")
    image_base = unpack("<Q", optional + 24)[0]
    headers = unpack("<I", optional + 60)[0]
    dirs = unpack("<I", optional + 108)[0]
    require(optional + optional_size + 40 * count <= headers <= len(data) and
            dirs <= (optional_size - 112) // 8, "Invalid PE header bounds")
    sections = []
    for index in range(count):
        virtual_size, rva, raw_size, raw = unpack("<IIII", optional + optional_size + 40 * index + 8)
        require(rva >= headers and rva + max(virtual_size, raw_size) <= 2**32 and (
                not raw_size or headers <= raw <= len(data) - raw_size), "Invalid PE section bounds")
        require(not any(rva < other_rva + other_size and other_rva < rva + max(virtual_size, raw_size)
                        for other_rva, other_size, _, _ in sections), "Overlapping PE section addresses")
        require(not any(raw_size and other_raw_size and raw < other_raw + other_raw_size and
                        other_raw < raw + raw_size for _, _, other_raw, other_raw_size in sections),
                "Overlapping PE section data")
        sections.append((rva, max(virtual_size, raw_size), raw, raw_size))

    def mapped(rva, length):
        for start, _, raw, size in sections:
            offset = rva - start
            if 0 <= offset <= size - length:
                return raw + offset, size - offset
        raise InvalidCandidate("Import address is outside backed PE section bytes")

    def name_at(rva):
        offset, available = mapped(rva, 1)
        end = data.find(b"\0", offset, offset + min(available, 260))
        require(end > offset, "Invalid import name")
        name = data[offset:end].decode("ascii").lower()
        require(DLL.fullmatch(name) and ".." not in name, f"Unsafe DLL import: {name}")
        return name

    def imports(index, fields, name_index):
        if dirs <= index:
            return []
        rva, amount = unpack("<II", optional + 112 + index * 8)
        if not rva and not amount:
            return []
        width = 4 * fields
        require(rva and width <= amount <= (MAX_IMPORTS + 1) * width, "Invalid import table bounds")
        start, _ = mapped(rva, amount)
        names = set()
        for offset in range(start, start + amount - width + 1, width):
            values = unpack(f"<{fields}I", offset)
            if not any(values):
                return sorted(names)
            name = values[name_index]
            if index == 13:
                require(values[0] in (0, 1), "Invalid delay-load attributes")
                if values[0] == 0:
                    require(name >= image_base, "Invalid delay-load virtual address")
                    name -= image_base
            names.add(name_at(name))
        raise InvalidCandidate("Unterminated PE import table")

    eager = imports(1, 5, 3)
    delayed = imports(13, 8, 1)
    requires_crt = [name for name in set(eager + delayed) if CRT.fullmatch(name)]
    require(not requires_crt, f"External MSVC runtime imports: {', '.join(sorted(requires_crt))}")
    return {"machine": "AMD64", "imports": eager, "delayImports": delayed}


def inspect_pe(path):
    path = safe_path(path)
    require(64 <= path.stat().st_size <= MAX_ARTIFACT, f"Invalid PE size: {path}")
    with path.open("rb") as source, mmap.mmap(source.fileno(), 0, access=mmap.ACCESS_READ) as data:
        return inspect_pe_bytes(data)


def inventory(directory):
    root = safe_path(directory)
    require(root.is_dir(), f"Extraction root missing: {root}")
    results = []
    for current, directories, names in os.walk(root, followlinks=False):
        for name in [*directories, *names]:
            safe_path(Path(current) / name)
        results.extend(Path(current) / name for name in names)
        require(len(results) <= MAX_FILES, f"Too many extraction members: {root.name}")
    return results


def named_file(files, name):
    matches = [path for path in files if path.name == name]
    require(len(matches) == 1, f"Expected exactly one {name} in fresh extraction")
    return matches[0]


def inspect_other_images(files, pe_files):
    for path in files:
        with path.open("rb") as file:
            executable = path.suffix.lower() in (".exe", ".dll", ".ocx", ".sys") or file.read(2) == b"MZ"
        require(not executable or path in pe_files, f"Unexpected executable member: {path.name}")


def manifest(path, receipt, msi_file, msi, ba, app_sha256):
    data = read_metadata(path).decode("utf-8-sig")
    require(not re.search(r"<!\s*(DOCTYPE|ENTITY)", data, flags=re.IGNORECASE), "Unexpected XML declarations")
    root = ET.fromstring(data)
    require(root.tag == BURN_NS + "BurnManifest", "Unexpected Burn manifest identity")
    variables = {item.attrib["Id"]: item.attrib for item in root.findall(BURN_NS + "Variable")}
    require(len(variables) == len(root.findall(BURN_NS + "Variable")), "Duplicate Burn variables")
    for key, value in (("ApplicationProductCode", receipt["msiProductCode"]),
                       ("ApplicationPackageCode", receipt["msiPackageCode"]),
                       ("ApplicationMsiSha256", msi["sha256"]),
                       ("ApplicationInstalledBytes", str(sum(item["sizeBytes"] for item in receipt["installedFiles"]))),
                       ("ApplicationExeSha256", app_sha256)):
        require(variables.get(key) == {"Id": key, "Value": value, "Type": "string",
                "Hidden": "no", "Persisted": "no"}, f"Incorrect MSI binding: {key}")
    chains = root.findall(BURN_NS + "Chain")
    require(len(chains) == 1 and len(chains[0]) == 1, "Expected one embedded app package in the Burn chain")
    app = chains[0][0]
    require(app.tag == BURN_NS + "MsiPackage" and
            all(app.get(attribute) == expected for attribute, expected in (
                ("Id", "Application"), ("ProductCode", receipt["msiProductCode"]),
                ("Version", receipt["version"]), ("UpgradeCode", receipt["msiUpgradeCode"]),
                ("CacheId", f"HUD-{receipt['msiPackageCode']}"),
                ("Scope", "perUser"))), "Burn package does not match the current-user product")
    properties = app.findall(BURN_NS + "MsiProperty")
    require(len(properties) == 4 and {item.get("Id"): item.get("Value") for item in properties}
            == {"INSTALLFOLDER": "[InstallFolder]", "HUDDESKTOP": "[DesktopShortcut]", "HUDSTARTMENU": "[StartMenuShortcut]",
                "MSIFASTINSTALL": "7"},
            "Burn MSI does not receive the exact installation options")
    refs = app.findall(BURN_NS + "PayloadRef")
    require(len(refs) == 1, "Unexpected MSI payload count")
    payloads = [p for p in root.findall(BURN_NS + "Payload") if p.get("Id") == refs[0].get("Id")]
    require(len(payloads) == 1 and payloads[0].get("FilePath") == "application.msi" and
            payloads[0].get("Packaging") == "embedded" and
            str(msi["sizeBytes"]) == payloads[0].get("FileSize"), "MSI is not the authored embedded payload")
    require(payloads[0].get("Hash", "").lower() == record(msi_file, "sha512")["sha512"],
            "Burn embedded MSI hash differs")
    application_data = root.findall(BURN_NS + "UX")
    require(len(application_data) == 1, "Missing Burn UX payloads")
    ba_entries = [entry for entry in application_data[0].findall(BURN_NS + "Payload")
                  if entry.get("FilePath") == BA_NAME]
    require(len(ba_entries) == 1 and ba_entries[0].get("SourcePath"), "Native BA is not a Burn UX payload")
    require(ba["sizeBytes"] > 0, "Missing extracted native BA")


def validate_identity(receipt):
    require(receipt.get("schemaVersion") == 1 and receipt.get("protocol") == 1 and
            receipt.get("architecture") == "win-x64" and receipt.get("installer") == "wix-burn-msi" and
            receipt.get("channel") in IDENTITIES, "Unexpected installer receipt")
    identity = IDENTITIES[receipt["channel"]]
    require(receipt.get("bundleUpgradeCode") == identity["bundle"] and receipt.get("msiUpgradeCode") == identity["msi"] and
            all(GUID.fullmatch(str(receipt.get(key, ""))) for key in ("msiProductCode", "msiPackageCode")),
            "Installer family or package identity differs")
    version = receipt.get("version", "")
    require(isinstance(version, str) and re.fullmatch(r"(?:[1-9][0-9]{0,4})(?:\.(?:0|[1-9][0-9]{0,4})){2}", version)
            and all(int(part) <= maximum for part, maximum in zip(version.split("."), (255, 255, 65535))),
            "Invalid MSI product version")
    product = "{" + str(uuid.uuid5(uuid.UUID(identity["namespace"]), f"product:{version}")).upper() + "}"
    require(receipt["msiProductCode"] == product and receipt["msiPackageCode"] != product,
            "Unexpected product or package GUID")
    basename = "WallpaperHUD" if receipt["channel"] == "official" else "WallpaperHUD-Test"
    require(receipt["artifact"]["name"] == f"{basename}-{version}-win-x64-setup.exe", "Unexpected setup name")


def inspect_msi_tables(msi, root, receipt):
    reader = load_installer_module("msi")
    identity = IDENTITIES[receipt["channel"]]
    namespace = uuid.UUID(identity["namespace"])
    components = {row["path"]: "{" + str(uuid.uuid5(namespace, f"file:{row['path']}")).upper() + "}"
                  for row in receipt["installedFiles"]}
    package_code, tables = reader.inspect_msi(msi, receipt["version"], identity, receipt["installedFiles"],
                                              receipt["msiProductCode"], components)
    evidence = receipt["artifactEvidence"]["msiTables"]
    evidence_path = root / relative_name(evidence["name"])
    require(package_code == receipt["msiPackageCode"] and tables == read_json(evidence_path),
            "Actual Windows Installer tables or package code differ")
    return match_record(evidence_path, evidence)


def verify_extracted(root, receipt, scratch, core_receipt):
    artifact = root / receipt["artifact"]["name"]
    evidence = receipt["artifactEvidence"]
    extracted_burn = inventory(scratch / "burn-extracted")
    extracted_ba = inventory(scratch / "ba-extracted")
    extracted_msi = inventory(scratch / "msi-extracted")
    msi_file = named_file(extracted_burn, "application.msi")
    ba_file = named_file(extracted_ba, BA_NAME)
    msi = match_record(msi_file, evidence["msi"])
    ba = match_record(ba_file, evidence["bootstrapper"])
    manifest_path = named_file(extracted_ba, "manifest.xml")
    engine_file = scratch / "burn-engine.exe"
    pe_files = [(artifact, "setup"), (engine_file, "Burn engine"), (ba_file, BA_NAME)]
    match_record(engine_file, evidence["burnEngine"])
    payload = receipt["installedFiles"]
    require(isinstance(payload, list) and 0 < len(payload) <= MAX_FILES, "Invalid cabinet inventory")
    relative_paths = [relative_name(item["path"]).as_posix() for item in payload]
    require(len(relative_paths) == len(REQUIRED_FILES) and set(relative_paths) == REQUIRED_FILES,
            "Cabinet is not the complete app-only payload")
    ids = [item.get("fileId") for item in payload]
    require(all(isinstance(value, str) and re.fullmatch(r"[A-Za-z_][A-Za-z0-9_.]{0,71}", value) for value in ids)
            and len(set(ids)) == len(payload), "Invalid or duplicate MSI File IDs")
    require({file.relative_to(scratch / "msi-extracted").as_posix() for file in extracted_msi} == set(ids),
            "Actual cabinet members differ from the installer receipt")
    core = read_json(core_receipt)
    match_record(core_receipt, receipt["coreReceipt"])
    require(core.get("schemaVersion") == 1 and core.get("version") == receipt["version"] and
            core.get("target") == "WallpaperHUD" and core.get("configuration") == "Release" and
            core.get("architecture") == "win-x64" and core.get("channel") == receipt["channel"] and
            core.get("distributionBuild") is True and core.get("crt") == "static" and
            SHA256.fullmatch(str(core.get("sourceFingerprint", ""))),
            "Expected distribution USER core receipt")
    require(all(core.get(key) == receipt.get(key) for key in ("appUpdateTrust", "releaseTrust", "appPolicySha256")),
            "Setup receipt app update trust differs from its exact USER core")
    policy_sha = core.get("appPolicySha256")
    if policy_sha is not None:
        require(record(core_receipt.parent / "generated/hud_app_update_policy.hpp")["sha256"] == policy_sha,
                "Generated USER app policy does not match the setup receipt")
    core_app = core["executable"]
    core_source = relative_name(core_app["source"])
    require(core_app["name"] == core_source.name == "WallpaperHUD.exe", "Core receipt has no unique USER executable")
    match_record(core_receipt.parent / core_source, core_app)
    manifest(manifest_path, receipt, msi_file, msi, ba, core_app["sha256"])
    core_image = None
    for item in payload:
        file = scratch / "msi-extracted" / item["fileId"]
        match_record(file, item)
        if item["path"] == "ThirdParty-Minisign.txt":
            match_record(file, record(REPO / "src/content/minisign/LICENSE.minisign-verify"))
        if PurePosixPath(item["path"]).suffix.lower() in (".exe", ".dll", ".ocx", ".sys"):
            pe_files.append((file, item["path"]))
        if item["path"] == "WallpaperHUD.exe":
            match_record(file, core_app)
            core_image = file
    inspected = {file: (role, inspect_pe(file)) for file, role in pe_files}
    for extracted in (extracted_burn, extracted_ba, extracted_msi):
        inspect_other_images(extracted, inspected)
    require(core_image in inspected and all(
            {name.lower() for name in core_app[key]} == set(inspected[core_image][1][key])
            for key in ("imports", "delayImports")), "Independent core imports differ from A's receipt")
    return {
        "schemaVersion": 1,
        "version": receipt["version"],
        "channel": receipt["channel"],
        "installer": {"name": artifact.name, **match_record(artifact, receipt["artifact"])},
        "embeddedMsi": {"name": msi_file.name, **msi},
        "nativeBa": {"name": ba_file.name, **ba},
        "burnManifest": record(manifest_path),
        "coreSourceFingerprint": core["sourceFingerprint"],
        "coreReceipt": receipt["coreReceipt"],
        "appUpdateTrust": core.get("appUpdateTrust"),
        "releaseTrust": core.get("releaseTrust"),
        "appPolicySha256": policy_sha,
        "images": {role: {**record(file), **report} for file, (role, report) in inspected.items()},
    }


def prepare_acceptance(verified):
    return {
        "schemaVersion": 1,
        "state": "planned",
        "candidate": verified["installer"],
        "installedExecutable": verified["images"]["WallpaperHUD.exe"],
        "version": verified["version"],
        "channel": verified["channel"],
        "environment": {
            "interactiveStandardUser": True,
            "windows": ["Windows 10 22H2 x64 (19045)", "Windows 11 x64"],
            "profileAndInstallPath": "actual Hangul and non-BMP emoji",
            "fixturesOnly": True,
            "snapshots": ["app-free", "public-r1-with-saved-fixture", "missing-or-old-webview2"],
        },
        "scenarios": [
            {"id": "clean", "check": "One current-user Burn entry; installed EXE matches exact candidate; starts with an empty scene."},
            {"id": "wizard", "check": "Korean and English wizard flow, Unicode folder entry and browse, disk-space label, optional Desktop and Start menu shortcuts, cancel, progress, finish launch and quiet defaults."},
            {"id": "repair-replace-relocate", "check": "Repair exact same package in place. Verify changed same-version package and explicit folder move prepare the new MSI first, preserve profiles and Startup state, retire the old registration and recover after a failed staged installation."},
            {"id": "upgrade", "check": "After durable native save and orderly exit, registered new version relaunches; scene, options, gallery and content pins persist."},
            {"id": "maintenance-gate", "check": "During Apply and removal, normal USER startup for the same channel cannot access the profile; after Apply, setup releases the gate and verified USER relaunches."},
            {"id": "default-remove-reinstall", "check": "Windows Settings, Control Panel and owned shortcut reach the same Burn entry; profile remains and reinstall reloads saved fixture."},
            {"id": "explicit-purge", "check": "Interactive opt-in purges only the verified profile of this channel after removal; reinstall starts empty."},
            {"id": "separation", "check": "Another user, Studio, dev/test profiles, external assets and edited/unowned links are preserved."},
            {"id": "failure", "check": "Exercise active app, canceled/failed save, lock, conflicting ownership, denied path, reparse, cancel and MSI rollback/reboot outcomes; preserve data on failed removal."},
            {"id": "prerequisites", "check": "Verify no external MSVC imports; actual missing/old Evergreen preserves native HUD and shows settings guidance; removing HUD retains shared runtimes."},
        ],
        "evidence": ["candidate and installed EXE hashes", "current SID and ARP/MSI identities", "profile inventory and sentinels",
                     "native save/exit completion", "uninstall/reinstall and startup results", "runtime state and installer logs"],
    }


def run_extraction(command, scratch, environment, *, operation, input_path, expected_input):
    executable = Path(command[0])
    require(executable.is_absolute(), "Extraction requires an absolute executable path")
    executable = safe_path(executable)
    arguments = [str(argument) for argument in command[1:]]
    require(input_path.is_absolute() and str(input_path) in arguments,
            "The verified extraction input is not in the tool command")
    before = match_record(input_path, expected_input)
    try:
        subprocess.run([str(executable), *arguments],
                       executable=str(executable), cwd=scratch, check=True, timeout=300,
                       env=environment, stdin=subprocess.DEVNULL)
    finally:
        after = match_record(input_path, before)
    return {"operation": operation, "input": input_path.name, "before": before, "after": after}


def verify_tool_receipt(receipt, inspected, lock_record):
    require(receipt.get("toolLock") == lock_record, "Installer receipt was made with a different tool lock")
    proof = inspected["toolLock"]
    require(proof.get("scope") == "extract" and all(proof[key] == lock_record[key] for key in lock_record),
            "Toolchain inspection used a different extraction lock")
    recorded = receipt["tools"]
    require(isinstance(recorded, dict) and {"wix", "extractor"} <= set(recorded),
            "Installer receipt is missing its extraction tools")
    reviewed = proof["verifiedSections"]["extract"]["inputs"]
    for name in sorted(reviewed.keys() & recorded.keys()):
        approved, candidate = reviewed[name], recorded[name]
        require(isinstance(candidate, dict) and all(candidate.get(key) == approved[key]
                for key in ("name", "sizeBytes", "sha256")) and
                ("path" not in candidate or candidate["path"] == approved["path"]),
                f"Candidate {name} receipt differs from the verified tool")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--receipt", type=Path, required=True)
    parser.add_argument("--core-receipt", type=Path, required=True)
    parser.add_argument("--wix", type=Path, required=True)
    parser.add_argument("--extractor", type=Path, required=True)
    parser.add_argument("--tool-lock", type=Path, required=True)
    parser.add_argument("--scratch-base", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--plan-acceptance", action="store_true")
    try:
        tools_module = load_installer_module("wix_toolchain")
        tools_module.add_runtime_arguments(parser, for_build=False)
        args = parser.parse_args(argv)
        receipt_path = safe_path(args.receipt)
        receipt_record = record(receipt_path)
        receipt = read_json(receipt_path)
        match_record(receipt_path, receipt_record)
        validate_identity(receipt)
        root = receipt_path.parent
        setup = root / receipt["artifact"]["name"]
        match_record(setup, receipt["artifact"])
        core_receipt = safe_path(args.core_receipt)
        wix, extractor = safe_path(args.wix), safe_path(args.extractor)
        toolchain = tools_module.Toolchain.from_args(args, {"wix": wix, "extractor": extractor}, scope="extract")
        lock_path = safe_path(args.tool_lock)
        lock_record = record(lock_path)
        tools_before = toolchain.validate(lock_path)
        match_record(lock_path, lock_record)
        verify_tool_receipt(receipt, tools_before, lock_record)
        environment = load_installer_module("release_environment")
        scratch_base = safe_path(args.scratch_base)
        report = safe_path(args.report.parent) / args.report.name
        require(not report.exists(), "Report path already exists")
        with tempfile.TemporaryDirectory(prefix="hud-wix-inspection-", dir=scratch_base) as location:
            scratch = safe_path(Path(location))
            require(scratch.parent == scratch_base, "Unexpected extraction workspace")
            tool_temp = scratch / "tool-temp"
            tool_temp.mkdir()
            child_environment = environment.windows_tool_environment(tool_temp)
            managed_environment = environment.dotnet_tool_environment(tool_temp)
            (scratch / "extract-intermediate").mkdir()
            stages = [run_extraction(
                toolchain.wix_command("burn", "extract", "-acceptEula", "wix7", setup, "-o",
                                      scratch / "burn-extracted", "-outba", scratch / "ba-extracted",
                                      "-intermediatefolder", "extract-intermediate"),
                scratch, managed_environment, operation="burnExtract", input_path=setup,
                expected_input=receipt["artifact"])]
            exact_msi = named_file(inventory(scratch / "burn-extracted"), "application.msi")
            stages.append(run_extraction(
                toolchain.extractor_command("x", "-tCompound", "-y", "-omsi-container", exact_msi, "hud.cab"),
                scratch, child_environment, operation="msiCabinetExtract", input_path=exact_msi,
                expected_input=receipt["artifactEvidence"]["msi"]))
            cabinet = named_file(inventory(scratch / "msi-container"), "hud.cab")
            stages.append(run_extraction(
                toolchain.extractor_command("x", "-tCab", "-y", "-omsi-extracted", cabinet),
                scratch, child_environment, operation="cabinetExtract", input_path=cabinet,
                expected_input=record(cabinet)))
            (scratch / "engine-intermediate").mkdir()
            stages.append(run_extraction(
                toolchain.wix_command("burn", "detach", "-acceptEula", "wix7", setup, "-engine",
                                      "burn-engine.exe", "-intermediatefolder", "engine-intermediate"),
                scratch, managed_environment, operation="burnDetach", input_path=setup,
                expected_input=receipt["artifact"]))
            verified = verify_extracted(root, receipt, scratch, core_receipt)
            verified["msiTables"] = inspect_msi_tables(exact_msi, root, receipt)
            verified["installerReceipt"] = match_record(receipt_path, receipt_record)
            tools_after = toolchain.validate(lock_path)
            require(tools_before == tools_after, "Verified toolchain changed during extraction")
            verified["extractionEvidence"] = {
                "toolLock": match_record(lock_path, lock_record),
                "tools": tools_after,
                "operations": stages,
            }
        if args.plan_acceptance:
            verified["acceptance"] = prepare_acceptance(verified)
        with report.open("x", encoding="utf-8") as destination:
            json.dump(verified, destination, ensure_ascii=False, indent=2)
            destination.write("\n")
        return 0
    except (ValueError, TypeError, KeyError, AttributeError, OSError, ET.ParseError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Installer verification failed: {error}\n")


if __name__ == "__main__":
    raise SystemExit(main())
