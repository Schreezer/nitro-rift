> Status (lead, 2026-12-15): Phase 0 is done. The contract headers `Public/ApexWorldTypes.h` and `Public/ApexAssetRegistry.h` are committed (FROZEN), `Private/ApexAssetRegistry.cpp` is a link stub for Agent A to replace, Build.cs has Json, the importer stages data files and uses the 5k-tri Nanite threshold, `-ApexBeautyShots` exists in ApexDirector, and the "before" shots are in `docs/screens/world-pass/before/`. Materials (M_Apex_*) and maps DO exist now; the §1 note saying Content is empty is out of date. The ready asset groups + Vanta are being imported into `/Game/NeonApex/Imported/...` and `Content/NeonApex/Data/imported_assets.json` is written when that finishes.

# World pass plan: Rift City (neon_harbor) and Solar Canyon (solar_canyon)

This is a plan only. No files were edited and no bug-hunt findings were touched.

## 0. Decisions

1. **Generation stays in C++ ISM/HISM. No PCG this pass** (reasons in §8). The new generators are plain C++ classes that run inside `AApexScenery::BuildForTrack`, plus one ticking actor, `AApexWorldLife`, for things that move.
2. **A runtime asset registry** (`UApexAssetRegistry`, a `UGameInstanceSubsystem`) reads `imported_assets.json` and exposes meshes by name, group, prefix and *semantic piece*. Every lookup can return null, and then the caller uses the existing procedural builder. The game must look no worse than today when no imports exist.
3. **Materials are bound at runtime by slot name.** The importer creates throwaway materials per FBX slot. The registry swaps each slot to `MI_W_<group>__<slot>`, or else `MI_W_<slot>`, both created by `apex_setup.py`. Mesh assets are never edited, so re-imports are safe.
4. **The contracts are written first.** The lead commits `ApexWorldTypes.h` and `ApexAssetRegistry.h` (§3) verbatim before spawning agents, so all 5 agents compile against fixed headers from the start.
5. **M1 Max is the target.** 1440p output at 67% TSR, software Lumen, VSM kept, moon shadows off at night, a pooled set of 24 unshadowed lights for neon halos, and explicit instance and draw budgets (§9).

## 1. Current state and gaps found while reading

| Finding | Impact | Action (owner) |
|---|---|---|
| `Game/Content` has **no `.uasset` or `.umap` at all**: `apex_setup.py` and the importer were never run in this checkout. `Content/NeonApex/Data/imported_assets.json` does not exist. | Today's game uses `BasicShapeMaterial` fallbacks. A "before" shot taken now would be unfairly bad. | Phase 0: run `apex_setup.py`, then `apex_import_assets.py`, *then* capture "before" (lead). |
| The importer lists `data_files` (traffic.json, props.json, road_pieces.json, facade `*_placement.json`) but **does not copy them**. Packaged builds can't read `assets-src/`. | The registry can't get wheel hubs, paint variants or placement lists in a packaged build. | Lead: the importer copies each data file to `Content/NeonApex/Data/src/<group>/<name>` and adds the key `"staged": "NeonApex/Data/src/..."` (additive, schema-legal). `DirectoriesToAlwaysStageAsUFS=NeonApex/Data` already covers it. |
| The importer enables Nanite for **all** `environment/city` buildings, which are 98 to 1,294 tris and ship hand-made LOD1s. | Nanite meshes drop the imported LOD chain and use a generated fallback. | Lead: change the rule to `nanite = tris_lod0 > 5000` (facade buildings 7k to 37k, set pieces, grandstand, tire wall). Keep the towers non-Nanite with LOD1 at screen size 0.15. Never use Nanite for masked or WPO materials (crowd, palms, chain-link). |
| `NeonApex.Build.cs` has no `Json` module. | The registry can't parse JSON. | Phase 0 (lead): add `"Json"` to PrivateDependencyModuleNames. |
| **Nanite on M1:** the engine's `Mac/DataDrivenPlatformInfo.ini` declares `METAL_SM6 bSupportsNanite=true, bSupportsUInt64ImageAtomics=true`, but whether the M1 GPU passes the runtime 64-bit atomics check is unverified. | It may silently fall back. | The plan works either way: LOD1 or auto-LOD fallbacks and per-layer cull distances. Check on first launch with the log line, `r.Nanite` and `stat nanite`, and record the result. |
| The road PMC has UV0.x = metres from the left edge, UV0.y = metres along, vertex colour R = 0..1 across. The road_detail ribbon contract wants U = m/10 along and V = 0..1 across. | It can be mapped in the material: `U = UV0.y/10`, `V = VertexColor.R`. | **No change to ApexTrack.cpp** for the road texture (Agent E). |
| **No canyon assets exist** in `assets-src` (no rocks, mesas, cacti or desert props). | solar_canyon has the biggest visual gap. | Procedural upgrades plus requests to the asset thread and optional Fab content (§12). |
| In-progress groups exist on disk: `environment/{facades, signage, street, rooftops, setpieces, road_detail}`. Their slugs will be `environment_facades`, `environment_signage`, `environment_street`, `environment_rooftops`, `environment_setpieces`, `environment_road_detail`. | They need to slot in later with no code changes. | The registry's piece table lists the new-kit names and prefixes *first* and the ready kits after them (§3.3). |
| Software Lumen can't see PMCs (bug-hunt, unverified). `BuildLumenProxies` exists. | Every world mesh added here is a static mesh or ISM with distance fields, so Lumen sees the city. | Nothing new needed. |

Layout facts the set pieces depend on (verified by numbering `ApexTrackLayouts.cpp`):

- **neon_harbor** has 66 main points (0..65) and one shortcut with interior points SC0..SC6.
  - BoostPad: 1, 2, 8. BigJump: **10** (gap 60 m). ShortcutStart: **17** (Side -1, left). BarrelRoll: **24** (lat +5 m). ShortcutEnd: **32**. Tunnel: **39..44**. Ramp: **64** (lat -5.5 m). Shortcut Ramp: **SC2** (12 m container obstacle).
  - Hairpin: 48..56, centre (-786, -240) m, r 62 m.
- **solar_canyon** has 60 main points (0..59) and one shortcut with SC0..SC8.
  - BoostPad: 1, 2, SC4. BigJump: **9** (70 m) and **39** (55 m). ShortcutStart: **16** (Side +1, right). ShortcutEnd: **27**. BarrelRoll: **29** (lat +6) and **48** (lat -6). Ramp: **57** (lat -6.5).
- A point's distance is `Track->GetRoad(0).ControlDistances[i]`. Shortcut interior point j is at `GetRoad(1).ControlDistances[j+2]`.

## 2. Call graph (how the track and scenery call the new code)

```
AApexRaceGameMode::BeginPlay
 └ AApexTrack::BuildTrack(id)                         (unchanged order)
    ├ BuildStartGantry()   ── skips the procedural arches if ApexWorldFlags::UseImportedStartGantry(this)
    ├ BuildTunnels()       ── skips PortalISM/HeadwallISM if ApexWorldFlags::UseImportedTunnelPortals(this)
    ├ BuildPillars()       ── uses SM_Road_ElevatedPillar (+ cylinder extension below -14 m) if UseImportedPillars(this)
    └ SpawnScenery() → AApexScenery::BuildForTrack(Track)
         CreateMaterials, GatherRoadPoints, grids, BuildTunnelMouths, BuildTerrain, BuildGroundRing, BuildWater
         FApexWorldContext Ctx = MakeWorldContext(Track)   // this = IApexWorldQuery + IApexInstanceSink + IApexProceduralKit
         FApexSetPieces SP;  SP.Build(Ctx);                 // first: claims ground and flight envelopes
         if (!SP.HandlesBarrelRollLandmarks()) BuildBarrelRollLandmarks(Track);
         FApexCityStats CS;
         if (FApexCityGenerator::CanBuild(Ctx)) CS = FApexCityGenerator().Build(Ctx);
         if (!CS.bReplacesFill) { BuildRoadsideGlyphs; Style==Harbor ? BuildHarbor : BuildCanyon; }   // today's look
         else if (Style==Canyon) BuildCanyon(Track);        // mesas, rocks, cacti stay; the city profile adds on top
         if (!CS.bStreetLights) BuildLightPoles(Track);
         FlushInstances(); FlushWorldSink();                // creates ISM/HISM, applies slot MIs and custom data
         BuildLumenProxies(Track);
         Life = SpawnActor<AApexWorldLife>(owner=this); Life->Init(Track, Ctx.Anchors, Ctx.Registry);
AApexEnvironment::ApplyTheme  ── night: sky dome + cubemap skylight, sky yaw toward Track->GetScenery()->GetAnchors().LandmarkLocation
```

