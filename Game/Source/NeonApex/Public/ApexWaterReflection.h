// NITRO RIFT — the harbor water mirrors what is really there.
//
// Planar (Epic; High in the flyby and in stills): every frame the scene is drawn once more from under the water, from where the camera's mirror image stands,
// and M_Apex_Water looks its rippled mirror rays up in that picture. The engine's own planar reflection needs a clip plane in every
// base pass shader of the project (r.AllowGlobalClipPlane); here everything that reaches below the surface is left out of the
// picture instead, so nothing else pays for it. Nothing is drawn while no water is on screen
// (sight lines, not bounds: see WaterInView).
// Captured (High at the wheel, Medium, iOS): one cube map of the finished world from over the bay, taken behind the loading cover and
// projected on the shoreline. No cost per frame.
// Painted (Low): the light columns and sky the material always had.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ApexWaterReflection.generated.h"

class UMaterialInstanceDynamic;
class UMaterialInterface;
class UPrimitiveComponent;
struct FMinimalViewInfo;
class USceneCaptureComponent2D;
class USceneCaptureComponentCube;
class UTextureRenderTarget2D;
class UTextureRenderTargetCube;

UENUM()
enum class EApexWaterMode : uint8 { Painted, Captured, Planar };

UCLASS()
class NEONAPEX_API AApexWaterReflection : public AActor
{
	GENERATED_BODY()

public:
	AApexWaterReflection();

	/** WaterTiles get their own copy of Material. Submerged: pieces to leave out of the mirror (ground, quay feet, tunnel). */
	void Init(const TArray<UPrimitiveComponent*>& WaterTiles, const TArray<UPrimitiveComponent*>& Submerged, UMaterialInterface* Material,
		float InWaterZ, const FVector& InCubeSpot, const TArray<FBox2D>& InShores);

	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	/** What the quality preset and the platform ask for (apex.World.WaterReflections). */
	EApexWaterMode WantedMode() const;
	EApexWaterMode GetMode() const { return Mode; }

private:
	void SetMode(EApexWaterMode NewMode);
	void CaptureCube();
	void CapturePlanar(const FMinimalViewInfo& View);
	bool WaterInView(const FMinimalViewInfo& View);

	UPROPERTY() TObjectPtr<USceneCaptureComponent2D> Mirror;
	UPROPERTY() TObjectPtr<USceneCaptureComponentCube> Cube;
	UPROPERTY() TObjectPtr<UTextureRenderTarget2D> MirrorTarget;
	UPROPERTY() TObjectPtr<UTextureRenderTargetCube> CubeTarget;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> Water;
	TArray<TWeakObjectPtr<UPrimitiveComponent>> Tiles;

	TArray<FBox2D> Shores;
	FVector LastEye = FVector::ZeroVector;
	double LastSeen = -1.0;
	int32 SightCell = 0;
	int32 Asked = 0;
	int32 Drawn = 0;

	EApexWaterMode Mode = EApexWaterMode::Painted;
	float WaterZ = 0.f;
	FVector CubeSpot = FVector::ZeroVector;
	int32 FramesUntilCube = 0;
	int32 CubesLeft = 0;
	bool bReady = false;
	bool bMirrorShown = false;
};
