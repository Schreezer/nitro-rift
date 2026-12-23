// NITRO RIFT — turning wheels, for racers and traffic.
//
// Speed: every wheel carries its own surface speed (cm/s at the tread). On the road it is the ground speed under that
// tyre plus a slip that the driver causes (wheelspin, locking, drifting) and that decays on its own; in the air it
// spins freely and winds down; after a landing the difference scrubs off. Angle = surface speed / that wheel's radius,
// integrated with the real frame time, so it is the same at any frame rate.
//
// Look: past about 5 km/h a turning wheel is drawn from the art of scripts/bake_wheel_spin.py: the round parts (tyre,
// barrel, lip, hub, disc) as they are, and the spokes as the average a camera sees over one exposure. The amount of blur
// is the angle turned during the exposure, so it grows continuously from the sharp modelled rim to a clean disc and the
// spokes never strobe or appear to run backwards. It does not use motion blur. Calipers are not touched: they stay still
// behind the see-through rim. If the art is missing the modelled wheel simply keeps turning.
//
// Test switches: apex.Wheel.Blur 0 (modelled wheel only), -ApexWheelLog, -ApexWheelTest (ApexWheelTest.cpp).
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "ApexWheelMotion.generated.h"

class UStaticMesh;
class UStaticMeshComponent;
class UMaterialInstanceDynamic;

/** What the car is doing this frame (shared by its wheels). */
struct FApexWheelDrive
{
	float Dt = 0.f;                 // game seconds, unclamped
	float TimeDilation = 1.f;       // the camera's exposure is real time: slow motion shows sharper spokes
	float Throttle = 0.f;           // 0..1
	float Brake = 0.f;              // 0..1
	bool bHandbrake = false;
	bool bPowered = true;           // driver has control (not on the grid, not wrecked)
	bool bWrecked = false;
	bool bDrifting = false;
	float DriftFrac = 0.f;          // slip angle / maximum slip angle, 0..1
	float Nitro = 0.f;              // 0 off, 1 normal, 1.3 perfect, 1.7 shockwave
	float TopSpeedCms = 8000.f;
};

/** Per wheel, per frame. */
struct FApexWheelContact
{
	bool bGrounded = false;
	float GroundSpeed = 0.f;        // cm/s of the road under the tyre along the wheel's rolling direction, + forwards
};

/** One wheel as built by the car. */
struct FApexWheelSetup
{
	UStaticMeshComponent* Modelled = nullptr;       // the detailed wheel; the caller keeps turning its parent
	USceneComponent* StillParent = nullptr;         // moves and steers with the wheel but does not spin (caliper's parent)
	FTransform StillLocal = FTransform::Identity;   // hub in StillParent space (camber, scale)
	bool bRight = false;                            // art is for left wheels: mirror it
	float Radius = 35.f;                            // tyre radius, cm
	bool bDriven = false;
	float SpinSign = 1.f;                           // -1 when the mesh is turned 180 degrees about Z (traffic right side)
	bool bLiteral = false;                          // keep the art's own tyre material (traffic)
};

struct FApexWheelSpin
{
	float Surface = 0.f;            // cm/s at the tread, + forwards
	float Slip = 0.f;               // Surface - ground speed while on the road
	float Omega = 0.f;              // rad/s
	float AngleDeg = 0.f;           // 0..360, forward positive
	float Radius = 35.f;
	float BlurDeg = 0.f;            // angle turned during the exposure
	float RimOpacity = 0.f;
	float LandScrub = 0.f;          // s left of touchdown scrub
	float GroundSpeed = 0.f;
	float LockTime = 0.f;           // s the handbrake has been held in this drift
	float Spokes = 10.f;            // spoke count of the rim (from its material)
	float GhostDeg = 0.f;           // slow spoke pattern shown on the fully swept rim
	bool bGrounded = false;
	bool bDriven = false;
	bool bSwapped = false;          // the modelled wheel is hidden, the spinning art is shown
	float SpinSign = 1.f;
};

/** The baked spinning-wheel art for instanced wheels that always turn (side traffic). */
namespace ApexWheelArt
{
	/** Round parts of this wheel (null if not baked); OutRim is the swept rim that goes over them. */
	UStaticMesh* Load(const UStaticMesh* Wheel, UStaticMesh*& OutRim);
	void ShowFullySwept(UStaticMeshComponent* Rim);
}

/** Front wheel angle towards its target: quick, never a snap (a flick into a drift swings the wheels ~50 degrees). */
NEONAPEX_API float ApexWheelSteer(float CurrentDeg, float TargetDeg, float Dt);

UCLASS()
class NEONAPEX_API UApexWheelMotionComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UApexWheelMotionComponent();

	/** Removes every wheel (call before the car's visuals are rebuilt). */
	void ClearWheels();
	/** Adds a wheel in wheel order and returns its index. Modelled may be null (placeholder wheel: motion only). */
	int32 AddWheel(const FApexWheelSetup& Setup);
	/** Moves the still parts of a wheel (hub in StillParent space), e.g. a wreck's pushed-back axle. */
	void SetStillTransform(int32 i, const FTransform& Hub);
	/** Next update starts at ground speed (spawn, respawn, teleport). */
	void Snap() { bSnap = true; }
	/** Night tracks: the swept rims pick up the city like the modelled ones (scalar NightEnv). */
	void SetNight(float Amount);
	/** Showroom: wheels at rest, modelled rims shown. */
	void Rest();

	void Update(const FApexWheelDrive& Drive, const FApexWheelContact* Contacts, int32 NumContacts);

	int32 Num() const { return Wheels.Num(); }
	const FApexWheelSpin& Get(int32 i) const { return Wheels[i]; }
	/** Turn angle in degrees, + forwards. */
	float GetAngleDeg(int32 i) const { return Wheels.IsValidIndex(i) ? Wheels[i].AngleDeg : 0.f; }
	/** Tread speed minus road speed over the road speed: +0.3 = 30 % wheelspin, -1 = locked. 0 in the air. */
	float GetSlipRatio(int32 i) const;
	/** The tread is sliding hard enough on the road to smoke, mark and squeal (launch, lock-up, landing). */
	bool IsSlipping(int32 i) const;
	bool HasSpinArt(int32 i) const { return RimMeshes.IsValidIndex(i) && RimMeshes[i] != nullptr; }

	// Test runs: game-thread time spent in Update.
	static bool bMeasureCost;
	static double CostSeconds;
	static int64 CostCalls;

private:
	void StepSpin(FApexWheelSpin& W, const FApexWheelDrive& D, const FApexWheelContact& C) const;
	void ApplyVisual(int32 i, const FApexWheelDrive& D);
	UMaterialInstanceDynamic* MakeRimMaterial(const FString& Art, const UStaticMeshComponent* Modelled);

	TArray<FApexWheelSpin> Wheels;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> ModelledMeshes;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> BaseMeshes;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> RimMeshes;
	UPROPERTY() TMap<FName, TObjectPtr<UMaterialInstanceDynamic>> RimMIDs;   // by art name (front / rear)

	bool bSnap = true;
	float FrameTime = 1.f / 60.f;   // smoothed game frame time
	float NitroPunch = 0.f;         // 1 when nitro lights, fades
	float PrevNitro = 0.f;
};
