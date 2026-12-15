#include "ApexTrackPieces.h"
#include "ApexVehicle.h"
#include "ApexCatalog.h"
#include "ApexTypes.h"
#include "Components/BoxComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	/** Trigger boxes only care about race cars (object type PhysicsBody via the ApexVehicle profile) and pawns. */
	void SetupVehicleTrigger(UBoxComponent* Box)
	{
		Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Box->SetCollisionObjectType(ECC_WorldDynamic);
		Box->SetCollisionResponseToAllChannels(ECR_Ignore);
		Box->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Overlap);
		Box->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
		Box->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Overlap);
		Box->SetGenerateOverlapEvents(true);
		Box->SetCanEverAffectNavigation(false);
		Box->bHiddenInGame = true;
	}

	template <int32 N, typename TEntry>
	bool CheckAndStampCooldown(TEntry (&Recent)[N], AActor* Actor, float Now, float Cooldown)
	{
		int32 Oldest = 0;
		for (int32 i = 0; i < N; ++i)
		{
			if (Recent[i].Actor.Get() == Actor)
			{
				if (Now - Recent[i].Time < Cooldown)
				{
					return false;
				}
				Recent[i].Time = Now;
				return true;
			}
			if (Recent[i].Time < Recent[Oldest].Time)
			{
				Oldest = i;
			}
		}
		Recent[Oldest].Actor = Actor;
		Recent[Oldest].Time = Now;
		return true;
	}
}

// =================================================================================================== boost pad

AApexBoostPad::AApexBoostPad()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = 1.f / 30.f;

	Trigger = CreateDefaultSubobject<UBoxComponent>(TEXT("Trigger"));
	Trigger->SetBoxExtent(FVector(450.f, 250.f, 150.f));
	SetupVehicleTrigger(Trigger);
	RootComponent = Trigger;

	VisualRoot = CreateDefaultSubobject<USceneComponent>(TEXT("VisualRoot"));
	VisualRoot->SetupAttachment(Trigger);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(ApexConst::CubeMesh);
	CubeMesh = CubeFinder.Succeeded() ? CubeFinder.Object : nullptr;
}

void AApexBoostPad::Configure(float InWidth, float InLength, const FLinearColor& InColor, const FLinearColor& InBaseColor, float InGlowStrength)
{
	GlowColor = InColor;
	GlowStrength = InGlowStrength;
	const float HalfW = FMath::Max(InWidth, 200.f) * 0.5f;
	const float HalfL = FMath::Max(InLength, 300.f) * 0.5f;

	// Tall enough to catch a car bouncing over it, but it starts at the road surface.
	Trigger->SetBoxExtent(FVector(HalfL, HalfW, 160.f));
	VisualRoot->SetRelativeLocation(FVector(0.f, 0.f, -160.f));
	Trigger->OnComponentBeginOverlap.RemoveDynamic(this, &AApexBoostPad::OnOverlap);
	Trigger->OnComponentBeginOverlap.AddDynamic(this, &AApexBoostPad::OnOverlap);

	for (UStaticMeshComponent* C : ChevronParts)
	{
		if (C) { C->DestroyComponent(); }
	}
	ChevronParts.Reset();
	ChevronMIDs.Reset();
	if (BasePlate) { BasePlate->DestroyComponent(); BasePlate = nullptr; }

	UStaticMesh* Cube = CubeMesh ? CubeMesh.Get() : ApexAssets::LoadMesh(ApexConst::CubeMesh);
	if (!Cube)
	{
		return;
	}

	auto MakePart = [this, Cube](const FVector& Loc, const FRotator& Rot, const FVector& SizeCm, UMaterialInterface* Mat) -> UStaticMeshComponent*
	{
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
		C->SetStaticMesh(Cube);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetGenerateOverlapEvents(false);
		C->SetCastShadow(false);
		C->SetCanEverAffectNavigation(false);
		C->SetupAttachment(VisualRoot);
		C->SetRelativeLocation(Loc);
		C->SetRelativeRotation(Rot);
		C->SetRelativeScale3D(SizeCm / 100.f);
		C->SetMaterial(0, Mat);
		C->RegisterComponent();
		AddInstanceComponent(C);
		return C;
	};

	// Dark glossy base plate, a hair above the road so it never z-fights.
	BasePlate = MakePart(FVector(0.f, 0.f, 2.f), FRotator::ZeroRotator, FVector(HalfL * 2.f, HalfW * 2.f, 2.f),
		ApexAssets::MakePaint(this, InBaseColor, 0.2f, 0.08f));

	// Three chevrons pointing down the road; each pair of bars shares one MID so they can pulse in sequence.
	const float ArmBack = HalfL * 0.22f;
	const float ArmSpread = HalfW * 0.78f;
	const float BarLen = FMath::Sqrt(FMath::Square(2.f * ArmBack) + FMath::Square(ArmSpread));
	const float BarYaw = FMath::RadiansToDegrees(FMath::Atan2(ArmSpread, 2.f * ArmBack));
	const float BarThick = FMath::Clamp(HalfW * 0.16f, 28.f, 60.f);
	for (int32 k = 0; k < 3; ++k)
	{
		UMaterialInstanceDynamic* MID = ApexAssets::MakeGlow(this, GlowColor, GlowStrength);
		ChevronMIDs.Add(MID);
		const float X = (k - 1) * HalfL * 0.62f;
		// Left arm runs from the back-left corner up to the tip; right arm mirrors it.
		ChevronParts.Add(MakePart(FVector(X, -ArmSpread * 0.5f, 4.f), FRotator(0.f, BarYaw, 0.f), FVector(BarLen, BarThick, 3.f), MID));
		ChevronParts.Add(MakePart(FVector(X, ArmSpread * 0.5f, 4.f), FRotator(0.f, -BarYaw, 0.f), FVector(BarLen, BarThick, 3.f), MID));
	}
}

