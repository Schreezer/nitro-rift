#include "ApexAIDriverComponent.h"
#include "ApexVehicle.h"
#include "ApexTrack.h"
#include "ApexRaceGameMode.h"
#include "ApexTrafficManager.h"
#include "ApexTrafficCar.h"

#include "Components/BoxComponent.h"
#include "Components/SplineComponent.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
	constexpr float BigSpeed = 100000.f;
}

UApexAIDriverComponent::UApexAIDriverComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
	bAutoActivate = true;
}

void UApexAIDriverComponent::SetPersonality(float InSkill, float InAggression, float InPersonalOffset)
{
	Skill = FMath::Clamp(InSkill, 0.8f, 1.1f);
	Aggression = FMath::Clamp(InAggression, 0.f, 1.f);
	PersonalOffset = InPersonalOffset;
}

void UApexAIDriverComponent::SetAutopilot(bool bInAutopilot)
{
	bAutopilot = bInAutopilot;
	if (bAutopilot)
	{
		bAllowTakedowns = false;
		bRubberBand = false;
		bAllowShortcuts = false;
		SpeedCapKmh = 0.f;
		TopSpeedMult = 1.f;
		if (AApexVehicle* V = Cast<AApexVehicle>(GetOwner()))
		{
			V->SetTopSpeedMultiplier(1.f);
		}
	}
}

void UApexAIDriverComponent::BeginPlay()
{
	Super::BeginPlay();

	Rand.Initialize((int32)(FPlatformTime::Cycles() ^ (GetUniqueID() * 2654435761u)));
	const float S = NormSkill();
	ReactionTime = FMath::Lerp(0.45f, 0.08f, S) + Rand.FRandRange(0.f, 0.12f);
	DriftLove = Rand.FRandRange(0.25f, 1.f);
	NitroEagerness = Rand.FRand();
	LineWanderPhase = Rand.FRandRange(0.f, 2.f * PI);
	AttackCooldown = Rand.FRandRange(5.f, 10.f); // nobody swipes in the first seconds off the line

	ResolveRefs();
	if (Vehicle)
	{
		// The vehicle must read this frame's inputs: tick it after us.
		Vehicle->AddTickPrerequisiteComponent(this);
		if (!bAutopilot)
		{
			Vehicle->OnScoreEvent.AddDynamic(this, &UApexAIDriverComponent::HandleScoreEvent);
			bScoreBound = true;
		}
		Vehicle->OnRespawned.AddDynamic(this, &UApexAIDriverComponent::HandleRespawned);
		bRespawnBound = true;
		const TCHAR* Cmd = FCommandLine::Get();
		bWreckLog = FParse::Param(Cmd, TEXT("ApexAutoplay")) || FParse::Param(Cmd, TEXT("ApexSetPieceLog"));
		if (bWreckLog)
		{
			Vehicle->OnWrecked.AddDynamic(this, &UApexAIDriverComponent::HandleWrecked);
			bWreckBound = true;
		}
	}
}

void UApexAIDriverComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (Vehicle)
	{
		if (bScoreBound)
		{
			Vehicle->OnScoreEvent.RemoveDynamic(this, &UApexAIDriverComponent::HandleScoreEvent);
		}
		if (bRespawnBound)
		{
			Vehicle->OnRespawned.RemoveDynamic(this, &UApexAIDriverComponent::HandleRespawned);
		}
		if (bWreckBound)
		{
			Vehicle->OnWrecked.RemoveDynamic(this, &UApexAIDriverComponent::HandleWrecked);
		}
	}
	bScoreBound = bRespawnBound = bWreckBound = false;
	Super::EndPlay(EndPlayReason);
}

bool UApexAIDriverComponent::ResolveRefs()
{
	if (!Vehicle)
	{
		Vehicle = Cast<AApexVehicle>(GetOwner());
	}
	if (!Track)
	{
		Track = AApexTrack::Get(this);
	}
	if (!GameMode.IsValid())
	{
		GameMode = AApexRaceGameMode::Get(this);
	}
	if (!Traffic.IsValid())
	{
		Traffic = AApexTrafficManager::Get(this);
	}
	return Vehicle && Track && Track->GetLapLength() > 0.f;
}

void UApexAIDriverComponent::HandleScoreEvent(EApexScoreEvent Event, float Value)
{
	if (AApexRaceGameMode* GM = GameMode.Get())
	{
		GM->NotifyRacerScoreEvent(Vehicle, Event, Value);
	}
}

void UApexAIDriverComponent::HandleRespawned()
{
	ResetDrivingState();
}

void UApexAIDriverComponent::RecordTrace(float Dt, float Dist, float Lateral, float SpeedKmh)
{
	TraceTimer -= Dt;
	if (!bWreckLog || TraceTimer > 0.f)
	{
		return;
	}
	TraceTimer = 0.2f;
	FTraceSample& T = Trace[TraceHead];
	T.Time = LifeTime;
	T.Dist = Dist;
	T.Lateral = Lateral;
	T.Kmh = SpeedKmh;
	T.TargetKmh = TargetSpeedKmh;
	T.Steer = CurrentSteer;
	T.Throttle = LastThrottle;
	T.Brake = LastBrake;
	T.bAir = Vehicle && Vehicle->IsAirborne();
	TraceHead = (TraceHead + 1) % TraceLen;
	TraceCount = FMath::Min(TraceCount + 1, TraceLen);
}

