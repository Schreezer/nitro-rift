#!/usr/bin/env bash
# Package a local iOS build only. No upload, App Store submission, device deploy or account operations.
# Usage: scripts/package_ios.sh [Development|Shipping] [--check] [--distribution]
# On Mac, ENGINE=/path/to/UE_5.9, APEX_ARCHIVE_DIR=<parent>, APEX_MAX_ACTIONS=<1..64>.
# Distribution archives require pre-existing local signing setup and explicit APEX_IOS_RELEASE_REVIEWED=1.
set -euo pipefail
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ENGINE="${ENGINE:-/Users/Shared/Epic Games/UE_5.9}"
UPROJECT="$REPO/Game/NeonApex.uproject"
RUNUAT="$ENGINE/Engine/Build/BatchFiles/RunUAT.sh"
MAX_ACTIONS="${APEX_MAX_ACTIONS:-6}"
ARCHIVE_PARENT="${APEX_ARCHIVE_DIR:-$REPO/Packaged/IOS}"
CONFIG=Development
CHECK=0
DISTRIBUTION=0

usage() {
  printf '%s\n' "Usage: $0 [Development|Shipping] [--check] [--distribution]" \
    "  --check: read-only local prerequisites (no build/archive)." \
    "  --distribution: Shipping only; create a local Xcode distribution archive, never upload." \
    "  Before distribution, reconcile local iOS branch/ASC bundle ID, sign setup and artwork/privacy checks."
}
fail() { printf 'error: %s\n' "$*" >&2; exit 1; }
if [[ $# -gt 0 && "$1" != -* ]]; then CONFIG="$1"; shift; fi
case "$CONFIG" in Development|Shipping) ;; *) fail "expected Development or Shipping";; esac
for arg in "$@"; do
  case "$arg" in
    --check) CHECK=1;;
    --distribution) DISTRIBUTION=1;;
    -h|--help) usage; exit 0;;
    *) fail "unknown option: $arg (deploy/upload and arbitrary UAT arguments are not accepted)";;
  esac
done
[[ $DISTRIBUTION -eq 0 || "$CONFIG" == Shipping ]] || fail "--distribution requires Shipping"
[[ "$MAX_ACTIONS" =~ ^[1-9][0-9]*$ ]] && (( MAX_ACTIONS <= 64 )) || fail "APEX_MAX_ACTIONS must be 1..64"
[[ "$(uname -s)" == Darwin ]] || fail "iOS C++ packaging requires macOS, Unreal iOS support and Xcode"
[[ -x "$RUNUAT" ]] || fail "UE RunUAT.sh missing; install Unreal 5.9 with iOS platform support or set ENGINE"
command -v xcodebuild >/dev/null || fail "Xcode is not selected"
XCODE="$(xcodebuild -version | awk 'NR==1 {print $2}')"
SDK="$(xcrun --sdk iphoneos --show-sdk-version)" || fail "iPhoneOS SDK missing"
[[ "${XCODE%%.*}" =~ ^[0-9]+$ && "${SDK%%.*}" =~ ^[0-9]+$ ]] || fail "cannot parse Xcode/iOS SDK versions"
(( ${XCODE%%.*} >= 26 && ${SDK%%.*} >= 26 )) || fail "App Store uploads require Xcode 26+ and iOS 26+ SDK"
command -v python3 >/dev/null || fail "python3 is required for the archive gate"
[[ -f "$UPROJECT" ]] || fail "missing Unreal project"
[[ -f "$REPO/Game/Content/Maps/MainMenu.umap" && -f "$REPO/Game/Content/Maps/Race.umap" ]] || fail "required maps are missing"
[[ -f "$REPO/Game/Content/NeonApex/Materials/M_Apex_Paint.uasset" ]] || fail "generated materials missing (see setup_content.sh)"
[[ -d "$REPO/Game/Content/NeonApex/Imported" && -s "$REPO/Game/Content/NeonApex/Data/imported_assets.json" ]] || fail "import the matching NitroRift-ImportedArt.zip; no fallback-car release"
if ! python3 - "$UPROJECT" <<'PY'
import json, sys
p=json.load(open(sys.argv[1]))
assert "IOS" in p.get("TargetPlatforms", []), "missing IOS target"
PY
then fail "project does not declare IOS"; fi
EXPECTED_BUNDLE="$(awk -F= '/^\[\/Script\/IOSRuntimeSettings\.IOSRuntimeSettings\]/{active=1;next} /^\[/{active=0} active&&$1=="BundleIdentifier"{print $2}' "$REPO/Game/Config/DefaultEngine.ini")"
[[ -n "$EXPECTED_BUNDLE" ]] || fail "iOS identity not configured"
if [[ -n "${APEX_IOS_EXPECTED_BUNDLE_ID:-}" && "$EXPECTED_BUNDLE" != "$APEX_IOS_EXPECTED_BUNDLE_ID" ]]; then
  fail "source bundle identity differs from expected existing record; reconcile the local branch before building"
