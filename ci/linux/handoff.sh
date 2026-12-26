#!/usr/bin/env bash
# Pass a file from one runner to another. Artifacts of a public repository are public, so it travels encrypted.
# The key is a random one that only jobs on the linux-release branch can read (environment "linux-build", HANDOFF_KEY).
#   handoff.sh lock <file> <out.enc>      handoff.sh unlock <in.enc> <file>
set -euo pipefail
[[ -n "${HANDOFF_KEY:-}" ]] || { echo "no HANDOFF_KEY"; exit 1; }
case "$1" in
  lock)   openssl enc -aes-256-ctr -pbkdf2 -salt -pass env:HANDOFF_KEY -in "$2" -out "$3"; sha256sum "$2" | cut -d' ' -f1 > "$3.sha256" ;;
  unlock) openssl enc -d -aes-256-ctr -pbkdf2 -pass env:HANDOFF_KEY -in "$2" -out "$3"; echo "$(cat "$2.sha256")  $3" | sha256sum -c --quiet ;;
esac
