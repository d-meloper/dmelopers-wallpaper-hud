import importlib.util
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import uuid
import xml.etree.ElementTree as ET


MODULE = Path(__file__).resolve().parents[2] / "tools/release/verify_wix_candidate.py"
SPEC = importlib.util.spec_from_file_location("verify_wix_candidate", MODULE)
VERIFY = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(VERIFY)


def pe(eager="kernel32.dll", delayed="msi.dll"):
    data = bytearray(1024)
    offset = 0x40
    optional = offset + 24
    data[0:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, offset)
    data[offset:offset + 4] = b"PE\0\0"
    struct.pack_into("<HHIIIHH", data, offset + 4, 0x8664, 1, 0, 0, 0, 240, 0)
    struct.pack_into("<H", data, optional, 0x20B)
    struct.pack_into("<Q", data, optional + 24, 0x140000000)
    struct.pack_into("<I", data, optional + 60, 512)
    struct.pack_into("<I", data, optional + 108, 16)
    struct.pack_into("<IIII", data, optional + 248, 512, 4096, 512, 512)
    struct.pack_into("<II", data, optional + 112 + 8, 4096, 40)
    struct.pack_into("<II", data, optional + 112 + 13 * 8, 4160, 64)
    struct.pack_into("<I", data, 512 + 12, 4224)
    struct.pack_into("<II", data, 576, 1, 4288)
    data[640:640 + len(eager)] = eager.encode("ascii")
    data[704:704 + len(delayed)] = delayed.encode("ascii")
    return data


