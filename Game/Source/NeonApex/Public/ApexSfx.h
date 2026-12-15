// NEON APEX - procedural one-shot sound effects (system 2: FX & audio).
//
// Every gameplay / UI sound goes through ApexSfx::Play so that swapping in real sound assets later is
// local to ApexSfx.cpp. Sounds are synthesized on the audio thread by a small pool of UApexOneShotSynth
// voices owned by a per-world UApexSfxSubsystem: 2D voices (UI + player feedback, keep playing while
// paused) and 3D voices (spatialized world events such as an AI car's crash).
//
// Also hosts ApexDsp: tiny allocation-free DSP helpers shared with UApexEngineAudioComponent.
#pragma once

#include "CoreMinimal.h"
#include "Components/SynthComponent.h"
#include "Subsystems/WorldSubsystem.h"
#include <atomic>
#include "ApexSfx.generated.h"

class AActor;

/** All one-shot sounds. Contract: ARCHITECTURE.md section 2. */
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
	MAX UMETA(Hidden)
};

namespace ApexSfx
{
	/**
	 * Play a one-shot procedural sound.
	 * Location == ZeroVector plays it 2D (UI / player feedback, unaffected by pause); any other location
	 * plays it spatialized in the world. Volume is linear (0..~2) and is multiplied by the master volume.
	 */
	NEONAPEX_API void Play(UObject* WorldContext, EApexSfx Type, FVector Location = FVector::ZeroVector, float Volume = 1.f);

	/** Nominal length of a sound in seconds (used for voice allocation). */
	NEONAPEX_API float GetDuration(EApexSfx Type);
}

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

	/** Band-limited sawtooth, -1..1. Advances Phase by Inc (= Hz / SampleRate). */
	FORCEINLINE float Saw(float& Phase, float Inc)
	{
		Inc = FMath::Clamp(Inc, 1e-6f, 0.45f);
		const float V = 2.f * Phase - 1.f - PolyBlep(Phase, Inc);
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

	/** Game thread. Gain is linear 0..4, Pitch is a multiplier 0.25..4. */
	void Trigger(EApexSfx Type, float InGain, float InPitch);

	/** Game thread estimate: true if the last triggered sound has finished. */
	bool IsIdle(double NowSeconds) const { return NowSeconds >= BusyUntil; }

	/** Game thread: when the current sound started (for voice stealing). */
	double GetStartTime() const { return StartTime; }

protected:
	// UE-API-CHECK: USynthComponent virtuals in 5.8 are `bool Init(int32& SampleRate)` and `int32 OnGenerateAudio(float*, int32)`; NumChannels is a protected member.
	virtual bool Init(int32& SampleRate) override;
	virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override;

private:
	void StartSound(uint32 TypeIndex, float InGain, float InPitch);
	float RenderSample();

	// --- shared between threads ---
	/** [63..40] sequence, [39..32] type, [31..16] gain Q16 (x4), [15..0] pitch Q16 (x4). */
	std::atomic<uint64> Pending{ 0 };
	uint32 TriggerSeq = 0;        // game thread
	double BusyUntil = 0.0;       // game thread
	double StartTime = -1000.0;   // game thread

	// --- audio thread only ---
	uint32 LastSeq = 0;
	float SampleRateF = 48000.f;
	float InvSampleRate = 1.f / 48000.f;
	bool bPlaying = false;
	uint8 CurType = 0;
	float CurGain = 1.f;
	float CurPitch = 1.f;
	float T = 0.f;                // seconds since start
	float Duration = 0.5f;
	float Ph[6] = { 0.f, 0.f, 0.f, 0.f, 0.f, 0.f };
	float Lp1 = 0.f, Lp2 = 0.f;
	float Coef = 0.f;             // control-rate one-pole coefficient
	float Crackle = 0.f;
	ApexDsp::FSvf Svf;
	ApexDsp::FSvf Svf2;
	ApexDsp::FRng Rng;
	int32 ControlCounter = 0;
};

/** Per-world owner of the one-shot voice pool. Created automatically for game and PIE worlds. */
UCLASS()
class NEONAPEX_API UApexSfxSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override; // UE-API-CHECK: UWorldSubsystem::DoesSupportWorldType signature in 5.8
	virtual void Deinitialize() override;

	void PlaySfx(EApexSfx Type, const FVector& Location, float Volume, bool bSpatial);

	static constexpr int32 Max2DVoices = 5;
	static constexpr int32 Max3DVoices = 8;

private:
	UApexOneShotSynth* AcquireVoice(bool bSpatial, double Now);
	UApexOneShotSynth* CreateVoice(bool bSpatial);
	AActor* GetVoiceOwner();

	UPROPERTY(Transient) TArray<TObjectPtr<UApexOneShotSynth>> Voices2D;
	UPROPERTY(Transient) TArray<TObjectPtr<UApexOneShotSynth>> Voices3D;
	UPROPERTY(Transient) TObjectPtr<AActor> VoiceOwner;

	double LastPlayTime[(int32)EApexSfx::MAX] = {};
	uint32 PitchSeed = 0x1234567u;
};
