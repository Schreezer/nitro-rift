#include "ApexSignage.h"
#include "Components/MeshComponent.h"
#include "Engine/Texture.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/Package.h"
#include "UObject/WeakObjectPtr.h"

namespace
{
	// Ads a billboard may show. All are invented for NITRO RIFT and checked against real brands:
	//   T_Ad_NitroOil_BC     "NR NITRO OIL" (our own game brand)
	//   T_Ad_RiftWave_BC     "RIFTWAVE 107.7" radio
	//   T_Ad_RocketRamen_BC  "ROCKET RAMEN"
	// Not used (the texture bakes in a name that is a real company or a live trademark):
	//   T_Ad_Volta_BC        "VOLTA" (Volta EV charging, Volta Trucks)
	//   T_Ad_Skydash_BC      "SKYDASH" (registered US trademark)
	//   T_Ad_Qubyte_BC       "QUBYTE" (QUByte Interactive, a game publisher; several tech firms)
	const TCHAR* const ApprovedAds[] = {
		TEXT("/Game/NeonApex/Imported/track_kit/roadside/textures/T_Ad_NitroOil_BC.T_Ad_NitroOil_BC"),
		TEXT("/Game/NeonApex/Imported/track_kit/roadside/textures/T_Ad_RiftWave_BC.T_Ad_RiftWave_BC"),
		TEXT("/Game/NeonApex/Imported/track_kit/roadside/textures/T_Ad_RocketRamen_BC.T_Ad_RocketRamen_BC"),
	};
	// M_Apex_ScreenAnim cycles TexA..TexC (NumTex of them).
	const TCHAR* const TexParams[] = { TEXT("TexA"), TEXT("TexB"), TEXT("TexC") };

	TMap<TWeakObjectPtr<UMaterialInterface>, TWeakObjectPtr<UMaterialInstanceDynamic>>& Cache()
	{
		static TMap<TWeakObjectPtr<UMaterialInterface>, TWeakObjectPtr<UMaterialInstanceDynamic>> Map;
		return Map;
	}
}

bool ApexSignage::IsAdScreenMaterial(const UMaterialInterface* Material)
{
	if (!Material || Material->IsA<UMaterialInstanceDynamic>())
	{
		return false;
	}
	return Material->GetName().Contains(TEXT("BillboardScreen"));
}

UMaterialInterface* ApexSignage::ApprovedAdScreen(UMaterialInterface* Source)
{
	if (!IsAdScreenMaterial(Source))
	{
		return Source;
	}
	if (const TWeakObjectPtr<UMaterialInstanceDynamic>* Found = Cache().Find(Source))
	{
		if (UMaterialInstanceDynamic* MID = Found->Get())
		{
			return MID;
		}
	}
	TArray<UTexture*, TInlineAllocator<3>> Textures;
	for (const TCHAR* Path : ApprovedAds)
	{
		if (UTexture* T = LoadObject<UTexture>(nullptr, Path, nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			Textures.Add(T);
		}
	}
	if (Textures.Num() == 0)
	{
		return Source;
	}
	// Owned by the transient package and kept alive by the components that use it; the weak cache drops it with them.
	UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Source, GetTransientPackage());
	if (!MID)
	{
		return Source;
	}
	// Variant B starts the cycle on a different ad so neighbouring boards differ.
	const int32 Shift = Source->GetName().EndsWith(TEXT("_B")) ? 1 : 0;
	for (int32 I = 0; I < (int32)UE_ARRAY_COUNT(TexParams); ++I)
	{
		MID->SetTextureParameterValue(FName(TexParams[I]), Textures[(I + Shift) % Textures.Num()]);
	}
	MID->SetScalarParameterValue(FName(TEXT("NumTex")), (float)Textures.Num());
	Cache().Add(Source, MID);
	return MID;
}

void ApexSignage::ApplyApprovedAds(UMeshComponent* Component)
{
	if (!Component)
	{
		return;
	}
	const int32 Num = Component->GetNumMaterials();
	for (int32 I = 0; I < Num; ++I)
	{
		UMaterialInterface* M = Component->GetMaterial(I);
		if (IsAdScreenMaterial(M))
		{
			Component->SetMaterial(I, ApprovedAdScreen(M));
		}
	}
}
