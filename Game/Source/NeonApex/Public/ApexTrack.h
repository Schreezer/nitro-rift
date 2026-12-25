// NEON APEX — the race track actor (system 3: track & world).
//
// AApexTrack builds everything drivable from an ApexTrackLayouts entry at runtime:
//  - a closed-loop main USplineComponent (+ open shortcut splines), pre-sampled every ~2 m into tables of
//    location / forward / banked right & up / width / curvature / recommended speed / racing-line offset;
//  - the road ribbon (UProceduralMeshComponent chunks of ~100 samples, complex-as-simple collision) with a crown,
//    an underside (reads as a bridge where elevated), neon edge lines and lane dashes;
//  - low walls with neon top strips (catch fences at jump landings), gaps where shortcuts fork;
//  - ramps (kickers, big jumps with a real gap and landing slope, twisted barrel-roll ramps), boost pads,
//    checkpoint triggers, a start/finish gantry with glowing arches, a neon tunnel, corner chevrons, bridge pillars;
//  - scenery (AApexScenery) and the theme handed to AApexEnvironment.
//
// Everything the other systems need is in the "contract" block below (docs/ARCHITECTURE.md section 3).
// The block after it is extra read access for the scenery / debugging; nothing else depends on it.
//
// UV convention for M_Apex_Road: UV0.x = metres from the LEFT road edge, UV0.y = metres along the road;
// vertex colour R = 0..1 across the width (left -> right), G = width / 40 m, B = 1 on main road, 0 on shortcuts,
// A = 1 under the open sky, 0 in the tunnel (no rain falls there). UV1.y = whole ribbon periods (ApexRoadDecals::RibbonUVPeriodCm)
// subtracted from UV0.y, so the material knows the lap distance.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ProceduralMeshComponent.h"
#include "ApexTrackLayouts.h"
#include "ApexTrack.generated.h"

class USceneComponent;
class USplineComponent;
class UProceduralMeshComponent;
class UInstancedStaticMeshComponent;
class UStaticMesh;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UPointLightComponent;
class UTexture2D;
class AApexScenery;

/** One precomputed sample along a road (main loop or shortcut). Plain data. */
struct FApexTrackSample
{
	FVector Location = FVector::ZeroVector;  // road centre on the surface (crown excluded)
	FVector Forward = FVector::ForwardVector;
	FVector Right = FVector::RightVector;    // banked
	FVector Up = FVector::UpVector;          // banked
	float Distance = 0.f;                    // along this road's spline
	float MainDistance = 0.f;                // equivalent main-loop distance (== Distance on the main loop)
	float HalfWidth = 900.f;
	float BankDeg = 0.f;
	float Curvature = 0.f;                   // 1/cm, + = turning right (smoothed)
	float RecommendedKmh = 300.f;
	float RacingOffset = 0.f;                // cm, right +
	float WallHeightL = 110.f;
	float WallHeightR = 110.f;
	bool bRoad = true;                       // false inside a jump gap
	float WallInL = 0.f;                     // cm the wall stands inside the road's edge (merge tapers)
	float WallInR = 0.f;
	bool bWallL = true;
	bool bWallR = true;
	bool bTunnel = false;
};

/** A road the track generated: Roads[0] is the main loop, Roads[1..] are shortcuts. */
struct FApexTrackRoad
{
	TArray<FApexTrackSample> Samples;
	float Length = 0.f;
	float Spacing = 200.f;
	bool bClosed = false;
	int32 ShortcutIndex = INDEX_NONE;        // INDEX_NONE for the main loop
	float BranchDistance = 0.f;              // main distance where a shortcut forks off
	float RejoinDistance = 0.f;              // main distance where it rejoins (may be > lap when wrapped)
	float ParallelLength = 0.f;
	float Side = -1.f;
	FBox2D Bounds = FBox2D(ForceInit);       // XY bounds expanded by width
	float MaxHalfWidth = 0.f;
	TArray<float> ControlDistances;          // distance of every spline point
};

enum class EApexTrackFeatureType : uint8
{
	Kicker,
	BigJump,
	Landing,
	BarrelRoll,
	BoostPad,
	Obstacle,
	TunnelPortal,
};

/** A placed gameplay feature (distances along its own road; Lip = end of the ramp). */
struct FApexTrackFeature
{
	EApexTrackFeatureType Type = EApexTrackFeatureType::Kicker;
	int32 Road = 0;                // index into Roads
	float Distance = 0.f;          // lip / centre distance along the road
	float Lateral = 0.f;           // cm, right +
	float Width = 700.f;
	float Length = 1600.f;         // ramp length (ends at Distance)
	float Height = 100.f;          // lip height above the road
	float Gap = 0.f;               // BigJump: road gap after the lip
	float LandingLength = 0.f;     // BigJump: landing slope length after the gap
	float LandingHeight = 0.f;
	float ExitPitchDeg = 0.f;
	float TwistDeg = 0.f;          // BarrelRoll
	float RaiseSide = 1.f;         // BarrelRoll: +1 right edge raised, -1 left
	float ObstacleLength = 0.f;    // Kicker with containers to clear
};

