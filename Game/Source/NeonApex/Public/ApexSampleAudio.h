// NITRO RIFT - the sample layer: 65 recorded-style sounds on top of (and falling back to) the synthesized audio.
//
// Where the sounds come from: Game/SourceArt/Audio/*.wav, imported to /Game/NeonApex/Audio by apex_import_audio.py.
// UApexSampleSubsystem asks for them when a map opens; they are decoded to 16-bit PCM on worker threads and stay in memory
// (24 MB, plus 9 to 13 MB of places for each track visited), so starting a sound never reads, decodes or allocates.
//
// How they are played: one mixer (FApexSampleMixer) renders every sample voice straight into the master bus, from inside
// FApexMasterBus (ApexSfx.cpp) just before its limiter. So samples pass the same make-up gain, limiter, mute and master
// capture as everything else, and start in the first block the mixer renders after the event. The game thread sends start and
// stop commands through a fixed ring and moves gain / pan / pitch / low-pass through atomics; the audio thread smooths them.
//   one-shots  NumShots voices, limited per kind and taken over by priority, then age (a taken-over sound fades out in 5 ms)
//   loops      one slot per use (ELoop); silent slots cost nothing, a slot that wakes starts at a random point of its loop
//
// Who plays them: ApexSfx::Play keeps its call sites. With samples on, its sounds go through TryPlay() here; false means
// "no sample for this", and the old synthesized voice plays. Loops follow the state of the player's car and the two nearest
// rivals; places follow the position along the track. The engines stay synthesized: while a sample loop runs, only the synth
// layer it replaces is turned down (UApexEngineAudioComponent::SetSampleBlend).
//
//   apex.Audio.Samples 1|0        new sounds / the old synthesized ones, live
//   apex.Audio.SampleGain <x>     level of the whole sample layer (1)
//   apex.Audio.PlaySample <name>  play one sound (loops: 2 s)
//   -ApexSampleToggle=<s>         in a race: switch between the two sets every s seconds
//   -ApexSampleTest               in a race: play every sound once, one after the other, and log it
// With -ApexAudioLog every start is logged with its delay, and the world's end logs how often each sound was played.
#pragma once

#include "CoreMinimal.h"
#include "ApexSfx.h"
#include "ApexTypes.h"
#include "Subsystems/WorldSubsystem.h"
#include "UObject/StrongObjectPtr.h"
#include <atomic>
#include "ApexSampleAudio.generated.h"

class AApexVehicle;
class AApexTrafficCar;
class AApexTrack;
class USoundWave;
class UMaterialParameterCollection;

