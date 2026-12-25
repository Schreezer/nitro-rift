#include "ApexVehicleFXComponent.h"
#include "ApexVehicle.h"
#include "ApexParticlePool.h"
#include "ApexCatalog.h"
#include "ApexSfx.h"
#include "ApexSpeedLook.h"
#include "ApexVideo.h"
#include "ApexWheelMotion.h"
#include "ApexTrack.h"
#include "ApexTrafficCar.h"
#include "ApexWorldLife.h"
#include "EngineUtils.h"
#include "UObject/UObjectIterator.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/SpringArmComponent.h"
#include "GameFramework/PlayerController.h"
#include "Components/BoxComponent.h"
#include "Components/SpotLightComponent.h"
#include "Engine/TextureLightProfile.h"
#include "Components/PointLightComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/CollisionProfile.h"
#include "Engine/Scene.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Kismet/GameplayStatics.h"
#include "Math/RotationMatrix.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
	// Nitro palette (assets-src/CONVENTIONS.md): nitro blue #3FA9FF with a hot #E8F6FF core, electric violet #7A3CFF.
	const FLinearColor GFlameNormal(0.05f, 0.40f, 1.0f);
	const FLinearColor GFlamePerfect(0.17f, 0.06f, 1.0f);   // additive and bright: any more red/green and the plume goes grey-white
	const FLinearColor GFlameShock(0.75f, 0.06f, 0.9f);
	const FLinearColor GFlameCoreHot(0.80f, 0.92f, 1.0f);
	const FLinearColor GPopColor(1.0f, 0.48f, 0.08f);
	const FLinearColor GReverseColor(0.9f, 0.95f, 1.0f);

	/** Optional refraction material for the exhaust heat shimmer (authored by apex_setup.py if at all). */
	const TCHAR* GShimmerMaterials[] = {
		TEXT("/Game/NeonApex/Materials/Car/MI_Car_HeatShimmer.MI_Car_HeatShimmer"),
		TEXT("/Game/NeonApex/Materials/Car/M_Apex_HeatShimmer.M_Apex_HeatShimmer"),   // apex_car_materials.py
		TEXT("/Game/NeonApex/Materials/M_Apex_HeatShimmer.M_Apex_HeatShimmer"),
	};
	// M_Apex_HeatShimmer: "Amount" 0..1 masks the haze; "Strength" is the screen offset (keep the authored value).
	const FName GParamShimmerAmount(TEXT("Amount"));
	const FLinearColor GSparkColor(1.0f, 0.62f, 0.16f);   // only without M_Apex_Spark
	const FLinearColor GSmokeColor(0.78f, 0.78f, 0.84f);
	const FLinearColor GDustColor(0.62f, 0.57f, 0.5f);
	const FLinearColor GHeadlightColor(0.86f, 0.93f, 1.0f);
	const FLinearColor GTailColor(1.0f, 0.03f, 0.02f);
	const TCHAR* GJetMaterialPath = TEXT("/Game/NeonApex/Materials/World/M_Apex_NitroJet.M_Apex_NitroJet");
	const FName GParamJetCore(TEXT("CoreColor"));
	const FName GParamJetEdge(TEXT("EdgeColor"));
	const FName GParamJetTip(TEXT("TipColor"));
	const FName GParamDiamonds(TEXT("Diamonds"));
	const FName GParamDiamondStrength(TEXT("DiamondStrength"));
	const FName GParamIgnite(TEXT("Ignite"));
	const FName GParamBodyGain(TEXT("BodyGain"));
	const FName GParamCoreGain(TEXT("CoreGain"));
	const FName GParamCover(TEXT("Cover"));
	const FName GParamLen(TEXT("Len"));
	const FName GParamWide(TEXT("Wide"));
	const FName GParamPipe(TEXT("Pipe"));
	const FName GParamBow(TEXT("Bow"));
	const FName GParamDusty(TEXT("Dusty"));
	const FName GParamLampPos(TEXT("LampPos"));
	const FName GParamLampColor(TEXT("LampColor"));
	const FName GParamAmount(TEXT("Amount"));
	const FName GParamCarPos(TEXT("CarPos"));
	const FName GParamCarFwd(TEXT("CarFwd"));
	const FName GParamProgress(TEXT("Progress"));
	const FName GParamGhost(TEXT("Ghost"));
	const TCHAR* GGlowMaterial = TEXT("/Game/NeonApex/Materials/World/M_Apex_FXGlow.M_Apex_FXGlow");
	const TCHAR* GSparkMaterial = TEXT("/Game/NeonApex/Materials/World/M_Apex_Spark.M_Apex_Spark");
	const TCHAR* GShockMaterial = TEXT("/Game/NeonApex/Materials/World/M_Apex_ShockWall.M_Apex_ShockWall");
	const TCHAR* GDamageMaterial = TEXT("/Game/NeonApex/Materials/World/M_Apex_CarDamage.M_Apex_CarDamage");
	const TCHAR* GSweepMaterial = TEXT("/Game/NeonApex/Materials/World/M_Apex_CarSweep.M_Apex_CarSweep");
	const TCHAR* GShockWallMesh = TEXT("/Game/NeonApex/Effects/SM_FX_ShockWall.SM_FX_ShockWall");
	constexpr float GSweepTime = 0.6f;
	constexpr float GThrownLife = 7.f;
	const TCHAR* GFlameMaterialPath = TEXT("/Game/NeonApex/Materials/Car/M_Apex_ExhaustFlame.M_Apex_ExhaustFlame");
	const FName GParamOuterColor(TEXT("OuterColor"));
	const FName GParamIntensity(TEXT("Intensity"));
	const FName GParamCoreSharpness(TEXT("CoreSharpness"));
	const FName GParamSeed(TEXT("Seed"));
	const FName GParamNoiseAmount(TEXT("NoiseAmount"));
	const FName GParamFlickerAmount(TEXT("FlickerAmount"));
	const FName GParamScrollSpeed(TEXT("ScrollSpeed"));
	const FName GParamEdgeSoftness(TEXT("EdgeSoftness"));

	// Assets of the vfx group (materials from apex_vfx_materials.py / apex_speedfx_materials.py).
	const TCHAR* GNitroConeMesh = TEXT("/Game/NeonApex/Imported/vfx/meshes/SM_VFX_NitroCone.SM_VFX_NitroCone");
	const TCHAR* GNitroOuterMI = TEXT("/Game/NeonApex/Materials/World/MI_W_vfx__VFX_NitroOuter.MI_W_vfx__VFX_NitroOuter");
	const TCHAR* GNitroCoreMI = TEXT("/Game/NeonApex/Materials/World/MI_W_vfx__VFX_NitroCore.MI_W_vfx__VFX_NitroCore");
	const TCHAR* GSpeedFXAddMaterial = TEXT("/Game/NeonApex/Materials/M_Apex_SpeedFXAdd.M_Apex_SpeedFXAdd");
	// M_Apex_VFXMeshAdd parameters.
	const FName GParamFade(TEXT("Fade"));
	const FName GParamTint(TEXT("Tint"));
	const FName GParamRampRow(TEXT("RampRow"));
	const FLinearColor GTrailColor(1.0f, 0.04f, 0.03f);
	const TCHAR* GRoadMarkMaterial = TEXT("/Game/NeonApex/Materials/World/M_Apex_RoadMark.M_Apex_RoadMark");
	const TCHAR* GSmokeCardMaterial = TEXT("/Game/NeonApex/Materials/World/M_Apex_SmokeCard.M_Apex_SmokeCard");
	const FName GParamKeyView(TEXT("KeyView"));
	const FName GParamKeyColor(TEXT("KeyColor"));
	const FName GParamAmbientColor(TEXT("AmbientColor"));

	TAutoConsoleVariable<float> CVarNightReflections(TEXT("apex.Car.NightReflections"), 1.f,
		TEXT("Night tracks: strength of the city reflection on car paint, glass and rims (0 = off)."));
	TAutoConsoleVariable<int32> CVarForceNitro(TEXT("apex.Car.ForceNitro"), 0,
		TEXT("1, 2, 3: every racer's nitro flames stay lit as Normal, Perfect, Shockwave (visual only, for shots and perf A/B)."));

	TAutoConsoleVariable<int32> CVarSmoke(TEXT("apex.FX.Smoke"), 1,
		TEXT("Tyre smoke. 0: none. 1: from slipping tyres. 2: the player's rear tyres smoke all the time (shots and perf A/B)."));
	TAutoConsoleVariable<int32> CVarFXTest(TEXT("apex.FX.Test"), 0,
		TEXT("Player car, for shots and perf A/B. 1: grinds sparks all the time. 2: one shock front after another. 3: the respawn sweep on repeat."));
	TAutoConsoleVariable<int32> CVarRoadMarks(TEXT("apex.FX.RoadMarks"), 1,
		TEXT("1: rubber and gouges on the road. 0: hidden (perf A/B)."));
	TAutoConsoleVariable<int32> CVarSpeedPass(TEXT("apex.FX.SpeedPass"), 1,
		TEXT("1: speed and nitro smear the outer edge of the picture. 0: that pass is off."));

	constexpr float GPunchStiffness = 45.f;
	constexpr float GPunchDamping = 6.5f;
	constexpr float GKickStiffness = 140.f;
	constexpr float GKickDamping = 13.f;

	// -ApexPerfLog: game-thread cost of every car's FX tick, summed per frame and logged by the player car.
	// -ApexNoCarFX: no car FX at all (A/B the GPU and frame cost of lights, flames and particles).
	bool PerfLogOn()
	{
		static const bool b = FParse::Param(FCommandLine::Get(), TEXT("ApexPerfLog"));
		return b;
	}
	bool NoCarFX()
	{
		static const bool b = FParse::Param(FCommandLine::Get(), TEXT("ApexNoCarFX"));
		return b;
	}
	uint64 GFXCycles = 0;
	int32 GFXTicks = 0;
	int32 GFXFrames = 0;
	float GFXLogTimer = 0.f;

	struct FFXTickTimer
	{
		uint64 Start;
		FFXTickTimer() : Start(PerfLogOn() ? FPlatformTime::Cycles64() : 0) {}
		~FFXTickTimer()
		{
			if (Start)
			{
				GFXCycles += FPlatformTime::Cycles64() - Start;
				++GFXTicks;
			}
		}
	};

	FORCEINLINE float Noise1D(float T, float Seed)
	{
		return FMath::PerlinNoise1D(T + Seed * 17.137f);
	}

	FORCEINLINE float SmoothStepF(float A, float B, float X)
	{
		return FMath::SmoothStep(A, B, X);
	}

	float TierBoost(EApexNitroTier Tier)
	{
		switch (Tier)
		{
		case EApexNitroTier::Perfect:   return 1.3f;
		case EApexNitroTier::Shockwave: return 1.7f;
		default:                        return 1.f;
		}
	}

	/** Flame of a 5 cm pipe: length in cm, and width against the pipe. Each tier is plainly more than the one before. */
	float JetLength(EApexNitroTier Tier)
	{
		return Tier == EApexNitroTier::Shockwave ? 430.f : (Tier == EApexNitroTier::Perfect ? 305.f : 205.f);
	}
	float JetWidth(EApexNitroTier Tier)
	{
		return Tier == EApexNitroTier::Shockwave ? 1.28f : (Tier == EApexNitroTier::Perfect ? 1.12f : 1.f);
	}
	// The box across the flame, in pipe radii: as wide as this tier swells and whips and no wider. Every pixel of it is marched.
	float JetBox(EApexNitroTier Tier) { return Tier == EApexNitroTier::Shockwave ? 8.4f : Tier == EApexNitroTier::Perfect ? 7.4f : 6.4f; }

	void DisableCollisionAndShadows(UPrimitiveComponent* C)
	{
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
		C->SetGenerateOverlapEvents(false);
		C->SetCanEverAffectNavigation(false);
		C->CastShadow = false;
		C->bCastDynamicShadow = false;
		C->bAffectDistanceFieldLighting = false;
		C->bVisibleInRayTracing = false; // UE-API-CHECK: member still public on UPrimitiveComponent in 5.8
	}
}

UApexVehicleFXComponent::UApexVehicleFXComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PostPhysics;
	bAutoActivate = true;
}

// ---------------------------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------------------------

void UApexVehicleFXComponent::BeginPlay()
{
	Super::BeginPlay();

	Vehicle = Cast<AApexVehicle>(GetOwner());
	if (!Vehicle)
	{
		SetComponentTickEnabled(false);
		return;
	}
	Rand.Initialize((int32)(GetTypeHash(GetOwner()->GetFName()) ^ (uint32)(UPTRINT)this));

	Vehicle->OnScoreEvent.AddUniqueDynamic(this, &UApexVehicleFXComponent::HandleScoreEvent);
	Vehicle->OnWrecked.AddUniqueDynamic(this, &UApexVehicleFXComponent::HandleWrecked);
	Vehicle->OnRespawned.AddUniqueDynamic(this, &UApexVehicleFXComponent::HandleRespawned);

	if (UBoxComponent* Body = Vehicle->GetBody())
	{
		Body->OnComponentHit.AddUniqueDynamic(this, &UApexVehicleFXComponent::HandleBodyHit);
		// Sparks and crash sounds need rigid-body hit notifies (the vehicle needs them for takedowns anyway).
		if (!Body->BodyInstance.bNotifyRigidBodyCollision)
		{
			Body->SetNotifyRigidBodyCollision(true);
		}
	}
}

void UApexVehicleFXComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (Vehicle)
	{
		Vehicle->OnScoreEvent.RemoveDynamic(this, &UApexVehicleFXComponent::HandleScoreEvent);
		Vehicle->OnWrecked.RemoveDynamic(this, &UApexVehicleFXComponent::HandleWrecked);
		Vehicle->OnRespawned.RemoveDynamic(this, &UApexVehicleFXComponent::HandleRespawned);
		if (UBoxComponent* Body = Vehicle->GetBody())
		{
			Body->OnComponentHit.RemoveDynamic(this, &UApexVehicleFXComponent::HandleBodyHit);
		}
	}
	Teardown();
	Super::EndPlay(EndPlayReason);
}

UStaticMeshComponent* UApexVehicleFXComponent::MakeMeshPart(UStaticMesh* Mesh, UMaterialInterface* Material, FName Name, USceneComponent* Parent)
{
	AActor* Owner = GetOwner();
	USceneComponent* Root = Parent ? Parent : (Owner ? Owner->GetRootComponent() : nullptr);
	if (!Mesh || !Root)
	{
		return nullptr;
	}
	UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(Owner, MakeUniqueObjectName(Owner, UStaticMeshComponent::StaticClass(), Name));
	C->SetMobility(EComponentMobility::Movable);
	DisableCollisionAndShadows(C);
	C->SetStaticMesh(Mesh);
	if (Material)
	{
		C->SetMaterial(0, Material);
	}
	C->SetupAttachment(Root);
	C->RegisterComponent();
	Owner->AddInstanceComponent(C);
	return C;
}

void UApexVehicleFXComponent::SetupExhausts()
{
	// Imported cars: every car.json exhaust tip with its own direction and radius. Placeholder cars: the two
	// rear points the FX always used.
	NumExhausts = 0;
	if (BuiltImport)
	{
		for (const FApexCarExhaust& E : BuiltImport->Exhausts)
		{
			if (NumExhausts >= MaxExhausts)
			{
				break;
			}
			ExhaustLocal[NumExhausts] = Vehicle->CarToLocal(E.Pos);
			ExhaustDirLocal[NumExhausts] = E.Dir.GetSafeNormal(UE_SMALL_NUMBER, FVector(-1.f, 0.f, 0.f));
			ExhaustRadius[NumExhausts] = E.RadiusCm;
			++NumExhausts;
		}
	}
	if (NumExhausts == 0)
	{
		const float ExhaustZ = BottomZ + HalfH * 0.45f;
		for (int32 i = 0; i < 2; ++i)
		{
			ExhaustLocal[i] = FVector(-HalfL - 4.f, (i == 0 ? -1.f : 1.f) * HalfW * 0.42f, ExhaustZ);
			ExhaustDirLocal[i] = FVector(-1.f, 0.f, 0.f);
			ExhaustRadius[i] = 8.f;
		}
		NumExhausts = 2;
	}
	ExhaustCentroid = FVector::ZeroVector;
	FVector DirSum = FVector::ZeroVector;
	for (int32 i = 0; i < NumExhausts; ++i)
	{
		ExhaustRotLocal[i] = FRotationMatrix::MakeFromZ(ExhaustDirLocal[i]).ToQuat();
		ExhaustCentroid += ExhaustLocal[i];
		DirSum += ExhaustDirLocal[i];
	}
	ExhaustCentroid /= (float)NumExhausts;
	ExhaustAvgDir = DirSum.GetSafeNormal(UE_SMALL_NUMBER, FVector(-1.f, 0.f, 0.f));
}

