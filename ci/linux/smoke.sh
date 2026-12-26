#!/usr/bin/env bash
# Start the finished download on a clean machine without a graphics card. Usage: ci/linux/smoke.sh <tar.gz> <pictures dir>
# 1. libraries  2. both tracks without graphics  3. both tracks drawn by Mesa's software Vulkan driver (slow), with pictures
# 1 and 2 must pass. 3 is reported; the software driver is not something players use.
set -uo pipefail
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
  for V in "" "-norhithread" "-onethread"; do
    N="debug$V"
    timeout 900 xvfb-run -a -s '-screen 0 1280x720x24' gdb -q -batch -ex 'set pagination off' -ex 'set print thread-events off' \
      -ex 'handle SIGUSR1 SIGUSR2 SIGPIPE SIGXCPU nostop noprint pass' -ex run -ex 'printf "--- stack\n"' -ex 'bt 40' -ex 'printf "--- where\n"' \
      -ex 'x/3i $pc' -ex 'info registers rip rax rcx rdx rdi rsi' -ex 'info sharedlibrary' -ex 'kill' --args \
      $BIN NeonApex -vulkan -AllowSoftwareRendering -nothreadtimeout -windowed -ResX=640 -ResY=360 -nosound -unattended -stdout $V -ApexQuitAfter=40 >"$PICS/$N.log" 2>&1
    echo "::notice::$N: $(grep -m1 'received signal' "$PICS/$N.log")"
  done
  exit 0
fi
for T in neon_harbor solar_canyon; do
  run "nogfx_$T" 300 -nullrhi -ApexQuickRace -ApexTrack=$T -ApexAutoplay -ApexQuitAfter=60 \
    && echo "::notice::$T without graphics: ran and quit cleanly" || { echo "::error::$T without graphics failed"; FAIL=1; }
done
S="$HOME/.config/Epic/NeonApex/Saved"
soft() { run "$1" 1500 -vulkan -AllowSoftwareRendering -nothreadtimeout -windowed -ResX=640 -ResY=360 "${@:2}" -ApexShotEvery=5 -ApexShotPrefix="$1" -ApexQuitAfter=40; echo "::notice::software Vulkan, $1: exit $?, $(find "$S" -name "$1*.png" 2>/dev/null | wc -l) pictures"; }
soft menu
soft harbor -ApexQuickRace -ApexTrack=neon_harbor -ApexAutoplay
soft canyon -ApexQuickRace -ApexTrack=solar_canyon -ApexAutoplay
echo "::notice::written to $(find "$HOME/.config/Epic" -maxdepth 3 -type d | tail -3 | tr '\n' ' ')"
find "$S" -name '*.png' -exec cp {} "$PICS/" \; 2>/dev/null
find "$S" -path '*Crash*' -type f | head; cp "$W"/*.log "$PICS/" 2>/dev/null
exit $FAIL
