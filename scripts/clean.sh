#!/usr/bin/env bash
# Remove build output and caches. Source, Config, Content and assets-src are never touched.
#
# Usage: scripts/clean.sh [--keep-packaged] [--keep-saved] [--dry-run]
#   removes Game/Binaries Game/Intermediate Game/Saved Game/DerivedDataCache and Packaged
#   --keep-packaged  keep <repo>/Packaged
#   --keep-saved     keep Game/Saved (editor layout, logs, local save game)
#   --dry-run        print what would be removed
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/.." && pwd)"
PROJECT_DIR="$REPO/Game"

if [[ ! -f "$PROJECT_DIR/NeonApex.uproject" ]]; then
  echo "error: $PROJECT_DIR/NeonApex.uproject not found; refusing to delete anything" >&2
  exit 1
fi

KEEP_PACKAGED=0
KEEP_SAVED=0
DRY=0
for arg in "$@"; do
  case "$arg" in
    --keep-packaged) KEEP_PACKAGED=1 ;;
    --keep-saved)    KEEP_SAVED=1 ;;
    --dry-run|-n)    DRY=1 ;;
    -h|--help)       sed -n '/^set -euo/q; 2,$p' "$0"; exit 0 ;;
    *) echo "error: unknown option $arg" >&2; exit 2 ;;
  esac
done

TARGETS=("$PROJECT_DIR/Binaries" "$PROJECT_DIR/Intermediate" "$PROJECT_DIR/DerivedDataCache")
[[ $KEEP_SAVED -eq 0 ]] && TARGETS+=("$PROJECT_DIR/Saved")
[[ $KEEP_PACKAGED -eq 0 ]] && TARGETS+=("$REPO/Packaged")

removed=0
for dir in "${TARGETS[@]}"; do
  if [[ -e "$dir" ]]; then
    if [[ $DRY -eq 1 ]]; then
      echo "would remove $dir ($(du -sh "$dir" 2>/dev/null | cut -f1))"
    else
      echo "removing $dir"
      rm -rf -- "$dir"
    fi
    removed=$((removed + 1))
  fi
done
[[ $removed -eq 0 ]] && echo "nothing to clean"
exit 0