void UApexVehicleFXComponent::Build()
{
	Teardown();

	AActor* Owner = GetOwner();
	USceneComponent* Root = Owner ? Owner->GetRootComponent() : nullptr;
	if (!Vehicle || !Root)
	{
		return;
	}

	const FApexCarSpec& Spec = Vehicle->GetSpec();
	bBuilt = true;
	bBuiltAsPlayer = Vehicle->IsPlayerCar();
	BuiltSpecId = Spec.Id;
	BuiltExtent = Spec.BodyExtent;
	BuiltPaint = Vehicle->GetPaint();
	BuiltImport = Vehicle->GetCarImport();
	Accent = Vehicle->GetAccentGlow();
	bPlasma = BuiltImport && BuiltImport->bPlasmaNitro;
	PlasmaTint = bPlasma ? BuiltImport->PlasmaColor : FLinearColor(0.01f, 0.8f, 1.f);
	bEmissiveAuthored = ApexAssets::HasAuthoredMaterial(ApexConst::EmissiveMaterial);

	HalfL = FMath::Max(Spec.BodyExtent.X * 0.5f, 100.f);
	HalfW = FMath::Max(Spec.BodyExtent.Y * 0.5f, 60.f);
	HalfH = FMath::Max(Spec.BodyExtent.Z * 0.5f, 30.f);
	BottomZ = -HalfH;
	if (UBoxComponent* Body = Vehicle->GetBody())
	{
		if (Body == Root)
		{
			BottomZ = -Body->GetUnscaledBoxExtent().Z;
		}
	}
	SetupExhausts();

	const bool bPlayer = bBuiltAsPlayer;
	UStaticMesh* Cube = ApexAssets::LoadMesh(ApexConst::CubeMesh);
	UStaticMesh* Sphere = ApexAssets::LoadMesh(ApexConst::SphereMesh);
	UStaticMesh* Cone = ApexAssets::LoadMesh(ApexConst::ConeMesh);
	UStaticMesh* Plane = ApexAssets::LoadMesh(ApexConst::PlaneMesh);

	// ---- particle pools ----
	const bool bSmokeMat = ApexAssets::HasAuthoredMaterial(ApexConst::SmokeMaterial);
	UMaterialInterface* SmokeBase = bSmokeMat ? ApexAssets::LoadMaterial(ApexConst::SmokeMaterial) : nullptr;

	auto MakePool = [this, Owner](UStaticMesh* Mesh, UMaterialInterface* Mat, int32 Capacity, bool bCustomData, const TCHAR* Name, int32 NumFloats = 4) -> UApexParticlePool*
	{
		if (!Mesh || Capacity <= 0)
		{
			return nullptr;
		}
		UApexParticlePool* Pool = NewObject<UApexParticlePool>(this);
		if (!Pool->Init(Owner, Mesh, Mat, Capacity, bCustomData, FName(Name), NumFloats))
		{
			return nullptr;
		}
		return Pool;
	};

	// Nitro cones: the authored flame (noise flicker, hot core, soft depth-faded base) when the car material
	// script has run; a plain glow otherwise.
	bFlameAuthored = ApexAssets::HasAuthoredMaterial(GFlameMaterialPath);
	if (bFlameAuthored)
	{
		UMaterialInterface* FlameBase = ApexAssets::LoadMaterial(GFlameMaterialPath);
		FlameMID = UMaterialInstanceDynamic::Create(FlameBase, this);
		FlameCoreMID = UMaterialInstanceDynamic::Create(FlameBase, this);
		FlameMID->SetScalarParameterValue(GParamIntensity, 22.f);
		FlameMID->SetScalarParameterValue(GParamSeed, 0.31f);
		FlameCoreMID->SetScalarParameterValue(GParamIntensity, 45.f);
		FlameCoreMID->SetScalarParameterValue(GParamCoreSharpness, 5.f);
		FlameCoreMID->SetScalarParameterValue(GParamSeed, 0.77f);
		SetFlameTierColors(FlameMID, FlameCoreMID, EApexNitroTier::Normal);
		if (bPlasma)
		{
			// A plasma jet streams instead of licking: little breakup and flicker, fast scroll, a softer sheath edge.
			for (UMaterialInstanceDynamic* M : { FlameMID.Get(), FlameCoreMID.Get() })
			{
				if (!M)
				{
					continue;
				}
				M->SetScalarParameterValue(GParamNoiseAmount, 0.25f);
				M->SetScalarParameterValue(GParamFlickerAmount, 0.12f);
				M->SetScalarParameterValue(GParamScrollSpeed, 16.f);
			}
			FlameMID->SetScalarParameterValue(GParamIntensity, 30.f);
			FlameMID->SetScalarParameterValue(GParamEdgeSoftness, 1.f);
		}
	}
	else
	{
		FlameMID = ApexAssets::MakeGlow(this, GetFlameColor(EApexNitroTier::Normal, false), 70.f);
		FlameCoreMID = ApexAssets::MakeGlow(this, GetFlameColor(EApexNitroTier::Normal, true), 160.f);
	}
	DiamondMID = ApexAssets::MakeGlow(this, FMath::Lerp(GFlameCoreHot, GFlamePerfect, 0.25f), 220.f);
	// M_Apex_Emissive multiplies Color by the per-instance colour, so embers / pops get a white base and carry their
	// own colour. Without the authored material the pool colour is all there is: tint it per tier instead.
	UMaterialInstanceDynamic* EmberMID = ApexAssets::MakeGlow(this, bEmissiveAuthored ? FLinearColor::White : GFlameNormal, 70.f);
	UMaterialInstanceDynamic* SparkMID = ApexAssets::MakeGlow(this, GSparkColor, 80.f);
	// Speed streaks and light trails: soft additive tubes (M_Apex_SpeedFXAdd, a sphere stretched along X, faded per
	// instance) when apex_speedfx_materials.py has run; the opaque glow sticks otherwise.
	bSpeedFXMaterial = ApexAssets::HasAuthoredMaterial(GSpeedFXAddMaterial);
	auto MakeSpeedFXMID = [this](float Strength, float EdgePower) -> UMaterialInstanceDynamic*
	{
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GSpeedFXAddMaterial), this);
		if (M)
		{
			M->SetVectorParameterValue(ApexConst::ParamColor, FLinearColor::White);
			M->SetScalarParameterValue(ApexConst::ParamEmissive, Strength);
			M->SetScalarParameterValue(TEXT("EdgePower"), EdgePower);
		}
		return M;
	};
	UMaterialInstanceDynamic* StreakMID = bSpeedFXMaterial ? MakeSpeedFXMID(9.f, 1.4f)
		: ApexAssets::MakeGlow(this, Accent * 1.2f + FLinearColor(0.15f, 0.15f, 0.15f, 0.f), 35.f);
	PanelMID = ApexAssets::MakePaint(this, BuiltPaint, 0.6f, 0.35f);
	// Smoke and dust: flat cards turned to the lens, lit from the light sides baked into the puff atlas. Without that material
	// there is no smoke (every spawn site goes through SpawnPuff): spheres and discs read as balls.
	bSmokeCards = ApexAssets::HasAuthoredMaterial(GSmokeCardMaterial);
	UMaterialInstanceDynamic* SmokeMat = bSmokeCards ? UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GSmokeCardMaterial), this) : nullptr;
	bSmokeLit = false;   // the sun and the kind of track are read when the first puff shows
	// Rubber and gouges: quads just above the road that scale the light it already has. The smoke material cannot do it: its soft fade
	// against what is behind it leaves nothing of a card 2.5 cm over the road.
	const bool bRoadMarks = ApexAssets::HasAuthoredMaterial(GRoadMarkMaterial);
	UMaterialInterface* SkidMat = nullptr;
	if (bRoadMarks)
	{
		SkidMat = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GRoadMarkMaterial), this);
	}
	else if (bSmokeMat)
	{
		UMaterialInstanceDynamic* SkidMID = UMaterialInstanceDynamic::Create(SmokeBase, this);
		if (SkidMID)
		{
			SkidMID->SetScalarParameterValue(TEXT("UVFalloff"), 1.f);
			SkidMID->SetScalarParameterValue(TEXT("Opacity"), 1.6f); // flatten the disc core (alpha is saturated)
			SkidMat = SkidMID;
		}
		else
		{
			SkidMat = SmokeBase;
		}
	}
	else
	{
		SkidMat = ApexAssets::MakePaint(this, FLinearColor(0.012f, 0.012f, 0.014f), 0.f, 1.f);
	}

	// Soft additive fireballs when the speed-FX material exists: the opaque glow spheres read as white balls.
	bSparkCards = ApexAssets::HasAuthoredMaterial(GSparkMaterial);
	FlamePool  = bSparkCards && ApexAssets::HasAuthoredMaterial(GJetMaterialPath) ? nullptr
		: bSpeedFXMaterial ? MakePool(Sphere, MakeSpeedFXMID(4.f, 3.6f), bPlayer ? 96 : 32, true, TEXT("FX_Flames"))
		: MakePool(Sphere, EmberMID, bPlayer ? 128 : 48, false, TEXT("FX_Flames"));
	SmokePool  = SmokeMat ? MakePool(Plane, SmokeMat, bPlayer ? 170 : 48, true, TEXT("FX_Smoke"), 6) : nullptr;
	SparkPool  = bSparkCards ? MakePool(Plane, UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GSparkMaterial), this), bPlayer ? 240 : 96, true, TEXT("FX_Sparks"))
		: MakePool(Cube, SparkMID, bPlayer ? 160 : 64, false, TEXT("FX_Sparks"));
	{
		// Torn panels: painted outside, bare primer inside. AI cars get two of the four shapes.
		UMaterialInstanceDynamic* Bare = ApexAssets::MakePaint(this, FLinearColor(0.045f, 0.045f, 0.05f), 0.7f, 0.5f);
		for (const TCHAR* Name : { TEXT("SM_FX_Shard_A"), TEXT("SM_FX_Shard_B"), TEXT("SM_FX_Shard_C"), TEXT("SM_FX_Shard_D") })
		{
			if (!bPlayer && PanelPools.Num() >= 2) { break; }
			UStaticMesh* Panel = ApexAssets::LoadMesh(*FString::Printf(TEXT("/Game/NeonApex/Effects/%s.%s"), Name, Name));
			if (UApexParticlePool* Pool = Panel ? MakePool(Panel, PanelMID, bPlayer ? 14 : 10, false, TEXT("FX_Panels")) : nullptr)
			{
				Pool->SetModelledDebris();
				if (Pool->GetISM()) { Pool->GetISM()->SetMaterial(1, Bare); }
				PanelPools.Add(Pool);
			}
		}
		// Safety glass breaks into dice.
		GlassPool = MakePool(Cube, ApexAssets::MakePaint(this, FLinearColor(0.42f, 0.55f, 0.52f), 0.1f, 0.08f), bPlayer ? 90 : 36, false, TEXT("FX_Glass"));
		if (GlassPool) { GlassPool->SetModelledDebris(); }
	}
	StreakPool = MakePool(bSpeedFXMaterial ? Sphere : Cube, StreakMID, bPlayer ? 72 : 32, bSpeedFXMaterial, TEXT("FX_Streaks")); // AI: shockwave rings only
	SkidPool   = MakePool(Plane,  SkidMat,   bPlayer ? 480 : 160, bRoadMarks || bSmokeMat, TEXT("FX_Skids"), bRoadMarks ? 6 : 4);
	if (SkidPool && SkidPool->GetISM()) { SkidPool->GetISM()->SetTranslucentSortPriority(-30); }   // under smoke, spray and flames

	// ---- lights ----
	auto SetupLight = [Owner, Root](ULocalLightComponent* L, const FVector& Loc, const FRotator& Rot, float Radius)
	{
		L->SetMobility(EComponentMobility::Movable);
		L->IntensityUnits = ELightUnits::Candelas; // UE-API-CHECK: ULocalLightComponent::IntensityUnits / ELightUnits in 5.8
		L->SetCastShadows(false);
		L->bAffectTranslucentLighting = false;
		L->SetAttenuationRadius(Radius);
		if (!L->GetName().Contains(TEXT("Headlight")) && !L->GetName().Contains(TEXT("AuxSpot")))
		{
			// The wet road mirrors a point light's source sphere as a hard-edged ball: these light by diffuse only, and
			// the glow on the road is drawn by the ground decal.
			L->SpecularScale = 0.f;
		}
		L->SetupAttachment(Root);
		L->SetRelativeLocationAndRotation(Loc, Rot);
		L->RegisterComponent();
		Owner->AddInstanceComponent(L);
	};
	auto Centroid = [this](const TArray<FVector>& Points, FVector& Out) -> bool
	{
		if (Points.Num() == 0)
		{
			return false;
		}
		FVector Sum = FVector::ZeroVector;
		for (const FVector& P : Points)
		{
			Sum += P;
		}
		Out = Vehicle->CarToLocal(Sum / (float)Points.Num());
		return true;
	};

	// Day tracks: AI headlights and underglow are invisible in sunlight but each one is a full deferred light pass
	// (one AI headlight measured 8 ms of GPU at the canyon). AI cars get local lights only at night, and fade
	// them out with distance there.
	bool bNightTrack = true;
	Track.Reset();
	StreetLights.Reset();
	if (UWorld* World = GetWorld())
	{
		TActorIterator<AApexTrack> TrackIt(World);
		if (TrackIt)
		{
			Track = *TrackIt;
			bNightTrack = TrackIt->GetTheme().bNight;
		}
	}
	const bool bAILights = bNightTrack;
	bNightTrackFX = bNightTrack;
	if (SparkPool && bSparkCards) { SparkPool->SetMaterialScalar(ApexConst::ParamEmissive, bNightTrackFX ? 13.f : 36.f); }

	// ---- taillight light trails: AI cars at night. Not the player: those run straight back into the chase camera and
	// read as two red laser lines. ----
	NumTrails = 0;
	bTrailActive = false;
	if (!bPlayer && bNightTrack)
	{
		UMaterialInterface* TrailMat = bSpeedFXMaterial ? static_cast<UMaterialInterface*>(MakeSpeedFXMID(bPlayer ? 9.f : 14.f, 1.2f))
			: static_cast<UMaterialInterface*>(ApexAssets::MakeGlow(this, FLinearColor::White, 18.f));
		TrailPool = MakePool(bSpeedFXMaterial ? Sphere : Cube, TrailMat, bPlayer ? 48 : 44, bSpeedFXMaterial, TEXT("FX_Trails"));
		if (TrailPool && !bPlayer) { TrailPool->SetNearFade(3200.f); }   // up close a rival's light trail is a red beam across the picture
		const float TailZ = BottomZ + HalfH * 0.95f;
		TrailLocal[0] = FVector(-HalfL + 4.f, -HalfW * 0.62f, TailZ);
		TrailLocal[1] = FVector(-HalfL + 4.f, HalfW * 0.62f, TailZ);
		NumTrails = 2;
		if (BuiltImport)
		{
			const TArray<FVector>& Lamps = BuiltImport->Taillights.Num() > 0 ? BuiltImport->Taillights : BuiltImport->Brakelights;
			if (Lamps.Num() > 0)
			{
				// The outermost lamp on each side (car.json points can be many LED clusters).
				FVector L = Vehicle->CarToLocal(Lamps[0]);
				FVector R = L;
				for (const FVector& P : Lamps)
				{
					const FVector Q = Vehicle->CarToLocal(P);
					if (Q.Y < L.Y) { L = Q; }
					if (Q.Y > R.Y) { R = Q; }
				}
				TrailLocal[0] = L;
				TrailLocal[1] = R;
				NumTrails = FMath::Abs(R.Y - L.Y) < 30.f ? 1 : 2;
				if (NumTrails == 1)
				{
					TrailLocal[0] = (L + R) * 0.5f;
				}
			}
		}
	}
	auto LimitAILight = [bPlayer](ULocalLightComponent* L)
	{
		if (!bPlayer)
		{
			L->MaxDrawDistance = 9000.f;
			L->MaxDistanceFadeRange = 2500.f;
		}
	};

	const float HeadZ = BottomZ + HalfH * 0.9f;
	// One beam per car, shaped by a light profile (apex_headlight_profile.py): both lamps' hot spots, a wide uneven spread and a
	// cut-off at lamp height, so a wall ahead gets a low band of light and not two white discs. One light pass instead of two.
	UTextureLightProfile* Beam = LoadObject<UTextureLightProfile>(nullptr, TEXT("/Game/NeonApex/Materials/Car/T_HeadlightBeam.T_HeadlightBeam"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	const int32 NumHeadlights = bPlayer ? (Beam ? 1 : 2) : (bAILights ? 1 : 0);
	for (int32 i = 0; i < NumHeadlights; ++i)
	{
		USpotLightComponent* Spot = NewObject<USpotLightComponent>(Owner, MakeUniqueObjectName(Owner, USpotLightComponent::StaticClass(), TEXT("FX_Headlight")));
		const float Y = NumHeadlights == 1 ? 0.f : (i == 0 ? -HalfW * 0.62f : HalfW * 0.62f);
		FVector Loc(HalfL + 8.f, Y, HeadZ);
		FRotator Rot(-5.f, 0.f, 0.f);
		Spot->SetInnerConeAngle(16.f);
		Spot->SetOuterConeAngle(bPlayer ? 34.f : 40.f);
		if (BuiltImport && BuiltImport->Headlights.Num() > 0)
		{
			// At the modelled LED clusters. A tight hot core and a soft wide edge read like an IES projector
			// profile; a small source radius keeps the reflections on wet asphalt crisp.
			FVector Lamp;
			if (NumHeadlights == 1 || BuiltImport->Headlights.Num() == 1)
			{
				Centroid(BuiltImport->Headlights, Lamp);
			}
			else
			{
				Lamp = Vehicle->CarToLocal(BuiltImport->Headlights[FMath::Min(i, BuiltImport->Headlights.Num() - 1)]);
			}
			Loc = Lamp + FVector(6.f, 0.f, 0.f);
			Rot = FRotator(-3.5f, (i == 0 ? -1.f : 1.f) * (NumHeadlights == 1 ? 0.f : 2.5f), 0.f); // slight splay
			Spot->SetInnerConeAngle(bPlayer ? 11.f : 16.f);
			Spot->SetOuterConeAngle(bPlayer ? 38.f : 40.f);
			Spot->SetSourceRadius(3.f);
			Spot->SetSoftSourceRadius(8.f);
		}
		if (Beam)
		{
			Rot = FRotator(-1.2f, 0.f, 0.f);   // the profile has its own dip
			Spot->SetInnerConeAngle(50.f);
			Spot->SetOuterConeAngle(64.f);
			Spot->SetIESTexture(Beam);
		}
		Spot->SetLightColor(GHeadlightColor);
		Spot->SetIntensity(HeadlightCandela * (bPlayer ? 1.f : 1.4f));
		Spot->SetVolumetricScatteringIntensity(!bNightTrack ? 0.f : (bPlayer ? 1.5f : 0.6f)); // white puffs at the nose in daylight
		LimitAILight(Spot);
		SetupLight(Spot, Loc, Rot, bPlayer ? (bNightTrack ? HeadlightRadius : HeadlightRadius * 0.5f) : HeadlightRadius * 0.7f);
		Headlights.Add(Spot);
	}

	// Auxiliary driving lamps (car.json aux_lights: Sparrow's roof pod), night tracks only: a glow disc on each lens
	// (all cars, on the leaning body shell so they stay on the lenses) and, for the player, one shadowless spot.
	if (BuiltImport && BuiltImport->AuxLights.Num() > 0 && bNightTrack)
	{
		USceneComponent* Shell = Vehicle->GetLeanRoot() ? Vehicle->GetLeanRoot() : Root;
		const FVector AuxDir = BuiltImport->AuxLightDir;
		const FQuat LensRot = FRotationMatrix::MakeFromZ(AuxDir).ToQuat();
		const float LensD = BuiltImport->AuxLightRadiusCm * 2.f;
		AuxLensMID = ApexAssets::MakeGlow(this, GHeadlightColor, 45.f);
		UStaticMesh* Cylinder = ApexAssets::LoadMesh(ApexConst::CylinderMesh);
		for (const FVector& P : BuiltImport->AuxLights)
		{
			if (UStaticMeshComponent* Lens = MakeMeshPart(Cylinder, AuxLensMID, TEXT("FX_AuxLens"), Shell))
			{
				Lens->SetRelativeLocationAndRotation(Vehicle->CarToLocal(P) + AuxDir * 1.2f, LensRot);
				Lens->SetRelativeScale3D(FVector(LensD * 0.0092f, LensD * 0.0092f, 0.01f));
				Lens->SetCullDistance(9000.f);
				AuxLenses.Add(Lens);
			}
		}
		if (bPlayer)
		{
			FVector Lamp;
			Centroid(BuiltImport->AuxLights, Lamp);
			AuxSpot = NewObject<USpotLightComponent>(Owner, MakeUniqueObjectName(Owner, USpotLightComponent::StaticClass(), TEXT("FX_AuxSpot")));
			AuxSpot->SetInnerConeAngle(14.f);
			AuxSpot->SetOuterConeAngle(30.f);
			AuxSpot->SetSourceRadius(8.f);
			AuxSpot->SetLightColor(GHeadlightColor);
			AuxSpot->SetIntensity(HeadlightCandela * 0.8f);
			AuxSpot->SetVolumetricScatteringIntensity(0.8f);
			SetupLight(AuxSpot, Lamp + AuxDir * 8.f, FRotator(-6.f, 0.f, 0.f) + AuxDir.Rotation(), HeadlightRadius);
			AuxSpot->AttachToComponent(Shell, FAttachmentTransformRules::KeepRelativeTransform);
		}
	}

	{
		FApexCarFootprint Foot;
		const FVector C = BuiltImport ? 0.5f * (BuiltImport->BoundsMin + BuiltImport->BoundsMax) : FVector::ZeroVector;
		Foot.CentreX = C.X;
		Foot.HalfLength = BuiltImport ? 0.5f * (float)(BuiltImport->BoundsMax.X - BuiltImport->BoundsMin.X) - 6.f : HalfL;
		Foot.HalfWidth = BuiltImport ? 0.5f * BuiltImport->Width - 2.f : HalfW;
		if (BuiltImport)
		{
			Foot.FrontAxleX = BuiltImport->Hub[0].X;
			Foot.RearAxleX = BuiltImport->Hub[2].X;
			Foot.FrontTrackY = FMath::Abs(BuiltImport->Hub[0].Y);
			Foot.RearTrackY = FMath::Abs(BuiltImport->Hub[2].Y);
			Foot.TyreHalfWidth = 0.25f * (BuiltImport->WheelWidth[0] + BuiltImport->WheelWidth[2]);
			Foot.BodyHeight = BuiltImport->Height;
			// The rear lamps as one bar per side, for their streaks on a wet road.
			float YLo = 1.e4f, YHi = 0.f, ZSum = 0.f;
			int32 NumLamps = 0;
			for (const TArray<FVector>* Lamps : { &BuiltImport->Taillights, &BuiltImport->Brakelights })
			{
				for (const FVector& P : *Lamps)
				{
					YLo = FMath::Min(YLo, FMath::Abs((float)P.Y));
					YHi = FMath::Max(YHi, FMath::Abs((float)P.Y));
					ZSum += (float)P.Z;
					++NumLamps;
				}
			}
			if (NumLamps > 0)
			{
				YHi = FMath::Clamp(YHi, 0.45f * Foot.HalfWidth, 0.85f * Foot.HalfWidth);
				YLo = FMath::Clamp(YLo, 0.12f * Foot.HalfWidth, YHi);
				Foot.LampY = 0.5f * (YLo + YHi);
				Foot.LampHalfY = 0.5f * (YHi - YLo) + 4.f;
				Foot.LampZ = FMath::Clamp(ZSum / NumLamps, 45.f, 110.f);
			}
		}
		else
		{
			Foot.FrontAxleX = HalfL * 0.66f;
			Foot.RearAxleX = -HalfL * 0.66f;
			Foot.FrontTrackY = Foot.RearTrackY = HalfW - 14.f;
		}
		GroundDecal.Create(Owner, Foot, bPlayer);
		GroundHeight = 0.f;
	}
	bNightCity = bNightTrack && GetWorld() && TActorIterator<AApexTrack>(GetWorld());   // the garage has its own lighting

	// AI cars: the ground decal draws their underglow on the road; a point light each was a full deferred pass per car.
	// The player's too, on a track: it cost a full pass, and as a large source it wrapped round the sills and dyed the doors.
	const bool bShowroom = bPlayer && GetWorld() && !TActorIterator<AApexTrack>(GetWorld());
	if (bShowroom || (bAILights && !GroundDecal.IsValidDecal()))
	{
		Underglow = NewObject<UPointLightComponent>(Owner, MakeUniqueObjectName(Owner, UPointLightComponent::StaticClass(), TEXT("FX_Underglow")));
		Underglow->SetLightColor(Accent);
		Underglow->SetIntensity(UnderglowCandela);
		Underglow->SetSourceRadius(HalfW * 0.6f);
		Underglow->SetSoftSourceRadius(HalfL * 0.5f);
		Underglow->SetVolumetricScatteringIntensity(0.f);
		LimitAILight(Underglow);
		SetupLight(Underglow, FVector(0.f, 0.f, BottomZ - 6.f), FRotator::ZeroRotator, bPlayer ? UnderglowRadius : UnderglowRadius * 0.8f);
	}

	if (bPlayer)
	{
		FVector TailLoc(-HalfL - 25.f, 0.f, HeadZ);
		FVector Lamps;
		if (BuiltImport && Centroid(BuiltImport->Taillights.Num() > 0 ? BuiltImport->Taillights : BuiltImport->Brakelights, Lamps))
		{
			TailLoc = Lamps;
		}
		// A spot that looks away from the car: red on the road, the walls and the car behind, none on the car's own tail. As a point
		// light a metre back it dyed the whole rear panel, so a lime car had an orange tail.
		TailLoc += FVector(-6.f, 0.f, 0.f);
		USpotLightComponent* TailSpot = NewObject<USpotLightComponent>(Owner, MakeUniqueObjectName(Owner, USpotLightComponent::StaticClass(), TEXT("FX_TailLight")));
		TailSpot->SetInnerConeAngle(15.f);
		TailSpot->SetOuterConeAngle(78.f);
		TailLight = TailSpot;
		TailLight->SetLightColor(GTailColor);
		TailLight->SetIntensity(TailIdleCandela);
		TailLight->SetSourceRadius(12.f);
		TailLight->SetVolumetricScatteringIntensity(0.5f);
		SetupLight(TailLight, TailLoc, FRotator(-14.f, 180.f, 0.f), 520.f); // smaller red pool: the light trails carry the speed read

		ReverseLight = NewObject<UPointLightComponent>(Owner, MakeUniqueObjectName(Owner, UPointLightComponent::StaticClass(), TEXT("FX_ReverseLight")));
		ReverseLight->SetLightColor(GReverseColor);
		ReverseLight->SetIntensity(0.f);
		ReverseLight->SetSourceRadius(HalfW * 0.3f);
		ReverseLight->SetVolumetricScatteringIntensity(0.f);
		SetupLight(ReverseLight, FVector(TailLoc.X, 0.f, TailLoc.Z - 10.f), FRotator::ZeroRotator, 700.f);

		// Tip light: flickers with the flame and flashes on pops (lights the diffuser, the road and the car behind).
		// Like the tail light it looks away from the car: a pop used to turn a blue car teal from bumper to roof for one frame.
		USpotLightComponent* ExhaustSpot = NewObject<USpotLightComponent>(Owner, MakeUniqueObjectName(Owner, USpotLightComponent::StaticClass(), TEXT("FX_ExhaustLight")));
		ExhaustSpot->SetInnerConeAngle(0.f);   // no disc: brightest at the bumper, gone two metres back
		ExhaustSpot->SetOuterConeAngle(76.f);
		ExhaustLight = ExhaustSpot;
		ExhaustLight->SetLightColor(GFlameNormal);
		ExhaustLight->SetIntensity(0.f);
		ExhaustLight->SetSourceRadius(6.f);
		ExhaustLight->SetVolumetricScatteringIntensity(0.8f);
		FVector LightLoc = ExhaustCentroid + ExhaustAvgDir * 20.f + FVector(0.f, 0.f, 12.f);
		LightLoc.X = FMath::Min(LightLoc.X, -HalfL - 4.f);   // side pipes sit amidships
		SetupLight(ExhaustLight, LightLoc, FRotator(-38.f, 180.f, 0.f), 420.f);
	}

	// Emissive brake bars at the rear corners (placeholder bodies only; imported cars light their M_Brakelight slot).
	BrakeMID = nullptr;
	if (!BuiltImport)
	{
		BrakeMID = ApexAssets::MakeGlow(this, GTailColor, TailIdleGlow);
		for (int32 i = 0; i < 2; ++i)
		{
			if (UStaticMeshComponent* Bar = MakeMeshPart(Cube, BrakeMID, TEXT("FX_BrakeBar")))
			{
				const float Y = (i == 0 ? -1.f : 1.f) * HalfW * 0.6f;
				Bar->SetRelativeLocation(FVector(-HalfL - 1.5f, Y, HeadZ));
				Bar->SetRelativeScale3D(FVector(0.03f, HalfW * 0.55f / 100.f, 0.06f));
				BrakeBars.Add(Bar);
			}
		}
	}

	// ---- nitro flames: per exhaust an outer plume, a core (player) and shock diamonds ----
	// Engine cone: tip along +Z, pivot at the centre, 100 cm tall / 100 cm base. ExhaustRotLocal points the tip
	// down the exhaust direction, so the wide base sits on the tip of the pipe.
	// UE-API-CHECK: /Engine/BasicShapes/Cone pivot + orientation (tip +Z, centred) — adjust the offset in UpdateFlames if not.
	bJets = ApexAssets::HasAuthoredMaterial(GJetMaterialPath);
	bJetsVisible = false;
	LastJetTier = EApexNitroTier::Off;
	JetIgnite = 0.f;
	LastJetIgnite = -1.f;
	if (bJets)
	{
		// Pipes that sit side by side burn as one flame: four of them in a row used to read as four neon rods.
		UMaterialInterface* JetBase = ApexAssets::LoadMaterial(GJetMaterialPath);
		TArray<TArray<int32, TInlineAllocator<MaxExhausts>>, TInlineAllocator<4>> Groups;
		for (int32 e = 0; e < NumExhausts; ++e)
		{
			TArray<int32, TInlineAllocator<MaxExhausts>> Merged;
			Merged.Add(e);
			for (int32 g = Groups.Num() - 1; g >= 0; --g)
			{
				if (Groups[g].ContainsByPredicate([&](int32 o) { return FVector::Dist(ExhaustLocal[o], ExhaustLocal[e]) < 19.f; }))
				{
					Merged.Append(Groups[g]);
					Groups.RemoveAt(g);
				}
			}
			Groups.Add(Merged);
		}
		for (const auto& G : Groups)
		{
			FJetGroup J;
			J.Mouth = J.Dir = FVector::ZeroVector;
			J.Radius = 0.f;
			J.Pipes = G.Num();
			int32 Ends[2] = { G[0], G[0] };
			for (int32 e : G)
			{
				J.Mouth += ExhaustLocal[e] / (double)G.Num();
				J.Dir += ExhaustDirLocal[e];
				J.Radius += ExhaustRadius[e] / (float)G.Num();
				for (int32 o : G)
				{
					if (FVector::DistSquared(ExhaustLocal[e], ExhaustLocal[o]) > FVector::DistSquared(ExhaustLocal[Ends[0]], ExhaustLocal[Ends[1]])) { Ends[0] = e; Ends[1] = o; }
				}
			}
			J.Dir = J.Dir.GetSafeNormal(UE_SMALL_NUMBER, FVector(-1.f, 0.f, 0.f));
			J.bStack = J.Dir.Z > 0.5f;
			J.bSide = !J.bStack && FMath::Abs(J.Dir.Y) > 0.3f;
			FVector Row = ExhaustLocal[Ends[0]] - ExhaustLocal[Ends[1]];
			Row -= J.Dir * FVector::DotProduct(Row, J.Dir);
			J.HalfSpan = 0.5f * (float)Row.Size();
			J.Row = J.HalfSpan > 1.f ? Row.GetSafeNormal() : FVector::CrossProduct(FVector::UpVector, J.Dir).GetSafeNormal(UE_SMALL_NUMBER, FVector::RightVector);
			J.Pitch = J.Pipes > 1 ? FMath::Max(2.f * J.HalfSpan / (float)(J.Pipes - 1), 1.f) : 10.f;
			JetGroups.Add(J);
		}
		// The same brightness on the picture by day (locked exposure 1.5 stops lower); by day the flame also has to cover the sunlit road.
		const float JetIntensity = bNightTrack ? 6.5f : 21.f;
		if (ApexAssets::HasAuthoredMaterial(GGlowMaterial))
		{
			UMaterialInterface* GlowBase = ApexAssets::LoadMaterial(GGlowMaterial);
			JetFlareMID = UMaterialInstanceDynamic::Create(GlowBase, this);
			JetFlareMID->SetScalarParameterValue(GParamIntensity, JetIntensity);
			if (bPlayer && bNightTrack)
			{
				JetRoadMID = UMaterialInstanceDynamic::Create(GlowBase, this);
				JetRoadMID->SetScalarParameterValue(TEXT("Road"), 1.f);
				JetRoad = MakeMeshPart(Plane, JetRoadMID, TEXT("FX_NitroRoad"));
				JetRoad->SetUsingAbsoluteLocation(true);
				JetRoad->SetUsingAbsoluteRotation(true);
				JetRoad->SetUsingAbsoluteScale(true);
				JetRoad->SetVisibility(false);
			}
		}
		for (int32 k = 0; k < JetGroups.Num(); ++k)
		{
			UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(JetBase, this);
			M->SetScalarParameterValue(GParamSeed, 0.37f * (float)k + 0.11f);
			M->SetScalarParameterValue(GParamIntensity, JetIntensity);
			M->SetScalarParameterValue(GParamCover, bNightTrack ? 0.35f : 0.75f);
			M->SetScalarParameterValue(TEXT("Steps"), bPlayer ? 6.f : 4.f);
			M->SetScalarParameterValue(TEXT("Span"), JetGroups[k].HalfSpan);
			M->SetScalarParameterValue(TEXT("Pitch"), JetGroups[k].Pitch);
			M->SetScalarParameterValue(TEXT("Count"), (float)JetGroups[k].Pipes);
			JetMIDs.Add(M);
			UStaticMeshComponent* Card = MakeMeshPart(Cube, M, TEXT("FX_NitroJet"));
			UStaticMeshComponent* Flare = JetFlareMID ? MakeMeshPart(Plane, JetFlareMID, TEXT("FX_NitroFlare")) : nullptr;
			for (UStaticMeshComponent* C : { Card, Flare })
			{
				if (!C) { continue; }
				C->SetUsingAbsoluteLocation(true);
				C->SetUsingAbsoluteRotation(true);
				C->SetUsingAbsoluteScale(true);
				C->SetVisibility(false);
				C->SetTranslucentSortPriority(2);
				if (!bPlayer) { C->SetCullDistance(AIDetailDistance * 1.5f); }
			}
			JetCards.Add(Card);
			JetShape.Add(FVector2f::ZeroVector);
			JetFlares.Add(Flare);
		}
	}
	DiamondsPerExhaust = bPlayer ? 4 : 2;
	for (int32 e = 0; e < NumExhausts && !bJets; ++e)
	{
		if (UStaticMeshComponent* C = MakeMeshPart(Cone, FlameMID, TEXT("FX_Flame")))
		{
			C->SetRelativeLocationAndRotation(ExhaustLocal[e], ExhaustRotLocal[e]);
			C->SetVisibility(false);
			FlameCones.Add(C);
		}
		if (bPlayer)
		{
			if (UStaticMeshComponent* C = MakeMeshPart(Cone, FlameCoreMID, TEXT("FX_FlameCore")))
			{
				C->SetRelativeLocationAndRotation(ExhaustLocal[e], ExhaustRotLocal[e]);
				C->SetVisibility(false);
				FlameCores.Add(C);
			}
		}
		for (int32 k = 0; k < DiamondsPerExhaust; ++k)
		{
			if (UStaticMeshComponent* D = MakeMeshPart(Sphere, DiamondMID, TEXT("FX_ShockDiamond")))
			{
				D->SetRelativeLocationAndRotation(ExhaustLocal[e], ExhaustRotLocal[e]);
				D->SetVisibility(false);
				ShockDiamonds.Add(D);
			}
		}
	}
	// Plasma nozzle glow: a soft additive disc on each nozzle mouth, flattened along the jet. The jet is a thin
	// column, and the flame shader lights surfaces that face the camera, so from the chase cam (looking down the
	// jet) the cones read as almost nothing but a glow on the road; this disc faces straight back and carries it.
	PlasmaHaloMID = nullptr;
	if (bPlasma && !bJets)
	{
		if (bFlameAuthored)
		{
			PlasmaHaloMID = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GFlameMaterialPath), this);
			if (PlasmaHaloMID)
			{
				PlasmaHaloMID->SetScalarParameterValue(GParamIntensity, 26.f);
				PlasmaHaloMID->SetScalarParameterValue(GParamCoreSharpness, 2.f);
				PlasmaHaloMID->SetScalarParameterValue(GParamEdgeSoftness, 2.5f);
				PlasmaHaloMID->SetScalarParameterValue(GParamNoiseAmount, 0.2f);
				PlasmaHaloMID->SetScalarParameterValue(GParamFlickerAmount, 0.1f);
				PlasmaHaloMID->SetScalarParameterValue(GParamSeed, 0.53f);
				SetFlameTierColors(PlasmaHaloMID, nullptr, EApexNitroTier::Normal);
			}
		}
		else
		{
			PlasmaHaloMID = ApexAssets::MakeGlow(this, GetFlameColor(EApexNitroTier::Normal, true), 90.f);
		}
		for (int32 e = 0; e < NumExhausts; ++e)
		{
			if (UStaticMeshComponent* H = MakeMeshPart(Sphere, PlasmaHaloMID, TEXT("FX_PlasmaHalo")))
			{
				H->SetRelativeLocationAndRotation(ExhaustLocal[e], ExhaustRotLocal[e]);
				H->SetVisibility(false);
				PlasmaHalos.Add(H);
			}
		}
	}
	bConesVisible = false;
	bDiamondsVisible = false;
	LastFlameTier = EApexNitroTier::Normal;

	// ---- heat shimmer (player; only if a refraction material was authored) ----
	if (bPlayer)
	{
		for (const TCHAR* Path : GShimmerMaterials)
		{
			if (ApexAssets::HasAuthoredMaterial(Path))
			{
				ShimmerMID = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(Path), this);
				break;
			}
		}
		if (ShimmerMID)
		{
			HeatShimmer = MakeMeshPart(Plane, ShimmerMID, TEXT("FX_HeatShimmer"));
			if (HeatShimmer)
			{
				float SpanY = 0.f;
				for (int32 e = 0; e < NumExhausts; ++e)
				{
					SpanY = FMath::Max(SpanY, (float)FMath::Abs(ExhaustLocal[e].Y - ExhaustCentroid.Y));
				}
				// Plane normal (+Z) along the exhaust direction: a vertical sheet behind the tips, facing the chase cam.
				const FQuat Rot = FRotationMatrix::MakeFromZX(ExhaustAvgDir, FVector::UpVector).ToQuat();
				HeatShimmer->SetRelativeLocationAndRotation(ExhaustCentroid + ExhaustAvgDir * 55.f + FVector(0.f, 0.f, 10.f), Rot);
				HeatShimmer->SetRelativeScale3D(FVector(0.7f, (2.f * SpanY + 60.f) / 100.f, 1.f));
				HeatShimmer->SetVisibility(false);
			}
		}
	}

	// ---- camera / post-process (player only) ----
	if (bPlayer)
	{
		Camera = Vehicle->GetCamera();
		SpringArm = Vehicle->GetSpringArm();
		bHaveFovBase = false;
		bHaveCamBase = false;
		if (Camera && ApexAssets::HasAuthoredMaterial(ApexConst::SpeedFXMaterial))
		{
			if (UMaterialInterface* SpeedMat = ApexAssets::LoadMaterial(ApexConst::SpeedFXMaterial))
			{
				SpeedPPMID = UMaterialInstanceDynamic::Create(SpeedMat, this);
				if (SpeedPPMID)
				{
					SpeedPPMID->SetScalarParameterValue(ApexConst::ParamSpeed, 0.f);
					SpeedPPMID->SetScalarParameterValue(ApexConst::ParamNitro, 0.f);
					Camera->PostProcessSettings.AddBlendable(SpeedPPMID, 0.f); // UE-API-CHECK: FPostProcessSettings::AddBlendable(TScriptInterface<IBlendableInterface>, float)
				}
			}
		}
	}

	// ---- nitro jet sheath: SM_VFX_NitroCone on the exhausts (player: every tip, AI: the two outermost) ----
	bSheathsVisible = false;
	LastSheathTier = EApexNitroTier::Off;
	if (!bJets && ApexAssets::HasAuthoredMaterial(GNitroOuterMI) && ApexAssets::HasAuthoredMaterial(GNitroCoreMI))
	{
		if (UStaticMesh* ConeMesh = ApexAssets::LoadMesh(GNitroConeMesh))
		{
			SheathOuterMID = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GNitroOuterMI), this);
			SheathCoreMID = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GNitroCoreMI), this);
			USceneComponent* Shell = Vehicle->GetLeanRoot() ? Vehicle->GetLeanRoot() : Root;
			TArray<int32, TInlineAllocator<MaxExhausts>> Tips;
			if (bPlayer || NumExhausts <= 2)
			{
				for (int32 e = 0; e < NumExhausts; ++e) { Tips.Add(e); }
			}
			else
			{
				int32 Lo = 0, Hi = 0;
				for (int32 e = 1; e < NumExhausts; ++e)
				{
					if (ExhaustLocal[e].Y < ExhaustLocal[Lo].Y) { Lo = e; }
					if (ExhaustLocal[e].Y > ExhaustLocal[Hi].Y) { Hi = e; }
				}
				Tips.Add(Lo);
				if (Hi != Lo) { Tips.Add(Hi); }
			}
			for (int32 e : Tips)
			{
				UStaticMeshComponent* C = MakeMeshPart(ConeMesh, SheathOuterMID, TEXT("FX_NitroSheath"), Shell);
				if (!C)
				{
					continue;
				}
				const int32 CoreSlot = C->GetMaterialIndex(TEXT("M_VFX_NitroCore"));
				C->SetMaterial(CoreSlot != INDEX_NONE ? CoreSlot : 1, SheathCoreMID);
				const int32 OuterSlot = C->GetMaterialIndex(TEXT("M_VFX_NitroOuter"));
				C->SetMaterial(OuterSlot != INDEX_NONE ? OuterSlot : 0, SheathOuterMID);
				// Flame along the mesh's -X: point -X down the exhaust direction.
				C->SetRelativeLocationAndRotation(ExhaustLocal[e], FRotationMatrix::MakeFromX(-ExhaustDirLocal[e]).ToQuat());
				C->SetVisibility(false);
				if (!bPlayer)
				{
					C->SetCullDistance(AIDetailDistance * 1.5f);
				}
				NitroSheaths.Add(C);
				SheathExhaust.Add(e);
			}
		}
	}

	// ---- shock front ----
	ShockLife = 0.f;
	if (ApexAssets::HasAuthoredMaterial(GShockMaterial))
	{
		if (UStaticMesh* WallMesh = ApexAssets::LoadMesh(GShockWallMesh))
		{
			ShockMID = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GShockMaterial), this);
			ShockMID->SetVectorParameterValue(TEXT("Dust"), bNightTrack ? FLinearColor(0.16f, 0.17f, 0.20f) : FLinearColor(2.4f, 2.15f, 1.9f));
			ShockWall = MakeMeshPart(WallMesh, ShockMID, TEXT("FX_ShockWall"));
			if (ShockWall)
			{
				ShockWall->SetUsingAbsoluteLocation(true);
				ShockWall->SetUsingAbsoluteRotation(true);
				ShockWall->SetUsingAbsoluteScale(true);
				ShockWall->SetVisibility(false);
			}
		}
	}

	// ---- wreck and respawn ----
	FindBodyParts();

	LastBrakeGlow = LastTailIntensity = LastUnderglowIntensity = LastHeadlightIntensity = -1.f;
	LastSpeedPP = LastNitroPP = -1.f;
	LastExhaustLightI = LastReverseI = LastShimmer = -1.f;
	PopsRemaining = 0;
	PopFlash = 0.f;
	DiscHeat[0] = DiscHeat[1] = 0.f;
	PipeHeat = 0.f;
}

