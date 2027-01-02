#!/usr/bin/env bash
# Build, cook, stage, pak and archive a standalone Mac app into <repo>/Packaged/Mac.
#
# Usage: scripts/package_mac.sh [Development|Shipping|DebugGame|Test] [--prune] [extra BuildCookRun args...]
#        (default Development: logs and the console stay available for first builds)
#        --prune  after a successful archive, delete the cook and stage output (Game/Saved/Cooked/Mac and
#                 Game/Saved/StagedBuilds, about 3.5 GB); the archived app in Packaged/Mac is kept
# Env:   ENGINE=<UE root>        default "/Users/Shared/Epic Games/UE_5.9"
#        APEX_MAX_ACTIONS=<n>    parallel compile actions for UBT, default 6
#        APEX_ARCHIVE_DIR=<dir>  put the app somewhere else (a test build), default <repo>/Packaged
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/.." && pwd)"
UPROJECT="$REPO/Game/NeonApex.uproject"
ENGINE="${ENGINE:-/Users/Shared/Epic Games/UE_5.9}"
RUNUAT="$ENGINE/Engine/Build/BatchFiles/RunUAT.sh"
ARCHIVE_DIR="${APEX_ARCHIVE_DIR:-$REPO/Packaged}"
MAX_ACTIONS="${APEX_MAX_ACTIONS:-6}"

CONFIG="${CONFIG:-Development}"
if [[ $# -gt 0 && "$1" != -* ]]; then
  CONFIG="$1"
  shift
fi
PRUNE=0
UAT_ARGS=()
for arg in "$@"; do
  if [[ "$arg" == "--prune" ]]; then
    PRUNE=1
  else
    UAT_ARGS+=("$arg")
  fi
done
case "$CONFIG" in
  Development|Shipping|DebugGame|Test) ;;
  *) echo "error: config must be Development, Shipping, DebugGame or Test (got '$CONFIG')" >&2; exit 2 ;;
esac

if [[ ! -x "$RUNUAT" ]]; then
  echo "error: $RUNUAT not found. Install Unreal Engine 5.9 or set ENGINE=/path/to/UE_5.9" >&2
  exit 1
fi
if [[ ! -f "$REPO/Game/Content/NeonApex/Materials/M_Apex_Paint.uasset" ]]; then
  echo "warning: generated materials are missing; the game will run with fallback materials." >&2
  echo "         Run scripts/setup_content.sh first for the real look." >&2
fi

echo "==> Packaging NeonApex ($CONFIG) -> $ARCHIVE_DIR/Mac"
# UAT builds the editor too if it is out of date, because cooking needs it.
"$RUNUAT" BuildCookRun \
  -project="$UPROJECT" \
  -target=NeonApex \
  -platform=Mac \
  -clientconfig="$CONFIG" \
  -build -cook -stage -pak -iostore -compressed \
  -archive -archivedirectory="$ARCHIVE_DIR" \
  -ubtargs="-MaxParallelActions=$MAX_ACTIONS" \
  -AdditionalCookerOptions="-traceautostart=0 -notraceserver" \
  -nop4 -utf8output -unattended \
  ${UAT_ARGS[@]+"${UAT_ARGS[@]}"}

# UE 5.9 on Mac (Xcode-built targets) archives Game/Binaries/Mac/NeonApex.app, which holds only the executable:
# the cooked content (Contents/UE/...) is synced into the staged copy, Game/Saved/StagedBuilds/Mac/NeonApex.app.
# The archive step also copies over an existing Packaged app without deleting its old files, so an earlier
# build's paks would survive. Always replace the archived app with the complete staged app.
STAGED_APP="$REPO/Game/Saved/StagedBuilds/Mac/NeonApex.app"
ARCHIVED_APP="$ARCHIVE_DIR/Mac/NeonApex.app"
if [[ "$CONFIG" != Development ]]; then
  # Other configurations carry their name (NeonApex-Mac-Shipping.app). The packaged app is always NeonApex.app.
  STAGED_APP="$REPO/Game/Saved/StagedBuilds/Mac/NeonApex-Mac-$CONFIG.app"
  rm -rf "$ARCHIVE_DIR/Mac/NeonApex-Mac-$CONFIG.app"