void UApexAIDriverComponent::HandleWrecked(AActor* ByWhom)
{
	if (!Vehicle || !Track)
	{
		return;
	}
	const FVector Loc = Vehicle->GetActorLocation();
	const AApexVehicle* Other = Cast<AApexVehicle>(ByWhom);
	const FString By = Other ? FString::Printf(TEXT("car '%s'"), *Other->RacerName.ToString())
		: (ByWhom ? ByWhom->GetClass()->GetName() : FString(TEXT("world")));
	const AApexRaceGameMode* GM = GameMode.Get();
	UE_LOG(LogApex, Warning, TEXT("ApexAI: WRECK '%s'%s at %.0f m (lat %.1f m, z %.1f m) %.0f km/h, target %.0f, up.z %.2f, by %s, race %.1f s%s"),
		*Vehicle->RacerName.ToString(), Vehicle->IsPlayerCar() ? TEXT(" (player)") : TEXT(""), Track->GetDistanceAlongTrack(Loc) / 100.f,
		Track->GetLateralOffset(Loc) / 100.f, Loc.Z / 100.f, Vehicle->GetSpeedKmh(), TargetSpeedKmh, Vehicle->GetActorUpVector().Z, *By,
		GM ? GM->GetRaceTime() : 0.f, ActiveShortcut != INDEX_NONE ? TEXT(" [shortcut]") : TEXT(""));
	for (int32 k = TraceCount; k >= 1; --k)
	{
		const FTraceSample& T = Trace[(TraceHead - k + TraceLen) % TraceLen];
		UE_LOG(LogApex, Log, TEXT("ApexAI:   %s t-%.1f D %.0f lat %.1f v %.0f tgt %.0f steer %+.2f thr %.2f brk %.2f%s"),
			*Vehicle->RacerName.ToString(), LifeTime - T.Time, T.Dist / 100.f, T.Lateral / 100.f, T.Kmh, T.TargetKmh, T.Steer,
			T.Throttle, T.Brake, T.bAir ? TEXT(" AIR") : TEXT(""));
	}
	TraceCount = 0;
}

void UApexAIDriverComponent::ResetDrivingState()
{
	CurrentSteer = 0.f;
	AvoidOffset = 0.f;
	DriftPulseTimer = 0.f;
	bDriftCommitted = false;
	DriftCooldown = 0.5f;
	ActiveShortcut = INDEX_NONE;
	ShortcutSpline = nullptr;
	AttackTimer = 0.f;
	bRamming = false;
	bNitroOn = false;
	bWaitingPerfect = false;
	StuckTimer = 0.f;
	ReverseTimer = 0.f;
	WrongWayTimer = 0.f;
}

void UApexAIDriverComponent::ApplyInputs(float Throttle, float Brake, float Steer, bool bHandbrake, bool bNitro)
{
	LastThrottle = Throttle;
	LastBrake = Brake;
	Vehicle->SetThrottle(FMath::Clamp(Throttle, 0.f, 1.f));
	Vehicle->SetBrake(FMath::Clamp(Brake, 0.f, 1.f));
	Vehicle->SetSteering(FMath::Clamp(Steer, -1.f, 1.f));
	Vehicle->SetHandbrake(bHandbrake);
	Vehicle->SetNitroHeld(bNitro);
	Vehicle->SetAirRoll(0.f);
}

float UApexAIDriverComponent::WrapDist(float D) const
{
	const float L = Track ? Track->GetLapLength() : 0.f;
	if (L <= 0.f)
	{
		return D;
	}
	float R = FMath::Fmod(D, L);
	if (R < 0.f)
	{
		R += L;
	}
	return R >= L ? 0.f : R;
}

float UApexAIDriverComponent::SignedWrapDist(float D) const
{
	const float L = Track ? Track->GetLapLength() : 0.f;
	const float R = WrapDist(D);
	return (L > 0.f && R > L * 0.5f) ? R - L : R;
}

// =============================================================================================

void UApexAIDriverComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (!Vehicle || !Track)
	{
		if (!ResolveRefs())
		{
			return;
		}
	}
	const float Dt = FMath::Clamp(DeltaTime, 0.f, 0.05f);
	if (Dt <= 0.f)
	{
		return;
	}
	LifeTime += Dt;

	if (!Traffic.IsValid())
	{
		TrafficRetryTimer -= Dt;
		if (TrafficRetryTimer <= 0.f)
		{
			TrafficRetryTimer = 2.f;
			Traffic = AApexTrafficManager::Get(this);
		}
	}

	AApexRaceGameMode* GM = GameMode.Get();

	if (Vehicle->IsWrecked())
	{
		ApplyInputs(0.f, 0.f, 0.f, false, false);
		bNitroOn = bWaitingPerfect = bDriftCommitted = false;
		StuckTimer = ReverseTimer = 0.f;
		return;
	}

	// Grid: wait for the green light.
	if (GM && !GM->HasRaceStarted())
	{
		ApplyInputs(0.f, 0.f, 0.f, false, false);
		return;
	}
	const bool bReacting = GM && !bAutopilot && GM->GetRaceTime() < ReactionTime;

	// ---------------------------------------------------------------- sense
	const FTransform VT = Vehicle->GetActorTransform();
	const FVector Loc = VT.GetLocation();
	const FVector Fwd = VT.GetUnitAxis(EAxis::X);
	const FVector Right = VT.GetUnitAxis(EAxis::Y);
	const FVector Vel = Vehicle->GetVelocity();
	const float SpeedCms = Vel.Size();
	const float SpeedKmh = Vehicle->GetForwardSpeedKmh();
	const float TopKmh = FMath::Max(Vehicle->GetTopSpeedKmh(), 50.f);
	const float Dist = Track->GetDistanceAlongTrack(Loc);
	const float HalfWidth = FMath::Max(Track->GetWidthAtDistance(Dist) * 0.5f, 400.f);
	const float MyLateral = Track->GetLateralOffset(Loc);
	const FVector TrackFwd = Track->GetTransformAtDistance(Dist).GetRotation().GetForwardVector();
	RecordTrace(Dt, Dist, MyLateral, SpeedKmh);

	// Airborne: wheels straight, throttle pinned; the vehicle auto-levels for the landing.
	if (Vehicle->IsAirborne())
	{
		CurrentSteer = FMath::FInterpTo(CurrentSteer, 0.f, Dt, 4.f);
		ApplyInputs(bReacting ? 0.f : 1.f, 0.f, CurrentSteer, false, bNitroOn);
		return;
	}

	// ---------------------------------------------------------------- plan
	const float LookAhead = FMath::Clamp(800.f + SpeedCms * 0.45f, 800.f, 5000.f);
	float TargetKmh = PlanSpeedKmh(Dist, SpeedCms);

	FVector Target = FVector::ZeroVector;
	float ShortcutKmh = 0.f;
	const bool bOnShortcut = UpdateShortcut(Dist, Loc, Fwd, LookAhead, MyLateral, HalfWidth, Target, ShortcutKmh);
	if (bOnShortcut && ShortcutKmh > 0.f)
	{
		TargetKmh = ShortcutKmh;
	}

	// Ramps ahead on the main road: hold a fixed line well before them and over the lip (no dodging, wander or
	// swipes): dead centre for big jumps and set-piece launch ramps, clear beside barrel rolls and kickers. Cars that
	// crossed a lip mid-swerve or on a ramp's edge flew off the landing deck, rolled off the barrel roll's low edge or
	// landed on the roof (run trk_h1).
	float RampLateral = 0.f;
	const bool bRampLine = !bOnShortcut && FindRampLine(Dist, SpeedCms, RampLateral);

	float AttackLateral = 0.f;
	const bool bAttacking = !bOnShortcut && !bRampLine && UpdateAttack(Dt, Loc, Fwd, Right, SpeedKmh, MyLateral, AttackLateral);

	// On a ramp line the lateral dodge is dropped, but the avoidance pass still runs for its speed caps (following
	// gap, boxed-in): with the whole pack funnelled onto one line and no gap control, lap-1 cars rear-ended each other
	// on the canyon jump-1 run-up and in the air (review run trk_rc1: 5 wrecks at 1000-1400 m on lap 1).
	const float AvoidShift = ComputeAvoidance(Loc, Fwd, Right, Vel, MyLateral, HalfWidth, bAttacking, TargetKmh);
	const float AvoidTarget = bRampLine ? 0.f : AvoidShift;
	AvoidOffset = FMath::FInterpTo(AvoidOffset, AvoidTarget, Dt, bRampLine ? 4.f : (FMath::IsNearlyZero(AvoidTarget) ? 1.2f : 3.5f));

	if (!bOnShortcut)
	{
		const float TargetDist = WrapDist(Dist + (bAttacking ? LookAhead * 0.55f : LookAhead));
		const float HalfWidthT = FMath::Max(Track->GetWidthAtDistance(TargetDist) * 0.5f, 400.f);
		// Lesser drivers wander off the ideal line a little, which also spreads the pack.
		const float Wander = FMath::Sin(LifeTime * 0.21f + LineWanderPhase) * 140.f * (1.1f - NormSkill());
		float Lateral = bAttacking
			? AttackLateral
			: (bRampLine ? RampLateral + AvoidOffset : Track->GetRacingLineOffset(TargetDist) + PersonalOffset + Wander + AvoidOffset);
		Lateral = FMath::Clamp(Lateral, -(HalfWidthT - 230.f), HalfWidthT - 230.f);
		Target = Track->GetTransformAtDistance(TargetDist, Lateral).GetLocation();
	}

	// ---------------------------------------------------------------- steer (pure pursuit + yaw damping)
	const FVector Local = VT.InverseTransformPositionNoScale(Target);
	const float Ld = FMath::Max(Local.Size2D(), 400.f);
	const float Alpha = FMath::Atan2(Local.Y, Local.X);
	const float Curvature = 2.f * FMath::Sin(Alpha) / Ld;
	// The vehicle's steer input commands a fraction of its grip-limited yaw rate (see ApexVehicle yaw assist),
	// so map pure-pursuit curvature to a yaw-rate demand and normalize by that limit.
	const float YawMax = FMath::Max(Vehicle->GetMaxYawRateRad(), 0.05f);
	const float DesiredYawRate = FMath::Max(SpeedCms, 300.f) * Curvature;
	float DesiredSteer = DesiredYawRate / YawMax;

	if (UBoxComponent* Body = Vehicle->GetBody())
	{
		if (Body->IsSimulatingPhysics() && !bDriftCommitted)
		{
			const float YawRate = Body->GetPhysicsAngularVelocityInRadians().Z;
			DesiredSteer += (DesiredYawRate - YawRate) / YawMax * 0.3f;
		}
	}
	if (FMath::Abs(Alpha) > HALF_PI)
	{
		DesiredSteer = Alpha > 0.f ? 1.f : -1.f; // target behind us: full lock round
	}
	if (SpeedKmh < -3.f)
	{
		DesiredSteer = -DesiredSteer; // rolling backwards
	}
	DesiredSteer = FMath::Clamp(DesiredSteer, -1.f, 1.f);
	CurrentSteer = FMath::FInterpTo(CurrentSteer, DesiredSteer, Dt, FMath::Lerp(7.f, 13.f, NormSkill()));
	const float AbsSteer = FMath::Abs(CurrentSteer);

	// ---------------------------------------------------------------- speed caps
	// Rubber band: the vehicle's top-speed multiplier (eased so it never feels like a switch).
	// GetTopSpeedKmh() already includes the multiplier, so TopKmh tracks it automatically.
	const float Band = (bRubberBand && !bAutopilot) ? ComputeRubberBand() : 0.f;
	TopSpeedMult = FMath::FInterpTo(TopSpeedMult, 1.f + Band, Dt, 0.6f);
	Vehicle->SetTopSpeedMultiplier(TopSpeedMult); // vehicle-system addition beyond the contract (clamped 0.8..1.2 there)
	float CapKmh = TopKmh;
	if (SpeedCapKmh > 0.f)
	{
		CapKmh = FMath::Min(CapKmh, SpeedCapKmh * (1.f + Band));
	}
	if (bAutopilot)
	{
		CapKmh = FMath::Min(CapKmh, TopKmh * 0.85f); // relaxed victory lap
	}
	// What the corners ahead allow, before any top-speed / rubber-band cap. Only this should ever cause braking:
	// being over the cap (nitro, boost pads, slipstream) just means coasting, never wasting the boost.
	const float CornerPlanKmh = TargetKmh;
	TargetKmh = FMath::Min(TargetKmh, CapKmh);
	TargetSpeedKmh = TargetKmh;

	// ---------------------------------------------------------------- throttle / brake / drift
	float Throttle = 0.f;
	float Brake = 0.f;
	bool bHandbrake = false;
	const float Err = TargetKmh - SpeedKmh;
	DriftCooldown -= Dt;

	if (!bDriftCommitted && DriftCooldown <= 0.f && SpeedKmh > 110.f && AbsSteer > 0.35f && Err < -20.f)
	{
		// Tight corner coming in hot: some drivers throw it sideways (and fill nitro doing it).
		if (Rand.FRand() < DriftLove * FMath::Lerp(0.5f, 1.f, NormSkill()))
		{
			bDriftCommitted = true;
			DriftPulseTimer = 0.2f;
		}
		DriftCooldown = 1.5f;
	}

	if (bDriftCommitted)
	{
		if (DriftPulseTimer > 0.f)
		{
			DriftPulseTimer -= Dt;
			bHandbrake = true;
			Throttle = 0.5f;
		}
		else
		{
			Throttle = Err < -60.f ? 0.4f : 0.9f;
			if (!Vehicle->IsDrifting() || AbsSteer < 0.12f || Err > 10.f)
			{
				bDriftCommitted = false;
				DriftCooldown = 1.f;
			}
		}
	}
	else if (Err > 6.f)
	{
		Throttle = 1.f;
	}
	else if (Err > -6.f)
	{
		Throttle = FMath::Clamp(0.55f + Err / 14.f, 0.15f, 1.f);
	}
	else if (CornerPlanKmh > SpeedKmh - 6.f)
	{
		// Only over the cap (boosting): coast, keep the speed.
		Throttle = 0.f;
	}
	else if (AbsSteer < 0.3f || SpeedKmh < 70.f)
	{
		// Brake in a straight line...
		Brake = FMath::Clamp(-Err / 40.f, 0.2f, 1.f);
	}
	else
	{
		// ...lift mid-corner (braking while steering kicks the car into a drift), unless far too fast.
		Throttle = 0.f;
		Brake = Err < -45.f ? 0.5f : 0.f;
	}

	if (bReacting)
	{
		Throttle = 0.f;
		Brake = 0.f;
	}

	// ---------------------------------------------------------------- stuck recovery
	if (!bReacting && UpdateStuck(Dt, SpeedKmh, DesiredSteer, Throttle, Fwd, TrackFwd))
	{
		return; // recovery applied its own inputs
	}

	// ---------------------------------------------------------------- nitro & rubber band
	const bool bNitro = !bReacting && UpdateNitro(Dt, SpeedKmh, FMath::Min(CornerPlanKmh, TopKmh), TopKmh, AbsSteer, Band);

	// Far behind: a trickle of nitro too, so the catch-up shows up as visible boosts rather than only raw pace.
	if (Band > 0.02f)
	{
		Vehicle->AddNitro(0.02f * Dt * (Band / FMath::Max(RubberBandMax, 0.01f)));
	}

	ApplyInputs(Throttle, Brake, CurrentSteer, bHandbrake, bNitro);
}

