// NEON APEX — track layout data (system 3: track & world).
//
// Hand-authored control points for every track, plus its visual theme. AApexTrack turns a layout into a
// closed-loop spline, a road ribbon, walls, ramps, pickups and scenery. Contract: docs/ARCHITECTURE.md section 3.
//
// Conventions (all Unreal units: cm, degrees):
//  - X east, Y south, Z up (Unreal's left-handed world). Yaw +90 = turning right.
//  - FApexTrackPoint::BankDeg > 0 lowers the RIGHT edge (banks into right-hand corners), < 0 lowers the left.
//  - Feature flags mark the point where the feature's lip / centre sits (see EApexTrackFlag).
#pragma once

#include "CoreMinimal.h"

/** Per-point flags. A feature flag marks the point where the feature happens (ramp lip, pad centre, ...).
 *  Segment flags (NoWall, Tunnel) apply to the stretch between two consecutive points that BOTH carry them. */
namespace EApexTrackFlag
{
	enum Type : uint8
	{
		None          = 0,
		Ramp          = 1 << 0, // small wedge kicker; lip at this point. On a shortcut, FeatureLength > 0 adds a container stack to clear.
		BigJump       = 1 << 1, // takeoff lip at this point, road gap of FeatureLength (default 60 m), then a landing slope
		BarrelRoll    = 1 << 2, // twisted ramp; lip at this point, centred at FeatureLateral, raised on the outer side
		BoostPad      = 1 << 3, // glowing chevrons; FeatureLateral == 0 places a pair across the road
		NoWall        = 1 << 4, // segment: no side walls
		Tunnel        = 1 << 5, // segment: enclosed tunnel (tall walls, ceiling, light ribs)
		ShortcutStart = 1 << 6, // a shortcut branches off here (see FApexShortcutLayout)
		ShortcutEnd   = 1 << 7, // a shortcut rejoins here
	};
}

/** One hand-authored control point. Fields beyond the contract (FeatureLateral/FeatureLength) default to 0. */
struct NEONAPEX_API FApexTrackPoint
{
	FVector Location = FVector::ZeroVector; // world, cm
	float Width = 1800.f;                   // full road width, cm
	float BankDeg = 0.f;                    // + lowers the right edge
	uint8 Flags = 0;                        // EApexTrackFlag bits
	float FeatureLateral = 0.f;             // cm from centreline (right +) for ramps / pads
	float FeatureLength = 0.f;              // BigJump: gap length; shortcut Ramp: obstacle length; 0 = default
};

enum class EApexSceneryStyle : uint8
{
	Harbor,  // night port city: towers, neon glyphs, cranes, containers, water
	Canyon,  // sunset desert: mesas, rocks, cacti, roadside neon
};

/** Look of a track: road / glow colours, sun, sky, fog and exposure. Read by the track, scenery and AApexEnvironment. */
struct NEONAPEX_API FApexTrackTheme
{
	bool bNight = true;

	// Surfaces
	FLinearColor RoadColor      = FLinearColor(0.035f, 0.037f, 0.045f);
	FLinearColor WallColor      = FLinearColor(0.02f, 0.022f, 0.03f);
	FLinearColor UndersideColor = FLinearColor(0.05f, 0.05f, 0.06f);
	FLinearColor BuildingColor  = FLinearColor(0.025f, 0.028f, 0.04f);
	FLinearColor GroundColor    = FLinearColor(0.03f, 0.03f, 0.04f);
	FLinearColor WaterColor     = FLinearColor(0.005f, 0.012f, 0.03f);
	FLinearColor RockColor      = FLinearColor(0.45f, 0.18f, 0.08f);

