# NITRO RIFT

(The code module and project file keep the working name `NeonApex`.)

An original arcade racer for macOS, built in Unreal Engine 5.9 with C++. You race eight cars through a neon
port city at night or a desert canyon at sunset, at speeds over 300 km/h. Nitro, drifts, jumps, barrel rolls,
near misses and takedowns all refill the nitro bar, so aggressive driving is how you go faster.

Every car, track, name and piece of UI is original. The game runs from code alone: cars are built from basic
shapes, tracks are spline meshes generated at runtime, the HUD is drawn on a canvas, menus are Slate, the
engine sound is a synth, and there are no input assets. A one-time Python step creates the materials and the
two maps. Real meshes from the asset repo (`assets-src/`) replace the placeholder cars once they are imported.

Design: [docs/GDD.md](docs/GDD.md). Code architecture and system contracts: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Controls

| Action | Keyboard | Gamepad |
|---|---|---|
| Throttle | W / Up | RT |
| Brake / reverse | S / Down | LT |
| Steer | A D / Left Right | Left stick |
| Drift (handbrake) | Space | RB / A |
| Nitro | Shift / N | LB / X |
| Air roll | Q / E (or A/D with Space held) | Right stick X |
| Respawn | R | Y |
| Camera (near, far, hood) | C | B |
| Pause | Esc / P | Start |

Nitro has three tiers. Hold it for a normal boost. Release it, then tap again while the bar pulses, for a
**Perfect** boost. Fire it with a full bar for a **Shockwave**, which knocks nearby cars aside.

## Requirements

- A Mac with Apple silicon. The project targets Metal SM6.
- Xcode, in the version the Unreal Engine 5.9 release notes ask for. Open it once to accept the license, then
  run `xcode-select -p` to check that the command line tools point at it.
- Unreal Engine 5.9, installed at `/Users/Shared/Epic Games/UE_5.9` (the launcher default). If it is
  somewhere else, set `ENGINE=/path/to/UE_5.9` for every script below.

### Installing UE 5.9 with a small footprint

In the Epic Games Launcher, go to Unreal Engine > Library, click **+** next to Engine Versions, pick 5.8, then
open **Options** before you install:

- Keep **Core Components**. Mac is the host platform, so it is always included.
- Untick **Starter Content**, **Templates and Feature Packs** and **Engine Source**. The project uses none of them.
- Untick **Editor symbols for debugging** unless you need to debug the engine. They take tens of GB.
- Under Target Platforms, untick everything (iOS, tvOS, Android, Linux, Windows). This project ships Mac only.

## Build and run

From the repo root:

```bash
scripts/build_editor.sh      # compile the NeonApexEditor target (first build takes a while)
scripts/setup_content.sh     # create materials and maps, import assets-src meshes (headless editor)
scripts/run_editor.sh        # open the project in Unreal Editor, then press Play
```

The editor opens the `Race` map, and Play starts a race with the default car and track. To go through the
menus, open `/Game/Maps/MainMenu` and press Play, or package the game.

You can run `setup_content.sh` again at any time. It rebuilds the material graphs in place and leaves maps
that already exist alone, apart from making sure each has a PlayerStart and the right GameMode. Useful flags:

| Flag | Effect |
|---|---|
| `--skip-setup` / `--skip-import` | run only one of the two steps |
| `--nullrhi` | for machines without a usable GPU session. Assets and maps are still made, but shader errors only show when the editor next opens. |
| `--scan` | import car folders even if `assets-src/manifest.json` does not exist yet |
| `--include-wip` | also import manifest entries marked `wip` |
| `--fresh` | rebuild `imported_assets.json` from scratch instead of merging |

Logs are written to `Game/Saved/Logs/apex_setup-*.log` and `apex_import-*.log`. Each run ends with an
`APEX_SETUP: OK` or `APEX_IMPORT: OK` line, and the script exits non-zero if either step fails.

You can also run `Game/Content/Python/apex_setup.py` from inside the editor with Tools > Execute Python
Script. It asks you to save the open level first.

## Test runs, beauty shots and perf

The game binary takes a few `-Apex*` flags (read by `AApexDirector`), so a race can run without the menus:

```bash
E="/Users/Shared/Epic Games/UE_5.9/Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor"
"$E" "$PWD/Game/NeonApex.uproject" -game -windowed -ResX=1920 -ResY=1080 \
     -ApexQuickRace -ApexTrack=neon_harbor -ApexCar=vanta -ApexAutoplay
```

| Flag | Effect |
|---|---|
| `-ApexQuickRace` | skip the menus and start a race |
| `-ApexTrack=<id>` / `-ApexCar=<id>` / `-ApexOpponents=<n>` | pick the track (`neon_harbor`, `solar_canyon`), car and AI count |
| `-ApexAutoplay` | an AI drives the player car |
| `-ApexShotEvery=<s>` / `-ApexShotPrefix=<p>` | take a screenshot every few seconds |
| `-ApexBeautyShots` | fly 12 fixed cameras per track, hide the HUD, take one shot each, then quit |
| `-ApexPerfLog` | log `ApexPerf:` frame, game, render and GPU times every 5 s, and dump a `ProfileGPU` pass breakdown at 30 s and on slow frames |
| `-ApexQuitAfter=<s>` | quit after that many seconds |

