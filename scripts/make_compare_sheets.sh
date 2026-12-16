#!/usr/bin/env bash
# Build labelled before/after comparison images from two folders of world-pass beauty shots.
#
# Usage: scripts/make_compare_sheets.sh [before_phase] [after_phase]
#        (default: before after; folders docs/screens/world-pass/<phase>/<phase>_<track>_<NN>_<cam>.png)
# Writes, for every camera present in both phases:
#   docs/screens/world-pass/compare/compare_<track>_<NN>_<cam>.jpg   before left, after right, 1936x577
# and per track one overview sheet with every pair (two pairs per row):
#   docs/screens/world-pass/compare/overview_<track>.jpg
# Needs ImageMagick (montage).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/.." && pwd)"
ROOT="$REPO/docs/screens/world-pass"
BEFORE="${1:-before}"
AFTER="${2:-after}"
OUT="$ROOT/compare"

if ! command -v montage > /dev/null 2>&1; then
  echo "error: ImageMagick 'montage' not installed (brew install imagemagick)" >&2
  exit 1
fi
mkdir -p "$OUT"

STYLE=(-background '#101014' -fill '#E8E8F0' -pointsize 22)

for T in neon_harbor solar_canyon; do
  # Drop this track's old pairs first, so a renamed or removed camera leaves no stale image behind.
  rm -f "$OUT/compare_${T}_"*.jpg "$OUT/overview_${T}.jpg"
  pairs=()
  for b in "$ROOT/$BEFORE/${BEFORE}_${T}_"*.png; do
    [[ -e "$b" ]] || continue
    cam="$(basename "$b" .png)"
    cam="${cam#"${BEFORE}_${T}_"}"
    a="$ROOT/$AFTER/${AFTER}_${T}_${cam}.png"
    [[ -e "$a" ]] || continue
    dst="$OUT/compare_${T}_${cam}.jpg"
    montage "${STYLE[@]}" -label "BEFORE  $T  $cam" "$b" -label "AFTER  $T  $cam" "$a" \
      -tile 2x1 -geometry 960x540+4+4 -depth 8 -quality 90 "$dst"
    pairs+=("$dst")
  done
  if [[ ${#pairs[@]} -eq 0 ]]; then
    echo "note: no $BEFORE/$AFTER pairs for $T"
    continue
  fi
  montage -background '#101014' "${pairs[@]}" -tile 2x -geometry 1440x+6+6 -depth 8 -quality 88 "$OUT/overview_${T}.jpg"
  echo "==> $T: ${#pairs[@]} pairs, overview docs/screens/world-pass/compare/overview_${T}.jpg"
done