	// Neon
	FLinearColor GlowPrimary    = FLinearColor(0.0f, 0.9f, 1.0f);   // wall tops, edge lines, start arch
	FLinearColor GlowSecondary  = FLinearColor(1.0f, 0.08f, 0.7f);  // wall stripes, tunnel ribs, second arch
	FLinearColor GlowAccent     = FLinearColor(1.0f, 0.55f, 0.05f); // ramp lips, chevrons, warnings
	float GlowStrength = 6.f;                                        // base emissive for track neon

	// Sun / moon (directional light). Elevation above the horizon, azimuth = compass yaw the light travels toward.
	float SunElevationDeg = 30.f;
	float SunAzimuthDeg = 200.f;
	FLinearColor SunColor = FLinearColor(0.6f, 0.7f, 1.0f);
	float SunIntensityLux = 4.f;
	float SunSourceAngleDeg = 0.5357f;

	// Sky
	FLinearColor SkyLuminanceFactor = FLinearColor::White; // < 1 darkens the atmosphere (night)
	float SkyLightIntensity = 1.f;
	FLinearColor SkyLightTint = FLinearColor::White;       // multiplies the captured sky's fill light (not the visible sky)
	FLinearColor SkyLowerHemisphere = FLinearColor(0.01f, 0.01f, 0.02f);

	// Fog
	FLinearColor FogColor = FLinearColor(0.05f, 0.04f, 0.12f);
	FLinearColor FogDirectionalColor = FLinearColor(0.2f, 0.25f, 0.5f);
	float FogDensity = 0.02f;
	float FogHeightFalloff = 0.2f;
	float FogStartDistance = 2000.f;
	float VolumetricFogExtinction = 1.f;
	FColor VolumetricFogAlbedo = FColor(255, 225, 200);
	bool bVolumetricClouds = false;

	// Post
	float ExposureEV100 = 1.f;   // locked exposure
	float BloomIntensity = 1.f;
	float LensFlareIntensity = 0.6f;
	float WhiteTemp = 6500.f;
	float Saturation = 1.f;
};

/** A shortcut that branches off the main loop and rejoins it later. The first/last two points are generated
 *  by AApexTrack: they run parallel to the main road for ParallelLength so the fork reads clearly. */
struct NEONAPEX_API FApexShortcutLayout
{
	int32 BranchPoint = INDEX_NONE;   // main control point index (carries ShortcutStart)
	int32 RejoinPoint = INDEX_NONE;   // main control point index (carries ShortcutEnd)
	float Side = -1.f;                // -1: left of the main road, +1: right
	float Width = 1200.f;
	float ParallelLength = 5000.f;    // cm the fork runs alongside the main road at each end
	TArray<FApexTrackPoint> Points;   // interior points, world space
};

/** A complete track. */
struct NEONAPEX_API FApexTrackLayout
{
	FName Id;
	TArray<FApexTrackPoint> Points;            // closed loop; Points[0] is the start / finish line
	TArray<FApexShortcutLayout> Shortcuts;
	FApexTrackTheme Theme;
	EApexSceneryStyle Style = EApexSceneryStyle::Harbor;

	float GroundZ = 0.f;                       // base ground height, cm
	bool bTerrainFollowsRoad = false;          // canyon: terrain forms embankments under the road everywhere
	float TerrainNearGradeBand = 800.f;        // harbor: only road within this height of GroundZ shapes terrain
	float TerrainNoiseAmplitude = 50.f;        // cm of natural ground undulation
	bool bBridgePillars = true;                // columns under elevated road
	float WaterZ = -250.f;
	float SeabedZ = -2200.f;
	TArray<FBox2D> WaterRects;                 // XY rectangles (cm) that are open water
};

namespace ApexTrackLayouts
{
	/** All layouts in catalog order. */
	NEONAPEX_API const TArray<FApexTrackLayout>& GetAll();
	/** Layout by id, nullptr if unknown. */
	NEONAPEX_API const FApexTrackLayout* Find(FName Id);
	/** Layout by id; falls back to the first layout. */
	NEONAPEX_API const FApexTrackLayout& Get(FName Id);
}