void UApexVehicleFXComponent::Teardown()
{
	auto ReleasePool = [](TObjectPtr<UApexParticlePool>& Pool)
	{
		if (Pool)
		{
			Pool->Release();
			Pool = nullptr;
		}
	};
	ReleasePool(FlamePool);
	ReleasePool(SmokePool);
	ReleasePool(SparkPool);
	for (TObjectPtr<UApexParticlePool>& Pool : PanelPools) { ReleasePool(Pool); }
	PanelPools.Reset();
	ReleasePool(GlassPool);
	ReleasePool(StreakPool);
	ReleasePool(SkidPool);
	ReleasePool(TrailPool);

	for (USpotLightComponent* L : Headlights)
	{
		if (IsValid(L)) { L->DestroyComponent(); }
	}
	Headlights.Reset();
	if (IsValid(Underglow)) { Underglow->DestroyComponent(); }
	Underglow = nullptr;
	if (IsValid(TailLight)) { TailLight->DestroyComponent(); }
	TailLight = nullptr;
	for (UStaticMeshComponent* C : BrakeBars)
	{
		if (IsValid(C)) { C->DestroyComponent(); }
	}
	BrakeBars.Reset();
	auto DestroyAll = [](TArray<TObjectPtr<UStaticMeshComponent>>& Parts)
	{
		for (UStaticMeshComponent* C : Parts)
		{
			if (IsValid(C)) { C->DestroyComponent(); }
		}
		Parts.Reset();
	};
	GroundDecal.Destroy();
	DestroyAll(JetCards);
	DestroyAll(JetFlares);
	JetMIDs.Reset();
	JetShape.Reset();
	JetFlareMID = nullptr;
	JetGroups.Reset();
	DestroyAll(FlameCones);
	DestroyAll(FlameCores);
	DestroyAll(ShockDiamonds);
	DestroyAll(PlasmaHalos);
	PlasmaHaloMID = nullptr;
	DestroyAll(NitroSheaths);
	SheathExhaust.Reset();
	SheathOuterMID = nullptr;
	SheathCoreMID = nullptr;
	if (IsValid(JetRoad)) { JetRoad->DestroyComponent(); }
	JetRoad = nullptr;
	JetRoadMID = nullptr;
	JetSplitFor = -1.f;
	JetSteps = 0;
	if (IsValid(ShockWall)) { ShockWall->DestroyComponent(); }
	ShockWall = nullptr;
	ShockMID = nullptr;
	ShockLife = 0.f;
	ShowWreck(false);
	SetOverlay(nullptr, true);
	DestroyAll(ThrownParts);
	for (FThrown& T : Thrown) { T.Age = -1.f; }
	BodyPart = nullptr;
	WheelParts.Reset();
	IntactMesh = WreckMesh = BumperMesh = nullptr;
	DamageMID = PieceDamageMID = SweepMID = PanelMID = nullptr;
	SweepAge = -1.f;
	GhostRim = WreckSmoke = 0.f;
	bSheathsVisible = false;
	bTrailActive = false;
	NumTrails = 0;
	ScrapeTimer = 0.f;
	if (IsValid(ExhaustLight)) { ExhaustLight->DestroyComponent(); }
	ExhaustLight = nullptr;
	if (IsValid(ReverseLight)) { ReverseLight->DestroyComponent(); }
	ReverseLight = nullptr;
	if (IsValid(HeatShimmer)) { HeatShimmer->DestroyComponent(); }
	HeatShimmer = nullptr;
	DestroyAll(AuxLenses);
	if (IsValid(AuxSpot)) { AuxSpot->DestroyComponent(); }
	AuxSpot = nullptr;
	AuxLensMID = nullptr;
	DiamondMID = nullptr;
	ShimmerMID = nullptr;
	BuiltImport = nullptr;

	if (Camera)
	{
		FPostProcessSettings& PP = Camera->PostProcessSettings;
		if (SpeedPPMID)
		{
			PP.RemoveBlendable(SpeedPPMID); // UE-API-CHECK: FPostProcessSettings::RemoveBlendable
		}
		if (bTouchedPostProcess)
		{
			PP.bOverride_MotionBlurAmount = false;
			PP.bOverride_MotionBlurMax = false;
			PP.bOverride_SceneFringeIntensity = false;
			PP.bOverride_VignetteIntensity = false;
			PP.bOverride_ColorSaturation = false;
			PP.bOverride_SceneColorTint = false;
			PP.bOverride_BloomIntensity = false;
		}
	}
	bTouchedPostProcess = false;
	SpeedPPMID = nullptr;
	Camera = nullptr;
	SpringArm = nullptr;
	BrakeMID = nullptr;
	FlameMID = nullptr;
	FlameCoreMID = nullptr;
	bBuilt = false;
	for (bool& b : bSkidActive) { b = false; }
}

// ---------------------------------------------------------------------------------------------
// Tick
// ---------------------------------------------------------------------------------------------

void UApexVehicleFXComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (Vehicle)
	{
		Vehicle->UpdateStance(DeltaTime);   // tyres and shell on this frame's road, before anything reads the shell transform
	}
	if (!Vehicle || NoCarFX())
	{
		return;
	}
	const FFXTickTimer TickTimer;
	if (Vehicle->IsPlayerCar()) { ApexCarAB::DumpTranslucent(Vehicle); }
	if (ApexCarAB::IsOn() && Vehicle->IsPlayerCar() && GetWorld())
	{
		ApexCarAB::Tick(GetWorld()->GetTimeSeconds());
	}
	if (PerfLogOn() && Vehicle->IsPlayerCar())
	{
		++GFXFrames;
		GFXLogTimer += DeltaTime;
		if (GFXLogTimer >= 10.f && GFXFrames > 0)
		{
			UE_LOG(LogApex, Log, TEXT("ApexFXPerf: car FX game thread %.3f ms/frame (%.1f car FX ticks/frame) over %d frames"),
				FPlatformTime::ToMilliseconds64(GFXCycles) / (double)GFXFrames, (float)GFXTicks / (float)GFXFrames, GFXFrames);
			GFXCycles = 0;
			GFXTicks = 0;
			GFXFrames = 0;
			GFXLogTimer = 0.f;
		}
	}

	// SetupFromSpec runs after BeginPlay (and the garage can re-run it), so (re)build lazily.
	const FApexCarSpec& Spec = Vehicle->GetSpec();
	if (!bBuilt || Vehicle->IsPlayerCar() != bBuiltAsPlayer || Spec.Id != BuiltSpecId || !Spec.BodyExtent.Equals(BuiltExtent, 1.f)
		|| Vehicle->GetCarImport() != BuiltImport)
	{
		Build();
		if (!bBuilt)
		{
			return;
		}
	}
	const FLinearColor Paint = Vehicle->GetPaint();
	if (!Paint.Equals(BuiltPaint))
	{
		if (PanelMID)
		{
			PanelMID->SetVectorParameterValue(ApexConst::ParamColor, Paint);
		}
		BuiltPaint = Paint;
		// Paint variants on imported cars carry their own underglow colour.
		const FLinearColor NewAccent = Vehicle->GetAccentGlow();
		if (!NewAccent.Equals(Accent))
		{
			Accent = NewAccent;
			if (Underglow)
			{
				Underglow->SetLightColor(Accent);
			}
		}
	}

	const float Dt = FMath::Clamp(DeltaTime, 0.0001f, 0.05f);
	Time += Dt;
	GatherFrameState(Dt);

	// ---- decays ----
	Trauma = FMath::Max(0.f, Trauma - TraumaDecayPerSec * Dt);
	ShockFlash = FMath::Max(0.f, ShockFlash - Dt / 0.45f);
	PerfectFlash = FMath::Max(0.f, PerfectFlash - Dt / 0.6f);
	BloomBurst = FMath::Max(0.f, BloomBurst - Dt / 0.7f);
	WreckDesat = FMath::FInterpTo(WreckDesat, F.bWrecked ? 0.6f : 0.f, Dt, F.bWrecked ? 10.f : 1.8f);
	SparkBudget = FMath::Min(SparkBudget + Dt * (bBuiltAsPlayer ? 320.f : 110.f), bBuiltAsPlayer ? 110.f : 45.f);

	// ---- transitions ----
	if (!F.bPreview)
	{
		if (F.bAirborne)
		{
			MaxAirTime = FMath::Max(MaxAirTime, Vehicle->GetAirTime());
		}
		else if (bWasAirborne)
		{
			if (!bJumped) { OnLanded(MaxAirTime); }      // put on the road by a respawn: nothing fell
			MaxAirTime = 0.f;
		}
		if (F.Tier != PrevTier)
		{
			OnNitroTierChanged(PrevTier, F.Tier);
		}
		if (F.bWrecked && !bWasWrecked)
		{
			TriggerWreckFX(); // also fired from OnWrecked; guarded by a cooldown
		}
	}
	if (bWreckShown && bWasWrecked && !F.bWrecked)
	{
		ShowWreck(false); // put back on the road without a respawn event (race restart)
	}
	bWasAirborne = F.bAirborne;
	PrevTier = F.Tier;
	bWasWrecked = F.bWrecked;

	// While other cars pass through us the shell keeps a thin rim of light instead of blinking. Before the lights and the
	// contact shadow are updated: they go out with a hidden car.
	if (F.bGhosted && SweepMID && Vehicle->GetVisualRoot() && !Vehicle->GetVisualRoot()->IsVisible())
	{
		Vehicle->GetVisualRoot()->SetVisibility(true, true);
	}
	UpdateLights(Dt);
	Vehicle->SetNightReflections(bNightCity ? CVarNightReflections.GetValueOnGameThread() : 0.f, !bNightTrackFX ? 1.f : 0.f);
	UpdateGround(Dt);
	if (bJets)
	{
		UpdateJets(Dt);
	}
	else
	{
		UpdateFlames(Dt);
	}
	UpdateExhaustPops(Dt);
	UpdateExhaustLightAndShimmer(Dt);
	UpdateBrakeHeat(Dt);
	UpdateSheaths(Dt);
	if (const int32 Test = bBuiltAsPlayer && !F.bPreview ? CVarFXTest.GetValueOnGameThread() : 0)
	{
		if (Test == 1)
		{
			ScrapeTimer = 0.1f;
			ScrapeStrength = 1.f;
			ScrapeLocal = FVector(-HalfL * 0.7f, HalfW, BottomZ + 20.f);
			ScrapeNormalLocal = FVector::RightVector;
		}
		else if (Test == 2 && ShockLife <= 0.f) { FireShock(1750.f, 0.42f, 1.f, 1.f); }
		else if (Test == 3 && SweepAge < 0.f) { StartSweep(); }
	}
	UpdateShock(Dt);
	UpdateSweep(Dt);
	if (!F.bPreview)
	{
		UpdateThrown(Dt);
		UpdateWreckTrail(Dt);
		UpdateTires(Dt);
		UpdateTrails(Dt);
		UpdateScrape(Dt);
		if (bBuiltAsPlayer)
		{
			UpdateStreaks(Dt);
			UpdateCivilWrecks(Dt);
		}
	}
	if (bBuiltAsPlayer)
	{
		UpdateCamera(Dt);
		UpdatePostProcess(Dt);
	}

	if (bWarmUp && !F.bPreview)
	{
		TickWarmUp();
	}

	// ---- simulate pools ----
	UpdateSmokeView();
	UpdateSparkView();
	const FVector Park = F.Location;
	if (FlamePool)  { FlamePool->Tick(Dt, Park); }
	if (SmokePool)  { SmokePool->Tick(Dt, Park); }
	if (SparkPool)  { SparkPool->Tick(Dt, Park); }
	for (UApexParticlePool* Pool : PanelPools) { if (Pool) { Pool->Tick(Dt, Park); } }
	if (GlassPool)  { GlassPool->Tick(Dt, Park); }
	if (StreakPool) { StreakPool->Tick(Dt, Park); }
	if (SkidPool)
	{
		SkidPool->Tick(Dt, Park);
		// Nothing to multiply, nothing to draw: parked marks do not open the pass.
		if (UInstancedStaticMeshComponent* Marks = SkidPool->GetISM()) { Marks->SetVisibility(SkidPool->GetNumAlive() > 0 && CVarRoadMarks.GetValueOnGameThread() != 0); }
	}
	if (TrailPool)  { TrailPool->Tick(Dt, Park); }
}

void UApexVehicleFXComponent::GatherFrameState(float Dt)
{
	AActor* Owner = GetOwner();
	F.ActorXf = Owner->GetActorTransform();
	bJumped = FVector::DistSquared(F.ActorXf.GetLocation(), LastLocation) > FMath::Square(600.f + 3.f * (float)Owner->GetVelocity().Size() * Dt);
	LastLocation = F.ActorXf.GetLocation();
	const USceneComponent* Shell = Vehicle->GetLeanRoot();
	F.LeanXf = Shell ? Shell->GetRelativeTransform() : FTransform::Identity;
	F.Location = F.ActorXf.GetLocation();
	F.Fwd = F.ActorXf.GetUnitAxis(EAxis::X);
	F.Right = F.ActorXf.GetUnitAxis(EAxis::Y);
	F.Up = F.ActorXf.GetUnitAxis(EAxis::Z);
	F.Velocity = Owner->GetVelocity();
	F.SpeedCms = F.Velocity.Size();
	F.SpeedKmh = Vehicle->GetSpeedKmh();
	F.ForwardKmh = Vehicle->GetForwardSpeedKmh();
	F.SpeedFrac = FMath::Clamp(F.SpeedKmh / FMath::Max(Vehicle->GetTopSpeedKmh(), 50.f), 0.f, 1.4f);
	F.Throttle = FMath::Clamp(FMath::Abs(Vehicle->GetThrottle()), 0.f, 1.f);
	F.Steering = FMath::Clamp(Vehicle->GetSteering(), -1.f, 1.f);
	F.NitroAmount = FMath::Clamp(Vehicle->GetNitroAmount(), 0.f, 1.f);
	F.Tier = Vehicle->GetNitroTier();
	F.bAirborne = Vehicle->IsAirborne();
	F.bWrecked = Vehicle->IsWrecked();
	F.bGhosted = Vehicle->IsGhosted();
	F.bDrifting = Vehicle->IsDrifting();
	F.bBurning = F.Tier != EApexNitroTier::Off && !F.bWrecked;
	{
		// -ApexFXForceNitro: the player's nitro FX stay lit (visual only; for checking the flame / plasma shapes in shots).
		static const bool bForce = FParse::Param(FCommandLine::Get(), TEXT("ApexFXForceNitro"));
		if (((bForce && bBuiltAsPlayer) || CVarForceNitro.GetValueOnGameThread() != 0) && !F.bWrecked)
		{
			F.bBurning = true;
			// -ApexFXForceTiers: step Normal -> Perfect -> Shockwave every 4 s.
			static const bool bTiers = FParse::Param(FCommandLine::Get(), TEXT("ApexFXForceTiers"));
			F.Tier = bTiers ? (EApexNitroTier)(1 + ((int32)(Time / 4.f)) % 3) : (F.Tier == EApexNitroTier::Off ? (EApexNitroTier)FMath::Clamp(CVarForceNitro.GetValueOnGameThread(), 1, 3) : F.Tier);
		}
	}

	// CONTRACT-REQUEST: AApexVehicle::IsPreviewMode() const. Until then a body that does not simulate physics
	// is treated as the menu showroom preview (SetPreviewMode disables physics): lights only, no particles/camera.
	const UBoxComponent* Body = Vehicle->GetBody();
	F.bPreview = Body && !Body->IsSimulatingPhysics();

	// Ground plane for bouncing particles: average wheel contact height while mostly grounded.
	F.GroundZ = -1.0e9f;
	if (!F.bAirborne && Vehicle->GetNumWheelsOnGround() >= 2)
	{
		float Z = 0.f;
		for (int32 i = 0; i < 4; ++i)
		{
			Z += Vehicle->GetWheelContactPoint(i).Z;
		}
		F.GroundZ = Z * 0.25f + 1.f;
	}

	// Distance to the active camera (AI LOD + whether AI one-shots are audible).
	F.ListenerDistance = 0.f;
	F.bNear = true;
	if (!bBuiltAsPlayer)
	{
		APlayerCameraManager* PCM = CachedCameraManager.Get();
		if (!PCM)
		{
			PCM = UGameplayStatics::GetPlayerCameraManager(this, 0);
			CachedCameraManager = PCM;
		}
		F.ListenerDistance = PCM ? FVector::Dist(PCM->GetCameraLocation(), F.Location) : 0.f;
		F.bNear = F.ListenerDistance < AIDetailDistance;
	}
}

// ---------------------------------------------------------------------------------------------
// Lights + flames
// ---------------------------------------------------------------------------------------------

void UApexVehicleFXComponent::UpdateLights(float Dt)
{
	// Brake lights. CONTRACT-REQUEST: AApexVehicle::GetBrake() const (brake input 0..1) for exact brake lights;
	// until then braking is inferred from deceleration, reversing and drifting.
	const float Decel = (PrevForwardKmh - F.ForwardKmh) / Dt; // km/h per second
	PrevForwardKmh = F.ForwardKmh;
	const bool bBraking = !F.bWrecked && (
		(!F.bAirborne && F.ForwardKmh > 5.f && Decel > 28.f && F.Throttle < 0.35f) ||
		(F.ForwardKmh > 3.f && Vehicle->GetBrake() > 0.1f) ||
		F.ForwardKmh < -3.f ||
		F.bDrifting);
	BrakeLevel = FMath::FInterpTo(BrakeLevel, bBraking ? 1.f : 0.f, Dt, bBraking ? 20.f : 6.f);

	// Wreck: lights stutter. (A car just put back on the road has steady lamps: its rim sweep says enough.)
	const float Flicker = !F.bWrecked ? 1.f : (Rand.FRand() < 0.45f ? 0.05f : 0.6f);

	if (BrakeMID)
	{
		const float Glow = FMath::Lerp(TailIdleGlow, TailBrakeGlow, BrakeLevel) * Flicker;
		if (FMath::Abs(Glow - LastBrakeGlow) > 0.5f)
		{
			BrakeMID->SetScalarParameterValue(ApexConst::ParamEmissive, Glow);
			LastBrakeGlow = Glow;
		}
	}
	if (TailLight)
	{
		const float I = FMath::Lerp(TailIdleCandela, TailBrakeCandela, BrakeLevel) * Flicker * (bNightTrackFX ? 1.f : 0.06f);   // by day: a red patch on sunlit road a car length back, unconnected to anything
		if (FMath::Abs(I - LastTailIntensity) > 0.5f)
		{
			TailLight->SetIntensity(I);
			LastTailIntensity = I;
		}
	}
	if (ReverseLight)
	{
		const float I = (!F.bPreview && Vehicle->IsReversing()) ? 40.f * Flicker : 0.f;
		if (FMath::Abs(I - LastReverseI) > 0.5f)
		{
			ReverseLight->SetIntensity(I);
			LastReverseI = I;
		}
	}

	if (Underglow)
	{
		float I = UnderglowCandela * (0.85f + 0.25f * F.NitroAmount);
		if (F.bBurning && !F.bPreview)
		{
			const float Hz = F.Tier == EApexNitroTier::Shockwave ? 9.f : 6.f;
			const float Pulse = 0.5f + 0.5f * FMath::Sin(Time * 2.f * PI * Hz);
			I *= 1.35f + 0.9f * Pulse;
		}
		else if (F.bPreview)
		{
			I *= 0.9f + 0.15f * FMath::Sin(Time * 2.f * PI * 0.5f); // slow showroom breathe
		}
		I *= 1.f + 2.5f * ShockFlash + 1.2f * PerfectFlash;
		I *= Flicker;
		if (FMath::Abs(I - LastUnderglowIntensity) > LastUnderglowIntensity * 0.01f + 0.05f)
		{
			Underglow->SetIntensity(I);
			LastUnderglowIntensity = I;
		}
		if (PerfectFlash > 0.f || ShockFlash > 0.f)
		{
			const FLinearColor C = FMath::Lerp(FMath::Lerp(Accent, GFlamePerfect, PerfectFlash * 0.7f), FLinearColor::White, ShockFlash * 0.5f);
			Underglow->SetLightColor(C);
			bUnderglowTinted = true;
		}
		else if (bUnderglowTinted)
		{
			Underglow->SetLightColor(Accent);
			bUnderglowTinted = false;
		}
	}

	// By day the lamps are only running lights: at full power they burnt two white patches on to the road beside the nose.
	// Dipped beams: full power on a car a few metres ahead burnt its paint flat and drowned its tail lamps. Keep the light that
	// lands on the nearest car in the beam at what it gets from about 36 m.
	if (bNightTrackFX && !F.bPreview && Headlights.Num() > 0 && GetWorld())
	{
		if (Time >= NextDipCheck)
		{
			NextDipCheck = Time + 0.1f;
			HeadDipTarget = 1.f;
			BeamReachTarget = 3400.f;
			auto Consider = [this](const AActor* Other)
			{
				const FVector Rel = Other->GetActorLocation() - F.Location;
				const float Ahead = (float)FVector::DotProduct(Rel, F.Fwd);
				if (Other == Vehicle || Ahead < 250.f || Ahead > 4100.f || FMath::Abs(FVector::DotProduct(Rel, F.Right)) > 260.f + 0.35f * Ahead)
				{
					return;
				}
				HeadDipTarget = FMath::Min(HeadDipTarget, FMath::Clamp(FMath::Square((Ahead - 460.f) / 3600.f), 0.08f, 1.f));
				if (FMath::Abs(FVector::DotProduct(Rel, F.Right)) < 160.f + 0.05f * Ahead)
				{
					BeamReachTarget = FMath::Min(BeamReachTarget, Ahead - 420.f);   // the pool on the road stops at its bumper
				}
			};
			for (TActorIterator<AApexVehicle> It(GetWorld()); It; ++It) { Consider(*It); }
			for (TActorIterator<AApexTrafficCar> It(GetWorld()); It; ++It) { if (It->IsActiveTraffic()) { Consider(*It); } }
		}
		HeadDip = FMath::FInterpTo(HeadDip, HeadDipTarget, Dt, 5.f);
		BeamReach = FMath::FInterpTo(BeamReach, BeamReachTarget, Dt, 8.f);
	}
	BeamFlicker = Flicker;
	const float HeadI = HeadlightCandela * (bBuiltAsPlayer ? 1.f : 1.4f) * Flicker * (bNightTrackFX ? HeadDip : 0.12f);
	if (FMath::Abs(HeadI - LastHeadlightIntensity) > 1.f)
	{
		for (USpotLightComponent* L : Headlights)
		{
			L->SetIntensity(HeadI);
		}
		if (AuxSpot)
		{
			AuxSpot->SetIntensity(HeadI * 0.8f);
		}
		if (AuxLensMID)
		{
			AuxLensMID->SetScalarParameterValue(ApexConst::ParamEmissive, 45.f * Flicker);
		}
		LastHeadlightIntensity = HeadI;
	}
}

void UApexVehicleFXComponent::SetFlameTierColors(UMaterialInstanceDynamic* Outer, UMaterialInstanceDynamic* Core, EApexNitroTier Tier) const
{
	// M_Apex_ExhaustFlame blends Color (core) into OuterColor (edge) itself; the core cone gets a hotter edge.
	const FLinearColor Edge = GetFlameColor(Tier, false);
	const FLinearColor Hot = GetFlameColor(Tier, true);
	if (Outer)
	{
		Outer->SetVectorParameterValue(ApexConst::ParamColor, Hot);
		Outer->SetVectorParameterValue(GParamOuterColor, Edge);
	}
	if (Core)
	{
		Core->SetVectorParameterValue(ApexConst::ParamColor, FLinearColor::White);
		Core->SetVectorParameterValue(GParamOuterColor, FMath::Lerp(Edge, Hot, 0.6f));
	}
}

FLinearColor UApexVehicleFXComponent::GetFlameColor(EApexNitroTier Tier, bool bCore) const
{
	if (bPlasma)
	{
		// Plasma thrusters: the car's cyan running-light colour, pushed toward ion blue (Perfect) and violet
		// (Shockwave), with an almost white-cyan core.
		FLinearColor P = PlasmaTint;
		if (Tier == EApexNitroTier::Perfect) { P = FMath::Lerp(PlasmaTint, FLinearColor(0.3f, 0.42f, 1.f), 0.45f); }
		else if (Tier == EApexNitroTier::Shockwave) { P = FMath::Lerp(PlasmaTint, FLinearColor(0.7f, 0.25f, 1.f), 0.5f); }
		return bCore ? FMath::Lerp(FLinearColor(0.82f, 1.f, 1.f), P, 0.12f) : P;
	}
	// Outer plume: nitro blue -> electric violet-blue (Perfect) -> violet / accent (Shockwave).
	// Core: near-white with a cool tint of the plume.
	FLinearColor C = GFlameNormal;
	if (Tier == EApexNitroTier::Perfect) { C = GFlamePerfect; }
	else if (Tier == EApexNitroTier::Shockwave) { C = FMath::Lerp(GFlameShock, Accent, 0.3f); }
	return bCore ? FMath::Lerp(GFlameCoreHot, C, 0.18f) : C;
}

FVector UApexVehicleFXComponent::ExhaustWorld(int32 Index) const
{
	return F.ActorXf.TransformPosition(F.LeanXf.TransformPosition(ExhaustLocal[FMath::Clamp(Index, 0, FMath::Max(NumExhausts - 1, 0))]));
}

FVector UApexVehicleFXComponent::ExhaustDirWorld(int32 Index) const
{
	return F.ActorXf.TransformVectorNoScale(F.LeanXf.TransformVectorNoScale(ExhaustDirLocal[FMath::Clamp(Index, 0, FMath::Max(NumExhausts - 1, 0))]));
}

