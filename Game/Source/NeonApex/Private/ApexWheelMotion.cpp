// NITRO RIFT — turning wheels. See ApexWheelMotion.h.
#include "ApexWheelMotion.h"

#include "ApexCatalog.h"
#include "ApexTypes.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInstanceDynamic.h"

namespace ApexWheel
{
	TAutoConsoleVariable<int32> CVarBlur(TEXT("apex.Wheel.Blur"), 1, TEXT("1: turning wheels show the baked spinning rim. 0: modelled wheel only (strobes at speed)."));
	TAutoConsoleVariable<float> CVarExposure(TEXT("apex.Wheel.Exposure"), 1.f / 45.f, TEXT("Seconds of turning averaged into the spinning rim (width at half height of a triangular exposure)."));

	// The blur has to have wiped the spokes out by the time they move half a spoke gap per frame (from there on the eye
	// reads them as turning backwards). 1.33 frames of triangular exposure leaves under 20 % contrast at that point and
	// none at a full gap, so below 60 fps the exposure stretches with the frame time.
	constexpr float ExposureFrames = 1.33f;

	// Degrees of blur over which the spinning rim fades in on top of the modelled spokes, and where the two swap.
	constexpr float FadeFrom = 2.5f, FadeTo = 5.f, SwapIn = 5.4f, SwapOut = 5.f;

	constexpr float LaunchSpin = 900.f;        // cm/s of wheelspin at full throttle from rest (cubed: feathering grips)
	constexpr float LaunchSpinEnd = 1500.f;    // cm/s of road speed where it has gone
	constexpr float NitroSpin = 0.05f;         // share of road speed the driven tyres overrun under nitro
	constexpr float NitroPunchSpin = 0.16f;    // on top, when it lights
	constexpr float DriftSpin = 0.12f, DriftSpinAngle = 0.22f;
	constexpr float BrakeSlipFront = 0.22f, BrakeSlipRear = 0.3f;
	constexpr float SlipRate = 9.f, LockRate = 20.f, LandRate = 13.f;   // 1/s
	constexpr float SkidSpeed = 380.f, SkidRatio = 0.19f;

	float Blend(float Rate, float Dt) { return 1.f - FMath::Exp(-Rate * Dt); }

	/** "/Game/.../SM_Vanta_WheelRearR.SM_Vanta_WheelRearR" -> "Vanta_WheelRear" (right wheels share the left art). */
	FString ArtName(const UStaticMesh* Mesh)
	{
		FString N = Mesh ? Mesh->GetName() : FString();
		N.RemoveFromStart(TEXT("SM_"));
		if (N.Len() > 1 && N[N.Len() - 1] == TEXT('R')) // case-sensitive: "WheelRear" ends in 'r'
		{
			N.LeftChopInline(1);
		}
		return N;
	}

