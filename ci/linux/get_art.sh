#!/usr/bin/env bash
# The imported art is not in git. Fetch it, check it, hand it on: the pack on v0.1.0, and the two car bodies that changed since
# (CARS: on the private draft "linux-inputs" until the next release carries them).
set -euo pipefail
SHA=7b8d13e4bd67d7091ec608d6255b7d8056491306d26a7786e7fafb1dba1d5227
CARS=dc232486199d02c20bb90169f71837c8ce1c9de1282da14f8114280b357b9fe8
mkdir -p "$HOME/up"
get() { # release, file, checksum, name of the encrypted copy
  for _ in $(seq 1 30); do
    if gh release download "$1" -R "$GITHUB_REPOSITORY" -p "$2" -O "$HOME/$2" --clobber 2>/dev/null &&
       echo "$3  $HOME/$2" | sha256sum -c --quiet; then
      ci/linux/handoff.sh lock "$HOME/$2" "$HOME/up/$4"; echo "::notice::$2: checksum right"; return 0
    fi
    sleep 20
  done
  echo "::error::no $2"; return 1
}
get v0.1.0 NitroRift-ImportedArt.zip $SHA art.enc
get linux-inputs NitroRift-CarBodies.zip $CARS cars.enc
