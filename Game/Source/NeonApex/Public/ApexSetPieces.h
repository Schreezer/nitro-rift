// NEON APEX — hand-placed hero set pieces for the two world-pass tracks (world pass, Agent C).
//
// FApexSetPieces runs first inside AApexScenery::BuildForTrack (before the city generator and the old fill), so it
// claims the ground and the flight envelopes it needs. Every piece:
//  - is anchored to a layout point that ResolvePoint() checks against the point's feature flag, so a layout edit logs
//    a warning and moves or skips the piece instead of misplacing it;
//  - TryOccupy()s its footprint first;
//  - never puts collision inside a jump / roll flight envelope, and holo rings never collide;
//  - emits priority-3 light anchors and crowd zones for AApexWorldLife;
//  - falls back to procedural kit boxes for every imported mesh the registry does not have, so the game never looks
//    worse than the procedural scenery it replaces.
//
// neon_harbor:  start plaza, rooftop leap (imported SM_SP_Rooftop_* on the expressway jump, falls back to the severed
//               bridge span over a moored container ship), container-yard shortcut (SM_SP_ContainerYard + gantry),
//               crane over the barrel roll, bay tunnel dressing, neon market in the hairpin infield, boulevard neon
//               arch, Lumen Ring plaza, metro viaduct with an animated train over the boulevard, collapsed overpass.
// solar_canyon: sundown start camp, solar gate over the first ravine, quarry ledge shortcut with the construction
//               tower drive-through (plank ramp to level 1, kicker), rock arch roll, mesa two leap receiver, comms
//               array roll, downhill run with the breakthrough billboard (launch ramp + smashable panel).
//
// Imported drivable pieces are laid on the track ribbon (the ribbon stays the fallback surface underneath): their
// deck is fitted to the road chord and lifted just above the ribbon's crown, so the car rides the piece's UCX hulls.
//
// Crowd zones written here: Xform location = centre of the zone's FRONT edge on the ground, local X along the row,
// local +Y away from the track (cards face local -Y, like the roadside kit). SizeCm = (row length, depth).
#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "UObject/WeakObjectPtr.h"
#include "ApexAssetRegistry.h"   // before ApexWorldTypes.h: it needs the UObject headers for pointer hashing / weak pointers

#include "ApexWorldTypes.h"

class AApexTrack;
class AApexBoostPad;
class UWorld;
struct FApexTrackLayout;
struct FApexTrackFeature;

enum class EApexSetPiece : uint8
{
	H_StartPlaza, H_SeveredSpan, H_StackYard, H_CraneLoop, H_BayTunnel, H_NeonMarket, H_BoulevardArch,
	C_SundownStart, C_SolarGate, C_QuarryLedge, C_ArchRoll, C_MesaTwoLeap, C_CommsArray, C_DownhillRun,
	H_RooftopLeap, H_NeonPlaza, H_MetroLine, H_Overpass,
	Num
};

/** Procedural kit material ids (IApexProceduralKit::EMat) under short names for the set piece files. */
namespace ApexSetPieceMat
{
	enum : int32
	{
		Dark = IApexProceduralKit::Dark, Concrete = IApexProceduralKit::Concrete, Crane = IApexProceduralKit::Crane,
		GlowPrimary = IApexProceduralKit::GlowPrimary, GlowSecondary = IApexProceduralKit::GlowSecondary,
		GlowAccent = IApexProceduralKit::GlowAccent, GlowWhite = IApexProceduralKit::GlowWhite,
		Beacon = IApexProceduralKit::Beacon, Lamp = IApexProceduralKit::Lamp,
		Rock0 = IApexProceduralKit::Rock0, Rock1 = IApexProceduralKit::Rock1, Rock2 = IApexProceduralKit::Rock2,
		Building0 = IApexProceduralKit::Building0,
	};
}

/** Placement options for one imported mesh instance. */
struct FApexSetPieceOpts
{
	bool bCollision = false;
	bool bShadow = true;
	bool bLumen = true;
	float CullDistance = 0.f;
	FLinearColor Tint = FLinearColor::White;
	float Intensity = 1.f;
	float Variant = 0.f;
	float Phase = 0.f;
	/** Drivable piece laid on the road: keeps its collision even where it overlaps a jump's flight envelope. */
	bool bDrivable = false;
};

