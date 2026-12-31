# Cinematic pass: beams, surfaces, water, air and lens

Base: `8f1cbca` (`origin/main`). Branch: `t3/nitro-rift-cinematic-lighting-pbr`.

## What changed in the game

| | Epic | High (default on a Mac) | Medium | Low | iOS |
|---|---|---|---|---|---|
| **Sun beams** (Solar Canyon, two groves of street trees) | volumetric fog lit by the shadowed sun, plus soft shafts in the brightest gaps | as Epic | soft shafts | none | soft shafts |
| **Water** (Neon Harbor bay) | planar: the scene drawn again from the mirrored camera while water is on screen | at the wheel one 512 px cube map, projected on the shoreline; planar in the flyby and in stills | cube map, 256 px | painted light columns, as before | cube map, 128 px |
| **Surface detail** (metal, stone, leather) | on | on | on | on | on |
| **Aerial haze** | on | on | on | on | on |
| **Lens** (flyby, garage, finish, `photo` shots) | on | on | on | off | off |

- **Beams.** `ApexCanyonKit::BuildGroves` plants trees along two stretches of the canyon road and leaves gaps on the sun's side.
  `AApexGroveLight` raises a pocket of mist only while the camera is near a grove and fades it with distance, so the rest of the
  lap has the clear air it had.
- **Surfaces.** One shared shader function lays an original, procedurally made detail picture over a surface by position (no UVs
  needed). Metal gets scratches, rubbed patches and bare edges; concrete and stone get grit and pores; leather gets grain that is
  polished on the tops. It fades out before a pixel is wider than the detail, so distant surfaces look as they did.
- **Water.** `AApexWaterReflection`. It is a mirrored scene capture, **not** the engine's `PlanarReflection` actor, so Epic's rule
  that the planar pass is skipped while Lumen is on does not apply to it. It needs no global clip plane, so no other shader pays.
  Ripples bend and stretch each mirrored ray. Sight lines decide whether any water is on screen; tile bounds alone kept it
  drawing behind the city for half a lap.
- **Air.** The canyon's fog is now the blue-grey of skylit air and starts 120 m out, so far rock loses saturation and contrast
  while the road and the next corner keep theirs. The harbor's haze is slightly stronger and greyer.
- **Lens.** `ApexLens` works like a full-frame camera at an f-stop. It is never on while the player drives.

## Measured on an M1 Max (32 GB, macOS 27.2), 2992x1870, METAL_SM5, High

As people play it: 60 fps cap, vsync, dynamic resolution on, eight cars, laps in the order before, after, after, before. Only sets in
which the untouched build held 60 fps count; several earlier ones were spoiled by other work on the same Mac.

| | average | 1% low | p95 frame | 3D lines |
|---|---|---|---|---|
| Harbor, before | 60.0 / 59.9 fps | 58.6 / 56.2 fps | 16.69 / 16.69 ms | 1040, all of the lap |
| Harbor, after | 60.0 / 59.9 fps | 57.9 / 54.1 fps | 16.69 / 16.69 ms | 1040, all of the lap |
| Canyon, before | 59.9 / 59.9 fps | 54.0 / 58.0 fps | 16.70 / 16.69 ms | 1040: 100% / 1040: 100% |
| Canyon, after | 59.9 / 60.0 fps | 52.7 / 59.8 fps | 16.70 / 16.70 ms | 1040: 100% / 1040: 100% |

Cost of the parts, interleaved in one run (`-ApexPerfAB`, uncapped, resolution pinned):

| Part | GPU ms | 95% interval |
|---|---|---|
| Sun beams, parked inside a grove (worst case) | 0.40 | 0.34 to 0.43 |
| Close-up surface detail, harbor lap | not measurable (-0.08) | -0.21 to 0.06 |
| Planar mirror, parked at the bay (worst case) | 4.51 | 4.23 to 4.85 |

**Why High does not use the planar mirror at the wheel.** Its passes take about 1.3 ms of GPU work, but a second renderer in front of the
main view costs 4.5 ms of frame. One capped lap with it in every frame ran 96% of the time at 880 lines with a p95 of 25 ms. Drawing it every
second frame gave one good lap and one bad one on a Mac that was partly busy, so that is unproven rather than ruled out
(`apex.World.WaterReflectionEvery 2`). Epic keeps it in every frame and was **not** shown to hold 60 fps.

