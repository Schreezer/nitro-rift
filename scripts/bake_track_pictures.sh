#!/usr/bin/env bash
# Renders the track pictures of the menu (track select, loading cover) with the game itself and imports them.
# Run it again when a track or a car has changed its looks. Needs ImageMagick and the editor binary (build_editor.sh).
#
#   scripts/editor_lock.sh scripts/bake_track_pictures.sh            all steps, about 4 minutes
#   scripts/bake_track_pictures.sh --crop <shot folder> <prefix>     only crop + copy shots that exist already
#   scripts/bake_track_pictures.sh --import                          only import Game/SourceArt/Menu
#
# The cameras are the beauty cameras of ApexDirector.cpp, or, for a track with a <track id>_photos.txt in Game/SourceArt/Menu, the
# places in that file, photographed during a race. PICTURES says which one becomes which picture. A race never runs twice the same
# way: look at the pictures before you keep them.
set -euo pipefail
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ENGINE="${ENGINE:-/Users/Shared/Epic Games/UE_5.9}"
EDITOR="$ENGINE/Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor"
SHOTS="$REPO/Game/Saved/Screenshots/MacEditor"
OUT="$REPO/Game/SourceArt/Menu"
PREFIX="trackpic"
# <track id> <car> <picture name> <beauty cameras, best first>; camera@left,width takes only that part of the 2992 wide shot
PICTURES=(
  "neon_harbor hexrunner NeonHarbor roll@0,2620 jump_appr grid"
  "solar_canyon aurora SolarCanyon sunset pack jump"
)

render() {
  local ini line track car name cams
  ini="$(mktemp -t trackpic).ini"
  for line in "${PICTURES[@]}"; do
    read -r track car name cams <<<"$line"
    rm -f "$SHOTS/${PREFIX}_${track}_"*.png
    if [[ -f "$OUT/${track}_photos.txt" ]]; then
      "$EDITOR" "$REPO/Game/NeonApex.uproject" /Game/Maps/Race -game -windowed -ResX=2992 -ResY=1870 -ForceRes \
        -GameUserSettingsINI="$ini" -NSAppSleepDisabled YES -ApexAudioMute -ApexSaveSlot=trackpic -ApexTrack="$track" -ApexCar="$car" \
        -ApexQuickRace -ApexAutoplay -ApexVideoMode=3 -ApexKeys="$OUT/${track}_photos.txt" -ApexQuitAfter=240 \
        -ExecCmds="apex.Video.DynamicRes 0" -traceautostart=0 -notraceserver -nosplash -unattended >/dev/null 2>&1 || true
      continue
    fi
    "$EDITOR" "$REPO/Game/NeonApex.uproject" /Game/Maps/Race -game -windowed -ResX=2992 -ResY=1870 -ForceRes \
      -GameUserSettingsINI="$ini" -NSAppSleepDisabled YES -ApexAudioMute -ApexSaveSlot=trackpic -ApexTrack="$track" -ApexCar="$car" \
      -ApexVideoMode=3 -ApexBeautyShots -ApexBeautyOnly="$(sed -E 's/@[0-9]+,[0-9]+//g; s/ /,/g' <<<"$cams")" -ApexShotPrefix="$PREFIX" -ExecCmds="apex.Video.DynamicRes 0" \
      -traceautostart=0 -notraceserver -nosplash -unattended >/dev/null 2>&1 || true
  done
}

crop() {
  local dir="$1" prefix="$2" i src line track car name cams cam part left width
  mkdir -p "$OUT"
  for line in "${PICTURES[@]}"; do
    read -r track car name cams <<<"$line"
    i=1
    for cam in $cams; do
      part="0,2992"
      [[ "$cam" == *@* ]] && part="${cam#*@}"
      cam="${cam%@*}"
      left="${part%,*}" width="${part#*,}"
      src="$(ls "$dir/${prefix}_${track}_"*"_${cam}.png" | head -1)"
      part="${width}x$((width * 1870 / 2992))+${left}+$(((1870 - width * 1870 / 2992) / 2))"
      magick "$src" -crop "$part" +repage -filter Lanczos -resize 2816x1760^ -gravity center -extent 2816x1760 -strip -quality 94 "$OUT/T_Track_${name}_${i}.jpg"
      if [[ $i == 1 ]]; then
        magick "$src" -crop "$part" +repage -filter Lanczos -resize 640x360^ -gravity center -extent 640x360 -strip -quality 94 "$OUT/T_Track_${name}_Thumb.jpg"
      fi
      i=$((i + 1))
    done
  done
  ls -la "$OUT"
}

import_pictures() {
  "$EDITOR" "$REPO/Game/NeonApex.uproject" -run=pythonscript -script="$REPO/Game/Content/Python/apex_menu_pictures.py" \
    -traceautostart=0 -notraceserver -unattended -nosplash -nopause -nullrhi -stdout -FullStdOutLogOutput 2>&1 | grep -E "apex_menu_pictures|APEX_MENU_PICTURES|LogPython: Error" || true
}

case "${1:-all}" in
  --crop) crop "$2" "$3" ;;
  --import) import_pictures ;;
  all) render; crop "$SHOTS" "$PREFIX"; import_pictures ;;
  *) echo "unknown option $1" >&2; exit 2 ;;
esac
