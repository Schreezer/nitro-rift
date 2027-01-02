#!/usr/bin/env bash
# Do real key presses reach the packaged game, with and without graphics? Opens the menu, chooses QUIT, confirms: it must end by itself.
set -uo pipefail; cd "$(dirname "$0")"; . ./input.sh; G="$1"; PICS="$2"; mkdir -p "$PICS"; cd "$G"
probe() { # name, display, seconds until the title, arguments
  local n=$1 d=$2 t=$3; shift 3; (
  screen "$d"; ./NitroRift.sh "$@" -windowed -ResX=640 -ResY=360 -nosound >"$PICS/$n.log" 2>&1 & P=$!
  waitwin 60 && echo "::notice::$n: window '$(xdotool getwindowname "$(win)")'" || echo "::notice::$n: no window"
  sleep "$t"; look "$n-1title"; press Return; sleep 6; look "$n-2main"; press Up; sleep 2; look "$n-3quit"; GAP=0.6 press Return Return
  for i in $(seq 1 40); do kill -0 $P 2>/dev/null || break; sleep 1; done
  if kill -0 $P 2>/dev/null; then echo "::notice::$n: still running, keys did not get through"; look "$n-4end"; kill -9 $P; else wait $P; echo "::notice::$n: quit by keys, exit $?"; fi )
}
probe nullrhi 91 20 -nullrhi & probe soft 92 90 -vulkan -AllowSoftwareRendering -nothreadtimeout & wait
