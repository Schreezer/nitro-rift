// NEON APEX — Solar Canyon desert kit placement (assets-src/environment/canyon, contract in assets-src/CONVENTIONS.md
// "Canyon / desert kit (Solar Canyon) — shared contract").
//
// AApexScenery::BuildCanyon runs this first; everything it could not place from imported meshes falls back to the
// procedural rocks (FApexCanyonKitResult says which parts the kit covered). All placement is seeded from the track id
// (deterministic), instanced through the world sink (ISM/HISM per mesh, slot MIs from the registry), with cull distances
// on the small pieces and collision only on what a car can reach (the road-side walls, the arch, near hoodoos).
//
//  - road walls: chained cliff segments (cliffs group) along both sides of the main road and the outer side of the
//    shortcut, toe line 12-40 m from the centre line, following the road (yaw steps at the toe joints), P15 / P30 / P60
//    runs with transitions; every piece ends in an open chimney, so the seams read as one more fracture. Right-side pieces
//    are rotated 180 deg and traversed end to start. Transitions that step the other way are X-mirrored and drawn as
//    single components, because instanced meshes do not flip their culling per instance.
//  - the natural arch over the main road where it fits (clearance box 34 x 20 m, straight road, no feature, no flight);
//  - hoodoo / spire clusters (formations group) framing the jump ravines and in open ground;
//  - hero mesas in depth bands toward the horizon (mesas group, when imported) else buttes built from closed rings of
//    the cliff kit's convex corners with a strata cap;
//  - boulders / scree / rockfall at the wall toes and in open desert (boulders group);
//  - desert flora by distance band (flora group);
//  - road-edge sand drift decals, dunes, ripple mounds and cracked-mud decals (ground group, when imported);
//  - ground growth: grass, sage and stones on the very spots the terrain material paints litter and evening shadow for
//    (ApexCanyonKitScatter.inl and T_CanyonG_Scrub_M, both from SourceArt/CanyonGround/bake_canyon_ground.py);
//  - yards behind the town's adobe houses, parked cars, shade trees;
//  - brush, trees and low rock ledges along the dry washes the terrain is cut with (AApexScenery::WashAt).
#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"
#include "ApexWorldTypes.h"

class UStaticMesh;
class UMaterialInterface;
class UApexAssetRegistry;
struct FApexSceneryRavine;

/** What the kit placed. BuildCanyon keeps its procedural version of every part that is still false. */
struct FApexCanyonKitResult
{
	bool bRoadWalls = false;       // main-road cliff walls
	bool bShortcutWalls = false;   // the cliff along the ledge shortcut
	bool bRavineHoodoos = false;   // spires framing the jump ravines
	bool bMesas = false;           // hero mesas (mesas group) in the mid and far bands
	bool bButtes = false;          // kit-ring buttes in the mid band (cliffs group)
	bool bFarMesas = false;        // scaled kit rings on the horizon ring (cliffs group)
	bool bBoulders = false;        // open-desert rocks
	bool bFlora = false;           // cacti and shrubs
	bool bArch = false;
	int32 WallPieces = 0;
	int32 WallCorners = 0;    // of those: corner pieces that wrap an exposed flat cut
	int32 WallMirrored = 0;   // of those: X-mirrored transitions (one component each)
	int32 WallBareCuts = 0;   // flat piece ends the traffic can see that no corner fits
	int32 Buttes = 0;
	int32 Mesas = 0;
	int32 Hoodoos = 0;
	int32 Boulders = 0;
	int32 Plants = 0;
	int32 Decals = 0;
	int32 Dunes = 0;
};

/** (centre, reach, top Z) -> true if a mass there would shade the start grid (the low sun rakes down the start). */
using FApexCanyonShadeTest = TFunctionRef<bool(const FVector2D&, float, float)>;

class NEONAPEX_API FApexCanyonKit
{
public:
	/** InWash: how close a point is to the bed of a dry wash, 0..1, as the terrain shows it (AApexScenery::WashOnGround). */
	FApexCanyonKit(const FApexWorldContext& InCtx, const TArray<FApexSceneryRavine>& InRavines, float InWallThickness, TFunction<float(const FVector2D&)> InWash);
	~FApexCanyonKit();

	/** TownHouses: the adobe houses the city generator already placed (they get yards). */
	FApexCanyonKitResult Build(FApexCanyonShadeTest ShadesStart, const TArray<FTransform>& TownHouses);

	/** MI_W_Canyon_Rock (world strata) or MI_W_Canyon_RockFar for procedural fallbacks; nullptr before apex_canyon_materials ran. */
	static UMaterialInterface* StrataMaterial(UApexAssetRegistry* Registry, bool bFar);

private:
	struct FImpl;
	TUniquePtr<FImpl> Impl;
};
