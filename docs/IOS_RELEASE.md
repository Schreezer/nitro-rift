# NITRO RIFT — iOS release candidate groundwork

**Status: source-level draft, NOT a signed or tested iOS build.** Public base: `21bc46556fda0b4750bd43a70009c92408cb7abc` (Unreal Engine 5.9). The public v0.1.0 release has Mac, Linux and ImportedArt downloads; no iOS artifact or iOS branch was visible at review time.

**Before merging:** there may be a newer unpublished iOS worktree or App Store Connect (ASC) record. Inspect and preserve it. Bring this draft and the separate airborne-handling change into a fresh integration worktree; reconcile rather than overwrite any existing mobile input, bundle identity, icon, device settings, or release pipeline. Do not merge desktop-only tests as iOS proof. No Apple account, signing certificate, App Store listing, or release has been modified.

## Candidate changes

- Add iOS to the project targets, both landscape orientations, native mobile Metal renderer instead of experimental/beta desktop rendering, and an initial mobile memory/quality baseline. Device profiles own resolution; no desktop TSR/MetalFX scaling, display-resizing, or 3 GB texture pool on phone. This is intentionally a candidate, **not** measured visual fidelity or fps. Deferred mobile shading is the first experiment because the two tracks use dynamic lighting, reflections and decals; inspect the cooked materials on device before tuning. Mac/Windows/Linux defaults remain unchanged.
- Safe-zone Slate menu/pause/results fitting, touch title entry, Back, safe-edge HUD metrics, and no exit-to-desktop action on iOS. The existing menu logic remains in place. Verify physical button sizing and layout rather than assuming desktop scaling is enough.
- Choose **Tap** or **Tilt** in Settings before a race or from Pause. Tap is the default. Hold an arrow and slide across the gap to reverse the turn. The newest steering finger takes priority. Lift it to return to the first thumb. Tilt uses screen-relative gravity with a neutral band and Low, Med or High sensitivity. If motion data drops out, steering centers immediately. After half a second without samples, lift your fingers to use the fallback arrows.
- Both touch modes accelerate automatically after GO. Tap START on the countdown for a timed launch. Brake overrides gas and nitro. Release and press nitro again after braking. Turn while holding DRIFT to slide or ROLL in the air. The nitro ring shows remaining charge. In Tilt, drift and brake are on the left and nitro is on the right. In Tap, use the left thumb for steering and the right for drift, brake or nitro. The upper camera icon cycles views. Tap Pause → Reset Car to return to the road during a race. Restart begins the race again.

## Build locally (no upload)

1. On the Mac, install the **iOS platform component** for the exact UE 5.9 engine and select a supported Xcode 26+ with the iOS 26+ **device** SDK. Apple requires this SDK baseline for submissions since April 28, 2026; it is not the same as the minimum device OS. UE 5.9's documentation lists an iOS 15+ floor, but this game may require a much newer model based on actual GPU/memory tests. Do not broaden device support before that evidence.
2. Inspect the existing local iOS project, previous app archives, and any ASC/TestFlight record read-only. Preserve the **actual existing** iOS ID and version sequence. The source candidate adopts the desktop's already documented `com.nitrorift.game`; it is **not verified to be the registered iOS ID**. Reconcile before any signing. No Team ID, key, password, or provisioning profile belongs in public git.
3. Create an isolated integration worktree or throwaway release clone. Restore the matching ImportedArt release archive as README describes; verify both maps, no placeholder cars/environment, all required textures/fonts/audio. Review licenses/attribution for final packaged contents; the existing THIRD_PARTY.md is a starting point, not proof of every asset in a private art archive. Existing owner code licensing remains unchanged.
4. Development build:
   ```bash
   scripts/package_ios.sh Development --check
   scripts/package_ios.sh Development
   ```
   It checks the host, tools, project identity, both maps, paint material, car references and every imported package in the current schema 2 manifest. Empty files and Git LFS pointers fail. Run `python3 scripts/verify_ios_archive.py --check-source` separately on any host with the full art checkout. It packages locally into a unique per-run output directory and does not install on a phone or upload. Set `ENGINE` if your UE path differs; `APEX_MAX_ACTIONS` controls build parallelism. On modern UE/Xcode the result may be an app or an Xcode archive, not necessarily an IPA.