Quay cranes and container yards stay inside the old `BuildHarbor`. When the city generator replaces the fill, it calls them through `IApexProceduralKit::AddCraneRow()` and `AddContainerYardsNearQuays()`, so nothing is lost.

## 3. Contracts (Phase 0, committed verbatim by the lead)

### 3.1 `Public/ApexWorldTypes.h` (frozen. Changes go through a `// CONTRACT-REQUEST:` note)

```cpp
#pragma once
#include "CoreMinimal.h"
#include "UObject/WeakObjectPtrTemplates.h"

class AApexTrack; class UApexAssetRegistry; class UStaticMesh; class UMaterialInterface;
class USceneComponent; class UStaticMeshComponent; struct FApexTrackLayout;

/** Per-instance custom data shared by every world material (components use 8 floats). */
namespace ApexWorldCD { enum : int32 { TintR = 0, TintG, TintB, Intensity, Variant, Phase, LitFraction, Extra, Num }; }

enum class EApexWorldLayer : uint8 { Street, Near, Mid, Far, Backdrop, SetPiece, Life };

struct FApexInstanceDesc
{
	FTransform Xform;
	float CD[ApexWorldCD::Num] = { 1.f, 1.f, 1.f, 1.f, 0.f, 0.f, 0.3f, 0.f };
};

/** What makes an instance bucket (one ISM/HISM component per unique key). */
struct FApexDrawKey
{
	UStaticMesh* Mesh = nullptr;
	UMaterialInterface* Material0 = nullptr;  // procedural pieces: slot-0 override. Imported pieces: nullptr (slot MIs from the registry)
	FName Group = NAME_None;                  // registry group slug, used for slot-MI lookup
	EApexWorldLayer Layer = EApexWorldLayer::Near;
	bool bCollision = false;
	bool bShadow = true;
	float CullDistance = 0.f;                 // cm, 0 = never
	int32 ForcedLod = 0;                      // 0 = auto, 2 = LOD1 (Far layer)
	bool bLumen = true;                       // false: bAffectDistanceFieldLighting / bAffectDynamicIndirectLighting off
};

class IApexInstanceSink
{
public:
	virtual ~IApexInstanceSink() {}
	virtual void Add(const FApexDrawKey& Key, const FApexInstanceDesc& Inst) = 0;
	/** A single movable component (rotating rings, turbine rotors). Attached to the scenery, registered right away. */
	virtual UStaticMeshComponent* AddMovable(const FApexDrawKey& Key, const FTransform& Xform) = 0;
};

class IApexWorldQuery
{
public:
	virtual ~IApexWorldQuery() {}
	virtual float GroundHeight(const FVector2D& XY) const = 0;
	virtual float RoadClearance(const FVector2D& XY, float SearchRadius) const = 0;  // cm beyond the nearest road's wall
	virtual bool FootprintClear(const FVector2D& C, const FVector2D& AxisX, float HalfX, float HalfY, float Margin) const = 0;
	virtual bool InWater(const FVector2D& XY, float Margin) const = 0;
	virtual float WaterEdgeDistance(const FVector2D& XY) const = 0;
	virtual bool TryOccupy(const FVector2D& C, float Radius) = 0;
	virtual bool IsOccupied(const FVector2D& C) const = 0;
	virtual bool NearTrackFeature(int32 Road, float Distance, float Margin) const = 0;
	/** Inside any jump/roll flight envelope: [ramp start, landing end] x (half width + 4 m) x (lip Z - 2 m .. lip Z + 25 m). */
	virtual bool InFlightEnvelope(const FVector& P, float Radius) const = 0;
	virtual FBox2D GetTerrainBounds() const = 0;
	virtual float GetWaterZ() const = 0;
	virtual void GetQuayEdge(TArray<FVector2D>& OutPoints, TArray<FVector2D>& OutLandNormals) const = 0;
};

/** Today's procedural look, kept as a fallback (implemented by AApexScenery with its existing materials). */
class IApexProceduralKit
{
public:
	virtual ~IApexProceduralKit() {}
	virtual void AddBuilding(const FVector2D& C, float YawDeg, float SX, float SY, float H, bool bFrontRow, const FVector2D& Facing, bool bFar) = 0;
	virtual void AddGlyph(const FVector& Center, const FVector& Normal, float Size, int32 Type, int32 ColorIndex, bool bBacking) = 0;
	virtual void AddBox(int32 MatId, const FVector& Center, const FVector& AxisX, const FVector& AxisZ, const FVector& SizeCm, bool bCollision) = 0;
	virtual void AddCylinder(int32 MatId, const FVector& Center, const FVector& Axis, float Diameter, float Length, bool bCollision) = 0;
	virtual void AddCraneRow() = 0;                 // the existing quay cranes
	virtual void AddContainerYardsNearQuays() = 0;  // the existing container yards
	enum EMat : int32 { Dark, Concrete, Crane, GlowPrimary, GlowSecondary, GlowAccent, GlowWhite, Beacon, Lamp, Rock0, Rock1, Rock2, Building0 };
};

struct FApexLightAnchor { FVector Location = FVector::ZeroVector; FLinearColor Color = FLinearColor::White; float Intensity = 2000.f; float Radius = 1500.f; uint8 Priority = 1; };
struct FApexLanePath { TArray<FVector> Points; float SpeedKmh = 60.f; bool bLoop = false; float CarsPer100m = 2.f; bool bLightTrailOnly = false; };
struct FApexCrowdZone { FTransform Xform; FVector2D SizeCm = FVector2D(2000.f, 400.f); int32 Count = 40; float ExciteRadius = 8000.f; };
struct FApexRotator { TWeakObjectPtr<USceneComponent> Component; FRotator RateDegPerSec = FRotator::ZeroRotator; };
enum class EApexFlightKind : uint8 { Drone, Airship, Heli, Balloon, Train, Birds };
struct FApexFlightPath { TArray<FVector> Points; bool bLoop = true; float SpeedKmh = 40.f; EApexFlightKind Kind = EApexFlightKind::Drone; int32 Count = 1; };

struct FApexWorldAnchors
{
	TArray<FApexLightAnchor> Lights;
	TArray<FApexLanePath> Lanes;
	TArray<FApexCrowdZone> Crowds;
	TArray<FVector> SteamVents;
	TArray<FApexRotator> Rotators;
	TArray<FApexFlightPath> Flights;
	FVector LandmarkLocation = FVector::ZeroVector;   // Rift Spire / Solar Spire base
	float LandmarkHeight = 0.f;
	FBox SkyStageBox = FBox(ForceInit);               // drone-show volume (harbor)
};

struct FApexWorldContext
{
	const AApexTrack* Track = nullptr;
	const FApexTrackLayout* Layout = nullptr;
	UApexAssetRegistry* Registry = nullptr;
	IApexWorldQuery* Query = nullptr;
	IApexInstanceSink* Sink = nullptr;
	IApexProceduralKit* Kit = nullptr;
	FApexWorldAnchors* Anchors = nullptr;
	float Density = 1.f;          // apex.World.Density / -ApexWorldDensity=
	bool bNight = true;
	/** Deterministic per-module stream: hash(track id) ^ Salt. */
	FRandomStream MakeRng(uint32 Salt) const;
};

namespace ApexWorldMath
{
	/** Yaw (deg) that points a mesh's local +Y along world direction D (UE: yaw t maps X->(cos t, sin t), Y->(-sin t, cos t)). */
	inline float YawForLocalY(const FVector2D& D) { return FMath::RadiansToDegrees(FMath::Atan2(-(float)D.X, (float)D.Y)); }
	inline float YawForLocalX(const FVector2D& D) { return FMath::RadiansToDegrees(FMath::Atan2((float)D.Y, (float)D.X)); }
}
```

