# NEON APEX: technical architecture and system contracts

Engine: Unreal Engine 5.9, C++ module `NeonApex` (prefix `Apex`), Mac (Apple silicon, Metal SM6).
Project root: `Game/` (`Game/NeonApex.uproject`).

## Guiding rule: playable from code

Almost everything is built from C++ at runtime, so the game runs before anyone authors assets in the editor:

- **Cars** are placeholder bodies assembled from engine basic shapes (`/Engine/BasicShapes/*`) until an imported mesh is set on `FApexCarSpec::BodyMesh`.
- **Tracks** are spline-driven `UProceduralMeshComponent` ribbons (road, walls, neon edge strips, ramps) built from data in `ApexTrackLayouts.cpp`.
- **Lighting and sky** are spawned by `AApexEnvironment` if the map has none.
- **HUD** is drawn on a Canvas (`AApexHUD`). **Menus** are Slate widgets built in C++.
- **Input** uses Enhanced Input with `UInputAction` and `UInputMappingContext` objects created with `NewObject` at runtime. There are no input assets.
- **VFX** come from a C++ pooled instanced-mesh particle system, post-process settings and a post-process material. There is no Niagara dependency.
- **Audio** is a procedural `USynthComponent` engine synth plus one-shot synth blips. There are no sound assets.
- **Materials** are created once by `Content/Python/apex_setup.py` (run headless). C++ loads them through `ApexAssets::*`, which falls back to `BasicShapeMaterial` (vector param `Color`), so nothing crashes if they are missing.
- **Maps**: `/Game/Maps/MainMenu` and `/Game/Maps/Race`. Both are nearly empty and are created by `apex_setup.py`. The race map's game mode (via the `Race` map prefix in DefaultEngine.ini, and also set in World Settings by the script) spawns the track, environment, cars and AI from `UApexGameInstance` selection.

## Core (already written, owned by the lead; extend only through the lead)

| File | What |
|---|---|
| `Public/ApexTypes.h` | `EApexScoreEvent`, `EApexNitroTier`, `EApexRacePhase`, `EApexBodyStyle`, `FApexCarSpec`, `FApexTrackInfo`, `FApexRacerStanding`, `FApexRaceResult`, `ApexConst::*` (content paths, material param names, unit conversion), `LogApex` |
| `Public/ApexCatalog.h` | `ApexCatalog::GetCars/GetCar/FindCarIndex/GetTracks/GetTrack/GetRivalNames/GetPaintSwatches`, `ApexAssets::LoadMaterial/LoadMesh/MakePaint/MakeGlow/HasAuthoredMaterial` |
| `Public/ApexGameInstance.h` | selection (car, paint, track, opponents, laps, traffic), credits, `StartRace()`, `ReturnToMenu()`, `SubmitRaceResult()`, `LastResult`, volume |
| `Public/ApexSaveGame.h` | persisted profile |

All classes use `NEONAPEX_API`. Units are Unreal's: cm, cm/s, kg, degrees. Speeds shown to players are km/h (`ApexConst::CmsToKmh`).

## Systems and file ownership

Each system owns only its files. A system may *call* another system's public API as written below. If it needs more, it adds a clearly-commented `// CONTRACT-REQUEST:` note at the call site and uses the closest existing API, and the lead reconciles it.

### 1. Vehicle: `ApexVehicle.h/.cpp`, `ApexPlayerController.h/.cpp`, `ApexInputConfig.h/.cpp`

`AApexVehicle : APawn`. This is arcade physics on top of Chaos rigid-body simulation (it does not use ChaosVehicles; we tune for fun, not realism):

