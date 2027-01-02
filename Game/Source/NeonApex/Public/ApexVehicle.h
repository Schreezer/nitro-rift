// NEON APEX — the player / rival car (system 1: vehicle).
//
// Arcade physics on a simulated UBoxComponent: 4 raycast wheels (spring + damper), speed-preserving lateral
// grip, a drive curve tuned from FApexCarSpec::Accel0To100 / TopSpeedKmh, speed-scaled downforce, yaw assist,
// held-angle drifting, tiered nitro (normal / perfect / shockwave), air control + stunt detection, takedowns,
// wrecks with slow-mo, ghosted respawns, near misses and slipstream.
//
// Wheel order everywhere: 0 = front-left, 1 = front-right, 2 = rear-left, 3 = rear-right.
// Contract: docs/ARCHITECTURE.md section 1.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "CollisionQueryParams.h"
#include "ApexTypes.h"
#include "ApexStuntLanding.h"
#include "ApexVehicle.generated.h"

class UBoxComponent;
class USceneComponent;
class UStaticMeshComponent;
class UPrimitiveComponent;
class USpringArmComponent;
class UCameraComponent;
class UStaticMesh;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UPhysicalMaterial;
class UApexVehicleFXComponent;
class UApexEngineAudioComponent;
class AApexTrack;
struct FApexCarImport;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FApexScoreEventSignature, EApexScoreEvent, Event, float, Value);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FApexWreckedSignature, AActor*, ByWhom);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FApexRespawnedSignature);
/** Somebody we took out: a rival (a takedown) or a civilian car (a smash: it costs speed and pays little). */
DECLARE_MULTICAST_DELEGATE_TwoParams(FApexVictimSignature, AActor* /*Victim*/, bool /*bRival*/);

/** Camera presets cycled by CycleCamera(). */
UENUM(BlueprintType)
enum class EApexCameraPreset : uint8
{
	ChaseNear,
	ChaseFar,
	Hood,
};

/** Who is turning the wheel: each has its own steering response (UpdateSteering). */
enum class EApexSteerFeel : uint8
{
	Ai,      // AI drivers and autopilots: the original ramp
	Keys,    // on/off input: a fast ramp that slows down with speed
	Stick,   // analog: follows the thumb, light filter
};

/** Per-wheel simulation + visual state (plain data, not reflected). */
struct FApexWheelState
{
	FVector AttachLocal = FVector::ZeroVector;   // suspension top, body-local
	bool bFront = false;
	bool bLeft = false;
	bool bGrounded = false;
	bool bSkidding = false;
	float Compression = 0.f;                     // cm, 0..SuspTravel(+bump)
	float HitDistance = 0.f;                     // cm from attach point along -Up
	FVector ContactPoint = FVector::ZeroVector;  // world
	FVector ContactNormal = FVector::UpVector;   // world
	float VisualZ = 0.f;                         // body-local wheel centre Z (smoothed)
	float SpinDeg = 0.f;
	float SteerDeg = 0.f;
	float Radius = 36.f;                         // tyre radius, cm (per wheel: imported cars can be staggered)
	float RestZ = -7.f;                          // body-local wheel centre Z at rest
};

/** Cached neighbour (other racer or traffic car) for near miss, slipstream, shockwave and ghost checks. */
struct FApexProximityEntry
{
	TWeakObjectPtr<AActor> Actor;
	bool bIsVehicle = false;
	bool bSeen = false;
	bool bHasPrev = false;
	FVector PrevLocation = FVector::ZeroVector;
	FVector Velocity = FVector::ZeroVector;      // cm/s (finite-differenced for kinematic traffic)
	float PrevLongitudinal = 0.f;
	float NearMissCooldownUntil = 0.f;
	float TouchedUntil = 0.f;
};

/** One recent takedown victim, so repeated hit callbacks don't double-count. */
struct FApexRecentVictim
{
	TWeakObjectPtr<AActor> Actor;
	float Time = -100.f;
};

/** What went wrong and right since the last reset of the counters: test runs and tuning. */
struct FApexDriveStats
{
	int32 Wrecks = 0, Resets = 0, Rightings = 0, WallHits = 0, HardWallHits = 0, Snags = 0, NearMisses = 0, Takedowns = 0, Smashes = 0, Bumps = 0, Drifts = 0;
	float DriftTime = 0.f, NitroTime = 0.f, DownTime = 0.f, OffTime = 0.f, NitroGained = 0.f, DraftTime = 0.f, WallSpeedLost = 0.f;
};

