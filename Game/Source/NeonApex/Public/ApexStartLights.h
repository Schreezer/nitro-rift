// NITRO RIFT: the row of start lights under the gantry. Five pods of red LEDs come on with the countdown from the outside in
// (3: the outer pair, 2: the next pair, 1: the middle one) and go out on GO, when the bottom row turns green for a few seconds.
// Mesh SM_City_StartLights (Game/SourceArt/HarborLine/build_paddock.py), lens material M_Apex_StartLamp.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ApexStartLights.generated.h"

class UMaterialInstanceDynamic;
class UStaticMesh;
class UStaticMeshComponent;

UCLASS()
class NEONAPEX_API AApexStartLights : public AActor
{
	GENERATED_BODY()

public:
	AApexStartLights();

	/** Local -X looks at the grid. */
	void Configure(UStaticMesh* Mesh);

protected:
	virtual void Tick(float DeltaSeconds) override;

private:
	void Show(int32 RedGroups, bool bGo);

	UPROPERTY() TObjectPtr<UStaticMeshComponent> Rig;
	/** Lens materials: outer pods, next pair, middle pod, green row. */
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> Lens[4];
	int32 Shown = -1;
	float GoTime = -1.f;
};
