// NITRO RIFT - what a car does to the road under it (lane: cars).
//
//  - ApexCarGround: one projected DBuffer decal per car (M_Apex_CarGround, apex_vfx_materials.py) that draws the soft
//    ambient shadow under the body, darker contact patches under the four tyres, the underglow as a rim around a dark
//    core, and the tail-light glow as a soft streak behind the car. It follows the ground plane, fades and softens with
//    the car's height above the road, and works the same on day / night and wet / dry roads (it also kills the wet
//    road's mirror under the car, which is what made the cars look like they hovered).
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
	float BeamReach = 3400.f;                     // cm ahead of the nose where the pool ends: the car in front blocks the rest
	bool bVisible = true;
};

/** The decal component + its MID + last written values (so unchanged parameters cost nothing). */
USTRUCT()
struct FApexCarGroundDecal
{
	GENERATED_BODY()

	UPROPERTY(Transient) TObjectPtr<UDecalComponent> Decal = nullptr;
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
	float LastHeight = -1.f, LastGlow = -1.f, LastTail = -1.f, LastGrow = 0.f;
	FVector4f LastContact = FVector4f(-1.f, -1.f, -1.f, -1.f);
	FLinearColor LastColor = FLinearColor(-1.f, -1.f, -1.f);
	bool bShown = true;

	void UpdateBeam(const FApexCarGroundState& S, const FVector& N, const FVector& Fwd);
	float LastBeam = -1.f, LastReach = -1.f;
	bool bBeamShown = true, bBeamTried = false;
};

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
