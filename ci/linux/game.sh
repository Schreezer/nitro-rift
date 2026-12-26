#!/usr/bin/env bash
# Compile the game's executable. Usage: ci/linux/game.sh      Env: UE (engine), PROJECT (.uproject), CI_LOG_DIR
set -euo pipefail
cd "$(dirname "$0")"
./fix_engine.py "$UE"
# While it compiles, the engine also writes down which of its own files the game needs, by looking at what is on disk
# (NeonApex-Linux-Shipping.target). The compile machine has no engine content, so without this the game has no fonts: no text.
./get_dep_files.py "$UE" Engine/Content/Slate Engine/Content/Stats
[[ -f "$UE/Engine/Content/Slate/Fonts/Roboto-BoldCondensed.ttf" ]] || { echo "::error::no engine fonts"; exit 1; }
NAME=game ./ubt.sh NeonApex Linux Shipping -project="$PROJECT" -NoUBTMakefiles
N="$(grep -c 'Content/Slate/.*\.ttf' "$(dirname "$PROJECT")/Binaries/Linux/NeonApex-Linux-Shipping.target" || true)"
echo "::notice::the executable asks for $N font files"; [[ "$N" -gt 5 ]] || { echo "::error::fonts are not in the list of files to ship"; exit 1; }
