#!/usr/bin/env bash
# Build the NeonApexEditor target (the editor module the project needs before it can open).
#
# Usage: scripts/build_editor.sh [Development|DebugGame] [extra UBT args...]
# Env:   ENGINE=<UE root>          default "/Users/Shared/Epic Games/UE_5.9"
#        APEX_MAX_ACTIONS=<n>      parallel compile actions, default 6 (keeps a shared Mac responsive)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/.." && pwd)"
UPROJECT="$REPO/Game/NeonApex.uproject"
ENGINE="${ENGINE:-/Users/Shared/Epic Games/UE_5.9}"
BUILD_SH="$ENGINE/Engine/Build/BatchFiles/Mac/Build.sh"
MAX_ACTIONS="${APEX_MAX_ACTIONS:-6}"

CONFIG="Development"
if [[ $# -gt 0 && "$1" != -* ]]; then
  CONFIG="$1"
  shift
fi
case "$CONFIG" in
  Development|DebugGame) ;;
  *) echo "error: editor config must be Development or DebugGame (got '$CONFIG')" >&2; exit 2 ;;
esac

if [[ ! -x "$BUILD_SH" ]]; then
  echo "error: $BUILD_SH not found." >&2
  echo "       Install Unreal Engine 5.9 or point ENGINE at it, e.g. ENGINE=\"/path/to/UE_5.9\" $0" >&2
  exit 1
fi
if [[ ! -f "$UPROJECT" ]]; then
  echo "error: project not found at $UPROJECT" >&2
  exit 1
fi

echo "==> Building NeonApexEditor ($CONFIG, max $MAX_ACTIONS parallel actions)"
echo "    engine:  $ENGINE"
echo "    project: $UPROJECT"
"$BUILD_SH" NeonApexEditor Mac "$CONFIG" \
  -project="$UPROJECT" \
  -waitmutex \
  -MaxParallelActions="$MAX_ACTIONS" \
  "$@"
echo "==> Editor build done: $REPO/Game/Binaries/Mac"
