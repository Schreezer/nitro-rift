// NITRO RIFT - what a car does to the road under it (lane: cars).
//
//  - ApexCarGround: one flat box per car (M_Apex_CarContact, apex_life_materials.py) drawn over the lit road: the dark the body
//    and the four tyres leave, the car's mirror image in a wet road with the lamps' streaks in it, and the underglow along the
//    sills. It follows the ground plane and turns wide, soft and pale as the car rises. It is drawn after the lights: the
//    DBuffer decal it replaces only blackened the asphalt's colour, so every lamp pool, headlight beam and street reflection
//    shone through it and cars parked in the light hovered.
//  - ApexGroundLog: -ApexGroundLog measures, for every racer and traffic car, the distance between the lowest point of
//    the RENDERED tyre mesh and the RENDERED road triangles (not just the collision trace), and prints percentiles per
//    speed band and state every 15 s and at the end.
#pragma once

#include "CoreMinimal.h"
#include "ApexCarGround.generated.h"

class AActor;
class UDecalComponent;
class UMaterialInstanceDynamic;
class UPrimitiveComponent;
class USceneComponent;
class UStaticMeshComponent;

/** Footprint of a car on the road, cm, car space (X forward, origin = car centre used for the decal). */
struct FApexCarFootprint
{
	float HalfLength = 225.f;
	float HalfWidth = 95.f;
	float FrontAxleX = 135.f;
	float RearAxleX = -135.f;
	float FrontTrackY = 82.f;     // tyre centre line, absolute
	float RearTrackY = 82.f;
	float TyreHalfWidth = 13.f;
	float CentreX = 0.f;          // body centre relative to the actor origin
	float BodyHeight = 115.f;     // above the road, for the mirror image
	float LampY = 0.f;            // tail lamps: middle of one side's lamp, absolute; 0 = a guess from the width
	float LampHalfY = 9.f;
	float LampZ = 74.f;
};

/** Per-frame inputs of the ground decal. */
struct FApexCarGroundState
{
	FVector GroundPoint = FVector::ZeroVector;    // on the road, under the car centre
	FVector GroundNormal = FVector::UpVector;
	FVector Forward = FVector::ForwardVector;
	float HeightCm = 0.f;                         // tyres above the road
	FVector4f TyreContact = FVector4f(1.f, 1.f, 1.f, 1.f);   // FL FR RL RR, 1 = touching
	FLinearColor Glow = FLinearColor::Black;      // underglow colour
	float GlowStrength = 0.f;                     // 0 = no underglow
	float TailStrength = 0.f;                     // 0 = no tail-light streak
	float BeamStrength = 0.f;                     // headlight pool on the road ahead (player, night); 0 = none
	float ViewDistance = 800.f;                   // camera to car: the lamps' streaks get longer with it
	float BeamReach = 3400.f;                     // cm ahead of the nose where the pool ends: the car in front blocks the rest
	bool bVisible = true;
};

/** The decal component + its MID + last written values (so unchanged parameters cost nothing). */
USTRUCT()
struct FApexCarGroundDecal
{
	GENERATED_BODY()

	UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> Decal = nullptr;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> MID = nullptr;
	UPROPERTY(Transient) TObjectPtr<UDecalComponent> Beam = nullptr;      // M_Apex_HeadlightPool, made when first lit
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> BeamMID = nullptr;

	/** Create on Owner (no-op without the authored material). bPlayer sorts it over the others. */
	void Create(AActor* Owner, const FApexCarFootprint& InFootprint, bool bPlayer);
	void Destroy();
	void Update(const FApexCarGroundState& S);
	bool IsValidDecal() const { return Decal != nullptr; }

private:
	FApexCarFootprint Footprint;
	float LastHeight = -1.f, LastGlow = -1.f, LastTail = -1.f, LastGrow = -1.f, LastRear = -1.f;
	FVector4f LastContact = FVector4f(-1.f, -1.f, -1.f, -1.f);
	FLinearColor LastColor = FLinearColor(-1.f, -1.f, -1.f);
	FVector BoxHalf = FVector(100.0), BoxOffset = FVector::ZeroVector;
	bool bShown = true;

	void UpdateBeam(const FApexCarGroundState& S, const FVector& N, const FVector& Fwd);
	/** A car left out of the picture because it covers the lens (AApexVehicle::HideLensBlockers) still threw its shadow: a black slab
	 *  beside the player with no car to it. Its shadow goes and comes with it. */
	void FollowLens();
	TArray<TWeakObjectPtr<UPrimitiveComponent>> ShadowOff;
	bool bLeftOut = false;
	float LastBeam = -1.f, LastReach = -1.f;
	bool bBeamShown = true, bBeamTried = false;
};

namespace ApexCarStance
{
	/** How far below the actor's origin the lowest tyre point is drawn right now, cm along the car's own up axis; Fallback without wheels.
	 *  Not from Bounds: the box round a wheel that stopped at 45 degrees is 41% too big, and posed cars stood 10 cm in the air. */
	float TyreBottom(const AActor* Car, float Fallback);
}

namespace ApexGroundLog
{
	/** -ApexGroundLog on the command line. */
	bool IsOn();

	struct FCarSample
	{
		const AActor* Car = nullptr;
		const TCHAR* Kind = TEXT("ai");           // player / ai / traffic
		bool bOldStance = false;
		float SpeedKmh = 0.f;
		bool bNitro = false, bBraking = false, bLanding = false, bDrifting = false;
		bool bGrounded = false;                   // the simulation says this car is on the road (3+ wheels)
		float BodyLift = 0.f;
		float ShellClearance = 0.f;               // lowest corner of the floor above the road plane, cm
		int32 NumClampedLow = 0, NumClampedHigh = 0;  // wheels held at the arch limits this frame
		FString Track;
	};

	/** One wheel: Tyre = the rendered wheel mesh (axle = the mesh's Y axis; Z for the traffic cars' engine cylinders).
	 *  Call after the final transforms. */
	void SampleWheel(const FCarSample& Car, int32 Wheel, const UStaticMeshComponent* Tyre, bool bWheelGrounded, bool bAxleZ = false);
	void SampleCar(const FCarSample& Car);
	/** Print and reset. */
	void Flush(const UObject* WorldContext, bool bForce);
}

/** -ApexCarAB: GPU cost of the car dressing, measured by switching it on / off / on every nine frames and comparing the best
 *  frame of each phase. Works on a busy machine, where three-second slots only measure the other programs. */
namespace ApexCarAB
{
	bool IsOn();
	void Tick(float RaceSeconds);
	/** -ApexTranslucentDump: every 8 s, the visible translucent components within 9 m of the player car. */
	void DumpTranslucent(const AActor* Car);
}