void UApexVehicleFXComponent::UpdateGround(float Dt)
{
	if (!GroundDecal.IsValidDecal())
	{
		return;
	}
	FApexCarGroundState S;
	S.Forward = F.Fwd;
	S.bVisible = !(Vehicle->GetVisualRoot() && !Vehicle->GetVisualRoot()->IsVisible());
	const float CentreX = BuiltImport ? 0.5f * (float)(BuiltImport->BoundsMin.X + BuiltImport->BoundsMax.X) : 0.f;
	const FVector Centre = F.Location + F.Fwd * CentreX;

	if (F.bPreview)
	{
		S.GroundPoint = Centre + F.Up * Vehicle->GetGroundLocalZ();
		S.GroundNormal = F.Up;
	}
	else
	{
		// On the road: the plane the tyres stand on. In the air: whatever is straight below.
		FVector P[4], N[4];
		FVector PSum = FVector::ZeroVector, NSum = FVector::ZeroVector;
		int32 Num = 0;
		FVector4f Contact(0.f, 0.f, 0.f, 0.f);
		for (int32 i = 0; i < 4; ++i)
		{
			if (Vehicle->GetTyreGround(i, P[i], N[i]))
			{
				PSum += P[i];
				NSum += N[i];
				Contact[i] = 1.f;
				++Num;
			}
		}
		if (Num >= 2)
		{
			GroundUnderNormal = NSum.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
			const FVector Mean = PSum / (float)Num;
			GroundUnderCar = Centre - GroundUnderNormal * FVector::DotProduct(Centre - Mean, GroundUnderNormal);
			GroundHeight = FMath::FInterpTo(GroundHeight, 0.f, Dt, 25.f);
		}
		else
		{
			FHitResult Hit;
			FCollisionQueryParams Q(SCENE_QUERY_STAT(ApexCarGround), false, GetOwner());
			const FVector Start = Centre;
			if (GetWorld()->LineTraceSingleByChannel(Hit, Start, Start - FVector(0.f, 0.f, 1200.f), ECC_Visibility, Q) && Hit.ImpactNormal.Z > 0.5f)
			{
				GroundUnderCar = Hit.ImpactPoint;
				GroundUnderNormal = Hit.ImpactNormal;
				GroundHeight = FMath::Max(0.f, (float)Hit.Distance + Vehicle->GetGroundLocalZ());
			}
			else
			{
				GroundHeight = 1200.f;
			}
		}
		S.GroundPoint = GroundUnderCar;
		S.GroundNormal = GroundUnderNormal;
		S.HeightCm = GroundHeight;
		S.TyreContact = Contact;
	}

	const float HeightFade = 1.f - SmoothStepF(20.f, 260.f, S.HeightCm);
	float Glow = bNightTrackFX ? GroundGlow * (0.85f + 0.25f * F.NitroAmount) : 0.f;
	if (F.bBurning && !F.bPreview)
	{
		Glow *= 1.3f + 0.4f * FMath::Sin(Time * 2.f * PI * (F.Tier == EApexNitroTier::Shockwave ? 9.f : 6.f));
	}
	Glow *= (1.f + 1.5f * ShockFlash + 0.8f * PerfectFlash) * HeightFade;
	const bool bLightsOut = F.bWrecked;
	S.Glow = PerfectFlash > 0.f || ShockFlash > 0.f ? FMath::Lerp(Accent, GetFlameColor(F.Tier == EApexNitroTier::Off ? EApexNitroTier::Perfect : F.Tier, false), 0.5f) : Accent;
	S.GlowStrength = bLightsOut ? 0.f : FMath::RoundToFloat(Glow * 40.f) / 40.f;
	// The faster the road runs under it, the thinner the lamps' light is spread: at speed only a hint is left.
	const float Spread = FMath::Lerp(1.f, 0.4f, SmoothStepF(60.f, 220.f, F.SpeedKmh));
	S.TailStrength = bLightsOut || F.bPreview ? 0.f : (bNightTrackFX ? 1.f : 0.f) * HeightFade * Spread * FMath::Lerp(GroundTailIdle, GroundTailBrake, BrakeLevel);
	S.BeamStrength = bBuiltAsPlayer && bNightTrackFX && !F.bPreview && !bLightsOut ? BeamFlicker * HeightFade : 0.f;
	S.BeamReach = BeamReach;
	const APlayerCameraManager* PCM = UGameplayStatics::GetPlayerCameraManager(this, 0);
	S.ViewDistance = PCM ? (float)FVector::Dist(PCM->GetCameraLocation(), F.Location) : 800.f;
	GroundDecal.Update(S);
}

void UApexVehicleFXComponent::UpdateJets(float Dt)
{
	// Beyond their draw distance the jets of other cars are not even moved.
	const bool bInRange = !F.bPreview && (bBuiltAsPlayer || F.ListenerDistance < AIDetailDistance * 1.5f);
	const bool bLit = F.bBurning && bInRange;
	JetPop = bLit ? 0.f : FMath::Max(0.f, JetPop - Dt / 0.11f);
	const bool bPop = JetPop > 0.f && bInRange && JetIgnite < 0.3f;
	// Lights in ~0.08 s with a small overshoot from the ring / FOV kick, dies back into the pipe in ~0.15 s.
	JetIgnite = FMath::FInterpConstantTo(JetIgnite, bLit ? 1.f : 0.f, Dt, bLit ? 12.f : 7.f);
	JetKick = bLit && F.Tier != LastJetTier ? 1.f : JetKick * FMath::Exp(-5.f * Dt);
	const float Fire = bPop ? FMath::Min(JetPop * 1.6f, 1.f) : JetIgnite;
	const bool bShow = Fire > 0.01f;
	if (bShow != bJetsVisible)
	{
		for (UStaticMeshComponent* C : JetCards) { if (C) { C->SetVisibility(bShow); } }
		for (UStaticMeshComponent* C : JetFlares) { if (C) { C->SetVisibility(bShow); } }
		bJetsVisible = bShow;
	}
	if (!bShow)
	{
		LastJetTier = EApexNitroTier::Off;
		return;
	}
	const bool bNewLook = bLit ? F.Tier != LastJetTier : (bPop && LastJetTier != EApexNitroTier::Off) || (bPop && JetReach != 70.f);
	if (bNewLook)
	{
		// Normal: a short blue flame. Perfect: half as long again, wider, violet, licking purple. Shockwave: twice Normal, a magenta blast that
		// swells to three times its pipes, reddens and rips itself apart. Lifting off: an orange lick no longer than an arm.
		const bool bPerfect = bLit && F.Tier == EApexNitroTier::Perfect, bShockTier = bLit && F.Tier == EApexNitroTier::Shockwave;
		FLinearColor Edge = bShockTier ? FLinearColor(0.70f, 0.04f, 1.f) : bPerfect ? FLinearColor(0.10f, 0.10f, 1.f) : FLinearColor(0.02f, 0.22f, 1.f);
		FLinearColor Tip = bShockTier ? FLinearColor(1.f, 0.05f, 0.10f) : bPerfect ? FLinearColor(0.60f, 0.02f, 0.70f) : FLinearColor(0.12f, 0.05f, 0.95f);
		FLinearColor Core = bShockTier ? FLinearColor(1.f, 0.90f, 0.98f) : bPerfect ? FLinearColor(0.88f, 0.92f, 1.f) : FLinearColor(0.75f, 0.92f, 1.f);
		if (bPlasma && bLit)
		{
			// The car's own ice blue at the pipe, but the tiers turn as plainly as on the others.
			Edge = FMath::Lerp(PlasmaTint, Edge, bShockTier ? 0.75f : bPerfect ? 0.6f : 0.f);
			Tip = bShockTier || bPerfect ? Tip : FLinearColor(0.02f, 0.16f, 1.f);
		}
		if (!bLit)
		{
			Edge = FLinearColor(1.f, 0.24f, 0.03f);
			Tip = FLinearColor(1.f, 0.07f, 0.01f);
			Core = FLinearColor(1.f, 0.85f, 0.55f);
		}
		for (UMaterialInstanceDynamic* M : JetMIDs)
		{
			if (!M) { continue; }
			M->SetVectorParameterValue(GParamJetCore, Core);
			M->SetVectorParameterValue(GParamJetEdge, Edge);
			M->SetVectorParameterValue(GParamJetTip, Tip);
			M->SetScalarParameterValue(GParamDiamonds, bShockTier ? 4.f : bPerfect ? 3.f : 2.f);
			M->SetScalarParameterValue(GParamDiamondStrength, bShockTier ? 1.3f : bPerfect ? 1.1f : 0.7f);
			M->SetScalarParameterValue(GParamBodyGain, bShockTier ? 1.6f : bPerfect ? 1.2f : 0.9f);
			M->SetScalarParameterValue(GParamCoreGain, !bLit ? 0.8f : bShockTier ? 2.2f : bPerfect ? 1.8f : 1.5f);
			M->SetScalarParameterValue(TEXT("Swell"), bShockTier ? 2.8f : bPerfect ? 2.f : 1.3f);
			M->SetScalarParameterValue(TEXT("Whip"), bShockTier ? 1.5f : bPerfect ? 1.f : 0.6f);
		}
		for (UMaterialInstanceDynamic* M : { JetFlareMID.Get(), JetRoadMID.Get() })
		{
			if (!M) { continue; }
			M->SetVectorParameterValue(GParamJetCore, Core);
			M->SetVectorParameterValue(GParamJetEdge, Edge);
		}
		if (!bLit) { JetReach = 70.f; JetGirth = 1.f; }
		else if (LastJetTier == EApexNitroTier::Off) { JetReach = JetLength(F.Tier); JetGirth = JetWidth(F.Tier); }
		LastJetTier = bLit ? F.Tier : EApexNitroTier::Off;
	}
	if (FMath::Abs(Fire - LastJetIgnite) > 0.02f || (Fire >= 1.f && LastJetIgnite < 1.f))
	{
		for (UMaterialInstanceDynamic* M : JetMIDs) { if (M) { M->SetScalarParameterValue(GParamIgnite, Fire); } }
		if (JetFlareMID) { JetFlareMID->SetScalarParameterValue(GParamIgnite, Fire); }
		LastJetIgnite = Fire;
	}
	if (bLit)
	{
		JetReach = FMath::FInterpTo(JetReach, JetLength(F.Tier), Dt, 9.f);
		JetGirth = FMath::FInterpTo(JetGirth, JetWidth(F.Tier), Dt, 9.f);
	}
	FVector Eye, EyeVel;
	FRotator EyeRot;
	float EyeFov;
	if (!GetLens(Eye, EyeRot, EyeFov, EyeVel)) { Eye = F.Location - F.Fwd * 600.f + F.Up * 200.f; }
	const float SpeedK = 0.75f + 0.3f * FMath::Clamp(F.SpeedFrac, 0.f, 1.2f);
	const float Wind = FMath::Clamp(F.SpeedFrac * 2.f, 0.f, 1.f);
	// Straight line from the mouth to the end of the flame. Side pipes: the slipstream bends it back along the flank (straight out, a pair of
	// them reads as wings). Stacks: it leaves as steeply as the pipe points, clears the wing, and only then is bent level (Bow in the material).
	auto JetDir = [&](const FJetGroup& J)
	{
		const FVector D = F.ActorXf.TransformVectorNoScale(F.LeanXf.TransformVectorNoScale(J.Dir));
		if (J.bSide) { return (D - F.Fwd * (3.6f * Wind)).GetSafeNormal(UE_SMALL_NUMBER, D); }
		if (J.bStack) { return FMath::Lerp(D, F.Up * 0.41f - F.Fwd * 0.91f, Wind).GetSafeNormal(UE_SMALL_NUMBER, D); }
		return D;
	};
	const int32 Steps = bBuiltAsPlayer ? 6 : F.ListenerDistance < 3500.f ? 4 : 3;
	if (Steps != JetSteps)
	{
		JetSteps = Steps;
		for (UMaterialInstanceDynamic* M : JetMIDs) { if (M) { M->SetScalarParameterValue(TEXT("Steps"), (float)Steps); } }
	}
	FVector RoadFrom = FVector::ZeroVector, RoadDir = FVector::ZeroVector;
	float RoadLen = 0.f, Light = 0.f, PipeMinY = MAX_flt, PipeMaxY = -MAX_flt;
	for (int32 k = 0; k < JetGroups.Num() && k < JetCards.Num(); ++k)
	{
		const FJetGroup& J = JetGroups[k];
		const FVector Tip = F.ActorXf.TransformPosition(F.LeanXf.TransformPosition(J.Mouth));
		const FVector Row = F.ActorXf.TransformVectorNoScale(F.LeanXf.TransformVectorNoScale(J.Row));
		const FVector Dir = JetDir(J);
		// Burns unevenly: quick flares, and now and then it gutters to two thirds and catches again. Each pack on its own.
		const float Seed = 3.1f * (float)k;
		const float Gutter = SmoothStepF(0.25f, 0.6f, Noise1D(Time * 7.3f, Seed + 5.f));
		const float Flick = (1.f + 0.17f * Noise1D(Time * 19.f, Seed) + 0.10f * Noise1D(Time * 43.f, Seed + 9.f)) * (1.f - 0.3f * Gutter);
		// A spear when it lights (longer for a moment), then the roar.
		const float Shape = JetReach * FMath::Sqrt(J.Radius / 5.f) * (J.Pipes > 1 ? 1.12f : 1.f) * SpeedK * (0.2f + 0.8f * Fire) * (1.f + 0.3f * JetKick) * (J.bStack ? 0.36f : J.bSide ? 0.68f : 1.f);
		const float Len = Shape * Flick;
		const float Pipe = J.Radius * JetGirth * (1.f + 0.2f * JetKick) * (bPlasma ? 0.9f : 1.f);
		const float Wide = Pipe * JetBox(LastJetTier);
		RoadFrom += Tip;
		RoadDir += Dir;
		RoadLen = FMath::Max(RoadLen, Len);
		PipeMinY = FMath::Min(PipeMinY, (float)J.Mouth.Y - J.HalfSpan);
		PipeMaxY = FMath::Max(PipeMaxY, (float)J.Mouth.Y + J.HalfSpan);
		Light = FMath::Max(Light, Flick);
		if (UStaticMeshComponent* Card = JetCards[k])
		{
			const FVector Across = (Row - Dir * FVector::DotProduct(Row, Dir)).GetSafeNormal(UE_SMALL_NUMBER, F.Right);
			Card->SetWorldTransform(FTransform(FRotationMatrix::MakeFromXY(Dir, Across).ToQuat(), Tip + Dir * (Len * 0.5f - 2.f), FVector(Len * 0.01f, (Wide + 2.f * J.HalfSpan) * 0.01f, Wide * 0.01f)));
			if (UMaterialInstanceDynamic* M = JetMIDs[k])
			{
				// The flicker is in the scale of the box alone; the material hears only of a real change of shape.
				const FVector2f Now(Shape, Pipe);
				FVector2f& Last = JetShape[k];
				if (FMath::Abs(Now.X - Last.X) > 0.02f * Last.X || FMath::Abs(Now.Y - Last.Y) > 0.02f * Last.Y)
				{
					Last = Now;
					M->SetScalarParameterValue(GParamLen, Shape);
					M->SetScalarParameterValue(GParamWide, Wide);
					M->SetScalarParameterValue(GParamPipe, Pipe);
					// The box's Z runs down or up depending on which way the row of pipes was listed.
					const float Up = FVector::DotProduct(FVector::CrossProduct(Dir, Across), F.Up) > 0.f ? 1.f : -1.f;
					if (J.bStack) { M->SetScalarParameterValue(GParamBow, Up * 0.11f * Shape * Wind); }
				}
			}
		}
		if (UStaticMeshComponent* Flare = JetFlares[k])
		{
			const FVector ToEyeTip = (Eye - Tip).GetSafeNormal(UE_SMALL_NUMBER, F.Up);
			const float Dia = J.Radius * 11.f * (0.7f + 0.3f * JetGirth) * Flick;
			Flare->SetWorldTransform(FTransform(FRotationMatrix::MakeFromZY(ToEyeTip, Row).ToQuat(), Tip + Dir * (J.Radius * 0.6f) + ToEyeTip * (J.Radius * 0.8f),
				FVector(Dia * 0.01f, (Dia + 2.f * J.HalfSpan) * 0.01f, 1.f)));
		}
	}
	// The light of the pack on the asphalt under it, gone when the car leaves the ground, and too small to see on a far rival.
	const float Near = (1.f - SmoothStepF(15.f, 140.f, GroundHeight)) * Fire * (bBuiltAsPlayer ? 1.f : 1.f - SmoothStepF(3000.f, 4500.f, F.ListenerDistance));
	if (JetRoad) { JetRoad->SetVisibility(Near > 0.02f); }
	if (JetRoad && JetRoadMID && JetCards.Num() > 0 && Near > 0.02f)
	{
		const FVector N = GroundUnderNormal;
		const FVector Mean = RoadFrom / (float)JetCards.Num();
		const FVector Along = (RoadDir - N * FVector::DotProduct(RoadDir, N)).GetSafeNormal(UE_SMALL_NUMBER, -F.Fwd);
		const float High = (float)FVector::DotProduct(Mean - GroundUnderCar, N);
		const FVector Foot = Mean - N * (High - 1.5f);
		const float RoadHalf = 0.5f * (PipeMaxY - PipeMinY);     // a single pipe lights the road under itself only
		const float Long = RoadLen * 1.25f, Broad = 170.f + 2.f * RoadHalf;
		JetRoad->SetWorldTransform(FTransform(FRotationMatrix::MakeFromXZ(Along, N).ToQuat(), Foot + Along * (Long * 0.5f - 20.f), FVector(Long * 0.01f, Broad * 0.01f, 1.f)));
		JetRoadMID->SetScalarParameterValue(GParamIntensity, 0.36f * JetGirth * Light * (1.f - 0.8f * SmoothStepF(50.f, 100.f, High)));
		JetRoadMID->SetScalarParameterValue(GParamIgnite, Near * Near * Near);     // never ahead of the flame it comes from
		if (RoadHalf != JetSplitFor)
		{
			JetSplitFor = RoadHalf;
			JetRoadMID->SetScalarParameterValue(TEXT("Split"), RoadHalf > 60.f ? 2.f * RoadHalf / Broad : 0.f);      // side pipes: one pool of light under each
		}
	}

	// A few hot flecks torn off the flame.
	if (bLit && bSparkCards && SparkPool && F.bNear && JetGroups.Num() > 0)
	{
		FlameAccum += (bBuiltAsPlayer ? 0.4f : 0.12f) * FlameEmberRate * JetGirth * Dt;
		while (FlameAccum >= 1.f)
		{
			FlameAccum -= 1.f;
			const FJetGroup& J = JetGroups[(FlameExhaustToggle++) % JetGroups.Num()];
			const FVector Dir = JetDir(J);
			EmitSpark(F.ActorXf.TransformPosition(F.LeanXf.TransformPosition(J.Mouth + J.Row * (J.HalfSpan * Rand.FRandRange(-1.f, 1.f)))) + Dir * Rand.FRandRange(60.f, 160.f),
				F.Velocity * 0.95f + Dir * Rand.FRandRange(50.f, 300.f) + Rand.GetUnitVector() * 150.f, Rand.FRandRange(0.08f, 0.17f), Rand.FRandRange(0.6f, 0.9f), 0.35f, 0.6f);
		}
	}
}

void UApexVehicleFXComponent::UpdateFlames(float Dt)
{
	const bool bShow = F.bBurning && !F.bPreview;
	// Plasma jets always carry their confinement rings; combustion flames get shock diamonds in the top tiers.
	const bool bDiamonds = bShow && (bPlasma || F.Tier == EApexNitroTier::Perfect || F.Tier == EApexNitroTier::Shockwave);
	const bool bJustShown = (bShow && !bConesVisible) || (bDiamonds && !bDiamondsVisible);
	if (bShow != bConesVisible)
	{
		for (UStaticMeshComponent* C : FlameCones) { C->SetVisibility(bShow); }
		for (UStaticMeshComponent* C : FlameCores) { C->SetVisibility(bShow); }
		for (UStaticMeshComponent* C : PlasmaHalos) { C->SetVisibility(bShow); }
		bConesVisible = bShow;
	}
	if (bDiamonds != bDiamondsVisible)
	{
		for (UStaticMeshComponent* C : ShockDiamonds) { C->SetVisibility(bDiamonds); }
		bDiamondsVisible = bDiamonds;
	}
	if (!bShow)
	{
		FlameAccum = 0.f;
		return;
	}

	if (F.Tier != LastFlameTier)
	{
		const FLinearColor Outer = GetFlameColor(F.Tier, false);
		if (bFlameAuthored)
		{
			SetFlameTierColors(FlameMID, FlameCoreMID, F.Tier);
			if (PlasmaHaloMID)
			{
				SetFlameTierColors(PlasmaHaloMID, nullptr, F.Tier);
			}
		}
		else
		{
			if (FlameMID) { FlameMID->SetVectorParameterValue(ApexConst::ParamColor, Outer); }
			if (FlameCoreMID) { FlameCoreMID->SetVectorParameterValue(ApexConst::ParamColor, GetFlameColor(F.Tier, true)); }
		}
		if (DiamondMID)
		{
			DiamondMID->SetVectorParameterValue(ApexConst::ParamColor, FMath::Lerp(GFlameCoreHot, Outer, 0.3f));
			DiamondMID->SetScalarParameterValue(ApexConst::ParamEmissive, F.Tier == EApexNitroTier::Shockwave ? 320.f : 220.f);
		}
		if (FlamePool && !bEmissiveAuthored) { FlamePool->SetMaterialColor(Outer); }
		LastFlameTier = F.Tier;
	}

	const float Boost = TierBoost(F.Tier);
	const bool bShock = F.Tier == EApexNitroTier::Shockwave;
	// Far AI cars keep the flame shape they got when it lit (visible, but no per-frame transform updates).
	if (bBuiltAsPlayer || F.bNear || bJustShown)
	{
		const float ThrottleK = 0.75f + 0.25f * F.Throttle;
		const int32 NumCores = FlameCores.Num();
		const int32 NumDiamonds = ShockDiamonds.Num();
		for (int32 e = 0; e < NumExhausts && e < FlameCones.Num(); ++e)
		{
			const float R = ExhaustRadius[e];
			const float SizeK = FMath::Sqrt(R / 5.f);
			const FVector Tip = ExhaustLocal[e];
			const FVector Dir = ExhaustDirLocal[e];
			const FQuat Rot = ExhaustRotLocal[e];
			// Two noise bands per layer: a slow lick and a fast buzz, decorrelated per tip.
			const float Seed = (float)e * 3.7f;
			float FlickO = 0.8f + 0.28f * (0.5f + 0.5f * Noise1D(Time * 9.f, Seed)) + 0.14f * Noise1D(Time * 37.f, Seed + 1.f);
			float FlickC = 0.86f + 0.2f * (0.5f + 0.5f * Noise1D(Time * 13.f, Seed + 2.f)) + 0.1f * Noise1D(Time * 43.f, Seed + 3.f);
			if (bPlasma)
			{
				// A plasma jet hums instead of licking: a third of the flicker, at a higher rate.
				FlickO = 1.f + 0.33f * (FlickO - 1.f) + 0.04f * Noise1D(Time * 71.f, Seed + 7.f);
				FlickC = 1.f + 0.33f * (FlickC - 1.f);
			}

			// Outer violet-blue plume: wide base on the pipe lip, flaring a little with the tier. Plasma: a long,
			// tight column a little wider than the nozzle that stretches out with speed (~1.5 m parked, ~2.3 m flat out).
			const float PlasmaLenK = 1.75f * (1.f + 0.5f * FMath::Clamp(F.SpeedFrac, 0.f, 1.f));
			const float OuterLen = 80.f * SizeK * Boost * ThrottleK * FlickO * (bPlasma ? PlasmaLenK : 1.f);
			const float OuterR = R * (bPlasma ? 1.45f : 1.9f) * (0.92f + 0.14f * FlickO) * (bShock ? 1.25f : 1.f);
			// The pipes are on the leaning / lifted body shell, the flame parts on the actor root: carry the shell
			// transform so the plume stays centred on the tip under squat, dive and roll.
			FlameCones[e]->SetRelativeTransform(FTransform(Rot, Tip + Dir * (OuterLen * 0.5f + 1.f),
				FVector(OuterR * 0.02f, OuterR * 0.02f, OuterLen * 0.01f)) * F.LeanXf);

			// Blue-white core: shorter, pipe-sized, steadier.
			if (e < NumCores)
			{
				const float CoreLen = OuterLen * (bPlasma ? 0.85f : 0.52f) * (FlickC / FMath::Max(FlickO, 0.1f));
				const float CoreR = R * (bPlasma ? 0.7f : 0.85f);
				FlameCores[e]->SetRelativeTransform(FTransform(Rot, Tip + Dir * (CoreLen * 0.5f + 0.5f),
					FVector(CoreR * 0.02f, CoreR * 0.02f, CoreLen * 0.01f)) * F.LeanXf);
			}

			// Plasma nozzle glow: a disc ~3.6x the nozzle radius just behind the lip, breathing with the hum.
			if (e < PlasmaHalos.Num())
			{
				const float Dia = R * 3.6f * Boost * (0.94f + 0.06f * FlickO);
				const float Depth = R * 1.3f;
				PlasmaHalos[e]->SetRelativeTransform(FTransform(Rot, Tip + Dir * (Depth * 0.5f + 1.f),
					FVector(Dia * 0.01f, Dia * 0.01f, Depth * 0.01f)) * F.LeanXf);
			}

			// Shock diamonds: bright mach discs standing in the plume, shrinking downstream, buzzing.
			if (bDiamonds)
			{
				for (int32 k = 0; k < DiamondsPerExhaust; ++k)
				{
					const int32 Index = e * DiamondsPerExhaust + k;
					if (Index >= NumDiamonds)
					{
						break;
					}
					// Plasma: thin, evenly spaced confinement rings that travel down the jet.
					const float Travel = bPlasma ? FMath::Fmod(Time * 2.2f, 1.f) * 0.19f : 0.f;
					const float Frac = (bPlasma ? 0.08f : 0.16f) + 0.19f * (float)k + Travel;
					const float Pulse = 0.75f + 0.35f * (0.5f + 0.5f * Noise1D(Time * 47.f, Seed + 5.f + (float)k));
					const float Dia = bPlasma ? R * (1.45f - 0.14f * (float)k) * (0.9f + 0.1f * Pulse)
						: R * (1.5f - 0.22f * (float)k) * Pulse * (bShock ? 1.2f : 1.f);
					const float Thick = bPlasma ? R * 0.22f : R * 0.6f * Pulse;
					ShockDiamonds[Index]->SetRelativeTransform(FTransform(Rot, Tip + Dir * (OuterLen * Frac),
						FVector(Dia * 0.01f, Dia * 0.01f, Thick * 0.01f)) * F.LeanXf);
				}
			}
		}
	}

	// Embers streaming off the tips (inherit car velocity so they hug the plume, then fall behind).
	if (FlamePool && F.bNear && NumExhausts > 0)
	{
		FlameAccum += (bBuiltAsPlayer ? FlameEmberRate : FlameEmberRate * 0.4f) * Boost * Dt * (bPlasma ? 1.6f : 1.f);
		while (FlameAccum >= 1.f)
		{
			FlameAccum -= 1.f;
			const int32 Ex = (FlameExhaustToggle++) % NumExhausts;
			const FVector Dir = ExhaustDirWorld(Ex);
			const float SizeK = FMath::Sqrt(ExhaustRadius[Ex] / 5.f);
			FApexParticleSpawn S;
			S.Location = ExhaustWorld(Ex) + Dir * 6.f;
			if (bPlasma)
			{
				// Ion sparks: thin streaks shed from the jet that hang back behind the car in a short tail.
				S.Location += Dir * Rand.FRandRange(0.f, 80.f);
				S.Velocity = F.Velocity * 0.8f + Dir * Rand.FRandRange(300.f, 700.f) * Boost + Rand.GetUnitVector() * 45.f;
				S.Life = Rand.FRandRange(0.12f, 0.24f);
				S.Size0 = Rand.FRandRange(4.f, 7.f) * SizeK;
				S.Size1 = 1.5f;
				S.Aspect = 3.f;
				S.StretchPerSpeed = 0.01f;
				S.Color = Rand.FRand() < 0.5f ? GetFlameColor(F.Tier, true) : GetFlameColor(F.Tier, false);
				S.Align = EApexParticleAlign::Velocity;
				S.FadeIn = 0.f;
				S.FadeOut = 0.7f;
				FlamePool->Spawn(S);
				continue;
			}
			S.Velocity = F.Velocity + Dir * Rand.FRandRange(500.f, 900.f) * Boost + Rand.GetUnitVector() * 70.f;
			S.Life = Rand.FRandRange(0.07f, 0.15f);
			S.Size0 = Rand.FRandRange(14.f, 22.f) * Boost * SizeK;
			S.Size1 = 3.f;
			S.Color = Rand.FRand() < 0.3f ? GetFlameColor(F.Tier, true) : GetFlameColor(F.Tier, false);
			S.Align = EApexParticleAlign::Tumble;
			S.Rotation = FQuat(Rand.GetUnitVector(), Rand.FRandRange(0.f, 2.f * PI));
			S.SpinAxis = Rand.GetUnitVector();
			S.SpinDegPerSec = 600.f;
			S.FadeIn = 0.f;
			S.FadeOut = 0.6f;
			FlamePool->Spawn(S);
		}
	}
}

void UApexVehicleFXComponent::UpdateExhaustPops(float Dt)
{
	PopFlash = FMath::Max(0.f, PopFlash - Dt / 0.09f);
	// No unburnt fuel in a plasma thruster: no lift-off pops.
	if (bPlasma || F.bPreview || F.bWrecked || F.bBurning || NumExhausts == 0)
	{
		PopsRemaining = 0;
		return;
	}
	// Lift-off at high revs: a short crackle of pops (unburnt fuel lighting off in the hot pipes).
	const float Rpm = Vehicle->GetEngineRPM01();
	// (A trigger or a stick takes a few frames to let go: from wide open to shut within a third of a second.)
	if (F.Throttle > 0.6f)
	{
		ThrottleHeld = Time;
	}
	if (F.Throttle < 0.25f && Time - ThrottleHeld < 0.35f && Rpm > 0.45f && F.ForwardKmh > 50.f && !F.bAirborne)
	{
		ThrottleHeld = -10.f;
		PopsRemaining = Rand.RandRange(2, bBuiltAsPlayer ? 6 : 3);
		NextPopTime = Time + Rand.FRandRange(0.03f, 0.08f);
	}
	if (F.Throttle > 0.5f)
	{
		PopsRemaining = 0;
	}
	if (PopsRemaining > 0 && Time >= NextPopTime)
	{
		--PopsRemaining;
		NextPopTime = Time + Rand.FRandRange(0.05f, 0.17f);
		if (bBuiltAsPlayer || F.bNear)
		{
			const int32 Ex = Rand.RandRange(0, NumExhausts - 1);
			SpawnExhaustPop(Ex);
			if (NumExhausts > 1 && Rand.FRand() < 0.5f)
			{
				SpawnExhaustPop((Ex + 1 + Rand.RandRange(0, NumExhausts - 2)) % NumExhausts);
			}
		}
	}
}

