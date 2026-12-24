#include "ApexSfx.h"
#include "ApexGameInstance.h"
#include "ApexRaceGameState.h"
#include "ApexSampleAudio.h"
#include "ApexTrackLayouts.h"
#include "ApexVehicle.h"
#include "ApexEngineAudioComponent.h"
#include "AudioMixerBlueprintLibrary.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "Components/SceneComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundAttenuation.h"
#include "HAL/PlatformTime.h"
#include "HAL/CriticalSection.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"

DEFINE_LOG_CATEGORY(LogApexAudio);

// @portable-begin
// =============================================================================================
// One-shot sounds. Durations in seconds; the render code fades each sound out over its last 15 ms.
// =============================================================================================

namespace ApexSfxData
{
	constexpr float Durations[(int32)EApexSfx::MAX] =
	{
		0.07f,  // UIMove
		0.36f,  // UIConfirm
		0.16f,  // UIBack
		0.42f,  // CountBeep
		1.30f,  // CountGo
		0.50f,  // NearMiss
		1.40f,  // Takedown
		1.30f,  // Crash
		0.95f,  // NitroStart
		1.80f,  // Shockwave
		0.85f,  // PerfectNitro
		0.42f,  // Land
		0.60f,  // Whoosh
		1.70f,  // Finish
		0.36f,  // Bump
	};

	FORCEINLINE float Bell(float U)
	{
		const float S = FMath::Sin(PI * FMath::Clamp(U, 0.f, 1.f));
		return S * S;
	}
}

float FApexSfxVoiceCore::Duration(uint32 TypeIndex)
{
	return TypeIndex < (uint32)EApexSfx::MAX ? ApexSfxData::Durations[TypeIndex] : 0.5f;
}

void FApexSfxVoiceCore::Init(float InSampleRate, uint32 Seed)
{
	SampleRateF = FMath::Max(InSampleRate, 8000.f);
	InvSampleRate = 1.f / SampleRateF;
	Rng.Seed(Seed);
	StealDecay = FMath::Exp(-1.f / (0.002f * SampleRateF));
	bPlaying = false;
}

void FApexSfxVoiceCore::Start(uint32 TypeIndex, float InGain, float InPitch)
{
	if (TypeIndex >= (uint32)EApexSfx::MAX)
	{
		bPlaying = false;
		return;
	}
	if (bPlaying) { Steal.Retrigger(); }
	CurType = (uint8)TypeIndex;
	CurGain = InGain;
	CurPitch = FMath::Max(InPitch, 0.25f);
	T = 0.f;
	Dur = ApexSfxData::Durations[TypeIndex] / CurPitch;
	for (float& P : Ph) { P = 0.f; }
	Lp1 = Lp2 = Lp3 = Hp1 = 0.f;
	Coef = 0.f;
	Crackle = 0.f;
	PingEnv = 0.f;
	PingInc = 0.f;
	PingPh = 0.f;
	Svf.Reset();
	Svf2.Reset();
	Svf3.Reset();
	ControlCounter = 0;
	bPlaying = true;
}

void FApexSfxVoiceCore::Render(float* Out, int32 NumFrames)
{
	int32 i = 0;
	for (; i < NumFrames && bPlaying; ++i)
	{
		Out[i] = Steal.Process(RenderSample(), StealDecay);
	}
	if (i < NumFrames) { Steal = FApexDeclick(); }
	for (; i < NumFrames; ++i)
	{
		Out[i] = 0.f;
	}
}

float FApexSfxVoiceCore::RenderSample()
{
	using namespace ApexDsp;
	using ApexSfxData::Bell;

	if (T >= Dur)
	{
		bPlaying = false;
		return 0.f;
	}

	// Sounds are authored in "pitch 1" time; Pitch speeds them up and raises every frequency.
	const float P = CurPitch;
	const float Ts = T * P;                                    // authored time
	const float U = Ts / ApexSfxData::Durations[CurType];      // 0..1 progress
	const float Isr = InvSampleRate * P;                       // phase increment per authored Hz
	const bool bControl = (ControlCounter-- <= 0);
	if (bControl) { ControlCounter = 32; }

	float Out = 0.f;
	const float Noise = Rng.Bipolar();

	// Random short metallic / glass "pings" for debris (one at a time, retriggered).
	auto Ping = [&](float Rate, float FLo, float FHi, float Tau) -> float
	{
		if (Rng.Unit() < Rate)
		{
			PingEnv = 0.5f + 0.5f * Rng.Unit();
			PingInc = (FLo + (FHi - FLo) * Rng.Unit()) * Isr;
		}
		PingEnv *= FMath::Exp(-InvSampleRate / Tau);
		return Sine(PingPh, PingInc) * PingEnv;
	};

	switch ((EApexSfx)CurType)
	{
	case EApexSfx::UIMove:
	{
		// Glassy tick: a short FM blip with a 2 ms click.
		const float Mod = Sine(Ph[1], 3150.f * Isr) * 1.4f * FMath::Exp(-Ts / 0.01f);
		Ph[0] += Mod * 0.002f;
		if (Ph[0] < 0.f) { Ph[0] += 1.f; }
		const float Tone = Sine(Ph[0], (2100.f - 200.f * U) * Isr);
		Hp1 += 0.35f * (Noise - Hp1);
		const float Click = (Noise - Hp1) * FMath::Exp(-Ts / 0.0015f) * 0.5f;
		Out = (Tone * EnvAD(Ts, 0.002f, 0.016f) + Click) * 0.30f;
		break;
	}
	case EApexSfx::UIConfirm:
	{
		// Two-note bell (E6 -> B6) plus a soft echo of the second note.
		auto BellNote = [&](float Start, float F, int32 Pi, float Level) -> float
		{
			const float Lt = Ts - Start;
			if (Lt < 0.f) { return 0.f; }
			const float Idx = 2.2f * FMath::Exp(-Lt / 0.05f);
			const float M = Sine(Ph[Pi + 1], 2.f * F * Isr) * Idx;
			const float C = FMath::Sin(TwoPi * Ph[Pi] + M);
			Ph[Pi] += F * Isr;
			if (Ph[Pi] >= 1.f) { Ph[Pi] -= 1.f; }
			return C * EnvAD(Lt, 0.002f, 0.07f) * Level;
		};
		Out = (BellNote(0.f, 1318.5f, 0, 0.8f) + BellNote(0.06f, 1975.5f, 2, 1.f) + BellNote(0.19f, 1975.5f, 4, 0.3f)) * 0.30f;
		break;
	}
	case EApexSfx::UIBack:
	{
		const float F = 880.f - 300.f * FMath::Min(U * 1.6f, 1.f);
		Out = SoftClip(1.6f * Sine(Ph[0], F * Isr)) * EnvAD(Ts, 0.003f, 0.045f) * 0.34f;
		break;
	}
	case EApexSfx::CountBeep:
	{
		// Punchy synth beep: soft square at F#5 with an octave and a sub, held 140 ms, with a short airy tail.
		const float F = 740.f;
		const float Tone = 0.6f * SoftClip(3.f * Sine(Ph[0], F * Isr)) + 0.25f * Sine(Ph[1], 2.f * F * Isr) + 0.25f * Sine(Ph[2], 0.5f * F * Isr);
		const float Env = Ts < 0.004f ? Ts / 0.004f : (Ts < 0.14f ? 1.f : FMath::Exp(-(Ts - 0.14f) / 0.035f));
		const float Tail = Sine(Ph[3], F * 1.003f * Isr) * (Ts < 0.14f ? 0.f : FMath::Exp(-(Ts - 0.14f) / 0.12f)) * 0.18f;
		Out = (Tone * Env + Tail) * 0.42f;
		break;
	}
	case EApexSfx::CountGo:
	{
		// Bright A-major supersaw stab through an opening low-pass, a sub drop and a rising air swell.
		static constexpr float Notes[4] = { 440.f, 554.37f, 659.25f, 880.f };
		const float Vib = 1.f + 0.003f * FMath::Sin(TwoPi * 5.5f * Ts);
		float Chord = 0.f;
		for (int32 n = 0; n < 4; ++n)
		{
			Chord += Saw(Ph[n * 2], Notes[n] * 0.996f * Vib * Isr) + Saw(Ph[n * 2 + 1], Notes[n] * 1.004f * Vib * Isr);
		}
		Chord *= 0.125f;
		if (bControl)
		{
			const float Cut = 900.f + 5200.f * FMath::Min(Ts / 0.06f, 1.f) - 3600.f * FMath::Max(0.f, FMath::Min((Ts - 0.5f) / 0.7f, 1.f));
			Svf.Set(FMath::Max(Cut, 300.f) * P, 0.9f, SampleRateF);
			Svf2.Set((600.f + 3000.f * U) * P, 1.2f, SampleRateF);
		}
		const float Env = Ts < 0.008f ? Ts / 0.008f : (Ts < 0.75f ? 1.f - 0.25f * (Ts - 0.008f) / 0.75f : 0.75f * FMath::Exp(-(Ts - 0.75f) / 0.16f));
		const float Sub = SoftClip(1.5f * FMath::Sin(TwoPi * Lp3)) * FMath::Exp(-Ts / 0.35f) * 0.5f;
		Lp3 += (110.f - 55.f * FMath::Min(Ts / 0.3f, 1.f)) * Isr;
		if (Lp3 >= 1.f) { Lp3 -= 1.f; }
		const float Air = Svf2.BandPass(Noise) * Bell(U) * 0.25f;
		Out = (Svf.LowPass(Chord) * 1.2f * Env + Sub + Air) * 0.72f;
		break;
	}
	case EApexSfx::NearMiss:
	case EApexSfx::Whoosh:
	{
		const bool bNear = CurType == (uint8)EApexSfx::NearMiss;
		if (bControl)
		{
			// Near miss: Doppler-like fall from bright to dark as the car passes.
			const float Fc = bNear ? (3800.f - 3000.f * U) * (0.35f + 0.65f * Bell(U * 0.8f + 0.1f)) + 300.f : (300.f + 1700.f * Bell(U));
			Svf.Set(Fc * P, bNear ? 1.8f : 1.2f, SampleRateF);
		}
		const float Peak = bNear ? 0.32f : 0.45f;
		const float Env = U < Peak ? FMath::Square(U / Peak) : FMath::Exp(-(U - Peak) * (bNear ? 7.f : 6.f));
		float S = Svf.BandPass(Noise) * 2.4f;
		if (bNear)
		{
			S += 0.12f * Sine(Ph[0], (1500.f - 1000.f * U) * Isr);
		}
		Lp1 += 0.02f * (Noise - Lp1);
		S += Lp1 * (bNear ? 0.8f : 1.5f);
		Out = SoftClip(S * Env * 0.75f) * 0.9f;
		break;
	}
	case EApexSfx::Takedown:
	{
		// Sub boom + crunching metal grains + ringing panels + glass shards.
		const float Boom = SoftClip(1.8f * Sine(Ph[0], (36.f + 120.f * FMath::Exp(-Ts / 0.04f)) * Isr)) * FMath::Exp(-Ts / 0.32f) * 0.9f;
		if (bControl)
		{
			Svf.Set((450.f + 4200.f * FMath::Exp(-Ts / 0.14f)) * P, 0.8f, SampleRateF);
			Svf2.Set((1800.f + 900.f * Rng.Unit()) * P, 3.f, SampleRateF);
		}
		if (Rng.Unit() < 0.012f * FMath::Exp(-Ts / 0.3f))
		{
			Crackle = 1.f;
		}
		Crackle *= 0.9975f;
		const float Body = Svf.LowPass(Noise) * FMath::Exp(-Ts / 0.12f) * 1.6f;
		const float Grind = Svf2.BandPass(Noise) * Crackle * 2.2f;
		const float Ring =
			Sine(Ph[1], 412.f * Isr) * FMath::Exp(-Ts / 0.35f) * 0.10f +
			Sine(Ph[2], 1033.f * Isr) * FMath::Exp(-Ts / 0.25f) * 0.08f +
			Sine(Ph[3], 1730.f * Isr) * FMath::Exp(-Ts / 0.18f) * 0.06f +
			Sine(Ph[4], 2650.f * Isr) * FMath::Exp(-Ts / 0.12f) * 0.05f;
		Hp1 += 0.6f * (Noise - Hp1);
		const float Glass = Ping(0.0016f * FMath::Exp(-Ts / 0.35f), 3200.f, 8800.f, 0.035f) * 0.22f + (Noise - Hp1) * FMath::Exp(-Ts / 0.18f) * 0.12f;
		Out = SoftClip((Boom + Body + Grind + Ring + Glass) * 1.4f) * 0.95f;
		break;
	}
	case EApexSfx::Crash:
	{
		const float Thump = Sine(Ph[0], (34.f + 70.f * FMath::Exp(-Ts / 0.07f)) * Isr) * FMath::Exp(-Ts / 0.3f);
		if (bControl)
		{
			Svf.Set((300.f + 3500.f * FMath::Exp(-Ts / 0.35f)) * P, 0.7f, SampleRateF);
			Svf2.Set(2600.f * P, 2.5f, SampleRateF);
		}
		const float Body = Svf.LowPass(Noise) * FMath::Exp(-Ts / 0.28f) * 1.8f;
		// Random metal crackles that thin out over time.
		if (Rng.Unit() < 0.005f * FMath::Exp(-Ts / 0.5f))
		{
			Crackle = 1.f;
		}
		Crackle *= 0.995f;
		const float Bits = Svf2.BandPass(Noise * Crackle) * 1.6f;
		const float Debris = Ping(0.0009f * FMath::Exp(-Ts / 0.45f), 1400.f, 4200.f, 0.05f) * 0.16f;
		Out = SoftClip((Thump + Body + Bits + Debris) * 1.4f) * 0.95f;
		break;
	}
	case EApexSfx::NitroStart:
	{
		// Ignition "fwoomp" + low thump + turbo spool chirp.
		if (bControl)
		{
			const float Fc = Ts < 0.08f ? 250.f + 3800.f * (Ts / 0.08f) : 1400.f + 2600.f * FMath::Exp(-(Ts - 0.08f) / 0.25f);
			Svf.Set(Fc * P, 0.8f, SampleRateF);
		}
		const float Env = Ts < 0.03f ? Ts / 0.03f : FMath::Exp(-(Ts - 0.03f) / 0.32f);
		const float Rush = Svf.LowPass(Noise) * 1.4f;
		const float Thump = SoftClip(2.f * Sine(Ph[0], (75.f - 30.f * FMath::Min(Ts / 0.15f, 1.f)) * Isr)) * FMath::Exp(-Ts / 0.12f) * 0.55f;
		const float SpoolF = 1500.f + 4200.f * FMath::Min(Ts / 0.55f, 1.f);
		const float Spool = Sine(Ph[1], SpoolF * Isr) * 0.07f * Bell(FMath::Min(Ts / 0.8f, 1.f));
		Out = SoftClip((Rush * Env + Thump + Spool) * 0.9f) * 0.9f;
		break;
	}
	case EApexSfx::Shockwave:
	{
		const float Boom = SoftClip(2.2f * Sine(Ph[0], (27.f + 60.f * FMath::Exp(-Ts / 0.22f)) * Isr)) * FMath::Exp(-Ts / 0.75f) * 0.9f;
		const float Crack = Noise * FMath::Exp(-Ts / 0.012f) * 0.9f;
		if (bControl)
		{
			Coef = OnePoleCoef(380.f * P, SampleRateF);
			Svf.Set((5000.f * FMath::Exp(-Ts / 0.3f) + 250.f) * P, 1.4f, SampleRateF);
		}
		Lp1 += Coef * (Noise - Lp1);
		const float Rumble = Lp1 * FMath::Exp(-Ts / 0.6f) * 2.2f;
		const float Whomp = Svf.BandPass(Noise) * FMath::Exp(-Ts / 0.45f) * 0.6f;
		const float Zap = Sine(Ph[1], (2600.f * FMath::Exp(-Ts / 0.12f) + 180.f) * Isr) * 0.12f * FMath::Exp(-Ts / 0.35f);
		Out = SoftClip((Boom + Crack + Rumble + Whomp + Zap) * 1.2f) * 0.93f;
		break;
	}
	case EApexSfx::PerfectNitro:
	{
		float S = 0.f;
		if (Ts < 0.06f)
		{
			S += Sine(Ph[0], (700.f + 1400.f * (Ts / 0.06f)) * Isr) * 0.25f * (1.f - Ts / 0.06f);
		}
		S += Sine(Ph[1], 1318.5f * Isr) * FMath::Exp(-Ts / 0.28f) * 0.40f;
		S += Sine(Ph[2], 1975.5f * Isr) * FMath::Exp(-Ts / 0.20f) * 0.30f;
		S += Sine(Ph[3], 2637.f * Isr) * FMath::Exp(-Ts / 0.12f) * 0.18f;
		// Shimmer: a slightly detuned copy an octave up, tremolo'd.
		S += Sine(Ph[4], 2643.f * Isr) * FMath::Exp(-Ts / 0.35f) * 0.10f * (0.5f + 0.5f * FMath::Sin(TwoPi * 11.f * Ts));
		if (bControl)
		{
			Svf2.Set(6000.f * P, 0.7f, SampleRateF);
		}
		S += Svf2.HighPass(Noise) * FMath::Exp(-Ts / 0.12f) * 0.12f;
		Out = S * FMath::Min(Ts / 0.002f, 1.f) * 0.75f;
		break;
	}
	case EApexSfx::Land:
	{
		// Suspension thump + a tyre chirp + a short body clunk.
		const float Thump = Sine(Ph[0], (52.f + 55.f * FMath::Exp(-Ts / 0.035f)) * Isr) * FMath::Exp(-Ts / 0.12f);
		if (bControl)
		{
			Coef = OnePoleCoef(900.f * P, SampleRateF);
			Svf.Set(1500.f * P, 6.f, SampleRateF);
		}
		Lp1 += Coef * (Noise - Lp1);
		const float Chirp = Svf.BandPass(Noise) * EnvAD(Ts - 0.01f, 0.005f, 0.05f) * 0.9f;
		const float Clunk = Sine(Ph[1], 190.f * Isr) * EnvAD(Ts - 0.03f, 0.002f, 0.04f) * 0.25f;
		Out = SoftClip((Thump + Lp1 * FMath::Exp(-Ts / 0.05f) * 1.6f + Chirp + Clunk) * 1.3f) * 0.9f;
		break;
	}
	case EApexSfx::Finish:
	{
		// Fanfare: C-E-G-C arpeggio landing on a held supersaw chord.
		static constexpr float Notes[4] = { 523.25f, 659.25f, 783.99f, 1046.5f };
		const int32 Note = FMath::Min(3, (int32)(Ts / 0.11f));
		const float Local = Ts - Note * 0.11f;
		const float F = Notes[Note];
		const float Tone = 0.6f * SoftClip(2.f * Sine(Ph[0], F * Isr)) + 0.25f * Saw(Ph[1], F * 1.002f * Isr) + 0.15f * Sine(Ph[2], 2.f * F * Isr);
		float S = Tone * EnvAD(Local, 0.005f, Note == 3 ? 0.4f : 0.06f) * 0.4f;
		if (Ts > 0.33f)
		{
			const float Ct = Ts - 0.33f;
			const float Chord = (Saw(Ph[3], 261.6f * Isr) + Saw(Ph[4], 329.6f * 1.003f * Isr) + Saw(Ph[5], 392.f * 0.997f * Isr) + Saw(Ph[6], 523.25f * 1.002f * Isr)) * 0.25f;
			if (bControl)
			{
				Svf.Set((1200.f + 2400.f * FMath::Exp(-Ct / 0.4f)) * P, 0.8f, SampleRateF);
			}
			S += Svf.LowPass(Chord) * EnvAD(Ct, 0.02f, 0.5f) * 0.35f;
		}
		Out = S;
		break;
	}
	case EApexSfx::Bump:
	{
		// Medium knock: low thud + hollow panel knock + a little plastic rattle.
		const float Thud = Sine(Ph[0], (48.f + 40.f * FMath::Exp(-Ts / 0.03f)) * Isr) * FMath::Exp(-Ts / 0.09f);
		if (bControl)
		{
			Svf.Set(620.f * P, 2.2f, SampleRateF);
			Svf2.Set(1700.f * P, 3.f, SampleRateF);
		}
		const float Knock = Svf.BandPass(Noise) * FMath::Exp(-Ts / 0.035f) * 1.8f;
		if (Rng.Unit() < 0.004f * FMath::Exp(-Ts / 0.1f))
		{
			Crackle = 1.f;
		}
		Crackle *= 0.993f;
		const float Rattle = Svf2.BandPass(Noise * Crackle) * 1.4f;
		Out = SoftClip((Thud + Knock + Rattle) * 1.3f) * 0.8f;
		break;
	}
	default:
		break;
	}

	// De-click fade at the end.
	const float Remaining = Dur - T;
	if (Remaining < 0.015f)
	{
		Out *= FMath::Max(Remaining / 0.015f, 0.f);
	}

	T += InvSampleRate;
	return FMath::Clamp(Out * CurGain, -1.f, 1.f);
}

