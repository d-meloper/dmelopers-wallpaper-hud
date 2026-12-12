"""Offline tests for installer inputs, identity, authored membership and extraction checks."""

import os
from pathlib import Path
import struct
import tempfile
import unittest
from unittest import mock
import xml.etree.ElementTree as ET

import build


class InstallerAuthoring(unittest.TestCase):
    def test_release_environment_ignores_parent_settings(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            windows = root / "Windows"
            system = windows / "System32"
            compiler = root / "Compiler"
            fake_parent = dict.fromkeys(("GH_TOKEN", "TAURI_SIGNING_PRIVATE_KEY", "DOTNET_STARTUP_HOOKS",
                                         "DOTNET_ADDITIONAL_DEPS", "CORECLR_PROFILER_PATH", "PYTHONPATH", "CL",
                                         "PATH", "SystemRoot", "WINDIR", "TEMP", "TMP"), "hud-test-sentinel")
            with mock.patch.dict(os.environ, fake_parent), mock.patch.object(build.release_environment, "_windows_path", side_effect=(windows, system)):
                env = build.release_environment.windows_tool_environment(root, path_dirs=(compiler,))
            self.assertEqual(env, {"SystemRoot": str(windows), "WINDIR": str(windows), "SystemDrive": windows.drive,
                                   "PATH": os.pathsep.join((str(system), str(compiler))), "TEMP": str(root), "TMP": str(root)})

    def test_cabinet_adapter_detects_drift_before_and_after_wix(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            bridge = root / "wix-native-bridge"
            bridge.mkdir()
            hook = bridge / "WixCabinetStartupHook.dll"
            hook.write_bytes(b"hook")
            (bridge / "wixnative.exe").write_bytes(b"shim")
            adapter = build.cabinet_adapter_record(root)
            with mock.patch.object(build, "run", side_effect=lambda *_: hook.write_bytes(b"changed")):
                with self.assertRaisesRegex(ValueError, "changed during use"):
                    build.run_wix_build(["wix"], root, "build", {}, adapter)
            with mock.patch.object(build, "run") as run:
                with self.assertRaisesRegex(ValueError, "changed before use"):
                    build.run_wix_build(["wix"], root, "build", {}, adapter)
                run.assert_not_called()

    def test_version_limits_and_channel_isolation(self):
        self.assertEqual(build.version_tuple("255.255.65535"), (255, 255, 65535))
        for version in ("0.9.9", "256.0.0", "1.256.0", "1.0.65536", "1.0.0.1", "01.0.0", "1.0.0-beta"):
            with self.subTest(version=version), self.assertRaises(ValueError):
                build.version_tuple(version)
        for field in ("registry", "folder", "msi", "bundle", "delivery", "namespace"):
            self.assertNotEqual(build.IDENTITIES["official"][field], build.IDENTITIES["test"][field])
        self.assertNotEqual(build.guid("official", "product:1.0.0"), build.guid("test", "product:1.0.0"))
        self.assertNotEqual(build.guid("official", "product:1.0.0"), build.guid("official", "product:1.0.1"))
        self.assertEqual(build.asset_name("1.0.0", "official"), "WallpaperHUD-1.0.0-win-x64-setup.exe")

    def test_exact_core_receipt_in_unicode_directory(self):
        with tempfile.TemporaryDirectory(prefix="설치-🧪-") as directory:
            root = Path(directory)
            release = root / "Release"
            release.mkdir()
            app = release / build.APP
            data = bytearray(90)
            data[:2] = b"MZ"
            struct.pack_into("<I", data, 60, 64)
            data[64:70] = b"PE\x00\x00\x64\x86"
            data[88:90] = b"\x0b\x02"
            app.write_bytes(data)
            record = build.file_record(app)
            receipt = root / "core-receipt.json"
            contents = {"schemaVersion": 1, "version": "1.0.0", "architecture": "win-x64", "distributionBuild": True, "crt": "static",
                        "channel": "official", "target": "WallpaperHUD", "configuration": "Release", "sourceFingerprint": "a" * 64,
                        "executable": {"name": build.APP, "source": f"Release/{build.APP}", **record}}
            build.write_json(receipt, contents)
            self.assertEqual(build.core_input(receipt, "official", "1.0.0"), (app, record))
            with self.assertRaises(ValueError):
                build.core_input(receipt, "test", "1.0.0")
            app.write_bytes(data + b"changed")
            with self.assertRaises(ValueError):
                build.core_input(receipt, "official", "1.0.0")
            contents["executable"]["source"] = f"../{build.APP}"
            build.write_json(receipt, contents)
            with self.assertRaises(ValueError):
                build.core_input(receipt, "official", "1.0.0")

    def test_recommendations_require_an_official_content_pin(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory)
            for channel, trust, expected in (
                ("official", {"content": {"publicKeySha256": "a" * 64}}, True),
                ("official", {"content": {"publicKeySha256": "A" * 64}}, False),
                ("official", {"content": {"publicKeySha256": "a" * 63}}, False),
                ("official", {"content": {"publicKeySha256": None}}, False),
                ("official", {"content": "a" * 64}, False),
                ("official", None, False),
                ("test", {"content": {"publicKeySha256": "a" * 64}}, False),
            ):
                with self.subTest(channel=channel, trust=trust):
                    receipt = {} if trust is None else {"releaseTrust": trust}
                    enabled = build.can_recommend_assets(channel, receipt)
                    self.assertIs(enabled, expected)
                    build.write_native_inputs(output, channel, "1.0.0", enabled)
                    config = (output / "HudSetupConfig.hpp").read_text(encoding="ascii")
                    self.assertIn(f"bool setupCanRecommendAssets = {str(expected).lower()};", config)

    def test_application_only_per_user_chain_and_menu(self):
        self.assertEqual(build.file_record(build.ROOT / "src/content/minisign/LICENSE.minisign-verify"), build.MINISIGN_NOTICE)
        files = {name: {"sha256": "b" * 64, "sizeBytes": 3} for name in build.PAYLOAD}
        for channel in build.IDENTITIES:
            with self.subTest(channel=channel):
                root, mapping = build.msi_source("1.0.0", channel, files)
                ns = {"w": build.WIX_NS}
                package = root.find("w:Package", ns)
                self.assertEqual(package.get("Scope"), "perUser")
                self.assertEqual(package.find("w:MajorUpgrade", ns).get("Schedule"), "afterInstallInitialize")
                self.assertEqual(package.find("w:Property[@Id='ARPSYSTEMCOMPONENT']", ns).get("Value"), "1")
                self.assertEqual(package.find("w:SetProperty", ns).get("Id"), "ARPINSTALLLOCATION")
                self.assertEqual([entry["path"] for entry in mapping], list(files))
                self.assertEqual(len(package.findall(".//w:Shortcut", ns)), 3)
                self.assertTrue(all(row.get("Root") == "HKCU" for row in package.findall(".//w:RegistryValue", ns)))
                self.assertIsNone(package.find("w:Property[@Id='HUDRECOMMENDEDASSETS']", ns))
                self.assertIsNone(package.find(".//w:RegistryValue[@Name='RecommendedAssets']", ns))
                fields = {"ApplicationProductCode": package.get("ProductCode"), "ApplicationPackageCode": "{123}",
                          "ApplicationMsiSha256": "c" * 64}
                bundle = build.bundle_source("1.0.0", channel, fields).find("w:Bundle", ns)
                self.assertEqual(bundle.get("DisableModify"), "yes")
                chain = bundle.find("w:Chain", ns)
                self.assertEqual(len(chain), 1)
                self.assertEqual(chain[0].get("Id"), "Application")
                self.assertEqual(chain[0].get("Visible"), "no")
                variables = {item.get("Name"): item.get("Value") for item in bundle.findall("w:Variable", ns)}
                self.assertEqual(variables, {**fields, "InstallFolder": "", "DesktopShortcut": "0", "StartMenuShortcut": "1"})
                self.assertEqual({item.get("Name"): item.get("Value") for item in chain[0]}, {
                    "INSTALLFOLDER": "[InstallFolder]", "HUDDESKTOP": "[DesktopShortcut]", "HUDSTARTMENU": "[StartMenuShortcut]"})

    def test_rejects_manifest_and_cabinet_drift(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            bound = {"ApplicationProductCode": build.guid("official", "product:1.0.0"),
                     "ApplicationPackageCode": "{80CF7D11-BDC5-484C-B64D-E1A11B2368FD}", "ApplicationMsiSha256": "a" * 64}
            ns = f"{{{build.BURN_NS}}}"
            manifest = ET.Element(ns + "BurnManifest")
            for name, value in bound.items():
                ET.SubElement(manifest, ns + "Variable", Id=name, Value=value, Type="string", Hidden="no", Persisted="no")
            chain = ET.SubElement(manifest, ns + "Chain")
            package = ET.SubElement(chain, ns + "MsiPackage", Id="Application", ProductCode=bound["ApplicationProductCode"],
                                    UpgradeCode=build.IDENTITIES["official"]["msi"], Version="1.0.0", Scope="perUser",
                                    CacheId=f"HUD-{bound['ApplicationPackageCode']}")
            for name, variable in build.SETUP_VARIABLES.items():
                ET.SubElement(package, ns + "MsiProperty", Id=name, Value=f"[{variable}]")
            ET.SubElement(package, ns + "MsiProperty", Id="MSIFASTINSTALL", Value="7")
            path = root / "manifest.xml"
            ET.ElementTree(manifest).write(path)
            build.assert_manifest(path, bound, "1.0.0", "official")
            with self.assertRaises(ValueError):
                build.assert_manifest(path, bound, "1.0.0", "test")
            manifest[0].set("Persisted", "yes")
            ET.ElementTree(manifest).write(path)
            with self.assertRaises(ValueError):
                build.assert_manifest(path, bound, "1.0.0", "official")
            extracted = root / "cabinet"
            extracted.mkdir()
            member = extracted / "HudFile1"
            member.write_bytes(b"exact")
            mapping = [{"path": build.APP, "fileId": "HudFile1", **build.file_record(member)}]
            build.verify_cabinet(extracted, mapping)
            member.write_bytes(b"drift")
            with self.assertRaises(ValueError):
                build.verify_cabinet(extracted, mapping)


if __name__ == "__main__":
    unittest.main()
