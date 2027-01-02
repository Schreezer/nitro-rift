// NEON APEX — arcade vehicle (system 1). See ApexVehicle.h and docs/ARCHITECTURE.md section 1.
#include "ApexVehicle.h"

#include "ApexAirControl.h"
#if PLATFORM_IOS
#include "ApexPlayerController.h"
#endif
#include "ApexCarGround.h"
#include "ApexCatalog.h"
#include "ApexDriveTest.h"
#include "ApexTrack.h"
#include "ApexTrafficCar.h"
#include "ApexVehicleFXComponent.h"
#include "ApexEngineAudioComponent.h"
#include "ApexWheelMotion.h"

#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/BoxComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/EngineTypes.h"
#include "GameFramework/Controller.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "Engine/HitResult.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/SpringArmComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialParameters.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "UObject/ConstructorHelpers.h"

// =====================================================================================================
// Tuning. Units: cm, s, deg. Everything is per unit mass (accelerations) so cars of any mass behave alike;
// mass only matters for collisions and takedown momentum.
// =====================================================================================================
namespace ApexVeh
{
	constexpr float Gravity = 980.f;

	// suspension
	constexpr float SuspTravel = 30.f;            // spring length, cm
	constexpr float StaticCompression = 7.f;      // compression at 1 g -> ~1.9 Hz ride, firm and planted
	constexpr float SpringK = Gravity / StaticCompression;     // accel per cm of compression
	constexpr float DampingRatio = 0.55f;
	constexpr float MaxSpringAccelPerWheel = 6.f * Gravity;
	constexpr float BumpStopStart = 0.88f * SuspTravel;
	constexpr float BumpStopK = 5.f * SpringK;
	constexpr float BumpStopClearanceMargin = 6.f;           // bump stop engages this far before the box hits the road
	constexpr float MaxBumpStopAccelPerWheel = 14.f * Gravity; // on top of the 6 g spring clamp (20 g total)

	// gravity shaping
	constexpr float GroundExtraDown = 0.25f * Gravity;      // constant extra stick on the ground
	constexpr float GroundSpeedDownAtTop = 1.0f * Gravity;  // extra downforce at top speed (scales with v^2)
	constexpr float AirGravityScale = 0.85f;                // jumps hang a little

	// drive
	constexpr float DriveCurveExponent = 2.8f;    // higher = keeps pulling closer to top speed
	constexpr float BrakeDecel = 1.45f * Gravity;
	constexpr float ReverseMaxCms = 45.f * ApexConst::KmhToCms;
	constexpr float RollingDrag = 55.f;
	constexpr float EngineBrake = 110.f;
	constexpr float CoastAirDragAtTop = 0.12f * Gravity;
	constexpr float OverspeedPull = 0.7f;         // 1/s, how fast we bleed back to top speed after a boost

	// steering
	constexpr float MinTurnRadius = 520.f;
	constexpr float SteerRateIn = 5.5f;           // input units / s: AI, and the keys above SteerFast
	constexpr float SteerRateOut = 9.f;
	constexpr float SteerSlow = 130.f * ApexConst::KmhToCms;   // quick hands up to here,
	constexpr float SteerFast = 230.f * ApexConst::KmhToCms;   // the calm high-speed response from here
	constexpr float KeyRateIn = 13.f, KeyRateOut = 18.f;       // keys at low speed: full lock in 77 ms (AI ramp: 182 ms)
	constexpr float StickTauLow = 0.022f, StickTauHigh = 0.055f;   // s, first-order filter on the stick
	constexpr float StickRateLow = 24.f, StickRateHigh = 8.f;      // and the fastest it may move
	constexpr float StickExpo = 1.25f;            // small corrections stay small
	constexpr float PlayerYawBoost = 1.35f;       // the car answers the wheel quicker below SteerFast
	constexpr float ShoveMaxDv = 450.f;           // cm/s a slow bump into a civilian car may cost or give

	// drift
	constexpr float DriftMinSpeed = 70.f * ApexConst::KmhToCms;
	constexpr float DriftExitSpeed = 48.f * ApexConst::KmhToCms;
	constexpr float DriftMinAngle = 14.f;
	constexpr float DriftMaxPathRate = 1.2f;      // rad/s
	constexpr float DriftMaxLatAccel = 4.2f * Gravity;   // a slide turns a little tighter than grip does, or nobody would use it
	constexpr float DriftSlipGain = 5.f;          // (deg/s)/deg
	constexpr float DriftYawResponse = 11.f;
	constexpr float DriftBrake = 0.45f;           // share of the brakes that is left in a slide
	constexpr float DriftDragPerSec = 0.035f;     // fraction of speed per second at max angle
	constexpr float DriftNitroPerSec = 0.07f;     // at a shallow angle; up to 0.12 at full slide
	constexpr float DriftScorePerSec = 150.f;
	constexpr float DriftChainWindow = 1.25f;
	constexpr float DriftMinPayout = 120.f;

	// nitro
	constexpr float NitroBonusNormal = 0.25f;
	constexpr float NitroBonusPerfect = 0.35f;
	constexpr float NitroBonusShockwave = 0.50f;
	constexpr float PerfectWindowOpen = 0.40f;
	constexpr float PerfectWindowClose = 0.75f;
	constexpr float ShockwaveDuration = 2.2f;
	constexpr float ShockwaveKick = 30.f * ApexConst::KmhToCms;
	constexpr float ShockwaveRadius = 1200.f;
	constexpr float ShockwaveWreckRadius = 700.f;

	// rewards
	constexpr float NitroNearMiss = 0.10f;
	constexpr float NitroAirPerSec = 0.05f;
	constexpr float NitroBarrelRoll = 0.20f;
	constexpr float NitroFlatSpin = 0.15f;
	constexpr float NitroTakedown = 0.45f;        // a rival out: nearly half a bar
	constexpr float NitroSmash = 0.05f;           // a civilian car: it cost more speed than that is worth
	constexpr float NitroSlipPerSec = 0.05f;

	// air
	constexpr float AirborneDelay = 0.15f;
	constexpr float BigAirTime = 1.2f;
	constexpr float AirYawRate = 190.f;
	constexpr float AirRollRate = 420.f;
	constexpr float AirControlGain = 4.f;
	constexpr float AirYawHold = 3.f;             // 1/s: no-input yaw damping in flight (stable unless a trick is input)
	constexpr float AirRollLevelRate = 3.f;       // (deg/s)/deg: no-input roll back to level while roughly upright
	constexpr float AirRollLevelMaxRate = 150.f;  // faster spins (tricks, ramp rolls) carry instead

	constexpr float RollRampMinDeg = 4.f;         // a ramp spin needs a ramp under the wheels at takeoff
	constexpr float RollGuideMaxRate = 560.f;     // deg/s a roll may be hurried to in order to land it upright

	// takeoff: the launch follows the surface the car leaves
	constexpr float BumpStopRebound = 0.25f;      // bump stop force kept while the wheel extends (dissipative stop)
	constexpr float TakeoffWindow = 0.2f;         // s after the last wheel leaves during which lip bounce is trimmed
	constexpr float TakeoffBounceAllow = 60.f;    // cm/s off the surface a launch may keep (+ a speed share below)
	constexpr float TakeoffBounceAllowPerSpeed = 0.012f;

	// collisions
	constexpr float TakedownMinSpeed = 80.f * ApexConst::KmhToCms;
	// Taking a rival out needs a blow, not a touch: this much closing speed, from the side or into its tail. Boost, a slide and a
	// rival that is already off balance make it easier; the shuffle off the grid makes it harder.
	// In one blow. A rival already knocked off balance goes at two thirds of these: shove, then finish it.
	constexpr float TakedownSide = 900.f;         // 32 km/h door into door
	constexpr float TakedownRear = 1250.f;        // 45 km/h into the boot
	constexpr float BumpMinClosing = 220.f;       // from here on the other car is knocked off balance
	constexpr float StaggerFor = 5.f;
	constexpr float WallWreckSpeed = 3300.f;      // ~120 km/h straight into a wall
	constexpr float WallTouchLoss = 0.28f;        // share of the speed into the wall that the first touch takes off the speed along it
	constexpr float WallScrapeDecel = 420.f;      // cm/s^2 while leaning on it: a scrape costs time, it never stops the car
	constexpr float WallAssistTime = 0.4f;
	constexpr float WallWreckCos = 0.8f;
	constexpr float AssumedTrafficMass = 1300.f;

	// near miss / slipstream
	constexpr float NearMissLateral = 350.f;
	constexpr float NearMissVertical = 300.f;
	constexpr float NearMissRelSpeed = 40.f * ApexConst::KmhToCms;
	constexpr float NearMissMinSpeed = 60.f * ApexConst::KmhToCms;
	constexpr float NearMissCooldown = 1.5f;
	constexpr float SlipMaxDist = 3800.f;         // half a second behind at 270 km/h
	constexpr float SlipMaxLateral = 400.f;
	constexpr float SlipMinSpeed = 100.f * ApexConst::KmhToCms;
	constexpr float ProximityRadius = 8000.f;
	constexpr float ProximityRefresh = 0.5f;

	// wreck / respawn
	// Out for the same time every time, and back where it happened. The player's wreck runs on the real clock (its first 0.6 s are in
	// slow motion): 2.0 s from the hit to driving. A rival's 1.6 s of race time is the same loss against the field.
	constexpr float WreckRealSeconds = 2.0f;
	constexpr float WreckDuration = 1.6f;
	// Nothing can hit it while it gets away from a standstill in the middle of the road: 3 s, and on until it is up to speed.
	constexpr float WreckGhostDuration = 3.f;
	constexpr float WreckGhostSpeed = 140.f * ApexConst::KmhToCms;
	constexpr float WreckGhostMax = 9.f;          // s after the hit, however slow it still is
	constexpr float WreckMercy = 12.f;            // s after the hit in which no rival takes the player out again
	constexpr float WreckRestartLateral = 400.f;  // cm off the centre line, at most: clear of whatever wrecked it
	constexpr float GhostDuration = 1.5f;
	// A car put back on the road just before a gap is too slow to clear it: it gets the missing push, on the throttle only.
	constexpr float RunUpSeconds = 12.f;
	constexpr float RunUpReach = 16000.f;         // cm before the lip
	constexpr float RunUpLipSpeed = 165.f * ApexConst::KmhToCms;   // clears the longest gap (70 m) with room to spare
	constexpr float RunUpMaxAccel = 3500.f;       // cm/s2
	// Trouble never lasts: whatever state the car is in, at whatever speed, it is driving again within 2-3 s.
	constexpr float RightAfter = 0.3f;            // s on the roof or side before it is flipped back on to its wheels
	constexpr float RightingMax = 1.15f;          // s the flip may take
	constexpr float ResetAfterDown = 1.9f;        // s down (flips included) before it is put back on the road
	constexpr float ResetAfterStuck = 2.0f;       // s on the pedals without moving 4 m
	constexpr float ResetAfterOffTrack = 1.4f;    // s off the road, wheels on the ground or not
	constexpr float RightingHop = 470.f;          // cm/s up: 1.3 m of room for the roll

	TAutoConsoleVariable<int32> CVarCheapStance(TEXT("apex.Car.CheapStance"), 1,
		TEXT("1: AI cars beyond 60 m stand on the planes their suspension traced. 0: every car traces again after physics."));

	TAutoConsoleVariable<int32> CVarLensGuard(TEXT("apex.Car.LensGuard"), 1,
		TEXT("1: a car between the lens and the player's car is left out of the picture. 0: it is drawn (test shots)."));

	TAutoConsoleVariable<float> CVarDriftGuide(TEXT("apex.Car.DriftGuide"), 0.9f,
		TEXT("0..1: how far a slide follows the bend of the road. Steering in or out moves the car across it. 0: a fixed turn rate."));

	TAutoConsoleVariable<float> CVarWallHelp(TEXT("apex.Car.WallHelp"), 1.f,
		TEXT("0..1: turns the player's car away from a wall it is about to run along, unless the player steers at the wall."));

	TAutoConsoleVariable<int32> CVarShove(TEXT("apex.Car.Shove"), 1,
		TEXT("1: a slow bump into a civilian car is a shove. 0: the solver's answer against the kinematic body (test runs)."));

	FORCEINLINE float SafeDiv(float A, float B) { return FMath::Abs(B) > KINDA_SMALL_NUMBER ? A / B : 0.f; }

	// Test switches, read once. -ApexOldLaunch restores the pre-fix launch / flight behaviour for every car,
	// -ApexOldLaunchAB for every other car (same run, same ramps: an A/B in one go; the log tags them "old").
	bool OldLaunchAll()
	{
		static const bool b = FParse::Param(FCommandLine::Get(), TEXT("ApexOldLaunch"));
		return b;
	}
	bool OldLaunchAB()
	{
		static const bool b = FParse::Param(FCommandLine::Get(), TEXT("ApexOldLaunchAB"));
		return b;
	}
	// Baseline A/B: keep this separate from the older launch-geometry switch.
	bool OldAirControlAll()
	{
		static const bool b = FParse::Param(FCommandLine::Get(), TEXT("ApexOldAirControl"));
		return b;
	}
	/** -ApexOldStance: the pre-fix wheel / shell placement for every car; -ApexOldStanceAB: for every other car. */
	bool OldStanceAll()
	{
		static const bool b = FParse::Param(FCommandLine::Get(), TEXT("ApexOldStance"));
		return b;
	}
	bool OldStanceAB()
	{
		static const bool b = FParse::Param(FCommandLine::Get(), TEXT("ApexOldStanceAB"));
		return b;
	}
	/** Takeoff / landing lines with -ApexSetPieceLog (or -ApexAirLog, which adds 0.1 s player flight samples). */
	bool AirLogOn()
	{
		static const bool b = FParse::Param(FCommandLine::Get(), TEXT("ApexSetPieceLog")) || FParse::Param(FCommandLine::Get(), TEXT("ApexAirLog"));
		return b;
	}
	bool AirLogVerbose()
	{
		static const bool b = FParse::Param(FCommandLine::Get(), TEXT("ApexAirLog"));
		return b;
	}
	/** Pitch of a surface along a horizontal heading (deg, + = climbing). */
	float SurfacePitchDeg(const FVector& N, const FVector& Heading2D)
	{
		const FVector T = FVector::VectorPlaneProject(Heading2D, N).GetSafeNormal();
		return T.IsNearlyZero() ? 0.f : FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp((float)T.Z, -1.f, 1.f)));
	}
	float VelPitchDeg(const FVector& V)
	{
		return FMath::RadiansToDegrees(FMath::Atan2((float)V.Z, FMath::Max((float)V.Size2D(), 1.f)));
	}
}

// =====================================================================================================
// Construction
// =====================================================================================================

AApexVehicle::AApexVehicle()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;

	AutoPossessPlayer = EAutoReceiveInput::Disabled;
	AutoPossessAI = EAutoPossessAI::Disabled;
	// Never let a controller rotate the physics body.
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;

	Body = CreateDefaultSubobject<UBoxComponent>(TEXT("Body"));
	RootComponent = Body;
	Body->SetBoxExtent(FVector(230.f, 94.f, 25.f), false);
	Body->SetCollisionProfileName(TEXT("ApexVehicle"));
	Body->SetSimulatePhysics(true);
	Body->SetEnableGravity(true);
	Body->SetNotifyRigidBodyCollision(true);
	Body->SetGenerateOverlapEvents(true);
	Body->SetUseCCD(true);
	Body->SetLinearDamping(0.01f);
	Body->SetAngularDamping(ApexAir::BodyAngularDamping);
	Body->SetCanEverAffectNavigation(false);
	Body->BodyInstance.InertiaTensorScale = FVector(1.5f, 1.25f, 1.0f); // resists collision-induced rolls
	Body->SetHiddenInGame(true);

	VisualRoot = CreateDefaultSubobject<USceneComponent>(TEXT("VisualRoot"));
	VisualRoot->SetupAttachment(Body);

	LeanRoot = CreateDefaultSubobject<USceneComponent>(TEXT("LeanRoot"));
	LeanRoot->SetupAttachment(VisualRoot);

	SpringArm = CreateDefaultSubobject<USpringArmComponent>(TEXT("SpringArm"));
	SpringArm->SetupAttachment(Body);
	SpringArm->SetUsingAbsoluteRotation(true);      // we drive the rotation: level through barrel rolls
	SpringArm->bUsePawnControlRotation = false;
	SpringArm->bInheritPitch = false;
	SpringArm->bInheritYaw = false;
	SpringArm->bInheritRoll = false;
	SpringArm->TargetArmLength = 560.f;
	SpringArm->TargetOffset = FVector(0.f, 0.f, 165.f);
	SpringArm->bEnableCameraLag = true;
	SpringArm->CameraLagSpeed = 13.f;
	SpringArm->CameraLagMaxDistance = 220.f;
	SpringArm->bEnableCameraRotationLag = false;
	SpringArm->bDoCollisionTest = true;
	SpringArm->ProbeSize = 14.f;
	SpringArm->ProbeChannel = ECC_Camera;

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(SpringArm, USpringArmComponent::SocketName);
	Camera->bUsePawnControlRotation = false;
	Camera->SetFieldOfView(90.f);

	FX = CreateDefaultSubobject<UApexVehicleFXComponent>(TEXT("VehicleFX"));

	EngineAudio = CreateDefaultSubobject<UApexEngineAudioComponent>(TEXT("EngineAudio"));
	EngineAudio->SetupAttachment(Body);
	WheelMotion = CreateDefaultSubobject<UApexWheelMotionComponent>(TEXT("WheelMotion"));

	// Engine basic shapes are always present; referencing them here also makes sure they get cooked.
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(ApexConst::CubeMesh);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylinderFinder(ApexConst::CylinderMesh);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereFinder(ApexConst::SphereMesh);
	CubeMesh = CubeFinder.Object;
	CylinderMesh = CylinderFinder.Object;
	SphereMesh = SphereFinder.Object;

	Proximity.Reserve(48);
}

void AApexVehicle::BeginPlay()
{
	Super::BeginPlay();

	TraceParams = FCollisionQueryParams(SCENE_QUERY_STAT(ApexWheelTrace), false, this);
	TraceParams.bReturnPhysicalMaterial = false;

	if (Body)
	{
		Body->OnComponentHit.AddDynamic(this, &AApexVehicle::OnBodyHit);
	}
	// SetupFromSpec is normally called right after spawning; if nobody does (car dropped into a map by hand),
	// the first Tick applies the first catalog car.
}

void AApexVehicle::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (bOwnsSlowMo)
	{
		UGameplayStatics::SetGlobalTimeDilation(this, 1.f);
		bOwnsSlowMo = false;
	}
	ShowHiddenCars();
	Super::EndPlay(EndPlayReason);
}

void AApexVehicle::ApplyDefaultSpecIfNeeded()
{
	if (!bSpecApplied)
	{
		const FApexCarSpec& Default = ApexCatalog::GetCar(0);
		// A hand-placed car the player possesses still needs the player camera / FX / audio setup.
		const bool bPlayerControlled = GetController() && GetController()->IsPlayerController();
		SetupFromSpec(Default, Default.DefaultPaint, bPlayerControlled);
	}
}

// =====================================================================================================
// Setup
// =====================================================================================================

void AApexVehicle::SetupFromSpec(const FApexCarSpec& InSpec, const FLinearColor& InPaint, bool bInIsPlayerCar)
{
	using namespace ApexVeh;

	Spec = InSpec;
	Paint = InPaint;
	bIsPlayer = bInIsPlayerCar;
	{
		static int32 SetupCount = 0;
		bOldLaunch = OldLaunchAll() || (OldLaunchAB() && (SetupCount & 1) == 1);
		bOldStance = OldStanceAll() || (OldStanceAB() && (SetupCount & 1) == 1);
		++SetupCount;
	}
	bSpecApplied = true;

	// ---- imported body? (only if the mesh really loads; otherwise the placeholder path below is used)
	ActiveImport = nullptr;
	ImportedBodyMesh = nullptr;
	if (const FApexCarImport* Imp = ApexCatalog::FindCarImport(Spec.ImportId))
	{
		if (UStaticMesh* M = ApexAssets::LoadMesh(*Imp->BodyMesh))
		{
			ActiveImport = Imp;
			ImportedBodyMesh = M;
		}
		else
		{
			UE_LOG(LogApex, Warning, TEXT("Car '%s': imported body %s did not load; using the placeholder body."), *Spec.Id.ToString(), *Imp->BodyMesh);
		}
	}
	ResolvedAccentGlow = Spec.AccentGlow;
	PreviewSteerDeg = 0.f; // the showroom re-poses imported cars after every setup
	BodyLift = 0.f;
	MaxLeanPitchDeg = 3.f;
	MinLeanPitchDeg = -3.5f;
	MaxLeanRollDeg = 4.5f;

	// ---- geometry
	if (ActiveImport)
	{
		SetupImportedGeometry();
	}
	else
	{
		BodyLength = FMath::Max(Spec.BodyExtent.X, 250.f);
		BodyWidth = FMath::Max(Spec.BodyExtent.Y, 140.f);
		BodyHeight = FMath::Max(Spec.BodyExtent.Z, 80.f);
		WheelRadius = FMath::Clamp(Spec.WheelRadius, 22.f, 60.f);
		TireWidth = WheelRadius * 0.78f;
		BoxHalfZ = BodyHeight * 0.22f;
		GroundZ = -BoxHalfZ - 0.5f * WheelRadius;
		WheelRestZ = GroundZ + WheelRadius;
		// The box bottom touches the road at compression StaticCompression + (-BoxHalfZ - GroundZ) = Static + 0.5 R,
		// which is below the nominal BumpStopStart for most wheel sizes; engage the bump stop before that.
		BumpStopStartCm = FMath::Max(StaticCompression + 2.f,
			FMath::Min(BumpStopStart, StaticCompression + (-BoxHalfZ - GroundZ) - BumpStopClearanceMargin));

		const float AttachZ = WheelRestZ + SuspTravel - StaticCompression;
		const float FrontX = BodyLength * (Spec.BodyStyle == EApexBodyStyle::Hatch ? 0.35f : 0.33f);
		const float RearX = -BodyLength * (Spec.BodyStyle == EApexBodyStyle::Muscle ? 0.31f : 0.33f);
		const float WheelY = BodyWidth * 0.5f - TireWidth * 0.5f + 1.f;
		for (int32 i = 0; i < 4; ++i)
		{
			FApexWheelState& W = Wheels[i];
			W = FApexWheelState();
			W.bFront = i < 2;
			W.bLeft = (i % 2) == 0;
			W.AttachLocal = FVector(W.bFront ? FrontX : RearX, W.bLeft ? -WheelY : WheelY, AttachZ);
			W.VisualZ = WheelRestZ;
			W.Radius = WheelRadius;
			W.RestZ = WheelRestZ;
		}
	}

	// ---- physics body
	if (Body)
	{
		// Imported cars: the box spans the body shell (bounds length, body width without mirrors).
		Body->SetBoxExtent(FVector(BodyLength * (ActiveImport ? 0.49f : 0.5f), BodyWidth * 0.47f, BoxHalfZ), true);
		Mass = FMath::Max(Spec.MassKg, 300.f);
		Body->SetMassOverrideInKg(NAME_None, Mass, true);
		Body->SetCenterOfMass(FVector(0.f, 0.f, -BoxHalfZ * 0.6f)); // UE-API-CHECK: SetCenterOfMass(FVector Offset, FName Bone) still on UPrimitiveComponent in 5.8

		if (!BodyPhysMat)
		{
			// Low friction body so wall scrapes and wreck tumbles slide instead of grabbing. Wheels are raycasts,
			// so this never affects grip.
			BodyPhysMat = NewObject<UPhysicalMaterial>(this, TEXT("ApexBodyPhysMat"));
			BodyPhysMat->Friction = 0.12f;
			BodyPhysMat->Restitution = 0.12f;
			BodyPhysMat->bOverrideFrictionCombineMode = true;           // UE-API-CHECK: UPhysicalMaterial combine-mode fields in 5.8
			BodyPhysMat->FrictionCombineMode = EFrictionCombineMode::Min;
		}
		Body->SetPhysMaterialOverride(BodyPhysMat);
	}

	// ---- handling tuning from the spec
	const float Handling = FMath::Clamp(Spec.Handling, 0.f, 1.f);
	const float NitroStat = FMath::Clamp(Spec.Nitro, 0.f, 1.f);
	TopSpeedCms = FMath::Max(Spec.TopSpeedKmh, 60.f) * ApexConst::KmhToCms;

	// Solve the launch acceleration A0 of a(v) = A0 * (1 - (v/vtop)^p) so 0-100 km/h takes exactly Accel0To100 s.
	{
		const float V100 = FMath::Min(100.f * ApexConst::KmhToCms, TopSpeedCms * 0.9f);
		constexpr int32 Steps = 200;
		const float Dv = V100 / Steps;
		double Integral = 0.0;
		for (int32 s = 0; s < Steps; ++s)
		{
			const float V = (s + 0.5f) * Dv;
			const float Shape = 1.f - FMath::Pow(V / TopSpeedCms, DriveCurveExponent);
			Integral += Dv / FMath::Max(Shape, 0.05f);
		}
		LaunchAccel = (float)(Integral / FMath::Max(Spec.Accel0To100, 0.8f));
	}

	NitroAccel = 550.f + 320.f * NitroStat;                    // cm/s^2 on top of the drive curve
	NitroBurnPerSec = 1.f / (3.0f + 2.5f * NitroStat);         // a full bar lasts 3.0..5.5 s
	GripRate = 7.f + 6.f * Handling;
	YawResponse = 7.f + 7.f * Handling;
	MaxDriftAngle = 30.f + 8.f * Handling;

	BuildVisuals();
	ApplyCameraPreset(true);

	const bool bUseCamera = bIsPlayer && !bPreviewMode;
	if (SpringArm)
	{
		SpringArm->bDoCollisionTest = bUseCamera;
		SpringArm->SetComponentTickEnabled(bUseCamera);
	}
	if (Camera)
	{
		if (bUseCamera) { Camera->Activate(); } else { Camera->Deactivate(); }
	}

	ResetDynamicState();
}

void AApexVehicle::ResetDynamicState()
{
	SteerSmoothed = 0.f;
	NumWheelsOnGround = 0;
	bIsAirborne = false;
	AirTime = HangTime = 0.f;
	GroundedTime = 0.f;
	AirRollAccum = AirYawAccum = 0.f;
	AirSpinAssistTimer = 0.f;
	TakeoffClampTimer = 0.f;
	PendingAirSpinTimer = 0.f;
	bAirRollAssisted = false;
	bAirRampMomentum = bAirRollManeuver = bAirHeadingValid = false;
	AirCompletedRolls = 0;
	StuntLanding = {};
	TakeoffRollTilt = 0.f;
	AirRollTotal = 0.f;
	bAirSteerArmed = true;
	LastGroundN = TakeoffN = FVector::UpVector;
	bDrifting = false;
	DriftDir = 0.f;
	SlipAngleDeg = 0.f;
	DriftSegmentScore = 0.f;
	DriftRecoverTimer = 0.f;
	StuckTimer = OffTrackTimer = DownTime = TroubleTime = RightingTime = 0.f;
	StuckAnchor = GetActorLocation();
	bRighting = bOffTrackNow = false;
	PrevVelocity = FVector::ZeroVector;
	SmoothedLocalAccel = FVector::ZeroVector;
	bCameraRotationInit = false;
	for (FApexWheelState& W : Wheels)
	{
		W.bGrounded = false;
		W.bSkidding = false;
		W.Compression = 0.f;
	}
	WheelMotion->Snap();
}

UStaticMesh* AApexVehicle::GetCube() const { return CubeMesh ? CubeMesh.Get() : ApexAssets::LoadMesh(ApexConst::CubeMesh); }
UStaticMesh* AApexVehicle::GetCylinder() const { return CylinderMesh ? CylinderMesh.Get() : ApexAssets::LoadMesh(ApexConst::CylinderMesh); }
UStaticMesh* AApexVehicle::GetSphere() const { return SphereMesh ? SphereMesh.Get() : ApexAssets::LoadMesh(ApexConst::SphereMesh); }

void AApexVehicle::ClearVisuals()
{
	WheelMotion->ClearWheels();
	for (USceneComponent* C : BuiltComponents)
	{
		if (C)
		{
			C->DestroyComponent();
		}
	}
	BuiltComponents.Reset();
	WheelSteerNodes.Reset();
	WheelSpinNodes.Reset();
	TyreMeshes.Reset();
}

UStaticMeshComponent* AApexVehicle::AddPart(UStaticMesh* Mesh, USceneComponent* Parent, const FVector& Loc, const FVector& SizeCm, const FRotator& Rot, UMaterialInterface* Mat)
{
	if (!Mesh || !Parent)
	{
		return nullptr;
	}
	UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
	C->SetStaticMesh(Mesh);
	C->SetMobility(EComponentMobility::Movable);
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetGenerateOverlapEvents(false);
	C->SetCanEverAffectNavigation(false);
	C->bReceivesDecals = false;
	C->SetupAttachment(Parent);
	C->SetRelativeLocationAndRotation(Loc, Rot);
	C->SetRelativeScale3D(SizeCm / 100.f); // basic shapes are 100 cm
	if (Mat)
	{
		C->SetMaterial(0, Mat);
	}
	C->RegisterComponent();
	BuiltComponents.Add(C);
	return C;
}

UStaticMeshComponent* AApexVehicle::AddBox(const FVector& LocGround, const FVector& SizeCm, UMaterialInterface* Mat, const FRotator& Rot)
{
	// LocGround.Z is measured from the ground plane, which keeps the style tables readable.
	return AddPart(GetCube(), LeanRoot, FVector(LocGround.X, LocGround.Y, GroundZ + LocGround.Z), SizeCm, Rot, Mat);
}

void AApexVehicle::BuildVisuals()
{
	ClearVisuals();

	SlotMIDs.Reset();
	DiscMID[0] = DiscMID[1] = nullptr;
	BrakelightMID = nullptr;
	ReverseMID = nullptr;
	bDiscFromMI[0] = bDiscFromMI[1] = false;
	DiscHeat[0] = DiscHeat[1] = -1.f;
	BrakelightLevel = ReverseLevel = -1.f;
	bBrakelightFromMI = false;
	ExhaustHeat = -1.f;
	NightReflections = -1.f;
	if (ActiveImport)
	{
		PaintMID = GlassMID = TrimMID = TireMID = RimMID = AccentMID = HeadlightMID = TaillightMID = nullptr;
		BuildImportedCar();
		return;
	}

	PaintMID = ApexAssets::MakePaint(this, Paint, 0.65f, 0.22f);
	GlassMID = ApexAssets::MakePaint(this, FLinearColor(0.01f, 0.014f, 0.03f), 0.9f, 0.04f);
	TrimMID = ApexAssets::MakePaint(this, FLinearColor(0.018f, 0.018f, 0.022f), 0.3f, 0.55f);
	TireMID = ApexAssets::MakePaint(this, FLinearColor(0.012f, 0.012f, 0.012f), 0.0f, 0.9f);
	RimMID = ApexAssets::MakePaint(this, FLinearColor(0.42f, 0.44f, 0.48f), 0.95f, 0.18f);
	AccentMID = ApexAssets::MakeGlow(this, Spec.AccentGlow, 14.f);
	HeadlightMID = ApexAssets::MakeGlow(this, FLinearColor(1.f, 0.95f, 0.85f), 40.f);
	TaillightMID = ApexAssets::MakeGlow(this, FLinearColor(1.f, 0.02f, 0.04f), 16.f);
	TaillightLevel = -1.f;

	UStaticMesh* ImportedBody = nullptr;
	if (!Spec.BodyMesh.IsNull())
	{
		ImportedBody = Cast<UStaticMesh>(Spec.BodyMesh.TryLoad());
	}
	UStaticMesh* ImportedWheel = nullptr;
	if (!Spec.WheelMesh.IsNull())
	{
		ImportedWheel = Cast<UStaticMesh>(Spec.WheelMesh.TryLoad());
	}

	if (ImportedBody)
	{
		BuildImportedBody(ImportedBody);
	}
	else
	{
		BuildPlaceholderBody();
	}
	BuildWheels(ImportedWheel);
}