Screenshots go to `Game/Saved/Screenshots/MacEditor/`. Add `-stdout -FullStdOutLogOutput` and grep the output
for `ApexPerf`; `-log=` does not write a file in `-game` runs. `scripts/capture_world_shots.sh <phase>` runs
the beauty shots and perf log for both tracks and builds side-by-side sheets in `docs/screens/world-pass/`.
Close the editor first and run one game at a time, or the numbers mean nothing.

## Package

```bash
scripts/package_mac.sh               # Development build (logs and console available)
scripts/package_mac.sh Shipping      # release build
scripts/run_game.sh                  # open Packaged/Mac/NeonApex.app
scripts/run_game.sh --log -windowed -ResX=1600 -ResY=900   # run in the terminal with log output
```

Packaging runs UAT `BuildCookRun` (build, cook, stage, pak, IoStore, archive) into `Packaged/Mac/`. It
builds the editor first if it is out of date, because cooking needs it.

The build scripts cap Unreal Build Tool at 6 parallel compile actions so a shared Mac stays usable. Set
`APEX_MAX_ACTIONS=<n>` to change that.

## Clean

```bash
scripts/clean.sh                     # remove Game/Binaries, Intermediate, Saved, DerivedDataCache and Packaged
scripts/clean.sh --keep-packaged     # keep the packaged app
scripts/clean.sh --keep-saved        # keep Game/Saved (editor layout, logs, local save game)
scripts/clean.sh --dry-run           # list what would be removed
```

Source, config, content and `assets-src/` are never touched.

## Project layout

```
.
├── docs/
│   ├── GDD.md                      design: feel, numbers, cars, tracks
│   └── ARCHITECTURE.md             systems, file ownership, public C++ APIs
├── Game/                           the Unreal project
│   ├── NeonApex.uproject
│   ├── Config/                     DefaultEngine/Game/Input/Editor.ini
│   ├── Content/
│   │   ├── Python/
│   │   │   ├── apex_setup.py       creates /Game/NeonApex/Materials/* and /Game/Maps/{MainMenu,Race}
│   │   │   └── apex_import_assets.py   imports assets-src meshes and textures
│   │   ├── NeonApex/Materials/     generated M_Apex_* materials
│   │   ├── NeonApex/Imported/      generated imports from assets-src
│   │   ├── NeonApex/Data/imported_assets.json   car id -> imported mesh paths, read by C++
│   │   └── Maps/                   generated MainMenu and Race maps
│   └── Source/NeonApex/            C++ module (prefix Apex)
│       ├── Public/  Private/
│       │   ApexTypes, ApexCatalog, ApexGameInstance, ApexSaveGame   core data and session state
│       │   ApexVehicle, ApexPlayerController, ApexInputConfig       arcade physics, input
│       │   ApexVehicleFXComponent, ApexParticlePool, ApexEngineAudioComponent, ApexSfx   feel: camera, particles, sound
│       │   ApexTrack, ApexTrackLayouts, ApexTrackPieces, ApexEnvironment, ApexScenery    tracks and world
│       │   ApexRaceGameMode, ApexRaceGameState, ApexAIDriverComponent, ApexTraffic*     race rules, AI, traffic
│       │   ApexHUD, ApexMenuGameMode, ApexMenuWidgets, ApexUIStyle                      HUD and menus
├── scripts/                        build_editor, setup_content, run_editor, package_mac, run_game, clean
├── assets-src/                     asset source repo (separate git repo, read-only from here)
└── Packaged/                       packaged builds (git-ignored)
```

## Materials

`apex_setup.py` makes seven materials. C++ loads them through `ApexAssets::*` and falls back to the engine's
`BasicShapeMaterial` if they are missing, so the game still runs before the script has been run, just flat-shaded.

| Material | What | Parameters |
|---|---|---|
| `M_Apex_Paint` | clear-coat car paint | `Color`, `Metallic` 0.6, `Roughness` 0.25, `ClearCoat` 1, `ClearCoatRoughness`, `EmissiveStrength` |
| `M_Apex_Emissive` | unlit glow; on instanced meshes, custom data 0-2 tint it and 3 scales it | `Color`, `EmissiveStrength` 20 |
| `M_Apex_Road` | wet dark asphalt with lane dashes every 4.5 m, solid edge lines and an edge glow. UV U = metres from the left edge, V = metres along. | `Color`, `LineColor`, `GlowColor`, `EmissiveStrength`, `Roughness` 0.35, `RoadWidth`, `LaneWidth`, `DashLength`, `DashGap` |
| `M_Apex_Glass` | dark translucent glass, opaque at grazing angles | `Color`, `Opacity`, `Roughness` |
| `M_Apex_Smoke` | translucent unlit particles; instance custom data 0-2 = RGB, 3 = alpha | `Color`, `Opacity`, `UVFalloff` (0 for spheres, 1 for quads) |
| `M_Apex_Ground` | dark ground with a faint world-aligned neon grid | `Color`, `GlowColor`, `EmissiveStrength`, `GridSize` |
| `M_Apex_SpeedPP` | post process: radial blur toward the centre, speed lines, nitro colour split and tint | `SpeedAmount` 0-1, `NitroAmount` 0-1 |

