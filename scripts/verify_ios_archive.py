#!/usr/bin/env python3
"""Read-only check of a local Unreal iOS .xcarchive, not an App Store validation or upload."""
import argparse
import json
import os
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


CONTENT = Path(__file__).resolve().parents[1] / "Game/Content"
CORE = {"Maps/MainMenu.umap", "Maps/Race.umap", "NeonApex/Materials/M_Apex_Paint.uasset"}


def required_inventory(content):
    """Content-relative source filenames, also used to audit the packaged IoStore."""
    manifest = json.loads((content / "NeonApex/Data/imported_assets.json").read_text(encoding="utf-8-sig"))
    if not isinstance(manifest, dict) or manifest.get("schema") != 2:
        raise ValueError("invalid imported art schema")
    assets, cars = manifest.get("assets"), manifest.get("cars")
    if not isinstance(assets, dict) or not assets or not isinstance(cars, dict) or not cars:
        raise ValueError("empty imported asset or car manifest")
    packages = set(CORE)
    paths = set()
    for key, asset in assets.items():
        path = asset.get("path") if isinstance(asset, dict) else None
        if not isinstance(path, str) or not re.fullmatch(r"/Game/NeonApex/Imported/(?:\w+/)*(\w+)\.\1", path):
            raise ValueError(f"invalid imported package path for {key}")
        paths.add(path)
        packages.add(path[len("/Game/"):].split(".")[0] + ".uasset")
    for name, car in cars.items():
        if not isinstance(car, dict) or not car.get("body") or not car.get("wheel_front"):
            raise ValueError(f"missing body or wheel mapping for {name}")
        for field in ("body", "wheel_front", "wheel_front_r", "wheel_rear", "wheel_rear_r"):
            value = car.get(field)
            if value is not None and (not isinstance(value, str) or value not in paths):
                raise ValueError(f"unknown {field} package for {name}")
    return packages


def missing_errors(label, missing):
    if not missing:
        return []
    return [f"{label}: {len(missing)} missing or invalid, including " + ", ".join(sorted(missing)[:4])]


def source_errors(content):
    missing = []
    for relative in required_inventory(content):
        path = content / relative
        if not path.is_file() or not path.stat().st_size:
            missing.append(relative)
            continue
        with path.open("rb") as stream:
            if stream.read(48).startswith(b"version https://git-lfs.github.com/spec/"):
                missing.append(relative)
    return missing_errors("source packages", missing)


# Check package entries in the actual .app. Never trust a prior staging report
# or a matching basename elsewhere. Unknown tool output fails closed.
PACKAGE = re.compile(r"""(?:^|["'\s,])(?:\.\./\.\./\.\./NeonApex/Content/|/Game/|NeonApex/Content/)([\w/]+\.(?:uasset|umap))(?=$|["'\s,])""", re.I)


def cooked_errors(catalogs, required, unrealpak):
    found = set()
    errors = []
    for catalog in catalogs:
        data = catalog.with_suffix(".ucas")
        if not catalog.stat().st_size or not data.is_file() or not data.stat().st_size:
            errors.append(f"missing or empty IoStore pair for {catalog.name}")
            continue
        if catalog.stem.lower() == "global":
            continue
        result = subprocess.run([str(unrealpak), str(catalog), "-List", "-unattended", "-stdout"],
                                text=True, capture_output=True, check=False)
        if result.returncode:
            errors.append(f"UnrealPak failed to list {catalog.name}")
            continue
        for line in result.stdout.splitlines():
            for match in PACKAGE.finditer(line.replace("\\", "/")):
                found.add(match.group(1).casefold())
    missing = [path for path in required if path.casefold() not in found]
    return errors + missing_errors("archived IoStore packages (check UnrealPak listing format)", missing)


def binary_uuids(binary):
    result = subprocess.run(["/usr/bin/xcrun", "dwarfdump", "--uuid", str(binary)],
                            text=True, capture_output=True, check=False)
    if result.returncode:
        return set()
    pattern = r"^UUID:\s+([a-f0-9]{8}-(?:[a-f0-9]{4}-){3}[a-f0-9]{12})\s+\(([^)]+)\)"
    return {(arch, uuid.lower()) for uuid, arch in re.findall(pattern, result.stdout, re.I | re.M)}