// X(name, looping, set, trim in dB). Takes of one sound are consecutive. Set: 0 always loaded, 1 races, 2 harbor, 3 canyon.
#define APEX_SAMPLE_LIST(X) \
	X(Bump_01, 0, 1, 0.f) X(Bump_02, 0, 1, 0.f) X(Bump_03, 0, 1, 0.f) X(Bump_04, 0, 1, 0.f) \
	X(CrashMedium_01, 0, 1, 0.f) X(CrashMedium_02, 0, 1, 0.f) X(CrashMedium_03, 0, 1, 1.f) X(CrashMedium_04, 0, 1, 0.f) \
	X(CrashHeavy_01, 0, 1, 0.f) X(CrashHeavy_02, 0, 1, 0.f) X(CrashHeavy_03, 0, 1, 1.f) X(CrashHeavy_04, 0, 1, 0.f) \
	X(Takedown_01, 0, 1, 0.f) X(Takedown_02, 0, 1, 0.f) X(Takedown_03, 0, 1, 0.f) \
	X(PropSmash_01, 0, 1, 0.f) X(PropSmash_02, 0, 1, 0.f) X(PropSmash_03, 0, 1, 0.f) \
	X(Land_01, 0, 1, 0.f) X(Land_02, 0, 1, 0.f) X(Land_03, 0, 1, 0.f) X(Land_04, 0, 1, 0.f) \
	X(NitroIgnite_Normal, 0, 1, 0.f) X(NitroIgnite_Perfect, 0, 1, 0.f) X(NitroIgnite_Shockwave, 0, 1, 0.f) \
	X(NitroLoop_Normal, 1, 1, 0.f) X(NitroLoop_Perfect, 1, 1, 0.f) X(NitroLoop_Shockwave, 1, 1, 0.f) \
	X(ShockwaveBlast_01, 0, 1, 0.f) X(ShockwaveBlast_02, 0, 1, 0.f) \
	X(NitroEnd, 0, 1, 0.f) \
	X(SkidDry, 1, 1, 0.f) X(SkidWet, 1, 1, 0.f) X(WheelspinDry, 1, 1, 0.f) \
	X(RoadWet, 1, 1, 0.f) X(RoadDry, 1, 1, 0.f) X(Gravel, 1, 1, 0.f) X(ScrapeMetal, 1, 1, 0.f) \
	X(PassBy_01, 0, 1, 0.f) X(PassBy_02, 0, 1, 0.f) X(PassBy_03, 0, 1, 0.f) X(PassBy_04, 0, 1, 0.f) \
	X(NearMiss_01, 0, 1, 0.f) X(NearMiss_02, 0, 1, 0.f) X(NearMiss_03, 0, 1, 0.f) \
	X(AirRush, 1, 1, 0.f) X(BarrelRoll, 0, 1, 0.f) \
	X(AmbHarborCity, 1, 2, 0.9f) X(AmbHarborTunnel, 1, 2, 0.f) X(AmbHarborDocks, 1, 2, 0.f) \
	X(AmbCanyonWind, 1, 3, 0.f) X(AmbSolarFarm, 1, 3, 0.f) X(AmbCrowd, 1, 1, 0.f) \
	X(Steam, 1, 2, 0.f) X(HelicopterFar, 1, 3, 0.f) \
	X(UIMove, 0, 0, 0.f) X(UIConfirm, 0, 0, 0.f) X(UIBack, 0, 0, 0.f) X(UIBuy, 0, 0, 0.f) \
	X(CountBeep, 0, 1, 0.f) X(CountGo, 0, 1, 0.f) X(LapDone, 0, 1, 0.f) X(FinishWin, 0, 1, 0.f) X(FinishLose, 0, 1, 0.f) \
	X(NitroReady, 0, 1, 0.f)

enum class EApexSample : uint8
{
#define X(Name, Loop, Set, Trim) Name,
	APEX_SAMPLE_LIST(X)
#undef X
	Num
};

/** One decoded sound. PCM is interleaved with 1 guard frame before and 3 after (wrapped for loops) for the interpolation. */
struct FApexSampleData
{
	TArray<int16> Pcm;
	int32 Frames = 0;
	int32 Channels = 1;
	int32 SampleRate = 48000;
	float PeakTime = 0.f;      // s: loudest 50 ms (when a pass-by is alongside)
	bool bLoop = false;

	float Duration() const { return (float)Frames / (float)FMath::Max(SampleRate, 1); }
	const int16* Data() const { return Pcm.GetData() + Channels; }
};

/** Live controls of one voice: the game thread writes, the audio thread smooths. */
struct FApexVoiceControl
{
	std::atomic<float> GainL{ 0.f };
	std::atomic<float> GainR{ 0.f };
	std::atomic<float> Pitch{ 1.f };
	std::atomic<float> LowPassHz{ 20000.f };
};

/** Renders every sample voice into the master bus. One instance for the whole process; no locks, no allocation, no UObjects. */
class FApexSampleMixer
{
public:
	static constexpr int32 NumShots = 28;
	static constexpr int32 NumLoops = 29;
	static constexpr int32 ChunkFrames = 256;
	static constexpr double MaxStartDelayMs = 300.0;   // a one-shot that waited longer than this for the audio thread is dropped

	/** What a voice belongs to: decides its capture stem and what silences it. */
	enum class EGroup : uint8 { UI, Player, World };

	static FApexSampleMixer& Get();

	// ------------------------------------------------------------------ game thread
	/** Starts a one-shot voice. StartSeconds skips into the sound (short fade in). False if the ring is full. */
	bool StartShot(int32 Voice, const FApexSampleData* Data, EGroup Group, float GainL, float GainR, float Pitch, float LowPassHz, float StartSeconds, uint32 Tag);
	void StopShot(int32 Voice, float FadeSeconds);
	bool IsShotBusy(int32 Voice) const { return ShotSent[Voice] != ShotDone[Voice].load(std::memory_order_acquire); }
	FApexVoiceControl& Shot(int32 Voice) { return ShotControl[Voice]; }

