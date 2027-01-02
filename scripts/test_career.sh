#!/usr/bin/env bash
# Build and exercise the actual policy used at the finish line, with no Unreal dependencies.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
scratch="$(mktemp -d "${TMPDIR:-/tmp}/nitro-career.XXXXXX")"
trap 'rm -rf "$scratch"' EXIT
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -pedantic -I "$root/Game/Source/NeonApex/Public" \
    "$root/scripts/tests/career.cpp" -o "$scratch/career"
"$scratch/career"
