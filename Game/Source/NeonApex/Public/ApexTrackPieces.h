// NEON APEX — small gameplay actors placed by AApexTrack (system 3: track & world).
//
//  AApexBoostPad     glowing chevrons on the road; overlap -> ApplyBoostPad(60 km/h, 1.2 s) + AddNitro(0.15)
//  AApexRampTrigger  box just past a barrel-roll lip; overlap -> AddAirSpin() sized so the car completes a roll
//  AApexCheckpoint   invisible gate (the race mode works from distances; this is for debugging / extensions)
//  AApexRespawnZone  box under a jump gap; a car that falls in gets RequestRespawn() immediately
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ApexTrackPieces.generated.h"

class UBoxComponent;
class USceneComponent;
class UStaticMeshComponent;
class UStaticMesh;
class UMaterialInstanceDynamic;
class UPrimitiveComponent;
class AApexVehicle;
class AApexCheckpoint;
struct FHitResult;

/** Boost pad: three chevrons that pulse in sequence toward the driving direction. */
UCLASS()
class NEONAPEX_API AApexBoostPad : public AActor
{
	GENERATED_BODY()

public:
	AApexBoostPad();

	/** Size in cm (full width across the road, length along it) and colours. Call right after spawning. */
	void Configure(float InWidth, float InLength, const FLinearColor& InColor, const FLinearColor& InBaseColor, float InGlowStrength);

	UPROPERTY(EditAnywhere, Category = "Apex|Boost") float ExtraSpeedKmh = 60.f;
	UPROPERTY(EditAnywhere, Category = "Apex|Boost") float BoostSeconds = 1.2f;
	UPROPERTY(EditAnywhere, Category = "Apex|Boost") float NitroBonus = 0.15f;
	/** Seconds before the same car can trigger this pad again. */
	UPROPERTY(EditAnywhere, Category = "Apex|Boost") float PerCarCooldown = 1.0f;

protected:
	virtual void Tick(float DeltaSeconds) override;

	UFUNCTION()
	void OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	UPROPERTY(VisibleAnywhere, Category = "Apex|Boost") TObjectPtr<UBoxComponent> Trigger;
	UPROPERTY(VisibleAnywhere, Category = "Apex|Boost") TObjectPtr<USceneComponent> VisualRoot;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> ChevronParts;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> BasePlate;
	UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> ChevronMIDs;
	UPROPERTY() TObjectPtr<UStaticMesh> CubeMesh;

private:
	struct FRecentHit
	{
		TWeakObjectPtr<AActor> Actor;
		float Time = -100.f;
	};
	FRecentHit Recent[8];
	FLinearColor GlowColor = FLinearColor(0.f, 0.9f, 1.f);
	float GlowStrength = 8.f;
	float Phase = 0.f;
	float FlashTimer = 0.f;
};

/** Trigger just beyond a twisted ramp's lip that tops up the roll so a clean launch completes one barrel roll. */
UCLASS()
class NEONAPEX_API AApexRampTrigger : public AActor
{
	GENERATED_BODY()

public:
	AApexRampTrigger();

	/** Extent in cm (half sizes), roll direction (+1 rolls toward the left = right edge rising), lip height and exit pitch. */
	void Configure(const FVector& HalfExtent, float InRollSign, float InLipHeightCm, float InExitPitchDeg, float InNaturalRollDeg, float InNaturalRollRateDeg);

	UPROPERTY(EditAnywhere, Category = "Apex|Ramp") float MinSpeedKmh = 90.f;
	/** Roll the ramp itself already gives (deg/s) and the twist the car already has at the lip (deg). */
	UPROPERTY(EditAnywhere, Category = "Apex|Ramp") float NaturalRollRateDeg = 40.f;
	UPROPERTY(EditAnywhere, Category = "Apex|Ramp") float NaturalRollDeg = 25.f;
	UPROPERTY(EditAnywhere, Category = "Apex|Ramp") float MinAssistDegPerSec = 90.f;
	UPROPERTY(EditAnywhere, Category = "Apex|Ramp") float MaxAssistDegPerSec = 300.f;

protected:
	UFUNCTION()
	void OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	UPROPERTY(VisibleAnywhere, Category = "Apex|Ramp") TObjectPtr<UBoxComponent> Trigger;

private:
	struct FRecentHit
	{
		TWeakObjectPtr<AActor> Actor;
		float Time = -100.f;
	};
	FRecentHit Recent[8];
	float RollSign = 1.f;
	float LipHeight = 300.f;
	float ExitPitchDeg = 10.f;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FApexCheckpointPassedSignature, AApexCheckpoint*, Checkpoint, AApexVehicle*, Vehicle);

/** Invisible gate across the road at a checkpoint distance. */
UCLASS()
class NEONAPEX_API AApexCheckpoint : public AActor
{
	GENERATED_BODY()

public:
	AApexCheckpoint();

	void Configure(int32 InIndex, float InDistance, const FVector& HalfExtent);

	int32 GetIndex() const { return Index; }
	float GetTrackDistance() const { return TrackDistance; }

	UPROPERTY(BlueprintAssignable, Category = "Apex|Checkpoint")
	FApexCheckpointPassedSignature OnPassed;

protected:
	UFUNCTION()
	void OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	UPROPERTY(VisibleAnywhere, Category = "Apex|Checkpoint") TObjectPtr<UBoxComponent> Trigger;

private:
	int32 Index = 0;
	float TrackDistance = 0.f;
};

/** Volume under a jump gap / off the edge: cars that fall in are respawned straight away. */
UCLASS()
class NEONAPEX_API AApexRespawnZone : public AActor
{
	GENERATED_BODY()

public:
	AApexRespawnZone();

	void Configure(const FVector& HalfExtent);

protected:
	UFUNCTION()
	void OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	UPROPERTY(VisibleAnywhere, Category = "Apex|Respawn") TObjectPtr<UBoxComponent> Trigger;
};
