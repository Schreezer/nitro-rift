// NEON APEX — procedural scenery around a track (system 3: track & world).
//
// Spawned by AApexTrack::BuildTrack, which then calls BuildForTrack(this). Everything is placed relative to the
// track's precomputed samples and NEVER on a road (every prop is checked against the 2D footprint of all roads):
//  - terrain: a tiled height-field mesh with collision. Roads shape it with fill (embankment) and cut slopes,
//    lower roads always win at crossings, tunnels get covered, jump gaps get a ravine (canyon), water rects get a
//    seabed with quay walls (harbor). A far ground ring carries it to the horizon.
//  - water planes (harbor);
//  - harbor: instanced towers with emissive window bands, abstract neon glyph signs (no text, no brands),
//    quay cranes, a crane gantry straddling the barrel-roll ramp, container yards with flood masts, a far skyline;
//  - canyon: mesas and buttes with caprock, cliff blocks along the ledge shortcut, rock pillars framing the jump
//    ravines, a rock arch over each barrel roll, rocks, cacti;
//  - both: light poles on the wall tops (emissive heads; only poles near the start get real point lights) and
//    roadside neon glyph boards.
//
// World pass (docs/world-pass-plan.md §2): the scenery is also the world context the new generators run in. It
// implements IApexWorldQuery (placement queries), IApexInstanceSink (bucketed ISM/HISM instancing with per-instance
// custom data, flushed once) and IApexProceduralKit (today's procedural look as a fallback), builds the
// FApexWorldContext and owns the anchors (lights, lanes, crowds...) the world-life actor and the environment read.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "ApexWorldTypes.h"
#include "ApexScenery.generated.h"

class AApexTrack;
class USceneComponent;
class UStaticMesh;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UInstancedStaticMeshComponent;
class UProceduralMeshComponent;
struct FApexTrackLayout;
struct FApexTrackTheme;

/** One road sample as the scenery sees it (2D + height). Plain data. */
struct FApexSceneryRoadPoint
{
	FVector2D P = FVector2D::ZeroVector;
	FVector2D Right2D = FVector2D(0.f, 1.f);
	FVector2D Fwd2D = FVector2D(1.f, 0.f);
	float Z = 0.f;
	float HalfWidth = 900.f;
	float Edge = 1200.f;       // half width + wall + shoulder: terrain is flat to the road out to here
	float BankSlope = 0.f;     // dZ per cm of lateral offset (right +)
	float FillTaper = 1.f;     // harbor: embankments fade out as the road climbs onto a viaduct
	float RoofZ = 0.f;         // tunnels: terrain must stay above this
	float Curvature = 0.f;
	int32 Road = 0;
	int32 Index = 0;           // sample index on its road
	uint8 Kind = 0;            // 0 shapes terrain, 1 jump gap, 2 tunnel, 3 viaduct (does not shape terrain)
};

/** A ravine cut across the road under a jump gap. */
struct FApexSceneryRavine
{
	FVector2D Center = FVector2D::ZeroVector;
	FVector2D Fwd = FVector2D(1.f, 0.f);
	float HalfLength = 3000.f;   // along the road (half the gap)
	float HalfLateral = 15000.f; // across the road
	float FloorZ = -3000.f;
	float RoadZ = 0.f;
	float RoadHalfWidth = 1200.f;
};

/** A tunnel mouth: where a road leaves a tunnel. Used to keep the terrain from hanging over the open trench. */
struct FApexSceneryTunnelMouth
{
	FVector2D P = FVector2D::ZeroVector;      // road centre at the tunnel end
	FVector2D Out = FVector2D(1.f, 0.f);      // horizontal direction out of the tunnel
	FVector2D Right2D = FVector2D(0.f, 1.f);
	float Z = 0.f;                            // road surface at the mouth
	float Grade = 0.f;                        // road dZ per cm along Out
	float HalfWidth = 900.f;
};

/** A point on a quay edge (harbor), used to stand cranes on. */
struct FApexSceneryQuaySpot
{
	FVector2D P = FVector2D::ZeroVector;      // on the water edge
	FVector2D LandNormal = FVector2D(0.f, 1.f);
	FVector2D Along = FVector2D(1.f, 0.f);
};

/** A jump / roll flight envelope, sampled along its road (see IApexWorldQuery::InFlightEnvelope). */
struct FApexSceneryFlightEnvelope
{
	struct FSample
	{
		FVector2D P = FVector2D::ZeroVector;
		FVector2D Right2D = FVector2D(0.f, 1.f);
		float HalfLateral = 1000.f;   // road half width + 4 m
		float ZLo = 0.f;
		float ZHi = 0.f;
	};
	TArray<FSample> Samples;
	FBox2D Bounds = FBox2D(ForceInit);
	float Step = 400.f;
};