void AApexVehicle::BuildImportedBody(UStaticMesh* Mesh)
{
	const FBoxSphereBounds B = Mesh->GetBounds();
	const float SrcLen = FMath::Max(B.BoxExtent.X * 2.f, 1.f);
	const float Scale = BodyLength / SrcLen;
	const float BottomLocal = GroundZ + 0.35f * WheelRadius;
	const FVector Loc(-B.Origin.X * Scale, -B.Origin.Y * Scale, BottomLocal - (B.Origin.Z - B.BoxExtent.Z) * Scale);

	UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
	C->SetStaticMesh(Mesh);
	C->SetMobility(EComponentMobility::Movable);
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetGenerateOverlapEvents(false);
	C->SetCanEverAffectNavigation(false);
	C->SetupAttachment(LeanRoot);
	C->SetRelativeLocation(Loc);
	C->SetRelativeScale3D(FVector(Scale));
	// Repaint slots that look like body paint; keep the imported materials everywhere else.
	const TArray<FName> Slots = C->GetMaterialSlotNames();
	for (int32 i = 0; i < Slots.Num(); ++i)
	{
		const FString S = Slots[i].ToString();
		if (S.Contains(TEXT("Paint")) || S.Contains(TEXT("Body")) || S.Contains(TEXT("Car")))
		{
			C->SetMaterial(i, PaintMID);
		}
	}
	if (Slots.Num() == 1)
	{
		C->SetMaterial(0, PaintMID);
	}
	C->RegisterComponent();
	BuiltComponents.Add(C);

	// Keep the neon identity on imported cars: underglow strips.
	const float L = BodyLength, W = BodyWidth, R = WheelRadius;
	AddBox(FVector(0.f, -(W * 0.5f - 6.f), 0.42f * R), FVector(L * 0.62f, 3.f, 2.5f), AccentMID);
	AddBox(FVector(0.f, (W * 0.5f - 6.f), 0.42f * R), FVector(L * 0.62f, 3.f, 2.5f), AccentMID);
}

void AApexVehicle::BuildPlaceholderBody()
{
	const float L = BodyLength, W = BodyWidth, H = BodyHeight, R = WheelRadius;
	const float FloorW = W - 2.f * TireWidth - 10.f;

	// Common: floor pan between the wheels (so the body never looks hollow from low angles).
	AddBox(FVector(0.f, 0.f, 0.45f * R + 0.3f * R), FVector(L * 0.86f, FloorW, 0.6f * R), TrimMID);

	auto SideStrips = [&](float Z, float Len)
	{
		AddBox(FVector(0.f, -(W * 0.5f + 1.f), Z), FVector(Len, 3.f, 3.f), AccentMID);
		AddBox(FVector(0.f, (W * 0.5f + 1.f), Z), FVector(Len, 3.f, 3.f), AccentMID);
	};
	auto Headlights = [&](float X, float Z, float Wd, float Ht)
	{
		AddBox(FVector(X, -W * 0.30f, Z), FVector(4.f, Wd, Ht), HeadlightMID);
		AddBox(FVector(X, W * 0.30f, Z), FVector(4.f, Wd, Ht), HeadlightMID);
	};
	auto Struts = [&](float X, float Z0, float Z1)
	{
		const float Ht = FMath::Max(Z1 - Z0, 2.f);
		AddBox(FVector(X, -W * 0.28f, Z0 + Ht * 0.5f), FVector(5.f, 3.f, Ht), TrimMID);
		AddBox(FVector(X, W * 0.28f, Z0 + Ht * 0.5f), FVector(5.f, 3.f, Ht), TrimMID);
	};

	switch (Spec.BodyStyle)
	{
	case EApexBodyStyle::Muscle:
	{
		const float SlabTop = R + 0.36f * H;
		AddBox(FVector(0.f, 0.f, R + 0.18f * H), FVector(L, W, 0.36f * H), PaintMID);
		// long hood with a scoop
		AddBox(FVector(L * 0.22f, 0.f, SlabTop + 0.03f * H), FVector(L * 0.18f, W * 0.30f, 0.06f * H), TrimMID);
		AddBox(FVector(L * 0.30f, 0.f, SlabTop + 0.03f * H), FVector(3.f, W * 0.26f, 0.04f * H), AccentMID);
		// boxy cabin set back + roof
		AddBox(FVector(-L * 0.12f, 0.f, SlabTop + 0.14f * H), FVector(L * 0.34f, W * 0.80f, 0.28f * H), GlassMID);
		AddBox(FVector(-L * 0.13f, 0.f, SlabTop + 0.30f * H), FVector(L * 0.30f, W * 0.80f, 0.04f * H), PaintMID);
		// twin neon stripes over the body
		AddBox(FVector(L * 0.05f, -W * 0.08f, SlabTop + 0.4f), FVector(L * 0.85f, W * 0.06f, 1.f), AccentMID);
		AddBox(FVector(L * 0.05f, W * 0.08f, SlabTop + 0.4f), FVector(L * 0.85f, W * 0.06f, 1.f), AccentMID);
		// ducktail
		AddBox(FVector(-L * 0.46f, 0.f, SlabTop + 0.04f * H), FVector(L * 0.08f, W * 0.96f, 0.05f * H), PaintMID, FRotator(10.f, 0.f, 0.f));
		// bumpers
		AddBox(FVector(L * 0.5f + 2.f, 0.f, R + 0.06f * H), FVector(6.f, W * 0.98f, 0.12f * H), TrimMID);
		AddBox(FVector(-L * 0.5f - 2.f, 0.f, R + 0.06f * H), FVector(6.f, W * 0.98f, 0.12f * H), TrimMID);
		SideStrips(R + 0.02f * H, L * 0.8f);
		Headlights(L * 0.5f + 1.f, R + 0.26f * H, W * 0.18f, 0.07f * H);
		AddBox(FVector(-L * 0.5f - 1.f, 0.f, R + 0.27f * H), FVector(4.f, W * 0.86f, 0.06f * H), TaillightMID);
		break;
	}
	case EApexBodyStyle::Hatch:
	{
		const float SlabTop = R + 0.34f * H;
		AddBox(FVector(0.f, 0.f, R + 0.17f * H), FVector(L, W, 0.34f * H), PaintMID);
		// short sloped nose
		AddBox(FVector(L * 0.36f, 0.f, SlabTop + 0.02f * H), FVector(L * 0.26f, W * 0.94f, 0.07f * H), PaintMID, FRotator(-8.f, 0.f, 0.f));
		// tall long cabin + roof + roof spoiler
		AddBox(FVector(-L * 0.10f, 0.f, SlabTop + 0.17f * H), FVector(L * 0.58f, W * 0.86f, 0.34f * H), GlassMID);
		AddBox(FVector(-L * 0.10f, 0.f, SlabTop + 0.36f * H), FVector(L * 0.56f, W * 0.86f, 0.04f * H), PaintMID);
		AddBox(FVector(-L * 0.40f, 0.f, SlabTop + 0.37f * H), FVector(L * 0.10f, W * 0.86f, 0.03f * H), PaintMID, FRotator(-8.f, 0.f, 0.f));
		AddBox(FVector(-L * 0.36f, 0.f, SlabTop + 0.395f * H), FVector(L * 0.02f, W * 0.80f, 2.f), AccentMID);
		// bumpers
		AddBox(FVector(L * 0.5f + 2.f, 0.f, R + 0.05f * H), FVector(6.f, W * 0.96f, 0.10f * H), TrimMID);
		AddBox(FVector(-L * 0.5f - 2.f, 0.f, R + 0.05f * H), FVector(6.f, W * 0.96f, 0.10f * H), TrimMID);
		SideStrips(R + 0.02f * H, L * 0.78f);
		Headlights(L * 0.5f + 1.f, R + 0.25f * H, W * 0.22f, 0.08f * H);
		// vertical corner tail lights
		AddBox(FVector(-L * 0.5f - 1.f, -W * 0.40f, SlabTop + 0.05f * H), FVector(4.f, W * 0.12f, 0.24f * H), TaillightMID);
		AddBox(FVector(-L * 0.5f - 1.f, W * 0.40f, SlabTop + 0.05f * H), FVector(4.f, W * 0.12f, 0.24f * H), TaillightMID);
		break;
	}
	case EApexBodyStyle::Prototype:
	{
		const float SlabTop = R + 0.22f * H;
		// narrow tub + side pods over the wheels
		AddBox(FVector(0.f, 0.f, R + 0.11f * H), FVector(L * 0.95f, W * 0.62f, 0.22f * H), PaintMID);
		AddBox(FVector(-L * 0.02f, -(W * 0.5f - W * 0.09f), R + 0.14f * H), FVector(L * 0.84f, W * 0.18f, 0.28f * H), PaintMID);
		AddBox(FVector(-L * 0.02f, (W * 0.5f - W * 0.09f), R + 0.14f * H), FVector(L * 0.84f, W * 0.18f, 0.28f * H), PaintMID);
		// pointed nose + low front wing
		AddBox(FVector(L * 0.40f, 0.f, SlabTop - 0.02f * H), FVector(L * 0.22f, W * 0.55f, 0.08f * H), PaintMID, FRotator(-9.f, 0.f, 0.f));
		AddBox(FVector(L * 0.47f, 0.f, 0.55f * R), FVector(L * 0.09f, W * 1.0f, 0.03f * H), TrimMID);
		AddBox(FVector(L * 0.47f + L * 0.045f, 0.f, 0.55f * R), FVector(2.f, W * 0.98f, 0.02f * H), AccentMID);
		// bubble canopy
		AddPart(GetSphere(), LeanRoot, FVector(L * 0.03f, 0.f, GroundZ + SlabTop + 0.06f * H), FVector(L * 0.36f, W * 0.42f, 0.34f * H), FRotator::ZeroRotator, GlassMID);
		// shark fin with a glowing edge
		AddBox(FVector(-L * 0.28f, 0.f, SlabTop + 0.19f * H), FVector(L * 0.32f, 4.f, 0.38f * H), PaintMID);
		AddBox(FVector(-L * 0.28f, 0.f, SlabTop + 0.38f * H + 1.f), FVector(L * 0.30f, 5.f, 2.f), AccentMID);
		// big rear wing on struts
		const float WingZ = SlabTop + 0.34f * H;
		AddBox(FVector(-L * 0.46f, 0.f, WingZ), FVector(L * 0.10f, W * 1.0f, 0.04f * H), TrimMID);
		Struts(-L * 0.45f, SlabTop, WingZ);
		SideStrips(R + 0.02f * H, L * 0.7f);
		Headlights(L * 0.48f, R + 0.12f * H, W * 0.14f, 0.05f * H);
		AddBox(FVector(-L * 0.5f - 1.f, 0.f, R + 0.16f * H), FVector(4.f, W * 0.70f, 0.05f * H), TaillightMID);
		break;
	}
	case EApexBodyStyle::Wedge:
	default:
	{
		const float SlabTop = R + 0.30f * H;
		AddBox(FVector(0.f, 0.f, R + 0.15f * H), FVector(L, W, 0.30f * H), PaintMID);
		// raked nose wedge and rear deck
		AddBox(FVector(L * 0.33f, 0.f, SlabTop + 0.02f * H), FVector(L * 0.32f, W * 0.98f, 0.10f * H), PaintMID, FRotator(-10.f, 0.f, 0.f));
		AddBox(FVector(-L * 0.33f, 0.f, SlabTop + 0.05f * H), FVector(L * 0.30f, W * 0.96f, 0.12f * H), PaintMID, FRotator(4.f, 0.f, 0.f));
		// low canopy + roof
		AddBox(FVector(-L * 0.04f, 0.f, SlabTop + 0.15f * H), FVector(L * 0.40f, W * 0.74f, 0.30f * H), GlassMID);
		AddBox(FVector(-L * 0.06f, 0.f, SlabTop + 0.31f * H), FVector(L * 0.26f, W * 0.70f, 0.04f * H), PaintMID);
		// rear wing on struts
		const float WingZ = SlabTop + 0.24f * H;
		AddBox(FVector(-L * 0.45f, 0.f, WingZ), FVector(L * 0.10f, W * 0.92f, 0.035f * H), TrimMID);
		AddBox(FVector(-L * 0.45f - L * 0.05f, 0.f, WingZ), FVector(2.f, W * 0.90f, 0.03f * H), AccentMID);
		Struts(-L * 0.44f, SlabTop + 0.08f * H, WingZ);
		// diffuser
		AddBox(FVector(-L * 0.49f, 0.f, R * 0.75f), FVector(L * 0.04f, W * 0.8f, 0.10f * H), TrimMID);
		SideStrips(R + 0.02f * H, L * 0.78f);
		Headlights(L * 0.5f + 1.f, R + 0.23f * H, W * 0.20f, 0.05f * H);
		AddBox(FVector(-L * 0.5f - 1.f, 0.f, R + 0.24f * H), FVector(4.f, W * 0.82f, 0.05f * H), TaillightMID);
		break;
	}
	}
}

void AApexVehicle::BuildWheels(UStaticMesh* ImportedWheel)
{
	const float R = WheelRadius;
	for (int32 i = 0; i < 4; ++i)
	{
		const FApexWheelState& W = Wheels[i];

		USceneComponent* Steer = NewObject<USceneComponent>(this);
		Steer->SetupAttachment(VisualRoot);
		Steer->SetRelativeLocation(FVector(W.AttachLocal.X, W.AttachLocal.Y, WheelRestZ));
		Steer->RegisterComponent();
		BuiltComponents.Add(Steer);
		WheelSteerNodes.Add(Steer);

		USceneComponent* Spin = NewObject<USceneComponent>(this);
		Spin->SetupAttachment(Steer);
		Spin->RegisterComponent();
		BuiltComponents.Add(Spin);
		WheelSpinNodes.Add(Spin);

		if (ImportedWheel)
		{
			const FBoxSphereBounds B = ImportedWheel->GetBounds();
			const float SrcR = FMath::Max3((float)B.BoxExtent.X, (float)B.BoxExtent.Z, 1.f);
			const float S = R / SrcR;
			// Assume the mesh axle is along Y with the face toward +Y; flip the left side so the face points out.
			AddPart(ImportedWheel, Spin, -B.Origin * S, FVector(S * 100.f), W.bLeft ? FRotator(0.f, 180.f, 0.f) : FRotator::ZeroRotator, nullptr);
			continue;
		}
		AddPlaceholderWheel(Spin, W.bLeft);
	}
	for (const FApexWheelState& W : Wheels)
	{
		FApexWheelSetup Setup; // motion only: placeholder wheels have no spinning art
		Setup.Radius = W.Radius;
		Setup.bDriven = !W.bFront;
		WheelMotion->AddWheel(Setup);
	}
}

void AApexVehicle::AddPlaceholderWheel(USceneComponent* Spin, bool bLeft)
{
	const float R = WheelRadius;
	const float D = 2.f * R;
	const FRotator Axle(0.f, 0.f, 90.f); // cylinder Z axis -> Y (axle)
	const float Out = bLeft ? -1.f : 1.f;
	AddPart(GetCylinder(), Spin, FVector::ZeroVector, FVector(D, D, TireWidth), Axle, TireMID);
	AddPart(GetCylinder(), Spin, FVector(0.f, Out * 0.8f, 0.f), FVector(D * 0.66f, D * 0.66f, TireWidth + 1.5f), Axle, RimMID);
	// glowing spoke bars: spinning wheels read clearly at night
	AddPart(GetCube(), Spin, FVector(0.f, Out * 1.2f, 0.f), FVector(D * 0.60f, TireWidth + 3.f, R * 0.12f), FRotator::ZeroRotator, AccentMID);
	AddPart(GetCube(), Spin, FVector(0.f, Out * 1.2f, 0.f), FVector(R * 0.12f, TireWidth + 3.f, D * 0.60f), FRotator::ZeroRotator, TrimMID);
}

// =====================================================================================================
// Imported cars (imported_assets.json "cars"): body 1:1 in cm, wheels + calipers at the car.json hubs,
// materials by slot name (MI_Car_<Slot> if authored, else car.json PBR values on the M_Apex_* masters).
// =====================================================================================================
namespace ApexCarPart
{
	constexpr uint8 Body = 0;
	constexpr uint8 WheelFront = 1;
	constexpr uint8 WheelRear = 2;
	constexpr uint8 Caliper = 3;
}

namespace
{
	const FName GParamBaseColor(TEXT("BaseColor"));
	const FName GParamClearCoat(TEXT("ClearCoat"));
	const FName GParamClearCoatRoughness(TEXT("ClearCoatRoughness"));
	const FName GParamFlakeIntensity(TEXT("FlakeIntensity"));
	const FName GParamAccentColor(TEXT("AccentColor"));
	const FName GParamEmissiveColor(TEXT("EmissiveColor"));
	const FName GParamHeat(TEXT("Heat"));
	const FName GParamGlow(TEXT("Glow"));          // M_Apex_BrakeDisc (apex_car_materials.py)
	const FName GParamBraking(TEXT("Braking"));    // M_Apex_CarLight: lerps Intensity -> BrakeIntensity
	const FName GParamPearl(TEXT("Pearl"));        // M_Apex_CarPaint pearlescent rim
	const FName GParamHeatGlow(TEXT("HeatGlow"));  // M_Apex_Exhaust inner pipe glow
	const FName GSlotExhaust(TEXT("Exhaust"));

	/** "vanta" -> "Vanta", "hex_runner" -> "HexRunner": the <Car> part of MI_Car_<Car>_<Slot> (apex_car_materials.py pascal()). */
	FString CarAssetToken(const FString& Id)
	{
		FString Out;
		bool bWordStart = true;
		for (const TCHAR Ch : Id)
		{
			if (!FChar::IsAlnum(Ch))
			{
				bWordStart = true;
				continue;
			}
			Out.AppendChar(bWordStart ? FChar::ToUpper(Ch) : Ch);
			bWordStart = false;
		}
		return Out;
	}
	const FName GSlotBrake(TEXT("Brake"));
	const FLinearColor GDiscHot(1.f, 0.26f, 0.025f);
}

void AApexVehicle::SetupImportedGeometry()
{
	using namespace ApexVeh;
	const FApexCarImport& Imp = *ActiveImport;

	BodyLength = FMath::Max((float)(Imp.BoundsMax.X - Imp.BoundsMin.X), 250.f);
	BodyWidth = FMath::Max(Imp.Width, 140.f);
	BodyHeight = FMath::Max(Imp.Height, 80.f);
	float RadiusSum = 0.f, WidthSum = 0.f, MaxHubX = 1.f, MaxHubY = 1.f;
	for (int32 i = 0; i < 4; ++i)
	{
		RadiusSum += Imp.WheelRadius[i];
		WidthSum += Imp.WheelWidth[i];
		MaxHubX = FMath::Max(MaxHubX, (float)FMath::Abs(Imp.Hub[i].X));
		MaxHubY = FMath::Max(MaxHubY, (float)FMath::Abs(Imp.Hub[i].Y));
	}
	WheelRadius = RadiusSum * 0.25f;
	TireWidth = WidthSum * 0.25f;

	// Same box proportions as the placeholder (so handling and collisions feel the same), with the box bottom kept
	// above the modelled floor. Actor origin = box centre, directly above the car.json pivot (wheelbase midpoint).
	BoxHalfZ = BodyHeight * 0.22f;
	const float BoxBottom = FMath::Max(0.5f * WheelRadius, Imp.GroundClearance + 2.f);
	GroundZ = -BoxHalfZ - BoxBottom;
	WheelRestZ = GroundZ + WheelRadius;
	BumpStopStartCm = FMath::Max(StaticCompression + 2.f, FMath::Min(BumpStopStart, StaticCompression + BoxBottom - BumpStopClearanceMargin));

	for (int32 i = 0; i < 4; ++i)
	{
		FApexWheelState& W = Wheels[i];
		W = FApexWheelState();
		W.bFront = i < 2;
		W.bLeft = (i % 2) == 0;
		W.Radius = Imp.WheelRadius[i];
		W.RestZ = GroundZ + Imp.Hub[i].Z;
		W.AttachLocal = FVector(Imp.Hub[i].X, Imp.Hub[i].Y, W.RestZ + SuspTravel - StaticCompression);
		W.VisualZ = W.RestZ;
	}

	// The body leans on LeanRoot while the wheels stay on VisualRoot: limit the lean so the arch never moves more
	// than ~70% of the modelled arch gap at the axles.
	const float LeanRise = 0.7f * Imp.MaxRaiseCm;
	MaxLeanPitchDeg = FMath::Clamp(FMath::RadiansToDegrees(FMath::Atan(LeanRise / MaxHubX)), 0.4f, 3.f);
	MinLeanPitchDeg = -MaxLeanPitchDeg;
	MaxLeanRollDeg = FMath::Clamp(FMath::RadiansToDegrees(FMath::Atan(LeanRise / MaxHubY)), 0.4f, 4.5f);

	ResolveImportedPaint();
}

void AApexVehicle::ResolveImportedPaint()
{
	const FApexCarImport& Imp = *ActiveImport;
	const FApexCarPaintVariant* Var = Imp.GetPaint(Imp.FindPaint(Paint));
	const FApexCarPaintVariant* Fallback = Var ? Var : Imp.GetPaint(Imp.DefaultPaint);
	// A paint variant brings its own finish and neon; a custom garage colour keeps the default variant's finish.
	PaintBase = Paint;
	PaintMetallic = Fallback ? Fallback->Metallic : 0.6f;
	PaintRoughness = Fallback ? Fallback->Roughness : 0.27f;
	PaintCoat = Fallback ? Fallback->Coat : 1.f;
	PaintAccent = Fallback ? Fallback->Accent : Spec.AccentGlow;
	ResolvedAccentGlow = Fallback ? Fallback->Underglow : Spec.AccentGlow;
	bPaintLivery = Fallback && Fallback->bHasLivery;
	PaintLivery = bPaintLivery ? Fallback->Livery : PaintAccent;
	// Same rule as apex_car_materials.py: variants named "...Pearl..." get the pearlescent rim.
	PaintPearl = (Var && Var->Name.Contains(TEXT("pearl"), ESearchCase::IgnoreCase)) ? 0.45f : 0.f;
}

UMaterialInterface* AApexVehicle::FindCarMaterialInstance(const FString& Short) const
{
	// Per-car instance first (car-specific trim sheets), then the shared one.
	const FString Names[2] = {
		FString::Printf(TEXT("MI_Car_%s_%s"), *CarAssetToken(ActiveImport->Id.ToString()), *Short),
		FString::Printf(TEXT("MI_Car_%s"), *Short),
	};
	for (const FString& Name : Names)
	{
		const FString Path = FString::Printf(TEXT("/Game/NeonApex/Materials/Car/%s.%s"), *Name, *Name);
		if (UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			return M;
		}
	}
	return nullptr;
}

UMaterialInstanceDynamic* AApexVehicle::CreateSlotMaterial(const FString& Short, const FString& Key, uint8 PartKind)
{
	const FApexCarImport& Imp = *ActiveImport;
	const bool bDisc = Key.StartsWith(TEXT("BrakeDisc"));
	const bool bCaliper = PartKind == ApexCarPart::Caliper && Key == TEXT("Caliper");
	const bool bPaint = Short == TEXT("Paint") || Short == TEXT("CarPaint");
	const bool bAccent = Short == TEXT("PaintAccent");
	const bool bLivery = Short == TEXT("PaintLivery");
	const bool bUnderglow = Short == TEXT("NeonUnderglow") || Short == TEXT("Underglow");
	const bool bBrakelight = Short == TEXT("Brakelight");
	const bool bReverse = Short.Contains(TEXT("Reverse"));
	const FApexCarMaterialDef* Def = Imp.Materials.Find(FName(*Short));

	// 1) Authored instance (apex_setup.py: /Game/NeonApex/Materials/Car/MI_Car_<Slot>), with a few aliases.
	UMaterialInterface* MI = nullptr;
	if (bDisc)
	{
		MI = FindCarMaterialInstance(TEXT("BrakeDisc"));
		MI = MI ? MI : FindCarMaterialInstance(TEXT("Brake"));
	}
	else if (bCaliper)
	{
		MI = FindCarMaterialInstance(TEXT("Caliper"));
		MI = MI ? MI : FindCarMaterialInstance(Short);
	}
	else if (bPaint)
	{
		MI = FindCarMaterialInstance(TEXT("CarPaint"));
		MI = MI ? MI : FindCarMaterialInstance(TEXT("Paint"));
	}
	else if (bUnderglow)
	{
		MI = FindCarMaterialInstance(TEXT("NeonUnderglow"));
		MI = MI ? MI : FindCarMaterialInstance(TEXT("Underglow"));
	}
	else
	{
		MI = FindCarMaterialInstance(Short);
	}

	UMaterialInstanceDynamic* MID = MI ? UMaterialInstanceDynamic::Create(MI, this) : nullptr;
	const bool bFromMI = MID != nullptr;
	float EmissiveBase = 0.f;
	if (MID)
	{
		float V = 0.f;
		if (MID->GetScalarParameterValue(FHashedMaterialParameterInfo(ApexConst::ParamEmissive), V))
		{
			EmissiveBase = V;
		}
	}
	else
	{
		// 2) No authored instance: rebuild the slot from car.json values on the shared masters.
		if (bPaint)
		{
			MID = ApexAssets::MakePaint(this, PaintBase, PaintMetallic, PaintRoughness);
		}
		else if (bAccent || bCaliper)
		{
			MID = ApexAssets::MakePaint(this, PaintAccent, Def ? Def->Metallic : 0.4f, Def ? Def->Roughness : 0.3f);
		}
		else if (bUnderglow)
		{
			EmissiveBase = 30.f;
			MID = ApexAssets::MakeGlow(this, ResolvedAccentGlow, EmissiveBase);
		}
		else if (bReverse)
		{
			EmissiveBase = 30.f;
			MID = ApexAssets::MakeGlow(this, FLinearColor(0.9f, 0.95f, 1.f), 0.f);
		}
		else if (Def && Def->bEmissive)
		{
			// car.json strengths are Blender units; these are tuned for M_Apex_Emissive at night.
			EmissiveBase = Short == TEXT("Headlight") ? 40.f
				: Short == TEXT("Taillight") ? 14.f
				: bBrakelight ? 12.f
				: FMath::Clamp(Def->Strength, 2.f, 40.f);
			MID = ApexAssets::MakeGlow(this, Def->Emission, EmissiveBase);
		}
		else if (Short == TEXT("Glass"))
		{
			const FLinearColor C = Def ? Def->Color : FLinearColor(0.01f, 0.014f, 0.03f);
			if (ApexAssets::HasAuthoredMaterial(ApexConst::GlassMaterial))
			{
				MID = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(ApexConst::GlassMaterial), this);
				if (MID)
				{
					MID->SetVectorParameterValue(ApexConst::ParamColor, C);
					MID->SetScalarParameterValue(ApexConst::ParamOpacity, Def ? Def->Alpha : 0.42f);
					MID->SetScalarParameterValue(ApexConst::ParamRoughness, Def ? Def->Roughness : 0.1f);
					MID->SetScalarParameterValue(ApexConst::ParamMetallic, 0.f);
				}
			}
			else
			{
				MID = ApexAssets::MakePaint(this, C, 0.9f, 0.04f);
			}
		}
		else if (Def)
		{
			MID = ApexAssets::MakePaint(this, Def->Color, Def->Metallic, Def->Roughness);
			if (MID && Def->Coat > 0.f)
			{
				MID->SetScalarParameterValue(GParamClearCoat, Def->Coat);
				MID->SetScalarParameterValue(GParamClearCoatRoughness, Def->CoatRoughness);
			}
		}
		else if (bDisc)
		{
			MID = ApexAssets::MakePaint(this, FLinearColor(0.11f, 0.115f, 0.13f), 1.f, 0.42f);
		}
		// else: unknown slot with no data -> keep the material that came with the FBX.
	}
	if (!MID)
	{
		return nullptr;
	}

	// 3) Per-paint / per-car parameters (names shared by M_Apex_Paint and the MI_Car_* masters; unknown names are no-ops).
	if (bPaint)
	{
		MID->SetVectorParameterValue(ApexConst::ParamColor, PaintBase);
		MID->SetVectorParameterValue(GParamBaseColor, PaintBase);
		MID->SetScalarParameterValue(ApexConst::ParamMetallic, PaintMetallic);
		MID->SetScalarParameterValue(ApexConst::ParamRoughness, PaintRoughness);
		MID->SetScalarParameterValue(GParamClearCoat, PaintCoat);
		MID->SetScalarParameterValue(GParamClearCoatRoughness, FMath::Max(Imp.ClearCoatRoughness, 0.11f));   // a mirror-sharp coat prints the mesh and the noise of screen-space rays into every panel
		MID->SetScalarParameterValue(GParamFlakeIntensity, Imp.FlakeIntensity);
		MID->SetVectorParameterValue(GParamAccentColor, PaintAccent);
		MID->SetScalarParameterValue(GParamPearl, PaintPearl);
	}
	else if (bAccent || bCaliper)
	{
		MID->SetVectorParameterValue(ApexConst::ParamColor, PaintAccent);
		MID->SetVectorParameterValue(GParamBaseColor, PaintAccent);
	}
	else if (bLivery && bPaintLivery)
	{
		// Third paint of the variant (livery panels); the instance keeps its car.json finish.
		MID->SetVectorParameterValue(ApexConst::ParamColor, PaintLivery);
		MID->SetVectorParameterValue(GParamBaseColor, PaintLivery);
		MID->SetVectorParameterValue(GParamAccentColor, PaintLivery);
	}
	else if (bUnderglow)
	{
		MID->SetVectorParameterValue(ApexConst::ParamColor, ResolvedAccentGlow);
		MID->SetVectorParameterValue(GParamEmissiveColor, ResolvedAccentGlow);
	}

	if (bDisc)
	{
		const int32 Axle = Key.EndsWith(TEXT("_F")) ? 0 : 1;
		DiscMID[Axle] = MID;
		bDiscFromMI[Axle] = bFromMI;
		DiscHeat[Axle] = -1.f;
	}
	if (bBrakelight)
	{
		BrakelightMID = MID;
		bBrakelightFromMI = bFromMI;
		BrakelightBase = EmissiveBase > 0.f ? EmissiveBase : 12.f;
		// car.json brake_strength / strength (4.0 / 1.2 on the first car); the fallback glow gets extra punch.
		const float Ratio = (Def && Def->Strength > 0.f && Def->BrakeStrength > 0.f) ? Def->BrakeStrength / Def->Strength : 3.f;
		BrakelightBoost = FMath::Max(Ratio, 1.5f) * (bFromMI ? 1.f : 1.5f);
		BrakelightLevel = -1.f;
	}
	if (bReverse)
	{
		ReverseMID = MID;
		ReverseBase = EmissiveBase > 0.f ? EmissiveBase : 30.f;
		ReverseLevel = 0.f;
		MID->SetScalarParameterValue(ApexConst::ParamEmissive, 0.f);
	}
	return MID;
}

