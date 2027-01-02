// NITRO RIFT — low sun through the trees of the canyon groves (FApexCanyonKit::BuildGroves).
//
// Volumetric (High, Ultra): inside a grove the day's height fog turns into real volumetric fog, lit through the sun's shadow map, so
// every gap in the leaves is a beam and the beams die away into the mist. It fades in on the way into the grove and is switched off
// again outside, where the canyon's clear air pays nothing for it.
// Shafts (Medium, iOS): soft additive columns from the same gaps along the same sun. Low: none.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ApexGroveLight.generated.h"

class AApexEnvironment;
class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;

UENUM()
enum class EApexBeamMode : uint8 { None, Shafts, Volumetric };

UCLASS()
class NEONAPEX_API AApexGroveLight : public AActor
{
	GENERATED_BODY()

public:
	AApexGroveLight();

	/** Spots: points along the road inside the groves. Gaps: openings between crowns. SunDir: the way the light travels. */
	void Init(AApexEnvironment* InEnvironment, const TArray<FVector>& InSpots, const TArray<FVector>& Gaps, const FVector& SunDir, const FLinearColor& SunColor);

	virtual void Tick(float DeltaSeconds) override;

	/** apex.World.SunBeams, else the quality preset and the platform. */
	static EApexBeamMode WantedMode();

private:
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> Shafts;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> ShaftMaterial;
	TWeakObjectPtr<AApexEnvironment> Environment;
	TArray<FVector> Spots;
	float Shown = -1.f;
};