fi
if [[ -d "$STAGED_APP/Contents/UE" ]]; then
  echo "==> Copying the staged app (with its cooked content) to $ARCHIVED_APP"
  rm -rf "$ARCHIVED_APP"
  mkdir -p "$ARCHIVE_DIR/Mac"
  ditto "$STAGED_APP" "$ARCHIVED_APP"
else
  echo "warning: no staged app with cooked content at $STAGED_APP; the archived app may be incomplete" >&2
fi

# Opt the app out of App Nap. With its window in the background or covered, macOS naps the app after about 20 s
# and coalesces its timers: the frame limiter's short sleeps (FrameRateLimit=60 in DefaultGameUserSettings.ini)
# then last ~100 ms, and the game drops from 60 to 15-19 fps while game, render and GPU times stay low.
# UE only holds an App Nap opt-out while cooking, so set LSAppNapIsDisabled in the bundle and re-sign it with
# its existing identity, identifier, entitlements and flags (editing Info.plist invalidates the signature, and
# a sandboxed app with a broken signature does not launch).
# (Bluetooth and USB are added to the entitlements below, for gamepads.) Two more keys the engine's template gets wrong for a game on a Retina Mac:
#   NSHighResolutionCapable  the template says NO: macOS then gives the app a screen of points (1496x967 instead of
#                            2992x1934) and enlarges the finished picture two times, HUD and menus included.
#   GCSupportsGameMode       in full screen macOS turns on Game Mode: the game goes first on the processor and the GPU.
if [[ -f "$ARCHIVED_APP/Contents/Info.plist" ]]; then
  echo "==> Retina picture, Game Mode, no App Nap in $ARCHIVED_APP"
  plutil -replace LSAppNapIsDisabled -bool YES "$ARCHIVED_APP/Contents/Info.plist"
  plutil -replace NSHighResolutionCapable -bool YES "$ARCHIVED_APP/Contents/Info.plist"
  plutil -replace GCSupportsGameMode -bool YES "$ARCHIVED_APP/Contents/Info.plist"
  # An ad hoc or unsigned app has no Authority line (codesign -dvv fails on an unsigned one): sign ad hoc ("-").
  SIGN_ID="$(codesign -dvv "$ARCHIVED_APP" 2>&1 | sed -n 's/^Authority=//p' | head -1 || true)"
  # The engine's sandbox entitlements leave out Bluetooth and USB: macOS then hides every gamepad from the game.
  ENTITLEMENTS="$(mktemp -t nitro_rift_entitlements)"
  codesign -d --entitlements - --xml "$ARCHIVED_APP" > "$ENTITLEMENTS" 2>/dev/null || true
  [[ -s "$ENTITLEMENTS" ]] || plutil -create xml1 "$ENTITLEMENTS"
  for KEY in com.apple.security.network.client com.apple.security.device.bluetooth com.apple.security.device.usb; do
    /usr/libexec/PlistBuddy -c "Delete :$KEY" "$ENTITLEMENTS" >/dev/null 2>&1 || true
    /usr/libexec/PlistBuddy -c "Add :$KEY bool true" "$ENTITLEMENTS"
  done
  codesign --force --sign "${SIGN_ID:--}" --entitlements "$ENTITLEMENTS" --preserve-metadata=identifier,flags,runtime "$ARCHIVED_APP"
  rm -f "$ENTITLEMENTS"
  codesign --verify --strict "$ARCHIVED_APP"
fi

APP="$(find "$ARCHIVE_DIR" -maxdepth 3 -name '*.app' -type d -print -quit 2>/dev/null || true)"
if [[ -n "$APP" ]]; then
  if [[ ! -d "$APP/Contents/UE" ]]; then
    echo "error: $APP has no cooked content (Contents/UE missing); it will not run" >&2
    exit 1
  fi
  if [[ $PRUNE -eq 1 ]]; then
    echo "==> Pruning cook and stage output"
    rm -rf "$REPO/Game/Saved/StagedBuilds" "$REPO/Game/Saved/Cooked/Mac"
  fi
  echo "==> Packaged: $APP ($(du -sh "$APP" | cut -f1))"
  echo "    Run it with scripts/run_game.sh"
else
  echo "warning: UAT finished but no .app was found under $ARCHIVE_DIR" >&2
fi