/** Small helper that accumulates one procedural mesh section. Shared with AApexScenery. */
struct NEONAPEX_API FApexMeshBuilder
{
	TArray<FVector> Vertices;
	TArray<int32> Triangles;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<FVector2D> UV1s;                 // optional: empty, or one per vertex
	TArray<FLinearColor> Colors;
	TArray<FProcMeshTangent> Tangents;

	void Reset();
	bool IsEmpty() const { return Triangles.Num() == 0; }
	int32 AddVertex(const FVector& P, const FVector& N, const FVector2D& UV, const FLinearColor& Color = FLinearColor::White, const FVector& TangentX = FVector::ForwardVector);
	/** Adds a triangle whose FRONT face looks along Facing (winding fixed up automatically). */
	void AddTriangle(int32 A, int32 B, int32 C, const FVector& Facing);
	/** Adds quad A-B-C-D (in order around the edge) facing Facing. */
	void AddQuad(int32 A, int32 B, int32 C, int32 D, const FVector& Facing);
	/** Flat-shaded quad from four positions (in order around the edge). */
	void AddFlatQuad(const FVector& A, const FVector& B, const FVector& C, const FVector& D, const FVector& Facing, const FLinearColor& Color = FLinearColor::White, float UVScale = 0.01f);
	/** Pushes the section into the component. */
	void Commit(UProceduralMeshComponent* Mesh, int32 SectionIndex, bool bCollision, UMaterialInterface* Material) const;
};

UCLASS()
class NEONAPEX_API AApexTrack : public AActor
{
	GENERATED_BODY()

public:
	AApexTrack();

	// ================================================================== contract (docs/ARCHITECTURE.md §3)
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
	int32 GetNumCheckpoints() const;
	float GetCheckpointDistance(int32 Index) const;
	// AI helpers
	// CONTRACT-REQUEST: these AI helpers take a MAIN-loop distance, so a car on a shortcut gets main-road speed /
	// racing-line data. A road-aware overload (road index + distance) would let the AI drive shortcuts properly;
	// until then the AI can steer along GetShortcutSpline / GetRoadTransform(Road, D, Lat).
	float GetRecommendedSpeedKmh(float Distance) const;     // from curvature ahead (precomputed table)
	float GetRacingLineOffset(float Distance) const;        // cm, outside-inside-outside
	bool GetShortcutAhead(float Distance, float LookAhead, int32& OutShortcutIndex) const;
	USplineComponent* GetShortcutSpline(int32 Index) const;
	float GetMinZ() const;
	const FApexTrackTheme& GetTheme() const;
	// markers the race/FX systems read
	bool IsJumpAhead(float Distance, float LookAhead) const;
	/** cm from here to the lip of the next gap in the road (main road); very large without one. */
	float GetDistanceToGap(float Distance) const;
	// Lanes are sized from the narrowest road width (about +-230 / +-690 cm on the harbor).
	// CONTRACT-REQUEST: traffic should not spawn or cruise through jump zones (ramps, gaps, landings): it should
	// check IsJumpAhead(D, len) / IsInJumpGap(D) before placing a car. The contract has no explicit hook for this.
	TArray<float> GetTrafficLaneOffsets() const;            // e.g. {-600,-200,200,600}