void UApexVehicleFXComponent::SpawnExhaustPop(int32 Exhaust)
{
	PopFlash = 1.f;
	const FVector Tip = ExhaustWorld(Exhaust);
	const FVector Dir = ExhaustDirWorld(Exhaust);
	const float SizeK = FMath::Sqrt(ExhaustRadius[FMath::Clamp(Exhaust, 0, NumExhausts - 1)] / 5.f);
	if (bSparkCards)
	{
		// A crack of orange fire at the lip: the nitro flame itself, short and dirty, for three or four frames.
		JetPop = Rand.FRandRange(0.7f, 1.f);
		EmitFlash(Tip + Dir * (4.f * SizeK), Rand.FRandRange(26.f, 40.f) * SizeK, 1.f);
	}
	else if (FlamePool)
	{
		// Orange fireball with a blue root.
		const int32 Count = bBuiltAsPlayer ? 6 : 3;
		for (int32 k = 0; k < Count; ++k)
		{
			FApexParticleSpawn S;
			S.Location = Tip + Dir * Rand.FRandRange(2.f, 14.f);
			S.Velocity = F.Velocity + Dir * Rand.FRandRange(250.f, 700.f) + Rand.GetUnitVector() * 120.f;
			S.Life = Rand.FRandRange(0.05f, 0.11f);
			S.Size0 = Rand.FRandRange(12.f, 22.f) * SizeK;
			S.Size1 = Rand.FRandRange(4.f, 8.f);
			S.Color = k == 0 ? GFlameNormal : GPopColor;
			S.Drag = 3.f;
			S.Rotation = FQuat(Rand.GetUnitVector(), Rand.FRandRange(0.f, 2.f * PI));
			S.SpinAxis = Rand.GetUnitVector();
			S.SpinDegPerSec = 500.f;
			S.FadeIn = 0.f;
			S.FadeOut = 0.5f;
			FlamePool->Spawn(S);
		}
	}
	if (SparkPool && SparkBudget >= 1.f)
	{
		const int32 Count = FMath::Min(bBuiltAsPlayer ? Rand.RandRange(4, 9) : 3, FMath::FloorToInt(SparkBudget));
		SparkBudget -= Count;
		for (int32 k = 0; k < Count; ++k)
		{
			EmitSpark(Tip + Dir * 4.f, F.Velocity + (Dir + Rand.GetUnitVector() * 0.35f).GetSafeNormal() * Rand.FRandRange(350.f, 900.f) + F.Up * 90.f,
				Rand.FRandRange(0.15f, 0.35f), Rand.FRandRange(0.6f, 0.85f), 0.3f, 0.7f);
		}
	}
}

void UApexVehicleFXComponent::UpdateExhaustLightAndShimmer(float Dt)
{
	const bool bFlame = F.bBurning && !F.bPreview;
	if (ExhaustLight)
	{
		float I = 0.f;
		FLinearColor C = GPopColor;
		if (bFlame)
		{
			const float Flick = 0.7f + 0.3f * (0.5f + 0.5f * Noise1D(Time * 31.f, 21.f)) + 0.15f * Noise1D(Time * 57.f, 22.f);
			// Side pipes: the flames are out by the sills, and a pool of light between them behind the bumper came from nothing.
			// The jets' own card lights the asphalt under them.
			const bool bSidePipes = NumExhausts > 0 && FMath::Abs(ExhaustLocal[0].Y) > HalfW * 0.75f;
			I = bSidePipes ? 0.f : 24.f * TierBoost(F.Tier) * Flick;
			C = GetFlameColor(F.Tier, false);
		}
		I += 60.f * PopFlash * PopFlash;
		// Up over two or three frames and down a little slower: a flash, not a one-frame flicker of the road.
		const float Goal = I;
		I = FMath::FInterpTo(FMath::Max(LastExhaustLightI, 0.f), Goal, Dt, Goal > LastExhaustLightI ? 32.f : 22.f);
		if (Goal <= 0.f && I < 2.f)
		{
			I = 0.f;   // off: no light pass
		}
		if (FMath::Abs(I - LastExhaustLightI) > 0.5f || (I == 0.f && LastExhaustLightI != 0.f))
		{
			if (I > 0.5f && (bFlame || PopFlash > 0.f))
			{
				ExhaustLight->SetLightColor(C);
			}
			ExhaustLight->SetIntensity(I);
			LastExhaustLightI = I;
		}
	}
	if (HeatShimmer && ShimmerMID)
	{
		// Only while there is heat to see: nitro or a pop. The refraction passes cost 0.1-0.25 ms for as long as the quad is drawn,
		// and a shimmer from revs alone could not be made out in a frame.
		const float Target = F.bPreview || F.bWrecked ? 0.f : FMath::Clamp((bFlame ? 0.75f * TierBoost(F.Tier) : 0.f) + 0.8f * PopFlash, 0.f, 1.f);
		float Strength = FMath::FInterpTo(FMath::Max(LastShimmer, 0.f), Target, Dt, Target > 0.f ? 14.f : 7.f);
		if (Strength < 0.04f)
		{
			Strength = 0.f;
		}
		if (FMath::Abs(Strength - LastShimmer) > 0.02f || (Strength == 0.f && LastShimmer != 0.f))
		{
			ShimmerMID->SetScalarParameterValue(GParamShimmerAmount, Strength);
			HeatShimmer->SetVisibility(Strength > 0.f);
			LastShimmer = Strength;
		}
	}
}

void UApexVehicleFXComponent::UpdateBrakeHeat(float Dt)
{
	if (BuiltImport)
	{
		// Inner pipe glow (M_Apex_Exhaust "HeatGlow"): up fast on nitro and pops, slow cool-down.
		const float PipeTarget = (F.bBurning && !F.bPreview) ? 1.f : PopFlash * 0.6f;
		PipeHeat = FMath::FInterpTo(PipeHeat, PipeTarget, Dt, PipeTarget > PipeHeat ? 8.f : 2.6f);
		Vehicle->SetExhaustHeat(PipeHeat < 0.01f ? 0.f : PipeHeat); // the vehicle skips tiny changes
	}
	if (!BuiltImport)
	{
		return; // placeholder wheels have no disc slot
	}
	// Energy dumped into the discs ~ brake * speed; front axle takes most of it, the handbrake heats the rears.
	const float SpeedK = F.bPreview ? 0.f : FMath::Clamp((F.ForwardKmh - 30.f) / 170.f, 0.f, 1.f);
	const float Work = Vehicle->GetBrake() * SpeedK;
	const float Hand = Vehicle->IsHandbrakeOn() ? SpeedK * 0.5f : 0.f;
	// Exponential cooling, faster in the airflow at speed: ~6 s from white-hot to dark.
	const float Cool = FMath::Clamp((0.16f + 0.18f * FMath::Clamp(F.SpeedKmh / 200.f, 0.f, 1.f)) * Dt, 0.f, 1.f);
	DiscHeat[0] = FMath::Clamp(DiscHeat[0] + Work * 0.9f * Dt - DiscHeat[0] * Cool, 0.f, 1.f);
	DiscHeat[1] = FMath::Clamp(DiscHeat[1] + (Work * 0.55f + Hand) * Dt - DiscHeat[1] * Cool, 0.f, 1.f);
	Vehicle->SetBrakeDiscHeat(DiscHeat[0], DiscHeat[1]); // the vehicle skips sub-1% changes
}

void UApexVehicleFXComponent::SpawnFlameBurst(int32 Count, float SpeedScale)
{
	if (!F.bNear || NumExhausts == 0)
	{
		return;
	}
	if (bSparkCards && SparkPool)
	{
		for (int32 k = 0; k < Count * 2; ++k)
		{
			const int32 Ex = k % NumExhausts;
			EmitSpark(ExhaustWorld(Ex), F.Velocity * 0.95f + ExhaustDirWorld(Ex) * Rand.FRandRange(500.f, 1500.f) * SpeedScale + Rand.GetUnitVector() * 260.f,
				Rand.FRandRange(0.08f, 0.2f), Rand.FRandRange(0.6f, 0.95f), 0.4f, 0.6f);
		}
		return;
	}
	if (!FlamePool)
	{
		return;
	}
	const FLinearColor Color = GetFlameColor(F.Tier == EApexNitroTier::Off ? EApexNitroTier::Normal : F.Tier, false);
	for (int32 k = 0; k < Count; ++k)
	{
		const int32 Ex = k % NumExhausts;
		const FVector Dir = ExhaustDirWorld(Ex);
		FApexParticleSpawn S;
		S.Location = ExhaustWorld(Ex);
		S.Velocity = F.Velocity + Dir * Rand.FRandRange(600.f, 1400.f) * SpeedScale + Rand.GetUnitVector() * 220.f;
		S.Life = Rand.FRandRange(0.12f, 0.26f);
		// Torn licks of flame, not balls: 30-40 cm soft spheres read as white bokeh beside the car.
		S.Size0 = Rand.FRandRange(3.f, 5.5f);
		S.Size1 = 1.f;
		S.Aspect = 9.f;
		S.Align = EApexParticleAlign::Velocity;
		S.Color = (k & 3) == 0 ? GetFlameColor(F.Tier == EApexNitroTier::Off ? EApexNitroTier::Normal : F.Tier, true) : Color;
		S.Drag = 2.f;
		S.FadeIn = 0.f;
		S.FadeOut = 0.5f;
		FlamePool->Spawn(S);
	}
}

// ---------------------------------------------------------------------------------------------
// Tires: smoke + skid marks
// ---------------------------------------------------------------------------------------------