UMaterialInterface* AApexVehicle::GetSlotMaterial(FName SlotName, uint8 PartKind)
{
	FString Short = SlotName.ToString();
	Short.RemoveFromStart(TEXT("M_"));
	// Importers may suffix duplicate slots ("M_Trim_001", "M_Trim.001").
	while (Short.Len() > 0 && (FChar::IsDigit(Short[Short.Len() - 1]) || Short[Short.Len() - 1] == TEXT('_') || Short[Short.Len() - 1] == TEXT('.')))
	{
		Short.LeftChopInline(1);
	}
	if (Short.IsEmpty())
	{
		return nullptr;
	}
	FString Key = Short;
	if (Short == TEXT("Brake") && (PartKind == ApexCarPart::WheelFront || PartKind == ApexCarPart::WheelRear))
	{
		Key = PartKind == ApexCarPart::WheelFront ? TEXT("BrakeDisc_F") : TEXT("BrakeDisc_R"); // glows per axle
	}
	else if (PartKind == ApexCarPart::Caliper && Short == TEXT("PaintAccent"))
	{
		Key = TEXT("Caliper");
	}
	const FName KeyName(*Key);
	if (const TObjectPtr<UMaterialInstanceDynamic>* Found = SlotMIDs.Find(KeyName))
	{
		return Found->Get();
	}
	UMaterialInstanceDynamic* MID = CreateSlotMaterial(Short, Key, PartKind);
	SlotMIDs.Add(KeyName, MID);
	return MID;
}

UStaticMeshComponent* AApexVehicle::AddImportedMesh(UStaticMesh* Mesh, USceneComponent* Parent, const FVector& Loc, const FVector& Scale, uint8 PartKind)
{
	if (!Mesh || !Parent)
	{
		return nullptr;
	}
	UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
	C->SetStaticMesh(Mesh);
	C->SetMobility(EComponentMobility::Movable);
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetGenerateOverlapEvents(false);
	C->SetCanEverAffectNavigation(false);
	C->bReceivesDecals = false;
	// Nine moving parts a car: out of the Lumen scene and the distance fields (Epic quality only; the paint is lit all the same).
	C->bAffectDynamicIndirectLighting = false;
	C->bAffectDistanceFieldLighting = false;
	if (PartKind == ApexCarPart::Caliper)
	{
		C->CastShadow = false; // tucked inside the rim
	}
	C->SetupAttachment(Parent);
	C->SetRelativeLocation(Loc);
	C->SetRelativeScale3D(Scale);
	const TArray<FName> Slots = C->GetMaterialSlotNames();
	for (int32 i = 0; i < Slots.Num(); ++i)
	{
		if (UMaterialInterface* M = GetSlotMaterial(Slots[i], PartKind))
		{
			C->SetMaterial(i, M);
		}
	}
	C->RegisterComponent();
	BuiltComponents.Add(C);
	return C;
}

void AApexVehicle::BuildImportedCar()
{
	const FApexCarImport& Imp = *ActiveImport;

	// Body: car.json space is the mesh space (cm, pivot at the ground under the wheelbase midpoint), so scale 1.
	AddImportedMesh(ImportedBodyMesh, LeanRoot, FVector(0.f, 0.f, GroundZ), FVector::OneVector, ApexCarPart::Body);

	UStaticMesh* WheelMeshes[4] = { nullptr, nullptr, nullptr, nullptr };
	bool bMissingWheel = false;
	for (int32 i = 0; i < 4; ++i)
	{
		WheelMeshes[i] = Imp.WheelMesh[i].IsEmpty() ? nullptr : ApexAssets::LoadMesh(*Imp.WheelMesh[i]);
		bMissingWheel |= WheelMeshes[i] == nullptr;
	}
	if (bMissingWheel)
	{
		// Placeholder tyres for any wheel mesh that did not import.
		UE_LOG(LogApex, Warning, TEXT("ApexVehicle: %s has no wheel meshes in imported_assets.json, placeholder wheels drawn"), *GetName());
		TireMID = ApexAssets::MakePaint(this, FLinearColor(0.012f, 0.012f, 0.012f), 0.0f, 0.9f);
		RimMID = ApexAssets::MakePaint(this, FLinearColor(0.42f, 0.44f, 0.48f), 0.95f, 0.18f);
		AccentMID = ApexAssets::MakeGlow(this, ResolvedAccentGlow, 14.f);
		TrimMID = ApexAssets::MakePaint(this, FLinearColor(0.018f, 0.018f, 0.022f), 0.3f, 0.55f);
	}

	for (int32 i = 0; i < 4; ++i)
	{
		const FApexWheelState& W = Wheels[i];

		// Steer node: suspension travel + steering (calipers live here, so they never spin).
		USceneComponent* Steer = NewObject<USceneComponent>(this);
		Steer->SetupAttachment(VisualRoot);
		Steer->SetRelativeLocation(FVector(W.AttachLocal.X, W.AttachLocal.Y, W.RestZ));
		Steer->RegisterComponent();
		BuiltComponents.Add(Steer);
		WheelSteerNodes.Add(Steer);

		// Spin node: wheel spin about the (cambered) axle. Camber is a static roll about the hub applied outside the
		// spin (local = Camber * Spin), so a cambered wheel spins about its tilted axle.
		USceneComponent* Spin = NewObject<USceneComponent>(this);
		Spin->SetupAttachment(Steer);
		Spin->SetRelativeRotation(Imp.WheelCamber[i]);
		Spin->RegisterComponent();
		BuiltComponents.Add(Spin);
		WheelSpinNodes.Add(Spin);

		if (WheelMeshes[i])
		{
			// Wheel meshes pivot at the hub; left/right meshes as shipped, or the left one mirrored.
			const FVector Scale = Imp.bWheelMirrored[i] ? FVector(1.f, -1.f, 1.f) : FVector::OneVector;
			TyreMeshes.Add(AddImportedMesh(WheelMeshes[i], Spin, FVector::ZeroVector, Scale, W.bFront ? ApexCarPart::WheelFront : ApexCarPart::WheelRear));
		}
		else
		{
			TyreMeshes.Add(nullptr);
			AddPlaceholderWheel(Spin, W.bLeft);
		}

		// Turning wheel: spin speed, slip and the spinning-rim art (ApexWheelMotion).
		FApexWheelSetup Setup;
		Setup.Modelled = TyreMeshes.Last();
		Setup.StillParent = Steer;
		Setup.StillLocal = FTransform(Imp.WheelCamber[i]);
		Setup.bRight = !W.bLeft;
		Setup.Radius = W.Radius;
		Setup.bDriven = !W.bFront;
		WheelMotion->AddWheel(Setup);

		// Calipers pivot at the hub too, with their angle around the disc baked into the mesh (car.json angle_deg).
		if (!Imp.CaliperMesh[i].IsEmpty())
		{
			if (UStaticMesh* CaliperMesh = ApexAssets::LoadMesh(*Imp.CaliperMesh[i]))
			{
				if (UStaticMeshComponent* Caliper = AddImportedMesh(CaliperMesh, Steer, Imp.CaliperPos[i] - Imp.Hub[i], FVector::OneVector, ApexCarPart::Caliper))
				{
					Caliper->SetRelativeRotation(Imp.WheelCamber[i]); // same camber as its wheel, but no spin
				}
			}
		}
	}
}

void AApexVehicle::UpdateImportedLights(const FApexDriveFrame& F)
{
	const bool bReversing = IsReversing();
	const bool bBraking = !bWrecked && bInputEnabled && ((BrakeInput > 0.1f && !bReversing) || bHandbrakeInput);
	BrakeGlowAlpha = FMath::FInterpTo(BrakeGlowAlpha, bBraking ? 1.f : 0.f, F.Dt, bBraking ? 30.f : 9.f);
	if (BrakelightMID && bBrakelightFromMI)
	{
		// M_Apex_CarLight: "Braking" 0..1 blends Intensity -> BrakeIntensity (car.json strength -> brake_strength).
		if (FMath::Abs(BrakeGlowAlpha - BrakelightLevel) > 0.03f || (BrakeGlowAlpha == 0.f && BrakelightLevel != 0.f))
		{
			BrakelightLevel = BrakeGlowAlpha;
			BrakelightMID->SetScalarParameterValue(GParamBraking, BrakeGlowAlpha);
		}
	}
	else if (BrakelightMID)
	{
		const float Strength = BrakelightBase * FMath::Lerp(1.f, BrakelightBoost, BrakeGlowAlpha);
		if (FMath::Abs(Strength - BrakelightLevel) > BrakelightBase * 0.04f)
		{
			BrakelightLevel = Strength;
			BrakelightMID->SetScalarParameterValue(ApexConst::ParamEmissive, Strength);
		}
	}
	if (ReverseMID)
	{
		const float Strength = bReversing ? ReverseBase : 0.f;
		if (!FMath::IsNearlyEqual(Strength, ReverseLevel))
		{
			ReverseLevel = Strength;
			ReverseMID->SetScalarParameterValue(ApexConst::ParamEmissive, Strength);
		}
	}
}

bool AApexVehicle::IsReversing() const
{
	return bInputEnabled && !bWrecked && !bPreviewMode && BrakeInput > 0.1f && GetForwardSpeedKmh() < -2.f;
}

void AApexVehicle::SetBrakeDiscHeat(float Front01, float Rear01)
{
	const float Heat[2] = { FMath::Clamp(Front01, 0.f, 1.f), FMath::Clamp(Rear01, 0.f, 1.f) };
	for (int32 Axle = 0; Axle < 2; ++Axle)
	{
		UMaterialInstanceDynamic* MID = DiscMID[Axle];
		if (!MID || FMath::Abs(Heat[Axle] - DiscHeat[Axle]) < 0.01f)
		{
			continue;
		}
		DiscHeat[Axle] = Heat[Axle];
		if (bDiscFromMI[Axle])
		{
			// M_Apex_BrakeDisc (apex_car_materials.py) glows from scalar "Glow" 0..1; "Heat" is kept as an alias.
			MID->SetScalarParameterValue(GParamGlow, Heat[Axle]);
			MID->SetScalarParameterValue(GParamHeat, Heat[Axle]);
			continue;
		}
		// M_Apex_Paint fallback: emissive = Color * EmissiveStrength, so shift the colour to hot orange as it glows.
		const FApexCarMaterialDef* Def = ActiveImport ? ActiveImport->Materials.Find(GSlotBrake) : nullptr;
		const FLinearColor Cool = Def ? Def->Color : FLinearColor(0.11f, 0.115f, 0.13f);
		const float Glow = FMath::SmoothStep(0.2f, 1.f, Heat[Axle]);
		MID->SetVectorParameterValue(ApexConst::ParamColor, FMath::Lerp(Cool, GDiscHot, Glow));
		MID->SetScalarParameterValue(ApexConst::ParamEmissive, 22.f * Glow * Glow);
	}
}

void AApexVehicle::SetExhaustHeat(float Heat01)
{
	const float Heat = FMath::Clamp(Heat01, 0.f, 1.f);
	if (FMath::Abs(Heat - ExhaustHeat) < 0.02f && !(Heat == 0.f && ExhaustHeat > 0.f))
	{
		return;
	}
	ExhaustHeat = Heat;
	if (const TObjectPtr<UMaterialInstanceDynamic>* Found = SlotMIDs.Find(GSlotExhaust))
	{
		if (UMaterialInstanceDynamic* MID = Found->Get())
		{
			MID->SetScalarParameterValue(GParamHeatGlow, Heat); // no-op on the M_Apex_Paint fallback
		}
	}
}

void AApexVehicle::SetPreviewWheelSteer(float Deg)
{
	PreviewSteerDeg = FMath::Clamp(Deg, -35.f, 35.f);
	if (!bPreviewMode)
	{
		return;
	}
	for (int32 i = 0; i < WheelSteerNodes.Num() && i < 4; ++i)
	{
		FApexWheelState& W = Wheels[i];
		W.SteerDeg = W.bFront ? PreviewSteerDeg : 0.f;
		WheelSteerNodes[i]->SetRelativeLocationAndRotation(FVector(W.AttachLocal.X, W.AttachLocal.Y, W.RestZ), FRotator(0.f, W.SteerDeg, 0.f));
	}
}

// =====================================================================================================
// Camera
// =====================================================================================================

void AApexVehicle::ApplyCameraPreset(bool bSnap)
{
	if (!SpringArm)
	{
		return;
	}
	const float SizeScale = FMath::Clamp(BodyLength / 460.f, 0.8f, 1.25f);
	switch (CameraPreset)
	{
	case EApexCameraPreset::ChaseFar:
		BaseArmLength = 820.f * SizeScale;
		SpringArm->TargetOffset = FVector(0.f, 0.f, 235.f * SizeScale);
		SpringArm->SetRelativeLocation(FVector::ZeroVector);
		SpringArm->bEnableCameraLag = true;
		SpringArm->CameraLagSpeed = 11.f;
		SpringArm->CameraLagMaxDistance = 260.f;
		CameraBasePitch = -11.f;
		CameraInterpSpeed = 8.f;
		break;
	case EApexCameraPreset::Hood:
		BaseArmLength = 0.f;
		SpringArm->TargetOffset = FVector::ZeroVector;
		SpringArm->SetRelativeLocation(FVector(BodyLength * 0.17f, 0.f, GroundZ + BodyHeight * 0.84f));
		SpringArm->bEnableCameraLag = false;
		CameraBasePitch = -3.f;
		CameraInterpSpeed = 30.f;
		break;
	case EApexCameraPreset::ChaseNear:
	default:
		// Low and close (docs/REFERENCE.md: about roof height, the car fills a fifth of the frame): from 2.5 m up and 8 m back
		// the car was seen from above, with nothing under it. The lens rides 55 cm over the roof, so the road still reads.
		CameraBasePitch = -8.f;
		BaseArmLength = 560.f * SizeScale;
		SpringArm->TargetOffset = FVector(0.f, 0.f, GroundZ + BodyHeight + 55.f + BaseArmLength * FMath::Sin(FMath::DegreesToRadians(CameraBasePitch)));
		SpringArm->SetRelativeLocation(FVector::ZeroVector);
		SpringArm->bEnableCameraLag = true;
		SpringArm->CameraLagSpeed = 13.f;
		SpringArm->CameraLagMaxDistance = 60.f;   // at speed the lag sits at this cap: 220 cm shrank the car to 13% of the frame
		CameraInterpSpeed = 9.f;
		break;
	}
	if (Camera)
	{
		Camera->SetFieldOfView(CameraPreset == EApexCameraPreset::ChaseNear ? 84.f : 90.f);   // base; the FX component adds speed and nitro
	}
	SpringArm->TargetArmLength = BaseArmLength;
	SpringArm->ProbeSize = 20.f;     // the corners of a wide view reach further out than the lens
	BaseTargetOffset = SpringArm->TargetOffset;
	CameraArmFrac = 1.f;
	CameraRaise = 0.f;
	if (bSnap)
	{
		bCameraRotationInit = false;
	}
}

void AApexVehicle::CycleCamera()
{
	CameraPreset = (EApexCameraPreset)(((uint8)CameraPreset + 1) % 3);
	if (bCameraHeld)
	{
		return; // wreck camera is pinned in world space; RestoreCameraAfterWreck applies the new preset
	}
	ApplyCameraPreset(true);
}

// =====================================================================================================
// Inputs and simple setters
// =====================================================================================================

void AApexVehicle::SetThrottle(float V) { ThrottleInput = FMath::Clamp(V, 0.f, 1.f); }
void AApexVehicle::SetSteering(float V) { SteerInput = FMath::Clamp(V, -1.f, 1.f); }
void AApexVehicle::SetBrake(float V) { BrakeInput = FMath::Clamp(V, 0.f, 1.f); }
void AApexVehicle::SetHandbrake(bool b) { bHandbrakeInput = b; }
void AApexVehicle::SetNitroHeld(bool b) { bNitroHeldInput = b; }
void AApexVehicle::SetAirRoll(float V) { AirRollInput = FMath::Clamp(V, -1.f, 1.f); }

void AApexVehicle::SetTopSpeedMultiplier(float Mult) { TopSpeedMultiplier = FMath::Clamp(Mult, 0.8f, 1.2f); }

void AApexVehicle::SetInputEnabled(bool b)
{
	if (bInputEnabled == b)
	{
		return;
	}
	bInputEnabled = b;
	GoTime = b && GetWorld() ? GetWorld()->GetTimeSeconds() : GoTime;
	if (!b)
	{
		if (NitroTier != EApexNitroTier::Shockwave)
		{
			NitroTier = EApexNitroTier::Off;
		}
		if (bDrifting)
		{
			EndDrift(true);
		}
		FlushDriftChain(true);
	}
	bPrevNitroHeld = false;
}

void AApexVehicle::AddNitro(float Amount01)
{
	if (bPreviewMode)
	{
		return;
	}
	Stats.NitroGained += Amount01;
	NitroAmount = FMath::Clamp(NitroAmount + Amount01, 0.f, 1.f);
}

void AApexVehicle::ApplyBoostPad(float ExtraSpeedKmh, float Seconds)
{
	if (bPreviewMode || bWrecked)
	{
		return;
	}
	const float ExtraCms = FMath::Max(ExtraSpeedKmh, 0.f) * ApexConst::KmhToCms;
	BoostPadExtraCms = FMath::Max(BoostPadExtraCms * (BoostPadTimer > 0.f ? 1.f : 0.f), ExtraCms);
	BoostPadTimer = FMath::Max(BoostPadTimer, Seconds);
	// Instant kick of ~40% of the extra speed along the heading; the rest comes from the raised cap + accel.
	if (Body && Body->IsSimulatingPhysics())
	{
		const FVector Fwd = GetActorForwardVector();
		Body->AddImpulse(Fwd * ExtraCms * 0.4f, NAME_None, true);
	}
	FireScore(EApexScoreEvent::BoostPad, ExtraSpeedKmh);
}

bool AApexVehicle::UsesLegacyAirControl() const
{
	return bOldLaunch || ApexVeh::OldAirControlAll();
}

FVector AApexVehicle::RampSpinForBody(const FVector& WorldSpin, const FVector& Forward) const
{
	// The ramp gives a world-space impulse along its direction. Only the
	// component about the actual car's long axis is a barrel roll.
	return UsesLegacyAirControl() ? WorldSpin : Forward * FVector::DotProduct(WorldSpin, Forward);
}

void AApexVehicle::AddAirSpin(const FVector& AngularVelDeg)
{
	if (bPreviewMode || bWrecked || !Body || !Body->IsSimulatingPhysics())
	{
		return;
	}
	if (AirTime > 0.f && !bOldLaunch && AirLog.RampDeg < ApexVeh::RollRampMinDeg)
	{
		return; // hopping past the ramp, not off it
	}
	if ((NumWheelsOnGround > 0 || AirTime <= 0.f) && !bOldLaunch)
	{
		// The barrel-roll trigger sits over the lip, so it usually fires while the rear wheels are still on the
		// ramp: the springs and the ground damping then ate most of the spin (rolls stalled near 90 deg and the cars
		// landed on their sides). Hold it and apply it the moment the last wheel leaves.
		PendingAirSpin = AngularVelDeg;
		PendingAirSpinTimer = 0.5f;
		return;
	}
	AirSpinAssistTimer = 1.6f; // suspend air auto-levelling / damping so the spin carries through
	Body->SetPhysicsAngularVelocityInDegrees(RampSpinForBody(AngularVelDeg, Body->GetComponentTransform().GetRotation().GetForwardVector()), true);
	bAirRollAssisted = NumWheelsOnGround == 0;
	bAirRampMomentum = bAirRollAssisted && !UsesLegacyAirControl();
	if (bAirRollAssisted)
	{
		TakeoffClampTimer = 0.f; // ramp rolls keep the ramp's own launch (see UpdateAirState)
	}
}

float AApexVehicle::GetSpeedKmh() const
{
	return Body ? Body->GetPhysicsLinearVelocity().Size() * ApexConst::CmsToKmh : 0.f;
}

float AApexVehicle::GetForwardSpeedKmh() const
{
	return Body ? FVector::DotProduct(Body->GetPhysicsLinearVelocity(), GetActorForwardVector()) * ApexConst::CmsToKmh : 0.f;
}

float AApexVehicle::GetTopSpeedKmh() const
{
	return TopSpeedCms * TopSpeedMultiplier * ApexConst::CmsToKmh;
}

bool AApexVehicle::IsPerfectWindowOpen() const
{
	if (NitroTier != EApexNitroTier::Off || bWrecked || NitroAmount <= 0.02f)
	{
		return false;
	}
	const UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}
	const float T = World->GetTimeSeconds() - NitroReleaseTime;
	return T >= ApexVeh::PerfectWindowOpen && T <= ApexVeh::PerfectWindowClose;
}

bool AApexVehicle::IsWheelSkidding(int32 i) const
{
	// Asked for by the driving model (drift, brakes), or the tread really is sliding (wheelspin, touchdown scrub).
	return (i >= 0 && i < 4) ? (Wheels[i].bGrounded && (Wheels[i].bSkidding || (!bWrecked && WheelMotion->IsSlipping(i)))) : false;
}

FVector AApexVehicle::GetWheelContactPoint(int32 i) const
{
	if (i < 0 || i >= 4)
	{
		return GetActorLocation();
	}
	if (Wheels[i].bGrounded)
	{
		return Wheels[i].ContactPoint;
	}
	const FApexWheelState& W = Wheels[i];
	return GetActorTransform().TransformPosition(FVector(W.AttachLocal.X, W.AttachLocal.Y, W.VisualZ - W.Radius));
}

void AApexVehicle::FireScore(EApexScoreEvent Event, float Value)
{
	OnScoreEvent.Broadcast(Event, Value);
}

AApexTrack* AApexVehicle::GetTrack()
{
	if (AApexTrack* T = CachedTrack.Get())
	{
		return T;
	}
	if (TrackLookupCooldown <= 0.f)
	{
		TrackLookupCooldown = 1.f; // tolerate a missing track without searching every frame
		CachedTrack = AApexTrack::Get(this);
	}
	return CachedTrack.Get();
}

// =====================================================================================================
// Preview / ghost
// =====================================================================================================

void AApexVehicle::SetPreviewMode(bool b)
{
	bPreviewMode = b;
	if (!Body)
	{
		return;
	}
	if (b)
	{
		Body->SetSimulatePhysics(false);
		Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		bInputEnabled = false;
		bWrecked = false;
		NitroTier = EApexNitroTier::Off;
		bDrifting = false;
		if (Camera) { Camera->Deactivate(); }
		if (SpringArm) { SpringArm->SetComponentTickEnabled(false); }
		// Engine audio keeps running: UApexEngineAudioComponent drops to PreviewVolumeScale when not simulating.
		if (VisualRoot) { VisualRoot->SetVisibility(true, true); }
		BodyLift = 0.f;
		WheelMotion->Rest();
		LeanRoot->SetRelativeLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator);
		for (int32 i = 0; i < WheelSteerNodes.Num() && i < 4; ++i)
		{
			FApexWheelState& W = Wheels[i];
			W.VisualZ = W.RestZ;
			W.SteerDeg = W.bFront ? PreviewSteerDeg : 0.f;
			WheelSteerNodes[i]->SetRelativeLocationAndRotation(FVector(W.AttachLocal.X, W.AttachLocal.Y, W.RestZ), FRotator(0.f, W.SteerDeg, 0.f));
		}
	}
	else
	{
		Body->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Body->SetSimulatePhysics(true);
		bInputEnabled = true;
		const bool bUseCamera = bIsPlayer;
		if (Camera && bUseCamera) { Camera->Activate(); }
		if (SpringArm) { SpringArm->SetComponentTickEnabled(bUseCamera); }
		ResetDynamicState();
	}
}

void AApexVehicle::SetGhosted(bool b)
{
	bGhosted = b;
	GhostTimer = 0.f; // manual unless the respawn path sets a duration right after
	if (Body)
	{
		const ECollisionResponse R = b ? ECR_Ignore : ECR_Block;
		Body->SetCollisionResponseToChannel(ECC_PhysicsBody, R);   // other AApexVehicle bodies (profile ApexVehicle)
		Body->SetCollisionResponseToChannel(ECC_Vehicle, R);
		Body->SetCollisionResponseToChannel(ECC_Pawn, R);
		// CONTRACT-REQUEST: traffic collision object type. If AApexTrafficCar uses WorldDynamic we cannot ignore it
		// here without also ignoring dynamic track pieces; ghosted cars skip takedown/wreck logic against traffic instead.
	}
}

// =====================================================================================================
// Wreck / respawn / teleport
// =====================================================================================================

void AApexVehicle::Wreck(AActor* InstigatorActor)
{
	if (bWrecked || bPreviewMode || bGhosted || !Body)
	{
		return;
	}
	if (ApexVeh::AirLogOn())
	{
		const float Now = GetWorld()->GetTimeSeconds();
		if (bIsAirborne || NumWheelsOnGround == 0)
		{
			UE_LOG(LogApex, Warning, TEXT("ApexAir: '%s'%s%s WRECK in the air %.2f s after takeoff (launch %.1f deg off a %.1f deg ramp)"), *RacerName.ToString(),
				bIsPlayer ? TEXT(" (player)") : TEXT(""), bOldLaunch ? TEXT(" [old]") : TEXT(""), AirTime, AirLog.LaunchDeg, AirLog.RampDeg);
		}
		else if (Now - LastLandingTime < 2.f)
		{
			UE_LOG(LogApex, Warning, TEXT("ApexAir: '%s'%s%s WRECK %.2f s after touchdown"), *RacerName.ToString(), bIsPlayer ? TEXT(" (player)") : TEXT(""), bOldLaunch ? TEXT(" [old]") : TEXT(""), Now - LastLandingTime);
		}
	}
	bWrecked = true;
	AirCompletedRolls = 0;
	StuntLanding = {};
	Grudge = Cast<AApexVehicle>(InstigatorActor);
	StaggerTime = 0.f;
	++Stats.Wrecks;
	LastWreckTime = GetWorld()->GetTimeSeconds();
	bRighting = false;
	DownTime = TroubleTime = 0.f;
	WreckTimer = bIsPlayer ? ApexVeh::WreckRealSeconds : ApexVeh::WreckDuration;
	PreWreckSpeedKmh = FMath::Max(GetSpeedKmh(), (float)PreHitVelocity.Size() * ApexConst::CmsToKmh);
	const AApexTrack* WreckTrack = GetTrack();
	WreckSpot = bHasLastGood && (!WreckTrack || bOffTrackNow || WreckTrack->IsOffTrack(GetActorLocation())) ? LastGoodLocation : GetActorLocation();
	NitroTier = EApexNitroTier::Off;
	ShockwaveTimer = 0.f;
	BoostPadTimer = 0.f;
	if (bDrifting)
	{
		EndDrift(false);
	}
	FlushDriftChain(false);

	// Tumble: keep some momentum, pop up, spin hard. Push away from whoever hit us.
	FVector V = Body->GetPhysicsLinearVelocity() * 0.6f;
	V.Z = FMath::Max(V.Z, 0.f) + FMath::FRandRange(550.f, 800.f);
	if (InstigatorActor)
	{
		const FVector Away = (GetActorLocation() - InstigatorActor->GetActorLocation()).GetSafeNormal2D();
		if (const AApexVehicle* Racer = Cast<AApexVehicle>(InstigatorActor))
		{
			// Carried along by the car that hit it, and thrown to one side: the takedown happens in front of the winner, not under it.
			const FVector Hit = Racer->GetVelocityBeforeHit();
			const float Off = (float)FVector::DotProduct(Away, GetActorRightVector());
			const float Keep = (float)V.Z;
			V = FMath::Lerp(V, Hit * 0.96f, 0.85f) + GetActorRightVector() * ((FMath::Abs(Off) > 0.1f ? FMath::Sign(Off) : (FMath::RandBool() ? 1.f : -1.f)) * 420.f);
			V.Z = Keep;
			// Nobody is stopped by it, and nobody shoves it about, until it is back on the road.
			Body->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Ignore);
			Body->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Ignore);
		}
		V += Away * 650.f;
	}
	Body->SetPhysicsLinearVelocity(V);
	const FVector Fwd = GetActorForwardVector();
	const FVector Up = GetActorUpVector();
	const float RollSign = FMath::RandBool() ? 1.f : -1.f;
	const FVector Spin = Fwd * RollSign * FMath::FRandRange(260.f, 420.f) + Up * FMath::FRandRange(-220.f, 220.f) + GetActorRightVector() * FMath::FRandRange(-120.f, 120.f);
	Body->SetPhysicsAngularVelocityInDegrees(Spin);

	if (bIsPlayer)
	{
		StartSlowMo(0.3f, 0.6f);
		// The camera lets go of the car and follows the wreck down the road (UpdateWreckCamera). We move the spring arm (not the camera: the FX
		// component owns the camera's relative transform for shake / pull-in deltas).
		if (Camera && Camera->IsActive() && SpringArm)
		{
			HeldCameraLocation = Camera->GetComponentLocation();
			WreckCamDir = PreHitVelocity.SizeSquared2D() > FMath::Square(500.f) ? PreHitVelocity.GetSafeNormal2D() : GetActorForwardVector().GetSafeNormal2D();
			ShowHiddenCars();
			SpringArm->SetUsingAbsoluteLocation(true);
			SpringArm->bEnableCameraLag = false;
			SpringArm->bDoCollisionTest = false;
			SpringArm->TargetArmLength = 0.f;
			SpringArm->TargetOffset = FVector::ZeroVector;
			SpringArm->SetWorldLocation(HeldCameraLocation);
			bCameraHeld = true;
		}
	}

	FireScore(EApexScoreEvent::Wrecked, 0.f);
	OnWrecked.Broadcast(InstigatorActor);
}

void AApexVehicle::RestoreCameraAfterWreck()
{
	if (bCameraHeld && SpringArm)
	{
		SpringArm->SetUsingAbsoluteLocation(false);
		SpringArm->bDoCollisionTest = bIsPlayer && !bPreviewMode;
		bCameraHeld = false;
		ApplyCameraPreset(true); // restores relative location, arm length, offset and lag
	}
	bCameraHeld = false;
}

void AApexVehicle::RequestRespawn()
{
	// No respawns before GO / after the finish (prevents "respawn-jumping" off the grid).
	if (bPreviewMode || bWrecked || !bInputEnabled || RespawnCooldown > 0.f)
	{
		return;
	}
	++Stats.Resets;
	RespawnNow(FMath::Clamp(LastGoodSpeed * ApexConst::CmsToKmh * 0.6f, 100.f, 200.f));
}

bool AApexVehicle::ComputeRespawnTransform(FTransform& OutT)
{
	AApexTrack* Track = GetTrack();
	// A wreck goes back to where it was hit, however far the shell slid. A reset: where the car is, while it is still over the road;
	// otherwise where it last drove properly.
	const FVector From = bWrecked ? WreckSpot : bHasLastGood && (!Track || bOffTrackNow || Track->IsOffTrack(GetActorLocation())) ? LastGoodLocation : GetActorLocation();
	if (Track)
	{
		float Dist = Track->GetDistanceAlongTrack(From);
		const float LapLen = Track->GetLapLength();
		// Never respawn on a ramp face or just before a jump at low speed (you'd fall in the gap again):
		// skip forward past the jump instead. A free jump beats a failed one.
		for (int32 Guard = 0; Guard < 4 && Track->IsJumpAhead(Dist, 3000.f); ++Guard)
		{
			Dist = FMath::Fmod(Dist + 3000.f, FMath::Max(LapLen, 1.f));
		}
		OutT = Track->GetRespawnTransform(Dist);
		// In a gap between whoever is there: the centre, or 3.5 m to either side of it (a wreck: round the line it was on).
		const FVector Right = OutT.GetRotation().GetRightVector();
		const float Line = bWrecked ? FMath::Clamp((float)FVector::DotProduct(From - OutT.GetLocation(), Right), -ApexVeh::WreckRestartLateral, ApexVeh::WreckRestartLateral) : 0.f;
		const FVector Centre = OutT.GetLocation() + Right * Line;
		float BestRoom = -1.f;
		for (const float Side : { 0.f, 350.f, -350.f })
		{
			if (FMath::Abs(Line + Side) > ApexVeh::WreckRestartLateral) { continue; }
			const FVector At = Centre + Right * Side;
			float Room = 1500.f;
			for (const FApexProximityEntry& E : Proximity)
			{
				if (const AActor* Other = E.Actor.Get())
				{
					Room = FMath::Min(Room, (float)FVector::Dist2D(Other->GetActorLocation(), At));
				}
			}
			if (Room > BestRoom + 50.f)
			{
				BestRoom = Room;
				OutT.SetLocation(At);
			}
		}
	}
	else if (bHasLastGood)
	{
		OutT = LastGoodTransform;
		FRotator R = OutT.Rotator();
		R.Pitch = 0.f;
		R.Roll = 0.f;
		OutT.SetRotation(R.Quaternion());
	}
	else
	{
		return false;
	}

	// Settle on whatever surface is actually there (ramps, landing slopes) without going onto tunnel roofs.
	if (UWorld* World = GetWorld())
	{
		const FVector Up = OutT.GetRotation().GetUpVector();
		const FVector Start = OutT.GetLocation() + Up * 450.f;
		const FVector End = OutT.GetLocation() - Up * 600.f;
		FHitResult Hit;
		if (World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, TraceParams) && Hit.ImpactNormal.Z > 0.5f)
		{
			OutT.SetLocation(Hit.ImpactPoint + Hit.ImpactNormal * (-GroundZ + 12.f));
			return true;
		}
	}
	OutT.SetLocation(OutT.GetLocation() + FVector(0.f, 0.f, -GroundZ + 30.f));
	return true;
}

