// NITRO RIFT - procedural audio: one-shot sound effects, adaptive music and the shared DSP kit (system 2: FX & audio).
//
// Every gameplay / UI sound goes through ApexSfx::Play. Sounds are synthesized on the audio thread by a small pool of
// UApexOneShotSynth voices owned by a per-world UApexSfxSubsystem: 2D voices (UI + player feedback, keep playing while
// paused) and 3D voices (spatialized world events such as an AI car's crash). The subsystem also owns the music voice
// (UApexMusicSynth: an original synthwave score rendered by code, adaptive to menu / race phase / nitro, ducked under
// big events) and the debug audio tap (-ApexAudioCapture / -ApexAudioMute / -ApexAudioLog, see ApexAudio below).
//
// The synthesized sounds need no assets. Since the sample layer (ApexSampleAudio.h) they are the fallback for ApexSfx::Play
// and the engine's own voice; apex.Audio.Samples 0 brings all of them back. The DSP cores (ApexDsp, FApexSfxVoiceCore, FApexMusicCore) are plain C++ between the
// "@portable-begin/end" markers so they can also be rendered offline by a test harness; keep UObject / engine API out
// of those blocks (FMath, FMemory and the integer typedefs are fine).
#pragma once

#include "CoreMinimal.h"
#include "Components/SynthComponent.h"
#include "Sound/SoundEffectSubmix.h"
#include "Subsystems/WorldSubsystem.h"
#include "Templates/UniquePtr.h"
#include <atomic>
#include "ApexSfx.generated.h"

class AActor;
class USoundEffectSubmixPreset;

DECLARE_LOG_CATEGORY_EXTERN(LogApexAudio, Log, All);

// @portable-begin
/** All one-shot sounds. Contract: ARCHITECTURE.md section 2. New entries go before MAX. */
UENUM(BlueprintType)
enum class EApexSfx : uint8
{
	UIMove,
	UIConfirm,
	UIBack,
	CountBeep,
	CountGo,
	NearMiss,
	Takedown,
	Crash,
	NitroStart,
	Shockwave,
	PerfectNitro,
	Land,
	Whoosh,
	Finish,
	Bump,          // medium body knock (played by the engine audio component from body hits below crash strength)
	MAX UMETA(Hidden)
};
// @portable-end

namespace ApexSfx
{
	/**
	 * Play a one-shot sound: a recorded-style sample (UApexSampleSubsystem), or the synthesized one without it.
	 * Location == ZeroVector plays it 2D (UI / player feedback, unaffected by pause); any other location
	 * plays it spatialized in the world. Volume is linear (0..~2) and is multiplied by the master volume.
	 */
	NEONAPEX_API void Play(UObject* WorldContext, EApexSfx Type, FVector Location = FVector::ZeroVector, float Volume = 1.f);

	/** Nominal length of a sound in seconds (used for voice allocation). */
	NEONAPEX_API float GetDuration(EApexSfx Type);

	/** Display name for logs. */
	NEONAPEX_API const TCHAR* GetName(EApexSfx Type);
}

/**
 * Debug / verification helpers shared by every procedural voice.
 *   -ApexAudioLog          log every one-shot, engine voice start/stop and a voice-count line every 2 s.
 *   -ApexAudioMute         render everything but send silence to the device (the tap still records).
 *   -ApexAudioCapture=s    record s seconds of every voice (per-stem, pre-device) into
 *                          Saved/AudioCapture/<prefix>_<stem>.wav; implies -ApexAudioMute unless -ApexAudioAudible.
 *                          The "master" stem is the engine's real output bus after spatialization and the limiter.
 *   -ApexAudioCaptureDelay=s  start the capture s seconds after the world begins play.
 *   -ApexNoMusic / -ApexMusicVolume=x  music off / music level (default 1).
 */
namespace ApexAudio
{
	enum class EStem : uint8 { PlayerEngine, AIEngines, Sfx2D, Sfx3D, Music, SamplePlayer, SampleWorld, SampleCar, SamplePlaces, Master, Num };