void FApexLimiterCore::Init(float SampleRate, float MakeupDb, float CeilingDb)
{
	Makeup = FMath::Pow(10.f, MakeupDb / 20.f);
	Ceiling = FMath::Pow(10.f, CeilingDb / 20.f);
	Look = FMath::Clamp((int32)(0.003f * SampleRate), 8, MaxLook);
	Release = ApexDsp::SmoothCoef(0.15f, SampleRate);
	Gain = Need = MinGain = 1.f;
	Slope = 0.f;
	Pos = Hold = 0;
	FMemory::Memzero(Delay, sizeof(Delay));
}

void FApexLimiterCore::Process(float* Samples, int32 NumFrames, int32 NumChannels)
{
	const int32 Ch = FMath::Clamp(NumChannels, 1, MaxChannels);
	for (int32 f = 0; f < NumFrames; ++f)
	{
		float* Frame = Samples + f * NumChannels;
		float Peak = 0.f;
		for (int32 c = 0; c < Ch; ++c)
		{
			Peak = FMath::Max(Peak, FMath::Abs(Frame[c]) * Makeup);
		}
		const float Want = Peak > Ceiling ? Ceiling / Peak : 1.f;
		if (Want < Gain)
		{
			// Be there by the time this frame leaves the delay line.
			Slope = FMath::Min(Slope, (Want - Gain) / (float)Look);
			Need = Hold > 0 ? FMath::Min(Need, Want) : Want;
			Hold = Look;
		}
		if (Hold > 0)
		{
			--Hold;
			Gain = FMath::Max(Gain + Slope, Need);
			if (Hold == 0) { Slope = 0.f; }
		}
		else
		{
			Gain += Release * (1.f - Gain);
		}
		MinGain = FMath::Min(MinGain, Gain);
		float* D = Delay + Pos * MaxChannels;
		for (int32 c = 0; c < Ch; ++c)
		{
			const float X = D[c] * Makeup * Gain;
			D[c] = Frame[c];
			Frame[c] = FMath::Clamp(X, -Ceiling, Ceiling);
		}
		Pos = (Pos + 1) % Look;
	}
}

// =============================================================================================
// Music. Original material: chord progressions are generic i-VI-III-VII style minor-key moves, the melodies below were
// written for this game. Everything is synthesized; no samples.
// =============================================================================================

namespace ApexMusicData
{
	struct FChord
	{
		int8 Notes[4];   // pad voicing (MIDI)
		int8 Bass;       // bass root (MIDI)
	};

	// Race: A minor, 126 BPM. Verse: Am Am F F C C G G. Chorus: F G Am Am F G C E.
	constexpr FChord RaceVerse[8] = {
		{ { 57, 60, 64, 69 }, 33 }, { { 57, 60, 64, 69 }, 33 }, { { 57, 60, 65, 69 }, 29 }, { { 57, 60, 65, 69 }, 29 },
		{ { 55, 60, 64, 67 }, 36 }, { { 55, 60, 64, 67 }, 36 }, { { 55, 59, 62, 67 }, 31 }, { { 55, 59, 62, 67 }, 31 },
	};
	constexpr FChord RaceChorus[8] = {
		{ { 57, 60, 65, 69 }, 29 }, { { 55, 59, 62, 67 }, 31 }, { { 57, 60, 64, 69 }, 33 }, { { 57, 60, 64, 69 }, 33 },
		{ { 57, 60, 65, 69 }, 29 }, { { 55, 59, 62, 67 }, 31 }, { { 55, 60, 64, 67 }, 36 }, { { 56, 59, 64, 68 }, 28 },
	};
	// Menu: 100 BPM, lusher sevenths. Verse: Am9 Am9 Fmaj7 Fmaj7 Dm9 Dm9 Em7 Em7. Chorus: Fmaj7 G Em7 Am9 x2.
	constexpr FChord MenuVerse[8] = {
		{ { 57, 60, 64, 71 }, 33 }, { { 57, 60, 64, 71 }, 33 }, { { 53, 57, 60, 64 }, 29 }, { { 53, 57, 60, 64 }, 29 },
		{ { 53, 57, 60, 64 }, 38 }, { { 53, 57, 60, 64 }, 38 }, { { 52, 55, 59, 62 }, 28 }, { { 52, 55, 59, 62 }, 28 },
	};
	constexpr FChord MenuChorus[8] = {
		{ { 53, 57, 60, 64 }, 29 }, { { 55, 59, 62, 67 }, 31 }, { { 52, 55, 59, 62 }, 28 }, { { 57, 60, 64, 71 }, 33 },
		{ { 53, 57, 60, 64 }, 29 }, { { 55, 59, 62, 67 }, 31 }, { { 52, 55, 59, 62 }, 28 }, { { 57, 60, 64, 71 }, 33 },
	};