- Root is a `UBoxComponent` (`Body`) that simulates physics, with mass from the spec, a lowered centre of mass, and collision profile `ApexVehicle`. Visual parts are attached under `VisualRoot` (`USceneComponent`).
- 4 raycast wheels. Each has a spring and damper suspension force at the wheel point, lateral grip impulse (handling-dependent) and longitudinal drive force from an acceleration curve to top speed. Visual wheel meshes spin, steer and follow suspension.
- **Grounded**: extra downforce scaling with speed, yaw assist for snappy steering, auto-straightening.
- **Drift**: brake or handbrake while steering above ~70 km/h. It enters a drift with reduced rear grip and a controlled yaw-angle target (up to about 35°). Speed loss is small; the brakes keep 45 %. On the player's car the slide follows the bend of the road by itself (`apex.Car.DriftGuide`) and the wheel moves it across the road. Nitro fills while drifting, and a drift-score chain is reported when the drift ends.
- **Walls**: `WallHelp` turns the player's car away from a wall it is about to run along, unless the player steers at it (steering into the bend while the wall is on its inside does not count as that). In a slide the angle across the road shrinks as the inside wall comes near, and the opposite lock that catches one slide cannot start the next for a second. In the air, with no key held, the nose comes round to the direction of flight before the landing. A touch costs 28 % of the speed that went into the wall, leaning on it a steady scrape; nobody is stopped by one.
- **Nitro**: `NitroAmount` 0..1 (4 segments). Hold to burn. **Perfect** re-tap: release, then tap again while the visual pulse window is open, for a stronger boost. **Shockwave**: firing with a full bar gives a big boost that knocks nearby cars over. Nitro refills from drift, near miss, airtime, stunts, takedowns, boost pads and slipstream.
- **Air**: `bIsAirborne` when no wheels touch for more than 0.15 s. Fresh steering while upright can flat spin; the dedicated roll input (Q/E, right stick, or handbrake + steer) owns barrel roll about forward. Pitch/yaw use a gravity-relative frame, and release does not force a full turn. Barrel reward is provisional until a stable forward wheels-down landing; flat-spin and `BigAir` payout are preserved. Landing only gently aligns roughly upright hands-off cars. The prior control is available with `-ApexOldAirControl` for comparison; see [air rotation](airborne-control.md).
- **Ramps** are geometry. Barrel-roll ramps are twisted, and the physics does the rest, assisted by an optional `AddAirSpin(FVector AngularImpulseDegPerSec)` call from ramp triggers.
- **Collisions**: on `Body` hit with another `AApexVehicle` or `AApexTrafficCar`, if our speed is over 80 km/h, the angle is side or rear, and our momentum is greater, the victim may be wrecked (`Wreck(Instigator)`). A rival needs a blow: 32 km/h of closing speed door into door, 45 into its tail; less with nitro, and two thirds of it when it is already off balance (`GetStagger`, 5 s after a weaker hit), more in the first 9 s. Then we fire `Takedown` (Value 2 when it was the one who took us out, `GetGrudge`). A civilian car is only a smash: no `Takedown`, a small reward, and it costs speed. Both go out through `OnVictim(Actor, bRival)`. A head-on hit with a wall or a big impulse while upside down wrecks us.
- **Wreck**: the car tumbles with a big impulse, slow-mo (`UGameplayStatics::SetGlobalTimeDilation` 0.3 for 0.6 s, player only), and the camera holds. After 2.0 s it respawns on track via `AApexTrack::GetRespawnTransform(Progress)` with 1.5 s of ghost (no collision with cars; the FX component shows it as a rim of light).
- **Auto-respawn** if upside-down or stuck for more than 2.5 s, or off-track (more than 1.6× half-width from the spline) for more than 3 s, or below the track min Z minus 2000.
- **Near miss**: each tick, look for other `AApexVehicle` and `AApexTrafficCar` within 350 cm laterally whose relative speed is over 40 km/h and that we pass without touching. Fire `NearMiss` once per car per pass (cooldown 1.5 s per car).
- **Camera**: `USpringArmComponent` + `UCameraComponent` owned by the vehicle (lag, rotation lag, low and wide). The FX component drives FOV and shake.
- Public API (everyone else uses only this):
  ```cpp
  void SetupFromSpec(const FApexCarSpec& Spec, const FLinearColor& Paint, bool bIsPlayerCar);
  // inputs, -1..1 or 0..1, set every frame by the player controller or the AI
  void SetThrottle(float V); void SetSteering(float V); void SetBrake(float V);
  void SetHandbrake(bool b); void SetNitroHeld(bool b); void SetAirRoll(float V);
  void RequestRespawn();
  void Wreck(AActor* InstigatorActor);
  void TeleportTo(const FTransform& T, bool bKeepSpeed = false);
  void AddNitro(float Amount01);                     // pickups, rewards
  void ApplyBoostPad(float ExtraSpeedKmh, float Seconds);
  void AddAirSpin(const FVector& AngularVelDeg);
  void SetInputEnabled(bool b);                      // false during countdown/finish (AI uses too)
  void SetGhosted(bool b);
  // state
  float GetSpeedKmh() const; float GetForwardSpeedKmh() const; float GetTopSpeedKmh() const;
  float GetNitroAmount() const; EApexNitroTier GetNitroTier() const; bool IsPerfectWindowOpen() const;
  bool IsDrifting() const; float GetDriftAngle() const; float GetDriftChainScore() const;
  bool IsAirborne() const; float GetAirTime() const; bool IsWrecked() const; bool IsGhosted() const;
  float GetEngineRPM01() const; float GetThrottle() const; float GetSteering() const;
  int32 GetNumWheelsOnGround() const; bool IsWheelSkidding(int32 i) const; FVector GetWheelContactPoint(int32 i) const;
  const FApexCarSpec& GetSpec() const; bool IsPlayerCar() const; FLinearColor GetPaint() const;
  UCameraComponent* GetCamera() const; USpringArmComponent* GetSpringArm() const; UBoxComponent* GetBody() const;
  FText RacerName; // set by game mode
  // events
  DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FApexScoreEventSignature, EApexScoreEvent, Event, float, Value);
  UPROPERTY(BlueprintAssignable) FApexScoreEventSignature OnScoreEvent;
  DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FApexWreckedSignature, AActor*, ByWhom);
  UPROPERTY(BlueprintAssignable) FApexWreckedSignature OnWrecked;
  DECLARE_DYNAMIC_MULTICAST_DELEGATE(FApexRespawnedSignature);
  UPROPERTY(BlueprintAssignable) FApexRespawnedSignature OnRespawned;
  ```