	NEONAPEX_API bool IsVerbose();
	NEONAPEX_API bool IsMuted();
	/** Audio thread: offer a rendered buffer to the capture tap (no-op unless capturing). Interleaved, 1 or 2 channels.
	 *  Returns the capture frame its first sample went to, or -1. */
	NEONAPEX_API int64 CaptureSubmit(const void* Producer, EStem Stem, const float* Buffer, int32 NumFrames, int32 NumChannels, int32 SampleRate, float ExtraGain = 1.f);
	/** Capture time of this moment in seconds, or -1 when not capturing (to line game events up with the recording). */
	NEONAPEX_API double CaptureNow();
	/** Audio thread: zero the buffer if -ApexAudioMute is on (and the master tap, which mutes the whole bus, is not running). Call after CaptureSubmit. */
	NEONAPEX_API void ApplyMute(float* Buffer, int32 NumSamples);

	/** Audio thread: times one voice's render call for the stats log (render cost as a share of real time, per stem). */
	struct NEONAPEX_API FCostScope
	{
		FCostScope(EStem InStem, int32 InFrames, int32 InSampleRate);
		~FCostScope();
		EStem Stem;
		int32 Frames;
		int32 SampleRate;
		uint64 Start;
	};
}

// @portable-begin
/** Small allocation-free DSP building blocks. Audio-thread safe (pure math, no UObjects). */
namespace ApexDsp
{
	constexpr float TwoPi = 6.28318530718f;

	/** xorshift32 white noise. */
	struct FRng
	{
		uint32 State = 0x9E3779B9u;
		void Seed(uint32 S) { State = S ? S : 0x9E3779B9u; }
		FORCEINLINE uint32 NextU32()
		{
			State ^= State << 13;
			State ^= State >> 17;
			State ^= State << 5;
			return State;
		}
		/** -1..1 */
		FORCEINLINE float Bipolar() { return (float)(int32)NextU32() * (1.0f / 2147483648.0f); }
		/** 0..1 */
		FORCEINLINE float Unit() { return (float)(NextU32() >> 8) * (1.0f / 16777216.0f); }
	};

	/** PolyBLEP residual for band-limited saw/square edges. T = phase 0..1, Dt = phase increment. */
	FORCEINLINE float PolyBlep(float T, float Dt)
	{
		if (T < Dt)
		{
			T /= Dt;
			return T + T - T * T - 1.f;
		}
		if (T > 1.f - Dt)
		{
			T = (T - 1.f) / Dt;
			return T * T + T + T + 1.f;
		}
		return 0.f;
	}

	/** Band-limited sawtooth value at phase T (no advance). */
	FORCEINLINE float SawAt(float T, float Inc)
	{
		return 2.f * T - 1.f - PolyBlep(T, Inc);
	}

	/** Band-limited sawtooth, -1..1. Advances Phase by Inc (= Hz / SampleRate). */
	FORCEINLINE float Saw(float& Phase, float Inc)
	{
		Inc = FMath::Clamp(Inc, 1e-6f, 0.45f);
		const float V = SawAt(Phase, Inc);
		Phase += Inc;
		if (Phase >= 1.f) { Phase -= 1.f; }
		return V;
	}

	/** Band-limited pulse (difference of two saws), roughly -1..1 with DC depending on width. Advances Phase. */
	FORCEINLINE float Pulse(float& Phase, float Inc, float Width)
	{
		Inc = FMath::Clamp(Inc, 1e-6f, 0.45f);
		float T2 = Phase + Width;
		if (T2 >= 1.f) { T2 -= 1.f; }
		const float V = SawAt(Phase, Inc) - SawAt(T2, Inc);
		Phase += Inc;
		if (Phase >= 1.f) { Phase -= 1.f; }
		return V;
	}

	/** Sine oscillator, -1..1. Advances Phase by Inc (= Hz / SampleRate). */
	FORCEINLINE float Sine(float& Phase, float Inc)
	{
		const float V = FMath::Sin(TwoPi * Phase);
		Phase += Inc;
		if (Phase >= 1.f) { Phase -= FMath::FloorToFloat(Phase); }
		return V;
	}