/**
 * Internal placement toolbox shared by ApexSetPieces*.cpp. Not part of the world contract: other systems use
 * FApexSetPieces only. Imported-mesh calls return false / nullptr when the mesh is missing so the caller can build
 * its procedural fallback from kit boxes.
 */
struct NEONAPEX_API FApexSetPieceBuilder
{
	explicit FApexSetPieceBuilder(FApexWorldContext& InCtx);

	/** Road frame at a distance, flattened helpers included. */
	struct FFrame
	{
		FVector Loc = FVector::ZeroVector;     // road centre on the surface
		FVector Fwd = FVector::ForwardVector;  // banked road frame
		FVector Right = FVector::RightVector;
		FVector Up = FVector::UpVector;
		FVector2D Fwd2D = FVector2D(1.f, 0.f);
		FVector2D Right2D = FVector2D(0.f, 1.f);
		float HalfWidth = 1000.f;
		float D = 0.f;
		int32 Road = 0;

		FVector Flat() const { return FVector(Fwd2D.X, Fwd2D.Y, 0.f); }
		FVector FlatRight() const { return FVector(Right2D.X, Right2D.Y, 0.f); }
		/** World point at a lateral offset (right +) and a height above the road centre (unbanked offset). */
		FVector At(float Lateral, float Height = 0.f) const { return Loc + FlatRight() * Lateral + FVector(0.f, 0.f, Height); }
		FVector2D At2D(float Lateral, float Along = 0.f) const { return FVector2D(Loc.X, Loc.Y) + Right2D * Lateral + Fwd2D * Along; }
	};

	FApexWorldContext& Ctx;
	const AApexTrack* Track = nullptr;
	const FApexTrackLayout* Layout = nullptr;
	UApexAssetRegistry* Registry = nullptr;
	IApexWorldQuery* Query = nullptr;
	IApexInstanceSink* Sink = nullptr;
	IApexProceduralKit* Kit = nullptr;
	FApexWorldAnchors* Anchors = nullptr;
	FRandomStream Rng;
	float Wall = 45.f;
	float Density = 1.f;

	// stats for the log line
	int32 NumInstances = 0;
	int32 NumImported = 0;
	int32 NumColliders = 0;
	int32 NumLights = 0;
	int32 NumCrowds = 0;
	int32 NumClaimFails = 0;
	int32 NumHoloCards = 0;

	// ------------------------------------------------------------------ track
	bool IsValid() const;
	float LapLength() const;
	float MainD(int32 Point) const;                        // main-road control distance, -1 if invalid
	int32 ShortcutRoad(int32 ShortcutIndex) const;         // road index of a shortcut, INDEX_NONE if absent
	float ShortcutD(int32 ShortcutIndex, int32 Interior) const;
	FFrame Frame(int32 Road, float D) const;
	FFrame MainFrame(float D) const { return Frame(0, D); }
	const FApexTrackFeature* FindFeature(uint8 Type, int32 Road, float D, float Tolerance) const;
	float Ground(const FVector2D& P) const;
	float Ground(const FVector& P) const { return Ground(FVector2D(P.X, P.Y)); }
	/** Foot of a roadside prop Beyond cm outside the wall; on the wall top instead where the road is elevated. */
	FVector Roadside(const FFrame& F, float Side, float Beyond) const;
	int32 Scaled(int32 N, int32 Min = 1) const;

	// ------------------------------------------------------------------ occupancy / safety
	bool Claim(const FVector2D& C, float Radius);
	bool Clear(const FVector2D& C, const FVector2D& AxisX, float HalfX, float HalfY, float Margin) const;
	bool BoxInEnvelope(const FVector& C, const FVector& AxisX, const FVector& AxisZ, const FVector& Size) const;
	bool MeshInEnvelope(const UStaticMesh* Mesh, const FTransform& X) const;

	// ------------------------------------------------------------------ imported meshes
	UStaticMesh* PieceMesh(EApexPiece P, int32 Variant = 0) const;
	bool HasPiece(EApexPiece P) const { return PieceMesh(P) != nullptr; }
	bool Piece(EApexPiece P, const FTransform& X, const FApexSetPieceOpts& Opts = FApexSetPieceOpts(), int32 Variant = 0);
	bool Named(FName Asset, const FTransform& X, const FApexSetPieceOpts& Opts = FApexSetPieceOpts());
	bool HasNamed(FName Asset) const;
	UStaticMeshComponent* Movable(EApexPiece P, const FTransform& X, const FRotator& RateDegPerSec);
	/** Mesh by asset name, nullptr when not imported. */
	UStaticMesh* NamedMesh(FName Asset) const;
	/** Registry group of an asset (for slot materials), NAME_None when unknown. */
	FName NamedGroup(FName Asset) const;
	/** A parked / wrecked traffic body with its four wheels (traffic.json hubs). False if the vehicle is not imported. */
	bool Vehicle(FName VehicleName, const FTransform& X, bool bWrecked, const FLinearColor& PaintColor);