- Creates and owns a `UApexVehicleFXComponent` (system 2) and a `UApexEngineAudioComponent` (system 2) in its constructor.
- Finds the track with `AApexTrack::Get(this)` (system 3) for respawn and off-track checks. It must tolerate a null track.

`AApexPlayerController`: builds Enhanced Input actions at runtime and maps keyboard and gamepad:
- W/Up/RT: throttle. S/Down/LT: brake/reverse. A/D/Left/Right/LS-X: steer. Space/RB/A-button: handbrake/drift. Shift/N/LB/X-button: nitro. Q/E/RS-X: air roll. R/Y-button: respawn. C/B-button: camera cycle (chase near, chase far, hood). Esc/P/Start: pause (calls `AApexHUD::TogglePause()`).
- Mouse is hidden during races.

### 2. FX and audio: `ApexVehicleFXComponent.h/.cpp`, `ApexParticlePool.h/.cpp`, `ApexEngineAudioComponent.h/.cpp`, `ApexSfx.h/.cpp`

- `UApexVehicleFXComponent : UActorComponent` reads owner `AApexVehicle` state each tick and drives:
  - **Camera**: FOV 90 → 110 with speed, plus a +12 kick on nitro (eased). Camera shake from procedural noise offsets on the spring arm socket (speed rumble, nitro shake, landing thump, takedown punch). Spring arm length shortens slightly on nitro (a "pull-in").
  - **Post-process** on the vehicle camera: motion blur amount by speed, chromatic aberration and vignette on nitro, bloom up on Shockwave, a desaturate punch on Wreck. Adds a `M_Apex_SpeedPP` blendable (radial lines/blur) if it exists, setting `SpeedAmount` and `NitroAmount`.
  - **Particles** via `UApexParticlePool` (an instanced static mesh pool of simple sprites/cubes with velocity, gravity, drag, scale-over-life and colour via per-instance custom data): nitro flame cones at exhausts (`ApexConst::ConeMesh`, glow material), tire smoke when skidding/drifting, sparks on hits and scrapes, a shockwave ring, debris chunks on takedown, landing dust, and neon speed streak quads around the car at high speed.
  - **Lights**: `UPointLight`/`USpotLight` headlights, tail lights that brighten under braking, underglow point light in the accent colour that pulses with nitro.
  - **Skid marks**: dark decal-like quads via a second ISM, faded and recycled.
- `UApexEngineAudioComponent : USynthComponent` (AudioMixer). This is a procedural engine: two detuned saw oscillators plus a sub sine, with pitch from `GetEngineRPM01()` and gear-shift dips (fake 6-speed), a load-based low-pass, a nitro turbo whine and hiss layer, and tire squeal noise when drifting. It is mono and spatialized for AI cars, with a 2D mix for the player. It must be cheap and must not allocate on the audio thread.
- `ApexSfx`: static helpers to play one-shot procedural sounds (whoosh, crash, UI blip, countdown beep, go horn) via a small pooled `USynthComponent` subclass. API: `ApexSfx::Play(UObject* WorldContext, EApexSfx Type, FVector Location = FVector::ZeroVector, float Volume = 1.f)`, where `enum class EApexSfx { UIMove, UIConfirm, UIBack, CountBeep, CountGo, NearMiss, Takedown, Crash, NitroStart, Shockwave, PerfectNitro, Land, Whoosh, Finish }`.
- **Audio hooks**: every `EApexScoreEvent` and every race phase change has an `ApexSfx` call, so a later swap to real sound assets is local to `ApexSfx.cpp`.