UCLASS()
class NEONAPEX_API AApexVehicle : public APawn
{
	GENERATED_BODY()

public:
	AApexVehicle();

	// ------------------------------------------------------------------ setup
	/** Builds physics tuning, the placeholder (or imported) body and the camera for this spec. Safe to call again. */
	void SetupFromSpec(const FApexCarSpec& Spec, const FLinearColor& Paint, bool bIsPlayerCar);

	/** Menu turntable: disables physics, input, wreck / respawn logic and the vehicle camera. */
	void SetPreviewMode(bool b);
	bool IsPreviewMode() const { return bPreviewMode; }
	/** Optional slow yaw spin while in preview mode (deg/s, 0 = the menu rotates the actor itself). */
	void SetPreviewSpin(float DegPerSec) { PreviewSpinDegPerSec = DegPerSec; }

	// ------------------------------------------------------------------ inputs (-1..1 or 0..1, set every frame)
	void SetThrottle(float V);
	void SetSteering(float V);
	void SetBrake(float V);
	void SetHandbrake(bool b);
	void SetNitroHeld(bool b);
	void SetAirRoll(float V);

	void RequestRespawn();
	void Wreck(AActor* InstigatorActor);
	using AActor::TeleportTo;
	void TeleportTo(const FTransform& T, bool bKeepSpeed = false);
	void AddNitro(float Amount01);                     // pickups, rewards
	void ApplyBoostPad(float ExtraSpeedKmh, float Seconds);
	void AddAirSpin(const FVector& AngularVelDeg);     // world-space ramp spin; projected about the long axis
	bool UsesLegacyAirControl() const;                 // baseline air-rotation comparison switch
	void SetInputEnabled(bool b);                      // false during countdown/finish (AI uses too)
	bool IsInputEnabled() const { return bInputEnabled; }
	/** Velocity this frame before the physics step: what a hit callback should judge by (GetVelocity is already the bounce). */
	FVector GetVelocityBeforeHit() const { return PreHitVelocity; }
	/** A rival swinging its door at somebody on purpose: only then can a side hit wreck the player. */
	void SetSlamming(bool b) { bSlamming = b; }
	float LastWreckTime = -100.f;   // world seconds
	/** Knocked off balance by a racer a moment ago: the next hit from anybody takes it out more easily. 0..1, fades. */
	float GetStagger() const { return FMath::Clamp(StaggerTime / 5.f, 0.f, 1.f); }
	/** The racer who last took this car out (null after it got its own back, or if it was a wall). */
	AApexVehicle* GetGrudge() const { return Grudge.Get(); }
	void SettleGrudge() { Grudge.Reset(); }
	/** On its roof or side, being turned back on to its wheels, or off the road. */
	bool IsInTrouble() const { return bWrecked || bRighting || DownTime > 0.1f || OffTrackTimer > 0.f; }
	FApexDriveStats Stats;
	void SetGhosted(bool b);

	/** Cycle chase near -> chase far -> hood. */
	void CycleCamera();

	/** Test runs: pin the steering response instead of finding out what the player is holding. */
	void ForceSteerFeel(EApexSteerFeel Feel) { SteerFeel = Feel; bSteerFeelForced = true; }
	EApexSteerFeel GetSteerFeel() const { return SteerFeel; }

	/** Rubber-banding hook for the AI (clamped 0.8..1.2). Multiplies top speed and drive. 1 = spec. */
	void SetTopSpeedMultiplier(float Mult);