	// ------------------------------------------------------------------ procedural kit (always available)
	void Box(int32 Mat, const FVector& C, const FVector& AxisX, const FVector& AxisZ, const FVector& Size, bool bCollision = false);
	void Beam(int32 Mat, const FVector& A, const FVector& B, float Thick, bool bCollision = false);
	void Cyl(int32 Mat, const FVector& C, const FVector& Axis, float Dia, float Len, bool bCollision = false);
	void Glyph(const FVector& C, const FVector& Normal, float Size, int32 Type, int32 ColorIndex, bool bBacking);
	/** A cube in a colour the kit has no material for (containers, ship hull). Falls back to the kit material. */
	void Paint(const FLinearColor& Color, int32 FallbackMat, const FVector& C, const FVector& AxisX, const FVector& AxisZ, const FVector& Size, bool bCollision = false, float CullDistance = 0.f);

	// ------------------------------------------------------------------ drivable pieces on the road
	/**
	 * Transform for a straight imported piece whose local +X runs along road Road from D0 to D1 (the chord: yaw and
	 * pitch, no roll), origin on the road centre line shifted Lateral cm. The origin is lifted so the piece's deck
	 * plane (local Z 0) sits Clearance cm above the ribbon surface (crown included) at every sample between D0 and
	 * D1 over Lateral +- HalfWidth. OutLift (optional) = how far the deck ends up above the ribbon at D0.
	 */
	FTransform DeckOnRoad(int32 Road, float D0, float D1, float Lateral, float HalfWidth, float Clearance = 1.f, float* OutLift = nullptr) const;
	/** Spawns a boost pad (chevrons) on the road; MinKmh > 0 also lifts slower cars to that speed. */
	AApexBoostPad* SpeedPad(const FTransform& X, float Width, float Length, float MinKmh, const FLinearColor& Color);
	/** Spawns a verification gate (AApexSetPieceProbe): X = centre on the road, local X along it. */
	void Probe(const FString& Label, const FTransform& X, const FVector& HalfExtent);
	/** Spawns a launch governor (AApexLaunchGovernor) over a jump lip: X = box centre, local X = launch direction.
	 *  Airborne cars leaving it climb at most MaxPitchDeg and fly at most MaxSpeedKmh (0 = no speed ceiling). */
	void Governor(const FString& Label, const FTransform& X, const FVector& HalfExtent, float MaxPitchDeg, float MaxSpeedKmh = 0.f);
	UWorld* World() const;

	// ------------------------------------------------------------------ anchors
	void Light(const FVector& P, const FLinearColor& Color, float Intensity = 4000.f, float Radius = 2500.f);
	/** FrontCenter on the ground; Toward = direction from the zone to the track. */
	void Crowd(const FVector& FrontCenter, const FVector2D& Toward, float Length, float Depth, int32 Count, float ExciteRadius = 8000.f);