### 3. Track and world: `ApexTrack.h/.cpp`, `ApexTrackLayouts.h/.cpp`, `ApexTrackPieces.h/.cpp` (boost pad, ramp trigger, checkpoint), `ApexEnvironment.h/.cpp`, `ApexScenery.h/.cpp`

- `AApexTrack : AActor` holds `USplineComponent* MainSpline` (closed loop) plus `TArray<USplineComponent*> Shortcuts`. It builds:
  - The road ribbon (`UProceduralMeshComponent`, complex collision): per-point width and bank angle, UVs in metres so the road material can draw lane lines, a slight crown, and an underside so it reads as a bridge where elevated.
  - Side walls/barriers (low, with neon emissive strips on top in the track theme colour) and gaps where shortcuts branch.
  - Neon edge lines, chevron signs on corners, start/finish gantry with a big glowing arch, and checkpoint gates (invisible triggers, about 24 evenly spaced).
  - Ramps: wedge kickers, big jump ramps with matching landing slopes, and twisted barrel-roll ramps (one side raised, ~25° twist) with an `AddAirSpin` trigger.
  - Boost pads (glowing chevrons, `AApexBoostPad` overlap → `ApplyBoostPad(60, 1.2)` + `AddNitro(0.15)`).
  - Scenery via `AApexScenery`: instanced buildings with emissive windows, neon signs (unbranded glyph shapes), light poles, cranes and containers for the harbor theme, mesas/rocks and cacti for the canyon theme, plus a water/ground plane.
- `ApexTrackLayouts` turns track Ids into control-point data: a `struct FApexTrackPoint { FVector Location; float Width = 1800.f; float BankDeg = 0.f; uint8 Flags; }` with flags for Ramp, BigJump, BarrelRoll, BoostPad, NoWall, Tunnel and ShortcutStart/End. It also lists shortcuts as point arrays, and gives a theme (colours, sky time of day, fog). Two layouts:
  - `neon_harbor`: about 5 km loop, night, elevation ±40 m, 2 banked sweepers, a hairpin, a long straight with boost pads, a harbor jump over water (gap ~60 m), a barrel-roll ramp, a container-yard shortcut and a tunnel.
  - `solar_canyon`: about 6.5 km, sunset, big mesa jumps, 2 barrel-roll ramps, a cliffside shortcut, wide sweepers.
- Public API:
  ```cpp
  static AApexTrack* Get(const UObject* WorldContext);   // first AApexTrack in world (cached)
  void BuildTrack(FName TrackId);                         // idempotent; called by the race game mode
  FName GetTrackId() const;
  float GetLapLength() const;                             // cm along MainSpline
  float GetDistanceAlongTrack(const FVector& WorldLoc) const;  // projects onto MainSpline (works from shortcuts too)
  FTransform GetTransformAtDistance(float Distance, float LateralOffset = 0.f) const; // on road surface, rotation = road (incl. bank)
  FVector GetRightVectorAtDistance(float Distance) const;
  float GetWidthAtDistance(float Distance) const;
  float GetLateralOffset(const FVector& WorldLoc) const;  // signed cm from centreline (right +)
  bool IsOffTrack(const FVector& WorldLoc) const;         // also true off any shortcut
  FTransform GetRespawnTransform(float Distance) const;   // centre, slightly raised, facing forward
  FTransform GetGridTransform(int32 SlotIndex) const;     // 2-wide staggered grid behind start line
  int32 GetNumCheckpoints() const; float GetCheckpointDistance(int32 Index) const;
  // AI helpers
  float GetRecommendedSpeedKmh(float Distance) const;     // from curvature ahead (precomputed table)
  float GetRacingLineOffset(float Distance) const;        // cm, outside-inside-outside
  bool GetShortcutAhead(float Distance, float LookAhead, int32& OutShortcutIndex) const;
  USplineComponent* GetShortcutSpline(int32 Index) const;
  float GetMinZ() const;
  const struct FApexTrackTheme& GetTheme() const;
  // markers the race/FX systems read
  bool IsJumpAhead(float Distance, float LookAhead) const;
  TArray<float> GetTrafficLaneOffsets() const;            // e.g. {-450,-150,150,450}
  ```
