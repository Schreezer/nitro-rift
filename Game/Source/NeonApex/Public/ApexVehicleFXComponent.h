// NEON APEX - per-vehicle visual + feedback FX (system 2: FX & audio).
//
// Reads only the owning AApexVehicle's public state API and drives:
//   - camera (player only): FOV 90 -> 110 with speed, +12 nitro kick, procedural noise shake (speed rumble,
//     nitro shake, trauma), spring "kicks" (landing thump, takedown punch), slow FOV punches, steering lean,
//     and a nitro pull-in along the arm. All camera offsets are applied as *deltas* on the camera's relative
//     transform (on the spring-arm socket) and on top of whatever FOV the vehicle sets, so the vehicle's own
//     camera modes are never overwritten;
//   - post-process (player only) on the vehicle camera: motion blur by speed, chromatic aberration and
//     vignette on nitro, bloom burst on Shockwave, desaturate punch on wreck, plus the optional
//     M_Apex_SpeedPP blendable (SpeedAmount / NitroAmount);
//   - lights: headlight spot(s), tail light + brake glow bars, accent underglow pulsing with nitro;
//   - particles via UApexParticlePool: nitro flame cones + embers, tire smoke, sparks (hits, scrapes,
//     hard landings), shockwave rings, debris, landing dust, speed streaks; and skid marks;
//   - exhaust nitro at every car.json exhaust tip (placeholder cars: two rear points): a layered flame per tip
//     (blue-white core cone inside a violet-blue plume, flickering), shock diamonds in the Perfect / Shockwave
//     tiers, lift-off pops with sparks, a tip light (player) and an optional heat-shimmer quad;
//   - brake disc heat (imported cars): glows the discs orange after hard braking, then cools;
//   - speed sensation (round 4): tiered nitro FOV kick (Normal / Perfect / Shockwave), low-frequency road-seam
//     thumps at top speed (springy, so motion blur does not smear the car), a camera-parented speed tunnel
//     (SM_VFX_SpeedTunnel) faded in by top speed and nitro, a SM_VFX_NitroCone jet sheath per exhaust in the tier
//     colour, SM_VFX_ShockwaveRing bursts on nitro ignition / Perfect / Shockwave / big landings, taillight light
//     trails at speed (additive M_Apex_SpeedFXAdd tubes; AI cars at night), and continuous wall-scrape sparks;
//   - one-shot sounds via ApexSfx for every score event, nitro ignition, landings, crashes.
// AI cars get lights and (cheaper, distance-culled) particles only.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "ApexTypes.h"
#include "ApexSfx.h"
#include "ApexCarGround.h"
#include "ApexVehicleFXComponent.generated.h"

class AApexVehicle;
class UApexParticlePool;
class UCameraComponent;
class USpringArmComponent;
class USpotLightComponent;
class UPointLightComponent;
class UStaticMeshComponent;
class UStaticMesh;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UPrimitiveComponent;
class APlayerCameraManager;
struct FHitResult;
struct FApexCarImport;

/** Per-frame snapshot of the owning vehicle's state (internal to UApexVehicleFXComponent). */
struct FApexFXFrame
{
	FVector Location = FVector::ZeroVector;
	FVector Velocity = FVector::ZeroVector;
	FVector Fwd = FVector::ForwardVector;
	FVector Right = FVector::RightVector;
	FVector Up = FVector::UpVector;
	FTransform ActorXf = FTransform::Identity;
	FTransform LeanXf = FTransform::Identity;   // vehicle body shell (LeanRoot) relative to the actor: lean + ride lift
	float SpeedKmh = 0.f;
	float SpeedCms = 0.f;
	float ForwardKmh = 0.f;
	float SpeedFrac = 0.f;
	float Throttle = 0.f;
	float Steering = 0.f;
	float NitroAmount = 0.f;
	float GroundZ = -1.0e9f;
	float ListenerDistance = 0.f;
	EApexNitroTier Tier = EApexNitroTier::Off;
	bool bAirborne = false;
	bool bWrecked = false;
	bool bGhosted = false;
	bool bDrifting = false;
	bool bBurning = false;
	bool bPreview = false;
	bool bNear = true;
};

