#!/usr/bin/env bash
# Which drawing step leaves coloured blocks along the bottom edge? Usage: blocks.sh <tar.gz> <pictures dir> <width>x<height> [<quality 0-3>] [<cvar=value>...]
set -uo pipefail; TAR=$1 PICS=$2 RES=$3 Q=${4:-2}; shift 4 || shift $#
W="$(mktemp -d)"; mkdir -p "$PICS"; tar xzf "$TAR" -C "$W"; cd "$W/NitroRift-Linux-x64" || exit 1
C="$HOME/.config/Epic/NeonApex/Saved/Config/Linux"; mkdir -p "$C"
{ echo '[ScalabilityGroups]'; echo 'sg.ResolutionQuality=100'; for q in ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape; do echo "sg.${q}Quality=$Q"; done; } >"$C/GameUserSettings.ini"
{ echo '[SystemSettings]'; printf '%s\n' "$@"; } >"$C/Engine.ini"; cat "$C/Engine.ini"
printf 'at 2600 0\n60 brake=1\nquit\n' >"$W/d"
{ echo 'wait racing 900'; echo 'sleep 1.5'; for n in 1 2; do printf "photo p_%s$n %s\n" right '0 0 4 45 14 4 70 22' left '0 0 4 45 -14 4 70 22' ahead '60 0 8 130 0 2 60 22' behind '-20 0 6 -90 0 3 60 22'; done; echo quit; } >"$W/k"
timeout --kill-after=20 2700 xvfb-run -a -s '-screen 0 1920x1080x24' ./NitroRift.sh -vulkan -AllowSoftwareRendering -nothreadtimeout -windowed -ResX=${RES%x*} -ResY=${RES#*x} -ApexQuickRace \
  -ApexTrack=neon_harbor -ApexCar=vanta -ApexNoTraffic -ApexOpponents=0 -ApexQuitAfter=2600 -ApexDrive="$W/d" -ApexKeys="$W/k" -nosound -unattended -stdout >"$PICS/game.log" 2>&1
echo "::notice::$RES q$Q $*: exit $? after $SECONDS s"; find "$HOME/.config/Epic/NeonApex/Saved" -name 'p_*.png' -exec cp {} "$PICS/" \;
