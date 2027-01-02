// NEON APEX — shared types used across every gameplay system.
// Owned by core. Other systems include this; do not redefine these types elsewhere.
#pragma once

#include "CoreMinimal.h"
#include "ApexTypes.generated.h"

DECLARE_LOG_CATEGORY_EXTERN(LogApex, Log, All);

/** Everything that can award score / nitro and show a HUD popup. */
UENUM(BlueprintType)
enum class EApexScoreEvent : uint8
{
	None,
	NearMiss,        // passed close to another car / traffic at speed
	Takedown,        // wrecked an opponent or traffic car
	Wrecked,         // we got wrecked
	Drift,           // drift chain ended; Value = drift score
	BarrelRoll,      // 360 deg around forward axis while airborne
	FlatSpin,        // 360 deg around up axis while airborne
	BigAir,          // long airtime; Value = seconds
	PerfectNitro,    // re-triggered nitro inside the perfect window
	Shockwave,       // full-bar nitro release
	Overtake,        // passed an opponent in race position
	Shortcut,        // used a shortcut route
	BoostPad,        // hit a boost pad
	KnockdownCombo,  // several takedowns in a short window; Value = combo count
	Slipstream,      // drafting behind an opponent filled nitro
};

/** Nitro intensity. Normal: hold. Perfect: tap again in window. Shockwave: fire a full bar. */
UENUM(BlueprintType)
enum class EApexNitroTier : uint8
{
	Off,
	Normal,
	Perfect,
	Shockwave,
};

UENUM(BlueprintType)
enum class EApexCarClass : uint8
{
	D, C, B, A, S
};

UENUM(BlueprintType)
enum class EApexRacePhase : uint8
{
	PreRace,     // cars spawned, camera flyby
	Countdown,   // 3-2-1
	Racing,
	Finished,    // local player crossed the line; results showing
};

/** Placeholder body shape, used until a real mesh from assets-src is imported for this car. */
UENUM(BlueprintType)
enum class EApexBodyStyle : uint8
{
	Wedge,       // low hypercar wedge
	Muscle,      // long hood, boxy
	Hatch,       // short, tall, nimble
	Prototype,   // LMP-style with fin
};

/** One car in the garage. All handling numbers are designer-facing; ApexVehicle maps them to physics. */
USTRUCT(BlueprintType)
struct FApexCarSpec
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly) FName Id;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FText DisplayName;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FText Tagline;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) EApexCarClass Class = EApexCarClass::C;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) EApexBodyStyle BodyStyle = EApexBodyStyle::Wedge;

	/** Top speed without nitro, km/h. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly) float TopSpeedKmh = 280.f;
	/** Seconds 0-100 km/h. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly) float Accel0To100 = 3.2f;
	/** 0..1 lateral grip / turn-in. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly) float Handling = 0.6f;
	/** 0..1 how much nitro adds and how long a bar lasts. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly) float Nitro = 0.6f;
	/** kg; heavier wins collisions. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly) float MassKg = 1400.f;

	/** Size of the placeholder body in cm (X length, Y width, Z height). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FVector BodyExtent = FVector(460.f, 200.f, 115.f);
	UPROPERTY(EditAnywhere, BlueprintReadOnly) float WheelRadius = 36.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly) FLinearColor DefaultPaint = FLinearColor(1.f, 0.1f, 0.3f);
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FLinearColor AccentGlow = FLinearColor(0.f, 0.9f, 1.f);

	/** Credits to unlock in the garage (0 = owned from the start). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 Price = 0;

	/** Optional imported mesh (from assets-src via scripts/import_assets.py). Empty = placeholder body. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FSoftObjectPath BodyMesh;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FSoftObjectPath WheelMesh;

	/** Key into the "cars" section of imported_assets.json (ApexCatalog::FindCarImport). None = no import:
	 *  the car uses the procedural placeholder body. Set by the catalog when an import exists for this car id. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FName ImportId;
};

/** One selectable track layout; geometry lives in ApexTrackLayouts.cpp (track system). */
USTRUCT(BlueprintType)
struct FApexTrackInfo
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly) FName Id;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FText DisplayName;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FText Description;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 DefaultLaps = 3;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FLinearColor ThemeColor = FLinearColor(0.f, 0.9f, 1.f);
};

