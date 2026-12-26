#!/usr/bin/env bash
# The imported art is not in git: take it from the release (NitroRift-ImportedArt.zip) and check it before use.
# Needs GH_TOKEN. Usage: ci/linux/get_art.sh   (in the repo root)
set -euo pipefail
SHA=7b8d13e4bd67d7091ec608d6255b7d8056491306d26a7786e7fafb1dba1d5227
Z="${RUNNER_TEMP:-/tmp}/art.zip"
gh release download v0.1.0 -R "$GITHUB_REPOSITORY" -p NitroRift-ImportedArt.zip -O "$Z" --clobber
echo "$SHA  $Z" | sha256sum -c --quiet
unzip -q -o "$Z" -d .
rm -f "$Z"
find Game/Content -name '._*' -delete
N="$(find Game/Content/NeonApex/Imported -name '*.uasset' | wc -l)"
[[ "$N" -eq 1674 ]] || { echo "::error::$N art files, expected 1674"; exit 1; }
echo "art: $N files, checksum right"