	// ------------------------------------------------------------------ state
	float GetSpeedKmh() const;
	float GetForwardSpeedKmh() const;
	float GetTopSpeedKmh() const;
	float GetNitroAmount() const { return NitroAmount; }
	EApexNitroTier GetNitroTier() const { return NitroTier; }
	bool IsPerfectWindowOpen() const;
	/** At the offline finish, score any remaining eligible chain before the scorer closes. */
	void BankFinishDrift() { EndDrift(!bWrecked); FlushDriftChain(!bWrecked); }
	bool IsDrifting() const { return bDrifting; }
	/** Absolute slip angle in degrees while drifting, 0 otherwise. */
	float GetDriftAngle() const { return bDrifting ? FMath::Abs(SlipAngleDeg) : 0.f; }
	/** Live drift chain score (finished segments in the chain + the current drift). */
	float GetDriftChainScore() const { return DriftChainScore + DriftSegmentScore * DriftChainMultiplier(); }
	bool IsAirborne() const { return bIsAirborne; }
	float GetAirTime() const { return bIsAirborne ? (UsesLegacyAirControl() ? AirTime : HangTime) : 0.f; }
	bool IsWrecked() const { return bWrecked; }
	bool IsGhosted() const { return bGhosted; }
	float GetEngineRPM01() const { return EngineRPM01; }
	/** World time of the last touch of a wall (scraping refreshes it). */
	float GetLastWallTouchTime() const { return LastWallTouchTime; }
	/** Raw throttle input (also while input is disabled, so the race can detect a perfect start). */
	float GetThrottle() const { return ThrottleInput; }
	/** Smoothed steering actually applied, -1..1. */
	float GetSteering() const { return SteerSmoothed; }
	int32 GetNumWheelsOnGround() const { return NumWheelsOnGround; }
	bool IsWheelSkidding(int32 i) const;
	FVector GetWheelContactPoint(int32 i) const;
	const FApexCarSpec& GetSpec() const { return Spec; }
	bool IsPlayerCar() const { return bIsPlayer; }
	bool IsSpecApplied() const { return bSpecApplied; }
	FLinearColor GetPaint() const { return Paint; }
	UCameraComponent* GetCamera() const { return Camera; }
	USpringArmComponent* GetSpringArm() const { return SpringArm; }
	UBoxComponent* GetBody() const { return Body; }

	// Extra read-only state for FX / HUD / AI (additions beyond the contract; all optional to use).
	float GetBrake() const { return bInputEnabled ? BrakeInput : 0.f; }
	/** Yaw rate (rad/s) that full steering commands at the current speed (AI uses this to map curvature to steer). */
	float GetMaxYawRateRad() const;
	bool IsHandbrakeOn() const { return bInputEnabled && bHandbrakeInput; }
	bool IsSlipstreaming() const { return bSlipstreaming; }
	bool IsBoostPadActive() const { return BoostPadTimer > 0.f; }
	/** Downward speed (cm/s) of the most recent landing; FX can scale its landing thump by it. */
	float GetLastLandingSpeed() const { return LastLandingSpeed; }
	/** World time of the most recent landing (seconds). */
	float GetLastLandingTime() const { return LastLandingTime; }
	EApexCameraPreset GetCameraPreset() const { return CameraPreset; }
	/** Spring arm length of the current preset before FX pull-in; FX should scale from this, not accumulate. */
	float GetBaseArmLength() const { return BaseArmLength; }
	UApexVehicleFXComponent* GetFX() const { return FX; }
	UApexEngineAudioComponent* GetEngineAudio() const { return EngineAudio; }
	USceneComponent* GetVisualRoot() const { return VisualRoot; }
	/** Body shell root (child of VisualRoot): carries the visual pitch/roll lean and, on imported cars, the ride-height lift. */
	USceneComponent* GetLeanRoot() const { return LeanRoot; }
	/** Turning wheels: spin speed, slip ratio and the spinning-rim art per wheel (ApexWheelMotion.h). */
	class UApexWheelMotionComponent* GetWheelMotion() const { return WheelMotion; }
	/** Wheel as drawn: steer angle (deg) and height of its centre over the rest position (cm). */
	TTuple<float, float> GetWheelPose(int32 i) const { return MakeTuple(Wheels[i].SteerDeg, Wheels[i].VisualZ - Wheels[i].RestZ); }
	/** Drawn wheel centre, actor space. */
	FVector GetWheelHubLocal(int32 i) const { return FVector(Wheels[i].AttachLocal.X, Wheels[i].AttachLocal.Y, Wheels[i].VisualZ); }
	/** Places the wheels and the body shell on the road for this frame. The FX component calls it after physics (its own
	 *  tick is TG_PostPhysics), so what is drawn matches the pose that is drawn, not last frame's. */
	void UpdateStance(float DeltaSeconds);
	/** Road under tyre i this frame: false when the tyre is off the ground (Gap = cm under the tyre, up to the trace reach). */
	bool GetTyreGround(int32 i, FVector& OutPoint, FVector& OutNormal) const;
	/** Night tracks: car paint, glass and rims pick up the city's lights (scalar NightEnv on the car masters). Day tracks: dark
	 *  paint picks up the sky (DayEnv, fades out on brighter colours). */
	void SetNightReflections(float Amount, float Day = 0.f);
	/** Signed drift direction: +1 right, -1 left, 0 when not drifting. */
	float GetDriftDirection() const { return bDrifting ? DriftDir : 0.f; }

