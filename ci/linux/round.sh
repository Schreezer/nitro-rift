#!/usr/bin/env bash
# One round of the long build jobs. The engine compiles once; later rounds pick up new commits on the branch, so the art, a
# source fix or a cook setting never costs another engine compile (and the engine is never stored anywhere).
#   round.sh game|package now|wait     "wait": first wait for a commit that this job has not built yet
# Sets the step outputs ok=1 (a result is ready in $HOME/up) and final=1 (that commit has the file ci/linux/FINAL).
set -uo pipefail
cd "$(dirname "$0")/../.."
ROLE="$1"; DONE="$HOME/last_round"
# A commit that only starts a smoke test, a publish or another job is no reason for a new round.
newer() { ! git diff --quiet "$(cat "$DONE")" FETCH_HEAD -- . ':!.github' ':!ci/linux/SMOKE' ':!ci/linux/smoke.sh' ':!ci/linux/PUBLISH' ':!ci/linux/START' ':!ci/linux/CHECK' ':!ci/linux/input.sh' ':!ci/linux/keys_probe.sh' ':!ci/linux/online*' ':!ci/linux/ONLINE' ':!ci/linux/ONLINE_CODE'; }
has_art() { [[ "$(gh api "repos/$GITHUB_REPOSITORY/actions/runs/$GITHUB_RUN_ID/artifacts?name=art" --jq .total_count 2>/dev/null)" == 1 ]]; }
if [[ "$2" == wait ]]; then
  while :; do
    git fetch -q --depth 1 origin linux-release && newer && break
    [[ "$ROLE" == package && ! -f "$HOME/art_ok" ]] && has_art && break
    sleep 30
  done
  git checkout -q -f FETCH_HEAD
  exec "$PWD/ci/linux/round.sh" "$ROLE" now
