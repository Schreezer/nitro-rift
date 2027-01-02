// NEON APEX — race flow, lap/position tracking, scoring (system 4: race).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "ApexTypes.h"
#include "Containers/Ticker.h"
#include "InputCoreTypes.h"
#include "ApexRaceGameMode.generated.h"

class FApexOnline;
class AApexVehicle;
class AApexTrack;
class AApexRaceGameState;
class AApexTrafficManager;
class UPrimitiveComponent;
class ACameraActor;
class APlayerController;

/** Internal per-racer progress state (not reflected). Index-aligned with AApexRaceGameMode::Vehicles. */
struct FApexRacerTrackState
{
	FApexRacerStanding Standing;
	float LastRaceDist = 0.f;     // last projected distance, relative to the start line, [0, L)
	float SplineDist = 0.f;       // last raw spline distance (for track queries)
	int32 LastCP = 0;             // index of the last checkpoint passed
	bool bStarted = false;        // crossed the start line for the first time
	float MissedTimer = 0.f;      // time spent beyond the skip window (missed-checkpoint resync)
	int32 FinishOrder = 0;
	bool bRivalPoseReceived = false; // per-slot smoothing resets on loss or reconnect
#if UE_BUILD_DEVELOPMENT && WITH_EDITOR
	FVector LabReference = FVector::ZeroVector;
#endif
	float GridHeightDelta = 0.f; // road crown at this lane relative to the player's lane
	int32 OnlinePlace = 0; // server classification, independent of local checkpoint order
	float StepPart = 1.f;         // how much of this step had passed when it reached the gate being counted, 0..1
};

/** Race-level events for the player that the vehicle itself cannot know about
 *  (Overtake, Shortcut, KnockdownCombo). Value: points for Overtake/Shortcut, combo count for KnockdownCombo. */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FApexRaceEventSignature, EApexScoreEvent, Event, float, Value);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FApexRacePhaseSignature, EApexRacePhase, NewPhase);
/** LapsCompleted is 1-based after the first lap; LapTime in seconds. */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FApexRaceLapSignature, int32, LapsCompleted, float, LapTime);

UCLASS()
class NEONAPEX_API AApexRaceGameMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	AApexRaceGameMode();

	static AApexRaceGameMode* Get(const UObject* WorldContext);

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer) override;

	// --- Contract API ---
	UFUNCTION(BlueprintCallable, Category = "Race") float GetRaceTime() const { return RaceTime; }
	/** 3, 2, 1, 0 = GO (shown for 1 s after the green light), -1 = none. */
	UFUNCTION(BlueprintCallable, Category = "Race") int32 GetCountdownNumber() const;
	UFUNCTION(BlueprintCallable, Category = "Race") EApexRacePhase GetPhase() const { return Phase; }
	UFUNCTION(BlueprintCallable, Category = "Race") void RestartRace();
	bool IsLaunchWindowOpen() const
	{
		return !bPerfectStartResolved && ((Phase == EApexRacePhase::Countdown && PhaseTime >= CountdownDuration - PerfectStartWindow)
			|| (Phase == EApexRacePhase::Racing && RaceTime <= PerfectStartWindow));
	}
	UFUNCTION(BlueprintCallable, Category = "Race") void QuitToMenu();
	UFUNCTION(BlueprintCallable, Category = "Race") int32 GetTotalLaps() const { return TotalLaps; }

	// --- Extra read API (race system) ---
	AApexVehicle* GetPlayerVehicle() const { return PlayerCar; }
	const TArray<TObjectPtr<AApexVehicle>>& GetVehicles() const { return Vehicles; }
	AApexRaceGameState* GetRaceGameState() const;
	AApexTrack* GetTrack() const { return Track; }
	float GetLapLength() const { return LapLength; }
	/** Unwrapped race progress in cm (laps * lap length + lap distance; negative on the grid). */
	float GetRacerProgress(const AApexVehicle* Vehicle) const;
	/** Vehicle progress minus player progress, cm. Positive = ahead of the player. 0 if unknown. */
	float GetProgressGapToPlayer(const AApexVehicle* Vehicle) const;
	int32 GetRacerPosition(const AApexVehicle* Vehicle) const;
	bool IsPlayerWrongWay() const { return bPlayerWrongWay; }
	int32 GetPlayerScore() const { return PlayerScore; }
	/** Player stunt tallies for the results screen (racing only, not the victory lap). */
	int32 GetPlayerDriftPoints() const { return PlayerDriftPoints; }
	int32 GetPlayerBestDrift() const { return PlayerBestDrift; }
	float GetPlayerBestAir() const { return PlayerBestAir; }
	int32 CampaignProgress(int32 EventIndex) const;
	int32 GetPlayerBarrelRolls() const { return PlayerBarrelRolls; }
	int32 GetPlayerOvertakes() const { return PlayerOvertakes; }
	int32 GetPlayerSmashes() const { return PlayerSmashes; }
	/** True once the results screen has been requested from the HUD. */
	bool AreResultsShown() const { return bResultsShown; }
	/** Seconds since GO (race time) when the race actually began; used by AI reaction delays. */
	bool HasRaceStarted() const { return Phase == EApexRacePhase::Racing || Phase == EApexRacePhase::Finished; }

	/** Called by UApexAIDriverComponent, which binds each AI car's OnScoreEvent. */
	void NotifyRacerScoreEvent(AApexVehicle* Vehicle, EApexScoreEvent Event, float Value);

	UPROPERTY(BlueprintAssignable, Category = "Race") FApexRaceEventSignature OnPlayerRaceEvent;
	UPROPERTY(BlueprintAssignable, Category = "Race") FApexRacePhaseSignature OnPhaseChanged;
	UPROPERTY(BlueprintAssignable, Category = "Race") FApexRaceLapSignature OnPlayerLapCompleted;

	/** What an event is worth: the one table the score, the HUD and the results use. */
	static int32 PointsFor(EApexScoreEvent Event, float Value);
	static constexpr int32 SmashPoints = 100;
	static constexpr int32 CleanLapPoints = 750;

	// --- Tuning ---
	UPROPERTY(EditDefaultsOnly, Category = "Race|Flow") float PreRaceDuration = 2.5f;
	UPROPERTY(EditDefaultsOnly, Category = "Race|Flow") float CountdownDuration = 3.f;
	UPROPERTY(EditDefaultsOnly, Category = "Race|Flow") float ResultsDelay = 4.5f;
	/** After the finish, any fresh key press goes on to the results once this many seconds have passed. The driving keys, which the
	 *  player may still be working at the line, count a second later. */
	UPROPERTY(EditDefaultsOnly, Category = "Race|Flow") float ResultsSkipAfter = 0.8f;
	UPROPERTY(EditDefaultsOnly, Category = "Race|Flow") float PerfectStartWindow = 0.25f;
	UPROPERTY(EditDefaultsOnly, Category = "Race|Progress") int32 MaxCheckpointSkip = 2;
	UPROPERTY(EditDefaultsOnly, Category = "Race|Score") float TakedownComboWindow = 10.f;

