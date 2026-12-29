#!/usr/bin/env python3
"""Synthetic Info.plist and privacy contract checks. No genuine signing or Apple account access."""
import json
import plistlib
import subprocess
import sys
import tempfile
from unittest.mock import patch
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import verify_ios_archive as gate
from verify_ios_archive import archive_info_errors, privacy_errors

BUNDLE = "com.example.synthetic"


def valid_info():
    return {
        "CFBundleIdentifier": BUNDLE, "CFBundleShortVersionString": "0.1.0",
        "CFBundleVersion": "100", "CFBundlePackageType": "APPL",
        "UIDeviceFamily": [1, 2],
        "UISupportedInterfaceOrientations": ["UIInterfaceOrientationLandscapeLeft", "UIInterfaceOrientationLandscapeRight"],
        "UILaunchStoryboardName": "LaunchScreen", "CFBundleIcons": {"CFBundlePrimaryIcon": {"CFBundleIconName": "AppIcon"}},
        "DTSDKName": "iphoneos26.1", "DTXcode": "2610", "MinimumOSVersion": "15.0",
    }


class GateTests(unittest.TestCase):
    def test_valid_candidate(self):
        self.assertEqual(archive_info_errors(valid_info(), BUNDLE, True), [])

    def test_bundle_identity(self):
        self.assertTrue(archive_info_errors(valid_info(), "com.example.other", True))

    def test_build_or_version_missing(self):
        for key in ("CFBundleVersion", "CFBundleShortVersionString"):
            d = valid_info()
            del d[key]
            self.assertTrue(archive_info_errors(d, BUNDLE, True))

    def test_old_sdk_or_xcode(self):
        for key, value in (("DTSDKName", "iphoneos25.4"), ("DTSDKName", "iphonesimulator26.1"), ("DTXcode", "1600"), ("DTXcode", "unknown")):
            d = valid_info()
            d[key] = value
            self.assertTrue(archive_info_errors(d, BUNDLE, True))

    def test_landscape_not_portrait(self):
        d = valid_info()
        d["UISupportedInterfaceOrientations~ipad"] = ["UIInterfaceOrientationPortrait"]
        self.assertTrue(archive_info_errors(d, BUNDLE, True))

    def test_device_family(self):
        d = valid_info()
        d["UIDeviceFamily"] = [1]
        self.assertTrue(archive_info_errors(d, BUNDLE, True))

    def test_missing_launch_icon(self):
        for key in ("UILaunchStoryboardName", "CFBundleIcons"):
            d = valid_info()
            del d[key]
            self.assertTrue(archive_info_errors(d, BUNDLE, True))

    def test_malformed_metadata(self):
        self.assertTrue(archive_info_errors([], BUNDLE, True))
        d = valid_info()
        d["UISupportedInterfaceOrientations"] = [{}]
        self.assertTrue(archive_info_errors(d, BUNDLE, True))
        d = valid_info()
        d["CFBundleIcons"] = {"CFBundlePrimaryIcon": None}
        self.assertTrue(archive_info_errors(d, BUNDLE, True))

    def test_privacy_shape(self):
        self.assertEqual(privacy_errors({"NSPrivacyTracking": False, "NSPrivacyAccessedAPITypes": []}), [])
        self.assertTrue(privacy_errors({"NSPrivacyTracking": "no"}))
        self.assertTrue(privacy_errors({"NSPrivacyTracking": False, "NSPrivacyCollectedDataTypes": {}}))
        self.assertTrue(privacy_errors({"NSPrivacyTracking": False, "NSPrivacyAccessedAPITypes": [{"NSPrivacyAccessedAPIType": "synthetic", "NSPrivacyAccessedAPITypeReasons": []}]}))


class InventoryTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.content = self.root / "Content"
        self.manifest = self.content / "NeonApex/Data/imported_assets.json"
        self.manifest.parent.mkdir(parents=True)
        self.body = "/Game/NeonApex/Imported/cars/Body.Body"
        self.wheel = "/Game/NeonApex/Imported/cars/Wheel.Wheel"
        self.doc = {"schema": 2, "assets": {"body": {"path": self.body}, "wheel": {"path": self.wheel}},
                    "cars": {"vanta": {"body": self.body, "wheel_front": self.wheel}}}
        self.manifest.write_text(json.dumps(self.doc))
        self.required = gate.required_inventory(self.content)
        self.archive = self.root / "Nitro.xcarchive"
        self.app = self.archive / "Products/Applications/Nitro.app"
        self.app.mkdir(parents=True)
        self.exe = self.app / "Nitro"
        self.exe.write_bytes(b"test binary")
        self.dwarf = self.archive / "dSYMs/Nitro.app.dSYM/Contents/Resources/DWARF/Nitro"
        self.dwarf.parent.mkdir(parents=True)
        self.dwarf.write_bytes(b"test symbols")
        self.catalog = self.app / "Nitro.utoc"
        self.catalog.write_bytes(b"catalog")
        self.catalog.with_suffix(".ucas").write_bytes(b"chunks")
        self.listing = "\n".join(f'LogIoStore: Display: "../../../NeonApex/Content/{p}" offset: 42'
                                 for p in sorted(self.required))
        self.ids = ("UUID: AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE (arm64) Nitro\n"
                    "UUID: AAAAAAAA-BBBB-CCCC-DDDD-FFFFFFFFFFFF (arm64e) Nitro\n")
        self.symbols = self.ids
        self.sections = {arch: "__debug_info 57 (0.64%)\n__debug_line 91 (1.02%)" for arch in ("arm64", "arm64e")}

    def fake_tool(self, cmd, **kwargs):
        if cmd[0] == "/usr/bin/xcrun" and "--show-section-sizes" in cmd:
            self.assertEqual(cmd[1], "dwarfdump")
            self.assertEqual(cmd[-1], str(self.dwarf))
            out = self.sections[cmd[2].split("=")[1]]
        elif cmd[0] == "/usr/bin/xcrun":
            self.assertEqual(cmd[1:3], ["dwarfdump", "--uuid"])
            self.assertIn(cmd[-1], [str(self.exe), str(self.dwarf)])
            out = self.ids if cmd[-1] == str(self.exe) else self.symbols
        elif cmd[0] == "UnrealPak":
            self.assertEqual(cmd[1], str(self.catalog))
            self.assertIn("-List", cmd)
            out = self.listing
        else:
            self.assertEqual(cmd[0], "/usr/bin/codesign")
            out = plistlib.dumps({"get-task-allow": False})
        return subprocess.CompletedProcess(cmd, 0, out, b"")

    def test_source_inventory_and_empty_import(self):
        (self.content / "NeonApex/Imported").mkdir()
        for name in gate.CORE:
            path = self.content / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"core")
        self.assertIn("2 missing", gate.source_errors(self.content)[0])
        for name in self.required - gate.CORE:
            path = self.content / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"asset")
        self.assertEqual(gate.source_errors(self.content), [])
        body = self.content / "NeonApex/Imported/cars/Body.uasset"
        for bad in (b"", b"version https://git-lfs.github.com/spec/v1"):
            body.write_bytes(bad)
            self.assertIn("Body.uasset", gate.source_errors(self.content)[0])

    def test_partial_or_malformed_manifest(self):
        for path in ("../outside", "/Game/NeonApex/Imported/cars/Other.Other", None):
            self.doc["assets"]["body"]["path"] = path
            self.manifest.write_text(json.dumps(self.doc))
            with self.assertRaises(ValueError):
                gate.required_inventory(self.content)

    def test_archived_listing(self):
        with patch.object(subprocess, "run", side_effect=self.fake_tool):
            self.assertEqual(gate.cooked_errors([self.catalog], self.required, "UnrealPak"), [])
            self.listing = self.listing.replace("/cars/Body.uasset", "/other/Body.uasset")
            self.assertIn("Body.uasset", gate.cooked_errors([self.catalog], self.required, "UnrealPak")[0])
            self.listing = "unknown format"
            self.assertIn("5 missing", gate.cooked_errors([self.catalog], self.required, "UnrealPak")[0])

    def test_empty_container_or_failed_tool(self):
        failure = subprocess.CompletedProcess([], 1, self.listing)
        with patch.object(subprocess, "run", return_value=failure):
            self.assertIn("failed", gate.cooked_errors([self.catalog], self.required, "UnrealPak")[0])
            self.catalog.with_suffix(".ucas").write_bytes(b"")
            self.assertIn("empty", gate.cooked_errors([self.catalog], self.required, "UnrealPak")[0])

    def test_wrong_missing_and_partial_symbols(self):
        with patch.object(subprocess, "run", side_effect=self.fake_tool):
            self.assertEqual(gate.symbol_errors(self.archive, self.exe), [])
            for bad in ("", self.ids.splitlines()[0], self.ids.replace("AAAA", "1111"),
                        self.ids.replace("arm64e", "x86_64")):
                self.symbols = bad
                self.assertTrue(gate.symbol_errors(self.archive, self.exe))
            self.dwarf.rename(self.dwarf.with_name("AnotherBinary"))
            self.assertTrue(gate.symbol_errors(self.archive, self.exe))

    def test_matching_uuid_without_debug_data(self):
        with patch.object(subprocess, "run", side_effect=self.fake_tool):
            for bad in ("__debug_abbrev 1", "__debug_info 57", "__debug_line 91",
                        "__debug_line_str 67\n__debug_info 57", "__debug_info 0\n__debug_line 91"):
                self.sections["arm64e"] = bad
                self.assertIn("arm64e", gate.symbol_errors(self.archive, self.exe)[0])

    def test_distribution_checks_real_archive_paths(self):
        info = dict(valid_info(), CFBundleExecutable="Nitro")
        (self.app / "Info.plist").write_bytes(plistlib.dumps(info))
        (self.app / "Assets.car").write_bytes(b"art")
        (self.app / "PrivacyInfo.xcprivacy").write_bytes(plistlib.dumps({"NSPrivacyTracking": False}))
        with patch.object(gate, "CONTENT", self.content), patch.object(subprocess, "run", side_effect=self.fake_tool):
            self.assertEqual(gate.verify(self.archive, BUNDLE, True, "UnrealPak"), [])
            self.symbols = self.ids.replace("EEEE", "1111")
            self.listing = self.listing.replace("/Maps/Race.umap", "/Maps/Missing.umap")
            errors = gate.verify(self.archive, BUNDLE, True, "UnrealPak")
            self.assertTrue(any("UUID" in error for error in errors))
            self.assertTrue(any("Race.umap" in error for error in errors))


if __name__ == "__main__":
    unittest.main()