// =============================================================================================

float UApexAIDriverComponent::PlanSpeedKmh(float Dist, float SpeedCms) const
{
	// For each sample ahead: the fastest we may go now and still slow to that corner's speed in time.
	const float Decel = FMath::Lerp(850.f, 1200.f, NormSkill()); // cm/s^2 the driver trusts the brakes for (vehicle max is ~1420)
	const float Horizon = FMath::Clamp(SpeedCms * SpeedCms / (2.f * Decel) + 2500.f, 3000.f, 22000.f);
	const float CornerScale = Skill * (bAutopilot ? 0.92f : 1.f);
	constexpr int32 Samples = 10;

	const float Z0 = (float)Track->GetTransformAtDistance(Dist).GetLocation().Z;
	float Best = BigSpeed;
	for (int32 i = 0; i < Samples; ++i)
	{
		const float S = Horizon * (float)i / (float)(Samples - 1);
		const float Di = WrapDist(Dist + S);
		const float RecCms = Track->GetRecommendedSpeedKmh(Di) * CornerScale * ApexConst::KmhToCms;
		// Braking downhill: the average grade to that point takes g * sin(grade) off the deceleration.
		const float Drop = S > 500.f ? (Z0 - (float)Track->GetTransformAtDistance(Di).GetLocation().Z) / S : 0.f;
		const float DecelHere = FMath::Max(Decel - 980.f * FMath::Clamp(Drop, 0.f, 0.3f), 0.5f * Decel);
		const float Allowed = FMath::Sqrt(RecCms * RecCms + 2.f * DecelHere * S);
		Best = FMath::Min(Best, Allowed);
	}
	return Best * ApexConst::CmsToKmh;
}

bool UApexAIDriverComponent::FindRampLine(float Dist, float SpeedCms, float& OutLateral) const
{
	const float LineUp = FMath::Clamp(SpeedCms * 2.5f, 12000.f, 25000.f);   // ~2.5 s of approach
	for (const FApexTrackFeature& F : Track->GetFeatures())
	{
		if (F.Road != 0)
		{
			continue;
		}
		float Start = 0.f, End = 0.f;
		switch (F.Type)
		{
		case EApexTrackFeatureType::BigJump:
			Start = F.Distance - F.Length;
			End = F.Distance + F.Gap + 1500.f;
			break;
		case EApexTrackFeatureType::BarrelRoll:
		case EApexTrackFeatureType::Kicker:
			Start = F.Distance - F.Length;
			End = F.Distance + 200.f;
			break;
		default:
			continue;
		}
		const float ToStart = WrapDist(Start - Dist);   // ahead of the ramp: <= LineUp
		const float Into = WrapDist(Dist - Start);      // on it / in the air: <= End - Start
		if (ToStart <= LineUp || Into <= End - Start)
		{
			if (F.Type == EApexTrackFeatureType::BigJump || (F.Type == EApexTrackFeatureType::Kicker && FMath::IsNearlyZero(F.Lateral)))
			{
				// Big jumps, and full-width kickers (no room beside them): dead centre.
				OutLateral = 0.f;
			}
			else
			{
				// Barrel rolls and side kickers: pass beside them. Lined up dead-centre (run trk_h2) the AI still landed
				// 4 of 7 rolls on the roof, and a kicker taken at 330+ km/h threw the car 2-4 s; both are the player's
				// trick to try, the AI keeps a clear 3 m from the ramp's edge.
				const float Side = F.Lateral >= 0.f ? -1.f : 1.f;
				OutLateral = F.Lateral + Side * (F.Width * 0.5f + 300.f);
			}
			return true;
		}
	}
	for (const FVector& R : Track->GetRampLines())
	{
		if (WrapDist((float)R.X - Dist) <= LineUp || WrapDist(Dist - (float)R.X) <= (float)(R.Y - R.X))
		{
			OutLateral = (float)R.Z;
			return true;
		}
	}
	return false;
}