	/** Smooth saturating curve (rational tanh approximation), exact at +-3. */
	FORCEINLINE float SoftClip(float X)
	{
		X = FMath::Clamp(X, -3.f, 3.f);
		const float X2 = X * X;
		return X * (27.f + X2) / (27.f + 9.f * X2);
	}

	/** One-pole low-pass coefficient for a cutoff in Hz. y += a * (x - y). */
	FORCEINLINE float OnePoleCoef(float Hz, float SampleRate)
	{
		return 1.f - FMath::Exp(-TwoPi * FMath::Max(Hz, 1.f) / FMath::Max(SampleRate, 1.f));
	}

	/** Smoothing coefficient for a time constant in seconds. */
	FORCEINLINE float SmoothCoef(float Seconds, float SampleRate)
	{
		return 1.f - FMath::Exp(-1.f / FMath::Max(Seconds * SampleRate, 1.f));
	}

	/** MIDI note number to Hz. */
	FORCEINLINE float MidiHz(float Note)
	{
		return 440.f * FMath::Pow(2.f, (Note - 69.f) * (1.f / 12.f));
	}

	/** Attack/decay envelope: linear attack, exponential decay with time constant Tau. */
	FORCEINLINE float EnvAD(float T, float Attack, float Tau)
	{
		if (T < 0.f) { return 0.f; }
		if (T < Attack) { return T / Attack; }
		return FMath::Exp(-(T - Attack) / Tau);
	}

	/** Topology-preserving state variable filter (low/band/high outputs). */
	struct FSvf
	{
		float Ic1 = 0.f, Ic2 = 0.f;
		float K = 1.f, A1 = 0.f, A2 = 0.f, A3 = 0.f;

		void Reset() { Ic1 = Ic2 = 0.f; }

		void Set(float Hz, float Q, float SampleRate)
		{
			const float Fc = FMath::Clamp(Hz, 10.f, SampleRate * 0.45f);
			const float G = FMath::Tan(PI * Fc / SampleRate);
			K = 1.f / FMath::Max(Q, 0.05f);
			A1 = 1.f / (1.f + G * (G + K));
			A2 = G * A1;
			A3 = G * A2;
		}

		FORCEINLINE void Process(float X, float& OutLow, float& OutBand, float& OutHigh)
		{
			const float V3 = X - Ic2;
			const float V1 = A1 * Ic1 + A2 * V3;
			const float V2 = Ic2 + A2 * Ic1 + A3 * V3;
			Ic1 = 2.f * V1 - Ic1;
			Ic2 = 2.f * V2 - Ic2;
			OutLow = V2;
			OutBand = V1;
			OutHigh = X - K * V1 - V2;
		}

		FORCEINLINE float BandPass(float X) { float L, B, H; Process(X, L, B, H); return B; }
		FORCEINLINE float LowPass(float X) { float L, B, H; Process(X, L, B, H); return L; }
		FORCEINLINE float HighPass(float X) { float L, B, H; Process(X, L, B, H); return H; }
	};
}

/**
 * Click-free retrigger for a monophonic drum / pluck: when a note cuts off the tail of the previous one, the jump is
 * faded out over a few ms instead of being heard as a tick.
 */
struct FApexDeclick
{
	float Last = 0.f;
	float Residual = 0.f;
	FORCEINLINE void Retrigger() { Residual = Last; }
	FORCEINLINE float Process(float V, float Decay)
	{
		Residual *= Decay;
		Last = V + Residual;
		return Last;
	}
};

/** Offline-renderable one-shot voice: Start() a sound, then Render() mono blocks until IsPlaying() is false. */
struct FApexSfxVoiceCore
{
	void Init(float InSampleRate, uint32 Seed);
	void Start(uint32 TypeIndex, float InGain, float InPitch);
	bool IsPlaying() const { return bPlaying; }
	/** Mono. Writes NumFrames samples (silence when idle). */
	void Render(float* Out, int32 NumFrames);

	static float Duration(uint32 TypeIndex);

private:
	float RenderSample();

