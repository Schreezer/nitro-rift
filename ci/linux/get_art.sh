#!/usr/bin/env bash
# The imported art is not in git: wait until it is on the release (NitroRift-ImportedArt.zip), check it, hand it on.
set -euo pipefail
SHA=7b8d13e4bd67d7091ec608d6255b7d8056491306d26a7786e7fafb1dba1d5227
mkdir -p "$HOME/up"
for _ in $(seq 1 330); do
  if gh release download v0.1.0 -R "$GITHUB_REPOSITORY" -p NitroRift-ImportedArt.zip -O "$HOME/art.zip" --clobber 2>/dev/null &&
     echo "$SHA  $HOME/art.zip" | sha256sum -c --quiet; then
    ci/linux/handoff.sh lock "$HOME/art.zip" "$HOME/up/art.enc"
    echo "::notice::art: checksum right"; exit 0
  fi
  sleep 60
done
echo "::error::the art never came"; exit 1
