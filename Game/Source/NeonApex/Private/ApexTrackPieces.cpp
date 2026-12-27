#include "ApexTrackPieces.h"
#include "ApexAirControl.h"
#include "ApexVehicle.h"
#include "ApexCatalog.h"
#include "ApexTypes.h"
#include "ApexAssetRegistry.h"
#include "ApexSfx.h"
#include "Components/BoxComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Math/RandomStream.h"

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

	PlateMID = nullptr;
	static const TCHAR* const PadMaterial = TEXT("/Game/NeonApex/Materials/World/M_Apex_BoostPad.M_Apex_BoostPad");
	if (ApexAssets::HasAuthoredMaterial(PadMaterial))
	{
		// One plate: rubber deck in a steel frame, the arrows are LEDs drawn and animated by the material. The dark gloss paint this
		// replaces mirrored the whole sky.
		PlateMID = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(PadMaterial), this);
		PlateMID->SetScalarParameterValue(TEXT("LengthCm"), HalfL * 2.f);
		PlateMID->SetScalarParameterValue(TEXT("WidthCm"), HalfW * 2.f);
		PlateMID->SetVectorParameterValue(ApexConst::ParamColor, GlowColor);
		PlateMID->SetScalarParameterValue(ApexConst::ParamEmissive, GlowStrength);
		BasePlate = MakePart(FVector(0.f, 0.f, 1.5f), FRotator::ZeroRotator, FVector(HalfL * 2.f, HalfW * 2.f, 3.f), PlateMID);
		return;
	}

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
	if (PlateMID)
	{
		// The arrows run in the material; only the flash of a car crossing is sent.
		if (FlashTimer > 0.f)
		{
			FlashTimer = FMath::Max(0.f, FlashTimer - DeltaSeconds);
			PlateMID->SetScalarParameterValue(TEXT("FlashAmount"), FlashTimer / 0.35f);
		}
		return;
	}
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
	if (MinExitSpeedKmh > 0.f || MaxExitSpeedKmh > 0.f)
	{
		// Speed window for jumps: top a slow car (AI recovering, a respawn) up to the floor, trim a nitro-boosted
		// one down to the cap so it lands where the set piece has deck.
		UBoxComponent* CarBody = Vehicle->GetBody();
		const FVector Fwd = GetActorForwardVector().GetSafeNormal2D();
		const float AlongCms = (float)FVector::DotProduct(Vehicle->GetVelocity(), Fwd);
		const float FloorCms = MinExitSpeedKmh * ApexConst::KmhToCms;
		const float CapCms = MaxExitSpeedKmh > 0.f ? FMath::Max(MaxExitSpeedKmh * ApexConst::KmhToCms, FloorCms) : 0.f;
		if (CarBody && CarBody->IsSimulatingPhysics() && AlongCms > 0.f)
		{
			if (AlongCms < FloorCms)
			{
				CarBody->AddImpulse(Fwd * (FloorCms - AlongCms), NAME_None, true);
			}
			else if (CapCms > 0.f && AlongCms > CapCms)
			{
				CarBody->AddImpulse(Fwd * (CapCms - AlongCms), NAME_None, true);
			}
		}
	}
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
	// The box touches a car's flank long before the car is on the ramp: only one whose middle left over the lip itself counts,
	// at least as high as the lip is there (the lip leans by the twist), not one driving past beside it or underneath.
	const FVector At = GetActorTransform().InverseTransformPositionNoScale(Vehicle->GetActorLocation());
	const float HalfW = (float)Trigger->GetUnscaledBoxExtent().Y;
	const float LipHere = LipHeight + (float)At.Y * RollSign * FMath::Tan(FMath::DegreesToRadians(NaturalRollDeg));
	if (FMath::Abs((float)At.Y) > HalfW || (float)At.Z + LipHeight + 120.f < FMath::Max(LipHere, 0.f) - 60.f)
	{
		return;
	}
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
	// The new air controller carries this initial spin instead of chasing a
	// guaranteed full turn in flight. Size the lip impulse for shell damping.
	const float SpinTime = Vehicle->UsesLegacyAirControl() ? FMath::Max(AirTime * 0.85f, 0.4f) : ApexAir::EffectiveSpinTime(AirTime);
	const float Assist = FMath::Clamp(RollNeeded / SpinTime - NaturalRollRateDeg, MinAssistDegPerSec, MaxAssistDegPerSec);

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

