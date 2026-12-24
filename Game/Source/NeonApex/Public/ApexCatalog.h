// Static game data: the car garage and the track list. Owned by core.
#pragma once

#include "CoreMinimal.h"
#include "ApexTypes.h"

class UMaterialInterface;
class UMaterialInstanceDynamic;
class UStaticMesh;

/** One paint variant from car.json paint_variants (colours already converted from sRGB hex to linear). */
struct FApexCarPaintVariant
{
	FString Name;
	FLinearColor Base = FLinearColor::White;
	FLinearColor Accent = FLinearColor(0.f, 0.9f, 1.f);
	FLinearColor Underglow = FLinearColor(0.f, 0.9f, 1.f);
	/** Third paint (car.json paint_variants[].livery_hex, e.g. Nova Zero's M_PaintLivery panels). */
	FLinearColor Livery = FLinearColor::White;
	bool bHasLivery = false;
	float Metallic = 0.6f;
	float Roughness = 0.27f;
	float Coat = 1.f;
};

/** One nitro exhaust tip (car.json exhausts[]), in car space: cm, X forward, Y right, Z up, z = 0 at the ground. */
struct FApexCarExhaust
{
	FVector Pos = FVector::ZeroVector;
	FVector Dir = FVector(-1.f, 0.f, 0.f);
	float RadiusCm = 4.f;
};

/** PBR / emissive values for one material slot (car.json materials.M_*). */
struct FApexCarMaterialDef
{
	FLinearColor Color = FLinearColor(0.5f, 0.5f, 0.5f);
	FLinearColor Emission = FLinearColor::Black;
	float Metallic = 0.f;
	float Roughness = 0.5f;
	float Strength = 0.f;          // emissive strength as authored (Blender units)
	float BrakeStrength = 0.f;     // brake light strength while braking (0 = not a brake light)
	float Alpha = 1.f;             // glass opacity
	float Coat = 0.f;
	float CoatRoughness = 0.05f;
	bool bEmissive = false;
};

/**
 * Everything the game needs from one imported car (imported_assets.json "cars" -> <id>, including car_json).
 * All positions are car space (cm, X forward, Y right, Z up, z = 0 = tyre contact, x = 0 = wheelbase midpoint).
 * Wheel order: 0 FL, 1 FR, 2 RL, 3 RR. Mesh paths are full object paths ("/Game/...SM_X.SM_X"); empty = missing.
 */
struct FApexCarImport
{
	FName Id;
	FString DisplayName;
	/** car.json "name" (asset token of the UI art: T_UI_CarCard_<AssetName>, e.g. "NovaZero"). */
	FString AssetName;
	FString BodyMesh;
	FString WheelMesh[4];
	bool bWheelMirrored[4] = { false, false, false, false }; // no right-hand mesh shipped: mirror the left one (scale Y -1)
	FVector Hub[4];
	/** Static camber of the upright wheel / caliper meshes about the hub (car.json wheel_axles or camber_deg;
	 *  identity when the car has none). The wheel spins about the cambered axle. */
	FQuat WheelCamber[4] = { FQuat::Identity, FQuat::Identity, FQuat::Identity, FQuat::Identity };
	float WheelRadius[4] = { 35.f, 35.f, 35.f, 35.f };
	float WheelWidth[4] = { 26.f, 26.f, 26.f, 26.f };
	FString CaliperMesh[4];
	FVector CaliperPos[4];
	/** Where the caliper sits around the disc (0 = forward, 90 = top). carkit bakes this into the caliper mesh, so it is
	 *  informational: the mesh is placed at the hub with no extra rotation. */
	float CaliperAngleDeg[4] = { 0.f, 0.f, 0.f, 0.f };
	TArray<FApexCarExhaust> Exhausts;
	TArray<FVector> Headlights;
	TArray<FVector> Taillights;
	TArray<FVector> Brakelights;
	/** Extra driving lamps (car.json aux_lights.positions, e.g. Sparrow's roof pod), lens centres, aimed along AuxLightDir. */
	TArray<FVector> AuxLights;
	FVector AuxLightDir = FVector(1.f, 0.f, 0.f);
	float AuxLightRadiusCm = 5.f;
	/** Nitro leaves plasma-thruster nozzles instead of combustion pipes (car.json nitro_ports / an EV drivetrain):
	 *  the FX draws a cyan plasma jet in PlasmaColor and skips the lift-off pops. */
	bool bPlasmaNitro = false;
	FLinearColor PlasmaColor = FLinearColor(0.01f, 0.8f, 1.f);
	TArray<FApexCarPaintVariant> Paints;
	int32 DefaultPaint = 0;
	float FlakeIntensity = 0.35f;
	float ClearCoatRoughness = 0.03f;
	FVector BoundsMin = FVector(-230.f, -100.f, 0.f);
	FVector BoundsMax = FVector(230.f, 100.f, 115.f);
	float Length = 460.f;
	float Width = 200.f;           // body without mirrors
	float Height = 115.f;
	float MassKg = 0.f;            // 0 = keep the catalog mass
	float GroundClearance = 10.f;
	float MaxRaiseCm = 4.5f;       // suspension travel up before the tyre enters the arch
	float MaxDropCm = 8.f;
	TMap<FName, FApexCarMaterialDef> Materials;   // key: slot name without "M_" ("Paint", "Brakelight", ...)

