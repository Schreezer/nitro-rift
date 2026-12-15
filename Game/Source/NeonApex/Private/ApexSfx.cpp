#include "ApexSfx.h"
#include "ApexGameInstance.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Components/SceneComponent.h"
#include "Sound/SoundAttenuation.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"

// ---------------------------------------------------------------------------------------------
// Durations (seconds). The render code below fades each sound out over its last 15 ms.
// ---------------------------------------------------------------------------------------------

namespace
{
	constexpr float GSfxDurations[(int32)EApexSfx::MAX] =
	{
		0.09f,  // UIMove
		0.22f,  // UIConfirm
		0.13f,  // UIBack
		0.26f,  // CountBeep
		0.95f,  // CountGo
		0.45f,  // NearMiss
		0.80f,  // Takedown
		1.25f,  // Crash
		0.60f,  // NitroStart
		1.60f,  // Shockwave
		0.75f,  // PerfectNitro
		0.32f,  // Land
		0.60f,  // Whoosh
		1.30f,  // Finish
	};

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

	/** Attack/decay envelope: linear attack, exponential decay with time constant Tau. */
	FORCEINLINE float EnvAD(float T, float Attack, float Tau)
	{
		if (T < 0.f) { return 0.f; }
		if (T < Attack) { return T / Attack; }
		return FMath::Exp(-(T - Attack) / Tau);
	}

	FORCEINLINE float Bell(float U)
	{
		const float S = FMath::Sin(PI * FMath::Clamp(U, 0.f, 1.f));
		return S * S;
	}
}

float ApexSfx::GetDuration(EApexSfx Type)
{
	const int32 Index = (int32)Type;
	return (Index >= 0 && Index < (int32)EApexSfx::MAX) ? GSfxDurations[Index] : 0.5f;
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

// ---------------------------------------------------------------------------------------------
// UApexOneShotSynth
// ---------------------------------------------------------------------------------------------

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
	SampleRateF = (float)FMath::Max(SampleRate, 8000);
	InvSampleRate = 1.f / SampleRateF;
	Rng.Seed(0xA5A5F00Du ^ (uint32)(UPTRINT)this);
	return true;
}

void UApexOneShotSynth::Trigger(EApexSfx Type, float InGain, float InPitch)
{
	const double Now = FPlatformTime::Seconds();
	const float ClampedPitch = FMath::Clamp(InPitch, 0.25f, 3.99f);
	StartTime = Now;
	BusyUntil = Now + ApexSfx::GetDuration(Type) / ClampedPitch + 0.03;

	TriggerSeq = (TriggerSeq + 1) & 0xFFFFFFu;
	if (TriggerSeq == 0) { TriggerSeq = 1; }
	const uint64 GainQ = (uint64)FMath::Clamp(FMath::RoundToInt(FMath::Clamp(InGain, 0.f, 3.99f) / 4.f * 65535.f), 0, 65535);
	const uint64 PitchQ = (uint64)FMath::Clamp(FMath::RoundToInt(ClampedPitch / 4.f * 65535.f), 0, 65535);
	const uint64 Packed = ((uint64)TriggerSeq << 40) | ((uint64)((uint8)Type) << 32) | (GainQ << 16) | PitchQ;
	Pending.store(Packed, std::memory_order_release);
}

void UApexOneShotSynth::StartSound(uint32 TypeIndex, float InGain, float InPitch)
{
	if (TypeIndex >= (uint32)EApexSfx::MAX)
	{
		bPlaying = false;
		return;
	}
	CurType = (uint8)TypeIndex;
	CurGain = InGain;
	CurPitch = FMath::Max(InPitch, 0.25f);
	T = 0.f;
	Duration = GSfxDurations[TypeIndex] / CurPitch;
	for (float& P : Ph) { P = 0.f; }
	Lp1 = Lp2 = 0.f;
	Coef = 0.f;
	Crackle = 0.f;
	Svf.Reset();
	Svf2.Reset();
	ControlCounter = 0;
	bPlaying = true;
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
		StartSound(TypeIndex, NewGain, NewPitch);
	}

	if (!bPlaying)
	{
		FMemory::Memzero(OutAudio, sizeof(float) * NumSamples);
		return NumSamples;
	}

	for (int32 i = 0; i < NumSamples; ++i)
	{
		if (!bPlaying)
		{
			FMemory::Memzero(OutAudio + i, sizeof(float) * (NumSamples - i));
			break;
		}
		OutAudio[i] = RenderSample();
	}
	return NumSamples;
}