	// ------------------------------------------------------------------ imported car (AAA rendering pass)
	/** Import data of the body actually shown (null = procedural placeholder body). */
	const FApexCarImport* GetCarImport() const { return ActiveImport; }
	/** car.json space (cm, z = 0 at the tyre contact, x = 0 at the wheelbase midpoint) -> actor-local space. */
	FVector CarToLocal(const FVector& CarPos) const { return FVector(CarPos.X, CarPos.Y, CarPos.Z + GroundZ); }
	/** Actor-local Z of the ground plane at rest. */
	float GetGroundLocalZ() const { return GroundZ; }
	/** Underglow / accent colour of the current paint (paint variant on imported cars, Spec.AccentGlow otherwise). */
	FLinearColor GetAccentGlow() const { return ResolvedAccentGlow; }
	/** Reversing: brake held while rolling backwards (reverse lights). */
	bool IsReversing() const;
	/** Brake disc temperature 0..1 per axle, driven by the FX component; glows the wheels' brake disc slot. */
	void SetBrakeDiscHeat(float Front01, float Rear01);
	/** Exhaust pipe heat 0..1 (nitro / pops), driven by the FX component; glows the inside of the M_Exhaust pipes. */
	void SetExhaustHeat(float Heat01);
	/** Showroom hero pose: front wheel steer angle in preview mode (deg). */
	void SetPreviewWheelSteer(float Deg);

	UPROPERTY(BlueprintReadWrite, Category = "Apex")
	FText RacerName; // set by game mode

	// ------------------------------------------------------------------ events
	UPROPERTY(BlueprintAssignable, Category = "Apex")
	FApexScoreEventSignature OnScoreEvent;

	UPROPERTY(BlueprintAssignable, Category = "Apex")
	FApexWreckedSignature OnWrecked;

	UPROPERTY(BlueprintAssignable, Category = "Apex")
	FApexRespawnedSignature OnRespawned;