- `AApexEnvironment : AActor`: spawns a directional light (moon or sunset), sky atmosphere, sky light (real-time capture), exponential height fog (volumetric, tinted), volumetric clouds for the canyon, and an unbound `APostProcessVolume` with exposure locked, bloom, film grain off, and lens flares on. Theme comes from `FApexTrackTheme`.

### 4. Race, AI and traffic: `ApexRaceGameMode.h/.cpp`, `ApexRaceGameState.h/.cpp`, `ApexAIDriverComponent.h/.cpp`, `ApexTrafficCar.h/.cpp`, `ApexTrafficManager.h/.cpp`

- `AApexRaceGameMode : AGameModeBase`. Default pawn is none (it spawns vehicles itself). Player controller is `AApexPlayerController` and HUD is `AApexHUD`.
  - `BeginPlay`: get `UApexGameInstance` selection, spawn or find `AApexTrack` and call `BuildTrack(id)`, spawn `AApexEnvironment`, spawn the player car on grid slot = last (start at the back, like an arcade comeback) and `NumOpponents` AI cars with random other specs, rival names and paints. Each AI car gets an `UApexAIDriverComponent`. Spawn `AApexTrafficManager` if traffic is enabled.
  - Phases: PreRace (2.5 s orbit camera via `SetViewTargetWithBlend` to a spawned `ACameraActor` circling the grid) → Countdown (3 s, beeps, input disabled, but holding throttle at "GO" ±0.25 s gives a **perfect start** boost) → Racing → Finished. After the player finishes, AI keep racing for 4.5 s, then results; any fresh key goes there at once. `SubmitRaceResult` and the results screen are shown by the HUD.
  - Progress tracking each tick: for each racer `Track->GetDistanceAlongTrack`, unwrapped across the start line using the checkpoint sequence (prevents shortcut or reverse exploits), laps, positions, best lap. Overtake events for the player.
  - Score and credits: listens to every vehicle's `OnScoreEvent`. Player score accumulates (`PointsFor`, the one table: Takedown 1500, payback 2500, each further takedown within 10 s +1000 more, clean lap 750, BarrelRoll 400, FlatSpin 300, Shortcut 300, Overtake 250, Shockwave 150, NearMiss 100, PerfectNitro 100, smash 100, BigAir 100/s, Drift value). Credits = position bonus (1st 3000, 2nd 2000, 3rd 1500, other 600) + score/10.
  - Exposes `float GetRaceTime() const`, `int32 GetCountdownNumber() const` (3, 2, 1, 0 = GO, -1 = none), `EApexRacePhase GetPhase() const`, `void RestartRace()`, `void QuitToMenu()`, and `int32 GetTotalLaps() const`.
- `AApexRaceGameState : AGameStateBase`: `TArray<FApexRacerStanding> Standings` (sorted by position), `FApexRacerStanding* FindStanding(const AApexVehicle*)`, `const FApexRacerStanding* GetPlayerStanding() const`, `EApexRacePhase Phase`, `float RaceTime`, `int32 TotalLaps`, `float LapLength`.
- `UApexAIDriverComponent : UActorComponent` drives its owner `AApexVehicle` through the public input setters:
  - pure-pursuit steering toward a target point `LookAhead = 1200 + speed * 0.9` along the track at `RacingLineOffset + PersonalOffset`
  - throttle and brake from `GetRecommendedSpeedKmh` with a per-driver skill (0.85–1.05)
  - drifts through tight corners
  - nitro on straights or when behind
  - occasionally takes shortcuts
  - avoids cars ahead by shifting its offset
  - takes aggressive takedown swipes at the player when alongside (by skill)
  - rubber-banding: nothing within a stretch of road around the player (15-90 m ahead by skill, 30 m behind); beyond it a few per cent of speed, more once it is out of sight, less towards the flag
  - hunts: closes in on the player, leans on its door or slams it. A hunt waits over jumps and forks instead of ending; a driver the player took out comes back for more
  - recovers when stuck (reverse + respawn)
- `AApexTrafficCar : AActor` is a kinematic, simple box car (placeholder from basic shapes, random civilian colours, emissive tail lights). It moves along the track at 80–140 km/h in a lane offset in the race direction. On a takedown (vehicle hits it hard) it switches to simulated physics, gets a launch impulse, and despawns after 4 s. It acts as a near-miss target. Two lanes side by side always stay open over 60 m of road (`LeavesLine`, `OpenBlocks`), and civilians brake for slow racers. `AApexTrafficManager` keeps about 14 traffic cars spread ahead of and behind the player and recycles any that fall more than 600 m behind.