	// Lead hooks on an 8th-note grid (8 per bar, 8 bars). -1 = rest, 0 = hold previous note.
	constexpr int8 RaceHook[64] = {
		69, 0, 72, 0, 69, 67, 65, 0,
		67, 0, 71, 0, 74, 0, 71, 0,
		72, 0, 0, 0, 76, 0, 74, 72,
		69, 0, 0, 0, 0, 0, -1, -1,
		69, 0, 72, 0, 77, 0, 76, 0,
		74, 0, 71, 0, 67, 0, 71, 74,
		76, 0, 0, 0, 79, 0, 76, 0,
		68, 0, 71, 0, 76, 0, 0, -1,
	};
	// Canyon: D minor with a raised seventh on the A chords, 116 BPM.
	// Verse: Dm Dm Bb C Dm Dm Gm A. Chorus: Bb C Dm F Gm Bb C A.
	constexpr FChord CanyonVerse[8] = {
		{ { 57, 62, 65, 69 }, 38 }, { { 57, 62, 65, 69 }, 38 }, { { 58, 62, 65, 70 }, 34 }, { { 55, 60, 64, 67 }, 36 },
		{ { 57, 62, 65, 69 }, 38 }, { { 57, 62, 65, 69 }, 38 }, { { 58, 62, 67, 70 }, 31 }, { { 57, 61, 64, 69 }, 33 },
	};
	constexpr FChord CanyonChorus[8] = {
		{ { 58, 62, 65, 70 }, 34 }, { { 55, 60, 64, 67 }, 36 }, { { 57, 62, 65, 69 }, 38 }, { { 57, 60, 65, 69 }, 29 },
		{ { 58, 62, 67, 70 }, 31 }, { { 58, 62, 65, 70 }, 34 }, { { 55, 60, 64, 67 }, 36 }, { { 57, 61, 64, 69 }, 33 },
	};
	constexpr int8 CanyonHook[64] = {
		74, 0, 77, 76, 74, 0, 70, 0,
		72, 0, 76, 0, 79, 0, 76, 72,
		74, 0, 0, 0, 81, 0, 79, 77,
		77, 0, 76, 0, 72, 0, 69, 0,
		70, 0, 74, 0, 79, 0, 77, 74,
		77, 0, 0, 74, 70, 0, 74, 0,
		76, 0, 79, 0, 84, 0, 79, 76,
		73, 0, 76, 0, 81, 0, 0, -1,
	};
	constexpr int8 MenuHook[64] = {
		76, 0, 0, 0, 72, 0, 0, 0,
		74, 0, 0, 0, 71, 0, 67, 0,
		71, 0, 0, 0, 76, 0, 0, 0,
		72, 0, 0, 0, 0, 0, -1, -1,
		69, 0, 72, 0, 76, 0, 0, 0,
		74, 0, 0, 0, 79, 0, 0, 0,
		79, 0, 76, 0, 71, 0, 0, 0,
		69, 0, 0, 0, 0, 0, -1, -1,
	};

	// Arp step -> chord tone index (0..3 = pad notes, +4 = an octave up).
	constexpr int8 ArpUp[16] = { 0, 1, 2, 3, 4, 3, 2, 1, 0, 1, 2, 3, 4, 5, 6, 5 };
	constexpr int8 ArpWide[16] = { 0, 2, 4, 2, 1, 3, 5, 3, 2, 4, 6, 4, 3, 5, 7, 5 };
	// Canyon: a 3-3-2 picking pattern (-1 = rest).
	constexpr int8 ArpPick[16] = { 0, -1, 2, 4, -1, 2, 5, -1, 0, -1, 3, 4, -1, 3, 6, 4 };

	// Song form, one entry per 8 bars.
	enum ESection : uint8 { SecVerse, SecChorus, SecChorusHigh /* hook an octave up */, SecBreak /* half time */ };
	constexpr uint8 Form[8] = { SecVerse, SecVerse, SecChorus, SecChorusHigh, SecBreak, SecVerse, SecChorus, SecChorusHigh };
	FORCEINLINE uint8 SectionAt(int64 Step) { return Form[(Step / 128) % 8]; }
	FORCEINLINE bool IsChorus(uint8 S) { return S == SecChorus || S == SecChorusHigh; }
}

void FApexMusicCore::Init(float InSampleRate, EMode InMode)
{
	using namespace ApexDsp;
	SR = FMath::Max(InSampleRate, 8000.f);
	Mode = InMode;
	Bpm = Mode == EMode::Race ? 126.f : (Mode == EMode::Canyon ? 116.f : 100.f);
	SamplesPerStep = SR * 60.f / Bpm / 4.f;
	StepCounter = 0.f;
	StepIndex = -1;
	PendingJump = -1;
	KLayer = SmoothCoef(0.06f, SR);
	KParam = SmoothCoef(0.4f, SR);
	KDuckAtk = SmoothCoef(0.03f, SR);
	KDuckRel = SmoothCoef(0.5f, SR);
	Rng.Seed(Mode == EMode::Race ? 0x51A7E5u : (Mode == EMode::Canyon ? 0x5A9DF00u : 0x0DDBA11u));
	DeclickDecay = FMath::Exp(-1.f / (0.0015f * SR));

	// Delay: dotted 8th (3 sixteenths).
	DelaySamples = FMath::Clamp((int32)(SamplesPerStep * 3.f), 64, DelaySize - 1);
	FMemory::Memzero(DelayL, sizeof(DelayL));
	FMemory::Memzero(DelayR, sizeof(DelayR));
	FMemory::Memzero(CombBufL, sizeof(CombBufL));
	FMemory::Memzero(CombBufR, sizeof(CombBufR));
	FMemory::Memzero(ApBufL, sizeof(ApBufL));
	FMemory::Memzero(ApBufR, sizeof(ApBufR));
	static constexpr int32 BaseComb[4] = { 1116, 1188, 1277, 1356 };
	static constexpr int32 BaseAp[2] = { 556, 441 };
	const float Scale = SR / 44100.f;
	for (int32 i = 0; i < 4; ++i)
	{
		CombLen[i] = FMath::Clamp((int32)(BaseComb[i] * Scale * 1.15f), 16, CombSize - 1);
		CombLenR[i] = FMath::Clamp((int32)((BaseComb[i] + 23) * Scale * 1.15f), 16, CombSize - 1);
		CombPos[i] = 0;
		CombPosR[i] = 0;
	}
	for (int32 i = 0; i < 2; ++i)
	{
		ApLen[i] = FMath::Clamp((int32)(BaseAp[i] * Scale), 16, ApSize - 1);
		ApLenR[i] = FMath::Clamp((int32)((BaseAp[i] + 23) * Scale), 16, ApSize - 1);
		ApPos[i] = 0;
		ApPosR[i] = 0;
	}
	SnareSvf.Set(1900.f, 0.8f, SR);
	ArpSvf.Reset();
	PadSvfL.Reset();
	PadSvfR.Reset();
	RiserSvf.Reset();
}

void FApexMusicCore::Jump(int32 Bar)
{
	PendingJump = FMath::Max(Bar, 0);
}

void FApexMusicCore::ApplyLayers(const FApexMusicParams& P, int64 NextStep)
{
	const float I = P.Intensity;
	const bool bChorus = ApexMusicData::IsChorus(ApexMusicData::SectionAt(NextStep));
	bBuildActive = P.bBuild;
	bLayerArp = I > 0.12f;
	bLayerBass = I > 0.3f && !bBuildActive;
	bLayerDrums = I > 0.45f && !bBuildActive;
	bLayerHats16 = I > 0.92f;
	bLayerLead = I > 0.55f && bChorus && !bBuildActive;
}

void FApexMusicCore::TriggerStep()
{
	using namespace ApexDsp;
	using namespace ApexMusicData;

	if (PendingJump >= 0)
	{
		StepIndex = (int64)PendingJump * 16;
		PendingJump = -1;
		CrashT = 0.f;
	}
	else
	{
		++StepIndex;
	}

	const int32 Step = (int32)(StepIndex % 16);
	const uint8 Section = SectionAt(StepIndex);
	const int32 BarInSection = (int32)((StepIndex / 16) % 8);
	const bool bChorus = IsChorus(Section);
	const bool bBreak = Section == SecBreak;
	const bool bRace = Mode == EMode::Race;
	const bool bCanyon = Mode == EMode::Canyon;
	const FChord* Prog = bRace ? (bChorus ? RaceChorus : RaceVerse) : (bCanyon ? (bChorus ? CanyonChorus : CanyonVerse) : (bChorus ? MenuChorus : MenuVerse));
	// Triggers go through these so a note cutting off the previous tail never ticks.
	auto Kick = [this](float Vel, float Pump) { KickDc.Retrigger(); KickT = 0.f; KickVel = Vel; PumpEnv = FMath::Max(PumpEnv, Pump); };
	auto Snare = [this](float Vel) { SnareDc.Retrigger(); SnareT = 0.f; SnareVel = Vel; };
	auto Tom = [this](float Hz) { TomDc.Retrigger(); TomT = 0.f; TomF = Hz; TomPh = 0.f; };
	auto Hat = [this](float Vel, float Tau) { HatT = 0.f; HatVel = Vel; HatTau = Tau; };
	auto Bass = [this](float Note, float Vel, float GateSteps, float Len) { BassDc.Retrigger(); BassHz = MidiHz(Note); BassVel = Vel; BassGate = SamplesPerStep / SR * GateSteps; BassLen = Len; BassT = 0.f; };
	const FChord& Chord = Prog[BarInSection];

	if (Step == 0)
	{
		for (int32 n = 0; n < 4; ++n)
		{
			PadTarget[n] = MidiHz((float)Chord.Notes[n]);
		}
		if (BarInSection == 0 && bLayerDrums)
		{
			CrashT = 0.f;
		}
	}

	// --- drums ---
	if (bLayerDrums)
	{
		const bool bFillBar = BarInSection == 7;
		if (bBreak && !bFillBar)
		{
			// Break: half time, room for the pad and the arp.
			if (Step == 0) { Kick(0.95f, 0.8f); }
			if (Step == 8) { Snare(0.8f); }
			if (bCanyon && (Step == 3 || Step == 6)) { Tom(Step == 3 ? 96.f : 128.f); }
			if (Step % 4 == 2) { Hat(0.4f, 0.05f); }
		}
		else if (bRace)
		{
			if (Step % 4 == 0) { Kick(1.f, 1.f); }
			if (Step == 4 || Step == 12) { Snare(1.f); }
			if (bFillBar && Step >= 13) { Snare(0.35f + 0.2f * (Step - 13)); }
			if (bFillBar && Step == 10) { Tom(190.f); }
			if (bFillBar && Step == 11) { Tom(140.f); }
			if (Step % 4 == 2)
			{
				Hat(0.8f, bChorus ? 0.16f : 0.035f);  // open hats on the chorus offbeats
			}
			else if (bLayerHats16 || (bChorus && (Step & 1)))
			{
				Hat(0.35f, 0.022f);
			}
		}
		else if (bCanyon)
		{
			// Rolling tom groove: kick on 1, the "and" of 2 and 3, low toms answering, a shaker on every 16th.
			if (Step == 0 || Step == 8 || Step == 6) { Kick(Step == 6 ? 0.7f : 1.f, Step == 6 ? 0.6f : 1.f); }
			if (bChorus && Step == 14) { Kick(0.75f, 0.6f); }
			if (Step == 4 || Step == 12) { Snare(0.95f); }
			if (Step == 3) { Tom(105.f); }
			if (Step == 10) { Tom(84.f); }
			if (Step == 11 && BarInSection % 2 == 1) { Tom(130.f); }
			if (bFillBar && Step >= 12) { Tom(200.f - 28.f * (Step - 12)); }
			if (bFillBar && Step >= 14) { Snare(0.45f + 0.2f * (Step - 14)); }
			const bool bOff = Step % 4 == 2;
			Hat(bOff ? 0.55f : ((Step & 1) ? (bLayerHats16 || bChorus ? 0.3f : 0.18f) : 0.26f), bOff ? 0.05f : 0.018f);
		}
		else
		{
			if (Step == 0 || Step == 8 || (Step == 10 && BarInSection % 2 == 1)) { Kick(Step == 10 ? 0.6f : 0.85f, 0.8f); }
			if (Step == 4 || Step == 12) { Snare(0.7f); }
			if (bFillBar && Step == 14) { Tom(150.f); }
			if (Step % 2 == 0) { Hat(Step % 4 == 2 ? 0.5f : 0.28f, 0.03f); }
		}
	}
	else if (bBuildActive && Step % 4 == 0)
	{
		// Countdown: a soft four-on-the-floor heartbeat under the riser.
		Kick(0.45f, 0.5f);
	}

	// --- bass ---
	if (bLayerBass)
	{
		const float Root = (float)Chord.Bass;
		if (bBreak)
		{
			if (Step == 0) { Bass(Root, 0.9f, 10.f, 5.f); }        // one long, slowly closing note per bar
			else if (Step == 12) { Bass(Root + 12.f, 0.6f, 2.5f, 1.5f); }
		}
		else if (bRace)
		{
			// Galloping 16ths: root, with the octave on every off-beat 8th.
			Bass(Root + (Step % 4 == 2 ? 12.f : 0.f), (Step % 2 == 0) ? 1.f : 0.65f, 0.75f, 1.f);
		}
		else if (bCanyon)
		{
			// 3-3-2 pulse with a fifth and an octave pickup.
			if (Step % 8 == 0 || Step % 8 == 3) { Bass(Root, Step % 8 == 0 ? 1.f : 0.8f, 2.1f, 1.6f); }
			else if (Step % 8 == 6) { Bass(Root + (Step == 14 ? 12.f : 7.f), 0.75f, 1.2f, 1.f); }
		}
		else if (Step % 2 == 0)
		{
			const bool bOct = (Step % 4 == 2);
			Bass(Root + (bOct ? 12.f : 0.f), bOct ? 0.7f : 0.9f, 1.5f, 1.f);
		}
	}

	// --- arp ---
	if (bLayerArp && (bRace || bCanyon || Step % 2 == 0 || bChorus))
	{
		const int8* Pattern = bCanyon ? ArpPick : ((bChorus || bBreak) ? ArpWide : ArpUp);
		// The canyon pattern is locked to the bar; the other two run freely across it.
		const int32 Tone = Pattern[bCanyon ? Step : ArpIndex];
		if (Tone >= 0)
		{
			ArpDc.Retrigger();
			ArpHz = MidiHz((float)Chord.Notes[Tone % 4] + 12.f * (float)(Tone / 4 + (bRace ? 1 : 0)));
			ArpVel = (Step % 4 == 0) ? 1.f : 0.7f;
			ArpT = 0.f;
		}
		ArpIndex = (ArpIndex + 1) % 16;
	}

	// --- lead (8th grid) ---
	if (Step % 2 == 0)
	{
		const int8* Hook = bRace ? RaceHook : (bCanyon ? CanyonHook : MenuHook);
		const int8 N = Hook[BarInSection * 8 + Step / 2];
		if (!bLayerLead || N < 0)
		{
			bLeadGate = false;
		}
		else if (N > 0)
		{
			const bool bWasOn = bLeadGate && LeadEnv > 0.05f;
			LeadTargetHz = MidiHz((float)N + ((Section == SecChorusHigh && bRace) ? 12.f : 0.f) - ((Section == SecChorus && bCanyon) ? 12.f : 0.f));
			if (!bWasOn)
			{
				LeadHz = LeadTargetHz;
			}
			bLeadGate = true;
			LeadT = 0.f;
		}
	}

	LayerMask = 1u | (bLayerArp ? 2u : 0u) | (bLayerBass ? 4u : 0u) | (bLayerDrums ? 8u : 0u) | (bLayerLead ? 16u : 0u) | (bBuildActive ? 32u : 0u);
}

