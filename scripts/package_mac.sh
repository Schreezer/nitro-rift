#!/usr/bin/env bash
# Build, cook, stage, pak and archive a standalone Mac app into <repo>/Packaged/Mac.
#
# Usage: scripts/package_mac.sh [Development|Shipping|DebugGame|Test] [extra BuildCookRun args...]
#        (default Development: logs and the console stay available for first builds)
# Env:   ENGINE=<UE root>        default "/Users/Shared/Epic Games/UE_5.9"
#        APEX_MAX_ACTIONS=<n>    parallel compile actions for UBT, default 6
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/.." && pwd)"
UPROJECT="$REPO/Game/NeonApex.uproject"
ENGINE="${ENGINE:-/Users/Shared/Epic Games/UE_5.9}"
RUNUAT="$ENGINE/Engine/Build/BatchFiles/RunUAT.sh"
ARCHIVE_DIR="$REPO/Packaged"
MAX_ACTIONS="${APEX_MAX_ACTIONS:-6}"

CONFIG="${CONFIG:-Development}"
if [[ $# -gt 0 && "$1" != -* ]]; then
  CONFIG="$1"
  shift
fi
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
  -nop4 -utf8output -unattended \
  "$@"

APP="$(find "$ARCHIVE_DIR" -maxdepth 3 -name '*.app' -type d -print -quit 2>/dev/null || true)"
if [[ -n "$APP" ]]; then
  echo "==> Packaged: $APP"
  echo "    Run it with scripts/run_game.sh"
else
  echo "warning: UAT finished but no .app was found under $ARCHIVE_DIR" >&2
fi