### 5. UI: `ApexHUD.h/.cpp`, `ApexMenuGameMode.h/.cpp`, `ApexMenuWidgets.h/.cpp` (Slate), `ApexUIStyle.h/.cpp`

- `AApexHUD : AHUD`, drawn on Canvas, all procedural:
  - Bottom-right: speed in km/h, a speed strip, and the nitro bar in three charges that flashes in the perfect window and turns magenta when full (Shockwave).
  - Top-left: position "3/8" in large text and lap "LAP 2/3". Top-right: race time, current lap and best lap.
  - Minimap (track spline polyline from `AApexTrack` sampled on BeginPlay, with dots for racers and the player arrow).
  - Callouts one at a time on a plate under the progress strip ("TAKEDOWN  RAZORBACK  +1,500"), small chips on the right (overtake, smash, slipstream), wrong-way warning.
  - First-race hints (`DrawHints`): one line at a time, when it applies (a bend: drift; a charged bar: nitro; a burn: the perfect tap; a rival close by: the takedown), gone once done, none after three races.
  - Countdown numbers (huge, coloured) and "GO!". Wreck overlay "WRECKED". Speed lines (radial streaks at the screen edge when over 250 km/h or on nitro). A "FINAL LAP" banner.
  - Results screen (positions table, credits earned, Restart / Garage buttons via keyboard, gamepad and mouse) and a pause menu (Resume / Restart / Quit).
  - `void TogglePause();`, `void ShowResults();`, `void PushPopup(const FText& Text, FLinearColor Color, float Scale=1.f)`. Binds to the player vehicle's `OnScoreEvent` itself.
