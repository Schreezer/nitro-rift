// NITRO RIFT - procedural car audio (system 2: FX & audio).
//
// A USynthComponent that renders one car on the audio thread, layered like a sampled arcade engine:
//   engine: timed combustion strokes, bank imbalance, collector reflections, muffler, intake and exhaust flow,
//           or an electric motor with reduction gear and cooling air. apex.Audio.EngineOld selects the legacy synth.
//   forced induction: turbo whine + hiss with spool, blow-off with compressor flutter, supercharger whine;
//   gearbox: per-profile gear count and ratio spacing, ignition-cut "brap" on upshift, rev-matched downshift blips,
//            rev limiter, overrun crackle pops;
//   tyres and body: drift squeal (two resonant bands + chirp tone), road roll noise, metal-on-wall scrape, nitro jet
//            rush; and (player only) a two-band wind rush with gusts.
// Each car id maps to an engine profile (FApexEngineProfile), falling back on class / body style.
// The game thread reads the owning AApexVehicle every tick and pushes targets through atomics; the audio thread
// smooths them per sample. No allocation and no UObject access on the audio thread.
// Player car: 2D. AI cars: spatialized with an attenuation override, distance-culled, Doppler-shifted, and only the
// MaxAudibleAIEngines closest ones render at all.
#pragma once

#include "CoreMinimal.h"
#include "Components/SynthComponent.h"
#include "ApexSfx.h"
#include "ApexTypes.h"
#include <atomic>
#include "ApexEngineAudioComponent.generated.h"

class AApexVehicle;
class APlayerCameraManager;
class UPrimitiveComponent;

// @portable-begin
/** Sound character of one engine. All levels are linear 0..~1. */
struct FApexEngineProfile
{
	const char* Name;
	float IdleRpm;
	float RedlineRpm;
	float FiringOrder;     // firings per crank revolution (cylinders / 2)
	int32 NumCyl;
	int32 NumGears;
	float GearStep;        // speed ratio between consecutive gears (0.7 close .. 0.8 long)
	float Unevenness;      // per-cylinder amplitude imbalance (burble)
	float HalfOrder;       // sub at half the firing frequency
	float PulseWidth;      // exhaust pulse width 0.1..0.5 (narrow = raspier)
	float Formant1;        // exhaust resonances (Hz)
	float Formant2;
	float FormantQ;
	float Bright;          // base low-pass (Hz)
	float BrightLoad;      // extra low-pass at full load (Hz)
	float Rasp;
	float Drive;
	float Mech;
	float TurboWhine;
	float SuperWhine;      // supercharger / hybrid-motor whine locked to rpm
	float Bov;
	float BovFlutter;
	float Pops;
	float Electric;        // 1 = electric motor voice instead of the combustion layers
	float Level;
};

namespace ApexEngineProfiles
{
	enum EId : int32 { Rally4, MuscleV8, Flat6, TurboDrift4, V10, V12GT, SuperV8, RaceV8, V12Thunder, Electric, Num };
	const FApexEngineProfile& Get(int32 Index);
}

/** Per-sample targets (smoothed inside the core). */
struct FApexEngineTargets
{
	float Rpm01 = 0.1f;
	float Load = 0.f;      // throttle (with nitro boost), 0..1
	float Nitro = 0.f;     // nitro jet intensity 0..1 (any tier)
	float Perfect = 0.f;   // perfect tier: a singing, rising afterburner tone on top of the jet
	float Shock = 0.f;     // shockwave tier: a pulsing sub growl and crackle under the jet
	float Spool = 0.f;     // turbo spool 0..1
	float Skid = 0.f;
	float Wind = 0.f;
	float Road = 0.f;
	float Scrape = 0.f;
	float Gain = 0.f;
	float Pitch = 1.f;
	float JetMix = 1.f;    // level of the nitro jet layer alone (the sample layer turns it down when it plays its own)
	bool bOld = false;
};

/** Pressure waves in the collector and the inlet, plus the motor / reduction gear on the EV. */
struct FApexMotorVoice
{
	void Control(int32 Id, const FApexEngineTargets& S, float Load, float SR, int32 Frames);
	float Fire(const FApexEngineProfile& P, float Noise, float Load, float Cut, float Crack, ApexDsp::FRng& Rng);
	float Motor(float Noise, float Load, float Speed);

	// One return from the open end and a shorter tap from the expansion chamber.
	static constexpr int32 PipeSize = 2048;
	float Pipe[PipeSize] = {};
	int32 Head = 0, Cylinder = 0;
	float Travel = 0.f, Tap = 0.f, Phase = 1.f, Step = 0.f, Span = 1.f, Offset = 0.f;
	float Charge = 1.f, Width = 1.f, Drift = 0.f, Rev = 0.f;
	float Mean = 0.f, Flushing = 0.f, Flow = 0.f, ReturnLp = 0.f, OutLp = 0.f;
	float KMean = 0.f, KPipe = 0.f, KFlow = 0.f, KOutlet = 0.f, NoiseGain = 0.f;
	float Rotor[4] = {};
	ApexDsp::FSvf Can, Throat, Inlet, Air;
	int32 Voice = 0;
};