5. Run the exact development build from Xcode on the iPhone/iPad and complete the matrix below. Correct release-only shader/material/save/audio/input issues before any submission. The integrated airborne branch must pass its own tests too.
6. On the **throwaway release worktree only**, run the repo's existing public-build plugin trim `python3 scripts/trim_plugins.py Game/NeonApex.uproject`. Check the trimmed editor can cook iOS and no runtime developer-tool modules are linked. Do not trim your live editor checkout or discard previously configured iOS plugins that are actually needed.
7. Import the existing/approved 1024x1024 opaque app icon using iOS Project Settings, check every Xcode asset slot and branded launch screen. The public repository didn't contain a verified iOS icon/launch/asset catalog; this draft does not fabricate one or overwrite local artwork. The script's default icon path is `Game/Build/IOS/Resources/Graphics/Icon1024.png`; use `APEX_IOS_MARKETING_ICON` for the actual imported source after verifying the compiled asset catalog. Use an existing valid local signing setup only. Generate Xcode's Privacy Report and ensure actual root app/SDK required-reason API declarations, data collection, endpoint usage and entitlements match. Do not declare “no data collected” just because the game appears offline.
8. Once those prerequisites are genuinely reviewed, use verified identity from step 2 (do not blindly reuse the example):
   ```bash
   APEX_IOS_EXPECTED_BUNDLE_ID=com.nitrorift.game APEX_IOS_RELEASE_REVIEWED=1 scripts/package_ios.sh Shipping --distribution --check
   APEX_IOS_EXPECTED_BUNDLE_ID=com.nitrorift.game APEX_IOS_RELEASE_REVIEWED=1 scripts/package_ios.sh Shipping --distribution
   ```
   The script accepts no arbitrary UAT arguments, deploy or upload commands. It requires an explicit review flag, the exact verified bundle ID, a trimmed plugin set, and icon preflight before asking UAT to produce a **local** distribution archive. If the engine archives into Xcode Organizer rather than the specified destination, select the new exact archive there and run the same gate manually:
   ```bash
   python3 scripts/verify_ios_archive.py /path/to/new.xcarchive --bundle-id com.nitrorift.game --distribution
   ```
   The gate checks signed app metadata (device SDK, versions, layout, family), cooked IoStore data, app icon declaration/catalog, root privacy manifest structure, signature/debug entitlement, and matching executable/dSYM UUIDs and nonempty DWARF debug info and line sections for every architecture. A matching UUID alone can survive missing object files. Verify symbolication of a known address before distribution. Use the exact source revision and cooking engine (set `ENGINE` or pass `--unrealpak`). The verifier invokes [UnrealPak -List](https://dev.epicgames.com/documentation/unreal-engine/zen-loader-in-unreal-engine?application_version=5.9) on the archived content containers, comparing package paths against the same source inventory. An unreadable listing, unsupported path format, incomplete container pair or missing package fails validation. Check the listing format on a native cook before relying on this gate. File presence cannot establish asset quality or runtime loading. It does not validate actual reasons, provisioning eligibility, build-number uniqueness, icon quality, or App Store acceptance. Never re-sign an archive by casually editing an already-signed plist.

## Release evidence matrix — all pending native execution

| Priority | Exact proof to capture |
|---|---|
| P0 Identity/build | Exact integrated SHA; existing ASC ID/version/build confirmed; supported Xcode/SDK; full Shipping cook; no missing assets, fallback materials, shader errors, editor-only modules, bad entitlement; local verifier and Xcode Organizer Validate App; App Store size estimate from archive/export per Apple limits. |
| P0 First run and lifecycle | Fresh install / existing local-save upgrade, cold title tap → garage → track select → race, pause → Settings → resume, restart, results → garage/next race. Repeat both landscape orientations; interruption, home/lock/control center, return and release all touch buttons (no stuck gas, nitro or drift); no exits to desktop / black launch. |
| P0 Controls | Check Tap and Tilt in both landscape orientations, tilt direction and response, tap-slide reversals, auto gas without free start rewards, brake and reverse, nitro timing, two-thumb drift and air roll, camera, Pause → Reset Car versus Restart, settings persistence and gamepad handoff. Account for the separate airborne patch's real incomplete-roll and safe-landing behavior. |
| P0 Small screens/input | Notched iPhone both directions, lowest intended supported iPhone, iPad 4:3, both orientations and iPadOS 26+ resized/multitasking windows. Apple's full-screen opt-out is deprecated; on iOS 27 SDK builds verify the scene lifecycle and window resizing, and do not rely on UIRequiresFullScreen. Touch buttons and menu controls remain within safe area, legible, reliably tappable (aim 44 pt min on phone); no overlapping or clipped status HUD, garage controls, result buttons or system gestures. Rework layout if needed; a scaled desktop view is not a reason to waive this. |
| P0 Real gameplay/quality | On each target class run both Harbor and Canyon (including AI/traffic, nitro, ramps, wreck/restart, several complete races). Compare device screenshots against intended art. No black or fallback materials, broken road decals/reflective surfaces, missing particles, clipping, shader compile stutter or audio dropouts. |
| P0 Sustained performance | Profile cold/warm load, 15+ minutes per device, capture frame times (p50/p95/p99), memory high-water/termination reports, thermal condition and battery. Target smooth 60 fps on the newest class, establish real acceptable 30/60 modes or restrict unsupported hardware before release. Do not infer phone fps from Mac/Linux. |
| P1 Distribution | TestFlight internal installation of exact signed build, crash/dSYM correlation, save retention after upgrade, offline-first game flow, shipping logging review and privacy report. Do not upload or submit without owner approval. |

The repo's desktop `-ApexKeys`, `-ApexQuickRace` and other scripts are helpful independent smoke tests, but not evidence of iOS multi-touch or on-device performance. Native external app/ASC status has not been inferred from public GitHub releases.

## Store readiness checklist (owner approval, no account changes here)

- Confirm marketing name, existing app record, version and unique build, device availability, developer team, signing/provision/agreements, and intended free/paid model. Prepare real touch-gameplay screenshots for supported iPhone and iPad sizes. Do not use desktop pictures as mobile screenshots.
- App Store metadata: support URL and working privacy policy URL, review notes, age rating questionnaire (racing and fictional crashes), content rights, encryption/export compliance, and localizations. Verify with actual shipped code/SDKs, not assumptions. No multiplayer, ads, account system or purchases are promised by this draft.
- Review final bundled art, fonts, music/audio and other asset rights, and UE licensing/release notification requirements, particularly if monetized. Maintain original Nitro identity; do not use another game's marks or assets. See THIRD_PARTY.md and approved source art; ensure required notices travel with distribution.
- After owner approves and all gates pass: Organizer Validate, then owner-authorized TestFlight upload, internal QA, review submission with exact build. This draft stops before those external actions.

Primary references checked for this draft: [Apple SDK submission baseline](https://developer.apple.com/support/upcoming-requirements/requirement-20260428a/), [UE 5.9 iOS requirements](https://dev.epicgames.com/documentation/unreal-engine/ios-ipados-and-tvos-development-requirements-for-unreal-engine), [UE modern Xcode archive workflow](https://dev.epicgames.com/documentation/unreal-engine/using-modern-xcode-in-unreal-engine), [UE iOS settings](https://dev.epicgames.com/documentation/unreal-engine/ios-settings-in-the-unreal-engine-project-settings), [UE mobile rendering](https://dev.epicgames.com/documentation/unreal-engine/mobile-rendering-and-shading-modes-in-unreal-engine), [Apple privacy manifests](https://developer.apple.com/documentation/bundleresources/privacy-manifest-files), [Apple build size reference](https://developer.apple.com/help/app-store-connect/reference/app-uploads/maximum-build-file-sizes/), [Apple App Review](https://developer.apple.com/app-store/review/), [Apple screenshots](https://developer.apple.com/help/app-store-connect/reference/app-information/screenshot-specifications/), [UE release form](https://www.unrealengine.com/release), [Apple window/resizing guidance](https://developer.apple.com/documentation/metal/managing-your-metal-app-window-in-ipados).

## Portable checks

Run on any development machine:

```bash
c++ -std=c++17 -Wall -Wextra -Werror -fsyntax-only scripts/tests/ios_touch_contract.cpp
c++ -std=c++17 -Wall -Wextra -Werror scripts/tests/ios_drive.cpp -o "$TMPDIR/nitro-drive" && "$TMPDIR/nitro-drive"
python3 -B scripts/tests/test_ios_release_gate.py
bash -n scripts/package_ios.sh
```

These verify input arbitration, source and archive inventory, UUID comparisons and metadata using synthetic fixtures and mocked tools. They neither compile Unreal-facing C++ nor sign, launch, profile or certify a release.
