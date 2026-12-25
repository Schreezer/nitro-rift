// NEON APEX — world life (world pass, Agent D): everything in the city and the canyon that moves or reacts.
//
// AApexScenery spawns one AApexWorldLife after the static world is built and calls Init(Track, Anchors, Registry).
// It owns:
//  - the MPC driver (MPC_ApexWorld: Wetness, RainAmount, NeonPulse, CrowdExcite, WindStrength; guarded, may not exist);
//  - a pool of 24 unshadowed point lights (8 by day) that follow the best-scoring light anchors near the camera,
//    with stable matching and 0.3 s fades so nothing pops (the neon halos in volumetric fog, highlights on wet road);
//  - side traffic on every FApexLanePath (one movable ISM per body / wheel type, BatchUpdateInstancesTransforms)
//    and light-trail lanes (2 emissive boxes per car);
//  - flights: traffic drones, the drone show ("NR" monogram), airships, spire searchlights, the metro train,
//    the canyon news helicopter, hot-air balloons, bird flocks and dust devils;
//  - crowd cards, steam plumes (one camera-facing quad per vent, tinted by the neon around it), optional
//    camera-following rain, and the scenery's rotators.
//
// Every imported mesh and world material is optional: missing pieces fall back to basic shapes with
// ApexAssets::MakeGlow / MakePaint, or the feature is skipped when it has no sensible fallback (rain, crowds).
// CVars (owned here): apex.World.Life, apex.World.Rain, apex.World.LightPool, apex.World.Traffic. Flag: -ApexRain.
// apex.World.CheapBatches (1 = transform-only pushes, no proxy rebuild), apex.World.TrafficContact (contact shadows, build).
// Per-feature switches read at world build (bisecting): apex.World.Flights, apex.World.DroneShow, apex.World.Searchlights.
// Diagnostics: apex.World.DroneShowColors (0 freezes the show's colours), apex.World.TrafficTeleport (0 = old lane pushes),
// apex.World.Steam (0 hides the steam plumes at runtime), apex.World.SteamDebug (1 at build: test plumes 12 m ahead of the camera).
// Lens clearance (beauty director): flyers and lane cars near the lens are squashed; hiding and restoring both push as
// teleports (lane cars track it per car in FLane::LensHidden). -ApexLensTest exercises it via GetLensTestSubject().
//
// Motion vectors: an ISM instance's previous transform on the GPU is whatever it was at its last push. Lanes that sat
// unpushed (out of range, over the update budget, or after a camera jump: respawn, beauty cameras) are therefore pushed
// with bTeleport, or the renderer sees minutes of travel as one frame of motion; that garbage velocity poisoned the
// TSR / post history with flat colour and black blocks in the harbor beauty shots. Hidden instances are squashed to a
// point (never a zero scale, which gives the GPU scene a NaN inverse transform).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Templates/Function.h"

#include "ApexWorldTypes.h"
#include "ApexWorldLife.generated.h"

class AApexTrack;
class UApexAssetRegistry;
class UInstancedStaticMeshComponent;
class UStaticMeshComponent;
class UPointLightComponent;
class USpotLightComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UMaterialParameterCollection;
class UMaterialParameterCollectionInstance;
class UStaticMesh;
class USceneComponent;

/** Plain data used by AApexWorldLife (not reflected). */
namespace ApexLife
{
	/** apex.World.CheapBatches: moving batches send new transforms only; 0 rebuilds each batch's render proxy every frame. */
	bool CheapBatches();

	/** One ISM whose instances live in world space (the component sits at the origin with absolute transforms). */
	struct FBatch
	{
		UInstancedStaticMeshComponent* ISM = nullptr;   // kept alive through AApexWorldLife::Generated
		TArray<FTransform> Xforms;
		TArray<float> CD;                              // NumCD floats per instance (uploaded at the end of Init)
		int32 NumCD = ApexWorldCD::Num;                // ApexWorldCD layout; steam batches add the plume origin (8..10)
		bool bDirty = false;                           // push the whole batch at the end of this tick
		bool bTeleport = false;                        // ...without motion vectors (a mover wrapped or was lens-hidden / shown)
	};

	/** A polyline with cumulative lengths. Loops repeat their first point at the end. */
	struct FPath
	{
		TArray<FVector> Points;
		TArray<float> Cum;
		float Length = 0.f;
		bool bLoop = true;
		FBox Bounds = FBox(ForceInit);