Memory: the process footprint wanders by several hundred MB from run to run; the clean pair above read 7.6 GB
before and 8.1 to 8.2 GB after, and turning the water captures off did not lower it. 40 track switches in a row kept mesh and texture
counts flat, and the process levelled off at about 8.1 GB.

## Evidence

Same car, same metre of road, same fixed time step; before is an untouched build of the base commit. All frames come from the running game.

- [Harbor at speed](screens/cinematic-pass/harbor-driving.jpg), [canyon at speed](screens/cinematic-pass/canyon-driving.jpg)
- [Bay](screens/cinematic-pass/bay-reflections.jpg): in the lower pair everything above the horizon is out of the picture and its lights are
  still in the water, which screen-space reflections cannot do. A GPU profile lists the pass as its own `ApexWaterReflection_0` scene render.
- [Metal, leather, concrete](screens/cinematic-pass/surfaces.jpg), [lens](screens/cinematic-pass/lens.jpg),
  [all four quality presets](screens/cinematic-pass/quality-tiers.jpg)

The far bay is darker than the painted streaks it replaces: that is what really stands on that shore.

## Lighting path that actually runs

`DefaultEngine.ini` asks for Lumen, but every quality preset runs with it off (`apex.Video.AllowLumen 0`; the log says
`ApexEnvironment: fast lighting`), because Lumen races hung the GPU on an M1 Max. This pass was built and measured on that path.
Nothing here turns Lumen on, and nothing trades it away: the mirror switches Lumen off for its own view only.

## Rebuild the materials

```bash
"/Users/Shared/Epic Games/UE_5.9/Engine/Binaries/Mac/UnrealEditor-Cmd" "$PWD/Game/NeonApex.uproject" -run=pythonscript \
  -script="$PWD/Game/Content/Python/apex_cinematic_materials.py" -AllowCommandletRendering -unattended -nosplash
```

`-script=` breaks on a path with spaces. The last line logged is `APEX_CINEMATIC: OK`.

## Not verified

- **On a phone.** iOS falls back to the soft shafts, a 128 px cube map and no depth of field, by code. No iPhone was used: installing a test
  build would have replaced or sat beside an installed one. Frame time, memory and road readability on a phone are unknown.
- **An iOS build of `main` or of this branch.** Both stop on the same 10 `-Wunreachable-code` errors in `ApexEnvironment.cpp`, `ApexMenuWidgets.cpp`
  and `ApexVideo.cpp` (code after an `#if PLATFORM_IOS` return), none of them new. With that one warning off in a scratch copy, this branch compiles
  and links for iOS and stops at code signing. The changed materials cook for iOS without errors or warnings (15 packages).
- **Epic at 60 fps**, a packaged build, Metal SM6, Windows, Linux. Android was skipped on purpose.
- **Lumen.** Not turned on for a test: races with it hang this Mac's GPU (README, "Fast lighting on every preset").
- Rain was not looked at with the new water.

## Integration plan

In-memory trial merges (`git merge-tree`) of this branch have no conflicts with `896e7ca` (the local combined candidate), `feat/world-races`
(#4), `t3/nitro-car-asset-improvements` (#5) or `feat/rift-career` (#6). Files touched on both sides: `ApexEnvironment.cpp`,
`ApexGameInstance.cpp`, `ApexMenuGameMode.cpp`, `ApexRaceGameMode.cpp/.h` and `apex_car_materials.py`.

1. Merge #5 before or after this one; order does not matter for the source. This branch does **not** touch `M_Apex_CarPaint`, `T_CarGaps`
   or any `MI_Car_*` instance, which #5 owns. After both are in, run `apex_cinematic_materials.py` once: the car masters are binary assets
   built from a script that both branches edited.
2. #4 and #6 need nothing extra. The bay mirror, groves and lens are local visuals: no replicated state, no collision change, no save data.
3. Handling, campaign, multiplayer and garage logic are untouched.