void UApexVehicleFXComponent::UpdateTires(float Dt)
{
	if (F.bAirborne || F.bWrecked)
	{
		for (bool& b : bSkidActive) { b = false; }
		return;
	}

	// How far each tread slides over the road: spin or lock along the car, plus how fast that axle is moving sideways.
	const UApexWheelMotionComponent* Motion = Vehicle->GetWheelMotion();
	const float Side = (float)FVector::DotProduct(F.Velocity, F.Right);
	const float Lod = bBuiltAsPlayer ? 1.f : 0.45f * (1.f - SmoothStepF(3500.f, AIDetailDistance, F.ListenerDistance));
	if (Time >= NextSurfaceCheck)
	{
		NextSurfaceCheck = Time + 0.12f;
		bOffRoad = !bNightTrackFX && Track.IsValid() && F.bNear && Track->IsOffTrack(F.Location);
	}
	const int32 SmokeMode = CVarSmoke.GetValueOnGameThread();
	// The longer the slide, the hotter the tread and the bigger the cloud.
	const bool bSliding = Vehicle->IsWheelSkidding(2) || Vehicle->IsWheelSkidding(3) || (SmokeMode == 2 && bBuiltAsPlayer);
	DriftTime = bSliding ? FMath::Min(DriftTime + Dt, 3.f) : FMath::Max(0.f, DriftTime - 2.f * Dt);
	if (SmokePool && bNightCity && SmokeMode != 0 && F.bNear && F.SpeedKmh > 70.f)
	{
		// Wet city streets: a low mist off the rear tyres and a few drops that catch the lamps. Thicker the faster it goes, never a wall.
		const float Fast = SmoothStepF(70.f, 260.f, F.SpeedKmh);
		SprayAccum += (bBuiltAsPlayer ? 58.f : 26.f) * Fast * Dt;
		while (SprayAccum >= 1.f)
		{
			SprayAccum -= 1.f;
			const int32 W = 2 + (Rand.FRand() < 0.5f ? 1 : 0);
			const FVector P = Vehicle->GetWheelContactPoint(W) - F.Fwd * Rand.FRandRange(12.f, 40.f) + F.Up * Rand.FRandRange(4.f, 14.f) - F.Velocity * (Dt * Rand.FRand());
			const FVector Throw = F.Velocity * Rand.FRandRange(0.70f, 0.90f) + F.Up * Rand.FRandRange(60.f, 260.f) + F.Right * ((W == 2 ? -1.f : 1.f) * Rand.FRandRange(-20.f, 170.f));
			if (bSparkCards && SparkPool && Rand.FRand() < 0.25f)
			{
				EmitSpark(P, Throw + F.Up * 120.f, Rand.FRandRange(0.12f, 0.28f), Rand.FRandRange(0.f, 0.08f), 0.2f, 1.55f);
			}
			else
			{
				SpawnPuff(P, Throw, Rand.FRandRange(0.18f, 0.34f), 16.f, Rand.FRandRange(60.f, 115.f), FLinearColor(0.80f, 0.85f, 0.95f, 0.11f * Fast + 0.03f), -120.f, 2.0f, 0.2f);
			}
		}
	}
	for (int32 i = 0; i < 4; ++i)
	{
		const bool bForced = SmokeMode == 2 && bBuiltAsPlayer && i >= 2;
		if (!Vehicle->IsWheelSkidding(i) && !bForced)
		{
			bSkidActive[i] = false;
			SmokeAccum[i] = 1.f;
			continue;
		}
		const float Spin = Motion && i < Motion->Num() ? Motion->Get(i).Slip : 0.f;
		const float Slide = FMath::Sqrt(Spin * Spin + Side * Side);
		const float Work = bForced ? 1.f : SmoothStepF(200.f, 950.f, Slide);
		const float Intensity = FMath::Clamp(0.35f + 0.65f * Work, 0.f, 1.f);
		const FVector Contact = Vehicle->GetWheelContactPoint(i);

		// --- smoke: one sheet torn off the back of the contact patch. A piece for every stretch of road, spread along this frame's travel, each
		// next to the one before it; it is dragged along by the car, swells, rolls outwards and is left hanging. ---
		if (SmokePool && SmokeMode != 0 && F.bNear && Work > 0.04f && Lod > 0.05f)
		{
			const float Build = 0.40f + 0.60f * FMath::Clamp(DriftTime / 1.1f, 0.f, 1.f);       // a long slide fills the road behind the car
			const float Front = i < 2 ? 0.25f : 1.f;
			const float Long = SmoothStepF(1.f, 2.8f, DriftTime);
			// Never fewer than a standing burn-out needs, never more than the pool can keep alive.
			const float PerSecond = FMath::Clamp(F.SpeedCms / 48.f, 40.f, 80.f);
			SmokeAccum[i] = FMath::Min(SmokeAccum[i] + PerSecond * Front * Lod * FMath::Lerp(0.5f, 1.f, Work) * Dt, 6.f);
			const int32 Pieces = FMath::FloorToInt(SmokeAccum[i]);
			SmokeAccum[i] -= (float)Pieces;
			const FVector Outward = F.Right * (i & 1 ? 1.f : -1.f);
			const float Fast = FMath::Clamp((F.SpeedCms - 800.f) / 3000.f, 0.f, 1.f);
			for (int32 k = 0; k < Pieces; ++k)
			{
				const float Back = Dt * ((float)k + Rand.FRand()) / (float)Pieces;
				// One rear piece in four rolls in under the car: the two tyres leave one sheet, not two trails with a slot between them.
				const float Inward = i >= 2 && Rand.FRand() < 0.27f ? Rand.FRandRange(25.f, 80.f) : 0.f;
				const FVector P = Contact - F.Fwd * Rand.FRandRange(6.f, 30.f) + F.Right * Rand.FRandRange(-9.f, 9.f) - Outward * Inward + F.Up * 12.f;
				const FVector V = F.Velocity * (1.f - Rand.FRandRange(0.10f, 0.26f) - 0.25f * (1.f - Fast)) - F.Fwd * (FMath::Clamp(Spin, -300.f, 900.f) * 0.25f)
					+ Outward * Rand.FRandRange(-20.f, 190.f) + F.Up * Rand.FRandRange(20.f, 90.f + 70.f * Build + 70.f * Long);
				FLinearColor C = bOffRoad ? GDustColor : GSmokeColor;
				C.A = FMath::Lerp(0.18f, 0.68f, Work) * Build * (i < 2 ? 0.6f : 1.f);
				SpawnPuff(P - (F.Velocity - V) * Back, V, Rand.FRandRange(0.50f, 0.95f) * FMath::Lerp(0.8f, 1.f, Work), 52.f,
					Rand.FRandRange(240.f, 390.f) * (0.7f + 0.3f * Build + 0.25f * Long) * FMath::Lerp(0.7f, 1.f, Work) * (i < 2 ? 0.7f : 1.f), C, 30.f, 1.6f, 0.08f, SmokeSheet[i]++ + i * 211);
			}
		}

		// --- skid marks: one flat quad per ~55 cm of travel per wheel ---
		if (SkidPool)
		{
			if (!bSkidActive[i])
			{
				bSkidActive[i] = true;
				SkidLast[i] = Contact;
				continue;
			}
			const FVector Delta = Contact - SkidLast[i];
			const float Len = Delta.Size();
			if (Len > 900.f)
			{
				SkidLast[i] = Contact; // teleport / respawn
				continue;
			}
			if (Len >= 55.f)
			{
				const FVector Dir = Delta / Len;
				const FVector GroundUp = GroundHeight < 200.f ? GroundUnderNormal : F.Up;
				FApexParticleSpawn S;
				S.Location = (Contact + SkidLast[i]) * 0.5f + GroundUp * 2.5f;
				S.Life = bBuiltAsPlayer ? SkidMarkLife : SkidMarkLife * 0.55f;
				S.Size0 = S.Size1 = SkidMarkWidth;
				S.Aspect = Len * 1.07f / SkidMarkWidth;          // the ends fade into each other (RoadMark)
				S.Align = EApexParticleAlign::Fixed;
				S.Rotation = FRotationMatrix::MakeFromXZ(Dir, GroundUp).ToQuat();
				S.Color = FLinearColor(0.01f, 0.01f, 0.012f, 0.80f * FMath::Max(Intensity, 0.4f));
				S.FadeIn = 0.f;
				S.FadeOut = 0.25f;
				SkidPool->Spawn(S);
				SkidLast[i] = Contact;
			}
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Speed streaks (player)
// ---------------------------------------------------------------------------------------------

void UApexVehicleFXComponent::UpdateStreaks(float Dt)
{
	if (!StreakPool || F.bWrecked)
	{
		StreakAccum = 0.f;
		return;
	}
	const float Intensity = FMath::Max(SmoothStepF(0.62f, 1.0f, F.SpeedFrac), 0.9f * FMath::Min(NitroBlend, 1.f));
	if (Intensity < 0.02f || F.SpeedCms < 2500.f)
	{
		StreakAccum = 0.f;
		return;
	}

	// Motes in the air (dust by day, mist in the headlights at night), standing still in the world well to the side of the car:
	// they leave through the edge of the frame and never cross the road ahead.
	StreakAccum += StreakRate * Intensity * (F.bBurning ? 1.5f : 1.f) * Dt;
	const FVector Dir = F.Velocity / F.SpeedCms;
	const FVector Side = FVector::CrossProduct(F.Up, Dir).GetSafeNormal(UE_SMALL_NUMBER, F.Right);
	const FQuat Orient = FQuat::FindBetweenNormals(FVector::ForwardVector, Dir);
	while (StreakAccum >= 1.f)
	{
		StreakAccum -= 1.f;
		const float Out = Rand.FRandRange(430.f, 900.f) * (Rand.FRand() < 0.5f ? -1.f : 1.f);
		FApexParticleSpawn S;
		S.Location = F.Location + Dir * (Rand.FRandRange(500.f, 1500.f) + F.SpeedCms * 0.1f) + Side * Out + F.Up * Rand.FRandRange(-10.f, 330.f);
		S.Life = Rand.FRandRange(0.25f, 0.4f);
		S.Size0 = S.Size1 = Rand.FRandRange(1.6f, 3.2f);
		S.Aspect = F.SpeedCms * Rand.FRandRange(0.008f, 0.018f) / S.Size0;    // the length one short exposure draws
		S.Align = EApexParticleAlign::Fixed;
		S.Rotation = Orient;
		S.Color = bNightTrackFX ? FLinearColor(0.75f, 0.85f, 1.f) : FLinearColor(1.f, 0.88f, 0.7f);
		S.Color.A = Rand.FRandRange(0.05f, 0.2f) * Intensity;
		S.FadeIn = 0.3f;
		S.FadeOut = 0.5f;
		StreakPool->Spawn(S);
	}
}

void UApexVehicleFXComponent::SetupSmokeLight(UMaterialInstanceDynamic* MID)
{
	if (!MID || !GetWorld())
	{
		return;
	}
	// Night: street lamps overhead and the city's glow. Day: the sun and the sky, as the scene has them.
	SmokeKeyDir = FVector(0.25f, 0.1f, 0.96f).GetSafeNormal();
	FLinearColor Key(0.30f, 0.29f, 0.30f), Ambient(0.085f, 0.09f, 0.115f);
	if (!bNightTrackFX)
	{
		float Best = 0.f;
		FLinearColor SunColor = FLinearColor::White;
		for (TObjectIterator<UDirectionalLightComponent> It; It; ++It)
		{
			if (It->GetWorld() == GetWorld() && It->IsRegistered() && It->IsVisible() && It->Intensity > Best)
			{
				Best = It->Intensity;
				SmokeKeyDir = -It->GetForwardVector();
				SunColor = FLinearColor(It->LightColor);
			}
		}
		// What a pale matt surface would send back under this sun, and under the open sky beside it.
		const float White = FMath::Max(Best, 1.f) / PI;
		// (Smoke is white: a low sun warms it, it does not turn it to sand.)
		const float SunLum = SunColor.GetLuminance();
		Key = FMath::Lerp(SunColor, FLinearColor(SunLum, SunLum, SunLum), 0.72f) * (0.44f * White);
		Ambient = FLinearColor(0.115f, 0.125f, 0.155f) * White;
	}
	MID->SetVectorParameterValue(GParamKeyColor, Key);
	MID->SetVectorParameterValue(GParamAmbientColor, Ambient);
}

bool UApexVehicleFXComponent::GetLens(FVector& OutEye, FRotator& OutRot, float& OutFov, FVector& OutVel)
{
	APlayerCameraManager* PCM = CachedCameraManager.Get();
	if (!PCM)
	{
		PCM = UGameplayStatics::GetPlayerCameraManager(this, 0);
		CachedCameraManager = PCM;
	}
	if (!PCM)
	{
		return false;
	}
	OutEye = PCM->GetCameraLocation();
	OutRot = PCM->GetCameraRotation();
	OutFov = PCM->GetFOVAngle();
	OutVel = FVector::ZeroVector;
	if (const AActor* Watched = PCM->GetViewTarget())
	{
		OutVel = Watched->GetVelocity();
		// The manager still holds the picture before this one. On the frame a car is put back on the road that lens is hundreds of metres
		// off, and sparks sized for that distance were drawn as sheets of light as big as the car.
		const AApexVehicle* Car = Cast<AApexVehicle>(Watched);
		const UCameraComponent* Cam = Car ? Car->GetCamera() : nullptr;
		if (Cam && FVector::DistSquared(OutEye, Watched->GetActorLocation()) > FMath::Square(4000.f))
		{
			OutEye = Cam->GetComponentLocation();
			OutRot = Cam->GetComponentRotation();
		}
	}
	return true;
}

void UApexVehicleFXComponent::SampleStreetLight(float Dt)
{
	if (Time >= NextStreetSample)
	{
		NextStreetSample = Time + 0.1f;
		if (StreetLights.Num() == 0)
		{
			if (TActorIterator<AApexWorldLife> Life(GetWorld()); Life)
			{
				TInlineComponentArray<UPointLightComponent*> Found(*Life);
				for (UPointLightComponent* L : Found) { StreetLights.Add(L); }
			}
		}
		// What the lamps near the car put on something pale half a metre over the road.
		const FVector At = F.Location - F.Fwd * 150.f;
		FVector Dir = FVector(0.1f, 0.05f, 0.6f);
		FLinearColor Sum(0.34f, 0.34f, 0.37f);
		for (const TWeakObjectPtr<UPointLightComponent>& W : StreetLights)
		{
			const UPointLightComponent* L = W.Get();
			if (!L || !L->IsVisible() || L->Intensity <= 0.f) { continue; }
			const FVector To = L->GetComponentLocation() - At;
			const float D2 = (float)To.SizeSquared(), R2 = FMath::Square(L->AttenuationRadius);
			if (D2 >= R2) { continue; }
			const float E = L->Intensity * 1.0e4f / FMath::Max(D2, 9.0e4f) * FMath::Square(1.f - FMath::Square(D2 / R2)) * 0.22f;
			Sum += L->GetLightColor() * E;
			Dir += To.GetSafeNormal() * E;
		}
		// Bright under a lamp, never a lantern itself; a coloured sign tints it and does not dye it.
		const float Lum = Sum.GetLuminance();
		Sum = FMath::Lerp(Sum, FLinearColor(Lum, Lum, Lum), 0.45f) * (FMath::Min(Lum, 0.85f) / FMath::Max(Lum, 0.01f));
		Sum.A = 0.f;
		StreetKeyGoal = Sum;
		StreetDirGoal = Dir.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
	}
	const float K = 1.f - FMath::Exp(-14.f * Dt);
	StreetKey = FMath::Lerp(StreetKey, StreetKeyGoal, K);
	StreetDir = FMath::Lerp(StreetDir, StreetDirGoal, K).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
}

void UApexVehicleFXComponent::UpdateSmokeView()
{
	FVector Eye, EyeVel;
	FRotator EyeRot;
	float EyeFov;
	if (!SmokePool || SmokePool->GetNumAlive() == 0 || !GetLens(Eye, EyeRot, EyeFov, EyeVel))
	{
		return;
	}
	const FRotationMatrix View(EyeRot);
	SmokePool->SetView(Eye, View.GetUnitAxis(EAxis::Z));
	UMaterialInstanceDynamic* MID = SmokePool->GetMID();
	if (!MID)
	{
		return;
	}
	if (!bSmokeLit)
	{
		SetupSmokeLight(MID);
		bSmokeLit = true;
	}
	if (bNightCity && (bBuiltAsPlayer || F.ListenerDistance < 4000.f))
	{
		SampleStreetLight(GetWorld()->GetDeltaSeconds());
		SmokeKeyDir = StreetDir;
		MID->SetVectorParameterValue(GParamKeyColor, StreetKey);
	}
	MID->SetVectorParameterValue(GParamKeyView, FLinearColor((float)FVector::DotProduct(SmokeKeyDir, View.GetUnitAxis(EAxis::Y)),
		(float)FVector::DotProduct(SmokeKeyDir, View.GetUnitAxis(EAxis::Z)), -(float)FVector::DotProduct(SmokeKeyDir, View.GetUnitAxis(EAxis::X)), 0.f));
	// The tail lamps glow in the smoke that rolls past them, the nitro flame far more.
	const FVector Lamp = F.Location - F.Fwd * (HalfL + 12.f) + F.Up * (BottomZ + HalfH * 0.8f);
	FLinearColor Glow = F.bWrecked ? FLinearColor::Black : GTailColor * (bNightTrackFX ? 0.20f + 0.45f * BrakeLevel : 0.1f + 0.35f * BrakeLevel);
	if (F.bBurning) { Glow += GetFlameColor(F.Tier, false) * (JetIgnite * (bNightTrackFX ? 0.9f : 3.f)); }
	Glow.A = 0.f;
	MID->SetVectorParameterValue(GParamLampPos, FLinearColor((float)Lamp.X, (float)Lamp.Y, (float)Lamp.Z, 0.f));
	MID->SetVectorParameterValue(GParamLampColor, Glow);
}

void UApexVehicleFXComponent::UpdateSparkView()
{
	FVector Eye, EyeVel;
	FRotator EyeRot;
	float EyeFov;
	bool bPanels = TrailPool && TrailPool->GetNumAlive() > 0;
	for (const UApexParticlePool* Pool : PanelPools) { bPanels |= Pool && Pool->GetNumAlive() > 0; }
	if (bPanels && GetLens(Eye, EyeRot, EyeFov, EyeVel))
	{
		if (TrailPool) { TrailPool->SetView(Eye, FRotationMatrix(EyeRot).GetUnitAxis(EAxis::Z)); }
		for (UApexParticlePool* Pool : PanelPools) { if (Pool) { Pool->SetView(Eye, FRotationMatrix(EyeRot).GetUnitAxis(EAxis::Z)); } }
	}
	if (SparkPool && SparkPool->GetNumAlive() > 0 && GetLens(Eye, EyeRot, EyeFov, EyeVel))
	{
		SparkPool->SetView(Eye, FRotationMatrix(EyeRot).GetUnitAxis(EAxis::Z));
		// Lines of the 1040-line picture (16:10) per unit of slope.
		SparkPool->SetLens(EyeVel, 520.f * 1.6f / FMath::Tan(FMath::DegreesToRadians(EyeFov * 0.5f)));
	}
}

FLinearColor UApexVehicleFXComponent::DustTint(const FVector& At) const
{
	if (bNightTrackFX)
	{
		return FLinearColor(0.72f, 0.75f, 0.82f);      // spray off a wet street
	}
	return Track.IsValid() && Track->IsOffTrack(At) ? GDustColor : FLinearColor(0.74f, 0.71f, 0.67f);
}

void UApexVehicleFXComponent::SpawnPuff(const FVector& Loc, const FVector& Vel, float Life, float Size0, float Size1, const FLinearColor& Color, float Rise, float Drag, float FadeIn, int32 Sheet)
{
	if (!SmokePool)
	{
		return;
	}
	FApexParticleSpawn S;
	S.Location = Loc;
	S.Velocity = Vel;
	S.Life = Life;
	S.Size0 = Size0;
	S.Size1 = Size1;
	S.Color = Color;
	S.GravityZ = Rise;
	S.Drag = Drag;
	S.GroundZ = F.GroundZ > -1.0e8f ? F.GroundZ + 6.f : -1.0e9f;
	S.Align = EApexParticleAlign::Camera;
	// Pieces of a sheet lie nearly the same way round, or their billows would not run on from one to the next.
	S.RollRad = Sheet >= 0 ? Rand.FRandRange(-0.5f, 0.5f) : Rand.FRandRange(0.f, 2.f * PI);
	S.SpinDegPerSec = Rand.FRandRange(-24.f, 24.f);
	S.Variant = (Sheet >= 0 ? Sheet : (SmokeVariant += 7)) & 1023;
	S.FadeIn = FadeIn;
	S.FadeOut = 0.6f;
	SmokePool->Spawn(S);
}

void UApexVehicleFXComponent::WarmUpEffects(bool bOn)
{
	if (bOn == bWarmUp)
	{
		return;
	}
	bWarmUp = bOn;
	if (bOn || !bBuilt)
	{
		return;
	}
	for (UApexParticlePool* Pool : { FlamePool.Get(), SmokePool.Get(), SparkPool.Get(), GlassPool.Get(), StreakPool.Get(), SkidPool.Get(), TrailPool.Get(), PanelPools.Num() > 0 ? PanelPools[0].Get() : nullptr })
	{
		if (Pool) { Pool->Clear(); }
	}
	for (UStaticMeshComponent* C : JetCards) { if (C) { C->SetVisibility(false); } }
	for (UStaticMeshComponent* C : JetFlares) { if (C) { C->SetVisibility(false); } }
	if (JetRoad) { JetRoad->SetVisibility(false); }
	if (ShockWall) { ShockWall->SetVisibility(false); }
	SetOverlay(nullptr, true);
	if (DamageMID) { DamageMID->SetScalarParameterValue(GParamAmount, 1.f); }
	if (HeatShimmer)
	{
		if (HeatShimmer->IsVisible()) { HeatShimmer->SetRelativeTransform(ShimmerHome); }
		HeatShimmer->SetVisibility(false);
	}
	bJetsVisible = false;
	LastJetIgnite = -1.f;
	LastShimmer = -1.f;
}

void UApexVehicleFXComponent::TickWarmUp()
{
	// One of everything, above the roof where the occlusion test lets it through, with nothing in it to see.
	const FVector P = F.Location + F.Up * (HalfH + 60.f);
	for (UApexParticlePool* Pool : { FlamePool.Get(), SmokePool.Get(), SparkPool.Get(), GlassPool.Get(), StreakPool.Get(), SkidPool.Get(), TrailPool.Get(), PanelPools.Num() > 0 ? PanelPools[0].Get() : nullptr })
	{
		if (!Pool || Pool->GetNumAlive() > 0)
		{
			continue;
		}
		FApexParticleSpawn S;
		S.Location = P;
		S.Life = 0.5f;
		S.Size0 = S.Size1 = Pool == GlassPool || PanelPools.Contains(Pool) ? 0.05f : 4.f;    // debris is opaque: too small to cover a pixel
		S.Color = FLinearColor(0.f, 0.f, 0.f, 0.0001f);
		S.Align = Pool == SmokePool ? EApexParticleAlign::Camera : EApexParticleAlign::Fixed;
		S.FadeIn = S.FadeOut = 0.f;
		Pool->Spawn(S);
	}
	auto Show = [&P](UStaticMeshComponent* C, bool bPlace)
	{
		if (C && !C->IsVisible())
		{
			if (bPlace) { C->SetWorldTransform(FTransform(FQuat::Identity, P, FVector(0.1f))); }
			C->SetVisibility(true);
		}
	};
	for (UMaterialInstanceDynamic* M : JetMIDs) { if (M) { M->SetScalarParameterValue(GParamIgnite, 0.f); } }
	if (JetFlareMID) { JetFlareMID->SetScalarParameterValue(GParamIgnite, 0.f); }
	for (UStaticMeshComponent* C : JetCards) { Show(C, true); }
	for (UStaticMeshComponent* C : JetFlares) { Show(C, true); }
	if (JetRoadMID) { JetRoadMID->SetScalarParameterValue(GParamIgnite, 0.f); }
	Show(JetRoad, true);
	if (ShockMID) { ShockMID->SetScalarParameterValue(GParamAmount, 0.f); ShockMID->SetScalarParameterValue(GParamDusty, 0.f); }
	Show(ShockWall, true);
	if (BodyPart && DamageMID && SweepMID && !BodyPart->GetOverlayMaterial())
	{
		// The scraped-paint overlay on the body, the respawn sweep on the wheels: both at nothing.
		DamageMID->SetScalarParameterValue(GParamAmount, 0.f);
		SweepMID->SetScalarParameterValue(GParamProgress, 1.f);
		SweepMID->SetScalarParameterValue(GParamGhost, 0.f);
		SetOverlay(DamageMID, false);
		for (UStaticMeshComponent* C : WheelParts) { if (C) { C->SetOverlayMaterial(SweepMID); } }
	}
	if (HeatShimmer && ShimmerMID)
	{
		ShimmerMID->SetScalarParameterValue(GParamShimmerAmount, 0.f);
		// The distortion pass builds its pipeline only for a quad that is really drawn: up with the rest, back behind the pipes after.
		if (!HeatShimmer->IsVisible()) { ShimmerHome = HeatShimmer->GetRelativeTransform(); }
		Show(HeatShimmer, true);
	}
}

// ---------------------------------------------------------------------------------------------
// Camera + post-process (player)
// ---------------------------------------------------------------------------------------------

void UApexVehicleFXComponent::UpdateCamera(float Dt)
{
	if (!Camera)
	{
		return;
	}

	// Nitro intensity, eased in fast and out slow.
	float NitroTarget = 0.f;
	if (F.bBurning && !F.bPreview)
	{
		NitroTarget = F.Tier == EApexNitroTier::Shockwave ? 1.6f : (F.Tier == EApexNitroTier::Perfect ? 1.25f : 1.f);
	}
	NitroBlend = FMath::FInterpTo(NitroBlend, NitroTarget, Dt, NitroTarget > NitroBlend ? 7.f : 2.5f);

	// ---- FOV: whatever the vehicle set is the base (90 by default); we add speed + nitro + punches ----
	if (!bHaveFovBase || !FMath::IsNearlyEqual(Camera->FieldOfView, LastWrittenFov, 0.01f))
	{
		FovBase = Camera->FieldOfView;
		bHaveFovBase = true;
	}
	// Arm length drives how strong the translational effects may be: the hood cam (arm 0) sits inside the car,
	// so full-size kicks would push it into the body, and the wide FOV fisheyes hardest there.
	const float ArmLength = SpringArm ? SpringArm->TargetArmLength : 0.f;
	const float KickScale = FMath::GetMappedRangeValueClamped(FVector2D(0.f, 300.f), FVector2D(0.15f, 1.f), ArmLength);
	const float FovArmScale = FMath::GetMappedRangeValueClamped(FVector2D(0.f, 300.f), FVector2D(0.6f, 1.f), ArmLength);

	// 90 -> 108 with speed, then a tiered nitro kick: +10 Normal, +14 Perfect, +18 Shockwave. NitroBlend eases to
	// 1 / 1.25 / 1.6 per tier, so the kick follows it piecewise and every tier change is a visible widening.
	const float Nb = FMath::Max(NitroBlend, 0.f);
	float NitroKick = NitroFovKick * FMath::Min(Nb, 1.f);
	if (Nb > 1.f)
	{
		NitroKick = Nb <= 1.25f
			? FMath::Lerp(NitroFovKick, NitroFovKickPerfect, (Nb - 1.f) / 0.25f)
			: FMath::Lerp(NitroFovKickPerfect, NitroFovKickShockwave, FMath::Min((Nb - 1.25f) / 0.35f, 1.f));
	}
	const float TargetAdd = F.bPreview ? 0.f
		: (SpeedFovAdd * SmoothStepF(0.08f, 1.05f, F.SpeedFrac) + NitroKick) * FovArmScale;
	FovAdd = FMath::FInterpTo(FovAdd, TargetAdd, Dt, TargetAdd > FovAdd ? 4.5f : 2.2f);
	FovPunchVel += (-FovPunch * GPunchStiffness - FovPunchVel * GPunchDamping) * Dt;
	FovPunch += FovPunchVel * Dt;
	// +6 headroom so transient punches (takedowns, near misses) still read at top speed on nitro instead of
	// being clipped flat against the cap.
	const float MaxFov = FMath::Max(50.f, FMath::Min(FovBase + SpeedFovAdd + FMath::Max(NitroFovKick, NitroFovKickShockwave) + 6.f, 130.f));
	const float NewFov = FMath::Clamp(FovBase + FovAdd + FovPunch, 50.f, MaxFov);
	Camera->SetFieldOfView(NewFov);
	LastWrittenFov = Camera->FieldOfView;

	// ---- spring kick (landing thump, takedown punch) ----
	KickVel += (-KickOffset * GKickStiffness - KickVel * GKickDamping) * Dt;
	KickOffset += KickVel * Dt;
	KickOffset = KickOffset.GetClampedToMaxSize(70.f);

	// ---- noise shake in arm-socket space (X toward the car, Y right, Z up) ----
	const float SpeedSq = FMath::Square(FMath::Min(F.SpeedFrac, 1.2f));
	const float Rumble = F.bPreview ? 0.f : SpeedRumbleCm * SpeedSq * (F.bAirborne ? 0.25f : 1.f);
	const float NitroAmp = NitroShakeCm * FMath::Min(NitroBlend, 1.6f);
	const float T2 = Trauma * Trauma;
	const float TraumaAmp = TraumaShakeCm * T2;
	// Speed and nitro sway at 7-10 Hz (faster than that a pixel of shake per frame reads as a stutter), only hits rattle: a 25-30 Hz buzz moves the car several pixels a frame relative to the lens, and
	// per-object motion blur then smears the car itself. The high-speed feel comes from the seam thumps below
	// (slow springs) and the FOV / tunnel / streaks instead.
	FVector Shake;
	Shake.X = TraumaAmp * 0.5f * Noise1D(Time * 11.f, 6.f);
	Shake.Y = Rumble * Noise1D(Time * 7.f, 0.f) + NitroAmp * Noise1D(Time * 9.f, 1.f) + TraumaAmp * Noise1D(Time * 15.f, 2.f);
	Shake.Z = Rumble * Noise1D(Time * 8.f, 3.f) + NitroAmp * Noise1D(Time * 10.f, 4.f) + TraumaAmp * Noise1D(Time * 17.f, 5.f);

	// Road-seam thumps near top speed (and on nitro): a small downward spring kick every 0.25-0.7 s, more often
	// the faster we go. The kick spring is ~2 Hz, so it reads as the chassis hitting expansion joints, not jitter.
	const float SeamK = F.bPreview || F.bAirborne || F.bWrecked ? 0.f : FMath::Max(SmoothStepF(0.78f, 1.05f, F.SpeedFrac), 0.6f * FMath::Min(NitroBlend, 1.f));
	if (SeamK > 0.01f && Time >= NextSeamThump)
	{
		KickVel.Z -= SeamThumpImpulse * SeamK * Rand.FRandRange(0.6f, 1.2f);
		KickVel.Y += SeamThumpImpulse * 0.35f * SeamK * Rand.FRandRange(-1.f, 1.f);
		NextSeamThump = Time + FMath::Lerp(0.7f, 0.25f, SeamK) * Rand.FRandRange(0.7f, 1.3f);
	}

	// Nitro "pull-in": move the camera along the arm toward the car (same as a shorter arm, without fighting
	// whatever arm length the vehicle's camera mode sets).
	// Dolly: a wider view shrinks the car, so half of what the lens gives away is taken back by moving in.
	const float Widened = FMath::Max(0.f, 1.f - FMath::Tan(FMath::DegreesToRadians(FovBase * 0.5f)) / FMath::Tan(FMath::DegreesToRadians((FovBase + FMath::Max(FovAdd, 0.f)) * 0.5f)));
	const float PullIn = ArmLength * (FovDolly * Widened + NitroPullInFraction * FMath::Min(NitroBlend, 1.f) + 0.05f * ShockFlash);

	// Lean into the corner at speed, and further with the slide angle in a drift.
	const float Slide01 = FMath::Clamp(Vehicle->GetDriftAngle() / 30.f, 0.f, 1.f);
	const float LeanTarget = F.bAirborne || F.bPreview || F.bWrecked ? 0.f
		: F.bDrifting ? Vehicle->GetDriftDirection() * DriftLeanDeg * Slide01
		: F.Steering * SteerLeanDeg * FMath::Min(F.SpeedFrac, 1.f);
	SteerLean = FMath::FInterpTo(SteerLean, LeanTarget, Dt, 2.6f);

	FVector ScaledKick = (Shake + KickOffset) * KickScale;
	if (ArmLength < 1.f)
	{
		ScaledKick.X = FMath::Max(ScaledKick.X, 0.f); // never back into the cabin
		ScaledKick.Z = FMath::Max(ScaledKick.Z, -8.f); // nor down through the hood
	}
	const FVector LocOffset = ScaledKick + FVector(PullIn, 0.f, 0.f);
	const FRotator RotOffset(
		1.5f * T2 * Noise1D(Time * 12.f, 9.f) + 0.2f * FMath::Min(NitroBlend, 1.6f) * Noise1D(Time * 9.f, 10.f),
		0.f,
		TraumaRollDeg * T2 * Noise1D(Time * 11.f, 7.f) + 0.4f * FMath::Min(NitroBlend, 1.6f) * Noise1D(Time * 7.f, 8.f) + SteerLean);

	// Apply as a delta on top of the camera's own relative transform (re-based if the vehicle changes it).
	const FVector CurLoc = Camera->GetRelativeLocation();
	const FRotator CurRot = Camera->GetRelativeRotation();
	if (!bHaveCamBase || !CurLoc.Equals(LastCamLoc, 0.05f) || !CurRot.Equals(LastCamRot, 0.05f))
	{
		CamBaseLoc = CurLoc;
		CamBaseRot = CurRot;
		bHaveCamBase = true;
	}
	Camera->SetRelativeLocationAndRotation(CamBaseLoc + LocOffset, CamBaseRot + RotOffset);
	LastCamLoc = Camera->GetRelativeLocation();
	LastCamRot = Camera->GetRelativeRotation();
}

void UApexVehicleFXComponent::UpdatePostProcess(float Dt)
{
	if (!Camera)
	{
		return;
	}
	FPostProcessSettings& PP = Camera->PostProcessSettings;
	bTouchedPostProcess = true;

	const float N01 = FMath::Clamp(NitroBlend, 0.f, 1.f);

	// The lens stays clean at any speed (ApexSpeedLook.h): no velocity motion blur unless the player asks for it, no
	// full-frame colour split, blur in the outer edge only.
	FApexSpeedLookInput In;
	In.SpeedFrac = F.SpeedFrac;
	In.Nitro = N01;
	In.ShockFlash = ShockFlash;
	In.PerfectFlash = PerfectFlash;
	In.WreckDesat = WreckDesat;
	In.CamJolt = FMath::Abs(FovPunchVel) / 80.f + (float)KickVel.Size() / 400.f;
	In.MotionBlur = ApexVideo::MotionBlur();
	const FApexSpeedLook Look = ApexSpeedLook::Compute(In);

	PP.bOverride_MotionBlurAmount = true;
	PP.MotionBlurAmount = Look.MotionBlurAmount;
	PP.bOverride_MotionBlurMax = true;
	PP.MotionBlurMax = Look.MotionBlurMax;
	PP.bOverride_SceneFringeIntensity = true;
	PP.SceneFringeIntensity = Look.SceneFringe;
	PP.bOverride_VignetteIntensity = true;
	PP.VignetteIntensity = Look.Vignette;

	const float Sat = FMath::Max(1.f + 0.15f * N01 - WreckDesat, 0.f);
	PP.bOverride_ColorSaturation = true;
	PP.ColorSaturation = FVector4(Sat, Sat, Sat, 1.f);

	// Perfect: cool flash. Shockwave: hot-white flash.
	const FLinearColor Cool(0.82f, 0.95f, 1.25f);
	const FLinearColor Hot(1.25f, 1.05f, 1.2f);
	FLinearColor Tint = FMath::Lerp(FLinearColor::White, Cool, PerfectFlash * 0.35f);
	Tint = FMath::Lerp(Tint, Hot, ShockFlash * 0.4f);
	PP.bOverride_SceneColorTint = true;
	PP.SceneColorTint = Tint;

	if (BloomBurst > 0.01f)
	{
		PP.bOverride_BloomIntensity = true;
		// The burst is a glint on the lights, not a fogged lens (6x bloom hid the road for half a second).
		PP.BloomIntensity = 0.6f * BloomBaseline + 0.2f * BloomBurstAdd * BloomBurst * BloomBurst;
	}
	else
	{
		PP.bOverride_BloomIntensity = false; // hand bloom back to the environment's volume
	}

	if (SpeedPPMID)
	{
		if (FMath::Abs(Look.SpeedPP - LastSpeedPP) > 0.004f)
		{
			SpeedPPMID->SetScalarParameterValue(ApexConst::ParamSpeed, Look.SpeedPP);
			LastSpeedPP = Look.SpeedPP;
		}
		if (FMath::Abs(Look.NitroPP - LastNitroPP) > 0.004f)
		{
			SpeedPPMID->SetScalarParameterValue(ApexConst::ParamNitro, Look.NitroPP);
			LastNitroPP = Look.NitroPP;
		}
		// Weight 0 drops the pass (nine full-screen taps) while it would not change a pixel.
		// The first frames through this camera draw it at zero strength, so its pipeline is there before the car is fast.
		const float Weight = (Look.SpeedPP > 0.01f || Look.NitroPP > 0.01f || PPWarmFrames < 4) && CVarSpeedPass.GetValueOnGameThread() != 0 ? 1.f : 0.f;
		if (PPWarmFrames < 4)
		{
			const APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
			PPWarmFrames += PC && PC->GetViewTarget() == GetOwner() ? 1 : 0;
		}
		for (FWeightedBlendable& B : PP.WeightedBlendables.Array)
		{
			if (B.Object == SpeedPPMID)
			{
#if WITH_EDITOR
				if (Weight > 0.f && B.Weight <= 0.f)
				{
					// Uncooked runs compile shaders on first use, and until then a post material draws the engine's stand-in: a
					// stone picture frame around the whole screen, the first time the car goes fast after the material or the
					// quality preset changed.
					SpeedPPMID->EnsureIsComplete();
				}
#endif
				B.Weight = Weight;
			}
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Speed sensation: nitro sheath, shockwave rings, light trails, wall scrapes
// ---------------------------------------------------------------------------------------------

void UApexVehicleFXComponent::UpdateSheaths(float Dt)
{
	if (NitroSheaths.Num() == 0)
	{
		return;
	}
	const bool bShow = F.bBurning && !F.bPreview;
	if (bShow != bSheathsVisible)
	{
		for (UStaticMeshComponent* C : NitroSheaths) { C->SetVisibility(bShow); }
		bSheathsVisible = bShow;
	}
	if (!bShow)
	{
		return;
	}
	if (F.Tier != LastSheathTier)
	{
		// Ramp row 0 = nitro blue, row 1 = overdrive (Shockwave); the tint pushes Perfect toward violet.
		const FLinearColor Edge = GetFlameColor(F.Tier, false);
		const float Row = F.Tier == EApexNitroTier::Shockwave ? 1.f : 0.f;
		for (UMaterialInstanceDynamic* M : { SheathOuterMID.Get(), SheathCoreMID.Get() })
		{
			if (!M)
			{
				continue;
			}
			M->SetScalarParameterValue(GParamRampRow, bPlasma ? 0.f : Row);
			M->SetVectorParameterValue(GParamTint, F.Tier == EApexNitroTier::Normal && !bPlasma ? FLinearColor::White
				: FMath::Lerp(FLinearColor::White, Edge * 1.6f, 0.55f));
		}
		if (SheathOuterMID)
		{
			SheathOuterMID->SetScalarParameterValue(GParamFade, F.Tier == EApexNitroTier::Shockwave ? 1.5f : (F.Tier == EApexNitroTier::Perfect ? 1.25f : 1.f));
		}
		LastSheathTier = F.Tier;
	}
	if (!bBuiltAsPlayer && !F.bNear)
	{
		return; // far AI: keep the shape it had
	}
	// A long jet that stretches with speed and tier: ~1.4 m parked, ~3 m flat out on a Shockwave (for a 5 cm tip).
	const float Boost = TierBoost(F.Tier);
	const float SpeedK = 0.8f + 0.7f * FMath::Clamp(F.SpeedFrac, 0.f, 1.2f);
	for (int32 k = 0; k < NitroSheaths.Num(); ++k)
	{
		const int32 e = SheathExhaust[k];
		const float R = ExhaustRadius[e];
		const float SizeK = FMath::Sqrt(R / 5.f);
		const float Flick = 0.9f + 0.1f * Noise1D(Time * 19.f, 40.f + (float)e) + 0.06f * Noise1D(Time * 53.f, 41.f + (float)e);
		const float Len = 140.f * SizeK * Boost * SpeedK * Flick * (bPlasma ? 1.3f : 1.f);
		// The mesh is 13.5 cm in radius at its widest: ~2.2x the tip radius (wider on a Shockwave).
		const float Rad = R * (bPlasma ? 1.7f : 2.2f) * (F.Tier == EApexNitroTier::Shockwave ? 1.25f : 1.f) * (0.95f + 0.05f * Flick);
		NitroSheaths[k]->SetRelativeScale3D(FVector(Len * 0.01f, Rad / 13.5f, Rad / 13.5f));
	}
}

void UApexVehicleFXComponent::FireShock(float RadiusTo, float Life, float Strength, float Spray)
{
	if (!bBuiltAsPlayer && !F.bNear)
	{
		return;
	}
	const bool bRoad = GroundHeight < 250.f;
	const FVector Up = bRoad ? GroundUnderNormal : F.Up;
	if (ShockWall && ShockMID)
	{
		ShockAge = 0.f;
		ShockLife = Life;
		ShockRadius = RadiusTo;
		ShockStrength = Strength;
		ShockRot = FRotationMatrix::MakeFromZX(Up, F.Fwd).ToQuat();
		const FLinearColor C = GetFlameColor(F.Tier == EApexNitroTier::Off ? EApexNitroTier::Perfect : F.Tier, false);
		ShockMID->SetVectorParameterValue(GParamTint, FMath::Lerp(C, FLinearColor::White, 0.55f));
		ShockMID->SetScalarParameterValue(TEXT("Glow"), (bNightTrackFX ? 0.7f : 2.f) * Strength);
		ShockMID->SetScalarParameterValue(TEXT("Veil"), bRoad ? 0.10f * Strength : 0.f);
	}
	if (!bRoad || Spray <= 0.f)
	{
		return;
	}
	// What the front tears off the road: spray at night, dust by day. Low, quick, and thin ahead of the car: the road stays readable.
	const FVector Foot = GroundUnderCar + Up * 14.f;
	const FVector Right = FVector::CrossProduct(Up, F.Fwd).GetSafeNormal(UE_SMALL_NUMBER, F.Right);
	const int32 Puffs = FMath::RoundToInt((bBuiltAsPlayer ? 40.f : 14.f) * Spray);
	for (int32 k = 0; k < Puffs; ++k)
	{
		const float A = ((float)k + Rand.FRand()) / (float)Puffs * 2.f * PI;
		const FVector Dir = F.Fwd * FMath::Cos(A) + Right * FMath::Sin(A);
		FLinearColor C = DustTint(F.Location);
		C.A = (0.30f - 0.20f * FMath::Clamp((FMath::Cos(A) - 0.35f) * 2.f, 0.f, 1.f)) * Strength;
		SpawnPuff(Foot + Dir * Rand.FRandRange(130.f, 260.f), F.Velocity * 0.97f + Dir * Rand.FRandRange(1200.f, 3000.f) + Up * Rand.FRandRange(20.f, 160.f),
			Rand.FRandRange(0.30f, 0.55f), 70.f, Rand.FRandRange(220.f, 380.f), C, 0.f, 2.6f, 0.12f, SmokeVariant);
	}
	if (bSparkCards && SparkPool && bNightTrackFX)
	{
		// Water drops in the light of the blast.
		for (int32 k = 0; k < FMath::RoundToInt((bBuiltAsPlayer ? 16.f : 6.f) * Spray); ++k)
		{
			const float A = Rand.FRandRange(0.f, 2.f * PI);
			const FVector Dir = F.Fwd * FMath::Cos(A) + Right * FMath::Sin(A);
			EmitSpark(Foot + Dir * Rand.FRandRange(150.f, 320.f), F.Velocity * 0.97f + Dir * Rand.FRandRange(1200.f, 3000.f) + Up * Rand.FRandRange(200.f, 750.f),
				Rand.FRandRange(0.2f, 0.36f), Rand.FRandRange(0.f, 0.12f), 0.22f, 1.55f);
		}
	}
}

void UApexVehicleFXComponent::UpdateShock(float Dt)
{
	if (ShockLife <= 0.f || !ShockWall)
	{
		return;
	}
	ShockAge += Dt;
	const float U = ShockAge / ShockLife;
	if (U >= 1.f)
	{
		ShockLife = 0.f;
		ShockWall->SetVisibility(false);
		return;
	}
	// Runs out from the car with the car's own speed, fast at first. The lens is there for three frames; the dust it lifted stays low behind it.
	const float R = FMath::Lerp(120.f, ShockRadius, 1.f - FMath::Pow(1.f - U, 1.9f));
	const float H = (70.f + 90.f * FMath::Sin(FMath::Sqrt(U) * PI)) * (0.6f + 0.4f * ShockStrength);
	const FVector Foot = GroundHeight < 250.f ? GroundUnderCar : F.Location + F.Up * BottomZ;
	ShockWall->SetWorldTransform(FTransform(ShockRot, Foot, FVector(R * 0.01f, R * 0.01f, H * 0.01f)));
	ShockWall->SetVisibility(true);
	ShockMID->SetScalarParameterValue(GParamAmount, (1.f - SmoothStepF(0.035f, 0.06f, ShockAge)) * (0.4f + 0.6f * ShockStrength));
	ShockMID->SetScalarParameterValue(GParamDusty, SmoothStepF(0.f, 0.15f, U) * FMath::Square(1.f - U));
}

// ---------------------------------------------------------------------------------------------
// Wrecks and respawns
// ---------------------------------------------------------------------------------------------

void UApexVehicleFXComponent::FindBodyParts()
{
	BodyPart = nullptr;
	WheelParts.Reset();
	bWreckShown = bDamageOn = false;
	const USceneComponent* Shell = Vehicle ? Vehicle->GetLeanRoot() : nullptr;
	if (!Shell || !BuiltImport)
	{
		return;
	}
	for (USceneComponent* Child : Shell->GetAttachChildren())
	{
		UStaticMeshComponent* C = Cast<UStaticMeshComponent>(Child);
		if (C && C->GetStaticMesh() && C->GetStaticMesh()->GetName().EndsWith(TEXT("_Body")))
		{
			BodyPart = C;
			break;
		}
	}
	if (!BodyPart)
	{
		return;
	}
	IntactMesh = BodyPart->GetStaticMesh();
	const FString Car = IntactMesh->GetName().Mid(3).LeftChop(5);     // SM_<Car>_Body
	auto Load = [&Car](const TCHAR* Kind)
	{
		const FString Name = FString::Printf(TEXT("SM_%s_%s"), Kind, *Car);
		return ApexAssets::LoadMesh(*FString::Printf(TEXT("/Game/NeonApex/Effects/%s.%s"), *Name, *Name));
	};
	WreckMesh = Load(TEXT("Wreck"));
	BumperMesh = Load(TEXT("WreckBumper"));
	for (int32 i = 0; i < 4; ++i)
	{
		// The wheel hangs two nodes under the visual root: steering, then spin.
		UStaticMeshComponent* Found = nullptr;
		for (USceneComponent* Steer : Vehicle->GetVisualRoot()->GetAttachChildren())
		{
			if (!Steer || Steer == Shell || FVector::DistSquared(Steer->GetRelativeLocation(), Vehicle->GetWheelHubLocal(i)) > FMath::Square(40.f)) { continue; }
			TArray<USceneComponent*> Below;
			Steer->GetChildrenComponents(true, Below);
			for (USceneComponent* B : Below)
			{
				UStaticMeshComponent* C = Cast<UStaticMeshComponent>(B);
				if (C && C->GetStaticMesh() && BuiltImport->WheelMesh[i].Contains(C->GetStaticMesh()->GetName())) { Found = C; break; }
			}
			break;
		}
		WheelParts.Add(Found);
	}
	if (ApexAssets::HasAuthoredMaterial(GDamageMaterial))
	{
		DamageMID = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GDamageMaterial), this);
		DamageMID->SetScalarParameterValue(TEXT("Nose"), (float)BuiltImport->BoundsMax.X);
		DamageMID->SetScalarParameterValue(TEXT("Tail"), (float)BuiltImport->BoundsMin.X);
		DamageMID->SetScalarParameterValue(TEXT("Top"), (float)BuiltImport->BoundsMax.Z);
		DamageMID->SetScalarParameterValue(TEXT("HalfW"), (float)BuiltImport->BoundsMax.Y);
		PieceDamageMID = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GDamageMaterial), this);
		PieceDamageMID->SetScalarParameterValue(TEXT("Whole"), 0.6f);
	}
	if (ApexAssets::HasAuthoredMaterial(GSweepMaterial))
	{
		SweepMID = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GSweepMaterial), this);
		SweepMID->SetScalarParameterValue(TEXT("Reach"), HalfL + 45.f);
		SweepMID->SetScalarParameterValue(TEXT("Strength"), bNightTrackFX ? 3.2f : 7.f);
	}
	for (int32 k = 0; k < 2; ++k)
	{
		UStaticMeshComponent* C = MakeMeshPart(k == 0 ? BumperMesh.Get() : (WheelParts[1] ? WheelParts[1]->GetStaticMesh().Get() : static_cast<UStaticMesh*>(nullptr)), nullptr, TEXT("FX_Thrown"));
		ThrownParts.Add(C);
		if (C)
		{
			C->SetUsingAbsoluteLocation(true);
			C->SetUsingAbsoluteRotation(true);
			C->SetUsingAbsoluteScale(true);
			C->SetCastShadow(true);
			C->SetVisibility(false);
		}
	}
}