// =================================================================================================== smash billboard

AApexSmashBillboard::AApexSmashBillboard()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;
	Trigger = CreateDefaultSubobject<UBoxComponent>(TEXT("Trigger"));
	Trigger->SetupAttachment(Root);
	SetupVehicleTrigger(Trigger);
}

void AApexSmashBillboard::Configure(UStaticMesh* PanelMesh, const FTransform& PanelLocal, const TArray<UStaticMesh*>& ShardMeshes,
	const TArray<FTransform>& ShardLocal, FName Group, const FVector& TriggerCenter, const FVector& TriggerHalfExtent)
{
	UApexAssetRegistry* Registry = UApexAssetRegistry::Get(this);
	auto MakeComp = [this, Registry, Group](UStaticMesh* Mesh, const FTransform& Local, bool bShadow) -> UStaticMeshComponent*
	{
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this, MakeUniqueObjectName(this, UStaticMeshComponent::StaticClass(), FName(TEXT("SmashPart"))));
		C->SetMobility(EComponentMobility::Movable);
		C->SetStaticMesh(Mesh);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetGenerateOverlapEvents(false);
		C->SetCanEverAffectNavigation(false);
		C->SetCastShadow(bShadow);
		C->bAffectDistanceFieldLighting = false;
		C->SetupAttachment(Root);
		C->SetRelativeTransform(Local);
		C->RegisterComponent();
		AddInstanceComponent(C);
		if (Registry)
		{
			Registry->ApplySlotMaterials(C, Group);
		}
		return C;
	};

	if (PanelMesh)
	{
		Panel = MakeComp(PanelMesh, PanelLocal, true);
	}
	const int32 N = FMath::Min(ShardMeshes.Num(), ShardLocal.Num());
	Shards.Reset();
	State.SetNum(N);
	for (int32 i = 0; i < N; ++i)
	{
		UStaticMeshComponent* C = ShardMeshes[i] ? MakeComp(ShardMeshes[i], ShardLocal[i], false) : nullptr;
		if (C)
		{
			C->SetVisibility(false);
		}
		Shards.Add(C);
		State[i].Rest = ShardLocal[i];
		State[i].Scale = ShardLocal[i].GetScale3D();
		State[i].Centre = ShardMeshes[i] ? FVector(ShardMeshes[i]->GetBoundingBox().GetCenter()) : FVector::ZeroVector;
	}
	Trigger->SetRelativeLocation(TriggerCenter);
	Trigger->SetBoxExtent(TriggerHalfExtent);
	Trigger->OnComponentBeginOverlap.RemoveDynamic(this, &AApexSmashBillboard::OnOverlap);
	Trigger->OnComponentBeginOverlap.AddDynamic(this, &AApexSmashBillboard::OnOverlap);
}

void AApexSmashBillboard::OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult)
{
	AApexVehicle* Vehicle = Cast<AApexVehicle>(OtherActor);
	if (!Vehicle || Vehicle->IsWrecked() || DownTime >= 0.f)
	{
		return;
	}
	Smash(Vehicle);
}

void AApexSmashBillboard::Smash(AApexVehicle* Vehicle)
{
	const FTransform AX = GetActorTransform();
	const FVector Vel = Vehicle->GetVelocity();
	const FVector Vn = Vel.GetSafeNormal();
	const FVector HitP = Vehicle->GetActorLocation();
	FRandomStream Rng(int32(Seed + 7919u * (uint32)SmashCount));
	for (int32 i = 0; i < State.Num(); ++i)
	{
		FShardState& S = State[i];
		const FTransform W = S.Rest * AX;
		S.Pos = W.TransformPosition(S.Centre);   // the shard's centre, not its mesh pivot (the panel's base)
		S.Rot = W.GetRotation();
		FVector Off = S.Pos - HitP;
		const float Dist = (float)Off.Size();
		Off -= Vn * FVector::DotProduct(Off, Vn);
		const FVector Out = Off.GetSafeNormal();
		// Shards near the impact take most of the car's speed, the rim mostly falls out of the frame.
		const float Near = FMath::Clamp(1.f - Dist / 1400.f, 0.12f, 1.f);
		S.Vel = Vel * (Near * Rng.FRandRange(0.45f, 0.85f)) + Out * Rng.FRandRange(250.f, 1100.f) * (0.4f + Near)
			+ FVector::UpVector * Rng.FRandRange(150.f, 650.f);
		S.Spin = Rng.GetUnitVector() * Rng.FRandRange(2.f, 9.f);
		if (UStaticMeshComponent* C = Shards[i])
		{
			C->SetVisibility(true);
		}
	}
	if (Panel)
	{
		Panel->SetVisibility(false);
	}
	BurstTime = 0.f;
	DownTime = 0.f;
	++SmashCount;
	SetActorTickEnabled(true);
	Vehicle->AddNitro(NitroBonus);
	ApexSfx::Play(this, EApexSfx::Crash, HitP, 1.2f);
	UE_LOG(LogApex, Log, TEXT("ApexSmashBillboard: smash %d by '%s' at %.0f km/h, %d shards"), SmashCount, *Vehicle->RacerName.ToString(),
		Vehicle->GetSpeedKmh(), State.Num());
}