bool UApexAIDriverComponent::UpdateShortcut(float Dist, const FVector& Loc, const FVector& Fwd, float LookAhead, float MainLateral, float MainHalfWidth, FVector& OutTarget, float& OutSpeedCapKmh)
{
	OutSpeedCapKmh = 0.f;

	// Off the main road's asphalt and on a shortcut's (landed from a shortcut jump, pushed over at a fork, or the
	// shortcut state dropped early): follow that shortcut again. Steering at the main road's line from there pinned
	// cars against the dividing wall until they wrecked at its end, or slid them down the trench behind the main
	// road's wall into the tunnel portal (run trk_h1). Not over its last 4 m: past the end, the state would drop again
	// on the same tick (run trk_h3 logged hundreds of leave / rejoin pairs there).
	if (ActiveShortcut == INDEX_NONE && FMath::Abs(MainLateral) > MainHalfWidth + 150.f && !Vehicle->IsAirborne())
	{
		for (int32 Idx = 0; USplineComponent* Sp = Track->GetShortcutSpline(Idx); ++Idx)
		{
			const float Key = Sp->FindInputKeyClosestToWorldLocation(Loc);
			const float Len = Sp->GetSplineLength();
			const float At = Sp->GetDistanceAlongSplineAtSplineInputKey(Key);
			if (At > 100.f && At < Len - 400.f && FVector::Dist2D(Sp->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World), Loc) < 1200.f)
			{
				if (bWreckLog)
				{
					UE_LOG(LogApex, Log, TEXT("ApexAI: '%s' rejoins shortcut %d at %.0f / %.0f m (main lat %.1f m)"), *Vehicle->RacerName.ToString(), Idx, At / 100.f, Len / 100.f, MainLateral / 100.f);
				}
				ActiveShortcut = Idx;
				ConsideredShortcut = Idx;
				ShortcutSpline = Sp;
				ShortcutLength = Len;
				ShortcutExitDist = Track->GetDistanceAlongTrack(Sp->GetLocationAtDistanceAlongSpline(Len, ESplineCoordinateSpace::World));
				break;
			}
		}
	}

	if (ActiveShortcut == INDEX_NONE)
	{
		if (!bAllowShortcuts)
		{
			return false;
		}
		int32 Idx = INDEX_NONE;
		if (Track->GetShortcutAhead(Dist, 6000.f, Idx) && Idx >= 0)
		{
			if (Idx != ConsideredShortcut)
			{
				ConsideredShortcut = Idx; // one roll per approach
				float Chance = FMath::Lerp(0.2f, 0.55f, NormSkill());
				if (AApexRaceGameMode* GM = GameMode.Get())
				{
					if (GM->GetProgressGapToPlayer(Vehicle) < -3000.f)
					{
						Chance += 0.2f; // behind the player: gamble on the shortcut
					}
				}
				USplineComponent* S = Track->GetShortcutSpline(Idx);
				if (S && Rand.FRand() < Chance)
				{
					ActiveShortcut = Idx;
					ShortcutSpline = S;
					ShortcutLength = S->GetSplineLength();
					ShortcutExitDist = Track->GetDistanceAlongTrack(S->GetLocationAtDistanceAlongSpline(ShortcutLength, ESplineCoordinateSpace::World));
				}
			}
		}
		else
		{
			ConsideredShortcut = INDEX_NONE;
		}
		if (ActiveShortcut == INDEX_NONE)
		{
			return false;
		}
	}

	USplineComponent* S = ShortcutSpline.Get();
	if (!S || ShortcutLength <= 100.f)
	{
		ActiveShortcut = INDEX_NONE;
		return false;
	}

	const float Key = S->FindInputKeyClosestToWorldLocation(Loc);
	const float Along = S->GetDistanceAlongSplineAtSplineInputKey(Key);
	const FVector Closest = S->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World);
	const FVector Start = S->GetLocationAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World);

	const bool bMissedEntrance = Along < 50.f && FVector::DotProduct(Start - Loc, Fwd) < -500.f;
	const bool bKnockedOff = Along > 100.f && FVector::Dist2D(Closest, Loc) > 2500.f;
	// The end of the shortcut only counts once we are back on the main road's asphalt: before, the state dropped while
	// the car was still on the shortcut's parallel merge lane, ~22 m left of the main line, and it steered into the
	// dividing wall (runs trk_h1 / trk_h2: 4 wrecks at the yard shortcut's rejoin).
	const bool bDone = Along >= ShortcutLength - 100.f || (Along >= ShortcutLength - 400.f && FMath::Abs(MainLateral) <= MainHalfWidth + 150.f);
	if (bMissedEntrance || bKnockedOff || bDone)
	{
		if (bWreckLog)
		{
			UE_LOG(LogApex, Log, TEXT("ApexAI: '%s' leaves shortcut %d (%s) at %.0f / %.0f m, main lat %.1f m"), *Vehicle->RacerName.ToString(), ActiveShortcut,
				bMissedEntrance ? TEXT("missed entrance") : (bKnockedOff ? TEXT("knocked off") : TEXT("end")), Along / 100.f, ShortcutLength / 100.f, MainLateral / 100.f);
		}
		ActiveShortcut = INDEX_NONE;
		ShortcutSpline = nullptr;
		return false;
	}

	// Merge: the shortcut's asphalt ends beside the main road (its last anchor overlaps the main edge by 1 m and the
	// main wall comes back 3 m later), so over its last stretch aim for the main road's near lane instead of the
	// shortcut's centre. Following the centre to the end left cars 14-22 m out with ~3 m to get across: they hit the
	// wall end (runs trk_h1 / trk_h2 / trk_c1: 6 wrecks at the two rejoins).
	float MergeSide = 0.f, MergeLen = 5000.f;
	for (int32 r = 1; r < Track->GetNumRoads(); ++r)
	{
		if (Track->GetRoad(r).ShortcutIndex == ActiveShortcut)
		{
			MergeSide = Track->GetRoad(r).Side >= 0.f ? 1.f : -1.f;
			MergeLen = Track->GetRoad(r).ParallelLength + 4000.f;
			break;
		}
	}
	const float TargetAlong = Along + LookAhead;
	if (MergeSide != 0.f && TargetAlong > ShortcutLength - MergeLen)
	{
		const float RejoinDist = WrapDist(ShortcutExitDist + (TargetAlong - ShortcutLength));
		const float Hw = FMath::Max(Track->GetWidthAtDistance(RejoinDist) * 0.5f, 400.f);
		const float Near = MergeSide * (Hw - 260.f);
		const float Line = Track->GetRacingLineOffset(RejoinDist);
		// Near lane while still beside the main road, then ease onto the racing line past the rejoin.
		const float Blend = FMath::Clamp((TargetAlong - ShortcutLength) / 6000.f, 0.f, 1.f);
		OutTarget = Track->GetTransformAtDistance(RejoinDist, FMath::Lerp(Near, Line, Blend)).GetLocation();
	}
	else if (TargetAlong <= ShortcutLength)
	{
		OutTarget = S->GetLocationAtDistanceAlongSpline(TargetAlong, ESplineCoordinateSpace::World);
	}
	else
	{
		const float RejoinDist = WrapDist(ShortcutExitDist + (TargetAlong - ShortcutLength));
		OutTarget = Track->GetTransformAtDistance(RejoinDist, Track->GetRacingLineOffset(RejoinDist)).GetLocation();
	}

	// Speed plan from the shortcut's own curvature (the main-spline table does not describe it), over the whole braking
	// horizon and on past the rejoin into the main road's table: it used to look 40 m ahead, so cars reached the
	// shortcut's last bend and the right-hander after the rejoin far too fast (run trk_h1).
	const float Decel = FMath::Lerp(850.f, 1200.f, NormSkill());
	const float LatAccel = 1800.f * Skill; // cm/s^2, arcade grip
	const float SpeedCms = Vehicle->GetVelocity().Size();
	const float Horizon = FMath::Clamp(SpeedCms * SpeedCms / (2.f * Decel) + 2500.f, 3000.f, 22000.f);
	float MinCms = BigSpeed;
	for (float Ahead = 0.f; Ahead <= Horizon; Ahead += 1000.f)
	{
		const float S0 = Along + Ahead;
		float CornerCms = BigSpeed;
		if (S0 + 1000.f <= ShortcutLength)
		{
			const FVector T0 = S->GetDirectionAtDistanceAlongSpline(S0, ESplineCoordinateSpace::World);
			const FVector T1 = S->GetDirectionAtDistanceAlongSpline(S0 + 1000.f, ESplineCoordinateSpace::World);
			const float Angle = FMath::Acos(FMath::Clamp(FVector::DotProduct(T0, T1), -1.f, 1.f));
			const float Kappa = Angle / 1000.f;
			CornerCms = Kappa > 1.e-6f ? FMath::Sqrt(LatAccel / Kappa) : BigSpeed;
		}
		else
		{
			CornerCms = Track->GetRecommendedSpeedKmh(WrapDist(ShortcutExitDist + FMath::Max(S0 - ShortcutLength, 0.f))) * Skill * ApexConst::KmhToCms;
		}
		const float Allowed = FMath::Sqrt(CornerCms * CornerCms + 2.f * Decel * Ahead);
		MinCms = FMath::Min(MinCms, Allowed);
	}
	OutSpeedCapKmh = MinCms * ApexConst::CmsToKmh;
	return true;
}