		bool Build(const TArray<FVector>& InPoints, bool bInLoop);
		/** Position at arc length S (wrapped for loops, clamped otherwise). InOutSeg caches the segment between calls. */
		FVector Sample(float S, int32& InOutSeg, FVector* OutDir = nullptr) const;
	};

	enum ECarType : int32 { Sedan, Hatchback, Taxi, Van, BoxTruck, Bus, Police, NumCarTypes };

	struct FCarType
	{
		int32 BodyBatch = INDEX_NONE;
		int32 CabinBatch = INDEX_NONE;                 // procedural fallback only
		int32 WheelBatch = INDEX_NONE;
		int32 RimBatch = INDEX_NONE;                  // swept (spinning) rims over WheelBatch
		FTransform BodyLocal = FTransform::Identity;
		FTransform CabinLocal = FTransform::Identity;
		FTransform WheelLocal[4];
		FVector HeadLocal = FVector(240.f, 0.f, 70.f);
		FVector TailLocal = FVector(-240.f, 0.f, 85.f);
		float Width = 200.f;
		float Length = 480.f;
		TArray<FLinearColor> Paints;
		bool bProcedural = true;
	};

	/** A run of instances one lane owns in one batch (pushed with a single BatchUpdateInstancesTransforms). */
	struct FRange
	{
		int32 Batch = INDEX_NONE;
		int32 Start = 0;
		int32 Count = 0;
	};

	struct FLane
	{
		FPath Path;
		float SpeedCms = 1600.f;
		float Spacing = 2000.f;
		float Offset = 0.f;
		bool bTrail = false;
		TArray<uint8> Types;
		TArray<int32> Seg;
		TArray<int32> BodyInst;
		TArray<int32> CabinInst;
		TArray<int32> WheelInst;                       // first of 4
		TArray<int32> RimInst;                         // first of 4
		TArray<int32> LightInst;                       // first of 2 (head, tail), INDEX_NONE if none
		TArray<int32> ShadowInst;                      // contact shadow on the road, INDEX_NONE if none
		TArray<uint8> LensHidden;                      // 1: collapsed by the lens clearance at the last update
		TArray<FRange> Ranges;
		int32 InstancesPerUpdate = 0;
		float CamDist = 0.f;
		double LastPush = -1.0;                        // world-life time of the last push (< 0: never)
	};

	/** One instance moved with a mover. World = Local * Spin(about the mover's Z) * MoverRoot. */
	struct FPart
	{
		int32 Batch = INDEX_NONE;
		int32 Inst = INDEX_NONE;
		FTransform Local = FTransform::Identity;
		float BlinkHz = 0.f;                           // > 0: strobe (hidden most of the cycle)
		float BlinkPhase = 0.f;
		float SpinDegPerSec = 0.f;
		float FlapHz = 0.f;                            // birds: wing span pumps on local Y
		FVector Wander = FVector::ZeroVector;          // birds: per-bird drift amplitude (cm)
	};

	/** Something that travels a path: a drone, an airship, a balloon, a bird flock, a train car, a dust devil. */
	struct FMover
	{
		int32 Path = INDEX_NONE;
		float S0 = 0.f;
		float SpeedCms = 1000.f;
		float BobAmp = 0.f;
		float BobHz = 0.f;
		float Phase = 0.f;
		int32 PartStart = 0;
		int32 PartCount = 0;
		int32 Seg = 0;
		bool bPitch = false;                           // trains follow the path's slope, everything else stays level
		float Radius = 0.f;                            // bounding radius of the parts around the mover root (cm)
		float LastS = -1.f;                            // path distance at the last tick (< 0: none), wrap detection
		bool bLensHidden = false;                      // collapsed by the lens clearance at the last tick
		EApexFlightKind Kind = EApexFlightKind::Drone;
	};

	/** A lamp or sign as the pool lights the world with it: the diffuse share of its light (see AApexWorldLife::BuildPoolSources). */
	struct FPoolSource
	{
		FVector Loc = FVector::ZeroVector;
		FLinearColor Color = FLinearColor::White;
		float Intensity = 0.f;                         // candela
		float Radius = 1500.f;
		int32 Anchor = INDEX_NONE;                     // the anchor it came from (diagnostics)
		int32 Light = INDEX_NONE;                      // pool light that shows it now
	};