/** One car's synth. Offline-renderable: Init, SetProfile, then Render blocks. */
struct FApexEngineSynthCore
{
	void Init(float InSampleRate, uint32 Seed, bool bRival = false);
	void SetProfile(int32 Index);
	/** Mono. Event counters: each increment fires one gear shift / overrun-pop burst / blow-off. */
	void Render(float* Out, int32 NumFrames, const FApexEngineTargets& Tg, uint32 ShiftCount, uint32 PopCount, uint32 BovCount);
	int32 GetProfile() const { return WantedProfile; }

private:
	void ResetVoice();
	void Select(int32 Id);
	void RenderBlock(float* Out, int32 NumFrames, const FApexEngineTargets& Tg, uint32 ShiftCount, uint32 PopCount, uint32 BovCount);
	void RenderVoice(float* Out, int32 NumFrames, const FApexEngineTargets& Tg, uint32 ShiftCount, uint32 PopCount, uint32 BovCount);
	int32 Stride = 1, SubFrame = 0;
	float History[4] = {};
	FApexMotorVoice MotorVoice;
	int32 WantedProfile = 0;
	float SwitchGain = 1.f, Cut = 0.f, Crack = 0.f, KCut = 0.f, KCrack = 0.f, KShiftRpm = 0.f;
	bool bLegacy = false;
	const FApexEngineProfile* Prof = nullptr;
	int32 ProfileIndex = 0;
	float SR = 48000.f;
	float KRpm = 0.f, KLoad = 0.f, KSlow = 0.f, KFast = 0.f, KGain = 0.f, KPitch = 0.f;
	float PopPitch = 0.f, PopPhase = 0.f, OutputBias = 0.f;
	float ShiftDecay = 0.f, BovDecay = 0.f, PopDecay = 0.f;
	FApexEngineTargets S;   // smoothed
	float PhF = 0.f, PhSub = 0.f, PhM1 = 0.f, PhM2 = 0.f, PhTurbo = 0.f, PhSuper = 0.f, PhSuper2 = 0.f, PhSqTone = 0.f, PhSqLfo = 0.f, PhGust = 0.f, PhFlutter = 0.f, PhRing = 0.f, PhRing2 = 0.f, PhGrowl = 0.f, PhThrob = 0.f, ShockCrackle = 0.f, ShockLp = 0.f;
	float PhE[6] = { 0.f, 0.f, 0.f, 0.f, 0.f, 0.f };
	float PhScr[3] = { 0.f, 0.f, 0.f };
	float CylAmp = 1.f;
	int32 Cyl = 0;
	float CylPattern[16] = {};
	float Dc = 0.f, OutDc = 0.f, NoiseLp = 0.f, EngLp1 = 0.f, EngLp2 = 0.f, HissLp = 0.f, WindLp = 0.f, RoadLp = 0.f, RoadLp2 = 0.f, PopLp = 0.f, NitLp = 0.f, ElecLp = 0.f;
	float ShiftEnv = 0.f, BovEnv = 0.f, PopEnv = 0.f, BovSweep = 0.f, ClunkEnv = 0.f, PhClunk = 0.f;
	float SquealJitter = 0.f, ScrapeJitter = 0.f, GrindEnv = 0.f, GustLevel = 0.f;
	int32 PopsRemaining = 0;
	float PopTimer = 0.f;
	uint32 SeenShift = 0, SeenPop = 0, SeenBov = 0;
	bool bPrimed = false;
	ApexDsp::FSvf Form1, Form2, SqSvf1, SqSvf2, WindSvf, ScrSvf, BovSvf, NitSvf;
	ApexDsp::FRng Rng;
};
// @portable-end

UCLASS(ClassGroup = (Apex), meta = (BlueprintSpawnableComponent))
class NEONAPEX_API UApexEngineAudioComponent : public USynthComponent
{
	GENERATED_BODY()

public:
	UApexEngineAudioComponent(const FObjectInitializer& ObjectInitializer);

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Current fake gear, 1..N (for HUD or debugging). */
	UFUNCTION(BlueprintCallable, Category = "Apex|Engine")
	int32 GetGear() const { return Gear + 1; }

	/** Sample layer: how much of each synthesized layer to keep while a recorded loop plays in its place (1 = all of it).
	 *  The engine itself is never touched. */
	void SetSampleBlend(float Jet, float Squeal, float Road, float Scrape)
	{
		JetBlend = Jet; SquealBlend = Squeal; RoadBlend = Road; ScrapeBlend = Scrape;
	}
	/** Grinding along a wall or a car, 0..1 (rises with speed, holds for a moment between contacts). */
	float GetScrapeLevel() const { return ScrapeLevel; }

