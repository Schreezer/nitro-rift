#!/usr/bin/env bash
# Start the finished download on a clean machine without a graphics card. Usage: ci/linux/smoke.sh <tar.gz> <pictures dir>
# 1. libraries  2. both tracks without graphics  3. both tracks drawn by Mesa's software Vulkan driver (slow), with pictures
# 1 and 2 must pass. 3 is reported; the software driver is not something players use.
set -uo pipefail; HERE="$(cd "$(dirname "$0")" && pwd)"
if grep -q 24.04 /etc/os-release; then   # its own software driver, Mesa 25.2.8, aborts in one of its threads; 26.2 and 26.3 draw the same file fine
  sudo add-apt-repository -y ppa:kisak/kisak-mesa >/dev/null 2>&1; sudo apt-get update -qq; sudo apt-get install -y -qq mesa-vulkan-drivers >/dev/null 2>&1
fi
echo "::notice::$(. /etc/os-release; echo "$PRETTY_NAME"), $(vulkaninfo --summary 2>/dev/null | sed -n 's/^\s*driverInfo *= *//p' | head -1)"
TAR="$1"; PICS="$2"; mkdir -p "$PICS"; W="$(mktemp -d)"; FAIL=0
tar xzf "$TAR" -C "$W"; cd "$W/NitroRift-Linux-x64" || exit 1
ls -la; BIN=NeonApex/Binaries/Linux/NeonApex-Linux-Shipping
MISS="$(ldd $BIN | grep 'not found')"; [[ -z "$MISS" ]] && echo "::notice::libraries: all found" || { echo "::error::missing libraries: $MISS"; FAIL=1; }
objdump -T $BIN | grep -oE 'GLIBC_[0-9.]+' | sort -uV | tail -1 | sed 's/^/::notice::needs /'
run() { # name, seconds allowed, arguments...
  local n=$1 lim=$2 t=$SECONDS s; shift 2
  timeout --kill-after=20 "$lim" xvfb-run -a -s '-screen 0 1280x720x24' ./NitroRift.sh "$@" -nosound -unattended -stdout -ResultFile="$W/$n.json" >"$W/$n.log" 2>&1; s=$?
  echo "$n: exit $s after $((SECONDS - t)) s; $(tr -d '\n' <"$W/$n.json" 2>/dev/null | cut -c1-300)"; tail -5 "$W/$n.log" | cut -c1-300; return $s
}
# Where does the software-graphics run crash? Only the call stack is kept.
if [[ "${3:-}" == debug ]]; then
  export HOME; vulkaninfo --summary 2>/dev/null | grep -E 'deviceName|driverInfo|apiVersion'
  # Vulkan's own checker first: does the engine ask for anything invalid?
  sudo apt-get install -y -qq vulkan-validationlayers >/dev/null 2>&1
  export VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_ENABLES= VK_KHRONOS_VALIDATION_LOG_FILENAME=$PICS/validation.txt \
    VK_KHRONOS_VALIDATION_DEBUG_ACTION=VK_DBG_LAYER_ACTION_LOG_MSG VK_KHRONOS_VALIDATION_REPORT_FLAGS=error,warn VK_LAYER_LOG_FILENAME=$PICS/validation.txt
  A=(NeonApex -vulkan -AllowSoftwareRendering -nothreadtimeout -windowed -ResX=640 -ResY=360 -nosound -unattended -stdout -ApexQuitAfter=40)
  timeout 900 xvfb-run -a -s '-screen 0 1280x720x24' $BIN "${A[@]}" >"$PICS/validation-run.log" 2>&1; echo "validation run: exit $?"
  echo "::notice::validation: $(cat "$PICS"/validation*.txt "$PICS/validation-run.log" 2>/dev/null | grep -oE '(VUID|UNASSIGNED|SYNC)-[A-Za-z0-9-]+' | sort | uniq -c | sort -rn | head -12 | tr '\n' ';')"
  unset VK_INSTANCE_LAYERS
  # then the stack, with the driver's debug symbols
  timeout 900 xvfb-run -a -s '-screen 0 1280x720x24' env DEBUGINFOD_URLS=https://debuginfod.ubuntu.com gdb -q -batch -ex 'set debuginfod enabled on' \
    -ex 'set pagination off' -ex 'set print thread-events off' -ex 'handle SIGUSR1 SIGUSR2 SIGPIPE SIGXCPU nostop noprint pass' -ex run \
    -ex 'bt 40' -ex 'x/6i $pc-12' -ex 'thread apply all -q bt 12' -ex kill \
    --args $BIN "${A[@]}" >"$PICS/stack.log" 2>&1
  echo "::notice::$(grep -m1 'received signal' "$PICS/stack.log")"
  exit 0
fi
if [[ "${3:-}" == fonts ]]; then   # experiment: the engine's fonts next to a package that lacks them
  mkdir -p "$W/e/Engine/Build"; curl -fsSL -o "$W/e/Engine/Build/Commit.gitdeps.xml" https://raw.githubusercontent.com/UnrealEngine/UnrealEngine/5.9.0-release/Engine/Build/Commit.gitdeps.xml
  "$HERE/get_dep_files.py" "$W/e" Engine/Content/Slate/Fonts; mkdir -p Engine/Content/Slate; cp -r "$W/e/Engine/Content/Slate/Fonts" Engine/Content/Slate/; ls Engine/Content/Slate/Fonts | wc -l