Facing rules (side `s` = +1 right, -1 left; `N = Right2D * s` points away from the road, `A = Forward2D`):

- **Front faces local +Y** (shopfronts, facade modules and buildings): `yaw = YawForLocalY(-N)`.
- **Road face on local -Y** (barriers, fences, grandstands, billboards): `yaw = YawForLocalY(N)`.
- **Faces local -X toward oncoming traffic** (signs, gates, gantries): `yaw = YawForLocalX(A)`.
- **Corner pivots** (`X 0..W` pieces): put the pivot at whichever lot end makes local +X run into the lot: `dot(LocalX, A) > 0 ? LotStart : LotEnd`.

### 3.2 `Public/ApexAssetRegistry.h` (signatures frozen. Agent A writes the .cpp)

```cpp
UENUM() enum class EApexPiece : uint8 { /* full list in §3.3 */ };

USTRUCT() struct FApexAssetEntry { GENERATED_BODY()
	UPROPERTY() FName Name; UPROPERTY() FName Group; UPROPERTY() FString ObjectPath; UPROPERTY() bool bMesh = true;
	UPROPERTY() int32 TrisLOD0 = 0; UPROPERTY() bool bNanite = false; UPROPERTY() int32 NumLods = 1;
	UPROPERTY() TArray<FName> Sockets; UPROPERTY() TArray<FName> MaterialSlots; UPROPERTY() FString Source; };

USTRUCT() struct FApexTrafficVehicleInfo { GENERATED_BODY()
	UPROPERTY() TObjectPtr<UStaticMesh> Body; UPROPERTY() TObjectPtr<UStaticMesh> Wheel; UPROPERTY() TObjectPtr<UStaticMesh> Wrecked;
	UPROPERTY() FVector WheelHubs[4]; UPROPERTY() float WheelRadius = 33.f; UPROPERTY() TArray<FLinearColor> Paints; };

UCLASS() class NEONAPEX_API UApexAssetRegistry : public UGameInstanceSubsystem { GENERATED_BODY()
public:
	static UApexAssetRegistry* Get(const UObject* WorldContext);   // never null: falls back to a rooted transient instance
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	void Reload();
	bool IsAvailable() const;                       // JSON parsed, schema >= 2
	bool HasGroup(FName GroupSlug) const;
	const FApexAssetEntry* Find(FName AssetName) const;
	UStaticMesh* GetMesh(FName AssetName);          // sync LoadObject + cache, nullptr if missing
	UTexture* GetTexture(FName AssetName);
	TArray<FName> FindNames(FName GroupSlug, const FString& Prefix) const;   // sorted, stable
	int32 NumVariants(EApexPiece Piece);
	UStaticMesh* GetPiece(EApexPiece Piece, int32 Variant = 0);   // nullptr -> caller uses the procedural fallback
	UStaticMesh* PickPiece(EApexPiece Piece, FRandomStream& Rng);
	FName GetPieceGroup(EApexPiece Piece, int32 Variant = 0);
	UMaterialInterface* GetSlotMaterial(FName SlotName, FName GroupSlug);  // MI_W_<group>__<slot> -> MI_W_<slot> -> nullptr
	void ApplySlotMaterials(UMeshComponent* Comp, FName GroupSlug);
	TSharedPtr<FJsonObject> GetDataFile(const FString& FileName);          // staged copy, editor falls back to assets-src
	bool GetTrafficInfo(FName Vehicle, FApexTrafficVehicleInfo& Out);       // from traffic.json
private:
	UPROPERTY(Transient) TMap<FName, TObjectPtr<UObject>> Loaded;
	TMap<FName, FApexAssetEntry> Entries; TSet<FName> Groups; bool bAvailable = false;
};

namespace ApexWorldFlags
{
	NEONAPEX_API bool UseImportedStartGantry(const UObject* Ctx);    // SM_Roadside_StartFinishGantry present
	NEONAPEX_API bool UseImportedTunnelPortals(const UObject* Ctx);  // both portal meshes present
	NEONAPEX_API bool UseImportedPillars(const UObject* Ctx);        // SM_Road_ElevatedPillar present
	NEONAPEX_API float GetWorldDensity();                            // apex.World.Density (default 1), -ApexWorldDensity=
}
```

How the registry loads:

- File: `FPaths::ProjectContentDir()/NeonApex/Data/imported_assets.json`, read with `FFileHelper::LoadFileToString` and parsed with `FJsonSerializer`. Check `schema >= 2`.
- Asset names are the keys of `"assets"`; keys shaped like `name@group` are also stored under the bare name.
- A missing file gives one `Warning` log line and an empty registry. Every lookup then returns null.
- Slot MIs live at `/Game/NeonApex/Materials/World/MI_W_<group>__<SlotWithoutM_>`, else `MI_W_<SlotWithoutM_>`. For example, `M_Bld_Windows` → `MI_W_Bld_Windows`, and the traffic glass → `MI_W_environment_props__Glass`. Slot names come from `UStaticMesh::GetStaticMaterials()[i].ImportedMaterialSlotName` at runtime, so the JSON is not needed for this step.

### 3.3 Semantic piece table (in `ApexAssetRegistry.cpp`, newest kits first, `*` = prefix)

| Piece | Candidates in priority order |
|---|---|
| FacadeBuilding | `SM_Env_FacBld_*` (environment_facades) |
| Midrise | SM_Env_Bld_MidriseWide01, MidriseL01, LowBlock01, BalconyStack01 |
| Tower | SM_Env_Bld_TowerTall01, TowerStepped01, TowerTwist01, TowerAngled01, CurvedGlass01, TowerSlim01 |
| Shopfront | SM_Env_Shopfront_A..D |
| Sidewalk10 / Sidewalk5 / SidewalkCorner / Plaza / PlazaNeon / Pier10 / Palm | the environment/city ground set |
| RoofProp | `SM_Roof*` (rooftops), SM_Env_Roof_HVAC01, WaterTank01, Antenna01, SM_Prop_RooftopAC, SM_Prop_SatelliteDish |
| RoofSign | `SM_Sign_Roof_*` (signage), SM_Env_Roof_SignFrame01 |
| BladeSign / BoxSign / IconSign / ScriptSign | `SM_Sign_Blade_*` / `SM_Sign_Box_*` / `SM_Sign_Icon_*` / `SM_Sign_Script_*`, then SM_Prop_NeonPoleSignA/B |
| StreetLight | SM_Prop_StreetlightSingle, StreetlightDouble |
| StreetProp | SM_Prop_TrashBin, Bench, FireHydrant, VendingMachine, NewsStand, Bollard, ParkedScooter, Dumpster, HoloAdPillar |
| TrafficLight | SM_Prop_TrafficLightPole |
| Traffic* | SM_Traffic_{Sedan, Hatchback, Taxi, Van, BoxTruck, Bus, Police}(+_Wheel, _Wrecked) |
| Spire / SpireRing1 / SpireRing2 / SpireBeam | SM_Env_RiftSpire, _HoloRing, _HoloRing02, _Beam |
| SkylineRing{1,2,3} / SkylineArc{1,2,3} / MountainArc / MountainCard / SkyDome / HarborWater | environment/city backdrop and sky |
| Roadside pieces | Barrier* (Jersey, Armco, NeonMagenta, NeonCyan, Water), TireWall, CrashCushion, CatchFence, SpectatorFence, Grandstand, GrandstandCrowd, CrowdCard, BillboardSmall, BillboardGiant, OverheadGantry, TimingArch, StartGantry, CheckpointHoloRing, ShortcutSign, ArcadeSign, HazardBoard, ChevronL/R, TunnelPortalIn/Out, JetFan, LaneSign, WallSOS |
| Elevated* | SM_Road_Elevated_25m, ExpansionJoint_10m, ElevatedPillar, ElevatedStart_10m, ElevatedEnd_10m |
| SP_* (slot in later) | SM_SP_GantryCrane, ContainerYard, `SM_SP_Container40_*`, TowerCrane, Scaffold_Bay, Construction_Tower, Metro_Viaduct_40m, Metro_Car_{Lead,Mid,Tail}, Overpass_Collapsed, NeonArch, NeonArch_Holo, Plaza, Fountain_Jets, `SM_SP_Rooftop_*` |
| StreetCluster / Foliage / RoadFurniture / MeshDecal | `environment_street/*`, `SM_RoadDetail_*`, `SM_Decal_*` (later) |