	float SampleRateF = 48000.f;
	float InvSampleRate = 1.f / 48000.f;
	bool bPlaying = false;
	uint8 CurType = 0;
	float CurGain = 1.f;
	float CurPitch = 1.f;
	float T = 0.f;                // seconds since start
	float Dur = 0.5f;
	float Ph[8] = { 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f };
	float Lp1 = 0.f, Lp2 = 0.f, Lp3 = 0.f, Hp1 = 0.f;
	float Coef = 0.f;             // control-rate one-pole coefficient
	float Crackle = 0.f;
	float PingEnv = 0.f, PingInc = 0.f, PingPh = 0.f;
	ApexDsp::FSvf Svf;
	ApexDsp::FSvf Svf2;
	ApexDsp::FSvf Svf3;
	ApexDsp::FRng Rng;
	int32 ControlCounter = 0;
	FApexDeclick Steal;           // a stolen voice fades its old sound out over a few ms instead of cutting it
	float StealDecay = 0.99f;
};

/**
 * Make-up gain and a look-ahead peak limiter for the output bus (interleaved, up to 8 channels, all channels share one
 * gain so the image does not shift). The gain ramps down over the look-ahead, so a peak never passes the ceiling and
 * never clicks; it recovers over ~150 ms.
 */
struct FApexLimiterCore
{
	static constexpr int32 MaxChannels = 8;
	static constexpr int32 MaxLook = 512;

	void Init(float SampleRate, float MakeupDb, float CeilingDb);
	/** In place. */
	void Process(float* Samples, int32 NumFrames, int32 NumChannels);
	/** Lowest gain since the last call (1 = the limiter did nothing). */
	float TakeMinGain() { const float G = MinGain; MinGain = 1.f; return G; }

private:
	float Makeup = 1.f, Ceiling = 0.8f, Gain = 1.f, Need = 1.f, Slope = 0.f, Release = 0.f, MinGain = 1.f;
	int32 Look = 144, Pos = 0, Hold = 0;
	float Delay[MaxLook * MaxChannels] = {};
};

/** Inputs of the music renderer; the game thread writes them, the renderer smooths them. */
struct FApexMusicParams
{
	/** 0 = pad only ... 1 = full band with lead. Layer changes land on bar lines. */
	float Intensity = 0.6f;
	/** 0..1 how hard the music is pushed down under a big sound event (smoothed attack / release inside). */
	float Duck = 0.f;
	/** 0..1 low-pass "underwater" amount (slow-mo, wreck, pause). */
	float Muffle = 0.f;
	/** Linear output gain. */
	float Gain = 0.5f;
	/** True during the countdown: drums drop out and a riser builds into the next Jump(). */
	bool bBuild = false;
};

/**
 * Original synthwave score, synthesized by code: gated-reverb drums, galloping bass, detuned saw pad, pulse arp through
 * a ping-pong delay, a lead hook on the chorus, and a small Schroeder reverb. Three songs, each a seamless 64-bar loop
 * (verse, verse, chorus, chorus, break, verse, chorus, chorus): Menu (A minor, 100 BPM, lush), Race (Neon Harbor:
 * A minor, 126 BPM, four on the floor) and Canyon (Solar Canyon: D harmonic minor, 116 BPM, tom groove, plucked-string
 * arp, hollow lead). Fixed-size buffers: no allocation after construction.
 */
struct FApexMusicCore
{
	enum class EMode : uint8 { Menu, Race, Canyon };
	static constexpr int32 SongBars = 64;

	void Init(float InSampleRate, EMode InMode);
	/** Restart the song at a bar on the next sample (the race "drop" on GO). Crash + kick on the downbeat. */
	void Jump(int32 Bar);
	/** Interleaved stereo. */
	void Render(float* OutStereo, int32 NumFrames, const FApexMusicParams& P);

	int32 GetBar() const { return (int32)(StepIndex / 16); }
	int32 GetSection() const { return (int32)((StepIndex / 128) % (SongBars / 8)); }
	float GetBpm() const { return Bpm; }
	/** Bitmask of the layers currently audible: 1 pad, 2 arp, 4 bass, 8 drums, 16 lead, 32 riser. */
	uint32 GetLayerMask() const { return LayerMask; }

private:
	void TriggerStep();
	void ApplyLayers(const FApexMusicParams& P, int64 NextStep);
	float CombL(int32 i, float X);
	float CombR(int32 i, float X);

