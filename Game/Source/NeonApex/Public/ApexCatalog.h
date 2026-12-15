// Static game data: the car garage and the track list. Owned by core.
#pragma once

#include "CoreMinimal.h"
#include "ApexTypes.h"

class UMaterialInterface;
class UMaterialInstanceDynamic;
class UStaticMesh;

namespace ApexCatalog
{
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
