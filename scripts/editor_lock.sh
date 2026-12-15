#!/usr/bin/env bash
# Run a command while holding the project-wide Unreal lock, so that game runs, headless editor (commandlet)
# runs and perf captures never overlap: two at once fight over the GPU and over package saves.
#   scripts/editor_lock.sh <command> [args...]
# Waits for the lock (polling every 5 s, up to 90 minutes). A lock left by a dead process is cleared.
set -uo pipefail
LOCK="${TMPDIR:-/tmp}/nitro_rift_unreal.lock"
waited=0
while ! mkdir "$LOCK" 2>/dev/null; do
  holder="$(cat "$LOCK/pid" 2>/dev/null || true)"
  if [[ -n "$holder" ]] && ! kill -0 "$holder" 2>/dev/null; then
    rm -rf "$LOCK"
    continue
  fi
  if (( waited == 0 )); then
    echo "editor_lock: waiting for $(cat "$LOCK/what" 2>/dev/null || echo another run) (pid ${holder:-?})" >&2
  fi
  sleep 5
  waited=$((waited + 5))
  if (( waited > 5400 )); then
    echo "editor_lock: gave up after 90 minutes" >&2
    exit 75
  fi
done
echo $$ > "$LOCK/pid"
echo "$*" | cut -c1-200 > "$LOCK/what"
trap 'rm -rf "$LOCK"' EXIT
"$@"
