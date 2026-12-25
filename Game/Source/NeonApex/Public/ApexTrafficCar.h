// NEON APEX — civilian traffic car (system 4: race). Kinematic while cruising, a physics wreck once smashed.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ApexCarGround.h"
#include "ApexTrafficCar.generated.h"

class UBoxComponent;
class UStaticMeshComponent;
class UStaticMesh;
class UMaterialInstanceDynamic;
class UPrimitiveComponent;
class AApexTrack;
class AApexTrafficManager;

UENUM(BlueprintType)
enum class EApexTrafficVariant : uint8
{
	Sedan,
	Van,
	Truck,
};

UCLASS()
class NEONAPEX_API AApexTrafficCar : public AActor
{
	GENERATED_BODY()
public:
	AApexTrafficCar();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaSeconds) override;
	/** Kinematic velocity while cruising (so near-miss relative speed works), physics velocity once smashed. */
	virtual FVector GetVelocity() const override;

	/** One-time hookup by the manager (or by anything spawning a lone traffic car). */
	void InitTraffic(AApexTrafficManager* InManager, AApexTrack* InTrack);
	/** Change body style and paint. Allocation-free after the first call. */
	void Configure(EApexTrafficVariant InVariant, const FLinearColor& Paint);
	/** Activate (or re-activate) at a main-spline distance, lane offset (cm, right +) and cruise speed. */
	void PlaceOnTrack(float Distance, float LaneOffset, float CruiseKmh);
	/** Park out of the world: hidden, no collision, no tick. */
	void Deactivate();
	/** The number plate this car carries (0..31, M_Apex_Traffic): a new one every time it is dressed, so neighbours differ. */
	int32 PlateCell = 0;

	/** Takedown: switch to simulated physics, launch with Impulse (velocity change, cm/s) plus lift and spin, despawn after 4 s. */
	UFUNCTION(BlueprintCallable, Category = "Traffic") void Smash(AActor* By, FVector Impulse);
	/** Same as Smash with an impulse derived from the instigator's velocity (mirrors AApexVehicle::Wreck). */
	UFUNCTION(BlueprintCallable, Category = "Traffic") void Wreck(AActor* InstigatorActor);

	/** Slow contact with a racer: give way instead of being an immovable block. Push = horizontal, away from the racer; Dv in cm/s. */
	void Shove(const class AApexVehicle* By, const FVector& Push, float Dv);

	/** True once smashed (or launched off a ramp), and also while parked in the pool: i.e. "not a valid
	 *  near-miss / takedown target". Use IsActiveTraffic() to tell parked from wrecked. */
	UFUNCTION(BlueprintCallable, Category = "Traffic") bool IsSmashed() const { return bSmashed || !bActive; }
	UFUNCTION(BlueprintCallable, Category = "Traffic") FVector GetTrafficVelocity() const { return GetVelocity(); }
	bool IsActiveTraffic() const { return bActive; }
	bool WantsRecycle() const { return bWantsRecycle; }
	bool HasEverBeenPlaced() const { return bEverPlaced; }
	EApexTrafficVariant GetVariant() const { return Variant; }
	FVector GetHalfExtent() const { return HalfExtent; }

	float GetTrackDistance() const { return Distance; }
	float GetLateralOffset() const { return Lateral; }
	float GetTargetLane() const { return TargetLane; }
	float GetCurrentSpeedCms() const { return CurrentSpeed; }
	float GetCruiseSpeedCms() const { return CruiseSpeed; }
	bool IsChangingLane() const { return !FMath::IsNearlyEqual(Lateral, TargetLane, 5.f); }

	/** Manager-driven traffic behaviour. */
	void SetTargetLane(float Lane) { TargetLane = Lane; }
	void SetSpeedLimitCms(float Limit) { SpeedLimit = Limit; }
	/** A racer sat on our bumper for a moment (AApexTrafficManager): foot down until it is past or gone. */
	void Press(float Seconds) { Pressed = FMath::Clamp(Pressed + Seconds, 0.f, 4.f); }
	bool IsHurrying() const { return Pressed > 1.f; }

	/** km/h of closing speed needed to smash this car from a hit (trucks are tougher). */
	UPROPERTY(EditAnywhere, Category = "Traffic") float SmashClosingKmh = 30.f;
	UPROPERTY(EditAnywhere, Category = "Traffic") float DespawnDelay = 7.f;

	UPROPERTY(VisibleAnywhere, Category = "Traffic") TObjectPtr<UBoxComponent> Body;