	// ------------------------------------------------------------------ shared composites (ApexSetPieces.cpp)
	/** Checkpoint holo ring: Center = ring centre, Travel = drive direction through it. Never collides. */
	void HoloRing(const FVector& Center, const FVector2D& Travel, float Scale, float RollDeg, float SpinDegPerSec, const FLinearColor* Tint, int32 FallbackMat);
	/** Giant 20x8 m screen. Base = bottom centre (raised on a plinth if BaseZ is above the ground). View = toward the viewers. */
	void GiantBillboard(const FVector2D& Base, float BaseZ, const FVector2D& View, int32 Ad);
	void SmallBillboard(const FVector2D& Base, float BaseZ, const FVector2D& View, int32 Ad);
	/** Sign that faces oncoming traffic (local -X toward it): shortcut, hazard, arcade, chevrons. */
	void TrafficSign(EApexPiece P, const FVector& Base, const FVector2D& TrafficDir, float Variant, int32 FallbackGlowMat, int32 ArrowDir);
	/** Floodlight mast: lamps aim along Aim (2D) and tilt down; adds a light anchor under the head. */
	void FloodMast(const FVector2D& P, float Height, const FVector2D& Aim, const FLinearColor& LightColor);
	/** 20 m grandstand module on one side of the main road, front face Setback cm beyond the road centre. */
	void GrandstandModule(const FFrame& Mid, float Side, float Setback, int32 Index);
	/**
	 * Start / finish gantry with working start lights (AApexStartLights, driven by the race's countdown). X = road centre on the
	 * line, local X along the driving direction. The kit's own gantry is the fallback; its light rig is broken geometry.
	 */
	void StartGantry(const FTransform& X);
	/** Spectator fence along the main road from D0 to D1 on one side, just outside the wall. */
	void FenceRun(int32 Road, float D0, float D1, float Side);
	/** Portal crane straddling a road at a frame: legs at +-LegLat, beam at BeamZ above the road. */
	void PortalCrane(const FFrame& F, float LegLat, float BeamZ, float HalfAlong, int32 GlowMat, bool bHangContainer);
	/** Square lattice tower from BaseZ to TopZ (posts collide when safe). */
	void LatticeTower(const FVector2D& Base, float BaseZ, float TopZ, float Width, const FVector2D& AxisX, int32 Mat, int32 GlowMat);
	/** A stall / tent: counter, back wall, awning, lanterns. Front faces Facing. */
	void Stall(const FVector2D& C, const FVector2D& Facing, float Width, int32 GlowMat, bool bTent);
	/** A string of lanterns between two points (sags in the middle). */
	void LanternString(const FVector& A, const FVector& B, int32 Count, int32 GlowMat);
	/** Roll landmarks used for any barrel roll a dedicated piece does not cover. */
	void RollCraneGantry(const FApexTrackFeature& F, int32 BeamGlowMat);
	void RollRockArch(const FApexTrackFeature& F);
	/** Holo ring hung in a barrel roll's flight path (scale 0.7, rolled to match the twist). */
	void RollHoloRing(const FApexTrackFeature& F, const FLinearColor* Tint, int32 FallbackMat);

private:
	TMap<uint32, UMaterialInterface*> PaintCache;
	UStaticMesh* CubeMesh = nullptr;
	FFrame MakeFrame(int32 Road, float D) const;
	void AddMeshInstance(UStaticMesh* Mesh, FName Group, const FTransform& X, const FApexSetPieceOpts& Opts, bool bForceNoCollision);
};

class NEONAPEX_API FApexSetPieces
{
public:
	/** Builds every set piece of the context's track (no-op for unknown tracks). Call once per scenery build. */
	void Build(FApexWorldContext& Ctx);
	bool Built(EApexSetPiece Id) const;
	/** True once Build gave every barrel roll of the track a landmark (the scenery then skips its own). */
	bool HandlesBarrelRollLandmarks() const;
	/**
	 * True when a set piece lays its own drivable ramp + landing deck on this jump (neon_harbor's rooftop leap on
	 * the expressway jump, when the SM_SP_Rooftop_* meshes are imported). The track then builds no procedural
	 * ramp / landing there: they stood above and through the imported decks. Callable before Build (the track
	 * asks while it builds, before the scenery exists); uses the same anchors and mesh checks as the piece.
	 */
	static bool OwnsJumpRamp(const AApexTrack& Track, const FApexTrackFeature& F);
	/** Returns Expected if that point carries Flag, else the nearest point with Flag (logs a warning), else INDEX_NONE (piece skipped). */
	static int32 ResolvePoint(const FApexTrackLayout& L, int32 Expected, uint8 Flag);
	/** Same for interior point Expected of shortcut ShortcutIndex. */
	static int32 ResolveShortcutPoint(const FApexTrackLayout& L, int32 ShortcutIndex, int32 Expected, uint8 Flag);
	/** For anchors without a flag: Expected if it lies within Tolerance (cm) of ExpectedXY, else the nearest point within 3x (warning), else INDEX_NONE. */
	static int32 ResolveNear(const FApexTrackLayout& L, int32 Expected, const FVector2D& ExpectedXY, float Tolerance);

private:
	void BuildHarbor(FApexSetPieceBuilder& B);
	void BuildCanyon(FApexSetPieceBuilder& B);
	void MarkBuilt(EApexSetPiece Id) { BuiltMask |= (1u << (uint32)Id); }

	uint32 BuiltMask = 0;
	bool bRollLandmarks = false;
};