## 4. Agents, file ownership and tasks

| Agent | Owns (create or edit) | Must not touch |
|---|---|---|
| **A: Registry, integration, rendering config** | NEW `Private/ApexAssetRegistry.cpp`. EDIT `Public/ApexScenery.h`, `Private/ApexScenery.cpp`, `Private/ApexTrack.cpp` (3 gated hooks) + `Public/ApexTrack.h` (add `AApexScenery* GetScenery() const`), `Public/ApexEnvironment.h/.cpp`. Config: `DefaultEngine.ini`, NEW `DefaultScalability.ini`, NEW `DefaultGameUserSettings.ini`. NEW `scripts/capture_world_shots.sh` | generators, Life, Python |
| **B: City generator** | NEW `Public/ApexCityGenerator.h`, `Private/ApexCityGenerator.cpp`, `Private/ApexCityProfiles.cpp` | everything else |
| **C: Set pieces** | NEW `Public/ApexSetPieces.h`, `Private/ApexSetPieces.cpp`, `Private/ApexSetPiecesHarbor.cpp`, `Private/ApexSetPiecesCanyon.cpp` | |
| **D: World life** | NEW `Public/ApexWorldLife.h`, `Private/ApexWorldLife.cpp`, `Private/ApexWorldLifeMovers.cpp` | |
| **E: Materials** | EDIT `Content/Python/apex_setup.py` (import and call only). NEW `Content/Python/apex_world_materials.py` | all C++ |
| Lead (Phase 0 and 2) | `ApexWorldTypes.h`, `ApexAssetRegistry.h`, `NeonApex.Build.cs`, `apex_import_assets.py` tweaks, `ApexDirector.cpp/.h` (beauty shots), `docs/ARCHITECTURE.md` | |

All agents compile with `scripts/build_editor.sh`, which serializes. Errors in another agent's files: retry later.

### Agent A tasks

1. **Registry .cpp** as specified in §3.2 and §3.3, with the CVar `apex.World.Density` and the `-ApexWorldDensity=` flag.
2. **Scenery integration.** `AApexScenery` implements the three interfaces.
   - The sink buckets by `FApexDrawKey`. At flush it creates one component per key:
     - **HISM** when the mesh is non-Nanite, has 2 or more LODs and gets more than 64 instances. **ISM** otherwise.
     - `SetNumCustomDataFloats(8)`, then `AddInstances(..., bWorldSpace=true)` and `SetCustomData` per instance.
     - Mobility Static. `SetCullDistances(Cull*0.9, Cull)`.
     - `ForcedLod` goes to `SetForcedLodModel`. `bLumen=false` turns off `bAffectDistanceFieldLighting` and `bAffectDynamicIndirectLighting`.
     - Collision: BlockAll with the camera ignored, only when `bCollision`.
     - When `Material0` is null, call `Registry->ApplySlotMaterials(C, Key.Group)`.
   - Implement `InFlightEnvelope` from `Track->GetFeatures()` (BigJump, BarrelRoll, Kicker; the envelope is in the type comment).
   - Expose `GetAnchors()`.
   - Spawn and destroy `AApexWorldLife`.
   - Swap `WaterMat` to `MI_W_HarborWater` when it exists.
   - Log: `ApexScenery: world sink N comps, M instances, K colliding`.
3. **ApexTrack hooks** (each is about 10 lines, behind `ApexWorldFlags`):
   - Gantry: skip the procedural arches.
   - Tunnel: skip the portal and headwall ISMs.
   - Pillars: `SM_Road_ElevatedPillar` ISM with scale Y = `2*HalfWidth/1750`, pivot at the road top, oriented by `S.Forward`/`S.Up`. Where `S.Z - max(GroundZ, WaterZ) > 1400`, add a cylinder extension (dia 260) from -14 m down to the ground or seabed.
4. **ApexEnvironment** (night themes):
   - Spawn a sky dome (`SM_Env_SkyDome`, `MI_W_SkyDome` unlit and IsSky, shadows off, yaw = landmark yaw - 180° so the city glow at dome -X sits behind downtown).
   - SkyLight `SLS_SpecifiedCubemap` = `T_Env_Sky_Neon_HDR`, intensity 3.5, real-time capture off. Turn SkyAtmosphere off only when the dome exists.
   - Moon `CastShadows` = `apex.World.MoonShadows` (default 0).
   - PP: `LumenSceneViewDistance` = `LumenMaxTraceDistance` = 30000 at night (20000 in the canyon). Volumetric fog distance 12000 at night.
   - The canyon keeps atmosphere and clouds; the sun casts VSM shadows.
5. **Config** (§7) and **capture script** (§10).

Acceptance: compiles. With no JSON the game looks exactly as today (the old paths run). With JSON the log shows the registry entry count and the sink stats.

### Agent B tasks: `FApexCityGenerator`

```cpp
struct FApexCityStats { int32 Instances = 0, Buildings = 0, Props = 0; bool bReplacesFill = false, bStreetLights = false, bSkyline = false; };
class NEONAPEX_API FApexCityGenerator { public:
	static bool CanBuild(const FApexWorldContext& Ctx);  // Harbor: HasGroup(environment_city). Canyon: HasGroup(environment_props) or (environment_city)
	FApexCityStats Build(FApexWorldContext& Ctx);
	static FVector ChooseLandmarkSite(const FApexWorldContext& Ctx, float FootprintRadiusCm, float MinClearanceCm); };
```

The build runs as a pipeline of stages (PCG-style: Sample → Filter → Select → Spawn), driven by profile tables in `ApexCityProfiles.cpp`.

**Zoning per main-road 50 m segment** (harbor):

| Zone | Rule | Pieces |
|---|---|---|
| Downtown | within 900 m of the landmark or the start | facade buildings and towers, dense signs |
| Docks | `WaterEdgeDistance < 250 m`, and the shortcut | `FacBld_Warehouse3F`, containers via the kit, cranes |
| Market | hairpin area, pts 45..58 | `Shophouse4F`, `NeonArcade5F`, lanterns, cables |
| OldTown | everything else | `Residential10F`, midrise, shopfronts |

Canyon zones: **Strip** (pts 57..3, the start straight), **Solar** (loop interior), **Wild** (everything else).

1. **Frontage band (0..40 m), harbor and Strip.**
   - Walk each road at 2 m steps, per side. A sample is eligible when all of these hold:
     - Kind is shape (not gap, tunnel or viaduct).
     - `|GroundHeight - S.Z| <= 150 cm` at offsets hw+1 m, +6 m and +12 m.
     - `!InWater(hw+12 m, 300)`.
     - No *other* road nearer than the band.
     - `!NearTrackFeature(R, D, 6000)` unless a set piece claimed the spot.
     - Turn radius above 80 m (10 m lots) or above 200 m (20 m lots).
   - Eligible runs of 40 m or more become frontage.
   - Lot layout: curb line at `hw + wall + 50 cm`. Then `SM_Env_Sidewalk_10m` (curb facing the road, using the facing rules in §3.1). The shopfront or facade-building front sits at curb + 500 cm, Z +18 cm. Behind it, the midrise or tower is set back 3..12 m.
   - Cross streets: a 14 m gap every 90..160 m, with:
     - two `SM_Prop_TrafficLightPole`;
     - a closure 18 m back from the track wall (2× `WaterBarrier_10m` + a parked `SM_Traffic_Police`, emitting a light anchor in red and blue);
     - two `FApexLanePath`s from 30 m to 220 m out (18 km/h near the closure, 50 km/h further out).
   - Sidewalk props:
     - streetlight every 30 m (a light anchor at every 3rd, warm `#FFE3B0`);
     - 0..2 small props per 10 m by zone weight;
     - a blade or box sign every 12..25 m on the facades (a light anchor at every 2nd, sign colour);
     - holo pillar every 120 m;
     - palms every 20 m in Downtown and the Strip;
     - steam vents (`Anchors.SteamVents`) every 60..120 m at the curb.
   - Overhead cables (Market and OldTown): across the track every 40..80 m at 11..14 m height, with sphere lanterns. Never within `NearTrackFeature(…, 12000)` or in a tunnel, and never with collision.