void UApexVehicleFXComponent::SetOverlay(UMaterialInterface* Material, bool bWheels)
{
	if (IsValid(BodyPart)) { BodyPart->SetOverlayMaterial(Material); }
	if (bWheels)
	{
		for (UStaticMeshComponent* C : WheelParts) { if (IsValid(C)) { C->SetOverlayMaterial(Material); } }
	}
}

void UApexVehicleFXComponent::ShowWreck(bool bOn)
{
	if (bOn == bWreckShown || !IsValid(BodyPart) || !WreckMesh)
	{
		return;
	}
	bWreckShown = bOn;
	SweepAge = -1.f;
	GhostRim = 0.f;
	if (!bOn)
	{
		BodyPart->SetStaticMesh(IntactMesh);
		for (int32 i = 0; i < IntactMaterials.Num(); ++i) { BodyPart->SetMaterial(i, IntactMaterials[i]); }
		SetOverlay(nullptr, true);
		if (USceneComponent* Node = LostWheelNode.Get()) { Node->SetRelativeScale3D(FVector::OneVector); }
		LostWheelNode.Reset();
		return;
	}
	// The crushed twin wears the car's own materials, slot for slot.
	IntactMaterials.Reset();
	TMap<FName, UMaterialInterface*> BySlot;
	const TArray<FName> Slots = BodyPart->GetMaterialSlotNames();
	for (int32 i = 0; i < Slots.Num(); ++i)
	{
		IntactMaterials.Add(BodyPart->GetMaterial(i));
		BySlot.Add(Slots[i], BodyPart->GetMaterial(i));
	}
	auto Dress = [&BySlot](UStaticMeshComponent* C)
	{
		const TArray<FName> Names = C->GetMaterialSlotNames();
		for (int32 i = 0; i < Names.Num(); ++i)
		{
			if (UMaterialInterface** M = BySlot.Find(Names[i])) { C->SetMaterial(i, *M); }
		}
	};
	BodyPart->SetStaticMesh(WreckMesh);
	Dress(BodyPart);
	if (DamageMID)
	{
		DamageMID->SetScalarParameterValue(GParamAmount, 1.f);
		SetOverlay(DamageMID, false);
	}
	if (!bBuiltAsPlayer && !F.bNear)
	{
		return;
	}
	const FVector Out = F.Right * Rand.FRandRange(180.f, 380.f);
	if (ThrownParts.Num() > 0 && ThrownParts[0])
	{
		Dress(ThrownParts[0]);
		ThrownParts[0]->SetOverlayMaterial(PieceDamageMID);
		ThrowPart(0, BumperMesh, FTransform(F.ActorXf.GetRotation(), F.ActorXf.TransformPosition(FVector(HalfL - 5.f, 0.f, BottomZ + 38.f))),
			F.Velocity * 0.95f - Out * 0.7f + FVector(0.f, 0.f, Rand.FRandRange(260.f, 480.f)), F.Right * Rand.FRandRange(-260.f, 260.f) + F.Up * Rand.FRandRange(-420.f, 420.f), 22.f, false);
	}
	// The front wheel on the corner that took the hit.
	UStaticMeshComponent* Wheel = WheelParts.IsValidIndex(1) ? WheelParts[1] : nullptr;
	if (Wheel && ThrownParts.Num() > 1 && ThrownParts[1])
	{
		for (int32 i = 0; i < Wheel->GetNumMaterials(); ++i) { ThrownParts[1]->SetMaterial(i, Wheel->GetMaterial(i)); }
		const FTransform At = Wheel->GetComponentTransform();
		ThrowPart(1, Wheel->GetStaticMesh(), At, F.Velocity * Rand.FRandRange(1.0f, 1.12f) + Out + FVector(0.f, 0.f, Rand.FRandRange(280.f, 460.f)),
			F.Right * FMath::Min(F.SpeedCms / 34.f, 70.f) * (180.f / PI) + F.Fwd * Rand.FRandRange(-160.f, 160.f), BuiltImport->WheelRadius[1], true);
		USceneComponent* Node = Wheel->GetAttachParent();
		Node = Node && Node->GetAttachParent() && Node->GetAttachParent() != Vehicle->GetVisualRoot() ? Node->GetAttachParent() : Node;
		LostWheelNode = Node;
		if (Node) { Node->SetRelativeScale3D(FVector(0.001f)); }      // hides the wheel, its spinning art and the caliper in one go
	}
}

void UApexVehicleFXComponent::ThrowPart(int32 Slot, UStaticMesh* Mesh, const FTransform& From, const FVector& Vel, const FVector& SpinDeg, float Radius, bool bWheel)
{
	UStaticMeshComponent* C = ThrownParts.IsValidIndex(Slot) ? ThrownParts[Slot] : nullptr;
	if (!C || !Mesh)
	{
		return;
	}
	FThrown& T = Thrown[Slot];
	T = FThrown();
	T.Pos = From.GetLocation();
	T.Rot = From.GetRotation();
	T.Vel = Vel;
	T.Spin = SpinDeg * (PI / 180.f);
	T.Radius = Radius;
	T.Age = 0.f;
	T.bWheel = bWheel;
	C->SetStaticMesh(Mesh);
	C->SetWorldTransform(FTransform(T.Rot, T.Pos, From.GetScale3D()));
	C->SetVisibility(true);
}

void UApexVehicleFXComponent::UpdateThrown(float Dt)
{
	FVector Eye, EyeVel;
	FRotator EyeRot;
	float EyeFov;
	const bool bLens = (Thrown[0].Age >= 0.f || Thrown[1].Age >= 0.f) && GetLens(Eye, EyeRot, EyeFov, EyeVel);
	for (int32 k = 0; k < 2 && k < ThrownParts.Num(); ++k)
	{
		FThrown& T = Thrown[k];
		UStaticMeshComponent* C = ThrownParts[k];
		if (T.Age < 0.f || !C)
		{
			continue;
		}
		T.Age += Dt;
		if (T.Age > GThrownLife)
		{
			T.Age = -1.f;
			C->SetVisibility(false);
			continue;
		}
		T.NextTrace -= Dt;
		FVector N = FVector::UpVector;
		if (T.NextTrace <= 0.f)
		{
			// The road under it (every third frame is plenty), and a wall in front of it.
			T.NextTrace = 0.045f;
			FHitResult Hit;
			FCollisionQueryParams Q(SCENE_QUERY_STAT(ApexThrownPart), false, GetOwner());
			T.Ground = GetWorld()->LineTraceSingleByChannel(Hit, T.Pos + FVector(0.f, 0.f, 80.f), T.Pos - FVector(0.f, 0.f, 900.f), ECC_Visibility, Q) ? (float)Hit.ImpactPoint.Z : -1.0e9f;
			if (T.Vel.SizeSquared2D() > 1.0e4f && GetWorld()->LineTraceSingleByChannel(Hit, T.Pos, T.Pos + T.Vel * 0.06f, ECC_Visibility, Q) && Hit.ImpactNormal.Z < 0.5f)
			{
				const FVector W = Hit.ImpactNormal;
				T.Vel -= W * (1.45f * FVector::DotProduct(T.Vel, W));
				T.Spin *= 0.6f;
				SpawnSparks(Hit.ImpactPoint, W, 0.35f);
			}
		}
		T.Vel.Z -= 1200.f * Dt;
		T.Pos += T.Vel * Dt;
		const FVector Axle = T.Rot.GetAxisY();
		const bool bUpright = T.bWheel && FMath::Abs(Axle.Z) < 0.75f;
		const float Rest = bUpright ? T.Radius : (T.bWheel ? T.Radius * 0.42f : T.Radius * 0.8f);
		const bool bTouch = T.Pos.Z < T.Ground + Rest + 1.f;
		if (T.Pos.Z < T.Ground + Rest)
		{
			T.Pos.Z = T.Ground + Rest;
			if (T.Vel.Z < 0.f)
			{
				const float Hit = -(float)T.Vel.Z;
				T.Vel.Z = Hit > 90.f ? Hit * (T.bWheel ? 0.55f : 0.28f) : 0.f;
				if (Hit > 160.f)
				{
					T.Vel.X *= T.bWheel ? 0.97f : 0.82f;
					T.Vel.Y *= T.bWheel ? 0.97f : 0.82f;
					if (!T.bWheel) { SpawnSparks(T.Pos - N * T.Radius, N, 0.3f); T.Spin *= 0.55f; }
				}
			}
		}
		const FVector Flat(T.Vel.X, T.Vel.Y, 0.f);
		const float Speed = (float)Flat.Size();
		if (bTouch)
		{
			if (bUpright && Speed > 90.f)
			{
				// Rolls: turns at road speed, steers itself upright, wobbles more the slower it gets.
				const FVector Dir = Flat / Speed;
				const FVector WantAxle = FVector::CrossProduct(N, Dir) * (FVector::DotProduct(Axle, FVector::CrossProduct(N, Dir)) < 0.f ? -1.f : 1.f)
					+ N * (0.12f + 0.5f * FMath::Exp(-Speed / 260.f)) * FMath::Sin(T.Age * 7.f);
				T.Rot = FQuat::Slerp(FQuat::Identity, FQuat::FindBetweenVectors(Axle, WantAxle), FMath::Min(1.f, 7.f * Dt)) * T.Rot;
				T.Spin = FVector::CrossProduct(N, Dir) * (Speed / T.Radius);
				T.Vel -= Flat * FMath::Min(1.f, 0.28f * Dt);
			}
			else
			{
				// Lies down: a wheel on its side, a bumper on its back.
				const FVector Up = T.bWheel ? Axle : T.Rot.GetAxisZ();
				const FQuat Lay = FQuat::FindBetweenNormals(Up, Up.Z >= 0.f ? N : -N);
				T.Rot = FQuat::Slerp(FQuat::Identity, Lay, FMath::Min(1.f, 6.f * Dt)) * T.Rot;
				T.Spin *= FMath::Max(0.f, 1.f - 4.f * Dt);
				T.Vel -= Flat * FMath::Min(1.f, 1.5f * Dt);
				if (!T.bWheel && Speed > 500.f && SparkPool && SparkBudget > 3.f)
				{
					const int32 Num = FMath::FloorToInt(Rand.FRand() + 70.f * Dt);
					SparkBudget -= Num;
					for (int32 i = 0; i < Num; ++i)
					{
						EmitSpark(FVector(T.Pos.X, T.Pos.Y, T.Ground + 2.f) + T.Rot.GetAxisY() * Rand.FRandRange(-60.f, 60.f), T.Vel * Rand.FRandRange(0.4f, 0.8f) + Rand.GetUnitVector() * 120.f + N * Rand.FRandRange(60.f, 300.f), Rand.FRandRange(0.2f, 0.45f), 0.85f);
					}
				}
			}
		}
		const float Turn = (float)T.Spin.Size();
		if (Turn > 0.01f) { T.Rot = (FQuat(T.Spin / Turn, Turn * Dt) * T.Rot).GetNormalized(); }
		// A bumper that sails past the lens covered half the picture for a few frames: within a few metres it is left out.
		const FVector Past = bLens ? FMath::ClosestPointOnSegment(Eye, T.Pos, T.Pos + (T.Vel - EyeVel) * 0.05f) : FVector::ZeroVector;
		C->SetVisibility(!bLens || FVector::DistSquared(Eye, Past) > FMath::Square(340.f));
		C->SetWorldLocationAndRotation(T.Pos, T.Rot);
	}
}

void UApexVehicleFXComponent::UpdateWreckTrail(float Dt)
{
	// Engine smoke out of the crushed nose.
	if (WreckSmoke > 0.f && F.bWrecked && F.bNear)
	{
		WreckSmoke -= Dt;
		WreckSmokeAccum += (bBuiltAsPlayer ? 22.f : 9.f) * Dt;
		while (WreckSmokeAccum >= 1.f)
		{
			WreckSmokeAccum -= 1.f;
			const float Grey = Rand.FRandRange(0.10f, 0.32f);
			SpawnPuff(F.ActorXf.TransformPosition(FVector(HalfL * Rand.FRandRange(0.45f, 0.75f), HalfW * Rand.FRandRange(-0.5f, 0.6f), HalfH * 0.3f)) - F.Velocity * (Dt * Rand.FRand()),
				F.Velocity * 0.55f + FVector(0.f, 0.f, Rand.FRandRange(60.f, 190.f)) + Rand.GetUnitVector() * 50.f, Rand.FRandRange(0.7f, 1.3f), 38.f, Rand.FRandRange(150.f, 260.f),
				FLinearColor(Grey, Grey, Grey * 1.03f, 0.5f), 90.f, 1.6f, 0.12f);
		}
	}
	// Whatever corner of the shell drags on the road: sparks, a pale gouge, thin smoke.
	RoadDragTime -= Dt;
	const FVector Hub = F.ActorXf.TransformPosition(Vehicle->GetWheelHubLocal(1));
	const float HubGap = (float)FVector::DotProduct(Hub - GroundUnderCar, GroundUnderNormal);
	const bool bHub = LostWheelNode.IsValid() && HubGap > -30.f && HubGap < 48.f && GroundHeight < 300.f;      // the corner without a wheel
	const bool bDrag = (RoadDragTime > 0.f || bHub) && (F.bWrecked || F.Up.Z < 0.55f) && F.SpeedCms > 250.f && (bBuiltAsPlayer || F.bNear);
	if (!bDrag)
	{
		for (bool& b : bGouge) { b = false; }
		bDragLine = false;
		return;
	}
	const float Str = FMath::Clamp(F.SpeedKmh / 160.f, 0.25f, 1.f);
	const FVector N = GroundUnderNormal;
	int32 Touching = 0;
	FVector Points[10];
	if (RoadDragTime > 0.f && GroundHeight < 400.f)
	{
		// Where the physics says it touches: the corner that carries the car as it rolls over.
		FVector P = F.ActorXf.TransformPosition(DragLocal);
		P -= N * ((float)FVector::DotProduct(P - GroundUnderCar, N) - 2.6f);
		if (!bDragLine) { DragLast = P; bDragLine = true; }
		else if (FVector::DistSquared(P, DragLast) > FMath::Square(45.f)) { SpawnGouge(DragLast, P, N, Rand.FRandRange(10.f, 18.f)); DragLast = P; }
		Points[Touching++] = P;
	}
	else { bDragLine = false; }
	if (bHub) { Points[Touching++] = Hub - N * (HubGap - 2.6f); }
	for (int32 i = 0; i < 8; ++i)
	{
		// Four on the roof, four round the bumpers.
		const float Sx = i & 1 ? 1.f : -1.f, Sy = i & 2 ? 1.f : -1.f;
		const FVector L = i < 4 ? FVector(HalfL * (Sx > 0.f ? 0.10f : -0.38f), HalfW * 0.60f * Sy, HalfH) : FVector(HalfL * 0.93f * Sx, HalfW * 0.86f * Sy, HalfH * 0.1f);
		FVector P = F.ActorXf.TransformPosition(L);
		const float Gap = (float)FVector::DotProduct(P - GroundUnderCar, N);
		const bool bTouch = FMath::Abs(Gap) < 24.f;
		P -= N * (Gap - 2.6f);
		if (!bTouch)
		{
			bGouge[i] = false;
			continue;
		}
		Points[Touching++] = P;
		if (bGouge[i] && FVector::DistSquared(P, GougeLast[i]) < FMath::Square(45.f)) { continue; }
		if (bGouge[i]) { SpawnGouge(GougeLast[i], P, N, Rand.FRandRange(9.f, 22.f)); }
		GougeLast[i] = P;
		bGouge[i] = true;
	}
	if (Touching == 0)
	{
		return;
	}
	DragAccum += (bBuiltAsPlayer ? 300.f : 90.f) * Str * Dt;
	const int32 Count = SparkPool ? FMath::Min(FMath::FloorToInt(DragAccum), FMath::FloorToInt(SparkBudget)) : 0;
	DragAccum -= (float)FMath::FloorToInt(DragAccum);
	SparkBudget -= (float)Count;
	for (int32 k = 0; k < Count; ++k)
	{
		const float Fan = Rand.FRand();
		EmitSpark(Points[Rand.RandRange(0, Touching - 1)] - F.Velocity * (Dt * Rand.FRand()) + Rand.GetUnitVector() * 5.f,
			F.Velocity * Rand.FRandRange(0.25f, 0.8f) + N * (40.f + 420.f * Fan * Fan) + Rand.GetUnitVector() * 190.f, Rand.FRandRange(0.25f, 0.65f), Rand.FRandRange(0.75f, 1.f));
	}
	DragFlash -= Dt;
	if (DragFlash <= 0.f)
	{
		DragFlash = Rand.FRandRange(0.04f, 0.12f);
		EmitFlash(Points[Rand.RandRange(0, Touching - 1)] + N * 4.f, Rand.FRandRange(14.f, 28.f) * Str);
		FLinearColor C = DustTint(F.Location);
		C.A = 0.3f * Str;
		SpawnPuff(Points[Rand.RandRange(0, Touching - 1)] + N * 14.f, F.Velocity * 0.3f + N * 40.f, Rand.FRandRange(0.5f, 0.9f), 40.f, Rand.FRandRange(150.f, 230.f), C, 25.f, 1.8f, 0.1f);
	}
}

void UApexVehicleFXComponent::SpawnGouge(const FVector& From, const FVector& To, const FVector& Normal, float Width)
{
	const FVector D = To - From;
	const float Len = (float)D.Size();
	if (!SkidPool || Len < 1.f || Len > 700.f || !(bBuiltAsPlayer || F.bNear)) { return; }
	FApexParticleSpawn S;
	S.Location = (To + From) * 0.5f;
	S.Life = 9.f;
	S.Size0 = S.Size1 = Width;
	S.Aspect = Len * 1.07f / Width;
	S.Align = EApexParticleAlign::Fixed;
	S.Rotation = FRotationMatrix::MakeFromXZ(D / Len, Normal).ToQuat();
	S.Color = FLinearColor(0.4f, 0.4f, 0.4f, Rand.FRandRange(0.7f, 1.f));
	S.Variant = 1;
	S.FadeIn = 0.f;
	S.FadeOut = 0.3f;
	SkidPool->Spawn(S);
}

void UApexVehicleFXComponent::UpdateCivilWrecks(float Dt)
{
	// Civilian cars have no effects of their own: the player's pools draw for the nearest few that slide along the road as wrecks.
	if (Time >= NextWreckScan)
	{
		NextWreckScan = Time + 0.2f;
		for (TActorIterator<AApexTrafficCar> It(GetWorld()); It && CivilWrecks.Num() < 4; ++It)
		{
			const AApexTrafficCar* Car = *It;
			if (Car->IsActiveTraffic() && Car->IsSmashed() && FVector::DistSquared(Car->GetActorLocation(), F.Location) < FMath::Square(6000.f)
				&& !CivilWrecks.ContainsByPredicate([Car](const FCivilWreck& W) { return W.Car == Car; }))
			{
				CivilWrecks.AddDefaulted_GetRef().Car = *It;
			}
		}
	}
	for (int32 w = CivilWrecks.Num() - 1; w >= 0; --w)
	{
		FCivilWreck& W = CivilWrecks[w];
		const AApexTrafficCar* Car = W.Car.Get();
		if (!Car || !Car->IsActiveTraffic() || !Car->IsSmashed() || FVector::DistSquared(Car->GetActorLocation(), F.Location) > FMath::Square(9000.f))
		{
			CivilWrecks.RemoveAtSwap(w);
			continue;
		}
		const FTransform& Xf = Car->GetActorTransform();
		const FVector Vel = Car->GetVelocity();
		const float Speed = (float)Vel.Size();
		if (Speed < 350.f) { continue; }
		W.NextTrace -= Dt;
		if (W.NextTrace <= 0.f)
		{
			W.NextTrace = 0.05f;
			FHitResult Hit;
			FCollisionQueryParams Q(SCENE_QUERY_STAT(ApexCivilWreck), false, Car);
			Q.AddIgnoredActor(GetOwner());
			W.bGround = GetWorld()->LineTraceSingleByChannel(Hit, Xf.GetLocation() + FVector(0.f, 0.f, 60.f), Xf.GetLocation() - FVector(0.f, 0.f, 500.f), ECC_Visibility, Q) && Hit.ImpactNormal.Z > 0.5f;
			W.Ground = Hit.ImpactPoint;
			W.Normal = Hit.ImpactNormal;
		}
		if (!W.bGround) { continue; }
		// The lowest corners of its box, when they are down on the road and the wheels are not carrying it.
		const FVector Half = Car->GetHalfExtent();
		FVector Touch[4];
		int32 Num = 0;
		for (int32 c = 0; c < 8 && Num < 4; ++c)
		{
			const FVector P = Xf.TransformPosition(FVector(c & 1 ? Half.X : -Half.X, c & 2 ? Half.Y : -Half.Y, c & 4 ? Half.Z : -Half.Z) * 0.92f);
			const float Gap = (float)FVector::DotProduct(P - W.Ground, W.Normal);
			if (Gap < 22.f && Gap > -60.f) { Touch[Num++] = P - W.Normal * (Gap - 2.f); }
		}
		const bool bOnWheels = Xf.GetUnitAxis(EAxis::Z).Z > 0.85f;
		if (bOnWheels && SmokePool)
		{
			// Still on its tyres but shoved sideways: they scrub, and the slide leaves the same sheet of smoke ours does.
			const FVector Right = Xf.GetUnitAxis(EAxis::Y);
			const float Scrub = SmoothStepF(250.f, 1100.f, FMath::Abs((float)FVector::DotProduct(Vel, Right)));
			W.Smoke += FMath::Clamp(Speed / 60.f, 16.f, 44.f) * Scrub * Dt;
			while (W.Smoke >= 1.f)
			{
				W.Smoke -= 1.f;
				const int32 Corner = Rand.RandRange(0, 3);
				const FVector Side = Xf.GetLocation() + Xf.GetUnitAxis(EAxis::X) * (Corner & 1 ? Half.X * 0.62f : -Half.X * 0.62f) + Right * (Corner & 2 ? Half.Y * 0.85f : -Half.Y * 0.85f);
				const FVector P = Side - W.Normal * ((float)FVector::DotProduct(Side - W.Ground, W.Normal) - 12.f);
				FLinearColor C = GSmokeColor;
				C.A = 0.55f * Scrub;
				SpawnPuff(P - Vel * (Dt * Rand.FRand()), Vel * Rand.FRandRange(0.55f, 0.8f) + W.Normal * Rand.FRandRange(20.f, 110.f) + Rand.GetUnitVector() * 50.f,
					Rand.FRandRange(0.6f, 1.05f), 50.f, Rand.FRandRange(230.f, 360.f), C, 25.f, 1.7f, 0.08f, SmokeSheet[0]++ + 640);
			}
		}
		if (Num == 0) { W.bLine = false; continue; }
		if (!W.bLine) { W.Last = Touch[0]; W.bLine = true; }
		else if (!bOnWheels && FVector::DistSquared(Touch[0], W.Last) > FMath::Square(55.f)) { SpawnGouge(W.Last, Touch[0], W.Normal, Rand.FRandRange(10.f, 22.f)); W.Last = Touch[0]; }
		const float Str = FMath::Clamp(Speed / 3500.f, 0.2f, 1.f) * (bOnWheels ? 0.25f : 1.f);
		if (SparkPool)
		{
			W.Accum += 170.f * Str * Dt;
			const int32 Count = FMath::Min(FMath::FloorToInt(W.Accum), FMath::FloorToInt(SparkBudget));
			W.Accum -= (float)FMath::FloorToInt(W.Accum);
			SparkBudget -= (float)FMath::Max(Count, 0);
			for (int32 k = 0; k < Count; ++k)
			{
				const float Fan = Rand.FRand();
				EmitSpark(Touch[Rand.RandRange(0, Num - 1)] - Vel * (Dt * Rand.FRand()) + Rand.GetUnitVector() * 6.f,
					Vel * Rand.FRandRange(0.25f, 0.8f) + W.Normal * (30.f + 380.f * Fan * Fan) + Rand.GetUnitVector() * 170.f, Rand.FRandRange(0.2f, 0.55f), Rand.FRandRange(0.7f, 1.f));
			}
		}
		W.Dust += FMath::Clamp(Speed / 120.f, 8.f, 26.f) * (bOnWheels ? 0.5f : 1.f) * Dt;
		while (W.Dust >= 1.f)
		{
			W.Dust -= 1.f;
			const FVector P = Touch[Rand.RandRange(0, Num - 1)];
			FLinearColor C = DustTint(P);
			C.A = 0.42f * FMath::Clamp(Speed / 2500.f, 0.3f, 1.f);
			SpawnPuff(P + W.Normal * 16.f - Vel * (Dt * Rand.FRand()), Vel * Rand.FRandRange(0.35f, 0.6f) + W.Normal * Rand.FRandRange(20.f, 110.f) + Rand.GetUnitVector() * 60.f,
				Rand.FRandRange(0.6f, 1.1f), 45.f, Rand.FRandRange(200.f, 330.f), C, 25.f, 1.8f, 0.08f, SmokeSheet[0]++ + 640);
		}
	}
}

void UApexVehicleFXComponent::StartSweep()
{
	if (!SweepMID || !IsValid(BodyPart) || (!bBuiltAsPlayer && !F.bNear))
	{
		return;
	}
	SweepAge = 0.f;
	GhostRim = 1.f;
	SweepMID->SetVectorParameterValue(GParamTint, FLinearColor(0.16f, 0.55f, 1.f));
	SweepMID->SetScalarParameterValue(GParamProgress, 0.001f);
	SweepMID->SetScalarParameterValue(GParamGhost, 0.f);
	SetOverlay(SweepMID, true);
}

void UApexVehicleFXComponent::UpdateSweep(float Dt)
{
	if (SweepAge < 0.f || !SweepMID)
	{
		return;
	}
	SweepAge += Dt;
	const float U = FMath::Clamp(SweepAge / GSweepTime, 0.f, 1.f);
	GhostRim = FMath::FInterpConstantTo(GhostRim, F.bGhosted ? 1.f : 0.f, Dt, 4.f);
	if (U >= 1.f && GhostRim <= 0.f)
	{
		SweepAge = -1.f;
		SetOverlay(nullptr, true);
		return;
	}
	SweepMID->SetVectorParameterValue(GParamCarPos, FLinearColor((float)F.Location.X, (float)F.Location.Y, (float)F.Location.Z, 0.f));
	SweepMID->SetVectorParameterValue(GParamCarFwd, FLinearColor((float)F.Fwd.X, (float)F.Fwd.Y, (float)F.Fwd.Z, 0.f));
	SweepMID->SetScalarParameterValue(GParamProgress, FMath::Max(0.001f, U * U * (3.f - 2.f * U)));
	SweepMID->SetScalarParameterValue(GParamGhost, SmoothStepF(0.5f, 1.f, U) * GhostRim * (0.30f + 0.08f * FMath::Sin(Time * 9.f)));
}