protected:
	UFUNCTION() void OnBodyHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit);

private:
	UStaticMeshComponent* MakePart(const TCHAR* Name, UStaticMesh* Mesh);
	void EnsureMaterials();
	void ApplyLayout();
	void SetLightsOn(bool bOn);
	void RestoreCollision();
	FTransform ComputeTrackTransform() const;
	/** Imported body + wheels (assets-src props, the same kit the side traffic uses). False = keep the engine-cube car. */
	bool ApplyImportedLook(const FLinearColor& Paint);
	/** Wreckage: weight, low tumbling, and racers that plough into it. */
	void TickWreck(float Dt);
	void SetImportedWrecked(bool bWrecked);
	void PlaceWheels(float Dt);
	void UpdateGround();

	UPROPERTY() TObjectPtr<UStaticMeshComponent> Chassis;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> Cabin;     // greenhouse (sedan) / window band (van) / cab (truck)
	UPROPERTY() TObjectPtr<UStaticMeshComponent> Glass;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> Cargo;     // truck box only
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> Wheels;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> TailLightL;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> TailLightR;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> HeadLightL;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> HeadLightR;

	UPROPERTY() TObjectPtr<UStaticMeshComponent> ImportBody;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> ImportWheels;
	UPROPERTY() TObjectPtr<UStaticMesh> ImportMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> ImportWreckMesh;
	UPROPERTY() FApexCarGroundDecal GroundDecal;
	FVector ImportHubs[4] = { FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector };
	FVector WreckHubs[4] = { FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector };
	float ImportWheelRadius = 33.f;
	bool bImported = false;
	bool bNight = true;
	FName ImportName;
	UPROPERTY() TObjectPtr<class UApexWheelMotionComponent> WheelMotion;
	FQuat WheelHubRot[4] = { FQuat::Identity, FQuat::Identity, FQuat::Identity, FQuat::Identity };

	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> PaintMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> CargoMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> GlassMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> TyreMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> TailMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> HeadMID;

	UPROPERTY() TObjectPtr<AApexTrack> Track;
	TWeakObjectPtr<AApexTrafficManager> Manager;

	EApexTrafficVariant Variant = EApexTrafficVariant::Sedan;
	FVector HalfExtent = FVector(225.f, 93.f, 73.f);
	float MassKg = 1300.f;

	bool bActive = false;
	bool bSmashed = false;
	bool bWantsRecycle = false;
	bool bHasLastLocation = false;
	bool bEverPlaced = false;

	float Distance = 0.f;       // main-spline distance, [0, lap)
	float Lateral = 0.f;        // current lateral offset
	float TargetLane = 0.f;
	float CruiseSpeed = 3000.f; // cm/s
	float CurrentSpeed = 3000.f;
	float SpeedLimit = 1.e6f;
	float Pressed = 0.f;       // seconds
	float DespawnTimer = 0.f;
	float ShoveTimer = 0.f;     // > 0: speed and lane are the shove's, not the driver's
	float ShoveSpeed = 0.f;     // cm/s along the lane
	float ShoveLateral = 0.f;   // cm/s across it, fades
	float JumpCheckTimer = 0.f;
	float ToRamp = 1.e6f;       // cm to the next stretch traffic stays off (run-ups, ramps, landings)
	float WreckTime = 0.f;
	float KickCooldown = 0.f;
	UPROPERTY() TObjectPtr<class UPhysicalMaterial> WreckMat;
	FVector KinematicVelocity = FVector::ZeroVector;
	FVector LastLocation = FVector::ZeroVector;
};
