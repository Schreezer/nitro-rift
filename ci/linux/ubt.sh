#!/usr/bin/env bash
# Run UnrealBuildTool quietly: the full output goes to a file on the runner (it can quote engine source, and logs of a public
# repository are public); only progress, errors in the game's own code and a short summary are printed.
# Usage: NAME=<log name> [LIMIT=<minutes>] ci/linux/ubt.sh <UBT arguments...>
# With LIMIT it stops after that time without failing; run it again to continue.
set -uo pipefail
LOG="$CI_LOG_DIR/${NAME:-ubt}.log"; mkdir -p "$CI_LOG_DIR"
t0=$SECONDS
CMD=("$UE/Engine/Build/BatchFiles/Linux/Build.sh" "$@" -NoUBA -MaxParallelActions=4 -NoDebugInfo -DisableAdaptiveUnity)
if [[ -n "${LIMIT:-}" ]]; then timeout --signal=INT --kill-after=120 "${LIMIT}m" "${CMD[@]}" >"$LOG" 2>&1; else "${CMD[@]}" >"$LOG" 2>&1; fi
S=$?
[[ $S == 124 || $S == 137 ]] && [[ -n "${LIMIT:-}" ]] && { echo "time limit reached"; S=0; T=1; }
P="$(grep -oE '\[[0-9]+/[0-9]+\]' "$LOG" | tail -1)"
MSG="${NAME:-ubt}: ${P:-no steps} after $(( (SECONDS - t0) / 60 )) min, exit $S, $(df -h --output=avail / | tail -1 | tr -d ' ') free"
echo "::notice::$MSG"
if [[ $S != 0 ]]; then
  grep -E '(Game/Source|NeonApex).*(error|warning):' "$LOG" | cut -c1-400 | sort -u | head -40
  echo "--- other errors (file names only)"
  grep -E 'error:|fatal error|ld.lld|Killed|out of memory|Exception|ERROR|Unhandled|Unable|not found' "$LOG" | cut -c1-240 | sort -u | head -25
  exit "$S"
fi
[[ -n "${T:-}" ]] || echo "finished=1" >> "${GITHUB_OUTPUT:-/dev/null}"
