#!/usr/bin/env bash
# Run a command while holding the project-wide Unreal lock, so that game runs, headless editor (commandlet)
# runs and perf captures never overlap: two at once fight over the GPU and over package saves.
#   scripts/editor_lock.sh <command> [args...]
# First come, first served: every waiter leaves a ticket, and only the oldest live ticket may take the lock.
# Polls every 3 s, for up to 4 hours. A lock or ticket left by a dead process is cleared.
set -uo pipefail
LOCK="${TMPDIR:-/tmp}/nitro_rift_unreal.lock"
QUEUE="$LOCK.queue"
mkdir -p "$QUEUE"
TICKET="$QUEUE/$(printf '%012d.%07d' "$(date +%s)" $$)"
: > "$TICKET"
trap 'rm -f "$TICKET"' EXIT
trap 'exit 130' INT TERM HUP

my_turn() {
  local t pid
  for t in "$QUEUE"/*; do
    [[ -e "$t" ]] || continue
    pid=$((10#${t##*.}))
    if ! kill -0 "$pid" 2>/dev/null; then
      rm -f "$t"
      continue
    fi
    [[ "$t" == "$TICKET" ]]
    return
  done
  return 0
}

waited=0
while ! { my_turn && mkdir "$LOCK" 2>/dev/null; }; do
  holder="$(cat "$LOCK/pid" 2>/dev/null || true)"
  if [[ -n "$holder" ]] && ! kill -0 "$holder" 2>/dev/null; then
    rm -rf "$LOCK"
    continue
  fi
  if (( waited == 0 )); then
    echo "editor_lock: waiting for $(cat "$LOCK/what" 2>/dev/null || echo another run) (pid ${holder:-?}), $(ls "$QUEUE" | wc -l | tr -d ' ') in the queue" >&2
  fi
  sleep 3
  waited=$((waited + 3))
  if (( waited > 14400 )); then
    echo "editor_lock: gave up after 4 hours" >&2
    exit 75
  fi
done
rm -f "$TICKET"
trap 'rm -rf "$LOCK"' EXIT
echo $$ > "$LOCK/pid"
echo "$*" | cut -c1-200 > "$LOCK/what"
"$@"