2. **Near and mid band (40..1,200 m).**
   - Poisson-disk sampling. Spacing = half-diagonal from `GetMesh()->GetBounds()` + 8 m. `FootprintClear(margin 1500)`.
   - Ring by distance to the nearest road edge:
     - 40..120 m: midrise and facade buildings;
     - 120..400 m: + Stepped, Balcony, CurvedGlass and Angled towers;
     - 400..1,200 m: Tall, Slim and Twist towers.
   - Yaw = nearest-road yaw snapped to 90° ±3°. XY scale 0.92..1.08 and Z 0.95..1.08 (keeps window proportions).
   - Custom data:
     - `Variant` = floor offset 0..15 (÷16);
     - `LitFraction` 0.22..0.45, Downtown +0.1;
     - Tint = hue ±0.06 as RGB;
     - `Intensity` 0.6..1.2.
   - Rooftops: only the 4 flat-roof midrises and the facade buildings get `RoofProp` ×3..8. Within 250 m of the track and facing it they also get a `RoofSign` with a light anchor (priority 2). Red blinking beacons go on everything above 120 m.
   - Collision only for the band within 60 m of a road.
3. **Far band (1.2..2.5 km).** About 1,000 tower instances on a ring around the terrain centre. `ForcedLod=2`, no shadow, no collision, `bLumen=false`.
4. **Backdrop.**
   - Harbor: `SkylineRing_L1/L2/L3` (3, 4.5 and 6 km) at the terrain centre, Z = GroundZ.
   - Canyon: `MountainCard` ×6 on a 7 km ring with the sunset MI, plus the existing far mesas.
5. **Landmark.** `ChooseLandmarkSite` scores a 100 m candidate grid over the terrain bounds + 1 km.
   - Constraints: `RoadClearance >= 15000` and not within 400 m of the start line.
   - Score = Σ over main samples every 50 m of `[dot(F, dir) > cos 50°] · w(d)`, where w peaks at 700..2,000 m. Bonus for the start line and for lip+40 m of each BigJump.
   - Expected results: harbor ≈ an island in the east bay near (900, 330) m (alternative: west bay (-150, 330)); canyon ≈ (-150, 800) m.
   - Harbor:
     - `SM_Env_RiftSpire` on a concrete plinth island (procedural cylinder, dia 200 m, seabed to +2 m, neon rim);
     - `HoloRing` at +300 m and `HoloRing02` at +395 m via `AddMovable`, Rotators at +4°/s and -6°/s;
     - `Beam` at +566 m.
   - Canyon: a **Solar Spire** power tower, procedural:
     - a 180 m concrete shaft and a glowing receiver drum (`MI_W_Neon_Amber` ×40);
     - a heliostat field of 3,500 mirror boxes (12 tris) in rings at 150..450 m, each tilted toward the receiver, with `Phase` driving glints.
   - Write `Anchors.LandmarkLocation` and `LandmarkHeight`.
6. **Overpasses and skyway** (harbor only).
   - Crossing solver picks 2..4 spots:
     - more than 600 m apart and more than 250 m from the start;
     - turn radius above 600 m, at grade;
     - not in a tunnel; `!NearTrackFeature(…, 15000)`;
     - both sides land for 150 m.
   - Deck: chain `SM_Road_ExpansionJoint_10m` ×3 over the track (no pier), then `SM_Road_Elevated_25m` outward for 200..450 m. Deck top = road Z + 1350 cm (underside about 11.8 m clear).
   - Fallback: procedural box deck and cylinders.
   - **Skyway:** a non-drivable elevated ring following the main loop offset 260..400 m outward on land. 25 m chords, deck at +16 m, never crossing a race road (`RoadClearance >= 8000` per chord).
   - Light-trail lanes on every deck (`bLightTrailOnly` beyond 400 m from the track).
7. **Harbor bridge "Bayline Bridge"** (backdrop, not drivable).
   - Runs north–south across the east bay at X ≈ 1150 m, Y 60..705 m, deck +40 m.
   - Two 120 m towers at Y ≈ 230 and 535 m. Main cables as emissive bead beams (cyan). Light-trail lanes on the deck. It reads from the expressway and the jump.
8. **Canyon profile.**
   - Strip (shopfronts as a motel and diner row, palms, billboards).
   - Power-line pylons (procedural lattice) along the floor road, pts 15..36, with cables crossing the road at 25 m or higher.
   - 2 pipeline gantries crossing the road (clearance 12 m or more, outside flight envelopes).
   - Solar panel fields (6,000 tilted boxes) where the terrain is flat and 150..600 m from roads.
   - 14 wind turbines on high ground (ground above road + 30 m); rotors are `AddMovable` + Rotator.
9. Set `bReplacesFill = true` and `bStreetLights = true` when the street pieces exist. Call `Kit->AddCraneRow()` and `Kit->AddContainerYardsNearQuays()` in the harbor. Log `ApexCity: <track> buildings X props Y instances Z in N ms`.

Every placement checks `TryOccupy` and `!InFlightEnvelope`. Every count is multiplied by `Ctx.Density`.

### Agent C tasks: `FApexSetPieces`

```cpp
enum class EApexSetPiece : uint8 { H_StartPlaza, H_SeveredSpan, H_StackYard, H_CraneLoop, H_BayTunnel, H_NeonMarket, H_BoulevardArch,
                                   C_SundownStart, C_SolarGate, C_QuarryLedge, C_ArchRoll, C_MesaTwoLeap, C_CommsArray, C_DownhillRun };
class NEONAPEX_API FApexSetPieces { public:
	void Build(FApexWorldContext& Ctx);
	bool Built(EApexSetPiece Id) const;
	bool HandlesBarrelRollLandmarks() const;
	/** Returns Expected if that point carries Flag, else the nearest point with Flag (logs a warning), else INDEX_NONE (piece skipped). */
	static int32 ResolvePoint(const FApexTrackLayout& L, int32 Expected, uint8 Flag); };
```

Rules for every piece:

- Nothing with collision inside `InFlightEnvelope`.
- Holo rings never have collision.
- Each piece `TryOccupy`s its footprint first.
- Each piece emits light anchors (priority 3) and crowd zones.
- Each piece has a fallback built from procedural kit boxes when a mesh is missing.

**neon_harbor**

| Id | Anchor (index / feature) | Contents |
|---|---|---|
| H_StartPlaza | pts 63..65, 0..2, D(0) | `StartGantry` at D 0 (only when `UseImportedStartGantry`). `TimingArch` at D(1)+60 m. Grandstand 4×20 m per side from D -40..-120 m, set back hw+wall+6 m, + `GrandstandCrowd`. `SpectatorFence` along the walls. 2× `BillboardGiant` at D -200 m toed 20°. Holo pillars. 4 floodlight masts. Crowd zones (D -20..-140, ExciteRadius 8000). |
| H_SeveredSpan | BigJump **pt 10** (670, 640, +22 m), gap 60 m, landing pt 11. Approach boost pt 8. | A cable-stayed A-pylon pair each side of the gap at lateral ±(hw+8 m), 70 m above the deck, with stays as cyan-bead beams. Broken deck stubs hang *below* the lip and landing ends. `CheckpointHoloRing` at lip+30 m, centre Z = lip Z+7 m, no collision. Hazard beacons on the lip. `BillboardGiant` on the landing pier 150 m on, facing the jumper. A moored container ship under the gap at WaterZ (procedural hull + container stacks). |
| H_StackYard | ShortcutStart **17**, ShortcutEnd **32**, shortcut **SC2** kicker + 12 m container obstacle (track-owned, untouched) | `ShortcutSign` (T_ShortcutSign_L_E) at D(17)-120 m on the left wall facing traffic. `SM_SP_GantryCrane` (or the procedural portal) straddling the shortcut at SC1 and SC4 (legs at ±(6 m + wall + 3 m)). Container walls lining both sides. Flood masts. Hazard boards. |
| H_CraneLoop | BarrelRoll **24** (-6.5, 960.8), lat +5 m | Replaces `BuildBarrelRollLandmarks` for this feature: gantry crane spanning hw+wall+7 m, beam 27 m up. `CheckpointHoloRing` at scale 0.7, centred at D(24)+20 m, lat +5 m, Z +8 m, rolled -27° to match the twist. Magenta under-beam strip. |
| H_BayTunnel | Tunnel **39..44** (TunnelZones[0]) | `TunnelPortal_Entrance` at the zone start and `_Exit` at the zone end, scaled Y 1.15 (collision line 9.5 → 10.9 m, outside the 10.45 m wall face; place only when `UseImportedTunnelPortals`). `JetFan` every 40 m at z = TunnelHeight. `LaneSign` per lane every 120 m. Trench walls pts 38 and 45..46 get neon murals (FacadeNeon). |
| H_NeonMarket | Hairpin **48..56**, infield x -830..-742 m, y -290..-150 m | `PlazaNeon` tiles, stalls (boxes + awnings + lanterns), crowd zone. `BillboardGiant` on the outer wall at pt 47 facing the braking zone. `TireWall_10m` on the outer edge pts 50..54 + `CrashCushion`. |
| H_BoulevardArch | Ramp **64** (-330, 0), lat -5.5 m | `HazardBoard` + `ArcadeSign`(Boost) beside the kicker. `SM_SP_NeonArch` (or a procedural arch) over the road at D(64)+150 m, clearance 12 m or more. |