	FApexVictimSignature OnVictim;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaSeconds) override;

	UFUNCTION()
	void OnBodyHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit);

	// ------------------------------------------------------------------ components
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Apex")
	TObjectPtr<UBoxComponent> Body;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Apex")
	TObjectPtr<USceneComponent> VisualRoot;

	/** Child of VisualRoot holding the body shell; tilted for visual pitch/roll lean (wheels don't lean). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Apex")
	TObjectPtr<USceneComponent> LeanRoot;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Apex")
	TObjectPtr<USpringArmComponent> SpringArm;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Apex")
	TObjectPtr<UCameraComponent> Camera;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Apex")
	TObjectPtr<UApexVehicleFXComponent> FX;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Apex")
	TObjectPtr<UApexEngineAudioComponent> EngineAudio;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Apex")
	TObjectPtr<class UApexWheelMotionComponent> WheelMotion;

private:
	// ------------------------------------------------------------------ per-tick frame cache
	struct FApexDriveFrame
	{
		float Dt = 0.f;
		float Now = 0.f;
		FTransform TM;
		FVector Loc, Fwd, Right, Up;
		FVector Vel, AngVelDeg;
		FVector GroundN = FVector::UpVector;
		FVector FwdG = FVector::ForwardVector, RightG = FVector::RightVector;
		float Speed = 0.f, FwdSpeed = 0.f, LatSpeed = 0.f;
		float GroundedFrac = 0.f;
	};

	// setup / visuals
	void ApplyDefaultSpecIfNeeded();
	void ClearVisuals();
	void BuildVisuals();
	void BuildPlaceholderBody();
	void BuildImportedBody(UStaticMesh* Mesh);
	void BuildWheels(UStaticMesh* ImportedWheel);
	void AddPlaceholderWheel(USceneComponent* Spin, bool bLeft);
	void SetupImportedGeometry();
	void ResolveImportedPaint();
	void BuildImportedCar();
	UStaticMeshComponent* AddImportedMesh(UStaticMesh* Mesh, USceneComponent* Parent, const FVector& Loc, const FVector& Scale, uint8 PartKind);
	UMaterialInterface* GetSlotMaterial(FName SlotName, uint8 PartKind);
	UMaterialInstanceDynamic* CreateSlotMaterial(const FString& Short, const FString& Key, uint8 PartKind);
	UMaterialInterface* FindCarMaterialInstance(const FString& Short) const;
	void UpdateImportedLights(const FApexDriveFrame& F);
	UStaticMeshComponent* AddPart(UStaticMesh* Mesh, USceneComponent* Parent, const FVector& Loc, const FVector& SizeCm, const FRotator& Rot, UMaterialInterface* Mat);
	UStaticMeshComponent* AddBox(const FVector& LocGround, const FVector& SizeCm, UMaterialInterface* Mat, const FRotator& Rot = FRotator::ZeroRotator);
	UStaticMesh* GetCube() const;
	UStaticMesh* GetCylinder() const;
	UStaticMesh* GetSphere() const;
	void ApplyCameraPreset(bool bSnap);
	void ResetDynamicState();

	// simulation
	void BuildFrame(FApexDriveFrame& F, float Dt) const;
	void UpdateSuspension(FApexDriveFrame& F);
	void UpdateAirState(FApexDriveFrame& F);
	void UpdateNitro(const FApexDriveFrame& F);
	void FireShockwave(const FApexDriveFrame& F);
	void ApplyGroundForces(FApexDriveFrame& F);
	void ApplyDriftForces(FApexDriveFrame& F, float VTopEff);
	void UpdateDriftState(const FApexDriveFrame& F);
	void EndDrift(bool bPayout);
	void FlushDriftChain(bool bPayout);
	void ApplyAirControl(const FApexDriveFrame& F);
	void ApplyAirRotation(const FApexDriveFrame& F);
	FVector RampSpinForBody(const FVector& WorldSpin, const FVector& Forward) const;
	void ApplyIdleHold(const FApexDriveFrame& F);
	void UpdateProximity(const FApexDriveFrame& F);
	void RefreshProximityList(const FApexDriveFrame& F);
	void UpdateAutoRespawn(const FApexDriveFrame& F);
	/** Roof or side on the ground: a hop and a roll back on to the wheels, at whatever speed the car is sliding. */
	void UpdateRighting(const FApexDriveFrame& F);
	/** Back on the road now, rolling, facing forward. */
	void Recover(const TCHAR* Why);
	/** Seconds until the tyres reach the ground under the car on its current path. */
	float TimeToGround(const FApexDriveFrame& F) const;
	void UpdateWreck(const FApexDriveFrame& F);
	void UpdateGhost(const FApexDriveFrame& F);
	void UpdateVisuals(const FApexDriveFrame& F);
	void UpdateWheelMotion(const FApexDriveFrame& F);
	void UpdateStanceOld(const FApexDriveFrame& F);
	void LogStance(bool bOld);
	void SettleOnGround();
	void UpdateSteering(const FApexDriveFrame& F);
	void UpdateCamera(const FApexDriveFrame& F);
	/** Cars between the lens and the player's car: 0..1 = how far to look over them. */
	float LookOverTraffic(const FApexDriveFrame& F, const FVector& Lens);
	/** Leaves out of the picture every car that covers ours or that the lens is inside. */
	void HideLensBlockers(const FVector& Lens);
	void ShowHiddenCars();
	void UpdateWreckCamera(const FApexDriveFrame& F);
	void UpdateEngineRPM(const FApexDriveFrame& F);
	void UpdateSlowMo();
	float ComputeEffectiveTopSpeed() const;
	float LateralAccelLimit(float Speed) const;
	float DriftChainMultiplier() const { return FMath::Min(1.f + 0.5f * (float)FMath::Max(DriftChainCount - 1, 0), 3.f); }

	// events / collisions
	void HandleVehicleHit(AApexVehicle* Other, const FHitResult& Hit);
	void HandleTrafficHit(AActor* Traffic, const FHitResult& Hit);
	void HandleWorldHit(const FVector& NormalImpulse, const FHitResult& Hit);
	/** Slow contact with a civilian car: a shove. Takes up the closing speed along the contact, never lifts or spins the racer. */
	void ShoveOff(class AApexTrafficCar* TrafficCar, const FHitResult& Hit);
	void RegisterTakedown(AActor* Victim, bool bRival);
	bool WasRecentVictim(const AActor* Actor, float Now, float Window) const;
	void AddRecentVictim(AActor* Actor, float Now);
	FApexProximityEntry* FindProximity(const AActor* Actor);
	void FireScore(EApexScoreEvent Event, float Value);
	void StartSlowMo(float Dilation, float RealSeconds);
	void RespawnNow(float SpeedKmh);
	bool ComputeRespawnTransform(FTransform& OutT);
	void RestoreCameraAfterWreck();
	AApexTrack* GetTrack();

	// ------------------------------------------------------------------ data
	UPROPERTY() FApexCarSpec Spec;
	FLinearColor Paint = FLinearColor::White;
	bool bIsPlayer = false;
	bool bSpecApplied = false;
	bool bPreviewMode = false;
	float PreviewSpinDegPerSec = 0.f;

	// engine basic shapes (constructor references so they are cooked)
	UPROPERTY() TObjectPtr<UStaticMesh> CubeMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> CylinderMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> SphereMesh;
	UPROPERTY() TObjectPtr<UPhysicalMaterial> BodyPhysMat;

	// runtime-built visuals
	UPROPERTY() TArray<TObjectPtr<USceneComponent>> BuiltComponents;
	UPROPERTY() TArray<TObjectPtr<USceneComponent>> WheelSteerNodes;
	UPROPERTY() TArray<TObjectPtr<USceneComponent>> WheelSpinNodes;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> PaintMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> GlassMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> TrimMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> TireMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> RimMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> AccentMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> HeadlightMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> TaillightMID;

	// imported car: one MID per material slot (key = slot name without "M_", plus "Caliper" / "BrakeDisc_F|R")
	const FApexCarImport* ActiveImport = nullptr;
	UPROPERTY() TObjectPtr<UStaticMesh> ImportedBodyMesh;
	UPROPERTY() TMap<FName, TObjectPtr<UMaterialInstanceDynamic>> SlotMIDs;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> DiscMID[2];
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> BrakelightMID;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> ReverseMID;
	bool bDiscFromMI[2] = { false, false };
	bool bBrakelightFromMI = false;  // authored M_Apex_CarLight instance: drive "Braking" instead of EmissiveStrength
	float ExhaustHeat = -1.f;
	float BodyLift = 0.f;            // imported cars: visual ride-height lift that hides the downforce sag (cm)
	float LeanPitchDeg = 0.f;        // shell lean from acceleration (UpdateVisuals), applied with the lift in UpdateStance
	float LeanRollDeg = 0.f;
	float NightReflections = -1.f;
	float DayReflections = -1.f;
	float LensDistance = 0.f;        // AI cars: distance to the camera (stance level of detail)
	bool bOldStance = false;         // -ApexOldStance(AB) test switch: pre-fix wheel / shell placement
	bool bSettled = false;           // stood on its wheels once after spawning
	bool bTyreHit[4] = { false, false, false, false };
	FVector TyrePoint[4] = { FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector };
	FVector TyreNormal[4] = { FVector::UpVector, FVector::UpVector, FVector::UpVector, FVector::UpVector };
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> TyreMeshes;   // imported wheel meshes, wheel order (null = placeholder)
	float PaintPearl = 0.f;
	float DiscHeat[2] = { -1.f, -1.f };
	float BrakelightBase = 12.f;     // EmissiveStrength at rest
	float BrakelightBoost = 5.f;     // multiplier while braking
	float BrakelightLevel = -1.f;
	float ReverseBase = 30.f;
	float ReverseLevel = -1.f;
	FLinearColor PaintBase = FLinearColor::White;
	FLinearColor PaintAccent = FLinearColor(0.f, 0.9f, 1.f);
	FLinearColor PaintLivery = FLinearColor::White;   // M_PaintLivery (Nova Zero), valid if bPaintLivery
	bool bPaintLivery = false;
	FLinearColor ResolvedAccentGlow = FLinearColor(0.f, 0.9f, 1.f);
	float PaintMetallic = 0.6f, PaintRoughness = 0.27f, PaintCoat = 1.f;
	float MaxLeanPitchDeg = 3.f, MinLeanPitchDeg = -3.5f, MaxLeanRollDeg = 4.5f;
	float BrakeGlowAlpha = 0.f;
	float PreviewSteerDeg = 0.f;

	TWeakObjectPtr<AApexTrack> CachedTrack;
	float TrackLookupCooldown = 0.f;

	// geometry (cm, body-local; actor origin = box centre)
	float BodyLength = 460.f, BodyWidth = 200.f, BodyHeight = 115.f;
	float WheelRadius = 36.f, TireWidth = 28.f;
	float BoxHalfZ = 25.f;
	float GroundZ = -43.f;          // local Z of the ground plane at rest
	float WheelRestZ = -7.f;        // local Z of the wheel centre at rest
	float BumpStopStartCm = 19.f;   // compression where the bump stop engages (a few cm before the box touches)
	FApexWheelState Wheels[4];
	FCollisionQueryParams TraceParams;

	// tuning derived from spec
	float Mass = 1400.f;
	float TopSpeedCms = 7778.f;
	float LaunchAccel = 900.f;      // A0 of the drive curve, cm/s^2
	float NitroAccel = 700.f;
	float NitroBurnPerSec = 0.22f;
	float GripRate = 10.f;
	float YawResponse = 11.f;
	float MaxDriftAngle = 35.f;
	float TopSpeedMultiplier = 1.f;

	// inputs
	float ThrottleInput = 0.f, SteerInput = 0.f, BrakeInput = 0.f, AirRollInput = 0.f;
	bool bHandbrakeInput = false, bNitroHeldInput = false;
	bool bInputEnabled = true;
	float SteerSmoothed = 0.f;
	EApexSteerFeel SteerFeel = EApexSteerFeel::Ai;
	bool bSteerFeelForced = false;
	float SteerHandsOff = 0.f;      // s since a key or the stick last steered

	// ground / air
	int32 NumWheelsOnGround = 0;
	bool bIsAirborne = false;
	float AirTime = 0.f;            // capped handling clock
	float HangTime = 0.f;           // game seconds for HUD and Big Air
	float GroundedTime = 0.f;
	float AirRollAccum = 0.f, AirYawAccum = 0.f;
	float AirSpinAssistTimer = 0.f;
	float LastLandingSpeed = 0.f;
	float LastLandingTime = -100.f;
	FVector PrevVelocity = FVector::ZeroVector;
	// takeoff: launches follow the surface the car leaves (see UpdateAirState)
	FVector LastGroundN = FVector::UpVector;        // averaged contact normal of the last grounded frame
	FVector TakeoffN = FVector::UpVector;           // surface normal at the lip, held for the takeoff window
	float TakeoffClampTimer = 0.f;                  // > 0: bounce off the lip is still being trimmed
	float LiftKickTime = -100.f;                    // world time of the last external upward kick (rival shockwave): not trimmed
	bool bOldLaunch = false;                        // -ApexOldLaunch(AB) test switch: pre-fix launch / flight
	bool bAirSteerArmed = true;                     // steer held over the lip only spins the car once re-pressed
	FVector PendingAirSpin = FVector::ZeroVector;   // ramp-trigger spin that arrived while wheels still touched
	float PendingAirSpinTimer = 0.f;
	bool bAirRollAssisted = false;                  // a ramp-trigger spin was applied in this flight
	bool bAirRampMomentum = false;                  // carry only the lip impulse, never force completion
	bool bAirRollManeuver = false;                   // hysteresis gate separating roll from flat spin
	bool bAirHeadingValid = false;
	float PreviousAirHeading = 0.f;
	float TakeoffRollTilt = 0.f;
	int32 AirCompletedRolls = 0;                    // provisional physical barrel rolls
	ApexAir::FLanding StuntLanding;
	FQuat PreviousAirPose = FQuat::Identity;
	float AirRollTotal = 0.f;                       // signed roll this flight (deg), not wrapped
	// air telemetry (-ApexSetPieceLog / -ApexAirLog)
	struct FAirLog
	{
		float SpeedKmh = 0.f, RampDeg = 0.f, RawDeg = 0.f, LaunchDeg = 0.f, Removed = 0.f;
		float MaxRollDeg = 0.f, MaxYawOffDeg = 0.f, MaxRollAt = 0.f, MaxYawAt = 0.f, NextSample = 0.f;
		int32 Rolls = 0, Spins = 0;
		bool bTrick = false, bActive = false;
		FVector Loc = FVector::ZeroVector;
	} AirLog;
	void UpdateStuntLanding(const FApexDriveFrame& F, float Elapsed);
	void LogAirSample(const FApexDriveFrame& F, bool bTrickInput);
	FVector SmoothedLocalAccel = FVector::ZeroVector;

	// drift
	bool bDrifting = false;
	float DriftDir = 0.f;
	float SlipAngleDeg = 0.f;
	float DriftTime = 0.f;
	float DriftCounterSteerTime = 0.f;
	float DriftNeutralTime = 0.f;
	float DriftCooldown = 0.f;
	float DriftRecoverTimer = 0.f;
	float DriftCatch = 0.f;         // seconds left of catching the last slide, signed with its direction
	float DriftSegmentScore = 0.f;
	float DriftChainScore = 0.f;
	int32 DriftChainCount = 0;
	float DriftChainTimer = 0.f;

	// nitro
	float NitroAmount = 0.f;
	EApexNitroTier NitroTier = EApexNitroTier::Off;
	bool bPrevNitroHeld = false;
	float NitroBurnTime = 0.f;
	float NitroReleaseTime = -100.f;
	float ShockwaveTimer = 0.f;
	float NitroBonusSmoothed = 0.f;

	// boost pad / slipstream
	float BoostPadTimer = 0.f;
	float BoostPadExtraCms = 0.f;
	bool bSlipstreaming = false;
	float SlipstreamTime = 0.f;
	float SlipstreamLostTime = 0.f;
	bool bSlipstreamEventFired = false;
	float SlipstreamBonus = 0.f;

	// wreck / respawn / ghost
	bool bWrecked = false;
	float WreckTimer = 0.f;
	float PreWreckSpeedKmh = 0.f;
	float RunUpTimer = 0.f;         // s left in which a car put back on the road is helped up to speed for a jump
	void UpdateRunUp(const FApexDriveFrame& F);
	FVector WreckSpot = FVector::ZeroVector;   // where it was hit: it drives on from there
	bool bGhosted = false;
	float GhostTimer = 0.f;         // > 0 counts down to auto-unghost; <= 0 = manual
	float RespawnCooldown = 0.f;
	float StuckTimer = 0.f, OffTrackTimer = 0.f;
	FVector StuckAnchor = FVector::ZeroVector;
	float DownTime = 0.f;           // s on the roof or side, touching the ground
	float TroubleTime = 0.f;        // s since the wheels were last on the ground properly, while down or righting
	bool bRighting = false;
	float RightingTime = 0.f;
	bool bOffTrackNow = false;
	bool bSlamming = false;
	float StaggerTime = 0.f;
	float GoTime = 0.f;             // world time the controls came on: the first seconds off the grid are for getting away
	TWeakObjectPtr<AApexVehicle> Grudge;
	float AirGuideTimer = 0.f;      // flights that would miss the road are bent back towards it
	FVector AirGuide = FVector::ZeroVector;
	float LastGoodSpeed = 0.f;      // cm/s at the last good position
	float OffTrackCheckTimer = 0.f;
	float LastGoodTimer = 0.f;
	bool bHasLastGood = false;
	FVector LastGoodLocation = FVector::ZeroVector;
	FTransform LastGoodTransform = FTransform::Identity;
	bool bCameraHeld = false;
	FVector HeldCameraLocation = FVector::ZeroVector;

	// collisions
	FVector PreHitVelocity = FVector::ZeroVector;     // cached in Tick before physics runs
	FVector PreHitAngularVelocity = FVector::ZeroVector;
	float LastWallTouchTime = -100.f;
	float WallAssist = 0.f;                           // s left of turning the nose along the wall just touched
	FVector WallN = FVector::RightVector;             // that wall's normal, towards the road
	float LastTakedownTime = -100.f;
	int32 TakedownCombo = 0;
	/** The road under the car this frame, for the drift and wall help (player's car only). */
	struct FRoadView { bool bValid = false; float Dist = 0.f, Lateral = 0.f, Half = 0.f, Curve = 0.f; FVector Fwd = FVector::ForwardVector, Right = FVector::RightVector; } RoadView;
	void UpdateRoadView(const FApexDriveFrame& F);
	float WallHelpSeen = 0.f;       // log: the most help given in the last half second
	/** 0..1 how urgently a player who is not steering at the wall should be turned away from it, and to which side. */
	float WallHelp(const FApexDriveFrame& F, float& OutSide) const;
	TWeakObjectPtr<AActor> GlanceAt;
	float GlanceTime = 0.f;
	FApexRecentVictim RecentVictims[8];
	int32 RecentVictimCursor = 0;

	// proximity
	TArray<FApexProximityEntry> Proximity;
	float ProximityRefreshTimer = 0.f;

	// slow-mo (player only)
	bool bOwnsSlowMo = false;
	float SlowMoRealRemaining = 0.f;

	// camera
	EApexCameraPreset CameraPreset = EApexCameraPreset::ChaseNear;
	float BaseArmLength = 560.f;
	float CameraBasePitch = -9.f;
	float CameraInterpSpeed = 9.f;
	FRotator CameraRotation = FRotator::ZeroRotator;
	bool bCameraRotationInit = false;
	FVector BaseTargetOffset = FVector::ZeroVector;
	float CameraPitchSmoothed = 0.f; // road grade part of the pitch
	float CameraArmFrac = 1.f;       // < 1 while a wall is behind the car: in fast, out slowly
	float CameraRaise = 0.f;         // 0..1 looking over a car that is between the lens and ours
	FVector WreckCamDir = FVector::ForwardVector;
	struct FLensHidden { TWeakObjectPtr<AActor> Actor; float ShowAt = 0.f; };
	TArray<FLensHidden, TInlineAllocator<8>> CarsHiddenFromLens;
	float DebugCamYaw = 0.f;        // -ApexCamYaw=<deg> / -ApexCamOrbit=<deg/s>: chase camera swung around the car (test shots)

	// visuals
	float EngineRPM01 = 0.f;
	float TaillightLevel = -1.f;
};