fi
git rev-parse HEAD > "$DONE"
# GitHub shows a job's log and notices only when the whole job is over. So each round hands out what it printed (already
# filtered: no engine text) as status.txt, also when it fails; then the "ok" output only means "there is something to upload".
: > "$HOME/status.txt"; exec > >(tee -a "$HOME/status.txt") 2>&1
report() {
  local s=$?; echo "round ended with $s"; sleep 1; mkdir -p "$HOME/up"; cp "$HOME/status.txt" "$HOME/up/"
  if [[ $s != 0 ]]; then
    rm -f "$HOME"/up/*.enc "$HOME"/up/*.sha256
    printf 'ok=1\nname=failed-%s-%s\n' "$ROLE" "$(date +%H%M%S)" >> "$GITHUB_OUTPUT"
  fi
}
trap report EXIT
echo "::notice::$ROLE round for $(git log -1 --format='%h %s' | cut -c1-140)"
# The name says what the executable was made from: the game's folder, the plugin list, the check it passed, the engine fix and the build steps.
TREE="exe-$(git rev-parse HEAD:Game HEAD:ci/linux/trim_plugins.py HEAD:ci/linux/check_modules.py HEAD:ci/linux/fix_engine.py HEAD:ci/linux/game.sh | git hash-object --stdin | cut -c1-12)"; B=Game/Binaries/Linux; UP="$HOME/up"
rm -rf "$UP" "$HOME/out"; mkdir -p "$UP" "$B"
ci/linux/trim_plugins.py "$PROJECT"
finish() { echo "ok=1" >> "$GITHUB_OUTPUT"; [[ -f ci/linux/FINAL ]] && echo "final=1" >> "$GITHUB_OUTPUT"; exit 0; }

if [[ "$ROLE" == game ]]; then
  ci/linux/game.sh || exit 1
  ci/linux/check_modules.py "$UE" Game || { echo "::error::module check: $?"; exit 1; }
  tar cf "$HOME/exe.tar" -C $B NeonApex-Linux-Shipping NeonApex-Linux-Shipping.target
  ci/linux/handoff.sh lock "$HOME/exe.tar" "$UP/exe.enc" && echo "name=$TREE" >> "$GITHUB_OUTPUT"
  finish
fi

ci/linux/get_dep_files.py "$UE" Engine/Binaries/DotNET/EpicGames.Perforce.Native Engine/Source/Programs || exit 1
NAME=tools ci/linux/ubt.sh ShaderCompileWorker Linux Development || exit 1
NAME=pak ci/linux/ubt.sh UnrealPak Linux Development || exit 1
NAME=editor ci/linux/ubt.sh NeonApexEditor Linux Development -project="$PROJECT" || exit 1
if [[ ! -f "$HOME/art_ok" ]] && has_art; then   # from the "art" job, once the art is on the release
  gh run download "$GITHUB_RUN_ID" -R "$GITHUB_REPOSITORY" -n art -D "$HOME/art" || exit 1
  ci/linux/handoff.sh unlock "$HOME/art/art.enc" "$HOME/art/art.zip" && unzip -q -o "$HOME/art/art.zip" -d . || { echo "::error::no art"; exit 1; }
  ci/linux/handoff.sh unlock "$HOME/art/cars.enc" "$HOME/art/cars.zip" && unzip -q -o "$HOME/art/cars.zip" -d . || { echo "::error::no car bodies"; exit 1; }
  sha256sum -c --quiet ci/linux/cars.sha256 || { echo "::error::wrong car bodies"; exit 1; }
  rm -rf "$HOME/art"; find Game/Content -name '._*' -delete
  N="$(find Game/Content/NeonApex/Imported -name '*.uasset' | wc -l)"
  [[ "$N" -eq 1674 ]] || { echo "::error::$N art files, expected 1674"; exit 1; }
  touch "$HOME/art_ok"
fi
[[ -f "$HOME/art_ok" ]] || { echo "::error::release art is required"; exit 1; }
if [[ ! -f "$HOME/art_ok" && -f ci/linux/PARTIAL_ART ]]; then   # rehearsal with the pieces of the art that are up already
  for _ in $(seq 1 20); do
    P="$(gh api "repos/$GITHUB_REPOSITORY/actions/workflows/linux-partial-art.yml/runs?status=success&per_page=1" --jq '.workflow_runs[0].id // empty')"
    [[ -n "$P" ]] && rm -rf "$HOME/partial" && gh run download "$P" -R "$GITHUB_REPOSITORY" -n partial-art -D "$HOME/partial" && break; sleep 30
  done
  ci/linux/handoff.sh unlock "$HOME/partial/partial.enc" "$HOME/partial/p.tar" && tar xf "$HOME/partial/p.tar" -C . && rm -rf "$HOME/partial"
  echo "::notice::rehearsal with $(find Game/Content/NeonApex/Imported -name '*.uasset' | wc -l) of 1674 art files"
fi
rm -rf "$HOME/exe"; mkdir -p "$HOME/exe"
for _ in $(seq 1 180); do
  gh run download "$GITHUB_RUN_ID" -R "$GITHUB_REPOSITORY" -n "$TREE" -D "$HOME/exe" 2>/dev/null && break; sleep 30
done
ci/linux/handoff.sh unlock "$HOME/exe/exe.enc" "$HOME/exe/exe.tar" || { echo "::error::no executable $TREE"; exit 1; }
tar xf "$HOME/exe/exe.tar" -C $B
ci/linux/package.sh "$HOME/out" || exit 1
# Without the art this is a rehearsal: it finds settings and materials that fail, does the shader work ahead of time, and shows
# whether the game starts. It is never published: the publish step wants the art and FINAL.
if [[ -f "$HOME/art_ok" ]]; then echo with-art > "$UP/kind.txt"; else echo rehearsal > "$UP/kind.txt"; echo "::notice::rehearsal without the art went through"; fi
cd "$HOME/out" && T=NitroRift-Linux-x64.tar.gz
tar --owner=0 --group=0 --sort=name -cf - NitroRift-Linux-x64 | gzip -6 > $T
S=$(stat -c %s $T); echo "::notice::$T $S bytes, sha256 $(sha256sum $T | cut -d' ' -f1)"
[[ $S -lt 2147483648 ]] || { echo "::error::over GitHub's 2 GiB limit"; exit 1; }
echo "sha=$(sha256sum "$T" | cut -d' ' -f1)" >> "$GITHUB_OUTPUT"
cd - >/dev/null
ci/linux/handoff.sh lock "$HOME/out/$T" "$UP/package.enc" && finish
