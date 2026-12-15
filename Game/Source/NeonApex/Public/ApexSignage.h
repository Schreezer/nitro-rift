// Billboard ad selection. The imported billboard screen material instances were built with an ad set that
// includes names that are real-world brands, so at runtime every billboard screen gets a copy that only cycles
// the invented NITRO RIFT ads. See ApexSignage.cpp for the list and the reasons.
#pragma once

#include "CoreMinimal.h"

class UMaterialInterface;
class UMeshComponent;

namespace ApexSignage
{
	/** True for a billboard ad-screen material (MI_W_BillboardScreen, its _B variant or the group-qualified slot MI). */
	NEONAPEX_API bool IsAdScreenMaterial(const UMaterialInterface* Material);

	/** A billboard screen material that only shows the approved ads (cached per source). Returns Source unchanged
	 *  if it is not an ad screen or the approved textures are missing. */
	NEONAPEX_API UMaterialInterface* ApprovedAdScreen(UMaterialInterface* Source);

	/** Swaps every ad-screen slot on the component for its approved copy. */
	NEONAPEX_API void ApplyApprovedAds(UMeshComponent* Component);
}