	static constexpr int32 DelaySize = 32768;
	static constexpr int32 CombSize = 2048;
	static constexpr int32 ApSize = 1024;

	float SR = 48000.f;
	EMode Mode = EMode::Race;
	float Bpm = 126.f;
	float SamplesPerStep = 5714.f;
	float StepCounter = 0.f;
	int64 StepIndex = -1;
	int32 PendingJump = -1;
	uint32 LayerMask = 1;
	bool bLayerArp = false, bLayerBass = false, bLayerDrums = false, bLayerLead = false, bLayerHats16 = false, bBuildActive = false;
	float GArp = 0.f, GBass = 0.f, GDrums = 0.f, GLead = 0.f, GRiser = 0.f;   // smoothed layer gains
	float SIntensity = 0.5f, SDuck = 0.f, SMuffle = 0.f, SGain = 0.f;
	float KLayer = 0.f, KParam = 0.f, KDuckAtk = 0.f, KDuckRel = 0.f;

	// drums
	float KickT = -1.f, KickPh = 0.f, KickVel = 1.f;
	float SnareT = -1.f, SnarePh = 0.f, SnareVel = 1.f;
	float HatT = -1.f, HatTau = 0.03f, HatVel = 1.f, HatLp = 0.f, HatHp = 0.f;
	float CrashT = -1.f, CrashLp = 0.f;
	float TomT = -1.f, TomF = 120.f, TomPh = 0.f;
	ApexDsp::FSvf SnareSvf;
	float PumpEnv = 0.f;
	FApexDeclick KickDc, SnareDc, TomDc, BassDc, ArpDc;
	float DeclickDecay = 0.99f;
	float BassLen = 1.f;          // decay stretch of the bass filter envelope (long notes in the break)

	// bass
	float BassT = -1.f, BassGate = 0.1f, BassHz = 55.f, BassVel = 1.f, BassPh1 = 0.f, BassPh2 = 0.f, BassLp1 = 0.f, BassLp2 = 0.f;

	// arp
	float ArpT = -1.f, ArpHz = 440.f, ArpVel = 1.f, ArpPh = 0.f, ArpPh2 = 0.f;
	int32 ArpIndex = 0;
	ApexDsp::FSvf ArpSvf;

	// pad
	float PadHz[4] = { 220.f, 261.6f, 329.6f, 440.f };
	float PadTarget[4] = { 220.f, 261.6f, 329.6f, 440.f };
	float PadPh[8] = { 0.f, 0.13f, 0.29f, 0.41f, 0.53f, 0.67f, 0.79f, 0.91f };
	float PadLfoPh = 0.f;
	ApexDsp::FSvf PadSvfL, PadSvfR;

	// lead
	float LeadT = -1.f, LeadHz = 440.f, LeadTargetHz = 440.f, LeadEnv = 0.f, LeadPh1 = 0.f, LeadPh2 = 0.f, LeadPh3 = 0.f, LeadVibPh = 0.f, LeadLp1 = 0.f, LeadLp2 = 0.f;
	bool bLeadGate = false;

	// riser
	float RiserT = 0.f;
	ApexDsp::FSvf RiserSvf;

	// fx
	float DelayL[DelaySize];
	float DelayR[DelaySize];
	int32 DelayPos = 0;
	int32 DelaySamples = 12000;
	float DelayLpL = 0.f, DelayLpR = 0.f;
	float CombBufL[4][CombSize];
	float CombBufR[4][CombSize];
	int32 CombLen[4] = { 1116, 1188, 1277, 1356 };
	int32 CombPos[4] = { 0, 0, 0, 0 };
	int32 CombLenR[4] = { 1139, 1211, 1300, 1379 };
	int32 CombPosR[4] = { 0, 0, 0, 0 };
	float CombStoreL[4] = { 0.f, 0.f, 0.f, 0.f };
	float CombStoreR[4] = { 0.f, 0.f, 0.f, 0.f };
	float ApBufL[2][ApSize];
	float ApBufR[2][ApSize];
	int32 ApLen[2] = { 556, 441 };
	int32 ApPos[2] = { 0, 0 };
	int32 ApLenR[2] = { 579, 464 };
	int32 ApPosR[2] = { 0, 0 };
	float MufL1 = 0.f, MufL2 = 0.f, MufR1 = 0.f, MufR2 = 0.f;
	float DcL = 0.f, DcR = 0.f;

