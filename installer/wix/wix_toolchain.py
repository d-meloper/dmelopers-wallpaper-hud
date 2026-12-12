"""Bind the installed WiX build/extraction tools and their Windows load inputs."""

from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
import stat
import struct
import sys


WIX_VERSION = "7.0.0"
LOCK_SCHEMA = 2
MAX_METADATA = 1024 * 1024
MAX_TREE_FILES = 25000
VERSION = re.compile(r"(?:0|[1-9]\d{0,4})(?:\.(?:0|[1-9]\d{0,4})){2}", re.ASCII)
ZERO_OR_VERSION = re.compile(r"(?:0|[1-9]\d{0,4})(?:\.(?:0|[1-9]\d{0,4})){3}", re.ASCII)
SHA256 = re.compile(r"[0-9a-f]{64}")

EXTRACT_ROLES = frozenset({"wix", "extractor", "wixNative", "wixNativeAssembly", "python", "dotnet"})
BUILD_ROLES = frozenset({"cl", "link", "rc", "baLib", "dutilLib", "wixLicense", "wixOsmf", "hudNotices", "makecab", "csc",
                         "dotnetReference", "wixtoolset.bootstrapperapplicationapi", "wixtoolset.dutil"})
COMMON_TREES = frozenset({"wixDistribution", "sevenZip", "dotnetRoot", "dotnetHostFxr", "dotnetWixRuntime",
                          "pythonRoot", "pythonStdlib", "pythonDlls"})
BUILD_TREES = frozenset({"roslyn", "dotnetCompilerRuntime", "dotnetReferencePack", "msvcTools", "msvcIncludes", "msvcLibraries",
                         "sdkNativeTools", "sdkIncludesShared", "sdkIncludesUm", "sdkIncludesUcrt", "sdkIncludesWinrt", "sdkLibrariesUm", "sdkLibrariesUcrt",
                         "wixBaNative", "wixDutilNative"})


class InvalidToolchain(ValueError):
    """The approved tool lock does not describe the selected installation."""


def require(condition, message):
    if not condition:
        raise InvalidToolchain(message)


def path_stat(path):
    info = path.lstat()
    require(not stat.S_ISLNK(info.st_mode) and not (getattr(info, "st_file_attributes", 0) & 0x400),
            f"Tool paths must not use links or reparse points: {path}")
    return info


def canonical(path, *, directory=False):
    absolute = Path(path).absolute()
    require(".." not in absolute.parts, f"Tool path contains traversal: {path}")
    for parent in reversed(absolute.parents):
        require(stat.S_ISDIR(path_stat(parent).st_mode), f"Tool path ancestor is not a directory: {parent}")
    info = path_stat(absolute)
    require(stat.S_ISDIR(info.st_mode) if directory else stat.S_ISREG(info.st_mode), f"Unexpected tool path type: {absolute}")
    resolved = absolute.resolve(strict=True)
    require(absolute == resolved, f"Tool paths must use their canonical filesystem names: {absolute}")
    return resolved


def file_record(path, *, check_parents=True):
    if check_parents:
        path = canonical(path)
    before = path_stat(path)
    require(stat.S_ISREG(before.st_mode), f"Unexpected non-file tool input: {path}")
    with path.open("rb") as stream:
        require(os.path.samestat(before, os.fstat(stream.fileno())), f"Tool input was replaced while opening: {path}")
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
        after = os.fstat(stream.fileno())
    require((before.st_size, before.st_mtime_ns) == (after.st_size, after.st_mtime_ns)
            and os.path.samestat(after, path_stat(path)), f"Tool input changed during hashing: {path}")
    return {"sizeBytes": after.st_size, "sha256": digest}


def read_json(path):
    path = canonical(path)
    with path.open("rb") as stream:
        data = stream.read(MAX_METADATA + 1)
    require(0 < len(data) <= MAX_METADATA, f"Invalid tool metadata length: {path.name}")

    def unique(rows):
        result = dict(rows)
        require(len(rows) == len(result), f"Duplicate tool metadata key: {path.name}")
        return result

    contents = json.loads(data, object_pairs_hook=unique)
    require(isinstance(contents, dict), f"Expected a tool metadata object: {path.name}")
    return contents


def version_number(value, field, pattern=VERSION):
    require(isinstance(value, str) and pattern.fullmatch(value), f"{field} must be an explicit numeric Windows installation version")
    return tuple(map(int, value.split(".")))


