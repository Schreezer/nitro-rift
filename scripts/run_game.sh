#!/usr/bin/env bash
# Launch the packaged game from <repo>/Packaged.
#
# Usage: scripts/run_game.sh [--log] [game args...]
#   --log   run the binary in this terminal (log output visible; not available in Shipping builds)
#   e.g.    scripts/run_game.sh -windowed -ResX=1600 -ResY=900
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/.." && pwd)"
ARCHIVE_DIR="$REPO/Packaged"

FOREGROUND=0
if [[ "${1:-}" == "--log" ]]; then
  FOREGROUND=1
  shift
fi

APP=""
for candidate in "$ARCHIVE_DIR"/Mac/NeonApex.app "$ARCHIVE_DIR"/Mac/NeonApex*.app "$ARCHIVE_DIR"/*/NeonApex*.app "$ARCHIVE_DIR"/*.app; do
  if [[ -d "$candidate" ]]; then
    APP="$candidate"
    break
  fi
done
if [[ -z "$APP" ]]; then
  echo "error: no packaged app in $ARCHIVE_DIR. Run scripts/package_mac.sh first." >&2
  exit 1
fi

if [[ $FOREGROUND -eq 1 ]]; then
  BIN="$(find "$APP/Contents/MacOS" -maxdepth 1 -type f -perm -u+x -print -quit)"
  if [[ -z "$BIN" ]]; then
    echo "error: no executable inside $APP/Contents/MacOS" >&2
    exit 1
  fi
  echo "==> $BIN $*"
  exec "$BIN" -stdout -FullStdOutLogOutput "$@"
fi

echo "==> Opening $APP"
if [[ $# -gt 0 ]]; then
  open -n "$APP" --args "$@"
else
  open -n "$APP"
fi