	ApexDsp::FRng Rng;
};
// @portable-end

USTRUCT()
struct FApexMasterBusSettings
{
	GENERATED_BODY()
};

/**
 * The effect on the master submix: make-up gain and the limiter. (The engine's own dynamics processor sat in the chain
 * without doing anything: the recorded bus was the plain sum of the voices.) In test runs it also records exactly what
 * would reach the device (the "master" stem), tracks its peak, then silences the bus if muted.
 */
class FApexMasterBus : public FSoundEffectSubmix
{
public:
	virtual void Init(const FSoundEffectSubmixInitData& InInitData) override;
	virtual void OnProcessAudio(const FSoundEffectSubmixInputData& InData, FSoundEffectSubmixOutputData& OutData) override;
	virtual void OnPresetChanged() override {}

private:
	int32 SampleRateI = 48000;
	FApexLimiterCore Limiter;
	uint32 DipSeen = 0;            // see GResumeDip in ApexSfx.cpp
	int32 DipFrame = -1;           // frames since the dip began, -1 none
	float DipGain = 1.f;
};

UCLASS()
class NEONAPEX_API UApexMasterBusPreset : public USoundEffectSubmixPreset
{
	GENERATED_BODY()
public:
	EFFECT_PRESET_METHODS(ApexMasterBus)

	UPROPERTY() FApexMasterBusSettings Settings;
};

/**
 * One procedural one-shot voice. The game thread calls Trigger(); the request is packed into a single
 * 64-bit atomic that the audio thread picks up at its next buffer, so there are no locks and no
 * allocation on the audio thread. The voice keeps running (outputting silence) between sounds.
 */
UCLASS(ClassGroup = (Apex))
class NEONAPEX_API UApexOneShotSynth : public USynthComponent
{
	GENERATED_BODY()

public:
	UApexOneShotSynth(const FObjectInitializer& ObjectInitializer);

	/** Game thread. Gain is linear 0..4, Pitch is a multiplier 0.25..4. CaptureGain approximates 3D attenuation for the tap. */
	void Trigger(EApexSfx Type, float InGain, float InPitch, float InCaptureGain = 1.f);

	/** Game thread estimate: true if the last triggered sound has finished. */
	bool IsIdle(double NowSeconds) const { return NowSeconds >= BusyUntil; }

	/** Game thread: when the current sound started (for voice stealing). */
	double GetStartTime() const { return StartTime; }

	bool bSpatialVoice = false;

protected:
	// UE-API-CHECK: USynthComponent virtuals in 5.8 are `bool Init(int32& SampleRate)` and `int32 OnGenerateAudio(float*, int32)`; NumChannels is a protected member.
	virtual bool Init(int32& SampleRate) override;
	virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override;

private:
	// --- shared between threads ---
	/** [63..40] sequence, [39..32] type, [31..16] gain Q16 (x4), [15..0] pitch Q16 (x4). */
	std::atomic<uint64> Pending{ 0 };
	std::atomic<float> CaptureGain{ 1.f };
	uint32 TriggerSeq = 0;        // game thread
	double BusyUntil = 0.0;       // game thread
	double StartTime = -1000.0;   // game thread

	// --- audio thread only ---
	uint32 LastSeq = 0;
	int32 SampleRateI = 48000;
	FApexSfxVoiceCore Core;
};

/** Stereo music voice. The game thread writes FApexMusicParams through atomics; the core is created in Init(). */
UCLASS(ClassGroup = (Apex))
class NEONAPEX_API UApexMusicSynth : public USynthComponent
{
	GENERATED_BODY()

public:
	UApexMusicSynth(const FObjectInitializer& ObjectInitializer);

