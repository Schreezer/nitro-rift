// NEON APEX — rival driver brain (system 4: race). Drives its owner AApexVehicle through the
// vehicle's public input setters only. AI cars are unpossessed pawns; no AIController is used.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "ApexTypes.h"
#include "ApexAIDriverComponent.generated.h"

class AApexVehicle;
class AApexTrack;
class AApexRaceGameMode;
class AApexTrafficManager;
class USplineComponent;

UCLASS(ClassGroup = (Apex), meta = (BlueprintSpawnableComponent))
class NEONAPEX_API UApexAIDriverComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UApexAIDriverComponent();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Skill 0.85..1.05 (corner speed, braking point, line accuracy, nitro technique).
	 *  Aggression 0..1 (takedown swipes, rams, traffic avoidance). PersonalOffset: cm added to the racing line. */
	void SetPersonality(float InSkill, float InAggression, float InPersonalOffset);
	/** Autopilot: used on the player's car after the finish line. No takedowns, no rubber band, no score forwarding. */
	void SetAutopilot(bool bInAutopilot);
	/** Hard cap on cruising speed (km/h), e.g. to keep a faster class car fair. 0 = no cap. */
	void SetSpeedCapKmh(float InCapKmh) { SpeedCapKmh = InCapKmh; }

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI") float Skill = 0.95f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI") float Aggression = 0.5f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI") float PersonalOffset = 0.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI") float SpeedCapKmh = 0.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI") bool bAllowShortcuts = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI") bool bAllowTakedowns = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI") bool bRubberBand = true;
	/** Rubber band strength: +/- this fraction of top speed at RubberBandRange cm from the player. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI") float RubberBandMax = 0.10f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI") float RubberBandRange = 22000.f;
	/** Leaders ease off more, and sooner, than the back of the field speeds up: the player always has someone to chase. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI") float RubberBandLeadMax = 0.13f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "AI") float RubberBandLeadRange = 11000.f;

	// Read-only state (debug / HUD)
	float GetTargetSpeedKmh() const { return TargetSpeedKmh; }
	bool IsOnShortcut() const { return ActiveShortcut != INDEX_NONE; }
	bool IsAttacking() const { return AttackTimer > 0.f || HuntTimer > 0.f; }
	/** For test runs: what this driver has done since GO. */
	void GetCounts(int32& Attacks, int32& Contacts, int32& Defends, int32& Drafts, int32& NitroBursts, int32& ShortcutsTaken, int32& Mistakes) const
	{
		Attacks = NumAttacks; Contacts = NumStrikes; Defends = NumDefends; Drafts = NumDrafts; NitroBursts = NumNitros; ShortcutsTaken = NumShortcuts; Mistakes = NumMistakes;
	}
	bool IsAutopilot() const { return bAutopilot; }
	/** This tick's main-spline distance and lateral offset (cm), shared so rivals can place us without a spline query. */
	bool GetTrackPos(float& OutDist, float& OutLateral) const
	{
		OutDist = LastDist;
		OutLateral = LastLateral;
		return bTrackPosValid;
	}