class VerifyCandidateTests(unittest.TestCase):
    def test_eager_and_delay_tables(self):
        self.assertEqual(VERIFY.inspect_pe_bytes(pe()), {
            "machine": "AMD64", "imports": ["kernel32.dll"], "delayImports": ["msi.dll"],
        })

    def test_invalid_machine_and_both_kinds_of_dynamic_crt(self):
        x86 = pe()
        struct.pack_into("<H", x86, 0x44, 0x14C)
        for malformed in (x86, pe(eager="MSVCP140.dll"), pe(delayed="VCRUNTIME140_1.dll")):
            with self.subTest(malformed=malformed[512:520]):
                with self.assertRaises(VERIFY.InvalidCandidate):
                    VERIFY.inspect_pe_bytes(malformed)

    def test_bad_import_offsets_and_missing_terminator(self):
        broken = pe()
        struct.pack_into("<I", broken, 512 + 12, 0xFFFFFFFF)
        with self.assertRaisesRegex(VERIFY.InvalidCandidate, "outside backed"):
            VERIFY.inspect_pe_bytes(broken)
        unterminated = pe()
        struct.pack_into("<I", unterminated, 512 + 20 + 12, 4224)
        with self.assertRaisesRegex(VERIFY.InvalidCandidate, "Unterminated"):
            VERIFY.inspect_pe_bytes(unterminated)

    def test_extraction_executes_only_explicit_tool_and_environment(self):
        with tempfile.TemporaryDirectory(prefix="hud extraction 🫧-") as folder:
            scratch = Path(folder)
            extractor = scratch / "reviewed extractor.exe"
            extractor.write_bytes(b"synthetic executable identity")
            cabinet = scratch / "hud.cab"
            cabinet.write_bytes(b"synthetic cabinet input")
            identity = VERIFY.record(cabinet)
            environment = {"SystemRoot": "C:\\Windows", "TEMP": str(scratch)}
            parent = {"DOTNET_STARTUP_HOOKS": "invalid-parent-hook.dll", "PATH": "invalid-parent-path"}
            with patch.dict(os.environ, parent), patch.object(VERIFY.subprocess, "run") as launch:
                evidence = VERIFY.run_extraction(
                    [extractor, "x", "-tCab", cabinet], scratch, environment,
                    operation="cabinetExtract", input_path=cabinet, expected_input=identity)
            launch.assert_called_once_with(
                [str(extractor), "x", "-tCab", str(cabinet)], executable=str(extractor),
                cwd=scratch, check=True, timeout=300, env=environment, stdin=VERIFY.subprocess.DEVNULL)
            self.assertEqual(evidence, {
                "operation": "cabinetExtract", "input": "hud.cab", "before": identity, "after": identity,
            })
            with patch.object(VERIFY.subprocess, "run") as launch:
                with self.assertRaisesRegex(VERIFY.InvalidCandidate, "not in the tool command"):
                    VERIFY.run_extraction(
                        [extractor, "x", "-tCab", scratch / "other.cab"], scratch, environment,
                        operation="cabinetExtract", input_path=cabinet, expected_input=identity)
                launch.assert_not_called()

    def test_extraction_rejects_changed_bytes_before_or_after_child(self):
        with tempfile.TemporaryDirectory() as folder:
            scratch = Path(folder)
            extractor = scratch / "7z.exe"
            extractor.write_bytes(b"synthetic executable identity")
            cabinet = scratch / "hud.cab"
            cabinet.write_bytes(b"reviewed exact cabinet bytes")
            identity = VERIFY.record(cabinet)
            command = [extractor, "x", "-tCab", cabinet]

            def run():
                return VERIFY.run_extraction(command, scratch, {}, operation="cabinetExtract",
                    input_path=cabinet, expected_input=identity)

            cabinet.write_bytes(b"different bytes before execution")
            with patch.object(VERIFY.subprocess, "run") as launch:
                with self.assertRaisesRegex(VERIFY.InvalidCandidate, "Bytes differ"):
                    run()
                launch.assert_not_called()

            cabinet.write_bytes(b"reviewed exact cabinet bytes")

            def mutate(*args, **kwargs):
                cabinet.write_bytes(b"different bytes after execution")

            with patch.object(VERIFY.subprocess, "run", side_effect=mutate) as launch:
                with self.assertRaisesRegex(VERIFY.InvalidCandidate, "Bytes differ"):
                    run()
                launch.assert_called_once()

    def test_installer_receipt_must_bind_the_tool_lock_and_reviewed_roles(self):
        lock = {"sizeBytes": 123, "sha256": "0" * 64}
        reviewed = {
            name: {"name": filename, "path": f"C:/reviewed/{filename}", "sizeBytes": 10, "sha256": "1" * 64}
            for name, filename in (("wix", "wix.exe"), ("extractor", "7z.exe"), ("dotnet", "dotnet.exe"))
        }
        inspected = {"toolLock": {
            "schemaVersion": 2, "scope": "extract", **lock,
            "verifiedSections": {"extract": {"inputs": reviewed}},
        }}
        receipt = {"toolLock": lock, "tools": reviewed}
        VERIFY.verify_tool_receipt(receipt, inspected, lock)
        with self.assertRaisesRegex(VERIFY.InvalidCandidate, "different tool lock"):
            VERIFY.verify_tool_receipt({**receipt, "toolLock": {"sizeBytes": 4, "sha256": "0" * 64}}, inspected, lock)
        forged = {**reviewed, "dotnet": {**reviewed["dotnet"], "path": "C:/other/dotnet.exe"}}
        with self.assertRaisesRegex(VERIFY.InvalidCandidate, "Candidate dotnet"):
            VERIFY.verify_tool_receipt({**receipt, "tools": forged}, inspected, lock)

    @unittest.skipUnless(os.name == "nt", "Windows release tool environment")
    def test_real_child_cannot_see_parent_library_or_python_overrides(self):
        with tempfile.TemporaryDirectory(prefix="hud env 🫧-") as folder:
            scratch = Path(folder)
            cabinet = scratch / "hud.cab"
            cabinet.write_bytes(b"synthetic controlled CAB input")
            identity = VERIFY.record(cabinet)
            variables = (
                "DOTNET_STARTUP_HOOKS", "DOTNET_ADDITIONAL_DEPS", "DOTNET_ROOT",
                "COMPlus_ReadyToRun", "PYTHONPATH", "PYTHONHOME", "HUD_WIX_BRIDGE_SHIM",
            )
            sentinel = str(scratch / "unapproved")
            overrides = dict.fromkeys(variables, sentinel)
            overrides.update({"PATH": sentinel, "TEMP": sentinel, "SystemRoot": sentinel})
            child_code = (
                "import os,sys; "
                "denied=set(sys.argv[2:]); "
                "assert not denied.intersection(os.environ); "
                "assert sys.argv[1] not in os.environ['PATH'].split(os.pathsep); "
                "assert os.path.isdir(os.environ['TEMP']); "
                "assert os.path.isdir(os.environ['SystemRoot'])"
            )
            with patch.dict(os.environ, overrides):
                environment = VERIFY.load_installer_module("release_environment").windows_tool_environment(scratch)
                self.assertNotIn(sentinel, environment.values())
                actual = VERIFY.run_extraction(
                    [Path(sys.executable), "-I", "-S", "-B", "-c", child_code, sentinel,
                     *(name.upper() for name in variables), cabinet],
                    scratch, environment, operation="environmentSentinel", input_path=cabinet,
                    expected_input=identity)
            self.assertEqual(actual["after"], identity)

    def make_fixture(self, root):
        scratch = root / "inspection"
        for name in ("burn-extracted", "ba-extracted", "msi-extracted"):
            (scratch / name).mkdir(parents=True)
        identity = VERIFY.IDENTITIES["official"]
        bundle, upgrade = identity["bundle"], identity["msi"]
        setup = root / "WallpaperHUD-1.0.0-win-x64-setup.exe"
        setup.write_bytes(pe())
        ba = scratch / "ba-extracted" / VERIFY.BA_NAME
        ba.write_bytes(pe())
        msi = scratch / "burn-extracted/application.msi"
        msi.write_bytes(b"synthetic cabinet container")
        engine = scratch / "burn-engine.exe"
        engine.write_bytes(pe())
        core_path = root / "core-receipt.json"
        app = root / "WallpaperHUD.exe"
        app.write_bytes(pe())
        core_path.write_text(json.dumps({
            "schemaVersion": 1, "target": "WallpaperHUD", "configuration": "Release",
            "version": "1.0.0", "architecture": "win-x64", "channel": "official",
            "distributionBuild": True, "crt": "static", "sourceFingerprint": "1" * 64,
            "executable": {"name": app.name, "source": app.name, **VERIFY.record(app),
                           **VERIFY.inspect_pe(app)},
        }), encoding="utf-8")
        payload = []
        for name, file_id in (("WallpaperHUD.exe", "file_app"), ("WallpaperHUDUninstall.exe", "file_removal"),
                              ("ThirdParty-WiX.txt", "license_wix"), ("THIRD-PARTY-NOTICES.txt", "license_app"),
                              ("ThirdParty-Minisign.txt", "license_minisign")):
            file = scratch / "msi-extracted" / file_id
            if name == "ThirdParty-Minisign.txt":
                file.write_bytes((VERIFY.REPO / "src/content/minisign/LICENSE.minisign-verify").read_bytes())
            else:
                file.write_bytes(pe() if name.endswith(".exe") else b"Synthetic license fixture")
            payload.append({"path": name, "fileId": file_id, **VERIFY.record(file)})

        receipt = {
            "schemaVersion": 1, "channel": "official", "version": "1.0.0", "architecture": "win-x64",
            "installer": "wix-burn-msi", "protocol": 1, "bundleUpgradeCode": bundle, "msiUpgradeCode": upgrade,
            "msiProductCode": "{" + str(uuid.uuid5(uuid.UUID(identity["namespace"]), "product:1.0.0")).upper() + "}",
            "msiPackageCode": "{A1B2C3D4-A1B2-A1B2-A1B2-A1B2C3D4E5F6}",
            "artifact": {"name": setup.name, **VERIFY.record(setup)}, "installedFiles": payload,
            "artifactEvidence": {"msi": VERIFY.record(msi), "bootstrapper": VERIFY.record(ba),
                                 "burnEngine": VERIFY.record(engine)}, "coreReceipt": VERIFY.record(core_path),
        }
        ns = VERIFY.BURN_NS
        document = ET.Element(ns + "BurnManifest")
        ux = ET.SubElement(document, ns + "UX")
        ET.SubElement(ux, ns + "Payload", FilePath=VERIFY.BA_NAME, SourcePath="u1")
        for name, value in (("ApplicationProductCode", receipt["msiProductCode"]),
                            ("ApplicationPackageCode", receipt["msiPackageCode"]),
                            ("ApplicationMsiSha256", receipt["artifactEvidence"]["msi"]["sha256"]),
                            ("ApplicationInstalledBytes", str(sum(file["sizeBytes"] for file in payload))),
                            ("ApplicationExeSha256", VERIFY.record(app)["sha256"])):
            ET.SubElement(document, ns + "Variable", Id=name, Value=value, Type="string", Hidden="no", Persisted="no")
        ET.SubElement(document, ns + "Payload", Id="app_file", FilePath=msi.name, Packaging="embedded",
                      FileSize=str(msi.stat().st_size), Hash=VERIFY.record(msi, "sha512")["sha512"].upper())
        chain = ET.SubElement(document, ns + "Chain")
        package = ET.SubElement(chain, ns + "MsiPackage", Id="Application", Scope="perUser", Version="1.0.0",
                                UpgradeCode=upgrade, ProductCode=receipt["msiProductCode"],
                                CacheId=f"HUD-{receipt['msiPackageCode']}")
        for name, value in (("INSTALLFOLDER", "[InstallFolder]"), ("HUDDESKTOP", "[DesktopShortcut]"),
                            ("HUDSTARTMENU", "[StartMenuShortcut]"),
                            ("MSIFASTINSTALL", "7")):
            ET.SubElement(package, ns + "MsiProperty", Id=name, Value=value)
        ET.SubElement(package, ns + "PayloadRef", Id="app_file")
        xml = scratch / "ba-extracted/manifest.xml"
        ET.ElementTree(document).write(xml, encoding="utf-8")
        return receipt, scratch, core_path, xml

    def test_exact_pe_and_manifest_chain_and_no_execution_plan(self):
        with tempfile.TemporaryDirectory(prefix="hud 검증-🫧-") as folder:
            root = Path(folder)
            receipt, scratch, core, _ = self.make_fixture(root)
            VERIFY.validate_identity(receipt)
            verified = VERIFY.verify_extracted(root, receipt, scratch, core)
            self.assertEqual(VERIFY.prepare_acceptance(verified)["state"], "planned")
            self.assertEqual(verified["images"]["WallpaperHUD.exe"]["imports"], ["kernel32.dll"])
            self.assertEqual(len(verified["images"]), 5)

    def test_other_chain_type_or_tampered_actual_payload_is_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            receipt, scratch, core, manifest = self.make_fixture(root)
            original = manifest.read_text(encoding="utf-8")
            manifest.write_text(original.replace("perUser", "perMachine"), encoding="utf-8")
            with self.assertRaisesRegex(VERIFY.InvalidCandidate, "current-user"):
                VERIFY.verify_extracted(root, receipt, scratch, core)
            manifest.write_text(original, encoding="utf-8")
            (scratch / "msi-extracted/file_app").write_bytes(pe(eager="gdi32.dll"))
            with self.assertRaisesRegex(VERIFY.InvalidCandidate, "Bytes differ"):
                VERIFY.verify_extracted(root, receipt, scratch, core)


if __name__ == "__main__":
    unittest.main()