/** Per-racer standing, kept by ApexRaceGameState. */
USTRUCT(BlueprintType)
struct FApexRacerStanding
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly) TWeakObjectPtr<class AApexVehicle> Vehicle;
	UPROPERTY(BlueprintReadOnly) FText DisplayName;
	UPROPERTY(BlueprintReadOnly) bool bIsPlayer = false;
	UPROPERTY(BlueprintReadOnly) bool bOnlineStale = false; // network data unavailable, independent of visual overlap
	UPROPERTY(BlueprintReadOnly) int32 Lap = 0;              // completed laps
	UPROPERTY(BlueprintReadOnly) float LapDistance = 0.f;    // cm along main spline this lap
	UPROPERTY(BlueprintReadOnly) float TotalProgress = 0.f;  // Lap * TrackLength + LapDistance
	UPROPERTY(BlueprintReadOnly) int32 Position = 1;         // 1 = leading, 0 = unclassified online
	UPROPERTY(BlueprintReadOnly) bool bFinished = false;
	UPROPERTY(BlueprintReadOnly) float FinishTime = 0.f;     // seconds since green light
	UPROPERTY(BlueprintReadOnly) float BestLap = 0.f;
	UPROPERTY(BlueprintReadOnly) float CurrentLapStart = 0.f;
	UPROPERTY(BlueprintReadOnly) int32 Takedowns = 0;
	UPROPERTY(BlueprintReadOnly) int32 Score = 0;
	UPROPERTY(BlueprintReadOnly) int32 NextCheckpoint = 0;
};

/** Result handed from the race back to menus via ApexGameInstance. */
USTRUCT(BlueprintType)
struct FApexRaceResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly) bool bValid = false;
	UPROPERTY(BlueprintReadOnly) FName TrackId;
	UPROPERTY(BlueprintReadOnly) int32 Position = 0;
	UPROPERTY(BlueprintReadOnly) int32 NumRacers = 0;
	UPROPERTY(BlueprintReadOnly) float TotalTime = 0.f;
	UPROPERTY(BlueprintReadOnly) float BestLap = 0.f;
	UPROPERTY(BlueprintReadOnly) int32 Takedowns = 0;
	UPROPERTY(BlueprintReadOnly) int32 NearMisses = 0;
	UPROPERTY(BlueprintReadOnly) int32 Stunts = 0;
	UPROPERTY(BlueprintReadOnly) int32 Score = 0;
	UPROPERTY(BlueprintReadOnly) int32 CreditsEarned = 0;
};

namespace ApexConst
{
	/** cm/s -> km/h */
	constexpr float CmsToKmh = 0.036f;
	constexpr float KmhToCms = 1.f / 0.036f;

	/** Content paths created by Content/Python/apex_setup.py. Code must fall back gracefully if missing. */
	inline const TCHAR* PaintMaterial    = TEXT("/Game/NeonApex/Materials/M_Apex_Paint.M_Apex_Paint");
	inline const TCHAR* EmissiveMaterial = TEXT("/Game/NeonApex/Materials/M_Apex_Emissive.M_Apex_Emissive");
	inline const TCHAR* RoadMaterial     = TEXT("/Game/NeonApex/Materials/M_Apex_Road.M_Apex_Road");
	inline const TCHAR* GlassMaterial    = TEXT("/Game/NeonApex/Materials/M_Apex_Glass.M_Apex_Glass");
	inline const TCHAR* SmokeMaterial    = TEXT("/Game/NeonApex/Materials/M_Apex_Smoke.M_Apex_Smoke");
	inline const TCHAR* SpeedFXMaterial  = TEXT("/Game/NeonApex/Materials/M_Apex_SpeedPP.M_Apex_SpeedPP");
	inline const TCHAR* GroundMaterial   = TEXT("/Game/NeonApex/Materials/M_Apex_Ground.M_Apex_Ground");

	/** Engine fallbacks that always exist. BasicShapeMaterial has a "Color" vector parameter. */
	inline const TCHAR* FallbackMaterial = TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial");
	inline const TCHAR* CubeMesh         = TEXT("/Engine/BasicShapes/Cube.Cube");
	inline const TCHAR* CylinderMesh     = TEXT("/Engine/BasicShapes/Cylinder.Cylinder");
	inline const TCHAR* SphereMesh       = TEXT("/Engine/BasicShapes/Sphere.Sphere");
	inline const TCHAR* ConeMesh         = TEXT("/Engine/BasicShapes/Cone.Cone");
	inline const TCHAR* PlaneMesh        = TEXT("/Engine/BasicShapes/Plane.Plane");

	/** Material parameter names shared by all M_Apex_* materials. */
	inline const FName ParamColor(TEXT("Color"));
	inline const FName ParamEmissive(TEXT("EmissiveStrength"));
	inline const FName ParamMetallic(TEXT("Metallic"));
	inline const FName ParamRoughness(TEXT("Roughness"));
	inline const FName ParamOpacity(TEXT("Opacity"));
	inline const FName ParamSpeed(TEXT("SpeedAmount"));   // SpeedPP: 0..1 radial blur / lines
	inline const FName ParamNitro(TEXT("NitroAmount"));   // SpeedPP: 0..1 chromatic / tint
}
