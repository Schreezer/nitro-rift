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
	// Nobody swipes off the line or in the first corner: a swipe or rear ram in the lap-1 pack at 10 s took the car
	// behind out too (run fvperf_h2: the player rammed at 307 m at 10.0 s; the first corners stack the whole field).
	AttackCooldown = Rand.FRandRange(14.f, 20.f);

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
		bAutoplayFlag = FParse::Param(Cmd, TEXT("ApexAutoplay"));
		bWreckLog = bAutoplayFlag || FParse::Param(Cmd, TEXT("ApexSetPieceLog"));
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
	T.bDrift = Vehicle && Vehicle->IsDrifting();
	TraceHead = (TraceHead + 1) % TraceLen;
	TraceCount = FMath::Min(TraceCount + 1, TraceLen);
}

void UApexAIDriverComponent::LogPack(float Dt)
{
	const AApexRaceGameMode* GM = GameMode.Get();
	PackTimer -= Dt;
	if (!GM || PackTimer > 0.f)
	{
		return;
	}
	PackTimer = 5.f;
	TArray<AApexVehicle*> Order;
	for (AApexVehicle* V : GM->GetVehicles())
	{
		if (V) { Order.Add(V); }
	}
	Order.Sort([GM](const AApexVehicle& A, const AApexVehicle& B) { return GM->GetRacerProgress(&A) > GM->GetRacerProgress(&B); });
	// Pairs that changed order since the last sample.
	for (int32 i = 0; i < Order.Num(); ++i)
	{
		for (int32 j = i + 1; j < Order.Num(); ++j)
		{
			const int32 Oi = PackOrder.IndexOfByKey(Order[i]), Oj = PackOrder.IndexOfByKey(Order[j]);
			PackSwaps += (Oi != INDEX_NONE && Oj != INDEX_NONE && Oi > Oj) ? 1 : 0;
		}
	}
	PackOrder.Reset();
	int32 Within50 = 0, Within150 = 0, Nitros = 0, Attacks = 0, Shortcuts = 0, Defends = 0;
	FString Gaps;
	for (AApexVehicle* V : Order)
	{
		PackOrder.Add(V);
		const float Gap = GM->GetProgressGapToPlayer(V) / 100.f;
		Gaps += V == Vehicle ? FString(TEXT(" [P]")) : FString::Printf(TEXT(" %+.0f"), Gap);
		if (V != Vehicle)
		{
			Within50 += FMath::Abs(Gap) < 50.f ? 1 : 0;
			Within150 += FMath::Abs(Gap) < 150.f ? 1 : 0;
			if (const UApexAIDriverComponent* AI = V->FindComponentByClass<UApexAIDriverComponent>())
			{
				Nitros += AI->NumNitros;
				Attacks += AI->NumAttacks;
				Shortcuts += AI->NumShortcuts;
				Defends += AI->NumDefends;
			}
		}
	}
	UE_LOG(LogApex, Log, TEXT("ApexAI: PACK t %.0f player %.0f km/h pos %d, rivals within 50 m %d, 150 m %d, swaps %d, rival nitros %d attacks %d defends %d shortcuts %d, gaps%s"),
		GM->GetRaceTime(), Vehicle->GetSpeedKmh(), Order.IndexOfByKey(Vehicle) + 1, Within50, Within150, PackSwaps, Nitros, Attacks, Defends, Shortcuts, *Gaps);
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
	UE_LOG(LogApex, Warning, TEXT("ApexAI: WRECK '%s'%s at %.0f m (lat %.1f m, z %.1f m) %.0f km/h, target %.0f, up.z %.2f, by %s, race %.1f s%s%s"),
		*Vehicle->RacerName.ToString(), Vehicle->IsPlayerCar() ? TEXT(" (player)") : TEXT(""), Track->GetDistanceAlongTrack(Loc) / 100.f,
		Track->GetLateralOffset(Loc) / 100.f, Loc.Z / 100.f, Vehicle->GetSpeedKmh(), TargetSpeedKmh, Vehicle->GetActorUpVector().Z, *By,
		GM ? GM->GetRaceTime() : 0.f, ActiveShortcut != INDEX_NONE ? TEXT(" [shortcut]") : TEXT(""), AttackTimer > 0.f ? TEXT(" [was attacking]") : TEXT(""));
	if (Other)
	{
		// Where the wrecker was (in our frame, at the moment of the wreck) and what it was doing: the victim's own trace
		// alone does not say whether it was rear-ended, side-swiped or cut across.
		const FVector Rel = Vehicle->GetActorTransform().InverseTransformPositionNoScale(Other->GetActorLocation());
		const FVector RelV = Vehicle->GetActorTransform().InverseTransformVectorNoScale(Other->GetVelocity() - Vehicle->GetVelocity());
		const UApexAIDriverComponent* OtherAI = Other->FindComponentByClass<UApexAIDriverComponent>();
		UE_LOG(LogApex, Log, TEXT("ApexAI:   wrecker '%s' rel x %.1f y %.1f m, rel v x %+.0f y %+.0f km/h, its %.0f km/h, target %.0f%s%s, D %.0f lat %.1f"),
			*Other->RacerName.ToString(), Rel.X / 100.f, Rel.Y / 100.f, RelV.X * ApexConst::CmsToKmh, RelV.Y * ApexConst::CmsToKmh, Other->GetSpeedKmh(),
			OtherAI ? OtherAI->GetTargetSpeedKmh() : -1.f, Other->GetNitroTier() == EApexNitroTier::Shockwave ? TEXT(" SHOCKWAVE") : (OtherAI && OtherAI->IsAttacking() ? TEXT(" ATTACKING") : TEXT("")),
			Other->IsAirborne() ? TEXT(" AIR") : TEXT(""), Track->GetDistanceAlongTrack(Other->GetActorLocation()) / 100.f, Track->GetLateralOffset(Other->GetActorLocation()) / 100.f);
		if (OtherAI)
		{
			OtherAI->LogTrace(Other->IsAirborne() ? TraceLen : 8);   // the wrecker's last ~1.6 s: was it braking, drifting, dodging?
		}
	}
	else
	{
		// "World" wrecks usually start with a knock: name whoever was near.
		TArray<AActor*> Cars;
		if (GM) { Cars.Append(GM->GetVehicles()); }
		if (const AApexTrafficManager* TM = Traffic.Get()) { Cars.Append(TM->GetCars()); }
		for (const AActor* A : Cars)
		{
			if (A && A != Vehicle && FVector::Dist(A->GetActorLocation(), Loc) < 3500.f)
			{
				const FVector Rel = Vehicle->GetActorTransform().InverseTransformPositionNoScale(A->GetActorLocation());
				UE_LOG(LogApex, Log, TEXT("ApexAI:   near: %s rel x %.1f y %.1f m, %.0f km/h"), *A->GetName(), Rel.X / 100.f, Rel.Y / 100.f, A->GetVelocity().Size() * ApexConst::CmsToKmh);
			}
		}
	}
	LogTrace(TraceLen);
	TraceCount = 0;
}

void UApexAIDriverComponent::LogTrace(int32 MaxSamples) const
{
	if (!Vehicle)
	{
		return;
	}
	for (int32 k = FMath::Min(TraceCount, MaxSamples); k >= 1; --k)
	{
		const FTraceSample& T = Trace[(TraceHead - k + TraceLen) % TraceLen];
		UE_LOG(LogApex, Log, TEXT("ApexAI:   %s t-%.1f D %.0f lat %.1f v %.0f tgt %.0f steer %+.2f thr %.2f brk %.2f%s%s"),
			*Vehicle->RacerName.ToString(), LifeTime - T.Time, T.Dist / 100.f, T.Lateral / 100.f, T.Kmh, T.TargetKmh, T.Steer,
			T.Throttle, T.Brake, T.bAir ? TEXT(" AIR") : TEXT(""), T.bDrift ? TEXT(" DRIFT") : TEXT(""));
	}
}