fi
if (( DISTRIBUTION )); then
  if ! python3 - "$UPROJECT" <<'PY'
import json, sys
p=json.load(open(sys.argv[1]))
assert p.get("DisableEnginePluginsByDefault") is True, "distribution needs a throwaway worktree with the release plugin trim applied"
allowed={"EnhancedInput", "ProceduralMeshComponent", "Niagara", "TextureFormatOodle", "PlatformCrypto", "ACLPlugin"}
for plugin in p.get("Plugins", []):
    if plugin.get("Enabled") and plugin.get("TargetAllowList") != ["Editor"]:
        assert plugin.get("Name") in allowed, "unexpected runtime plugin: " + str(plugin.get("Name"))
PY
  then fail "run scripts/trim_plugins.py on an isolated release checkout, not your editor worktree"; fi
  [[ "${APEX_IOS_RELEASE_REVIEWED:-0}" == 1 ]] || fail "review release gates in docs/IOS_RELEASE.md before setting APEX_IOS_RELEASE_REVIEWED=1"
  [[ "${APEX_IOS_EXPECTED_BUNDLE_ID:-}" == "$EXPECTED_BUNDLE" ]] || fail "supply the verified existing ASC bundle ID as APEX_IOS_EXPECTED_BUNDLE_ID"
  ICON="${APEX_IOS_MARKETING_ICON:-$REPO/Game/Build/IOS/Resources/Graphics/Icon1024.png}"
  [[ -f "$ICON" ]] || fail "owner-approved marketing icon missing; import via UE iOS Project Settings"
  INFO="$(sips -g format -g pixelWidth -g pixelHeight -g hasAlpha "$ICON")"
  grep -q 'format: png$' <<<"$INFO" && grep -q 'pixelWidth: 1024$' <<<"$INFO" && grep -q 'pixelHeight: 1024$' <<<"$INFO" && grep -qi 'hasAlpha: no$' <<<"$INFO" \
    || fail "marketing icon must be 1024x1024 opaque PNG (also verify in the Xcode asset catalog)"
fi
printf 'Preflight passed: UE root %s; local Xcode %s; iPhoneOS SDK %s; expected public app ID %s\n' "$ENGINE" "$XCODE" "$SDK" "$EXPECTED_BUNDLE"
if (( CHECK )); then exit 0; fi

# Fresh per-run archive destination prevents accidentally accepting a previous IPA or .xcarchive.
STAMP="$(date -u +%Y%m%dT%H%M%SZ)-$$"
ARCHIVE_DIR="$ARCHIVE_PARENT/$CONFIG-$STAMP"
mkdir -p "$ARCHIVE_DIR"
ARGS=(
  BuildCookRun "-project=$UPROJECT" -target=NeonApex -platform=IOS "-clientconfig=$CONFIG"
  -build -cook -stage -pak -iostore -compressed -package -archive "-archivedirectory=$ARCHIVE_DIR"
  "-ubtargs=-MaxParallelActions=$MAX_ACTIONS" -nop4 -utf8output -unattended
)
(( DISTRIBUTION == 0 )) || ARGS+=(-distribution)
"$RUNUAT" "${ARGS[@]}"
if (( DISTRIBUTION )); then
  ARCHIVE="$(find "$ARCHIVE_DIR" -type d -name '*.xcarchive' -prune -print -quit)"
  [[ -n "$ARCHIVE" ]] || fail "UAT returned success but no new .xcarchive in this run's destination; check Xcode Organizer and validate the exact archive manually"
  python3 "$REPO/scripts/verify_ios_archive.py" "$ARCHIVE" --bundle-id "$EXPECTED_BUNDLE" --distribution
  printf 'Local distribution archive candidate: %s\n' "$ARCHIVE"
  printf 'No upload occurred; Organizer validation / TestFlight / physical-device gates remain.\n'
else
  ARTIFACT="$(find "$ARCHIVE_DIR" \( -type d -name '*.xcarchive' -o -type d -name '*.app' -o -type f -name '*.ipa' \) -print -quit)"
  [[ -n "$ARTIFACT" ]] || fail "no package artifact in this run's destination; check the UAT staging log"
  printf 'Local development package: %s\n' "$ARTIFACT"
fi