float UApexAIDriverComponent::ComputeAvoidance(const FVector& Loc, const FVector& Fwd, const FVector& Right, const FVector& Vel,
	float MyLateral, float HalfWidth, bool bIgnorePlayer, float& InOutTargetKmh)
{
	const float SpeedCms = Vel.Size();
	const float Range = 1500.f + SpeedCms * 1.1f;
	const float MyHalfWidth = Vehicle->GetSpec().BodyExtent.Y * 0.5f;
	const float RoomLeft = HalfWidth + MyLateral;   // to the left wall
	const float RoomRight = HalfWidth - MyLateral;  // to the right wall
	AApexVehicle* Player = GameMode.IsValid() ? GameMode->GetPlayerVehicle() : nullptr;

	float BestShift = 0.f;
	float BestUrgency = 0.f;

	auto Consider = [&](const AActor* Other, const FVector& OtherVel, float OtherHalfWidth, bool bTraffic)
	{
		const FVector Rel = Other->GetActorLocation() - Loc;
		const float X = FVector::DotProduct(Rel, Fwd);
		const float Y = FVector::DotProduct(Rel, Right);
		const float LatClear = OtherHalfWidth + MyHalfWidth + 90.f;
		if (X < 0.f && X > -500.f && !bTraffic && FMath::Abs(Y) < LatClear && FMath::Abs(Rel.Z) < 300.f)
		{
			// Rival alongside (door to door, or its nose at our rear wheels): ease away from it. Side contact at speed is
			// a takedown, and the pack used to lean into each other in the corners (run trk_h1: 3 AI-on-AI wrecks).
			float Away = Y > 0.f ? -1.f : 1.f;
			if ((Away < 0.f && RoomLeft < 450.f) || (Away > 0.f && RoomRight < 450.f))
			{
				Away = -Away;
			}
			const float Urgency = 0.5f;
			if (Urgency > BestUrgency)
			{
				BestUrgency = Urgency;
				BestShift = Away * (LatClear - FMath::Abs(Y) + 80.f);
			}
			return;
		}
		if (X < 0.f || X > Range || FMath::Abs(Rel.Z) > 500.f)
		{
			return;
		}
		// Rival in our lane: keep ~0.35 s of gap. A leader braking for a corner was rear-ended at 10-20 km/h of closing
		// speed, which the takedown rules count as a wreck (run trk_c1: 4 of 12 AI-on-AI wrecks).
		if (!bTraffic && FMath::Abs(Y) < LatClear)
		{
			const float Gap = 500.f + 0.35f * SpeedCms;
			if (X < Gap)
			{
				const float OtherFwdKmh = FVector::DotProduct(OtherVel, Fwd) * ApexConst::CmsToKmh;
				InOutTargetKmh = FMath::Min(InOutTargetKmh, OtherFwdKmh - 4.f - FMath::Min((Gap - X) * 0.015f, 30.f));
			}
		}
		if (FMath::Abs(Y) > LatClear + 150.f)
		{
			return;
		}
		const float Closing = FVector::DotProduct(Vel - OtherVel, Fwd);
		if (Closing < 150.f)
		{
			return;
		}
		const float TTC = FMath::Max(X - 450.f, 0.f) / Closing;
		if (TTC > 2.2f)
		{
			return;
		}
		const float Urgency = 1.f - TTC / 2.2f;

		// Pass on the side away from it, unless that side is a wall.
		float Side = (Y > 0.f) ? -1.f : 1.f;
		if (Side < 0.f && RoomLeft < 450.f)
		{
			Side = 1.f;
		}
		else if (Side > 0.f && RoomRight < 450.f)
		{
			Side = -1.f;
		}
		const float ObstacleLat = MyLateral + Y;
		const float Shift = FMath::Clamp(ObstacleLat + Side * (LatClear + 60.f) - MyLateral, -700.f, 700.f);
		if (Urgency > BestUrgency)
		{
			BestUrgency = Urgency;
			BestShift = Shift;
		}

		// Boxed in with no time to get by: match its pace. Hard-chargers just plough through traffic.
		const bool bPlough = bTraffic && Aggression > 0.8f;
		if (!bPlough && TTC < 0.7f && FMath::Abs(Y) < LatClear * 0.8f)
		{
			const float OtherFwdKmh = FVector::DotProduct(OtherVel, Fwd) * ApexConst::CmsToKmh;
			InOutTargetKmh = FMath::Min(InOutTargetKmh, OtherFwdKmh - 3.f + TTC * 30.f);
		}
	};

	if (AApexRaceGameMode* GM = GameMode.Get())
	{
		for (AApexVehicle* Other : GM->GetVehicles())
		{
			if (!Other || Other == Vehicle || Other->IsWrecked() || Other->IsGhosted())
			{
				continue;
			}
			if (bIgnorePlayer && Other == Player)
			{
				continue;
			}
			Consider(Other, Other->GetVelocity(), Other->GetSpec().BodyExtent.Y * 0.5f, false);
		}
	}
	if (AApexTrafficManager* TM = Traffic.Get())
	{
		for (AApexTrafficCar* Car : TM->GetCars())
		{
			if (Car && Car->IsActiveTraffic() && !Car->IsSmashed())
			{
				Consider(Car, Car->GetVelocity(), Car->GetHalfExtent().Y, true);
			}
		}
	}

	return BestShift * FMath::Clamp(BestUrgency * 1.6f, 0.f, 1.f);
}