void AApexVehicle::RespawnNow(float SpeedKmh)
{
	FTransform T;
	if (!ComputeRespawnTransform(T))
	{
		T = GetActorTransform();
		T.SetLocation(T.GetLocation() + FVector(0.f, 0.f, 200.f));
		FRotator R = T.Rotator();
		R.Pitch = R.Roll = 0.f;
		T.SetRotation(R.Quaternion());
	}

	const float Ghost = bWrecked ? ApexVeh::WreckGhostDuration : ApexVeh::GhostDuration;
	bWrecked = false;
	WreckTimer = 0.f;
	RestoreCameraAfterWreck();

	TeleportTo(T, false);
	if (Body && Body->IsSimulatingPhysics())
	{
		float Cms = FMath::Min(SpeedKmh * ApexConst::KmhToCms, TopSpeedCms * 0.6f);
		if (const AApexTrack* Track = GetTrack())
		{
			Cms = FMath::Min(Cms, FMath::Max(Track->GetRecommendedSpeedKmh(Track->GetDistanceAlongTrack(T.GetLocation())) * 0.9f, 70.f) * ApexConst::KmhToCms);
		}
		Body->SetPhysicsLinearVelocity(T.GetRotation().GetForwardVector() * Cms);
	}

	SetGhosted(true);
	GhostTimer = Ghost;
	RespawnCooldown = 1.0f;
	RunUpTimer = ApexVeh::RunUpSeconds;
	OnRespawned.Broadcast();
}

void AApexVehicle::TeleportTo(const FTransform& T, bool bKeepSpeed)
{
	if (!Body)
	{
		return;
	}
	const float KeptSpeed = bKeepSpeed ? FMath::Max(FVector::DotProduct(Body->GetPhysicsLinearVelocity(), GetActorForwardVector()), 0.f) : 0.f;
	FTransform Clean = T;
	Clean.SetScale3D(FVector::OneVector);
	SetActorTransform(Clean, false, nullptr, ETeleportType::TeleportPhysics);
	if (Body->IsSimulatingPhysics())
	{
		Body->SetPhysicsLinearVelocity(Clean.GetRotation().GetForwardVector() * KeptSpeed);
		Body->SetPhysicsAngularVelocityInDegrees(FVector::ZeroVector);
	}
	if (bDrifting)
	{
		EndDrift(false);
	}
	ResetDynamicState();
	PreHitVelocity = Body->GetPhysicsLinearVelocity();
	PrevVelocity = PreHitVelocity;
	bHasLastGood = false;
	LastGoodTimer = 0.f;
}

void AApexVehicle::StartSlowMo(float Dilation, float RealSeconds)
{
	if (!bIsPlayer)
	{
		return;
	}
	if (bOwnsSlowMo && Dilation >= UGameplayStatics::GetGlobalTimeDilation(this))
	{
		// already in a stronger slow-mo; just make sure it lasts long enough
		SlowMoRealRemaining = FMath::Max(SlowMoRealRemaining, RealSeconds);
		return;
	}
	UGameplayStatics::SetGlobalTimeDilation(this, Dilation);
	SlowMoRealRemaining = RealSeconds;
	bOwnsSlowMo = true;
}

void AApexVehicle::UpdateSlowMo()
{
	if (!bOwnsSlowMo)
	{
		return;
	}
	SlowMoRealRemaining -= (float)FApp::GetDeltaTime(); // real (undilated) frame time
	if (SlowMoRealRemaining <= 0.f)
	{
		UGameplayStatics::SetGlobalTimeDilation(this, 1.f);
		bOwnsSlowMo = false;
	}
}

// =====================================================================================================
// Tick
// =====================================================================================================

void AApexVehicle::BuildFrame(FApexDriveFrame& F, float Dt) const
{
	F.Dt = Dt;
	F.Now = GetWorld()->GetTimeSeconds();
	F.TM = Body->GetComponentTransform();
	F.Loc = F.TM.GetLocation();
	const FQuat Q = F.TM.GetRotation();
	F.Fwd = Q.GetForwardVector();
	F.Right = Q.GetRightVector();
	F.Up = Q.GetUpVector();
	F.Vel = Body->GetPhysicsLinearVelocity();
	F.AngVelDeg = Body->GetPhysicsAngularVelocityInDegrees();
	F.Speed = F.Vel.Size();
	F.FwdSpeed = FVector::DotProduct(F.Vel, F.Fwd);
	F.GroundN = FVector::UpVector;
	F.FwdG = F.Fwd;
	F.RightG = F.Right;
	F.LatSpeed = FVector::DotProduct(F.Vel, F.Right);
	F.GroundedFrac = 0.f;
}

void AApexVehicle::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	UpdateSlowMo();

	if (!Body)
	{
		return;
	}
	ApplyDefaultSpecIfNeeded();

	if (bPreviewMode)
	{
		if (!FMath::IsNearlyZero(PreviewSpinDegPerSec))
		{
			AddActorWorldRotation(FRotator(0.f, PreviewSpinDegPerSec * DeltaSeconds, 0.f));
		}
		EngineRPM01 = 0.f;
		return;
	}

	if (!bSettled)
	{
		SettleOnGround();
	}
	if (bIsPlayer && ApexDriveTest::IsOn())
	{
		ApexDriveTest::Tick(*this, DeltaSeconds, SteerInput, AirRollInput);
	}

	const float Dt = FMath::Clamp(DeltaSeconds, 0.0005f, 1.f / 30.f);
	TrackLookupCooldown -= Dt;
	RespawnCooldown -= Dt;

	FApexDriveFrame F;
	BuildFrame(F, Dt);
	PreHitVelocity = F.Vel;
	PreHitAngularVelocity = F.AngVelDeg;

	// The preceding wheel sample describes the interval that just elapsed.
	// Include the last flight step on touchdown, and skip any graze contact.
	if (AirTime <= 0.f) { HangTime = 0.f; }
	else if (NumWheelsOnGround == 0 && !bWrecked)
	{
		HangTime += ApexAir::FlightInterval(DeltaSeconds, Dt);
	}
	UpdateSuspension(F);
	UpdateGhost(F);

	if (bWrecked)
	{
		NumWheelsOnGround = 0; // no driving while tumbling
		UpdateWreck(F);
		UpdateVisuals(F);
		UpdateEngineRPM(F);
		PrevVelocity = F.Vel;
		return;
	}

	if (!UsesLegacyAirControl()) { UpdateStuntLanding(F, DeltaSeconds); }
	UpdateAirState(F);
	UpdateNitro(F);

	Stats.DriftTime += bDrifting ? Dt : 0.f;
	Stats.NitroTime += NitroTier != EApexNitroTier::Off ? Dt : 0.f;
	Stats.DraftTime += bSlipstreaming ? Dt : 0.f;

	// timers
	if (BoostPadTimer > 0.f)
	{
		BoostPadTimer -= Dt;
		if (BoostPadTimer <= 0.f) { BoostPadExtraCms = 0.f; }
	}
	AirSpinAssistTimer = FMath::Max(0.f, AirSpinAssistTimer - Dt);
	PendingAirSpinTimer = FMath::Max(0.f, PendingAirSpinTimer - Dt);
	DriftCooldown = FMath::Max(0.f, DriftCooldown - Dt);
	DriftRecoverTimer = FMath::Max(0.f, DriftRecoverTimer - Dt);
	StaggerTime = FMath::Max(0.f, StaggerTime - Dt);
	if (bIsPlayer)
	{
		UpdateRoadView(F);
		WallHelpSeen = FMath::Max(0.f, WallHelpSeen - 2.f * F.Dt);
	}

	UpdateSteering(F);

	if (NumWheelsOnGround > 0)
	{
		ApplyGroundForces(F);
	}
	else
	{
		ApplyAirControl(F);
	}

	UpdateProximity(F);
	UpdateAutoRespawn(F);
	UpdateRunUp(F);
	UpdateVisuals(F);
	UpdateCamera(F);
	UpdateEngineRPM(F);
	PrevVelocity = F.Vel;
}

// -----------------------------------------------------------------------------------------------------
// Steering response. The commanded yaw rate is already limited by grip at every speed, so this only decides how fast the
// command gets there. Low and middle speed: as fast as the hands. Above ~200 km/h: the old calm ramp.
// -----------------------------------------------------------------------------------------------------
void AApexVehicle::UpdateSteering(const FApexDriveFrame& F)
{
	using namespace ApexVeh;
	if (bIsPlayer && !bSteerFeelForced)
	{
		if (const APlayerController* PC = Cast<APlayerController>(GetController()))
		{
			#if PLATFORM_IOS
			const AApexPlayerController* MobilePC = Cast<AApexPlayerController>(PC);
			const bool bTouch = MobilePC && MobilePC->UsingTouchDrive() && FMath::Abs(SteerInput) > .01f;
			const bool bTilt = bTouch && MobilePC->UsingTilt();
#endif
			const bool bKeys =
#if PLATFORM_IOS
				(bTouch && !bTilt) ||
#endif
				PC->IsInputKeyDown(EKeys::A) || PC->IsInputKeyDown(EKeys::D) || PC->IsInputKeyDown(EKeys::Left) || PC->IsInputKeyDown(EKeys::Right);
			const bool bStick =
#if PLATFORM_IOS
				bTilt ||
#endif
				FMath::Abs(PC->GetInputAnalogKeyState(EKeys::Gamepad_LeftX)) > 0.05f;
			SteerHandsOff = bKeys || bStick ? 0.f : SteerHandsOff + F.Dt;
			if (bKeys) { SteerFeel = EApexSteerFeel::Keys; }
			else if (bStick) { SteerFeel = EApexSteerFeel::Stick; }
			else if (SteerHandsOff > 1.f && FMath::Abs(SteerInput) > 0.02f) { SteerFeel = EApexSteerFeel::Ai; }   // an autopilot has the wheel
		}
	}
	float Target = bInputEnabled ? SteerInput : 0.f;
	const float K = FMath::SmoothStep(SteerSlow, SteerFast, F.Speed);
	if (SteerFeel == EApexSteerFeel::Stick)
	{
		Target = FMath::Sign(Target) * FMath::Pow(FMath::Abs(Target), StickExpo);
		const float Step = (Target - SteerSmoothed) * (1.f - FMath::Exp(-F.Dt / FMath::Lerp(StickTauLow, StickTauHigh, K)));
		const float Cap = FMath::Lerp(StickRateLow, StickRateHigh, K) * F.Dt;
		SteerSmoothed += FMath::Clamp(Step, -Cap, Cap);
		return;
	}
	const bool bKeysFeel = SteerFeel == EApexSteerFeel::Keys;
	const float In = bKeysFeel ? FMath::Lerp(KeyRateIn, SteerRateIn, K) : SteerRateIn;
	const float Out = bKeysFeel ? FMath::Lerp(KeyRateOut, SteerRateOut, K) : SteerRateOut;
	const bool bTowardCentre = FMath::Abs(Target) < FMath::Abs(SteerSmoothed) || (Target * SteerSmoothed < 0.f);
	SteerSmoothed = FMath::FInterpConstantTo(SteerSmoothed, Target, F.Dt, bTowardCentre ? Out : In);
}

// -----------------------------------------------------------------------------------------------------
// Suspension: 4 raycasts, spring + damper force at each attach point.
// -----------------------------------------------------------------------------------------------------
void AApexVehicle::UpdateSuspension(FApexDriveFrame& F)
{
	using namespace ApexVeh;
	UWorld* World = GetWorld();
	static const float DampC = 2.f * DampingRatio * FMath::Sqrt(SpringK);
	const float QuarterMass = Mass * 0.25f;
	const FVector Down = -F.Up;

	NumWheelsOnGround = 0;
	FVector NormalSum = FVector::ZeroVector;

	for (int32 i = 0; i < 4; ++i)
	{
		FApexWheelState& W = Wheels[i];
		const float RayLen = SuspTravel + W.Radius;
		const FVector A = F.TM.TransformPosition(W.AttachLocal);
		FHitResult Hit;
		// Wheels only ride on floor-like world geometry: never on other cars / traffic (the body handles
		// those contacts), never from inside something, never on a wall the car happens to be lying against.
		const bool bHit = World->LineTraceSingleByChannel(Hit, A, A + Down * RayLen, ECC_Visibility, TraceParams)
			&& !Hit.bStartPenetrating
			&& FVector::DotProduct(Hit.ImpactNormal, F.Up) > 0.3f
			&& Hit.ImpactNormal.Z > 0.4f
			&& !(Hit.GetActor() && (Hit.GetActor()->IsA<AApexVehicle>() || Hit.GetActor()->IsA<AApexTrafficCar>()));

		W.bGrounded = bHit;
		if (!bHit)
		{
			W.Compression = 0.f;
			W.HitDistance = RayLen;
			continue;
		}

		++NumWheelsOnGround;
		W.HitDistance = Hit.Distance;
		W.Compression = FMath::Max(0.f, RayLen - Hit.Distance);
		W.ContactPoint = Hit.ImpactPoint;
		W.ContactNormal = Hit.ImpactNormal;
		NormalSum += Hit.ImpactNormal;

		const FVector PointVel = Body->GetPhysicsLinearVelocityAtPoint(A);
		const float VAlongUp = FVector::DotProduct(PointVel, F.Up); // < 0 when compressing
		float Accel = FMath::Clamp(SpringK * W.Compression - DampC * VAlongUp, 0.f, MaxSpringAccelPerWheel);
		if (W.Compression > BumpStopStartCm)
		{
			// Bump stop sits outside the spring clamp so hard landings are caught before the box bottoms out.
			float Stop = FMath::Min(BumpStopK * (W.Compression - BumpStopStartCm), MaxBumpStopAccelPerWheel);
			if (!bOldLaunch)
			{
				// It is an undamped spring (the 6 g clamp also swallows the damper while it is loaded), so on the way
				// back out it used to return the whole hit at the foot of a ramp as an upward kick: cars left 10 deg
				// kickers at ~20 deg. Extending, it keeps only a share of its force (hysteresis = a dissipative stop).
				Stop *= FMath::Lerp(1.f, BumpStopRebound, FMath::Clamp(VAlongUp / 150.f, 0.f, 1.f));
			}
			Accel += Stop;
		}
		Body->AddForceAtLocation(F.Up * (Accel * QuarterMass), A);
	}

	F.GroundedFrac = NumWheelsOnGround * 0.25f;
	if (NumWheelsOnGround > 0)
	{
		F.GroundN = NormalSum.GetSafeNormal();
		LastGroundN = F.GroundN;
		F.FwdG = FVector::VectorPlaneProject(F.Fwd, F.GroundN).GetSafeNormal();
		if (F.FwdG.IsNearlyZero())
		{
			F.FwdG = F.Fwd;
		}
		F.RightG = FVector::CrossProduct(F.GroundN, F.FwdG);
		F.FwdSpeed = FVector::DotProduct(F.Vel, F.FwdG);
		F.LatSpeed = FVector::DotProduct(F.Vel, F.RightG);
	}
}

// -----------------------------------------------------------------------------------------------------
// Airborne / landing / stunts
// -----------------------------------------------------------------------------------------------------
void AApexVehicle::UpdateAirState(FApexDriveFrame& F)
{
	using namespace ApexVeh;

	if (NumWheelsOnGround == 0 && (bRighting || DownTime > 0.1f))
	{
		StuntLanding.Reject();
		// On its roof, or being flipped off it: no flight, no stunt and no air clock.
		AirRollAccum = AirYawAccum = 0.f;
		AirCompletedRolls = 0;
		bIsAirborne = false;
		AirTime = 0.05f;
		HangTime = 0.f;
		bAirRampMomentum = bAirRollManeuver = bAirHeadingValid = false;
		if (!UsesLegacyAirControl()) { AirSpinAssistTimer = 0.f; }
		TakeoffClampTimer = 0.f;
		return;
	}
	if (NumWheelsOnGround == 0)
	{
		if (AirTime <= 0.f)
		{
			// takeoff: start counting rotation for stunts
			AirRollAccum = 0.f;
			AirYawAccum = 0.f;
			TakeoffN = LastGroundN;
			AirRollTotal = 0.f;
			AirCompletedRolls = 0;
			StuntLanding = {};
			PreviousAirPose = F.TM.GetRotation();
			TakeoffRollTilt = FMath::RadiansToDegrees(FMath::Atan2((float)F.Right.Z, (float)F.Up.Z));
			bAirRollAssisted = false;
			bAirRampMomentum = bAirRollManeuver = bAirHeadingValid = false;
			const float RampDeg = SurfacePitchDeg(TakeoffN, FVector(F.Vel.X, F.Vel.Y, 0.f).GetSafeNormal());
			if (PendingAirSpinTimer > 0.f)
			{
				// The roll trigger is wider and lower than the ramp. A car driving past beside it got the spin too, held it for
				// half a second and took it off the next bump: a full roll out of a 20 cm hop, landing on the roof at 300 km/h.
				if (RampDeg >= RollRampMinDeg || bOldLaunch)
				{
					Body->SetPhysicsAngularVelocityInDegrees(RampSpinForBody(PendingAirSpin, F.Fwd), true);
					AirSpinAssistTimer = 1.6f;
					bAirRollAssisted = true;
					bAirRampMomentum = !UsesLegacyAirControl();
					if (bAirRampMomentum)
					{
						// The steering/stunt update below must see the velocity
						// just applied, not the pre-trigger frame snapshot.
						F.AngVelDeg = Body->GetPhysicsAngularVelocityInDegrees();
					}
				}
				PendingAirSpinTimer = 0.f;
			}
			// Not trimmed: ramp rolls (the roll assist is sized to the ramp's own hang time, and trimming the lip
			// contact while the box spins starved or over-spun the roll) and external kicks (a rival's shockwave hop).
			const bool bKicked = F.Now - LiftKickTime < 0.5f;
			TakeoffClampTimer = (bOldLaunch || bAirRollAssisted || bKicked) ? 0.f : TakeoffWindow;
			bAirSteerArmed = bOldLaunch || !bInputEnabled || FMath::Abs(SteerInput) < 0.1f;
			AirLog = FAirLog();
			AirLog.SpeedKmh = F.Speed * ApexConst::CmsToKmh;
			AirLog.RampDeg = RampDeg;
			AirLog.RawDeg = VelPitchDeg(F.Vel);
			AirLog.Loc = F.Loc;
		}
		if (TakeoffClampTimer > 0.f)
		{
			// Launches follow the surface the car leaves: the suspension (and the box) may not add a bounce off the
			// lip on top of the ramp's own angle. Only the speed away from that surface beyond a small allowance is
			// trimmed, so ramp tangents, twisted barrel-roll ramps and ramp-trigger spins are untouched.
			TakeoffClampTimer -= F.Dt;
			const float Off = FVector::DotProduct(F.Vel, TakeoffN);
			const float Allow = TakeoffBounceAllow + TakeoffBounceAllowPerSpeed * F.Speed;
			if (Off > Allow)
			{
				F.Vel -= TakeoffN * (Off - Allow);
				Body->SetPhysicsLinearVelocity(F.Vel);
				AirLog.Removed += Off - Allow;
				F.Speed = F.Vel.Size();
			}
		}
		// Launch angle as the governors see it: the steepest climb before the car counts as airborne.
		AirLog.LaunchDeg = AirTime <= 0.f ? VelPitchDeg(F.Vel) : (AirTime <= AirborneDelay ? FMath::Max(AirLog.LaunchDeg, VelPitchDeg(F.Vel)) : AirLog.LaunchDeg);
		AirTime += F.Dt;
		GroundedTime = 0.f;
		if (!bIsAirborne && AirTime > AirborneDelay)
		{
			bIsAirborne = true;
		}

		// Integrate the actual motion; turns in the new controller remain provisional until a clean landing.
		const float RollRate = -FVector::DotProduct(F.AngVelDeg, F.Fwd);
		const float YawRate = FVector::DotProduct(F.AngVelDeg, F.Up);
		if (UsesLegacyAirControl())
		{
			AirRollAccum += RollRate * F.Dt;
			AirRollTotal += RollRate * F.Dt;
			AirYawAccum += YawRate * F.Dt;
		}
		else
		{
			// A flat spin is actual heading change, not spin about the shell's
			// rolled local up vector. Ignore heading across a vertical tumble.
			const ApexAir::FAxisFrame Axes = ApexAir::MakeAxisFrame({F.Fwd.X, F.Fwd.Y, F.Fwd.Z});
			if (Axes.bValid)
			{
				const float Heading = FMath::RadiansToDegrees(FMath::Atan2((float)F.Fwd.Y, (float)F.Fwd.X));
				if (bAirHeadingValid) { AirYawAccum += FMath::FindDeltaAngleDegrees(PreviousAirHeading, Heading); }
				PreviousAirHeading = Heading;
			}
			bAirHeadingValid = Axes.bValid;
		}
		const int32 CompletedRolls = ApexAir::ConsumeFullTurns(AirRollAccum);
		for (int32 i = 0; i < CompletedRolls; ++i)
		{
			if (UsesLegacyAirControl())
			{
				FireScore(EApexScoreEvent::BarrelRoll, 1.f);
				AddNitro(NitroBarrelRoll);
			}
			else { ++AirCompletedRolls; }
			++AirLog.Rolls;
		}
		while (FMath::Abs(AirYawAccum) >= 360.f)
		{
			AirYawAccum -= FMath::Sign(AirYawAccum) * 360.f;
			FireScore(EApexScoreEvent::FlatSpin, 1.f);
			AddNitro(NitroFlatSpin);
			++AirLog.Spins;
		}
		if (bIsAirborne && bInputEnabled)
		{
			AddNitro(NitroAirPerSec * F.Dt);
		}
		if (AirLogOn())
		{
			const bool bTrick = AirSpinAssistTimer > 0.f || bAirRampMomentum || (bInputEnabled && (FMath::Abs(AirRollInput) > 0.1f || (bAirSteerArmed && FMath::Abs(SteerInput) > 0.1f)));
			LogAirSample(F, bTrick);
		}
		return;
	}

	GroundedTime += F.Dt;
	if (bIsAirborne && (NumWheelsOnGround >= 2 || GroundedTime > 0.1f))
	{
		// landing
		const float Upright = FVector::DotProduct(F.Up, F.GroundN);
		LastLandingSpeed = FMath::Max(0.f, -FVector::DotProduct(PrevVelocity, F.GroundN));
		LastLandingTime = F.Now;
		const float FlightTime = GetAirTime();

		if (Upright > 0.5f)
		{
			// Soft, controlled landing: kill tumble, trim the bounce.
			const FVector W = F.AngVelDeg;
			const FVector YawPart = F.Up * FVector::DotProduct(W, F.Up);
			Body->SetPhysicsAngularVelocityInDegrees(YawPart * 0.6f + (W - YawPart) * 0.2f);
			const float IntoGround = FVector::DotProduct(F.Vel, F.GroundN);
			if (IntoGround < -300.f)
			{
				Body->SetPhysicsLinearVelocity(F.Vel - F.GroundN * (IntoGround * 0.35f));
			}

			if (UsesLegacyAirControl())
			{
				// Baseline: prior forgiving completion and immediate rewards.
				if (FMath::Abs(AirRollAccum) >= 270.f)
				{
					FireScore(EApexScoreEvent::BarrelRoll, 1.f);
					AddNitro(NitroBarrelRoll);
					++AirLog.Rolls;
				}
			}
			// Preserve flat-spin scoring and the existing landing tolerance.
			if (FMath::Abs(AirYawAccum) >= 300.f)
			{
				FireScore(EApexScoreEvent::FlatSpin, 1.f);
				AddNitro(NitroFlatSpin);
				++AirLog.Spins;
			}
			if (FlightTime > BigAirTime)
			{
				FireScore(EApexScoreEvent::BigAir, FlightTime);
			}
		}
		if (AirLogOn() && FlightTime > 0.5f)
		{
			UE_LOG(LogApex, Log, TEXT("ApexAir: '%s'%s%s takeoff %.0f km/h ramp %.1f deg launch %.1f deg (lip %.1f deg, trimmed %.0f cm/s) | landed %.2f s %.0f m upright %.2f into %.0f cm/s | roll max %.1f deg @%.2f s yaw-off max %.1f deg @%.2f s%s rolls %d spins %d"),
				*RacerName.ToString(), bIsPlayer ? TEXT(" (player)") : TEXT(""), bOldLaunch ? TEXT(" [old]") : TEXT(""), AirLog.SpeedKmh, AirLog.RampDeg, AirLog.LaunchDeg, AirLog.RawDeg, AirLog.Removed,
				FlightTime, FVector::Dist2D(AirLog.Loc, F.Loc) / 100.f, Upright, LastLandingSpeed, AirLog.MaxRollDeg, AirLog.MaxRollAt, AirLog.MaxYawOffDeg, AirLog.MaxYawAt,
				AirLog.bTrick ? TEXT(" (trick)") : TEXT(""), AirLog.Rolls, AirLog.Spins);
		}
		bIsAirborne = false;
		AirRollAccum = AirYawAccum = 0.f;
		AirCompletedRolls = 0;
	}
	if (!bIsAirborne)
	{
		AirTime = 0.f;
		bAirRampMomentum = bAirRollManeuver = bAirHeadingValid = false;
		if (!UsesLegacyAirControl()) { AirSpinAssistTimer = 0.f; } // restore normal grounded damping at contact
	}
}

void AApexVehicle::UpdateStuntLanding(const FApexDriveFrame& F, float Elapsed)
{
	// Run ahead of the general airborne debounce, including the final airborne
	// interval. A graze may preserve a completed turn but cannot finish one.
	if (!StuntLanding.Started && !StuntLanding.Finished && AirTime > 0.f)
	{
		const FQuat Delta = PreviousAirPose.Inverse() * F.TM.GetRotation();
		PreviousAirPose = F.TM.GetRotation();
		const float Turn = ApexAir::RollDelta(Delta.X, Delta.W);
		AirRollAccum += Turn;
		AirRollTotal += Turn;
	}
	if (StuntLanding.Finished) { return; }
	if (!StuntLanding.Started)
	{
		if (!bIsAirborne || NumWheelsOnGround == 0) { return; }
		const int32 FinalTurns = ApexAir::ConsumeFullTurns(AirRollAccum);
		const bool Near = ApexAir::NearCompleteRoll(AirRollAccum, TakeoffRollTilt,
			bAirRollAssisted && AirCompletedRolls + FinalTurns == 0);
		StuntLanding.Turns = AirCompletedRolls + FinalTurns + (Near ? 1 : 0);
		AirLog.Rolls += FinalTurns + (Near ? 1 : 0);
	}
	const FVector Normal = NumWheelsOnGround > 0 ? F.GroundN : LastGroundN;
	const FVector AlongRoad = FVector::VectorPlaneProject(F.Vel, Normal).GetSafeNormal();
	const FVector Facing = FVector::VectorPlaneProject(F.Fwd, Normal).GetSafeNormal();
	const float Alignment = FVector::DotProduct(AlongRoad, Facing);
	const float Upright = FVector::DotProduct(F.Up, Normal);
	const auto Result = StuntLanding.Sample(Elapsed, NumWheelsOnGround, Upright, Alignment,
		FVector::DotProduct(F.Vel, Normal), bWrecked || bRighting || DownTime > 0.1f);
	if (bIsPlayer && ApexVeh::AirLogVerbose())
	{
		UE_LOG(LogApex, Log, TEXT("ApexAirContact: t %.5f dt %.5f wheels %d up %.3f forward %.3f rebound %.1f turns %d age %.5f stable %.5f result %s"),
			F.Now, Elapsed, NumWheelsOnGround, Upright, Alignment, FVector::DotProduct(F.Vel, Normal),
			StuntLanding.Turns, StuntLanding.Age, StuntLanding.Stable,
			Result == ApexAir::ELandingResult::Waiting ? TEXT("waiting") :
			Result == ApexAir::ELandingResult::Reward ? TEXT("awarded") : TEXT("rejected"));
	}
	if (Result == ApexAir::ELandingResult::Waiting) { return; }
	if (ApexVeh::AirLogOn() && StuntLanding.Turns > 0)
	{
		UE_LOG(LogApex, Log, TEXT("ApexAirReward: %d rolls %s after %.2f s stable; upright %.2f heading %.2f"),
			StuntLanding.Turns, Result == ApexAir::ELandingResult::Reward ? TEXT("awarded") : TEXT("rejected"),
			StuntLanding.Stable, Upright, Alignment);
	}
	if (Result == ApexAir::ELandingResult::Reward)
	{
		for (int32 i = 0; i < StuntLanding.Turns; ++i)
		{
			FireScore(EApexScoreEvent::BarrelRoll, 1.f);
			AddNitro(ApexVeh::NitroBarrelRoll);
		}
	}
}

void AApexVehicle::LogAirSample(const FApexDriveFrame& F, bool bTrickInput)
{
	using namespace ApexVeh;
	AirLog.bTrick |= bTrickInput;
	// Roll: bank of the car's right axis off the horizon (upside down reads past 90). Yaw-off: heading vs travel.
	const float RollDeg = FMath::RadiansToDegrees(FMath::Atan2((float)F.Right.Z, (float)F.Up.Z));
	const FVector H(F.Fwd.X, F.Fwd.Y, 0.f);
	const FVector V(F.Vel.X, F.Vel.Y, 0.f);
	const float YawOff = (H.SizeSquared() > 0.01f && V.SizeSquared() > 1.f) ? FMath::Abs(FMath::FindDeltaAngleDegrees(V.Rotation().Yaw, H.Rotation().Yaw)) : 0.f;
	if (FMath::Abs(RollDeg) > AirLog.MaxRollDeg)
	{
		AirLog.MaxRollDeg = FMath::Abs(RollDeg);
		AirLog.MaxRollAt = AirTime;
	}
	if (YawOff > AirLog.MaxYawOffDeg)
	{
		AirLog.MaxYawOffDeg = YawOff;
		AirLog.MaxYawAt = AirTime;
	}
	if (bIsPlayer && AirLogVerbose() && AirTime >= AirLog.NextSample)
	{
		AirLog.NextSample = AirTime + 0.1f;
		const float Pitch = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp((float)F.Fwd.Z, -1.f, 1.f)));
		const FVector W = F.AngVelDeg;
		UE_LOG(LogApex, Log, TEXT("ApexAir:   t %.2f pitch %.1f (vel %.1f) roll %.1f yaw-off %.1f | w roll %.0f pitch %.0f yaw %.0f deg/s | steer %.2f in %.2f roll-in %.2f armed %d assist %.2f"),
			AirTime, Pitch, VelPitchDeg(F.Vel), RollDeg, YawOff, -FVector::DotProduct(W, F.Fwd), -FVector::DotProduct(W, F.Right), FVector::DotProduct(W, F.Up),
			SteerSmoothed, SteerInput, AirRollInput, bAirSteerArmed ? 1 : 0, AirSpinAssistTimer);
	}
}

