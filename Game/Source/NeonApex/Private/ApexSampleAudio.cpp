#include "ApexSampleAudio.h"
#include "ApexEngineAudioComponent.h"
#include "ApexGameInstance.h"
#include "ApexRaceGameState.h"
#include "ApexScenery.h"
#include "ApexTrack.h"
#include "ApexTrafficCar.h"
#include "ApexVehicle.h"
#include "ApexWheelMotion.h"
#include "ApexWorldLife.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/BoxComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Sound/SoundWave.h"
#include "Sound/SoundWaveProxyReader.h"
#include "Tasks/Task.h"
#include "UObject/UObjectGlobals.h"

static TAutoConsoleVariable<int32> CVarSamples(
	TEXT("apex.Audio.Samples"), 1,
	TEXT("1: recorded-style samples for impacts, nitro, tyres, places and UI. 0: the synthesized sounds. Works live."),
	ECVF_Default);

static TAutoConsoleVariable<float> CVarSampleGain(
	TEXT("apex.Audio.SampleGain"), 1.f,
	TEXT("Level of the whole sample layer (linear)."),
	ECVF_Default);

// =============================================================================================
// Mix. Everything that sets a level is here. A sample at gain 1 reaches the device 2 dB above its file (the bus takes half, the
// master adds 8 dB); the files are at -14 (takedowns) to -20 LUFS (loops), and the player's engine reaches it at about -14 LUFS.
// =============================================================================================
namespace ApexMix
{
	constexpr float BusScale = 0.5f;           // what the engine's mixer gives a stereo voice (its headroom)

	// one-shots
	constexpr float BumpGain = 1.15f;
	constexpr float MediumGain = 1.2f;
	constexpr float HeavyGain = 1.3f;
	constexpr float TakedownGain = 1.25f;
	constexpr float PropGain = 1.0f;
	constexpr float LandGain = 1.0f;
	constexpr float IgniteGain = 1.0f;
	constexpr float BlastGain = 0.8f;
	constexpr float RivalIgnite = 0.6f;        // a rival's ignition, blast and nitro end, against the player's
	constexpr float NitroEndGain = 0.6f;
	constexpr float PassByGain = 0.9f;
	constexpr float NearMissGain = 0.75f;
	constexpr float WhooshGain = 0.5f;
	constexpr float RollGain = 0.9f;
	constexpr float CountGain = 0.8f;
	constexpr float LapGain = 0.6f;
	constexpr float FinishGain = 0.9f;
	constexpr float ReadyGain = 0.5f;
	constexpr float UiGain = 0.6f;
	constexpr float UiMoveGain = 0.8f;

	// loops, player
	constexpr float NitroLoop = 1.5f;
	constexpr float SkidLoop = 1.15f;
	constexpr float SpinLoop = 0.5f;
	constexpr float RoadLoop = 0.42f;
	constexpr float GravelLoop = 0.6f;
	constexpr float ScrapeLoop = 0.7f;
	constexpr float AirLoop = 0.6f;
	// loops, rivals (before distance)
	constexpr float RivalNitro = 0.8f;
	constexpr float RivalSkid = 0.6f;
	constexpr float RivalScrape = 0.5f;

	// places: 12 to 18 dB under the engine
	constexpr float City = 0.2f;
	constexpr float Tunnel = 0.34f;
	constexpr float Docks = 0.24f;
	constexpr float Wind = 0.24f;
	constexpr float Solar = 0.24f;
	constexpr float Crowd = 0.6f;              // at the fence; falls off with distance
	constexpr float SteamVent = 0.7f;          // at the vent
	constexpr float Helicopter = 0.14f;
	constexpr float PlaceDuck = 0.65f;         // how much of the music duck the places take

	// what is left of a synth layer while its sample loop runs (UApexEngineAudioComponent::SetSampleBlend)
	constexpr float SynthJet = 0.22f;
	constexpr float SynthRoad = 0.25f;
	constexpr float SynthScrape = 0.4f;

	// distances (cm)
	constexpr float ImpactRef = 900.f, ImpactMax = 11000.f;
	constexpr float PassByRef = 1100.f, PassByMax = 7000.f;
	constexpr float RivalRef = 700.f, RivalMax = 6000.f;
	constexpr float SteamRef = 400.f, SteamMax = 2600.f;
	constexpr float CrowdRef = 2200.f, CrowdMax = 14000.f;
	constexpr float HeliRef = 6000.f, HeliMax = 20000.f;
}

namespace
{
	constexpr int32 NumSamples = (int32)EApexSample::Num;

	struct FSampleRow
	{
		const TCHAR* Name;
		bool bLoop;
		uint8 Set;
		float TrimDb;
	};
	const FSampleRow GRows[NumSamples] = {
#define X(InName, InLoop, InSet, InTrim) { TEXT(#InName), InLoop != 0, InSet, InTrim },
		APEX_SAMPLE_LIST(X)
#undef X
	};
	static_assert(NumSamples == 65, "the sound set has 65 entries (Game/SourceArt/Audio/manifest.json)");

	FORCEINLINE float Smooth01(float X)
	{
		X = FMath::Clamp(X, 0.f, 1.f);
		return X * X * (3.f - 2.f * X);
	}
	FORCEINLINE float Ramp(float X, float A, float B) { return Smooth01((X - A) / (B - A)); }

	bool AudioOn() { return FApp::CanEverRenderAudio(); }
}

// =============================================================================================
// FApexSampleMixer
// =============================================================================================

FApexSampleMixer& FApexSampleMixer::Get()
{
	static FApexSampleMixer Mixer;
	return Mixer;
}

bool FApexSampleMixer::Push(const FCommand& C)
{
	const uint32 Head = RingHead.load(std::memory_order_relaxed);
	if (Head - RingTail.load(std::memory_order_acquire) >= RingSize)
	{
		++Dropped;     // the audio thread has not run for a while (no device, or a stall): nothing would be heard anyway
		return false;
	}
	Ring[Head & (RingSize - 1)] = C;
	RingHead.store(Head + 1, std::memory_order_release);
	return true;
}

bool FApexSampleMixer::StartShot(int32 Voice, const FApexSampleData* Data, EGroup Group, float GainL, float GainR, float Pitch, float LowPassHz, float StartSeconds, uint32 Tag)
{
	if (Voice < 0 || Voice >= NumShots || !Data)
	{
		return false;
	}
	FApexVoiceControl& C = ShotControl[Voice];
	C.GainL.store(GainL, std::memory_order_relaxed);
	C.GainR.store(GainR, std::memory_order_relaxed);
	C.Pitch.store(Pitch, std::memory_order_relaxed);
	C.LowPassHz.store(LowPassHz, std::memory_order_relaxed);
	FCommand Cmd;
	Cmd.Type = FCommand::Start;
	Cmd.Voice = (uint8)Voice;
	Cmd.Group = Group;
	Cmd.Data = Data;
	Cmd.Value = StartSeconds;
	Cmd.Seq = ShotSent[Voice] + 1;
	Cmd.Tag = Tag;
	Cmd.Cycles = FPlatformTime::Cycles64();
	if (!Push(Cmd))
	{
		return false;
	}
	ShotSent[Voice] = Cmd.Seq;
	return true;
}

void FApexSampleMixer::StopShot(int32 Voice, float FadeSeconds)
{
	if (Voice >= 0 && Voice < NumShots && IsShotBusy(Voice))
	{
		FCommand Cmd;
		Cmd.Type = FCommand::Stop;
		Cmd.Voice = (uint8)Voice;
		Cmd.Value = FadeSeconds;
		Cmd.Seq = ShotSent[Voice];
		Push(Cmd);
	}
}

void FApexSampleMixer::ConfigureLoop(int32 Slot, bool bPlace, float Attack, float Release)
{
	LoopIsPlace[Slot].store(bPlace, std::memory_order_relaxed);
	LoopAttack[Slot].store(Attack, std::memory_order_relaxed);
	LoopRelease[Slot].store(Release, std::memory_order_relaxed);
}

void FApexSampleMixer::SetLoop(int32 Slot, const FApexSampleData* Data, float GainL, float GainR, float Pitch, float LowPassHz)
{
	FApexVoiceControl& C = LoopControl[Slot];
	C.Pitch.store(Pitch, std::memory_order_relaxed);
	C.LowPassHz.store(LowPassHz, std::memory_order_relaxed);
	C.GainL.store(Data ? GainL : 0.f, std::memory_order_relaxed);
	C.GainR.store(Data ? GainR : 0.f, std::memory_order_relaxed);
	if (Data)
	{
		LoopData[Slot].store(Data, std::memory_order_release);
	}
}

void FApexSampleMixer::StopAll()
{
	for (int32 i = 0; i < NumLoops; ++i)
	{
		LoopControl[i].GainL.store(0.f, std::memory_order_relaxed);
		LoopControl[i].GainR.store(0.f, std::memory_order_relaxed);
	}
	FCommand Cmd;
	Cmd.Type = FCommand::StopAll;
	Cmd.Value = 0.02f;
	Push(Cmd);
}

void FApexSampleMixer::WaitSilent(float MaxSeconds) const
{
	const double Until = FPlatformTime::Seconds() + MaxSeconds;
	while ((ActiveShots.load(std::memory_order_acquire) > 0 || ActiveLoops.load(std::memory_order_acquire) > 0) && FPlatformTime::Seconds() < Until)
	{
		FPlatformProcess::Sleep(0.002f);
	}
}

bool FApexSampleMixer::PopStarted(FStarted& Out)
{
	const uint32 Tail = StartedTail.load(std::memory_order_relaxed);
	if (Tail == StartedHead.load(std::memory_order_acquire))
	{
		return false;
	}
	Out = StartedRing[Tail & (RingSize - 1)];
	StartedTail.store(Tail + 1, std::memory_order_release);
	return true;
}

double FApexSampleMixer::TakeCostMs(double& OutAudioMs)
{
	OutAudioMs = CostMicros.exchange(0, std::memory_order_relaxed) / 1000.0;
	return FPlatformTime::ToMilliseconds64(CostCycles.exchange(0, std::memory_order_relaxed));
}

void FApexSampleMixer::Consume(int32 SampleRate)
{
	const uint64 Now = FPlatformTime::Cycles64();
	uint32 Tail = RingTail.load(std::memory_order_relaxed);
	const uint32 Head = RingHead.load(std::memory_order_acquire);
	StartedNext = StartedHead.load(std::memory_order_relaxed);
	for (; Tail != Head; ++Tail)
	{
		const FCommand& C = Ring[Tail & (RingSize - 1)];
		if (C.Type == FCommand::StopAll)
		{
			if (WorldFade <= 0.f)
			{
				// Left from the pause menu: these voices are silent and do not run, so they cannot fade. Kept, they would come back
				// for a moment when the next world unpauses.
				for (int32 v = 0; v < NumShots; ++v)
				{
					if (Shots[v].Data && Shots[v].Group != EGroup::UI)
					{
						Shots[v].Data = nullptr;
						ShotDone[v].store(Shots[v].Seq, std::memory_order_release);
					}
				}
				for (int32 s = 0; s < NumLoops; ++s)
				{
					Loops[s].Data = nullptr;
					LoopActive[s].store(false, std::memory_order_release);
				}
			}
			const float Step = -1.f / FMath::Max(C.Value * SampleRate, 1.f);
			for (FVoice& V : Shots) { V.FadeStep = Step; }
			for (FVoice& V : Loops) { V.FadeStep = Step; }
			continue;
		}
		FVoice& V = Shots[C.Voice];
		if (C.Type == FCommand::Stop)
		{
			if (V.Seq == C.Seq)
			{
				V.FadeStep = -1.f / FMath::Max(C.Value * SampleRate, 1.f);
			}
			continue;
		}
		if (Now > C.Cycles && FPlatformTime::ToMilliseconds64(Now - C.Cycles) > MaxStartDelayMs)
		{
			// The device stood still (output switched, Mac overloaded). Everything that happened meanwhile would now sound at once.
			if (V.Data)
			{
				V.Seq = C.Seq;
				V.FadeStep = -1.f / (0.02f * SampleRate);
			}
			else
			{
				ShotDone[C.Voice].store(C.Seq, std::memory_order_release);
			}
			NumLate.fetch_add(1, std::memory_order_relaxed);
			continue;
		}
		// Take the voice over: whatever it was playing decays from its last value instead of being cut.
		if (V.Data)
		{
			V.ResL = V.LastL;
			V.ResR = V.LastR;
		}
		const FApexVoiceControl& Ctl = ShotControl[C.Voice];
		V.Data = C.Data;
		V.Seq = C.Seq;
		V.Group = C.Group;
		V.Pos = FMath::Clamp((int32)(C.Value * C.Data->SampleRate), 0, FMath::Max(C.Data->Frames - 1, 0));
		V.Frac = 0.f;
		V.GL = Ctl.GainL.load(std::memory_order_relaxed);
		V.GR = Ctl.GainR.load(std::memory_order_relaxed);
		V.Rate = Ctl.Pitch.load(std::memory_order_relaxed) * (float)C.Data->SampleRate / (float)SampleRate;
		V.Lp[0] = V.Lp[1] = 0.f;
		V.Fade = V.Pos > 0 ? 0.f : 1.f;       // from the top: keep the attack
		V.FadeStep = V.Pos > 0 ? 1.f / (0.008f * SampleRate) : 0.f;

		if (StartedNext - StartedTail.load(std::memory_order_acquire) < RingSize)
		{
			FStarted& S = StartedRing[StartedNext++ & (RingSize - 1)];   // published once the capture frame is known
			S.Tag = C.Tag;
			S.DelayMs = Now > C.Cycles ? (float)FPlatformTime::ToMilliseconds64(Now - C.Cycles) : 0.f;
			S.CaptureFrame = -1;
		}
	}
	RingTail.store(Tail, std::memory_order_release);
}