void AApexBoostPad::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (ChevronMIDs.Num() == 0 || !WasRecentlyRendered(0.25f))
	{
		return;
	}
	Phase = FMath::Fmod(Phase + DeltaSeconds * 1.8f, 1.f);
	FlashTimer = FMath::Max(0.f, FlashTimer - DeltaSeconds);
	const float Flash = FlashTimer > 0.f ? 1.f + 2.5f * (FlashTimer / 0.35f) : 1.f;
	for (int32 k = 0; k < ChevronMIDs.Num(); ++k)
	{
		// A bright band sweeps back-to-front: chevron 0 (rear) lights first.
		float Local = FMath::Fmod(Phase - k / 3.f + 1.f, 1.f);
		const float Pulse = FMath::Exp(-FMath::Square((Local - 0.15f) * 5.f));
		if (UMaterialInstanceDynamic* MID = ChevronMIDs[k])
		{
			MID->SetScalarParameterValue(ApexConst::ParamEmissive, GlowStrength * (0.35f + 1.4f * Pulse) * Flash);
		}
	}
}

void AApexBoostPad::OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult)
{
	AApexVehicle* Vehicle = Cast<AApexVehicle>(OtherActor);
	if (!Vehicle || Vehicle->IsWrecked())
	{
		return;
	}
	const UWorld* World = GetWorld();
	const float Now = World ? World->GetTimeSeconds() : 0.f;
	if (!CheckAndStampCooldown(Recent, Vehicle, Now, PerCarCooldown))
	{
		return;
	}
	Vehicle->ApplyBoostPad(ExtraSpeedKmh, BoostSeconds);
	Vehicle->AddNitro(NitroBonus);
	FlashTimer = 0.35f;
}

// =================================================================================================== ramp trigger

AApexRampTrigger::AApexRampTrigger()
{
	PrimaryActorTick.bCanEverTick = false;
	Trigger = CreateDefaultSubobject<UBoxComponent>(TEXT("Trigger"));
	Trigger->SetBoxExtent(FVector(300.f, 450.f, 350.f));
	SetupVehicleTrigger(Trigger);
	RootComponent = Trigger;
}

void AApexRampTrigger::Configure(const FVector& HalfExtent, float InRollSign, float InLipHeightCm, float InExitPitchDeg, float InNaturalRollDeg, float InNaturalRollRateDeg)
{
	Trigger->SetBoxExtent(HalfExtent);
	RollSign = InRollSign >= 0.f ? 1.f : -1.f;
	LipHeight = InLipHeightCm;
	ExitPitchDeg = InExitPitchDeg;
	NaturalRollDeg = InNaturalRollDeg;
	NaturalRollRateDeg = InNaturalRollRateDeg;
	Trigger->OnComponentBeginOverlap.RemoveDynamic(this, &AApexRampTrigger::OnOverlap);
	Trigger->OnComponentBeginOverlap.AddDynamic(this, &AApexRampTrigger::OnOverlap);
}