// -----------------------------------------------------------------------------------------------------
// Nitro: normal hold, perfect re-tap, full-bar shockwave
// -----------------------------------------------------------------------------------------------------
void AApexVehicle::UpdateNitro(const FApexDriveFrame& F)
{
	using namespace ApexVeh;
	const bool bHeld = bNitroHeldInput && bInputEnabled && !bWrecked;
	const bool bPressed = bHeld && !bPrevNitroHeld;
	bPrevNitroHeld = bHeld;

	float TargetBonus = 0.f;

	if (NitroTier == EApexNitroTier::Shockwave)
	{
		ShockwaveTimer -= F.Dt;
		NitroAmount = FMath::Max(0.f, NitroAmount - F.Dt / ShockwaveDuration);
		if (BrakeInput > 0.5f)
		{
			ShockwaveTimer = 0.f; // braking cuts the thrust (it used to beat full brakes for the whole 2.2 s)
		}
		if (ShockwaveTimer <= 0.f)
		{
			NitroTier = (bHeld && NitroAmount > 0.02f) ? EApexNitroTier::Normal : EApexNitroTier::Off;
			NitroBurnTime = 0.f;
		}
	}
	else
	{
		if (bPressed)
		{
			if (NitroAmount >= 0.995f)
			{
				FireShockwave(F);
			}
			else if (NitroAmount > 0.02f)
			{
				const bool bPerfect = IsPerfectWindowOpen();
				NitroTier = bPerfect ? EApexNitroTier::Perfect : EApexNitroTier::Normal;
				NitroBurnTime = 0.f;
				if (bPerfect)
				{
					FireScore(EApexScoreEvent::PerfectNitro, 1.f);
				}
				// Nitro ignition / landing / crash one-shots are played by UApexVehicleFXComponent from our state.
			}
			NitroReleaseTime = -100.f;
		}
		else if (bHeld && NitroTier == EApexNitroTier::Off && NitroAmount > 0.05f)
		{
			// Still holding after a refill (pickup / near miss): resume burning.
			NitroTier = EApexNitroTier::Normal;
			NitroBurnTime = 0.f;
		}

		if (NitroTier == EApexNitroTier::Normal || NitroTier == EApexNitroTier::Perfect)
		{
			if (!bHeld)
			{
				// Releasing after a real burn arms the perfect window (opens 0.4 s later, ~0.35 s long).
				if (NitroBurnTime >= 0.2f && NitroAmount > 0.02f)
				{
					NitroReleaseTime = F.Now;
				}
				NitroTier = EApexNitroTier::Off;
			}
			else
			{
				NitroBurnTime += F.Dt;
				NitroAmount -= NitroBurnPerSec * F.Dt;
				if (NitroAmount <= 0.f)
				{
					NitroAmount = 0.f;
					NitroTier = EApexNitroTier::Off;
				}
			}
		}
	}

	switch (NitroTier)
	{
	case EApexNitroTier::Normal: TargetBonus = NitroBonusNormal; break;
	case EApexNitroTier::Perfect: TargetBonus = NitroBonusPerfect; break;
	case EApexNitroTier::Shockwave: TargetBonus = NitroBonusShockwave; break;
	default: break;
	}
	// Ramp the cap up quickly, let it fall slowly (the overspeed pull handles the rest).
	NitroBonusSmoothed = FMath::FInterpTo(NitroBonusSmoothed, TargetBonus, F.Dt, TargetBonus > NitroBonusSmoothed ? 8.f : 2.f);
}

void AApexVehicle::FireShockwave(const FApexDriveFrame& F)
{
	using namespace ApexVeh;
	NitroTier = EApexNitroTier::Shockwave;
	ShockwaveTimer = ShockwaveDuration;
	NitroBurnTime = 0.f;
	Body->AddImpulse(F.Fwd * ShockwaveKick, NAME_None, true);
	FireScore(EApexScoreEvent::Shockwave, 1.f);

	// Knock back everything close; very close cars are wrecked (counts as takedowns).
	RefreshProximityList(F);
	ProximityRefreshTimer = ApexVeh::ProximityRefresh;
	for (int32 i = 0; i < Proximity.Num(); ++i)
	{
		AActor* Other = Proximity[i].Actor.Get();
		if (!Other)
		{
			continue;
		}
		const FVector Delta = Other->GetActorLocation() - F.Loc;
		const float Dist = Delta.Size();
		if (Dist > ShockwaveRadius)
		{
			continue;
		}
		const FVector Away = Delta.GetSafeNormal2D();
		if (AApexVehicle* Car = Cast<AApexVehicle>(Other))
		{
			if (Car->IsGhosted() || Car->IsWrecked() || !Car->GetBody())
			{
				continue;
			}
			const float Falloff = 1.f - Dist / ShockwaveRadius;
			Car->LiftKickTime = F.Now;
			Car->GetBody()->AddImpulse(Away * (900.f + 900.f * Falloff) + FVector(0.f, 0.f, 350.f + 400.f * Falloff), NAME_None, true);
			if (Dist < ShockwaveWreckRadius)
			{
				Car->Wreck(this);
				if (Car->IsWrecked())
				{
					RegisterTakedown(Car, true);
				}
			}
		}
		else if (AApexTrafficCar* Traffic = Cast<AApexTrafficCar>(Other))
		{
			if (!Traffic->IsSmashed() && !WasRecentVictim(Traffic, F.Now, 5.f))
			{
				Traffic->Wreck(this);
				AddRecentVictim(Traffic, F.Now);
				RegisterTakedown(Traffic, false);
			}
		}
	}
}

// -----------------------------------------------------------------------------------------------------
// Ground handling
// -----------------------------------------------------------------------------------------------------
float AApexVehicle::ComputeEffectiveTopSpeed() const
{
	return TopSpeedCms * TopSpeedMultiplier * (1.f + NitroBonusSmoothed) * (1.f + SlipstreamBonus)
		+ (BoostPadTimer > 0.f ? BoostPadExtraCms : 0.f);
}

float AApexVehicle::GetMaxYawRateRad() const
{
	using namespace ApexVeh;
	const FVector Vel = Body ? Body->GetPhysicsLinearVelocity() : FVector::ZeroVector;
	const float AbsV = FMath::Max(FMath::Abs(FVector::DotProduct(Vel, GetActorForwardVector())), 1.f);
	return FMath::Min(AbsV / MinTurnRadius, LateralAccelLimit(Vel.Size()) / AbsV * 1.08f);
}

float AApexVehicle::LateralAccelLimit(float Speed) const
{
	const float Handling = FMath::Clamp(Spec.Handling, 0.f, 1.f);
	const float SpeedFrac = FMath::Clamp(Speed / FMath::Max(TopSpeedCms, 1.f), 0.f, 1.2f);
	return ApexVeh::Gravity * (1.8f + 1.2f * Handling) * (1.f + 0.5f * SpeedFrac); // downforce grows grip with speed
}

void AApexVehicle::ApplyIdleHold(const FApexDriveFrame& F)
{
	// Input disabled (countdown / after the finish): hold still on the grid, coast gently to a stop otherwise.
	const FVector Vg = FVector::VectorPlaneProject(F.Vel, F.GroundN);
	const float Sp = Vg.Size();
	if (Sp < 300.f)
	{
		Body->AddForce(-Vg * 6.f * F.GroundedFrac, NAME_None, true);
	}
	else
	{
		Body->AddForce(-Vg.GetSafeNormal() * 250.f * F.GroundedFrac, NAME_None, true);
	}
}

void AApexVehicle::ApplyGroundForces(FApexDriveFrame& F)
{
	using namespace ApexVeh;
	const float Dt = F.Dt;
	const float GF = F.GroundedFrac;
	const float VTopEff = ComputeEffectiveTopSpeed();
	const float TopNoBoost = TopSpeedCms * TopSpeedMultiplier;

	// --- downforce: planted, never floaty
	{
		const float SpeedFrac = F.Speed / FMath::Max(TopNoBoost, 1.f);
		const float Down = GroundExtraDown + GroundSpeedDownAtTop * FMath::Min(SpeedFrac * SpeedFrac, 1.6f);
		Body->AddForce(-F.GroundN * Down * GF, NAME_None, true);
	}

	// --- keep upright on the ground + damp suspension wobble (roll/pitch)
	{
		const FVector W = F.AngVelDeg;
		const FVector YawPart = F.GroundN * FVector::DotProduct(W, F.GroundN);
		const FVector Perp = W - YawPart;
		const float DampScale = AirSpinAssistTimer > 0.f ? 0.3f : 1.f;
		FVector Torque = -Perp * 3.5f * DampScale;
		const FVector Axis = FVector::CrossProduct(F.Up, F.GroundN);
		const float AxisLen = Axis.Size();
		if (AxisLen > 0.17f && AirSpinAssistTimer <= 0.f) // > ~10 deg off the surface
		{
			const float AngleDeg = FMath::RadiansToDegrees(FMath::Asin(FMath::Min(AxisLen, 1.f)));
			Torque += (Axis / AxisLen) * AngleDeg * 6.f;
		}
		Body->AddTorqueInDegrees(Torque * GF, NAME_None, true); // UE-API-CHECK: AddTorqueInDegrees(Torque, Bone, bAccelChange)
	}

	if (!bInputEnabled)
	{
		ApplyIdleHold(F);
		// still damp yaw so it doesn't spin on the grid
		const float YawRate = FVector::DotProduct(F.AngVelDeg, F.GroundN);
		Body->AddTorqueInDegrees(F.GroundN * (-YawRate * 6.f) * GF, NAME_None, true);
		bDrifting = false;
		for (FApexWheelState& Wh : Wheels) { Wh.bSkidding = false; }
		return;
	}

	UpdateDriftState(F);
	WallAssist = FMath::Max(0.f, WallAssist - Dt);

	const float Throttle = ThrottleInput;
	const float Brake = BrakeInput;
	const bool bNitro = NitroTier != EApexNitroTier::Off;
	const float vF = F.FwdSpeed;

	// --- longitudinal
	float Accel = 0.f;
	const float DriveThrottle = bNitro ? 1.f : Throttle;
	if (DriveThrottle > 0.01f && vF > -150.f)
	{
		const float Frac = FMath::Clamp(vF / FMath::Max(VTopEff, 1.f), 0.f, 1.f);
		float A = LaunchAccel * TopSpeedMultiplier * (1.f - FMath::Pow(Frac, DriveCurveExponent)) * DriveThrottle;
		if (vF < VTopEff)
		{
			if (bNitro)
			{
				const float TierMul = NitroTier == EApexNitroTier::Shockwave ? 1.7f : (NitroTier == EApexNitroTier::Perfect ? 1.3f : 1.f);
				A += NitroAccel * TierMul;
			}
			if (BoostPadTimer > 0.f)
			{
				A += 0.8f * Gravity;
			}
			if (bSlipstreaming)
			{
				A += 60.f;
			}
		}
		if (bDrifting)
		{
			A *= 0.92f;
		}
		Accel += A;
	}
	else if (Throttle > 0.01f && vF <= -150.f)
	{
		Accel += BrakeDecel * Throttle; // throttle while rolling backwards = brake
	}

	if (Brake > 0.01f)
	{
		if (vF > 150.f)
		{
			// A brake tap starts a drift; once drifting, brake only scrubs a little speed.
			Accel -= BrakeDecel * Brake * (bDrifting ? DriftBrake : 1.f);
		}
		else if (Throttle < 0.1f && !bNitro)
		{
			if (vF > -ReverseMaxCms)
			{
				Accel -= LaunchAccel * 0.55f * Brake;
			}
		}
	}

	if (bHandbrakeInput && !bDrifting && vF > 150.f)
	{
		Accel -= 0.55f * Gravity;
	}

	if (DriveThrottle <= 0.01f && Brake <= 0.01f)
	{
		// coasting: rolling resistance + engine braking + air drag
		const float S = FMath::Sign(vF);
		const float AirK = CoastAirDragAtTop / FMath::Max(TopNoBoost * TopNoBoost, 1.f);
		Accel -= S * (RollingDrag + EngineBrake + AirK * vF * vF);
		if (FMath::Abs(vF) < 120.f)
		{
			Accel = -vF * 6.f + Gravity * (float)F.FwdG.Z; // parked: it holds itself, on a slope too
		}
	}

	if (vF > VTopEff)
	{
		Accel -= (vF - VTopEff) * OverspeedPull + 40.f;
	}

	if (bDrifting)
	{
		// drive along the direction of travel during a drift (cleaner arc), plus a small angle-based scrub
		const FVector Vg = FVector::VectorPlaneProject(F.Vel, F.GroundN);
		const FVector Dir = Vg.GetSafeNormal();
		const float AngleFrac = FMath::Clamp(FMath::Abs(SlipAngleDeg) / FMath::Max(MaxDriftAngle, 1.f), 0.f, 1.2f);
		Accel -= Vg.Size() * DriftDragPerSec * AngleFrac;
		Body->AddForce(Dir * Accel * GF, NAME_None, true);
		ApplyDriftForces(F, VTopEff);
		return;
	}

	Body->AddForce(F.FwdG * Accel * GF, NAME_None, true);

	// --- lateral grip (speed preserving: most of the scrubbed sideways speed is turned into forward speed)
	const float ALatLimit = LateralAccelLimit(F.Speed);
	{
		const float vLat = F.LatSpeed;
		float Grip = GripRate;
		if (DriftRecoverTimer > 0.f) { Grip *= 0.45f; }
		if (bHandbrakeInput && WallAssist <= 0.f) { Grip *= 0.4f; }
		if (WallAssist > 0.f && FMath::Abs(SlipAngleDeg) > 35.f) { Grip *= 0.25f; }   // knocked broadside: it slides on while the nose comes round
		const float vLatNew = vLat * FMath::Exp(-Grip * Dt);
		float ALat = FMath::Clamp((vLatNew - vLat) / Dt, -ALatLimit * 1.2f, ALatLimit * 1.2f);
		float AFwd = 0.f;
		if (vF > 300.f)
		{
			const float vLatAfter = vLat + ALat * Dt;
			const float Lost = vLat * vLat - vLatAfter * vLatAfter;
			if (Lost > 0.f)
			{
				const float vFNew = FMath::Sqrt(vF * vF + Lost * 0.85f);
				AFwd = FMath::Min((vFNew - vF) / Dt, 0.6f * Gravity);
			}
		}
		Body->AddForce((F.RightG * ALat + F.FwdG * AFwd) * GF, NAME_None, true);

		// skid flags for FX (smoke / marks)
		const bool bLatSkid = FMath::Abs(vLat) > 420.f;
		const bool bBrakeSkid = Brake > 0.8f && vF > 1100.f;
		const bool bLaunch = Throttle > 0.9f && vF < 900.f && vF > -50.f && LaunchAccel > 1000.f;
		for (int32 i = 0; i < 4; ++i)
		{
			Wheels[i].bSkidding = bLatSkid || bBrakeSkid || (!Wheels[i].bFront && (bLaunch || (bHandbrakeInput && vF > 400.f)));
		}
	}

	// --- yaw assist: steer commands a yaw rate, consistent with available grip; auto-straightens at zero input
	{
		const float AbsV = FMath::Abs(vF);
		const float YawFromRadius = AbsV / MinTurnRadius;
		const float YawFromGrip = ALatLimit / FMath::Max(AbsV, 1.f) * 1.08f;
		float YawMaxDeg = FMath::RadiansToDegrees(FMath::Min(YawFromRadius, YawFromGrip));
		if (bHandbrakeInput)
		{
			YawMaxDeg *= 1.35f; // handbrake turns below drift speed
		}
		const float Dir = vF < -50.f ? -1.f : 1.f;
		float Target = SteerSmoothed * YawMaxDeg * Dir;
		const float Current = FVector::DotProduct(F.AngVelDeg, F.GroundN);
		float WallSide = 0.f;
		if (const float Help = WallAssist <= 0.f && vF > 1500.f ? WallHelp(F, WallSide) : 0.f; Help > 0.f)
		{
			WallHelpSeen = FMath::Max(WallHelpSeen, Help);
			Target = FMath::Clamp(Target - WallSide * Help * 0.6f * YawMaxDeg, -YawMaxDeg * 1.18f, YawMaxDeg * 1.18f);
		}
		if (WallAssist > 0.f && vF > -400.f)
		{
			// Just off a wall: the nose comes round along it, a few degrees off, and steering into it does nothing.
			FVector AlongWall = FVector::CrossProduct(FVector::UpVector, WallN);
			if (FVector::DotProduct(AlongWall, F.Vel) < 0.f) { AlongWall = -AlongWall; }
			const FVector Aim = (AlongWall + WallN * 0.05f).GetSafeNormal2D();
			const float Off = FMath::FindDeltaAngleDegrees(FVector(F.FwdG.X, F.FwdG.Y, 0.f).Rotation().Yaw, Aim.Rotation().Yaw);
			const bool bNoseIn = FVector::DotProduct(F.FwdG, WallN) < 0.05f;
			const float AwaySign = FVector::DotProduct(F.RightG, WallN) >= 0.f ? 1.f : -1.f;
			if (Target * AwaySign < 0.f) { Target = 0.f; }
			if (bNoseIn && FMath::Abs(Off) < 100.f) { Target += FMath::Clamp(Off * 7.f, -230.f, 230.f); }
		}
		float Resp = YawResponse;
		if (SteerFeel != EApexSteerFeel::Ai)
		{
			Resp *= FMath::Lerp(PlayerYawBoost, 1.f, FMath::SmoothStep(SteerSlow, SteerFast, F.Speed));
		}
		if (FMath::Abs(SteerSmoothed) < 0.05f)
		{
			Resp *= 1.4f; // snappier auto-straightening
		}
		Body->AddTorqueInDegrees(F.GroundN * ((Target - Current) * Resp) * GF, NAME_None, true);
	}
}

// -----------------------------------------------------------------------------------------------------
// The road under the player: what the drift follows, and the wall it is about to run along
// -----------------------------------------------------------------------------------------------------
void AApexVehicle::UpdateRoadView(const FApexDriveFrame& F)
{
	RoadView.bValid = false;
	const AApexTrack* Track = GetTrack();
	if (!Track || Track->GetNumRoads() == 0 || Track->GetRoad(0).Samples.Num() < 16)
	{
		return;
	}
	auto Take = [this, &F](const FApexTrackRoad& Road, int32 i, float Lateral)
	{
		const int32 N = Road.Samples.Num();
		const int32 Ahead = i + FMath::RoundToInt(F.Speed * 0.22f / FMath::Max(Road.Spacing, 1.f));
		const FApexTrackSample& S = Road.Samples[i];
		RoadView.Fwd = S.Forward.GetSafeNormal2D();
		RoadView.Right = S.Right.GetSafeNormal2D();
		RoadView.Half = S.HalfWidth;
		RoadView.Curve = Road.Samples[Road.bClosed ? Ahead % N : FMath::Min(Ahead, N - 1)].Curvature;
		RoadView.Lateral = Lateral;
		RoadView.bValid = true;
	};
	const FApexTrackRoad& Main = Track->GetRoad(0);
	RoadView.Dist = Track->GetDistanceAlongTrack(F.Loc);
	const int32 i0 = FMath::Clamp(FMath::FloorToInt(RoadView.Dist / Main.Spacing), 0, Main.Samples.Num() - 1);
	const FApexTrackSample& S0 = Main.Samples[i0];
	const float Lat0 = (float)FVector::DotProduct(F.Loc - S0.Location, S0.Right.GetSafeNormal2D());
	if (FMath::Abs(Lat0) < S0.HalfWidth + 150.f)
	{
		Take(Main, i0, Lat0);
		return;
	}
	for (int32 r = 1; r < Track->GetNumRoads(); ++r)
	{
		const FApexTrackRoad& Road = Track->GetRoad(r);
		if (Road.Samples.Num() < 9 || !Road.Bounds.IsInside(FVector2D(F.Loc)))
		{
			continue;
		}
		int32 Best = 0;
		double BestSq = TNumericLimits<double>::Max();
		for (int32 i = 0; i < Road.Samples.Num(); i += 3)
		{
			const double Sq = FVector::DistSquared2D(Road.Samples[i].Location, F.Loc);
			if (Sq < BestSq) { BestSq = Sq; Best = i; }
		}
		const FApexTrackSample& S = Road.Samples[Best];
		const float Lat = (float)FVector::DotProduct(F.Loc - S.Location, S.Right.GetSafeNormal2D());
		if (FMath::Abs(Lat) < S.HalfWidth + 150.f && FMath::Abs(F.Loc.Z - S.Location.Z) < 1500.0)
		{
			Take(Road, Best, Lat);
			return;
		}
	}
}

float AApexVehicle::WallHelp(const FApexDriveFrame& F, float& OutSide) const
{
	OutSide = 0.f;
	const float Amount = bIsPlayer && RoadView.bValid && bInputEnabled ? ApexVeh::CVarWallHelp.GetValueOnGameThread() : 0.f;
	if (Amount <= 0.f)
	{
		return 0.f;
	}
	// Where across the road it will be in half a second, as it goes now: the road bends away under it, and it is turning itself.
	constexpr float T = 0.65f;
	const float Along = FMath::Max((float)FVector::DotProduct(F.Vel, RoadView.Fwd), 0.f);
	const float YawRate = bDrifting ? RoadView.Curve * Along * 1.2f : FMath::DegreesToRadians((float)F.AngVelDeg.Z);
	const float Then = RoadView.Lateral + (float)FVector::DotProduct(F.Vel, RoadView.Right) * T + 0.5f * T * T * Along * (YawRate * 0.7f - RoadView.Curve * Along);
	const float Side = Then >= 0.f ? 1.f : -1.f;
	const float Over = FMath::Abs(Then) + BodyWidth * 0.5f + 60.f - RoadView.Half;
	if (Over <= 0.f || RoadView.Lateral * Side < -0.35f * RoadView.Half)
	{
		return 0.f;     // clear, or still on the other side of the road
	}
	// The player means it, unless it is only the bend being steered: the inside of a bend is where a key held too long ends.
	const float Bend = RoadView.Curve * Side * 1.e5f;       // per km, + = the wall is on the inside
	if (SteerInput * Side > 0.3f && Bend < 1.f)
	{
		return 0.f;
	}
	// Not where the wall is open for a fork.
	const FVector Beyond = F.Loc + RoadView.Fwd * (Along * 0.35f) + RoadView.Right * (Side * RoadView.Half - RoadView.Lateral + Side * 320.f);
	if (const AApexTrack* Track = CachedTrack.Get(); Track && !Track->IsOffTrack(Beyond))
	{
		return 0.f;
	}
	OutSide = Side;
	return Amount * FMath::Clamp(Over / 260.f, 0.f, 1.f);
}

// -----------------------------------------------------------------------------------------------------
// Drift: velocity follows a commanded arc, heading holds a target slip angle
// -----------------------------------------------------------------------------------------------------
void AApexVehicle::UpdateDriftState(const FApexDriveFrame& F)
{
	using namespace ApexVeh;
	const FVector Vg = FVector::VectorPlaneProject(F.Vel, F.GroundN);
	const float Sp = Vg.Size();
	if (Sp > 200.f)
	{
		const FVector Dir = Vg / Sp;
		const float SinA = FVector::DotProduct(FVector::CrossProduct(Dir, F.FwdG), F.GroundN);
		const float CosA = FVector::DotProduct(Dir, F.FwdG);
		SlipAngleDeg = FMath::RadiansToDegrees(FMath::Atan2(SinA, CosA));
	}
	else
	{
		SlipAngleDeg = 0.f;
	}

	// chain timer runs while not drifting
	if (!bDrifting && DriftChainCount > 0)
	{
		DriftChainTimer -= F.Dt;
		if (DriftChainTimer <= 0.f)
		{
			FlushDriftChain(true);
		}
	}

	if (!bDrifting)
	{
		// The brake alone starts one only once the wheel is really turned: a dab of steering while slowing down is not a slide.
		// Nor is the opposite lock that catches the last one: with the brake still down that threw the car into the next slide, left, right,
		// left, down a straight.
		DriftCatch = FMath::FInterpConstantTo(DriftCatch, 0.f, F.Dt, 1.f);
		const bool bCatching = DriftCatch * SteerInput < 0.f;
		const bool bWantsDrift = FMath::Abs(SteerInput) > 0.4f && (bHandbrakeInput || (BrakeInput > 0.35f && !bCatching && FMath::Abs(SteerSmoothed) > 0.55f && SteerSmoothed * SteerInput > 0.f));
		if (bWantsDrift && DriftCooldown <= 0.f && F.FwdSpeed > DriftMinSpeed && NumWheelsOnGround >= 3)
		{
			bDrifting = true;
			++Stats.Drifts;
			DriftDir = FMath::Sign(SteerInput);
			DriftTime = 0.f;
			DriftCounterSteerTime = 0.f;
			DriftNeutralTime = 0.f;
			DriftSegmentScore = 0.f;
			if (DriftChainCount == 0)
			{
				DriftChainScore = 0.f;
			}
			DriftChainCount = FMath::Min(DriftChainCount + 1, 5);
			// kick the tail out
			Body->SetPhysicsAngularVelocityInDegrees(F.GroundN * DriftDir * 40.f, true);
		}
		return;
	}

	// --- drifting: exit conditions
	DriftTime += F.Dt;
	const float SteerInto = SteerInput * DriftDir;
	DriftCounterSteerTime = SteerInto < -0.35f ? DriftCounterSteerTime + F.Dt : 0.f;
	DriftNeutralTime = FMath::Abs(SteerInput) < 0.15f && !bHandbrakeInput ? DriftNeutralTime + F.Dt : 0.f;

	const bool bExit = Sp < DriftExitSpeed
		|| DriftCounterSteerTime > 0.3f
		|| DriftNeutralTime > 0.55f
		|| NumWheelsOnGround < 2
		|| F.FwdSpeed < 0.f;
	if (bExit)
	{
		EndDrift(true);
		return;
	}

	// --- score + nitro
	const float AbsSlip = FMath::Abs(SlipAngleDeg);
	if (AbsSlip > 8.f)
	{
		const float Rate = DriftScorePerSec * FMath::Clamp(AbsSlip / 30.f, 0.f, 1.4f) * FMath::Clamp(Sp / (150.f * ApexConst::KmhToCms), 0.3f, 2.f);
		DriftSegmentScore += Rate * F.Dt;
		AddNitro((DriftNitroPerSec + 0.05f * FMath::Clamp(AbsSlip / FMath::Max(MaxDriftAngle, 1.f), 0.f, 1.f)) * F.Dt);
	}
}

void AApexVehicle::ApplyDriftForces(FApexDriveFrame& F, float VTopEff)
{
	using namespace ApexVeh;
	const FVector Vg = FVector::VectorPlaneProject(F.Vel, F.GroundN);
	const float Sp = Vg.Size();
	if (Sp < 1.f)
	{
		return;
	}
	const FVector Dir = Vg / Sp;
	const float SteerInto = FMath::Clamp(SteerSmoothed * DriftDir, -1.f, 1.f);
	const float S01 = FMath::Clamp(0.5f + 0.5f * SteerInto + (bHandbrakeInput ? 0.15f : 0.f), 0.f, 1.f);

	// path: rotate the velocity at a commanded rate (tighter when steering in, wider when counter-steering)
	const float MaxRate = FMath::Min(DriftMaxPathRate, DriftMaxLatAccel / Sp);
	float PathRate = DriftDir * FMath::Lerp(0.25f, 1.f, S01) * MaxRate; // rad/s
	if (const float Guide = RoadView.bValid ? CVarDriftGuide.GetValueOnGameThread() : 0.f; Guide > 0.f)
	{
		// The slide follows the bend by itself, and the wheel moves the car across the road: in to cut the corner, out to run wide.
		// At a fixed turn rate a short tap at 250 km/h turned the car 20 degrees whether the road did or not, into the inside wall.
		const float Along = (float)FVector::DotProduct(Dir, RoadView.Fwd), Across = (float)FVector::DotProduct(Dir, RoadView.Right);
		const float Off = FMath::Atan2(-Across, FMath::Max(Along, 0.05f));       // + = the road goes off to the right of where we go
		// How far off the road's own direction: up to 16 degrees, and less the nearer the wall on that side is, so that a slide held
		// all the way through a bend ends up running along the inside instead of into it. (A gap in the wall is a way out.)
		float Aim = SteerSmoothed * 0.28f;
		const float Side = Aim >= 0.f ? 1.f : -1.f;
		const float Room = RoadView.Half - BodyWidth * 0.5f - 110.f - RoadView.Lateral * Side;
		const float AimMax = FMath::Max(Room, -100.f) / (Sp * 0.75f);
		if (FMath::Abs(Aim) > AimMax)
		{
			const FVector Beyond = F.Loc + RoadView.Fwd * (Sp * 0.35f) + RoadView.Right * (Side * RoadView.Half - RoadView.Lateral + Side * 320.f);
			const AApexTrack* Track = CachedTrack.Get();
			if (!Track || Track->IsOffTrack(Beyond)) { Aim = Side * AimMax; }
		}
		const float Follow = RoadView.Curve * Sp + (Off + Aim) * 2.2f;
		PathRate = FMath::Lerp(PathRate, DriftDir * FMath::Clamp(Follow * DriftDir, -0.3f * MaxRate, 1.1f * MaxRate), Guide);
	}
	float WallSide = 0.f;
	if (const float Help = WallHelp(F, WallSide); Help > 0.f)
	{
		PathRate -= WallSide * Help * 0.6f * MaxRate;
		WallHelpSeen = FMath::Max(WallHelpSeen, Help);
	}
	const FVector TurnPerp = FVector::CrossProduct(F.GroundN, Dir);
	Body->AddForce(TurnPerp * (Sp * PathRate) * F.GroundedFrac, NAME_None, true);

	// heading: hold the target slip angle on top of the path rotation
	const float TargetSlip = DriftDir * FMath::Lerp(DriftMinAngle, MaxDriftAngle, S01);
	const float DesiredYaw = FMath::RadiansToDegrees(PathRate) + (TargetSlip - SlipAngleDeg) * DriftSlipGain;
	const float Current = FVector::DotProduct(F.AngVelDeg, F.GroundN);
	Body->AddTorqueInDegrees(F.GroundN * ((DesiredYaw - Current) * DriftYawResponse) * F.GroundedFrac, NAME_None, true);

	const bool bFrontSkid = FMath::Abs(SlipAngleDeg) > 22.f;
	for (int32 i = 0; i < 4; ++i)
	{
		Wheels[i].bSkidding = !Wheels[i].bFront || bFrontSkid;
	}
	(void)VTopEff;
}

void AApexVehicle::EndDrift(bool bPayout)
{
	if (!bDrifting)
	{
		return;
	}
	bDrifting = false;
	DriftCatch = DriftDir;   // (a second)
	DriftCooldown = 0.2f;
	DriftRecoverTimer = 0.3f; // softer grip for a moment so the straighten-up is smooth, not a snap
	if (bPayout)
	{
		DriftChainScore += DriftSegmentScore * DriftChainMultiplier();
		DriftChainTimer = ApexVeh::DriftChainWindow;
	}
	else
	{
		DriftChainScore = 0.f;
		DriftChainCount = 0;
	}
	DriftSegmentScore = 0.f;
	DriftDir = 0.f;
}

void AApexVehicle::FlushDriftChain(bool bPayout)
{
	if (bPayout && DriftChainScore >= ApexVeh::DriftMinPayout)
	{
		FireScore(EApexScoreEvent::Drift, FMath::RoundToFloat(DriftChainScore));
	}
	DriftChainScore = 0.f;
	DriftChainCount = 0;
	DriftChainTimer = 0.f;
}

