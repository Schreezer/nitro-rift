// NEON APEX — small gameplay actors placed by AApexTrack (system 3: track & world).
//
//  AApexBoostPad     glowing chevrons on the road; overlap -> ApplyBoostPad(60 km/h, 1.2 s) + AddNitro(0.15)
//  AApexRampTrigger  box just past a barrel-roll lip; overlap -> AddAirSpin() sized so the car completes a roll
//  AApexCheckpoint   invisible gate (the race mode works from distances; this is for debugging / extensions)
//  AApexRespawnZone  box under a jump gap; a car that falls in gets RequestRespawn() immediately
//  AApexSmashBillboard  set-piece ad panel that bursts into pooled shards when a car flies through it
//  AApexSetPieceProbe   invisible gate that logs every car passing a set piece (and a wreck soon after)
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
	/** > 0: a car slower than this along the pad is also kicked straight up to it (set-piece jumps with a speed window). */
	UPROPERTY(EditAnywhere, Category = "Apex|Boost") float MinExitSpeedKmh = 0.f;
	/** Speed cap for jumps with a maximum clean speed (> 0: a faster car is trimmed to it along the pad's axis). */
	UPROPERTY(EditAnywhere, Category = "Apex|Boost") float MaxExitSpeedKmh = 0.f;

protected:
	virtual void Tick(float DeltaSeconds) override;

	UFUNCTION()
	void OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	UPROPERTY(VisibleAnywhere, Category = "Apex|Boost") TObjectPtr<UBoxComponent> Trigger;
	UPROPERTY(VisibleAnywhere, Category = "Apex|Boost") TObjectPtr<USceneComponent> VisualRoot;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> ChevronParts;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> BasePlate;
	UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> ChevronMIDs;   // plain boxes only, when the authored plate is missing
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> PlateMID;              // M_Apex_BoostPad: deck, frame and running arrows in one plate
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

/**
 * Breakthrough billboard panel. The intact panel has no collision; a trigger box over it fires when a car flies
 * through: the panel hides and a pool of shards (the pre-fractured chunk meshes when they were imported one per
 * chunk, else scaled copies of the panel mesh laid out like the chunks) bursts along the car's velocity, falls and
 * hides again. The panel comes back a few seconds later so the next car (or lap) smashes it again.
 * Tick runs only while a burst is in flight.
 */
UCLASS()
class NEONAPEX_API AApexSmashBillboard : public AActor
{
	GENERATED_BODY()

public:
	AApexSmashBillboard();

	/**
	 * Panel: the intact ad mesh (actor-local transform PanelLocal). ShardMeshes / ShardLocal: one entry per shard
	 * (actor-local rest transforms; the same mesh may repeat). Group: registry group for slot materials.
	 * TriggerCenter / TriggerHalfExtent: actor-local box over the panel.
	 */
	void Configure(UStaticMesh* PanelMesh, const FTransform& PanelLocal, const TArray<UStaticMesh*>& ShardMeshes, const TArray<FTransform>& ShardLocal,
		FName Group, const FVector& TriggerCenter, const FVector& TriggerHalfExtent);

	UPROPERTY(EditAnywhere, Category = "Apex|Smash") float BurstSeconds = 2.6f;
	UPROPERTY(EditAnywhere, Category = "Apex|Smash") float ResetSeconds = 7.f;
	UPROPERTY(EditAnywhere, Category = "Apex|Smash") float NitroBonus = 0.1f;
	/** Shards bounce on a plane through the actor origin (+15 cm) rising FloorSlope cm per cm along actor +X. */
	UPROPERTY(EditAnywhere, Category = "Apex|Smash") float FloorSlope = 0.f;

	int32 GetSmashCount() const { return SmashCount; }

protected:
	virtual void Tick(float DeltaSeconds) override;

	UFUNCTION()
	void OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	void Smash(AApexVehicle* Vehicle);
	void Restore();