def tree_record(root, *, mode="all"):
    root = canonical(root, directory=True)
    records = []
    directories = []

    def walk(directory):
        for path in sorted(directory.iterdir(), key=lambda item: item.name.casefold()):
            relative = path.relative_to(root)
            if mode == "pythonStdlib" and relative.parts[0].casefold() == "site-packages":
                # The selected Python always runs in -I -S -B mode.
                continue
            if mode == "filesOnly" and path.is_dir():
                continue
            info = path_stat(path)
            if stat.S_ISDIR(info.st_mode):
                directories.append(relative.as_posix())
                walk(path)
            else:
                records.append((relative.as_posix(), file_record(path, check_parents=False)))
            require(len(records) + len(directories) <= MAX_TREE_FILES, f"Tool input tree exceeds inventory limit: {root}")

    walk(root)
    require(bool(records), f"Tool input tree has no files: {root}")
    entries = [name.casefold() for name, _ in records] + [name.casefold() for name in directories]
    require(len(entries) == len(set(entries)), f"Ambiguous case-folded tool input names: {root}")
    serialized = json.dumps({"files": sorted(records), "directories": sorted(directories)}, ensure_ascii=True,
                            separators=(",", ":"), sort_keys=True).encode("ascii")
    return {"root": str(root), "fileCount": len(records), "sizeBytes": sum(row["sizeBytes"] for _, row in records),
            "sha256": hashlib.sha256(serialized).hexdigest()}


def assert_amd64(path):
    with path.open("rb") as stream:
        dos = stream.read(64)
        require(len(dos) == 64 and dos[:2] == b"MZ", f"Expected an AMD64 Windows tool: {path.name}")
        stream.seek(struct.unpack_from("<I", dos, 60)[0])
        require(stream.read(6) == b"PE\0\0\x64\x86", f"Expected an AMD64 Windows tool: {path.name}")


def framework_contract(config, version):
    optional_config = config.with_name(config.name.removesuffix(".json") + ".dev.json")
    require(not os.path.lexists(optional_config), f"Development runtime probing is outside the installer toolchain: {optional_config.name}")
    requested = read_json(config).get("runtimeOptions")
    require(isinstance(requested, dict) and set(requested).issubset({"tfm", "framework", "rollForward", "configProperties", "applyPatches"}),
            f"Unexpected application runtime settings: {config.name}")
    framework = requested.get("framework")
    require(isinstance(framework, dict) and set(framework) == {"name", "version"} and framework["name"] == "Microsoft.NETCore.App",
            f"Expected one Microsoft.NETCore.App runtime: {config.name}")
    minimum = version_number(framework["version"], "Framework configuration version")
    selected = version_number(version, "Selected framework version")
    require(selected[:2] == minimum[:2] and selected >= minimum,
            f"Select an explicitly installed runtime from the application's framework line: {config.name}")


def assert_python_paths(python_dir):
    standard_zip = python_dir / f"python{sys.version_info.major}{sys.version_info.minor}.zip"
    if os.path.lexists(standard_zip):
        canonical(standard_zip)
    expected = [standard_zip, python_dir / "DLLs", python_dir / "Lib", python_dir]
    found = list(map(Path, sys.path))
    require(found[:len(expected)] == expected, "Python has unexpected standard-library search paths")
    here = canonical(Path(__file__).parent, directory=True)
    approved_tail = {here, canonical(here.parents[1] / "tools/release", directory=True)}
    tail = found[len(expected):]
    require(len(tail) == len(set(tail)) and all(path.is_absolute() and canonical(path, directory=True) in approved_tail for path in tail),
            "Python has unexpected additional module search paths")


def add_runtime_arguments(parser, *, for_build):
    parser.add_argument("--dotnet", required=True, type=Path)
    parser.add_argument("--dotnet-runtime-version", required=True)
    if for_build:
        parser.add_argument("--dotnet-sdk-version", required=True)
        parser.add_argument("--dotnet-sdk-runtime-version", required=True)
        parser.add_argument("--dotnet-reference-version", required=True)


