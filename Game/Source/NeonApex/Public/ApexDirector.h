// Test/demo director driven by command-line flags. Lets the lead verify builds without a human driver.
//   -ApexAutoplay            race: an AI autopilot drives the player car from GO
//   -ApexQuickRace           menu: jump straight into a race after ~1.5 s
//   -ApexTrack=<id>          select track before the race (menu or race)
//   -ApexCar=<id>            select car
//   -ApexOpponents=<n>       number of rivals
//   -ApexLaps=<n>            lap override
//   -ApexNoTraffic           no race traffic cars
//   -ApexShotEvery=<sec>     take a screenshot every N seconds (Saved/Screenshots/...)
//   -ApexShotPrefix=<name>   screenshot filename prefix (default "apex")
//   -ApexShotRes=<W>x<H>     screenshot size (e.g. 2560x1440). Default: -ResX/-ResY. When the window is not that size
//                            the shot goes through HighResShot, which renders the view at exactly W x H.
//   -ApexQuitAfter=<sec>     exit the game after N seconds in this map
//   -ApexTimeDilation=<x>    global time dilation (speed up soak tests)
//   -ApexPerfLog             log frame / game / render / GPU ms (avg, p95, p99, max) and the player's lap position
//                            every 5 s, every hitch (> 100 ms frame), and a whole-run summary (avg, 1% low, worst
//                            5 s windows) when -ApexQuitAfter ends the run
//   -ApexPerfSweep=<file>    with -ApexPerfLog: A/B console-variable sweep. Each line of the file is
//                            "label | apply cmds | undo cmds" (commands split by ';'; an empty undo restores every
//                            cvar the apply line set to its previous value). Slots of 3 s alternate
//                            baseline, variant 1, baseline, variant 2, ... and each variant's GPU / frame delta
//                            against the two baseline slots around it is logged ("ApexPerfSweep:")
//   -ApexBeautyShots         race: fly a fixed list of cameras (defined from track points, so before/after
//                            shots match), screenshot each without HUD, then quit
//   -ApexBeautyOnly=a,b      beauty run: shoot only the named cameras
//   -ApexBeautySettle=<sec>  beauty run: seconds each camera renders before its shot (default 5; the first gets 6)
//   -ApexBeautyProbe         beauty run: log what the camera sits inside, what blocks the car / look target, and the
//                            pooled lights lit at each shot
//   -ApexLensTest            beauty run: after the cameras, four extra shots that chase a flyer and a side-traffic car
//                            with the lens clearance on and off (checks the life layer hides and restores them)
//
// Window size: the engine shrinks a -windowed -ResX/-ResY window that does not fit the desktop work area (on a
// 1496x967-point Retina desktop 1920x1080 becomes 1280x720, and GameUserSettings then saves 1280x720). The director
// asks for the -ResX/-ResY size again once the game is up (r.setres, which skips that fit); if the window still is
// not that size, shots fall back to HighResShot. -ForceRes on the command line also skips the fit from the start.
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

	// Lens-clearance test (-ApexLensTest), run after the beauty cameras
	bool bLensTest = false;
	bool bInLensTest = false;
	int32 LensPhase = -1;
	float LensTimer = 0.f;
	bool bLensShotTaken = false;
	/** Returns true when the test is finished. */
	bool TickLensTest(float RealDt);

	/** Screenshot at the requested size (see -ApexShotRes). Name is a bare file name in the screenshot folder. */
	void TakeShot(const FString& Name, bool bShowUI);
	/** True while a requested screenshot has not been captured yet. */
	static bool ShotPending();

	// Perf log
	bool bPerfLog = false;
	float PerfWindow = 0.f;
	int32 PerfSpikeProfiles = 0;
	float LastSpikeProfileTime = -100.f;
	TArray<float> PerfFrameMs, PerfGameMs, PerfRenderMs, PerfGpuMs;
	TArray<float> PerfAllFrameMs;                 // whole run (after warm-up), for the summary's 1% low
	struct FPerfWindow { float StartS; float AvgMs; float P99Ms; float MaxMs; float GpuMs; float StartM; float EndM; };
	TArray<FPerfWindow> PerfWindows;
	float PerfWindowStartS = 0.f;
	float PerfWindowStartM = -1.f;
	bool bPerfStarted = false;
	bool bPerfSummaryLogged = false;
	void TickPerf(float RealDt);
	void LogPerfSummary();
	/** Player car's distance along the main loop in metres, or -1. */
	float PlayerLapMetres() const;

	// Perf sweep (-ApexPerfSweep)
	struct FSweepVariant { FString Label; TArray<FString> Apply; TArray<FString> Undo; };
	TArray<FString> SweepAutoUndo;              // "cvar value" lines that restore what an empty-undo variant changed
	TArray<FSweepVariant> SweepVariants;
	int32 SweepSlot = -1;                         // even = baseline, odd = variant (SweepSlot / 2) % Num
	float SweepSlotTime = 0.f;
	double SweepGpuSum = 0.0, SweepFrameSum = 0.0;
	int32 SweepSamples = 0;
	float SweepPrevBaseGpu = -1.f, SweepPrevBaseFrame = -1.f;
	int32 SweepPendingVariant = -1;              // variant waiting for the next baseline slot
	float SweepPendingGpu = 0.f, SweepPendingFrame = 0.f, SweepPendingM = 0.f;
	void LoadSweep();
	void TickSweep(float RealDt);
	void RunCommands(const TArray<FString>& Cmds);
};