float FApexMusicCore::CombL(int32 i, float X)
{
	float& S = CombBufL[i][CombPos[i]];
	const float Y = S;
	CombStoreL[i] = Y * 0.72f + CombStoreL[i] * 0.28f;
	S = X + CombStoreL[i] * 0.83f;
	return Y;
}

float FApexMusicCore::CombR(int32 i, float X)
{
	float& S = CombBufR[i][CombPosR[i]];
	const float Y = S;
	CombStoreR[i] = Y * 0.72f + CombStoreR[i] * 0.28f;
	S = X + CombStoreR[i] * 0.83f;
	return Y;
}

void FApexMusicCore::Render(float* OutStereo, int32 NumFrames, const FApexMusicParams& P)
{
	using namespace ApexDsp;

	const float InvSR = 1.f / SR;
	const bool bRace = Mode != EMode::Menu;
	const bool bCanyon = Mode == EMode::Canyon;
	const float Dt = InvSR;

	for (int32 f = 0; f < NumFrames; ++f)
	{
		// --- sequencer ---
		StepCounter -= 1.f;
		if (StepCounter <= 0.f || PendingJump >= 0)
		{
			StepCounter += SamplesPerStep;
			if (StepCounter <= 0.f) { StepCounter = SamplesPerStep; }
			if (P.bBuild != bBuildActive)
			{
				// The countdown build starts / ends immediately (not on the bar line): drop the groove under the riser.
				bBuildActive = P.bBuild;
				if (bBuildActive)
				{
					bLayerBass = bLayerDrums = bLayerLead = false;
					RiserT = 0.f;
				}
			}
			const int64 NextStep = PendingJump >= 0 ? (int64)PendingJump * 16 : StepIndex + 1;
			if (StepIndex < 0 || NextStep % 16 == 0)
			{
				ApplyLayers(P, NextStep);   // layers switch on bar lines (and on a jump)
			}
			TriggerStep();
		}

		// --- parameter smoothing (cheap one-poles) ---
		SIntensity += KParam * (P.Intensity - SIntensity);
		SDuck += (P.Duck > SDuck ? KDuckAtk : KDuckRel) * (P.Duck - SDuck);
		SMuffle += KParam * (P.Muffle - SMuffle);
		SGain += KLayer * (P.Gain - SGain);
		GArp += KLayer * ((bLayerArp ? 1.f : 0.f) - GArp);
		GBass += KLayer * ((bLayerBass ? 1.f : 0.f) - GBass);
		GDrums += KLayer * ((bLayerDrums || bBuildActive ? 1.f : 0.f) - GDrums);
		GLead += KLayer * ((bLayerLead ? 1.f : 0.f) - GLead);
		GRiser += KParam * ((bBuildActive ? 1.f : 0.f) - GRiser);

		const bool bControl = (f & 31) == 0;
		const float Noise = Rng.Bipolar();
		PumpEnv *= 1.f - 7.f * InvSR;   // ~140 ms sidechain release
		const float Pump = 1.f - (bRace ? 0.55f : 0.35f) * PumpEnv * GDrums;

		float DryL = 0.f, DryR = 0.f, SendDelay = 0.f, SendVerb = 0.f;

		// --- kick ---
		if (KickT >= 0.f)
		{
			if (KickT == 0.f) { KickPh = 0.f; }
			const float Fk = 46.f + 115.f * FMath::Exp(-KickT / 0.032f);
			const float K = SoftClip(1.7f * Sine(KickPh, Fk * InvSR)) * FMath::Exp(-KickT / 0.26f) + Noise * FMath::Exp(-KickT / 0.0025f) * 0.25f;
			const float V = KickDc.Process(K * KickVel, DeclickDecay) * 0.55f * GDrums;
			DryL += V; DryR += V;
			KickT += Dt;
			if (KickT > 0.9f) { KickT = -1.f; }
		}
		// --- snare (with a big gated-reverb send) ---
		if (SnareT >= 0.f)
		{
			const float Body = Sine(SnarePh, (185.f + 40.f * FMath::Exp(-SnareT / 0.02f)) * InvSR) * FMath::Exp(-SnareT / 0.05f) * 0.5f;
			const float Rattle = SnareSvf.BandPass(Noise) * FMath::Exp(-SnareT / 0.12f) * 1.6f;
			const float V = SnareDc.Process((Body + Rattle) * SnareVel, DeclickDecay) * 0.42f * GDrums;
			DryL += V; DryR += V;
			SendVerb += V * (SnareT < 0.25f ? 1.6f : 0.f);
			SnareT += Dt;
			if (SnareT > 0.6f) { SnareT = -1.f; }
		}
		// --- hats ---
		if (HatT >= 0.f)
		{
			HatLp += 0.55f * (Noise - HatLp);
			const float Hp = Noise - HatLp;
			HatHp += 0.5f * (Hp - HatHp);
			const float V = (Hp - 0.5f * HatHp) * FMath::Exp(-HatT / HatTau) * HatVel * 0.16f * GDrums;
			DryL += V * 0.8f; DryR += V * 1.1f;
			HatT += Dt;
			if (HatT > HatTau * 7.f) { HatT = -1.f; }
		}
		// --- crash ---
		if (CrashT >= 0.f)
		{
			CrashLp += 0.4f * (Noise - CrashLp);
			const float V = (Noise - CrashLp) * FMath::Exp(-CrashT / 0.9f) * 0.14f * FMath::Max(GDrums, 0.5f);
			DryL += V * 1.1f; DryR += V * 0.9f;
			SendVerb += V * 0.8f;
			CrashT += Dt;
			if (CrashT > 3.f) { CrashT = -1.f; }
		}
		// --- toms ---
		if (TomT >= 0.f)
		{
			const float V = TomDc.Process(SoftClip(1.4f * Sine(TomPh, (TomF * (0.7f + 0.3f * FMath::Exp(-TomT / 0.06f))) * InvSR)) * FMath::Exp(-TomT / 0.18f), DeclickDecay) * 0.38f * GDrums;
			DryL += V * 0.9f; DryR += V;
			SendVerb += V * 0.5f;
			TomT += Dt;
			if (TomT > 0.8f) { TomT = -1.f; }
		}

		// --- bass ---
		if (BassT >= 0.f && GBass > 0.001f)
		{
			const float Gate = BassT < BassGate ? 1.f : FMath::Exp(-(BassT - BassGate) / 0.015f);
			const float Osc = Saw(BassPh1, BassHz * InvSR) * 0.7f + Pulse(BassPh2, BassHz * 0.5f * InvSR, 0.5f) * 0.45f;
			const float Cut = 160.f + (500.f + 900.f * SIntensity) * FMath::Exp(-BassT / (0.08f * BassLen)) * BassVel;
			const float A = OnePoleCoef(Cut, SR);
			BassLp1 += A * (Osc - BassLp1);
			BassLp2 += A * (BassLp1 - BassLp2);
			const float V = BassDc.Process(SoftClip(BassLp2 * 2.2f) * Gate * FMath::Min(BassT / 0.002f, 1.f) * BassVel, DeclickDecay) * 0.36f * GBass * Pump;
			DryL += V; DryR += V;
			BassT += Dt;
			if (BassT > BassGate + 0.2f) { BassT = -1.f; }
		}

		// --- pad: 4 notes x 2 detuned saws, split left / right ---
		{
			if (bControl)
			{
				const float Lfo = FMath::Sin(TwoPi * PadLfoPh);
				PadLfoPh += 32.f * 0.11f * InvSR;
				if (PadLfoPh >= 1.f) { PadLfoPh -= 1.f; }
				const float Cut = (500.f + 2400.f * SIntensity) * (1.f + 0.18f * Lfo) * (bBuildActive ? 0.6f + 2.5f * GRiser * FMath::Min(RiserT / 3.f, 1.f) : 1.f);
				PadSvfL.Set(Cut, 0.85f, SR);
				PadSvfR.Set(Cut * 1.04f, 0.85f, SR);
				for (int32 n = 0; n < 4; ++n)
				{
					PadHz[n] += 0.25f * (PadTarget[n] - PadHz[n]);
				}
			}
			float L = 0.f, R = 0.f;
			for (int32 n = 0; n < 4; ++n)
			{
				L += Saw(PadPh[n * 2], PadHz[n] * 0.9958f * InvSR);
				R += Saw(PadPh[n * 2 + 1], PadHz[n] * 1.0042f * InvSR);
			}
			const float Lvl = (bRace ? 0.07f : 0.085f) * Pump;
			const float PL = PadSvfL.LowPass(L) * Lvl;
			const float PR = PadSvfR.LowPass(R) * Lvl;
			DryL += PL + PR * 0.3f;
			DryR += PR + PL * 0.3f;
			SendVerb += (PL + PR) * 0.35f;
		}

		// --- arp pluck ---
		if (ArpT >= 0.f && GArp > 0.001f)
		{
			if (bControl && !bCanyon)
			{
				ArpSvf.Set((900.f + 3800.f * SIntensity * FMath::Exp(-ArpT / 0.07f)) * (bBuildActive ? 0.5f + GRiser * FMath::Min(RiserT / 3.f, 1.f) : 1.f), 1.6f, SR);
			}
			float Tone;
			if (bCanyon)
			{
				// Plucked string: a two-operator FM pair whose brightness dies quickly, under a longer body decay.
				const float FmIndex = (1.2f + 2.2f * SIntensity) * FMath::Exp(-ArpT / 0.045f) + 0.35f;
				const float Mod = Sine(ArpPh2, ArpHz * 3.001f * InvSR) * FmIndex;
				Tone = FMath::Sin(TwoPi * ArpPh + Mod) * FMath::Exp(-ArpT / 0.24f) * 1.15f;
				ArpPh += ArpHz * InvSR;
				if (ArpPh >= 1.f) { ArpPh -= 1.f; }
			}
			else
			{
				const float Osc = Pulse(ArpPh, ArpHz * InvSR, 0.32f) * 0.7f + Saw(ArpPh2, ArpHz * 2.002f * InvSR) * 0.2f;
				Tone = ArpSvf.LowPass(Osc) * FMath::Exp(-ArpT / (bRace ? 0.13f : 0.2f));
			}
			const float V = ArpDc.Process(Tone * FMath::Min(ArpT / 0.001f, 1.f) * ArpVel, DeclickDecay) * 0.15f * GArp * (0.5f + 0.5f * Pump);
			DryL += V; DryR += V;
			SendDelay += V * 0.8f;
			SendVerb += V * 0.2f;
			ArpT += Dt;
			if (ArpT > 1.2f) { ArpT = -1.f; }
		}

		// --- lead ---
		{
			LeadEnv += ((bLeadGate ? 1.f : 0.f) - LeadEnv) * (bLeadGate ? 160.f : 14.f) * InvSR;
			if (LeadEnv > 0.0005f && GLead > 0.001f)
			{
				LeadHz += (LeadTargetHz - LeadHz) * 40.f * InvSR;   // portamento ~25 ms
				const float VibDepth = LeadT > 0.18f ? 0.0045f * FMath::Min((LeadT - 0.18f) / 0.25f, 1.f) : 0.f;
				const float Vib = 1.f + VibDepth * Sine(LeadVibPh, 5.6f * InvSR);
				const float F = LeadHz * Vib;
				const float Osc = bCanyon
					? Pulse(LeadPh1, F * 0.998f * InvSR, 0.5f) * 0.5f + Pulse(LeadPh2, F * 1.002f * InvSR, 0.42f) * 0.4f + Sine(LeadPh3, F * InvSR) * 0.3f   // hollow, reed-like
					: Saw(LeadPh1, F * 0.9965f * InvSR) * 0.45f + Saw(LeadPh2, F * 1.0035f * InvSR) * 0.45f + Pulse(LeadPh3, F * 0.5f * InvSR, 0.5f) * 0.2f;
				const float A = OnePoleCoef(2400.f + 1800.f * SIntensity, SR);
				LeadLp1 += A * (Osc - LeadLp1);
				LeadLp2 += A * (LeadLp1 - LeadLp2);
				const float V = LeadLp2 * LeadEnv * (bRace ? 0.13f : 0.09f) * GLead;
				DryL += V; DryR += V;
				SendDelay += V * 0.55f;
				SendVerb += V * 0.4f;
			}
			LeadT += Dt;
		}

		// --- riser (countdown build) ---
		if (GRiser > 0.001f)
		{
			if (bBuildActive) { RiserT += Dt; }
			const float Prog = FMath::Min(RiserT / 3.2f, 1.f);
			if (bControl)
			{
				RiserSvf.Set(300.f + 5200.f * Prog * Prog, 2.2f, SR);
			}
			const float V = RiserSvf.BandPass(Noise) * (0.05f + 0.25f * Prog * Prog) * GRiser;
			DryL += V; DryR += V;
			SendVerb += V * 0.5f;
		}


		// --- ping-pong delay (input on the left, cross feedback, damped) ---
		const int32 ReadPos = (DelayPos - DelaySamples + DelaySize) % DelaySize;
		const float DL = DelayL[ReadPos];
		const float DR = DelayR[ReadPos];
		DelayLpL += 0.35f * (DR - DelayLpL);
		DelayLpR += 0.35f * (DL - DelayLpR);
		DelayL[DelayPos] = SendDelay + DelayLpL * 0.42f;
		DelayR[DelayPos] = DelayLpR * 0.42f;
		DelayPos = (DelayPos + 1) % DelaySize;
		DryL += DL * 0.5f;
		DryR += DR * 0.5f;

		// --- reverb: 4 parallel damped combs + 2 series allpasses per side ---
		const float In = SendVerb * 0.06f;
		float RL = 0.f, RR = 0.f;
		for (int32 i = 0; i < 4; ++i)
		{
			RL += CombL(i, In);
			RR += CombR(i, In);
			CombPos[i] = (CombPos[i] + 1) % CombLen[i];
			CombPosR[i] = (CombPosR[i] + 1) % CombLenR[i];
		}
		for (int32 i = 0; i < 2; ++i)
		{
			float& BL = ApBufL[i][ApPos[i]];
			float& BR = ApBufR[i][ApPosR[i]];
			const float OL = BL - RL;
			BL = RL + BL * 0.5f;
			RL = OL;
			const float OR = BR - RR;
			BR = RR + BR * 0.5f;
			RR = OR;
			ApPos[i] = (ApPos[i] + 1) % ApLen[i];
			ApPosR[i] = (ApPosR[i] + 1) % ApLenR[i];
		}
		DryL += RL * 0.9f;
		DryR += RR * 0.9f;

		// --- master: muffle, duck, gain, DC block, soft clip ---
		const float MufCut = 600.f + 17000.f * (1.f - SMuffle) * (1.f - SMuffle);
		const float MA = SMuffle > 0.002f ? OnePoleCoef(MufCut, SR) : 1.f;
		MufL1 += MA * (DryL - MufL1); MufL2 += MA * (MufL1 - MufL2);
		MufR1 += MA * (DryR - MufR1); MufR2 += MA * (MufR1 - MufR2);
		const float G = SGain * (1.f - 0.7f * SDuck);
		float OL = MufL2 * G;
		float OR = MufR2 * G;
		DcL += 0.0005f * (OL - DcL);
		DcR += 0.0005f * (OR - DcR);
		OL -= DcL;
		OR -= DcR;
		OutStereo[f * 2] = SoftClip(OL * 1.1f) * 0.9f;
		OutStereo[f * 2 + 1] = SoftClip(OR * 1.1f) * 0.9f;
	}
}
// @portable-end