fi
# The harbor water and quay from the same places as the Mac pictures in docs/screens/cinematic-pass (High quality).
high() {
  local c="$HOME/.config/Epic/NeonApex/Saved/Config/Linux"; mkdir -p "$c"
  { echo '[ScalabilityGroups]'; echo 'sg.ResolutionQuality=100'; for q in ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape; do echo "sg.${q}Quality=2"; done; } >"$c/GameUserSettings.ini"
}
bay() {
  printf 'at 745 0\n60 brake=1\nquit\n' >"$W/bay.drive"
  printf 'wait racing 400\nsleep 1.5\nphoto bay_right 0 22 3 60 60 0 60 22\nphoto bay_level 0 22 3 0 70 1 60 22\nphoto bay_down 0 22 3 0 60 -6 40 22\nquit\n' >"$W/bay.keys"
  printf 'at 560 200\n0.8 thr=1 hold=200 steer=0.4\nshot climb\nquit\n' >"$W/climb.drive"
  printf 'at 860 290\n1.55 thr=1 hold=290\nshot leap\nquit\n' >"$W/leap.drive"
  local H=(-vulkan -AllowSoftwareRendering -nothreadtimeout -windowed -ResX=960 -ResY=540 -ApexQuickRace -ApexTrack=neon_harbor -ApexCar=vanta -ApexNoTraffic -ApexOpponents=0 -ApexQuitAfter=900)
  run bay 1000 "${H[@]}" -ApexDrive="$W/bay.drive" -ApexKeys="$W/bay.keys"
  run climb 1000 "${H[@]}" -UseFixedTimeStep -FPS=60 -ApexDrive="$W/climb.drive"
  run leap 1000 "${H[@]}" -UseFixedTimeStep -FPS=60 -ApexDrive="$W/leap.drive"
  find "$HOME/.config/Epic/NeonApex/Saved" -name '*.png' -exec cp {} "$PICS/" \;; cp "$W"/*.log "$PICS/"; echo "::notice::bay pictures: $(ls "$PICS" | grep png | tr '\n' ' ')"
}
# Street trees: a downtown street near the start line and one on the far side of the lap, looked at along both pavements.
trees() {
  local H=(-vulkan -AllowSoftwareRendering -nothreadtimeout -windowed -ResX=960 -ResY=540 -ApexQuickRace -ApexTrack=neon_harbor -ApexCar=vanta -ApexNoTraffic -ApexOpponents=0 -ApexQuitAfter=900) D
  for D in 120 2600; do
    printf 'at %s 0\n60 brake=1\nquit\n' $D >"$W/t$D.drive"
    { echo 'wait racing 400'; echo 'sleep 1.5'
      printf "photo street_${D}_%s\n" 'right 0 0 4 45 14 4 70 22' 'left 0 0 4 45 -14 4 70 22' 'ahead 60 0 8 130 0 2 60 22' 'behind -20 0 6 -90 0 3 60 22'; echo quit; } >"$W/t$D.keys"
    run "street$D" 1000 "${H[@]}" -ApexDrive="$W/t$D.drive" -ApexKeys="$W/t$D.keys"
  done
  find "$HOME/.config/Epic/NeonApex/Saved" -name 'street_*.png' -exec cp {} "$PICS/" \;; cp "$W"/*.log "$PICS/"; echo "::notice::street pictures: $(ls "$PICS" | grep street_ | tr '\n' ' ')"
}
[[ "${3:-}" == bay ]] && { high; bay; trees; exit 0; }
[[ "${3:-}" == trees ]] && { high; trees; exit 0; }
for T in neon_harbor solar_canyon; do
  run "nogfx_$T" 300 -nullrhi -ApexQuickRace -ApexTrack=$T -ApexAutoplay -ApexQuitAfter=60 \
    && echo "::notice::$T without graphics: ran and quit cleanly" || { echo "::error::$T without graphics failed"; FAIL=1; }
done
S="$HOME/.config/Epic/NeonApex/Saved"
soft() { run "$1" 1500 -vulkan -AllowSoftwareRendering -nothreadtimeout -windowed -ResX=640 -ResY=360 "${@:2}" -ApexShotEvery="${EVERY:-5}" -ApexShotPrefix="$1" -ApexQuitAfter="${QUIT:-40}"; echo "::notice::software Vulkan, $1: exit $?, $(find "$S" -name "$1*.png" 2>/dev/null | wc -l) pictures"; }
soft menu
soft campaign -ApexMenuScreen=campaign
soft online -ApexMenuScreen=online
EVERY=12 QUIT=300 soft harbor -ApexQuickRace -ApexTrack=neon_harbor -ApexAutoplay
QUIT=100 EVERY=10 soft canyon -ApexQuickRace -ApexTrack=solar_canyon -ApexAutoplay
echo "::notice::written to $(find "$HOME/.config/Epic" -maxdepth 3 -type d | tail -3 | tr '\n' ' ')"
find "$S" -name '*.png' -exec cp {} "$PICS/" \; 2>/dev/null
find "$S" -path '*Crash*' -type f | head; cp "$W"/*.log "$PICS/" 2>/dev/null
exit $FAIL