	const FApexCarPaintVariant* GetPaint(int32 Index) const { return Paints.IsValidIndex(Index) ? &Paints[Index] : nullptr; }
	/** Variant whose base colour matches Paint (within a small tolerance), else INDEX_NONE. */
	int32 FindPaint(const FLinearColor& Paint) const;
};

namespace ApexCatalog
{
	/** Imported car data by import id (the "cars" keys of imported_assets.json; parsed once). Null if none. */
	NEONAPEX_API const FApexCarImport* FindCarImport(FName ImportId);

	/** All cars in garage order. Index is stable and is what ApexGameInstance stores. */
	NEONAPEX_API const TArray<FApexCarSpec>& GetCars();
	NEONAPEX_API const FApexCarSpec& GetCar(int32 Index);   // clamps index
	NEONAPEX_API int32 FindCarIndex(FName Id);              // INDEX_NONE if missing

	/** All tracks in menu order. Track geometry for each Id is in the track system. */
	NEONAPEX_API const TArray<FApexTrackInfo>& GetTracks();
	NEONAPEX_API const FApexTrackInfo& GetTrack(FName Id);  // first track if missing

	/** Opponent driver names (original). */
	NEONAPEX_API const TArray<FText>& GetRivalNames();

	/** Paint swatches offered in the garage. */
	NEONAPEX_API const TArray<FLinearColor>& GetPaintSwatches();

	/** One paint the garage offers for a car. */
	struct FPaintChoice
	{
		FText Name;
		FLinearColor Base = FLinearColor::White;
	};
	/** The car's own factory paints first (car.json paint_variants: they carry their livery, metal and accent colours),
	 *  then the shared colours that are not close to one of them. Same order every time. */
	NEONAPEX_API const TArray<FPaintChoice>& GetCarPaints(int32 CarIndex);

	/** What the track screen says about a track besides FApexTrackInfo. */
	struct FTrackCard
	{
		FText Setting;          // "NIGHT  ·  WET"
		FText DifficultyText;   // "HARD"
		int32 Difficulty = 1;   // 1..5 pips
		/** Pictures rendered by the game itself (Content/NeonApex/Menu, scripts/bake_track_pictures.sh), best first. */
		TArray<FString> Pictures;
	};
	NEONAPEX_API const FTrackCard& GetTrackCard(FName Id);
}

/** Asset helpers with safe fallbacks so the game runs before any content is authored. */
namespace ApexAssets
{
	/** Load a material by path; returns the engine BasicShapeMaterial if missing. Never null. */
	NEONAPEX_API UMaterialInterface* LoadMaterial(const TCHAR* Path);

	/** Load a mesh by path (null if missing). */
	NEONAPEX_API UStaticMesh* LoadMesh(const TCHAR* Path);

	/** MID of M_Apex_Paint (or fallback) with Color/Metallic/Roughness set. */
	NEONAPEX_API UMaterialInstanceDynamic* MakePaint(UObject* Outer, const FLinearColor& Color, float Metallic = 0.6f, float Roughness = 0.25f);

	/** MID of M_Apex_Emissive (or fallback) with Color and EmissiveStrength set. */
	NEONAPEX_API UMaterialInstanceDynamic* MakeGlow(UObject* Outer, const FLinearColor& Color, float Strength = 20.f);

	/** True if the authored material exists (i.e. apex_setup.py has been run). */
	NEONAPEX_API bool HasAuthoredMaterial(const TCHAR* Path);
}
