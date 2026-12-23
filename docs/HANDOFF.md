# NITRO RIFT handoff (2026-12-16, 10:15 IST)

> **Update 2026-12-23: work has resumed (round 6).** Chirag wants a result that would impress a professional. **Read
> [REFERENCE.md](REFERENCE.md) before building or reviewing anything visual, and score against it.** It has the photo study, the
> Asphalt 8/9 craft study and the 12-point scorecard. For flicker and motion, capture consecutive frames with
> `-ApexSeqAt=<metres,..>` (see README) and look at neighbouring frames, not only stills. The sections below are the state at
> the 16 December stop.

All agent work stopped at 10:12 IST for the hard stop. The editor build compiles cleanly (`scripts/build_editor.sh`, Result: Succeeded at 10:13). Everything is committed locally. Nothing has been pushed.

## Where things stand

- **Neon Harbor:** a dense night city built from the imported city kits: facade buildings, neon signs, animated screens, rooftop clutter, overhead lanterns and cables, street dressing, and a wet road ribbon with decals. Set pieces: the rooftop jump with a 540 m runout deck, the container-yard jump with a 530 m dock runout, a straight-line shortcut, holo cards and the arch.
- **Solar Canyon:** the asset thread's sunset sky dome is in, with a golden-hour grade (canyon-light agent, built; its reviewer was stopped mid-review). The terrain is still mostly the procedural sandstone builder. The canyon-kit integration agent was stopped mid-work (see "Next").
- **Cars:** 10 cars, including Aurora GT and Umbra LT. Garage showroom with a fitted camera.
- **HUD:** rebuilt around the imported UI kit (reviewed: PASS). `apex.HUD.Demo` is a display-only self-test for the callouts.
- **Speed FX:** nitro FOV kick, speed streaks, light trails and shockwave rings (reviewed: accepted). The shockwave tier and wall-scrape sparks have not been seen in a frame.
- **Game flow:** menu, garage purchase and paint, track select, race, results, save/load, all fixed and reviewed (PASS).
- **Beauty cameras:** reframed, including the harbor yard, roll, aerial, hairpin and grid, and the canyon rolls (reviewed: approved).
- **Physics and set pieces:**
  - Launches follow the ramp angle.
  - Big jumps launch at 10.2–10.6°.
  - Kicker, barrel-roll and landing-wedge faces are fixed (rows by ground covered).
  - Governors: rooftop 8.5°/300 km/h, yard 13°/300 km/h.
- **Perf (last clean numbers, 1080p, 8 cars):**
  - Harbor 62.9 fps after the perf pass. Later runs measured 54–58 while the machine was contended. The speed-FX run measured 63.6 at night.
  - Canyon 66 fps before the sky dome, about 60 fps with it.
- **Packaged app:** `Packaged/Mac/NeonApex.app`, Development build, bundle id `com.nitrorift.game`, App Nap disabled. It was built at round 3, so it predates rounds 4–5. Rebuild it with `scripts/package_mac.sh --prune`, wrapped in `scripts/editor_lock.sh`. README.md has the run command.
- **Screenshots:** `docs/screens/world-pass/{before,after,compare}/` (the overview sheets are `compare/overview_*.jpg`) and `docs/screens/garage.png`. These are from round 3; the canyon has changed since.

## Stopped mid-work at 10:12 (check before trusting)

| Area | State |
|---|---|
| Harbor perf and steam visibility (ApexWorldLife*, steam material, ini) | Builder stopped; no report. Steam plumes have never been seen on screen. |
| AI wreck hunt (ApexAIDriverComponent, autoplay) | Builder stopped; no report. Last measured: harbor about 2 wrecks per 200 s, canyon about 6 (repeat spot at canyon 300–470 m). |
| Canyon kit integration (apex_canyon_materials.py, ApexScenery canyon / ApexCanyonKit, importer) | Builder stopped; no report. Unknown how many groups it imported or placed. |
| Canyon lighting review | The builder's work is in and builds; its review was stopped. The source is two small edits ahead of the last shots; the full `apex_setup.py` was not re-run. |
| Audio (ApexEngineAudioComponent, ApexSfx, Content/NeonApex/Audio) | Builder stopped; no report. |

## Next, in order

1. **Re-run content setup:** `scripts/editor_lock.sh <UnrealEditor-Cmd> Game/NeonApex.uproject -run=pythonscript -script=$PWD/Game/Content/Python/apex_setup.py ... -AllowCommandletRendering "-ini:Engine:[/Script/Engine.RendererSettings]:r.GenerateMeshDistanceFields=False"` (full command in README.md). Check for `APEX_SETUP: OK` and 0 unbound slots.
2. **Finish the canyon kit.** The asset thread's final status (10:18 IST): assets-src is clean at commit 6667f9d.
   - **Ready set:** materials, mesas, cliffs, formations, boulders, ground, flora, sky, roadside, solar. Setpieces f33705d is already imported.
   - **Re-import canyon/materials.** It passed its 4th review, and the 12 m streak repeat is gone. Strata textures are now 4096×2048 covering 42×12 m, varnish 4096×1024 covering 34×12 m. New params: StrataTileU 4200, VarnishTileU 3400, VarnishOffset 150, DetailOffset 100, StrataTopU 0.2777.
   - **Far rock material:** materials.json adds `M_Canyon_Rock_Far`, a 10-sample variant for use beyond about 150–200 m.
   - **Build `apex_canyon_materials.py`** per `assets-src/environment/canyon/materials/README.md`, then replace the procedural mesas, cliffs and hoodoos with the kit.
   - **canyon/solar:** power tower, heliostats, PV rows, switch yard, pylons, plus an authored jump-gateway truss with sockets at the tower bases. It can replace the procedural SolarGate banner.
   - **Parked, do not import:** backdrop, tunnel, roadcuts, bridges, outpost, vfx (fixes committed but not re-reviewed) and racecamp (failed review). MANIFEST.md lists them under "Unfinished (not passed review, do not import)".
3. **Make the steam visible:** debug plume, material, cull distance. Then re-measure harbor fps on a quiet machine (target 60 avg, 1% low 45).
4. **AI:** canyon start-area rear-ends (300–470 m); the autoplay player car causes many wrecks.
5. **Audio:** check what the stopped agent left in place, then finish engine layers, nitro, impacts and the original music loop.
6. **Minor:**
   - A sliver of the hairpin tyre stack is in the beauty shot.
   - The canyon construction plank kicker (imported 14.9° mesh) launches at 15.2–15.6°.
   - Two cosmetic "roads overlap" warnings near the harbor yard fork and rejoin.
   - The Settings and Track menu screens use the new garage framing but haven't been looked at.
7. **Re-shoot the after set** (`-ApexBeautyShots -ApexShotRes=2560x1440`, then `scripts/make_compare_sheets.sh`) and re-package.

## Working rules that matter

- Wrap every Unreal process, and every heavy Blender bake from the asset thread, in `scripts/editor_lock.sh`.
- In lock-wrapped helper scripts, never wait on `pgrep -f UnrealBuildTool`: it matches the agent's own shell and deadlocks the lock. Use `ps -axo comm=,args= | awk '$1 ~ /dotnet$/ && /UnrealBuildTool/'`.
- `assets-src/` belongs to the asset thread and is read-only from here.
- Original content only: no Asphalt names, tracks, UI, music or art, and no real car brands.