- `AApexMenuGameMode`: menu map game mode. It spawns a showroom: a turntable with the selected car (an `AApexVehicle` spawned with physics disabled and a slow rotation, or a lightweight preview actor that reuses the vehicle's placeholder-body builder — prefer spawning `AApexVehicle` with `SetupFromSpec` and calling `SetPreviewMode(true)`), dramatic lighting, and a camera. It shows the Slate menu. A pointer left lying on the window selects nothing: it has to be moved 14 points after the last key press (`ApexMenu::PointerMoved`).
- Slate menus (`ApexMenuWidgets`): Title (NITRO RIFT, PRESS ENTER) → Main (Race, Garage, Settings, Quit) → Garage (left/right through cars, stat bars, class badge, price/BUY/SELECT, paint swatches) → Track select (`ApexTrackShow`: a full-screen picture rendered by the game, the route, facts and race setup) → `StartRace()`. Settings: volume, quality preset (sg.* via `UGameUserSettings`), fullscreen toggle. Keyboard, gamepad and mouse all work. A bold neon style: dark translucent panels, cyan/magenta accents, big condensed type (engine font `Roboto` bold/italic at large sizes).
- **Contract addition for the vehicle**: `void SetPreviewMode(bool b)` disables physics, input, wreck and respawn logic, and camera (the menu supplies its own camera).

### 6. Tooling: `Content/Python/apex_setup.py`, `Content/Python/apex_import_assets.py`, `scripts/*.sh`

- `apex_setup.py` (idempotent) creates:
  - **Materials**, all with params `Color`, `EmissiveStrength`, `Metallic`, `Roughness`, `Opacity` where relevant:
    - `M_Apex_Paint`: metallic paint, clear-coat shading model.
    - `M_Apex_Emissive`: unlit-ish emissive.
    - `M_Apex_Road`: dark asphalt with lane lines from UVs in metres and an edge glow.
    - `M_Apex_Glass`, `M_Apex_Smoke` (translucent, particle colour from per-instance custom data 0–3).
    - `M_Apex_Ground`: world-aligned grid.
    - `M_Apex_SpeedPP`: post-process radial blur and speed lines with `SpeedAmount`/`NitroAmount`.
  - **Maps**: `/Game/Maps/MainMenu` (World Settings GameMode = `ApexMenuGameMode`) and `/Game/Maps/Race` (GameMode = `ApexRaceGameMode`), each with just a `PlayerStart`.
- `apex_import_assets.py` reads `assets-src/manifest.json` (written by the asset thread), imports FBX/GLB/OBJ and textures into `/Game/NeonApex/Imported/...`, and writes `Game/Content/NeonApex/Data/imported_assets.json` mapping car ids to mesh paths. C++ reads that file at startup (`ApexCatalog` will be extended by the lead) to set `BodyMesh`/`WheelMesh`.
- `scripts/setup_content.sh` runs the editor headless with `-run=pythonscript -script=...`. `scripts/build_editor.sh` builds the editor target. `scripts/package_mac.sh` runs UAT BuildCookRun → `Packaged/Mac`. `scripts/run_game.sh` launches the packaged app.

## Coding conventions

- Write for UE 5.8: `TObjectPtr<>` for UPROPERTY members, include what you use, `#include "X.generated.h"` last in headers.
- Never assume content exists. Guard every `LoadObject` and fall back via `ApexAssets`.
- Use no `ConstructorHelpers::FObjectFinder` for `/Game/` content, because a missing asset logs errors in the constructor. Engine `/Engine/BasicShapes` finders are fine.
- Keep tick cost low: no per-frame allocation, and cache component pointers.
- Physics forces go in a physics-substep-safe way. Use `Body->AddForce/AddForceAtLocation/AddTorqueInDegrees` in Tick with velocity-change or accel semantics and clamp `DeltaTime`. If using async physics callbacks, keep it simple; plain Tick with substepping enabled in config is acceptable.

## AAA car rendering pass (after first playable)

Chirag's direction: the cars must look AAA. That means detailed exhausts with nitro coming out of them, mirrors, reflections, all of it. The asset thread builds detailed original car meshes, and the game side does the following.

- **Imported cars**: `SM_<Name>_Body` and wheels, placed from `car.json` (wheel hubs, exhaust points and direction, light positions, paint variants, mass, stats). The placeholder body is used only when no import exists.
- **Layered car paint** (`M_Apex_CarPaint`):
  - base colour from a car.json variant
  - metallic flake layer (a tiled flake normal, sparkling under highlights)
  - clear-coat shading model with clear-coat normal
  - fresnel rim tint (a pearlescent option from the accent colour)
  - dirt/wear parameter at 0 by default
  - material instances per paint variant
- **Reflections**: Lumen reflections at high quality (`r.Lumen.Reflections.*`, screen traces on), a reflection-capture fallback, a wet-asphalt road (low roughness and puddle masks) so neon smears across the road and paint, and a planar-free mirror look. Mirrors get `M_Apex_Mirror`, which is chrome with roughness about 0, through Lumen. On the player car only, an optional low-res `USceneCaptureComponent2D` rear-view texture can feed the mirror glass at 30 Hz. Glass is a dark tinted translucent with screen-space reflections.
- **Exhaust nitro**: attached at the `car.json` exhaust points along the exhaust direction.
  - A layered flame: a blue-white core cone, an outer violet-blue plume and a flipbook billboard if the asset thread ships one.
  - Shock diamonds (mach-disc rings) during Perfect/Shockwave tiers.
  - Heat shimmer (a refraction quad), exhaust pops with sparks on lift-off, and a point light flicker at the tips.
  - Niagara systems are authored by `apex_setup.py` if feasible. Otherwise the C++ pool handles it.
- **Lights**: emissive LED strips from `M_Headlight`/`M_Taillight`/`M_Brakelight` driven by MIDs, plus real spot lights for the player headlights with IES-like falloff.
- **Wheels**: motion-blur-friendly rim spin, brake discs that glow orange after hard braking, and visible calipers.

## World pass (cities, set pieces, life)

The full plan and contracts are in `docs/world-pass-plan.md`. In short:

- `ApexWorldTypes.h` and `ApexAssetRegistry.h` are frozen contracts. `UApexAssetRegistry` (a game-instance
  subsystem) reads `imported_assets.json` and hands out meshes, materials and traffic info by `EApexPiece`.
- `AApexScenery` owns all instanced draws. It implements the world query, instance sink and procedural kit
  interfaces. The build order is `FApexSetPieces` (landmarks per track), then `FApexCityGenerator` (blocks,
  skyline layers, roadside dressing), then a flush to ISMs, then Lumen proxy cards, then `AApexWorldLife`
  (ambient traffic lanes, drones, the drone show, pooled point lights, rain).
- Life-layer instances are purely visual: no collision, no shadows, and kept out of Lumen and distance fields.
- Perf budget (M1 Max, 1440p at 67% TSR): daytime tracks have no AI or pooled local lights, and their sky
  light is captured once after spawn (`apex.World.StaticSkyCapture`). Night AI lights fade out past 90 m.
  Lumen card captures are capped at 48 a frame. Use `-ApexPerfLog` to check a change; it dumps `ProfileGPU`
  on slow frames.
- Road detail: `ApexRoadDecals::Build` (called by `AApexTrack::BuildTrack` after the scenery) swaps the
  `T_Road_Ribbon*` variant into the road MIDs and places instanced mesh decals (skids, puddles, cracks, drains,
  arrows, chevrons, crosswalks) in road space. `apex.RoadDecals 0` or `-ApexNoRoadDecals` turns the decals off.
- Materials for the imported world come from `apex_world_materials.py` (`M_W_*` masters), then
  `apex_city_kit_materials.py` (kit surface, masked, neon tube, LED screen masters and an
  `MI_W_<group>__<slot>` per facade, signage, rooftop, street and set-piece slot) and
  `apex_road_detail_materials.py` (`M_Apex_RoadDecal` and the decal atlas MIs), then the car materials and the
  slot binder. `apex_setup.py` runs them in that order and must end with `APEX_SETUP: OK`.
- Build-time switches for bisecting the world: `apex.World.Flights`, `apex.World.DroneShow`,
  `apex.World.Searchlights` (life layer), `apex.World.Density`, `apex.World.Traffic`, `apex.RoadDecals`.
  Runtime: `apex.World.Life`, `apex.World.LightPool`, `apex.World.Rain`, `apex.World.NightVolumetricFog`,
  `apex.World.MoonShadows`, `apex.World.StaticSkyCapture`. Diagnostics: `apex.World.DroneShowColors`,
  `apex.World.TrafficTeleport`. The README has the full table.

### Life layer and motion vectors

An ISM instance's previous transform on the GPU is whatever it was at its last push. `AApexWorldLife` therefore pushes
with `bTeleport` (no motion vectors) whenever an instance jumps rather than moves: a side-traffic lane that was not
pushed for 0.25 s (out of range, over the update budget, or after a camera jump), a car or train that wraps to the
start of an open path, and any flyer or lane car that the lens clearance hides or shows again. Without it TSR and
the post chain saw minutes of travel as one frame of motion and smeared flat colour and black blocks over the next
frames (the harbor beauty-shot artifact). Hidden instances are squashed to a point, never scaled to zero (a zero
scale gives the GPU scene a NaN inverse transform).

Lens clearance (beauty director only): `SetLensClearance(Lens, Subject, LensRadiusCm, LineRadiusCm)` collapses
flyers and side-traffic cars within the radius of the lens or of the segment to the subject, from the next tick,
until `ClearLensClearance()`. `GetLensHiddenCount()` and `GetLensRestoredCount()` report what it did, and
`GetLensTestSubject()` hands the director a flyer or lane car to chase for `-ApexLensTest`.

## Test director: `ApexDirector.h/.cpp`

`AApexDirector` is spawned by both game modes when any `-Apex*` flag is on the command line. It applies the
selection flags, starts a quick race, attaches an autopilot, takes timed screenshots, logs perf and runs the
beauty cameras. The flags are listed in the header and in the README.

- **Beauty cameras** are data, not placed actors: `FBeautyCam` gives a road (0 main, 1 shortcut, -1 legacy aerial,
  -2 world metres), a control point, and the camera, look target and car pose as metres along the road from that
  point, lateral offset (right +) and height above the surface. A layout edit that keeps point indices keeps
  every shot. Harbor and canyon have 12 each, and the names and slots must stay as they are, because before/after
  comparisons pair shots by `<nn>_<name>` (`docs/screens/world-pass/before/`). When a set piece moves to another
  point, move the camera's anchor point with it, not the offsets.
- The player car is frozen with `SetPreviewMode(true)` and posed for each shot (on the road, mid-jump or mid-roll;
  rolled about its centre using the measured ride height). It is parked under the start for shots without it.
- Each shot: traffic actors and rivals near the lens or the line to the car are hidden, the life layer's lens
  clearance is set, the view settles (`-ApexBeautySettle`, default 5 s), texture streaming is flushed, and the shot
  is taken with the HUD hidden. `-ApexBeautyProbe` logs what the camera sits inside and what blocks it.
- **Shot size**: shots are taken at `-ApexShotRes`, or else `-ResX`/`-ResY`. The engine shrinks a windowed
  `-ResX`/`-ResY` that does not fit the desktop work area (1920x1080 became 1280x720 on this Mac), so the director
  asks for the size again with `FSystemResolution::RequestResolutionChange` once the viewport exists. If the
  viewport still differs, `TakeShot` uses `HighResShot` at the wanted size with `r.HighResScreenshotDelay` 12, so
  TSR and Lumen history settle at the new size before the capture.