	struct FPoolLight
	{
		UPointLightComponent* Light = nullptr;        // kept alive through AApexWorldLife::Generated
		int32 Source = INDEX_NONE;
		float Ease = 0.f;                              // 0..1 in time: only a camera that turns round or cuts needs it
		float LastIntensity = -1.f;
	};
}

UCLASS()
class NEONAPEX_API AApexWorldLife : public AActor
{
	GENERATED_BODY()

public:
	AApexWorldLife();

	/** Build every moving thing from the anchors. Call once, after the scenery is built. Registry may be null. */
	void Init(const AApexTrack* Track, const FApexWorldAnchors& InAnchors, UApexAssetRegistry* Registry);

	/** First world-life actor in the world (cached). */
	static AApexWorldLife* Find(const UObject* WorldContext);

	/** Game-side rain request. apex.World.Rain 0/1 overrides it; -1 (auto) honours it (default: -ApexRain). */
	void SetRainEnabled(bool bEnable);
	bool IsRaining() const { return bRainActive; }

	/**
	 * Keeps the lens clear for a staged shot (beauty director): flyers and side-traffic cars that come within
	 * LensRadiusCm of Lens, or within LineRadiusCm of the segment Lens -> Subject, are collapsed until
	 * ClearLensClearance(). Applies from the next tick.
	 */
	void SetLensClearance(const FVector& Lens, const FVector& Subject, float LensRadiusCm, float LineRadiusCm);
	void ClearLensClearance();

	/**
	 * Diagnostics (-ApexLensTest): where a flyer (bCar false: the Pick-th drone / airship / balloon / heli mover) or a
	 * side-traffic car (bCar true: the Pick-th car of the first lane with bodies) is right now, and its heading.
	 * False when there is none.
	 */
	bool GetLensTestSubject(bool bCar, int32 Pick, FVector& OutLoc, FVector& OutDir) const;
	/** Updates kept out of the shot since the clearance was set, and hidden -> shown restores (all sent as teleports). */
	int32 GetLensHiddenCount() const { return NumLensHidden; }
	int32 GetLensRestoredCount() const { return NumLensRestoredTotal; }

	/** Logs the pooled lights that are lit right now (anchor, distance to View, intensity, radius). Diagnostics. */
	void LogLightPool(const FVector& View, const TCHAR* Tag) const;

	virtual void Tick(float DeltaSeconds) override;

protected:
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	UPROPERTY(VisibleAnywhere, Category = "Apex|Life") TObjectPtr<USceneComponent> Root;

	UPROPERTY() TArray<TObjectPtr<UActorComponent>> Generated;
	UPROPERTY() TArray<TObjectPtr<UMaterialInterface>> Materials;   // keeps every MID / loaded material alive
	UPROPERTY() TObjectPtr<UMaterialParameterCollection> WorldMPC;
	UPROPERTY() TObjectPtr<UApexAssetRegistry> AssetRegistry;
	UPROPERTY() TObjectPtr<UStaticMesh> CubeMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> SphereMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> ConeMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> PlaneMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> CylinderMesh;

private:
	// ------------------------------------------------------------------ build (ApexWorldLife.cpp)
	void InitMPC();
	void InitLightPool();
	void BuildPoolSources();
	void BuildCrowds();
	void BuildSteam();
	void BuildRain();
	void FinishBatches();
	void LogStats(double BuildMs) const;

	// ------------------------------------------------------------------ build (ApexWorldLifeMovers.cpp)
	void InitCarTypes();
	void BuildTraffic();
	void BuildFlights();
	void BuildDroneShow();
	void BuildHeli();
	void BuildSearchlights();
	void AddDrone(int32 PathIndex, float S0, float SpeedCms, FRandomStream& Rng);
	void AddPathHeli(int32 PathIndex, float S0, float SpeedCms, FRandomStream& Rng);
	void AddAirship(int32 PathIndex, float S0, float SpeedCms, FRandomStream& Rng);
	void AddBalloon(int32 PathIndex, float S0, float SpeedCms, FRandomStream& Rng);
	void AddBirdFlock(int32 PathIndex, int32 NumBirds, float SpeedCms, FRandomStream& Rng);
	void AddDustDevil(int32 PathIndex, float SpeedCms, FRandomStream& Rng);
	bool AddTrain(int32 PathIndex, int32 NumTrainCars, float SpeedCms);
	/** Adds an instance placed at Local (moved by the mover tick) and its part record. The pointer dies on the next AddPart. */
	ApexLife::FPart* AddPart(int32 Batch, const FTransform& Local, const FLinearColor& Tint = FLinearColor::White, float Intensity = 1.f);
	int32 AddLoopPath(const FVector& Center, float RadiusX, float RadiusY, float YawDeg, float HeightAboveGround, int32 NumPoints, float Wobble, FRandomStream& Rng);