UCLASS()
class NEONAPEX_API AApexScenery : public AActor, public IApexWorldQuery, public IApexInstanceSink, public IApexProceduralKit
{
	GENERATED_BODY()

public:
	AApexScenery();

	/** Build everything for this track (clears a previous build). The track must be built. */
	void BuildForTrack(const AApexTrack* Track);
	void ClearScenery();

	/** Terrain height at an XY location, cm (valid after BuildForTrack; clamps to the terrain edge). */
	float GetGroundHeight(const FVector2D& XY) const;

	/** Lights, lanes, crowds, flights and the landmark written by the world generators (valid after BuildForTrack). */
	const FApexWorldAnchors& GetAnchors() const { return Anchors; }

	/** The context the world generators run in: this actor is the query, the sink and the kit. Valid during and
	 *  after BuildForTrack (the terrain, grids and water must exist). Resets nothing. */
	FApexWorldContext MakeWorldContext(const AApexTrack* Track);

	/** True when FApexSetPieces dresses this track (it then places the imported start gantry and tunnel portals, so
	 *  the track drops its procedural arches and portal frames). False for tracks without set pieces, which keep
	 *  their procedural dressing even when the meshes are imported (the game never looks worse). */
	static bool SetPiecesPlaceTrackDressing(const AApexTrack* Track);

	// ------------------------------------------------------------------ IApexWorldQuery
	virtual float GroundHeight(const FVector2D& XY) const override;
	/** Min over all roads of (2D distance - half width - wall); SearchRadius if nothing is that close. */
	virtual float RoadClearance(const FVector2D& XY, float SearchRadius) const override;
	/** True if an oriented rectangle (centre, X axis, half sizes) keeps Margin clear of every road. */
	virtual bool FootprintClear(const FVector2D& Center, const FVector2D& AxisX, float HalfX, float HalfY, float Margin) const override;
	virtual bool InWater(const FVector2D& XY, float Margin) const override;
	virtual float WaterEdgeDistance(const FVector2D& XY) const override;      // 0 in water
	virtual bool TryOccupy(const FVector2D& Center, float Radius) override;
	virtual bool IsOccupied(const FVector2D& Center) const override;
	virtual bool NearTrackFeature(int32 Road, float Distance, float Margin) const override;
	virtual bool InFlightEnvelope(const FVector& P, float Radius) const override;
	virtual FBox2D GetTerrainBounds() const override { return TerrainBounds; }
	/** The water surface; very low (-100 km) on tracks without water, so max(ground, water) stays the ground. */
	virtual float GetWaterZ() const override;
	virtual void GetQuayEdge(TArray<FVector2D>& OutPoints, TArray<FVector2D>& OutLandNormals) const override;

	// ------------------------------------------------------------------ IApexInstanceSink
	virtual void Add(const FApexDrawKey& Key, const FApexInstanceDesc& Inst) override;
	virtual UStaticMeshComponent* AddMovable(const FApexDrawKey& Key, const FTransform& Xform) override;

	// ------------------------------------------------------------------ IApexProceduralKit (today's look)
	virtual void AddBuilding(const FVector2D& Center, float YawDeg, float SizeX, float SizeY, float Height, bool bFrontRow, const FVector2D& FacingRoad, bool bFar) override;
	virtual void AddGlyph(const FVector& Center, const FVector& Normal, float Size, int32 Type, int32 ColorIndex, bool bBacking) override;
	virtual void AddBox(int32 MatId, const FVector& Center, const FVector& AxisX, const FVector& AxisZ, const FVector& SizeCm, bool bCollision) override;
	virtual void AddCylinder(int32 MatId, const FVector& Center, const FVector& Axis, float Diameter, float Length, bool bCollision) override;

protected:
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	UPROPERTY(VisibleAnywhere, Category = "Apex|Scenery") TObjectPtr<USceneComponent> Root;

	UPROPERTY() TObjectPtr<UStaticMesh> CubeMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> CylinderMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> SphereMesh;

