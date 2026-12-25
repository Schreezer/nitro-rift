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
//   - particles via UApexParticlePool: tyre smoke (cards lit from baked light sides, M_Apex_SmokeCard), hair-thin sparks and contact
//     flashes (M_Apex_Spark), torn panels, glass grains, landing dust, a few speed motes; skid marks and roof gouges;
//   - nitro: one ray-marched flame per group of exhaust tips (M_Apex_NitroJet), white needles with shock cells at the pipes, then a
//     sheet that tears off and gutters; longer, wider and hotter through the tiers; its light on bumper and road, orange lift-off
//     pops, a tip light (player), a heat-shimmer quad;
//   - shockwave: a front that bends the picture and lifts spray or dust off the road (SM_FX_ShockWall), gone in 0.36 s;
//   - wrecks: the body is swapped for its crushed twin (SM_Wreck_<Car>, scraped by M_Apex_CarDamage), the bumper and a front wheel
//     come off and roll away, engine smoke, sparks and gouges wherever a corner of the roof drags;
//   - respawn: a band of light sweeps over the car itself (M_Apex_CarSweep);
//   - brake disc heat (imported cars): glows the discs orange after hard braking, then cools;
//   - speed sensation (round 4): tiered nitro FOV kick (Normal / Perfect / Shockwave), low-frequency road-seam
//     thumps at top speed (springy, so motion blur does not smear the car), a few pale motes passing at the frame
//     edge, a SM_VFX_NitroCone jet sheath per exhaust in the tier colour (fallback only), taillight light trails at speed (additive M_Apex_SpeedFXAdd tubes; AI cars at night), and continuous wall-scrape sparks;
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

	/**
	 * Shader warm-up behind the intro orbit (player car): true draws one of every effect this car can show, at zero
	 * brightness, so the pipelines are compiled before the race; false puts everything away. Two or three drawn frames are
	 * enough. The car has to be in front of the camera. Safe to call before the FX are built and more than once.
	 */
	void WarmUpEffects(bool bOn);
	bool IsWarmingUp() const { return bWarmUp; }

	/** Spark burst at a world location. Strength01 scales count and speed. */
	void SpawnSparks(const FVector& Location, const FVector& Normal, float Strength01);

	// ---- Camera tuning ----
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float SpeedFovAdd = 15.f;
	/** Nitro FOV kick per tier (degrees on top of the speed FOV). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float NitroFovKick = 8.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float NitroFovKickPerfect = 11.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float NitroFovKickShockwave = 14.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float SpeedRumbleCm = 1.1f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float NitroShakeCm = 1.8f;
	/** Road-seam thumps above ~80% of top speed: spring kicks (cm/s impulse) a few times a second. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float SeamThumpImpulse = 70.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float TraumaShakeCm = 13.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float TraumaRollDeg = 3.5f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float TraumaDecayPerSec = 1.5f;
	/** Share of the FOV widening that is taken back by moving in: the view opens up, the car keeps most of its size. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float FovDolly = 0.5f;
	/** Fraction of the arm length the camera pulls in toward the car at full nitro. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float NitroPullInFraction = 0.03f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float SteerLeanDeg = 1.3f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Camera") float DriftLeanDeg = 3.2f;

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
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float GroundTailIdle = 0.3f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float GroundTailBrake = 0.85f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float TailIdleCandela = 2.5f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float TailBrakeCandela = 14.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float TailIdleGlow = 6.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Lights") float TailBrakeGlow = 50.f;

	// ---- Particles ----
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float SmokeRatePerWheel = 34.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float FlameEmberRate = 55.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float StreakRate = 15.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float SkidMarkLife = 9.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float SkidMarkWidth = 26.f;
	/** Taillight light trails: seconds a trail segment lives (player / AI). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float TrailLife = 0.1f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Apex|FX|Particles") float AITrailLife = 0.3f;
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
	void UpdateSheaths(float Dt);
	void UpdateShock(float Dt);
	void UpdateTrails(float Dt);
	void UpdateScrape(float Dt);
	/** Shock front running out over the road from the car. Strength 1 = Shockwave. Spray: how much dust or water it lifts. */
	void FireShock(float RadiusTo, float Life, float Strength, float Spray);
	/** One spark. Heat 1 = white, 0 = dull red. */
	void EmitSpark(const FVector& Loc, const FVector& Vel, float Life, float Heat, float Size = 0.45f, float Gain = 1.f);
	/** Hot flash where metal strikes, Size cm across. */
	void EmitFlash(const FVector& Loc, float Size, float Gain = 1.f);
	/** Height and slope of the road under P, for things that bounce. False when there is none near. */
	bool RoadPlane(const FVector& P, float& OutZ, FVector2f& OutSlope) const;
	// wrecks and respawns
	void FindBodyParts();
	void ShowWreck(bool bOn);
	void ThrowPart(int32 Slot, UStaticMesh* Mesh, const FTransform& From, const FVector& Vel, const FVector& SpinDeg, float Radius, bool bWheel);
	void UpdateThrown(float Dt);
	void UpdateWreckTrail(float Dt);
	void SetOverlay(UMaterialInterface* Material, bool bWheels);
	void StartSweep();
	void UpdateSweep(float Dt);

	void OnLanded(float AirTime);
	void OnNitroTierChanged(EApexNitroTier OldTier, EApexNitroTier NewTier);
	void TriggerShockwaveFX();
	void TriggerPerfectFX();
	void TriggerTakedownFX(float Strength);
	void TriggerWreckFX();
	void SpawnFlameBurst(int32 Count, float SpeedScale);
	/** One smoke / dust card, Size0 -> Size1 cm across. Alpha is its peak opacity. Sheet >= 0: a piece of the tyre-smoke sheet, laid
	 *  next to the piece with the number before it (their billows run on from one to the other). */
	void SpawnPuff(const FVector& Loc, const FVector& Vel, float Life, float Size0, float Size1, const FLinearColor& Color, float Rise, float Drag, float FadeIn = 0.1f, int32 Sheet = -1);
	void SetupSmokeLight(UMaterialInstanceDynamic* MID);
	void UpdateSmokeView();
	void UpdateSparkView();
	/** Where the lens really is this frame: on the frame of a respawn or a teleport the camera manager is still at the old place. */
	bool GetLens(FVector& OutEye, FRotator& OutRot, float& OutFov, FVector& OutVel);
	/** Night: the street lamp or sign that lights the smoke round the car now. */
	void SampleStreetLight(float Dt);
	/** Civilian cars that slide along the road as wrecks near the player: sparks, dust. */
	void UpdateCivilWrecks(float Dt);
	void SpawnGouge(const FVector& From, const FVector& To, const FVector& Normal, float Width);
	FVector DragLocal = FVector::ZeroVector, DragLast = FVector::ZeroVector;      // the corner the car last touched the road with (its space), the end of its gouge
	bool bDragLine = false;
	/** Dust thrown up where something hits or drags on the road. Tan off the tarmac, grey on it. */
	FLinearColor DustTint(const FVector& At) const;
	void TickWarmUp();
	void SpawnDebris(int32 Count, const FVector& Origin, float Speed);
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
	UPROPERTY(Transient) TArray<TObjectPtr<UApexParticlePool>> PanelPools;       // one per torn panel mesh
	UPROPERTY(Transient) TObjectPtr<UApexParticlePool> GlassPool;
	UPROPERTY(Transient) TObjectPtr<UApexParticlePool> StreakPool;
	UPROPERTY(Transient) TObjectPtr<UApexParticlePool> SkidPool;
	UPROPERTY(Transient) TObjectPtr<UApexParticlePool> TrailPool;

	// ---- speed-sensation meshes (assets-src vfx group) ----
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> NitroSheaths;  // SM_VFX_NitroCone per exhaust
	UPROPERTY(Transient) TArray<int32> SheathExhaust;                            // exhaust index of each sheath
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> SheathOuterMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> SheathCoreMID;
	UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> ShockWall;             // SM_FX_ShockWall
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> ShockMID;

	// ---- wreck and respawn ----
	UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> BodyPart;              // the vehicle's body mesh component
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> WheelParts;    // the vehicle's wheel meshes, wheel order
	UPROPERTY(Transient) TObjectPtr<UStaticMesh> IntactMesh;
	UPROPERTY(Transient) TObjectPtr<UStaticMesh> WreckMesh;
	UPROPERTY(Transient) TObjectPtr<UStaticMesh> BumperMesh;
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> IntactMaterials;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> DamageMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> PieceDamageMID;    // for the parts that came off
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> SweepMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> PanelMID;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> ThrownParts;   // 0 bumper, 1 wheel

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
	/** Nitro: one flame per group of pipes that sit side by side (JetGroups), never one per pipe: the box its volume lives in
	 *  (M_Apex_NitroJet) + the glow it throws back on the bumper (M_Apex_FXGlow). */
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> JetCards;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> JetFlares;
	UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> JetRoad;               // player, night: the jets' light on the asphalt
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> JetRoadMID;
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInstanceDynamic>> JetMIDs;
	TArray<FVector2f, TInlineAllocator<4>> JetShape;   // length and pipe radius last given to each jet's material
	struct FJetGroup
	{
		FVector Mouth = FVector::ZeroVector, Dir = FVector(-1.f, 0.f, 0.f), Row = FVector::RightVector;   // actor space; Row: along the pipes
		float Radius = 5.f, HalfSpan = 0.f, Pitch = 10.f;
		int32 Pipes = 1;
		bool bStack = false, bSide = false;    // pipes on the deck / out of the flanks: the wind bends the flame back
	};
	TArray<FJetGroup, TInlineAllocator<4>> JetGroups;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> JetFlareMID;
	UPROPERTY(Transient) FApexCarGroundDecal GroundDecal;
	UPROPERTY(Transient) TObjectPtr<UPointLightComponent> ExhaustLight;          // player: flame / pop flicker
	UPROPERTY(Transient) TObjectPtr<UPointLightComponent> ReverseLight;          // player: white glow when reversing
	UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> HeatShimmer;           // player, if a refraction material exists
	FTransform ShimmerHome = FTransform::Identity;                               // its place behind the pipes (TickWarmUp moves it)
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
	float JetReach = 205.f;       // eased length of the tier's jet, cm (5 cm pipe)
	float JetSplitFor = -1.f;
	int32 JetSteps = 0;           // march steps set on the jets, by distance
	float JetGirth = 1.f;         // eased width of the tier's jet
	float JetKick = 0.f;          // 1 when the jet lights or changes tier, fades
	float LastJetIgnite = -1.f;
	float JetPop = 0.f;           // 1 -> 0: an orange lick out of the pipes after lifting off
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
	float HeadDip = 1.f, HeadDipTarget = 1.f, NextDipCheck = 0.f, BeamReach = 3400.f, BeamReachTarget = 3400.f, BeamFlicker = 1.f;   // beams dipped behind another car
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
	float SprayAccum = 0.f;
	float StreakAccum = 0.f;
	bool bSkidActive[4] = { false, false, false, false };
	FVector SkidLast[4] = { FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector };
	int32 FlameExhaustToggle = 0;

	// exhaust pops / tip light / shimmer / brake heat
	float ThrottleHeld = -10.f;   // when the throttle was last well open
	int32 PopsRemaining = 0;
	float NextPopTime = 0.f;
	float PopFlash = 0.f;
	float LastExhaustLightI = -1.f;
	float LastReverseI = -1.f;
	float LastShimmer = -1.f;
	float DiscHeat[2] = { 0.f, 0.f };
	float PipeHeat = 0.f;

	// speed sensation
	float ShockAge = 0.f, ShockLife = 0.f, ShockRadius = 0.f, ShockStrength = 0.f;    // ShockLife 0 = none
	FQuat ShockRot = FQuat::Identity;
	struct FThrown
	{
		FVector Pos = FVector::ZeroVector, Vel = FVector::ZeroVector, Spin = FVector::ZeroVector;    // Spin: rad/s about world axes
		FQuat Rot = FQuat::Identity;
		float Radius = 30.f, Age = -1.f, Ground = -1.0e9f, NextTrace = 0.f;                          // Age < 0 = not in use
		bool bWheel = false, bSparked = false;
	};
	FThrown Thrown[2];
	TWeakObjectPtr<USceneComponent> LostWheelNode;
	bool bWreckShown = false;
	bool bDamageOn = false;
	float SweepAge = -1.f;            // < 0 = no sweep
	float GhostRim = 0.f;
	float WreckSmoke = 0.f;           // s of engine smoke left
	float WreckSmokeAccum = 0.f, DragAccum = 0.f, DragFlash = 0.f;
	bool bGouge[8] = {};
	FVector GougeLast[8];
	float RoadDragTime = 0.f;         // s since a corner of the body last touched the road, counted down
	bool bSheathsVisible = false;
	EApexNitroTier LastSheathTier = EApexNitroTier::Off;
	bool bSmokeLit = false;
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

	// smoke cards
	FVector SmokeKeyDir = FVector::UpVector;     // towards the light the smoke is lit by
	int32 SmokeVariant = 0;
	int32 SmokeSheet[4] = { 0, 0, 0, 0 };        // next piece of each tyre's sheet
	float DriftTime = 0.f;                       // s of tyre-smoking slide so far, runs back twice as fast
	TArray<TWeakObjectPtr<UPointLightComponent>> StreetLights;
	float NextStreetSample = 0.f;
	FLinearColor StreetKey = FLinearColor(0.3f, 0.29f, 0.3f), StreetKeyGoal = FLinearColor(0.3f, 0.29f, 0.3f);
	FVector StreetDir = FVector::UpVector, StreetDirGoal = FVector::UpVector;
	bool bOffRoad = false;
	TWeakObjectPtr<class AApexTrack> Track;
	float NextSurfaceCheck = 0.f;
	FVector LastLocation = FVector::ZeroVector;
	bool bJumped = false;                        // the car was put somewhere else this frame
	struct FCivilWreck
	{
		TWeakObjectPtr<class AApexTrafficCar> Car;
		FVector Ground = FVector::ZeroVector, Normal = FVector::UpVector;
		float Accum = 0.f, Dust = 0.f, Smoke = 0.f, NextTrace = 0.f;
		FVector Last = FVector::ZeroVector;
		bool bGround = false, bLine = false;
	};
	TArray<FCivilWreck, TInlineAllocator<4>> CivilWrecks;
	float NextWreckScan = 0.f;
	bool bSmokeCards = false;
	bool bSparkCards = false;

	bool bWarmUp = false;
	int32 PPWarmFrames = 0;

	FRandomStream Rand;
};
