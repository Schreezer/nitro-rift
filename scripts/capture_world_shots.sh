#!/usr/bin/env bash
# Capture the world-pass beauty shots (and an optional perf pass) for both tracks, then build before/after sheets.
#
# Usage: scripts/capture_world_shots.sh <phase> [--no-perf] [--track <id>]
#   <phase>      label for this capture, usually "before" or "after" (any [A-Za-z0-9_-] name works)
#   --no-perf    skip the 2-lap autoplay perf pass
#   --track ID   only this track (neon_harbor or solar_canyon); default both
# Env:   ENGINE=<UE root>         default "/Users/Shared/Epic Games/UE_5.9"
#        COMPARE_WITH=<phase>     the phase the sheets compare against, default "before"
#        SHOT_TIMEOUT=<seconds>   hard limit per game run, default 300 (the game quits itself well before)
#
# Runs the editor binary with -game in a NEW process (it never touches a running editor). The game's ApexDirector
# (-ApexBeautyShots / -ApexShotPrefix) frames 12 fixed cameras per track from track data only, so every phase shoots
# the same spots, then quits. Screenshots land in Game/Saved/Screenshots/MacEditor/; they are copied, downscaled to
# 1280 px wide, into docs/screens/world-pass/<phase>/, and docs/screens/world-pass/compare_<track>.png pairs
# COMPARE_WITH (left) with <phase> (right) camera by camera when ImageMagick's montage is installed.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/.." && pwd)"
UPROJECT="$REPO/Game/NeonApex.uproject"
ENGINE="${ENGINE:-/Users/Shared/Epic Games/UE_5.9}"
EDITOR_BIN="$ENGINE/Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor"
SHOT_DIR="$REPO/Game/Saved/Screenshots/MacEditor"
LOG_DIR="$REPO/Game/Saved/Logs"
OUT_ROOT="$REPO/docs/screens/world-pass"
COMPARE_WITH="${COMPARE_WITH:-before}"
SHOT_TIMEOUT="${SHOT_TIMEOUT:-300}"

usage() {
  sed -n '2,9p' "$0" | sed 's/^# \{0,1\}//'
  exit 2
}

PHASE=""
PERF=1
TRACKS=(neon_harbor solar_canyon)
while [[ $# -gt 0 ]]; do
  case "$1" in
    --no-perf) PERF=0 ;;
    --track) shift; [[ $# -gt 0 ]] || usage; TRACKS=("$1") ;;
    -h|--help) usage ;;
    -*) echo "error: unknown option $1" >&2; usage ;;
    *) [[ -z "$PHASE" ]] || usage; PHASE="$1" ;;
  esac
  shift
done
[[ -n "$PHASE" ]] || usage
if [[ ! "$PHASE" =~ ^[A-Za-z0-9_-]+$ ]]; then
  echo "error: phase must match [A-Za-z0-9_-]+ (got '$PHASE')" >&2
  exit 2
fi
for T in "${TRACKS[@]}"; do
  case "$T" in
    neon_harbor|solar_canyon) ;;
    *) echo "error: unknown track '$T' (neon_harbor or solar_canyon)" >&2; exit 2 ;;
  esac
done

if [[ ! -x "$EDITOR_BIN" ]]; then
  echo "error: $EDITOR_BIN not found. Install Unreal Engine 5.9 or set ENGINE=/path/to/UE_5.9" >&2
  exit 1
fi
if ! compgen -G "$REPO/Game/Binaries/Mac/libUnrealEditor-NeonApex*.dylib" > /dev/null; then
  echo "error: the NeonApex editor module is not built. Run scripts/build_editor.sh first." >&2
  exit 1
fi

mkdir -p "$SHOT_DIR" "$LOG_DIR" "$OUT_ROOT/$PHASE"

# Runs one game session with a hard time limit (macOS has no coreutils `timeout` by default).
run_game() {
  local log="$1"
  shift
  echo "==> UnrealEditor -game $*"
  "$EDITOR_BIN" "$UPROJECT" -game -windowed -ResX=2560 -ResY=1440 -traceautostart=0 -notraceserver -nosplash -stdout -FullStdOutLogOutput "$@" > "$log" 2>&1 &
  local pid=$!
  local waited=0
  while kill -0 "$pid" 2> /dev/null; do
    if (( waited >= SHOT_TIMEOUT )); then
      echo "warning: game still running after ${SHOT_TIMEOUT}s; stopping it (see $log)" >&2
      kill "$pid" 2> /dev/null || true
      sleep 5
      kill -9 "$pid" 2> /dev/null || true
      break
    fi
    sleep 2
    waited=$((waited + 2))
  done
  wait "$pid" 2> /dev/null || true
}