class Toolchain:
    """Use one full approved snapshot for production and its public extraction subset."""

    def __init__(self, scope, roles, settings, trees):
        self.scope = scope
        self.roles = roles
        self.settings = settings
        self.trees = trees

    @classmethod
    def from_args(cls, args, tool_paths, *, scope):
        require(scope in {"build", "extract"} and os.name == "nt", "WiX toolchain requires an explicit Windows scope")
        require(sys.flags.isolated and sys.flags.no_site and sys.flags.dont_write_bytecode,
                "Run the installed Python with -I -S -B for deterministic WiX inputs")
        raw = {name: Path(path) for name, path in tool_paths.items()}
        require(set(raw) <= EXTRACT_ROLES | (BUILD_ROLES if scope == "build" else set()), "Unknown WiX tool roles")
        wix = canonical(args.wix)
        extractor = canonical(args.extractor)
        dotnet = canonical(args.dotnet)
        python = canonical(sys.executable)
        require((wix.name.casefold(), extractor.name.casefold(), dotnet.name.casefold(), python.name.casefold()) ==
                ("wix.exe", "7z.exe", "dotnet.exe", "python.exe"), "Expected the installed WiX, 7-Zip, .NET and Python executable names")
        for executable in (wix, extractor, dotnet, python):
            assert_amd64(executable)
        wix_dir, dotnet_dir, python_dir = wix.parent, dotnet.parent, python.parent
        require(python_dir == canonical(sys.base_prefix, directory=True) and python_dir == canonical(sys.prefix, directory=True),
                "The installer runner requires installed Python and its standard library")
        assert_python_paths(python_dir)
        require(not os.path.lexists(dotnet_dir / "store"), "Unexpected shared .NET store next to the selected host")
        version_number(args.dotnet_runtime_version, "WiX runtime version")
        fxr = canonical(dotnet_dir / "host/fxr", directory=True)
        installed_fxr = [entry.name for entry in fxr.iterdir() if stat.S_ISDIR(path_stat(entry).st_mode)]
        require(bool(installed_fxr), "No canonical hostfxr installed for the selected .NET executable")
        selected_fxr = max(installed_fxr, key=lambda value: version_number(value, "hostfxr version"))
        runtime = dotnet_dir / "shared/Microsoft.NETCore.App" / args.dotnet_runtime_version
        roles = {"wix": wix, "extractor": extractor, "dotnet": dotnet, "python": python,
                 "wixNative": wix_dir / "runtimes/win-x64/native/wixnative.exe",
                 "wixNativeAssembly": wix_dir / "WixToolset.Core.Native.dll"}
        extract_settings = {"dotnetRuntimeVersion": args.dotnet_runtime_version, "hostfxrVersion": selected_fxr,
                            "pythonVersion": ".".join(map(str, sys.version_info[:3]))}
        extract_trees = {
            "wixDistribution": (wix_dir, "all"), "sevenZip": (extractor.parent, "all"),
            "dotnetRoot": (dotnet_dir, "filesOnly"), "dotnetHostFxr": (fxr, "all"),
            "dotnetWixRuntime": (runtime, "all"), "pythonRoot": (python_dir, "filesOnly"),
            "pythonStdlib": (python_dir / "Lib", "pythonStdlib"), "pythonDlls": (python_dir / "DLLs", "all")}
        for path in (wix_dir / "wix.dll", wix_dir / "wix.deps.json", wix_dir / "x64/burn.exe", wix_dir / "cubes/darice.cub",
                     extractor.parent / "7z.dll", runtime / "Microsoft.NETCore.App.deps.json", runtime / "hostpolicy.dll",
                     python_dir / f"python{sys.version_info.major}{sys.version_info.minor}.dll"):
            canonical(path)
        require(not os.path.lexists(wix_dir / "wixnative.exe"), "Unexpected local WiX Native executable shadows the pinned native runtime")
        for directory in (python_dir, python_dir.parent):
            require(not os.path.lexists(directory / "pyvenv.cfg") and not any(
                name.name.casefold().endswith("._pth") for name in directory.iterdir()), "A Python path override is installed")
        framework_contract(wix_dir / "wix.runtimeconfig.json", args.dotnet_runtime_version)
        for target in (fxr / selected_fxr / "hostfxr.dll", runtime / "coreclr.dll", runtime / "hostpolicy.dll",
                       roles["wixNative"], extractor.parent / "7z.dll"):
            assert_amd64(canonical(target))

        settings = {"extract": extract_settings}
        trees = {"extract": extract_trees}
        if scope == "build":
            require(BUILD_ROLES - {"csc", "dotnetReference"} <= set(raw), "Incomplete native compiler and WiX SDK input set")
            version_number(args.windows_sdk_version, "Windows SDK version", ZERO_OR_VERSION)
            version_number(args.dotnet_sdk_version, "C# SDK version")
            version_number(args.dotnet_sdk_runtime_version, "C# runtime version")
            version_number(args.dotnet_reference_version, ".NET reference version")
            require(args.dotnet_reference_version.startswith("8.0."), "The WiX adapter requires an explicit net8.0 reference pack")
            msvc = canonical(args.msvc, directory=True)
            windows_sdk = canonical(args.windows_sdk, directory=True)
            wix_sdk = canonical(args.wix_sdk, directory=True)
            kit = args.windows_sdk_version
            roslyn = dotnet_dir / "sdk" / args.dotnet_sdk_version / "Roslyn/bincore"
            compiler_runtime = dotnet_dir / "shared/Microsoft.NETCore.App" / args.dotnet_sdk_runtime_version
            reference = dotnet_dir / "packs/Microsoft.NETCore.App.Ref" / args.dotnet_reference_version / "ref/net8.0"
            framework_contract(roslyn / "csc.runtimeconfig.json", args.dotnet_sdk_runtime_version)
            for path in (roslyn / "csc.deps.json", compiler_runtime / "Microsoft.NETCore.App.deps.json"):
                canonical(path)
            for target in (compiler_runtime / "coreclr.dll", compiler_runtime / "hostpolicy.dll", raw["cl"], raw["link"], raw["rc"], raw["makecab"]):
                assert_amd64(canonical(target))
            expected = {"cl": msvc / "bin/Hostx64/x64/cl.exe", "link": msvc / "bin/Hostx64/x64/link.exe",
                        "rc": windows_sdk / "bin" / kit / "x64/rc.exe", "csc": roslyn / "csc.dll",
                        "dotnetReference": reference / "System.Runtime.dll",
                        "baLib": wix_sdk / "wixtoolset.bootstrapperapplicationapi/build/native/v14/x64/balutil.lib",
                        "dutilLib": wix_sdk / "wixtoolset.dutil/build/native/v14/x64/dutil.lib",
                        "wixLicense": wix_sdk / "LICENSE.TXT", "wixOsmf": wix_sdk / "wixtoolset.dutil/OSMFEULA.txt",
                        **{role: wix_sdk / f"{role}.{WIX_VERSION}.nupkg" for role in ("wixtoolset.bootstrapperapplicationapi", "wixtoolset.dutil")}}
            roles.update({**expected, "hudNotices": raw["hudNotices"], "makecab": raw["makecab"]})
            settings["build"] = {"dotnetSdkVersion": args.dotnet_sdk_version, "dotnetSdkRuntimeVersion": args.dotnet_sdk_runtime_version,
                                 "dotnetReferenceVersion": args.dotnet_reference_version, "windowsSdkVersion": kit}
            trees["build"] = {
                "roslyn": (roslyn, "all"), "dotnetCompilerRuntime": (compiler_runtime, "all"), "dotnetReferencePack": (reference, "all"),
                "msvcTools": (msvc / "bin/Hostx64/x64", "all"), "msvcIncludes": (msvc / "include", "all"),
                "msvcLibraries": (msvc / "lib/x64", "all"), "sdkNativeTools": (windows_sdk / "bin" / kit / "x64", "all"),
                **{f"sdkIncludes{name.title()}": (windows_sdk / "Include" / kit / name, "all") for name in ("shared", "um", "ucrt", "winrt")},
                **{f"sdkLibraries{name.title()}": (windows_sdk / "Lib" / kit / name / "x64", "all") for name in ("um", "ucrt")},
                "wixBaNative": (wix_sdk / "wixtoolset.bootstrapperapplicationapi/build/native", "all"),
                "wixDutilNative": (wix_sdk / "wixtoolset.dutil/build/native", "all")}
            canonical(expected["rc"].parent / "rcdll.dll")

        roles = {name: canonical(path) for name, path in roles.items()}
        require(all(roles[name] == canonical(path) for name, path in raw.items()), "A tool role differs from the selected installation layout")
        return cls(scope, roles, settings, trees)

    def _snapshot(self):
        records = {name: {"name": path.name, "path": str(path), **file_record(path)} for name, path in sorted(self.roles.items())}
        sections = {}
        tree_cache = {}
        for scope, trees in self.trees.items():
            closures = {}
            for name, spec in sorted(trees.items()):
                if spec not in tree_cache:
                    tree_cache[spec] = tree_record(spec[0], mode=spec[1])
                closures[name] = tree_cache[spec]
            roles = EXTRACT_ROLES if scope == "extract" else BUILD_ROLES
            sections[scope] = {"selection": self.settings[scope], "inputs": {name: records[name] for name in sorted(roles)}, "trees": closures}
        return records, sections

    def lock_record(self):
        require(self.scope == "build", "Only a full production toolchain can create an approval snapshot")
        records, sections = self._snapshot()
        return {"schemaVersion": LOCK_SCHEMA, "wixVersion": WIX_VERSION, "sha256": {name: value["sha256"] for name, value in records.items()},
                "sections": sections}

    def validate(self, lock_path):
        approved_record = file_record(lock_path)
        approved = read_json(lock_path)
        require(set(approved) == {"schemaVersion", "wixVersion", "sha256", "sections"} and type(approved["schemaVersion"]) is int
                and approved["schemaVersion"] == LOCK_SCHEMA and approved["wixVersion"] == WIX_VERSION,
                "Approve a complete schema 2 WiX 7.0.0 tool lock before invoking the toolchain")
        sections = approved["sections"]
        require(isinstance(sections, dict) and set(sections) == {"extract", "build"}, "Tool lock must contain both approved scopes")
        hashes = approved["sha256"]
        require(isinstance(hashes, dict) and set(hashes) == EXTRACT_ROLES | BUILD_ROLES and
                all(isinstance(value, str) and SHA256.fullmatch(value) for value in hashes.values()), "Invalid approved tool SHA-256 table")
        for scope, roles, expected_trees in (("extract", EXTRACT_ROLES, COMMON_TREES), ("build", BUILD_ROLES, BUILD_TREES)):
            section = sections[scope]
            require(isinstance(section, dict) and set(section) == {"selection", "inputs", "trees"} and
                    isinstance(section["inputs"], dict) and set(section["inputs"]) == roles and isinstance(section["trees"], dict)
                    and set(section["trees"]) == expected_trees and isinstance(section["selection"], dict), "Incomplete approved tool section")
            for name, record in section["inputs"].items():
                require(isinstance(record, dict) and set(record) == {"name", "path", "sizeBytes", "sha256"} and record["sha256"] == hashes[name],
                        f"Inconsistent approved tool SHA-256 for {name}")
        observed_tools, observed_sections = self._snapshot()
        for scope, observed in observed_sections.items():
            expected = sections[scope]
            for field in ("selection", "inputs", "trees"):
                expected_items = expected[field]
                require(set(observed[field]) == set(expected_items), f"The approved {scope} {field} no longer matches the toolchain")
                for name, value in observed[field].items():
                    require(value == expected_items[name], f"Approved {scope} tool input changed: {name}")
        require(file_record(lock_path) == approved_record, "Tool approval lock changed during validation")
        return {**observed_tools, "toolLock": {"schemaVersion": LOCK_SCHEMA, "scope": self.scope, **approved_record,
                                              "verifiedSections": observed_sections}}

    def _dotnet_command(self, file, runtime, *arguments):
        return [str(self.roles["dotnet"]), "exec", "--fx-version", runtime, "--roll-forward", "Disable",
                "--runtimeconfig", str(file.with_suffix(".runtimeconfig.json")), "--depsfile", str(file.with_suffix(".deps.json")),
                str(file), *map(str, arguments)]

    def wix_command(self, *arguments):
        return self._dotnet_command(self.roles["wix"].with_suffix(".dll"), self.settings["extract"]["dotnetRuntimeVersion"], *arguments)

    def csc_command(self, *arguments):
        require(self.scope == "build", "The extraction runner cannot launch the C# compiler")
        return self._dotnet_command(self.roles["csc"], self.settings["build"]["dotnetSdkRuntimeVersion"], *arguments)

    def extractor_command(self, *arguments):
        return [str(self.roles["extractor"]), *map(str, arguments)]

    def reference_assembly(self, name):
        require(self.scope == "build" and re.fullmatch(r"[A-Za-z0-9_.-]+\.dll", name), "Expected a pinned C# reference assembly name")
        return canonical(self.roles["dotnetReference"].with_name(name))