### World and car materials

Two more scripts run from `apex_setup.py` after the seven base materials:

- `apex_world_materials.py` builds 13 world masters (`M_W_*`: building facades, glass, neon signs, road, rock,
  foliage and more) and about 144 instances named `MI_W_<group>__<slot>`, falling back to `MI_W_<slot>`.
- `apex_car_materials.py` builds the car masters (paint with flakes and a clear coat, glass, chrome, carbon,
  lights, exhaust heat) and `MI_Car_<Car>_<Slot>`, falling back to `MI_Car_<Slot>`.
- `apex_bind_slots.py` runs last. It points every imported mesh's material slots at those instances and saves
  the meshes. Without it the meshes keep references to per-FBX materials that were never imported, which
  gives about 1100 `LoadErrors` at startup and breaks a clean cook. To run it on its own, headless:
  `UnrealEditor Game/NeonApex.uproject -run=pythonscript -script=<file that imports apex_bind_slots and calls run()> -nullrhi`.

## Asset pipeline (assets-src)

`assets-src/` is a separate repo where the art is made in Blender and exported following
`assets-src/CONVENTIONS.md`: centimetres, Z up, cars facing +X, `SM_<Name>_Body.fbx` and
`SM_<Name>_Wheel.fbx` per car, plus `car.json` metadata. It publishes `assets-src/manifest.json`.

`scripts/setup_content.sh` runs `apex_import_assets.py`, which:

1. Reads `manifest.json`. The reader is tolerant: a list or `{"assets": [...]}` of entries with `id`,
   `category` (car, wheel, prop, environment, track, ui, vfx, texture), `path`/`file`/`files` relative to
   `assets-src`, and optional `scale`, `car_id`, `role` and `status`. Entries marked `wip` are skipped.
2. Imports FBX, GLB, GLTF and OBJ meshes and PNG, JPG, TGA, EXR and HDR textures into
   `/Game/NeonApex/Imported/<category>/<id>`, replacing earlier imports. It prefers FBX over GLB for the
   same asset, skips skeletal `SK_*` files (the arcade car uses static meshes), and loads `_LOD1..3` files
   into the body mesh's LOD slots. Normal maps get OpenGL-to-DirectX green flip and normal-map compression.
   ORM and mask maps are set to linear.
3. Writes `Game/Content/NeonApex/Data/imported_assets.json`:

   ```json
   {
     "cars":  { "kestrel": { "body": "/Game/NeonApex/Imported/car/kestrel/SM_Kestrel_Body.SM_Kestrel_Body",
                             "wheel": "/Game/NeonApex/Imported/car/kestrel/SM_Kestrel_Wheel.SM_Kestrel_Wheel",
                             "meta": { "...": "car.json contents" } } },
     "props": { "cone": "/Game/NeonApex/Imported/prop/cone/SM_Prop_Cone.SM_Prop_Cone" }
   }
   ```

   Car ids are matched to the game's garage ids (`sparrow`, `bulldog`, `kestrel`, `hexrunner`, `vanta`,
   `ironclad`, `novazero`, `phantomx`) by name. A manifest `car_id` field, or `--alias src=dst` on the
   script, overrides the match. At startup, C++ reads the file and sets each car's `BodyMesh` and `WheelMesh`.
   Cars without an entry keep their placeholder body.

The importer also:

- builds Nanite only for large static meshes (over 5000 triangles), and never for cars: their translucent glass
  does not render under Nanite;
- copies data files (layout and anchor JSON) to `Content/NeonApex/Data/src/<group>/` so the game can read
  them after packaging;
- leaves out groups that the asset thread has not marked ready.

The importer only reads from `assets-src/` and refuses to write there. To preview what it would do without
Unreal, run `python3 Game/Content/Python/apex_import_assets.py --dry-run`.

## Troubleshooting

- **"NeonApex could not be compiled" or missing modules when opening the editor.** Run `scripts/build_editor.sh`.
  The editor cannot build C++ for you on Mac.
- **Everything is flat grey or white.** The materials have not been generated. Run `scripts/setup_content.sh`.
- **The setup log has shader compile errors.** They name the material and the Custom node. The HLSL is in
  `apex_setup.py`. Fix it and run the script again.
- **The engine is not in the default location.** Run, for example, `ENGINE="$HOME/UE_5.9" scripts/build_editor.sh`.
