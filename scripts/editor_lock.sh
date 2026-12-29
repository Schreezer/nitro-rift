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
# A hung run must not block everyone else: after EDITOR_LOCK_MAX seconds (default 40 min) the command and its children
# are ended. Packaging gets 150 min; other long jobs set EDITOR_LOCK_MAX themselves.
DEFAULT_MAX=2400
[[ "$*" == *package_mac* ]] && DEFAULT_MAX=9000
MAX="${EDITOR_LOCK_MAX:-$DEFAULT_MAX}"
kill_tree() {
  local c
  for c in $(pgrep -P "$1"); do kill_tree "$c" "$2"; done
  kill "-$2" "$1" 2>/dev/null
}
# Unreal records every run to ~/UnrealEngine/UnrealTrace by itself (about 220 MB each). Off unless the run asks for a trace.
if [[ "${1##*/}" == UnrealEditor* && "$*" != *-trace=* ]]; then
  set -- "$@" -traceautostart=0 -notraceserver
fi
"$@" <&0 &
CMD=$!
trap 'kill_tree "$CMD" TERM; exit 130' INT TERM HUP
(
  trap - EXIT
  end=$((SECONDS + MAX))
  while kill -0 "$CMD" 2>/dev/null; do
    if (( SECONDS > end )); then
      echo "editor_lock: ended after ${MAX} s: $*" >&2
      kill_tree "$CMD" TERM
      sleep 15
      kill_tree "$CMD" KILL
      break
    fi
    sleep 3
  done
) >/dev/null &
wait "$CMD"
rc=$?
exit "$rc"