	/** Engine profile picked for a car (by id, else class / body style). */
	static int32 PickProfile(FName CarId, EApexCarClass Class, EApexBodyStyle BodyStyle);

	/** One-line summary of the engine voices in a world (for the audio stats log). */
	static FString DescribeVoices(const UWorld* World);

	/** Linear output level for the player car (2D). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	float PlayerVolume = 0.55f;

	/** Linear output level for AI cars before attenuation. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	float AIVolume = 0.9f;

	/** Level used when the car is not simulating physics (menu showroom preview). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	float PreviewVolumeScale = 0.4f;

	/** AI attenuation: full volume inside this radius (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	float AIInnerRadius = 500.f;

	/** AI attenuation: silent beyond InnerRadius + FalloffDistance (cm). Also the cull distance. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	float AIFalloffDistance = 6500.f;

	/** Only this many AI engines (the closest) render; the rest are silent and skip all DSP. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	int32 MaxAudibleAIEngines = 4;

	/** Exaggeration of the AI Doppler pitch shift (1 = physical). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	float DopplerScale = 1.6f;

	/** How much of AApexVehicle::GetEngineRPM01() is blended in during a drift or jump (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	float VehicleRpmBlend = 0.1f;

protected:
	// UE-API-CHECK: USynthComponent virtuals in 5.8 are `bool Init(int32& SampleRate)` and `int32 OnGenerateAudio(float*, int32)`; NumChannels is a protected member.
	virtual bool Init(int32& SampleRate) override;
	virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override;

private:
	void ConfigureAndStart(bool bPlayer);
	void PushParams(float DeltaTime);
	void UpdateProfile();
	float ComputeGearRpm(float S, float Throttle, bool bGrounded, bool bWrecked, float DeltaTime);
	int32 GetAIRank() const;

	UFUNCTION()
	void OnBodyHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit);

	UPROPERTY(Transient) TObjectPtr<AApexVehicle> Vehicle;
	TWeakObjectPtr<APlayerCameraManager> CachedCameraManager;

	// --- game thread state ---
	bool bConfigured = false;
	bool bConfiguredAsPlayer = false;
	bool bHitBound = false;
	bool bAudible = true;
	FName ProfileCarId;
	int32 Profile = 0;
	int32 Gear = 0;
	float PrevNitro = 0.f;
	float AirRevBlend = 0.f;
	float LastListenerDistance = -1.f;
	float SmoothedClosingSpeed = 0.f;
	float Spool = 0.f;
	float ShiftCutTimer = 0.f;
	float BlipTimer = 0.f;
	float LimiterTimer = 0.f;
	float ShiftDuration = 0.f;
	float ShiftFrom = 0.f;
	float LiftWindow = 0.f;
	float AfterfireCooldown = 0.f;
	float PreviewRevTimer = -1.f;
	float ScrapeLevel = 0.f;
	float ScrapeHoldTimer = 0.f;
	double LastBumpTime = 0.0;
	float JetBlend = 1.f;
	float SquealBlend = 1.f;
	float RoadBlend = 1.f;
	float ScrapeBlend = 1.f;
	float LastRpm01 = 0.1f;
	uint32 ShiftCount = 0;
	uint32 PopCount = 0;
	uint32 BovCount = 0;

	// --- game -> audio (atomics, relaxed: each value is independent) ---
	std::atomic<float> AtRpm{ 0.1f };
	std::atomic<float> AtLoad{ 0.f };
	std::atomic<float> AtNitro{ 0.f };
	std::atomic<float> AtJetMix{ 1.f };
	std::atomic<float> AtPerfect{ 0.f };
	std::atomic<float> AtShock{ 0.f };
	std::atomic<float> AtSpool{ 0.f };
	std::atomic<float> AtSkid{ 0.f };
	std::atomic<float> AtWind{ 0.f };
	std::atomic<float> AtRoad{ 0.f };
	std::atomic<float> AtScrape{ 0.f };
	std::atomic<float> AtGain{ 0.f };
	std::atomic<float> AtPitch{ 1.f };
	std::atomic<float> AtCaptureGain{ 1.f };
	std::atomic<bool> AtEngineOld{ false };
	std::atomic<int32> AtProfile{ 0 };
	std::atomic<uint32> AtShiftCount{ 0 };
	std::atomic<uint32> AtPopCount{ 0 };
	std::atomic<uint32> AtBovCount{ 0 };

	// --- audio thread state ---
	FApexEngineSynthCore Core;
	int32 SampleRateI = 48000;
	std::atomic<bool> bCaptureAsPlayer{ false };
};