// =============================================================================================
// ApexAudio: flags, logging and the capture tap
// =============================================================================================

namespace
{
	struct FApexAudioFlags
	{
		bool bVerbose = false;
		bool bMute = false;
		float CaptureSeconds = 0.f;
		float CaptureDelay = 0.f;
		bool bNoMusic = false;
		float MusicVolume = 1.f;
		FString Prefix = TEXT("capture");

		FApexAudioFlags()
		{
			const TCHAR* Cmd = FCommandLine::Get();
			bVerbose = FParse::Param(Cmd, TEXT("ApexAudioLog"));
			FParse::Value(Cmd, TEXT("ApexAudioCapture="), CaptureSeconds);
			FParse::Value(Cmd, TEXT("ApexAudioCaptureDelay="), CaptureDelay);
			CaptureSeconds = FMath::Clamp(CaptureSeconds, 0.f, 300.f);
			bMute = FParse::Param(Cmd, TEXT("ApexAudioMute")) || (CaptureSeconds > 0.f && !FParse::Param(Cmd, TEXT("ApexAudioAudible")));
			bNoMusic = FParse::Param(Cmd, TEXT("ApexNoMusic"));
			FParse::Value(Cmd, TEXT("ApexMusicVolume="), MusicVolume);
			MusicVolume = FMath::Clamp(MusicVolume, 0.f, 2.f);
			FParse::Value(Cmd, TEXT("ApexShotPrefix="), Prefix);
			if (CaptureSeconds > 0.f)
			{
				bVerbose = true;
			}
		}
	};

	const FApexAudioFlags& Flags()
	{
		static const FApexAudioFlags F;
		return F;
	}

	const TCHAR* StemName(ApexAudio::EStem Stem)
	{
		switch (Stem)
		{
		case ApexAudio::EStem::PlayerEngine: return TEXT("player_engine");
		case ApexAudio::EStem::AIEngines:    return TEXT("ai_engines");
		case ApexAudio::EStem::Sfx2D:        return TEXT("sfx2d");
		case ApexAudio::EStem::Sfx3D:        return TEXT("sfx3d");
		case ApexAudio::EStem::Music:        return TEXT("music");
		case ApexAudio::EStem::SamplePlayer: return TEXT("sample_player");
		case ApexAudio::EStem::SampleWorld:  return TEXT("sample_world");
		case ApexAudio::EStem::SampleCar:    return TEXT("sample_car");
		case ApexAudio::EStem::SamplePlaces: return TEXT("sample_places");
		case ApexAudio::EStem::Master:       return TEXT("master");
		default:                             return TEXT("unknown");
		}
	}

	/**
	 * Records every voice's output (pre-device, pre-spatialization; 3D voices carry an approximate distance gain) into
	 * one stereo buffer per stem. Producers run on audio render / worker threads, hence the lock; this is a debug path.
	 */
	class FApexCaptureTap
	{
	public:
		static FApexCaptureTap& Get()
		{
			static FApexCaptureTap Tap;
			return Tap;
		}

		void Start(float Seconds, const FString& InName)
		{
			FScopeLock Lock(&Mutex);
			if (bActive)
			{
				return;
			}
			Name = InName;
			MaxFrames = (int64)(Seconds * 48000.f);
			for (TArray<float>& S : Stems)
			{
				S.SetNumZeroed((int32)(MaxFrames * 2));
			}
			Producers.Reset();
			StartTime = FPlatformTime::Seconds();
			SampleRate = 0;
			ClockFrame.store(-1);
			bActive = true;
			UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: capture start %.1fs -> %s"), Seconds, *Name);
		}

		bool IsActive() const { return bActive; }

		/** Capture frame of this moment on the audio clock (which stands still while the device is starved), or -1. */
		int64 FrameNow() const
		{
			const int64 Frame = ClockFrame.load(std::memory_order_acquire);
			if (!bActive || Frame < 0)
			{
				return -1;
			}
			const double Since = FPlatformTime::Seconds() - ClockTime.load(std::memory_order_relaxed);
			return Frame + (int64)(FMath::Clamp(Since, 0.0, 0.05) * 48000.0);
		}

		int64 Submit(const void* Producer, ApexAudio::EStem Stem, const float* Buffer, int32 NumFrames, int32 NumChannels, int32 InSampleRate, float Gain)
		{
			if (!bActive || NumFrames <= 0 || (int32)Stem >= (int32)ApexAudio::EStem::Num)
			{
				return -1;
			}
			FScopeLock Lock(&Mutex);
			if (!bActive)
			{
				return -1;
			}
			if (SampleRate == 0)
			{
				SampleRate = InSampleRate;
				MaxFrames = FMath::Min<int64>(MaxFrames * SampleRate / 48000, Stems[0].Num() / 2);
			}
			int64* Next = Producers.Find(Producer);
			if (!Next)
			{
				const int64 Offset = (int64)((FPlatformTime::Seconds() - StartTime) * SampleRate);
				Next = &Producers.Add(Producer, Offset);
			}
			// Engines and 3D voices stand still in a pause: put them back on the master's clock afterwards.
			if (const int64 Clock = ClockFrame.load(std::memory_order_acquire); Stem != ApexAudio::EStem::Master && Clock >= 0 && *Next < Clock - 4800)
			{
				*Next = Clock;
			}
			TArray<float>& Out = Stems[(int32)Stem];
			for (int32 i = 0; i < NumFrames; ++i)
			{
				const int64 Frame = *Next + i;
				if (Frame < 0 || Frame >= MaxFrames)
				{
					continue;
				}
				const float L = Buffer[i * NumChannels] * Gain;
				const float R = NumChannels > 1 ? Buffer[i * NumChannels + 1] * Gain : L;
				Out[(int32)(Frame * 2)] += L;
				Out[(int32)(Frame * 2 + 1)] += R;
			}
			const int64 First = *Next;
			*Next += NumFrames;
			if (Stem == ApexAudio::EStem::Master)
			{
				ClockTime.store(FPlatformTime::Seconds(), std::memory_order_relaxed);
				ClockFrame.store(First, std::memory_order_release);
			}
			return First;
		}

