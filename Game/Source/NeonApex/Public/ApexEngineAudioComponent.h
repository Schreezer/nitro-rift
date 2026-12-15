// NEON APEX - procedural engine synth (system 2: FX & audio).
//
// A USynthComponent that renders an arcade engine on the audio thread:
//   two detuned band-limited saws + an octave-down saw + a sub sine, with a "lope" AM,
//   fake 6-speed gearbox (rpm dips on upshift, throttle-cut dip, blow-off hiss),
//   load-dependent saturation and 2-pole low-pass, turbo whine + hiss on nitro,
//   resonant filtered-noise tire squeal, throttle-lift exhaust crackles and (player only) wind rush.
// The game thread reads the owning AApexVehicle every tick and pushes targets through atomics; the audio
// thread smooths them per sample. No allocation and no UObject access on the audio thread.
// Player car: 2D. AI cars: spatialized with an attenuation override set in code, distance-culled and Doppler-shifted.
#pragma once

#include "CoreMinimal.h"
#include "Components/SynthComponent.h"
#include "ApexSfx.h"
#include <atomic>
#include "ApexEngineAudioComponent.generated.h"

class AApexVehicle;
class APlayerCameraManager;

UCLASS(ClassGroup = (Apex), meta = (BlueprintSpawnableComponent))
class NEONAPEX_API UApexEngineAudioComponent : public USynthComponent
{
	GENERATED_BODY()

public:
	UApexEngineAudioComponent(const FObjectInitializer& ObjectInitializer);

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Current fake gear, 1..6 (for HUD or debugging). */
	UFUNCTION(BlueprintCallable, Category = "Apex|Engine")
	int32 GetGear() const { return Gear + 1; }

	/** Linear output level for the player car (2D). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	float PlayerVolume = 0.6f;

	/** Linear output level for AI cars before attenuation. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	float AIVolume = 1.0f;

	/** Level used when the car is not simulating physics (menu showroom preview). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	float PreviewVolumeScale = 0.35f;

	/** AI attenuation: full volume inside this radius (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	float AIInnerRadius = 500.f;

	/** AI attenuation: silent beyond InnerRadius + FalloffDistance (cm). Also the cull distance. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	float AIFalloffDistance = 6500.f;

	/** Exaggeration of the AI Doppler pitch shift (1 = physical). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	float DopplerScale = 1.6f;

	/** How much of AApexVehicle::GetEngineRPM01() is blended into the gearbox model (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|Engine")
	float VehicleRpmBlend = 0.2f;

protected:
	// UE-API-CHECK: USynthComponent virtuals in 5.8 are `bool Init(int32& SampleRate)` and `int32 OnGenerateAudio(float*, int32)`; NumChannels is a protected member.
	virtual bool Init(int32& SampleRate) override;
	virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override;

private:
	void ConfigureAndStart(bool bPlayer);
	void PushParams(float DeltaTime);

	UPROPERTY(Transient) TObjectPtr<AApexVehicle> Vehicle;
	TWeakObjectPtr<APlayerCameraManager> CachedCameraManager;

	// --- game thread state ---
	bool bConfigured = false;
	bool bConfiguredAsPlayer = false;
	int32 Gear = 0;                 // 0..5
	float PrevThrottle = 0.f;
	float AirRevBlend = 0.f;
	float LastListenerDistance = -1.f;
	float SmoothedClosingSpeed = 0.f;
	uint32 ShiftCount = 0;
	uint32 LiftCount = 0;

	// --- game -> audio (atomics, relaxed: each value is independent) ---
	std::atomic<float> AtRpm{ 0.15f };
	std::atomic<float> AtThrottle{ 0.f };
	std::atomic<float> AtNitro{ 0.f };
	std::atomic<float> AtSkid{ 0.f };
	std::atomic<float> AtWind{ 0.f };
	std::atomic<float> AtGain{ 0.f };
	std::atomic<float> AtPitch{ 1.f };
	std::atomic<uint32> AtShiftCount{ 0 };
	std::atomic<uint32> AtLiftCount{ 0 };

	// --- audio thread state ---
	float SR = 48000.f;
	float KRpm = 0.f, KThr = 0.f, KNit = 0.f, KSkid = 0.f, KWind = 0.f, KGain = 0.f, KPitch = 0.f;
	float ShiftDecay = 0.f, BovDecay = 0.f, PopDecay = 0.f;
	float HissA = 0.f, WindA = 0.f, PopA = 0.f, RoughA = 0.f;
	float SRpm = 0.15f, SThr = 0.f, SNit = 0.f, SSkid = 0.f, SWind = 0.f, SGain = 0.f, SPitch = 1.f; // smoothed
	float PhSaw1 = 0.f, PhSaw2 = 0.31f, PhSaw3 = 0.67f, PhSub = 0.f, PhAm = 0.f, PhTurbo = 0.f, PhSquealTone = 0.f, PhSquealLfo = 0.f;
	float EngLp1 = 0.f, EngLp2 = 0.f, RoughLp = 0.f, HissLp = 0.f, WindLp = 0.f, PopLp = 0.f;
	float ShiftEnv = 0.f, BovEnv = 0.f, PopEnv = 0.f, SquealJitter = 0.f;
	int32 PopsRemaining = 0;
	float PopTimer = 0.f;
	uint32 SeenShiftCount = 0;
	uint32 SeenLiftCount = 0;
	ApexDsp::FSvf SquealSvf;
	ApexDsp::FRng Rng;
};