private:
	UFUNCTION() void HandleScoreEvent(EApexScoreEvent Event, float Value);
	UFUNCTION() void HandleRespawned();
	/** -ApexSetPieceLog / -ApexAutoplay: logs where and how the car wrecked, with its last ~3 s of driving. */
	UFUNCTION() void HandleWrecked(AActor* ByWhom);
	/** -ApexAutoplay: every 5 s, how close the race is around the player (gaps, position changes, nitro and attack counts). */
	void LogPack(float Dt);
	void RecordTrace(float Dt, float Dist, float Lateral, float SpeedKmh);
	/** Logs the newest MaxSamples trace samples (oldest first), e.g. the wrecker's side of a wreck. */
	void LogTrace(int32 MaxSamples) const;

	bool ResolveRefs();
	void ApplyInputs(float Throttle, float Brake, float Steer, bool bHandbrake, bool bNitro);
	void ResetDrivingState();

	float WrapDist(float D) const;
	float SignedWrapDist(float D) const;
	float NormSkill() const { return FMath::Clamp((Skill - 0.85f) / 0.2f, 0.f, 1.f); }
	/** Lap index (0 = first lap) of this car, or INDEX_NONE before the line / without a game mode. */
	int32 GetLapIndex() const;
	/** -ApexAutoplay's autopilot on the player car while the race is still on (not the post-finish victory lap). */
	bool IsRacingAutoplay() const;

	/** Max speed (km/h) we can carry right now so we can still slow down for every corner within the braking horizon. */
	float PlanSpeedKmh(float Dist, float SpeedCms) const;
	/** Updates shortcut commitment; returns true and the pursuit target if following a shortcut. While a shortcut is
	 *  chosen but its fork is still beyond 60 m it returns false with OutSpeedCapKmh = the speed to brake down to. */
	bool UpdateShortcut(float Dist, const FVector& Loc, const FVector& Fwd, float LookAhead, float MainLateral, float MainHalfWidth, FVector& OutTarget, float& OutSpeedCapKmh);
	/** Fastest speed (cm/s) at Along on shortcut S that still slows for its bends (and the main road's after the rejoin). */
	float ShortcutPlanCms(const USplineComponent* S, float Along, float Length, float ExitDist, float SpeedCms) const;
	/** True while a main-road ramp (big jump, roll, kicker, set-piece launch line) is close ahead or under us; OutLateral = the line to hold (centre, or clear beside rolls / kickers).
	 *  OutLipCapKmh > 0: the speed to be at by the lip, OutToLip cm ahead. */
	bool FindRampLine(float Dist, float SpeedCms, float& OutLateral, bool& bOutBigJump, float& OutLipCapKmh, float& OutToLip) const;
	/** Passing / dodging line for cars and traffic we are closing on: OutLateral (track offset, cm) to steer for, returning
	 *  how much of it to use (0 = keep our own line, 1 = all of it). Also limits the target speed when held up. */
	float ComputeAvoidance(const FVector& Loc, const FVector& Fwd, const FVector& Right, const FVector& Vel, float MyDist, float MyLateral, float HalfWidth,
		const FVector& TrackFwd, bool bIgnorePlayer, bool bHoldLine, bool bJumpAhead, float GapTime, float& OutLateral, float& InOutTargetKmh);
	/** Extra lateral offset (cm) that covers the player closing in from behind on a straight (aggressive drivers). */
	float UpdateDefend(float DeltaTime, float Dist, float MyLateral, float SpeedKmh, bool bStraight);
	/** Going for the player: first the hunt (get alongside: speed up to it, or drop back to it), then the strike (lean on its door,
	 *  or a slam). Returns true and a lateral target while either is on. */
	bool UpdateAttack(float DeltaTime, const FVector& Loc, float Dist, float SpeedKmh, float MyLateral, float HalfWidth, float& OutLateral, float& InOutTargetKmh);
	/** In the hole behind a rival on a straight: OutLateral = its line. False once it is time to pull out and pass. */
	bool UpdateDraft(float DeltaTime, float Dist, float MyLateral, float SpeedKmh, bool bStraight, float& OutLateral);
	/** Drivers slip now and then, the lesser ones more often: brake late and run wide, lift, or let the tail step out. */
	void UpdateMistakes(float DeltaTime, bool bAllowed);
	float ComputeRubberBand() const;   // -RubberBandMax..+RubberBandMax (+ = behind, go faster)
	bool UpdateNitro(float DeltaTime, float SpeedKmh, float TargetKmh, float TopKmh, float AbsSteer, float RubberBand);
	bool UpdateStuck(float DeltaTime, float SpeedKmh, float DesiredSteer, float Throttle, const FVector& Fwd, const FVector& TrackFwd);

	UPROPERTY() TObjectPtr<AApexVehicle> Vehicle;
	UPROPERTY() TObjectPtr<AApexTrack> Track;
	TWeakObjectPtr<AApexRaceGameMode> GameMode;
	TWeakObjectPtr<AApexTrafficManager> Traffic;
	TWeakObjectPtr<USplineComponent> ShortcutSpline;

	FRandomStream Rand;
	bool bAutopilot = false;
	bool bScoreBound = false;
	bool bRespawnBound = false;
	float TrafficRetryTimer = 0.f;

	// Personality, rolled at BeginPlay
	float ReactionTime = 0.2f;
	float DriftLove = 0.5f;          // chance to drift a tight corner
	float NitroEagerness = 0.5f;     // lower bar threshold before burning
	float LineWanderPhase = 0.f;

	// Driving state
	float TargetSpeedKmh = 0.f;
	float CurrentSteer = 0.f;
	float AvoidLateral = 0.f;       // passing / dodging line (track offset, cm) and how much of it is blended in
	float AvoidWeight = 0.f;
	float StartLateral = 0.f;       // grid lane, held off the line and blended into the racing line over the first corner
	float RunDistance = -1.f;       // cm driven since GO (-1 = not started)
	float BandNow = 0.f;            // this tick's rubber band, also applied to corner speeds
	// Lateral band (track offsets, cm) we may steer into this tick without squeezing a rival beside us or one closing
	// from behind; set by ComputeAvoidance.
	float LatMinAllowed = -BIG_NUMBER;
	float LatMaxAllowed = BIG_NUMBER;
	float LatMinCarKmh = 0.f;       // road speed of the rival beside us that set LatMinAllowed / LatMaxAllowed (0 = none, or it is behind)
	float LatMaxCarKmh = 0.f;
	bool bRivalAhead = false;       // a rival close ahead in or near our lane (no deliberate drift: the brakes stop working)
	float LifeTime = 0.f;
	float LastDist = 0.f;
	float LastLateral = 0.f;
	bool bTrackPosValid = false;

	// Drift
	float DriftPulseTimer = 0.f;
	float DriftCooldown = 0.f;
	bool bDriftCommitted = false;
	int32 DriftDecisionSerial = -1;  // corner id we already rolled for

	// Shortcut
	int32 ActiveShortcut = INDEX_NONE;
	int32 ConsideredShortcut = INDEX_NONE;
	float ShortcutLength = 0.f;
	float ShortcutExitDist = 0.f;    // main-spline distance where the shortcut rejoins
	int32 PendingShortcut = INDEX_NONE;  // chosen, fork still more than 60 m ahead: braking for its entry
	float PendingToBranch = 0.f;
	float PendingSide = 0.f;
	bool bMergeTarget = false;       // this tick's shortcut target is the main road's merge lane
	float MergeRejoinDist = 0.f;
	float MergeLateral = 0.f;

	// Attack
	float AttackTimer = 0.f;
	float AttackCooldown = 4.f;
	float AttackSide = 0.f;
	/** This attack is a full swipe that can take the player out, not a squeeze. */
	bool bAttackSlam = false;
	float HuntTimer = 0.f;
	float HuntHold = 0.f;            // s the hunt has been waiting: over a jump, through a shortcut, past a car in between
	float GrudgeTimer = 0.f;         // the player took this driver out: it comes for the player, for so long
	float HuntX = 0.f, HuntY = 0.f;   // where the hunted player was last seen (log)

	// Slipstream
	float DraftTimer = 0.f;          // s spent in this tow
	float DraftCooldown = 0.f;
	float SlingTimer = 0.f;          // > 0: just pulled out of a tow, use the nitro
	bool bPassIsOvertake = false;    // the passing line comes from "held up behind a rival", not from an imminent hit

	// Mistakes
	enum class ESlip : uint8 { None, LateBrake, Lift, Wide };
	ESlip Slip = ESlip::None;
	float SlipTimer = 0.f;
	float NextSlip = 30.f;
	float SlipSide = 1.f;

	// Defence
	float DefendTimer = 0.f;
	float DefendCooldown = 6.f;
	float DefendOffset = 0.f;
	float DefendSide = 0.f;

	// Nitro
	bool bRivalNear = false;        // a rival within a few car lengths in any direction (no deliberate drift)
	bool bRivalInBlast = false;     // a rival inside the shockwave's wreck radius
	bool bJumpTraffic = false;      // a jump ahead with a rival close in front of us: no boost
	bool bHeldUp = false;           // a car ahead (not a corner) is what limits our speed
	bool bNitroOn = false;
	float NitroBurstTime = 0.f;
	bool bWaitingPerfect = false;
	float PerfectWaitTime = 0.f;
	float NitroCooldown = 0.f;

	// Rubber band: eased top-speed multiplier pushed to the vehicle
	float TopSpeedMult = 1.f;

	// Wreck diagnostics (-ApexSetPieceLog / -ApexAutoplay)
	struct FTraceSample
	{
		float Time = 0.f, Dist = 0.f, Lateral = 0.f, Kmh = 0.f, TargetKmh = 0.f, Steer = 0.f, Throttle = 0.f, Brake = 0.f;
		bool bAir = false;
		bool bDrift = false;
	};
	static constexpr int32 TraceLen = 16;   // 0.2 s apart: the last ~3 s
	FTraceSample Trace[TraceLen];
	int32 TraceHead = 0;
	int32 TraceCount = 0;
	float TraceTimer = 0.f;
	bool bWreckLog = false;
	bool bAutoplayFlag = false;     // -ApexAutoplay on the command line (the director's test autopilot)
	bool bWreckBound = false;
	float PackTimer = 0.f;
	int32 PackSwaps = 0;            // position changes among all racers since GO (sampled every 5 s)
	TArray<TWeakObjectPtr<AApexVehicle>> PackOrder;
	int32 NumNitros = 0, NumAttacks = 0, NumStrikes = 0, NumShortcuts = 0, NumDefends = 0, NumDrafts = 0, NumMistakes = 0;
	float LastThrottle = 0.f;
	float LastBrake = 0.f;

	// Stuck recovery
	float StuckTimer = 0.f;
	float ReverseTimer = 0.f;
	float RecoverSteer = 0.f;
	int32 ReverseAttempts = 0;
	float GoodDrivingTimer = 0.f;
	float WrongWayTimer = 0.f;
	float CrawlTimer = 0.f;         // hardly moving with the race on, reversing out of walls included
	float OutsideWallTimer = 0.f;   // grounded beyond the main road's wall line, not on a shortcut
};
