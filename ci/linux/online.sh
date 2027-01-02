#!/usr/bin/env bash
# Can the packaged game race online on the real server? The game starts without any test flag and is played by real key presses:
# ONLINE, JOIN ROOM, eight digits, then full throttle. A scripted driver in the same private room confirms what arrived.
#   online.sh <game folder> <pictures dir> <wss://server> <protocol version> nullrhi|soft
set -uo pipefail; cd "$(dirname "$0")"; HERE="$PWD"; . ./input.sh; G="$1"; PICS="$2/$5"; BASE="$3"; V="$4"; M="$5"; mkdir -p "$PICS"; T="$(mktemp -d)"
cd "$G"; if [[ $M == nullrhi ]]; then screen 93; A=(-nullrhi); SLOW=20; else screen 94; A=(-vulkan -AllowSoftwareRendering -nothreadtimeout); SLOW=90; fi
low "$T"
HOME="$T" ./NitroRift.sh "${A[@]}" -windowed -ResX=640 -ResY=360 -nosound >"$PICS/game.log" 2>&1 & P=$!
waitwin 90 || echo "::error::$M: no window"; sleep $SLOW
press Return; sleep 8; look 1main; press Down Down Down; look 2online-row; press Return; sleep 3; look 3online; press Down Down; sleep 1; look 4join-row; press Return; sleep 2; look 4code-page; sleep 2
BASE="$BASE" V="$V" node "$HERE/online_peer.mjs" "$T" >"$PICS/peer.log" 2>&1 & Q=$!
for _ in $(seq 1 40); do [[ -s "$T/code" ]] && break; sleep 0.5; done
GAP=0.4; for d in $(grep -o . "$T/code"); do press "$d"; done   # the code is not printed, and no picture is taken while it shows
GAP=1 press Return
ph() { cat "$T/phase" 2>/dev/null; }
for _ in $(seq 1 280); do kill -0 $Q 2>/dev/null || break; [[ "$(ph)" == countdown || "$(ph)" == racing ]] && break; sleep 1; done
look 5countdown; xdotool windowfocus "$(win)"; for _ in $(seq 1 60); do [[ "$(ph)" == racing ]] && break; sleep 0.3; done
xdotool keydown w; for i in 1 2 3 4 5 6; do sleep 8; look "6race-$i"; kill -0 $Q 2>/dev/null || break; done; xdotool keyup w
for _ in $(seq 1 150); do kill -0 $Q 2>/dev/null || break; sleep 1; done; sleep 2; look 7results
wait $Q; S=$?; sed "s/^/$M peer: /" "$PICS/peer.log"
kill -0 $P 2>/dev/null && echo "::notice::online, $M: the game is still running after the race" || echo "::error::online, $M: the game ended by itself"
echo "::notice::online, $M: peer exit $S: $(tail -2 "$PICS/peer.log" | tr '\n' ' ')"; kill $P 2>/dev/null; sleep 3; kill -9 $P 2>/dev/null; exit $S