**solar_canyon**

| Id | Anchor | Contents |
|---|---|---|
| C_SundownStart | pts 57..59, 0..2 | Start gantry, 3 grandstands on the mesa side + crowd, festival tents (boxes + awnings + string lights), parked Vans and BoxTrucks as RVs, `BillboardGiant`. |
| C_SolarGate | BigJump **pt 9** (620, 610, +40 m), gap 70 m, ravine | Twin lattice towers at ±(hw+10 m) with a solar-panel banner across at lip Z+30 m. `CheckpointHoloRing` (amber tint) at lip+35 m. Crowd zones on both ravine rims. `SM_Traffic_BoxTruck_Wrecked` on the ravine floor. |
| C_QuarryLedge | ShortcutStart **16**, End **27**, boost **SC4** | `ShortcutSign` R at D(16)-120 m on the right. `SM_SP_Scaffold_Bay`/`TowerCrane` (or procedural) along the cliff. Conveyor beams overhead, 9 m or more above the ledge. Floodlights. |
| C_ArchRoll | BarrelRoll **29** (830, 1680) | Keeps the existing rock arch (`HandlesBarrelRollLandmarks` returns true only after this piece runs), adds an amber neon glyph and a holo ring at scale 0.7. |
| C_MesaTwoLeap | BigJump **39** (-275.4, 1610.8, +38 m), gap 55 m | The jump points west toward the Solar Spire, so add a light anchor at the receiver. Crowd on the mesa top. Hoodoos stay as they are. |
| C_CommsArray | BarrelRoll **48** (-915.4, 894.5), lat -6 | Giant dish (SM_Prop_SatelliteDish ×15, or procedural) on the right rim, red beacons, holo ring. |
| C_DownhillRun | Ramp **57** (-430.8, 0), lat -6.5 | Billboard row, `ChevronL/R`, `HazardBoard` before the kicker. |

### Agent D tasks: `AApexWorldLife`

```cpp
UCLASS() class NEONAPEX_API AApexWorldLife : public AActor { GENERATED_BODY() public:
	AApexWorldLife();
	void Init(const AApexTrack* Track, const FApexWorldAnchors& Anchors, UApexAssetRegistry* Registry);
	static AApexWorldLife* Find(const UObject* WorldContext);
	void SetRainEnabled(bool b); bool IsRaining() const;
	virtual void Tick(float DeltaSeconds) override; };
```

CVars, all owned here: `apex.World.Life` (1), `apex.World.Rain` (-1 auto, 0, 1), `apex.World.LightPool` (24), `apex.World.Traffic` (1.0). Flag: `-ApexRain`.

- **MPC driver.** Loads `MPC_ApexWorld` guarded and writes:
  - `Wetness`: harbor 0.65, 1.0 when raining, canyon 0;
  - `RainAmount`;
  - `NeonPulse`;
  - `CrowdExcite`: 1 when any racer is within a crowd zone's radius, otherwise 0.3, smoothed over 0.5 s.
- **Light pool.** 24 `UPointLightComponent` at night (8 by day), all movable and unshadowed, `VolumetricScatteringIntensity` 2 at night, `bAffectTranslucentLighting=false`.
  - Every 0.2 s, score anchors within 250 m of the camera: `Priority/(1+d/50 m)·(1+0.5·dot(fwd,dir))`.
  - Assign with stable matching (keep lights whose anchor is still chosen) and fade intensity over 0.3 s, so nothing pops.
  - This is what gives the neon halos in volumetric fog and the highlights on the wet road.
- **Side traffic.** Per `FApexLanePath`:
  - Spawn cars by weight: Sedan 30, Hatch 20, Taxi 20, Van 10, BoxTruck 7, Bus 5, Police 3.
  - One movable ISM per body type and per wheel type. Wheels are static relative to the body; spin isn't visible at range.
  - Paint goes in custom data from `GetTrafficInfo().Paints`.
  - Constant spacing per lane. At the far end, teleport back to the start (out of view behind buildings or the closure).
  - Update only lanes within 600 m with `BatchUpdateInstancesTransforms`. No shadows, `bLumen=false`.
  - Light-trail-only lanes use 2 small emissive boxes per car (white head, red tail).
- **Flights.**
  - Harbor:
    - 40 traffic drones at 30..80 m with blinking navigation lights;
    - a **drone show** of 200 emissive spheres in `SkyStageBox` above the bay, morphing every 15 s between ring, double helix, arrow and the game's own "NR" monogram;
    - 5 airships (scaled spheres + gondola + a `MI_W_BillboardScreen` screen) circling at 250..400 m and 15 km/h;
    - spire searchlights (additive cones via Rotators);
    - the metro train when the `SP_Metro*` pieces exist.
  - Canyon:
    - a news helicopter trailing the player at 60 m with a spotlight cone, rotor via Rotator;
    - 8 hot-air balloons;
    - 3 bird flocks of 30 (WPO flap);
    - 6 dust devils (steam material, sand tint).
- **Crowds.** Loose `SM_Roadside_CrowdCard` instances per zone in rows facing the track: `Variant` = cell 0..15 and `Phase` random. The material reads `CrowdExcite`.
- **Steam.** 4 crossed quads per vent using `MI_W_Steam`, static, bounds scale 4. The motion is in the material.
- **Rain** (optional). A camera-following ISM of 4,000 streak quads in a 40×40×20 m box using `MI_W_Rain`. WPO handles the fall, wrapped relative to the camera.
- **Rotators.** Apply `RateDegPerSec` each tick.

Budget: game-thread tick under 0.4 ms and at most 1,500 instance updates per frame. Log `ApexLife: lanes X cars Y drones Z lights N`.

### Agent E tasks: `apex_world_materials.py`, called from `apex_setup.py` `main()` after the existing materials

- Read texture paths from `imported_assets.json` with `imported_texture(name)`. A missing texture means constant-value fallbacks and a warning.
- Idempotent. Every master is `bUsedWithInstancedStaticMeshes`. Output to `/Game/NeonApex/Materials/World/`.

