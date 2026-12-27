#!/usr/bin/env python3
"""Read-only check of a local Unreal iOS .xcarchive, not an App Store validation or upload."""
import argparse
import plistlib
import re
import subprocess
from pathlib import Path

LANDSCAPE = {"UIInterfaceOrientationLandscapeLeft", "UIInterfaceOrientationLandscapeRight"}


def major(version):
    match = re.match(r"^(\d+)(?:\.|$)", str(version))
    return int(match.group(1)) if match else -1


def archive_info_errors(info, bundle_id, distribution=False):
    if not isinstance(info, dict):
        return ["app Info.plist is not a dictionary"]
    errors = []
    if info.get("CFBundleIdentifier") != bundle_id:
        errors.append("bundle identifier differs from the verified existing app ID")
    if not re.fullmatch(r"\d+(?:\.\d+){0,2}", str(info.get("CFBundleShortVersionString", ""))):
        errors.append("invalid marketing version")
    if not re.fullmatch(r"\d+(?:\.\d+){0,2}", str(info.get("CFBundleVersion", ""))):
        errors.append("invalid build number")
    if info.get("CFBundlePackageType") != "APPL":
        errors.append("not an application bundle")
    families = info.get("UIDeviceFamily", [])
    if not isinstance(families, list) or any(not isinstance(v, int) for v in families) or set(families) != {1, 2}:
        errors.append("expected both iPhone and iPad device families; reconcile intended support")
    for key in ("UISupportedInterfaceOrientations", "UISupportedInterfaceOrientations~ipad"):
        # An iPad bundle may inherit the base key; do not require an unnecessary duplicate.
        value = info.get(key, info.get("UISupportedInterfaceOrientations", []))
        if not isinstance(value, list) or any(not isinstance(v, str) for v in value) or set(value) != LANDSCAPE:
            errors.append(f"{key} is not restricted to both landscape orientations")
    if not info.get("UILaunchStoryboardName") and not info.get("UILaunchScreen"):
        errors.append("no launch storyboard or launch configuration")
    if distribution:
        sdk = str(info.get("DTSDKName", ""))
        if not sdk.startswith("iphoneos") or major(sdk[len("iphoneos"):]) < 26:
            errors.append("distribution app was not built with the iOS 26+ device SDK")
        try:
            xcode_ok = int(info.get("DTXcode", 0)) >= 2600
        except (TypeError, ValueError):
            xcode_ok = False
        if not xcode_ok:
            errors.append("distribution app was not built with Xcode 26+")
        if major(info.get("MinimumOSVersion")) < 15:
            errors.append("minimum deployment version missing or below UE's supported iOS floor")
        icons = info.get("CFBundleIcons", {})
        primary = icons.get("CFBundlePrimaryIcon", {}) if isinstance(icons, dict) else {}
        if not isinstance(primary, dict):
            primary = {}
        if not info.get("CFBundleIconName") and not primary.get("CFBundleIconName") and not primary.get("CFBundleIconFiles"):
            errors.append("no declared app icon in compiled Info.plist")
    return errors


def privacy_errors(manifest):
    errors = []
    if not isinstance(manifest, dict):
        return ["privacy manifest is not a dictionary"]
    # This gate verifies structure, never invents why an SDK uses an API or asserts no collection.
    if not isinstance(manifest.get("NSPrivacyTracking"), bool):
        errors.append("privacy manifest must specify tracking status")
    for item in ("NSPrivacyTrackingDomains", "NSPrivacyCollectedDataTypes", "NSPrivacyAccessedAPITypes"):
        if item in manifest and not isinstance(manifest[item], list):
            errors.append(f"{item} must be an array")
    rows = manifest.get("NSPrivacyAccessedAPITypes", [])
    if isinstance(rows, list):
        for row in rows:
            if not isinstance(row, dict) or not row.get("NSPrivacyAccessedAPIType") or not isinstance(row.get("NSPrivacyAccessedAPITypeReasons"), list) or not row.get("NSPrivacyAccessedAPITypeReasons") or any(not isinstance(reason, str) or not reason for reason in row["NSPrivacyAccessedAPITypeReasons"]):
                errors.append("required-reason API entry lacks a category or declared reason")
    return errors


def verify(archive, bundle_id, distribution):
    errors = []
    apps = list((archive / "Products/Applications").glob("*.app"))
    if len(apps) != 1:
        return ["expected exactly one app in the Xcode archive Products/Applications"]
    app = apps[0]
    try:
        info = plistlib.loads((app / "Info.plist").read_bytes())
        errors.extend(archive_info_errors(info, bundle_id, distribution))
    except (OSError, plistlib.InvalidFileException, ValueError):
        return ["unreadable app Info.plist"]
    if not isinstance(info, dict):
        return errors
    exe = app / str(info.get("CFBundleExecutable", ""))
    if not exe.is_file() or not exe.stat().st_size:
        errors.append("app executable missing")
    # IoStore containers must reach the actual app, not merely an external staged cook directory.
    catalogs = [p for p in app.rglob("*.utoc") if p.is_file() and p.stat().st_size]
    if not any(p.with_suffix(".ucas").is_file() and p.with_suffix(".ucas").stat().st_size for p in catalogs):
        errors.append("missing a cooked IoStore .utoc/.ucas pair in the app bundle")
    if distribution:
        if not any(app.rglob("Assets.car")):
            errors.append("compiled app asset catalog is missing")
        privacy = app / "PrivacyInfo.xcprivacy"
        try:
            errors.extend(privacy_errors(plistlib.loads(privacy.read_bytes())))
        except (OSError, plistlib.InvalidFileException, ValueError):
            errors.append("root app privacy manifest missing or unreadable; review actual UE/SDK privacy report")
        if not list((archive / "dSYMs").glob("*.dSYM")):
            errors.append("distribution archive does not contain crash symbol dSYM")
    # Verify actual signature locally. Never print key/certificate metadata or entitlements.
    try:
        signed = subprocess.run(["/usr/bin/codesign", "--verify", "--deep", "--strict", str(app)],
                                capture_output=True, check=False)
        if signed.returncode:
            errors.append("codesign verification failed")
        if distribution:
            ent = subprocess.run(["/usr/bin/codesign", "-d", "--entitlements", ":-", str(app)],
                                 capture_output=True, check=False)
            if ent.returncode:
                errors.append("could not verify distribution entitlements")
            else:
                try:
                    if plistlib.loads(ent.stdout).get("get-task-allow", False):
                        errors.append("debugger entitlement get-task-allow is enabled on distribution candidate")
                except (plistlib.InvalidFileException, ValueError):
                    errors.append("distribution entitlements unreadable")
    except OSError:
        errors.append("Apple codesign unavailable: native verification required")
    return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--bundle-id", required=True)
    parser.add_argument("--distribution", action="store_true")
    args = parser.parse_args()
    errors = verify(args.archive, args.bundle_id, args.distribution)
    if errors:
        for error in errors:
            print(f"FAIL: {error}")
        return 1
    print("Local archive checks passed. Xcode Organizer, current privacy report, physical-device tests and ASC validation remain.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