	UPROPERTY() TArray<TObjectPtr<UActorComponent>> Generated;
	UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> Materials;   // keeps every MID alive

private:
	// ------------------------------------------------------------------ build steps
	void CreateMaterials(const FApexTrackTheme& Theme);
	void GatherRoadPoints(const AApexTrack* Track);
	void BuildRoadGrid();
	void BuildCoarseFields();
	void BuildTerrain();
	void BuildGroundRing();
	void BuildWater();
	void BuildHarbor(const AApexTrack* Track);
	void BuildCanyon(const AApexTrack* Track);
	void DressTown(TArray<FTransform>& OutHouses);
	/** The town's back streets: houses in rows on both sides of the lanes the ground shows, instead of the generator's loose scatter. */
	void LayOutTown(UStaticMesh* House);
	void BuildBarrelRollLandmarks(const AApexTrack* Track);
	void BuildLightPoles(const AApexTrack* Track);
	void BuildRoadsideGlyphs(const AApexTrack* Track);
	void BuildCraneRow();
	void FlushInstances();
	/** Creates one ISM/HISM per draw key from the world sink, with custom data, culling, LOD, Lumen and slot MIs. */
	void FlushWorldSink();
	void BuildFlightEnvelopes(const AApexTrack* Track);
	/** Shared setup of world-sink components (ISM, HISM and movables) from their draw key. */
	void ConfigureWorldComponent(UStaticMeshComponent* C, const FApexDrawKey& Key) const;
	/** Canyon with the fast lighting: takes a component out of the distance fields when its mesh is smaller than apex.Canyon.FieldSize. */
	void CutFields(UStaticMeshComponent* C, float SizeCm) const;
	bool bNightTrack = true;
	UMaterialInterface* KitMaterial(int32 MatId) const;

	// ------------------------------------------------------------------ terrain / placement queries
	float TerrainHeight(const FVector2D& XY) const;          // full shaped height (used to fill the grid)
	/** True if a terrain quad (centre, highest vertex) would hang over open road next to a tunnel mouth. */
	bool QuadOverhangsOpenRoad(const FVector2D& Center, float MaxZ) const;
	void BuildTunnelMouths(const AApexTrack* Track);
	/** Hidden static-mesh stand-ins for the track's procedural road, walls, neon edge lines and tunnel, so software
	 *  Lumen (mesh distance fields; procedural meshes have none) can trace, occlude and bounce neon off them. */
	void BuildLumenProxies(const AApexTrack* Track);
	/** Canyon: inside the main loop (the solar basin). The rim walls only climb outside it. */
	bool InsideLoop(const FVector2D& XY) const;
	/** Canyon: height share (0..1) of the terraced outer rim at a road distance (three cliffs with benches between them). */
	static float CanyonRim(float Dist);
	float NaturalHeight(const FVector2D& XY) const;          // before roads shape it
	/** Canyon: how close a point is to the bed of a dry wash: 1 in the middle of the bed, 0.5 at the lip of the bank, 0 from 45 m out.
	 *  The terrain is cut to it, its vertex colour carries it and the kit plants its brush by it. */
	float WashAt(const FVector2D& XY) const;
	/** The same as the ground shows it: between the terrain's vertices. */
	float WashOnGround(const FVector2D& XY) const;
	float CoarseDistAt(const FVector2D& XY) const;           // approx. distance to the nearest road edge
	float CoarseBaseAt(const FVector2D& XY) const;           // smoothed road height (canyon terrain follows it)
	float SampleCoarse(const TArray<float>& Field, const FVector2D& XY) const;
	float WaterWeight(const FVector2D& XY) const;            // 1 in water, 0 on land (10 m quay ramp outside)
	/** RoadClearance that also returns the index of the nearest road point (INDEX_NONE if none in range). */
	float RoadClearanceNearest(const FVector2D& XY, float SearchRadius, int32* OutNearest) const;
	bool NearTrackFeature(const AApexTrack* Track, int32 Road, float Distance, float Margin) const;
	template <typename FuncType> void ForEachRoadPoint(const FVector2D& XY, float Radius, FuncType&& Fn) const;

	// ------------------------------------------------------------------ instancing helpers
	UInstancedStaticMeshComponent* GetISM(UStaticMesh* Mesh, UMaterialInterface* Material, bool bCollision, bool bShadow, float CullDistance);
	void AddMesh(UStaticMesh* Mesh, UMaterialInterface* Material, const FTransform& Xform, bool bCollision = false, bool bShadow = true, float CullDistance = 0.f);
	void AddBox(UMaterialInterface* Material, const FVector& Center, const FVector& AxisX, const FVector& AxisZ, const FVector& SizeCm, bool bCollision = false, bool bShadow = true, float CullDistance = 0.f);
	void AddBeam(UMaterialInterface* Material, const FVector& A, const FVector& B, float Thickness, bool bCollision = false, bool bShadow = true);
	void AddCylinder(UMaterialInterface* Material, const FVector& Center, const FVector& Axis, float Diameter, float Length, bool bCollision = false, bool bShadow = true, float CullDistance = 0.f);
	void AddCrane(const FVector& Base, const FVector& Along, const FVector& BoomDir, float Span, float Height);
	void AddContainerYard(const FVector2D& Center, const FVector2D& Along, int32 Rows, int32 Cols);
	void AddMesa(const FVector2D& Center, float Radius, float Height, bool bButte, bool bFar, bool bCollision);
	UProceduralMeshComponent* NewMesh(const TCHAR* BaseName, bool bCollision);
	UMaterialInstanceDynamic* MakeGlowMat(const FLinearColor& Color, float Strength);
	UMaterialInstanceDynamic* MakePaintMat(const FLinearColor& Color, float Metallic, float Roughness);