	/** A loop runs while its gains are above zero. Attack / Release are time constants in seconds. */
	void SetLoop(int32 Slot, const FApexSampleData* Data, float GainL, float GainR, float Pitch, float LowPassHz = 20000.f);
	void ConfigureLoop(int32 Slot, bool bPlace, float Attack, float Release);
	/** True once a loop has faded out completely (safe to give it another source). */
	bool IsLoopSilent(int32 Slot) const { return !LoopActive[Slot].load(std::memory_order_acquire); }

	/** World and player sounds fade out and hold their place while paused; UI sounds go on. */
	void SetPaused(bool b) { bPaused.store(b, std::memory_order_relaxed); }
	void SetMasterGain(float G) { MasterGain.store(G, std::memory_order_relaxed); }
	/** Fades everything out; WaitSilent blocks (at most MaxSeconds) until it is. Used before a map change. */
	void StopAll();
	void WaitSilent(float MaxSeconds) const;

	/** Every start the audio thread made, with its delay after the game thread's call. False when there is none left. */
	struct FStarted { uint32 Tag = 0; float DelayMs = 0.f; int64 CaptureFrame = -1; };
	bool PopStarted(FStarted& Out);

	int32 GetActiveShots() const { return ActiveShots.load(std::memory_order_relaxed); }
	int32 GetActiveLoops() const { return ActiveLoops.load(std::memory_order_relaxed); }
	/** Render time since the last call, ms, and the audio it rendered, ms. */
	double TakeCostMs(double& OutAudioMs);
	uint32 GetDroppedCommands() const { return Dropped; }
	uint32 GetLateStarts() const { return NumLate.load(std::memory_order_relaxed); }

	// ------------------------------------------------------------------ audio thread
	/** Adds all voices to the interleaved bus. Only the most recently created master bus renders (two overlap at a map change). */
	void Render(const void* Bus, float* Out, int32 NumFrames, int32 NumChannels, int32 SampleRate);
	void Claim(const void* Bus) { Owner.store(Bus, std::memory_order_release); }

private:
	struct FCommand
	{
		enum EType : uint8 { Start, Stop, StopAll } Type = Start;
		uint8 Voice = 0;
		EGroup Group = EGroup::World;
		const FApexSampleData* Data = nullptr;
		float Value = 0.f;         // start offset / fade seconds
		uint32 Seq = 0;
		uint32 Tag = 0;
		uint64 Cycles = 0;
	};
	struct FVoice
	{
		const FApexSampleData* Data = nullptr;
		int32 Pos = 0;
		float Frac = 0.f;
		float GL = 0.f, GR = 0.f;          // smoothed gains
		float Rate = 1.f;
		float Lp[2] = { 0.f, 0.f };
		float LpA = 1.f;
		float Fade = 1.f, FadeStep = 0.f;  // start / stop ramp (per frame)
		float LastL = 0.f, LastR = 0.f;    // last output, for a click-free takeover
		float ResL = 0.f, ResR = 0.f;
		uint32 Seq = 0;
		EGroup Group = EGroup::World;
	};

	bool Push(const FCommand& C);
	void Consume(int32 SampleRate);
	/** Adds Frames to Out (stereo). Returns false when a one-shot ended or faded out. */
	bool RenderVoice(FVoice& V, const FApexVoiceControl& C, float KGain, float* Out, int32 Frames, int32 SampleRate, float ResidualDecay);
	int32 RenderShots(bool bUi, bool bRun, int32 Frames, int32 SampleRate, float KGain, float ResidualDecay);
	int32 RenderLoops(int32 Frames, int32 SampleRate, float ResidualDecay);

	static constexpr uint32 RingSize = 256;    // power of two
	FCommand Ring[RingSize];
	std::atomic<uint32> RingHead{ 0 };         // written by the game thread
	std::atomic<uint32> RingTail{ 0 };         // written by the audio thread
	uint32 Dropped = 0;
	FStarted StartedRing[RingSize];
	std::atomic<uint32> StartedHead{ 0 };
	std::atomic<uint32> StartedTail{ 0 };

