#!/usr/bin/env python3
"""Synthetic Info.plist and privacy contract checks. No genuine signing or Apple account access."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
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


if __name__ == "__main__":
    unittest.main()