void AApexSmashBillboard::Restore()
{
	for (int32 i = 0; i < Shards.Num(); ++i)
	{
		if (UStaticMeshComponent* C = Shards[i])
		{
			C->SetVisibility(false);
			C->SetRelativeTransform(State[i].Rest);
		}
	}
	if (Panel)
	{
		if (!Panel->IsVisible() && SmashCount > 0)
		{
			UE_LOG(LogApex, Log, TEXT("ApexSmashBillboard: panel restored after smash %d"), SmashCount);
		}
		Panel->SetVisibility(true);
	}
	BurstTime = -1.f;
	DownTime = -1.f;
}

void AApexSmashBillboard::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const float Dt = FMath::Min(DeltaSeconds, 0.05f);
	if (BurstTime >= 0.f)
	{
		BurstTime += Dt;
		const UWorld* World = GetWorld();
		const float G = World ? World->GetGravityZ() : -980.f;
		const FVector Origin = GetActorLocation();
		const FVector AxisX = GetActorForwardVector();
		const float Drag = FMath::Max(0.f, 1.f - 0.25f * Dt);
		for (int32 i = 0; i < State.Num(); ++i)
		{
			FShardState& S = State[i];
			S.Vel.Z += G * Dt;
			S.Vel *= Drag;
			S.Pos += S.Vel * Dt;
			const float FloorZ = (float)Origin.Z + 15.f + FloorSlope * (float)FVector::DotProduct(S.Pos - Origin, AxisX);
			if (S.Pos.Z < FloorZ)
			{
				S.Pos.Z = FloorZ;
				S.Vel.Z = FMath::Abs(S.Vel.Z) * 0.25f;
				S.Vel.X *= 0.6f;
				S.Vel.Y *= 0.6f;
				S.Spin *= 0.5f;
			}
			const float Rate = (float)S.Spin.Size();
			if (Rate > 1.e-3f)
			{
				S.Rot = FQuat(S.Spin / Rate, Rate * Dt) * S.Rot;
			}
			if (UStaticMeshComponent* C = Shards[i])
			{
				C->SetWorldTransform(FTransform(S.Rot, S.Pos - S.Rot.RotateVector(S.Scale * S.Centre), S.Scale));
			}
		}
		if (BurstTime > BurstSeconds)
		{
			for (UStaticMeshComponent* C : Shards)
			{
				if (C)
				{
					C->SetVisibility(false);
				}
			}
			BurstTime = -1.f;
		}
	}
	if (DownTime >= 0.f)
	{
		DownTime += Dt;
		if (DownTime > ResetSeconds && BurstTime < 0.f)
		{
			Restore();
		}
	}
	if (BurstTime < 0.f && DownTime < 0.f)
	{
		SetActorTickEnabled(false);
	}
}

// =================================================================================================== set-piece probe

AApexSetPieceProbe::AApexSetPieceProbe()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	PrimaryActorTick.TickInterval = 0.25f;
	Trigger = CreateDefaultSubobject<UBoxComponent>(TEXT("Trigger"));
	Trigger->SetBoxExtent(FVector(200.f, 800.f, 600.f));
	SetupVehicleTrigger(Trigger);
	RootComponent = Trigger;
}

