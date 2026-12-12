"""Build and inspect an x64 DMeloper's Wallpaper HUD Burn bundle from an approved USER core."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import struct
import subprocess
import sys
from types import ModuleType
import uuid
import xml.etree.ElementTree as ET
import zipfile

HERE = Path(__file__).resolve().parent


def load_source_module(name):
    path = HERE / f"{name}.py"
    module = ModuleType(name)
    module.__file__ = str(path)
    exec(compile(path.read_bytes(), str(path), "exec"), module.__dict__)
    return module


inspect_msi = load_source_module("msi").inspect_msi
release_environment = load_source_module("release_environment")
wix_toolchain = load_source_module("wix_toolchain")


ROOT = HERE.parents[1]
WIX_NS = "http://wixtoolset.org/schemas/v4/wxs"
BURN_NS = "http://wixtoolset.org/schemas/v4/2008/Burn"
WIX_VERSION = "7.0.0"
APP = "WallpaperHUD.exe"
REMOVER = "WallpaperHUDUninstall.exe"
BA = "WallpaperHUDBootstrapper.exe"
MINISIGN_LICENSE = "ThirdParty-Minisign.txt"
MINISIGN_NOTICE = {"sizeBytes": 2312, "sha256": "42c8695fbc468866d9756be99af0ba4e37d733f8daa3c8827c8d80b8bec1b2f9"}
PAYLOAD = (APP, REMOVER, "ThirdParty-WiX.txt", "THIRD-PARTY-NOTICES.txt", MINISIGN_LICENSE)
WIX_BRIDGE_SOURCES = ("WixCabinetStartupHook.cs", "wix_native_shim.cpp", "wix_native_bridge.py", "release_environment.py")
SDK_PACKAGES = ("wixtoolset.bootstrapperapplicationapi", "wixtoolset.dutil")
SETUP_VARIABLES = {"INSTALLFOLDER": "InstallFolder", "HUDDESKTOP": "DesktopShortcut", "HUDSTARTMENU": "StartMenuShortcut"}
IDENTITIES = json.loads((HERE / "identities.json").read_text(encoding="utf-8"))
ET.register_namespace("", WIX_NS)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def version_tuple(value):
    require(isinstance(value, str) and re.fullmatch(r"(?:0|[1-9][0-9]{0,4})\.(?:0|[1-9][0-9]{0,4})\.(?:0|[1-9][0-9]{0,4})", value),
            "Version must be a canonical MSI major.minor.build")
    result = tuple(map(int, value.split(".")))
    require(all(a <= b for a, b in zip(result, (255, 255, 65535))) and result >= (1, 0, 0),
            "Version is outside the released MSI version range")
    return result


def guid(channel, name):
    return "{" + str(uuid.uuid5(uuid.UUID(IDENTITIES[channel]["namespace"]), name)).upper() + "}"


def asset_name(version, channel):
    prefix = "WallpaperHUD" if channel == "official" else "WallpaperHUD-Test"
    return f"{prefix}-{version}-win-x64-setup.exe"


def safe_path(path):
    path = path.absolute()
    for ancestor in [*reversed(path.parents), path]:
        try:
            info = ancestor.lstat()
        except FileNotFoundError:
            continue
        require(not (stat.S_ISLNK(info.st_mode) or getattr(info, "st_file_attributes", 0) & 0x400),
                f"Reparse-point input or output: {ancestor}")
    return path


def file_record(path):
    path = safe_path(path)
    require(path.is_file(), f"Expected a regular file: {path}")
    with path.open("rb") as stream:
        length = path.stat().st_size
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
        require(stream.tell() == length and path.stat().st_size == length, f"File changed while hashing: {path}")
    return {"sizeBytes": length, "sha256": digest}


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def read_json(path):
    require(path.stat().st_size <= 1024 * 1024, f"JSON input too large: {path}")
    return json.loads(path.read_text(encoding="utf-8-sig"))


def check_pe(path):
    with path.open("rb") as stream:
        header = stream.read(64)
        require(len(header) == 64 and header[:2] == b"MZ", f"Invalid PE: {path.name}")
        stream.seek(struct.unpack_from("<I", header, 60)[0])
        header = stream.read(26)
        require(len(header) == 26 and header[:6] == b"PE\x00\x00\x64\x86" and header[24:] == b"\x0b\x02",
                f"Expected AMD64 PE32+: {path.name}")


def core_input(receipt_path, channel, version):
    receipt = read_json(safe_path(receipt_path))
    require(receipt["schemaVersion"] == 1 and receipt["version"] == version and receipt["architecture"] == "win-x64"
            and receipt["distributionBuild"] is True and receipt["crt"] == "static" and receipt["channel"] == channel
            and receipt["target"] == "WallpaperHUD" and receipt["configuration"] == "Release"
            and re.fullmatch(r"[0-9a-f]{64}", receipt["sourceFingerprint"]),
            "Core receipt is not the selected static-CRT distribution USER build")
    executable = receipt["executable"]
    source = Path(executable["source"])
    require(source.parts == ("Release", APP) and executable["name"] == APP,
            "Core source must be Release/WallpaperHUD.exe relative to its receipt")
    core_path = safe_path(receipt_path.parent / source)
    observed = file_record(core_path)
    require(observed == {key: executable[key] for key in observed}, "Core executable differs from its receipt")
    check_pe(core_path)
    return core_path, observed


def can_recommend_assets(channel, core_receipt):
    trust = core_receipt.get("releaseTrust")
    content = trust.get("content") if isinstance(trust, dict) else None
    fingerprint = content.get("publicKeySha256") if isinstance(content, dict) else None
    return channel == "official" and isinstance(fingerprint, str) and re.fullmatch(r"[0-9a-f]{64}", fingerprint) is not None


def xml_element(parent, tag, **attributes):
    return ET.SubElement(parent, f"{{{WIX_NS}}}{tag}", attributes)


def write_xml(path, root):
    ET.indent(root, space="  ")
    ET.ElementTree(root).write(path, encoding="utf-8", xml_declaration=True)


def msi_source(version, channel, payload):
    identity = IDENTITIES[channel]
    display = identity["display"]
    root = ET.Element(f"{{{WIX_NS}}}Wix")
    package = xml_element(root, "Package", Name=display, Manufacturer="DMeloper", Version=version,
                          Language="1033", Scope="perUser", ProductCode=guid(channel, f"product:{version}"),
                          UpgradeCode=identity["msi"], InstallerVersion="500", Compressed="yes")
    xml_element(package, "MajorUpgrade", Schedule="afterInstallInitialize",
                DowngradeErrorMessage=f"A newer version of {display} is already installed.")
    xml_element(package, "Media", Id="1", Cabinet="hud.cab", EmbedCab="yes")
    for name, value in {"ARPSYSTEMCOMPONENT": "1", "MSIRESTARTMANAGERCONTROL": "Disable", "REBOOT": "ReallySuppress"}.items():
        xml_element(package, "Property", Id=name, Value=value)
    for name, value in {"HUDDESKTOP": "0", "HUDSTARTMENU": "1"}.items():
        xml_element(package, "Property", Id=name, Value=value, Secure="yes")
    xml_element(package, "SetProperty", Id="ARPINSTALLLOCATION", Action="SetHudArpInstallLocation", Value="[INSTALLFOLDER]",
                After="CostFinalize", Sequence="execute")
    local = xml_element(package, "StandardDirectory", Id="LocalAppDataFolder")
    programs = xml_element(local, "Directory", Id="UserPrograms", Name="Programs")
    xml_element(programs, "Directory", Id="INSTALLFOLDER", Name=identity["folder"])
    menu = xml_element(package, "StandardDirectory", Id="ProgramMenuFolder")
    xml_element(menu, "Directory", Id="HudProgramMenu", Name=display)
    xml_element(package, "StandardDirectory", Id="DesktopFolder")
    feature = xml_element(package, "Feature", Id="Application", Title=display, Level="1")
    mapping = []
    for index, (name, record) in enumerate(payload.items(), start=1):
        file_id = f"HudFile{index}"
        component = xml_element(package, "Component", Id=f"HudComponent{index}", Guid=guid(channel, f"file:{name}"),
                                Directory="INSTALLFOLDER", Bitness="always64")
        xml_element(component, "RegistryValue", Root="HKCU", Key=identity["registry"] + r"\Components", Name=name,
                    Type="integer", Value="1", KeyPath="yes")
        xml_element(component, "File", Id=file_id, Source=f"payload/{name}", Name=name)
        if name == APP:
            for key, value in {"InstallLocation": "[INSTALLFOLDER]", "ProductVersion": version,
                               "MsiProductCode": guid(channel, f"product:{version}"), "MsiUpgradeCode": identity["msi"],
                               "BundleUpgradeCode": identity["bundle"], "DeliveryMode": identity["delivery"],
                               "DesktopShortcut": "[HUDDESKTOP]", "StartMenuShortcut": "[HUDSTARTMENU]",
                               "ShortcutDisplayName": display}.items():
                xml_element(component, "RegistryValue", Root="HKCU", Key=identity["registry"], Name=key, Type="string", Value=value)
        xml_element(feature, "ComponentRef", Id=f"HudComponent{index}")
        mapping.append({"path": name, "fileId": file_id, **record})
    for choice, folder, condition, shortcuts in (
        ("Menu", "HudProgramMenu", 'HUDSTARTMENU = "1"', ((display, "HudFile1"), (f"Uninstall {display}", "HudFile2"))),
        ("Desktop", "DesktopFolder", 'HUDDESKTOP = "1"', ((display, "HudFile1"),)),
    ):
        component_id = f"Hud{choice}Shortcuts"
        component = xml_element(package, "Component", Id=component_id, Guid=guid(channel, f"shortcuts:{choice}"),
                                Directory=folder, Bitness="always64", Condition=condition)
        xml_element(component, "RegistryValue", Root="HKCU", Key=identity["registry"] + r"\Components",
                    Name=component_id, Type="integer", Value="1", KeyPath="yes")
        for index, (label, file_id) in enumerate(shortcuts, start=1):
            xml_element(component, "Shortcut", Id=f"{component_id}{index}", Advertise="no", Name=label,
                        Target=f"[#{file_id}]", WorkingDirectory="INSTALLFOLDER")
        if choice == "Menu":
            xml_element(component, "RemoveFolder", Id="RemoveHudProgramMenu", On="uninstall")
        xml_element(feature, "ComponentRef", Id=component_id)
    return root, mapping


def bundle_source(version, channel, binding):
    identity = IDENTITIES[channel]
    root = ET.Element(f"{{{WIX_NS}}}Wix")
    bundle = xml_element(root, "Bundle", Name=identity["display"], Manufacturer="DMeloper", Version=version,
                         UpgradeCode=identity["bundle"], IconSourceFile="app.ico", DisableModify="yes")
    xml_element(bundle, "BootstrapperApplication", SourceFile=BA)
    for name, value in binding.items():
        xml_element(bundle, "Variable", Name=name, Value=value, Type="string", Persisted="no")
    for name, value in {"InstallFolder": "", "DesktopShortcut": "0", "StartMenuShortcut": "1"}.items():
        xml_element(bundle, "Variable", Name=name, Value=value, Type="string", Persisted="no")
    package = xml_element(xml_element(bundle, "Chain"), "MsiPackage", Id="Application", SourceFile="application.msi",
                          Visible="no", Vital="yes", Compressed="yes", CacheId=f"HUD-{binding['ApplicationPackageCode']}")
    for name, variable in SETUP_VARIABLES.items():
        xml_element(package, "MsiProperty", Name=name, Value=f"[{variable}]")
    return root


def assert_manifest(path, binding, version, channel):
    root = ET.parse(path).getroot()
    ns = {"b": BURN_NS}
    require(root.tag == f"{{{BURN_NS}}}BurnManifest", "Invalid Burn manifest")
    for name, value in binding.items():
        variables = root.findall(f"b:Variable[@Id='{name}']", ns)
        require(len(variables) == 1 and variables[0].attrib == {"Id": name, "Value": value, "Type": "string", "Hidden": "no", "Persisted": "no"},
                f"Burn MSI binding differs: {name}")
    chain = root.find("b:Chain", ns)
    app = chain.findall("b:MsiPackage", ns) if chain is not None else []
    require(len(app) == 1 and not chain.findall("b:ExePackage", ns) and app[0].get("Id") == "Application"
            and app[0].get("ProductCode") == binding["ApplicationProductCode"] and app[0].get("Version") == version
            and app[0].get("UpgradeCode") == IDENTITIES[channel]["msi"] and app[0].get("Scope") == "perUser"
            and app[0].get("CacheId") == f"HUD-{binding['ApplicationPackageCode']}",
            "Burn chain is not the exact per-user application MSI")
    setup_properties = app[0].findall("b:MsiProperty", ns)
    require(len(setup_properties) == len(SETUP_VARIABLES) + 1 and {item.get("Id"): item.get("Value") for item in setup_properties}
            == {"MSIFASTINSTALL": "7", **{name: f"[{variable}]" for name, variable in SETUP_VARIABLES.items()}},
            "Burn MSI setup property mapping differs")


def run(args, cwd, label, environment):
    print(f"[{label}]", flush=True)
    command = [str(arg) for arg in args]
    require(Path(command[0]).is_absolute(), "Installer tools are launched by absolute path")
    subprocess.run(command, cwd=cwd, env=environment, stdin=subprocess.DEVNULL, check=True, timeout=900)


def wix_build_environment(output, tools, toolchain, env):
    bridge = output / "wix-native-bridge"
    hook = bridge / "WixCabinetStartupHook.dll"
    shim = bridge / "wixnative.exe"
    require(all(os.pathsep not in str(path) for path in (hook, shim)), "WiX bridge paths contain a search-path separator")
    run(toolchain.csc_command("/nologo", "/noconfig", "/nostdlib+", "/deterministic+", "/target:library",
                              f"/reference:{toolchain.reference_assembly('System.Runtime.dll')}", f"/out:{hook}", HERE / "WixCabinetStartupHook.cs"),
        bridge, "compile the WiX cabinet startup hook", env)
    return {**env, "DOTNET_STARTUP_HOOKS": str(hook), "HUD_WIX_BRIDGE_SHIM": str(shim),
            "HUD_WIX_NATIVE": str(tools["wixNative"]), "HUD_WIX_MAKECAB": str(tools["makecab"]),
            "HUD_WIX_PYTHON": str(tools["python"]), "HUD_WIX_BRIDGE": str(HERE / "wix_native_bridge.py")}


def cabinet_adapter_record(output):
    bridge = output / "wix-native-bridge"
    return {"sources": {name: file_record(HERE / name) for name in WIX_BRIDGE_SOURCES},
            "hook": file_record(bridge / "WixCabinetStartupHook.dll"), "shim": file_record(bridge / "wixnative.exe")}


def run_wix_build(command, output, label, environment, adapter):
    require(cabinet_adapter_record(output) == adapter, "WiX cabinet adapter changed before use")
    run(command, output, label, environment)
    require(cabinet_adapter_record(output) == adapter, "WiX cabinet adapter changed during use")


def copy_bound(source, destination, expected):
    require(file_record(source) == expected, f"Input drifted: {source.name}")
    shutil.copyfile(source, destination)
    require(file_record(destination) == expected, f"Staging copy differs: {destination.name}")


def validate_sdk(package, archive, unpacked):
    with zipfile.ZipFile(archive) as files:
        native = [item for item in files.infolist() if item.filename.startswith("build/native/") and not item.is_dir()]
        require(bool(native), f"Missing native SDK: {package}")
        for item in native:
            member = Path(item.filename)
            require(all(part not in (".", "..") and ":" not in part for part in member.parts), "Invalid SDK member path")
            with files.open(item) as stream:
                expected = {"sizeBytes": item.file_size, "sha256": hashlib.file_digest(stream, "sha256").hexdigest()}
            require(file_record(unpacked / member) == expected, f"SDK member differs: {item.filename}")


def extracted_member(root, reference):
    expected = file_record(reference)
    matches = [path for path in root.rglob("*") if path.is_file() and file_record(path) == expected]
    require(len(matches) == 1, f"Archive did not contain one exact {reference.name}")
    return matches[0]


def verify_cabinet(root, mapping):
    require({str(path.relative_to(root)) for path in root.rglob("*") if path.is_file()} == {row["fileId"] for row in mapping},
            "MSI cabinet file IDs differ from authored file table")
    for row in mapping:
        record = file_record(root / row["fileId"])
        require(record == {key: row[key] for key in record}, f"MSI file does not match staged bytes: {row['path']}")


def write_native_inputs(output, channel, version, recommend_assets):
    identity = IDENTITIES[channel]
    display = identity["display"]
    setup_version = version.replace(".", ",")
    program_icon = '1 ICON "app.ico"'
    rc = f'''#include <windows.h>
{program_icon}
HUD_SETUP_ARTWORK RCDATA "setup-artwork.png"
1 RT_MANIFEST "Bootstrapper.manifest"
1 VERSIONINFO
FILEVERSION {setup_version},0
PRODUCTVERSION {setup_version},0
FILEOS VOS_NT_WINDOWS32
FILETYPE VFT_APP
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904b0"
    BEGIN
      VALUE "CompanyName", "DMeloper\\0"
      VALUE "FileDescription", "{display} Setup\\0"
      VALUE "OriginalFilename", "{BA}\\0"
      VALUE "ProductName", "{display}\\0"
      VALUE "ProductVersion", "{version}\\0"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
'''
    (output / "setup.rc").write_text(rc, encoding="ascii")
    (output / "removal.rc").write_text(program_icon + "\n", encoding="ascii")
    shutil.copyfile(HERE / "Bootstrapper.manifest", output / "Bootstrapper.manifest")
    versions = read_json(ROOT / "contracts/runtime.json")
    minimum = int(versions["windows"]["minimumBuild"])
    webview_major = int(versions["webView2"]["minimumVersion"].split(".")[0])
    native_config = {"setupTitle": identity["display"], "installFolderName": identity["folder"], "installRegistry": identity["registry"],
                     "deliveryMode": identity["delivery"], "msiUpgrade": identity["msi"], "bundleUpgrade": identity["bundle"],
                     "setupVersion": version}
    (output / "HudSetupConfig.hpp").write_text(
        "#pragma once\nnamespace hud::setup {\n" +
        "".join(f"inline constexpr wchar_t {key}[] = L{json.dumps(value)};\n" for key, value in native_config.items()) +
        f"inline constexpr bool setupCanRecommendAssets = {'true' if recommend_assets else 'false'};\n" +
        f"inline constexpr unsigned minimumWindowsBuild = {minimum};\ninline constexpr unsigned minimumWebViewMajor = {webview_major};\n}}\n",
        encoding="ascii")


def native_build(args, output, tools, recommend_assets):
    sdk = args.wix_sdk
    ba_sdk = sdk / "wixtoolset.bootstrapperapplicationapi/build/native"
    dutil = sdk / "wixtoolset.dutil/build/native"
    compiler = args.msvc
    kits = args.windows_sdk
    kit_version = args.windows_sdk_version
    includes = [ROOT / "src", compiler / "include", *(kits / "Include" / kit_version / name for name in ("ucrt", "shared", "um", "winrt")),
                ba_sdk / "include", dutil / "include"]
    libraries = [compiler / "lib/x64", *(kits / "Lib" / kit_version / name / "x64" for name in ("ucrt", "um")),
                 ba_sdk / "v14/x64", dutil / "v14/x64"]
    env = release_environment.windows_tool_environment(Path("."), path_dirs=(tools["cl"].parent, tools["rc"].parent))
    env.update(INCLUDE=os.pathsep.join(map(str, includes)), LIB=os.pathsep.join(map(str, libraries)))
    write_native_inputs(output, args.channel, args.version, recommend_assets)
    flags = ["/nologo", "/MT", "/W4", "/WX", "/EHsc", "/O2", "/std:c++20", "/utf-8", "/DUNICODE", "/D_UNICODE", "/DNDEBUG",
             "/D_WIN32_WINNT=0x0A00", "/DWINVER=0x0A00", "/DNTDDI_VERSION=0x0A00000A",
             f"/DHUD_SETUP_TEST={int(args.channel == 'test')}", "/I."]
    linker = [tools["link"], "/NOLOGO", "/DYNAMICBASE", "/NXCOMPAT", "/HIGHENTROPYVA", "/INCREMENTAL:NO"]
    shared_libraries = ["msi.lib", "shell32.lib", "ole32.lib", "bcrypt.lib", "advapi32.lib", "user32.lib", "uuid.lib"]
    removal = HERE / "uninstall"
    run([tools["rc"], "/nologo", "/fosetup.res", "setup.rc"], output, "BA resources", env)
    run([tools["rc"], "/nologo", "/foremoval.res", "removal.rc"], output, "Removal launcher icon", env)
    for source in (HERE / "Bootstrapper.cpp", removal / "hud_uninstall.cpp", removal / "uninstall_launcher.cpp"):
        run([tools["cl"], *flags, "/c", f"/Fo{source.stem}.obj", source], output, f"compile {source.name}", env)
    run([*linker, "/SUBSYSTEM:WINDOWS", f"/OUT:{BA}", "/MANIFEST:NO", "Bootstrapper.obj", "hud_uninstall.obj", "setup.res", *shared_libraries,
         "balutil.lib", "dutil.lib", "oleaut32.lib", "gdi32.lib", "comctl32.lib", "version.lib", "shlwapi.lib",
         "windowscodecs.lib", "msimg32.lib"], output, "link native BA", env)
    run([*linker, "/SUBSYSTEM:WINDOWS", f"/OUT:{REMOVER}", "uninstall_launcher.obj", "hud_uninstall.obj", "removal.res", *shared_libraries],
        output, "link removal launcher", env)
    check_pe(output / BA)
    check_pe(output / REMOVER)
    bridge = output / "wix-native-bridge"
    bridge.mkdir()
    run([tools["cl"], *flags, "/c", "/Fowix_native_shim.obj", HERE / "wix_native_shim.cpp"],
        bridge, "compile the WiX cabinet adapter", env)
    run([*linker, "/SUBSYSTEM:CONSOLE", "/OUT:wixnative.exe", "wix_native_shim.obj"],
        bridge, "link the WiX cabinet adapter", env)
    check_pe(bridge / "wixnative.exe")


def build_tool_paths(args):
    versions = args.windows_sdk_version.split(".")
    require(len(versions) == 4 and all(part.isascii() and part.isdecimal() for part in versions), "Invalid Windows SDK version")
    require(args.makecab == release_environment.windows_system_directory() / "makecab.exe", "Use the Windows system MakeCab executable")
    sdk = args.wix_sdk
    wix_dir = args.wix.parent
    tools = {"wix": args.wix, "extractor": args.extractor, "cl": args.msvc / "bin/Hostx64/x64/cl.exe",
             "link": args.msvc / "bin/Hostx64/x64/link.exe", "rc": args.windows_sdk / "bin" / args.windows_sdk_version / "x64/rc.exe",
             "baLib": sdk / "wixtoolset.bootstrapperapplicationapi/build/native/v14/x64/balutil.lib",
             "dutilLib": sdk / "wixtoolset.dutil/build/native/v14/x64/dutil.lib", "wixLicense": sdk / "LICENSE.TXT",
             "wixOsmf": sdk / "wixtoolset.dutil/OSMFEULA.txt", "hudNotices": args.hud_notices,
             "wixNative": wix_dir / "runtimes/win-x64/native/wixnative.exe", "wixNativeAssembly": wix_dir / "WixToolset.Core.Native.dll",
             "makecab": args.makecab, "python": Path(sys.executable),
             **{name: sdk / f"{name}.{WIX_VERSION}.nupkg" for name in SDK_PACKAGES}}
    return {name: safe_path(path) for name, path in tools.items()}


def build(args):
    version_tuple(args.version)
    output = safe_path(args.output)
    require(not output.exists(), "Use a fresh output directory")
    core_receipt = file_record(args.core_receipt)
    core_path, core_record = core_input(args.core_receipt, args.channel, args.version)
    core_metadata = read_json(args.core_receipt)
    require(file_record(args.core_receipt) == core_receipt, "Core receipt changed while reading its release trust settings")
    policy_sha = core_metadata.get("appPolicySha256")
    if policy_sha is not None:
        core_policy = args.core_receipt.parent / "generated/hud_app_update_policy.hpp"
        require(file_record(core_policy)["sha256"] == policy_sha, "Generated USER app policy differs from the core receipt")
    tools = build_tool_paths(args)
    toolchain = wix_toolchain.Toolchain.from_args(args, tools, scope="build")
    tool_lock_record = file_record(args.tool_lock)
    tool_receipt = toolchain.validate(args.tool_lock)
    bridge_sources = {name: file_record(HERE / name) for name in WIX_BRIDGE_SOURCES}
    require(not os.path.lexists(args.wix.parent / "wixnative.exe"), "The selected WiX layout shadows the build-local cabinet adapter")
    for name in SDK_PACKAGES:
        validate_sdk(name, tools[name], args.wix_sdk / name)
    payload = output / "payload"
    payload.mkdir(parents=True)
    temp = output / "tool-temp"
    temp.mkdir()
    stock_env = release_environment.windows_tool_environment(temp)
    managed_env = release_environment.dotnet_tool_environment(temp)
    version = subprocess.check_output(toolchain.wix_command("--version"), text=True, timeout=30, cwd=output,
                                      stdin=subprocess.DEVNULL, env=managed_env).strip()
    require(version == WIX_VERSION or version.startswith(WIX_VERSION + "+"), "WiX tool is not version 7.0.0")
    copy_bound(core_path, payload / APP, core_record)
    copy_bound(ROOT / "src/native/app.ico", output / "app.ico", file_record(ROOT / "src/native/app.ico"))
    artwork = ROOT / "icon.png"
    copy_bound(artwork, output / "setup-artwork.png", file_record(artwork))
    native_build(args, output, tools, can_recommend_assets(args.channel, core_metadata))
    copy_bound(output / REMOVER, payload / REMOVER, file_record(output / REMOVER))
    notes = payload / "ThirdParty-WiX.txt"
    notes.write_bytes(b"WiX Toolset native SDK 7.0.0\r\nCopyright (c) .NET Foundation and contributors.\r\n"
                      b"https://github.com/wixtoolset/wix/tree/b8977d6f88e7b68e000bac226a2814f236770570\r\n\r\n"
                      + tools["wixLicense"].read_bytes() + b"\r\n\r\n" + tools["wixOsmf"].read_bytes())
    copy_bound(tools["hudNotices"], payload / "THIRD-PARTY-NOTICES.txt",
               {key: tool_receipt["hudNotices"][key] for key in ("sizeBytes", "sha256")})
    copy_bound(ROOT / "src/content/minisign/LICENSE.minisign-verify", payload / MINISIGN_LICENSE, MINISIGN_NOTICE)
    authored, mapping = msi_source(args.version, args.channel, {name: file_record(payload / name) for name in PAYLOAD})
    write_xml(output / "application.wxs", authored)
    wix_build = toolchain.wix_command("build", "-acceptEula", "wix7", "-arch", "x64")
    wix_env = wix_build_environment(output, tools, toolchain, managed_env)
    adapter = cabinet_adapter_record(output)
    require(adapter["sources"] == bridge_sources, "WiX cabinet adapter sources changed during compilation")
    run_wix_build([*wix_build, "-intermediatefolder", "msi-intermediate", "application.wxs", "-out", "application.msi"],
                  output, "application MSI", wix_env, adapter)
    msi = output / "application.msi"
    expected_msi = file_record(msi)
    package_code, tables = inspect_msi(msi, args.version, IDENTITIES[args.channel], mapping, guid(args.channel, f"product:{args.version}"),
                                       {row["path"]: guid(args.channel, f"file:{row['path']}") for row in mapping})
    require(expected_msi == file_record(msi), "MSI changed during inspection")
    binding = {"ApplicationProductCode": guid(args.channel, f"product:{args.version}"),
               "ApplicationPackageCode": package_code, "ApplicationMsiSha256": expected_msi["sha256"],
               "ApplicationExeSha256": core_record["sha256"],
               "ApplicationInstalledBytes": str(sum(row["sizeBytes"] for row in mapping))}
    write_json(output / "msi-tables.json", tables)
    write_xml(output / "bundle.wxs", bundle_source(args.version, args.channel, binding))
    name = asset_name(args.version, args.channel)
    run_wix_build([*wix_build, "-intermediatefolder", "burn-intermediate", "bundle.wxs", "-out", name],
                  output, "Burn bundle", wix_env, adapter)
    installer = output / name
    check_pe(installer)
    artifact = {"name": name, **file_record(installer)}
    burn = toolchain.wix_command("burn")
    (output / "extract-intermediate").mkdir()
    run([*burn, "extract", "-acceptEula", "wix7", name, "-o", "burn-extracted", "-outba", "ba-extracted",
         "-intermediatefolder", "extract-intermediate"], output, "Burn extraction", managed_env)
    assert_manifest(output / "ba-extracted/manifest.xml", binding, args.version, args.channel)
    exact_msi = extracted_member(output / "burn-extracted", msi)
    extracted_member(output / "ba-extracted", output / BA)
    run(toolchain.extractor_command("x", "-tCompound", "-y", "-omsi-container", exact_msi, "hud.cab"),
        output, "MSI cabinet extraction", stock_env)
    cabinet = output / "msi-container/hud.cab"
    require(cabinet.is_file(), "Exact MSI did not contain the authored cabinet")
    run(toolchain.extractor_command("x", "-tCab", "-y", "-omsi-extracted", cabinet), output, "MSI payload extraction", stock_env)
    verify_cabinet(output / "msi-extracted", mapping)
    (output / "engine-intermediate").mkdir()
    run([*burn, "detach", "-acceptEula", "wix7", name, "-engine", "burn-engine.exe", "-intermediatefolder", "engine-intermediate"],
        output, "Burn engine extraction", managed_env)
    check_pe(output / "burn-engine.exe")
    require({"name": name, **file_record(installer)} == artifact and file_record(msi) == expected_msi,
            "Final executable or MSI drifted during verification")
    require(file_record(args.core_receipt) == core_receipt, "Core receipt changed during production")
    if policy_sha is not None:
        require(file_record(core_policy)["sha256"] == policy_sha, "Generated USER app policy changed during production")
    require(toolchain.validate(args.tool_lock) == tool_receipt and file_record(args.tool_lock) == tool_lock_record,
            "Tools or tool lock changed during production")
    require(cabinet_adapter_record(output) == adapter, "WiX adapter changed during production")
    artifact_evidence = {key: {"name": filename, **file_record(output / filename)} for key, filename in
                         (("msi", "application.msi"), ("bootstrapper", BA), ("burnEngine", "burn-engine.exe"), ("msiTables", "msi-tables.json"))}
    write_json(output / "installer-receipt.json", {"schemaVersion": 1, "channel": args.channel, "version": args.version,
               "architecture": "win-x64", "installer": "wix-burn-msi", "protocol": 1, "bundleUpgradeCode": IDENTITIES[args.channel]["bundle"],
               "msiUpgradeCode": IDENTITIES[args.channel]["msi"], "msiProductCode": binding["ApplicationProductCode"],
               "msiPackageCode": package_code, "artifact": artifact, "installedFiles": mapping, "artifactEvidence": artifact_evidence,
               "coreReceipt": core_receipt, "appUpdateTrust": core_metadata.get("appUpdateTrust"),
               "releaseTrust": core_metadata.get("releaseTrust"), "appPolicySha256": policy_sha,
               "cabinetAdapter": adapter, "toolLock": tool_lock_record, "licenseSources": {MINISIGN_LICENSE: {
                   "source": "src/content/minisign/LICENSE.minisign-verify", **MINISIGN_NOTICE}}, "tools": tool_receipt})
    print("Wrote installer-receipt.json in the selected output directory.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--channel", required=True, choices=IDENTITIES)
    parser.add_argument("--version", required=True)
    parser.add_argument("--windows-sdk-version", required=True)
    wix_toolchain.add_runtime_arguments(parser, for_build=True)
    parser.add_argument("--accept-wix7-eula", required=True, action="store_true")
    for option in ("output", "core-receipt", "hud-notices", "tool-lock", "wix", "wix-sdk", "extractor", "msvc", "windows-sdk", "makecab"):
        parser.add_argument(f"--{option}", required=True, type=lambda value: safe_path(Path(value)))
    args = parser.parse_args()
    try:
        require(sys.flags.isolated and sys.flags.no_site and sys.dont_write_bytecode, "Run setup production with Python -I -S -B")
        build(args)
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError, ET.ParseError) as error:
        parser.exit(1, f"Setup production failed: {error}\n")


if __name__ == "__main__":
    main()