	void SetMode(FApexMusicCore::EMode InMode) { Mode = InMode; }
	/** Game thread. */
	void SetParams(float Intensity, float Duck, float Muffle, float Gain, bool bBuild);
	/** Game thread: restart at Bar (the race drop on GO). */
	void RequestJump(int32 Bar);

	/** Game thread view of the audio thread (for logs). */
	int32 GetBar() const { return AtBar.load(std::memory_order_relaxed); }
	uint32 GetLayerMask() const { return AtLayers.load(std::memory_order_relaxed); }

protected:
	virtual bool Init(int32& SampleRate) override;
	virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override;

private:
	FApexMusicCore::EMode Mode = FApexMusicCore::EMode::Menu;
	TUniquePtr<FApexMusicCore> Core;
	int32 SampleRateI = 48000;

	std::atomic<float> AtIntensity{ 0.5f };
	std::atomic<float> AtDuck{ 0.f };
	std::atomic<float> AtMuffle{ 0.f };
	std::atomic<float> AtGain{ 0.f };
	std::atomic<bool> AtBuild{ false };
	std::atomic<uint32> AtJumpSeq{ 0 };
	std::atomic<int32> AtJumpBar{ 0 };
	std::atomic<int32> AtBar{ 0 };
	std::atomic<uint32> AtLayers{ 0 };
	uint32 JumpSeqGame = 0;
	uint32 JumpSeqSeen = 0;
};

/** Per-world owner of the one-shot voice pool, the music voice, the duck bus and the capture tap. */
UCLASS()
class NEONAPEX_API UApexSfxSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override; // UE-API-CHECK: UWorldSubsystem::DoesSupportWorldType signature in 5.8
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableWhenPaused() const override { return true; }

	void PlaySfx(EApexSfx Type, const FVector& Location, float Volume, bool bSpatial);

	/** Push the music down by Amount (0..1); the strongest request wins and releases over ~0.8 s. */
	void Duck(float Amount);
	float GetDuck() const { return DuckLevel; }

	static constexpr int32 Max2DVoices = 6;
	static constexpr int32 Max3DVoices = 8;

private:
	UApexOneShotSynth* AcquireVoice(bool bSpatial, double Now);
	UApexOneShotSynth* CreateVoice(bool bSpatial);
	AActor* GetVoiceOwner();
	void StartMusic();
	void UpdateMusic(float DeltaTime);
	void LogStats();
	int32 CountBusy(const TArray<TObjectPtr<UApexOneShotSynth>>& Voices, double Now) const;

	UPROPERTY(Transient) TArray<TObjectPtr<UApexOneShotSynth>> Voices2D;
	UPROPERTY(Transient) TArray<TObjectPtr<UApexOneShotSynth>> Voices3D;
	UPROPERTY(Transient) TObjectPtr<UApexMusicSynth> Music;
	UPROPERTY(Transient) TObjectPtr<AActor> VoiceOwner;
	/** Make-up gain and limiter on the master submix while this world plays (removed in Deinitialize). */
	UPROPERTY(Transient) TObjectPtr<USoundEffectSubmixPreset> MasterBus;

	double LastPlayTime[(int32)EApexSfx::MAX] = {};
	uint32 PitchSeed = 0x1234567u;
	float DuckLevel = 0.f;
	float DuckHold = 0.f;
	float StatsTimer = 0.f;
	float StatsInterval = 2.f;
	float WorldTime = 0.f;
	float CaptureStopAt = -1.f;
	float CaptureStartAt = -1.f;
	float VolumeAtPause = -1.f;    // master volume when the pause began, -1 while running
	bool bRaceWorld = false;
	bool bMusicFinished = false;
	bool bBeganPlay = false;
	uint8 LastPhase = 255;
	int32 SfxPlayed = 0;
	int32 SfxStolen = 0;
	int32 SfxCulled = 0;
	int32 PeakBusy2D = 0;
	int32 PeakBusy3D = 0;
};