	UPROPERTY(VisibleAnywhere, Category = "Apex|Smash") TObjectPtr<USceneComponent> Root;
	UPROPERTY(VisibleAnywhere, Category = "Apex|Smash") TObjectPtr<UBoxComponent> Trigger;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> Panel;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> Shards;

private:
	struct FShardState
	{
		FTransform Rest = FTransform::Identity;   // actor-local
		FVector Pos = FVector::ZeroVector;        // world
		FVector Vel = FVector::ZeroVector;
		FQuat Rot = FQuat::Identity;
		FVector Spin = FVector::ZeroVector;       // rad/s, world axis * rate
		FVector Scale = FVector::OneVector;
		FVector Centre = FVector::ZeroVector;     // mesh-local bounds centre: shards tumble about it
	};
	TArray<FShardState> State;
	float BurstTime = -1.f;     // >= 0 while shards fly
	float DownTime = -1.f;      // >= 0 while the panel is hidden
	int32 SmashCount = 0;
	uint32 Seed = 0x5A17u;
};

/**
 * Set-piece verification gate: an invisible box that logs each racer passing it (speed, height above the gate,
 * airborne) and, if that racer wrecks within WatchSeconds, logs the wreck against the gate. Logging is on with
 * -ApexAutoplay or -ApexSetPieceLog; otherwise the probe stays silent (it never touches the car).
 */
UCLASS()
class NEONAPEX_API AApexSetPieceProbe : public AActor
{
	GENERATED_BODY()

public:
	AApexSetPieceProbe();

	void Configure(const FString& InLabel, const FVector& HalfExtent);

	UPROPERTY(EditAnywhere, Category = "Apex|Probe") float WatchSeconds = 10.f;   // long enough to cover a big jump's landing

protected:
	virtual void Tick(float DeltaSeconds) override;

	UFUNCTION()
	void OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	UPROPERTY(VisibleAnywhere, Category = "Apex|Probe") TObjectPtr<UBoxComponent> Trigger;

private:
	struct FWatch
	{
		TWeakObjectPtr<AApexVehicle> Vehicle;
		float Time = -100.f;
		bool bReported = false;
	};
	FWatch Recent[12];
	FString Label;
	int32 Passes = 0;
	bool bLog = false;
};

/**
 * Launch governor at a set-piece jump lip: for HoldSeconds after a car enters the box (it crosses the lip), its climb
 * is clamped to MaxPitchDeg above the horizontal and its spin to MaxSpinDegPerSec. The raycast suspension, compressed
 * by the ramp's curvature at speed, otherwise throws cars off at about twice the ramp angle, so they overfly the
 * landing deck and roll in the air. Invisible; the box is actor-local (X = launch direction).
 */
UCLASS()
class NEONAPEX_API AApexLaunchGovernor : public AActor
{
	GENERATED_BODY()

public:
	AApexLaunchGovernor();

	void Configure(const FString& InLabel, const FVector& HalfExtent, float InMaxPitchDeg, float InHoldSeconds);

	UPROPERTY(EditAnywhere, Category = "Apex|Launch") float MaxSpinDegPerSec = 40.f;

	/** Horizontal speed ceiling for airborne held cars (km/h, 0 = off): keeps the landing inside the runout. */
	UPROPERTY(EditAnywhere, Category = "Apex|Launch") float MaxSpeedKmh = 0.f;

	/** Heading clamp (deg, 0 = off): airborne held cars fly within this angle of the box's X axis, so a car that
	 *  crossed the lip still swerving (dodging, line wander) does not drift off the landing deck over a long flight. */
	UPROPERTY(EditAnywhere, Category = "Apex|Launch") float MaxYawDeg = 0.f;

	int32 GetClampCount() const { return Clamps; }

protected:
	virtual void Tick(float DeltaSeconds) override;

	UFUNCTION()
	void OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	UPROPERTY(VisibleAnywhere, Category = "Apex|Launch") TObjectPtr<UBoxComponent> Trigger;

private:
	struct FHeld
	{
		TWeakObjectPtr<AApexVehicle> Vehicle;
		float Until = 0.f;
		float MaxSeenDeg = 0.f;
		float MaxSeenKmh = 0.f;
		bool bClamped = false;
	};
	TArray<FHeld> Held;
	FString Label;
	float MaxPitchDeg = 12.f;
	float HoldSeconds = 0.4f;
	int32 Clamps = 0;
	bool bLog = false;
};