float UApexOneShotSynth::RenderSample()
{
	using namespace ApexDsp;

	if (T >= Duration)
	{
		bPlaying = false;
		return 0.f;
	}

	// Sounds are authored in "pitch 1" time; Pitch speeds them up and raises every frequency.
	const float P = CurPitch;
	const float Ts = T * P;                         // authored time
	const float U = Ts / GSfxDurations[CurType];    // 0..1 progress
	const float Isr = InvSampleRate * P;            // phase increment per authored Hz
	const bool bControl = (ControlCounter-- <= 0);
	if (bControl) { ControlCounter = 32; }

	float Out = 0.f;
	const float Noise = Rng.Bipolar();

	switch ((EApexSfx)CurType)
	{
	case EApexSfx::UIMove:
	{
		const float F = 880.f + 420.f * U;
		const float Tone = Sine(Ph[0], F * Isr) + 0.25f * Sine(Ph[1], 2.f * F * Isr);
		Out = Tone * EnvAD(Ts, 0.003f, 0.028f) * 0.45f;
		break;
	}
	case EApexSfx::UIConfirm:
	{
		const bool bSecond = Ts >= 0.075f;
		const float F = bSecond ? 1175.f : 784.f;
		const float T0 = bSecond ? 0.075f : 0.f;
		const float Tone = SoftClip(2.2f * Sine(Ph[0], F * Isr)) + 0.3f * Sine(Ph[1], 2.f * F * Isr);
		Out = Tone * EnvAD(Ts - T0, 0.003f, 0.06f) * 0.38f;
		break;
	}
	case EApexSfx::UIBack:
	{
		const float F = 640.f - 280.f * U;
		Out = SoftClip(1.6f * Sine(Ph[0], F * Isr)) * EnvAD(Ts, 0.003f, 0.045f) * 0.42f;
		break;
	}
	case EApexSfx::CountBeep:
	{
		const float F = 660.f;
		const float Tone = 0.7f * SoftClip(3.f * Sine(Ph[0], F * Isr)) + 0.3f * Sine(Ph[1], 2.f * F * Isr);
		const float Env = Ts < 0.004f ? Ts / 0.004f : (Ts < 0.16f ? 1.f : FMath::Exp(-(Ts - 0.16f) / 0.03f));
		Out = Tone * Env * 0.42f;
		break;
	}
	case EApexSfx::CountGo:
	{
		// Bright horn: G-major triad of saws through an opening low-pass, with vibrato.
		const float Vib = 1.f + 0.004f * Sine(Ph[3], 5.5f * Isr);
		const float Chord = (Saw(Ph[0], 392.f * Vib * Isr) + Saw(Ph[1], 493.9f * Vib * Isr) + Saw(Ph[2], 587.3f * Vib * Isr)) * (1.f / 3.f);
		if (bControl)
		{
			const float Cut = 700.f + 3200.f * FMath::Min(Ts / 0.08f, 1.f) - 1400.f * FMath::Max(0.f, (Ts - 0.6f) / 0.35f);
			Coef = OnePoleCoef(FMath::Max(Cut, 300.f) * P, SampleRateF);
		}
		Lp1 += Coef * (Chord - Lp1);
		Lp2 += Coef * (Lp1 - Lp2);
		const float Env = Ts < 0.012f ? Ts / 0.012f : (Ts < 0.62f ? 1.f : FMath::Exp(-(Ts - 0.62f) / 0.09f));
		Out = Lp2 * Env * 0.75f;
		break;
	}
	case EApexSfx::NearMiss:
	case EApexSfx::Whoosh:
	{
		const bool bNear = CurType == (uint8)EApexSfx::NearMiss;
		if (bControl)
		{
			const float Fc = bNear ? (500.f + 3200.f * Bell(U)) : (300.f + 1700.f * Bell(U));
			Svf.Set(Fc * P, bNear ? 1.6f : 1.2f, SampleRateF);
		}
		const float Peak = bNear ? 0.35f : 0.45f;
		const float Env = U < Peak ? FMath::Square(U / Peak) : FMath::Exp(-(U - Peak) * (bNear ? 7.f : 6.f));
		float S = Svf.BandPass(Noise) * 2.4f;
		if (bNear)
		{
			S += 0.14f * Sine(Ph[0], (1600.f - 1100.f * U) * Isr);
		}
		else
		{
			Lp1 += 0.02f * (Noise - Lp1);
			S += Lp1 * 1.5f;
		}
		Out = S * Env * 0.85f;
		break;
	}
	case EApexSfx::Takedown:
	{
		const float Thump = Sine(Ph[0], (42.f + 95.f * FMath::Exp(-Ts / 0.05f)) * Isr) * FMath::Exp(-Ts / 0.22f);
		if (bControl)
		{
			Coef = OnePoleCoef((600.f + 2600.f * FMath::Exp(-Ts / 0.12f)) * P, SampleRateF);
		}
		Lp1 += Coef * (Noise - Lp1);
		const float Crunch = Lp1 * FMath::Exp(-Ts / 0.10f) * 1.8f;
		const float Ring =
			Sine(Ph[1], 523.f * Isr) * FMath::Exp(-Ts / 0.32f) * 0.10f +
			Sine(Ph[2], 1307.f * Isr) * FMath::Exp(-Ts / 0.22f) * 0.07f +
			Sine(Ph[3], 2011.f * Isr) * FMath::Exp(-Ts / 0.15f) * 0.06f;
		Out = SoftClip((Thump + Crunch + Ring) * 1.5f) * 0.9f;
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
		if (Rng.Unit() < 0.004f * FMath::Exp(-Ts / 0.5f))
		{
			Crackle = 1.f;
		}
		Crackle *= 0.995f;
		const float Bits = Svf2.BandPass(Noise * Crackle) * 1.6f;
		Out = SoftClip((Thump + Body + Bits) * 1.4f) * 0.95f;
		break;
	}
	case EApexSfx::NitroStart:
	{
		if (bControl)
		{
			const float Fc = 250.f + 5200.f * FMath::Pow(FMath::Min(U / 0.6f, 1.f), 0.8f);
			Svf.Set(Fc * P, 0.9f, SampleRateF);
		}
		const float Env = U < 0.25f ? U / 0.25f : FMath::Exp(-(U - 0.25f) * 5.f);
		const float Rush = Svf.LowPass(Noise) * 1.3f;
		const float Fwoom = Sine(Ph[0], (110.f + 420.f * U) * Isr) * 0.35f;
		Out = (Rush + Fwoom) * Env * 0.8f;
		break;
	}
	case EApexSfx::Shockwave:
	{
		const float Boom = SoftClip(2.2f * Sine(Ph[0], (27.f + 60.f * FMath::Exp(-Ts / 0.22f)) * Isr)) * FMath::Exp(-Ts / 0.75f) * 0.9f;
		const float Crack = Noise * FMath::Exp(-Ts / 0.012f) * 0.9f;
		if (bControl)
		{
			Coef = OnePoleCoef(380.f * P, SampleRateF);
		}
		Lp1 += Coef * (Noise - Lp1);
		const float Rumble = Lp1 * FMath::Exp(-Ts / 0.6f) * 2.2f;
		const float Zap = Sine(Ph[1], (2600.f * FMath::Exp(-Ts / 0.12f) + 180.f) * Isr) * 0.12f * FMath::Exp(-Ts / 0.35f);
		Out = SoftClip((Boom + Crack + Rumble + Zap) * 1.2f);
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
		const float Thump = Sine(Ph[0], (52.f + 55.f * FMath::Exp(-Ts / 0.035f)) * Isr) * FMath::Exp(-Ts / 0.12f);
		if (bControl)
		{
			Coef = OnePoleCoef(900.f * P, SampleRateF);
		}
		Lp1 += Coef * (Noise - Lp1);
		Out = SoftClip((Thump + Lp1 * FMath::Exp(-Ts / 0.05f) * 1.6f) * 1.3f);
		break;
	}
	case EApexSfx::Finish:
	{
		static constexpr float Notes[4] = { 523.25f, 659.25f, 783.99f, 1046.5f };
		const int32 Note = FMath::Min(3, (int32)(Ts / 0.11f));
		const float Local = Ts - Note * 0.11f;
		const float F = Notes[Note];
		const float Tone = 0.6f * SoftClip(2.f * Sine(Ph[0], F * Isr)) + 0.25f * Saw(Ph[1], F * 1.002f * Isr) + 0.15f * Sine(Ph[2], 2.f * F * Isr);
		Out = Tone * EnvAD(Local, 0.005f, Note == 3 ? 0.35f : 0.06f) * 0.4f;
		break;
	}
	default:
		break;
	}

	// De-click fade at the end.
	const float Remaining = Duration - T;
	if (Remaining < 0.015f)
	{
		Out *= FMath::Max(Remaining / 0.015f, 0.f);
	}

	T += InvSampleRate;
	return FMath::Clamp(Out * CurGain, -1.f, 1.f);
}

// ---------------------------------------------------------------------------------------------
// UApexSfxSubsystem
// ---------------------------------------------------------------------------------------------

bool UApexSfxSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UApexSfxSubsystem::Deinitialize()
{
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
	return Owner;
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
	return Oldest; // steal the oldest sound
}

void UApexSfxSubsystem::PlaySfx(EApexSfx Type, const FVector& Location, float Volume, bool bSpatial)
{
	const int32 Index = (int32)Type;
	if (Index < 0 || Index >= (int32)EApexSfx::MAX)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	// The same sound twice within 35 ms just sounds like a louder click: skip it.
	if (Now - LastPlayTime[Index] < 0.035)
	{
		return;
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
	Voice->Trigger(Type, Volume, Pitch);
}