void UApexAIDriverComponent::ResetDrivingState()
{
	CurrentSteer = 0.f;
	AvoidWeight = 0.f;
	DefendTimer = DefendOffset = 0.f;
	RunDistance = BIG_NUMBER;   // the grid lane only counts off the line
	DriftPulseTimer = 0.f;
	bDriftCommitted = false;
	DriftCooldown = 0.5f;
	ActiveShortcut = INDEX_NONE;
	ShortcutSpline = nullptr;
	PendingShortcut = INDEX_NONE;
	bMergeTarget = false;
	AttackTimer = 0.f;
	bRamming = false;
	bNitroOn = false;
	bWaitingPerfect = false;
	StuckTimer = 0.f;
	ReverseTimer = 0.f;
	WrongWayTimer = 0.f;
	OutsideWallTimer = 0.f;
	bTrackPosValid = false;
}

void UApexAIDriverComponent::ApplyInputs(float Throttle, float Brake, float Steer, bool bHandbrake, bool bNitro)
{
	// The vehicle starts a drift on any brake input over 0.35 with more than 0.4 of steering, and a drifting car's brakes
	// only scrub 20 %: every "brake for the car ahead" or "too fast mid-corner, brake 0.5" while steering threw the car
	// sideways instead of slowing it. Rear-ends at 45-85 km/h of closing speed (the wrecker 60-120 km/h over its own
	// target), and cars sliding wide into the outside wall in the harbor right-hander at 1865 m and after the yard
	// rejoin (runs aiq_c4, airev_c, fvperf_h, aiq_h4). Below the trigger the brakes work at full strength.
	if (!bHandbrake && !bDriftCommitted && FMath::Abs(Steer) > 0.36f && Vehicle->GetForwardSpeedKmh() > 60.f)
	{
		Brake = FMath::Min(Brake, 0.32f);
	}
	LastThrottle = Throttle;
	LastBrake = Brake;
	Vehicle->SetThrottle(FMath::Clamp(Throttle, 0.f, 1.f));
	Vehicle->SetBrake(FMath::Clamp(Brake, 0.f, 1.f));
	Vehicle->SetSteering(FMath::Clamp(Steer, -1.f, 1.f));
	Vehicle->SetHandbrake(bHandbrake);
	Vehicle->SetNitroHeld(bNitro);
	Vehicle->SetAirRoll(0.f);
}

int32 UApexAIDriverComponent::GetLapIndex() const
{
	const AApexRaceGameMode* GM = GameMode.Get();
	if (!GM || !Vehicle || GM->GetLapLength() <= 0.f)
	{
		return INDEX_NONE;
	}
	const float Progress = GM->GetRacerProgress(Vehicle);
	return Progress < 0.f ? INDEX_NONE : FMath::FloorToInt(Progress / GM->GetLapLength());
}