bool FApexSampleMixer::RenderVoice(FVoice& V, const FApexVoiceControl& C, float KGain, float* Out, int32 Frames, int32 SampleRate, float ResidualDecay)
{
	const FApexSampleData& D = *V.Data;
	const int16* P = D.Data();
	const bool bStereo = D.Channels == 2;
	constexpr float ToFloat = 1.f / 32768.f;
	const float TL = C.GainL.load(std::memory_order_relaxed) * ToFloat;
	const float TR = C.GainR.load(std::memory_order_relaxed) * ToFloat;
	const float WantRate = FMath::Clamp(C.Pitch.load(std::memory_order_relaxed), 0.1f, 4.f) * (float)D.SampleRate / (float)SampleRate;
	const float Hz = C.LowPassHz.load(std::memory_order_relaxed);
	const float LpA = Hz >= 18000.f ? 1.f : ApexDsp::OnePoleCoef(Hz, (float)SampleRate);
	const float NextRate = V.Rate + 0.2f * (WantRate - V.Rate);          // ~25 ms glide
	const float RateStep = (NextRate - V.Rate) / Frames;
	float GL = V.GL * ToFloat;
	float GR = V.GR * ToFloat;
	bool bAlive = true;

	auto Tap = [](const int16* S, int32 Stride, float F)
	{
		// 4-point, third-order Hermite
		const float Y0 = S[-Stride], Y1 = S[0], Y2 = S[Stride], Y3 = S[2 * Stride];
		const float C1 = 0.5f * (Y2 - Y0);
		const float C2 = Y0 - 2.5f * Y1 + 2.f * Y2 - 0.5f * Y3;
		const float C3 = 0.5f * (Y3 - Y0) + 1.5f * (Y1 - Y2);
		return ((C3 * F + C2) * F + C1) * F + Y1;
	};

	for (int32 i = 0; i < Frames; ++i)
	{
		float L, R;
		if (bStereo)
		{
			L = Tap(P + V.Pos * 2, 2, V.Frac);
			R = Tap(P + V.Pos * 2 + 1, 2, V.Frac);
		}
		else
		{
			L = R = Tap(P + V.Pos, 1, V.Frac);
		}
		V.Lp[0] += LpA * (L - V.Lp[0]);
		V.Lp[1] += LpA * (R - V.Lp[1]);
		GL += KGain * (TL - GL);
		GR += KGain * (TR - GR);
		V.LastL = V.Lp[0] * GL * V.Fade + V.ResL;
		V.LastR = V.Lp[1] * GR * V.Fade + V.ResR;
		V.ResL *= ResidualDecay;
		V.ResR *= ResidualDecay;
		Out[i * 2] += V.LastL;
		Out[i * 2 + 1] += V.LastR;

		if (V.FadeStep != 0.f)
		{
			V.Fade += V.FadeStep;
			if (V.Fade <= 0.f)
			{
				bAlive = false;
				break;
			}
			if (V.Fade >= 1.f)
			{
				V.Fade = 1.f;
				V.FadeStep = 0.f;
			}
		}
		V.Rate += RateStep;
		V.Frac += V.Rate;
		const int32 Whole = (int32)V.Frac;
		V.Frac -= (float)Whole;
		V.Pos += Whole;
		if (V.Pos >= D.Frames)
		{
			if (!D.bLoop)
			{
				bAlive = false;
				break;
			}
			V.Pos -= D.Frames;
		}
	}
	V.GL = GL / ToFloat;
	V.GR = GR / ToFloat;
	return bAlive;
}

int32 FApexSampleMixer::RenderShots(bool bUi, bool bRun, int32 Frames, int32 SampleRate, float KGain, float ResidualDecay)
{
	int32 Num = 0;
	for (int32 v = 0; v < NumShots; ++v)
	{
		FVoice& V = Shots[v];
		if (!V.Data || (V.Group == EGroup::UI) != bUi)
		{
			continue;
		}
		if (bRun && !RenderVoice(V, ShotControl[v], KGain, V.Group == EGroup::World ? StemWorld : StemPlayer, Frames, SampleRate, ResidualDecay))
		{
			V.Data = nullptr;
			ShotDone[v].store(V.Seq, std::memory_order_release);
			continue;
		}
		++Num;      // paused voices hold their place
	}
	return Num;
}

int32 FApexSampleMixer::RenderLoops(int32 Frames, int32 SampleRate, float ResidualDecay)
{
	int32 Num = 0;
	for (int32 s = 0; s < NumLoops; ++s)
	{
		FVoice& V = Loops[s];
		const FApexVoiceControl& C = LoopControl[s];
		const float Want = FMath::Max(C.GainL.load(std::memory_order_relaxed), C.GainR.load(std::memory_order_relaxed));
		if (!V.Data)
		{
			const FApexSampleData* D = LoopData[s].load(std::memory_order_acquire);
			if (Want < 1.e-4f || !D || D->Frames < 4)
			{
				continue;
			}
			RandomState ^= RandomState << 13;
			RandomState ^= RandomState >> 17;
			RandomState ^= RandomState << 5;
			V = FVoice();
			V.Data = D;
			V.Pos = (int32)(((uint64)RandomState * (uint64)D->Frames) >> 32);
			V.Rate = C.Pitch.load(std::memory_order_relaxed) * (float)D->SampleRate / (float)SampleRate;
			LoopActive[s].store(true, std::memory_order_release);
		}
		const bool bRise = Want > FMath::Max(V.GL, V.GR);
		const float K = ApexDsp::SmoothCoef((bRise ? LoopAttack[s] : LoopRelease[s]).load(std::memory_order_relaxed), (float)SampleRate);
		const bool bAlive = RenderVoice(V, C, K, LoopIsPlace[s].load(std::memory_order_relaxed) ? StemPlaces : StemCar, Frames, SampleRate, ResidualDecay);
		if (!bAlive || (Want < 1.e-4f && V.GL < 3.e-5f && V.GR < 3.e-5f))
		{
			V.Data = nullptr;
			LoopActive[s].store(false, std::memory_order_release);
			continue;
		}
		++Num;
	}
	return Num;
}

void FApexSampleMixer::Render(const void* Bus, float* Out, int32 NumFrames, int32 NumChannels, int32 SampleRate)
{
	if (Owner.load(std::memory_order_acquire) != Bus || NumFrames <= 0 || NumChannels <= 0)
	{
		return;
	}
	const uint64 Begin = FPlatformTime::Cycles64();
	const uint32 FirstStarted = StartedHead.load(std::memory_order_relaxed);
	Consume(SampleRate);

	const float KShot = ApexDsp::SmoothCoef(0.006f, (float)SampleRate);
	const float ResDecay = FMath::Exp(-1.f / (0.0015f * SampleRate));
	const float WorldTarget = bPaused.load(std::memory_order_relaxed) ? 0.f : 1.f;
	const float WantMaster = MasterGain.load(std::memory_order_relaxed);
	int32 NumShotsOn = 0;
	int32 NumLoopsOn = 0;

	for (int32 Done = 0; Done < NumFrames; Done += ChunkFrames)
	{
		const int32 N = FMath::Min(ChunkFrames, NumFrames - Done);
		float* const Stems[4] = { StemPlayer, StemWorld, StemCar, StemPlaces };
		for (float* S : Stems)
		{
			FMemory::Memzero(S, sizeof(float) * 2 * N);
		}
		const float WorldFrom = WorldFade;
		const float WorldStep = (float)N / (0.04f * SampleRate);
		WorldFade = WorldTarget >= WorldFade ? FMath::Min(WorldFade + WorldStep, WorldTarget) : FMath::Max(WorldFade - WorldStep, WorldTarget);
		const bool bRun = WorldFrom > 0.f || WorldFade > 0.f;

		NumShotsOn = RenderShots(false, bRun, N, SampleRate, KShot, ResDecay);
		NumLoopsOn = bRun ? RenderLoops(N, SampleRate, ResDecay) : 0;
		if (WorldFrom < 1.f || WorldFade < 1.f)
		{
			// The pause fade, on everything but the UI.
			for (int32 i = 0; i < N; ++i)
			{
				const float G = FMath::Lerp(WorldFrom, WorldFade, (float)(i + 1) / N);
				for (float* S : Stems)
				{
					S[i * 2] *= G;
					S[i * 2 + 1] *= G;
				}
			}
		}
		NumShotsOn += RenderShots(true, true, N, SampleRate, KShot, ResDecay);

		const float MasterFrom = SmoothedMaster;
		SmoothedMaster += FMath::Min(1.f, (float)N / (0.03f * SampleRate)) * (WantMaster - SmoothedMaster);
		float* BusOut = Out + Done * NumChannels;
		for (int32 i = 0; i < N; ++i)
		{
			const float G = FMath::Lerp(MasterFrom, SmoothedMaster, (float)(i + 1) / N);
			float L = 0.f;
			float R = 0.f;
			for (float* S : Stems)
			{
				S[i * 2] *= G;
				S[i * 2 + 1] *= G;
				L += S[i * 2];
				R += S[i * 2 + 1];
			}
			if (NumChannels == 1)
			{
				BusOut[i] += (L + R) * 0.5f * ApexMix::BusScale;
			}
			else
			{
				BusOut[i * NumChannels] += L * ApexMix::BusScale;
				BusOut[i * NumChannels + 1] += R * ApexMix::BusScale;
			}
		}

		static constexpr ApexAudio::EStem StemIds[4] = { ApexAudio::EStem::SamplePlayer, ApexAudio::EStem::SampleWorld, ApexAudio::EStem::SampleCar, ApexAudio::EStem::SamplePlaces };
		int64 Frame = -1;
		for (int32 k = 0; k < 4; ++k)
		{
			const int64 F = ApexAudio::CaptureSubmit(Stems[k], StemIds[k], Stems[k], N, 2, SampleRate);
			Frame = k == 0 ? F : Frame;
		}
		if (Done == 0 && StartedNext != FirstStarted)
		{
			for (uint32 k = FirstStarted; k != StartedNext; ++k)
			{
				StartedRing[k & (RingSize - 1)].CaptureFrame = Frame;
			}
			StartedHead.store(StartedNext, std::memory_order_release);
		}
	}
	ActiveShots.store(NumShotsOn, std::memory_order_release);
	ActiveLoops.store(NumLoopsOn, std::memory_order_release);
	CostCycles.fetch_add(FPlatformTime::Cycles64() - Begin, std::memory_order_relaxed);
	CostMicros.fetch_add((uint64)NumFrames * 1000000u / (uint64)FMath::Max(SampleRate, 1), std::memory_order_relaxed);
}

// =============================================================================================
// FApexSampleBank
// =============================================================================================

namespace
{
	/** Adds the guard frames, finds the loudest moment. Worker thread. */
	const FApexSampleData* Finish(const TArray<int16>& Interleaved, int32 Channels, int32 SampleRate, bool bLoop)
	{
		const int32 Frames = Channels > 0 ? Interleaved.Num() / Channels : 0;
		if (Frames < 8 || Channels > 2 || SampleRate < 8000)
		{
			return nullptr;
		}
		FApexSampleData* D = new FApexSampleData();
		D->Frames = Frames;
		D->Channels = Channels;
		D->SampleRate = SampleRate;
		D->bLoop = bLoop;
		D->Pcm.SetNumZeroed((Frames + 4) * Channels);
		int16* Out = D->Pcm.GetData() + Channels;
		FMemory::Memcpy(Out, Interleaved.GetData(), sizeof(int16) * Frames * Channels);
		if (bLoop)
		{
			for (int32 c = 0; c < Channels; ++c)
			{
				Out[c - Channels] = Out[(Frames - 1) * Channels + c];
				for (int32 g = 0; g < 3; ++g)
				{
					Out[(Frames + g) * Channels + c] = Out[g * Channels + c];
				}
			}
		}
		const int32 Window = SampleRate / 20;
		double Best = -1.0;
		for (int32 i = 0; i + Window <= Frames; i += Window / 4)
		{
			double Sum = 0.0;
			for (int32 k = i * Channels; k < (i + Window) * Channels; ++k)
			{
				Sum += (double)Out[k] * Out[k];
			}
			if (Sum > Best)
			{
				Best = Sum;
				D->PeakTime = ((float)i + 0.5f * Window) / SampleRate;
			}
		}
		return D;
	}

	PRAGMA_DISABLE_DEPRECATION_WARNINGS
	/** Decodes a whole wave. The reader is the only public way to do that for every codec in a cooked game; its replacement
	 *  (FSoundWaveProxyPlayer) is marked internal. Worker thread. */
	const FApexSampleData* Decode(const TSharedRef<const FSoundWaveData>& Wave, bool bLoop)
	{
		FSoundWaveProxyReader::FSettings Settings;
		Settings.MaxDecodeSizeInFrames = 1024;
		TUniquePtr<FSoundWaveProxyReader> Reader = FSoundWaveProxyReader::Create(Wave, Settings);
		if (!Reader)
		{
			return nullptr;
		}
		const int32 Channels = Reader->GetNumChannels();
		const int32 Frames = Reader->GetNumFramesInWave();
		if (Channels < 1 || Channels > 2 || Frames <= 0)
		{
			return nullptr;
		}
		TArray<int16> Pcm;
		Pcm.Reserve(Frames * Channels);
		Audio::FAlignedFloatBuffer Block;
		Block.SetNumZeroed(1024 * Channels);
		while (Pcm.Num() < Frames * Channels)
		{
			const int32 Got = Reader->PopAudio(Block);
			for (int32 i = 0; i < Got && Pcm.Num() < Frames * Channels; ++i)
			{
				Pcm.Add((int16)FMath::Clamp(FMath::RoundToInt(Block[i] * 32767.f), -32768, 32767));
			}
			if (Got <= 0 || Reader->HasFailed() || !Reader->CanProduceMoreAudio())
			{
				break;
			}
		}
		if (Pcm.Num() < Frames * Channels * 9 / 10)
		{
			return nullptr;
		}
		return Finish(Pcm, Channels, FMath::RoundToInt(Reader->GetSampleRate()), bLoop);
	}
	PRAGMA_ENABLE_DEPRECATION_WARNINGS
}

