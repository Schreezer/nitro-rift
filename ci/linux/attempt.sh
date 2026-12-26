#!/usr/bin/env bash
# One try at editor + tools + package. With "wait" it first waits for a new commit on the branch, so a mistake in the cook
# can be fixed without compiling the engine again (that takes hours, and the engine must not be stored anywhere public).
# Usage: ci/linux/attempt.sh now|wait
set -uo pipefail
cd "$(dirname "$0")/../.."
if [[ "${1:-now}" == wait ]]; then
  OLD="$(git rev-parse HEAD)"
  for _ in $(seq 1 180); do
    git fetch -q --depth 1 origin linux-release && [[ "$(git rev-parse FETCH_HEAD)" != "$OLD" ]] && break
    sleep 30
  done
  [[ "$(git rev-parse FETCH_HEAD)" != "$OLD" ]] || { echo "::error::no fix arrived"; exit 1; }
  git checkout -q -f FETCH_HEAD && echo "::notice::trying again with $(git log -1 --format='%h %s' | cut -c1-150)"
  exec "$PWD/ci/linux/attempt.sh" now
fi
ci/linux/trim_plugins.py "$PROJECT"
NAME=tools ci/linux/ubt.sh ShaderCompileWorker Linux Development || exit 1
NAME=pak ci/linux/ubt.sh UnrealPak Linux Development || exit 1
NAME=editor ci/linux/ubt.sh NeonApexEditor Linux Development -project="$PROJECT" || exit 1
# The game's executable comes from the other job.
B=Game/Binaries/Linux; mkdir -p $B
for _ in $(seq 1 120); do
  [[ -s $B/NeonApex-Linux-Shipping ]] && break
  gh run download "$GITHUB_RUN_ID" -R "$GITHUB_REPOSITORY" -n linux-executable -D $B 2>/dev/null || sleep 30
done
[[ -s $B/NeonApex-Linux-Shipping ]] || { echo "::error::no game executable"; exit 1; }
chmod +x $B/NeonApex-Linux-Shipping
rm -rf "$HOME/out"
ci/linux/package.sh "$HOME/out"