// -----------------------------------------------------------------------------------------------------
// Air control, lighter gravity, pre-landing levelling
// -----------------------------------------------------------------------------------------------------
void AApexVehicle::ApplyAirControl(const FApexDriveFrame& F)
{
	using namespace ApexVeh;
	if (bRighting || DownTime > 0.1f)
	{
		for (FApexWheelState& Wh : Wheels) { Wh.bSkidding = false; }
		return; // UpdateRighting has the car
	}

	// ~0.85 g while airborne: jumps hang a little
	Body->AddForce(FVector(0.f, 0.f, Gravity * (1.f - AirGravityScale)), NAME_None, true);

	for (FApexWheelState& Wh : Wheels) { Wh.bSkidding = false; }
	if (bDrifting && AirTime > 0.4f)
	{
		EndDrift(true);
	}

	// A flight that is going to come down beside the road is bent back towards it, gently and early. Nearly every reset of a run
	// started at a ramp: a few degrees off at the lip are 15 m sideways after 300 m of air, and nothing the driver can do about it.
	AirGuideTimer -= F.Dt;
	if (AirGuideTimer <= 0.f)
	{
		AirGuideTimer = 0.1f;
		AirGuide = FVector::ZeroVector;
		AApexTrack* Track = GetTrack();
		if (Track && bInputEnabled && AirTime > 0.08f && F.Speed > 1500.f && !bOldLaunch)
		{
			const float T = FMath::Clamp(TimeToGround(F), 0.35f, 5.f);
			const FVector Land = F.Loc + FVector(F.Vel.X, F.Vel.Y, 0.f) * T;
			// The road it is flying over: the main one, or the shortcut it left the ground on.
			auto MainFrame = [Track](const FVector& P, FVector& Centre, FVector& Out, float& Half)
			{
				const float D = Track->GetDistanceAlongTrack(P);
				const FTransform X = Track->GetTransformAtDistance(D);
				Centre = X.GetLocation();
				Out = X.GetRotation().GetRightVector().GetSafeNormal2D();
				Half = Track->GetWidthAtDistance(D) * 0.5f;
			};
			FVector Centre, Out;
			float Half = 0.f;
			MainFrame(F.Loc, Centre, Out, Half);
			const FApexTrackRoad* Cut = nullptr;
			float Beside = FMath::Abs((float)FVector::DotProduct(F.Loc - Centre, Out)) - Half;
			auto Nearest = [](const FApexTrackRoad& Road, const FVector& P)
			{
				int32 Best = 0;
				double BestSq = TNumericLimits<double>::Max();
				for (int32 i = 0; i < Road.Samples.Num(); i += 4)
				{
					const double Sq = FVector::DistSquared2D(Road.Samples[i].Location, P);
					if (Sq < BestSq) { BestSq = Sq; Best = i; }
				}
				return Best;
			};
			for (int32 r = 1; r < Track->GetNumRoads() && Beside > 0.f; ++r)
			{
				const FApexTrackRoad& Road = Track->GetRoad(r);
				if (Road.Samples.Num() > 8 && Road.Bounds.IsInside(FVector2D(F.Loc)))
				{
					const FApexTrackSample& S = Road.Samples[Nearest(Road, F.Loc)];
					const float Off = FMath::Abs((float)FVector::DotProduct(F.Loc - S.Location, S.Right.GetSafeNormal2D())) - S.HalfWidth;
					if (Off < Beside) { Beside = Off; Cut = &Road; }
				}
			}
			MainFrame(Land, Centre, Out, Half);
			if (Cut)
			{
				const int32 i = Nearest(*Cut, Land);
				if (i < Cut->Samples.Num() - 8)     // (past its end the main road takes over again)
				{
					Centre = Cut->Samples[i].Location;
					Out = Cut->Samples[i].Right.GetSafeNormal2D();
					Half = Cut->Samples[i].HalfWidth;
				}
			}
			const float Lat = (float)FVector::DotProduct(Land - Centre, Out);
			const float Side = Lat >= 0.f ? 1.f : -1.f;
			float Over = FMath::Abs(Lat) + 180.f - Half;     // beyond the edge, and most of a car's width inside it
			if (Over > 0.f && !Track->IsOffTrack(FVector(Land.X, Land.Y, Centre.Z + 100.f) + Out * (Side * 430.f)))
			{
				Over = 0.f;     // there is another road there
			}
			if (Over > 0.f)
			{
				// (Sliding off a crest flat out takes more than 2 g: 420 km/h thirteen degrees off line is 40 m sideways in 1.6 s.)
				AirGuide = Out * (-Side * FMath::Min(2.f * Over / (T * T), 2200.f));
			}
		}
	}
	Body->AddForce(AirGuide, NAME_None, true);

	if (!UsesLegacyAirControl())
	{
		ApplyAirRotation(F);
		return;
	}

	// Comparison path: -ApexOldAirControl restores the previous rotation
	// controller, while -ApexOldLaunch also restores the older launch model.
	const FVector W = F.AngVelDeg;
	const bool bOld = bOldLaunch;
	// Steering held over the lip is the ground line, not a trick: it only spins the car once it has been
	// released and pressed again (the AI eases its steer to zero in the air, so its flights stay straight).
	if (!bAirSteerArmed && FMath::Abs(SteerInput) < 0.1f)
	{
		bAirSteerArmed = true;
	}
	const float Steer = (bInputEnabled && bAirSteerArmed) ? SteerSmoothed : 0.f;
	const float Roll = bInputEnabled ? AirRollInput : 0.f;

	FVector Torque = FVector::ZeroVector;

	// yaw: steer sets a target spin rate; no input holds the heading (the spin dies in ~0.3 s)
	const float YawRate = FVector::DotProduct(W, F.Up);
	if (FMath::Abs(Steer) > 0.1f)
	{
		Torque += F.Up * ((Steer * AirYawRate - YawRate) * AirControlGain * 0.75f);
	}
	else if (AirSpinAssistTimer <= 0.f)
	{
		// Hands off the wheel, the nose comes round to where the car is flying by the time it lands. A tap of the key in the air, or a
		// slide carried over the lip, landed it sideways or backwards: eight seconds lost turning round.
		float Want = 0.f;
		const FVector Fv(F.Vel.X, F.Vel.Y, 0.f), Ff(F.Fwd.X, F.Fwd.Y, 0.f);
		if (!bOld && F.Speed > 1500.f && F.Up.Z > 0.5f && Ff.SizeSquared() > 0.25)
		{
			float Off = FMath::FindDeltaAngleDegrees((float)Ff.Rotation().Yaw, (float)Fv.Rotation().Yaw);
			if (YawRate * Off < 0.f && FMath::Abs(YawRate) > 90.f && FMath::Abs(Off) > 90.f) { Off += 360.f * FMath::Sign(YawRate); }   // nearer going on round
			Want = FMath::Clamp(Off / FMath::Max(TimeToGround(F) - 0.15f, 0.12f), -320.f, 320.f);
		}
		Torque += F.Up * ((Want - YawRate) * (bOld ? 0.8f : FMath::Max(AirYawHold, FMath::Abs(Want) * 0.04f)));
	}

	// roll: positive input rolls right (right side down). Angular velocity about -Fwd rolls right.
	const float RollRate = -FVector::DotProduct(W, F.Fwd);
	// Hands off the roll: a turn that is under way is hurried, or eased, so that it comes round just before the wheels touch. If
	// there is no time to finish it, it goes back the short way. Holding the roll into the ground is still a wreck.
	bool bGuided = false;
	if (!bOld && FMath::Abs(Roll) <= 0.1f && (bAirRollAssisted || AirTime > 0.3f))
	{
		const float Tilt = FMath::RadiansToDegrees(FMath::Atan2((float)F.Right.Z, (float)F.Up.Z));   // + = right side up; rolling right lowers it
		const float Dir = FMath::Abs(RollRate) > 30.f ? FMath::Sign(RollRate) : (Tilt >= 0.f ? 1.f : -1.f);
		float Ahead = FMath::Fmod(Dir * Tilt + 720.f, 360.f);         // degrees of roll left to upright, going on
		if (bAirRollAssisted && FMath::Abs(AirRollTotal) > 270.f && (Ahead < 12.f || Ahead > 300.f))
		{
			AirSpinAssistTimer = 0.f;   // round: catch it (below)
		}
		const bool bTurning = bAirRollAssisted && AirSpinAssistTimer > 0.f;
		if (bTurning || (F.Up.Z < 0.5f && FMath::Abs(Tilt) > 60.f))
		{
			if (bTurning) { AirSpinAssistTimer = FMath::Max(AirSpinAssistTimer, 0.2f); }   // long flights: until it is round
			if (bTurning && Ahead < 90.f && FMath::Abs(AirRollTotal) < 150.f) { Ahead += 360.f; }   // it left the lip already twisted
			const float Time = FMath::Max(TimeToGround(F) - 0.18f, 0.08f);
			const float Back = 360.f - FMath::Fmod(Ahead, 360.f);
			float Rate = Dir * FMath::Min(FMath::Clamp(Ahead / Time, 170.f, RollGuideMaxRate), FMath::Max(Ahead * 7.f, 60.f));
			if (Ahead / Time > RollGuideMaxRate && Back < Ahead)
			{
				Rate = -Dir * FMath::Clamp(Back / Time, 120.f, RollGuideMaxRate);
			}
			Torque += -F.Fwd * ((Rate - RollRate) * 9.f);
			bGuided = true;
		}
	}
	const bool bAssist = AirSpinAssistTimer > 0.f;
	if (bGuided)
	{
	}
	else if (FMath::Abs(Roll) > 0.1f)
	{
		Torque += -F.Fwd * ((Roll * AirRollRate - RollRate) * AirControlGain);
	}
	else if (!bAssist)
	{
		// A ramp roll that has already gone round once is finished: catch it at the next upright pass instead of
		// letting it spin on for the rest of a long flight, and keep it turning until then.
		const bool bRampRollDone = !bOld && bAirRollAssisted && FMath::Abs(AirRollTotal) >= 270.f && AirSpinAssistTimer <= 0.f;
		if (!bOld && F.Up.Z > 0.5f && (FMath::Abs(RollRate) < AirRollLevelMaxRate || bRampRollDone))
		{
			// No trick input and roughly upright: settle back to level (a lip that is not quite square, a nudge from
			// a rival). Faster spins carry, so a released barrel roll still finishes on its own momentum.
			const float RollDeg = FMath::RadiansToDegrees(FMath::Atan2((float)F.Right.Z, (float)F.Up.Z)); // + = right side up
			const float Desired = FMath::Clamp(RollDeg * AirRollLevelRate, -120.f, 120.f);
			Torque += -F.Fwd * ((Desired - RollRate) * (bRampRollDone ? 9.f : 2.5f));
		}
		else if (bRampRollDone)
		{
			const float Keep = FMath::Sign(AirRollTotal) * AirRollLevelMaxRate;
			if (FMath::Abs(RollRate) < AirRollLevelMaxRate)
			{
				Torque += -F.Fwd * ((Keep - RollRate) * 2.5f);
			}
		}
		else
		{
			Torque += -F.Fwd * (-RollRate * 0.6f);
		}
	}

	// pitch: nose gently follows the trajectory so jumps look like flights, not tumbles
	if (!bAssist && F.Speed > 500.f && FMath::Abs(Roll) < 0.1f)
	{
		const float VelPitch = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(F.Vel.Z / F.Speed, -1.f, 1.f)));
		const float TargetPitch = FMath::Clamp(VelPitch, -35.f, 25.f);
		const float CurPitch = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(F.Fwd.Z, -1.f, 1.f)));
		const float NoseUpRate = -FVector::DotProduct(W, F.Right);   // +Right angular velocity pitches nose down
		const float DesiredRate = FMath::Clamp((TargetPitch - CurPitch) * 2.5f, -90.f, 90.f);
		if (F.Up.Z > 0.3f)
		{
			Torque += -F.Right * ((DesiredRate - NoseUpRate) * 3.f);
		}
	}

	// pre-landing levelling: if the ground is close and we're roughly upright, align to it
	if (FMath::Abs(Roll) < 0.3f)
	{
		FHitResult Hit;
		const FVector Start = F.Loc;
		const FVector End = Start - FVector(0.f, 0.f, 1500.f);
		if (GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, TraceParams))
		{
			const float FallSpeed = FMath::Max(-F.Vel.Z, 50.f);
			const float TimeToImpact = Hit.Distance / FallSpeed;
			const float Upright = FVector::DotProduct(F.Up, Hit.ImpactNormal);
			if (TimeToImpact < 0.45f && Upright > 0.35f)
			{
				const FVector Axis = FVector::CrossProduct(F.Up, Hit.ImpactNormal);
				const float AxisLen = Axis.Size();
				const float AngleDeg = FMath::RadiansToDegrees(FMath::Atan2(AxisLen, Upright));
				const FVector DesiredPerp = AxisLen > KINDA_SMALL_NUMBER ? (Axis / AxisLen) * AngleDeg * 6.f : FVector::ZeroVector;
				const FVector CurPerp = W - F.Up * YawRate;
				// override roll/pitch control with levelling (keep yaw control)
				Torque = F.Up * FVector::DotProduct(Torque, F.Up) + (DesiredPerp - CurPerp) * 8.f;
			}
		}
	}

	Body->AddTorqueInDegrees(Torque, NAME_None, true);
}

// Only orientation control changes. Launch linear velocity, air gravity, road
// guide, camera, landing response and all grounded driving code are unchanged.
void AApexVehicle::ApplyAirRotation(const FApexDriveFrame& F)
{
	const FVector W = F.AngVelDeg;
	const float RollInput = bInputEnabled ? AirRollInput : 0.f;
	const float RollRate = -FVector::DotProduct(W, F.Fwd);
	const float Tilt = FMath::RadiansToDegrees(FMath::Atan2((float)F.Right.Z, (float)F.Up.Z));
	const ApexAir::FRollResult Roll = ApexAir::Roll(RollInput, RollRate, Tilt, AirRollTotal,
		bAirRampMomentum, bAirRollManeuver);
	bAirRampMomentum = Roll.bRampMomentum;
	bAirRollManeuver = Roll.bRollManeuver;
	if (!bAirRampMomentum) { AirSpinAssistTimer = 0.f; }

	bAirSteerArmed = ApexAir::SteeringArmed(bAirSteerArmed, bAirRollManeuver, SteerInput);
	const float Steer = bInputEnabled && bAirSteerArmed && ApexAir::HasInput(SteerInput) ? SteerSmoothed : 0.f;

	const ApexAir::FAxisFrame Axes = ApexAir::MakeAxisFrame({F.Fwd.X, F.Fwd.Y, F.Fwd.Z});
	FVector Torque = -F.Fwd * Roll.Acceleration;
	if (!Axes.bValid)
	{
		// Near vertical there is no well-defined heading. Brake the two
		// unwanted axes instead of choosing an arbitrary yaw direction.
		Torque -= (W - F.Fwd * FVector::DotProduct(W, F.Fwd)).GetClampedToMaxSize(300.f) * 2.f;
		Body->AddTorqueInDegrees(Torque, NAME_None, true);
		return;
	}

	const FVector PitchAxis(Axes.Pitch.X, Axes.Pitch.Y, Axes.Pitch.Z);
	const FVector YawAxis(Axes.Yaw.X, Axes.Yaw.Y, Axes.Yaw.Z);
	const float YawRate = FVector::DotProduct(W, YawAxis);
	const float PitchRate = -FVector::DotProduct(W, PitchAxis);

	// Deliberate flat spins remain when upright. During a barrel roll yaw is
	// damped in a stable frame, so rolling cannot turn steering into pitch.
	float AutoYaw = 0.f;
	if (!bAirRollManeuver && !ApexAir::HasInput(Steer) && F.Speed > 1500.f && F.Up.Z > 0.5f)
	{
		const FVector Fv(F.Vel.X, F.Vel.Y, 0.f), Ff(F.Fwd.X, F.Fwd.Y, 0.f);
		if (Fv.SizeSquared() > 1.f && Ff.SizeSquared() > 0.25)
		{
			const float Off = FMath::FindDeltaAngleDegrees((float)Ff.Rotation().Yaw, (float)Fv.Rotation().Yaw);
			AutoYaw = FMath::Clamp(Off / FMath::Max(TimeToGround(F) - 0.15f, 0.12f), -190.f, 190.f);
		}
	}
	Torque += YawAxis * ApexAir::YawAcceleration(Steer, YawRate, AutoYaw, bAirRollManeuver);

	// Pitch follows the ballistic path rather than the rolling shell's axle.
	const float CurrentPitch = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp((float)F.Fwd.Z, -1.f, 1.f)));
	const float TargetPitch = F.Speed > 500.f ? FMath::Clamp(
		FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp((float)(F.Vel.Z / F.Speed), -1.f, 1.f))), -35.f, 25.f)
		: CurrentPitch;
	float PitchAccel = ApexAir::PitchAcceleration(TargetPitch, CurrentPitch, PitchRate, bAirRollManeuver);
	float RollAccel = Roll.Acceleration;

	// Landing assistance is proportional, late, and only when the driver has
	// let go. A committed roll or flat spin is never overwritten by a snap.
	if (!ApexAir::HasInput(RollInput) && !ApexAir::HasInput(Steer) && F.Vel.Z < -50.f)
	{
		FHitResult Hit;
		if (GetWorld()->LineTraceSingleByChannel(Hit, F.Loc, F.Loc - FVector(0.f, 0.f, 1500.f), ECC_Visibility, TraceParams) && Hit.ImpactNormal.Z > 0.35f)
		{
			const float Upright = FVector::DotProduct(F.Up, Hit.ImpactNormal);
			const float Clearance = FMath::Max((float)Hit.Distance + GroundZ, 0.f);
			const float Seconds = Clearance / FMath::Max((float)-F.Vel.Z, 50.f);
			const float Blend = ApexAir::ImpactBlend(Seconds, Upright, true, false,
				bAirRampMomentum && FMath::Abs(RollRate) > 65.f);
			if (Blend > 0.f)
			{
				const FVector Axis = FVector::CrossProduct(F.Up, Hit.ImpactNormal);
				const float Len = Axis.Size();
				const float Angle = FMath::RadiansToDegrees(FMath::Atan2(Len, Upright));
				const FVector Desired = Len > KINDA_SMALL_NUMBER ? (Axis / Len) * Angle * 4.f : FVector::ZeroVector;
				const float WantRoll = ApexAir::Limit(-(float)FVector::DotProduct(Desired, F.Fwd), 120.f);
				const float WantPitch = ApexAir::Limit(-(float)FVector::DotProduct(Desired, PitchAxis), 90.f);
				RollAccel = FMath::Lerp(RollAccel, ApexAir::Limit((WantRoll - RollRate) * 5.f, ApexAir::MaxRollAcceleration), Blend);
				PitchAccel = FMath::Lerp(PitchAccel, ApexAir::Limit((WantPitch - PitchRate) * 5.f, ApexAir::MaxPitchAcceleration), Blend);
			}
		}
	}
	Torque = YawAxis * FVector::DotProduct(Torque, YawAxis) - F.Fwd * RollAccel - PitchAxis * PitchAccel;
	Body->AddTorqueInDegrees(Torque, NAME_None, true);
}

// -----------------------------------------------------------------------------------------------------
// Proximity: near misses, slipstream (cached neighbour list, refreshed every 0.5 s)
// -----------------------------------------------------------------------------------------------------
FApexProximityEntry* AApexVehicle::FindProximity(const AActor* Actor)
{
	for (FApexProximityEntry& E : Proximity)
	{
		if (E.Actor.Get() == Actor)
		{
			return &E;
		}
	}
	return nullptr;
}

void AApexVehicle::RefreshProximityList(const FApexDriveFrame& F)
{
	using namespace ApexVeh;
	UWorld* World = GetWorld();
	const float R2 = ProximityRadius * ProximityRadius;
	for (FApexProximityEntry& E : Proximity)
	{
		E.bSeen = false;
	}

	auto Consider = [&](AActor* A, bool bVehicle)
	{
		if (!A || A == this || A->IsActorBeingDestroyed())
		{
			return;
		}
		if (FVector::DistSquared(A->GetActorLocation(), F.Loc) > R2)
		{
			return;
		}
		if (FApexProximityEntry* Existing = FindProximity(A))
		{
			Existing->bSeen = true;
			return;
		}
		FApexProximityEntry& E = Proximity.AddDefaulted_GetRef();
		E.Actor = A;
		E.bIsVehicle = bVehicle;
		E.bSeen = true;
		E.bHasPrev = false;
	};

	for (TActorIterator<AApexVehicle> It(World); It; ++It)
	{
		Consider(*It, true);
	}
	for (TActorIterator<AApexTrafficCar> It(World); It; ++It)
	{
		Consider(*It, false);
	}

	for (int32 i = Proximity.Num() - 1; i >= 0; --i)
	{
		if (!Proximity[i].bSeen || !Proximity[i].Actor.IsValid())
		{
			Proximity.RemoveAtSwap(i, 1, EAllowShrinking::No); // UE-API-CHECK: EAllowShrinking overload (5.4+)
		}
	}
}

void AApexVehicle::UpdateProximity(const FApexDriveFrame& F)
{
	using namespace ApexVeh;
	ProximityRefreshTimer -= F.Dt;
	if (ProximityRefreshTimer <= 0.f)
	{
		ProximityRefreshTimer = ProximityRefresh;
		RefreshProximityList(F);
	}

	const bool bCanScore = bInputEnabled && !bWrecked && !bGhosted;
	bool bSlipNow = false;

	for (FApexProximityEntry& E : Proximity)
	{
		AActor* Other = E.Actor.Get();
		if (!Other)
		{
			continue;
		}
		const FVector OLoc = Other->GetActorLocation();
		E.Velocity = Other->GetVelocity(); // AApexTrafficCar overrides GetVelocity with its kinematic velocity
		E.PrevLocation = OLoc;

		const FVector Rel = OLoc - F.Loc;
		const float Longi = FVector::DotProduct(Rel, F.Fwd);
		const float Lat = FMath::Abs(FVector::DotProduct(Rel, F.Right));
		const float Vert = FMath::Abs(FVector::DotProduct(Rel, F.Up));

		bool bOtherOut = false;
		if (E.bIsVehicle)
		{
			if (const AApexVehicle* Car = Cast<AApexVehicle>(Other))
			{
				bOtherOut = Car->IsWrecked() || Car->IsGhosted();
			}
		}
		else if (const AApexTrafficCar* Traffic = Cast<AApexTrafficCar>(Other))
		{
			bOtherOut = Traffic->IsSmashed() || WasRecentVictim(Other, F.Now, 6.f);
		}

		// near miss: we pass it (it goes from ahead of our centre to behind) close alongside, fast, untouched
		if (bCanScore && !bOtherOut && E.bHasPrev && E.PrevLongitudinal > 0.f && Longi <= 0.f
			&& Lat < NearMissLateral && Vert < NearMissVertical
			&& F.Now >= E.NearMissCooldownUntil && F.Now >= E.TouchedUntil)
		{
			const float RelFwd = FVector::DotProduct(F.Vel - E.Velocity, F.Fwd);
			if (RelFwd > NearMissRelSpeed && F.FwdSpeed > NearMissMinSpeed)
			{
				E.NearMissCooldownUntil = F.Now + NearMissCooldown;
				FireScore(EApexScoreEvent::NearMiss, 1.f);
				++Stats.NearMisses;
				AddNitro(NitroNearMiss);
			}
		}
		E.PrevLongitudinal = Longi;
		E.bHasPrev = true;

		// slipstream: tucked in behind an opponent heading the same way
		if (E.bIsVehicle && !bOtherOut && Longi > 300.f && Longi < SlipMaxDist && Lat < SlipMaxLateral && Vert < 400.f
			&& F.FwdSpeed > SlipMinSpeed && FVector::DotProduct(Other->GetActorForwardVector(), F.Fwd) > 0.8f)
		{
			bSlipNow = true;
		}
	}

	bSlipstreaming = bSlipNow && bCanScore && NumWheelsOnGround > 0;
	if (bSlipstreaming)
	{
		SlipstreamTime += F.Dt;
		SlipstreamLostTime = 0.f;
		AddNitro(NitroSlipPerSec * F.Dt);
		if (!bSlipstreamEventFired && SlipstreamTime > 1.0f)
		{
			bSlipstreamEventFired = true;
			FireScore(EApexScoreEvent::Slipstream, 0.f);
		}
	}
	else
	{
		SlipstreamTime = 0.f;
		SlipstreamLostTime += F.Dt;
		if (SlipstreamLostTime > 2.f)
		{
			bSlipstreamEventFired = false;
		}
	}
	// small drag reduction while drafting (eased)
	SlipstreamBonus = FMath::FInterpTo(SlipstreamBonus, bSlipstreaming ? 0.06f : 0.f, F.Dt, 2.f);
}

// -----------------------------------------------------------------------------------------------------
// Auto-respawn + last good position
// -----------------------------------------------------------------------------------------------------
void AApexVehicle::UpdateAutoRespawn(const FApexDriveFrame& F)
{
	using namespace ApexVeh;
	AApexTrack* Track = GetTrack();

	// fell off the world
	const float KillZ = Track ? Track->GetMinZ() - 2000.f : -100000.f;
	if (F.Loc.Z < KillZ || F.Loc.ContainsNaN())
	{
		Recover(TEXT("below the world"));
		return;
	}

	OffTrackCheckTimer -= F.Dt;
	if (OffTrackCheckTimer <= 0.f)
	{
		OffTrackCheckTimer = 0.2f;
		bOffTrackNow = false;
		if (Track)
		{
			// Behind the barrier counts as off the road, so the test point sits 1.5 m further out than the car. Flying over the road
			// is fine at any height; flying beside it is not, and neither is dropping past the deck.
			const FTransform Road = Track->GetTransformAtDistance(Track->GetDistanceAlongTrack(F.Loc));
			const FVector Out = Road.GetRotation().GetRightVector();
			const float Side = FVector::DotProduct(F.Loc - Road.GetLocation(), Out) >= 0.f ? 1.f : -1.f;
			bOffTrackNow = Track->IsOffTrack(F.Loc) || Track->IsOffTrack(F.Loc + Out * (Side * 150.f));
			if (bOffTrackNow && bInputEnabled && F.Loc.Z < Road.GetLocation().Z - 1500.f && F.Vel.Z < -500.f && Track->IsOffTrack(F.Loc))
			{
				OffTrackTimer += 0.4f; // falling past the road: there is nothing to land on
			}
			else if (bOffTrackNow && bInputEnabled && NumWheelsOnGround >= 2 && Track->IsOffTrack(F.Loc))
			{
				OffTrackTimer += 0.2f; // standing outside the wall: no way back from here
			}
		}
		OffTrackTimer = bOffTrackNow && bInputEnabled ? OffTrackTimer + 0.2f : 0.f;
		Stats.OffTime += OffTrackTimer > 0.f ? 0.2f : 0.f;
	}

	// remember where we were last driving properly
	LastGoodTimer -= F.Dt;
	if (LastGoodTimer <= 0.f && NumWheelsOnGround >= 3 && F.Up.Z > 0.7f && !bGhosted && !bOffTrackNow)
	{
		LastGoodTimer = 0.5f;
		LastGoodLocation = F.Loc;
		LastGoodTransform = F.TM;
		LastGoodSpeed = F.Speed;
		bHasLastGood = true;
	}

	if (!bInputEnabled)
	{
		DownTime = TroubleTime = StuckTimer = 0.f;
		bRighting = false;
		return;
	}

	UpdateRighting(F);

	// On the pedals and going nowhere: nosed into a wall, hung up on something, spinning on the spot.
	const bool bTrying = ThrottleInput > 0.3f || BrakeInput > 0.3f || NitroTier != EApexNitroTier::Off;
	if (!bTrying || FVector::DistSquared2D(F.Loc, StuckAnchor) > FMath::Square(400.f))
	{
		StuckAnchor = F.Loc;
		StuckTimer = 0.f;
	}
	else
	{
		StuckTimer += F.Dt;
	}

	if (TroubleTime > ResetAfterDown) { Recover(TEXT("on its roof")); }
	else if (OffTrackTimer > ResetAfterOffTrack) { Recover(TEXT("off the road")); }
	else if (StuckTimer > ResetAfterStuck) { Recover(TEXT("stuck")); }
	else if (AirTime > 8.f) { Recover(TEXT("in the air")); }
}

void AApexVehicle::UpdateRunUp(const FApexDriveFrame& F)
{
	using namespace ApexVeh;
	if (RunUpTimer <= 0.f)
	{
		return;
	}
	RunUpTimer = bIsAirborne && AirTime > 0.3f ? 0.f : RunUpTimer - F.Dt;
	const float Along = (float)FVector::DotProduct(F.Vel, F.Fwd);
	const AApexTrack* Track = GetTrack();
	if (!Track || !bInputEnabled || bWrecked || NumWheelsOnGround < 2 || ThrottleInput < 0.3f || Along >= RunUpLipSpeed)
	{
		return;
	}
	const float D = Track->GetDistanceAlongTrack(F.Loc);
	const float ToLip = Track->GetDistanceToGap(D);
	// Pointing down the road, in the last stretch before the lip: the acceleration that gets there at the speed it takes.
	if (ToLip < RunUpReach && FVector::DotProduct(F.Fwd, Track->GetTransformAtDistance(D).GetRotation().GetForwardVector()) > 0.9f)
	{
		const float Need = (RunUpLipSpeed * RunUpLipSpeed - Along * FMath::Abs(Along)) / (2.f * FMath::Max(ToLip, 500.f));
		Body->AddForce(F.Fwd * FMath::Clamp(Need, 0.f, RunUpMaxAccel), NAME_None, true);
	}
}

void AApexVehicle::UpdateRighting(const FApexDriveFrame& F)
{
	using namespace ApexVeh;
	// Down: hardly a wheel on the ground, tipped over or going nowhere, and something right under the body. The old test waited for
	// the car to slow to 25 km/h, and with next to no friction on the shell that took half a minute from 300.
	bool bDown = false;
	if (NumWheelsOnGround < 2 && (F.Up.Z < 0.45f || F.Speed < 400.f) && FMath::Abs(F.Vel.Z) < 700.f)
	{
		FHitResult Hit;
		const float Reach = F.Up.Z < 0.45f ? 135.f : -GroundZ + 60.f;
		bDown = GetWorld()->LineTraceSingleByChannel(Hit, F.Loc, F.Loc - FVector(0.f, 0.f, Reach), ECC_Visibility, TraceParams);
	}
	if (NumWheelsOnGround >= 3 && F.Up.Z > 0.7f)
	{
		DownTime = TroubleTime = 0.f;
		bRighting = false;
		return;
	}
	DownTime = bDown ? DownTime + F.Dt : FMath::Max(DownTime - 2.f * F.Dt, 0.f);
	if (bDown || bRighting)
	{
		TroubleTime += F.Dt;
		Stats.DownTime += F.Dt;
	}

	if (!bRighting)
	{
		if (DownTime <= RightAfter)
		{
			return;
		}
		bRighting = true;
		RightingTime = 0.f;
		++Stats.Rightings;
		FVector V = F.Vel * 0.94f;
		V.Z = FMath::Max((float)V.Z, RightingHop);
		Body->SetPhysicsLinearVelocity(V);
		if (AirLogOn())
		{
			UE_LOG(LogApex, Log, TEXT("ApexRecover: '%s'%s flips back on to its wheels at %.0f km/h (up.z %.2f, down %.2f s)"), *RacerName.ToString(),
				bIsPlayer ? TEXT(" (player)") : TEXT(""), F.Speed * ApexConst::CmsToKmh, F.Up.Z, TroubleTime);
		}
	}

	RightingTime += F.Dt;
	if (RightingTime > RightingMax)
	{
		bRighting = false; // it lies as it lies: TroubleTime resets it in a moment, or it has landed
		DownTime = 0.f;
		return;
	}
	// Roll about the long axis as far as possible (a car rolls, it does not somersault), then tidy up the pitch, and bring the nose
	// round to where the car is going.
	const float Tilt = FMath::RadiansToDegrees(FMath::Atan2((float)F.Right.Z, (float)F.Up.Z));
	const float CurRoll = -FVector::DotProduct(F.AngVelDeg, F.Fwd);
	float Need = Tilt;                                   // rolling right (+) lowers the right side
	if (FMath::Abs(Need) > 150.f && FMath::Abs(CurRoll) > 40.f && FMath::Sign(CurRoll) != FMath::Sign(Need))
	{
		Need -= FMath::Sign(Need) * 360.f;               // nearly upside down: go on the way it is already turning
	}
	const float RollRate = FMath::Sign(Need) * FMath::Clamp(FMath::Abs(Need) * 6.f, 0.f, 380.f);
	const float NoseUp = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp((float)F.Fwd.Z, -1.f, 1.f)));
	FVector W = -F.Fwd * RollRate + F.Right * FMath::Clamp(NoseUp * 5.f, -160.f, 160.f) * (F.Up.Z >= 0.f ? 1.f : -1.f);
	if (F.Vel.SizeSquared2D() > FMath::Square(400.f) && FMath::Abs(F.Fwd.Z) < 0.8f)
	{
		const float Off = FMath::FindDeltaAngleDegrees(FVector(F.Fwd.X, F.Fwd.Y, 0.f).Rotation().Yaw, FVector(F.Vel.X, F.Vel.Y, 0.f).Rotation().Yaw);
		W.Z += FMath::Clamp(Off * 3.f, -150.f, 150.f);
	}
	Body->SetPhysicsAngularVelocityInDegrees(W);
}