FApexSampleBank& FApexSampleBank::Get()
{
	static FApexSampleBank Bank;
	return Bank;
}

const TCHAR* FApexSampleBank::Name(EApexSample S) { return S < EApexSample::Num ? GRows[(int32)S].Name : TEXT("none"); }
bool FApexSampleBank::IsLoop(EApexSample S) { return GRows[(int32)S].bLoop; }
int32 FApexSampleBank::Set(EApexSample S) { return GRows[(int32)S].Set; }
float FApexSampleBank::TrimGain(EApexSample S) { return FMath::Pow(10.f, GRows[(int32)S].TrimDb / 20.f); }

EApexSample FApexSampleBank::FromName(const FString& InName)
{
	for (int32 i = 0; i < NumSamples; ++i)
	{
		if (InName.Equals(GRows[i].Name, ESearchCase::IgnoreCase))
		{
			return (EApexSample)i;
		}
	}
	return EApexSample::Num;
}

void FApexSampleBank::Request(uint32 SetMask)
{
	if (!AudioOn())
	{
		return;
	}
	static bool bHooked = false;
	if (!bHooked)
	{
		bHooked = true;
		FCoreDelegates::OnEnginePreExit.AddLambda([]()
		{
			// The strong references must go before the object system does.
			for (TStrongObjectPtr<USoundWave>& W : FApexSampleBank::Get().Holding) { W.Reset(); }
		});
	}
	int32 Missing = 0;
	for (int32 i = 0; i < NumSamples; ++i)
	{
		if (State[i] != EState::None || !(SetMask & (1u << GRows[i].Set)))
		{
			continue;
		}
		const FString Package = FString::Printf(TEXT("/Game/NeonApex/Audio/%s"), GRows[i].Name);
		if (!FPackageName::DoesPackageExist(Package))
		{
			State[i] = EState::Missing;
			++Missing;
			continue;
		}
		if (Pending == 0)
		{
			RequestTime = FPlatformTime::Seconds();
			GameThreadMs = 0.0;
		}
		State[i] = EState::Loading;
		++Pending;
		const FSoftObjectPath Path(Package + TEXT(".") + GRows[i].Name);
		UAssetManager::GetStreamableManager().RequestAsyncLoad(Path, FStreamableDelegate::CreateLambda([this, i]() { OnLoaded(i); }));
	}
	if (Missing > 0)
	{
		UE_LOG(LogApexAudio, Warning, TEXT("ApexSamples: %d sounds are not imported (run scripts/setup_content.sh); the synthesized ones play instead"), Missing);
	}
}

void FApexSampleBank::OnLoaded(int32 i)
{
	const double Begin = FPlatformTime::Seconds();
	const FString Path = FString::Printf(TEXT("/Game/NeonApex/Audio/%s.%s"), GRows[i].Name, GRows[i].Name);
	USoundWave* Wave = FindObject<USoundWave>(nullptr, *Path);
	if (!Wave || IsEngineExitRequested())
	{
		State[i] = EState::Missing;
		--Pending;
		UE_LOG(LogApexAudio, Warning, TEXT("ApexSamples: %s did not load; the synthesized sound plays instead"), GRows[i].Name);
		return;
	}
	Holding[i] = TStrongObjectPtr<USoundWave>(Wave);
	State[i] = EState::Decoding;
	const bool bLoop = GRows[i].bLoop;
	UE::Tasks::Launch(UE_SOURCE_LOCATION, [this, i, bLoop, Data = Wave->GetSoundWaveProxy()->GetSoundWaveDataRef()]()
	{
		const FApexSampleData* D = Decode(Data, bLoop);
		Ready[i].store(D, std::memory_order_release);
		Decoded[i].store(D ? 1 : 2, std::memory_order_release);
	}, UE::Tasks::ETaskPriority::BackgroundNormal);
	GameThreadMs += (FPlatformTime::Seconds() - Begin) * 1000.0;
}

void FApexSampleBank::Tick()
{
	if (Pending <= 0)
	{
		return;
	}
	for (int32 i = 0; i < NumSamples; ++i)
	{
		const uint8 Result = State[i] == EState::Decoding ? Decoded[i].load(std::memory_order_acquire) : 0;
		if (Result == 0)
		{
			continue;
		}
		State[i] = Result == 1 ? EState::Ready : EState::Missing;
#if WITH_EDITOR
		if (Result == 2 && Holding[i])
		{
			// Uncooked: the source audio is in the asset, so a codec problem does not cost the sound.
			TArray<uint8> Raw;
			uint32 Rate = 0;
			uint16 Channels = 0;
			if (Holding[i]->GetImportedSoundWaveData(Raw, Rate, Channels) && Channels > 0)
			{
				TArray<int16> Pcm;
				Pcm.SetNumUninitialized(Raw.Num() / 2);
				FMemory::Memcpy(Pcm.GetData(), Raw.GetData(), Pcm.Num() * sizeof(int16));
				if (const FApexSampleData* D = Finish(Pcm, Channels, (int32)Rate, GRows[i].bLoop))
				{
					Ready[i].store(D, std::memory_order_release);
					State[i] = EState::Ready;
				}
			}
			UE_LOG(LogApexAudio, Warning, TEXT("ApexSamples: %s could not be decoded; %s"), GRows[i].Name, State[i] == EState::Ready ? TEXT("used the source audio") : TEXT("the synthesized sound plays instead"));
		}
#else
		if (Result == 2)
		{
			UE_LOG(LogApexAudio, Warning, TEXT("ApexSamples: %s could not be decoded; the synthesized sound plays instead"), GRows[i].Name);
		}
#endif
		Holding[i].Reset();
		--Pending;
		if (const FApexSampleData* D = Find((EApexSample)i); D && ApexAudio::IsVerbose())
		{
			uint32 Crc = FCrc::MemCrc32(D->Data(), D->Frames * D->Channels * sizeof(int16));
			UE_LOG(LogApexAudio, Display, TEXT("ApexSamples: decoded %s %d frames %d ch %d Hz peak at %.3f s crc %08x"), GRows[i].Name, D->Frames, D->Channels, D->SampleRate, D->PeakTime, Crc);
		}
	}
	if (Pending == 0)
	{
		int32 Num = 0;
		int64 Bytes = 0;
		for (int32 i = 0; i < NumSamples; ++i)
		{
			if (const FApexSampleData* D = Find((EApexSample)i))
			{
				++Num;
				Bytes += D->Pcm.GetAllocatedSize();
			}
		}
		UE_LOG(LogApexAudio, Display, TEXT("ApexSamples: %d of %d sounds in memory (%.1f MB), %.2f s after the request, %.1f ms on the game thread"),
			Num, NumSamples, Bytes / 1048576.0, FPlatformTime::Seconds() - RequestTime, GameThreadMs);
	}
}

// =============================================================================================
// UApexSampleSubsystem: life cycle
// =============================================================================================

namespace
{
	const FName WetnessName(TEXT("Wetness"));

	FAutoConsoleCommandWithWorldAndArgs PlaySampleCommand(
		TEXT("apex.Audio.PlaySample"),
		TEXT("Play one sound of the sample set by name, e.g. apex.Audio.PlaySample CrashHeavy_02 (loops run for 2 s)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			UApexSampleSubsystem* S = World ? World->GetSubsystem<UApexSampleSubsystem>() : nullptr;
			const EApexSample Sample = Args.Num() > 0 ? FApexSampleBank::FromName(Args[0]) : EApexSample::Num;
			if (!S || Sample == EApexSample::Num || !S->PlayRaw(Sample))
			{
				UE_LOG(LogApexAudio, Warning, TEXT("apex.Audio.PlaySample: unknown sound, or it is not loaded in this map"));
			}
		}));
}

bool UApexSampleSubsystem::Enabled()
{
	return CVarSamples.GetValueOnGameThread() != 0;
}

bool UApexSampleSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UApexSampleSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UApexSampleSubsystem, STATGROUP_Tickables);
}

void UApexSampleSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (!AudioOn() || InWorld.GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	Mixer = &FApexSampleMixer::Get();
	Bank = &FApexSampleBank::Get();
	bBegan = true;
	bRaceWorld = InWorld.GetGameState<AApexRaceGameState>() != nullptr;
	bWasEnabled = Enabled();
	static_assert((int32)L_Num <= FApexSampleMixer::NumLoops, "every use of a loop needs a mixer slot");
	Movers.Reserve(64);
	Cars.Reserve(16);
	SteamVents.Reserve(256);
	CrowdSpots.Reserve(32);

	uint32 Sets = 1u << 0;
	if (bRaceWorld)
	{
		const UApexGameInstance* GI = UApexGameInstance::Get(&InWorld);
		bHarbor = !GI || ApexTrackLayouts::Get(GI->GetSelectedTrack()).Style == EApexSceneryStyle::Harbor;
		Sets |= (1u << 1) | (1u << (bHarbor ? 2 : 3));
		WorldMPC = LoadObject<UMaterialParameterCollection>(nullptr, TEXT("/Game/NeonApex/Materials/World/MPC_ApexWorld.MPC_ApexWorld"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
	Bank->Request(Sets);

	// Attack and release of the loops (time constants, s). Nothing starts or ends faster than 15 ms, so nothing clicks.
	for (int32 i = 0; i < L_Num; ++i) { Mixer->ConfigureLoop(i, false, 0.03f, 0.06f); }
	for (int32 i : { (int32)L_NitroNormal, (int32)L_NitroPerfect, (int32)L_NitroShock }) { Mixer->ConfigureLoop(i, false, 0.08f, 0.05f); }
	for (int32 i : { (int32)L_RoadDry, (int32)L_RoadWet, (int32)L_Gravel }) { Mixer->ConfigureLoop(i, false, 0.05f, 0.06f); }
	Mixer->ConfigureLoop(L_AirRush, false, 0.12f, 0.08f);
	Mixer->ConfigureLoop(L_Scrape, false, 0.015f, 0.05f);
	for (int32 i = L_City; i <= L_Heli; ++i) { Mixer->ConfigureLoop(i, true, 0.25f, 0.25f); }
	for (int32 i : { (int32)L_SteamA, (int32)L_SteamB }) { Mixer->ConfigureLoop(i, true, 0.04f, 0.05f); }
	Mixer->SetPaused(false);

	if (bRaceWorld && FParse::Param(FCommandLine::Get(), TEXT("ApexSampleTest")))
	{
		TestIndex = 0;
	}
	FParse::Value(FCommandLine::Get(), TEXT("ApexSampleToggle="), ToggleEvery);
}

void UApexSampleSubsystem::Deinitialize()
{
	if (bBegan)
	{
		LogStarts();
		LogCounts();
		Mixer->StopAll();
	}
	bBegan = false;
	Movers.Reset();
	Cars.Reset();
	Super::Deinitialize();
}

AApexVehicle* UApexSampleSubsystem::GetPlayer() const
{
	return Cast<AApexVehicle>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0));
}

float UApexSampleSubsystem::Rand01()
{
	Seed ^= Seed << 13;
	Seed ^= Seed >> 17;
	Seed ^= Seed << 5;
	return (float)(Seed >> 8) * (1.f / 16777216.f);
}

void UApexSampleSubsystem::DuckBy(float Amount)
{
	if (UApexSfxSubsystem* Sfx = GetWorld() ? GetWorld()->GetSubsystem<UApexSfxSubsystem>() : nullptr; Sfx && Amount > 0.01f)
	{
		Sfx->Duck(Amount);
	}
}

// =============================================================================================
// Voices
// =============================================================================================

UApexSampleSubsystem::FHeard UApexSampleSubsystem::Hear(const FVector& P, float RefDistance, float MaxDistance) const
{
	FHeard H;
	const FVector Rel = P - Ear;
	H.Distance = (float)Rel.Size();
	float G = RefDistance / FMath::Max(H.Distance, RefDistance) * (1.f - Ramp(H.Distance, 0.55f * MaxDistance, MaxDistance));
	const FVector Dir = H.Distance > 1.f ? Rel / H.Distance : EarForward;
	const float Pan = 0.85f * (float)FVector::DotProduct(Dir, EarRight) * FMath::Min(1.f, H.Distance / 300.f);
	H.LowPassHz = 18000.f * FMath::Pow(3000.f / 18000.f, Ramp(H.Distance, RefDistance * 1.5f, MaxDistance));
	if (const float Behind = (float)FVector::DotProduct(Dir, EarForward); Behind < 0.f)
	{
		G *= 1.f + 0.12f * Behind;
		H.LowPassHz *= 1.f + 0.35f * Behind;
	}
	const float A = (Pan + 1.f) * 0.25f * UE_PI;   // equal power
	H.L = G * FMath::Cos(A);
	H.R = G * FMath::Sin(A);
	return H;
}

EApexSample UApexSampleSubsystem::PickTake(EPool Pool, EApexSample Single)
{
	static const FTakes Takes[(int32)EPool::Num] = {
		{ EApexSample::Bump_01, 4 }, { EApexSample::CrashMedium_01, 4 }, { EApexSample::CrashHeavy_01, 4 }, { EApexSample::Takedown_01, 3 },
		{ EApexSample::PropSmash_01, 3 }, { EApexSample::Land_01, 4 }, { EApexSample::Land_01, 4 }, { EApexSample::ShockwaveBlast_01, 2 },
		{ EApexSample::PassBy_01, 4 }, { EApexSample::NearMiss_01, 3 }, { EApexSample::Num, 1 } };
	if (Pool == EPool::Single)
	{
		return Has(Single) ? Single : EApexSample::Num;
	}
	const FTakes& T = Takes[(int32)Pool];
	uint8& Last = LastTake[(int32)Pool];   // 1-based, 0 = none yet
	const bool bLand = Pool == EPool::LandLight || Pool == EPool::LandHeavy;
	for (int32 Try = 0; Try < 12; ++Try)
	{
		int32 k = FMath::Min((int32)(Rand01() * T.Count), T.Count - 1);
		if (bLand)
		{
			// 01 and 03 are the heavy takes (thump, bottoming clunk), 02 and 04 the light ones (tyre hits, soft rubber).
			k = (k & ~1) + (Pool == EPool::LandLight ? 1 : 0);
		}
		if (k + 1 != Last && Has((EApexSample)((int32)T.First + k)))
		{
			Last = (uint8)(k + 1);
			return (EApexSample)((int32)T.First + k);
		}
	}
	for (int32 k = 0; k < T.Count; ++k)
	{
		if (Has((EApexSample)((int32)T.First + k)))
		{
			Last = (uint8)(k + 1);
			return (EApexSample)((int32)T.First + k);
		}
	}
	return EApexSample::Num;
}

int32 UApexSampleSubsystem::AcquireVoice(const FPlay& P)
{
	static constexpr uint8 Limit[(int32)EPool::Num] = { 3, 3, 3, 2, 2, 2, 2, 2, 3, 2, 14 };
	int32 Free = INDEX_NONE;
	int32 InPool = 0;
	int32 WeakestInPool = INDEX_NONE;
	int32 Weakest = INDEX_NONE;
	auto Weaker = [this](int32 A, int32 B)
	{
		return B == INDEX_NONE || ShotInfo[A].Priority < ShotInfo[B].Priority || (ShotInfo[A].Priority == ShotInfo[B].Priority && ShotInfo[A].Started < ShotInfo[B].Started);
	};
	for (int32 v = 0; v < FApexSampleMixer::NumShots; ++v)
	{
		const FShotInfo& S = ShotInfo[v];
		if (!Mixer->IsShotBusy(v))
		{
			Free = Free == INDEX_NONE ? v : Free;
			continue;
		}
		if (S.Pool == P.Pool)
		{
			++InPool;
			WeakestInPool = Weaker(v, WeakestInPool) ? v : WeakestInPool;
		}
		Weakest = Weaker(v, Weakest) ? v : Weakest;
	}
	if (InPool >= Limit[(int32)P.Pool])
	{
		// Rivals crashing around the player must not cut off the player's own crash.
		if (ShotInfo[WeakestInPool].Priority > P.Priority)
		{
			return INDEX_NONE;
		}
		++NumStolen;
		return WeakestInPool;
	}
	if (Free != INDEX_NONE)
	{
		return Free;
	}
	if (Weakest != INDEX_NONE && ShotInfo[Weakest].Priority <= P.Priority)
	{
		++NumStolen;
		return Weakest;
	}
	return INDEX_NONE;
}

int32 UApexSampleSubsystem::PlayShot(const FPlay& P, bool* bOutMissing)
{
	const EApexSample S = PickTake(P.Pool, P.Sample);
	const FApexSampleData* D = S != EApexSample::Num ? Bank->Find(S) : nullptr;
	if (bOutMissing)
	{
		*bOutMissing = D == nullptr;
	}
	if (!D)
	{
		return INDEX_NONE;
	}
	const bool bWorld = P.Group == FApexSampleMixer::EGroup::World;
	const float Gain = P.Gain * FApexSampleBank::TrimGain(S) * (D->Channels == 2 ? UE_SQRT_2 : 1.f) * (P.PitchSpread > 0.f ? 0.89f + 0.22f * Rand01() : 1.f);   // +-1 dB
	FHeard H;
	if (bWorld)
	{
		H = Hear(P.Location, P.RefDistance, P.MaxDistance);
		if (FMath::Max(H.L, H.R) * Gain < 0.004f)
		{
			++NumCulled;
			return INDEX_NONE;
		}
	}
	else
	{
		// Balance: the centre keeps both sides at -3 dB (mono) or as recorded (stereo, see Gain).
		H.L = UE_INV_SQRT_2 * FMath::Min(1.f, 1.f - P.Pan);
		H.R = UE_INV_SQRT_2 * FMath::Min(1.f, 1.f + P.Pan);
	}
	const int32 v = AcquireVoice(P);
	if (v == INDEX_NONE)
	{
		++NumCulled;
		return INDEX_NONE;
	}
	const float Pitch = P.Pitch * (1.f + P.PitchSpread * (2.f * Rand01() - 1.f));
	const uint32 Tag = NextTag++;
	FStartInfo& Info = Starts[Tag & 255];
	Info.Sample = S;
	Info.Gain = Gain * FMath::Max(H.L, H.R);
	Info.Distance = H.Distance;
	Info.EventTime = P.EventTime >= 0.0 ? P.EventTime : ApexAudio::CaptureNow();
	Info.bWorld = bWorld;
	if (!Mixer->StartShot(v, D, P.Group, Gain * H.L, Gain * H.R, Pitch, H.LowPassHz, P.StartSeconds, Tag))
	{
		return INDEX_NONE;
	}
	FShotInfo& I = ShotInfo[v];
	I.Started = Now;
	I.Gain = Gain;
	I.RefDistance = P.RefDistance;
	I.MaxDistance = P.MaxDistance;
	I.Location = P.Location;
	I.Follow = P.Follow;
	I.Sample = S;
	I.Pool = P.Pool;
	I.Priority = P.Priority;
	I.bWorld = bWorld;
	++PlayCount[(int32)S];
	++NumStarted;
	return v;
}

void UApexSampleSubsystem::UpdateShots()
{
	for (int32 v = 0; v < FApexSampleMixer::NumShots; ++v)
	{
		FShotInfo& I = ShotInfo[v];
		if (!I.bWorld || !Mixer->IsShotBusy(v))
		{
			continue;
		}
		if (const AActor* A = I.Follow.Get(); A && !A->IsHidden())
		{
			I.Location = A->GetActorLocation();
		}
		const FHeard H = Hear(I.Location, I.RefDistance, I.MaxDistance);
		FApexVoiceControl& C = Mixer->Shot(v);
		C.GainL.store(I.Gain * H.L, std::memory_order_relaxed);
		C.GainR.store(I.Gain * H.R, std::memory_order_relaxed);
		C.LowPassHz.store(H.LowPassHz, std::memory_order_relaxed);
	}
}

void UApexSampleSubsystem::Loop(int32 Slot, EApexSample S, float Gain, float Pitch, const FHeard* Where)
{
	const FApexSampleData* D = Bank->Find(S);
	if (!D || Gain < 1.e-4f)
	{
		Mixer->SetLoop(Slot, nullptr, 0.f, 0.f, Pitch);
		LoopWanted[Slot] = false;
		return;
	}
	Gain *= FApexSampleBank::TrimGain(S);
	const bool bWasSilent = Mixer->IsLoopSilent(Slot);
	if (Where)
	{
		const float Width = D->Channels == 2 ? UE_SQRT_2 : 1.f;
		Mixer->SetLoop(Slot, D, Gain * Where->L * Width, Gain * Where->R * Width, Pitch, Where->LowPassHz);
	}
	else
	{
		const float Each = D->Channels == 2 ? Gain : Gain * UE_INV_SQRT_2;
		Mixer->SetLoop(Slot, D, Each, Each, Pitch);
	}
	if (LoopWanted[Slot])
	{
		return;
	}
	// Counted and logged when it really starts, not when a gain only dips for a frame.
	if (bWasSilent && (!Where || FMath::Max(Where->L, Where->R) * Gain > 0.004f))
	{
		LoopWanted[Slot] = true;
		++PlayCount[(int32)S];
		if (ApexAudio::IsVerbose())
		{
			UE_LOG(LogApexAudio, Display, TEXT("ApexSamples: loop %s starts at %.3f s"), FApexSampleBank::Name(S), ApexAudio::CaptureNow());
		}
	}
}

void UApexSampleSubsystem::SetBlend(AApexVehicle* Car, float Jet, float Squeal, float Road, float Scrape)
{
	if (UApexEngineAudioComponent* E = Car ? Car->GetEngineAudio() : nullptr)
	{
		E->SetSampleBlend(Jet, Squeal, Road, Scrape);
	}
}

void UApexSampleSubsystem::SilenceLoops()
{
	for (int32 i = 0; i < L_Audition; ++i)
	{
		Mixer->SetLoop(i, nullptr, 0.f, 0.f, 1.f);
		LoopWanted[i] = false;
	}
	SetBlend(GetPlayer(), 1.f, 1.f, 1.f, 1.f);
	for (FRival& R : Rivals)
	{
		SetBlend(R.Car.Get(), 1.f, 1.f, 1.f, 1.f);
		R = FRival();
	}
	PlayerTier = EApexNitroTier::Off;
}

// =============================================================================================
// One-shots asked for by ApexSfx
// =============================================================================================

bool UApexSampleSubsystem::TryPlay(EApexSfx Type, const FVector& Location, float Volume, bool bSpatial)
{
	if (!bBegan || !Enabled() || TestIndex >= 0)
	{
		return bBegan && Enabled() && TestIndex >= 0;   // the test run plays alone
	}
	Now = FPlatformTime::Seconds();
	// The caller has multiplied Volume by the volume setting of this moment, which the slider may have moved since the last tick
	// (coming up from zero, the old value made the slider's own click 80 times too loud).
	if (const UApexGameInstance* GI = UApexGameInstance::Get(GetWorld()))
	{
		MasterVolume = GI->GetMasterVolume();
	}
	if (bSpatial)
	{
		UpdateListener();      // the first sounds of a race come before the first tick
	}
	// Race-level sounds arrive at the player's own position: they belong to the player, not to a point in the world.
	const AApexVehicle* Player = GetPlayer();
	const bool bPlayer = !bSpatial || (Player && FVector::DistSquared(Player->GetActorLocation(), Location) < FMath::Square(300.f));
	return TryPlayNow(Type, Location, Volume / FMath::Max(MasterVolume, 0.001f), bPlayer);
}

AApexVehicle* UApexSampleSubsystem::RivalAt(const FVector& Location) const
{
	AApexVehicle* Found = nullptr;
	double Best = FMath::Square(150.0);
	for (const TWeakObjectPtr<AApexVehicle>& W : Cars)
	{
		AApexVehicle* C = W.Get();
		const double D2 = C ? FVector::DistSquared(C->GetActorLocation(), Location) : Best;
		if (D2 < Best) { Best = D2; Found = C; }
	}
	return Found;
}

void UApexSampleSubsystem::StopIgnition(float FadeSeconds)
{
	if (IgniteVoice >= 0 && !ShotInfo[IgniteVoice].bWorld && ShotInfo[IgniteVoice].Sample >= EApexSample::NitroIgnite_Normal && ShotInfo[IgniteVoice].Sample <= EApexSample::NitroIgnite_Shockwave)
	{
		Mixer->StopShot(IgniteVoice, FadeSeconds);
	}
	IgniteVoice = -1;
}

void UApexSampleSubsystem::AddHit(FHit::EKind Kind, const FVector& Location, bool bPlayer, float Level)
{
	if (bPlayer && NumHits == (int32)UE_ARRAY_COUNT(Hits))
	{
		--NumHits;      // a pile-up filled the list: the player's own hit still counts
	}
	if (NumHits < (int32)UE_ARRAY_COUNT(Hits))
	{
		FHit& H = Hits[NumHits++];
		H.Kind = Kind;
		H.Location = Location;
		H.bPlayer = bPlayer;
		H.Level = Level;
		H.EventTime = ApexAudio::CaptureNow();
	}
	if (ApexAudio::IsVerbose())
	{
		static const TCHAR* Names[] = { TEXT("bump"), TEXT("medium"), TEXT("heavy"), TEXT("takedown"), TEXT("prop") };
		UE_LOG(LogApexAudio, Display, TEXT("ApexSamples: hit %s %s level %.2f at %.3f s, %.0f m away"), Names[Kind], bPlayer ? TEXT("player") : TEXT("other"), Level,
			ApexAudio::CaptureNow(), FVector::Dist(Ear, Location) / 100.0);
	}
}

bool UApexSampleSubsystem::TryPlayNow(EApexSfx Type, const FVector& Location, float Vol, bool bPlayer)
{
	using EGroup = FApexSampleMixer::EGroup;
	const AApexVehicle* Player = GetPlayer();

	// --- hits: collected, sorted out at the end of the frame (ResolveHits)
	if (Type == EApexSfx::Crash || Type == EApexSfx::Bump || Type == EApexSfx::Takedown)
	{
		if (Type == EApexSfx::Bump)
		{
			if (!Has(EApexSample::Bump_01)) { return false; }
			AddHit(FHit::Bump, bPlayer && Player ? Player->GetActorLocation() : Location, bPlayer, Vol);
			return true;
		}
		if (Type == EApexSfx::Takedown)
		{
			if (!Has(EApexSample::Takedown_01)) { return false; }
			// The big one is the player's alone; when rivals take each other out it is a heavy crash somewhere up the road.
			AddHit(bPlayer ? FHit::Takedown : FHit::Heavy, bPlayer && Player ? Player->GetActorLocation() : Location, bPlayer, Vol);
			return true;
		}
		if (!Has(EApexSample::CrashMedium_01) || !Has(EApexSample::CrashHeavy_01)) { return false; }
		if (Vol > 1.1f)
		{
			// Only the breakthrough billboard asks for more than full level (AApexSmashBillboard).
			if (!Has(EApexSample::PropSmash_01)) { return false; }
			AddHit(FHit::Prop, Location, bPlayer, 1.f);
			return true;
		}
		// The car FX send level = speed change / 1500 cm/s for a hit (0.35 .. 1) and 1 for a wreck; a smashed civilian car sends 0.9
		// whatever hit it, so next to the player it goes by the player's speed.
		bool bHeavy = Vol >= 0.6f;
		if (!bPlayer && Vol < 0.95f && Player && FVector::DistSquared(Player->GetActorLocation(), Location) < FMath::Square(1500.f) && !RivalAt(Location))
		{
			bHeavy = Player->GetSpeedKmh() > 170.f;
		}
		AddHit(bHeavy ? FHit::Heavy : FHit::Medium, bPlayer && Player ? Player->GetActorLocation() : Location, bPlayer, Vol);
		return true;
	}

	// The same sound twice within 35 ms is only a louder click.
	double& LastPlay = LastPlayTime[bPlayer ? 1 : 0][(int32)Type];     // a rival's sound does not swallow the player's
	if (Now - LastPlay < 0.035)
	{
		return true;
	}

	FPlay P;
	P.Group = bPlayer ? EGroup::Player : EGroup::World;
	P.Location = Location;
	P.Follow = bPlayer ? nullptr : RivalAt(Location);      // it drives on at 60 m/s while its ignition sounds
	bool bMissing = false;
	auto Play = [&](EPool Pool, EApexSample S, float Gain, uint8 Priority) -> int32
	{
		P.Pool = Pool;
		P.Sample = S;
		P.Gain = Gain;
		P.Priority = bPlayer ? Priority : (uint8)(Priority / 2);
		return PlayShot(P, &bMissing);
	};

	switch (Type)
	{
	case EApexSfx::UIMove:
		P.Group = EGroup::UI;
		P.PitchSpread = 0.02f;
		Play(EPool::Single, EApexSample::UIMove, ApexMix::UiMoveGain * Vol, 80);
		break;
	case EApexSfx::UIBack:
		P.Group = EGroup::UI;
		P.PitchSpread = 0.f;
		Play(EPool::Single, EApexSample::UIBack, ApexMix::UiGain * Vol, 85);
		break;
	case EApexSfx::UIConfirm:
	{
		// A purchase ends in the same confirm call: the garage has one car more by then.
		const UApexGameInstance* GI = UApexGameInstance::Get(GetWorld());
		const int32 Owned = GI ? GI->GetNumOwnedCars() : 0;
		const bool bBought = OwnedCars >= 0 && Owned > OwnedCars;
		OwnedCars = Owned;
		P.Group = EGroup::UI;
		P.PitchSpread = 0.f;
		Play(EPool::Single, bBought ? EApexSample::UIBuy : EApexSample::UIConfirm, ApexMix::UiGain * Vol, 85);
		break;
	}
	case EApexSfx::CountBeep:
		P.Group = EGroup::UI;
		P.PitchSpread = 0.f;
		Play(EPool::Single, EApexSample::CountBeep, ApexMix::CountGain * Vol, 95);
		break;
	case EApexSfx::CountGo:
		P.Group = EGroup::UI;
		P.PitchSpread = 0.f;
		Play(EPool::Single, EApexSample::CountGo, ApexMix::CountGain * 1.15f * Vol, 95);
		DuckBy(bMissing ? 0.f : 0.3f);
		break;
	case EApexSfx::Finish:
	{
		// A podium counts as a win, as on the results screen.
		const AApexRaceGameState* GS = GetWorld()->GetGameState<AApexRaceGameState>();
		const FApexRacerStanding* St = GS ? GS->GetPlayerStanding() : nullptr;
		P.PitchSpread = 0.f;
		Play(EPool::Single, !St || St->Position <= 3 ? EApexSample::FinishWin : EApexSample::FinishLose, ApexMix::FinishGain * Vol, 98);
		DuckBy(bMissing ? 0.f : 0.45f);
		break;
	}
	case EApexSfx::NearMiss:
	{
		// On the side the other car is on.
		float Best = FMath::Square(1200.f);
		for (const FMover& M : Movers)
		{
			const AActor* A = M.Actor.Get();
			const float D2 = A && Player ? (float)FVector::DistSquared(A->GetActorLocation(), Player->GetActorLocation()) : Best;
			if (D2 < Best)
			{
				Best = D2;
				P.Pan = FVector::DotProduct(A->GetActorLocation() - Player->GetActorLocation(), Player->GetActorRightVector()) > 0.f ? 0.55f : -0.55f;
			}
		}
		Play(EPool::NearMiss, EApexSample::Num, ApexMix::NearMissGain * Vol, 60);
		break;
	}
	case EApexSfx::NitroStart:
	{
		const int32 v = Play(EPool::Single, EApexSample::NitroIgnite_Normal, ApexMix::IgniteGain * Vol * (bPlayer ? 1.1f : ApexMix::RivalIgnite), 78);
		IgniteVoice = bPlayer ? v : IgniteVoice;
		DuckBy(bPlayer && !bMissing ? 0.15f : 0.f);
		break;
	}
	case EApexSfx::PerfectNitro:
	case EApexSfx::Shockwave:
	{
		if (bPlayer && (IgniteVoice < 0 || ShotInfo[IgniteVoice].Sample != EApexSample::NitroIgnite_Shockwave))
		{
			StopIgnition(0.08f);   // the better tier takes over from the first puff
		}
		const bool bShock = Type == EApexSfx::Shockwave;
		const int32 v = Play(EPool::Single, bShock ? EApexSample::NitroIgnite_Shockwave : EApexSample::NitroIgnite_Perfect, ApexMix::IgniteGain * Vol * (bPlayer ? 1.f : ApexMix::RivalIgnite), bShock ? 82 : 79);
		IgniteVoice = bPlayer ? v : IgniteVoice;
		if (bShock && !bMissing)
		{
			bool bIgnore = false;
			P.Pool = EPool::ShockBlast;
			P.Gain = ApexMix::BlastGain * Vol * (bPlayer ? 1.f : ApexMix::RivalIgnite);
			P.Priority = bPlayer ? 81 : 40;
			PlayShot(P, &bIgnore);
		}
		DuckBy(bMissing ? 0.f : (bShock ? 0.5f : 0.2f) * (bPlayer ? 1.f : 0.25f));
		break;
	}
	case EApexSfx::Land:
	{
		// By the speed the car came down with, not by the time it spent in the air.
		const AApexVehicle* Car = bPlayer ? Player : nullptr;
		float Best = FMath::Square(400.f);
		for (int32 i = 0; !bPlayer && i < Cars.Num(); ++i)
		{
			const AApexVehicle* C = Cars[i].Get();
			const float D2 = C ? (float)FVector::DistSquared(C->GetActorLocation(), Location) : Best;
			if (D2 < Best) { Best = D2; Car = C; }
		}
		const float Down = Car ? Car->GetLastLandingSpeed() : 500.f;
		const float Hard = FMath::Clamp((Down - 250.f) / 1150.f, 0.f, 1.f)   /* big jumps come down at 9 to 16 m/s */;
		P.Pitch = 1.06f - 0.12f * Hard;
		P.RefDistance = ApexMix::RivalRef;
		P.MaxDistance = ApexMix::RivalMax;
		Play(Hard > 0.45f ? EPool::LandHeavy : EPool::LandLight, EApexSample::Num, ApexMix::LandGain * (0.35f + 0.65f * Hard), 70);
		DuckBy(bPlayer && !bMissing ? 0.1f + 0.2f * Hard : 0.f);
		break;
	}
	case EApexSfx::Whoosh:
	{
		if (bPlayer && Vol > 0.85f)
		{
			// Barrel roll or flat spin paid out. The roll itself already made its sound when it began (UpdatePlayer).
			if (Now - LastRollSound > 3.0)
			{
				LastRollSound = Now;
				Play(EPool::Single, EApexSample::BarrelRoll, ApexMix::RollGain, 65);
			}
			else if (!Has(EApexSample::BarrelRoll))
			{
				bMissing = true;
			}
			break;
		}
		// Boost pads, big air, overtakes, slipstream, respawn: the near-miss whips, slower and quieter, stand in for an air rush.
		P.Pitch = 0.74f + 0.06f * Rand01();
		Play(EPool::Single, Vol > 0.75f ? EApexSample::NearMiss_02 : (Vol > 0.5f ? EApexSample::NearMiss_03 : EApexSample::NearMiss_01), ApexMix::WhooshGain * Vol, 40);
		break;
	}
	default:
		return false;
	}
	if (bMissing)
	{
		return false;
	}
	LastPlay = Now;
	return true;
}

void UApexSampleSubsystem::ResolveHits()
{
	using EGroup = FApexSampleMixer::EGroup;
	if (NumHits == 0)
	{
		return;
	}
	const AApexVehicle* Player = GetPlayer();
	const FVector Here = Player ? Player->GetActorLocation() : Ear;
	static constexpr EPool Pools[] = { EPool::Bump, EPool::CrashMedium, EPool::CrashHeavy, EPool::Takedown, EPool::PropSmash };
	static constexpr float Gains[] = { ApexMix::BumpGain, ApexMix::MediumGain, ApexMix::HeavyGain, ApexMix::TakedownGain, ApexMix::PropGain };
	static constexpr uint8 Priorities[] = { 45, 75, 90, 100, 76 };
	static constexpr float Ducks[] = { 0.1f, 0.4f, 0.55f, 0.65f, 0.35f };

	// One contact of the player's car is reported by its FX, by its engine audio and by the car it hit: keep the strongest.
	int32 Best = INDEX_NONE;
	for (int32 i = 0; i < NumHits; ++i)
	{
		const FHit& H = Hits[i];
		if (H.bPlayer && H.Kind != FHit::Prop && (Best == INDEX_NONE || H.Kind > Hits[Best].Kind || (H.Kind == Hits[Best].Kind && H.Level > Hits[Best].Level)))
		{
			Best = i;
		}
	}
	auto Play = [&](const FHit& H, FHit::EKind Kind, bool bWorld, float Scale)
	{
		FPlay P;
		P.Pool = Pools[Kind];
		P.Group = bWorld ? EGroup::World : EGroup::Player;
		P.Priority = bWorld ? Priorities[Kind] * 2 / 3 : Priorities[Kind];
		P.Location = H.Location;
		P.RefDistance = ApexMix::ImpactRef;
		P.MaxDistance = ApexMix::ImpactMax;
		P.PitchSpread = 0.04f;
		P.EventTime = H.EventTime;
		// Harder hits are louder and a little lower.
		const float Level = FMath::Clamp(H.Level, 0.f, 1.f);
		const float Hard = Kind == FHit::Medium ? FMath::Clamp((Level - 0.35f) / 0.25f, 0.f, 1.f) : Level;
		P.Gain = Gains[Kind] * Scale * (Kind == FHit::Bump ? 0.35f + 0.65f * Hard : (Kind == FHit::Medium ? 0.6f + 0.4f * Hard : 0.75f + 0.25f * Hard));
		P.Pitch = Kind == FHit::Takedown ? 1.f : 1.05f - 0.08f * Hard;
		if (PlayShot(P) != INDEX_NONE)
		{
			const float Near = bWorld ? 0.5f * ApexMix::ImpactRef / FMath::Max((float)FVector::Dist(Ear, H.Location), ApexMix::ImpactRef) : 1.f;
			DuckBy(Ducks[Kind] * Near * P.Gain / Gains[Kind]);
		}
	};
	if (Best != INDEX_NONE)
	{
		const FHit& H = Hits[Best];
		FHit::EKind Kind = H.Kind;
		if (Kind == FHit::Takedown && Now - LastTakedown < 0.8)
		{
			Kind = FHit::Heavy;   // a second victim right behind the first: another crash, not another fanfare
		}
		const double Hold = LastPlayerHitKind == FHit::Takedown ? 0.4 : 0.15;
		if (Now - LastPlayerHit > Hold || (int32)Kind > LastPlayerHitKind)
		{
			LastPlayerHit = Now;
			LastPlayerHitKind = Kind;
			LastTakedown = Kind == FHit::Takedown ? Now : LastTakedown;
			Play(H, Kind, false, 1.f);
		}
	}
	int32 NumWorld = 0;
	for (int32 i = 0; i < NumHits && NumWorld < 2; ++i)
	{
		const FHit& H = Hits[i];
		if (H.Kind == FHit::Prop)
		{
			const bool bMine = FVector::DistSquared(H.Location, Here) < FMath::Square(1500.f);
			Play(H, H.Kind, !bMine, 1.f);
			continue;
		}
		if (H.bPlayer || (Now - LastPlayerHit < 0.2 && FVector::DistSquared(H.Location, Here) < FMath::Square(1500.f)) || Now - LastWorldHit < 0.06)
		{
			continue;
		}
		bool bDuplicate = false;
		for (int32 k = 0; k < NumHits; ++k)
		{
			bDuplicate |= k != i && !Hits[k].bPlayer && (Hits[k].Kind > H.Kind || (Hits[k].Kind == H.Kind && k < i)) && FVector::DistSquared(Hits[k].Location, H.Location) < FMath::Square(1200.f);
		}
		if (!bDuplicate)
		{
			Play(H, H.Kind, true, 0.9f);
			++NumWorld;
		}
	}
	if (NumWorld > 0)
	{
		LastWorldHit = Now;
	}
	NumHits = 0;
}

// =============================================================================================
// Every tick
// =============================================================================================

void UApexSampleSubsystem::UpdateListener()
{
	const APlayerCameraManager* PCM = UGameplayStatics::GetPlayerCameraManager(this, 0);
	const AApexVehicle* Player = GetPlayer();
	if (PCM)
	{
		Ear = PCM->GetCameraLocation();
		const FRotationMatrix M(PCM->GetCameraRotation());
		EarForward = M.GetScaledAxis(EAxis::X);
		EarRight = M.GetScaledAxis(EAxis::Y);
	}
	EarVelocity = Player && FVector::DistSquared(Player->GetActorLocation(), Ear) < FMath::Square(3000.f) ? Player->GetVelocity() : FVector::ZeroVector;
}

void UApexSampleSubsystem::RefreshMovers()
{
	UWorld* World = GetWorld();
	Cars.Reset();
	for (TActorIterator<AApexVehicle> It(World); It; ++It)
	{
		if (!It->IsPlayerCar() && Cars.Num() < 16)
		{
			Cars.Add(*It);
		}
	}
	Movers.RemoveAllSwap([](const FMover& M) { return !M.Actor.IsValid(); }, EAllowShrinking::No);
	auto Add = [this](AActor* A, bool bTraffic)
	{
		if (Movers.Num() < 64 && !Movers.ContainsByPredicate([A](const FMover& M) { return M.Actor == A; }))
		{
			FMover& M = Movers.AddDefaulted_GetRef();
			M.Actor = A;
			M.bTraffic = bTraffic;
		}
	};
	for (const TWeakObjectPtr<AApexVehicle>& C : Cars)
	{
		Add(C.Get(), false);
	}
	for (TActorIterator<AApexTrafficCar> It(World); It; ++It)
	{
		Add(*It, true);
	}
}

void UApexSampleSubsystem::UpdatePassBys(float Dt)
{
	// A take is loudest PeakTime seconds in (0.26 to 0.58 s). It starts that long before the other car is alongside the camera, so
	// the loudest moment and the closest point fall together. Both cars are taken to hold their speed for that half second.
	for (FMover& M : Movers)
	{
		AActor* A = M.Actor.Get();
		if (!A || A->IsHidden())
		{
			M.Take = EApexSample::Num;
			continue;
		}
		const FVector Rel = A->GetActorLocation() - Ear;
		if (Now < M.NextPassBy || Rel.SizeSquared() > FMath::Square(12000.f))
		{
			M.Take = EApexSample::Num;
			continue;
		}
		const FVector Vel = A->GetVelocity() - EarVelocity;
		const float Speed = (float)Vel.Size();
		if (Speed < 900.f || (M.bTraffic && static_cast<AApexTrafficCar*>(A)->IsSmashed()))
		{
			M.Take = EApexSample::Num;
			continue;
		}
		const float Tca = -(float)FVector::DotProduct(Rel, Vel) / (Speed * Speed);
		const float Miss = (float)(Rel + Vel * Tca).Size();
		if (Tca <= 0.04f || Tca > 1.5f || Miss > 1000.f)
		{
			M.Take = Tca > 1.5f ? EApexSample::Num : M.Take;
			continue;
		}
		if (M.Take == EApexSample::Num)
		{
			M.Take = PickTake(EPool::PassBy, EApexSample::Num);
		}
		const FApexSampleData* D = M.Take != EApexSample::Num ? Bank->Find(M.Take) : nullptr;
		if (!D)
		{
			continue;
		}
		const float Fast = FMath::Clamp((Speed - 900.f) / 4600.f, 0.f, 1.f);
		const float Pitch = 0.88f + 0.22f * Fast;
		const float Lead = Tca / FMath::Max(Dilation, 0.1f) * Pitch;   // position in the take that should sound now is PeakTime - Lead
		if (Lead > D->PeakTime + 0.5f * Dt)
		{
			continue;
		}
		const EApexSample Take = M.Take;
		M.Take = EApexSample::Num;
		M.NextPassBy = Now + 3.0;
		if (Now - LastPassBy < 0.12 || Now - LastPlayerHit < 0.3)
		{
			continue;
		}
		FPlay P;
		P.Pool = EPool::Single;      // the take is already chosen
		P.Sample = Take;
		P.Group = FApexSampleMixer::EGroup::World;
		P.Location = A->GetActorLocation();
		P.Follow = A;
		P.RefDistance = ApexMix::PassByRef;
		P.MaxDistance = ApexMix::PassByMax;
		P.Gain = ApexMix::PassByGain * (0.35f + 0.65f * Fast) * (M.bTraffic ? 0.9f : 1.f);
		P.Pitch = Pitch;
		P.PitchSpread = 0.f;
		P.StartSeconds = FMath::Max(0.f, D->PeakTime - Lead);
		P.Priority = 40;
		if (PlayShot(P) != INDEX_NONE)
		{
			LastPassBy = Now;
			++NumPassBys;
			if (ApexAudio::IsVerbose())
			{
				UE_LOG(LogApexAudio, Display, TEXT("ApexSamples: pass-by %s %s at %.0f km/h, alongside in %.3f s at %.1f m, started %.3f s in, peak %.3f s, now %.3f s"),
					FApexSampleBank::Name(Take), M.bTraffic ? TEXT("traffic") : TEXT("rival"), Speed * 0.036f, Tca / FMath::Max(Dilation, 0.1f), Miss / 100.f, P.StartSeconds, D->PeakTime, ApexAudio::CaptureNow());
			}
		}
	}
}

void UApexSampleSubsystem::UpdatePlayer(float Dt)
{
	AApexVehicle* V = GetPlayer();
	if (!V || V->IsPreviewMode() || !V->GetBody())
	{
		for (int32 i = L_NitroNormal; i <= L_AirRush; ++i) { Loop(i, EApexSample::Num, 0.f, 1.f); }
		return;
	}
	const bool bWrecked = V->IsWrecked();
	const bool bAir = V->IsAirborne();
	const float Kmh = V->GetSpeedKmh();
	const float Speed01 = FMath::Clamp(Kmh / FMath::Max(V->GetTopSpeedKmh(), 100.f), 0.f, 1.3f);
	const float GroundFrac = bAir || bWrecked ? 0.f : V->GetNumWheelsOnGround() / 4.f;
	const float Slow = FMath::Lerp(0.6f, 1.f, FMath::Clamp(Dilation, 0.f, 1.f));   // wrecks and takedowns drag the pitch down with time

	// A slow random drift (+-1), so that a long skid or grind does not repeat the take's own pitch cycle exactly.
	WanderTimer -= Dt;
	if (WanderTimer <= 0.f)
	{
		WanderTimer = 0.25f + 0.45f * Rand01();
		WanderTarget = 2.f * Rand01() - 1.f;
	}
	Wander = FMath::FInterpTo(Wander, WanderTarget, Dt, 4.f);

	// --- nitro: one loop per tier
	const EApexNitroTier Tier = bWrecked ? EApexNitroTier::Off : V->GetNitroTier();
	TierTime += Dt;
	if (Tier != PlayerTier)
	{
		if (Tier == EApexNitroTier::Off)
		{
			if (TierTime < 0.6f)
			{
				StopIgnition(0.12f);
			}
			if (!bWrecked && TierTime > 0.15f)
			{
				FPlay P;
				P.Sample = EApexSample::NitroEnd;
				P.Gain = ApexMix::NitroEndGain;
				P.Priority = 55;
				PlayShot(P);
			}
		}
		PlayerTier = Tier;
		TierTime = 0.f;
	}
	const float Push = 0.97f + 0.05f * Speed01 + 0.012f * Wander;
	const float In = Ramp(TierTime, 0.f, 0.25f);      // comes up under the ignition
	Loop(L_NitroNormal, EApexSample::NitroLoop_Normal, Tier == EApexNitroTier::Normal ? ApexMix::NitroLoop * (0.6f + 0.4f * In) : 0.f, Push * Slow);
	Loop(L_NitroPerfect, EApexSample::NitroLoop_Perfect, Tier == EApexNitroTier::Perfect ? ApexMix::NitroLoop * 1.1f * (0.6f + 0.4f * In) : 0.f, Push * Slow);
	Loop(L_NitroShock, EApexSample::NitroLoop_Shockwave, Tier == EApexNitroTier::Shockwave ? ApexMix::NitroLoop * 1.2f * (0.6f + 0.4f * In) : 0.f, Push * Slow);

	// --- tyres
	const FVector Vel = V->GetBody()->GetPhysicsLinearVelocity();
	const float Fwd = (float)FVector::DotProduct(Vel, V->GetActorForwardVector());
	const float Side = (float)FVector::DotProduct(Vel, V->GetActorRightVector());
	const float SlipDeg = FMath::RadiansToDegrees(FMath::Atan2(FMath::Abs(Side), FMath::Max(FMath::Abs(Fwd), 100.f)));
	float Lock = 0.f;
	float Spin = 0.f;
	int32 NumSkid = 0;
	const UApexWheelMotionComponent* Wheels = V->GetWheelMotion();
	for (int32 i = 0; i < 4; ++i)
	{
		const float Ratio = Wheels ? Wheels->GetSlipRatio(i) : 0.f;
		Lock = FMath::Max(Lock, -Ratio);
		Spin = FMath::Max(Spin, Ratio);
		NumSkid += V->IsWheelSkidding(i) ? 1 : 0;
	}
	// How far the tyres slide, sideways or locked; at least a moderate squeal while the car draws skid marks (hard braking).
	const float Marks = NumSkid / 4.f;
	float Skid = FMath::Max(Ramp(SlipDeg, 5.f, 30.f), Ramp(Lock, 0.15f, 0.7f) * 0.9f);
	Skid = NumSkid > 0 ? FMath::Max(Skid * (0.55f + 0.45f * Marks), 0.6f * Marks) : 0.35f * Skid;
	Skid *= Ramp(Kmh, 15.f, 70.f) * GroundFrac;
	// Tyres let go and grip again within a few frames: follow up quickly, let go slowly, so a slide is one sound.
	SkidLevel += (Skid - SkidLevel) * (1.f - FMath::Exp(-Dt / (Skid > SkidLevel ? 0.03f : 0.12f)));
	Skid = SkidLevel < 0.01f ? 0.f : SkidLevel;
	const float SpinLevel = Ramp(Spin, 0.12f, 0.7f) * GroundFrac * (V->GetThrottle() > 0.2f ? 1.f : 0.4f);
	SkidTime = Skid > 0.08f ? SkidTime + Dt : FMath::Max(0.f, SkidTime - 3.f * Dt);
	// The rubber takes have an audible pitch cycle: after a second they hand part of the skid back to the synthesized squeal.
	const float Tired = Ramp(SkidTime, 0.9f, 2.6f);
	const float SkidGain = ApexMix::SkidLoop * Skid * (1.f - 0.45f * Tired) * (1.f + 0.1f * Wander);
	const float SkidPitch = (0.9f + 0.14f * Skid + 0.08f * FMath::Min(Speed01, 1.f) + 0.035f * Wander) * Slow;
	const float Wet = Wet01 * (1.f - Tunnel01);
	Loop(L_SkidDry, EApexSample::SkidDry, SkidGain * FMath::Sqrt(1.f - Wet), SkidPitch);
	Loop(L_SkidWet, EApexSample::SkidWet, SkidGain * 1.1f * FMath::Sqrt(Wet), SkidPitch);
	Loop(L_Wheelspin, EApexSample::WheelspinDry, ApexMix::SpinLoop * SpinLevel * (1.f - 0.45f * Wet) * (1.f + 0.12f * Wander), (0.88f + 0.24f * SpinLevel + 0.03f * Wander) * Slow);

	// --- road and shoulder
	float Loose = 0.f;
	if (AApexTrack* T = Track.Get(); T && T->IsBuilt() && GroundFrac > 0.f)
	{
		const FVector At = V->GetActorLocation();
		if (T->IsOffTrack(At))
		{
			Loose = 1.f;
		}
		else if (!bHarbor)
		{
			// Sand drifts in from the canyon road's edges (ApexRoadDecals): grit under the outer wheels there.
			const float Half = 0.5f * T->GetWidthAtDistance(T->GetDistanceAlongTrack(At));
			const float Lat = FMath::Abs(T->GetLateralOffset(At));
			Loose = Lat < Half + 200.f ? 0.7f * Ramp(Lat + 85.f, Half - 260.f, Half - 60.f) : 0.3f;   // beyond it: a dusty shortcut
		}
	}
	const float Roll = FMath::Pow(FMath::Clamp(Kmh / 240.f, 0.f, 1.2f), 1.3f) * GroundFrac;
	const float RollPitch = (0.78f + 0.4f * FMath::Clamp(Kmh / 280.f, 0.f, 1.2f)) * Slow;
	Loop(L_RoadDry, EApexSample::RoadDry, ApexMix::RoadLoop * Roll * FMath::Sqrt(1.f - Wet) * (1.f - 0.5f * Loose), RollPitch);
	Loop(L_RoadWet, EApexSample::RoadWet, ApexMix::RoadLoop * Roll * FMath::Sqrt(Wet) * (1.f - 0.5f * Loose), RollPitch);
	Loop(L_Gravel, EApexSample::Gravel, ApexMix::GravelLoop * Loose * FMath::Clamp(Kmh / 140.f, 0.f, 1.f) * GroundFrac, (0.85f + 0.25f * FMath::Min(Speed01, 1.f)) * Slow);

	// --- body along a wall
	const UApexEngineAudioComponent* E = V->GetEngineAudio();
	const float Grind = E && !bWrecked ? FMath::Clamp(E->GetScrapeLevel(), 0.f, 1.f) : 0.f;
	ScrapeTime = Grind > 0.05f ? ScrapeTime + Dt : FMath::Max(0.f, ScrapeTime - 3.f * Dt);
	const float ScrapeTired = Ramp(ScrapeTime, 0.7f, 2.f);
	Loop(L_Scrape, EApexSample::ScrapeMetal, ApexMix::ScrapeLoop * Grind * (1.f - 0.4f * ScrapeTired) * (1.f + 0.15f * Wander),
		(0.82f + 0.26f * FMath::Min(Speed01, 1.f) + 0.05f * Wander) * Slow);

	// --- air
	const float Airborne = bAir && !bWrecked ? Ramp(V->GetAirTime(), 0.12f, 0.7f) : 0.f;
	Loop(L_AirRush, EApexSample::AirRush, ApexMix::AirLoop * Airborne * FMath::Clamp(Kmh / 200.f, 0.f, 1.f), (0.85f + 0.3f * FMath::Min(Speed01, 1.f)) * Slow);
	const float RollRate = bAir && !bWrecked ? FMath::Abs((float)FVector::DotProduct(V->GetBody()->GetPhysicsAngularVelocityInDegrees(), V->GetActorForwardVector())) : 0.f;
	RollTime = RollRate > 110.f ? RollTime + Dt : 0.f;
	if (RollTime > 0.06f && Now - LastRollSound > 1.6)
	{
		LastRollSound = Now;
		FPlay P;
		P.Sample = EApexSample::BarrelRoll;
		P.Gain = ApexMix::RollGain;
		P.Pitch = FMath::Clamp(RollRate / 260.f, 0.85f, 1.15f);   // a faster roll turns faster
		P.Priority = 65;
		PlayShot(P);
	}

	// Each synth layer steps back only as far as its sample has taken over.
	SetBlend(V, Has(EApexSample::NitroLoop_Normal) ? ApexMix::SynthJet : 1.f,
		Has(EApexSample::SkidDry) && Has(EApexSample::SkidWet) ? 0.25f + 0.4f * Tired : 1.f,
		Has(EApexSample::RoadDry) && Has(EApexSample::RoadWet) ? ApexMix::SynthRoad : 1.f,
		Has(EApexSample::ScrapeMetal) ? ApexMix::SynthScrape + 0.3f * ScrapeTired : 1.f);
}

void UApexSampleSubsystem::UpdateRivals(float Dt)
{
	for (int32 r = 0; r < NumRivals; ++r)
	{
		FRival& R = Rivals[r];
		const int32 Base = L_Rival0Nitro + r * LoopsPerRival;
		AApexVehicle* Car = R.Car.Get();
		const float Dist = Car ? (float)FVector::Dist(Car->GetActorLocation(), Ear) : 1.e9f;

		// The nearest car no other slot has. A slot only changes hands for a clearly closer one, and only once it is quiet.
		AApexVehicle* Closest = nullptr;
		float ClosestDist = ApexMix::RivalMax;
		for (const TWeakObjectPtr<AApexVehicle>& W : Cars)
		{
			AApexVehicle* C = W.Get();
			const float D = C && C != Rivals[1 - r].Car.Get() ? (float)FVector::Dist(C->GetActorLocation(), Ear) : 1.e9f;
			if (D < ClosestDist)
			{
				ClosestDist = D;
				Closest = C;
			}
		}
		const bool bChange = Closest != Car && (!Car || Dist > ApexMix::RivalMax || ClosestDist < 0.7f * Dist);
		if (bChange || !Car || Dist > ApexMix::RivalMax)
		{
			bool bQuiet = true;
			for (int32 i = 0; i < LoopsPerRival; ++i)
			{
				Loop(Base + i, EApexSample::Num, 0.f, 1.f);
				bQuiet &= Mixer->IsLoopSilent(Base + i);
			}
			if (bQuiet)
			{
				SetBlend(Car, 1.f, 1.f, 1.f, 1.f);
				R = FRival();
				R.Car = Closest;
				R.Tier = Closest ? Closest->GetNitroTier() : EApexNitroTier::Off;
			}
			continue;
		}

		R.Closing = R.PrevDistance >= 0.f ? FMath::FInterpTo(R.Closing, FMath::Clamp((R.PrevDistance - Dist) / Dt, -6000.f, 6000.f), Dt, 8.f) : 0.f;
		R.PrevDistance = Dist;
		const float Doppler = FMath::Clamp(34300.f / FMath::Max(34300.f - 1.6f * R.Closing, 1000.f), 0.75f, 1.35f) * FMath::Lerp(0.6f, 1.f, FMath::Clamp(Dilation, 0.f, 1.f));
		const FHeard H = Hear(Car->GetActorLocation(), ApexMix::RivalRef, ApexMix::RivalMax);
		const bool bWrecked = Car->IsWrecked();
		const EApexNitroTier Tier = bWrecked ? EApexNitroTier::Off : Car->GetNitroTier();
		if (Tier == EApexNitroTier::Off && R.Tier != EApexNitroTier::Off && !bWrecked && Dist < 3500.f)
		{
			FPlay P;
			P.Sample = EApexSample::NitroEnd;
			P.Group = FApexSampleMixer::EGroup::World;
			P.Location = Car->GetActorLocation();
			P.Follow = Car;
			P.RefDistance = ApexMix::RivalRef;
			P.MaxDistance = ApexMix::RivalMax;
			P.Gain = ApexMix::NitroEndGain * ApexMix::RivalIgnite;
			P.Priority = 25;
			PlayShot(P);
		}
		R.Tier = Tier;
		float Skid = 0.f;
		if (!bWrecked && !Car->IsAirborne())
		{
			for (int32 i = 0; i < 4; ++i) { Skid += Car->IsWheelSkidding(i) ? 0.25f : 0.f; }
			Skid = FMath::Max(Skid * 0.7f, Car->IsDrifting() ? 0.5f + 0.5f * FMath::Clamp(Car->GetDriftAngle() / 35.f, 0.f, 1.f) : 0.f) * Ramp(Car->GetSpeedKmh(), 20.f, 80.f);
		}
		R.Skid += (Skid - R.Skid) * (1.f - FMath::Exp(-Dt / (Skid > R.Skid ? 0.03f : 0.12f)));
		Skid = R.Skid < 0.01f ? 0.f : R.Skid;
		const UApexEngineAudioComponent* E = Car->GetEngineAudio();
		const float Grind = E && !bWrecked ? E->GetScrapeLevel() : 0.f;
		const float Wet = Wet01 * (1.f - Tunnel01);
		const float Offset = 0.97f + 0.05f * r;    // two rivals never sound like one
		Loop(Base + 0, EApexSample::NitroLoop_Normal, Tier != EApexNitroTier::Off ? ApexMix::RivalNitro : 0.f, Offset * Doppler, &H);
		Loop(Base + 1, EApexSample::SkidDry, ApexMix::RivalSkid * Skid * FMath::Sqrt(1.f - Wet), (Offset - 0.05f + 0.1f * Skid) * Doppler, &H);
		Loop(Base + 2, EApexSample::SkidWet, ApexMix::RivalSkid * Skid * FMath::Sqrt(Wet), (Offset - 0.05f + 0.1f * Skid) * Doppler, &H);
		Loop(Base + 3, EApexSample::ScrapeMetal, ApexMix::RivalScrape * Grind, (Offset - 0.08f + 0.02f * Wander) * Doppler, &H);
		SetBlend(Car, Has(EApexSample::NitroLoop_Normal) ? ApexMix::SynthJet : 1.f, Has(EApexSample::SkidDry) ? 0.35f : 1.f, 1.f, Has(EApexSample::ScrapeMetal) ? ApexMix::SynthScrape : 1.f);
	}
}

// =============================================================================================
// Places
// =============================================================================================

void UApexSampleSubsystem::FindPlaces()
{
	AApexTrack* T = AApexTrack::Get(this);
	if (!T || !T->IsBuilt() || T->GetNumRoads() == 0)
	{
		return;
	}
	Track = T;
	LapLength = T->GetLapLength();
	const FApexTrackRoad& Road = T->GetRoad(0);
	float From = -1.f;
	float To = -1.f;
	for (const FApexTrackSample& S : Road.Samples)
	{
		if (S.bTunnel)
		{
			From = From < 0.f ? S.Distance : From;
			To = S.Distance;
		}
	}
	TunnelD = From >= 0.f ? FVector2D(From, To) : FVector2D::ZeroVector;
	const FApexTrackLayout* L = T->GetLayout();
	if (bHarbor && L)
	{
		// The dock road: from the container-yard fork, round the dock basin and under the crane, to where the yard rejoins.
		for (int32 i = 0; i < L->Points.Num() && i < Road.ControlDistances.Num(); ++i)
		{
			if (L->Points[i].Flags & EApexTrackFlag::ShortcutStart) { DocksD.X = Road.ControlDistances[i]; }
			if (L->Points[i].Flags & EApexTrackFlag::ShortcutEnd) { DocksD.Y = Road.ControlDistances[i]; }
		}
	}
	const AApexScenery* Scenery = T->GetScenery();
	AApexWorldLife* Life = AApexWorldLife::Find(this);
	if (!Scenery || (!Life && PlaceTimer < 8.f))
	{
		return;     // the scenery is built right after the road
	}
	const FApexWorldAnchors& Anchors = Scenery->GetAnchors();
	CrowdSpots.Reset();
	for (const FApexCrowdZone& Z : Anchors.Crowds)
	{
		CrowdSpots.Add(Z.Xform.GetLocation());
	}
	bHasSolarFarm = !bHarbor && Anchors.LandmarkHeight > 0.f;
	SolarFarm = Anchors.LandmarkLocation;
	SteamVents.Reset();
	if (Life)
	{
		// Only some vents get a plume (ApexWorldLife thins them out): take the ones that are drawn.
		TInlineComponentArray<USceneComponent*> Parts(Life);
		for (USceneComponent* C : Parts)
		{
			const FString Name = C->GetName();
			if (Name.StartsWith(TEXT("LifeHeli")) && C->GetAttachParent() == Life->GetRootComponent())
			{
				Heli = C;
			}
			const UInstancedStaticMeshComponent* Plumes = bHarbor && Name.StartsWith(TEXT("LifeSteam")) && !Name.StartsWith(TEXT("LifeSteamDebug")) ? Cast<UInstancedStaticMeshComponent>(C) : nullptr;
			for (int32 i = 0; Plumes && i < Plumes->GetInstanceCount(); ++i)
			{
				FTransform X;
				if (Plumes->GetInstanceTransform(i, X, true))
				{
					FVector P = X.GetLocation();
					P.Z -= 50.f * X.GetScale3D().Y;     // the quad's centre is half way up the plume
					if (SteamVents.Num() == 0 || FVector::DistSquared(SteamVents.Last(), P) > FMath::Square(80.f))
					{
						SteamVents.Add(P);
					}
				}
			}
		}
	}
	bPlacesFound = true;
	if (ApexAudio::IsVerbose())
	{
		float Nearest = 1.e9f;
		float NearestD = 0.f;
		for (const FApexTrackSample& S : Road.Samples)
		{
			const float D = (float)FVector::Dist2D(S.Location, SolarFarm);
			if (bHasSolarFarm && D < Nearest) { Nearest = D; NearestD = S.Distance; }
		}
		UE_LOG(LogApexAudio, Display, TEXT("ApexSamples: places: tunnel %.0f-%.0f m, docks %.0f-%.0f m, %d steam plumes, %d crowds, helicopter %s, solar farm %s"),
			TunnelD.X / 100.0, TunnelD.Y / 100.0, DocksD.X / 100.0, DocksD.Y / 100.0, SteamVents.Num(), CrowdSpots.Num(), Heli.IsValid() ? TEXT("yes") : TEXT("no"),
			bHasSolarFarm ? *FString::Printf(TEXT("%.0f m from the road at %.0f m"), Nearest / 100.f, NearestD / 100.f) : TEXT("no"));
	}
}

void UApexSampleSubsystem::UpdatePlaces(float Dt)
{
	if (!bPlacesFound)
	{
		PlaceTimer += Dt;
		if (FMath::Fmod(PlaceTimer, 0.5f) < Dt)
		{
			FindPlaces();
		}
		if (!bPlacesFound)
		{
			return;
		}
	}
	const UApexSfxSubsystem* Sfx = GetWorld()->GetSubsystem<UApexSfxSubsystem>();
	Duck = Sfx ? Sfx->GetDuck() : 0.f;
	const float Level = 1.f - ApexMix::PlaceDuck * Duck;

	if (UMaterialParameterCollectionInstance* I = WorldMPC ? GetWorld()->GetParameterCollectionInstance(WorldMPC) : nullptr)
	{
		float W = 0.f;
		Wet01 = I->GetScalarParameterValue(WetnessName, W) ? Ramp(W, 0.1f, 0.6f) : (bHarbor ? 1.f : 0.f);
	}
	else
	{
		Wet01 = bHarbor ? 1.f : 0.f;
	}

	const AApexVehicle* Player = GetPlayer();
	const FVector At = Player ? Player->GetActorLocation() : Ear;
	const AApexTrack* T = Track.Get();
	const float D = T ? T->GetDistanceAlongTrack(At) : 0.f;
	auto Inside = [D](const FVector2D& Span, float Edge)
	{
		// Crossfade over Edge, centred on both ends.
		return Span.Y > Span.X ? Ramp(D, (float)Span.X - 0.5f * Edge, (float)Span.X + 0.5f * Edge) * (1.f - Ramp(D, (float)Span.Y - 0.5f * Edge, (float)Span.Y + 0.5f * Edge)) : 0.f;
	};
	Tunnel01 = Inside(TunnelD, 4500.f);
	if (bHarbor)
	{
		const float Dock = Inside(DocksD, 24000.f) * (1.f - Tunnel01);
		Loop(L_City, EApexSample::AmbHarborCity, ApexMix::City * Level * (1.f - Tunnel01) * (1.f - 0.75f * Dock), 1.f);
		Loop(L_Tunnel, EApexSample::AmbHarborTunnel, ApexMix::Tunnel * Level * Tunnel01, 1.f);
		Loop(L_Docks, EApexSample::AmbHarborDocks, ApexMix::Docks * Level * Dock, 1.f);

		const float Rush = FMath::Clamp((float)EarVelocity.Size() / 6000.f, 0.f, 1.f);   // at speed the plumes come in a row
		// Two nearest steam plumes. A slot is handed on only when it has gone quiet.
		for (int32 k = 0; k < 2; ++k)
		{
			const int32 Slot = L_SteamA + k;
			int32 Nearest = INDEX_NONE;
			double Best = FMath::Square(ApexMix::SteamMax);
			for (int32 i = 0; i < SteamVents.Num(); ++i)
			{
				const double D2 = i != SteamIndex[1 - k] ? FVector::DistSquared(SteamVents[i], Ear) : Best;
				if (D2 < Best) { Best = D2; Nearest = i; }
			}
			const int32 Mine = SteamIndex[k];
			const double MineD2 = Mine != INDEX_NONE ? FVector::DistSquared(SteamVents[Mine], Ear) : 1.e18;
			if (Mine == INDEX_NONE || MineD2 > FMath::Square(ApexMix::SteamMax) || (Nearest != Mine && Best < 0.4 * MineD2))
			{
				Loop(Slot, EApexSample::Num, 0.f, 1.f);
				if (Mixer->IsLoopSilent(Slot)) { SteamIndex[k] = Nearest; }
				continue;
			}
			const FHeard H = Hear(SteamVents[Mine], ApexMix::SteamRef, ApexMix::SteamMax);
			Loop(Slot, EApexSample::Steam, ApexMix::SteamVent * Level * (1.f - 0.55f * Rush), 0.94f + 0.03f * (Mine % 5), &H);
		}
	}
	else
	{
		// The mirrors stand up to 330 m round the tower, the panels in the basin beyond; the road comes within 540 m of the tower.
		const float Solar = bHasSolarFarm ? 1.f - Ramp((float)FVector::Dist2D(At, SolarFarm), 56000.f, 85000.f) : 0.f;
		const float Gust = 0.85f + 0.15f * FMath::Sin((float)(Now - FMath::Floor(Now / 1000.0) * 1000.0) * 0.4f);
		Loop(L_Wind, EApexSample::AmbCanyonWind, ApexMix::Wind * Level * Gust * (1.f - 0.4f * Solar), 1.f);
		Loop(L_Solar, EApexSample::AmbSolarFarm, ApexMix::Solar * Level * Solar, 1.f);
		if (const USceneComponent* H = Heli.Get(); H && H->IsVisible())
		{
			const FHeard Heard = Hear(H->GetComponentLocation(), ApexMix::HeliRef, ApexMix::HeliMax);
			Loop(L_Heli, EApexSample::HelicopterFar, ApexMix::Helicopter * Level, 1.f, &Heard);
		}
		else
		{
			Loop(L_Heli, EApexSample::Num, 0.f, 1.f);
		}
	}

	// The nearest stand; louder while the grid waits and when the player comes home.
	int32 Near = INDEX_NONE;
	double Best = FMath::Square(ApexMix::CrowdMax);
	for (int32 i = 0; i < CrowdSpots.Num(); ++i)
	{
		const double D2 = FVector::DistSquared(CrowdSpots[i], Ear);
		if (D2 < Best) { Best = D2; Near = i; }
	}
	if (Near != INDEX_NONE)
	{
		const float Cheer = LastPhase == (uint8)EApexRacePhase::Racing ? 1.f : 1.35f;
		FHeard H = Hear(CrowdSpots[Near], ApexMix::CrowdRef, ApexMix::CrowdMax);
		H.LowPassHz = FMath::Max(H.LowPassHz, 6000.f);
		// Spread out rather than coming from one point.
		const float Mean = FMath::Sqrt(0.5f * (H.L * H.L + H.R * H.R));
		H.L = FMath::Lerp(H.L, Mean, 0.6f);
		H.R = FMath::Lerp(H.R, Mean, 0.6f);
		Loop(L_Crowd, EApexSample::AmbCrowd, ApexMix::Crowd * Level * Cheer * (1.f - Tunnel01), 1.f, &H);
	}
	else
	{
		Loop(L_Crowd, EApexSample::Num, 0.f, 1.f);
	}
}

// =============================================================================================
// Race state, test run, tick, logs
// =============================================================================================

void UApexSampleSubsystem::UpdateRace(float Dt)
{
	const AApexRaceGameState* GS = GetWorld()->GetGameState<AApexRaceGameState>();
	const AApexVehicle* Player = GetPlayer();
	if (!GS || !Player)
	{
		return;
	}
	LastPhase = (uint8)GS->Phase;
	if (const FApexRacerStanding* St = GS->GetPlayerStanding())
	{
		if (St->Lap > LastLap && !St->bFinished && St->Lap < GS->TotalLaps && GS->Phase == EApexRacePhase::Racing)
		{
			FPlay P;
			P.Sample = EApexSample::LapDone;
			P.Gain = ApexMix::LapGain;
			P.PitchSpread = 0.f;
			P.Priority = 88;
			PlayShot(P);
		}
		LastLap = St->Lap;
	}
	// The tank is full: the shockwave tier is ready (the HUD bar turns at the same value).
	const float Nitro = Player->GetNitroAmount();
	if (Nitro >= 0.999f && PrevNitro < 0.999f && GS->Phase == EApexRacePhase::Racing && !Player->IsWrecked() && Now - LastNitroReady > 4.0)
	{
		LastNitroReady = Now;
		FPlay P;
		P.Sample = EApexSample::NitroReady;
		P.Gain = ApexMix::ReadyGain;
		P.PitchSpread = 0.f;
		P.Priority = 72;
		PlayShot(P);
	}
	PrevNitro = Nitro;
}

bool UApexSampleSubsystem::PlayRaw(EApexSample S, float Seconds)
{
	if (!bBegan || S >= EApexSample::Num || !Has(S))
	{
		return false;
	}
	if (FApexSampleBank::IsLoop(S))
	{
		RawLoop = S;
		RawLoopTime = Seconds;
		++PlayCount[(int32)S];
		UE_LOG(LogApexAudio, Display, TEXT("ApexSamples: loop %s starts at %.3f s"), FApexSampleBank::Name(S), ApexAudio::CaptureNow());
		return true;
	}
	FPlay P;
	P.Sample = S;
	P.PitchSpread = 0.f;
	P.Priority = 99;
	return PlayShot(P) != INDEX_NONE;
}

bool UApexSampleSubsystem::UpdateTest(float Dt)
{
	constexpr int32 Slot = L_Audition;
	if (RawLoopTime > 0.f)
	{
		RawLoopTime -= Dt;
		const FApexSampleData* D = Bank->Find(RawLoop);
		const float G = RawLoopTime > 0.f && D ? (D->Channels == 2 ? 1.f : UE_INV_SQRT_2) : 0.f;
		Mixer->SetLoop(Slot, G > 0.f ? D : nullptr, G, G, 1.f);
	}
	if (TestIndex < 0)
	{
		return false;
	}
	const AApexRaceGameState* GS = GetWorld()->GetGameState<AApexRaceGameState>();
	if (Bank->IsBusy() || !GS || GS->Phase != EApexRacePhase::Racing)
	{
		return true;
	}
	TestTimer -= Dt;
	if (TestTimer <= 0.f && Mixer->IsLoopSilent(Slot))
	{
		// Sounds of the other track are not in memory.
		while (TestIndex < NumSamples && !Has((EApexSample)TestIndex))
		{
			UE_LOG(LogApexAudio, Display, TEXT("ApexSamples: test skips %s (not loaded for this track)"), GRows[TestIndex].Name);
			++TestIndex;
		}
		if (TestIndex >= NumSamples)
		{
			UE_LOG(LogApexAudio, Display, TEXT("ApexSamples: test done"));
			TestIndex = -1;
			return false;
		}
		const EApexSample S = (EApexSample)TestIndex++;
		PlayRaw(S, 1.2f);
		TestTimer = (GRows[(int32)S].bLoop ? 1.2f : Bank->Find(S)->Duration()) + 0.25f;
	}
	return true;
}

void UApexSampleSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!bBegan)
	{
		return;
	}
	UWorld* World = GetWorld();
	Now = FPlatformTime::Seconds();
	ON_SCOPE_EXIT
	{
		TickSeconds += FPlatformTime::Seconds() - Now;
		++NumTicks;
	};
	const float RealDt = FMath::Clamp((float)FApp::GetDeltaTime(), 0.0001f, 0.1f);
	Bank->Tick();

	const UApexGameInstance* GI = UApexGameInstance::Get(World);
	MasterVolume = GI ? GI->GetMasterVolume() : 1.f;
	Mixer->SetMasterGain(MasterVolume * FMath::Clamp(CVarSampleGain.GetValueOnGameThread(), 0.f, 4.f) * FApp::GetVolumeMultiplier());
	const bool bPaused = UGameplayStatics::IsGamePaused(World);
	Mixer->SetPaused(bPaused);
	Dilation = UGameplayStatics::GetGlobalTimeDilation(World);
	if (OwnedCars < 0 && GI)
	{
		OwnedCars = GI->GetNumOwnedCars();
	}
	LogStarts();

	if (ToggleEvery > 0.f && bRaceWorld && !bPaused && (ToggleTimer += RealDt) >= ToggleEvery)
	{
		ToggleTimer = 0.f;
		CVarSamples->Set(Enabled() ? 0 : 1, ECVF_SetByConsole);
	}
	const bool bEnabled = Enabled();
	if (bEnabled != bWasEnabled)
	{
		bWasEnabled = bEnabled;
		UE_LOG(LogApexAudio, Display, TEXT("ApexSamples: %s at %.3f s"), bEnabled ? TEXT("on") : TEXT("off (synthesized sounds)"), ApexAudio::CaptureNow());
	}
	const bool bTest = UpdateTest(RealDt);
	if (bPaused || !bRaceWorld)
	{
		NumHits = 0;
		return;     // the mixer holds the world's sounds; the menus only have one-shots
	}
	UpdateListener();
	if (!bEnabled || bTest)
	{
		NumHits = 0;
		if (!bTest) { SilenceLoops(); }
		return;
	}
	MoverTimer -= RealDt;
	if (MoverTimer <= 0.f)
	{
		MoverTimer = 0.5f;
		RefreshMovers();
	}
	ResolveHits();
	UpdateShots();
	UpdateRace(RealDt);
	UpdatePlaces(RealDt);      // before the cars: they need to know about the tunnel and the wet
	UpdatePlayer(RealDt);
	UpdateRivals(RealDt);
	UpdatePassBys(RealDt);
	PeakShots = FMath::Max(PeakShots, Mixer->GetActiveShots());
	PeakLoops = FMath::Max(PeakLoops, Mixer->GetActiveLoops());
}