	// ================================================================== extras (track / scenery / debug)
	bool IsBuilt() const { return bBuilt; }
	const FApexTrackLayout* GetLayout() const { return Layout; }
	USplineComponent* GetMainSpline() const { return MainSpline; }
	int32 GetNumRoads() const { return Roads.Num(); }
	const FApexTrackRoad& GetRoad(int32 Index) const { return Roads[Index]; }
	const TArray<FApexTrackFeature>& GetFeatures() const { return Features; }
	/** AI hint from a set piece that lays its own launch ramp on the main road (no track feature there): drivers line
	 *  up on Lateral from before StartD until EndD (main distances). Cleared on rebuild. */
	void AddRampLine(float StartD, float EndD, float Lateral) const { RampLines.Add(FVector(StartD, EndD, Lateral)); }
	const TArray<FVector>& GetRampLines() const { return RampLines; }
	/** Frame on any road (0 = main, 1.. = shortcuts) at a distance along that road. */
	FTransform GetRoadTransform(int32 Road, float Distance, float LateralOffset = 0.f) const;
	/** The same on the asphalt as it is drawn: on the harbor's sky deck that is a few cm higher, on top of the set piece's slab. */
	FTransform GetSurfaceTransform(int32 Road, float Distance, float LateralOffset = 0.f) const;
	/** True if this main-loop distance is over a jump gap (no road surface). */
	bool IsInJumpGap(float Distance) const;
	/** Vertical clearance needed above the road at a main distance (tunnel ceiling), 0 = open sky. */
	float GetCeilingHeight(float Distance) const;
	float GetWallThickness() const { return WallThickness; }
	float GetTunnelHeight() const { return TunnelHeight; }
	UStaticMesh* GetCubeMesh() const { return CubeMesh; }
	UStaticMesh* GetCylinderMesh() const { return CylinderMesh; }
	UStaticMesh* GetSphereMesh() const { return SphereMesh; }
	/** The scenery actor spawned by the last build (null before a build). */
	AApexScenery* GetScenery() const { return Scenery; }

	/** The lighting path: 1 with fast lighting, less when Lumen traces the wet road as well. */
	void SetStreetReflectionGain(float Gain) { StreetPathGain = Gain; }

	/** Start the race build automatically on BeginPlay (for test maps without the race game mode). */
	UPROPERTY(EditAnywhere, Category = "Apex|Track")
	bool bBuildOnBeginPlay = false;

	UPROPERTY(EditAnywhere, Category = "Apex|Track")
	FName DefaultTrackId = FName(TEXT("neon_harbor"));

	/** Spawn invisible AApexCheckpoint triggers (the race mode works from distances either way). */
	UPROPERTY(EditAnywhere, Category = "Apex|Track")
	bool bSpawnCheckpointTriggers = true;

	// Root + splines (contract names)
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Apex|Track")
	TObjectPtr<USceneComponent> Root;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Apex|Track")
	TObjectPtr<USplineComponent> MainSpline;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Apex|Track")
	TArray<TObjectPtr<USplineComponent>> Shortcuts;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaSeconds) override;