void AApexVehicle::Recover(const TCHAR* Why)
{
	++Stats.Resets;
	if (ApexVeh::AirLogOn())
	{
		AApexTrack* Track = GetTrack();
		const FVector L = GetActorLocation();
		UE_LOG(LogApex, Warning, TEXT("ApexRecover: '%s'%s RESET, %s: at %.0f m (lat %.1f m), %.0f km/h, up.z %.2f, down %.1f s, off %.1f s, stuck %.1f s, air %.1f s"), *RacerName.ToString(),
			bIsPlayer ? TEXT(" (player)") : TEXT(""), Why, Track ? Track->GetDistanceAlongTrack(L) / 100.f : 0.f, Track ? Track->GetLateralOffset(L) / 100.f : 0.f,
			GetSpeedKmh(), GetActorUpVector().Z, TroubleTime, OffTrackTimer, StuckTimer, AirTime);
	}
	RespawnNow(FMath::Clamp(LastGoodSpeed * ApexConst::CmsToKmh * 0.7f, 110.f, 220.f));
}

float AApexVehicle::TimeToGround(const FApexDriveFrame& F) const
{
	constexpr float G = ApexVeh::Gravity * ApexVeh::AirGravityScale;
	FHitResult Hit;
	float H = 3000.f;
	// Under where the car will be in half a second: the deck beyond a gap, not the water in it.
	const FVector At = F.Loc + FVector(F.Vel.X, F.Vel.Y, 0.f) * 0.35f;
	if (GetWorld()->LineTraceSingleByChannel(Hit, At, At - FVector(0.f, 0.f, 3000.f), ECC_Visibility, TraceParams))
	{
		H = FMath::Max((float)Hit.Distance + GroundZ, 0.f);
	}
	const float Vz = (float)F.Vel.Z;
	return (Vz + FMath::Sqrt(FMath::Max(Vz * Vz + 2.f * G * H, 0.f))) / G;
}

void AApexVehicle::UpdateWreck(const FApexDriveFrame& F)
{
	WreckTimer -= bIsPlayer ? FMath::Min((float)FApp::GetDeltaTime(), 0.1f) : F.Dt;   // real time for the player: the slow motion is part of it
	UpdateWreckCamera(F);
	for (FApexWheelState& Wh : Wheels) { Wh.bSkidding = false; }
	if (WreckTimer <= 0.f)
	{
		// standing start where it was hit
		const FVector Shell = GetActorLocation();
		RespawnNow(0.f);
		if (ApexVeh::AirLogOn())
		{
			const AApexTrack* Track = GetTrack();
			UE_LOG(LogApex, Log, TEXT("ApexWreck: '%s'%s back after %.2f s of race time, hit at %.0f m, shell at %.0f m, restarts at %.0f m, %.0f of %.0f km/h"), *RacerName.ToString(),
				bIsPlayer ? TEXT(" (player)") : TEXT(""), GetWorld()->GetTimeSeconds() - LastWreckTime, Track ? Track->GetDistanceAlongTrack(WreckSpot) / 100.f : 0.f,
				Track ? Track->GetDistanceAlongTrack(Shell) / 100.f : 0.f, Track ? Track->GetDistanceAlongTrack(GetActorLocation()) / 100.f : 0.f, GetSpeedKmh(), PreWreckSpeedKmh);
		}
	}
}

void AApexVehicle::UpdateGhost(const FApexDriveFrame& F)
{
	if (!bGhosted)
	{
		return;
	}
	if (GhostTimer > 0.f)
	{
		GhostTimer -= F.Dt;
		if (GhostTimer <= 0.f)
		{
			// don't pop into a car we're overlapping: wait until clear
			bool bBlocked = false;
			for (const FApexProximityEntry& E : Proximity)
			{
				const AActor* A = E.Actor.Get();
				if (A && FVector::DistSquared(A->GetActorLocation(), F.Loc) < FMath::Square(BodyLength * 1.0f))
				{
					bBlocked = true;
					break;
				}
			}
			// (not after a plain reset: LastWreckTime is that of the last wreck)
			const bool bGettingAway = GetWorld()->GetTimeSeconds() - LastWreckTime < ApexVeh::WreckGhostMax && F.Speed < ApexVeh::WreckGhostSpeed;
			if (bBlocked || bGettingAway)
			{
				GhostTimer = 0.2f;
			}
			else
			{
				SetGhosted(false);
			}
		}
	}
}

// -----------------------------------------------------------------------------------------------------
// Visuals: wheels, body lean, tail lights
// -----------------------------------------------------------------------------------------------------
void AApexVehicle::UpdateWheelMotion(const FApexDriveFrame& F)
{
	FApexWheelDrive D;
	D.Dt = GetWorld()->GetDeltaSeconds(); // unclamped: the car really moves this far
	D.TimeDilation = FMath::Max(GetActorTimeDilation(), 0.01f);
	D.Throttle = ThrottleInput;
	D.Brake = BrakeInput;
	D.bHandbrake = bHandbrakeInput;
	D.bPowered = bInputEnabled && !bWrecked;
	D.bWrecked = bWrecked;
	D.bDrifting = bDrifting;
	D.DriftFrac = FMath::Clamp(FMath::Abs(SlipAngleDeg) / FMath::Max(MaxDriftAngle, 1.f), 0.f, 1.f);
	D.Nitro = NitroTier == EApexNitroTier::Off ? 0.f : (NitroTier == EApexNitroTier::Shockwave ? 1.7f : (NitroTier == EApexNitroTier::Perfect ? 1.3f : 1.f));
	D.TopSpeedCms = TopSpeedCms;

	FApexWheelContact C[4];
	const FVector YawVel = F.Up * FMath::DegreesToRadians(FVector::DotProduct(F.AngVelDeg, F.Up));
	for (int32 i = 0; i < 4; ++i)
	{
		// Road speed under this tyre along the way it points: outer wheels cover more ground, steered ones roll their own way.
		const FApexWheelState& W = Wheels[i];
		const FVector Arm = F.Fwd * W.AttachLocal.X + F.Right * W.AttachLocal.Y;
		const FVector Roll = FQuat(F.Up, FMath::DegreesToRadians(W.SteerDeg)).RotateVector(F.Fwd);
		C[i].bGrounded = W.bGrounded;
		C[i].GroundSpeed = (float)FVector::DotProduct(F.Vel + FVector::CrossProduct(YawVel, Arm), Roll);
	}
	WheelMotion->Update(D, C, 4);
}

void AApexVehicle::UpdateVisuals(const FApexDriveFrame& F)
{
	const float Dt = F.Dt;
	const float SpeedFrac = FMath::Clamp(FMath::Abs(F.FwdSpeed) / FMath::Max(TopSpeedCms, 1.f), 0.f, 1.f);
	const float MaxSteerVis = FMath::Lerp(32.f, 10.f, SpeedFrac);

	if (bOldStance)
	{
		UpdateStanceOld(F);
	}

	UpdateWheelMotion(F);
	for (int32 i = 0; i < WheelSteerNodes.Num() && i < 4; ++i)
	{
		FApexWheelState& W = Wheels[i];
		float SteerDeg = 0.f;
		if (W.bFront && !bWrecked)
		{
			SteerDeg = bDrifting ? FMath::Clamp(-SlipAngleDeg * 0.8f, -35.f, 35.f) : SteerSmoothed * MaxSteerVis;
		}
		W.SteerDeg = ApexWheelSteer(W.SteerDeg, SteerDeg, Dt);

		W.SpinDeg = WheelMotion->GetAngleDeg(i);

		// Wheel height and the shell's lift are set after physics, from the road under this frame's pose (UpdateStance).
		if (USceneComponent* Steer = WheelSteerNodes[i])
		{
			Steer->SetRelativeLocationAndRotation(FVector(W.AttachLocal.X, W.AttachLocal.Y, W.VisualZ), FRotator(0.f, W.SteerDeg, 0.f));
		}
		if (WheelSpinNodes.IsValidIndex(i) && WheelSpinNodes[i])
		{
			if (ActiveImport && !ActiveImport->WheelCamber[i].Equals(FQuat::Identity, 1.e-5f))
			{
				WheelSpinNodes[i]->SetRelativeRotation(ActiveImport->WheelCamber[i] * FRotator(-W.SpinDeg, 0.f, 0.f).Quaternion());
			}
			else
			{
				WheelSpinNodes[i]->SetRelativeRotation(FRotator(-W.SpinDeg, 0.f, 0.f));
			}
		}
	}

	// body lean from (smoothed) local acceleration: squat under power, dive under brakes, roll out of corners
	if (LeanRoot)
	{
		const FVector WorldAccel = (F.Vel - PrevVelocity) / FMath::Max(Dt, 0.001f);
		const FVector LocalAccel(FVector::DotProduct(WorldAccel, F.Fwd), FVector::DotProduct(WorldAccel, F.Right), 0.f);
		SmoothedLocalAccel = FMath::VInterpTo(SmoothedLocalAccel, NumWheelsOnGround > 0 && !bWrecked ? LocalAccel : FVector::ZeroVector, Dt, 6.f);
		const float Pitch = FMath::Clamp(SmoothedLocalAccel.X / ApexVeh::Gravity * 2.2f, MinLeanPitchDeg, MaxLeanPitchDeg);
		const float Roll = FMath::Clamp(-SmoothedLocalAccel.Y / ApexVeh::Gravity * 2.6f, -MaxLeanRollDeg, MaxLeanRollDeg);
		LeanPitchDeg = Pitch;
		LeanRollDeg = Roll;
		if (bOldStance)
		{
			LeanRoot->SetRelativeLocationAndRotation(FVector(0.f, 0.f, ActiveImport ? BodyLift : 0.f), FRotator(Pitch, 0.f, Roll));
		}
	}

	if (ActiveImport)
	{
		UpdateImportedLights(F);
	}

	// tail lights brighten under braking
	if (TaillightMID)
	{
		const float Level = (GetBrake() > 0.1f || IsHandbrakeOn()) ? 60.f : 16.f;
		if (!FMath::IsNearlyEqual(Level, TaillightLevel))
		{
			TaillightLevel = Level;
			TaillightMID->SetScalarParameterValue(ApexConst::ParamEmissive, Level);
		}
	}
}

// -----------------------------------------------------------------------------------------------------
// Stance: tyres on the road, shell on the tyres. Runs after physics.
//
// The wheels used to be placed in the pre-physics tick, clamped to the shell's arch travel. Two things went wrong at
// speed: the pose was one physics frame old, and when the clamp was hit the TYRE gave way - it sank into the road under
// load, and it hung above the road when the springs extended faster than the (slowly filtered) shell lift could follow.
// Now the tyre always wins: each one is put where its lowest point touches the traced road plane, and the shell moves
// to stay inside the modelled arch travel.
// -----------------------------------------------------------------------------------------------------
void AApexVehicle::UpdateStanceOld(const FApexDriveFrame& F)
{
	const float Dt = F.Dt;
	if (ActiveImport)
	{
		// Downforce (up to ~2.8 g with nitro) compresses the arcade springs far past the static sag; on a modelled
		// body with 9 cm of ground clearance that would sink the floor and tyres into the road at speed. Lift the
		// shell by the slow (low-passed) part of the extra compression so it rides at its modelled height; bumps and
		// landings still move it within the car.json travel.
		float CompSum = 0.f;
		int32 NumGrounded = 0;
		for (const FApexWheelState& W : Wheels)
		{
			if (W.bGrounded)
			{
				CompSum += W.Compression;
				++NumGrounded;
			}
		}
		const float RestCompression = ApexVeh::StaticCompression * (1.f + ApexVeh::GroundExtraDown / ApexVeh::Gravity);
		const float LiftTarget = (NumGrounded > 0 && !bWrecked) ? FMath::Clamp(CompSum / NumGrounded - RestCompression, 0.f, 14.f) : 0.f;
		BodyLift = FMath::FInterpTo(BodyLift, LiftTarget, Dt, 4.f);
	}

	for (int32 i = 0; i < WheelSteerNodes.Num() && i < 4; ++i)
	{
		FApexWheelState& W = Wheels[i];
		const float ShellZ = W.RestZ + BodyLift; // wheel centre at rest relative to the (lifted) body shell
		const float FullDroopZ = ActiveImport ? ShellZ - ActiveImport->MaxDropCm : W.AttachLocal.Z - ApexVeh::SuspTravel;
		float TargetZ = W.bGrounded ? (W.AttachLocal.Z - (W.HitDistance - W.Radius)) : FullDroopZ;
		if (ActiveImport)
		{
			// Keep the modelled tyre inside its arch: past the car.json travel limits the tyre sinks into the road
			// for a moment instead of poking through the fender.
			TargetZ = FMath::Clamp(TargetZ, ShellZ - ActiveImport->MaxDropCm, ShellZ + ActiveImport->MaxRaiseCm);
		}
		W.VisualZ = W.bGrounded ? TargetZ : FMath::FInterpTo(W.VisualZ, TargetZ, Dt, 12.f);
	}
}

void AApexVehicle::UpdateStance(float DeltaSeconds)
{
	using namespace ApexVeh;
	if (!Body || bPreviewMode || !bSpecApplied || WheelSteerNodes.Num() < 4)
	{
		return;
	}
	const float Dt = FMath::Clamp(DeltaSeconds, 0.0005f, 1.f / 20.f);
	const FTransform TM = Body->GetComponentTransform();
	const FVector Up = TM.GetUnitAxis(EAxis::Z);
	UWorld* World = GetWorld();

	const float MaxRaise = ActiveImport ? ActiveImport->MaxRaiseCm * 0.92f : 8.f;
	const float MaxDrop = ActiveImport ? ActiveImport->MaxDropCm : 10.f;
	constexpr float ExtraReach = 4.f;      // the drawn wheel follows the road a little past the physical spring's droop
	constexpr float Squash = 0.4f;         // tyre pressed into the road: a contact patch, not a tangent line
	const float LowestS = -StaticCompression - ExtraReach;

	// AI cars more than 60 m away: the planes the suspension found this frame are close enough, four traces less per car.
	if (!bIsPlayer)
	{
		const APlayerCameraManager* PCM = UGameplayStatics::GetPlayerCameraManager(this, 0);
		LensDistance = PCM ? (float)FVector::Dist(PCM->GetCameraLocation(), TM.GetLocation()) : 0.f;
	}
	const bool bCheap = !bIsPlayer && !bOldStance && LensDistance > 6000.f && CVarCheapStance.GetValueOnGameThread() != 0;

	float S[4] = { 0.f, 0.f, 0.f, 0.f };   // wheel centre height over its rest position, body-local
	int32 NumOn = 0;
	for (int32 i = 0; i < 4; ++i)
	{
		FApexWheelState& W = Wheels[i];
		const FVector A = TM.TransformPosition(FVector(W.AttachLocal.X, W.AttachLocal.Y, W.AttachLocal.Z + 8.f));
		const float RayLen = W.AttachLocal.Z + 8.f - (W.RestZ + LowestS - W.Radius) + 6.f;
		FVector RoadPoint = W.ContactPoint;
		FVector N = W.ContactNormal;
		bool bHit = bCheap && W.bGrounded;
		if (!bCheap)
		{
			FHitResult Hit;
			bHit = World->LineTraceSingleByChannel(Hit, A, A - Up * RayLen, ECC_Visibility, TraceParams)
				&& !Hit.bStartPenetrating
				&& FVector::DotProduct(Hit.ImpactNormal, Up) > 0.3f
				&& Hit.ImpactNormal.Z > 0.4f
				&& !(Hit.GetActor() && (Hit.GetActor()->IsA<AApexVehicle>() || Hit.GetActor()->IsA<AApexTrafficCar>()));
			RoadPoint = Hit.ImpactPoint;
			N = Hit.ImpactNormal;
		}
		if (bHit)
		{
			// Hub height at which the tyre's lowest point (a cylinder with rounded shoulders, tilted by camber and by the
			// car's own pitch / roll against the road) meets the road plane.
			const FQuat Camber = ActiveImport ? ActiveImport->WheelCamber[i] : FQuat::Identity;
			const FVector Axle = TM.TransformVectorNoScale(FRotator(0.f, W.SteerDeg, 0.f).RotateVector(Camber.RotateVector(FVector::RightVector)));
			const float AN = FMath::Abs((float)FVector::DotProduct(Axle, N));
			const float Support = W.Radius * FMath::Sqrt(FMath::Max(0.f, 1.f - AN * AN)) + 0.4f * TireWidth * AN;
			const FVector Hub0 = TM.TransformPosition(FVector(W.AttachLocal.X, W.AttachLocal.Y, W.RestZ));
			S[i] = (Support - Squash - (float)FVector::DotProduct(Hub0 - RoadPoint, N)) / (float)FVector::DotProduct(Up, N);
			bHit = S[i] >= LowestS;
			TyrePoint[i] = RoadPoint;
			TyreNormal[i] = N;
		}
		bTyreHit[i] = bHit;
		NumOn += bHit ? 1 : 0;
	}
	if (bOldStance)
	{
		LogStance(true);
		return;
	}

	// Shell: follows the average wheel height (which cancels the arcade springs' downforce sag), sitting a little lower
	// over the tyres with speed, and never outside the arch travel of a wheel that is on the road.
	const FQuat LeanQ = FRotator(LeanPitchDeg, 0.f, LeanRollDeg).Quaternion();
	if (NumOn > 0 && !bWrecked)
	{
		float Avg = 0.f, Lo = -1.0e6f, Hi = 1.0e6f;
		for (int32 i = 0; i < 4; ++i)
		{
			if (!bTyreHit[i])
			{
				continue;
			}
			const float ArchZ = (float)LeanQ.RotateVector(FVector(Wheels[i].AttachLocal.X, Wheels[i].AttachLocal.Y, 0.f)).Z;
			Avg += S[i];
			Lo = FMath::Max(Lo, S[i] - ArchZ - MaxRaise);
			Hi = FMath::Min(Hi, S[i] - ArchZ + MaxDrop);
		}
		Avg /= (float)NumOn;
		const float SpeedFrac = FMath::Clamp(GetSpeedKmh() / FMath::Max(GetTopSpeedKmh(), 1.f), 0.f, 1.f);
		const float Squat = ActiveImport ? 1.0f + 0.9f * SpeedFrac : 0.f;
		BodyLift = FMath::FInterpTo(BodyLift, Avg - Squat, Dt, 7.f);
		BodyLift = Lo > Hi ? 0.5f * (Lo + Hi) : FMath::Clamp(BodyLift, Lo, Hi);
	}
	else
	{
		BodyLift = FMath::FInterpTo(BodyLift, 0.f, Dt, 5.f);
	}
	if (LeanRoot)
	{
		LeanRoot->SetRelativeLocationAndRotation(FVector(0.f, 0.f, BodyLift), LeanQ);
	}

	for (int32 i = 0; i < 4; ++i)
	{
		FApexWheelState& W = Wheels[i];
		if (bTyreHit[i])
		{
			W.VisualZ = W.RestZ + S[i];
		}
		else
		{
			// In the air: the wheel drops to full droop under the shell.
			W.VisualZ = FMath::FInterpTo(W.VisualZ, W.RestZ + BodyLift - MaxDrop, Dt, 14.f);
		}
		if (USceneComponent* Steer = WheelSteerNodes[i])
		{
			Steer->SetRelativeLocationAndRotation(FVector(W.AttachLocal.X, W.AttachLocal.Y, W.VisualZ), FRotator(0.f, W.SteerDeg, 0.f));
		}
	}
	LogStance(false);
}

bool AApexVehicle::GetTyreGround(int32 i, FVector& OutPoint, FVector& OutNormal) const
{
	if (i < 0 || i >= 4)
	{
		return false;
	}
	OutPoint = TyrePoint[i];
	OutNormal = TyreNormal[i];
	return bTyreHit[i];
}

void AApexVehicle::LogStance(bool bOld)
{
	if (!ApexGroundLog::IsOn() || !ActiveImport || bWrecked || bGhosted)
	{
		return;
	}
	ApexGroundLog::FCarSample C;
	C.Car = this;
	C.Kind = bIsPlayer ? TEXT("player") : TEXT("ai");
	C.bOldStance = bOld;
	C.SpeedKmh = GetSpeedKmh();
	C.bNitro = NitroTier != EApexNitroTier::Off;
	C.bBraking = GetBrake() > 0.1f;
	C.bLanding = GetWorld()->GetTimeSeconds() - LastLandingTime < 1.f;
	C.bDrifting = bDrifting;
	C.bGrounded = NumWheelsOnGround >= 3;
	C.BodyLift = BodyLift;
	const float MaxRaise = ActiveImport->MaxRaiseCm, MaxDrop = ActiveImport->MaxDropCm;
	C.ShellClearance = 1.0e6f;
	const FTransform Shell = LeanRoot->GetComponentTransform();
	for (int32 i = 0; i < 4; ++i)
	{
		const float Arch = Wheels[i].VisualZ - Wheels[i].RestZ - BodyLift;
		C.NumClampedHigh += Arch > MaxRaise - 0.02f;
		C.NumClampedLow += Arch < -MaxDrop + 0.02f;
		if (bTyreHit[i])
		{
			const FVector Corner = Shell.TransformPosition(FVector((i < 2 ? 0.5f : -0.5f) * 0.94f * BodyLength, (i % 2 == 0 ? -0.5f : 0.5f) * 0.9f * BodyWidth, GroundZ + ActiveImport->GroundClearance));
			C.ShellClearance = FMath::Min(C.ShellClearance, (float)FVector::DotProduct(Corner - TyrePoint[i], TyreNormal[i]));
		}
	}
	for (int32 i = 0; i < 4 && i < TyreMeshes.Num(); ++i)
	{
		ApexGroundLog::SampleWheel(C, i, TyreMeshes[i], bOld ? Wheels[i].bGrounded : (Wheels[i].bGrounded || bTyreHit[i]));
	}
	ApexGroundLog::SampleCar(C);
	if (bIsPlayer)
	{
		ApexGroundLog::Flush(this, false);
	}
}

void AApexVehicle::SettleOnGround()
{
	// The grid spawns cars 1.2 m up and lets them drop. While a level streams in, frames are long and the simulation
	// step is capped, so the intro camera showed the whole grid hanging in the air for seconds. Stand on the road at once.
	bSettled = true;
	const FVector Up = GetActorUpVector();
	const FVector From = GetActorLocation() + Up * 20.f;
	FHitResult Hit;
	if (GetWorld()->LineTraceSingleByChannel(Hit, From, From - Up * 400.f, ECC_Visibility, TraceParams) && !Hit.bStartPenetrating
		&& Hit.ImpactNormal.Z > 0.5f && !(Hit.GetActor() && Hit.GetActor()->IsA<AApexVehicle>()))
	{
		// GroundZ is the road at 1 g; on the ground the constant extra stick sinks the springs a little further.
		const float Sag = ApexVeh::StaticCompression * ApexVeh::GroundExtraDown / ApexVeh::Gravity;
		const FRotator Rot = FRotationMatrix::MakeFromZX(Hit.ImpactNormal, GetActorForwardVector()).Rotator();
		SetActorLocationAndRotation(Hit.ImpactPoint + Hit.ImpactNormal * (-GroundZ - Sag), Rot, false, nullptr, ETeleportType::TeleportPhysics);
		if (Body->IsSimulatingPhysics())
		{
			Body->SetPhysicsLinearVelocity(FVector::ZeroVector);
			Body->SetPhysicsAngularVelocityInDegrees(FVector::ZeroVector);
		}
	}
}

void AApexVehicle::SetNightReflections(float Amount, float Day)
{
	if (FMath::IsNearlyEqual(Amount, NightReflections) && FMath::IsNearlyEqual(Day, DayReflections))
	{
		return;
	}
	NightReflections = Amount;
	DayReflections = Day;
	WheelMotion->SetNight(Amount);
	static const FName ParamNightEnv(TEXT("NightEnv"));
	static const FName ParamDayEnv(TEXT("DayEnv"));
	for (const TPair<FName, TObjectPtr<UMaterialInstanceDynamic>>& Slot : SlotMIDs)
	{
		if (Slot.Value)
		{
			Slot.Value->SetScalarParameterValue(ParamNightEnv, Amount);   // no-op on masters without it
			Slot.Value->SetScalarParameterValue(ParamDayEnv, Day);
		}
	}
}

// -----------------------------------------------------------------------------------------------------
// Cars around the lens
// -----------------------------------------------------------------------------------------------------
void AApexVehicle::ShowHiddenCars()
{
	if (CarsHiddenFromLens.Num() == 0)
	{
		return;
	}
	if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
	{
		for (const FLensHidden& H : CarsHiddenFromLens)
		{
			PC->HiddenActors.Remove(H.Actor.Get());
		}
		PC->HiddenActors.RemoveAll([](const TObjectPtr<AActor>& A) { return !IsValid(A); });
	}
	CarsHiddenFromLens.Reset();
}

float AApexVehicle::LookOverTraffic(const FApexDriveFrame& F, const FVector& Lens)
{
	const FVector ToUs = F.Loc - Lens;
	const FVector Dir = ToUs.GetSafeNormal2D();
	const float Reach = (float)ToUs.Size2D();
	const FVector Side(-Dir.Y, Dir.X, 0.f);
	float Over = 0.f;
	for (const FApexProximityEntry& E : Proximity)
	{
		const AActor* Other = E.Actor.Get();
		if (!Other || Other->IsHidden())
		{
			continue;
		}
		const FVector Rel = Other->GetActorLocation() - Lens;
		if (Rel.SizeSquared() > FMath::Square(1600.f))
		{
			continue;
		}
		const UBoxComponent* Box = Cast<UBoxComponent>(Other->GetRootComponent());
		const FVector Half = Box ? Box->GetScaledBoxExtent() : FVector(230.f, 95.f, 60.f);
		const float Along = (float)FVector::DotProduct(Rel, Dir);
		const float Off = (float)FMath::Abs(FVector::DotProduct(Rel, Side));
		if (Along > -Half.X && Along < Reach - 120.f && FMath::Abs(Rel.Z) < 400.f)
		{
			Over = FMath::Max(Over, 1.f - FMath::SmoothStep((float)Half.Y + 40.f, (float)Half.Y + 190.f, Off));
		}
	}
	return Over;
}

void AApexVehicle::HideLensBlockers(const FVector& Lens)
{
	APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC)
	{
		return;
	}
	// The outline of our car as the lens sees it. A car in front of any of these points covers us; one the lens is inside shows its
	// inside. Both are left out of the picture, wherever they came from: cruising, racing, or flying past as wreckage.
	const FTransform X = GetActorTransform();
	const float HX = BodyLength * 0.46f, HY = BodyWidth * 0.52f, Top = GroundZ + BodyHeight, Low = GroundZ + 25.f;
	const FVector Marks[] = {
		X.TransformPositionNoScale(FVector(0.f, 0.f, Top)), X.TransformPositionNoScale(FVector(-HX, -HY, Low)), X.TransformPositionNoScale(FVector(-HX, HY, Low)),
		X.TransformPositionNoScale(FVector(-HX, -HY, Top * 0.6f)), X.TransformPositionNoScale(FVector(-HX, HY, Top * 0.6f)), X.TransformPositionNoScale(FVector(HX, -HY, 0.f)),
		X.TransformPositionNoScale(FVector(HX, HY, 0.f)), X.GetLocation(),
		// and the strip of road behind it: a bonnet coming up into the bottom of the picture
		X.TransformPositionNoScale(FVector(-HX - 90.f, 0.f, GroundZ)), X.TransformPositionNoScale(FVector(-HX - 90.f, -HY, GroundZ)), X.TransformPositionNoScale(FVector(-HX - 90.f, HY, GroundZ)) };
	const float Now = GetWorld()->GetTimeSeconds();
	const FVector Ahead = (X.GetLocation() - Lens).GetSafeNormal();

	auto Hide = [&](AActor* Other)
	{
		for (FLensHidden& H : CarsHiddenFromLens)
		{
			if (H.Actor.Get() == Other)
			{
				H.ShowAt = Now + 0.25f;
				return;
			}
		}
		FLensHidden H;
		H.Actor = Other;
		H.ShowAt = Now + 0.25f;
		CarsHiddenFromLens.Add(H);
		PC->HiddenActors.AddUnique(Other);
	};
	for (const FApexProximityEntry& E : Proximity)
	{
		AActor* Other = E.Actor.Get();
		if (!Other || Other->IsHidden() || FVector::DistSquared(Other->GetActorLocation(), Lens) > FMath::Square(3000.f) || ApexVeh::CVarLensGuard.GetValueOnGameThread() == 0)
		{
			continue;
		}
		const FVector Rel = Other->GetVelocity() - Body->GetPhysicsLinearVelocity();
		FVector Half(240.f, 102.f, 75.f), Mid(0.f, 0.f, 0.f);
		if (const AApexVehicle* Car = Cast<AApexVehicle>(Other))
		{
			// The collision box of a racer is a slab at sill height: take the shell.
			Half = FVector(Car->BodyLength * 0.5f, Car->BodyWidth * 0.52f, Car->BodyHeight * 0.5f);
			Mid.Z = Car->GroundZ + Car->BodyHeight * 0.5f;
		}
		else if (const UBoxComponent* Box = Cast<UBoxComponent>(Other->GetRootComponent()))
		{
			Half = Box->GetScaledBoxExtent();
		}
		// Where it is, and where it will be over the next fifth of a second: a car coming up from behind is gone before its nose
		// comes into the picture, not a few frames after. A rival just taken out is what the player wants to see: that one only goes when
		// it is about to fill the lens.
		const AApexVehicle* Racer = Cast<AApexVehicle>(Other);
		const bool bTumbling = Racer && Racer->IsWrecked();
		// (Only for cars that come from behind us. One ahead that we are about to run into "will be" inside our own car, and vanished
		// just before the hit.)
		const bool bFromBehind = FVector::DotProduct(Other->GetActorLocation() - Lens, Ahead) < FVector::Dist(X.GetLocation(), Lens) - 60.f;
		for (const float Soon : { 0.f, 0.07f, 0.14f, 0.21f })
		{
		if (Soon > 0.f && (!bFromBehind || (bTumbling && Soon > 0.1f)))
		{
			break;
		}
		FTransform O = Other->GetActorTransform();
		O.AddToTranslation(Rel * Soon);
		if (FVector::DistSquared(O.GetLocation(), Lens) > FMath::Square(1500.f))
		{
			continue;
		}
		const FVector L = O.InverseTransformPositionNoScale(Lens) - Mid;
		const bool bInside = FMath::Abs(L.X) < Half.X + 45.f && FMath::Abs(L.Y) < Half.Y + 45.f && FMath::Abs(L.Z) < Half.Z + 45.f;
		bool bCovers = false;
		const FBox Shell(-Half - FVector(12.f), Half + FVector(12.f));
		const bool bNear = !bTumbling || FVector::DistSquared(O.GetLocation(), Lens) < FMath::Square(420.f);
		for (int32 i = 0; i < UE_ARRAY_COUNT(Marks) && !bInside && !bCovers && bNear; ++i)
		{
			const FVector M = O.InverseTransformPositionNoScale(Marks[i]) - Mid;
			// (Up to a little short of the mark: a car beside us touches the line right at our own door.)
			const FVector End = L + (M - L) * 0.93;
			bCovers = FMath::LineBoxIntersection(Shell, L, End, End - L);
		}
		if (bInside || (bCovers && FVector::DotProduct(O.GetLocation() - Lens, Ahead) < FVector::Dist(X.GetLocation(), Lens) - 60.f))
		{
			Hide(Other);
			break;
		}
		}
	}
	for (int32 i = CarsHiddenFromLens.Num() - 1; i >= 0; --i)
	{
		if (!CarsHiddenFromLens[i].Actor.IsValid() || Now > CarsHiddenFromLens[i].ShowAt)
		{
			PC->HiddenActors.Remove(CarsHiddenFromLens[i].Actor.Get());
			CarsHiddenFromLens.RemoveAtSwap(i);
		}
	}
}