		void StopAndWrite()
		{
			TArray<TArray<float>> Local;
			int32 Rate = 0;
			int64 Frames = 0;
			FString LocalName;
			int32 NumProducers = 0;
			{
				FScopeLock Lock(&Mutex);
				if (!bActive)
				{
					return;
				}
				bActive = false;
				Rate = SampleRate > 0 ? SampleRate : 48000;
				Frames = FMath::Min<int64>(MaxFrames, (int64)((FPlatformTime::Seconds() - StartTime) * Rate));
				for (TArray<float>& S : Stems)
				{
					Local.Add(MoveTemp(S));
				}
				LocalName = Name;
				NumProducers = Producers.Num();
				Producers.Reset();
			}
			const FString Dir = FPaths::ProjectSavedDir() / TEXT("AudioCapture");
			TArray<float> Mix;
			Mix.SetNumZeroed((int32)(Frames * 2));
			for (int32 s = 0; s < Local.Num(); ++s)
			{
				const TArray<float>& S = Local[s];
				double Sum = 0.0;
				float Peak = 0.f;
				const bool bVoice = s != (int32)ApexAudio::EStem::Master;   // the master stem already is the mix
				for (int32 i = 0; i < Frames * 2 && i < S.Num(); ++i)
				{
					Mix[i] += bVoice ? S[i] : 0.f;
					Sum += (double)S[i] * S[i];
					Peak = FMath::Max(Peak, FMath::Abs(S[i]));
				}
				const float Rms = Frames > 0 ? (float)FMath::Sqrt(Sum / (double)(Frames * 2)) : 0.f;
				const FString Path = Dir / FString::Printf(TEXT("%s_%s.wav"), *LocalName, StemName((ApexAudio::EStem)s));
				WriteWav(Path, S, Frames, Rate);
				UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: capture stem %-13s rms %.4f peak %.3f -> %s"), StemName((ApexAudio::EStem)s), Rms, Peak, *Path);
			}
			const FString MixPath = Dir / FString::Printf(TEXT("%s_mix.wav"), *LocalName);
			WriteWav(MixPath, Mix, Frames, Rate);
			UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: capture done %.1fs @%d Hz, %d producers -> %s"), (float)Frames / Rate, Rate, NumProducers, *MixPath);
		}

	private:
		static void WriteWav(const FString& Path, const TArray<float>& Interleaved, int64 Frames, int32 Rate)
		{
			const int32 NumSamples = (int32)FMath::Min<int64>(Frames * 2, Interleaved.Num());
			TArray<uint8> Bytes;
			Bytes.Reserve(44 + NumSamples * 2);
			auto Put32 = [&Bytes](uint32 V) { for (int32 b = 0; b < 4; ++b) { Bytes.Add((uint8)((V >> (8 * b)) & 0xFF)); } };
			auto Put16 = [&Bytes](uint16 V) { Bytes.Add((uint8)(V & 0xFF)); Bytes.Add((uint8)(V >> 8)); };
			auto PutTag = [&Bytes](const char* Tag) { for (int32 b = 0; b < 4; ++b) { Bytes.Add((uint8)Tag[b]); } };
			PutTag("RIFF"); Put32(36 + NumSamples * 2); PutTag("WAVE");
			PutTag("fmt "); Put32(16); Put16(1); Put16(2); Put32(Rate); Put32(Rate * 4); Put16(4); Put16(16);
			PutTag("data"); Put32(NumSamples * 2);
			for (int32 i = 0; i < NumSamples; ++i)
			{
				const int32 Q = FMath::Clamp(FMath::RoundToInt(Interleaved[i] * 32767.f), -32768, 32767);
				Put16((uint16)(int16)Q);
			}
			FFileHelper::SaveArrayToFile(Bytes, *Path);
		}

		FCriticalSection Mutex;
		TArray<float> Stems[(int32)ApexAudio::EStem::Num];
		TMap<const void*, int64> Producers;
		FString Name;
		double StartTime = 0.0;
		std::atomic<int64> ClockFrame{ -1 };    // first frame of the last master block, and when it was rendered
		std::atomic<double> ClockTime{ 0.0 };
		int64 MaxFrames = 0;
		int32 SampleRate = 0;
		std::atomic<bool> bActive{ false };
	};
}

namespace
{
	/** True while the master bus effect is processing blocks in a muted run: it mutes the whole bus, so the voices must not mute themselves. */
	std::atomic<bool> GMasterTapRunning{ false };
	// The engines do not run while the game is paused, and wake with a few buffers and a gain from before the pause. When the
	// volume was turned down in the pause menu, the bus holds them to the new level until they have caught up.
	std::atomic<uint32> GResumeDipSeq{ 0 };
	std::atomic<float> GResumeDip{ 1.f };
	std::atomic<float> GMasterPeak{ 0.f };
	std::atomic<float> GMasterGain{ 1.f };       // deepest limiter gain since the last stats line
	std::atomic<uint32> GMasterOvers{ 0 };       // samples at or over full scale since the last stats line

	struct FStemCost
	{
		std::atomic<uint64> Cycles{ 0 };
		std::atomic<uint64> AudioMicros{ 0 };    // audio rendered, summed over the stem's voices
	};
	FStemCost GStemCost[(int32)ApexAudio::EStem::Num];
}

ApexAudio::FCostScope::FCostScope(EStem InStem, int32 InFrames, int32 InSampleRate)
	: Stem(InStem), Frames(InFrames), SampleRate(InSampleRate), Start(Flags().bVerbose ? FPlatformTime::Cycles64() : 0)
{
}

ApexAudio::FCostScope::~FCostScope()
{
	if (Start != 0)
	{
		FStemCost& C = GStemCost[(int32)Stem];
		C.Cycles.fetch_add(FPlatformTime::Cycles64() - Start, std::memory_order_relaxed);
		C.AudioMicros.fetch_add((uint64)Frames * 1000000u / (uint64)FMath::Max(SampleRate, 1), std::memory_order_relaxed);
	}
}

void FApexMasterBus::Init(const FSoundEffectSubmixInitData& InInitData)
{
	SampleRateI = FMath::Max(FMath::RoundToInt(InInitData.SampleRate), 8000);
	DipSeen = GResumeDipSeq.load(std::memory_order_acquire);
	// A typical race peaks at -12 dBFS on the bus (the mixer keeps headroom): bring it up to about -4.
	Limiter.Init((float)SampleRateI, 8.f, -1.5f);
	FApexSampleMixer::Get().Claim(this);
}

void FApexMasterBus::OnProcessAudio(const FSoundEffectSubmixInputData& InData, FSoundEffectSubmixOutputData& OutData)
{
	const int32 Num = FMath::Min(InData.AudioBuffer->Num(), OutData.AudioBuffer->Num());
	float* Out = OutData.AudioBuffer->GetData();
	FMemory::Memcpy(Out, InData.AudioBuffer->GetData(), sizeof(float) * Num);
	FApexSampleMixer::Get().Render(this, Out, InData.NumFrames, InData.NumChannels, SampleRateI);
	if (const uint32 Seq = GResumeDipSeq.load(std::memory_order_acquire); Seq != DipSeen)
	{
		DipSeen = Seq;
		DipFrame = 0;
		DipGain = GResumeDip.load(std::memory_order_relaxed);
	}
	if (DipFrame >= 0)
	{
		const int32 Hold = SampleRateI / 4;
		const int32 Release = SampleRateI / 5;
		for (int32 i = 0; i < InData.NumFrames; ++i, ++DipFrame)
		{
			const float G = FMath::Lerp(DipGain, 1.f, FMath::Clamp((float)(DipFrame - Hold) / Release, 0.f, 1.f));
			for (int32 c = 0; c < InData.NumChannels; ++c) { Out[i * InData.NumChannels + c] *= G; }
		}
		DipFrame = DipFrame >= Hold + Release ? -1 : DipFrame;
	}
	const uint64 Start = FPlatformTime::Cycles64();
	Limiter.Process(Out, InData.NumFrames, InData.NumChannels);
	if (!Flags().bVerbose && !Flags().bMute)
	{
		return;
	}
	GStemCost[(int32)ApexAudio::EStem::Master].Cycles.fetch_add(FPlatformTime::Cycles64() - Start, std::memory_order_relaxed);
	float Peak = 0.f;
	uint32 Overs = 0;
	for (int32 i = 0; i < Num; ++i)
	{
		const float A = FMath::Abs(Out[i]);
		Peak = FMath::Max(Peak, A);
		Overs += A >= 0.9999f ? 1u : 0u;
	}
	if (Peak > GMasterPeak.load(std::memory_order_relaxed)) { GMasterPeak.store(Peak, std::memory_order_relaxed); }
	const float MinGain = Limiter.TakeMinGain();
	if (MinGain < GMasterGain.load(std::memory_order_relaxed)) { GMasterGain.store(MinGain, std::memory_order_relaxed); }
	GMasterOvers.fetch_add(Overs, std::memory_order_relaxed);
	ApexAudio::CaptureSubmit(this, ApexAudio::EStem::Master, Out, InData.NumFrames, InData.NumChannels, SampleRateI);
	if (Flags().bMute)
	{
		FMemory::Memzero(Out, sizeof(float) * OutData.AudioBuffer->Num());
		GMasterTapRunning.store(true, std::memory_order_relaxed);
	}
}

bool ApexAudio::IsVerbose()
{
	return Flags().bVerbose;
}

bool ApexAudio::IsMuted()
{
	return Flags().bMute;
}

int64 ApexAudio::CaptureSubmit(const void* Producer, EStem Stem, const float* Buffer, int32 NumFrames, int32 NumChannels, int32 SampleRate, float ExtraGain)
{
	FApexCaptureTap& Tap = FApexCaptureTap::Get();
	return Tap.IsActive() ? Tap.Submit(Producer, Stem, Buffer, NumFrames, FMath::Max(NumChannels, 1), SampleRate, ExtraGain) : -1;
}

double ApexAudio::CaptureNow()
{
	const int64 Frame = FApexCaptureTap::Get().FrameNow();
	return Frame < 0 ? -1.0 : Frame / 48000.0;
}

void ApexAudio::ApplyMute(float* Buffer, int32 NumSamples)
{
	if (Flags().bMute && !GMasterTapRunning.load(std::memory_order_relaxed))
	{
		FMemory::Memzero(Buffer, sizeof(float) * NumSamples);
	}
}

// =============================================================================================
// ApexSfx
// =============================================================================================

float ApexSfx::GetDuration(EApexSfx Type)
{
	return FApexSfxVoiceCore::Duration((uint32)Type);
}

const TCHAR* ApexSfx::GetName(EApexSfx Type)
{
	static const TCHAR* Names[(int32)EApexSfx::MAX] = {
		TEXT("UIMove"), TEXT("UIConfirm"), TEXT("UIBack"), TEXT("CountBeep"), TEXT("CountGo"), TEXT("NearMiss"), TEXT("Takedown"),
		TEXT("Crash"), TEXT("NitroStart"), TEXT("Shockwave"), TEXT("PerfectNitro"), TEXT("Land"), TEXT("Whoosh"), TEXT("Finish"), TEXT("Bump"),
	};
	const int32 Index = (int32)Type;
	return (Index >= 0 && Index < (int32)EApexSfx::MAX) ? Names[Index] : TEXT("?");
}