void UApexVehicleFXComponent::UpdateTrails(float Dt)
{
	if (!TrailPool || NumTrails == 0)
	{
		return;
	}
	// Long-exposure red ribbons off the taillights at speed. Player: any track at night, nitro only by day (red
	// lines in sunlight read as a glitch). AI (night only): only near the camera.
	const float SpeedK = SmoothStepF(0.55f, 0.85f, F.SpeedFrac);
	float Intensity = FMath::Max(SpeedK, F.bBurning ? FMath::Clamp(F.SpeedFrac * 2.f, 0.f, 1.f) : 0.f);
	if (bBuiltAsPlayer && !bNightTrackFX)
	{
		Intensity = F.bBurning ? 0.6f * Intensity : 0.f;
	}
	if (F.bWrecked || F.bGhosted || (F.bAirborne && F.SpeedFrac < 0.5f) || (!bBuiltAsPlayer && !F.bNear) || Intensity < 0.02f)
	{
		bTrailActive = false;
		return;
	}
	FVector Now[2];
	for (int32 t = 0; t < NumTrails; ++t)
	{
		Now[t] = F.ActorXf.TransformPosition(F.LeanXf.TransformPosition(TrailLocal[t]));
	}
	if (!bTrailActive)
	{
		for (int32 t = 0; t < NumTrails; ++t) { TrailLast[t] = Now[t]; }
		bTrailActive = true;
		return;
	}
	// Player: thin and short (the trail runs back under the lens, so its near end reads wide); AI: the classic long
	// red ribbons seen from behind.
	const float Width = bBuiltAsPlayer ? 2.6f : 4.5f;
	const float MinSeg = bBuiltAsPlayer ? 35.f : 70.f;
	FLinearColor C = FMath::Lerp(GTrailColor, FLinearColor(1.f, 0.25f, 0.2f), BrakeLevel * 0.4f);
	C.A = Intensity * (bBuiltAsPlayer ? 0.10f : 0.24f);   // a hint: at full strength two red rails run from the bumper to the lens
	for (int32 t = 0; t < NumTrails; ++t)
	{
		const FVector Delta = Now[t] - TrailLast[t];
		const float Len = Delta.Size();
		if (Len > 2500.f)
		{
			TrailLast[t] = Now[t]; // respawn / teleport
			continue;
		}
		if (Len < MinSeg)
		{
			continue;
		}
		FApexParticleSpawn S;
		// Each segment is 2.1x the frame's travel and ends at the lamp, so consecutive soft tubes overlap into one
		// ribbon and none pokes forward through the bodywork.
		const FVector Dir = Delta / Len;
		S.Location = Now[t] - Dir * (Len * 1.3f);
		S.Life = bBuiltAsPlayer ? TrailLife : AITrailLife;
		// Tapers to 55% as it fades; 2.6x overlap keeps the shrinking tubes touching.
		S.Size0 = Width;
		S.Size1 = Width * 0.55f;
		S.Aspect = (Len * 2.6f) / Width;
		S.Align = EApexParticleAlign::Fixed;
		S.Rotation = FQuat::FindBetweenNormals(FVector::ForwardVector, Dir);
		S.Color = C;
		S.FadeIn = 0.f;
		S.FadeOut = 1.f; // fades over its whole life: the ribbon tapers away behind the car
		TrailPool->Spawn(S);
		TrailLast[t] = Now[t];
	}
}

void UApexVehicleFXComponent::UpdateScrape(float Dt)
{
	if (ScrapeTimer <= 0.f)
	{
		ScrapeAccum = 0.f;
		return;
	}
	ScrapeTimer -= Dt;
	if (!SparkPool || (!bBuiltAsPlayer && !F.bNear))
	{
		return;
	}
	// A rooster tail streaming back off the contact patch while the car grinds along a wall.
	const FVector P = F.ActorXf.TransformPosition(ScrapeLocal);
	const FVector N = F.ActorXf.TransformVectorNoScale(ScrapeNormalLocal);
	ScrapeAccum += (bBuiltAsPlayer ? 260.f : 90.f) * ScrapeStrength * Dt;
	const int32 Count = FMath::Min(FMath::FloorToInt(ScrapeAccum), FMath::FloorToInt(SparkBudget));
	ScrapeAccum -= (float)FMath::FloorToInt(ScrapeAccum);
	SparkBudget -= (float)FMath::Max(Count, 0);
	const float Kick = 0.4f + 0.6f * ScrapeStrength;
	for (int32 k = 0; k < Count; ++k)
	{
		// Torn off at anything from standstill to the car's own speed; most of the cone hugs the wall.
		const float Fan = Rand.FRand();
		EmitSpark(P + F.Velocity * (Dt * (Rand.FRand() - 1.f)) + Rand.GetUnitVector() * 5.f,
			F.Velocity * Rand.FRandRange(0.35f, 0.85f) + N * (40.f + 420.f * Fan * Fan) * Kick + F.Up * Rand.FRandRange(-60.f, 420.f) * Kick + Rand.GetUnitVector() * 110.f,
			Rand.FRandRange(0.2f, 0.55f), Rand.FRandRange(0.75f, 1.f));
	}
	DragFlash -= Dt;
	if (Count > 0 && DragFlash <= 0.f)
	{
		DragFlash = Rand.FRandRange(0.03f, 0.10f);
		EmitFlash(P + N * 4.f + Rand.GetUnitVector() * 8.f, Rand.FRandRange(14.f, 26.f) * Kick);
	}
	if (bBuiltAsPlayer)
	{
		Trauma = FMath::Max(Trauma, 0.32f * ScrapeStrength); // grinding buzz (decays once the scrape ends)
	}
}

void UApexVehicleFXComponent::AddCameraTrauma(float Amount)
{
	if (bBuiltAsPlayer)
	{
		Trauma = FMath::Clamp(Trauma + Amount, 0.f, 1.f);
	}
}

void UApexVehicleFXComponent::AddFovPunch(float Degrees)
{
	if (bBuiltAsPlayer)
	{
		// Impulse sized so the spring peaks at roughly Degrees.
		FovPunchVel += Degrees * FMath::Sqrt(GPunchStiffness) * 1.5f;
	}
}

// ---------------------------------------------------------------------------------------------
// One-shot effects
// ---------------------------------------------------------------------------------------------

void UApexVehicleFXComponent::EmitSpark(const FVector& Loc, const FVector& Vel, float Life, float Heat, float Size, float Gain)
{
	FApexParticleSpawn S;
	// As if thrown at any moment of the last 20 ms: a burst starts as a spray and not as one white tuft.
	S.Location = Loc + (Vel - F.Velocity).GetClampedToMaxSize(4000.f) * Rand.FRandRange(0.f, 0.02f);
	S.Velocity = Vel;
	S.Life = Life;
	S.GravityZ = -1100.f;
	S.Drag = 0.9f;
	S.Bounce = 0.42f;
	S.FadeIn = 0.f;
	S.FadeOut = 0.35f;
	RoadPlane(Loc, S.GroundZ, S.GroundSlope);
	if (bSparkCards)
	{
		S.Align = EApexParticleAlign::Streak;
		S.Size0 = S.Size1 = Size;
		S.Color = FLinearColor(Heat, 0.f, Gain, 1.f);
	}
	else
	{
		S.Align = EApexParticleAlign::Velocity;
		S.Size0 = 1.2f;
		S.Size1 = 0.5f;
		S.StretchPerSpeed = 0.008f;
		S.Color = GSparkColor;
	}
	SparkPool->Spawn(S);
}

void UApexVehicleFXComponent::EmitFlash(const FVector& Loc, float Size, float Gain)
{
	if (!SparkPool || !bSparkCards)
	{
		return;
	}
	FApexParticleSpawn S;
	S.Location = Loc;
	S.Velocity = F.Velocity * 0.8f;
	S.Life = Rand.FRandRange(0.035f, 0.075f);
	S.Size0 = Size;
	S.Size1 = Size * 0.7f;
	S.Align = EApexParticleAlign::Camera;
	S.RollRad = Rand.FRandRange(0.f, 2.f * PI);
	S.Color = FLinearColor(Rand.FRand(), 1.f, 0.16f * Gain, 1.f);
	S.FadeIn = 0.f;
	S.FadeOut = 0.6f;
	SparkPool->Spawn(S);
}

bool UApexVehicleFXComponent::RoadPlane(const FVector& P, float& OutZ, FVector2f& OutSlope) const
{
	if (GroundHeight > 1000.f || GroundUnderNormal.Z < 0.5f)
	{
		OutZ = -1.0e9f;
		return false;
	}
	const FVector& N = GroundUnderNormal;
	OutSlope = FVector2f((float)(-N.X / N.Z), (float)(-N.Y / N.Z));
	OutZ = (float)(GroundUnderCar.Z + OutSlope.X * (P.X - GroundUnderCar.X) + OutSlope.Y * (P.Y - GroundUnderCar.Y)) + 0.5f;
	return true;
}

void UApexVehicleFXComponent::SpawnSparks(const FVector& Location, const FVector& Normal, float Strength01)
{
	if (!SparkPool || (!bBuiltAsPlayer && !F.bNear))
	{
		return;
	}
	const float Str = FMath::Clamp(Strength01, 0.f, 1.f);
	const int32 Count = FMath::Min(FMath::RoundToInt((8.f + 52.f * Str) * (bBuiltAsPlayer ? 1.f : 0.5f)), FMath::FloorToInt(SparkBudget));
	if (Count <= 0)
	{
		return;
	}
	SparkBudget -= Count;
	const FVector N = Normal.GetSafeNormal(UE_SMALL_NUMBER, F.Up);
	const FVector Along = F.Velocity - N * FVector::DotProduct(F.Velocity, N);
	for (int32 k = 0; k < Count; ++k)
	{
		// A burst in the plane of the contact, a few hot ones thrown far.
		const FVector Out = (Rand.GetUnitVector() + N * 0.45f).GetSafeNormal();
		const float Fast = Rand.FRand();
		EmitSpark(Location + Out * 4.f, Along * Rand.FRandRange(0.3f, 0.8f) + Out * (120.f + 900.f * Fast * Fast) * (0.5f + 0.6f * Str) + F.Up * 130.f,
			Rand.FRandRange(0.25f, 0.75f), Rand.FRandRange(0.7f, 1.f));
	}
	EmitFlash(Location + N * 4.f, 16.f + 20.f * Str);
}

void UApexVehicleFXComponent::SpawnDebris(int32 Count, const FVector& Origin, float Speed)
{
	if (PanelPools.Num() == 0 || (!bBuiltAsPlayer && !F.bNear))
	{
		return;
	}
	const FVector Aside = FVector::CrossProduct(FVector::UpVector, F.SpeedCms > 300.f ? F.Velocity : F.Fwd).GetSafeNormal(UE_SMALL_NUMBER, F.Right);
	auto Throw = [&](FApexParticleSpawn& S, float Lift, float Slow)
	{
		// Out to one side or the other: whatever falls back past the lens passes it with a car's width to spare.
		const float Sign = Rand.FRand() < 0.5f ? -1.f : 1.f;
		S.Location = Origin + Rand.GetUnitVector() * 45.f + Aside * (Sign * HalfW * 0.7f);
		S.Velocity = F.Velocity * Rand.FRandRange(Slow, 0.92f) + Rand.GetUnitVector() * Speed * Rand.FRandRange(0.1f, 0.5f)
			+ Aside * (Sign * (Speed * Rand.FRandRange(0.45f, 1.f) + F.SpeedCms * 0.05f)) + FVector(0.f, 0.f, Rand.FRandRange(0.4f, 1.f) * Lift);
		S.GravityZ = -1300.f;
		S.Align = EApexParticleAlign::Tumble;
		S.Rotation = FQuat(Rand.GetUnitVector(), Rand.FRandRange(0.f, 2.f * PI));
		S.SpinAxis = Rand.GetUnitVector();
		S.SpinDegPerSec = Rand.FRandRange(250.f, 1100.f);
		S.FadeIn = 0.f;
		S.FadeOut = 0.08f;
		if (!RoadPlane(S.Location, S.GroundZ, S.GroundSlope)) { S.GroundZ = Origin.Z - 400.f; }
	};
	for (int32 k = 0; k < Count; ++k)
	{
		FApexParticleSpawn S;
		Throw(S, 560.f, 0.72f);
		const float Small = Rand.FRand();
		S.Life = Rand.FRandRange(2.2f, 3.6f);
		S.Size0 = S.Size1 = FMath::Lerp(7.f, 40.f, Small * Small);      // mostly scraps, now and then a piece of a door skin
		S.SpinDegPerSec *= FMath::Lerp(1.5f, 0.6f, Small);
		S.Drag = 0.6f;
		S.Bounce = 0.32f;
		PanelPools[Rand.RandRange(0, PanelPools.Num() - 1)]->Spawn(S);
	}
	for (int32 k = 0; GlassPool && k < Count * 3; ++k)
	{
		FApexParticleSpawn S;
		Throw(S, 420.f, 0.5f);
		S.Life = Rand.FRandRange(0.9f, 2.f);
		S.Size0 = S.Size1 = Rand.FRandRange(0.7f, 1.7f);
		S.Drag = 0.9f;
		S.Bounce = 0.38f;
		GlassPool->Spawn(S);
	}
}

void UApexVehicleFXComponent::TriggerShockwaveFX()
{
	const double Now = FPlatformTime::Seconds();
	if (Now - LastShockwaveFXTime < 0.8)
	{
		return;
	}
	LastShockwaveFXTime = Now;
	ShockFlash = 1.f;
	FireShock(1750.f, 0.42f, 1.f, 1.f);
	SpawnFlameBurst(bBuiltAsPlayer ? 18 : 8, 1.6f);

	if (bBuiltAsPlayer)
	{
		BloomBurst = 0.55f;
		AddCameraTrauma(0.65f);
		AddFovPunch(9.f);
		KickVel.X -= 170.f; // blast shoves the camera back, the spring snaps it home (bigger shoves smear the car under motion blur)
	}
}

void UApexVehicleFXComponent::TriggerPerfectFX()
{
	const double Now = FPlatformTime::Seconds();
	if (Now - LastPerfectFXTime < 0.5)
	{
		return;
	}
	LastPerfectFXTime = Now;
	PerfectFlash = 1.f;
	SpawnFlameBurst(bBuiltAsPlayer ? 14 : 6, 1.3f);
	FireShock(750.f, 0.26f, 0.5f, 0.25f);
	if (bBuiltAsPlayer)
	{
		AddFovPunch(5.f);
		AddCameraTrauma(0.2f);
		KickVel.X -= 70.f;
	}
}

void UApexVehicleFXComponent::TriggerTakedownFX(float Strength)
{
	const FVector Front = F.Location + F.Fwd * HalfL;
	SparkBudget = FMath::Max(SparkBudget, 32.f);
	SpawnSparks(Front, F.Fwd, Strength);
	SpawnDebris(bBuiltAsPlayer ? 7 : 4, Front, 600.f);
	if (bBuiltAsPlayer)
	{
		AddCameraTrauma(0.55f * Strength);
		KickVel.X += 380.f * Strength; // punch toward the car
		AddFovPunch(8.f * Strength);
		BloomBurst = FMath::Max(BloomBurst, 0.35f);
	}
}

void UApexVehicleFXComponent::TriggerWreckFX()
{
	const double Now = FPlatformTime::Seconds();
	if (Now - LastWreckFXTime < 1.0)
	{
		return;
	}
	LastWreckFXTime = Now;

	SparkBudget = FMath::Max(SparkBudget, 90.f);
	// Metal goes off along both sides, not only behind the nose where the chase camera cannot see it.
	SpawnSparks(F.Location + F.Fwd * (HalfL * 0.5f) + F.Right * HalfW + F.Up * (BottomZ + 30.f), F.Right, 0.75f);
	SpawnSparks(F.Location - F.Right * HalfW + F.Up * (BottomZ + 30.f), -F.Right, 0.55f);
	SpawnSparks(F.Location - F.Fwd * HalfL + F.Up * (BottomZ + 30.f), -F.Fwd, 0.35f);
	SpawnDebris(bBuiltAsPlayer ? 20 : 11, F.Location + F.Fwd * (HalfL * 0.5f), 800.f);
	ShowWreck(true);
	WreckSmoke = 2.6f;
	if (SmokePool && (bBuiltAsPlayer || F.bNear))
	{
		for (int32 k = 0; k < (bBuiltAsPlayer ? 10 : 6); ++k)
		{
			SpawnPuff(F.Location + F.Fwd * (HalfL * 0.5f) + Rand.GetUnitVector() * 80.f, F.Velocity * 0.3f + Rand.GetUnitVector() * 300.f + F.Up * 150.f,
				Rand.FRandRange(1.2f, 1.9f), 90.f, Rand.FRandRange(300.f, 430.f), FLinearColor(0.16f, 0.16f, 0.17f, 0.7f), 60.f, 1.8f);
		}
	}
	PlaySfx(EApexSfx::Crash, 1.f);

	if (bBuiltAsPlayer)
	{
		Trauma = 1.f;
		AddFovPunch(-9.f); // slow zoom-in while the world goes grey (with the vehicle's slow-mo)
		KickVel.Z += 200.f;
	}
}

void UApexVehicleFXComponent::OnLanded(float AirTime)
{
	if (AirTime < 0.3f)
	{
		return;
	}
	const float Sev = FMath::Clamp((AirTime - 0.3f) / 1.4f, 0.f, 1.f);

	// Where the tyres hit: a low skirt of dust, pushed outwards, that the car drives out of. After a big drop the floor grounds and leaves a short
	// shower of fine sparks behind the axles. Nothing stands in front of the car.
	for (int32 i = 0; i < 4; ++i)
	{
		const FVector P = Vehicle->GetWheelContactPoint(i);
		if (FVector::DistSquared(P, F.Location) > FMath::Square(HalfL * 1.6f)) { continue; }
		const FVector Outward = F.Right * (i & 1 ? 1.f : -1.f);
		FLinearColor C = DustTint(P);
		const int32 Puffs = SmokePool && (bBuiltAsPlayer || F.bNear) ? FMath::RoundToInt((bBuiltAsPlayer ? 5.f : 2.f) + 4.f * Sev) : 0;
		for (int32 k = 0; k < Puffs; ++k)
		{
			C.A = Rand.FRandRange(0.30f, 0.50f) * (0.5f + 0.5f * Sev);
			SpawnPuff(P + F.Fwd * Rand.FRandRange(-30.f, 20.f) + F.Up * 12.f,
				F.Velocity * Rand.FRandRange(0.70f, 0.88f) + Outward * Rand.FRandRange(60.f, 420.f) * (0.6f + 0.4f * Sev) + F.Up * Rand.FRandRange(10.f, 90.f),
				Rand.FRandRange(0.45f, 0.85f), 40.f, Rand.FRandRange(190.f, 330.f) * (0.7f + 0.3f * Sev), C, 20.f, 2.2f, 0.06f, SmokeSheet[i]++ + i * 211);
		}
		if (Sev > 0.35f && SparkPool && (bBuiltAsPlayer || F.bNear))
		{
			const FVector Skid = P + Outward * -22.f + F.Up * 3.f;       // the edge of the floor beside the tyre
			const int32 Count = FMath::Min(FMath::RoundToInt((bBuiltAsPlayer ? 16.f : 6.f) * Sev * (i < 2 ? 0.6f : 1.f)), FMath::FloorToInt(SparkBudget));
			SparkBudget -= (float)Count;
			for (int32 k = 0; k < Count; ++k)
			{
				const float Fan = Rand.FRand();
				EmitSpark(Skid + F.Fwd * Rand.FRandRange(-60.f, 10.f), F.Velocity * Rand.FRandRange(0.45f, 0.85f) + F.Up * (20.f + 190.f * Fan * Fan) + Outward * Rand.FRandRange(-60.f, 260.f),
					Rand.FRandRange(0.18f, 0.5f), Rand.FRandRange(0.7f, 1.f), 0.35f);
			}
			if (i >= 2) { EmitFlash(Skid, 12.f + 8.f * Sev); }
		}
	}
	if (bBuiltAsPlayer)
	{
		KickVel.Z -= 200.f + 420.f * Sev;
		AddCameraTrauma(0.2f + 0.45f * Sev);
		AddFovPunch(-2.f - 3.f * Sev);
	}
	PlaySfx(EApexSfx::Land, 0.45f + 0.55f * Sev);
}

void UApexVehicleFXComponent::OnNitroTierChanged(EApexNitroTier OldTier, EApexNitroTier NewTier)
{
	if (NewTier == EApexNitroTier::Off || F.bWrecked)
	{
		return;
	}
	if (OldTier == EApexNitroTier::Off && NewTier == EApexNitroTier::Normal)
	{
		PlaySfx(EApexSfx::NitroStart, bBuiltAsPlayer ? 0.8f : 0.6f);
		SpawnFlameBurst(bBuiltAsPlayer ? 10 : 5, 1.f);
		if (bBuiltAsPlayer)
		{
			AddFovPunch(3.f);
			AddCameraTrauma(0.1f);
			KickVel.X -= 50.f;
		}
	}
	else if (NewTier == EApexNitroTier::Perfect)
	{
		TriggerPerfectFX();
	}
	else if (NewTier == EApexNitroTier::Shockwave)
	{
		TriggerShockwaveFX();
	}
}

void UApexVehicleFXComponent::PlaySfx(EApexSfx Type, float Volume)
{
	if (bBuiltAsPlayer)
	{
		ApexSfx::Play(this, Type, FVector::ZeroVector, Volume);
	}
	else if (F.ListenerDistance < AIAudibleDistance)
	{
		FVector Loc = GetOwner()->GetActorLocation();
		if (Loc.IsNearlyZero())
		{
			Loc.Z += 1.f; // ZeroVector means 2D in ApexSfx
		}
		ApexSfx::Play(this, Type, Loc, Volume);
	}
}

// ---------------------------------------------------------------------------------------------
// Event handlers
// ---------------------------------------------------------------------------------------------

void UApexVehicleFXComponent::HandleScoreEvent(EApexScoreEvent Event, float Value)
{
	if (!bBuilt)
	{
		return;
	}
	const bool bP = bBuiltAsPlayer;
	switch (Event)
	{
	case EApexScoreEvent::NearMiss:
		if (bP)
		{
			PlaySfx(EApexSfx::NearMiss, 0.9f);
			AddFovPunch(3.f);
			AddCameraTrauma(0.12f);
			KickVel.Y += Rand.FRandRange(-120.f, 120.f);
		}
		break;

	case EApexScoreEvent::Takedown:
		PlaySfx(EApexSfx::Takedown, 1.f);
		TriggerTakedownFX(1.f);
		break;

	case EApexScoreEvent::KnockdownCombo:
		// Race-level events (KnockdownCombo, Overtake, Shortcut) are sonified by AApexRaceGameMode; visuals only here.
		if (bP)
		{
			AddFovPunch(4.f + FMath::Clamp(Value, 0.f, 5.f));
			BloomBurst = FMath::Max(BloomBurst, 0.5f);
		}
		break;

	case EApexScoreEvent::Wrecked:
		// OnWrecked does the heavy lifting (and plays the crash).
		TriggerWreckFX();
		break;

	case EApexScoreEvent::Drift:
		if (bP)
		{
			PlaySfx(EApexSfx::UIConfirm, FMath::Clamp(0.4f + Value / 4000.f, 0.4f, 0.8f));
		}
		break;

	case EApexScoreEvent::BarrelRoll:
	case EApexScoreEvent::FlatSpin:
		if (bP)
		{
			PlaySfx(EApexSfx::Whoosh, 0.9f);
			AddFovPunch(4.f);
		}
		break;

	case EApexScoreEvent::BigAir:
		if (bP)
		{
			PlaySfx(EApexSfx::Whoosh, 0.7f);
		}
		break;

	case EApexScoreEvent::PerfectNitro:
		PlaySfx(EApexSfx::PerfectNitro, bP ? 0.9f : 0.6f);
		TriggerPerfectFX();
		break;

	case EApexScoreEvent::Shockwave:
		PlaySfx(EApexSfx::Shockwave, 1.f);
		TriggerShockwaveFX();
		break;

	case EApexScoreEvent::Overtake:
	case EApexScoreEvent::Shortcut:
		// Sound comes from AApexRaceGameMode (it generates these); just a small kick of feel here.
		if (bP)
		{
			AddFovPunch(2.f);
		}
		break;

	case EApexScoreEvent::BoostPad:
		PlaySfx(EApexSfx::Whoosh, bP ? 0.8f : 0.5f);
		SpawnFlameBurst(bP ? 8 : 4, 1.2f);
		if (bP)
		{
			AddFovPunch(4.5f);
			AddCameraTrauma(0.15f);
			KickVel.X -= 80.f;
		}
		break;

	case EApexScoreEvent::Slipstream:
		if (bP)
		{
			const double Now = FPlatformTime::Seconds();
			if (Now - LastSlipstreamSfxTime > 2.0)
			{
				LastSlipstreamSfxTime = Now;
				PlaySfx(EApexSfx::Whoosh, 0.35f);
			}
		}
		break;

	default:
		break;
	}
}

void UApexVehicleFXComponent::HandleWrecked(AActor* ByWhom)
{
	if (bBuilt)
	{
		TriggerWreckFX();
	}
}

void UApexVehicleFXComponent::HandleRespawned()
{
	for (bool& b : bSkidActive) { b = false; }
	for (float& A : SmokeAccum) { A = 0.f; }
	bTrailActive = false;
	ScrapeTimer = 0.f;
	MaxAirTime = 0.f;
	bWasAirborne = false;
	KickOffset = KickVel = FVector::ZeroVector;
	if (!bBuilt)
	{
		return;
	}
	// A whole car again, drawn on to the road by a band of light, and a soft whoosh for the player.
	GatherFrameState(0.016f);
	ShowWreck(false);
	WreckSmoke = 0.f;
	RoadDragTime = 0.f;
	StartSweep();
	if (bBuiltAsPlayer)
	{
		PlaySfx(EApexSfx::Whoosh, 0.6f);
		AddFovPunch(-3.f);
	}
}

void UApexVehicleFXComponent::HandleBodyHit(UPrimitiveComponent* HitComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	if (!bBuilt || !Vehicle || F.bPreview || OtherActor == GetOwner())
	{
		return;
	}

	const float Mass = FMath::Max(Vehicle->GetSpec().MassKg, 100.f);
	const float Dv = (float)NormalImpulse.Size() / Mass; // cm/s of velocity change from this contact
	const FVector N = FVector(Hit.ImpactNormal);
	const bool bOffWheels = F.bWrecked || F.Up.Z < 0.55f;
	const bool bGroundContact = N.Z > 0.6f && !(bOffWheels && Dv > 250.f);

	// Speed along the contact surface (scraping a wall).
	const FVector Vel = F.Velocity;
	const FVector Tangential = Vel - N * FVector::DotProduct(Vel, N);
	const float ScrapeKmh = (float)Tangential.Size() * ApexConst::CmsToKmh;

	if (bOffWheels && N.Z > 0.6f)
	{
		const FVector Local = F.ActorXf.InverseTransformPosition(FVector(Hit.ImpactPoint));
		if (RoadDragTime <= 0.f || FVector::DistSquared(Local, DragLocal) > FMath::Square(60.f))
		{
			// Another corner digs in: a short gouge at once, then a line for as long as it drags.
			bDragLine = false;
			const FVector Dir = Tangential.GetSafeNormal();
			if (!Dir.IsNearlyZero())
			{
				const FVector P = FVector(Hit.ImpactPoint) + N * 2.6f;
				SpawnGouge(P - Dir * FMath::Clamp((float)Tangential.Size() * 0.05f, 60.f, 240.f), P, N, Rand.FRandRange(12.f, 22.f));
			}
		}
		DragLocal = Local;
		RoadDragTime = 0.12f;      // UpdateWreckTrail draws the sparks and gouges from the corners that touch
		if (Dv > 420.f && F.bWrecked)
		{
			// Every hard bounce of a wreck breaks something else off and raises a puff.
			SpawnDebris(3, FVector(Hit.ImpactPoint) + N * 20.f, 420.f);
			for (int32 k = 0; k < 4; ++k)
			{
				FLinearColor C = DustTint(F.Location);
				C.A = 0.35f;
				SpawnPuff(FVector(Hit.ImpactPoint) + N * 20.f, F.Velocity * 0.45f + Rand.GetUnitVector() * 260.f, Rand.FRandRange(0.5f, 0.9f), 60.f, Rand.FRandRange(200.f, 300.f), C, 25.f, 2.6f, 0.08f);
			}
		}
	}
	if (bGroundContact)
	{
		// The road: only a real bottoming-out impact makes sparks.
		if (Dv > 180.f)
		{
			SpawnSparks(FVector(Hit.ImpactPoint), N, FMath::Clamp(Dv / 900.f, 0.2f, 0.8f));
		}
		return;
	}

	const float Strength = FMath::Clamp(Dv / 900.f + (ScrapeKmh > 40.f ? ScrapeKmh / 400.f : 0.f), 0.f, 1.f);
	if (Dv > 25.f || ScrapeKmh > 40.f)
	{
		// A fresh contact bursts; a grind that is already going is carried by the continuous scrape stream.
		if (ScrapeTimer <= 0.f || Dv > 200.f)
		{
			SpawnSparks(FVector(Hit.ImpactPoint), N, Strength);
		}
	}
	if (ScrapeKmh > 30.f && Dv < 900.f && N.Z < 0.6f)
	{
		// Grinding along a wall or a car: keep a spark stream on the contact for a moment after every hit (the
		// physics reports the contact intermittently while the arcade wall deflection nudges us off it).
		ScrapeTimer = 0.16f;
		ScrapeLocal = F.ActorXf.InverseTransformPosition(FVector(Hit.ImpactPoint));
		ScrapeNormalLocal = F.ActorXf.InverseTransformVectorNoScale(N);
		ScrapeStrength = FMath::Clamp(ScrapeKmh / 220.f, 0.3f, 1.f);
	}

	if (Dv > 350.f)
	{
		const double Now = FPlatformTime::Seconds();
		if (Now - LastCrashSfxTime > 0.35)
		{
			LastCrashSfxTime = Now;
			PlaySfx(EApexSfx::Crash, FMath::Clamp(Dv / 1500.f, 0.35f, 1.f));
		}
		if (bBuiltAsPlayer)
		{
			AddCameraTrauma(FMath::Clamp(Dv / 1600.f, 0.f, 0.6f));
			AddFovPunch(-2.f);
			// Shove the camera away from the impact, in camera-socket space (approximately car space).
			const FVector LocalN = F.ActorXf.InverseTransformVectorNoScale(N);
			KickVel += LocalN * FMath::Clamp(Dv * 0.4f, 0.f, 400.f);
		}
	}
}
