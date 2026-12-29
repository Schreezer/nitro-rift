#!/usr/bin/env bash
# Open the project in Unreal Editor (builds the editor module first if it is missing).
#
# Usage: scripts/run_editor.sh [--wait] [editor args...]
#   --wait  run the editor in this terminal and wait for it to quit (log to stdout)
# Env:   ENGINE=<UE root>  default "/Users/Shared/Epic Games/UE_5.9"
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/.." && pwd)"
PROJECT_DIR="$REPO/Game"
UPROJECT="$PROJECT_DIR/NeonApex.uproject"
ENGINE="${ENGINE:-/Users/Shared/Epic Games/UE_5.9}"
EDITOR_APP="$ENGINE/Engine/Binaries/Mac/UnrealEditor.app"

WAIT=0
if [[ "${1:-}" == "--wait" ]]; then
  WAIT=1
  shift
fi

if [[ ! -d "$EDITOR_APP" ]]; then
  echo "error: $EDITOR_APP not found. Install Unreal Engine 5.9 or set ENGINE=/path/to/UE_5.9" >&2
  exit 1
fi

if ! compgen -G "$PROJECT_DIR/Binaries/Mac/UnrealEditor-NeonApex*.dylib" > /dev/null; then
  echo "==> Editor module not built yet; running build_editor.sh first"
  "$SCRIPT_DIR/build_editor.sh"
fi
if [[ ! -f "$PROJECT_DIR/Content/NeonApex/Materials/M_Apex_Paint.uasset" ]]; then
  echo "note: generated materials are missing. Run scripts/setup_content.sh for the real look," >&2
  echo "      or Tools > Execute Python Script > Game/Content/Python/apex_setup.py inside the editor." >&2
fi

# Unreal records every session to ~/UnrealEngine/UnrealTrace by itself. Off unless a trace is asked for with -trace=<channels>.
if [[ "$*" != *-trace=* ]]; then
  set -- "$@" -traceautostart=0 -notraceserver
fi

if [[ $WAIT -eq 1 ]]; then
  exec "$EDITOR_APP/Contents/MacOS/UnrealEditor" "$UPROJECT" "$@"
fi
echo "==> Opening $UPROJECT"
open -a "$EDITOR_APP" --args "$UPROJECT" "$@"