void ApexSfx::Play(UObject* WorldContext, EApexSfx Type, FVector Location, float Volume)
{
	if (!WorldContext || Volume <= 0.001f || Type >= EApexSfx::MAX || !FApp::CanEverRenderAudio())
	{
		return;
	}
	UWorld* World = GEngine ? GEngine->GetWorldFromContextObject(WorldContext, EGetWorldErrorMode::ReturnNull) : nullptr;
	if (!World || World->bIsTearingDown || World->GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	UApexSfxSubsystem* Subsystem = World->GetSubsystem<UApexSfxSubsystem>();
	if (!Subsystem)
	{
		return;
	}

	float Master = 1.f;
	if (const UApexGameInstance* GI = UApexGameInstance::Get(WorldContext))
	{
		Master = GI->GetMasterVolume();
	}
	const float FinalVolume = Volume * Master;
	if (FinalVolume <= 0.001f)
	{
		return;
	}
	Subsystem->PlaySfx(Type, Location, FinalVolume, !Location.IsNearlyZero());
}

// =============================================================================================
// UApexOneShotSynth
// =============================================================================================

UApexOneShotSynth::UApexOneShotSynth(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryComponentTick.bCanEverTick = false;
	bAutoActivate = false;
	bAllowSpatialization = false;
}

bool UApexOneShotSynth::Init(int32& SampleRate)
{
	NumChannels = 1;
	SampleRateI = FMath::Max(SampleRate, 8000);
	Core.Init((float)SampleRateI, 0xA5A5F00Du ^ (uint32)(UPTRINT)this);
	return true;
}

void UApexOneShotSynth::Trigger(EApexSfx Type, float InGain, float InPitch, float InCaptureGain)
{
	const double Now = FPlatformTime::Seconds();
	const float ClampedPitch = FMath::Clamp(InPitch, 0.25f, 3.99f);
	StartTime = Now;
	BusyUntil = Now + ApexSfx::GetDuration(Type) / ClampedPitch + 0.03;
	CaptureGain.store(InCaptureGain, std::memory_order_relaxed);

	TriggerSeq = (TriggerSeq + 1) & 0xFFFFFFu;
	if (TriggerSeq == 0) { TriggerSeq = 1; }
	const uint64 GainQ = (uint64)FMath::Clamp(FMath::RoundToInt(FMath::Clamp(InGain, 0.f, 3.99f) / 4.f * 65535.f), 0, 65535);
	const uint64 PitchQ = (uint64)FMath::Clamp(FMath::RoundToInt(ClampedPitch / 4.f * 65535.f), 0, 65535);
	const uint64 Packed = ((uint64)TriggerSeq << 40) | ((uint64)((uint8)Type) << 32) | (GainQ << 16) | PitchQ;
	Pending.store(Packed, std::memory_order_release);
}

int32 UApexOneShotSynth::OnGenerateAudio(float* OutAudio, int32 NumSamples)
{
	// Audio thread. No allocation, no UObject access.
	const uint64 Packed = Pending.load(std::memory_order_acquire);
	const uint32 Seq = (uint32)(Packed >> 40) & 0xFFFFFFu;
	if (Seq != LastSeq)
	{
		LastSeq = Seq;
		const uint32 TypeIndex = (uint32)(Packed >> 32) & 0xFFu;
		const float NewGain = (float)((Packed >> 16) & 0xFFFFu) / 65535.f * 4.f;
		const float NewPitch = (float)(Packed & 0xFFFFu) / 65535.f * 4.f;
		Core.Start(TypeIndex, NewGain, NewPitch);
	}

	const ApexAudio::EStem Stem = bSpatialVoice ? ApexAudio::EStem::Sfx3D : ApexAudio::EStem::Sfx2D;
	const ApexAudio::FCostScope Cost(Stem, NumSamples, SampleRateI);
	Core.Render(OutAudio, NumSamples);
	ApexAudio::CaptureSubmit(this, Stem, OutAudio, NumSamples, 1, SampleRateI,
		CaptureGain.load(std::memory_order_relaxed));
	ApexAudio::ApplyMute(OutAudio, NumSamples);
	return NumSamples;
}

// =============================================================================================
// UApexMusicSynth
// =============================================================================================

UApexMusicSynth::UApexMusicSynth(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryComponentTick.bCanEverTick = false;
	bAutoActivate = false;
	bAllowSpatialization = false;
	bIsUISound = true;    // keeps playing in the pause menu
	bAlwaysPlay = true;   // never virtualized or stolen
}

void UApexMusicSynth::SetParams(float Intensity, float InDuck, float Muffle, float Gain, bool bBuild)
{
	AtIntensity.store(Intensity, std::memory_order_relaxed);
	AtDuck.store(InDuck, std::memory_order_relaxed);
	AtMuffle.store(Muffle, std::memory_order_relaxed);
	AtGain.store(Gain, std::memory_order_relaxed);
	AtBuild.store(bBuild, std::memory_order_relaxed);
}

void UApexMusicSynth::RequestJump(int32 Bar)
{
	AtJumpBar.store(Bar, std::memory_order_relaxed);
	AtJumpSeq.store(++JumpSeqGame, std::memory_order_release);
}

bool UApexMusicSynth::Init(int32& SampleRate)
{
	NumChannels = 2;
	SampleRateI = FMath::Max(SampleRate, 8000);
	if (!Core)
	{
		Core = MakeUnique<FApexMusicCore>();
	}
	Core->Init((float)SampleRateI, Mode);
	return true;
}

int32 UApexMusicSynth::OnGenerateAudio(float* OutAudio, int32 NumSamples)
{
	if (!Core)
	{
		FMemory::Memzero(OutAudio, sizeof(float) * NumSamples);
		return NumSamples;
	}
	const uint32 JumpSeq = AtJumpSeq.load(std::memory_order_acquire);
	if (JumpSeq != JumpSeqSeen)
	{
		JumpSeqSeen = JumpSeq;
		Core->Jump(AtJumpBar.load(std::memory_order_relaxed));
	}
	FApexMusicParams P;
	P.Intensity = AtIntensity.load(std::memory_order_relaxed);
	P.Duck = AtDuck.load(std::memory_order_relaxed);
	P.Muffle = AtMuffle.load(std::memory_order_relaxed);
	P.Gain = AtGain.load(std::memory_order_relaxed);
	P.bBuild = AtBuild.load(std::memory_order_relaxed);

	const int32 NumFrames = NumSamples / 2;
	const ApexAudio::FCostScope Cost(ApexAudio::EStem::Music, NumFrames, SampleRateI);
	Core->Render(OutAudio, NumFrames, P);
	if (NumSamples & 1)
	{
		OutAudio[NumSamples - 1] = 0.f;
	}
	AtBar.store(Core->GetBar(), std::memory_order_relaxed);
	AtLayers.store(Core->GetLayerMask(), std::memory_order_relaxed);
	ApexAudio::CaptureSubmit(this, ApexAudio::EStem::Music, OutAudio, NumFrames, 2, SampleRateI);
	ApexAudio::ApplyMute(OutAudio, NumSamples);
	return NumSamples;
}

// =============================================================================================
// UApexSfxSubsystem
// =============================================================================================

namespace
{
	FORCEINLINE bool IsUiSfx(EApexSfx Type)
	{
		switch (Type)
		{
		case EApexSfx::UIMove:
		case EApexSfx::UIConfirm:
		case EApexSfx::UIBack:
		case EApexSfx::CountBeep:
		case EApexSfx::CountGo:
		case EApexSfx::Finish:
			return true;
		default:
			return false;
		}
	}

	/** How hard each sound pushes the music down (2D / player-side events; 3D events at half strength). */
	float DuckAmount(EApexSfx Type)
	{
		switch (Type)
		{
		case EApexSfx::Takedown:     return 0.6f;
		case EApexSfx::Crash:        return 0.5f;
		case EApexSfx::Shockwave:    return 0.55f;
		case EApexSfx::CountGo:      return 0.3f;
		case EApexSfx::Finish:       return 0.45f;
		case EApexSfx::PerfectNitro: return 0.2f;
		case EApexSfx::NitroStart:   return 0.15f;
		case EApexSfx::Land:         return 0.15f;
		case EApexSfx::Bump:         return 0.1f;
		default:                     return 0.f;
		}
	}

	/** Same curve the 3D voices' attenuation uses, for the capture tap only. */
	float ApproxAttenuation(float DistanceCm)
	{
		const float Inner = 450.f;
		const float Falloff = 7500.f;
		if (DistanceCm <= Inner) { return 1.f; }
		const float A = FMath::Clamp((DistanceCm - Inner) / Falloff, 0.f, 1.f);
		return FMath::Pow(10.f, -50.f * A / 20.f);
	}
}

bool UApexSfxSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UApexSfxSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UApexSfxSubsystem, STATGROUP_Tickables);
}

void UApexSfxSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	bBeganPlay = true;
	bRaceWorld = InWorld.GetGameState<AApexRaceGameState>() != nullptr;
	const FApexAudioFlags& F = Flags();
	if (FApp::CanEverRenderAudio())
	{
		const bool bDevice = InWorld.GetAudioDeviceRaw() != nullptr;
		UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: world %s (%s) audio device %s, mute %d, capture %.1fs, music %s"),
			*InWorld.GetMapName(), bRaceWorld ? TEXT("race") : TEXT("menu"), bDevice ? TEXT("ok") : TEXT("MISSING"),
			F.bMute ? 1 : 0, F.CaptureSeconds, F.bNoMusic ? TEXT("off") : TEXT("on"));
	}
	else
	{
		UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: audio disabled (no audio rendering in this process)"));
	}
	if (F.CaptureSeconds > 0.f)
	{
		CaptureStartAt = F.CaptureDelay;
	}

	// Mix glue: make-up gain and a peak limiter on the master, so stacked crashes and horns never clip the device.
	if (FApp::CanEverRenderAudio() && InWorld.GetAudioDeviceRaw())
	{
		UApexMasterBusPreset* Bus = NewObject<UApexMasterBusPreset>(this, TEXT("ApexMasterBus"));
		Bus->Init();
		UAudioMixerBlueprintLibrary::AddMasterSubmixEffect(&InWorld, Bus);
		MasterBus = Bus;
	}
	StartMusic();
}

void UApexSfxSubsystem::Deinitialize()
{
	if (CaptureStopAt > 0.f)
	{
		FApexCaptureTap::Get().StopAndWrite();
		CaptureStopAt = -1.f;
	}
	auto StopAll = [](TArray<TObjectPtr<UApexOneShotSynth>>& Voices)
	{
		for (UApexOneShotSynth* Voice : Voices)
		{
			if (IsValid(Voice))
			{
				Voice->Stop();
			}
		}
		Voices.Reset();
	};
	StopAll(Voices2D);
	StopAll(Voices3D);
	if (IsValid(Music))
	{
		Music->Stop();
	}
	Music = nullptr;
	if (MasterBus)
	{
		// The sample layer plays through this bus: let it fade out first (at most 80 ms, a map load follows).
		FApexSampleMixer::Get().StopAll();
		FApexSampleMixer::Get().WaitSilent(0.08f);
		GMasterTapRunning.store(false, std::memory_order_relaxed);
		if (UWorld* World = GetWorld())
		{
			UAudioMixerBlueprintLibrary::RemoveMasterSubmixEffect(World, MasterBus);
		}
		MasterBus = nullptr;
	}
	VoiceOwner = nullptr;
	Super::Deinitialize();
}

AActor* UApexSfxSubsystem::GetVoiceOwner()
{
	if (IsValid(VoiceOwner))
	{
		return VoiceOwner;
	}
	UWorld* World = GetWorld();
	if (!World || World->bIsTearingDown)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Params.ObjectFlags |= RF_Transient;
	AActor* Owner = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
	if (!Owner)
	{
		return nullptr;
	}
	USceneComponent* Root = NewObject<USceneComponent>(Owner, TEXT("SfxRoot"));
	Owner->SetRootComponent(Root);
	Root->RegisterComponent();
#if WITH_EDITOR
	Owner->SetActorLabel(TEXT("ApexSfxVoices"));
#endif
	VoiceOwner = Owner;
	// Old voices belonged to a previous owner; drop them.
	Voices2D.Reset();
	Voices3D.Reset();
	Music = nullptr;
	return Owner;
}

void UApexSfxSubsystem::StartMusic()
{
	if (Flags().bNoMusic || !FApp::CanEverRenderAudio() || IsValid(Music))
	{
		return;
	}
	AActor* Owner = GetVoiceOwner();
	if (!Owner)
	{
		return;
	}
	UApexMusicSynth* NewMusic = NewObject<UApexMusicSynth>(Owner, TEXT("ApexMusic"));
	FApexMusicCore::EMode Mode = bRaceWorld ? FApexMusicCore::EMode::Race : FApexMusicCore::EMode::Menu;
	if (const UApexGameInstance* GI = UApexGameInstance::Get(GetWorld()); GI && bRaceWorld && ApexTrackLayouts::Get(GI->GetSelectedTrack()).Style == EApexSceneryStyle::Canyon)
	{
		Mode = FApexMusicCore::EMode::Canyon;
	}
	NewMusic->SetMode(Mode);
	NewMusic->SetParams(bRaceWorld ? 0.2f : 0.62f, 0.f, 0.f, 0.f, false);
	NewMusic->SetupAttachment(Owner->GetRootComponent());
	NewMusic->RegisterComponent();
	NewMusic->Start();
	Music = NewMusic;
	UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: music start (%s)"),
		Mode == FApexMusicCore::EMode::Menu ? TEXT("menu, 100 BPM") : (Mode == FApexMusicCore::EMode::Canyon ? TEXT("canyon, 116 BPM") : TEXT("harbor, 126 BPM")));
}

void UApexSfxSubsystem::Duck(float Amount)
{
	if (Amount > DuckLevel)
	{
		DuckLevel = FMath::Clamp(Amount, 0.f, 1.f);
		DuckHold = 0.25f;
	}
}