void UApexSampleSubsystem::LogStarts()
{
	FApexSampleMixer::FStarted S;
	while (Mixer->PopStarted(S))
	{
		const FStartInfo& I = Starts[S.Tag & 255];
		MaxDelayMs = FMath::Max(MaxDelayMs, S.DelayMs);
		if (ApexAudio::IsVerbose() && I.Sample != EApexSample::Num)
		{
			const double At = S.CaptureFrame >= 0 ? S.CaptureFrame / 48000.0 : -1.0;
			UE_LOG(LogApexAudio, Display, TEXT("ApexSamples: play %s %s gain %.2f dist %.0f m event %.3f s start %.3f s (%+.1f ms, queue %.1f ms)"), FApexSampleBank::Name(I.Sample),
				I.bWorld ? TEXT("3D") : TEXT("2D"), I.Gain, I.Distance / 100.f, I.EventTime, At, At >= 0.0 && I.EventTime >= 0.0 ? (At - I.EventTime) * 1000.0 : 0.0, S.DelayMs);
		}
	}
}

FString UApexSampleSubsystem::Describe()
{
	if (!bBegan)
	{
		return TEXT("not running");
	}
	const FString Line = FString::Printf(TEXT("%s, one-shots %d/%d (peak %d) loops %d/%d (peak %d), started %d stolen %d culled %d dropped %u late %u pass-bys %d, longest wait %.1f ms, game thread %.3f ms a frame, wet %.2f tunnel %.2f"),
		Enabled() ? TEXT("on") : TEXT("off"), Mixer->GetActiveShots(), FApexSampleMixer::NumShots, PeakShots, Mixer->GetActiveLoops(), (int32)L_Num, PeakLoops,
		NumStarted, NumStolen, NumCulled, Mixer->GetDroppedCommands(), Mixer->GetLateStarts(), NumPassBys, MaxDelayMs, NumTicks > 0 ? TickSeconds * 1000.0 / NumTicks : 0.0, Wet01, Tunnel01);
	TickSeconds = 0.0;
	NumTicks = 0;
	PeakShots = 0;
	PeakLoops = 0;
	MaxDelayMs = 0.f;
	return Line;
}

void UApexSampleSubsystem::LogCounts() const
{
	if (!ApexAudio::IsVerbose())
	{
		return;
	}
	FString Played;
	FString Never;
	for (int32 i = 0; i < NumSamples; ++i)
	{
		if (PlayCount[i] > 0)
		{
			Played += FString::Printf(TEXT(" %s=%d"), GRows[i].Name, PlayCount[i]);
		}
		else
		{
			Never += FString::Printf(TEXT(" %s"), GRows[i].Name);
		}
	}
	UE_LOG(LogApexAudio, Display, TEXT("ApexSamples: played%s"), *Played);
	UE_LOG(LogApexAudio, Display, TEXT("ApexSamples: not played in this map%s"), *Never);
}