bool UApexAIDriverComponent::UpdateAttack(float DeltaTime, const FVector& Loc, const FVector& Fwd, const FVector& Right, float SpeedKmh, float MyLateral, float& OutLateral)
{
	AttackCooldown -= DeltaTime;
	RamDecisionCooldown -= DeltaTime;

	AApexRaceGameMode* GM = GameMode.Get();
	if (!bAllowTakedowns || bAutopilot || !GM || GM->GetPhase() != EApexRacePhase::Racing)
	{
		AttackTimer = 0.f;
		bRamming = false;
		return false;
	}
	AApexVehicle* Player = GM->GetPlayerVehicle();
	if (!Player || Player == Vehicle || Player->IsWrecked() || Player->IsGhosted() || SpeedKmh < 90.f)
	{
		AttackTimer = 0.f;
		bRamming = false;
		return false;
	}

	const FVector PlayerLoc = Player->GetActorLocation();
	const FVector Rel = PlayerLoc - Loc;
	if (FMath::Abs(Rel.Z) > 400.f)
	{
		AttackTimer = 0.f;
		return false;
	}
	const float X = FVector::DotProduct(Rel, Fwd);
	const float Y = FVector::DotProduct(Rel, Right);
	const float PlayerLateral = Track->GetLateralOffset(PlayerLoc);

	// Mid-swipe: steer through where the player is.
	if (AttackTimer > 0.f)
	{
		AttackTimer -= DeltaTime;
		if (FMath::Abs(X) > 900.f)
		{
			AttackTimer = 0.f;
			return false;
		}
		OutLateral = PlayerLateral + AttackSide * 160.f;
		return true;
	}

	// Alongside: roll for a side swipe.
	if (AttackCooldown <= 0.f && FMath::Abs(X) < 450.f && FMath::Abs(Y) > 150.f && FMath::Abs(Y) < 650.f)
	{
		const float ChancePerSecond = Aggression * FMath::Lerp(0.8f, 1.8f, NormSkill());
		if (Rand.FRand() < ChancePerSecond * DeltaTime)
		{
			AttackSide = (PlayerLateral >= MyLateral) ? 1.f : -1.f;
			AttackTimer = FMath::Lerp(0.5f, 0.8f, Aggression);
			AttackCooldown = FMath::Lerp(9.f, 3.5f, Aggression) + Rand.FRandRange(0.f, 3.f);
			OutLateral = PlayerLateral + AttackSide * 160.f;
			return true;
		}
	}

	// Player just ahead and we are faster: line up a rear ram.
	if (X > 300.f && X < 2000.f && FMath::Abs(Y) < 350.f)
	{
		if (!bRamming && RamDecisionCooldown <= 0.f)
		{
			bRamming = Rand.FRand() < Aggression * 0.6f;
			RamDecisionCooldown = 4.f;
		}
		if (bRamming && SpeedKmh > Player->GetForwardSpeedKmh() + 10.f)
		{
			OutLateral = PlayerLateral;
			return true;
		}
	}
	else
	{
		bRamming = false;
	}
	return false;
}