void UApexSfxSubsystem::UpdateMusic(float DeltaTime)
{
	// Duck bus: hold, then release over ~0.8 s (the renderer adds its own attack / release smoothing).
	if (DuckHold > 0.f)
	{
		DuckHold -= DeltaTime;
	}
	else
	{
		DuckLevel = FMath::Max(0.f, DuckLevel - DeltaTime * 1.25f);
	}

	if (!IsValid(Music))
	{
		StartMusic();   // the voice owner can be lost (level transition); bring the score back
		if (!IsValid(Music))
		{
			return;
		}
	}
	UWorld* World = GetWorld();
	float Intensity = WorldTime < 9.f ? 0.4f : 0.62f;   // menu: pad / arp / bass intro, the beat drops in after ~4 bars
	float Muffle = 0.f;
	bool bBuild = false;
	if (bRaceWorld && World)
	{
		const AApexRaceGameState* GS = World->GetGameState<AApexRaceGameState>();
		const EApexRacePhase Phase = GS ? GS->Phase : EApexRacePhase::PreRace;
		const AApexVehicle* Player = Cast<AApexVehicle>(UGameplayStatics::GetPlayerPawn(World, 0));
		switch (Phase)
		{
		case EApexRacePhase::PreRace:   Intensity = 0.25f; break;
		case EApexRacePhase::Countdown: Intensity = 0.25f; bBuild = true; break;
		case EApexRacePhase::Racing:    Intensity = 0.85f; break;
		case EApexRacePhase::Finished:  Intensity = 0.6f; break;
		}
		if (Phase == EApexRacePhase::Racing && LastPhase != (uint8)EApexRacePhase::Racing && LastPhase != 255)
		{
			Music->RequestJump(0);   // the drop lands on GO (CountGo also requests it, whichever is first)
		}
		LastPhase = (uint8)Phase;
		if (Player && Phase == EApexRacePhase::Racing)
		{
			// Last lap: the band plays flat out.
			if (const FApexRacerStanding* St = GS->GetPlayerStanding(); St && GS->TotalLaps > 1 && St->Lap >= GS->TotalLaps - 1)
			{
				Intensity = 0.95f;
			}
			if (Player->GetNitroTier() != EApexNitroTier::Off)
			{
				Intensity = 1.f;
			}
			if (Player->IsWrecked())
			{
				Muffle = 0.55f;
			}
		}
	}
	const float Dilation = World ? UGameplayStatics::GetGlobalTimeDilation(World) : 1.f;
	Muffle = FMath::Max(Muffle, FMath::Clamp((1.f - Dilation) * 1.2f, 0.f, 0.7f));
	if (World && UGameplayStatics::IsGamePaused(World))
	{
		Muffle = FMath::Max(Muffle, 0.6f);
	}

	float Master = 1.f;
	if (const UApexGameInstance* GI = UApexGameInstance::Get(World))
	{
		Master = GI->GetMasterVolume() * GI->GetMusicVolume();
	}
	// Under the engine and effects in a race, forward in the menus. (Mono voices reach the bus 6 dB lower than this stereo one.)
	const float Gain = Master * Flags().MusicVolume * (bRaceWorld ? 0.4f : 0.5f);
	Music->SetParams(Intensity, DuckLevel, Muffle, Gain, bBuild);
}

void UApexSfxSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!bBeganPlay)
	{
		return;
	}
	const float RealDt = FMath::Clamp((float)FApp::GetDeltaTime(), 0.f, 0.25f);
	WorldTime += RealDt;
	UpdateMusic(RealDt);
	if (const UApexGameInstance* GI = UApexGameInstance::Get(GetWorld()))
	{
		const float Volume = GI->GetMasterVolume();
		if (UGameplayStatics::IsGamePaused(GetWorld()))
		{
			VolumeAtPause = VolumeAtPause < 0.f ? Volume : VolumeAtPause;
		}
		else if (VolumeAtPause >= 0.f)
		{
			if (Volume < VolumeAtPause - 0.01f)
			{
				GResumeDip.store(Volume / VolumeAtPause, std::memory_order_relaxed);
				GResumeDipSeq.fetch_add(1, std::memory_order_release);
			}
			VolumeAtPause = -1.f;
		}
	}

	if (CaptureStartAt >= 0.f && WorldTime >= CaptureStartAt)
	{
		CaptureStartAt = -1.f;
		const FApexAudioFlags& F = Flags();
		const UWorld* World = GetWorld();
		FApexCaptureTap::Get().Start(F.CaptureSeconds, FString::Printf(TEXT("%s_%s"), *F.Prefix, World ? *World->GetMapName() : TEXT("world")));
		CaptureStopAt = WorldTime + F.CaptureSeconds;
	}
	if (CaptureStopAt > 0.f && WorldTime >= CaptureStopAt)
	{
		CaptureStopAt = -1.f;
		FApexCaptureTap::Get().StopAndWrite();
	}

	if (ApexAudio::IsVerbose())
	{
		StatsTimer += RealDt;
		if (StatsTimer >= 2.f)
		{
			StatsInterval = StatsTimer;
			StatsTimer = 0.f;
			LogStats();
		}
	}
}

int32 UApexSfxSubsystem::CountBusy(const TArray<TObjectPtr<UApexOneShotSynth>>& Voices, double Now) const
{
	int32 Busy = 0;
	for (const UApexOneShotSynth* Voice : Voices)
	{
		Busy += (IsValid(Voice) && !Voice->IsIdle(Now)) ? 1 : 0;
	}
	return Busy;
}

void UApexSfxSubsystem::LogStats()
{
	const double Now = FPlatformTime::Seconds();
	const int32 Busy2D = CountBusy(Voices2D, Now);
	const int32 Busy3D = CountBusy(Voices3D, Now);
	UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: stats t=%.1f sfx 2D %d/%d busy (peak %d) 3D %d/%d busy (peak %d), played %d stolen %d culled %d, duck %.2f, music bar %d layers 0x%02x"),
		WorldTime, Busy2D, Voices2D.Num(), PeakBusy2D, Busy3D, Voices3D.Num(), PeakBusy3D, SfxPlayed, SfxStolen, SfxCulled, DuckLevel,
		IsValid(Music) ? Music->GetBar() : -1, IsValid(Music) ? Music->GetLayerMask() : 0u);
	UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: engines %s"), *UApexEngineAudioComponent::DescribeVoices(GetWorld()));
	double SampleAudioMs = 0.0;
	const double SampleMs = FApexSampleMixer::Get().TakeCostMs(SampleAudioMs);
	UApexSampleSubsystem* Samples = GetWorld() ? GetWorld()->GetSubsystem<UApexSampleSubsystem>() : nullptr;
	UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: samples %s, mixer %.2f ms for %.0f ms of audio"), Samples ? *Samples->Describe() : TEXT("-"), SampleMs, SampleAudioMs);
	FString Costs;
	double Total = SampleMs;
	for (int32 s = 0; s < (int32)ApexAudio::EStem::Num; ++s)
	{
		const double Ms = FPlatformTime::ToMilliseconds64(GStemCost[s].Cycles.exchange(0));
		const double VoiceMs = GStemCost[s].AudioMicros.exchange(0) / 1000.0;
		Total += Ms;
		Costs += FString::Printf(TEXT(" %s %.2f ms (%.1f voices)"), StemName((ApexAudio::EStem)s), Ms, VoiceMs / (StatsInterval * 1000.0));
	}
	UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: render cost %.2f%% of one core over %.1f s:%s"), Total / (StatsInterval * 10.0), StatsInterval, *Costs);
	const float Peak = GMasterPeak.exchange(0.f);
	UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: master peak %.1f dBFS, limiter %.1f dB, %u samples at full scale"),
		20.f * FMath::LogX(10.f, FMath::Max(Peak, 1.e-5f)), 20.f * FMath::LogX(10.f, FMath::Max(GMasterGain.exchange(1.f), 1.e-5f)), GMasterOvers.exchange(0));
	PeakBusy2D = 0;
	PeakBusy3D = 0;
}

UApexOneShotSynth* UApexSfxSubsystem::CreateVoice(bool bSpatial)
{
	AActor* Owner = GetVoiceOwner();
	if (!Owner)
	{
		return nullptr;
	}
	const FName BaseName = bSpatial ? FName(TEXT("Sfx3D")) : FName(TEXT("Sfx2D"));
	UApexOneShotSynth* Voice = NewObject<UApexOneShotSynth>(Owner, MakeUniqueObjectName(Owner, UApexOneShotSynth::StaticClass(), BaseName));
	if (!Voice)
	{
		return nullptr;
	}

	// These must be set before Start(): USynthComponent copies them to its internal audio component.
	Voice->bSpatialVoice = bSpatial;
	Voice->bAllowSpatialization = bSpatial;
	Voice->bIsUISound = !bSpatial;   // 2D voices keep playing in the pause menu. UE-API-CHECK: USynthComponent::bIsUISound / bAllowSpatialization / bOverrideAttenuation / AttenuationOverrides are public in 5.8
	if (bSpatial)
	{
		Voice->bOverrideAttenuation = true;
		FSoundAttenuationSettings& Att = Voice->AttenuationOverrides; // UE-API-CHECK: FSoundAttenuationSettings field names in 5.8
		Att.bAttenuate = true;
		Att.bSpatialize = true;
		Att.AttenuationShape = EAttenuationShape::Sphere;
		Att.AttenuationShapeExtents = FVector(450.f, 0.f, 0.f);
		Att.FalloffDistance = 7500.f;
		Att.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
		Att.dBAttenuationAtMax = -50.f;
		Att.bAttenuateWithLPF = true;
		Att.LPFRadiusMin = 2000.f;
		Att.LPFRadiusMax = 7500.f;
	}

	Voice->SetupAttachment(Owner->GetRootComponent());
	Voice->SetUsingAbsoluteLocation(true);
	Voice->RegisterComponent();
	Voice->Start();

	(bSpatial ? Voices3D : Voices2D).Add(Voice);
	return Voice;
}

UApexOneShotSynth* UApexSfxSubsystem::AcquireVoice(bool bSpatial, double Now)
{
	TArray<TObjectPtr<UApexOneShotSynth>>& Voices = bSpatial ? Voices3D : Voices2D;
	Voices.RemoveAll([](const TObjectPtr<UApexOneShotSynth>& V) { return !IsValid(V); });

	UApexOneShotSynth* Oldest = nullptr;
	for (UApexOneShotSynth* Voice : Voices)
	{
		if (Voice->IsIdle(Now))
		{
			return Voice;
		}
		if (!Oldest || Voice->GetStartTime() < Oldest->GetStartTime())
		{
			Oldest = Voice;
		}
	}
	if (Voices.Num() < (bSpatial ? Max3DVoices : Max2DVoices))
	{
		if (UApexOneShotSynth* NewVoice = CreateVoice(bSpatial))
		{
			return NewVoice;
		}
	}
	++SfxStolen;
	return Oldest; // steal the oldest sound
}

void UApexSfxSubsystem::PlaySfx(EApexSfx Type, const FVector& Location, float Volume, bool bSpatial)
{
	const int32 Index = (int32)Type;
	if (Index < 0 || Index >= (int32)EApexSfx::MAX)
	{
		return;
	}
	if (UApexSampleSubsystem* Samples = GetWorld() ? GetWorld()->GetSubsystem<UApexSampleSubsystem>() : nullptr; Samples && Samples->TryPlay(Type, Location, Volume, bSpatial))
	{
		if (Type == EApexSfx::CountGo && IsValid(Music))
		{
			Music->RequestJump(0);
			LastPhase = (uint8)EApexRacePhase::Racing;
		}
		return;
	}
	const double Now = FPlatformTime::Seconds();
	// The same sound twice within 35 ms just sounds like a louder click: skip it.
	if (Now - LastPlayTime[Index] < 0.035)
	{
		++SfxCulled;
		return;
	}

	// Distance to the listener: cull inaudible 3D sounds before they take a voice; approximate gain for the tap.
	float CaptureGain = 1.f;
	float Distance = 0.f;
	if (bSpatial)
	{
		if (const APlayerCameraManager* PCM = UGameplayStatics::GetPlayerCameraManager(this, 0))
		{
			Distance = (float)FVector::Dist(PCM->GetCameraLocation(), Location);
			if (Distance > 450.f + 7500.f * 1.05f)
			{
				++SfxCulled;
				return;
			}
			CaptureGain = ApproxAttenuation(Distance);
		}
	}
	LastPlayTime[Index] = Now;

	UApexOneShotSynth* Voice = AcquireVoice(bSpatial, Now);
	if (!Voice)
	{
		return;
	}
	if (bSpatial)
	{
		Voice->SetWorldLocation(Location);
	}
	if (!Voice->IsActive())
	{
		Voice->Start();
	}

	// Small pitch variation on world sounds so repeats don't sound machine-gunned; UI stays exact.
	float Pitch = 1.f;
	if (!IsUiSfx(Type))
	{
		PitchSeed = PitchSeed * 1664525u + 1013904223u;
		Pitch = 0.96f + 0.08f * ((float)(PitchSeed >> 8) / 16777216.f);
	}
	Voice->Trigger(Type, Volume, Pitch, CaptureGain);
	++SfxPlayed;

	// Mix: big events push the music down; the race drop lands on the GO horn.
	const float DuckBy = DuckAmount(Type) * (bSpatial ? 0.5f * CaptureGain : 1.f) * FMath::Clamp(Volume, 0.f, 1.f);
	if (DuckBy > 0.01f)
	{
		Duck(DuckBy);
	}
	if (Type == EApexSfx::CountGo && IsValid(Music))
	{
		Music->RequestJump(0);
		LastPhase = (uint8)EApexRacePhase::Racing;
	}

	if (ApexAudio::IsVerbose())
	{
		const int32 Busy = CountBusy(bSpatial ? Voices3D : Voices2D, Now);
		int32& Peak = bSpatial ? PeakBusy3D : PeakBusy2D;
		Peak = FMath::Max(Peak, Busy);
		UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: sfx %s %s vol %.2f dist %.0f busy %d/%d duck %.2f"),
			ApexSfx::GetName(Type), bSpatial ? TEXT("3D") : TEXT("2D"), Volume, Distance, Busy,
			bSpatial ? Max3DVoices : Max2DVoices, DuckLevel);
	}
}