void AApexVehicle::UpdateWreckCamera(const FApexDriveFrame& F)
{
	if (!bCameraHeld || !SpringArm)
	{
		return;
	}
	// The lens runs on behind the wreck, above it, and keeps looking down the road: the wreck tumbles through the lower half of
	// the frame and never covers what comes next.
	const FVector Wish = F.Loc - WreckCamDir * 640.f + FVector(0.f, 0.f, 330.f);
	FVector Next = FMath::VInterpTo(HeldCameraLocation, Wish, F.Dt, 3.2f);
	Next.Z = FMath::Max(Next.Z, F.Loc.Z + 150.f);
	FHitResult Wall;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(ApexWreckCamera), false, this);
	if (GetWorld()->SweepSingleByChannel(Wall, F.Loc + FVector(0.f, 0.f, 160.f), Next, FQuat::Identity, ECC_Camera, FCollisionShape::MakeSphere(26.f), Q) && !Wall.bStartPenetrating)
	{
		Next = Wall.Location;
	}
	HeldCameraLocation = Next;
	SpringArm->SetWorldLocation(HeldCameraLocation);
	const FVector Look = F.Loc + WreckCamDir * 700.f + FVector(0.f, 0.f, 60.f) - HeldCameraLocation;
	CameraRotation = FMath::RInterpTo(CameraRotation, Look.Rotation(), F.Dt, 5.f);
	CameraRotation.Roll = 0.f;
	SpringArm->SetWorldRotation(CameraRotation);
	ProximityRefreshTimer -= F.Dt;
	if (ProximityRefreshTimer <= 0.f)
	{
		ProximityRefreshTimer = ApexVeh::ProximityRefresh;
		RefreshProximityList(F);
	}
	HideLensBlockers(HeldCameraLocation);
}

// -----------------------------------------------------------------------------------------------------
// Camera: level chase cam that swings toward the direction of travel in drifts and jumps
// -----------------------------------------------------------------------------------------------------
void AApexVehicle::UpdateCamera(const FApexDriveFrame& F)
{
	if (!bIsPlayer || !SpringArm || bCameraHeld)
	{
		return;
	}
	const FVector Fwd2D = FVector(F.Fwd.X, F.Fwd.Y, 0.f);
	const float HeadingYaw = Fwd2D.SizeSquared() > 0.01f ? Fwd2D.Rotation().Yaw : CameraRotation.Yaw;
	const FVector Vel2D(F.Vel.X, F.Vel.Y, 0.f);
	const float Speed2D = Vel2D.Size();

	float Blend = 0.f;
	if (CameraPreset != EApexCameraPreset::Hood && Speed2D > 300.f && F.FwdSpeed > -100.f)
	{
		Blend = bIsAirborne ? 0.7f : (bDrifting ? 0.45f : 0.12f);
		Blend *= FMath::Clamp(Speed2D / 1500.f, 0.f, 1.f);
	}
	float TargetYaw = HeadingYaw;
	if (Blend > 0.f)
	{
		const float VelYaw = Vel2D.Rotation().Yaw;
		TargetYaw = HeadingYaw + FMath::FindDeltaAngleDegrees(HeadingYaw, VelYaw) * Blend;
	}
	{
		// Test shots: -ApexCamYaw=<deg> swings the chase camera around the car (180 = in front, looking back),
		// -ApexCamOrbit=<deg/s> keeps it circling.
		static float FixedYaw = 0.f, OrbitRate = 0.f;
		static bool bParsed = false;
		if (!bParsed)
		{
			bParsed = true;
			FParse::Value(FCommandLine::Get(), TEXT("ApexCamYaw="), FixedYaw);
			FParse::Value(FCommandLine::Get(), TEXT("ApexCamOrbit="), OrbitRate);
		}
		if (GlanceTime > 0.f)
		{
			// The rival we have just taken out, while the clock runs slow: a look its way, never away from the road.
			GlanceTime -= F.Dt;
			if (const AActor* Out = GlanceAt.Get(); Out && CameraPreset != EApexCameraPreset::Hood)
			{
				const FVector To = Out->GetActorLocation() - F.Loc;
				const float Off = FMath::FindDeltaAngleDegrees(TargetYaw, (float)To.Rotation().Yaw);
				if (FMath::Abs(Off) < 110.f)
				{
					TargetYaw += FMath::Clamp(Off * 0.6f, -17.f, 17.f) * FMath::SmoothStep(0.f, 0.15f, GlanceTime);
				}
			}
		}
		DebugCamYaw = FMath::Fmod(DebugCamYaw + OrbitRate * F.Dt, 360.f);
		TargetYaw += FixedYaw + DebugCamYaw;
	}
	// Road grade: follows hills, not the joints and bumps under the tyres (those only shake the horizon).
	const bool bHood = CameraPreset == EApexCameraPreset::Hood;
	const float GroundPitch = NumWheelsOnGround > 0 ? FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(F.FwdG.Z, -1.f, 1.f))) : 0.f;
	const float GradeTarget = FMath::Clamp(GroundPitch * (bHood ? 1.f : 0.5f), -12.f, 12.f);
	CameraPitchSmoothed = bCameraRotationInit ? FMath::FInterpTo(CameraPitchSmoothed, GradeTarget, F.Dt, bHood ? 12.f : 5.f) : GradeTarget;

	if (!bHood)
	{
		// A car between the lens and ours: rise and look over it, so the road ahead stays in view.
		const FVector Lens = Camera ? Camera->GetComponentLocation() : F.Loc;
		const float Over = bCameraRotationInit ? LookOverTraffic(F, Lens) : 0.f;
		CameraRaise = FMath::FInterpTo(CameraRaise, Over, F.Dt, Over > CameraRaise ? 5.f : 1.5f);
		HideLensBlockers(Lens);
		// A wall behind the car: come in quickly, go back out slowly. (The arm's own test stays on as the hard stop; alone it
		// snapped in and out at every post.)
		const FVector Pivot = SpringArm->GetComponentLocation() + BaseTargetOffset;
		const FVector Wish = Pivot - CameraRotation.Vector() * BaseArmLength;
		FHitResult Wall;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(ApexCameraArm), false, this);
		const bool bWall = bCameraRotationInit && GetWorld()->SweepSingleByChannel(Wall, Pivot, Wish, FQuat::Identity, ECC_Camera, FCollisionShape::MakeSphere(26.f), Q);
		const float Frac = bWall ? FMath::Clamp(Wall.Time - 0.02f, 0.3f, 1.f) : 1.f;
		CameraArmFrac = FMath::FInterpTo(CameraArmFrac, Frac, F.Dt, Frac < CameraArmFrac ? 16.f : 2.f);
		SpringArm->TargetArmLength = BaseArmLength * CameraArmFrac;
		SpringArm->TargetOffset = BaseTargetOffset + FVector(0.f, 0.f, 130.f * CameraRaise);
	}
	else
	{
		CameraRaise = 0.f;
		ShowHiddenCars();
	}
	const float TargetPitch = CameraBasePitch + CameraPitchSmoothed - 12.f * CameraRaise;
	const FRotator Target(TargetPitch, TargetYaw, 0.f);
	if (!bCameraRotationInit)
	{
		CameraRotation = Target;
		bCameraRotationInit = true;
	}
	else
	{
		CameraRotation = FMath::RInterpTo(CameraRotation, Target, F.Dt, CameraInterpSpeed);
	}
	SpringArm->SetWorldRotation(CameraRotation);
}

// -----------------------------------------------------------------------------------------------------
// Engine RPM (fake 6-speed box; dips on every upshift)
// -----------------------------------------------------------------------------------------------------
void AApexVehicle::UpdateEngineRPM(const FApexDriveFrame& F)
{
	static const float GearTop[6] = { 0.16f, 0.30f, 0.46f, 0.63f, 0.81f, 1.0f };
	const float Ref = FMath::Max(TopSpeedCms * TopSpeedMultiplier * 1.08f, 1.f);
	const float Frac = FMath::Clamp(FMath::Abs(F.FwdSpeed) / Ref, 0.f, 1.f);
	int32 Gear = 0;
	while (Gear < 5 && Frac > GearTop[Gear]) { ++Gear; }
	const float Lo = Gear == 0 ? 0.f : GearTop[Gear - 1];
	const float InGear = FMath::Clamp((Frac - Lo) / FMath::Max(GearTop[Gear] - Lo, 0.01f), 0.f, 1.f);
	float Target = FMath::Lerp(Gear == 0 ? 0.18f : 0.34f, 0.97f, InGear);

	const float Thr = (NitroTier != EApexNitroTier::Off) ? 1.f : ThrottleInput;
	if (bWrecked)
	{
		Target = 0.15f;
	}
	else if (!bInputEnabled && Frac < 0.03f)
	{
		Target = 0.12f + 0.8f * ThrottleInput; // revving on the grid
	}
	else if (bIsAirborne || bDrifting)
	{
		Target = FMath::Lerp(Target, 1.f, Thr * (bIsAirborne ? 0.6f : 0.35f)); // wheelspin flare
	}
	else if (Thr < 0.05f)
	{
		Target = FMath::Max(0.12f, Target * 0.85f);
	}
	if (NitroTier != EApexNitroTier::Off)
	{
		Target = FMath::Min(Target + 0.05f, 1.f);
	}
	EngineRPM01 = FMath::FInterpTo(EngineRPM01, Target, F.Dt, 9.f);
}

// =====================================================================================================
// Collisions: takedowns, wall hits, roof landings
// =====================================================================================================

bool AApexVehicle::WasRecentVictim(const AActor* Actor, float Now, float Window) const
{
	for (const FApexRecentVictim& V : RecentVictims)
	{
		if (V.Actor.Get() == Actor && Now - V.Time < Window)
		{
			return true;
		}
	}
	return false;
}

void AApexVehicle::AddRecentVictim(AActor* Actor, float Now)
{
	RecentVictims[RecentVictimCursor].Actor = Actor;
	RecentVictims[RecentVictimCursor].Time = Now;
	RecentVictimCursor = (RecentVictimCursor + 1) % UE_ARRAY_COUNT(RecentVictims);
}

void AApexVehicle::RegisterTakedown(AActor* Victim, bool bRival)
{
	const float Now = GetWorld()->GetTimeSeconds();
	OnVictim.Broadcast(Victim, bRival);
	if (!bRival)
	{
		// Traffic is in the way, not in the race: a small reward, no fanfare, and the hit has cost speed.
		AddNitro(ApexVeh::NitroSmash);
		++Stats.Smashes;
		return;
	}
	const bool bPayback = Grudge.IsValid() && Grudge.Get() == Victim;
	if (bPayback)
	{
		Grudge.Reset();
	}
	FireScore(EApexScoreEvent::Takedown, bPayback ? 2.f : 1.f);
	AddNitro(ApexVeh::NitroTakedown);
	++Stats.Takedowns;

	TakedownCombo = (Now - LastTakedownTime < 10.f) ? TakedownCombo + 1 : 1;
	LastTakedownTime = Now;
	if (TakedownCombo >= 2)
	{
		FireScore(EApexScoreEvent::KnockdownCombo, (float)TakedownCombo);
	}
	if (bIsPlayer)
	{
		StartSlowMo(0.32f, 0.6f);
		GlanceAt = Victim;
		GlanceTime = 0.55f;
	}
}

void AApexVehicle::OnBodyHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	if (bPreviewMode || bWrecked || !OtherActor || OtherActor == this)
	{
		return;
	}
	if (AApexVehicle* OtherCar = Cast<AApexVehicle>(OtherActor))
	{
		if (FApexProximityEntry* E = FindProximity(OtherCar))
		{
			E->TouchedUntil = GetWorld()->GetTimeSeconds() + 1.0f;
		}
		HandleVehicleHit(OtherCar, Hit);
		return;
	}
	if (OtherActor->IsA<AApexTrafficCar>())
	{
		if (FApexProximityEntry* E = FindProximity(OtherActor))
		{
			E->TouchedUntil = GetWorld()->GetTimeSeconds() + 1.0f;
		}
		HandleTrafficHit(OtherActor, Hit);
		return;
	}
	HandleWorldHit(NormalImpulse, Hit);
}

void AApexVehicle::HandleVehicleHit(AApexVehicle* Other, const FHitResult& Hit)
{
	using namespace ApexVeh;
	if (bGhosted || Other->bGhosted || Other->bWrecked || Other->bPreviewMode || !bInputEnabled)
	{
		return;
	}
	const float Now = GetWorld()->GetTimeSeconds();
	// Paint swapping: the push stays, the spin and the hop the solver adds to it do not. (A takedown below overrides this.)
	{
		const FVector Kick = Body->GetPhysicsAngularVelocityInDegrees() - PreHitAngularVelocity;
		const FVector Up = GetActorUpVector();
		const float Yaw = (float)FVector::DotProduct(Kick, Up);
		Body->SetPhysicsAngularVelocityInDegrees(PreHitAngularVelocity + Up * FMath::Clamp(Yaw * 0.5f, -45.f, 45.f) + (Kick - Up * Yaw) * 0.15f);
		FVector V = Body->GetPhysicsLinearVelocity();
		if (!bIsAirborne && V.Z > PreHitVelocity.Z + 90.f)
		{
			V.Z = PreHitVelocity.Z + 90.f;
			Body->SetPhysicsLinearVelocity(V);
		}
	}
	if (WasRecentVictim(Other, Now, 1.0f))
	{
		return;
	}
	const FVector MyV = PreHitVelocity;
	if (MyV.Size() < TakedownMinSpeed)
	{
		return;
	}
	const FVector D = (Other->GetActorLocation() - GetActorLocation()).GetSafeNormal2D();
	if (D.IsNearlyZero())
	{
		return;
	}
	const FVector TheirV = Other->PreHitVelocity;
	const float OurClosing = FVector::DotProduct(MyV, D);
	const float TheirClosing = FVector::DotProduct(TheirV, -D);
	// The player takes rivals out with a good shove. Rivals need a real hit, on each other as well, and the player goes down to a
	// slam that was meant or to a proper ram, never to somebody leaning on the door in a corner.
	const float Closing = OurClosing + TheirClosing;
	const bool bIntoTail = FMath::Abs(FVector::DotProduct(Other->GetActorForwardVector().GetSafeNormal2D(), D)) > 0.8f;
	float NeedClosing = Other->bIsPlayer ? (GetWorld()->GetTimeSeconds() - Other->LastWreckTime < ApexVeh::WreckMercy ? 1.e9f : GetWorld()->GetTimeSeconds() - Other->LastWreckTime < 25.f ? 2400.f : (bSlamming ? 650.f : 1300.f)) : (bIsPlayer ? (bIntoTail ? TakedownRear : TakedownSide) : 1150.f);
	if (bIsPlayer)
	{
		NeedClosing *= NitroTier != EApexNitroTier::Off ? 0.75f : 1.f;
		NeedClosing *= Other->StaggerTime > 0.f && Other->StaggerTime < StaggerFor - 0.35f ? 0.65f : 1.f;
		NeedClosing *= Now - GoTime < 9.f ? 1.7f : 1.f;
	}
	if (Closing < NeedClosing)
	{
		if (bIsPlayer && Closing > BumpMinClosing && Other->StaggerTime < StaggerFor - 0.35f)
		{
			// Not enough to take it out: it is knocked aside and off balance, and the next one may do it.
			++Stats.Bumps;
			Other->StaggerTime = StaggerFor;
			Other->Body->AddImpulse(D * FMath::Clamp(Closing * 0.4f, 100.f, 320.f), NAME_None, true);
		}
		return;
	}
	// Head-on (we hit their nose) never counts: side and rear hits only.
	const FVector TheirFwd = Other->GetActorForwardVector().GetSafeNormal2D();
	if (FVector::DotProduct(TheirFwd, -D) > 0.65f)
	{
		return;
	}
	// More momentum into the contact wins. Heavier cars bully lighter ones.
	if (Mass * OurClosing <= Other->Mass * TheirClosing)
	{
		return;
	}

	AddRecentVictim(Other, Now);
	Other->Wreck(this);
	if (Other->IsWrecked())
	{
		// smash through: keep most of our speed instead of bouncing off
		Body->SetPhysicsLinearVelocity(MyV * 0.92f);
		Body->SetPhysicsAngularVelocityInDegrees(PreHitAngularVelocity * 0.5f);
		RegisterTakedown(Other, true);
	}
}

void AApexVehicle::HandleTrafficHit(AActor* Traffic, const FHitResult& Hit)
{
	using namespace ApexVeh;
	if (bGhosted || !bInputEnabled)
	{
		return;
	}
	const float Now = GetWorld()->GetTimeSeconds();
	if (WasRecentVictim(Traffic, Now, 5.f))
	{
		return;
	}
	const FVector MyV = PreHitVelocity;
	const float MySpeed = MyV.Size();
	AApexTrafficCar* TrafficCar = Cast<AApexTrafficCar>(Traffic);
	if (!TrafficCar || TrafficCar->IsSmashed())
	{
		return;
	}
	if (MySpeed < TakedownMinSpeed)
	{
		ShoveOff(TrafficCar, Hit);
		return;
	}
	const FVector D = (Traffic->GetActorLocation() - GetActorLocation()).GetSafeNormal2D();
	if (D.IsNearlyZero())
	{
		return;
	}
	const FVector TheirV = Traffic->GetVelocity();
	const float OurClosing = FVector::DotProduct(MyV, D);
	const float TheirClosing = FVector::DotProduct(TheirV, -D);
	const FVector TheirFwd = Traffic->GetActorForwardVector().GetSafeNormal2D();
	const bool bHeadOn = FVector::DotProduct(TheirFwd, -D) > 0.65f && FVector::DotProduct(GetActorForwardVector(), D) > 0.65f;

	if (bHeadOn && OurClosing + TheirClosing > WallWreckSpeed)
	{
		Wreck(Traffic); // driving the wrong way into traffic
		return;
	}
	const float MinClosing = FMath::Max(TrafficCar->SmashClosingKmh * ApexConst::KmhToCms * 0.8f, 300.f);
	if (OurClosing + TheirClosing < MinClosing || Mass * OurClosing <= AssumedTrafficMass * TheirClosing)
	{
		ShoveOff(TrafficCar, Hit);
		return;
	}

	AddRecentVictim(Traffic, Now);
	// The traffic car may already have smashed itself from its own hit callback this frame; Wreck is idempotent
	// on its side and we still credit the takedown here.
	TrafficCar->Wreck(this);
	Body->SetPhysicsLinearVelocity(MyV * (TrafficCar->GetVariant() == EApexTrafficVariant::Truck ? 0.82f : 0.91f));
	Body->SetPhysicsAngularVelocityInDegrees(PreHitAngularVelocity * 0.5f);
	RegisterTakedown(Traffic, false);
}

void AApexVehicle::ShoveOff(AApexTrafficCar* TrafficCar, const FHitResult& Hit)
{
	// Cruising traffic is kinematic: to the solver it weighs infinitely much, so a nudge at walking pace came back as a kick that
	// lifted and spun the racer. Throw the solver's answer away and share the closing speed out between two cars.
	if (ApexVeh::CVarShove.GetValueOnGameThread() == 0)
	{
		return;
	}
	const FVector MyV = PreHitVelocity;
	const FVector Between = (TrafficCar->GetActorLocation() - GetActorLocation()).GetSafeNormal2D();
	FVector N = FVector(Hit.ImpactNormal).GetSafeNormal2D();
	if (N.SizeSquared() < 0.5f) { N = Between; }
	if (FVector::DotProduct(N, Between) < 0.f) { N = -N; }           // from us to them
	const float Closing = (float)FVector::DotProduct(MyV - TrafficCar->GetVelocity(), N);
	const float Share = ApexVeh::AssumedTrafficMass / (ApexVeh::AssumedTrafficMass + Mass);
	const FVector NewV = MyV - N * FMath::Clamp(Closing * Share, 0.f, ApexVeh::ShoveMaxDv);
	Body->SetPhysicsLinearVelocity(NewV);
	Body->SetPhysicsAngularVelocityInDegrees(PreHitAngularVelocity * 0.8f);
	TrafficCar->Shove(this, N, Closing * (1.f - Share));
}

void AApexVehicle::HandleWorldHit(const FVector& NormalImpulse, const FHitResult& Hit)
{
	using namespace ApexVeh;
	const float Now = GetWorld()->GetTimeSeconds();
	FVector N = Hit.ImpactNormal;
	const FVector Vp = PreHitVelocity;
	if (FVector::DotProduct(Vp, N) > 0.f)
	{
		N = -N;
	}
	const FVector Up = GetActorUpVector();

	// A body-first side/roof landing can precede any suspension contact.
	if (!UsesLegacyAirControl() && (bIsAirborne || StuntLanding.Started)
		&& N.Z > 0.5f && FVector::DotProduct(Up, N) <= 0.5f)
	{
		StuntLanding.Reject();
	}
	// Roof landing: a big impact while upside down wrecks us.
	const float ImpactDv = NormalImpulse.Size() / FMath::Max(Mass, 1.f);
	if (bRighting && N.Z > 0.3f)
	{
		return;
	}
	if (FVector::DotProduct(Up, N) < -0.2f && N.Z > 0.5f && (ImpactDv > 350.f || -FVector::DotProduct(Vp, N) > 600.f))
	{
		Wreck(nullptr);
		return;
	}

	if (FMath::Abs(N.Z) > 0.6f)
	{
		return; // floor / ramp contact
	}

	const float Into = -FVector::DotProduct(Vp, N);
	if (Into < 60.f)
	{
		return;
	}
	const float Speed = Vp.Size();
	const float CosA = SafeDiv(Into, Speed);
	Stats.WallHits += Now - LastWallTouchTime > 0.5f ? 1 : 0;
	if (bIsPlayer && AirLogOn() && Now - LastWallTouchTime > 0.5f)
	{
		UE_LOG(LogApex, Log, TEXT("ApexWall: at %.0f m lat %+.1f of %.1f, %.0f km/h, into %.0f, curve %+.2f /km, steer %+.2f, drift %d (dir %+.0f, slip %+.0f), brake %.1f, nitro %d, rec %.0f, landed %.1f s ago, victim %.1f s ago, help %.2f"),
			RoadView.Dist / 100.f, RoadView.Lateral / 100.f, RoadView.Half / 100.f, Vp.Size() * ApexConst::CmsToKmh, Into * ApexConst::CmsToKmh, RoadView.Curve * 1.e5f, SteerSmoothed, bDrifting ? 1 : 0, DriftDir, SlipAngleDeg, BrakeInput,
			(int32)NitroTier, GetTrack() ? GetTrack()->GetRecommendedSpeedKmh(RoadView.Dist) : 0.f, Now - LastLandingTime, Now - RecentVictims[(RecentVictimCursor + 7) % 8].Time, WallHelpSeen);
	}
	Stats.HardWallHits += CosA > 0.5f ? 1 : 0;
	if (CosA > 0.4f && Speed > 1500.f && AirLogOn())
	{
		AApexTrack* Track = GetTrack();
		const FVector At = Hit.ImpactPoint;
		const float D = Track ? Track->GetDistanceAlongTrack(GetActorLocation()) : 0.f;
		const FVector TF = Track ? Track->GetTransformAtDistance(D).GetRotation().GetForwardVector() : Vp.GetSafeNormal();
		UE_LOG(LogApex, Log, TEXT("ApexHit: '%s'%s %.0f km/h into %s.%s cos %.2f at %.0f m lat %.1f m, normal . road %.2f z %.2f, going . road %.2f, hit %.0f cm above the tyres%s"), *RacerName.ToString(),
			bIsPlayer ? TEXT(" (player)") : TEXT(""), Speed * ApexConst::CmsToKmh, Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("?"), *GetNameSafe(Cast<UStaticMeshComponent>(Hit.GetComponent()) ? Cast<UStaticMeshComponent>(Hit.GetComponent())->GetStaticMesh().Get() : (const UObject*)Hit.GetComponent()),
			CosA, D / 100.f, Track ? Track->GetLateralOffset(GetActorLocation()) / 100.f : 0.f, FVector::DotProduct(N, TF), N.Z, FVector::DotProduct(Vp.GetSafeNormal(), TF),
			GetActorTransform().InverseTransformPosition(At).Z - GroundZ, bIsAirborne ? TEXT(" AIR") : TEXT(""));
	}

	// End-on against something at the edge of the road while driving along it: a kerb, a deck joint, the bare end of a wall at a fork.
	// Low ones are ridden over, tall ones stepped round towards the road. Only driving into a wall is a crash.
	if (AApexTrack* Track = GetTrack(); Track && Speed > 800.f && CosA > 0.5f)
	{
		const FVector At = GetActorLocation();
		const FTransform Road = Track->GetTransformAtDistance(Track->GetDistanceAlongTrack(At));
		// (On a shortcut the main road's direction says nothing: take our own.)
		const FVector ToRoad = Road.InverseTransformPositionNoScale(At);
		const bool bMain = FMath::Abs(ToRoad.Y) < Track->GetWidthAtDistance(Track->GetDistanceAlongTrack(At)) * 0.5f + 300.f;
		const FVector RoadFwd = bMain ? Road.GetRotation().GetForwardVector() : Vp.GetSafeNormal();
		if (FVector::DotProduct(Vp, RoadFwd) > 0.8f * Speed && FVector::DotProduct(N, RoadFwd) < -0.55f && !Track->IsOffTrack(At))
		{
			const FVector Out = FVector::CrossProduct(FVector::UpVector, RoadFwd).GetSafeNormal();
			const float Slant = (float)FVector::DotProduct(N, Out);
			const float Inward = bMain ? (ToRoad.Y >= 0.f ? -1.f : 1.f) : (Slant >= 0.f ? 1.f : -1.f);
			const bool bLow = GetActorTransform().InverseTransformPosition(Hit.ImpactPoint).Z - GroundZ < 32.f;
			// Over it if it is low, else round it: the near side first, then the other, never further than a body's width or so.
			const FVector Steps[] = { FVector(0.f, 0.f, 26.f), Out * (Inward * 130.f), Out * (Inward * 215.f), Out * (Inward * -130.f), Out * (Inward * -215.f) };
			const FVector Slim = Body->GetScaledBoxExtent() - FVector(6.f, 6.f, 6.f);
			for (int32 i = bLow ? 0 : 1; i < UE_ARRAY_COUNT(Steps); ++i)
			{
				const FVector To = At + Steps[i] + FVector(0.f, 0.f, 6.f);
				// (Its own sweeps, then a plain move: a swept move reports its hits back to here.) There, and clear for a length ahead.
				FHitResult Block;
				if (GetWorld()->SweepSingleByChannel(Block, At - RoadFwd * 40.f, To, GetActorQuat(), ECC_PhysicsBody, FCollisionShape::MakeBox(Slim), TraceParams)
					|| GetWorld()->SweepSingleByChannel(Block, To, To + RoadFwd * 350.f, GetActorQuat(), ECC_PhysicsBody, FCollisionShape::MakeBox(Slim), TraceParams)
					|| (i > 0 && Track->IsOffTrack(To)))
				{
					continue;
				}
				SetActorLocation(To, false, nullptr, ETeleportType::TeleportPhysics);
				++Stats.Snags;
				FVector V = Vp * (i == 0 ? 0.97f : 0.86f);
				V.Z = FMath::Max((float)V.Z, 0.f) + (i == 0 ? 90.f : 0.f);
				V += Steps[i].GetSafeNormal2D() * 250.f;
				Body->SetPhysicsLinearVelocity(V);
				Body->SetPhysicsAngularVelocityInDegrees(PreHitAngularVelocity * 0.5f);
				return;
			}
		}
	}

	if (Into > WallWreckSpeed && CosA > WallWreckCos && !bGhosted)
	{
		Wreck(nullptr); // head-on into a wall
		return;
	}

	// Slide along the wall. The first touch costs a share of the speed that went into it, leaning on it costs a steady scrape. (It
	// used to take 3-22 % of the speed at every contact, eight times a second: a drift that ran wide went from 215 km/h to a stop
	// in 1.3 s, pinned sideways against a smooth wall.)
	FVector Tangent = Vp + N * Into;
	if (CosA > 0.75f && Speed > 800.f)
	{
		// Nearly square on, but no wreck: it glances off down the road with a third of its speed instead of dying against the wall.
		FVector Down = GetActorForwardVector();
		if (AApexTrack* Track = GetTrack())
		{
			Down = Track->GetTransformAtDistance(Track->GetDistanceAlongTrack(GetActorLocation())).GetRotation().GetForwardVector();
		}
		Down = FVector::VectorPlaneProject(Down, N).GetSafeNormal2D();
		Tangent = Down * FMath::Max((float)FVector::DotProduct(Tangent, Down), Speed * 0.45f);
	}
	const float Along = (float)Tangent.Size();
	const bool bFirst = Now - LastWallTouchTime > 0.5f;
	const float Since = FMath::Clamp(Now - LastWallTouchTime, 0.f, 0.1f);
	LastWallTouchTime = Now;
	const float Loss = bFirst ? Into * WallTouchLoss : WallScrapeDecel * Since + FMath::Max(Into - 900.f, 0.f) * 0.1f;
	if (Along > 1.f)
	{
		const FVector Dir = Tangent / Along;
		const float Keep = FMath::Max(Along - Loss, Along * 0.5f);
		Stats.WallSpeedLost += Along - Keep;
		Body->SetPhysicsLinearVelocity(Dir * Keep + N * FMath::Clamp(Into * 0.18f, 60.f, 320.f));
		Body->SetPhysicsAngularVelocityInDegrees(PreHitAngularVelocity * 0.4f);
	}
	WallAssist = WallAssistTime;
	WallN = N.GetSafeNormal2D();
	if (bDrifting && (CosA > 0.35f || FMath::Abs(SlipAngleDeg) > MaxDriftAngle + 8.f || !bFirst))
	{
		EndDrift(true);
		DriftCooldown = 0.45f;
	}
}
