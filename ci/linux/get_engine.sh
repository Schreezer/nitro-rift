#!/usr/bin/env bash
# Fetch Unreal Engine 5.9 (Epic's public source release, no sign-in) into $1, with only what a Linux x86_64 build needs.
# Runs on a throwaway cloud runner. Nothing it downloads may be uploaded as a readable artifact or cache.
# Usage: ci/linux/get_engine.sh <dir> [compile|full]
#   compile  leaves out engine content (enough to compile)      full  also engine content (needed to cook)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
DIR="$1"; WHAT="${2:-full}"
TAG=5.9.0-release
LOG="${CI_LOG_DIR:-/tmp}/get_engine.log"
t0=$SECONDS
git -c advice.detachedHead=false clone -q --depth 1 --branch "$TAG" --filter=blob:none --sparse \
  https://github.com/UnrealEngine/UnrealEngine.git "$DIR"
cd "$DIR"
git sparse-checkout set --no-cone '/*' '!/Samples/' '!/Templates/' '!/Engine/Documentation/' 2>>"$LOG"
echo "source: $((SECONDS - t0)) s, $(du -sh --exclude=.git . | cut -f1)"

EX=(Win64 Win32 WinArm64 Windows Mac Android IOS TVOS VisionOS HoloLens LinuxArm64 linux-arm64 osx-x64 osx-arm64 win-x64
    win-arm64 /Samples /Templates /FeaturePacks /Engine/Documentation /Engine/Extras/Horde
    /Engine/Plugins/MetaHuman /Engine/Source/Programs/UnrealCloudDDC)
[[ "$WHAT" == compile ]] && EX+=(/Engine/Content)
ARGS=(--force --no-cache --threads=16)
for e in "${EX[@]}"; do ARGS+=("--exclude=$e"); done
t0=$SECONDS
Engine/Build/BatchFiles/Linux/GitDependencies.sh "${ARGS[@]}" >>"$LOG" 2>&1 || { tail -20 "$LOG"; exit 1; }
"$HERE/get_dep_files.py" "$PWD" Engine/Binaries/DotNET/EpicGames.Perforce.Native Engine/Source/Programs
echo "dependencies: $((SECONDS - t0)) s"

# Epic's compiler, unpacked while it downloads (no archive left on disk).
t0=$SECONDS
VER="$(sed -n 's/.*"MainVersion" *: *"\([^"]*\)".*/\1/p' Engine/Config/Linux/Linux_SDK.json)"
SDK=Engine/Extras/ThirdPartyNotUE/SDKs/HostLinux/Linux_x64
mkdir -p "$SDK"
curl -fsSL --retry 5 "https://cdn.unrealengine.com/Toolchain_Linux/native-linux-$VER.tar.gz" | tar xz -C "$SDK"
touch Engine/Build/OneTimeSetupPerformed
echo "compiler $VER: $((SECONDS - t0)) s"

# The build tool itself. The engine tree does not change after this, so its git history can go.
t0=$SECONDS
Engine/Build/BatchFiles/BuildUBT.sh >>"$LOG" 2>&1 || { tail -30 "$LOG"; exit 1; }
test -f Engine/Binaries/DotNET/UnrealBuildTool/UnrealBuildTool.dll
echo "build tool: $((SECONDS - t0)) s; $(df -h --output=avail / | tail -1) free"