void AApexSetPieceProbe::Configure(const FString& InLabel, const FVector& HalfExtent)
{
	Label = InLabel;
	Trigger->SetBoxExtent(HalfExtent);
	const TCHAR* Cmd = FCommandLine::Get();
	bLog = FParse::Param(Cmd, TEXT("ApexAutoplay")) || FParse::Param(Cmd, TEXT("ApexSetPieceLog"));
	Trigger->OnComponentBeginOverlap.RemoveDynamic(this, &AApexSetPieceProbe::OnOverlap);
	if (bLog)
	{
		Trigger->OnComponentBeginOverlap.AddDynamic(this, &AApexSetPieceProbe::OnOverlap);
		SetActorTickEnabled(true);
	}
}

void AApexSetPieceProbe::OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult)
{
	AApexVehicle* Vehicle = Cast<AApexVehicle>(OtherActor);
	const UWorld* World = GetWorld();
	if (!Vehicle || !World)
	{
		return;
	}
	const float Now = World->GetTimeSeconds();
	int32 Slot = 0;
	const int32 NumSlots = (int32)UE_ARRAY_COUNT(Recent);
	for (int32 i = 0; i < NumSlots; ++i)
	{
		if (Recent[i].Vehicle.Get() == Vehicle)
		{
			if (Now - Recent[i].Time < 2.f)
			{
				return;
			}
			Slot = i;
			break;
		}
		if (Recent[i].Time < Recent[Slot].Time)
		{
			Slot = i;
		}
	}
	Recent[Slot].Vehicle = Vehicle;
	Recent[Slot].Time = Now;
	Recent[Slot].bReported = Vehicle->IsWrecked();
	++Passes;
	UE_LOG(LogApex, Log, TEXT("ApexSetPieceProbe: %s pass %d car '%s'%s %.0f km/h dz %.0f cm air %d wrecked %d"), *Label, Passes,
		*Vehicle->RacerName.ToString(), Vehicle->IsPlayerCar() ? TEXT(" (player)") : TEXT(""), Vehicle->GetSpeedKmh(),
		Vehicle->GetActorLocation().Z - GetActorLocation().Z, Vehicle->IsAirborne() ? 1 : 0, Vehicle->IsWrecked() ? 1 : 0);
}

void AApexSetPieceProbe::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	const float Now = World->GetTimeSeconds();
	for (FWatch& W : Recent)
	{
		AApexVehicle* V = W.Vehicle.Get();
		if (!V || W.bReported || Now - W.Time > WatchSeconds)
		{
			continue;
		}
		if (V->IsWrecked())
		{
			W.bReported = true;
			UE_LOG(LogApex, Warning, TEXT("ApexSetPieceProbe: %s WRECK car '%s'%s %.1f s after the gate"), *Label, *V->RacerName.ToString(),
				V->IsPlayerCar() ? TEXT(" (player)") : TEXT(""), Now - W.Time);
		}
	}
}

// =================================================================================================== launch governor

AApexLaunchGovernor::AApexLaunchGovernor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	PrimaryActorTick.TickGroup = TG_PostPhysics;
	Trigger = CreateDefaultSubobject<UBoxComponent>(TEXT("Trigger"));
	Trigger->SetBoxExtent(FVector(400.f, 800.f, 300.f));
	SetupVehicleTrigger(Trigger);
	RootComponent = Trigger;
}

void AApexLaunchGovernor::Configure(const FString& InLabel, const FVector& HalfExtent, float InMaxPitchDeg, float InHoldSeconds)
{
	Label = InLabel;
	MaxPitchDeg = FMath::Clamp(InMaxPitchDeg, 0.f, 60.f);
	HoldSeconds = FMath::Max(InHoldSeconds, 0.05f);
	Trigger->SetBoxExtent(HalfExtent);
	const TCHAR* Cmd = FCommandLine::Get();
	bLog = FParse::Param(Cmd, TEXT("ApexAutoplay")) || FParse::Param(Cmd, TEXT("ApexSetPieceLog"));
	Trigger->OnComponentBeginOverlap.RemoveDynamic(this, &AApexLaunchGovernor::OnOverlap);
	Trigger->OnComponentBeginOverlap.AddDynamic(this, &AApexLaunchGovernor::OnOverlap);
}