# Copies a screenshot downscaled to 1280 px wide (never upscales).
downscale() {
  local src="$1" dst="$2"
  if command -v magick > /dev/null 2>&1; then
    magick "$src" -resize '1280x>' "$dst"
  elif command -v convert > /dev/null 2>&1; then
    convert "$src" -resize '1280x>' "$dst"
  else
    cp "$src" "$dst"
    local width
    width="$(sips -g pixelWidth "$dst" 2> /dev/null | awk '/pixelWidth/ {print $2}')"
    if [[ -n "$width" && "$width" -gt 1280 ]]; then
      sips --resampleWidth 1280 "$dst" > /dev/null
    fi
  fi
}

for T in "${TRACKS[@]}"; do
  # Drop stale shots of this phase/track so the copy below only picks up this run.
  rm -f "$SHOT_DIR/${PHASE}_${T}_"*.png
  run_game "$LOG_DIR/world_shots_${PHASE}_${T}.log" \
    -ApexQuickRace -ApexTrack="$T" -ApexOpponents=0 -ApexBeautyShots -ApexShotPrefix="$PHASE" -ApexQuitAfter=120

  count=0
  for f in "$SHOT_DIR/${PHASE}_${T}_"*.png; do
    [[ -e "$f" ]] || continue
    downscale "$f" "$OUT_ROOT/$PHASE/$(basename "$f")"
    count=$((count + 1))
  done
  echo "    $T: $count beauty shots -> docs/screens/world-pass/$PHASE/"
  grep -E "ApexAssetRegistry:|ApexScenery:|ApexCity:|ApexLife:|ApexEnvironment:" "$LOG_DIR/world_shots_${PHASE}_${T}.log" | sed 's/^/    | /' || true

  if [[ $PERF -eq 1 ]]; then
    PERF_PREFIX="${PHASE}_perf_${T}"
    rm -f "$SHOT_DIR/${PERF_PREFIX}_"*.png
    run_game "$LOG_DIR/world_perf_${PHASE}_${T}.log" \
      -ApexQuickRace -ApexTrack="$T" -ApexOpponents=0 -ApexAutoplay -ApexLaps=2 -ApexShotEvery=10 \
      -ApexShotPrefix="$PERF_PREFIX" -ApexQuitAfter=240 -ExecCmds="stat unit,stat gpu"
    mkdir -p "$OUT_ROOT/$PHASE/perf"
    count=0
    for f in "$SHOT_DIR/${PERF_PREFIX}_"*.png; do
      [[ -e "$f" ]] || continue
      downscale "$f" "$OUT_ROOT/$PHASE/perf/$(basename "$f")"
      count=$((count + 1))
    done
    echo "    $T: $count perf shots (stat unit / stat gpu on screen) -> docs/screens/world-pass/$PHASE/perf/"
  fi
done

# Before/after sheets: one row per camera, COMPARE_WITH on the left, this phase on the right.
if [[ "$PHASE" == "$COMPARE_WITH" ]]; then
  echo "==> $PHASE is the comparison baseline; no sheets built."
elif ! command -v montage > /dev/null 2>&1; then
  echo "note: ImageMagick 'montage' not installed (brew install imagemagick); comparison sheets skipped."
else
  for T in "${TRACKS[@]}"; do
    args=()
    pairs=0
    for b in "$OUT_ROOT/$COMPARE_WITH/${COMPARE_WITH}_${T}_"*.png; do
      [[ -e "$b" ]] || continue
      cam="$(basename "$b" .png)"
      cam="${cam#"${COMPARE_WITH}_${T}_"}"
      a="$OUT_ROOT/$PHASE/${PHASE}_${T}_${cam}.png"
      [[ -e "$a" ]] || continue
      args+=(-label "$COMPARE_WITH  $cam" "$b" -label "$PHASE  $cam" "$a")
      pairs=$((pairs + 1))
    done
    if [[ $pairs -eq 0 ]]; then
      echo "note: no $COMPARE_WITH/$PHASE pairs for $T; compare_${T}.png not built."
      continue
    fi
    montage -background '#101014' -fill '#E8E8F0' -pointsize 20 "${args[@]}" \
      -tile 2x -geometry 1280x720+6+6 "$OUT_ROOT/compare_${T}.png"
    echo "==> docs/screens/world-pass/compare_${T}.png ($pairs pairs)"
  done
fi
echo "==> Done: docs/screens/world-pass/$PHASE/"