private:
	struct FApexTrackFrame
	{
		FVector Location = FVector::ZeroVector;
		FVector Forward = FVector::ForwardVector;
		FVector Right = FVector::RightVector;
		FVector Up = FVector::UpVector;
		float HalfWidth = 900.f;
		float Distance = 0.f;
		int32 SampleIndex = 0;
	};

	// build steps
	void ClearBuilt();
	void CreateMaterials();
	void BuildMainRoad();
	void BuildShortcutRoads();
	void BuildFeatures();
	void ApplyFeatureZonesToSamples();
	void ComputeDriveData(FApexTrackRoad& Road);
	void BuildRoadMeshes(int32 RoadIndex);
	/** PrevSample / NextSample: sample index of the frame just outside this chunk on the same continuous road
	 *  (INDEX_NONE where the road really ends). Walls that continue across the chunk seam get no end cap. */
	void BuildWallChunk(int32 RoadIndex, const TArray<FApexTrackFrame>& Frames, int32 ChunkId, int32 PrevSample, int32 NextSample);
	/** What one 4 m cast of a barrier carries. Decided from its place on the lap alone, so the wall, its lamps and the light
	 *  the wet road reflects always agree. */
	struct FBarrierCast
	{
		int32 Variant = 0;      // one of four casts in T_Barrier_*
		int32 Name = 0;         // cell of T_Barrier_Paint, 0 = bare
		float Shade = 0.5f;     // 0..1
		float Rubber = 0.f;     // 0..1 tyre marks
		bool bLamp = false;     // wall washer under a hood
		bool bTopTube = false;  // light tube along the coping
		bool bLowTube = false;  // light tube at bumper height
		bool bReflector = false;
		float Wear = 0.f;       // where the 32 m stain sheet starts
		bool bFlip = false;     // the sheet runs the other way round
	};
	FBarrierCast BarrierCastAt(int32 RoadIndex, int32 Cast, int32 Side) const;
	/** Length of one cast on a road (two samples, about 4 m). */
	float BarrierCastCm(int32 RoadIndex) const { return 2.f * Roads[RoadIndex].Spacing; }
	void BuildBarrierLamps();
	/** Forks: a crash cushion on the nose between the two roads, a tapered end where they come back together. */
	void BuildForkNoses();
	void BuildStartLine();
	void BuildTunnels();
	void BuildRamps();
	void BuildRampMesh(const FApexTrackFeature& F);
	void BuildObstacle(const FApexTrackFeature& F);
	void BuildStartGantry();
	void BuildCornerSigns();
	void BuildPillars();
	void SpawnPieces();
	void ValidateLayout() const;
	void SpawnScenery();
	void NotifyEnvironment();
	/** Night: draws the scenery's lamps, signs and shopfronts along a road into the two textures the wet road reflects
	 *  (ROAD_STREET_HLSL in apex_world_materials.py). */
	void BakeStreetLight(int32 RoadIndex, UMaterialInstanceDynamic* MID);
	/** Hands the nearest cars to the road material: they block the street's reflection and carry their own tail lamps. */
	void UpdateRoadCars();

	// helpers
	void SampleSpline(USplineComponent* Spline, const TArray<FApexTrackPoint>& Points, FApexTrackRoad& Road);
	FApexTrackFrame FrameAt(int32 RoadIndex, float Distance) const;
	float WrapMain(float Distance) const;
	int32 FindNearestSample(const FApexTrackRoad& Road, const FVector& WorldLoc, float& OutMetric) const;
	float ProjectToRoad(const FApexTrackRoad& Road, int32 SampleIndex, const FVector& WorldLoc) const;
	float CrownHeight(float Lateral, float HalfWidth) const;
	/** 1 where the road's surface lies on top of a set piece's slab, 0 where it is the road itself. */
	float DeckSkinAt(int32 RoadIndex, float Distance) const;
	bool IsInNoRespawnZone(float Distance, float& OutZoneEnd) const;
	UProceduralMeshComponent* NewMeshComponent(const TCHAR* BaseName, bool bCollision, bool bBlockCamera);
	UInstancedStaticMeshComponent* NewInstancedComponent(const TCHAR* BaseName, UStaticMesh* Mesh, UMaterialInterface* Material, bool bCollision);
	static float SmoothStep01(float X);

	// state
	bool bBuilt = false;
	FName BuiltTrackId = NAME_None;
	const FApexTrackLayout* Layout = nullptr;
	TArray<FApexTrackRoad> Roads;
	TArray<FApexTrackFeature> Features;
	TArray<FVector2D> NoRespawnZones;       // main distances [start, end]
	TArray<FVector2D> JumpZones;            // main distances [ramp start, landing end] for IsJumpAhead
	mutable TArray<FVector> RampLines;      // set-piece launch lines (start D, end D, lateral), see AddRampLine
	TArray<FVector2D> GapZones;             // main distances [lip, lip + gap]
	TArray<FVector2D> TunnelZones;          // main distances
	FVector2D DeckSkin = FVector2D::ZeroVector;   // main distances, see DeckSkinAt
	TArray<float> CheckpointDistances;
	TArray<float> TrafficLanes;
	float MinZ = 0.f;
	float RoadThickness = 90.f;
	float CrownCm = 6.f;
	float WallThickness = 45.f;
	float TunnelHeight = 760.f;

	// basic shapes (constructor references so they cook)
	UPROPERTY() TObjectPtr<UStaticMesh> CubeMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> CylinderMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> SphereMesh;

	// materials (created per build)
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> RoadMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> ShortcutRoadMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> UndersideMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> WallMID;
	UPROPERTY() TObjectPtr<UMaterialInterface> BarrierMat;             // cast concrete with joints, wear, names (null: plain WallMID)
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> RampMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> RampArrowMID;     // painted arrows on the driving face
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> RampEdgeMID;      // night: light strip, day: orange paint
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> ReflectorMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> GlowPrimaryMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> TunnelGuideMID;    // the accent line at the kerb
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> TunnelStripMID;    // white ceiling strips
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> TunnelRibMID;      // sodium ribs and centre line
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> WallGlowMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> GlowSecondaryMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> GlowAccentMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> GlowWhiteMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> LaneDashMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> DarkMetalMID;
	UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> ContainerMIDs;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> StripTopMID;      // barrier neon: keeps a minimum width on screen
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> StripLowMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> ChevronMID;
	UPROPERTY(Transient) TArray<TObjectPtr<UTexture2D>> StreetTextures;
	TArray<FTransform> LampHoods, LampLenses;   // collected while the walls are built
	TArray<TWeakObjectPtr<AActor>> RoadCars;
	float NextCarScan = 0.f;
	int32 LastCarSlots = 0;
	float StreetPathGain = 1.f;
	float LastStreetGain = -1.f;

	// generated content
	UPROPERTY() TArray<TObjectPtr<UActorComponent>> GeneratedComponents;
	UPROPERTY() TArray<TObjectPtr<AActor>> SpawnedActors;
	UPROPERTY() TObjectPtr<AApexScenery> Scenery;

	static TWeakObjectPtr<AApexTrack> CachedTrack;
};