	// ------------------------------------------------------------------ tick
	void TickMPC(float Dt, double Now);
	void TickLightPool(float Dt, const FVector& CamLoc, const FVector& CamFwd);
	void TickHeroLight(const FVector& CamLoc);
	void TickRain(const FVector& CamLoc);
	void TickSteam(const FVector& CamLoc, const FVector& CamFwd);
	void TickRotators(float Dt);
	int32 TickTraffic(double Now, const FVector& CamLoc, bool bRescore, int32 Budget);
	int32 TickMovers(double Now);
	int32 TickDroneShow(double Now);
	void TickHeli(float Dt);
	void UpdateLane(ApexLife::FLane& Lane, double Now, bool bPush);
	void PushDirtyBatches();
	void SetLifeVisible(bool bVisible);
	void RefreshRacers();

	// ------------------------------------------------------------------ helpers
	/** True when a sphere (C, R) is inside the lens clearance zone (always false when none is set). */
	bool BlocksLens(const FVector& C, float R) const;
	/** Batch shared by every caller that asks for the same key (created on first use). */
	int32 NamedBatch(FName Key, UStaticMesh* Mesh, TFunctionRef<UMaterialInterface*()> MakeMaterial, FName SlotGroup = NAME_None);
	int32 NewBatch(UStaticMesh* Mesh, UMaterialInterface* Material, FName SlotGroup, bool bMovable, float CullDistance, const TCHAR* Name);
	int32 AddInstance(int32 Batch, const FTransform& Xform, const FLinearColor& Tint = FLinearColor::White, float Intensity = 1.f, float Variant = 0.f, float Phase = 0.f);
	/**
	 * Steam quads (M_Apex_Steam): plume half width and height in cm (custom data 6 and 7) and the plume centre in world
	 * space (8..10; the batch needs SteamCDFloats). Before FinishBatches. The material measures the plume from these
	 * rather than from the instance transform, which material nodes do not reliably see on instanced meshes.
	 */
	void SetPlumeShape(int32 Batch, int32 Inst, float HalfWidthCm, float HeightCm, const FVector& Center);
	/** Neon tint for a steam plume at P (night): the light anchors within 25 m, weighted by intensity and distance. */
	FLinearColor SteamTint(const FVector& P) const;
	UStaticMeshComponent* NewMeshComponent(USceneComponent* Parent, UStaticMesh* Mesh, UMaterialInterface* Material, const FTransform& Relative, const TCHAR* Name);
	UMaterialInterface* LoadWorldMaterial(const TCHAR* Name) const;   // /Game/NeonApex/Materials/World/<Name>, nullptr if missing
	UMaterialInterface* Glow(const FLinearColor& Color, float Strength);
	UMaterialInterface* Paint(const FLinearColor& Color, float Metallic, float Roughness);
	UMaterialInterface* SoftBeamMaterial(const FLinearColor& Color, float Opacity, float Strength);
	float GroundZ(const FVector2D& XY) const;
	FVector NearestTrackPoint(const FVector& P) const;
	FBox2D TrackBounds() const;

	// ------------------------------------------------------------------ state
	TWeakObjectPtr<const AApexTrack> TrackPtr;
	FApexWorldAnchors WorldAnchors;
	bool bInitialized = false;
	bool bNight = true;
	bool bHarbor = true;
	float Density = 1.f;
	uint32 Seed = 0;
	double StartTime = 0.0;

	TArray<ApexLife::FBatch> Batches;
	TMap<FName, int32> NamedBatches;