void AApexRampTrigger::OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult)
{
	AApexVehicle* Vehicle = Cast<AApexVehicle>(OtherActor);
	UWorld* World = GetWorld();
	if (!Vehicle || !World || Vehicle->IsWrecked())
	{
		return;
	}
	const FVector Fwd = GetActorForwardVector().GetSafeNormal2D();
	const FVector Vel = Vehicle->GetVelocity();
	const float Along = FVector::DotProduct(Vel, Fwd);
	if (Along * ApexConst::CmsToKmh < MinSpeedKmh)
	{
		return; // too slow, or going the wrong way: no free spin
	}
	if (!CheckAndStampCooldown(Recent, Vehicle, World->GetTimeSeconds(), 2.5f))
	{
		return;
	}

	// Predict the hang time from the launch: vz from the lip pitch (or the real vertical speed if larger),
	// then t = (vz + sqrt(vz^2 + 2 g h)) / g to fall back to road level from the lip height h.
	const float G = FMath::Max(FMath::Abs(World->GetGravityZ()), 100.f);
	const float Speed = Vel.Size();
	const float Vz = FMath::Max((float)Vel.Z, Speed * FMath::Sin(FMath::DegreesToRadians(ExitPitchDeg)));
	const float AirTime = (Vz + FMath::Sqrt(Vz * Vz + 2.f * G * FMath::Max(LipHeight, 0.f))) / G;

	// Finish the roll with ~15% of the flight to spare so the car lands upright and the vehicle auto-levels it.
	const float RollNeeded = FMath::Max(360.f - NaturalRollDeg, 90.f);
	const float Assist = FMath::Clamp(RollNeeded / FMath::Max(AirTime * 0.85f, 0.4f) - NaturalRollRateDeg, MinAssistDegPerSec, MaxAssistDegPerSec);

	// World-space angular velocity about the travel direction. +Forward lifts the right side (v = w x r).
	// CONTRACT-REQUEST: the contract does not say which space AddAirSpin uses; ApexVehicle.h documents world-space
	// deg/s added to the body, which is what this passes (roll about the 2D travel direction).
	Vehicle->AddAirSpin(Fwd * (Assist * RollSign));
}

// =================================================================================================== checkpoint

AApexCheckpoint::AApexCheckpoint()
{
	PrimaryActorTick.bCanEverTick = false;
	Trigger = CreateDefaultSubobject<UBoxComponent>(TEXT("Trigger"));
	Trigger->SetBoxExtent(FVector(100.f, 1200.f, 600.f));
	SetupVehicleTrigger(Trigger);
	RootComponent = Trigger;
}

void AApexCheckpoint::Configure(int32 InIndex, float InDistance, const FVector& HalfExtent)
{
	Index = InIndex;
	TrackDistance = InDistance;
	Trigger->SetBoxExtent(HalfExtent);
	Trigger->OnComponentBeginOverlap.RemoveDynamic(this, &AApexCheckpoint::OnOverlap);
	Trigger->OnComponentBeginOverlap.AddDynamic(this, &AApexCheckpoint::OnOverlap);
}

void AApexCheckpoint::OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult)
{
	if (AApexVehicle* Vehicle = Cast<AApexVehicle>(OtherActor))
	{
		OnPassed.Broadcast(this, Vehicle);
	}
}

// =================================================================================================== respawn zone

AApexRespawnZone::AApexRespawnZone()
{
	PrimaryActorTick.bCanEverTick = false;
	Trigger = CreateDefaultSubobject<UBoxComponent>(TEXT("Trigger"));
	Trigger->SetBoxExtent(FVector(3000.f, 2000.f, 2000.f));
	SetupVehicleTrigger(Trigger);
	RootComponent = Trigger;
}

void AApexRespawnZone::Configure(const FVector& HalfExtent)
{
	Trigger->SetBoxExtent(HalfExtent);
	Trigger->OnComponentBeginOverlap.RemoveDynamic(this, &AApexRespawnZone::OnOverlap);
	Trigger->OnComponentBeginOverlap.AddDynamic(this, &AApexRespawnZone::OnOverlap);
}

void AApexRespawnZone::OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult)
{
	AApexVehicle* Vehicle = Cast<AApexVehicle>(OtherActor);
	if (Vehicle && !Vehicle->IsWrecked())
	{
		Vehicle->RequestRespawn();
	}
}