| Asset | Type | Key graph and params |
|---|---|---|
| `MPC_ApexWorld` | MPC | Scalars: Wetness, RainAmount, NeonPulse, CrowdExcite, WindStrength |
| `M_Apex_Road` (rebuilt, same path, same params Color, GlowColor, EmissiveStrength, Roughness, Metallic, RoadWidth, LaneWidth, …) | lit, clear coat | Static switch `UseRibbon`. **Off (now):** `T_RoadAsphalt_BC/N/ORM` at 1 tile = 5 m on UV0, `T_RoadPuddles_M` world-aligned at /4000 cm, existing procedural lane paint, puddle recipe from the track_kit notes (ClearCoat = m, ClearCoatRoughness 0.03, BaseColor ×(1-0.1m), Roughness = ORM.g·(1-0.45m), normal lerp toward flat by 0.6m), m × `MPC.Wetness`. **On (when road_detail lands):** `T_Road_Ribbon*` with `U = UV0.y/10`, `V = VertexColor.R`, wet recipe from road_detail, ripple normal × RainAmount. `Color` multiplies BC so the track's theme tint still applies. |
| `M_Apex_Surface` | lit | Color, Metallic, Roughness. Optional BC/N/ORM + `UVScale` (box UVs: buildings 1 UV = 4 m, props 1 m). Tint from CD0..2 (default 1). Switch `Wettable`: roughness × lerp(1, 0.35, Wetness·upMask). |
| `M_Apex_Neon` | unlit | Color × EmissiveStrength × CD0..2 × CD3. Flicker on instances where `PerInstanceRandom < FlickerChance`. `BlinkHz` (beacons 1 Hz, flash lamps 1.5 Hz). Pulse for the rift core. |
| `M_Apex_ScreenAnim` | unlit | TexA/B/C cycle every `Period` s, phase from CD5. Scanlines. Pan U. Emissive × Strength. |
| `M_Apex_Holo` | translucent additive, two-sided, unlit | Emissive texture A as opacity. Pan U. Flicker. |
| `M_Apex_BldWindows` | lit + emissive | Windows BC/ORM/N/E. V offset = CD4. Lit mask = hash(window cell) < CD6. Hue shift from tint. E × EmissiveStrength (8) × CD3. |
| `M_Apex_Skyline` | unlit, masked, two-sided | BC.rgb·k + E·k2, opacity mask BC.a at 0.5. MIs per layer (L3 violet haze), plus a canyon sunset MI for MountainCard (BC only). |
| `M_Apex_SkyDome` | unlit, IsSky | `T_Env_Sky_Neon_BC` |
| `M_Apex_Crowd` | masked, two-sided | Flipbook 8×2: cell = CD4 (when ≥ 0, else mesh UVs). WPO bob = sin(t·rate + CD5)·amp·CrowdExcite. |
| `M_Apex_Water` | lit | Base `#04060C`, roughness 0.04, `T_Env_Water_N` panned ×2 (tiling 100/170), ripples × RainAmount |
| `M_Apex_Steam` / `M_Apex_Rain` | translucent | Smoke flipbook + WPO rise + depth fade / `T_VFX_RainStreak_M` + camera-relative WPO fall |
| `M_Apex_Facade*` (when environment_facades is imported) | | Trim (lit, wettable), Interior (parallax HLSL from the facades manifest, dimmer CD3), Glass, Neon (word offset from CD4) |

