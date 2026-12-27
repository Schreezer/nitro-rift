#!/usr/bin/env bash
# Compile the real engine-independent air policy and run synthetic checks.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -pedantic \
    -I "$ROOT/Game/Source/NeonApex/Private" \
    "$ROOT/scripts/tests/air_control.cpp" -o "$TMP/air_control"
"$TMP/air_control"
