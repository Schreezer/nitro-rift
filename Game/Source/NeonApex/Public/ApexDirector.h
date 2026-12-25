// Test/demo director driven by command-line flags. Lets the lead verify builds without a human driver.
//   -ApexAutoplay            race: an AI autopilot drives the player car from GO
//   -ApexQuickRace           menu: jump straight into a race after ~1.5 s
//   -ApexTrack=<id>          select track before the race (menu or race)
//   -ApexCar=<id>            select car
//   -ApexOpponents=<n>       number of rivals
//   -ApexLaps=<n>            lap override
//   -ApexNoTraffic           no race traffic cars
//   -ApexShotEvery=<sec>     take a screenshot every N seconds (Saved/Screenshots/...)
//   -ApexSeqAt=<m,m,..>      race: when the player passes these lap distances (metres), save -ApexSeqFrames=<n> (default 60)
//                            consecutive frames on a fixed -ApexSeqFps=<f> (default 60) step, for flicker / motion checks.
//   -ApexSeqTime=<s,s,..>    the same, triggered by seconds since the race map loaded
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
//   -ApexPerfAB=<file>       with -ApexPerfLog: the same file, compared a few frames at a time in A-B-B-A groups
//                            (optional 4th field: frames per block, default 12; use 40 for Lumen, lights and anything
//                            that rebuilds components). The summary logs "ApexPerfAB: RESULT" with 95% intervals. Trust
//                            a line only when its interval excludes 0 and [null] reads within 0.1 ms.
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

	// Consecutive-frame capture (-ApexSeqAt / -ApexSeqTime): every rendered frame is saved while the game runs on a fixed step
	struct FSequence { bool bMetres = true; float At = 0.f; bool bDone = false; };
	TArray<FSequence> Sequences;
	int32 SeqFrames = 60;
	float SeqFps = 60.f;
	int32 SeqActive = INDEX_NONE;
	int32 SeqFrame = 0;
	int32 SeqSkip = 0;
	float SeqLastMetres = -1.f;
	float SeqSavedMinDt = 0.0005f, SeqSavedMaxDt = 0.4f;
	void LoadSequences();
	void SetSequenceStep(bool bOn);
	void TickSequences();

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
	TArray<float> PerfAllGpuMs;
	TMap<int32, int32> PerfLines;   // lines shaded -> frames                  // GPU + upscaler, whole run
	float PerfIgnoreUntil = 0.f;                 // no samples while a dump or a screenshot is in flight
	void TickPerf(float RealDt);
	void LogPerfSummary();
	/** Player car's distance along the main loop in metres, or -1. */
	float PlayerLapMetres() const;

	// Perf sweep (-ApexPerfSweep)
	struct FSweepVariant { FString Label; TArray<FString> Apply; TArray<FString> Undo; int32 BlockFrames = 12; int32 Rejected = 0; TArray<float> Diff[4]; TArray<float> BaseGpu; };
	TArray<FString> SweepAutoUndo;              // "cvar value" lines that restore what an empty-undo variant changed
	TArray<FSweepVariant> SweepVariants;
	int32 SweepSlot = -1;                         // even = baseline, odd = variant (SweepSlot / 2) % Num
	float SweepSlotTime = 0.f;
	TArray<float> SweepGpu, SweepFrame;
	float SweepPrevBaseGpu = -1.f, SweepPrevBaseFrame = -1.f;
	int32 SweepPendingVariant = -1;              // variant waiting for the next baseline slot
	float SweepPendingGpu = 0.f, SweepPendingFrame = 0.f, SweepPendingM = 0.f;
	void LoadSweep();
	void TickSweep(float RealDt);

	// Interleaved A/B (-ApexPerfAB): same variants, a few frames at a time
	bool bPerfAB = false;
	int32 ABLine = 0, ABBlock = 0, ABFrame = 0;
	TArray<float> ABSamples[4];                  // gpu, frame, rhi thread, game thread
	float ABBlockGpu[4] = { 0.f, 0.f, 0.f, 0.f };
	TArray<float> ABValue;                       // [side * 4 + metric], mean of the side's two blocks
	void TickPerfAB(float RealDt, float GpuTotalMs);
	void LogPerfAB();
	void RunCommands(const TArray<FString>& Cmds);
};