bool UApexAIDriverComponent::IsRacingAutoplay() const
{
	if (!bAutopilot || !bAutoplayFlag || !Vehicle || !Vehicle->IsPlayerCar())
	{
		return false;
	}
	const AApexRaceGameMode* GM = GameMode.Get();
	const int32 Lap = GetLapIndex();
	return GM && Lap != INDEX_NONE && Lap < GM->GetTotalLaps();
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
	// -ApexAutoplay's test driver races at the pack's pace until the flag (it used to run the 85 % victory-lap pace from
	// GO: a slow car in the pack's path, ~150 s canyon laps, so its lap-2 shortcut fell outside a 200 s run).
	const bool bRacingAutoplay = IsRacingAutoplay();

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
	if (bRacingAutoplay)
	{
		LogPack(Dt);
	}
	LastDist = Dist;
	LastLateral = MyLateral;
	bTrackPosValid = true;

	// Airborne: wheels straight, throttle pinned; the vehicle auto-levels for the landing.
	if (Vehicle->IsAirborne())
	{
		CurrentSteer = FMath::FInterpTo(CurrentSteer, 0.f, Dt, 4.f);
		ApplyInputs(bReacting ? 0.f : 1.f, 0.f, CurrentSteer, false, bNitroOn);
		return;
	}

	if (RunDistance < 0.f)
	{
		RunDistance = 0.f;
		StartLateral = MyLateral;
	}
	RunDistance += FMath::Max(SpeedKmh, 0.f) * ApexConst::KmhToCms * Dt;
	BandNow = (bRubberBand && !bAutopilot) ? ComputeRubberBand() : 0.f;

	// ---------------------------------------------------------------- plan
	const float LookAhead = FMath::Clamp(800.f + SpeedCms * 0.45f, 800.f, 5000.f);
	float TargetKmh = PlanSpeedKmh(Dist, SpeedCms);

	FVector Target = FVector::ZeroVector;
	float ShortcutKmh = 0.f;
	const bool bOnShortcut = UpdateShortcut(Dist, Loc, Fwd, LookAhead, MyLateral, HalfWidth, Target, ShortcutKmh);
	// Grounded beyond the main road's wall line and not on a shortcut: the car went over a wall (a crest or a hit while
	// airborne) and is grinding along its far side, which ended in a wreck at the next wall end every time (runs aiq_h3,
	// perf_sweep_h, trk_h4: 9 wrecks at harbor 3578 m, behind the trench wall at the tunnel portal; aiq_c1: canyon 7031 m).
	// Reset onto the road after 1.5 s instead.
	if (!bOnShortcut && !Vehicle->IsAirborne() && FMath::Abs(MyLateral) > HalfWidth + 90.f)
	{
		OutsideWallTimer += Dt;
		if (OutsideWallTimer > 1.5f)
		{
			if (bWreckLog)
			{
				UE_LOG(LogApex, Log, TEXT("ApexAI: '%s' outside the wall at %.0f m (lat %.1f m): reset"), *Vehicle->RacerName.ToString(), Dist / 100.f, MyLateral / 100.f);
			}
			OutsideWallTimer = 0.f;
			Vehicle->RequestRespawn();
			return;
		}
	}
	else
	{
		OutsideWallTimer = 0.f;
	}
	if (ShortcutKmh > 0.f)
	{
		// On the shortcut: its own plan. Chosen but the fork still ahead: brake for its entry.
		TargetKmh = bOnShortcut ? ShortcutKmh : FMath::Min(TargetKmh, ShortcutKmh);
	}

	// Ramps ahead on the main road: hold a fixed line well before them and over the lip (no dodging, wander or
	// swipes): dead centre for big jumps and set-piece launch ramps, clear beside barrel rolls and kickers. Cars that
	// crossed a lip mid-swerve or on a ramp's edge flew off the landing deck, rolled off the barrel roll's low edge or
	// landed on the roof (run trk_h1).
	float RampLateral = 0.f;
	bool bBigJumpLine = false;
	float LipCapKmh = 0.f, ToLip = 0.f;
	const bool bRampLine = !bOnShortcut && FindRampLine(Dist, SpeedCms, RampLateral, bBigJumpLine, LipCapKmh, ToLip);
	if (bRampLine && LipCapKmh > 0.f)
	{
		const float CapCms = LipCapKmh * ApexConst::KmhToCms;
		const float LipDecel = FMath::Lerp(850.f, 1200.f, NormSkill());
		TargetKmh = FMath::Min(TargetKmh, FMath::Sqrt(CapCms * CapCms + 2.f * LipDecel * FMath::Max(ToLip, 0.f)) * ApexConst::CmsToKmh);
	}

	float AttackLateral = 0.f;
	const bool bAttacking = !bOnShortcut && !bRampLine && UpdateAttack(Dt, Loc, Fwd, Right, SpeedKmh, MyLateral, AttackLateral);

	// On a ramp line the lateral dodge is dropped, but the avoidance pass still runs for its speed caps (following
	// gap, boxed-in): with the whole pack funnelled onto one line and no gap control, lap-1 cars rear-ended each other
	// on the canyon jump-1 run-up and in the air (review run trk_rc1: 5 wrecks at 1000-1400 m on lap 1).
	// Jumps (big jumps and the shortcuts, which all have one): airborne cars cannot brake, so ComputeAvoidance also
	// limits how much faster than the car ahead we may be at the lip (run base0: RAZORBACK left canyon jump 2 at 283 km/h
	// behind a car doing 230 and landed in its boot).
	const float GapTime = bBigJumpLine ? 0.7f : 0.4f;
	const float TargetBeforeAvoid = TargetKmh;
	float PassLateral = 0.f;
	const float PassWeight = ComputeAvoidance(Loc, Fwd, Right, Vel, Dist, MyLateral, HalfWidth, TrackFwd, bAttacking, bRampLine, bBigJumpLine || bOnShortcut, GapTime, PassLateral, TargetKmh);
	// A rival ahead is what slows us (not a corner): brake for it even mid-corner, and never throw it into a drift.
	const bool bAvoidBraking = TargetKmh < TargetBeforeAvoid - 15.f;
	bHeldUp = bAvoidBraking;
	if (PassWeight > 0.f && !bRampLine)
	{
		// Pull out from where we are, not from wherever the last pass ended.
		AvoidLateral = AvoidWeight < 0.05f ? PassLateral : FMath::FInterpTo(AvoidLateral, PassLateral, Dt, 5.f);
	}
	AvoidWeight = FMath::FInterpTo(AvoidWeight, bRampLine ? 0.f : PassWeight, Dt, PassWeight >= 1.f ? 8.f : ((bRampLine || PassWeight > AvoidWeight) ? 3.5f : 1.2f));

	if (!bOnShortcut)
	{
		const float TargetDist = WrapDist(Dist + (bAttacking ? LookAhead * 0.55f : LookAhead));
		const float HalfWidthT = FMath::Max(Track->GetWidthAtDistance(TargetDist) * 0.5f, 400.f);
		// Lesser drivers wander off the ideal line a little, which also spreads the pack.
		const float Wander = FMath::Sin(LifeTime * 0.21f + LineWanderPhase) * 140.f * (1.1f - NormSkill());
		float Lateral = RampLateral;
		if (bAttacking)
		{
			Lateral = AttackLateral;
		}
		else if (bRampLine)
		{
			// Two cars reaching a jump side by side both steered for the centre and met at the lip (run base0: harbor 794 m).
			// Keep up to 3 m off the line for a car beside us.
			Lateral = FMath::Clamp(FMath::Clamp(RampLateral, LatMinAllowed, FMath::Max(LatMinAllowed, LatMaxAllowed)), RampLateral - 300.f, RampLateral + 300.f);
		}
		else
		{
			Lateral = Track->GetRacingLineOffset(TargetDist) + PersonalOffset + Wander;
			// Off the grid everyone keeps their own lane into the first corner instead of funnelling onto one line.
			const float Grid = 1.f - FMath::SmoothStep(20000.f, 75000.f, RunDistance);
			Lateral = FMath::Lerp(Lateral, StartLateral, Grid);
			Lateral += UpdateDefend(Dt, Dist, MyLateral, SpeedKmh, TargetBeforeAvoid > 0.9f * TopKmh);
			Lateral = FMath::Lerp(Lateral, AvoidLateral, AvoidWeight);
		}
		if (!bAttacking && !bBigJumpLine)
		{
			// Move across smoothly: a car sent from one wall to a line 11 m away crossed the road at 12 m/s, into whoever was
			// in between (runs v1: canyon 2917 m, 6527 m).
			const float MaxMove = 200.f + 0.1f * LookAhead;
			Lateral = FMath::Clamp(Lateral, MyLateral - MaxMove, MyLateral + MaxMove);
		}
		if (!bAttacking && !bRampLine)
		{
			// Never move our line onto a rival beside us or closing from behind (eased off it by a metre at most).
			const float Lo = FMath::Min(LatMinAllowed, MyLateral + 120.f), Hi = FMath::Max(LatMaxAllowed, MyLateral - 120.f);
			Lateral = Lo <= Hi ? FMath::Clamp(Lateral, Lo, Hi) : MyLateral;   // squeezed from both sides: hold
		}
		if (!bRampLine)
		{
			if (PendingShortcut != INDEX_NONE)
			{
				// Shortcut chosen: drift over to the fork side over the last 160 m, so the turn-in is not a lunge across
				// the road from the far lane.
				const float Bias = FMath::Clamp(1.f - (PendingToBranch - 6000.f) / 10000.f, 0.f, 1.f);
				Lateral = FMath::Lerp(Lateral, PendingSide * (HalfWidthT - 300.f), Bias);
			}
			else
			{
				// Forks and rejoins: the main road's wall is open on the shortcut side and comes back as a bare wall end
				// (where the two roads part, and just past the rejoin). Cars on the racing line (the outside of the
				// harbor right-hander after the yard fork) or swinging wide ran into it nose first (runs aiq_h4, stm_h1:
				// harbor 1865 m). Main-road cars keep 4.5 m off that edge there.
				for (int32 r = 1; r < Track->GetNumRoads(); ++r)
				{
					const FApexTrackRoad& Rd = Track->GetRoad(r);
					auto Near = [&](float D)
					{
						return WrapDist(D - Rd.BranchDistance + 2000.f) < Rd.ParallelLength + 14000.f
							|| WrapDist(D - Rd.RejoinDistance + Rd.ParallelLength + 3000.f) < Rd.ParallelLength + 5000.f;
					};
					if (Near(Dist) || Near(TargetDist))
					{
						const float Edge = HalfWidthT - 450.f;
						Lateral = Rd.Side < 0.f ? FMath::Max(Lateral, -Edge) : FMath::Min(Lateral, Edge);
					}
				}
			}
		}
		Lateral = FMath::Clamp(Lateral, -(HalfWidthT - 230.f), HalfWidthT - 230.f);
		Target = Track->GetTransformAtDistance(TargetDist, Lateral).GetLocation();
	}
	else if (bMergeTarget)
	{
		// Merging off a shortcut: never swing into a main-road car beside us (or closing from behind); give way to it
		// instead. Merging blind, the autoplay car took RAZORBACK out at the canyon rejoin (run aiq_c4: 2769 m).
		const float Lat = FMath::Clamp(MergeLateral, FMath::Min(LatMinAllowed, MyLateral), FMath::Max(LatMaxAllowed, MyLateral));
		if (FMath::Abs(Lat - MergeLateral) > 50.f)
		{
			Target = Track->GetTransformAtDistance(MergeRejoinDist, Lat).GetLocation();
			const float YieldKmh = MergeLateral > MyLateral ? LatMaxCarKmh : LatMinCarKmh;
			if (YieldKmh > 0.f)
			{
				TargetKmh = FMath::Min(TargetKmh, YieldKmh - 12.f);
			}
		}
	}

	else if (PassWeight >= 1.f)
	{
		// On a shortcut with a car dropping onto our tail: step aside within its lane.
		Target += FVector::CrossProduct(FVector::UpVector, (Target - Loc).GetSafeNormal2D()) * FMath::Clamp(PassLateral - MyLateral, -320.f, 320.f);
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
	const float Band = BandNow;
	TopSpeedMult = FMath::FInterpTo(TopSpeedMult, 1.f + Band, Dt, 0.6f);
	Vehicle->SetTopSpeedMultiplier(TopSpeedMult); // vehicle-system addition beyond the contract (clamped 0.8..1.2 there)
	float CapKmh = TopKmh;
	if (SpeedCapKmh > 0.f)
	{
		CapKmh = FMath::Min(CapKmh, SpeedCapKmh * (1.f + Band));
	}
	if (bAutopilot && !bRacingAutoplay)
	{
		CapKmh = FMath::Min(CapKmh, TopKmh * 0.85f); // relaxed victory lap (-ApexAutoplay races at the pack's pace)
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

	if (bDriftCommitted && bAvoidBraking)
	{
		// A rival ahead needs real brakes: a drift only scrubs 20 % of them.
		bDriftCommitted = false;
		DriftCooldown = 1.5f;
	}
	if (!bDriftCommitted && !bAvoidBraking && !bRivalAhead && !bRivalNear && DriftCooldown <= 0.f && SpeedKmh > 110.f && AbsSteer > 0.35f && Err < -20.f)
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
	else
	{
		// Brake, in a straight line or mid-corner (ApplyInputs keeps it under the vehicle's drift trigger while steering).
		// The old 1/40 gain trailed a falling target by 15-25 km/h all the way into the corner (runs aiq_h4: the yard
		// rejoin at 3005 m; fvperf_h: CINDER 45-110 km/h over its target when it rear-ended three cars).
		Brake = FMath::Clamp(-Err / 25.f, 0.2f, 1.f);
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
	// The rubber band reaches into the corners too: a leader that only gave up top speed still pulled away through them.
	const float CornerScale = FMath::Min(Skill * (1.f + 0.75f * BandNow), 1.06f) * ((bAutopilot && !IsRacingAutoplay()) ? 0.92f : 1.f);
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

bool UApexAIDriverComponent::FindRampLine(float Dist, float SpeedCms, float& OutLateral, bool& bOutBigJump, float& OutLipCapKmh, float& OutToLip) const
{
	bOutBigJump = false;
	OutLipCapKmh = 0.f;
	OutToLip = 0.f;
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
			bOutBigJump = F.Type == EApexTrackFeatureType::BigJump;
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
			// Set-piece launch ramps (the canyon billboard: lip 3 m before the line's end) have no speed governor, and
			// their flights grow with the square of the speed: off the billboard ramp at 320-350 km/h (nitro, rubber
			// band) cars flew 400+ m into the start arch (runs aiq_c1, aiq_c2, aiq_c4: 3 wrecks at 7031 m). At 270 the
			// flight is ~290 m and lands on the straight.
			const float ToLip = WrapDist((float)R.Y - 300.f - Dist);
			if (ToLip <= LineUp + (float)(R.Y - R.X))
			{
				OutLipCapKmh = 270.f;
				OutToLip = ToLip;
			}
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

	bMergeTarget = false;
	const float Decel = FMath::Lerp(850.f, 1200.f, NormSkill());
	const float SpeedCms = Vehicle->GetVelocity().Size();
	if (ActiveShortcut == INDEX_NONE)
	{
		// -ApexAutoplay's test driver takes every shortcut on even laps (lap 2, 4, ...) and never on the others, so a
		// 200 s autoplay run deterministically covers both the main road and the shortcuts from the chase camera.
		const bool bAutoplay = IsRacingAutoplay();
		if (!bAllowShortcuts && !bAutoplay)
		{
			PendingShortcut = INDEX_NONE;
			return false;
		}
		// Decide a braking distance (plus 60 m) before the fork, then brake for the shortcut's entry speed. Deciding 60 m
		// out, cars reached the canyon shortcut's tight entry bend at 190-200 km/h for ~110 and slid into the dividing
		// wall's nose (runs aiq_c2, aiq_c4, airev_c: 2048 m, three times).
		const float DecideRange = FMath::Clamp(SpeedCms * SpeedCms / (2.f * Decel) + 6000.f, 6000.f, 30000.f);
		int32 Idx = INDEX_NONE;
		if (Track->GetShortcutAhead(Dist, DecideRange, Idx) && Idx >= 0)
		{
			if (Idx != ConsideredShortcut)
			{
				ConsideredShortcut = Idx; // one roll per approach
				float Chance = bAutoplay ? (GetLapIndex() % 2 == 1 ? 1.f : 0.f) : FMath::Lerp(0.2f, 0.55f, NormSkill());
				if (AApexRaceGameMode* GM = GameMode.Get(); GM && !bAutoplay)
				{
					if (GM->GetProgressGapToPlayer(Vehicle) < -3000.f)
					{
						Chance += 0.2f; // behind the player: gamble on the shortcut
					}
					else if (BandNow < -0.1f)
					{
						Chance *= 0.25f; // well clear in front: stay on the road, in sight
					}
				}
				USplineComponent* S = Track->GetShortcutSpline(Idx);
				if (S && Rand.FRand() < Chance)
				{
					if (bWreckLog)
					{
						UE_LOG(LogApex, Log, TEXT("ApexAI: '%s'%s takes shortcut %d (lap %d)"), *Vehicle->RacerName.ToString(), bAutoplay ? TEXT(" (autoplay)") : TEXT(""), Idx, GetLapIndex() + 1);
					}
					PendingShortcut = Idx;
				}
			}
		}
		else
		{
			ConsideredShortcut = INDEX_NONE;
			PendingShortcut = INDEX_NONE;
		}
		if (PendingShortcut != INDEX_NONE)
		{
			USplineComponent* S = Track->GetShortcutSpline(PendingShortcut);
			float Branch = 0.f;
			PendingSide = 0.f;
			for (int32 r = 1; r < Track->GetNumRoads(); ++r)
			{
				if (Track->GetRoad(r).ShortcutIndex == PendingShortcut)
				{
					Branch = Track->GetRoad(r).BranchDistance;
					PendingSide = Track->GetRoad(r).Side >= 0.f ? 1.f : -1.f;
					break;
				}
			}
			if (!S || PendingSide == 0.f)
			{
				PendingShortcut = INDEX_NONE;
				return false;
			}
			const float Len = S->GetSplineLength();
			PendingToBranch = WrapDist(Branch - Dist);
			if (PendingToBranch > 6000.f)
			{
				const float ExitDist = Track->GetDistanceAlongTrack(S->GetLocationAtDistanceAlongSpline(Len, ESplineCoordinateSpace::World));
				const float EntryCms = ShortcutPlanCms(S, 0.f, Len, ExitDist, SpeedCms);
				// Too fast to make the entry even on full brakes (decided late, e.g. just respawned): stay on the main road.
				// (Full brakes are ~1420 cm/s2, plus 15 km/h of slack: braking to the plan trails it by a few km/h, and a
				// tighter test dropped the autoplay car's lap-2 shortcut 71 m out at 6 km/h over, run aiw_c1.)
				if (SpeedCms > FMath::Sqrt(EntryCms * EntryCms + 2.f * 1400.f * PendingToBranch) + 15.f * ApexConst::KmhToCms)
				{
					if (bWreckLog)
					{
						UE_LOG(LogApex, Log, TEXT("ApexAI: '%s' drops shortcut %d: %.0f km/h, %.0f m from the fork, entry %.0f km/h"), *Vehicle->RacerName.ToString(),
							PendingShortcut, SpeedCms * ApexConst::CmsToKmh, PendingToBranch / 100.f, EntryCms * ApexConst::CmsToKmh);
					}
					PendingShortcut = INDEX_NONE;
					return false;
				}
				OutSpeedCapKmh = FMath::Sqrt(EntryCms * EntryCms + 2.f * Decel * PendingToBranch) * ApexConst::CmsToKmh;
				return false;
			}
			ActiveShortcut = PendingShortcut;
			PendingShortcut = INDEX_NONE;
			ShortcutSpline = S;
			++NumShortcuts;
			ShortcutLength = Len;
			ShortcutExitDist = Track->GetDistanceAlongTrack(S->GetLocationAtDistanceAlongSpline(ShortcutLength, ESplineCoordinateSpace::World));
		}
		if (ActiveShortcut == INDEX_NONE)
		{
			return false;
		}
	}
	PendingShortcut = INDEX_NONE;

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
		bMergeTarget = true;
		MergeRejoinDist = RejoinDist;
		MergeLateral = FMath::Lerp(Near, Line, Blend);
		OutTarget = Track->GetTransformAtDistance(RejoinDist, MergeLateral).GetLocation();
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

	OutSpeedCapKmh = ShortcutPlanCms(S, Along, ShortcutLength, ShortcutExitDist, SpeedCms) * ApexConst::CmsToKmh;
	return true;
}

float UApexAIDriverComponent::ShortcutPlanCms(const USplineComponent* S, float Along, float Length, float ExitDist, float SpeedCms) const
{
	// Speed plan from the shortcut's own curvature (the main-spline table does not describe it), over the whole braking
	// horizon and on past the rejoin into the main road's table: it used to look 40 m ahead, so cars reached the
	// shortcut's last bend and the right-hander after the rejoin far too fast (run trk_h1).
	const float Decel = FMath::Lerp(850.f, 1200.f, NormSkill());
	const float LatAccel = 1800.f * Skill; // cm/s^2, arcade grip
	const float Horizon = FMath::Clamp(SpeedCms * SpeedCms / (2.f * Decel) + 2500.f, 3000.f, 22000.f);
	float MinCms = BigSpeed;
	for (float Ahead = 0.f; Ahead <= Horizon; Ahead += 1000.f)
	{
		const float S0 = Along + Ahead;
		float CornerCms = BigSpeed;
		if (S0 + 1000.f <= Length)
		{
			const FVector T0 = S->GetDirectionAtDistanceAlongSpline(S0, ESplineCoordinateSpace::World);
			const FVector T1 = S->GetDirectionAtDistanceAlongSpline(S0 + 1000.f, ESplineCoordinateSpace::World);
			const float Angle = FMath::Acos(FMath::Clamp(FVector::DotProduct(T0, T1), -1.f, 1.f));
			const float Kappa = Angle / 1000.f;
			CornerCms = Kappa > 1.e-6f ? FMath::Sqrt(LatAccel / Kappa) : BigSpeed;
		}
		else
		{
			CornerCms = Track->GetRecommendedSpeedKmh(WrapDist(ExitDist + FMath::Max(S0 - Length, 0.f))) * Skill * 0.85f * ApexConst::KmhToCms;
		}
		// Past the end the car is still swinging across onto the main road's lane (and over the yard merge's landing hop,
		// where it cannot brake): plan the main road's corners after the rejoin at 85 % of their speed with half the
		// braking, so the speed comes off on the straight shortcut before the merge. Yard jumpers reached the right-hander
		// after the harbor rejoin at 225-233 km/h for ~200 (runs perf_sweep_h, aiq_h3: 3005 m), and at 90 % still 20 over
		// its speed after the hop (run aiq_h4).
		const float DecelHere = S0 + 1000.f <= Length ? Decel : 0.5f * Decel;
		const float Allowed = FMath::Sqrt(CornerCms * CornerCms + 2.f * DecelHere * Ahead);
		MinCms = FMath::Min(MinCms, Allowed);
	}
	return MinCms;
}

float UApexAIDriverComponent::ComputeAvoidance(const FVector& Loc, const FVector& Fwd, const FVector& Right, const FVector& Vel,
	float MyDist, float MyLateral, float HalfWidth, const FVector& TrackFwd, bool bIgnorePlayer, bool bHoldLine, bool bJumpAhead, float GapTime, float& OutLateral, float& InOutTargetKmh)
{
	const float SpeedCms = Vel.Size();
	const float Range = 1500.f + SpeedCms * 1.1f;
	// How far ahead a slower car matters when we cannot get by: our whole braking distance at the drivers' trusted
	// rate (a 225 km/h car closing on a 120 km/h one needs ~155 m; Range is ~85 m there).
	constexpr float CloseDecel = 900.f;
	const float FarRange = FMath::Clamp(1500.f + SpeedCms * SpeedCms / (2.f * CloseDecel), Range, 40000.f);
	const float MyHalfWidth = Vehicle->GetSpec().BodyExtent.Y * 0.5f;
	const float RoomLeft = HalfWidth + MyLateral;   // to the left wall
	const float RoomRight = HalfWidth - MyLateral;  // to the right wall
	const bool bMeOnMain = FMath::Abs(MyLateral) < HalfWidth + 300.f;
	AApexVehicle* Player = GameMode.IsValid() ? GameMode->GetPlayerVehicle() : nullptr;
	const FVector TrackRight = Track->GetTransformAtDistance(MyDist).GetRotation().GetRightVector();
	const float MyLatVel = (float)FVector::DotProduct(Vel, TrackRight);

	// Everyone near us, placed in the track's frame where both cars are on the main road: X = distance along the track,
	// Y = lateral offset difference. Measured off our own heading, a car 20 m ahead in a 165 m right-hander sits ~1.2 m
	// "inside" and a yawed (drifting, swerving) car's frame swings further: the following-gap rule missed leaders in
	// corners, and the pack rear-ended each other in the harbor's descending right-hander and hairpin (run aiq_h0).
	struct FNear
	{
		float X = 0.f, Y = 0.f, Z = 0.f, OtherFwdCms = 0.f, Closing = 0.f, HalfW = 0.f;
		float LeadDecel = 0.f;       // cm/s^2 an AI rival is braking at (0 = not braking / unknown)
		float LeadTargetCms = 0.f;   // ...and the speed it is braking down to
		bool bAirborne = false;
		float LatRate = 0.f;         // lateral speed of the other car minus ours (cm/s, track-right +)
		float YPred = 0.f;           // Y once we reach it (at most 1.5 s out) at the current lateral closing rate
		bool bTraffic = false;
	};
	TArray<FNear, TInlineAllocator<16>> Near;
	auto Place = [&](const AActor* Other, const FVector& OtherVel, float OtherHalfWidth, bool bTraffic)
	{
		const FVector Rel = Other->GetActorLocation() - Loc;
		if (Rel.SizeSquared2D() > FMath::Square(FarRange + 1500.f) || FMath::Abs(Rel.Z) > 600.f)
		{
			return;
		}
		FNear N;
		N.Z = (float)Rel.Z;
		N.HalfW = OtherHalfWidth;
		N.bTraffic = bTraffic;
		if (const AApexVehicle* OV = bTraffic ? nullptr : Cast<AApexVehicle>(Other))
		{
			N.bAirborne = OV->IsAirborne();
		}
		bool bTrackFrame = false;
		const UApexAIDriverComponent* OAI = bTraffic ? nullptr : Other->FindComponentByClass<UApexAIDriverComponent>();
		if (OAI && OAI->LastBrake > 0.1f && OAI->Vehicle && !OAI->Vehicle->IsAirborne())
		{
			// What it is braking at (a drifting car's brakes scrub only 20 %) and for.
			const float BrakeDecel = 1.45f * 980.f * (OAI->Vehicle->IsDrifting() ? 0.2f : 1.f);
			N.LeadDecel = FMath::Max(BrakeDecel * OAI->LastBrake, 300.f);
			N.LeadTargetCms = OAI->TargetSpeedKmh * ApexConst::KmhToCms;
		}
		if (!bTraffic && bMeOnMain)
		{
			float OD = 0.f, OL = 0.f;
			if (!OAI || !OAI->GetTrackPos(OD, OL))
			{
				OD = Track->GetDistanceAlongTrack(Other->GetActorLocation());
				OL = Track->GetLateralOffset(Other->GetActorLocation());
			}
			const float DX = SignedWrapDist(OD - MyDist);
			if (FMath::Abs(OL) < HalfWidth + 300.f && FMath::Abs(DX) < FarRange + 1500.f)
			{
				N.X = DX;
				N.Y = OL - MyLateral;
				// Each car's speed along the road at its own spot: projected on our tangent, a leader 30 m round a
				// hairpin read ~40 % slow and the gap / closing caps braked for it.
				const FQuat OtherQ = Track->GetTransformAtDistance(OD).GetRotation();
				N.OtherFwdCms = (float)FVector::DotProduct(OtherVel, OtherQ.GetForwardVector());
				N.Closing = (float)FVector::DotProduct(Vel, TrackFwd) - N.OtherFwdCms;
				// A car cutting across the road (merging off a shortcut, a dodge) is in our lane by the time we get there:
				// judged on where it is now, a 230 km/h car found a merging one 100 km/h slower in its lane 0.5 s before
				// contact (run aiw_c2: canyon rejoin, 2892 m).
				N.LatRate = (float)FVector::DotProduct(OtherVel, OtherQ.GetRightVector()) - MyLatVel;
				if (DX > 0.f && N.Closing > 150.f)
				{
					N.YPred = N.Y + N.LatRate * FMath::Min(DX / N.Closing, 1.5f);
				}
				else
				{
					N.YPred = N.Y;
				}
				bTrackFrame = true;
			}
		}
		if (!bTrackFrame)
		{
			N.X = (float)FVector::DotProduct(Rel, Fwd);
			N.Y = (float)FVector::DotProduct(Rel, Right);
			N.OtherFwdCms = (float)FVector::DotProduct(OtherVel, Fwd);
			N.Closing = (float)FVector::DotProduct(Vel - OtherVel, Fwd);
			N.YPred = N.Y;
		}
		Near.Add(N);
	};

	if (AApexRaceGameMode* GM = GameMode.Get())
	{
		for (AApexVehicle* Other : GM->GetVehicles())
		{
			// Ghosted (just respawned) cars count too: they come back solid in a second or two, rolling at half their
			// old speed, and a car that had driven through the ghost at full speed rear-ended it the moment it turned
			// solid (run aiq_h0: VOLT respawned on the rooftop run-up and was hit again 1.4 s later).
			if (!Other || Other == Vehicle || Other->IsWrecked())
			{
				continue;
			}
			if (bIgnorePlayer && Other == Player)
			{
				continue;
			}
			Place(Other, Other->GetVelocity(), Other->GetSpec().BodyExtent.Y * 0.5f, false);
		}
	}
	if (AApexTrafficManager* TM = Traffic.Get())
	{
		for (AApexTrafficCar* Car : TM->GetCars())
		{
			if (Car && Car->IsActiveTraffic() && !Car->IsSmashed())
			{
				Place(Car, Car->GetVelocity(), Car->GetHalfExtent().Y, true);
			}
		}
	}

	// Rivals beside us (from our rear bumper to a car length ahead): a dodge must not swing into them. Side contact with
	// 4 m/s of lateral closing is a takedown, and cars dodging a slower leader used to cut across the car alongside
	// (run aiq_h0).
	// Behind us, the window grows by 2 s of the rival's closing speed: cars swinging across (a dodge, or just the racing
	// line moving over) cut in front of a faster car 10-20 m back, which then rear-ended them at 40-90 km/h (run aiq_c2:
	// 3 of 5 rear-ends). The same window bounds how far our line may move toward that side (LatMinAllowed / LatMaxAllowed).
	bool bLeftTaken = false, bRightTaken = false;
	LatMinAllowed = -BIG_NUMBER;
	LatMaxAllowed = BIG_NUMBER;
	LatMinCarKmh = LatMaxCarKmh = 0.f;
	bRivalAhead = bRivalNear = bJumpTraffic = bRivalInBlast = false;
	for (const FNear& N : Near)
	{
		if (N.bTraffic || FMath::Abs(N.Z) > 300.f)
		{
			continue;
		}
		bRivalNear |= FMath::Abs(N.X) < 2500.f && FMath::Abs(N.Y) < 1000.f;
		bRivalInBlast |= N.X * N.X + N.Y * N.Y < FMath::Square(850.f);
		if (N.X > 0.f && N.X < FMath::Max(3000.f, 1.5f * SpeedCms) && FMath::Abs(N.Y) < N.HalfW + MyHalfWidth + 340.f)
		{
			bRivalAhead = true;
		}
		// (2 s of its closing speed: a car merging off the canyon shortcut at ~100 km/h moved across in front of one 40-50 m
		// back at 230, outside a 1.5 s window, run aiw_c2.)
		const float Behind = 700.f + FMath::Max(-N.Closing, 0.f) * 2.f;
		// Closing sideways needs more room: a car sent to the line beside its neighbour got there at 4-8 m/s, overshot it
		// and hit (runs v4: harbor 540, 1725 and 2215 m, canyon 885 m).
		const float Clear = N.HalfW + MyHalfWidth + 90.f + FMath::Clamp(-N.LatRate * FMath::Sign(N.Y) * 0.45f, 0.f, 300.f);
		// (A car already straight behind us in our lane is its own gap rule's business.)
		// (Ahead too, as far as we close in 1.5 s: a car taking the apex across the nose of a slower one met its boot.)
		if (N.X > -Behind && N.X < 700.f + FMath::Max(N.Closing, 0.f) * 1.5f && !(N.X > 700.f && FMath::Abs(N.Y) < Clear) && !(N.X < -500.f && FMath::Abs(N.Y) < Clear))
		{
			if (FMath::Abs(N.Y) < Clear + 400.f)
			{
				(N.Y < 0.f ? bLeftTaken : bRightTaken) = true;
			}
			// Each of us may take half of the spare room between us: allowed all of it, two cars side by side both moved into
			// it at once and met in the middle (runs v1: harbor 3290 m, canyon 847, 1642 and 2507 m).
			if (N.Y < 0.f)
			{
				const float Bound = MyLateral + 0.5f * (N.Y + Clear + 40.f);
				if (Bound > LatMinAllowed)
				{
					LatMinAllowed = Bound;
					// (Only a car beside us is one to give way to by slowing; one closing from behind would run into us.)
					LatMinCarKmh = N.X > -350.f ? FMath::Max(N.OtherFwdCms * ApexConst::CmsToKmh, 1.f) : 0.f;
				}
			}
			else
			{
				const float Bound = MyLateral + 0.5f * (N.Y - Clear - 40.f);
				if (Bound < LatMaxAllowed)
				{
					LatMaxAllowed = Bound;
					LatMaxCarKmh = N.X > -350.f ? FMath::Max(N.OtherFwdCms * ApexConst::CmsToKmh, 1.f) : 0.f;
				}
			}
		}
	}
	// Room to pass on a side: the wall, or a car already there.
	const float LineLimit = HalfWidth - 230.f;
	auto RoomPast = [&](const FNear& N, float Side)
	{
		return !bMeOnMain || FMath::Abs(MyLateral + N.Y + Side * (N.HalfW + MyHalfWidth + 130.f)) <= LineLimit;
	};
	auto SideOpen = [&](float Side)
	{
		return !bHoldLine && (Side < 0.f ? (RoomLeft >= 450.f && !bLeftTaken) : (RoomRight >= 450.f && !bRightTaken));
	};

	float BestLateral = 0.f;
	float BestUrgency = 0.f;
	for (const FNear& N : Near)
	{
		const float X = N.X;
		const float Y = N.Y;
		const float LatClear = N.HalfW + MyHalfWidth + 90.f;
		if (X < 300.f && X > -500.f && !N.bTraffic && FMath::Abs(Y) < LatClear + 60.f && FMath::Abs(N.Z) < 300.f)
		{
			// Rival alongside (door to door, or its nose at our rear wheels): ease away from it. Side contact at speed is
			// a takedown, and the pack used to lean into each other in the corners (run trk_h1: 3 AI-on-AI wrecks).
			float Away = Y > 0.f ? -1.f : 1.f;
			if (!SideOpen(Away) && SideOpen(-Away))
			{
				Away = -Away;
			}
			const float Urgency = 0.5f;
			if (Urgency > BestUrgency)
			{
				BestUrgency = Urgency;
				BestLateral = MyLateral + Y + Away * (LatClear + 100.f);
			}
			if (X > 0.f && FMath::Abs(Y) < LatClear - 30.f)
			{
				// Its rear wheels at our front ones: drop back half a length rather than lean on its rear quarter.
				InOutTargetKmh = FMath::Min(InOutTargetKmh, N.OtherFwdCms * ApexConst::CmsToKmh - 6.f);
			}
			continue;
		}
		if (N.bAirborne && X < -300.f && X > -7000.f && N.Closing < -100.f && FMath::Abs(Y) < LatClear + 80.f && X > N.Closing * 4.5f)
		{
			// A car in the air behind us, coming down on our tail: it can neither brake nor steer, so get out from under it.
			const float Out = Y > 0.f ? -1.f : 1.f;
			const float Side = RoomPast(N, Out) ? Out : -Out;
			BestUrgency = 1.f;
			BestLateral = MyLateral + Y + Side * (LatClear + 80.f);
			continue;
		}
		if (X < 0.f || X > FarRange || FMath::Abs(N.Z) > 500.f)
		{
			continue;
		}
		// Rival in our lane (or overlapping it): keep GapTime (0.5 s; 1 s before big jumps) of gap. A leader braking for a
		// corner was rear-ended at 10-20 km/h of closing speed, which the takedown rules count as a wreck (run trk_c1: 4 of
		// 12 AI-on-AI wrecks).
		// (Opposite signs: our paths cross before we reach it.)
		const float YLane = N.YPred * Y < 0.f ? 0.f : (FMath::Abs(N.YPred) < FMath::Abs(Y) ? N.YPred : Y);
		if (!N.bTraffic && FMath::Abs(YLane) < LatClear - 20.f)
		{
			const float Gap = 600.f + GapTime * SpeedCms;
			const float OtherFwdKmh = N.OtherFwdCms * ApexConst::CmsToKmh;
			if (X < Gap)
			{
				// Held up inside the gap with a side open: pull out and pass (the TTC dodge below only fires once we close
				// in, and the gap cap stops us closing in, so without this the pack queued behind every slower car).
				const float Out = (Y > 0.f) ? -1.f : 1.f;
				const float PassSide = (SideOpen(Out) && RoomPast(N, Out)) ? Out : ((SideOpen(-Out) && RoomPast(N, -Out)) ? -Out : 0.f);
				if (PassSide != 0.f && InOutTargetKmh > OtherFwdKmh + 4.f && 0.7f > BestUrgency)
				{
					BestUrgency = 0.7f;
					BestLateral = MyLateral + Y + PassSide * (LatClear + 60.f);
				}
				// A leader on the brakes: aim under where it will be in 0.3 s, not where it is. The correction is gentle
				// (0.6 km/h per metre short): at 2 km/h per metre every car in a queue braked harder than the one in front,
				// and the pack crawled round 190 km/h corners at 110-130 (runs base0).
				const float LeadKmh = OtherFwdKmh - N.LeadDecel * 0.3f * ApexConst::CmsToKmh;
				const float Short = Gap - X;
				const float TooClose = FMath::Max(700.f + 0.1f * SpeedCms - X, 0.f);
				InOutTargetKmh = FMath::Min(InOutTargetKmh, LeadKmh - 2.f - FMath::Min(Short * 0.006f + TooClose * 0.03f, 40.f));
			}
			else if (N.LeadDecel > 0.f)
			{
				// The leader is braking (for a corner, or for a car ahead of it): get down to its target speed within the
				// gap plus the road it covers while braking. Matching only its current speed, followers reached it with
				// 60-140 km/h in hand when it braked hard (runs aiq_c4: 3976 m; airev_c: 4074 m; both 0.5-0.7 s after the
				// leader went to full brake).
				const float VL = FMath::Max(N.OtherFwdCms, 0.f);
				const float VT = FMath::Clamp(N.LeadTargetCms, 0.f, VL);
				const float DL = (VL * VL - VT * VT) / (2.f * N.LeadDecel);
				const float DB = (X - Gap) + DL;
				InOutTargetKmh = FMath::Min(InOutTargetKmh, FMath::Sqrt(VT * VT + 2.f * 1100.f * DB) * ApexConst::CmsToKmh);
			}
			if (bJumpAhead)
			{
				bJumpTraffic |= X < 12000.f;
				// Neither car can brake or steer for the next 2-3 s: take the gap down over longer than that.
				const float AllowCms = FMath::Max(N.OtherFwdCms, 0.f) + FMath::Max(X - 1000.f, 0.f) / 4.f;
				InOutTargetKmh = FMath::Min(InOutTargetKmh, AllowCms * ApexConst::CmsToKmh);
			}
			if (X >= Gap && N.Closing > 0.f)
			{
				// Closing on it from further back: we may arrive at most sqrt(2 a d) faster than it. With no way past
				// (holding a ramp line, or boxed in by walls and cars) that envelope ends at the gap at a gentle 7 m/s2;
				// with a side open it is only the emergency floor (10 m/s2, to a 0.2 s gap) under the dodge. Cars closing
				// at 60-100 km/h (boost pads, landings, a leader braking for a corner) used to reach the gap far too fast to
				// stop (run aiq_c1: 4 rear-end wrecks at +60..+98 km/h).
				const bool bBlocked = !(SideOpen(-1.f) && RoomPast(N, -1.f)) && !(SideOpen(1.f) && RoomPast(N, 1.f));
				const float A = bBlocked ? CloseDecel : 1000.f;
				const float D = FMath::Max(X - (bBlocked ? Gap : 500.f + 0.2f * SpeedCms), 0.f);
				const float AllowCms = FMath::Max(N.OtherFwdCms, 0.f) + FMath::Sqrt(2.f * A * D);
				InOutTargetKmh = FMath::Min(InOutTargetKmh, AllowCms * ApexConst::CmsToKmh);
			}
		}
		if (N.bTraffic && FMath::Abs(YLane) < LatClear - 20.f && N.Closing < 1200.f)
		{
			// Stuck behind a civilian: stay off its bumper. A nudge below the smash speed is a hit on an immovable (kinematic)
			// body, which threw the racer across the road into the wall (runs v2 / v3: harbor 2193 m twice).
			const float Room = 1100.f + 0.15f * SpeedCms;
			if (X < Room)
			{
				InOutTargetKmh = FMath::Min(InOutTargetKmh, N.OtherFwdCms * ApexConst::CmsToKmh - FMath::Min((Room - X) * 0.03f, 30.f));
			}
		}
		if (X > Range || FMath::Abs(Y) > LatClear + 150.f)
		{
			continue;
		}
		const float Closing = N.Closing;
		if (Closing < 150.f)
		{
			continue;
		}
		const float TTC = FMath::Max(X - 450.f, 0.f) / Closing;
		if (TTC > 2.8f)
		{
			continue;
		}
		const float Urgency = 1.f - TTC / 2.8f;

		// Pass on the side away from it, unless that side is a wall or a car already there; neither: stay behind.
		float Side = (Y > 0.f) ? -1.f : 1.f;
		if (!SideOpen(Side) || !RoomPast(N, Side))
		{
			Side = -Side;
		}
		const bool bCanPass = (SideOpen(Side) && RoomPast(N, Side)) || N.bTraffic;
		if (bCanPass && Urgency > BestUrgency)
		{
			BestUrgency = Urgency;
			BestLateral = MyLateral + Y + Side * (LatClear + 60.f);
		}

		// Boxed in with no time (or no room) to get by: match its pace. Hard-chargers just plough through traffic, and so
		// does everyone holding a ramp line: matching a 100 km/h civilian's pace on the harbor rooftop run-up left cars
		// crawling onto the lip with the pack arriving behind them at 230+ (run aiq_h0: 2 wrecks at 946 / 993 m). A
		// smashed civilian costs a racer ~10% of its speed and no wreck.
		// Boxed in by rivals too (no side open): civilians matched at 75-80 km/h on the harbor climb stacked the pack up
		// behind them and the queue rear-ended (run aiq_h3: 2 wrecks at 730 m).
		const bool bPlough = N.bTraffic && (Aggression > 0.8f || bHoldLine || (!SideOpen(-1.f) && !SideOpen(1.f)));
		if (!bPlough && (TTC < 0.7f || !bCanPass) && FMath::Abs(Y) < LatClear * 0.9f)
		{
			const float OtherFwdKmh = N.OtherFwdCms * ApexConst::CmsToKmh;
			InOutTargetKmh = FMath::Min(InOutTargetKmh, OtherFwdKmh - 3.f + TTC * 30.f);
		}
	}

	OutLateral = BestLateral;
	return FMath::Clamp(BestUrgency * 1.6f, 0.f, 1.f);
}

float UApexAIDriverComponent::UpdateDefend(float DeltaTime, float Dist, float MyLateral, float SpeedKmh, bool bStraight)
{
	DefendCooldown -= DeltaTime;
	DefendTimer -= DeltaTime;
	const AApexRaceGameMode* GM = GameMode.Get();
	const AApexVehicle* Player = GM && !bAutopilot && Aggression > 0.45f ? GM->GetPlayerVehicle() : nullptr;
	if (Player && DefendCooldown <= 0.f && bStraight && SpeedKmh > 120.f && !Player->IsWrecked())
	{
		const FVector PL = Player->GetActorLocation();
		const float Behind = SignedWrapDist(Dist - Track->GetDistanceAlongTrack(PL));
		const float Closing = Player->GetForwardSpeedKmh() - SpeedKmh;
		// One early move across to cover the side it is coming on, while there is still room for it to react.
		if (Behind > 1400.f + FMath::Max(Closing, 0.f) * 45.f && Behind < 5000.f && Closing > 2.f && Closing < 60.f)
		{
			const float PlayerLat = Track->GetLateralOffset(PL);
			if (FMath::Abs(PlayerLat - MyLateral) > 120.f)
			{
				DefendSide = PlayerLat > MyLateral ? 1.f : -1.f;
				DefendTimer = FMath::Lerp(1.f, 2.2f, Aggression);
				++NumDefends;
			}
			DefendCooldown = FMath::Lerp(9.f, 5.f, Aggression);
		}
	}
	DefendOffset = FMath::FInterpTo(DefendOffset, DefendTimer > 0.f ? DefendSide * 280.f : 0.f, DeltaTime, 2.5f);
	return DefendOffset;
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

	// A squeeze leans in and stops at the player's door: the short aim offset keeps the closing speed under the
	// side-wreck limit, so it costs the player road and speed, not the car. A slam steers through the player.
	const auto AttackAim = [&]() -> float
	{
		if (bAttackSlam)
		{
			return PlayerLateral + AttackSide * 160.f;
		}
		return MyLateral + FMath::Clamp(PlayerLateral - AttackSide * 190.f - MyLateral, -110.f, 110.f);
	};

	if (AttackTimer > 0.f)
	{
		AttackTimer -= DeltaTime;
		// Out of reach, or our tail is ahead of the player's nose: cutting across there only wrecks us.
		if (X > 900.f || X < -250.f)
		{
			AttackTimer = 0.f;
			return false;
		}
		OutLateral = AttackAim();
		return true;
	}

	// Alongside: roll for a side swipe.
	if (AttackCooldown <= 0.f && X > -200.f && X < 450.f && FMath::Abs(Y) > 150.f && FMath::Abs(Y) < 650.f)
	{
		const float ChancePerSecond = Aggression * FMath::Lerp(0.8f, 1.8f, NormSkill());
		if (Rand.FRand() < ChancePerSecond * DeltaTime)
		{
			AttackSide = (PlayerLateral >= MyLateral) ? 1.f : -1.f;
			bAttackSlam = Rand.FRand() < Aggression * 0.3f;
			AttackTimer = FMath::Lerp(0.5f, 0.8f, Aggression) * (bAttackSlam ? 1.f : 2.f);
			++NumAttacks;
			AttackCooldown = FMath::Lerp(22.f, 11.f, Aggression) + Rand.FRandRange(0.f, 5.f);
			OutLateral = AttackAim();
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
	return Behind < 0.f
		? FMath::Max(Behind / FMath::Max(RubberBandLeadRange, 1.f), -1.f) * RubberBandLeadMax
		: FMath::Min(Behind / FMath::Max(RubberBandRange, 1.f), 1.f) * RubberBandMax;
}

bool UApexAIDriverComponent::UpdateNitro(float DeltaTime, float SpeedKmh, float TargetKmh, float TopKmh, float AbsSteer, float RubberBand)
{
	NitroCooldown -= DeltaTime;
	const float Amount = Vehicle->GetNitroAmount();
	const bool bStraight = TargetKmh >= TopKmh * 0.97f && !bJumpTraffic && AbsSteer < 0.3f && !bDriftCommitted && SpeedKmh > 60.f;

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

	// A full bar goes off as a shockwave, which wrecks every rival within 7 m: wait for clear air (the player is fair game below).
	if (Amount >= 0.98f && bRivalInBlast)
	{
		return false;
	}

	// Full bar with the player inside the shockwave's knock-back ring (but not so close that it is simply wrecked):
	// fire it, even mid-corner.
	if (Amount >= 0.98f && bAllowTakedowns && !bAutopilot && Aggression > 0.5f && SpeedKmh > 80.f)
	{
		if (const AApexRaceGameMode* GM = GameMode.Get())
		{
			const AApexVehicle* Player = GM->GetPlayerVehicle();
			if (Player && Player != Vehicle && !Player->IsGhosted() &&
				FMath::IsWithin((float)FVector::Dist(Player->GetActorLocation(), Vehicle->GetActorLocation()), 750.f, 1250.f))
			{
				bNitroOn = true;
				NitroBurstTime = 0.f;
				return true;
			}
		}
	}

	// Nothing to gain behind a car we cannot get past: a full bar fires as a shockwave, which used to push the car on at
	// full thrust for 2.2 s with the brakes locked on, straight into the leader (4 of 9 wrecks in runs base0).
	// A leader well clear of the player saves it for when the player is back in sight.
	if (!bStraight || bHeldUp || bJumpTraffic || RubberBand < -0.1f || (bAutopilot && Amount < 0.5f))
	{
		return false;
	}
	const bool bBehindPlayer = RubberBand > 0.01f;
	const float Threshold = bBehindPlayer ? FMath::Lerp(0.5f, 0.15f, NitroEagerness) : FMath::Lerp(0.8f, 0.35f, NitroEagerness);
	if (Amount >= Threshold || Amount >= 0.98f)
	{
		++NumNitros;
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
