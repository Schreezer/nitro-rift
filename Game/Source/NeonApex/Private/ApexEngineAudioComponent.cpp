#include "ApexEngineAudioComponent.h"
#include "ApexVehicle.h"
#include "ApexGameInstance.h"
#include "Components/BoxComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundAttenuation.h"
#include "GameFramework/Actor.h"

namespace
{
	// Fake 6-speed gearbox: upshift points as a fraction of top speed (gear 1->2 ... 5->6).
	constexpr float GUpShift[5] = { 0.14f, 0.29f, 0.45f, 0.62f, 0.80f };
	constexpr float GDownShiftHysteresis = 0.05f;
	constexpr float GSpeedOfSoundCms = 34300.f;
	constexpr int32 GControlBlock = 32;

	float NitroTierIntensity(EApexNitroTier Tier)
	{
		switch (Tier)
		{
		case EApexNitroTier::Normal:    return 0.75f;
		case EApexNitroTier::Perfect:   return 0.9f;
		case EApexNitroTier::Shockwave: return 1.0f;
		default:                        return 0.f;
		}
	}
}

UApexEngineAudioComponent::UApexEngineAudioComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PostPhysics;
	// Started explicitly once we know whether this is the player car (SetupFromSpec runs after BeginPlay).
	bAutoActivate = false;
	bAllowSpatialization = true;
}

void UApexEngineAudioComponent::BeginPlay()
{
	Super::BeginPlay();
	Vehicle = Cast<AApexVehicle>(GetOwner());

	// Defensive: if the vehicle forgot to attach us, follow the car so spatialization works.
	if (AActor* Owner = GetOwner())
	{
		USceneComponent* Root = Owner->GetRootComponent();
		if (Root && Root != this && !GetAttachParent())
		{
			AttachToComponent(Root, FAttachmentTransformRules::KeepRelativeTransform);
		}
	}
}

void UApexEngineAudioComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	Stop();
	bConfigured = false;
	Super::EndPlay(EndPlayReason);
}

void UApexEngineAudioComponent::ConfigureAndStart(bool bPlayer)
{
	if (bConfigured)
	{
		Stop();
	}

	// These must be set before Start(): USynthComponent copies them onto its internal UAudioComponent there.
	// UE-API-CHECK: confirm USynthComponent::Start() (re)applies bAllowSpatialization / AttenuationOverrides on restart.
	bAllowSpatialization = !bPlayer;
	bOverrideAttenuation = !bPlayer;
	if (!bPlayer)
	{
		FSoundAttenuationSettings& Att = AttenuationOverrides; // UE-API-CHECK: FSoundAttenuationSettings field names in 5.8
		Att.bAttenuate = true;
		Att.bSpatialize = true;
		Att.AttenuationShape = EAttenuationShape::Sphere;
		Att.AttenuationShapeExtents = FVector(AIInnerRadius, 0.f, 0.f);
		Att.FalloffDistance = AIFalloffDistance;
		Att.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
		Att.dBAttenuationAtMax = -55.f;
		Att.bAttenuateWithLPF = true;   // distant cars sound muffled
		Att.LPFRadiusMin = AIInnerRadius * 2.f;
		Att.LPFRadiusMax = AIInnerRadius + AIFalloffDistance;
	}

	bConfigured = true;
	bConfiguredAsPlayer = bPlayer;
	Start();
}

void UApexEngineAudioComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (!Vehicle)
	{
		Vehicle = Cast<AApexVehicle>(GetOwner());
		if (!Vehicle)
		{
			return;
		}
	}

	const bool bPlayer = Vehicle->IsPlayerCar();
	if (!bConfigured || bPlayer != bConfiguredAsPlayer)
	{
		ConfigureAndStart(bPlayer);
	}
	PushParams(FMath::Clamp(DeltaTime, 0.0001f, 0.1f));
}

