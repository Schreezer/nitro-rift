#!/usr/bin/env bash
# Create the generated content headlessly: imported meshes from assets-src and Game/SourceArt
# (apex_import_assets.py), then materials, slot bindings, LODs and maps (apex_setup.py). Safe to re-run.
#
# Usage: scripts/setup_content.sh [--skip-setup] [--skip-import] [--nullrhi] [--scan] [--include-wip] [--fresh]
#   --skip-setup    don't run apex_setup.py (materials, maps)
#   --skip-import   don't run apex_import_assets.py
#   --nullrhi       no GPU: assets and maps are still created, shader compile errors only show at first editor open
#   --scan          import even without assets-src/manifest.json by scanning assets-src/cars/<id>/
#   --include-wip   also import manifest entries marked wip/draft
#   --fresh         rebuild imported_assets.json from scratch instead of merging
# Env:   ENGINE=<UE root>  default "/Users/Shared/Epic Games/UE_5.9"
#        APEX_ASSETS_SRC   asset repo root, default <repo>/assets-src
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/.." && pwd)"
PROJECT_DIR="$REPO/Game"
UPROJECT="$PROJECT_DIR/NeonApex.uproject"
PY_DIR="$PROJECT_DIR/Content/Python"
ENGINE="${ENGINE:-/Users/Shared/Epic Games/UE_5.9}"

RUN_SETUP=1
RUN_IMPORT=1
RHI_ARGS=(-AllowCommandletRendering)
for arg in "$@"; do
  case "$arg" in
    --skip-setup)  RUN_SETUP=0 ;;
    --skip-import) RUN_IMPORT=0 ;;
    --nullrhi)     RHI_ARGS=(-nullrhi) ;;
    --scan)        export APEX_IMPORT_SCAN=1 ;;
    --include-wip) export APEX_IMPORT_WIP=1 ;;
    --fresh)       export APEX_IMPORT_FRESH=1 ;;
    -h|--help)     sed -n '/^set -euo/q; 2,$p' "$0"; exit 0 ;;
    *) echo "error: unknown option $arg" >&2; exit 2 ;;
  esac
done

EDITOR_CMD="$ENGINE/Engine/Binaries/Mac/UnrealEditor-Cmd"
if [[ ! -x "$EDITOR_CMD" ]]; then
  EDITOR_CMD="$ENGINE/Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor"
fi
if [[ ! -x "$EDITOR_CMD" ]]; then
  echo "error: no UnrealEditor-Cmd under $ENGINE/Engine/Binaries/Mac." >&2
  echo "       Install Unreal Engine 5.9 or set ENGINE=/path/to/UE_5.9" >&2
  exit 1
fi

# The project has C++ code: an unattended editor cannot open it until the editor module is built.
if ! compgen -G "$PROJECT_DIR/Binaries/Mac/UnrealEditor-NeonApex*.dylib" > /dev/null; then
  echo "==> Editor module not built yet; running build_editor.sh first"
  "$SCRIPT_DIR/build_editor.sh"
fi

LOG_DIR="$PROJECT_DIR/Saved/Logs"
mkdir -p "$LOG_DIR"
STAMP="$(date +%Y%m%d-%H%M%S)"

# Distance fields are not stored in the assets; building them here for every mesh only costs time.
RHI_ARGS+=("-ini:Engine:[/Script/Engine.RendererSettings]:r.GenerateMeshDistanceFields=False")

run_python() {
  local name="$1" script="$2" sentinel="$3"
  local log="$LOG_DIR/${name}-${STAMP}.log"
  echo "==> $name: $script"
  echo "    log: $log"
  local status=0
  "$EDITOR_CMD" "$UPROJECT" \
    -run=pythonscript -script="$script" \
    -traceautostart=0 -notraceserver -unattended -nosplash -nopause -NoSound -stdout -FullStdOutLogOutput \
    "${RHI_ARGS[@]}" 2>&1 | tee "$log" || status=$?
  if grep -q "${sentinel}: FAILED" "$log"; then
    echo "error: $name reported failures (see $log)" >&2
    grep -E "\[apex_(setup|import)\] (ERROR|error)" "$log" | head -40 >&2 || true
    return 1
  fi
  if ! grep -q "${sentinel}: OK" "$log"; then
    echo "error: $name did not finish (exit $status). Check $log" >&2
    return 1
  fi
  if [[ $status -ne 0 ]]; then
    echo "warning: editor exited with $status although $name reported OK (see $log)" >&2
  fi
  grep -E "${sentinel}: OK" "$log" | tail -1
}

# Import first: a freshly imported mesh has unbound slots, no distance LODs and its Nanite flag back on. The setup step makes the
# materials for what is imported, binds the slots and builds the LODs, so it has to come last.
if [[ $RUN_IMPORT -eq 1 ]]; then
  run_python apex_import "$PY_DIR/apex_import_assets.py" APEX_IMPORT
fi
if [[ $RUN_SETUP -eq 1 ]]; then
  run_python apex_setup "$PY_DIR/apex_setup.py" APEX_SETUP
fi
echo "==> Content ready. Open the editor with scripts/run_editor.sh"