	FApexVoiceControl ShotControl[NumShots];
	uint32 ShotSent[NumShots] = {};            // game thread
	std::atomic<uint32> ShotDone[NumShots] = {};
	FApexVoiceControl LoopControl[NumLoops];
	std::atomic<const FApexSampleData*> LoopData[NumLoops] = {};
	std::atomic<bool> LoopActive[NumLoops] = {};
	std::atomic<float> LoopAttack[NumLoops] = {};
	std::atomic<float> LoopRelease[NumLoops] = {};
	std::atomic<bool> LoopIsPlace[NumLoops] = {};

	std::atomic<bool> bPaused{ false };
	std::atomic<float> MasterGain{ 1.f };
	std::atomic<const void*> Owner{ nullptr };
	std::atomic<int32> ActiveShots{ 0 };
	std::atomic<int32> ActiveLoops{ 0 };
	std::atomic<uint32> NumLate{ 0 };
	std::atomic<uint64> CostCycles{ 0 };
	std::atomic<uint64> CostMicros{ 0 };

	// audio thread
	FVoice Shots[NumShots];
	FVoice Loops[NumLoops];
	float WorldFade = 1.f;                     // 1 running .. 0 paused
	float SmoothedMaster = 1.f;
	uint32 StartedNext = 0;                    // end of the entries this block added to StartedRing
	uint32 RandomState = 0x9E3779B9u;
	float StemPlayer[ChunkFrames * 2];
	float StemWorld[ChunkFrames * 2];
	float StemCar[ChunkFrames * 2];
	float StemPlaces[ChunkFrames * 2];
};

/** Decoded sounds, shared by every world. Loading starts with Request() and finishes in the background. */
class FApexSampleBank
{
public:
	static FApexSampleBank& Get();
	/** Game thread: load these sets (bit = set number in APEX_SAMPLE_LIST) if they are not already. */
	void Request(uint32 SetMask);
	/** Game thread, every tick: hands loaded waves to the decoder and frees finished ones. */
	void Tick();
	const FApexSampleData* Find(EApexSample S) const { return S >= EApexSample::Num ? nullptr : Ready[(int32)S].load(std::memory_order_acquire); }
	bool IsBusy() const { return Pending > 0; }

	static const TCHAR* Name(EApexSample S);
	static bool IsLoop(EApexSample S);
	static int32 Set(EApexSample S);
	static float TrimGain(EApexSample S);
	static EApexSample FromName(const FString& Name);

private:
	enum class EState : uint8 { None, Loading, Decoding, Ready, Missing };
	void OnLoaded(int32 Index);

	std::atomic<const FApexSampleData*> Ready[(int32)EApexSample::Num] = {};
	std::atomic<uint8> Decoded[(int32)EApexSample::Num] = {};      // 1 decoded, 2 failed (set by the worker)
	EState State[(int32)EApexSample::Num] = {};
	TStrongObjectPtr<USoundWave> Holding[(int32)EApexSample::Num];  // keeps a wave alive while a worker reads it
	double RequestTime = 0.0;
	double GameThreadMs = 0.0;
	int32 Pending = 0;
};

/** Per-world brain of the sample layer: chooses sounds and drives voices, loops and places from the state of the race. */
UCLASS()
class NEONAPEX_API UApexSampleSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableWhenPaused() const override { return true; }

	/** True when apex.Audio.Samples is on. */
	static bool Enabled();

	/** Called by ApexSfx for each of its sounds. False: there is no sample for it, play the synthesized one. */
	bool TryPlay(EApexSfx Type, const FVector& Location, float Volume, bool bSpatial);

	/** Audition / test: one take at unit gain, 2D. Loops run for Seconds. */
	bool PlayRaw(EApexSample S, float Seconds = 2.f);

	/** One line for the audio stats log. */
	FString Describe();

