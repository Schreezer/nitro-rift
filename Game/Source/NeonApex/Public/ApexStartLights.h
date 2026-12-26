// NITRO RIFT: the row of start lights under the gantry. Five pods of red LEDs come on with the countdown one after the other
// from the driver's left (3: the first two, 2: the next two, 1: the fifth) and go out on GO, when the bottom row turns green for a few seconds.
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
	static constexpr int32 NumColumns = 5;
	void Show(int32 RedColumns, bool bGo);

	UPROPERTY() TObjectPtr<UStaticMeshComponent> Rig;
	/** Lens materials: the five pods from the driver's left, then the green row. */
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> Lens[NumColumns + 1];
	int32 Shown = -1;
	float GoTime = -1.f;
	int32 LastNumber = 0;
	float SinceNumber = 0.f;
};