void UApexEngineAudioComponent::PushParams(float DeltaTime)
{
	AApexVehicle* V = Vehicle;
	const bool bPlayer = bConfiguredAsPlayer;

	const float TopKmh = FMath::Max(V->GetTopSpeedKmh(), 50.f);
	const float SpeedKmh = FMath::Abs(V->GetForwardSpeedKmh());
	const float S = FMath::Clamp(SpeedKmh / TopKmh, 0.f, 1.3f);
	const float Throttle = FMath::Clamp(FMath::Abs(V->GetThrottle()), 0.f, 1.f);
	const bool bAirborne = V->IsAirborne();
	const bool bWrecked = V->IsWrecked();
	const EApexNitroTier Tier = V->GetNitroTier();
	const bool bGrounded = !bAirborne && V->GetNumWheelsOnGround() > 0;

	// --- gearbox ---
	while (Gear < 5 && S > GUpShift[Gear])
	{
		++Gear;
		if (Throttle > 0.3f && bGrounded && !bWrecked)
		{
			++ShiftCount; // audible upshift: throttle-cut dip + blow-off
		}
	}
	while (Gear > 0 && S < GUpShift[Gear - 1] - GDownShiftHysteresis)
	{
		--Gear;
	}
	const float Lo = Gear == 0 ? 0.f : GUpShift[Gear - 1];
	const float Hi = Gear == 5 ? 1.12f : GUpShift[Gear];
	const float R = FMath::Clamp((S - Lo) / FMath::Max(Hi - Lo, 0.01f), 0.f, 1.f);
	float RpmTarget = FMath::Lerp(Gear == 0 ? 0.2f : 0.42f, 1.f, R);
	RpmTarget *= 0.9f + 0.1f * Throttle;                   // off-throttle the note sags
	if (S < 0.03f)
	{
		RpmTarget = 0.17f + 0.55f * Throttle;              // revving at a standstill (countdown!)
	}

	// Free-revving in the air: the engine screams.
	AirRevBlend = FMath::FInterpTo(AirRevBlend, bAirborne ? 1.f : 0.f, DeltaTime, bAirborne ? 4.f : 10.f);
	RpmTarget = FMath::Lerp(RpmTarget, 0.5f + 0.48f * Throttle, AirRevBlend);

	// Respect the vehicle's own RPM signal a little (it may encode wheelspin, boost pads, etc.).
	RpmTarget = FMath::Lerp(RpmTarget, FMath::Clamp(V->GetEngineRPM01(), 0.f, 1.f), FMath::Clamp(VehicleRpmBlend, 0.f, 1.f));
	if (bWrecked)
	{
		RpmTarget = 0.12f;
	}

	// Exhaust crackle on a sharp lift at high revs.
	if (PrevThrottle > 0.7f && Throttle < 0.15f && RpmTarget > 0.5f && !bWrecked)
	{
		++LiftCount;
	}
	PrevThrottle = Throttle;

	// --- nitro / tires / wind ---
	const float NitroTarget = bWrecked ? 0.f : NitroTierIntensity(Tier);

	float SkidTarget = 0.f;
	if (bGrounded && !bWrecked && SpeedKmh > 20.f)
	{
		int32 NumSkidding = 0;
		for (int32 i = 0; i < 4; ++i)
		{
			NumSkidding += V->IsWheelSkidding(i) ? 1 : 0;
		}
		SkidTarget = NumSkidding / 4.f;
		if (V->IsDrifting())
		{
			SkidTarget = FMath::Max(SkidTarget, 0.55f + 0.45f * FMath::Clamp(FMath::Abs(V->GetDriftAngle()) / 35.f, 0.f, 1.f));
		}
		SkidTarget *= FMath::Clamp((SpeedKmh - 20.f) / 60.f, 0.f, 1.f);
	}

	const float WindTarget = bPlayer ? FMath::Clamp(S * S, 0.f, 1.3f) * (bAirborne ? 1.25f : 1.f) : 0.f;

	// --- level ---
	float Master = 1.f;
	if (const UApexGameInstance* GI = UApexGameInstance::Get(this))
	{
		Master = GI->GetMasterVolume();
	}
	float GainTarget = (bPlayer ? PlayerVolume : AIVolume) * Master;
	if (bWrecked)
	{
		GainTarget *= 0.25f;
	}
	// CONTRACT-REQUEST: AApexVehicle::IsPreviewMode() const. Until then, a body that is not simulating physics
	// is treated as the menu showroom preview (SetPreviewMode disables physics).
	const UBoxComponent* Body = V->GetBody();
	if (Body && !Body->IsSimulatingPhysics())
	{
		GainTarget *= PreviewVolumeScale;
	}

	// --- AI: distance cull + Doppler ---
	float PitchTarget = 1.f;
	if (!bPlayer)
	{
		APlayerCameraManager* PCM = CachedCameraManager.Get();
		if (!PCM)
		{
			PCM = UGameplayStatics::GetPlayerCameraManager(this, 0);
			CachedCameraManager = PCM;
		}
		if (PCM)
		{
			const float Dist = FVector::Dist(PCM->GetCameraLocation(), GetComponentLocation());
			if (Dist > AIInnerRadius + AIFalloffDistance * 1.05f)
			{
				GainTarget = 0.f; // silent: the audio thread skips all DSP
			}
			if (LastListenerDistance >= 0.f)
			{
				const float Closing = (LastListenerDistance - Dist) / DeltaTime; // + approaching
				SmoothedClosingSpeed = FMath::FInterpTo(SmoothedClosingSpeed, FMath::Clamp(Closing, -6000.f, 6000.f), DeltaTime, 8.f);
			}
			LastListenerDistance = Dist;
			const float Vc = SmoothedClosingSpeed * DopplerScale;
			PitchTarget = FMath::Clamp(GSpeedOfSoundCms / FMath::Max(GSpeedOfSoundCms - Vc, 1000.f), 0.75f, 1.35f);
		}
	}

	// Slow-mo (wreck) drags the whole engine down in pitch.
	const float Dilation = UGameplayStatics::GetGlobalTimeDilation(this);
	PitchTarget *= FMath::Lerp(0.55f, 1.f, FMath::Clamp(Dilation, 0.f, 1.f));

	AtRpm.store(FMath::Clamp(RpmTarget, 0.05f, 1.05f), std::memory_order_relaxed);
	AtThrottle.store(bWrecked ? 0.f : Throttle, std::memory_order_relaxed);
	AtNitro.store(NitroTarget, std::memory_order_relaxed);
	AtSkid.store(FMath::Clamp(SkidTarget, 0.f, 1.f), std::memory_order_relaxed);
	AtWind.store(WindTarget, std::memory_order_relaxed);
	AtGain.store(FMath::Max(GainTarget, 0.f), std::memory_order_relaxed);
	AtPitch.store(PitchTarget, std::memory_order_relaxed);
	AtShiftCount.store(ShiftCount, std::memory_order_relaxed);
	AtLiftCount.store(LiftCount, std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------------------------
// Audio thread
// ---------------------------------------------------------------------------------------------

bool UApexEngineAudioComponent::Init(int32& SampleRate)
{
	using namespace ApexDsp;
	NumChannels = 1;
	SR = (float)FMath::Max(SampleRate, 8000);

	KRpm = SmoothCoef(0.07f, SR);
	KThr = SmoothCoef(0.05f, SR);
	KNit = SmoothCoef(0.12f, SR);
	KSkid = SmoothCoef(0.06f, SR);
	KWind = SmoothCoef(0.25f, SR);
	KGain = SmoothCoef(0.05f, SR);
	KPitch = SmoothCoef(0.08f, SR);
	ShiftDecay = FMath::Exp(-1.f / (0.13f * SR));
	BovDecay = FMath::Exp(-1.f / (0.12f * SR));
	PopDecay = FMath::Exp(-1.f / (0.006f * SR));
	HissA = OnePoleCoef(2500.f, SR);
	WindA = OnePoleCoef(700.f, SR);
	PopA = OnePoleCoef(1800.f, SR);
	RoughA = OnePoleCoef(320.f, SR);
	Rng.Seed(0xC0FFEEu ^ (uint32)(UPTRINT)this);
	SquealSvf.Set(1100.f, 9.f, SR);
	return true;
}

int32 UApexEngineAudioComponent::OnGenerateAudio(float* OutAudio, int32 NumSamples)
{
	using namespace ApexDsp;

	const float TRpm = AtRpm.load(std::memory_order_relaxed);
	const float TThr = AtThrottle.load(std::memory_order_relaxed);
	const float TNit = AtNitro.load(std::memory_order_relaxed);
	const float TSkid = AtSkid.load(std::memory_order_relaxed);
	const float TWind = AtWind.load(std::memory_order_relaxed);
	const float TGain = AtGain.load(std::memory_order_relaxed);
	const float TPitch = AtPitch.load(std::memory_order_relaxed);
	const uint32 NewShift = AtShiftCount.load(std::memory_order_relaxed);
	const uint32 NewLift = AtLiftCount.load(std::memory_order_relaxed);

	// Fully silent (culled AI car, or muted): skip all DSP.
	if (TGain < 1e-4f && SGain < 1e-4f)
	{
		SGain = 0.f;
		SeenShiftCount = NewShift;
		SeenLiftCount = NewLift;
		FMemory::Memzero(OutAudio, sizeof(float) * NumSamples);
		return NumSamples;
	}

	if (NewShift != SeenShiftCount)
	{
		SeenShiftCount = NewShift;
		ShiftEnv = 1.f;
		BovEnv = TThr > 0.5f ? 1.f : 0.4f;
	}
	if (NewLift != SeenLiftCount)
	{
		SeenLiftCount = NewLift;
		PopsRemaining = 3 + (int32)(Rng.NextU32() % 4u);
		PopTimer = (0.02f + 0.05f * Rng.Unit()) * SR;
	}

	const float InvSR = 1.f / SR;
	int32 Index = 0;
	while (Index < NumSamples)
	{
		const int32 BlockEnd = FMath::Min(Index + GControlBlock, NumSamples);

		// --- control rate ---
		const float Load = FMath::Clamp(SThr * 0.85f + SNit * 0.35f, 0.f, 1.f) * (1.f - 0.8f * ShiftEnv);
		const float LpA = OnePoleCoef(380.f + 3600.f * Load + 1600.f * SRpm, SR);
		const float F0 = (36.f + 205.f * FMath::Pow(FMath::Max(SRpm, 0.01f), 1.08f)) * SPitch;
		const float Inc1 = F0 * InvSR;
		const float Inc2 = F0 * 1.0085f * InvSR;
		const float Inc3 = F0 * 0.5f * 0.997f * InvSR;
		const float IncSub = F0 * 0.5f * InvSR;
		const float IncAm = F0 * 0.25f * InvSR;
		const float IncTurbo = (2300.f + 2600.f * SRpm + 600.f * SNit) * SPitch * InvSR;
		const float Drive = 1.1f + 2.2f * Load;
		const float EngLevel = (0.45f + 0.55f * SThr) * 0.9f;
		const float WhineLevel = SNit * 0.10f + SThr * SRpm * 0.012f;
		const float HissLevel = SNit * 0.10f;

		// Tire squeal: resonant band of noise wandering around ~1.1 kHz, plus a faint jittery tone.
		SquealJitter += 0.02f * (Rng.Bipolar() - SquealJitter);
		const float SquealLfo = Sine(PhSquealLfo, 3.3f * GControlBlock * InvSR);
		const float SquealCenter = (1080.f + 220.f * SquealLfo + 160.f * SquealJitter) * SPitch;
		if (SSkid > 0.001f)
		{
			SquealSvf.Set(SquealCenter, 9.f, SR);
		}
		const float IncSquealTone = SquealCenter * 1.02f * InvSR;

		for (; Index < BlockEnd; ++Index)
		{
			// --- parameter smoothing ---
			SRpm += KRpm * (TRpm - SRpm);
			SThr += KThr * (TThr - SThr);
			SNit += KNit * (TNit - SNit);
			SSkid += KSkid * (TSkid - SSkid);
			SWind += KWind * (TWind - SWind);
			SGain += KGain * (TGain - SGain);
			SPitch += KPitch * (TPitch - SPitch);
			ShiftEnv *= ShiftDecay;
			BovEnv *= BovDecay;
			PopEnv *= PopDecay;

			const float Noise = Rng.Bipolar();

			// --- engine core ---
			const float S1 = Saw(PhSaw1, Inc1);
			const float S2 = Saw(PhSaw2, Inc2);
			const float S3 = Saw(PhSaw3, Inc3);
			const float Sub = Sine(PhSub, IncSub);
			const float Am = 1.f + 0.32f * Sine(PhAm, IncAm);  // cylinder "lope"
			float Eng = (0.42f * S1 + 0.34f * S2 + 0.30f * S3) * Am + 0.55f * Sub;
			RoughLp += RoughA * (Noise - RoughLp);
			Eng += RoughLp * (0.5f + Load) * 0.9f;
			Eng = SoftClip(Eng * Drive);
			EngLp1 += LpA * (Eng - EngLp1);
			EngLp2 += LpA * (EngLp1 - EngLp2);
			const float EngOut = EngLp2 * EngLevel * (1.f - 0.5f * ShiftEnv);

			// --- turbo whine, hiss, blow-off ---
			const float Whine = Sine(PhTurbo, IncTurbo) * WhineLevel;
			HissLp += HissA * (Noise - HissLp);
			const float HighNoise = Noise - HissLp;
			const float Hiss = HighNoise * (HissLevel + BovEnv * 0.22f);

			// --- tire squeal ---
			float Squeal = 0.f;
			if (SSkid > 0.001f)
			{
				Squeal = (SquealSvf.BandPass(Noise) * 0.9f + Sine(PhSquealTone, IncSquealTone) * 0.06f) * SSkid;
			}

			// --- wind rush (player only, WindTarget is 0 for AI) ---
			WindLp += WindA * (Noise - WindLp);
			const float WindOut = WindLp * SWind * 0.6f;

			// --- exhaust crackle pops ---
			if (PopsRemaining > 0)
			{
				PopTimer -= 1.f;
				if (PopTimer <= 0.f)
				{
					PopEnv = 1.f;
					--PopsRemaining;
					PopTimer = (0.04f + 0.09f * Rng.Unit()) * SR;
				}
			}
			PopLp += PopA * (Noise - PopLp);
			const float Pop = PopLp * PopEnv * 2.2f;

			const float Mix = EngOut + Whine + Hiss + Squeal + WindOut + Pop;
			OutAudio[Index] = SoftClip(Mix * SGain * 1.4f);
		}
	}
	return NumSamples;
}
