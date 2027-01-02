#!/usr/bin/env bash
# A race between this packaged Linux copy and another packaged copy (the Mac). The other side opens a private room; this one is
# already at JOIN ROOM and types the digits as soon as they appear in ci/linux/ONLINE_CODE on the branch (a room lives for minutes).
#   online_cross.sh <game folder> <pictures dir> nullrhi|soft
set -uo pipefail; cd "$(dirname "$0")"; . ./input.sh; REPO="$(cd ../.. && pwd)"; G="$1"; PICS="$2/cross"; M="$3"; mkdir -p "$PICS"; T="$(mktemp -d)"
OLD="$(cat ONLINE_CODE 2>/dev/null)"; cd "$G"
if [[ $M == nullrhi ]]; then screen 95; A=(-nullrhi); SLOW=20; else screen 95; A=(-vulkan -AllowSoftwareRendering -nothreadtimeout); SLOW=90; fi
low "$T"; names "$PICS/servers.txt"
HOME="$T" ./NitroRift.sh "${A[@]}" -windowed -ResX=640 -ResY=360 -nosound >"$PICS/game.log" 2>&1 & P=$!
waitwin 90; sleep $SLOW; press Return; sleep 8; press Down Down Down; press Return; sleep 3; press Down Down; sleep 1; look 4join-row; press Return; sleep 2; look 4code-page; look 1code-page
echo "::notice::cross race: waiting for the room code"
for _ in $(seq 1 700); do
  git -C "$REPO" fetch -q --depth 1 origin linux-release; C="$(git -C "$REPO" show FETCH_HEAD:ci/linux/ONLINE_CODE 2>/dev/null | tr -d ' \n')"
  [[ "$C" =~ ^[0-9]{8}$ && "$C" != "$OLD" ]] && break; C=; sleep 2
done
[[ -n "$C" ]] || { echo "::error::no code came"; exit 1; }
date -u +"joined at %T UTC"; GAP=0.3; for d in $(grep -o . <<<"$C"); do press "$d"; done; GAP=1 press Return
for i in $(seq 1 12); do sleep 5; look "2wait-$i"; done & sleep 45; xdotool windowfocus "$(win)"; xdotool keydown w
for i in $(seq 1 14); do sleep 10; look "3race-$i"; done; xdotool keyup w
echo "::notice::cross race: the game opened $(sort "$PICS/servers.txt" | uniq -c | tr -s " \n" " ")"
kill -0 $P && echo "::notice::cross race: the game is still running at the end" || echo "::error::cross race: the game ended"; kill $P; sleep 2; kill -9 $P 2>/dev/null; exit 0