private:
	/** Uses of loops; each has its own mixer slot. */
	enum ELoop : int32
	{
		L_NitroNormal, L_NitroPerfect, L_NitroShock, L_SkidDry, L_SkidWet, L_Wheelspin, L_RoadDry, L_RoadWet, L_Gravel, L_Scrape, L_AirRush,
		L_City, L_Tunnel, L_Docks, L_Wind, L_Solar, L_Crowd, L_SteamA, L_SteamB, L_Heli,
		L_Rival0Nitro, L_Rival0SkidDry, L_Rival0SkidWet, L_Rival0Scrape,
		L_Rival1Nitro, L_Rival1SkidDry, L_Rival1SkidWet, L_Rival1Scrape,
		L_Audition,      // apex.Audio.PlaySample and the test run
		L_Num
	};
	static constexpr int32 LoopsPerRival = L_Rival1Nitro - L_Rival0Nitro;
	static constexpr int32 NumRivals = 2;

	/** Takes of one sound. */
	struct FTakes { EApexSample First = EApexSample::Num; uint8 Count = 1; };
	enum class EPool : uint8 { Bump, CrashMedium, CrashHeavy, Takedown, PropSmash, LandLight, LandHeavy, ShockBlast, PassBy, NearMiss, Single, Num };

	struct FPlay
	{
		EPool Pool = EPool::Single;
		EApexSample Sample = EApexSample::Num;    // for EPool::Single
		float Gain = 1.f;
		float Pitch = 1.f;
		float PitchSpread = 0.03f;
		FApexSampleMixer::EGroup Group = FApexSampleMixer::EGroup::Player;
		uint8 Priority = 50;
		FVector Location = FVector::ZeroVector;   // World only
		AActor* Follow = nullptr;
		float RefDistance = 700.f;                // full level inside this
		float MaxDistance = 9000.f;               // silent beyond
		float StartSeconds = 0.f;
		float Pan = 0.f;                          // Player / UI: -1 left .. 1 right
		double EventTime = -1.0;                  // capture time of the event (-1: now)
	};

	struct FShotInfo
	{
		double Started = -1000.0;
		float Gain = 1.f;
		float RefDistance = 700.f;
		float MaxDistance = 9000.f;
		FVector Location = FVector::ZeroVector;
		TWeakObjectPtr<AActor> Follow;
		EApexSample Sample = EApexSample::Num;
		EPool Pool = EPool::Single;
		uint8 Priority = 0;
		bool bWorld = false;
	};

	/** A hit reported this frame. Several systems report the same contact, so they are sorted out at the end of the frame. */
	struct FHit
	{
		enum EKind : uint8 { Bump, Medium, Heavy, Takedown, Prop } Kind = Bump;
		float Level = 1.f;
		FVector Location = FVector::ZeroVector;
		bool bPlayer = false;
		double EventTime = -1.0;
	};

	struct FMover
	{
		TWeakObjectPtr<AActor> Actor;
		bool bTraffic = false;
		EApexSample Take = EApexSample::Num;      // chosen while it closes in
		double NextPassBy = 0.0;
	};

	struct FRival { TWeakObjectPtr<AApexVehicle> Car; float PrevDistance = -1.f; float Closing = 0.f; float Skid = 0.f; EApexNitroTier Tier = EApexNitroTier::Off; };

	/** Loudness and stereo position of a point in the world for the current listener. */
	struct FHeard { float L = 0.f; float R = 0.f; float LowPassHz = 20000.f; float Distance = 0.f; };

	EApexSample PickTake(EPool Pool, EApexSample Single);
	void SetBlend(AApexVehicle* Car, float Jet, float Squeal, float Road, float Scrape);
	bool TryPlayNow(EApexSfx Type, const FVector& Location, float Volume, bool bPlayer);
	/** Returns the voice, or -1. bOutMissing: the sample is not loaded (play the synthesized sound instead). */
	int32 PlayShot(const FPlay& P, bool* bOutMissing = nullptr);
	bool Has(EApexSample S) const { return Bank && Bank->Find(S) != nullptr; }
	int32 AcquireVoice(const FPlay& P);
	FHeard Hear(const FVector& P, float RefDistance, float MaxDistance) const;
	void Loop(int32 Slot, EApexSample S, float Gain, float Pitch, const FHeard* Where = nullptr);
	/** The rival a sound at Location belongs to (its FX report the car's own position), or null. */
	AApexVehicle* RivalAt(const FVector& Location) const;
	/** Fades out the player's ignition if it still sounds (its voice may belong to another sound by now). */
	void StopIgnition(float FadeSeconds);
	void AddHit(FHit::EKind Kind, const FVector& Location, bool bPlayer, float Level);
	void ResolveHits();
	void DuckBy(float Amount);
	float Rand01();

	void UpdateListener();
	void UpdateShots();
	void RefreshMovers();
	void UpdatePassBys(float Dt);
	void UpdatePlayer(float Dt);
	void UpdateRivals(float Dt);
	void UpdatePlaces(float Dt);
	void UpdateRace(float Dt);
	bool UpdateTest(float Dt);
	void SilenceLoops();
	void FindPlaces();
	void LogStarts();
	void LogCounts() const;
	AApexVehicle* GetPlayer() const;

	FApexSampleMixer* Mixer = nullptr;
	FApexSampleBank* Bank = nullptr;
	FShotInfo ShotInfo[FApexSampleMixer::NumShots];
	bool LoopWanted[L_Num] = {};
	uint8 LastTake[(int32)EPool::Num] = {};
	int32 PlayCount[(int32)EApexSample::Num] = {};
	uint32 Seed = 0x2545F491u;

	FHit Hits[16];
	int32 NumHits = 0;
	double LastPlayerHit = -1000.0;
	int32 LastPlayerHitKind = -1;
	double LastTakedown = -1000.0;
	double LastWorldHit = -1000.0;
	double LastPlayTime[2][(int32)EApexSfx::MAX] = {};   // [0] others, [1] the player
	double Now = 0.0;                      // real time of this tick
	float MasterVolume = 1.f;
	float Dilation = 1.f;
	struct FStartInfo { EApexSample Sample = EApexSample::Num; float Gain = 0.f; float Distance = 0.f; double EventTime = -1.0; bool bWorld = false; };
	FStartInfo Starts[256];
	uint32 NextTag = 0;
	int32 NumStarted = 0;
	int32 NumStolen = 0;
	int32 NumCulled = 0;
	int32 PeakShots = 0;
	int32 PeakLoops = 0;
	float MaxDelayMs = 0.f;

	// listener
	FVector Ear = FVector::ZeroVector;
	FVector EarRight = FVector::RightVector;
	FVector EarForward = FVector::ForwardVector;
	FVector EarVelocity = FVector::ZeroVector;

	// player's car
	EApexNitroTier PlayerTier = EApexNitroTier::Off;
	float TierTime = 0.f;
	int32 IgniteVoice = -1;
	float SkidLevel = 0.f;
	float SkidTime = 0.f;
	float ScrapeTime = 0.f;
	float Wander = 0.f;
	float WanderTarget = 0.f;
	float WanderTimer = 0.f;
	float RollTime = 0.f;
	double LastRollSound = -1000.0;
	float PrevNitro = 1.f;
	double LastNitroReady = -1000.0;

	// others
	TArray<FMover> Movers;
	TArray<TWeakObjectPtr<AApexVehicle>> Cars;
	float MoverTimer = 0.f;
	double LastPassBy = -1000.0;
	int32 NumPassBys = 0;
	FRival Rivals[NumRivals];

	// places
	UPROPERTY(Transient) TObjectPtr<UMaterialParameterCollection> WorldMPC;
	TWeakObjectPtr<AApexTrack> Track;
	TWeakObjectPtr<USceneComponent> Heli;
	bool bPlacesFound = false;
	bool bHarbor = false;
	float LapLength = 0.f;
	FVector2D TunnelD = FVector2D::ZeroVector;   // main distances, X < Y; zero when there is none
	FVector2D DocksD = FVector2D::ZeroVector;
	FVector SolarFarm = FVector::ZeroVector;
	bool bHasSolarFarm = false;
	TArray<FVector> SteamVents;
	TArray<FVector> CrowdSpots;
	int32 SteamIndex[2] = { INDEX_NONE, INDEX_NONE };
	float Tunnel01 = 0.f;
	float Wet01 = 0.f;
	float PlaceTimer = 0.f;
	float Duck = 0.f;

	// race state
	int32 LastLap = 0;
	int32 OwnedCars = -1;
	uint8 LastPhase = 255;
	bool bRaceWorld = false;
	bool bBegan = false;
	bool bWasEnabled = false;

	// audition / test
	EApexSample RawLoop = EApexSample::Num;
	float RawLoopTime = 0.f;
	int32 TestIndex = -1;
	float TestTimer = 0.f;
	float ToggleEvery = 0.f;
	float ToggleTimer = 0.f;
	double TickSeconds = 0.0;
	int32 NumTicks = 0;
};
