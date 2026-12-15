// Test/demo director driven by command-line flags. Lets the lead verify builds without a human driver.
//   -ApexAutoplay            race: an AI autopilot drives the player car from GO
//   -ApexQuickRace           menu: jump straight into a race after ~1.5 s
//   -ApexTrack=<id>          select track before the race (menu or race)
//   -ApexCar=<id>            select car
//   -ApexOpponents=<n>       number of rivals
//   -ApexLaps=<n>            lap override
//   -ApexShotEvery=<sec>     take a screenshot every N seconds (Saved/Screenshots/...)
//   -ApexShotPrefix=<name>   screenshot filename prefix (default "apex")
//   -ApexQuitAfter=<sec>     exit the game after N seconds in this map
//   -ApexTimeDilation=<x>    global time dilation (speed up soak tests)
//   -ApexPerfLog             log frame / game / render / GPU ms (avg, p95) every 5 s
//   -ApexBeautyShots         race: fly a fixed list of cameras (defined from track points, so before/after
//                            shots match), screenshot each without HUD, then quit
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ApexDirector.generated.h"

UCLASS(NotPlaceable)
class NEONAPEX_API AApexDirector : public AActor
{
	GENERATED_BODY()
public:
	AApexDirector();

	/** Spawns a director if any -Apex* flag is present. Call from game mode BeginPlay. */
	static AApexDirector* MaybeSpawn(UWorld* World, bool bIsRaceMap);

	/** Applies -ApexTrack/-ApexCar/-ApexOpponents/-ApexLaps to the game instance (safe to call repeatedly). */
	static void ApplySelectionFlags(UObject* WorldContext);

	static bool WantsAutoplay();

	virtual void Tick(float DeltaSeconds) override;

private:
	bool bRaceMap = false;
	bool bAutoplayAttached = false;
	bool bQuickRaceFired = false;
	float Elapsed = 0.f;
	float ShotEvery = 0.f;
	float NextShot = 0.f;
	float QuitAfter = 0.f;
	float FlagTimeDilation = 1.f; // -ApexTimeDilation, re-applied whenever slow-mo / restarts reset dilation to 1
	int32 ShotIndex = 0;
	FString ShotPrefix;

	void TryAttachAutoplay();

	// Beauty shots
	bool bBeauty = false;
	bool bBeautyDone = false;
	int32 BeautyIndex = -1;
	float BeautyTimer = 0.f;
	bool bBeautyShotTaken = false;
	UPROPERTY(Transient) TObjectPtr<class ACameraActor> BeautyCam;
	void TickBeauty(float RealDt);

	// Perf log
	bool bPerfLog = false;
	float PerfWindow = 0.f;
	int32 PerfSpikeProfiles = 0;
	float LastSpikeProfileTime = -100.f;
	TArray<float> PerfFrameMs, PerfGameMs, PerfRenderMs, PerfGpuMs;
	void TickPerf(float RealDt);
};
