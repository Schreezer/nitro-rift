# NITRO RIFT

(The code module and project file keep the working name `NeonApex`.)

An original arcade racer for macOS, built in Unreal Engine 5.9 with C++. You race ten cars through a neon
port city at night or a desert canyon at sunset, at speeds over 300 km/h. Nitro, drifts, jumps, barrel rolls,
near misses and takedowns all refill the nitro bar, so aggressive driving is how you go faster.

Every car, track, name and piece of UI is original. The game runs from code alone: cars are built from basic
shapes, tracks are spline meshes generated at runtime, the HUD is drawn on a canvas, menus are Slate, the
engine sound is a synth, and there are no input assets. A one-time Python step creates the materials and the
two maps. Real meshes from the asset repo (`assets-src/`) replace the placeholder cars once they are imported.

Design: [docs/GDD.md](docs/GDD.md). Code architecture and system contracts: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

![Drifting past the shops in Neon Harbor](docs/screens/readme/harbor_drift.jpg)
![Solar Canyon at sunset](docs/screens/readme/canyon.jpg)
![The start in Neon Harbor](docs/screens/readme/harbor_start.jpg)

## Play it

You need a Mac with Apple silicon and macOS 14 or later. It has only been tested on an M1 Max with macOS 27.

1. Download `NitroRift-Mac-AppleSilicon.zip` from [Releases](https://github.com/Schreezer/nitro-rift/releases/latest) and unzip it.
2. Open `NeonApex.app`. The app is not notarized by Apple, so macOS blocks it the first time. Go to
   System Settings > Privacy & Security, scroll down and click **Open Anyway**.

**Linux x64 (experimental).** Download `NitroRift-Linux-x64.tar.gz` from the same page, extract it, open the folder and run
`./NitroRift.sh`. It needs a recent Vulkan driver. It has been tested on Ubuntu 24.04 and 26.04 with software graphics only.

This is a work in progress: expect rough edges.

## Campaign (development)

Choose **Campaign** from the main menu to start First Lights. Finishing opens the next event. Each event
shows a driving lesson, its minimum payout and two optional challenges. Fit parts for the current ride
or open the garage from the same screen. **Race** still lets you choose your own track and rules.
All credits come from playing. See the [tour, rewards and save guide](docs/campaign.md).

## Online races

Choose **ONLINE** in the main menu to race 2-8 drivers on Neon Harbor. Quick Match finds other drivers, or create a room and share its eight-digit code. Mac, Linux and iPhone players race together. Everyone drives the same stock car, cars do not touch, and online results do not change credits, XP or records. See [online/README.md](online/README.md) for how it works.

Multiplayer is new and has been tested on few home connections. The service runs on a small free allowance: about 40 full grids or 150 duels a day. When it is used up the game says when new races open. Downloads up to v0.1.1 are offline only.

## Controls

| Action | Keyboard | Xbox pad | PS5 pad |
|---|---|---|---|
| Throttle | W / Up | RT | R2 |
| Brake / reverse | S / Down | LT | L2 |
| Steer | A D / Left Right | Left stick | Left stick |
| Drift (handbrake) | Space | RB / A | R1 / Cross |
| Nitro | Shift / N | LB / X | L1 / Square |
| Barrel roll in the air | Q / E (or A/D with Space held) | Right stick X | Right stick X |
| Flat spin in the air | A D, pressed again after take-off | Left stick | Left stick |
| Respawn | R | Y | Triangle |
| Camera (near, far, hood) | C | B | Circle |
| Pause | Esc / P | Start | Options |

Gamepads rumble (Settings > CONTROLLER RUMBLE). On a DualSense the triggers push back too: R2 firms up with speed, stiffens
under nitro, knocks at each gear change and goes slack in the air; L2 is a firm pedal that hammers like anti-lock brakes. The
light bar wears the car's colour, burns with the nitro and flashes red in a wreck. The code is `UpdateRumble` and
`UpdateTriggers` in `ApexPlayerController.cpp`, and `ApexPadMac.cpp`; `apex.Pad.Rumble 2` logs what is sent. The packaged app needs the
Bluetooth and USB entitlements that `scripts/package_mac.sh` adds, or macOS hides every gamepad from it.

A wreck costs 2.0 s, always, and the car starts again from a standstill where it was hit (a wreck right before a jump restarts
after the landing, because there is no room left for a run-up). Nothing can hit it until it is
back at 140 km/h (3 to 9 s), no rival takes the player out for 12 s, and a restart just before a gap gets the push it needs to clear it.

Nitro has three tiers. Hold it for a normal boost. Release it, then tap again while the bar pulses, for a
**Perfect** boost. Fire it with a full bar for a **Shockwave**, which knocks nearby cars aside.

## Requirements

- A Mac with Apple silicon. The project asks for Metal SM6, but on the M1 Max with macOS 27.2 it is developed on, the engine
  does not take it and logs `Falling back to SM5`: the game runs as `METAL_SM5`. That means cascaded shadow maps instead of
  virtual ones and no Nanite, so budgets, LODs and shadow settings have to be right without them. Check a log with
  `grep shaderplatform`.
- Xcode, in the version the Unreal Engine 5.9 release notes ask for. Open it once to accept the license, then
  run `xcode-select -p` to check that the command line tools point at it.
- Unreal Engine 5.9, installed at `/Users/Shared/Epic Games/UE_5.9` (the launcher default). If it is
  somewhere else, set `ENGINE=/path/to/UE_5.9` for every script below.

### Installing UE 5.9 with a small footprint

In the Epic Games Launcher, go to Unreal Engine > Library, click **+** next to Engine Versions, pick 5.9, then
open **Options** before you install:

- Keep **Core Components**. Mac is the host platform, so it is always included.
- Untick **Starter Content**, **Templates and Feature Packs** and **Engine Source**. The project uses none of them.
- Untick **Editor symbols for debugging** unless you need to debug the engine. They take tens of GB.
- For Mac-only development, omit optional target platforms. To prepare an iOS package, also install the iOS platform component; see [iOS release readiness](docs/IOS_RELEASE.md).

## Build and run

The imported cars, scenery and textures (1.4 GB) are not in git. Download
[`NitroRift-ImportedArt.zip`](https://github.com/Schreezer/nitro-rift/releases/download/v0.1.0/NitroRift-ImportedArt.zip) from v0.1.0 and
unzip it in the repo root, so that `Game/Content/NeonApex/Imported/` exists. Then unzip
[`NitroRift-CarBodies.zip`](https://github.com/Schreezer/nitro-rift/releases/download/v0.2.0/NitroRift-CarBodies.zip) from v0.2.0 over it. Without it the game falls back to placeholder shapes. Then, from the repo root:

```bash
scripts/build_editor.sh      # compile the NeonApexEditor target (first build takes a while)
scripts/run_editor.sh        # open the project in Unreal Editor, then press Play
```

The materials and maps are already in the repo. `scripts/setup_content.sh` rebuilds them and imports the art again from
`assets-src/`, the art source repo, which is not published. You only need it when you change the material scripts or the art
(`--skip-import` runs it without `assets-src/`).

The editor opens the `Race` map, and Play starts a race with the default car and track. To go through the
menus, open `/Game/Maps/MainMenu` and press Play, or package the game.

`setup_content.sh` imports the meshes first and then builds materials, slot bindings, distance LODs and maps, because a fresh import
drops the last three. After importing single meshes by hand (`APEX_IMPORT_ONLY=<name,...>`), run it with `--skip-import`.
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

Unreal records every run to `~/UnrealEngine/UnrealTrace` by itself, about 220 MB each. The scripts here switch that off, and so does
`scripts/editor_lock.sh` when it starts the editor directly. When you start the editor by hand, add `-traceautostart=0 -notraceserver`.
To record on purpose, leave those two out and pass `-trace=cpu,gpu,frame -tracefile=<file>`.

The game binary takes a few `-Apex*` flags (read by `AApexDirector`), so a race can run without the menus:

```bash
E="/Users/Shared/Epic Games/UE_5.9/Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor"
"$E" "$PWD/Game/NeonApex.uproject" -game -windowed -ResX=1920 -ResY=1080 \
     -ApexQuickRace -ApexTrack=neon_harbor -ApexCar=vanta -ApexAutoplay
```

| Flag | Effect |
|---|---|
| `-ApexQuickRace` | skip the menus and start a race |
| `-ApexTrack=<id>` / `-ApexCar=<id>` / `-ApexOpponents=<n>` / `-ApexLaps=<n>` | pick the track (`neon_harbor`, `solar_canyon`), car (ids under [Asset pipeline](#asset-pipeline-assets-src)), AI count and laps. A car you do not own is bought for you. |
| `-ApexNoTraffic` | no race traffic cars (the world's side traffic still runs) |
| `-ApexAutoplay` | an AI drives the player car. Also turns on the set-piece logs below. |
| `-ApexShotEvery=<s>` / `-ApexShotPrefix=<p>` | take a screenshot every few seconds, named `<p>_race_000.png` and so on |
| `-ApexSeqAt=<m,m,..>` / `-ApexSeqTime=<s,s,..>` | save consecutive frames (`<p>_seq<i>_<nnn>.png`) when the player passes those lap distances, or at those seconds, on a fixed step. `-ApexSeqFrames=<n>` (60) and `-ApexSeqFps=<f>` (60) set the length. For checking flicker and motion. |
| `-ApexShotRes=<W>x<H>` | screenshot size, for example `2560x1440`. Defaults to `-ResX`/`-ResY`. When the window is not that size, shots go through `HighResShot`, which renders the view at exactly that size. |
| `-ApexBeautyShots` | fly 12 fixed cameras per track (the hero car posed in each), hide the HUD, take one shot each, then quit. Shots are `<p>_<track>_<nn>_<camera>.png`. |
| `-ApexBeautyOnly=<a,b>` | shoot only the named beauty cameras (for tuning one shot) |
| `-ApexBeautySettle=<s>` | seconds each beauty camera renders before its shot (default 5, the first camera gets 6) |
| `-ApexBeautyProbe` | beauty run diagnostics: log every mesh the camera sits inside, what blocks the line to the car or the look target, and the pooled lights lit at each shot |
| `-ApexLensTest` | beauty run: after the cameras, four more shots (`<p>_lens_{flyer,car}_{on,off}.png`) that chase a flyer and a side-traffic car with the lens clearance on and off. The log says how many updates were hidden and how many instances were restored. |
| `-ApexSetPieceLog` | log the set-piece gates (road probes at each lip and landing, boost and launch governors), AI wrecks, and takeoff and landing lines. `-ApexAirLog` adds player flight samples every 0.1 s. |
| `-ApexPerfLog` | log `ApexPerf:` frame, game, render and GPU times every 5 s, and dump a `ProfileGPU` pass breakdown at 30 s and on slow frames. `gpu` includes MetalFX; `render` includes waiting for the GPU. The summary has the best quartile (p25), which is the number to compare on a shared Mac. |
| `-ApexPerfAB=<file>` | with `-ApexPerfLog`: interleaved A-B-B-A comparison of console-variable changes (`label \| apply \| undo \| frames per block`). The way to prove a 0.2 ms saving on a busy Mac: accept a line only if its 95% interval excludes 0 and `[null]` reads within 0.1 ms. |
| `-ApexPerfCapped` | with `-ApexPerfLog` or `-ApexPerfAB`: vsync and a 60 fps cap, whatever the settings file says. Without it measuring runs switch both off, for that run only. |
| `-ApexPerfNoDump` | with `-ApexPerfLog`: no `ProfileGPU` dumps. Use it for pass/fail runs, at the size people play: `-ResX=2992 -ResY=1870 -ForceRes -ApexVideoMode=2`. |
| `-ApexQuitAfter=<s>` | quit after that many seconds |
| `-ApexQuitAtFinish` | quit once every car is home, or 20 s after the player, when the `ApexRace: RESULT`, `COMPANY` (how close the race was) and `SCORE` lines have been written |
| `-ApexRestartTest` | restarts the race out of every state (flyby, countdown, wreck slow motion, pause, in the air, victory lap), then quits to the menu; `ApexRestart:` logs what each new race found |
| `-ApexHints` | show the first-race hints whatever the save says (they stop after three races) |
| `-ApexTrackSwitch=<s>` | after that long in a race, start one on the next track, again and again, and log the meshes, textures and memory the game holds each time (leak test). Do not combine it with `-ApexTrack`: every race map would select that track again. |
| `-ApexDrive=<script>` (`-ApexDriveCsv=<file>`) | scripted driving with `-ApexQuickRace` and without `-ApexAutoplay`: the same inputs at the same metre of road in every run. Places cars, holds throttle, steering, drift and nitro for a time, takes shots and sequences, or lets a simulated person drive a whole race. The commands are listed at the top of `ApexDriveTest.cpp`. Every frame of car and camera goes to the CSV (default: `<script>.csv`). |
| `human <s\|race> [skill]` | command in an `-ApexDrive` script: a simulated person at the keyboard drives for that long, or to the flag. Keys are down or up, 0.15-0.3 s late, on a line that wanders; skill 0..1. Logs `ApexHuman:` (places, wrecks, wall hits, drifts, takedowns). |
| `torture` / `throw <0..13>` | commands in an `-ApexDrive` script: throw all eight cars into every state a race can leave a car in (roof, side, over the wall, under the road, ...) all round the lap and time each recovery (`ApexTorture:`) / put the player's car into one of those states |
| `cmd <console command>` / `traffic <m> <lane cm> <km/h> [0\|1\|2]` | commands in an `-ApexDrive` script: run a console command at that point / a civilian car (sedan, van, box truck) that far ahead of the player |
| `-ApexKeys=<file>` | plays the whole game from a text file with real key, gamepad and mouse events: `key Enter`, `key Gamepad_DPad_Down`, `click 0.2 0.5` (fractions of the window), `wait racing` (or `title`, `main`, `campaign`, `garage`, `track`, `settings`, `prerace`, `countdown`, `paused`, `finished`, `results`), `sleep 1.5`, `shot <name>`, `burst <name> 8` (eight frames in a row), `until 1200` (metres driven), `photo <name> ...` (a picture of the race without HUD from a place beside the car), `cmd <console command>`, `save`, `quit`. The log says how long every wait took. The format is at the top of the block in `ApexGameInstance.cpp`; the system's own mouse pointer is not touched. |
| `-ApexSaveSlot=<name>` / `-ApexFreshSave` / `-ApexGrantCredits=<n>` | use another save slot than the player's / start it from scratch / add credits once at boot. Give every scripted run its own slot. |
| `-ApexTimeDilation=<x>` | run the game faster or slower (soak tests) |
| `-ApexRain` | start with rain on (`apex.World.Rain` -1 honours it) |
| `-ApexWorldDensity=<x>` | sets `apex.World.Density` at startup |
| `-ApexNoRoadDecals` | no road decals or drains (same as `apex.RoadDecals 0`) |
| `-ApexWheelTest[=<steps>]` | wheel close-ups: drives the player car through scripted wheel states (`rest`, `<n>kmh`, `launch`, `nitro`, `brake`, `stop`, `lock`, `drift`, `air`, `reverse`, `wreck`, `ai`, `traffic`, `side`, `ramp`, `probe`) with a camera beside one wheel, takes consecutive frames of each, then quits. Add `-ApexWheelCars=<id,id\|all>`, `-ApexWheelIndex=<0..3>`, `-ApexWheelDist=<cm>`, `-ApexWheelNoShots`. `drift@0` films wheel 0 in that step. `probe` films an AI car (`-ApexWheelProbe=<car id>`) and hides one more part touching its wheel in every shot. Use `-UseFixedTimeStep -FPS=60` so the shots are one frame apart. |
| `-ApexWheelCsv=<file>` / `-ApexWheelLog=<s>` | every frame of every wheel (road speed / radius, drawn turn rate, slip, blur, steer, height); with `-ApexWheelLog` it records all cars of a normal race; add `-ApexWheelPerf` to toggle the spinning rims every 12 frames and log their GPU cost |
| `-ApexAudioCapture=<s>` (`-ApexAudioCaptureDelay=<s>`) | record that many seconds of audio to `Game/Saved/AudioCapture/<prefix>_<map>_<stem>.wav`: one file per stem (player engine, AI engines, synthesized 2D and 3D effects, music, and the sample layer's `sample_player`, `sample_world`, `sample_car` loops and `sample_places`) and `master`, the real output bus after spatialization and the limiter. The speakers stay silent unless `-ApexAudioAudible` is given. When the window is not focused, add `"-ini:Engine:[Audio]:UnfocusedVolumeMultiplier=1.0"`. Works with `-nullrhi`. |
| `-ApexSampleTest` / `-ApexSampleToggle=<s>` | in a race: play every recorded sound of this track once, alone, one after the other / switch between recorded and synthesized sounds every s seconds |
| `-ApexAudioLog` | log every one-shot, engine voice start and stop, and every 2 s the voice counts, render cost and master peak |
| `-ApexAudioMute` / `-ApexNoMusic` / `-ApexMusicVolume=<x>` | silence the device (capture still works) / no music / music level |
| `-ApexMenuScreen=<main\|campaign\|garage\|track\|settings>` | menu map: open that screen after a second, for menu screenshots |
| `-ApexGarageCycle=<s>` | menu map, on the garage screen: step to the next car every few seconds |

A menu screenshot run looks like this: `-ApexMenuScreen=garage -ApexGarageCycle=3 -ApexShotEvery=3 -ApexQuitAfter=40`.

**Window size.** In windowed mode the engine shrinks a `-ResX`/`-ResY` window that does not fit the desktop work
area. On a Retina laptop desktop, 1920x1080 became 1280x720, every shot came out at 1280x720, and the 1280x720 was
then saved in `Game/Saved/Config/MacEditor/GameUserSettings.ini`. The director asks for the `-ResX`/`-ResY` size
again once the game is up (`r.setres`, which skips that fit), and logs `ApexDirector: viewport WxH` or the resize
it asked for. If the window still is not the right size, shots fall back to `HighResShot`. Adding `-ForceRes` to
the command line skips the fit from the start. Perf numbers are only comparable at the same window size.

### Video modes and the image lab

The window always uses the display's real pixels, so the HUD and menus are drawn at native size. Settings > RESOLUTION
picks how the 3D view is made (`ApexVideo.cpp`): it is shaded at a fixed number of lines (Sharp: 1300 while the GPU proves it has room, else 1040), rebuilt to the
window by the MetalFX temporal scaler (`ApexUpscaler.cpp`; Unreal's TSR is the fallback on Macs without it), and drops in
5% steps toward a floor while the GPU misses 60 fps. The choice is saved in `GameUserSettings.ini` `[ApexVideo]`.

| Flag / variable | Effect |
|---|---|
| `-ApexVideoMode=<0-3>` | Fast, Balanced, Sharp, Ultra for this run only |
| `-ApexPresentLog` | every 10 s, how many display refreshes each picture really stayed on screen (1, 2, 3, 4, 5 or more). An even 60 fps on a 120 Hz panel is all twos. |
| `-ApexPresentAB` | the same log while `apex.Video.EvenFrames` switches on and off every 10 s |
| `-ApexVideoCsv=<file>` | one row per frame: `time,frame_ms,gpu_ms,lines,fast,slow,metalfx_ms,mach_s,toggle` (`lines` = 3D lines shaded, `fast` and `slow` = the two GPU averages dynamic resolution steers by, `mach_s` = the clock of system traces, `toggle` = side of `-ApexVideoToggle`) |
| `-ApexVideoToggle=<cvar>:<a>/<b>` | switch one console variable between two values every 6 s; the CSV column `toggle` says which side each frame was on |
| `-ApexVideoCycle=<file>` | in a running race, switch console variables every few frames and take the last frames of each stretch as screenshots: the player's own camera, at speed, with and without a setting. The file format is above `struct FCycle` in `ApexVideo.cpp`. Quits at the end; use with `-UseFixedTimeStep -FPS=60`. |
| `-ApexFullScreenRefuse=<n>` | test: the first n full-screen requests are ignored, as macOS sometimes does. The guard in `ApexMacWindow.cpp` asks three more times and then runs in the window instead of hanging. |
| `apex.Video.Set <mode> <quality> <fullscreen>` | what the settings menu does (0-3, 0-3, 0/1; -1 skips one), and logs what was really applied. It saves the choice: use a scratch file, `-GameUserSettingsINI=<abs path>` |
| `apex.Video.ThreadPriority` | 1: while the game has the focus, the threads a frame waits for run at a fixed high priority, so compilers and other programs cannot push them aside for 10-180 ms (`ApexThreads.cpp`). 0 = the system's own. |
| `apex.Video.DynamicRes` | 1; 0 pins the 3D resolution (use 0 for A/B runs) |
| `apex.Video.Headroom` | 1: Sharp goes up to 1300 lines while there is room. 0: 1040 is the most. |
| `apex.Video.DynamicRes.Log` | 0; 1 logs every change of the 3D resolution |
| `apex.Video.EvenFrames` | 1: at a capped 60 every picture stays up for a full 1/60 s. 0 shows it the moment it is done, which on a 120 Hz panel gives runs of one and three refreshes that read as stutter. |
| `apex.Video.AllowLumen` | 0: every preset uses the fast lighting (see below). 1 lets the Epic preset use Lumen, which hangs the GPU. Read at launch, so set it with `-ini` or on the command line. |
| `apex.Video.MetalFX` | 1; 0 uses TSR |
| `apex.Video.MetalFX.AsyncSubmit` | 0: the RHI thread is flushed before MetalFX's command buffer is handed over (one wait per frame). 1 does not block the render thread. |
| `apex.Video.MetalFX.ForceFail` | diagnostic: 1 treats the next MetalFX command buffer as failed, to test the way back to TSR |
| `apex.Video.MetalFX.Dilate` | 1: pixels next to a nearer surface take that surface's depth and motion, so the outline of a car over fast road gathers samples. 0: raw. |
| `apex.Video.MetalFX.EdgeAA` | 1: outlines between surfaces that move differently are smoothed within the frame before the upscale. 0 turns it off. |
| `apex.Video.MetalFX.Debug` | diagnostic: 1 shows the motion vectors, 2 what is left of the frame after subtracting the last one moved along them (black = right) |
| `apex.Video.TestGpuReport` | diagnostic command: logs a line like Metal's failure report, so that the next launch takes the safe path (no MetalFX, at most 1440 lines out) |
| `apex.Video.MotionBlur` | 0; the menu's MOTION BLUR switch sets 1 |
| `-ApexImageLab=<file>` | image lab: same metre of road, same speed, fixed time step, one shot and one GPU time per settings variant. The file format is at the top of `ApexImageLab.h`. |

**Fast lighting on every preset.** The project default is Lumen, but races lit by it hung the GPU of an M1 Max (macOS 27.2)
within minutes: 11 of 16 long harbor races ended that way, and the engine cannot go on after it. None did with the fast lighting,
so all four quality presets and the menus use it: no bounce light, a stronger sky fill, and temporally filtered screen-space
reflections (`AApexEnvironment::ApplyLightingPath`). `apex.World.FullGI 1` still turns Lumen on by hand; use it for a still, not
for play. Anything new has to look right without Lumen.

`RHIGetGPUFrameCycles` (the `gpu` number in `ApexPerf` lines) does not include MetalFX's own command buffer, about 2.7 ms at
2992x1870; the lab prints it as `upscaler`.

### Console variables

Set them with `-ExecCmds="apex.World.Flights 0"` on the command line, or in the console. "Build" means the value
is read when the track is built, so it applies from the next race.

| Variable | Default | Effect |
|---|---|---|
| `apex.World.Density` | 1 | build: instance density for the city, set pieces and life. 0.7 is the first knob to turn when over budget. |
| `apex.World.Life` | 1 | 0 hides all world life (side traffic, flights, crowds, steam, rain, pooled lights) at runtime |
| `apex.World.Traffic` | 1 | build: side-traffic density multiplier (0 = none) |
| `apex.World.LightPool` | 24 | size of the pool of unshadowed point lights on the street. A fixed, thinned list of lights fades with distance to the camera only (full to 71 m, nothing at 115 m), so none pops in. 0 = off. |
| `apex.World.HeroLight` | 1 | night: soft key and rim light on the player's car alone (lighting channel 1), so the road shows no patch. 0 = off. |
| `apex.Near.Road <material path>\|0` | command | the main road with another material, for `-ApexPerfAB` lines; 0 goes back |
| `apex.World.HarborScreens` | 1 | build: LED screens in the harbor towers' blank sign frames, on end walls and on tower faces. 0 leaves them out. |
| `apex.World.Steam` | 1 | 0 hides the street steam plumes at runtime |
| `apex.World.SteamDebug` | 0 | build, diagnostic: four test quads 12 m ahead of the camera (opaque card, plume coordinates turned and flat, the real plume) and a log of one vent |
| `apex.World.WaterReflections` | -1 | harbor bay. -1 by quality (Epic 2; High 1 at the wheel and 2 in the flyby and stills; Medium and iOS 1; Low 0), 0 painted lights, 1 one cube map taken behind the loading cover, 2 planar: the scene drawn again from the camera's mirror image while water is on screen |
| `apex.World.WaterReflectionScale` | 0 | planar water: lines of the mirror picture as a share of the 3D view's. 0 by quality (High 0.5, Epic 0.75) |
| `apex.World.WaterReflectionDistance` | 0 | planar water: metres beyond which nothing is mirrored; 0 = no limit |
| `apex.World.WaterReflectionEvery` | 1 | planar water: draw the mirror every so many frames. A picture costs about 4.5 ms of an M1 Max frame; at 2 the average halves but the slow frames stay slow. |
| `apex.World.WaterReflectionHold` | 0 | diagnostic: 1 keeps the last mirror picture and draws no new one. Use this for `-ApexPerfAB` lines (an empty mirror still costs a whole scene render). |
| `apex.World.SunBeams` | -1 | canyon groves. -1 by quality (High and Epic 2, Medium and iOS 1, Low 0), 0 none, 1 soft shafts, 2 volumetric fog and shafts |
| `apex.World.SunBeamGain` | 1 | brightness of the soft shafts |
| `apex.Lens.DepthOfField` | -1 | flyby, garage, finish and `photo` shots. -1 by quality (off on Low and iOS), 0 off, 1 on. Never on while the player drives. |
| `apex.World.Rain` | -1 | -1 auto (on with `-ApexRain` or when the game asks), 0 off, 1 on |
| `apex.World.Flights` | 1 | build: traffic drones, airships, helicopters, balloons, birds, dust devils and the metro train. 0 skips them. |
| `apex.World.DroneShow` | 1 | build: the harbor's night drone show over the bay. 0 skips it. |
| `apex.World.Searchlights` | 1 | build: the searchlight beams on the harbor spire at night. 0 skips them. |
| `apex.World.DroneShowColors` | 1 | diagnostic: 0 keeps the drone show's first colours instead of changing them per formation |
| `apex.World.TrafficTeleport` | 1 | side-traffic lanes that were not updated for 0.25 s (out of range, over budget, after a camera jump), cars that wrap, and flyers or cars hidden or shown by the lens clearance are moved without motion vectors. 0 restores the old behaviour, which smeared flat colour and black blocks over beauty shots after a camera jump. |
| `apex.World.NightVolumetricFog` | 1 | night tracks: volumetric fog (the neon halos). 0 turns it off. |
| `apex.World.MoonShadows` | 0 | night tracks: 1 lets the moon cast virtual shadows |
| `apex.World.StaticSkyCapture` | 1 | day tracks: capture the sky light once after the world spawns. 0 captures every frame. |
| `apex.Audio.Samples` | 1 | the recorded-style sounds (`ApexSampleAudio.cpp`). 0 plays the synthesized ones. Works live. `apex.Audio.SampleGain` is the level of the layer; `apex.Audio.PlaySample <name>` plays one sound. |
| `apex.World.CheapBatches` | 1 | moving city batches (side traffic, flights, drone show, rain) send only their new transforms. 0 is the old path, which rebuilt each batch's render proxy every frame (A/B). |
| `apex.World.TrafficContact` | 1 | build: contact shadow under side-traffic cars, one instanced road decal per car |
| `apex.World.StreetReflections` | 1 | night roads: strength of the street's analytic reflections in the wet asphalt. 0 turns them off (A/B). |
| `apex.City.Show 0\|1 [filter]` | command | hides or shows the imported world meshes whose path contains the filter, for `-ApexPerfAB` lines |
| `apex.City.Shadow 0\|1 [filter]` | command | the same for their shadows |
| `apex.Canyon.Show 0\|1 [filter]` / `apex.Canyon.Shadows 0\|1 <filter>` | command | the same two for the Solar Canyon kit (`terrain` and `dome` name the ground and the sky) |
| `apex.Near.Remade 0\|1 [name part]` / `apex.Near.Barrier 0\|1` | command | A/B: imported or remade civilian cars and crowds / plain wall or cast barrier |
| `apex.Race.WarmUp` | 1 | race start: draws every car effect once, too small to see, during the flyby, and holds the countdown (3 s at most) until its pipelines are ready |
| `apex.Race.Curtain` | 1 | race start: the scene stays black until its textures are streamed in, 6 s at most. Read at race start. |
| `apex.HUD.Cover` | 1 | race start: the loading cover (track picture, name, tip) stays up until the textures of the first shot are in. 0 leaves it out. |
| `apex.HUD.Glass` | 1 | the dark glass behind the mini-map; 0 leaves only the line (cost comparisons) |
| `apex.HUD.Demo` | 0 | 1 cycles every callout, chip, banner and warning during a race (display only) |
| `apex.Car.HeadlightPool` | 1 | brightness of the player's headlight pool on the road at night (a decal, no light pass). 0 turns it off. |
| `apex.Car.LensGuard` | 1 | a car that is between the lens and the player's car, or about to be, is left out of the picture. 0 draws it (test shots). |
| `apex.Car.DriftGuide` | 0.9 | 0..1: how far a drift follows the bend of the road, with the wheel moving the car across it. 0 is a fixed turn rate. |
| `apex.Car.WallHelp` | 1 | 0..1: turns the player's car away from a wall it is about to run along, unless the player steers at the wall. 0 turns it off. |
| `apex.Car.Shove` | 1 | a slow bump into a civilian car is a shove. 0 leaves the answer to the physics solver (test runs). |
| `apex.Car.CheapStance` | 1 | AI cars beyond 60 m stand on the planes their suspension traced. 0: every car traces again after physics. |
| `apex.FX.Smoke` | 1 | tyre smoke. 0: none. 2: the player's rear tyres smoke all the time (shots and perf A/B). |
| `apex.FX.Test` | 0 | player's car, for shots and perf A/B. 1 grinds sparks all the time, 2 sends one shock front after another, 3 repeats the respawn sweep. |
| `apex.FX.SpeedPass` | 1 | the pass that smears the two lower corners of the picture with speed and nitro. 0 turns it off. |
| `apex.FX.RoadMarks` | 1 | tyre marks and the gouges of wrecks on the road (`M_Apex_RoadMark`). 0 hides them. |
| `apex.Car.ForceNitro` | 0 | test: every car burns nitro all the time. 1 Normal, 2 Perfect, 3 Shockwave. |
| `apex.RoadDecals` | 1 | build: road decals and drains on the ribbon. 0 turns them off; the ribbon textures still apply. |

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

The public downloads are Shipping builds from a clean clone, after `python3 scripts/trim_plugins.py Game/NeonApex.uproject` (it
rewrites the project file, so do not commit the result). It leaves out engine plugins the game does not use, and with them the
engine's Developer and Editor code, which Epic's license treats differently.

Packaging runs UAT `BuildCookRun` (build, cook, stage, pak, IoStore, archive) into `Packaged/Mac/`. It
builds the editor first if it is out of date, because cooking needs it. A first package takes about 25 minutes
on an M1 Max (most of it shader compiles); later ones take 3 to 5 minutes. The Development app is about 1.5 GB.

- `--prune` (for example `scripts/package_mac.sh Development --prune`) deletes the cook and stage output
  (`Game/Saved/Cooked/Mac`, `Game/Saved/StagedBuilds`, about 3.5 GB) after a successful package. The app in
  `Packaged/Mac` is kept.
- UE 5.9 archives the bare executable app from `Game/Binaries/Mac`, which has no cooked content. The script
  replaces it with the staged app, `Game/Saved/StagedBuilds/Mac/NeonApex.app`, whose `Contents/UE` holds the
  paks. It stops with an error if the archived app has no `Contents/UE`.
- The script sets `LSAppNapIsDisabled` in the archived app's `Info.plist` and re-signs the app with its existing
  identity, entitlements and flags. Without it, macOS put the app in App Nap about 20 s after launch whenever its
  window was in the background or covered (the usual case for scripted test runs). Timer coalescing then
  stretched the 60 fps frame limiter's sleeps to about 100 ms: 60 fps fell to 15-19 fps while game, render and
  GPU times stayed low. Editor `-game` runs did not show it because the editor's saved settings turn off vsync
  and the frame cap.
- The bundle identifier is `com.nitrorift.game` (`[/Script/MacTargetPlatform.XcodeProjectSettings]` in
  `DefaultEngine.ini`).
- `bSharedMaterialNativeLibraries` is `False` in `DefaultGame.ini`. With native Metal shader libraries, the
  packaged app crashed at startup: `Assertion failed: NumSpecializationConstants == 0 || SpecConstants.Num() ==
  NumSpecializationConstants` while precaching global compute shaders.

A Development build takes the same `-Apex*` test flags as the editor. Run it from the repo root:

```bash
Packaged/Mac/NeonApex.app/Contents/MacOS/NeonApex -windowed -ResX=1920 -ResY=1080 \
    -ApexQuickRace -ApexTrack=neon_harbor -ApexAutoplay -ApexShotEvery=10 -ApexQuitAfter=60 -ApexPerfLog \
    -nosplash -stdout -FullStdOutLogOutput
```

The packaged app is sandboxed. Its saves, config and screenshots go to
`~/Library/Containers/com.nitrorift.game/Data/Library/Application Support/Epic/NeonApex/Saved/`
(screenshots under `Screenshots/Mac/`), not `Game/Saved`. Apps packaged before the bundle identifier was set use
`com.YourCompany.NeonApex` in that path. Crash reports go to `~/Library/Logs/DiagnosticReports/NeonApex-*.ips`.

Set `APEX_ARCHIVE_DIR=<dir>` to package a test build somewhere else. The script also puts `NSHighResolutionCapable` (without it
the app drew at half resolution) and `GCSupportsGameMode` into the app's `Info.plist`. The track screen loads a race's assets ahead from
`Content/NeonApex/Data/preload_<track>.txt`; every race writes the current list to `Game/Saved/ApexPreload_<track>.txt`, so copy
it over when the content has changed.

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
│       │   ApexSampleAudio                       recorded-style sounds: loading, mixer, what plays when
│       │   ApexTrack, ApexTrackLayouts, ApexTrackPieces, ApexEnvironment, ApexScenery    tracks and world
│       │   ApexRaceGameMode, ApexRaceGameState, ApexAIDriverComponent, ApexTraffic*     race rules, AI, traffic
│       │   ApexHUD, ApexMenuGameMode, ApexMenuWidgets, ApexTrackShow, ApexUIStyle       HUD, menus, loading covers
├── scripts/                        build_editor, setup_content, run_editor, package_mac, run_game, clean, bake_*, editor_lock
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

More scripts run from `apex_setup.py` after the seven base materials, in this order. Each can also run on its own
headless (`-run=pythonscript -script=<file>`).

- `apex_world_materials.py` builds 13 world masters (`M_W_*`: building facades, glass, neon signs, road, rock,
  foliage and more) and about 144 instances named `MI_W_<group>__<slot>`, falling back to `MI_W_<slot>`.
- `apex_city_kit_materials.py` builds the city kit masters (`M_Apex_KitSurface`, `KitSurfaceMasked`, `KitNeon`,
  `KitScreen`, `KitScreenAdd`) and an `MI_W_<group>__<slot>` for every slot of the facades, signage, rooftops,
  street and set-piece meshes. Wet surfaces follow `MPC_ApexWorld` Wetness and RainAmount; neon flickers and
  pulses with NeonPulse; LED screens play flipbooks chosen by the screen's own aspect.
- `apex_life_materials.py` builds what passes close to the lens: civilian cars, spectators, the cast barrier, corner boards, boost
  pads, track paint and `M_Apex_CarContact` (what a car does to the road under it, drawn over the lit road by `ApexCarGround`), and imports their meshes and textures from `Game/SourceArt`.
- `apex_vfx_materials.py` builds the effect masters and imports the wreck meshes. `APEX_VFX_ONLY=<master,...>` (or `meshes`) in the
  environment rebuilds only those.
- `apex_import_audio.py` imports the 65 sounds of `Game/SourceArt/Audio` (loop flag, mono/stereo, PCM or ADPCM from `manifest.json`)
  to `/Game/NeonApex/Audio`. `ApexSampleAudio.cpp` decodes them to memory when a map opens; a sound that is missing falls back to
  its synthesized version.
- `apex_wheel_materials.py` imports the spinning-wheel art of `Game/SourceArt/WheelSpin` to `/Game/NeonApex/Wheels` and
  builds `M_Apex_WheelBlur`. The art is baked from each car's own wheel mesh by `scripts/bake_wheel_spin.py` (Blender;
  re-run it when a wheel mesh changes): the round parts stay sharp, the spokes become a see-through disc smeared by the
  angle turned during one exposure. `ApexWheelMotion` (C++) spins the wheels and picks the blur; it does not use motion
  blur. `apex.Wheel.Blur 0` shows the modelled wheel at every speed.
  It ends by running `apex_harbor_look.py`: street-level overrides for `environment_city` (parallax rooms in the
  tower windows, shopfront rooms and blade words, wet sidewalk) and `MI_W_HarborGround`, the harbor's city floor.
- `apex_road_detail_materials.py` builds `M_Apex_RoadDecal` (a DBuffer mesh-decal master, so road decals can be
  instanced) and one `MI_W_environment_road_detail__Decal_*` per decal atlas. Puddles follow Wetness.
- `apex_car_materials.py` builds the car masters (paint with flakes and a clear coat, glass, chrome, carbon,
  lights, exhaust heat) and `MI_Car_<Car>_<Slot>`, falling back to `MI_Car_<Slot>`.
- `apex_cinematic_materials.py` builds the canyon groves' sun shaft and daylight tree instances. Run on its own it also rebuilds, in
  place, the masters that carry the water mirror or the close-up surface detail (`apex_surface_detail.py`: scratched metal, gritty
  stone, grained leather; original pictures from `Game/SourceArt/SurfaceDetail/build_detail.py`). `APEX_CINEMATIC_ONLY=<master,...>` in
  the environment limits that. See [docs/CINEMATIC_PASS.md](docs/CINEMATIC_PASS.md).
- `apex_bind_slots.py` runs last. It points every imported mesh's material slots at those instances and saves
  the meshes. Without it the meshes keep references to per-FBX materials that were never imported, which
  gives about 1100 `LoadErrors` at startup and breaks a clean cook. To run it on its own, headless:
  `UnrealEditor Game/NeonApex.uproject -run=pythonscript -script=<file that imports apex_bind_slots and calls run()> -nullrhi`.

### Baked art

Small textures and pictures that are made by scripts in this repo, not by hand. Run one again only when its input or its look changes.

| Script | Makes | Needs |
|---|---|---|
| `scripts/bake_road_water.py [out.png]` | `T_Road_WaterField.png`: where water stands on the wet roads (rank, shoreline noise, wear), one tile = 40 m of road | Python with numpy |
| `Game/SourceArt/Smoke/bake_smoke_sheet.py` | `T_FX_SmokeSheet.png`: one endless field of billows, lit from three sides, imported by `apex_vfx_materials.py` | Python with numpy (Blender's own works) |
| `scripts/bake_road_aggregate.py` | `Game/SourceArt/RoadWater/T_Road_Aggregate.png`: the 10-15 mm stones of the asphalt | Python with numpy |
| `Game/SourceArt/CarGaps/find_gaps.py`, then `bake_gaps.py` | `T_CarGaps.png`: distance to the nearest shut line of every car. The paint draws the lines from it, never thinner than a pixel. | Blender, `assets-src/` |
| `Game/SourceArt/TrafficCars/build_cars.py`, `paint_cars.py`, `paint_plates.py` | the civilian cars, their liveries and `T_Traffic_Plates` (32 invented number plates). `build_cars.py -- --wrecks` rebuilds the crushed versions. | Blender |
| `Game/SourceArt/CanyonRock/rock/build_rock.py`, `build_mesas.py` | the canyon's walls and mesas with their normal, occlusion, crack, varnish and tone maps (`preview.py` renders them) | Blender |
| `Game/SourceArt/CanyonGround/bake_verge.py` | the sand, silt and gravel strips along the canyon road | Blender |
| `Game/SourceArt/HarborLine/build_*.py`, `HarborQuay/build_port.py`, `HarborRoof/build_ramp.py` | the paddock, pavement groups and tunnel cut; cranes, ships and container yards; the steel ramp of the rooftop jump | Blender |
| `scripts/bake_wheel_spin.py` | `Game/SourceArt/WheelSpin`: the smeared rims of the spinning wheels | Blender |
| `Game/SourceArt/Effects/build_wrecks.py [-- <car id> ...]` | `Game/SourceArt/Effects/meshes`: the crushed bodies, torn-off bumpers, thrown panels and the shock front, imported by `apex_vfx_materials.py` | Blender (`blender -b --factory-startup --python ...`), `assets-src/` |
| `apex_headlight_profile.py` | `Game/SourceArt/Light/headlight_beam.ies`: the dipped beam of every car's headlights. Plain Python writes the file; inside Unreal (`apex_car_materials.py` calls it) it is imported too. | Python |
| `scripts/bake_track_pictures.sh` | `Game/SourceArt/Menu`: the pictures of the track screen and the loading covers, rendered by the game itself (beauty cameras for the harbor, `solar_canyon_photos.txt` during a race for the canyon), and their import (`apex_menu_pictures.py`) | the editor binary, ImageMagick |

### Road ribbon and decals

`ApexRoadDecals` (called by `AApexTrack::BuildTrack` once the scenery exists) dresses the road from the
`environment_road_detail` group:

- **Ribbon**: picks a `T_Road_Ribbon*` texture set per road and swaps it into the track's road material
  (`M_Apex_Road`, `UseRibbon` branch): neon curbs for the night four-lane road, an amber centre line for night
  two-lane roads, clean worn paint with dust by day. The main loop's tile length is fitted so the lap holds a whole
  number of 40 m wet-mask tiles, so there is no seam at the start line.
- **Decals**: mesh decals from `decals.json`, placed the same way every run (seeded from the track id), one ISM per
  decal mesh: skid marks in braking zones, puddles on wet night tracks, cracks, patches and oil, manholes, gutter
  drains, trench drains at tunnel portals, arrows before forks and merges, nitro chevrons before boost pads, a SLOW
  legend before the tightest corner, and crosswalks on the harbor street. Each piece is tilted to the crown and bank
  under it and dropped if it would need more than 4 cm of lift.

Without the group, with `apex.RoadDecals 0` or with `-ApexNoRoadDecals`, the road keeps the master's defaults.

## Asset pipeline (assets-src)

`assets-src/` is a separate, unpublished repo where the art is made in Blender and exported following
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
   `aurora`, `ironclad`, `novazero`, `spectre`, `phantomx`) by name. `aurora` is the AURORA GT and `spectre` is
   the UMBRA LT. A manifest `car_id` field, or `--alias src=dst` on the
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

## License

Nitro Rift's code is free to use, change and share for noncommercial purposes under the PolyForm Noncommercial License 1.0.0. Commercial use needs a separate written agreement with the owner, Chirag Aggarwal, which may include revenue sharing. To ask, open an issue on this repository. Unreal Engine code and third-party textures and fonts keep their own licenses.

Full text: [LICENSE](LICENSE).

## Credits

- Textures and skies: made for this game, partly from CC0 material by [ambientCG](https://ambientcg.com) and
  [Poly Haven](https://polyhaven.com).
- Lettering uses Bungee, Chakra Petch, Kanit, Monoton, Neonderthaw, Pacifico and Righteous from
  [Google Fonts](https://fonts.google.com), all under the SIL Open Font License 1.1.
- Every third-party texture, sky and font, with its source and license: [THIRD_PARTY.md](THIRD_PARTY.md).
- Sound effects were generated with ChatGPT. The engine sound is synthesized in code.
- The code and art were made with AI agents (Claude Code and Codex).

NITRO RIFT uses Unreal® Engine. Unreal® is a trademark or registered trademark of Epic Games, Inc. in the United States of
America and elsewhere. Unreal® Engine, Copyright 1998 – 2026, Epic Games, Inc. All rights reserved.