void AApexLaunchGovernor::OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult)
{
	AApexVehicle* Vehicle = Cast<AApexVehicle>(OtherActor);
	const UWorld* World = GetWorld();
	if (!Vehicle || !World || Vehicle->IsWrecked())
	{
		return;
	}
	const float Now = World->GetTimeSeconds();
	for (FHeld& H : Held)
	{
		if (H.Vehicle.Get() == Vehicle)
		{
			H.Until = Now + HoldSeconds;
			return;
		}
	}
	FHeld H;
	H.Vehicle = Vehicle;
	H.Until = Now + HoldSeconds;
	Held.Add(H);
	SetActorTickEnabled(true);
}

void AApexLaunchGovernor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const UWorld* World = GetWorld();
	const float Now = World ? World->GetTimeSeconds() : 0.f;
	const float TanMax = FMath::Tan(FMath::DegreesToRadians(MaxPitchDeg));
	for (int32 i = Held.Num() - 1; i >= 0; --i)
	{
		FHeld& H = Held[i];
		AApexVehicle* V = H.Vehicle.Get();
		UBoxComponent* Body = V ? V->GetBody() : nullptr;
		if (!V || !Body || V->IsWrecked() || Now > H.Until)
		{
			if (V && H.bClamped && bLog)
			{
				UE_LOG(LogApex, Log, TEXT("ApexLaunchGovernor: %s clamped '%s' climb %.1f -> %.1f deg, speed %.0f -> %.0f km/h"), *Label, *V->RacerName.ToString(),
					H.MaxSeenDeg, FMath::Min(H.MaxSeenDeg, MaxPitchDeg), H.MaxSeenKmh, MaxSpeedKmh > 0.f ? FMath::Min(H.MaxSeenKmh, MaxSpeedKmh) : H.MaxSeenKmh);
			}
			Held.RemoveAtSwap(i);
			continue;
		}
		if (!Body->IsSimulatingPhysics() || !V->IsAirborne())
		{
			continue;   // still on the ramp: the suspension decides; the clamp starts once the car is off it
		}
		FVector Vel = Body->GetPhysicsLinearVelocity();
		float Horiz = (float)Vel.Size2D();
		H.MaxSeenDeg = FMath::Max(H.MaxSeenDeg, FMath::RadiansToDegrees(FMath::Atan2((float)Vel.Z, FMath::Max(Horiz, 1.f))));
		H.MaxSeenKmh = FMath::Max(H.MaxSeenKmh, Horiz * 0.036f);
		bool bChanged = false;
		const float MaxHoriz = MaxSpeedKmh / 0.036f;
		if (MaxSpeedKmh > 0.f && Horiz > MaxHoriz)
		{
			Vel.X *= MaxHoriz / Horiz;
			Vel.Y *= MaxHoriz / Horiz;
			Horiz = MaxHoriz;
			bChanged = true;
		}
		if (MaxYawDeg > 0.f && Horiz > 100.f)
		{
			// Heading clamp about the launch axis (horizontal speed kept).
			const FVector Axis = GetActorForwardVector().GetSafeNormal2D();
			const FVector Dir(Vel.X / Horiz, Vel.Y / Horiz, 0.f);
			const float Cos = (float)FVector::DotProduct(Dir, Axis);
			const float MaxRad = FMath::DegreesToRadians(MaxYawDeg);
			if (Cos < FMath::Cos(MaxRad))
			{
				const float Side = (float)FVector::CrossProduct(Axis, Dir).Z >= 0.f ? 1.f : -1.f;
				const FVector Left(-Axis.Y, Axis.X, 0.f);   // +90 deg about Z
				const FVector NewDir = Axis * FMath::Cos(MaxRad) + Left * (Side * FMath::Sin(MaxRad));
				Vel.X = NewDir.X * Horiz;
				Vel.Y = NewDir.Y * Horiz;
				bChanged = true;
			}
		}
		const float MaxVz = Horiz * TanMax;
		if (Vel.Z > MaxVz)
		{
			Vel.Z = MaxVz;
			bChanged = true;
		}
		if (bChanged)
		{
			Body->SetPhysicsLinearVelocity(Vel);
			if (!H.bClamped)
			{
				H.bClamped = true;
				++Clamps;
			}
		}
		const FVector W = Body->GetPhysicsAngularVelocityInDegrees();
		const float Spin = (float)W.Size();
		if (Spin > MaxSpinDegPerSec)
		{
			Body->SetPhysicsAngularVelocityInDegrees(W * (MaxSpinDegPerSec / Spin));
		}
	}
	if (Held.Num() == 0)
	{
		SetActorTickEnabled(false);
	}
}