	// MPC
	TWeakObjectPtr<UMaterialParameterCollectionInstance> MPCInstance;
	bool bMPCHas[5] = { false, false, false, false, false };   // Wetness, RainAmount, NeonPulse, CrowdExcite, WindStrength
	float LastMPC[5] = { -1.f, -1.f, -1.f, -1.f, -1.f };
	float Wetness = 0.f;
	float RainAmount = 0.f;
	float CrowdExcite = 0.3f;
	float CrowdTarget = 0.3f;

	// light pool
	TArray<ApexLife::FPoolLight> PoolLights;
	TArray<ApexLife::FPoolSource> PoolSources;
	int32 PoolSize = 0;
	float RescoreTimer = 0.f;
	FVector LastPoolCam = FVector::ZeroVector;

	// key and rim on the player's car (night)
	UPROPERTY() TObjectPtr<USpotLightComponent> HeroKey;
	UPROPERTY() TObjectPtr<USpotLightComponent> HeroRim;
	TWeakObjectPtr<AActor> HeroCar;
	float HeroScan = 0.f;

	// traffic
	ApexLife::FCarType CarTypes[ApexLife::NumCarTypes];
	TArray<ApexLife::FLane> Lanes;
	TArray<int32> NearLanes;
	int32 LaneCursor = 0;
	int32 TrafficLightBatch = INDEX_NONE;
	int32 TrafficShadowBatch = INDEX_NONE;             // M_Apex_LifeContact: one road decal quad per side-traffic car
	int32 NumCars = 0;
	int32 NumTrailCars = 0;
	int32 NumTrailLanes = 0;

	// flights
	TArray<ApexLife::FPath> FlightPaths;
	TArray<ApexLife::FMover> Movers;
	TArray<ApexLife::FPart> Parts;
	int32 FlightGlowBatch = INDEX_NONE;
	int32 NumDrones = 0;
	int32 NumFlights = 0;

	// drone show
	int32 ShowBatch = INDEX_NONE;
	TArray<FVector> ShowFormations[4];                 // offsets in show space (U, V, F) cm
	TArray<FLinearColor> ShowColors[4];
	FVector ShowCenter = FVector::ZeroVector;
	FVector ShowU = FVector::RightVector;
	FVector ShowV = FVector::UpVector;
	FVector ShowF = FVector::ForwardVector;
	float ShowScale = 6000.f;
	float ShowDotScale = 2.f;
	int32 ShowFormation = -1;

	// helicopter (canyon)
	UPROPERTY() TObjectPtr<USceneComponent> HeliRoot;
	UPROPERTY() TObjectPtr<USceneComponent> HeliBeamPivot;
	FVector HeliVel = FVector::ZeroVector;
	bool bHeliPlaced = false;

	// steam (apex.World.Steam hides it at runtime; apex.World.SteamDebug puts test quads 12 m in front of the camera)
	int32 SteamBatch = INDEX_NONE;
	TArray<int32> SteamDebugBatches;                   // opaque glow, coordinate view (turned), coordinate view (flat), real plume
	bool bSteamDebugLogged = false;
	bool bSteamVisible = true;

	// rain
	int32 RainBatch = INDEX_NONE;
	bool bRainRequested = false;
	bool bRainActive = false;

	// racers (for CrowdExcite and the helicopter)
	TArray<TWeakObjectPtr<AActor>> Racers;
	float RacerRefreshTimer = 0.f;

	// lens clearance (beauty director)
	bool bLensClear = false;
	FVector LensLoc = FVector::ZeroVector;
	FVector LensSubject = FVector::ZeroVector;
	float LensRadius = 0.f;
	float LensLineRadius = 0.f;
	int32 NumLensHidden = 0;
	int32 NumLensRestored = 0;                         // hidden -> shown since the last log (movers and lane cars)
	int32 NumLensRestoredTotal = 0;
	int32 NumLensRestoredTeleport = 0;                 // ...of which pushed without motion vectors
	int32 NumTeleportPushes = 0;                       // lane pushes sent with bTeleport (logged every 30 s)
	double LastTeleportLog = 0.0;

	// stats
	int32 NumCrowd = 0;
	int32 NumSteam = 0;
	int32 NumRain = 0;
	int32 NumSearchlights = 0;
	bool bLifeVisible = true;
	double TickMsAvg = 0.0;
	double LastBudgetWarn = -1000.0;

	static TWeakObjectPtr<AApexWorldLife> Cached;
};
