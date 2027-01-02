#!/usr/bin/env bash
# Cook and package the game with the engine this runner has already built, then lay out the download folder.
# Usage: ci/linux/package.sh <output dir>      gives <output dir>/NitroRift-Linux-x64/
# Env: UE (engine), PROJECT (.uproject), CI_LOG_DIR
set -euo pipefail
OUT="$1"; mkdir -p "$OUT" "$CI_LOG_DIR"
REPO="$(cd "$(dirname "$0")/../.." && pwd)"
LOG="$CI_LOG_DIR/package.log"
sed -i 's/bAutoStartServer=True/bAutoStartServer=False/' "$REPO/Game/Config/DefaultEditorPerProjectUserSettings.ini"
export uebp_LogFolder="$CI_LOG_DIR/uat"
t0=$SECONDS
"$UE/Engine/Build/BatchFiles/RunUAT.sh" BuildCookRun -project="$PROJECT" -target=NeonApex -platform=Linux \
  -clientconfig=Shipping -skipbuild -skipbuildeditor -cook -stage -pak -iostore -compressed -nodebuginfo \
  -archive -archivedirectory="$OUT/archive" -AdditionalCookerOptions="-traceautostart=0 -notraceserver" \
  -nop4 -utf8output -unattended >"$LOG" 2>&1 && S=0 || S=$?
grep -E 'Packages Cooked|Peak Used physical|Cook command time|BUILD (SUCCESSFUL|FAILED)|ExitCode=' "$LOG" | cut -c1-200 | tail -8 || true
echo "::notice::package: exit $S after $(( (SECONDS - t0) / 60 )) min"
# Unreal ships a grey stand-in for a material that does not compile, and still calls the cook a success.
M=0; "$REPO/ci/linux/material_errors.py" "$LOG" || M=1
# Without the art (a rehearsal) materials miss their textures: look at the reasons above, but carry on.
if [[ $M == 1 ]]; then
  if [[ -f "$HOME/art_ok" ]]; then echo "::error::materials failed to compile"; S=1; else echo "::notice::materials failed, rehearsal without the art"; fi
  # The raw lines around the first three, in case the summary misses something.
  grep -m3 -A6 'Failed to compile Material' "$LOG" | cut -c1-260 || true
fi
grep -oE 'dependency on package /Game/[^ ]+ which does not exist' "$LOG" | sort -u >"$CI_LOG_DIR/missing.txt" || true
echo "references to missing game packages: $(wc -l <"$CI_LOG_DIR/missing.txt")"; head -50 "$CI_LOG_DIR/missing.txt"
if [[ $S != 0 ]]; then
  echo "--- errors"; grep -E 'Error:|ERROR:|Exception|Killed|out of memory' "$LOG" | cut -c1-300 | sort -u | head -40
  # The packaging tool's own messages (no engine source): the last lines before it gave up.
  echo "--- end of the packaging log ($(wc -l <"$LOG") lines)"; grep -vE '^Log[A-Z]|^\s*$' "$LOG" | tail -60 | cut -c1-300
  echo "--- end of the cook log"; grep -hE '^(\[[^]]*\])*Log[A-Za-z]*: (Error|Warning|Fatal|Display)' "$LOG" | tail -15 | cut -c1-300; exit 1
fi

D="$OUT/NitroRift-Linux-x64"
[[ -d "$OUT/archive/Linux" ]] || { echo "::error::no archive"; ls "$OUT/archive"; exit 1; }
mv "$OUT/archive/Linux" "$D"
mv "$D/NeonApex.sh" "$D/NitroRift.sh"
cp "$REPO/LICENSE" "$REPO/THIRD_PARTY.md" "$D/"
cp "$REPO/ci/linux/README.txt" "$D/README.txt"
# The players' terms are Chirag's to approve: ci/linux/PLAYER_TERMS.txt holds his approved text. Until then the build says so and
# must not be published (the publish workflow refuses it).
if [[ -s "$REPO/ci/linux/PLAYER_TERMS.txt" ]]; then
  sed -i -e "/@@PLAYER_TERMS@@/{r $REPO/ci/linux/PLAYER_TERMS.txt" -e 'd}' "$D/README.txt"
else
  echo "::warning::no approved player terms yet: this package must not be published"
fi
chmod +x "$D/NitroRift.sh" "$D/NeonApex/Binaries/Linux/NeonApex-Linux-Shipping"
# The names of everything cooked, to compare with the other platforms (names only, handed out with the package).
mkdir -p "$HOME/up"; (cd "$(dirname "$PROJECT")/Saved/Cooked/Linux" && find . -type f \( -name '*.uasset' -o -name '*.umap' \) | sed 's|^\./||' | sort) >"$HOME/up/cooked.txt" || true
echo "::notice::cooked files: $(wc -l <"$HOME/up/cooked.txt"), $(grep -c '^NeonApex/' "$HOME/up/cooked.txt" || true) of the game"
# Fonts and interface pictures of the engine: every one must be inside, or the game shows no text.
LIST="$(cat "$D"/Manifest_UFSFiles_*.txt | tr '\\' '/' | grep -oE 'Engine/Content/Slate/[^[:space:]]+\.(ttf|png|svg)' | sort -u || true)"
WANT="$(cd "$UE" && find Engine/Content/Slate -type f \( -name '*.ttf' -o -name '*.png' -o -name '*.svg' \) | sort -u)"
MISSING="$(comm -13 <(echo "$LIST") <(echo "$WANT") | grep -v ' ' || true)"
echo "::notice::engine fonts and interface pictures: $(echo "$LIST" | grep -c . || true) packed of $(echo "$WANT" | wc -l)"
if echo "$MISSING" | grep -q 'Fonts/'; then echo "::error::fonts are missing from the package"; ls "$D"; echo "$MISSING" | head; exit 1; fi
# Online races go over TLS: without the list of trusted certificates no connection can work.
CERT="$(cat "$D"/Manifest_*.txt | tr '\\' '/' | grep -oE '[^[:space:]]*Certificates/[^[:space:]]*\.pem' | sort -u | tr '\n' ' ' || true)"
if [[ "$CERT" == *cacert.pem* ]]; then echo "::notice::certificates packed: $CERT"; else echo "::error::no cacert.pem in the package"; exit 1; fi
rm -f "$D"/Manifest_*.txt
# Nothing but the game may leave this machine.
BAD="$(find "$D" -type f \( -name '*.debug' -o -name '*.sym' -o -name '*.cpp' -o -name '*.h' -o -name '*.usf' -o -name '*.ush' \
  -o -name '*.cs' -o -name '*.a' -o -name '*.o' -o -name 'UnrealEditor*' -o -name 'libUnrealEditor*' \) | head)"
[[ -z "$BAD" ]] || { echo "::error::files that must not ship:"; echo "$BAD"; exit 1; }
echo "--- what ships"; find "$D" -type f -printf '%s %P\n' | sort -rn 2>/dev/null | sed -n 1,40p; du -sh "$D"