def has_debug_sections(dwarf, arch):
    # dsymutil can emit a UUID-matching shell when the linked objects have
    # disappeared. Inspect section sizes per slice without dumping the full game.
    result = subprocess.run(["/usr/bin/xcrun", "dwarfdump", "--arch=" + arch,
                             "--show-section-sizes", str(dwarf)],
                            text=True, capture_output=True, check=False)
    if result.returncode:
        return False
    sections = set(re.findall(r"^\s*(__debug_info|__debug_line)\s+[1-9]\d*\b",
                              result.stdout, re.M))
    return sections == {"__debug_info", "__debug_line"}


def symbol_errors(archive, exe):
    expected = binary_uuids(exe)
    if not expected:
        return ["no readable UUIDs for the app executable"]
    incomplete = set()
    for folder in (archive / "dSYMs").glob("*.dSYM"):
        dwarf = folder / "Contents/Resources/DWARF" / exe.name
        if dwarf.is_file() and dwarf.stat().st_size and expected == binary_uuids(dwarf):
            missing = {arch for arch, _ in expected if not has_debug_sections(dwarf, arch)}
            if not missing:
                return []
            incomplete.update(missing)
    if incomplete:
        return ["matching app dSYM lacks readable debug info or line data for " + ", ".join(sorted(incomplete))]
    return ["no app dSYM matches executable UUIDs for every architecture"]


def verify(archive, bundle_id, distribution, unrealpak=None):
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
    name = info.get("CFBundleExecutable")
    if not isinstance(name, str) or not name or Path(name).name != name or name == "..":
        return errors + ["invalid app executable name"]
    exe = app / name
    if not exe.is_file() or not exe.stat().st_size:
        errors.append("app executable missing")
    # IoStore containers must reach the actual app, not merely an external staged cook directory.
    catalogs = [p for p in app.rglob("*.utoc") if p.is_file()]
    if not catalogs:
        errors.append("no IoStore catalogs in the app bundle")
    else:
        try:
            engine = Path(os.environ.get("ENGINE", "/Users/Shared/Epic Games/UE_5.9"))
            tool = unrealpak or engine / "Engine/Binaries/Mac/UnrealPak"
            errors.extend(cooked_errors(catalogs, required_inventory(CONTENT), tool))
        except (OSError, ValueError) as exc:
            errors.append(f"could not verify cooked inventory: {exc}")
    if distribution:
        if not any(app.rglob("Assets.car")):
            errors.append("compiled app asset catalog is missing")
        privacy = app / "PrivacyInfo.xcprivacy"
        try:
            errors.extend(privacy_errors(plistlib.loads(privacy.read_bytes())))
        except (OSError, plistlib.InvalidFileException, ValueError):
            errors.append("root app privacy manifest missing or unreadable; review actual UE/SDK privacy report")
        try:
            errors.extend(symbol_errors(archive, exe))
        except OSError as exc:
            errors.append(f"could not verify dSYM UUIDs: {exc}")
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
    parser.add_argument("archive", type=Path, nargs="?")
    parser.add_argument("--check-source", action="store_true", help="check local content before cooking")
    parser.add_argument("--unrealpak", type=Path, help="UnrealPak from the exact cooking engine")
    parser.add_argument("--bundle-id")
    parser.add_argument("--distribution", action="store_true")
    args = parser.parse_args()
    if args.check_source:
        if args.archive or args.bundle_id or args.distribution or args.unrealpak:
            parser.error("--check-source is a separate preflight")
        try:
            errors = source_errors(CONTENT)
        except (OSError, ValueError) as exc:
            errors = [f"could not verify source inventory: {exc}"]
    else:
        if not args.archive or not args.bundle_id:
            parser.error("archive and --bundle-id are required")
        errors = verify(args.archive.resolve(), args.bundle_id, args.distribution, args.unrealpak)
    if errors:
        for error in errors:
            print(f"FAIL: {error}")
        return 1
    if args.check_source:
        print("Source package inventory passed.")
        return 0
    print("Local archive checks passed. Xcode Organizer, current privacy report, physical-device tests and ASC validation remain.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