	UStaticMesh* LoadArt(const FString& Name)
	{
		return LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("/Game/NeonApex/Wheels/%s.%s"), *Name, *Name), nullptr, LOAD_NoWarn | LOAD_Quiet);
	}

	UMaterialInterface* LoadMat(const FString& Name)
	{
		return LoadObject<UMaterialInterface>(nullptr, *FString::Printf(TEXT("/Game/NeonApex/Wheels/%s.%s"), *Name, *Name), nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
}

UStaticMesh* ApexWheelArt::Load(const UStaticMesh* Wheel, UStaticMesh*& OutRim)
{
	const FString Art = ApexWheel::ArtName(Wheel);
	OutRim = ApexWheel::LoadArt(FString::Printf(TEXT("SM_%s_Rim"), *Art));
	return OutRim ? ApexWheel::LoadArt(FString::Printf(TEXT("SM_%s_Base"), *Art)) : nullptr;
}

void ApexWheelArt::ShowFullySwept(UStaticMeshComponent* Rim)
{
	Rim->SetCustomPrimitiveDataFloat(0, 1.f);
	Rim->SetCustomPrimitiveDataFloat(1, 7.f);
	Rim->SetCustomPrimitiveDataFloat(2, 0.f);
	Rim->SetCustomPrimitiveDataFloat(3, 1.f);
	Rim->SetCustomPrimitiveDataFloat(4, 0.f);
}

float ApexWheelSteer(float CurrentDeg, float TargetDeg, float Dt)
{
	const float Step = (TargetDeg - CurrentDeg) * ApexWheel::Blend(14.f, Dt);
	return CurrentDeg + FMath::Clamp(Step, -240.f * Dt, 240.f * Dt);
}

bool UApexWheelMotionComponent::bMeasureCost = false;
double UApexWheelMotionComponent::CostSeconds = 0.0;
int64 UApexWheelMotionComponent::CostCalls = 0;

UApexWheelMotionComponent::UApexWheelMotionComponent()
{
	PrimaryComponentTick.bCanEverTick = false; // the car calls Update
}

// ------------------------------------------------------------------------------------------------ building

void UApexWheelMotionComponent::ClearWheels()
{
	for (TArray<TObjectPtr<UStaticMeshComponent>>* Set : { &BaseMeshes, &RimMeshes })
	{
		for (UStaticMeshComponent* C : *Set)
		{
			if (C)
			{
				C->DestroyComponent();
			}
		}
		Set->Reset();
	}
	for (UStaticMeshComponent* C : ModelledMeshes)
	{
		if (C)
		{
			C->SetHiddenInGame(false); // traffic keeps these for its next body
		}
	}
	ModelledMeshes.Reset();
	RimMIDs.Reset();
	Wheels.Reset();
	bSnap = true;
}

UMaterialInstanceDynamic* UApexWheelMotionComponent::MakeRimMaterial(const FString& Art, const UStaticMeshComponent* Modelled)
{
	if (const TObjectPtr<UMaterialInstanceDynamic>* Found = RimMIDs.Find(FName(*Art)))
	{
		return Found->Get();
	}
	UMaterialInterface* Parent = ApexWheel::LoadMat(TEXT("MI_WheelBlur_") + Art);
	UMaterialInstanceDynamic* MID = Parent ? UMaterialInstanceDynamic::Create(Parent, this) : nullptr;
	if (MID)
	{
		// The rim's own finish: whatever the modelled wheel is wearing right now (car paint variants change the accent).
		static const TCHAR* Slots[3][2] = { { TEXT("M_Rim"), TEXT("Rim") }, { TEXT("M_PaintAccent"), TEXT("Accent") }, { TEXT("M_Chrome"), TEXT("Chrome") } };
		for (const auto& S : Slots)
		{
			const int32 Slot = Modelled->GetMaterialIndex(FName(S[0]));
			const UMaterialInterface* M = Slot != INDEX_NONE ? Modelled->GetMaterial(Slot) : nullptr;
			if (!M)
			{
				continue;
			}
			FLinearColor Color;
			float Value = 0.f;
			// Car paint calls its colour "BaseColor", every other master "Color".
			if (M->GetVectorParameterValue(FHashedMaterialParameterInfo(FName(TEXT("BaseColor"))), Color)
				|| M->GetVectorParameterValue(FHashedMaterialParameterInfo(ApexConst::ParamColor), Color))
			{
				MID->SetVectorParameterValue(FName(*FString::Printf(TEXT("%sColor"), S[1])), Color);
			}
			if (M->GetScalarParameterValue(FHashedMaterialParameterInfo(ApexConst::ParamMetallic), Value))
			{
				MID->SetScalarParameterValue(FName(*FString::Printf(TEXT("%sMetallic"), S[1])), Value);
			}
			if (M->GetScalarParameterValue(FHashedMaterialParameterInfo(ApexConst::ParamRoughness), Value))
			{
				MID->SetScalarParameterValue(FName(*FString::Printf(TEXT("%sRoughness"), S[1])), Value);
			}
		}
	}
	RimMIDs.Add(FName(*Art), MID);
	return MID;
}

int32 UApexWheelMotionComponent::AddWheel(const FApexWheelSetup& Setup)
{
	FApexWheelSpin W;
	W.Radius = FMath::Max(Setup.Radius, 5.f);
	W.bDriven = Setup.bDriven;
	W.SpinSign = Setup.SpinSign;
	const int32 Index = Wheels.Add(W);
	ModelledMeshes.Add(Setup.Modelled);
	BaseMeshes.Add(nullptr);
	RimMeshes.Add(nullptr);

	AActor* Owner = GetOwner();
	if (!Owner || !Setup.Modelled || !Setup.StillParent || !Setup.Modelled->GetStaticMesh())
	{
		return Index;
	}
	const FString Art = ApexWheel::ArtName(Setup.Modelled->GetStaticMesh());
	UStaticMesh* Base = ApexWheel::LoadArt(FString::Printf(TEXT("SM_%s_Base"), *Art));
	UStaticMesh* Rim = ApexWheel::LoadArt(FString::Printf(TEXT("SM_%s_Rim"), *Art));
	UMaterialInstanceDynamic* RimMID = Base && Rim ? MakeRimMaterial(Art, Setup.Modelled) : nullptr;
	if (!RimMID)
	{
		static TSet<FString> Told;
		if (!Told.Contains(Art))
		{
			Told.Add(Art);
			UE_LOG(LogApex, Warning, TEXT("ApexWheel: no spinning art for '%s' (run apex_wheel_materials.py); its modelled rim will strobe at speed"), *Art);
		}
		return Index;
	}

	FTransform Local = Setup.StillLocal;
	if (Setup.bRight)
	{
		Local.SetScale3D(Local.GetScale3D() * FVector(1.f, -1.f, 1.f));
	}
	auto Make = [&](UStaticMesh* Mesh, bool bShadow)
	{
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(Owner);
		C->SetStaticMesh(Mesh);
		C->SetMobility(EComponentMobility::Movable);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetGenerateOverlapEvents(false);
		C->SetCanEverAffectNavigation(false);
		C->bReceivesDecals = false;
		C->CastShadow = bShadow;
		C->SetHiddenInGame(true); // hidden, not invisible: the ghost flash owns the visibility flag
		C->SetupAttachment(Setup.StillParent);
		C->SetRelativeTransform(Local);
		C->RegisterComponent();
		return C;
	};
	UStaticMeshComponent* BaseC = Make(Base, true);
	const TArray<FName> Names = BaseC->GetMaterialSlotNames();
	static const FName Tire(TEXT("M_Tire"));
	for (int32 i = 0; i < Names.Num(); ++i)
	{
		if (Names[i] == Tire && !Setup.bLiteral)
		{
			if (UMaterialInterface* Swept = ApexWheel::LoadMat(TEXT("MI_TireSpin")))
			{
				BaseC->SetMaterial(i, Swept);
				continue;
			}
		}
		const int32 Slot = Setup.Modelled->GetMaterialIndex(Names[i]);
		if (Slot != INDEX_NONE)
		{
			BaseC->SetMaterial(i, Setup.Modelled->GetMaterial(Slot)); // shared, so the brake disc still glows
		}
	}
	UStaticMeshComponent* RimC = Make(Rim, false);
	RimC->SetMaterial(0, RimMID);
	RimC->SetTranslucentSortPriority(-4); // under tyre smoke, nitro and window glass, which sit in front of it
	RimC->SetCustomPrimitiveDataFloat(0, 0.f);
	RimC->SetCustomPrimitiveDataFloat(1, 0.f);
	RimC->SetCustomPrimitiveDataFloat(2, 0.f);
	RimMID->GetScalarParameterValue(FHashedMaterialParameterInfo(FName(TEXT("Spokes"))), Wheels[Index].Spokes);
	BaseMeshes[Index] = BaseC;
	RimMeshes[Index] = RimC;
	return Index;
}

void UApexWheelMotionComponent::SetStillTransform(int32 i, const FTransform& Hub)
{
	for (TArray<TObjectPtr<UStaticMeshComponent>>* Set : { &BaseMeshes, &RimMeshes })
	{
		if (Set->IsValidIndex(i) && (*Set)[i])
		{
			(*Set)[i]->SetRelativeLocationAndRotation(Hub.GetLocation(), Hub.GetRotation());
		}
	}
}

void UApexWheelMotionComponent::SetNight(float Amount)
{
	for (const TPair<FName, TObjectPtr<UMaterialInstanceDynamic>>& It : RimMIDs)
	{
		if (It.Value)
		{
			It.Value->SetScalarParameterValue(FName(TEXT("NightEnv")), Amount);
		}
	}
}

void UApexWheelMotionComponent::Rest()
{
	FApexWheelDrive D;
	D.bPowered = false;
	for (int32 i = 0; i < Wheels.Num(); ++i)
	{
		FApexWheelSpin& W = Wheels[i];
		W.Surface = W.Slip = W.Omega = W.BlurDeg = W.LandScrub = 0.f;
		ApplyVisual(i, D);
	}
	bSnap = true;
}

// ------------------------------------------------------------------------------------------------ motion

void UApexWheelMotionComponent::StepSpin(FApexWheelSpin& W, const FApexWheelDrive& D, const FApexWheelContact& C) const
{
	using namespace ApexWheel;
	const float Dt = D.Dt;
	const float V = C.GroundSpeed;
	const float AbsV = FMath::Abs(V);
	const float Dir = V < 0.f ? -1.f : 1.f;

	if (!C.bGrounded)
	{
		// Free wheel. The engine still drives the rear axle: it revs up under throttle and nothing holds it back.
		if (D.bWrecked || !D.bPowered)
		{
			W.Surface *= FMath::Exp(-(D.bWrecked ? 0.9f : 0.35f) * Dt);
		}
		else if (W.bDriven && D.bHandbrake)
		{
			W.Surface *= FMath::Exp(-10.f * Dt);
		}
		else if (D.Brake > 0.5f)
		{
			W.Surface *= FMath::Exp(-5.f * D.Brake * Dt);
		}
		else if (W.bDriven && FMath::Max(D.Throttle, D.Nitro) > 0.05f)
		{
			const float Rev = FMath::Min(FMath::Max(AbsV, FMath::Abs(W.Surface) * 0.98f) + 1500.f, D.TopSpeedCms * 1.25f) * FMath::Min(1.f, FMath::Max(D.Throttle, D.Nitro));
			W.Surface += (FMath::Max(Rev, W.Surface) - W.Surface) * Blend(1.8f, Dt);
		}
		else
		{
			W.Surface *= FMath::Exp(-0.22f * Dt);
		}
		W.Slip = 0.f;
		W.LandScrub = 0.f;
		W.LockTime = 0.f;
		return;
	}

	if (!W.bGrounded)
	{
		// Touchdown: the difference to the road becomes slip and scrubs off.
		W.Slip = W.Surface - V;
		W.LandScrub = 0.35f;
	}
	W.LandScrub = FMath::Max(0.f, W.LandScrub - Dt);

	float Target = 0.f;     // slip the driver is asking for, cm/s
	float Rate = W.LandScrub > 0.f ? LandRate : SlipRate;
	if (D.bPowered && !D.bWrecked)
	{
		const float Drive = FMath::Max(D.Throttle, FMath::Min(D.Nitro, 1.f));
		const bool bReversing = V < 50.f && D.Brake > 0.1f && D.Throttle < 0.1f;
		if (W.bDriven)
		{
			if (Drive > 0.05f && V > -150.f)
			{
				Target += LaunchSpin * Drive * Drive * Drive * FMath::Max(0.f, 1.f - AbsV / LaunchSpinEnd);
			}
			if (bReversing)
			{
				Target -= 300.f * D.Brake * FMath::Max(0.f, 1.f - AbsV / 700.f);
			}
			if (D.Nitro > 0.f)
			{
				Target += FMath::Max(V, 0.f) * (NitroSpin * D.Nitro + NitroPunchSpin * NitroPunch);
			}
			if (D.bDrifting)
			{
				Target += AbsV * (DriftSpin + DriftSpinAngle * D.DriftFrac) * FMath::Max(0.35f, Drive);
			}
		}
		// Brakes: the tread runs slower than the road. The handbrake locks the rear axle; held into a drift it only bites
		// for the moment that throws the tail out, then the throttle takes over.
		if (D.Brake > 0.05f && V > 100.f && !D.bDrifting)
		{
			const float Bite = D.Brake * D.Brake * (W.bDriven ? BrakeSlipRear : BrakeSlipFront);
			Target = FMath::Min(Target, 0.f) - V * Bite;
			Rate = 14.f;
		}
		if (D.bHandbrake && W.bDriven && AbsV > 30.f)
		{
			W.LockTime += Dt;
			if (!D.bDrifting || W.LockTime < 0.28f)
			{
				Target = -V;
				Rate = LockRate;
			}
			else if (Drive < 0.1f)
			{
				Target = -0.45f * V;
			}
		}
		else
		{
			W.LockTime = 0.f;
		}
	}
	W.Slip += (Target - W.Slip) * Blend(Rate, Dt);
	if (FMath::Abs(W.Slip) < 0.5f && Target == 0.f)
	{
		W.Slip = 0.f;
	}
	W.Surface = V + W.Slip;
	// Braking and locking never turn the wheel against the direction of travel.
	if (Target * Dir < 0.f && W.LandScrub <= 0.f && W.Surface * Dir < 0.f)
	{
		W.Surface = 0.f;
		W.Slip = -V;
	}
	if (AbsV < 3.f && FMath::Abs(W.Slip) < 3.f)
	{
		W.Surface = 0.f; // parked: no creep from solver jitter
	}
}

void UApexWheelMotionComponent::Update(const FApexWheelDrive& Drive, const FApexWheelContact* Contacts, int32 NumContacts)
{
	const int32 N = FMath::Min(Wheels.Num(), NumContacts);
	if (N <= 0 || Drive.Dt <= 0.f)
	{
		return;
	}
	const double T0 = bMeasureCost ? FPlatformTime::Seconds() : 0.0;
	if (Drive.Nitro > 0.f && PrevNitro <= 0.f)
	{
		NitroPunch = 1.f;
	}
	PrevNitro = Drive.Nitro;
	NitroPunch *= FMath::Exp(-2.6f * Drive.Dt);
	// Hitches do not stretch the exposure: only the steady frame time counts.
	FrameTime += (FMath::Clamp(Drive.Dt / FMath::Max(Drive.TimeDilation, 0.01f), 1.f / 240.f, 1.f / 20.f) - FrameTime) * ApexWheel::Blend(6.f, Drive.Dt / FMath::Max(Drive.TimeDilation, 0.01f));

	for (int32 i = 0; i < N; ++i)
	{
		FApexWheelSpin& W = Wheels[i];
		const float Before = W.Surface;
		if (bSnap)
		{
			W.Surface = Contacts[i].GroundSpeed;
			W.Slip = W.LandScrub = W.LockTime = 0.f;
			W.bGrounded = true;
			W.GroundSpeed = Contacts[i].GroundSpeed;
		}
		StepSpin(W, Drive, Contacts[i]);
		W.bGrounded = Contacts[i].bGrounded;
		W.GroundSpeed = Contacts[i].GroundSpeed;
		W.Omega = W.Surface / W.Radius;
		// Mean of the speeds at both ends of the frame: the angle covered does not depend on the frame rate.
		const float Mean = bSnap ? W.Surface : 0.5f * (Before + W.Surface);
		W.AngleDeg = FMath::Fmod(W.AngleDeg + FMath::RadiansToDegrees(Mean / W.Radius) * Drive.Dt, 360.f);
		if (W.AngleDeg < 0.f)
		{
			W.AngleDeg += 360.f;
		}
		ApplyVisual(i, Drive);
	}
	bSnap = false;
	if (bMeasureCost)
	{
		CostSeconds += FPlatformTime::Seconds() - T0;
		++CostCalls;
	}
}

void UApexWheelMotionComponent::ApplyVisual(int32 i, const FApexWheelDrive& D)
{
	using namespace ApexWheel;
	FApexWheelSpin& W = Wheels[i];
	const float Exposure = FMath::Max(CVarExposure.GetValueOnGameThread(), ExposureFrames * FrameTime) * D.TimeDilation;
	W.BlurDeg = FMath::Abs(FMath::RadiansToDegrees(W.Omega)) * Exposure;

	UStaticMeshComponent* Rim = RimMeshes[i];
	UStaticMeshComponent* Base = BaseMeshes[i];
	UStaticMeshComponent* Modelled = ModelledMeshes[i];
	if (!Rim || !Base || !Modelled)
	{
		return;
	}
	const bool bOn = CVarBlur.GetValueOnGameThread() != 0;
	const float Opacity = bOn ? FMath::SmoothStep(FadeFrom, FadeTo, W.BlurDeg) : 0.f;
	W.bSwapped = bOn && W.BlurDeg > (W.bSwapped ? SwapOut : SwapIn);

	if (Rim->bHiddenInGame != (Opacity <= 0.f))
	{
		Rim->SetHiddenInGame(Opacity <= 0.f);
	}
	if (Base->bHiddenInGame == W.bSwapped)
	{
		Base->SetHiddenInGame(!W.bSwapped);
		Modelled->SetHiddenInGame(W.bSwapped);
	}
	if (Opacity <= 0.f)
	{
		W.RimOpacity = 0.f;
		return;
	}
	// Band of the baked exposure: 0..6 = 1.5 x 2^n degrees, 7 = all the way round.
	const float Level = W.BlurDeg <= 96.f ? FMath::Max(0.f, FMath::Log2(W.BlurDeg / 1.5f)) : FMath::Min(7.f, 6.f + (W.BlurDeg - 96.f) / 100.f);
	if (W.RimOpacity != Opacity)
	{
		W.RimOpacity = Opacity;
		Rim->SetCustomPrimitiveDataFloat(0, Opacity);
	}
	Rim->SetCustomPrimitiveDataFloat(1, Level);
	Rim->SetCustomPrimitiveDataFloat(2, W.SpinSign * W.AngleDeg / 360.f);

	// Past one spoke gap of blur the rim is an even disc and nothing shows that it turns. A faint spoke pattern keeps
	// moving on it, in step with the wheel while the eye can follow and then no faster than 0.16 gaps per 60 Hz frame,
	// so it always reads as rolling the right way.
	const float Gap = 360.f / FMath::Max(W.Spokes, 3.f);
	const float Limit = 0.16f * Gap * 60.f;
	const float Sweep = FMath::SmoothStep(Gap, 2.f * Gap, W.BlurDeg);
	W.GhostDeg = Sweep <= 0.f ? W.AngleDeg : FMath::Fmod(W.GhostDeg + FMath::Clamp(FMath::RadiansToDegrees(W.Omega), -Limit, Limit) * D.Dt + 360.f, 360.f);
	Rim->SetCustomPrimitiveDataFloat(3, Sweep);
	Rim->SetCustomPrimitiveDataFloat(4, W.SpinSign * W.GhostDeg / 360.f);
}

float UApexWheelMotionComponent::GetSlipRatio(int32 i) const
{
	if (!Wheels.IsValidIndex(i) || !Wheels[i].bGrounded)
	{
		return 0.f;
	}
	return Wheels[i].Slip / FMath::Max(FMath::Abs(Wheels[i].GroundSpeed), 100.f);
}

bool UApexWheelMotionComponent::IsSlipping(int32 i) const
{
	return Wheels.IsValidIndex(i) && Wheels[i].bGrounded && FMath::Abs(Wheels[i].Slip) > ApexWheel::SkidSpeed
		&& FMath::Abs(GetSlipRatio(i)) > ApexWheel::SkidRatio;
}