	// ------------------------------------------------------------------ state
	const FApexTrackLayout* Layout = nullptr;
	FRandomStream Rng;
	float WallThickness = 45.f;
	float TunnelHeight = 760.f;

	TArray<FApexSceneryRoadPoint> RoadPoints;
	TArray<FApexSceneryRavine> Ravines;
	TArray<FApexSceneryQuaySpot> QuaySpots;
	TArray<FApexSceneryTunnelMouth> TunnelMouths;
	float MaxEdge = 1500.f;

	// dense spatial grid over road points (CSR layout)
	FVector2D GridOrigin = FVector2D::ZeroVector;
	float GridCell = 4000.f;
	int32 GridNX = 0;
	int32 GridNY = 0;
	TArray<int32> CellStart;
	TArray<int32> CellItems;

	// coarse fields (50 m)
	FVector2D CoarseOrigin = FVector2D::ZeroVector;
	float CoarseCell = 5000.f;
	int32 CoarseNX = 0;
	int32 CoarseNY = 0;
	TArray<float> CoarseDist;
	TArray<FVector2D> LoopPoly;   // canyon: main loop every ~20 m, for InsideLoop
	FBox2D LoopBox = FBox2D(ForceInit);
	TArray<float> CoarseBase;

	// terrain height grid
	FBox2D TerrainBounds = FBox2D(ForceInit);
	FVector2D TerrainOrigin = FVector2D::ZeroVector;
	float TerrainSpacing = 1000.f;
	int32 TerrainNX = 0;
	int32 TerrainNY = 0;
	TArray<float> Heights;
	TArray<float> Washes;         // canyon: WashAt per terrain vertex

	// prop occupancy (10 m cells)
	TSet<FIntPoint> Occupied;

	// instancing (components are owned through Generated)
	TMap<UInstancedStaticMeshComponent*, TArray<FTransform>> Pending;
	TMap<FString, UInstancedStaticMeshComponent*> ISMCache;
	int32 NumPointLights = 0;

	// world pass
	TMap<FApexDrawKey, TArray<FApexInstanceDesc>> WorldSink;   // draw key -> instances, flushed by FlushWorldSink
	FApexWorldAnchors Anchors;
	TArray<FApexSceneryFlightEnvelope> FlightEnvelopes;
	TWeakObjectPtr<const AApexTrack> BuiltTrack;
	bool bCranesBuilt = false;
	int32 NumMovables = 0;

	/** The world-life actor (AApexWorldLife, spawned and initialised at the end of BuildForTrack). Typed as AActor so
	 *  this header does not depend on it; destroyed by ClearScenery (rebuild and EndPlay). */
	UPROPERTY(Transient) TObjectPtr<AActor> Life;
	/** What the bay mirrors (AApexWaterReflection); same lifetime as Life. */
	UPROPERTY(Transient) TObjectPtr<AActor> WaterMirror;
	/** The part of the quay walls under water: left out of the mirror picture. */
	UPROPERTY(Transient) TObjectPtr<UMaterialInterface> QuayFootMat;
	void BuildWaterMirror();

	// shared materials (also referenced from Materials)
	UPROPERTY() TObjectPtr<UMaterialInterface> GroundMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> WaterMat;
	UPROPERTY() TArray<TObjectPtr<UMaterialInterface>> GlowMats;      // primary, secondary, accent, warm white
	UPROPERTY() TArray<TObjectPtr<UMaterialInterface>> WindowMats;    // warm, cool (dim window bands)
	UPROPERTY() TArray<TObjectPtr<UMaterialInterface>> BuildingMats;
	UPROPERTY() TArray<TObjectPtr<UMaterialInterface>> RockMats;
	UPROPERTY() TArray<TObjectPtr<UMaterialInterface>> ContainerMats;
	UPROPERTY() TObjectPtr<UMaterialInterface> DarkMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> ConcreteMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> CraneMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> CactusMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> BeaconMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> LampMat;
	UPROPERTY() TObjectPtr<UMaterialInterface> DayTrimMat;   // canyon: what the grandstands' neon tubes look like switched off
};