**MI table** (a data dict transcribed from the manifests' slot tables):

- City: `MI_W_Bld_Windows`, `Bld_Frame`, `Bld_Roof`, `Bld_Metal`, `Bld_Paint`, `ShopWall`, `ShopGlass`, `ShopInterior`, `Awning_*`, `Neon_{Cyan, Magenta, Violet, Amber, Red, White}` (strengths 25/25/30/20/30 blink/16), `Spire_RiftCore` (65, pulse), `Spire_Beacon` (110), `Holo`, `Spire_Beam`, `Sidewalk`, `Curb`, `Pier_*`, `PalmLeaf`, `PalmTrunk`.
- Props: `Prop_*` (Lamp 20, Signal* 25, FlashLamp 30 blink, NeonSignA/B 8, HoloAd 3, VendingPanel 4, Glass 0.35, Hazard).
- Traffic: `environment_props__{Paint (tint from CD), Glass, Trim, Chrome, Tire, Rim, Headlight 40, Taillight 25, LightbarRed/Blue 60 blink, TaxiSign 6, BusDest 8, Decal_*}`.
- Roadside: `Neon{Cyan, Magenta, Violet, Amber}` (30/30/30/20), `BillboardScreen` A and B (3-ad cycles), `LEDScreen`, `LEDScreenStrip`, `HoloRing` (10), `CrowdCard`, `Concrete`, `ConcreteDark`, `Steel*`, `ChainLink`, `FloodLight` (60), `TunnelLight` (40), `GantrySign`, `ShortcutSign`, `ChevronSign`, `ArcadeSign`, `Checker`, `FenceBanner`, `Seat*`.
- Road kit: `track_kit_road__{Road, RoadEdge, NeonEdge (18), NeonEdgeMagenta, NeonEdgeAmber, SteelPlate, Hazard}`.

Agent E's final step prints every `material_slots` entry in the JSON that has no MI, which serves as a coverage report.

## 5. Life, wetness and neon behaviour summary

Harbor is always damp (Wetness 0.65), so neon smears on the road and the sidewalks even without rain. Lumen screen traces reflect the neon. Off-screen reflections fall back to the Lumen surface cache and then the neon sky cubemap.

The volumetric halos come only from the 24-light pool plus 12 fixed start lights. Emissive surfaces don't inject into volumetric fog.

## 6. Ownership of the world look per layer

| Layer | Distance | Owner |
|---|---|---|
| Street | 0..40 m | B (with C at set pieces) |
| Near | 40..120 m | B |
| Mid | 120..1,200 m | B |
| Far | 1.2..2.5 km | B |
| Backdrop | 3..7 km cards + sky dome | B + A |
| Landmark | spire, holo rings, beam | B (rotation by D) |
| Life | traffic, drones, crowds, steam, rain, lights | D |

## 7. Rendering settings (M1 Max, 1440p/60, Metal SM6, no HW RT)

`DefaultEngine.ini` `[/Script/Engine.RendererSettings]` (project features; keep the existing lines):

```
r.Nanite.ProjectEnabled=True
r.DynamicGlobalIlluminationMethod=1
r.ReflectionMethod=1
r.Lumen.HardwareRayTracing=False
r.RayTracing=False
r.Shadow.Virtual.Enable=1
r.GenerateMeshDistanceFields=True
r.AntiAliasingMethod=4
r.SupportSkyAtmosphere=True
```

`DefaultEngine.ini` `[SystemSettings]` (fixed tuning across presets):

```
r.Shadow.Virtual.Cache.StaticSeparate=1
r.Shadow.Virtual.Clipmap.LastLevel=18
r.TSR.ShadingRejection.Flickering=1
r.LumenScene.FarField=0
r.VolumetricFog.HistoryWeight=0.9
```

New `DefaultScalability.ini` (overrides only what differs from the engine's BaseScalability):

```
[ViewDistanceQuality@2]
r.ViewDistanceScale=1.0
[GlobalIlluminationQuality@2]
r.Lumen.TraceMeshSDFs.Allow=1          ; High disables detail traces. The dense street needs them (+~0.7 ms). Set back to 0 if over budget.
[ReflectionQuality@2]
r.Lumen.Reflections.MaxRoughnessToTrace=0.35
r.Lumen.Reflections.DownsampleFactor=2
[ReflectionQuality@3]
r.Lumen.Reflections.MaxRoughnessToTrace=0.5
[ShadowQuality@2]
r.Shadow.Virtual.ResolutionLodBiasDirectional=0.5
r.Shadow.Virtual.SMRT.RayCountDirectional=4
r.VolumetricFog.GridPixelSize=16
r.VolumetricFog.GridSizeZ=64
[ReflectionQuality@1]
r.ReflectionMethod=2
```

New `DefaultGameUserSettings.ini` (first-launch defaults):

```
[ScalabilityGroups]
sg.ResolutionQuality=67
sg.ViewDistanceQuality=2
sg.AntiAliasingQuality=2
sg.ShadowQuality=2
sg.GlobalIlluminationQuality=2
sg.ReflectionQuality=2
sg.PostProcessQuality=2
sg.TextureQuality=3
sg.EffectsQuality=2
sg.FoliageQuality=2
sg.ShadingQuality=2
[/Script/Engine.GameUserSettings]
bUseVSync=True
FrameRateLimit=60.000000
ResolutionSizeX=2560
ResolutionSizeY=1440
LastUserConfirmedResolutionSizeX=2560
LastUserConfirmedResolutionSizeY=1440
FullscreenMode=1
bUseDynamicResolution=False
```

Notes:

- Quality-tiered cvars go in the scalability file on purpose. `[SystemSettings]` and `RendererSettings` priorities would override the menu's preset.
- Check that the menu's "High" preset keeps `sg.ResolutionQuality=67` and doesn't reset it to 100.
- TSR at 67% of 1440p renders internally at about 1715×965.
- Optional experiments, off by default: `r.MegaLights.*` (in 5.9, untested without HW RT), and dynamic resolution.

## 8. PCG: decision

**Keep C++ ISM/HISM generation and don't add the PCG plugin this pass.** PCG in 5.9 is production-ready and scriptable (`UPCGGraph::AddNodeOfType`, runtime generation), but it doesn't fit this project:

1. The spline is created at BeginPlay in C++. Every rule we need (`RoadClearance`, flight envelopes, water, occupancy, tunnel and gap kinds) would have to be rebuilt as custom `UPCGSettings` C++ nodes anyway.
2. Graphs are binary uassets. Five parallel agents can't diff or merge them, can't see them, and would need a live editor, which collides with Chirag's open editor.
3. Deterministic, compile-checked C++ already builds the scenery in under a second, and it gives identical before/after placements from fixed seeds.

The generators are written as Sample → Filter → Select → Spawn stages with data tables, so moving to PCG later would be mechanical. Revisit only for hand-authored levels or an editor-time baked hero district.

## 9. Budgets (non-Nanite worst case on M1 Max)

| Category | Harbor instances | Canyon instances | Notes |
|---|---|---|---|
| Street band (sidewalks, shopfronts, facade buildings, props, lights, palms) | 4,500 | 1,200 | cull 250 m (props) / 600 m (shopfronts) |
| Near and mid buildings + rooftop clutter + roof signs | 2,600 | 300 | HISM where it has LODs |
| Far towers (LOD1 forced) | 1,000 | 0 | no shadow, no Lumen |
| Overpasses, skyway, bridge pieces | 900 | 120 (pylons, gantries) | |
| Set pieces | ≤ 1,200 | ≤ 1,000 | hero meshes ≤ 60k tris |
| Solar panels + heliostats | 0 | ≤ 9,500 | 12-tri boxes |
| Life (movable): traffic bodies + wheels, trails, drones, airships | ≤ 4,500 | ≤ 600 | updated only within 600 m |
| Crowd cards / rain quads | 3,000 / 4,000 | 2,000 / 0 | |
| **Totals** | **≤ 22k static + ≤ 12k dynamic** | **≤ 15k static (+9.5k tiny)** | |

Per-frame targets:

- Under 4 M visible tris and under 1,800 base-pass mesh draw commands.
- At most 300 world ISM/HISM components, 120 distinct world meshes and 60 MIs in view.
- At most 3 screen-equivalents of translucency.
- At most 3,000 colliding instances.
- Lights: 1 directional (VSM, canyon sun only by default) + 12 fixed + 24 pooled unshadowed.

World build at race load: under 1.5 s. Life tick: under 0.4 ms. Scale everything with `apex.World.Density`.

GPU budget at 16.6 ms:

| Pass | Budget |
|---|---|
| Lumen GI | 4.0 ms |
| Lumen reflections | 2.0 ms |
| VSM (canyon) | 2.0 ms |
| Prepass + base | 3.0 ms |
| Volumetric fog | 0.8 ms |
| Translucency | 0.8 ms |
| TSR | 1.2 ms |
| Post | 0.8 ms |
| **Total** | **≈ 14.6 ms** |

Over-budget knobs, cheapest first:

1. `r.Lumen.TraceMeshSDFs.Allow=0`
2. Density 0.7
3. LightPool 16
4. `sg.ResolutionQuality=58`
5. Far towers off

## 10. Before/after screenshots

**Phase 0 (lead, before agents start):**

1. Add `-ApexBeautyShots` to `ApexDirector`. After the race build:
   - spawn an `ACameraActor` and re-assert it as the view target every tick (beats the PreRace orbit camera);
   - for each camera, wait 1.5 s (TSR and Lumen settle), then `FScreenshotRequest::RequestScreenshot(<prefix>_<track>_<nn>_<name>.png, false, false)`;
   - quit after the last camera.
2. Cameras are defined from the track API and point indices only, so they exist identically before and after the pass. `GetRoadTransform(road, D, lat)` + height + look target:
   - **harbor:**
     1. grid at D(0)-40 m, lat -6, h 1.6
     2. boulevard pt 63
     3. expressway climb pt 5
     4. jump approach D(10)-120
     5. mid-air D(10)+30, h +9
     6. fork D(17)-60
     7. yard SC2-50
     8. roll D(24)-60
     9. tunnel D(38)-50
     10. hairpin pt 47, h 6
     11. sidewalk pt 64, lat hw+8, h 1.5, looking across at the facades
     12. aerial 350 m over the centre, looking at the landmark
   - **canyon:**
     1. grid
     2. sweeper pt 5
     3. jump D(9)-120
     4. mid-air D(9)+35, h +10
     5. fork D(16)-60
     6. SC4
     7. roll D(29)-60
     8. jump D(39)-100
     9. rim roll D(48)-60
     10. rim sweeper pt 54 into the sun
     11. downhill pt 58
     12. aerial
3. Run `apex_setup.py` + the importer, then capture **before**.

`scripts/capture_world_shots.sh <before|after>` (Agent A writes it):

- Runs the editor binary with `-game` (never touches a running editor):
  `NeonApex.uproject -game -windowed -ResX=2560 -ResY=1440 -ApexQuickRace -ApexTrack=<id> -ApexOpponents=0 -ApexBeautyShots -ApexShotPrefix=<phase> -ApexQuitAfter=120`
  for both tracks.
- Then a perf pass: `-ApexAutoplay -ApexLaps=2 -ApexShotEvery=10 -ExecCmds="stat unit,stat gpu"`.
- Copies `Saved/Screenshots/Mac/*` to `docs/screens/world-pass/<phase>/`, and builds `docs/screens/world-pass/compare_<track>.png` side-by-side pairs with ImageMagick `montage` if installed.

Final perf numbers come from a packaged Development build (`scripts/package_mac.sh`). `-game` in the editor reads slower.

## 11. Phases

1. **Phase 0 (lead, about 1 h):**
   - commit the two headers;
   - Build.cs `Json`;
   - importer tweaks (stage data files, Nanite threshold);
   - beauty-shot director;
   - run setup + import;
   - capture **before**;
   - record whether Nanite is active on M1.
2. **Phase 1 (A–E in parallel).** Each agent compiles alone. B, C and D can test with a JSON-less registry, where the fallback paths must compile and run. E runs `apex_setup.py` only when no editor has the project open, or through the live editor's Python console with the lead's OK.
3. **Phase 2 (lead):**
   - integrate;
   - run;
   - capture **after**;
   - tune against §9;
   - add a "World pass" section to `ARCHITECTURE.md`.

## 12. Assets to flag

**Fab/Quixel: optional, free only, needs Chirag's login.** Claim only listings that show free under the Fab Standard License at claim time. Megascans' free status changed in 2025, so check each listing. Record the URL and licence under `assets-src/third_party/fab/<asset>/`. All code must work without these assets.

| Want | Why |
|---|---|
| Sandstone or desert rock and cliff packs | The canyon has no rock meshes. Biggest win for solar_canyon. |
| Desert ground and sandstone surface materials | Canyon terrain material. |
| Dry shrub or grass foliage (masked, LODs) | Canyon roadside. |

Avoid City Sample buildings: too heavy for M1 and visually recognisable.

**Asset-thread requests (originals):**

- a canyon kit (mesas, rock arch, hoodoos, cliff faces, cacti, desert props);
- a solar panel, a heliostat and a solar tower;
- a wind turbine;
- a power pylon;
- drone, airship and helicopter meshes;
- a canyon sunset backdrop card.

The metro, signage, street, rooftops, setpieces, facades and road_detail groups are already in progress and need no code changes once they are marked ready.

## 13. Risks and checks

- Whether Nanite runs on M1 is unknown. Every layer has LOD and cull fallbacks.
- Lumen at "High" on M1 may land around 18 ms. Use the knobs in §9.
- Translucent shop glass overdraw: drop to opaque dark glass in the far LOD MI.
- The tunnel kit is built for a 17.5 m road, and ours is 20 m. Only portals and props are used, scaled Y 1.15; the tube is not replaced.
- Overpass and holo placements must pass `InFlightEnvelope`. Agent C asserts each anchor index with `ResolvePoint` so a layout edit logs a warning instead of misplacing a piece.
- The registry loads meshes synchronously at race load. An optional async preload at track select would need a lead-owned menu change.