private:
	// Setup
	void SetupRace();
	void BuildCheckpoints();
	void SpawnRacers();
	AApexVehicle* SpawnRacer(int32 GridSlot, const FApexCarSpec& Spec, const FLinearColor& Paint, const FText& Name, bool bIsPlayer);
	void InitRacerTracking();
	void SpawnOrbitCamera();
	void PossessPlayerCar(APlayerController* PC);

	// Online races share the local drive simulation, never the career result path.
	bool bOnlineRace = false;
	bool bGridReady = false;
	FTransform FinishPose = FTransform::Identity;
	void UpdateOnlineRivals(const FApexOnline& Online, float DeltaSeconds);
	void SettleOnlineRace(const FApexOnline& Online);

	// Flow
	void EnterPhase(EApexRacePhase NewPhase);
	void StartRacing();
	void UpdateOrbitCamera(float DeltaSeconds);
	void UpdateFinishLens();
	void UpdateCountdown(float DeltaSeconds);
	void UpdatePerfectStart(float DeltaSeconds);
	bool IsPlayerThrottleHeld() const;
	void GrantPerfectStart();
	void OnPlayerFinished();
	void ShowResults();
	void BuildAndSubmitResult();
	bool WasSkipPressed() const;

	// -ApexFlowTest: scripted pause / wrong way / wreck checks, screenshots and the results click-through. Runs on the
	// core ticker so it keeps going while the game is paused.
	bool TickFlowTest(float DeltaTime);
	void FlowShot(const TCHAR* Name);
	FTSTicker::FDelegateHandle FlowTickHandle;
	double FlowRacingClock = -1.0;
	double FlowFinishClock = -1.0;
	double FlowResultsClock = -1.0;
	double FlowCountdownClock = -1.0;
	double FlowKeyUpAt = -1.0;
	FKey FlowHeldKey;
	int32 FlowStep = 0;

	// Progress
	void UpdateProgress(float DeltaSeconds);
	void UpdateRacer(FApexRacerTrackState& R, float DeltaSeconds);
	void ProcessForwardMove(FApexRacerTrackState& R, float From, float Delta);
	void PassCheckpoint(FApexRacerTrackState& R, int32 Index);
	void PassStartLine(FApexRacerTrackState& R);
	void UpdatePositions();
	void UpdateOvertakes(float DeltaSeconds);
	void UpdatePlayerShortcut(float DeltaSeconds);
	void UpdateWrongWay(float DeltaSeconds);
	float ToRaceDist(float SplineDist) const;
	float Wrap(float D) const;            // [0, L)
	float SignedWrap(float D) const;      // (-L/2, L/2]
	float CheckpointOffset(int32 FromIndex, int32 ToIndex) const; // forward cm from CP[From] to CP[To]
	FApexRacerTrackState* FindRacer(const AApexVehicle* Vehicle);
	const FApexRacerTrackState* FindRacer(const AApexVehicle* Vehicle) const;
	FApexRacerTrackState* PlayerRacer();

	// Score
	UFUNCTION() void HandlePlayerScoreEvent(EApexScoreEvent Event, float Value);
	void HandlePlayerVictim(AActor* Victim, bool bRival);
	void AwardPlayerRaceEvent(EApexScoreEvent Event, float Value);
	APlayerController* GetPlayerController() const;
	class AApexHUD* GetApexHUD() const;

	UPROPERTY() TObjectPtr<AApexTrack> Track;
	UPROPERTY() TObjectPtr<AApexVehicle> PlayerCar;
	UPROPERTY() TArray<TObjectPtr<AApexVehicle>> Vehicles;
	UPROPERTY() TObjectPtr<ACameraActor> OrbitCamera;
	UPROPERTY() TObjectPtr<AApexTrafficManager> TrafficManager;

	TArray<FApexRacerTrackState> Racers;           // stable order: index i matches Vehicles[i]
	TArray<int32> PositionOrder;          // scratch for sorting, sized once
	TArray<float> Checkpoints;            // race-relative distances, sorted, [0] = start line (0)

	FName TrackId;
	int32 TotalLaps = 3;
	int32 NumOpponents = 7;
	bool bTrafficEnabled = true;
	float LapLength = 100000.f;
	float StartLineDistance = 0.f;        // spline distance of the start/finish line

	EApexRacePhase Phase = EApexRacePhase::PreRace;
	float PhaseTime = 0.f;
	float RaceTime = 0.f;
	int32 LastCountdownNumber = -1;
	int32 FinishCounter = 0;

	// Orbit camera
	FVector GridCenter = FVector::ZeroVector;
	FVector GridForward = FVector::ForwardVector;
	FVector GridRight = FVector::RightVector;
	float GridRadius = 2600.f;
	bool bViewTargetAsserted = false;

	// Perfect start
	float ThrottlePressTime = -1.f;       // countdown PhaseTime of the current press, -1 = not held
	bool bThrottleWasHeld = false;
	bool bPerfectStartResolved = false;
	bool bThrottleHeldTooEarly = false;

	// Player tallies
	int32 PlayerScore = 0;
	int32 PlayerNearMisses = 0;
	int32 PlayerStunts = 0;
	int32 PlayerTakedowns = 0;
	int32 PlayerDriftPoints = 0;
	int32 PlayerBestDrift = 0;
	float PlayerBestAir = 0.f;
	int32 PlayerBarrelRolls = 0;
	int32 PlayerSpins = 0;
	int32 PlayerNitroCombos = 0;
	int32 PlayerBigAir = 0;
	int32 PlayerOvertakes = 0;
	int32 PlayerSmashes = 0;
	int32 LapWallHits = 0, LapWrecks = 0;   // car counters at the start of the lap: a clean lap pays
	float OvertakePaidAt[16] = {};         // race time each place was last paid for: swapping back and forth is one overtake
	int32 TakedownCombo = 0;
	float LastTakedownTime = -100.f;

	// Overtakes (with hysteresis so side-by-side flicker does not spam)
	int32 OvertakeRefPosition = 0;
	int32 PendingPosition = 0;
	float PendingPositionTimer = 0.f;

	// Shortcut detection (player)
	int32 PendingShortcut = INDEX_NONE;
	float PendingShortcutExpire = 0.f;
	float ShortcutOnTime = 0.f;
	int32 LastShortcutAwardLap = -1;
	int32 LastShortcutAwardIndex = INDEX_NONE;

	// Wrong way
	float WrongWayTimer = 0.f;
	bool bPlayerWrongWay = false;

	// Finish
	float ResultsTimer = 0.f;
	bool bResultsShown = false;
	bool bResultSubmitted = false;
	FApexRaceResult PendingResult;

	// The curtain: black behind the title card until the textures of the first shot are in, CurtainMax at most.
	bool IsSceneReady() const;
	void UpdateCurtain(float RealDt);
	bool bCurtain = false;
	float CurtainTime = 0.f;
	int32 ReadyFrames = 0;
	static constexpr float CurtainMax = 6.f;

	void LogResults() const;
	/** -ApexRestartTest: restarts the race out of every state (flyby, countdown, paused, wreck, air, finish), then quits to the menu. */
	void TickRestartTest();
	float ResultLogAt = -1.f;
	/** How the race was for the player, for the log: seconds with a rival within 60 m, with nobody within 150 m, and the leader's gap. */
	struct FCompany { float Close = 0.f, Alone = 0.f, AloneRun = 0.f, WorstAlone = 0.f, LeadSum = 0.f, LeadMax = 0.f, LeadFar = 0.f, T = 0.f; } Company;
	void UpdateCompany(float DeltaSeconds);

	// Warm-up behind the orbit shot: every effect the race can show is drawn once, too small to see, so its shaders and
	// pipelines are ready before the countdown. The countdown waits for that, WarmUpMaxHold at most.
	void StartWarmUp();
	void StopWarmUp();
	bool IsWarm(float RealDt);
	UPROPERTY(Transient) TArray<TObjectPtr<UPrimitiveComponent>> WarmUpParts;
	int32 WarmUpFrames = 0;
	int32 CalmFrames = 0;
	float WarmUpHold = 0.f;
	static constexpr float WarmUpMaxHold = 3.f;
};