float UApexAIDriverComponent::ComputeRubberBand() const
{
	const AApexRaceGameMode* GM = GameMode.Get();
	if (!GM || GM->GetPhase() != EApexRacePhase::Racing)
	{
		return 0.f;
	}
	const float Gap = GM->GetProgressGapToPlayer(Vehicle); // + = we are ahead
	constexpr float DeadZone = 3000.f;                      // no help within 30 m: close racing is real racing
	float Behind = 0.f;
	if (Gap > DeadZone)
	{
		Behind = -(Gap - DeadZone);
	}
	else if (Gap < -DeadZone)
	{
		Behind = -(Gap + DeadZone);
	}
	return FMath::Clamp(Behind / FMath::Max(RubberBandRange, 1.f), -1.f, 1.f) * RubberBandMax;
}

bool UApexAIDriverComponent::UpdateNitro(float DeltaTime, float SpeedKmh, float TargetKmh, float TopKmh, float AbsSteer, float RubberBand)
{
	NitroCooldown -= DeltaTime;
	const float Amount = Vehicle->GetNitroAmount();
	const bool bStraight = TargetKmh >= TopKmh * 0.97f && AbsSteer < 0.3f && !bDriftCommitted && SpeedKmh > 60.f;

	// Released and waiting to re-tap inside the perfect window.
	if (bWaitingPerfect)
	{
		PerfectWaitTime += DeltaTime;
		if (!bStraight)
		{
			bWaitingPerfect = false;
			bNitroOn = false;
			return false;
		}
		if (Vehicle->IsPerfectWindowOpen() || PerfectWaitTime > 1.3f)
		{
			bWaitingPerfect = false;
			bNitroOn = true;
			NitroBurstTime = 0.f;
		}
		return bNitroOn;
	}

	if (bNitroOn)
	{
		NitroBurstTime += DeltaTime;
		if (!bStraight || Amount <= 0.01f)
		{
			bNitroOn = false;
			NitroCooldown = 0.6f;
			return false;
		}
		// Skilled drivers chain perfect nitros: let go, then re-tap when the bar pulses.
		if (!bAutopilot && NitroBurstTime > 1.1f && Amount > 0.15f && Rand.FRand() < DeltaTime * FMath::Lerp(0.f, 2.f, NormSkill()))
		{
			bNitroOn = false;
			bWaitingPerfect = true;
			PerfectWaitTime = 0.f;
			return false;
		}
		return true;
	}

	if (NitroCooldown > 0.f)
	{
		return false;
	}

	// Full bar with the player close: fire the shockwave even mid-corner.
	if (Amount >= 0.98f && bAllowTakedowns && !bAutopilot && Aggression > 0.5f && SpeedKmh > 80.f)
	{
		if (const AApexRaceGameMode* GM = GameMode.Get())
		{
			const AApexVehicle* Player = GM->GetPlayerVehicle();
			if (Player && Player != Vehicle && !Player->IsGhosted() &&
				FVector::DistSquared(Player->GetActorLocation(), Vehicle->GetActorLocation()) < FMath::Square(2500.f))
			{
				bNitroOn = true;
				NitroBurstTime = 0.f;
				return true;
			}
		}
	}

	if (!bStraight || (bAutopilot && Amount < 0.5f))
	{
		return false;
	}
	const bool bBehindPlayer = RubberBand > 0.01f;
	const float Threshold = bBehindPlayer ? FMath::Lerp(0.5f, 0.15f, NitroEagerness) : FMath::Lerp(0.8f, 0.35f, NitroEagerness);
	if (Amount >= Threshold || Amount >= 0.98f)
	{
		bNitroOn = true;
		NitroBurstTime = 0.f;
	}
	return bNitroOn;
}

bool UApexAIDriverComponent::UpdateStuck(float DeltaTime, float SpeedKmh, float DesiredSteer, float Throttle, const FVector& Fwd, const FVector& TrackFwd)
{
	const AApexRaceGameMode* GM = GameMode.Get();
	if (GM && !GM->HasRaceStarted())
	{
		return false;
	}

	// Reversing out of a wall.
	if (ReverseTimer > 0.f)
	{
		ReverseTimer -= DeltaTime;
		ApplyInputs(0.f, 1.f, RecoverSteer, false, false);
		if (ReverseTimer <= 0.f)
		{
			StuckTimer = 0.f;
		}
		return true;
	}

	const float AbsSpeed = FMath::Abs(SpeedKmh);
	if (Throttle > 0.5f && AbsSpeed < 6.f)
	{
		StuckTimer += DeltaTime;
	}
	else
	{
		StuckTimer = FMath::Max(0.f, StuckTimer - DeltaTime * 2.f);
	}

	if (AbsSpeed > 40.f)
	{
		GoodDrivingTimer += DeltaTime;
		if (GoodDrivingTimer > 5.f)
		{
			ReverseAttempts = 0;
		}
	}
	else
	{
		GoodDrivingTimer = 0.f;
	}

	// Facing the wrong way and not sorting it out: reset onto the track.
	if (FVector::DotProduct(Fwd, TrackFwd) < -0.2f && AbsSpeed < 50.f)
	{
		WrongWayTimer += DeltaTime;
	}
	else
	{
		WrongWayTimer = 0.f;
	}
	if (WrongWayTimer > 4.f)
	{
		WrongWayTimer = 0.f;
		StuckTimer = 0.f;
		Vehicle->RequestRespawn();
		return true;
	}

	if (StuckTimer > 1.3f)
	{
		StuckTimer = 0.f;
		if (++ReverseAttempts >= 3)
		{
			ReverseAttempts = 0;
			Vehicle->RequestRespawn();
			return true;
		}
		// Back up with opposite lock so the nose swings toward where we want to go.
		ReverseTimer = 1.1f;
		RecoverSteer = DesiredSteer >= 0.f ? -1.f : 1.f;
		ApplyInputs(0.f, 1.f, RecoverSteer, false, false);
		return true;
	}
	return false;
}