UCLASS(ClassGroup = (Apex), meta = (BlueprintSpawnableComponent))
class NEONAPEX_API UApexVehicleFXComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UApexVehicleFXComponent();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	// ---- Optional hooks for other systems (additions; not required by the contract) ----

	/** Add camera trauma 0..1 (shake grows with trauma^2). Player car only. */
	UFUNCTION(BlueprintCallable, Category = "Apex|FX")
	void AddCameraTrauma(float Amount);

	/** Slow, springy FOV punch in degrees (negative = zoom in). Player car only. */
	UFUNCTION(BlueprintCallable, Category = "Apex|FX")
	void AddFovPunch(float Degrees);

	/** Spark burst at a world location. Strength01 scales count and speed. */
	void SpawnSparks(const FVector& Location, const FVector& Normal, float Strength01);

	// ---- Camera tuning ----
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float SpeedFovAdd = 18.f;
	/** Nitro FOV kick per tier (degrees on top of the speed FOV). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float NitroFovKick = 10.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float NitroFovKickPerfect = 14.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float NitroFovKickShockwave = 18.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float SpeedRumbleCm = 1.1f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float NitroShakeCm = 1.8f;
	/** Road-seam thumps above ~80% of top speed: spring kicks (cm/s impulse) a few times a second. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float SeamThumpImpulse = 70.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float TraumaShakeCm = 13.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float TraumaRollDeg = 3.5f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float TraumaDecayPerSec = 1.5f;
	/** Fraction of the arm length the camera pulls in toward the car at full nitro. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float NitroPullInFraction = 0.08f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float SteerLeanDeg = 1.6f;

	// ---- Post-process tuning ----
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|PostProcess") float BloomBaseline = 0.8f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|PostProcess") float BloomBurstAdd = 6.f;

	// ---- Lights (candelas) ----
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float HeadlightCandela = 3200.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float HeadlightRadius = 5000.f;
	/** Player only, diffuse only: lights the sills, tyres and anything next to the car. The road's glow is the ground decal. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float UnderglowCandela = 7.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float UnderglowRadius = 260.f;
	/** Ground decal: underglow rim and tail-light streak strength (emissive, night). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float GroundGlow = 1.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float GroundTailIdle = 0.35f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float GroundTailBrake = 1.5f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float TailIdleCandela = 2.5f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float TailBrakeCandela = 14.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float TailIdleGlow = 6.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float TailBrakeGlow = 50.f;

	// ---- Particles ----
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float SmokeRatePerWheel = 30.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float FlameEmberRate = 55.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float StreakRate = 70.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float SkidMarkLife = 9.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float SkidMarkWidth = 26.f;
	/** Taillight light trails: seconds a trail segment lives (player / AI). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float TrailLife = 0.1f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float AITrailLife = 0.3f;
	/** Speed tunnel strength at full nitro (MI_W_vfx__VFX_SpeedLines "Strength"). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float TunnelStrength = 1.3f;
	/** AI cars farther than this from the active camera skip continuous particle emission. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float AIDetailDistance = 9000.f;
	/** AI one-shot sounds farther than this are not played. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Audio") float AIAudibleDistance = 8000.f;

private:
	UFUNCTION() void HandleScoreEvent(EApexScoreEvent Event, float Value);
	UFUNCTION() void HandleWrecked(AActor* ByWhom);
	UFUNCTION() void HandleRespawned();
	UFUNCTION() void HandleBodyHit(UPrimitiveComponent* HitComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit);

	void Build();
	void Teardown();
	void GatherFrameState(float Dt);
	void UpdateLights(float Dt);
	void UpdateFlames(float Dt);
	void UpdateJets(float Dt);
	void UpdateGround(float Dt);
	void UpdateExhaustPops(float Dt);
	void UpdateExhaustLightAndShimmer(float Dt);
	void UpdateBrakeHeat(float Dt);
	void SpawnExhaustPop(int32 Exhaust);
	void SetupExhausts();
	void UpdateTires(float Dt);
	void UpdateStreaks(float Dt);
	void UpdateCamera(float Dt);
	void UpdatePostProcess(float Dt);
	void UpdateSpeedTunnel(float Dt);
	void UpdateSheaths(float Dt);
	void UpdateRings(float Dt);
	void UpdateTrails(float Dt);
	void UpdateScrape(float Dt);
	/** SM_VFX_ShockwaveRing burst on the car: bVertical = a disc behind the car facing back, else flat on the ground. */
	void SpawnMeshRing(bool bVertical, float RadiusFrom, float RadiusTo, float Life, const FLinearColor& Tint, float Strength);

	void OnLanded(float AirTime);
	void OnNitroTierChanged(EApexNitroTier OldTier, EApexNitroTier NewTier);
	void TriggerShockwaveFX();
	void TriggerPerfectFX();
	void TriggerTakedownFX(float Strength);
	void TriggerWreckFX();
	void SpawnFlameBurst(int32 Count, float SpeedScale);
	void SpawnDebris(int32 Count, const FVector& Origin, float Speed);
	void SpawnRing(UApexParticlePool* Pool, int32 Segments, float Speed, float Thickness, float HeightOffset, float Life);
	void PlaySfx(EApexSfx Type, float Volume);

	/** Unlit, shadowless, collision-free mesh part on Parent (default: the actor root). */
	UStaticMeshComponent* MakeMeshPart(UStaticMesh* Mesh, UMaterialInterface* Material, FName Name, USceneComponent* Parent = nullptr);
	FLinearColor GetFlameColor(EApexNitroTier Tier, bool bCore) const;
	void SetFlameTierColors(UMaterialInstanceDynamic* Outer, UMaterialInstanceDynamic* Core, EApexNitroTier Tier) const;
	FVector ExhaustWorld(int32 Index) const;
	FVector ExhaustDirWorld(int32 Index) const;

	// ---- cached references ----
	UPROPERTY(Transient) TObjectPtr<AApexVehicle> Vehicle;
	UPROPERTY(Transient) TObjectPtr<UCameraComponent> Camera;
	UPROPERTY(Transient) TObjectPtr<USpringArmComponent> SpringArm;
	TWeakObjectPtr<APlayerCameraManager> CachedCameraManager;

	// ---- pools ----
	UPROPERTY(Transient) TObjectPtr<UApexParticlePool> FlamePool;
	UPROPERTY(Transient) TObjectPtr<UApexParticlePool> SmokePool;
	UPROPERTY(Transient) TObjectPtr<UApexParticlePool> SparkPool;
	UPROPERTY(Transient) TObjectPtr<UApexParticlePool> DebrisPool;
	UPROPERTY(Transient) TObjectPtr<UApexParticlePool> StreakPool;
	UPROPERTY(Transient) TObjectPtr<UApexParticlePool> SkidPool;
	UPROPERTY(Transient) TObjectPtr<UApexParticlePool> TrailPool;

	// ---- speed-sensation meshes (assets-src vfx group) ----
	UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> SpeedTunnel;           // player: parented to the camera
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> TunnelMID;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> NitroSheaths;  // SM_VFX_NitroCone per exhaust
	UPROPERTY(Transient) TArray<int32> SheathExhaust;                            // exhaust index of each sheath
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> SheathOuterMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> SheathCoreMID;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> RingMeshes;    // pooled SM_VFX_ShockwaveRing
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInstanceDynamic>> RingMIDs;

	// ---- lights / meshes ----
	UPROPERTY(Transient) TArray<TObjectPtr<USpotLightComponent>> Headlights;
	UPROPERTY(Transient) TObjectPtr<UPointLightComponent> Underglow;
	UPROPERTY(Transient) TObjectPtr<UPointLightComponent> TailLight;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> BrakeBars;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> FlameCones;   // outer plume per exhaust
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> FlameCores;   // blue-white core per exhaust (player)
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> ShockDiamonds; // DiamondsPerExhaust per exhaust
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> PlasmaHalos;   // plasma: nozzle glow disc per exhaust (reads end-on)
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> PlasmaHaloMID;
	/** Nitro jet per exhaust (M_Apex_NitroJet): an axis-aligned card turned to the camera + a flare on the pipe mouth. */
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> JetCards;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> JetFlares;
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInstanceDynamic>> JetMIDs;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> JetFlareMID;
	UPROPERTY(Transient) TArray<int32> JetExhaust;
	UPROPERTY(Transient) FApexCarGroundDecal GroundDecal;
	UPROPERTY(Transient) TObjectPtr<UPointLightComponent> ExhaustLight;          // player: flame / pop flicker
	UPROPERTY(Transient) TObjectPtr<UPointLightComponent> ReverseLight;          // player: white glow when reversing
	UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> HeatShimmer;           // player, if a refraction material exists
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> AuxLenses;     // car.json aux_lights glow discs (night)
	UPROPERTY(Transient) TObjectPtr<USpotLightComponent> AuxSpot;                // player: one roof-pod driving light (night)
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> AuxLensMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> DiamondMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> ShimmerMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> BrakeMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> FlameMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> FlameCoreMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> SpeedPPMID;

	// ---- build info ----
	bool bBuilt = false;
	bool bBuiltAsPlayer = false;
	bool bTouchedPostProcess = false;
	FName BuiltSpecId;
	FVector BuiltExtent = FVector::ZeroVector;
	FLinearColor BuiltPaint = FLinearColor::Black;
	FLinearColor Accent = FLinearColor(0.f, 0.9f, 1.f);
	float HalfL = 230.f, HalfW = 100.f, HalfH = 57.f, BottomZ = -57.f;
	static constexpr int32 MaxExhausts = 8;
	FVector ExhaustLocal[MaxExhausts];
	FVector ExhaustDirLocal[MaxExhausts];
	FQuat ExhaustRotLocal[MaxExhausts];   // cone +Z along the exhaust direction
	float ExhaustRadius[MaxExhausts];
	int32 NumExhausts = 0;
	int32 DiamondsPerExhaust = 0;
	FVector ExhaustCentroid = FVector::ZeroVector;
	FVector ExhaustAvgDir = FVector(-1.f, 0.f, 0.f);
	const FApexCarImport* BuiltImport = nullptr;
	bool bEmissiveAuthored = false;
	bool bFlameAuthored = false;
	/** Plasma-thruster nitro (FApexCarImport::bPlasmaNitro): a tight cyan jet with confinement rings, no pops. */
	bool bPlasma = false;
	FLinearColor PlasmaTint = FLinearColor(0.01f, 0.8f, 1.f);

	// ---- per-frame snapshot of vehicle state ----
	FApexFXFrame F;

	// ---- transitions ----
	bool bWasAirborne = false;
	bool bWasWrecked = false;
	float MaxAirTime = 0.f;
	EApexNitroTier PrevTier = EApexNitroTier::Off;
	EApexNitroTier LastFlameTier = EApexNitroTier::Off;
	bool bConesVisible = false;
	bool bDiamondsVisible = false;
	float PrevForwardKmh = 0.f;

	// ---- effect state ----
	bool bJets = false;           // M_Apex_NitroJet is there: jets replace the cone / diamond / sheath meshes
	bool bJetsVisible = false;
	EApexNitroTier LastJetTier = EApexNitroTier::Off;
	float JetIgnite = 0.f;        // 0 -> 1 as the jet lights, back to 0 as it dies
	float JetTierBlend = 1.f;     // eased TierBoost
	float LastJetIgnite = -1.f;
	FVector GroundUnderCar = FVector::ZeroVector;
	FVector GroundUnderNormal = FVector::UpVector;
	float GroundHeight = 0.f;
	float Time = 0.f;
	float NitroBlend = 0.f;       // 0..1.6 eased nitro intensity (camera / PP)
	float ShockFlash = 0.f;       // 1 -> 0 after a Shockwave
	float PerfectFlash = 0.f;     // 1 -> 0 after a Perfect nitro
	float BloomBurst = 0.f;
	float WreckDesat = 0.f;
	float BrakeLevel = 0.f;
	float LastBrakeGlow = -1.f;
	float LastTailIntensity = -1.f;
	float LastUnderglowIntensity = -1.f;
	bool bUnderglowTinted = false;
	float LastHeadlightIntensity = -1.f;
	float HeadDip = 1.f, HeadDipTarget = 1.f, NextDipCheck = 0.f;   // beams dipped behind another car
	float LastSpeedPP = -1.f;
	float LastNitroPP = -1.f;
	float SparkBudget = 40.f;
	double LastShockwaveFXTime = -100.0;
	double LastPerfectFXTime = -100.0;
	double LastWreckFXTime = -100.0;
	double LastCrashSfxTime = -100.0;
	double LastSlipstreamSfxTime = -100.0;

	// camera
	float Trauma = 0.f;
	float FovAdd = 0.f;
	float FovPunch = 0.f;
	float FovPunchVel = 0.f;
	float FovBase = 90.f;
	float LastWrittenFov = -1.f;
	bool bHaveFovBase = false;
	FVector KickOffset = FVector::ZeroVector;
	FVector KickVel = FVector::ZeroVector;
	FVector CamBaseLoc = FVector::ZeroVector;
	FRotator CamBaseRot = FRotator::ZeroRotator;
	FVector LastCamLoc = FVector::ZeroVector;
	FRotator LastCamRot = FRotator::ZeroRotator;
	bool bHaveCamBase = false;
	float SteerLean = 0.f;

	// emitters
	float SmokeAccum[4] = { 0.f, 0.f, 0.f, 0.f };
	float FlameAccum = 0.f;
	float StreakAccum = 0.f;
	bool bSkidActive[4] = { false, false, false, false };
	FVector SkidLast[4] = { FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector };
	int32 FlameExhaustToggle = 0;

	// exhaust pops / tip light / shimmer / brake heat
	float PrevThrottle = 0.f;
	int32 PopsRemaining = 0;
	float NextPopTime = 0.f;
	float PopFlash = 0.f;
	float LastExhaustLightI = -1.f;
	float LastReverseI = -1.f;
	float LastShimmer = -1.f;
	float DiscHeat[2] = { 0.f, 0.f };
	float PipeHeat = 0.f;

	// speed sensation
	struct FRingFX
	{
		float Age = 0.f;
		float Life = 0.f;
		float R0 = 0.f;
		float R1 = 0.f;
		float Strength = 0.f;
		float LastFade = -1.f;
		bool bVertical = false;
		bool bActive = false;
	};
	TArray<FRingFX> Rings;
	int32 NextRing = 0;
	bool bTunnelVisible = false;
	float LastTunnelFade = -1.f;
	EApexNitroTier LastTunnelTier = EApexNitroTier::Off;
	float TunnelBlend = 0.f;
	bool bSheathsVisible = false;
	EApexNitroTier LastSheathTier = EApexNitroTier::Off;
	bool bNightTrackFX = true;
	bool bNightCity = false;          // racing on a night track (not the showroom)
	bool bSpeedFXMaterial = false;    // M_Apex_SpeedFXAdd exists (additive soft streaks / trails)
	int32 NumTrails = 0;
	FVector TrailLocal[2] = { FVector::ZeroVector, FVector::ZeroVector };
	FVector TrailLast[2] = { FVector::ZeroVector, FVector::ZeroVector };
	bool bTrailActive = false;
	float NextSeamThump = 0.f;
	float ScrapeTimer = 0.f;
	float ScrapeStrength = 0.f;
	float ScrapeAccum = 0.f;
	FVector ScrapeLocal = FVector::ZeroVector;   // contact point in actor space
	FVector ScrapeNormalLocal = FVector::ZeroVector;

	FRandomStream Rand;
};
