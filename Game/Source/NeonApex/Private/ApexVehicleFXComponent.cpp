#include "ApexVehicleFXComponent.h"
#include "ApexVehicle.h"
#include "ApexParticlePool.h"
#include "ApexCatalog.h"
#include "ApexSfx.h"
#include "ApexSpeedLook.h"
#include "ApexVideo.h"
#include "ApexWheelMotion.h"
#include "ApexTrack.h"
#include "EngineUtils.h"
#include "UObject/UObjectIterator.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/SpringArmComponent.h"
#include "GameFramework/PlayerController.h"
#include "Components/BoxComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/StaticMeshComponent.h"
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
	const FLinearColor GSparkColor(1.0f, 0.62f, 0.16f);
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
	const FName GParamFlare(TEXT("Flare"));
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
	const TCHAR* GShockRingMesh = TEXT("/Game/NeonApex/Imported/vfx/meshes/SM_VFX_ShockwaveRing.SM_VFX_ShockwaveRing");
	const TCHAR* GNitroOuterMI = TEXT("/Game/NeonApex/Materials/World/MI_W_vfx__VFX_NitroOuter.MI_W_vfx__VFX_NitroOuter");
	const TCHAR* GNitroCoreMI = TEXT("/Game/NeonApex/Materials/World/MI_W_vfx__VFX_NitroCore.MI_W_vfx__VFX_NitroCore");
	const TCHAR* GShockwaveMI = TEXT("/Game/NeonApex/Materials/World/MI_W_vfx__VFX_Shockwave.MI_W_vfx__VFX_Shockwave");
	const TCHAR* GSpeedFXAddMaterial = TEXT("/Game/NeonApex/Materials/M_Apex_SpeedFXAdd.M_Apex_SpeedFXAdd");
	// M_Apex_VFXMeshAdd parameters.
	const FName GParamFade(TEXT("Fade"));
	const FName GParamTint(TEXT("Tint"));
	const FName GParamStrength(TEXT("Strength"));
	const FName GParamRampRow(TEXT("RampRow"));
	const FLinearColor GTrailColor(1.0f, 0.04f, 0.03f);
	const TCHAR* GSmokeCardMaterial = TEXT("/Game/NeonApex/Materials/World/M_Apex_SmokeCard.M_Apex_SmokeCard");
	const FName GParamKeyView(TEXT("KeyView"));
	const FName GParamKeyColor(TEXT("KeyColor"));
	const FName GParamAmbientColor(TEXT("AmbientColor"));

	TAutoConsoleVariable<float> CVarNightReflections(TEXT("apex.Car.NightReflections"), 1.f,
		TEXT("Night tracks: strength of the city reflection on car paint, glass and rims (0 = off)."));
	TAutoConsoleVariable<int32> CVarForceNitro(TEXT("apex.Car.ForceNitro"), 0,
		TEXT("1 = every racer's nitro flames stay lit (visual only, for shots and perf A/B)."));

	TAutoConsoleVariable<int32> CVarSmoke(TEXT("apex.FX.Smoke"), 1,
		TEXT("Tyre smoke. 0: none. 1: from slipping tyres. 2: the player's rear tyres smoke all the time (shots and perf A/B)."));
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
	UMaterialInstanceDynamic* DebrisMID = ApexAssets::MakePaint(this, BuiltPaint, 0.6f, 0.35f);
	// Smoke and dust: flat cards turned to the lens, lit from the light sides baked into the puff atlas. Without that material
	// there is no smoke (every spawn site goes through SpawnPuff): spheres and discs read as balls.
	bSmokeCards = ApexAssets::HasAuthoredMaterial(GSmokeCardMaterial);
	UMaterialInstanceDynamic* SmokeMat = bSmokeCards ? UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GSmokeCardMaterial), this) : nullptr;
	bSmokeLit = false;   // the sun and the kind of track are read when the first puff shows
	// Skids are flat quads: the smoke material's sphere (fresnel) alpha is ~0 at the grazing chase-cam angle, so
	// switch it to the UV disc shape (apex_setup.py: Plane/quad meshes set UVFalloff = 1).
	UMaterialInterface* SkidMat = nullptr;
	if (bSmokeMat)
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
	FlamePool  = bSpeedFXMaterial ? MakePool(Sphere, MakeSpeedFXMID(4.f, 3.6f), bPlayer ? 96 : 32, true, TEXT("FX_Flames"))
		: MakePool(Sphere, EmberMID, bPlayer ? 128 : 48, false, TEXT("FX_Flames"));
	SmokePool  = SmokeMat ? MakePool(Plane, SmokeMat, bPlayer ? 150 : 48, true, TEXT("FX_Smoke"), 6) : nullptr;
	SparkPool  = bSpeedFXMaterial ? MakePool(Sphere, MakeSpeedFXMID(26.f, 1.1f), bPlayer ? 160 : 64, true, TEXT("FX_Sparks"))
		: MakePool(Cube, SparkMID, bPlayer ? 160 : 64, false, TEXT("FX_Sparks"));
	DebrisPool = MakePool(Cube,   DebrisMID, bPlayer ? 48 : 24,  false,     TEXT("FX_Debris"));
	StreakPool = MakePool(bSpeedFXMaterial ? Sphere : Cube, StreakMID, bPlayer ? 72 : 32, bSpeedFXMaterial, TEXT("FX_Streaks")); // AI: shockwave rings only
	SkidPool   = MakePool(Plane,  SkidMat,   bPlayer ? 480 : 160, bSmokeMat, TEXT("FX_Skids"));

	// ---- lights ----
	auto SetupLight = [Owner, Root](ULocalLightComponent* L, const FVector& Loc, const FRotator& Rot, float Radius)
	{
		L->SetMobility(EComponentMobility::Movable);
		L->IntensityUnits = ELightUnits::Candelas; // UE-API-CHECK: ULocalLightComponent::IntensityUnits / ELightUnits in 5.8
		L->SetCastShadows(false);
		L->bAffectTranslucentLighting = false;
		L->SetAttenuationRadius(Radius);
		if (!L->IsA<USpotLightComponent>())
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
	if (UWorld* World = GetWorld())
	{
		TActorIterator<AApexTrack> TrackIt(World);
		if (TrackIt)
		{
			bNightTrack = TrackIt->GetTheme().bNight;
		}
	}
	const bool bAILights = bNightTrack;
	bNightTrackFX = bNightTrack;

	// ---- taillight light trails: AI cars at night. Not the player: those run straight back into the chase camera and
	// read as two red laser lines. ----
	NumTrails = 0;
	bTrailActive = false;
	if (!bPlayer && bNightTrack)
	{
		UMaterialInterface* TrailMat = bSpeedFXMaterial ? static_cast<UMaterialInterface*>(MakeSpeedFXMID(bPlayer ? 9.f : 14.f, 1.2f))
			: static_cast<UMaterialInterface*>(ApexAssets::MakeGlow(this, FLinearColor::White, 18.f));
		TrailPool = MakePool(bSpeedFXMaterial ? Sphere : Cube, TrailMat, bPlayer ? 48 : 44, bSpeedFXMaterial, TEXT("FX_Trails"));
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
	const int32 NumHeadlights = bPlayer ? 2 : (bAILights ? 1 : 0);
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
	if (bPlayer || (bAILights && !GroundDecal.IsValidDecal()))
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
		// Well behind the lamps: at 22 cm it burnt the bumper into a flat pink panel. Red wash on the tail, walls and the car
		// behind; the streak on the road is the ground decal's.
		TailLoc += FVector(-95.f, 0.f, 0.f);
		TailLight = NewObject<UPointLightComponent>(Owner, MakeUniqueObjectName(Owner, UPointLightComponent::StaticClass(), TEXT("FX_TailLight")));
		TailLight->SetLightColor(GTailColor);
		TailLight->SetIntensity(TailIdleCandela);
		TailLight->SetSourceRadius(HalfW * 0.5f);
		TailLight->SetVolumetricScatteringIntensity(0.5f);
		SetupLight(TailLight, TailLoc, FRotator::ZeroRotator, 520.f); // smaller red pool: the light trails carry the speed read

		ReverseLight = NewObject<UPointLightComponent>(Owner, MakeUniqueObjectName(Owner, UPointLightComponent::StaticClass(), TEXT("FX_ReverseLight")));
		ReverseLight->SetLightColor(GReverseColor);
		ReverseLight->SetIntensity(0.f);
		ReverseLight->SetSourceRadius(HalfW * 0.3f);
		ReverseLight->SetVolumetricScatteringIntensity(0.f);
		SetupLight(ReverseLight, FVector(TailLoc.X, 0.f, TailLoc.Z - 10.f), FRotator::ZeroRotator, 700.f);

		// Tip light: flickers with the flame and flashes on pops (lights the diffuser, the road and the car behind).
		ExhaustLight = NewObject<UPointLightComponent>(Owner, MakeUniqueObjectName(Owner, UPointLightComponent::StaticClass(), TEXT("FX_ExhaustLight")));
		ExhaustLight->SetLightColor(GFlameNormal);
		ExhaustLight->SetIntensity(0.f);
		ExhaustLight->SetSourceRadius(6.f);
		ExhaustLight->SetVolumetricScatteringIntensity(0.8f);
		// Well behind the tips: closer in, it burnt a pink-white panel on to the bumper.
		FVector LightLoc = ExhaustCentroid + ExhaustAvgDir * 120.f + FVector(0.f, 0.f, 40.f);
		LightLoc.X = FMath::Min(LightLoc.X, -HalfL - 90.f);   // side pipes sit amidships: keep the light behind the car, off its shadow
		SetupLight(ExhaustLight, LightLoc, FRotator::ZeroRotator, 650.f);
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
		// One layered jet per modelled tip (AI: the two outermost): a card along the exhaust axis turned to the camera
		// (sheath, core, shock diamonds, torn tip are all in the shader) and a soft flare on the pipe mouth, which carries
		// the flame when the chase camera looks straight down the pipe.
		UMaterialInterface* JetBase = ApexAssets::LoadMaterial(GJetMaterialPath);
		if (bPlayer || NumExhausts <= 2)
		{
			for (int32 e = 0; e < NumExhausts; ++e) { JetExhaust.Add(e); }
		}
		else
		{
			int32 Lo = 0, Hi = 0;
			for (int32 e = 1; e < NumExhausts; ++e)
			{
				if (ExhaustLocal[e].Y < ExhaustLocal[Lo].Y) { Lo = e; }
				if (ExhaustLocal[e].Y > ExhaustLocal[Hi].Y) { Hi = e; }
			}
			JetExhaust.Add(Lo);
			if (Hi != Lo) { JetExhaust.Add(Hi); }
		}
		JetFlareMID = UMaterialInstanceDynamic::Create(JetBase, this);
		if (JetFlareMID) { JetFlareMID->SetScalarParameterValue(GParamFlare, 1.f); }
		for (int32 k = 0; k < JetExhaust.Num(); ++k)
		{
			UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(JetBase, this);
			M->SetScalarParameterValue(GParamSeed, 0.37f * (float)k + 0.11f);
			JetMIDs.Add(M);
			UStaticMeshComponent* Card = MakeMeshPart(Plane, M, TEXT("FX_NitroJet"));
			UStaticMeshComponent* Flare = MakeMeshPart(Plane, JetFlareMID, TEXT("FX_NitroFlare"));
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

	// ---- pooled shockwave rings (player 4, AI 1) ----
	Rings.Reset();
	NextRing = 0;
	if (ApexAssets::HasAuthoredMaterial(GShockwaveMI))
	{
		if (UStaticMesh* RingMesh = ApexAssets::LoadMesh(GShockRingMesh))
		{
			const int32 NumRings = bPlayer ? 4 : 1;
			for (int32 k = 0; k < NumRings; ++k)
			{
				UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(GShockwaveMI), this);
				UStaticMeshComponent* C = M ? MakeMeshPart(RingMesh, M, TEXT("FX_ShockRing")) : nullptr;
				if (!C)
				{
					continue;
				}
				C->SetVisibility(false);
				RingMeshes.Add(C);
				RingMIDs.Add(M);
				Rings.AddDefaulted();
			}
		}
	}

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
	ReleasePool(DebrisPool);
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
	JetFlareMID = nullptr;
	JetExhaust.Reset();
	DestroyAll(FlameCones);
	DestroyAll(FlameCores);
	DestroyAll(ShockDiamonds);
	DestroyAll(PlasmaHalos);
	PlasmaHaloMID = nullptr;
	DestroyAll(NitroSheaths);
	SheathExhaust.Reset();
	SheathOuterMID = nullptr;
	SheathCoreMID = nullptr;
	DestroyAll(RingMeshes);
	RingMIDs.Reset();
	Rings.Reset();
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
		if (DebrisPool)
		{
			DebrisPool->SetMaterialColor(Paint);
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
	ShockFlash = FMath::Max(0.f, ShockFlash - Dt / 0.9f);
	PerfectFlash = FMath::Max(0.f, PerfectFlash - Dt / 0.6f);
	BloomBurst = FMath::Max(0.f, BloomBurst - Dt / 0.7f);
	WreckDesat = FMath::FInterpTo(WreckDesat, F.bWrecked ? 0.85f : 0.f, Dt, F.bWrecked ? 10.f : 1.8f);
	SparkBudget = FMath::Min(SparkBudget + Dt * (bBuiltAsPlayer ? 160.f : 50.f), 48.f);

	// ---- transitions ----
	if (!F.bPreview)
	{
		if (F.bAirborne)
		{
			MaxAirTime = FMath::Max(MaxAirTime, Vehicle->GetAirTime());
		}
		else if (bWasAirborne)
		{
			OnLanded(MaxAirTime);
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
	bWasAirborne = F.bAirborne;
	PrevTier = F.Tier;
	bWasWrecked = F.bWrecked;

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
	UpdateRings(Dt);
	if (!F.bPreview)
	{
		UpdateTires(Dt);
		UpdateTrails(Dt);
		UpdateScrape(Dt);
		if (bBuiltAsPlayer)
		{
			UpdateStreaks(Dt);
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
	const FVector Park = F.Location;
	if (FlamePool)  { FlamePool->Tick(Dt, Park); }
	if (SmokePool)  { SmokePool->Tick(Dt, Park); }
	if (SparkPool)  { SparkPool->Tick(Dt, Park); }
	if (DebrisPool) { DebrisPool->Tick(Dt, Park); }
	if (StreakPool) { StreakPool->Tick(Dt, Park); }
	if (SkidPool)   { SkidPool->Tick(Dt, Park); }
	if (TrailPool)  { TrailPool->Tick(Dt, Park); }
}

void UApexVehicleFXComponent::GatherFrameState(float Dt)
{
	AActor* Owner = GetOwner();
	F.ActorXf = Owner->GetActorTransform();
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
			F.Tier = bTiers ? (EApexNitroTier)(1 + ((int32)(Time / 4.f)) % 3) : (F.Tier == EApexNitroTier::Off ? EApexNitroTier::Normal : F.Tier);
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

	// Wreck: lights stutter. Ghost: lights blink with the ghost flash.
	float Flicker = 1.f;
	if (F.bWrecked)
	{
		Flicker = Rand.FRand() < 0.45f ? 0.05f : 0.6f;
	}
	else if (F.bGhosted)
	{
		Flicker = FMath::Sin(Time * 2.f * PI * 10.f) > 0.f ? 1.f : 0.2f;
	}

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
			for (TActorIterator<AApexVehicle> It(GetWorld()); It; ++It)
			{
				const FVector Rel = It->GetActorLocation() - F.Location;
				const float Ahead = (float)FVector::DotProduct(Rel, F.Fwd);
				if (*It == Vehicle || Ahead < 250.f || Ahead > 4100.f || FMath::Abs(FVector::DotProduct(Rel, F.Right)) > 260.f + 0.35f * Ahead)
				{
					continue;
				}
				HeadDipTarget = FMath::Min(HeadDipTarget, FMath::Clamp(FMath::Square((Ahead - 460.f) / 3600.f), 0.08f, 1.f));
			}
		}
		HeadDip = FMath::FInterpTo(HeadDip, HeadDipTarget, Dt, 5.f);
	}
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
	GroundDecal.Update(S);
}

void UApexVehicleFXComponent::UpdateJets(float Dt)
{
	const bool bLit = F.bBurning && !F.bPreview;
	// Lights in ~0.08 s with a small overshoot from the ring / FOV kick, dies back into the pipe in ~0.15 s.
	JetIgnite = FMath::FInterpConstantTo(JetIgnite, bLit ? 1.f : 0.f, Dt, bLit ? 12.f : 7.f);
	JetKick = bLit && F.Tier != LastJetTier ? 1.f : JetKick * FMath::Exp(-5.f * Dt);
	const bool bShow = JetIgnite > 0.01f;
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
	if (bLit && F.Tier != LastJetTier)
	{
		// Normal: nitro blue. Perfect: longer, violet-blue with four crisp diamonds. Shockwave: the longest, magenta-violet.
		const FLinearColor Edge = GetFlameColor(F.Tier, false);
		const FLinearColor Core = GetFlameColor(F.Tier, true);
		const FLinearColor Tip = bPlasma ? Edge : (F.Tier == EApexNitroTier::Normal ? FLinearColor(0.16f, 0.10f, 1.f)
			: F.Tier == EApexNitroTier::Perfect ? FLinearColor(0.55f, 0.10f, 1.f) : FLinearColor(1.f, 0.10f, 0.35f));
		const float Diamonds = bPlasma ? 6.f : (F.Tier == EApexNitroTier::Normal ? 4.f : F.Tier == EApexNitroTier::Perfect ? 5.f : 6.f);
		const float DiamondK = bPlasma ? 0.8f : (F.Tier == EApexNitroTier::Normal ? 0.7f : 1.2f);
		auto Apply = [&](UMaterialInstanceDynamic* M)
		{
			if (!M) { return; }
			M->SetVectorParameterValue(GParamJetCore, Core);
			M->SetVectorParameterValue(GParamJetEdge, Edge);
			M->SetVectorParameterValue(GParamJetTip, Tip);
			M->SetScalarParameterValue(GParamDiamonds, Diamonds);
			M->SetScalarParameterValue(GParamDiamondStrength, DiamondK);
		};
		for (UMaterialInstanceDynamic* M : JetMIDs) { Apply(M); }
		Apply(JetFlareMID);
		LastJetTier = F.Tier;
	}
	if (FMath::Abs(JetIgnite - LastJetIgnite) > 0.02f || (JetIgnite >= 1.f && LastJetIgnite < 1.f))
	{
		for (UMaterialInstanceDynamic* M : JetMIDs) { if (M) { M->SetScalarParameterValue(GParamIgnite, JetIgnite); } }
		if (JetFlareMID) { JetFlareMID->SetScalarParameterValue(GParamIgnite, JetIgnite); }
		LastJetIgnite = JetIgnite;
	}
	if (bLit) { JetTierBlend = FMath::FInterpTo(JetTierBlend, TierBoost(F.Tier), Dt, 9.f); }
	APlayerCameraManager* PCM = CachedCameraManager.Get();
	if (!PCM)
	{
		PCM = UGameplayStatics::GetPlayerCameraManager(this, 0);
		CachedCameraManager = PCM;
	}
	const FVector Eye = PCM ? PCM->GetCameraLocation() : F.Location - F.Fwd * 600.f + F.Up * 200.f;
	const float SpeedK = 0.8f + 0.35f * FMath::Clamp(F.SpeedFrac, 0.f, 1.2f);
	const bool bShock = F.Tier == EApexNitroTier::Shockwave;
	const int32 PerSide = FMath::Max(1, JetExhaust.Num());
	// Many small pipes side by side add up (additive): share the brightness of the pack, not of each pipe.
	const float WidthK = PerSide > 2 ? 0.82f : 1.f;
	// Side pipes: the slipstream bends the jet back along the flank. Straight out, a pair of them reads as wings.
	const float Sweep = 1.9f * FMath::Clamp(F.SpeedFrac * 2.f, 0.f, 1.f);
	auto JetDir = [&](int32 e)
	{
		const FVector D = ExhaustDirWorld(e);
		const bool bStack = ExhaustDirLocal[e].Z > 0.5f;
		return FMath::Abs(ExhaustDirLocal[e].Y) > 0.3f || bStack ? (D - F.Fwd * (bStack ? 0.6f * Sweep : Sweep)).GetSafeNormal(UE_SMALL_NUMBER, D) : D;   // stacks too: straight up they would stand in front of the road
	};
	for (int32 k = 0; k < JetExhaust.Num() && k < JetCards.Num(); ++k)
	{
		const int32 e = JetExhaust[k];
		const float R = ExhaustRadius[e];
		const float SizeK = FMath::Sqrt(R / 5.f);
		const FVector Tip = ExhaustWorld(e);
		const FVector Dir = JetDir(e);
		const float Flick = 1.f + 0.07f * Noise1D(Time * 17.f, 3.1f * (float)k) + 0.05f * Noise1D(Time * 41.f, 3.1f * (float)k + 9.f);
		// A spear when it lights (longer for a moment), then a steady roar.
		const float Len = 185.f * SizeK * JetTierBlend * SpeedK * Flick * (0.2f + 0.8f * JetIgnite) * (1.f + 0.35f * JetKick) * (bPlasma ? 1.1f : 1.f);
		const float Width = R * (bPlasma ? 8.f : 12.5f) * WidthK * (bShock ? 1.25f : 1.f) * (1.f + 0.2f * JetKick);
		const FVector Mid = Tip + Dir * (Len * 0.5f - 2.f);
		const FVector ToEye = (Eye - Mid).GetSafeNormal(UE_SMALL_NUMBER, F.Up);
		if (UStaticMeshComponent* Card = JetCards[k])
		{
			// Card: X along the jet, Y across it, facing the camera as well as an axis-locked plane can.
			const FVector Side = FVector::CrossProduct(ToEye, Dir).GetSafeNormal(UE_SMALL_NUMBER, F.Right);
			const FVector Face = FVector::CrossProduct(Dir, Side);
			Card->SetWorldTransform(FTransform(FRotationMatrix::MakeFromXZ(Dir, Face).ToQuat(), Mid, FVector(Len * 0.01f, Width * 0.01f, 1.f)));
		}
		if (UStaticMeshComponent* Flare = JetFlares[k])
		{
			const FVector ToEyeTip = (Eye - Tip).GetSafeNormal(UE_SMALL_NUMBER, F.Up);
			const float Dia = R * (bPlasma ? 6.0f : 7.0f) * WidthK * (0.8f + 0.2f * JetTierBlend) * Flick;
			Flare->SetWorldTransform(FTransform(FRotationMatrix::MakeFromZX(ToEyeTip, F.Up).ToQuat(), Tip + Dir * (R * 0.9f) + ToEyeTip * (R * 0.8f),
				FVector(Dia * 0.01f, Dia * 0.01f, 1.f)));
		}
	}

	// A few hot flecks torn off the jet (soft additive, short lived).
	if (bLit && FlamePool && F.bNear && NumExhausts > 0)
	{
		FlameAccum += (bBuiltAsPlayer ? FlameEmberRate : FlameEmberRate * 0.35f) * 0.45f * JetTierBlend * Dt;
		while (FlameAccum >= 1.f)
		{
			FlameAccum -= 1.f;
			const int32 Ex = (FlameExhaustToggle++) % NumExhausts;
			const FVector Dir = JetDir(Ex);
			FApexParticleSpawn S;
			S.Location = ExhaustWorld(Ex) + Dir * Rand.FRandRange(50.f, 120.f);
			S.Velocity = F.Velocity * 0.72f + Dir * Rand.FRandRange(200.f, 500.f) + Rand.GetUnitVector() * 60.f;
			S.Life = Rand.FRandRange(0.10f, 0.2f);
			S.Size0 = Rand.FRandRange(4.f, 7.f);
			S.Size1 = 2.f;
			S.Aspect = 4.f;
			S.Color = GetFlameColor(F.Tier, Rand.FRand() < 0.3f);
			S.Color.A = 0.8f;
			S.Align = EApexParticleAlign::Velocity;
			S.FadeIn = 0.f;
			S.FadeOut = 0.7f;
			FlamePool->Spawn(S);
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
		PrevThrottle = F.Throttle;
		return;
	}
	// Lift-off at high revs: a short crackle of pops (unburnt fuel lighting off in the hot pipes).
	const float Rpm = Vehicle->GetEngineRPM01();
	if (PrevThrottle > 0.6f && F.Throttle < 0.25f && Rpm > 0.55f && F.ForwardKmh > 50.f && !F.bAirborne)
	{
		PopsRemaining = Rand.RandRange(2, bBuiltAsPlayer ? 6 : 3);
		NextPopTime = Time + Rand.FRandRange(0.03f, 0.08f);
	}
	if (F.Throttle > 0.5f)
	{
		PopsRemaining = 0;
	}
	PrevThrottle = F.Throttle;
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
	if (FlamePool)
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
		const int32 Count = FMath::Min(bBuiltAsPlayer ? Rand.RandRange(3, 7) : 2, FMath::FloorToInt(SparkBudget));
		SparkBudget -= Count;
		for (int32 k = 0; k < Count; ++k)
		{
			FApexParticleSpawn S;
			S.Location = Tip + Dir * 4.f;
			S.Velocity = F.Velocity + (Dir + Rand.GetUnitVector() * 0.35f).GetSafeNormal() * Rand.FRandRange(450.f, 1000.f) + F.Up * 120.f;
			S.Life = Rand.FRandRange(0.18f, 0.4f);
			S.Size0 = Rand.FRandRange(2.f, 3.5f);
			S.Size1 = 1.f;
			S.Aspect = 3.f;
			S.StretchPerSpeed = 0.012f;
			S.Color = GSparkColor;
			S.GravityZ = -1500.f;
			S.Drag = 1.4f;
			S.GroundZ = F.GroundZ;
			S.Bounce = 0.3f;
			S.Align = EApexParticleAlign::Velocity;
			S.FadeIn = 0.f;
			S.FadeOut = 0.4f;
			SparkPool->Spawn(S);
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
			// Side pipes: the flames are out by the sills, so a pool of light between them must stay faint.
			const bool bSidePipes = NumExhausts > 0 && FMath::Abs(ExhaustLocal[0].Y) > HalfW * 0.75f;
			I = (bSidePipes ? 16.f : 34.f) * TierBoost(F.Tier) * Flick;
			C = GetFlameColor(F.Tier, false);
		}
		I += 90.f * PopFlash * PopFlash;
		if (FMath::Abs(I - LastExhaustLightI) > 0.5f)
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
	if (!FlamePool || !F.bNear || NumExhausts == 0)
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
	const int32 SmokeMode = CVarSmoke.GetValueOnGameThread();
	for (int32 i = 0; i < 4; ++i)
	{
		const bool bForced = SmokeMode == 2 && bBuiltAsPlayer && i >= 2;
		if (!Vehicle->IsWheelSkidding(i) && !bForced)
		{
			bSkidActive[i] = false;
			SmokeAccum[i] = 0.f;
			continue;
		}
		const float Spin = Motion && i < Motion->Num() ? Motion->Get(i).Slip : 0.f;
		const float Slide = FMath::Sqrt(Spin * Spin + Side * Side);
		const float Work = bForced ? 1.f : SmoothStepF(200.f, 950.f, Slide);
		const float Intensity = FMath::Clamp(0.35f + 0.65f * Work, 0.f, 1.f);
		const FVector Contact = Vehicle->GetWheelContactPoint(i);

		// --- smoke: torn off the back of the contact patch, thrown the way the tread runs, left hanging low over the road ---
		if (SmokePool && SmokeMode != 0 && F.bNear && Work > 0.04f && Lod > 0.05f)
		{
			// At speed the same smoke is laid along more road: more, wider and thinner puffs, or the trail falls apart into balls.
			const float Fast = FMath::Clamp((F.SpeedCms - 800.f) / 3000.f, 0.f, 1.f);
			SmokeAccum[i] += SmokeRatePerWheel * (1.f + 1.3f * Fast) * Lod * FMath::Lerp(0.35f, 1.f, Work) * Dt;
			while (SmokeAccum[i] >= 1.f)
			{
				SmokeAccum[i] -= 1.f;
				const FVector P = Contact - F.Fwd * Rand.FRandRange(10.f, 45.f) + F.Right * Rand.FRandRange(-14.f, 14.f) + F.Up * Rand.FRandRange(8.f, 22.f)
					- F.Velocity * (Dt * Rand.FRand());   // spread along this frame's travel: no beads at speed
				const FVector V = F.Velocity * Rand.FRandRange(0.22f, 0.36f) - F.Fwd * FMath::Clamp(Spin, -300.f, 900.f) * 0.32f
					+ F.Right * Rand.FRandRange(-70.f, 70.f) + F.Up * Rand.FRandRange(15.f, 60.f);
				FLinearColor C = GSmokeColor;
				C.A = FMath::Lerp(0.16f, bNightTrackFX ? 0.62f : 0.48f, Work) * (1.f - 0.4f * Fast);
				SpawnPuff(P, V, Rand.FRandRange(0.65f, 1.15f) * FMath::Lerp(0.7f, 1.f, Work) * (1.f - 0.15f * Fast), Rand.FRandRange(45.f, 65.f) * (1.f + 1.1f * Fast),
					Rand.FRandRange(200.f, 320.f) * FMath::Lerp(0.65f, 1.f, Work), C, 38.f, 1.7f);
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
				const FVector GroundUp = F.Up; // car up approximates the road normal
				FApexParticleSpawn S;
				S.Location = (Contact + SkidLast[i]) * 0.5f + GroundUp * 2.5f;
				S.Life = bBuiltAsPlayer ? SkidMarkLife : SkidMarkLife * 0.55f;
				S.Size0 = S.Size1 = SkidMarkWidth;
				S.Aspect = (Len + 4.f) / SkidMarkWidth; // tiny overlap hides seams
				S.Align = EApexParticleAlign::Fixed;
				S.Rotation = FRotationMatrix::MakeFromXZ(Dir, GroundUp).ToQuat();
				S.Color = FLinearColor(0.01f, 0.01f, 0.012f, 0.75f * FMath::Max(Intensity, 0.5f));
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
		Key = SunColor * (0.42f * White);
		Ambient = FLinearColor(0.095f, 0.10f, 0.125f) * White;
	}
	MID->SetVectorParameterValue(GParamKeyColor, Key);
	MID->SetVectorParameterValue(GParamAmbientColor, Ambient);
}

void UApexVehicleFXComponent::UpdateSmokeView()
{
	if (!SmokePool || SmokePool->GetNumAlive() == 0)
	{
		return;
	}
	APlayerCameraManager* PCM = CachedCameraManager.Get();
	if (!PCM)
	{
		PCM = UGameplayStatics::GetPlayerCameraManager(this, 0);
		CachedCameraManager = PCM;
	}
	if (!PCM)
	{
		return;
	}
	const FRotationMatrix View(PCM->GetCameraRotation());
	SmokePool->SetView(PCM->GetCameraLocation(), View.GetUnitAxis(EAxis::Z));
	if (UMaterialInstanceDynamic* MID = SmokePool->GetMID())
	{
		if (!bSmokeLit)
		{
			SetupSmokeLight(MID);
			bSmokeLit = true;
		}
		MID->SetVectorParameterValue(GParamKeyView, FLinearColor((float)FVector::DotProduct(SmokeKeyDir, View.GetUnitAxis(EAxis::Y)),
			(float)FVector::DotProduct(SmokeKeyDir, View.GetUnitAxis(EAxis::Z)), -(float)FVector::DotProduct(SmokeKeyDir, View.GetUnitAxis(EAxis::X)), 0.f));
	}
}

void UApexVehicleFXComponent::SpawnPuff(const FVector& Loc, const FVector& Vel, float Life, float Size0, float Size1, const FLinearColor& Color, float Rise, float Drag, float FadeIn)
{
	if (!SmokePool)
	{
		return;
	}
	FApexParticleSpawn S;
	S.Location = Loc;
	S.Velocity = Vel;
	S.Life = Life;
	S.Size0 = Size0 * 1.35f;      // the puff fills about three quarters of its card
	S.Size1 = Size1 * 1.35f;
	S.Color = Color;
	S.GravityZ = Rise;
	S.Drag = Drag;
	S.GroundZ = F.GroundZ > -1.0e8f ? F.GroundZ + 6.f : -1.0e9f;
	S.Align = EApexParticleAlign::Camera;
	S.RollRad = Rand.FRandRange(0.f, 2.f * PI);
	S.SpinDegPerSec = Rand.FRandRange(-28.f, 28.f);
	S.Variant = (SmokeVariant++) & 3;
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
	for (UApexParticlePool* Pool : { FlamePool.Get(), SmokePool.Get(), SparkPool.Get(), DebrisPool.Get(), StreakPool.Get(), SkidPool.Get(), TrailPool.Get() })
	{
		if (Pool) { Pool->Clear(); }
	}
	for (UStaticMeshComponent* C : JetCards) { if (C) { C->SetVisibility(false); } }
	for (UStaticMeshComponent* C : JetFlares) { if (C) { C->SetVisibility(false); } }
	for (UStaticMeshComponent* C : RingMeshes) { if (C) { C->SetVisibility(false); } }
	if (HeatShimmer) { HeatShimmer->SetVisibility(false); }
	bJetsVisible = false;
	LastJetIgnite = -1.f;
	LastShimmer = -1.f;
}

void UApexVehicleFXComponent::TickWarmUp()
{
	// One of everything, above the roof where the occlusion test lets it through, with nothing in it to see.
	const FVector P = F.Location + F.Up * (HalfH + 60.f);
	for (UApexParticlePool* Pool : { FlamePool.Get(), SmokePool.Get(), SparkPool.Get(), DebrisPool.Get(), StreakPool.Get(), SkidPool.Get(), TrailPool.Get() })
	{
		if (!Pool || Pool->GetNumAlive() > 0)
		{
			continue;
		}
		FApexParticleSpawn S;
		S.Location = P;
		S.Life = 0.5f;
		S.Size0 = S.Size1 = Pool == DebrisPool ? 0.05f : 4.f;    // debris is opaque: too small to cover a pixel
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
	for (int32 i = 0; i < RingMeshes.Num(); ++i)
	{
		if (RingMIDs.IsValidIndex(i) && RingMIDs[i]) { RingMIDs[i]->SetScalarParameterValue(GParamStrength, 0.f); }
		Show(RingMeshes[i], false);
	}
	if (HeatShimmer && ShimmerMID)
	{
		ShimmerMID->SetScalarParameterValue(GParamShimmerAmount, 0.f);
		Show(HeatShimmer, false);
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

void UApexVehicleFXComponent::SpawnMeshRing(bool bVertical, float RadiusFrom, float RadiusTo, float Life, const FLinearColor& Tint, float Strength)
{
	if (Rings.Num() == 0 || RingMeshes.Num() != Rings.Num() || (!bBuiltAsPlayer && !F.bNear))
	{
		return;
	}
	const int32 Index = NextRing;
	NextRing = (NextRing + 1) % Rings.Num();
	FRingFX& R = Rings[Index];
	R.Age = 0.f;
	R.Life = FMath::Max(Life, 0.05f);
	R.R0 = RadiusFrom;
	R.R1 = RadiusTo;
	R.Strength = Strength;
	R.LastFade = -1.f;
	R.bVertical = bVertical;
	R.bActive = true;
	UStaticMeshComponent* C = RingMeshes[Index];
	if (bVertical)
	{
		// A disc standing just behind the car, facing back down the road (the chase cam looks through it).
		const FVector Loc = ExhaustCentroid + ExhaustAvgDir * 30.f;
		C->SetRelativeLocationAndRotation(FVector(Loc.X, 0.f, FMath::Max((float)Loc.Z, BottomZ + HalfH * 0.5f)),
			FRotationMatrix::MakeFromZ(FVector(-1.f, 0.f, 0.f)).ToQuat());
	}
	else
	{
		C->SetRelativeLocationAndRotation(FVector(0.f, 0.f, BottomZ + 12.f), FQuat::Identity);
	}
	C->SetRelativeScale3D(FVector(RadiusFrom * 0.01f, RadiusFrom * 0.01f, 1.f));
	if (UMaterialInstanceDynamic* M = RingMIDs[Index])
	{
		M->SetVectorParameterValue(GParamTint, Tint);
		M->SetScalarParameterValue(GParamStrength, Strength);
		M->SetScalarParameterValue(GParamFade, 1.f);
	}
	C->SetVisibility(true);
}

void UApexVehicleFXComponent::UpdateRings(float Dt)
{
	for (int32 i = 0; i < Rings.Num() && i < RingMeshes.Num(); ++i)
	{
		FRingFX& R = Rings[i];
		if (!R.bActive)
		{
			continue;
		}
		R.Age += Dt;
		const float U = R.Age / R.Life;
		if (U >= 1.f)
		{
			R.bActive = false;
			RingMeshes[i]->SetVisibility(false);
			continue;
		}
		// Fast out, slow settle; the lip fades as it spreads.
		const float Grow = 1.f - FMath::Pow(1.f - U, 2.6f);
		const float Radius = FMath::Lerp(R.R0, R.R1, Grow);
		RingMeshes[i]->SetRelativeScale3D(FVector(Radius * 0.01f, Radius * 0.01f, 1.f));
		const float Fade = FMath::Pow(1.f - U, 1.4f);
		if (FMath::Abs(Fade - R.LastFade) > 0.02f && RingMIDs.IsValidIndex(i) && RingMIDs[i])
		{
			RingMIDs[i]->SetScalarParameterValue(GParamFade, Fade);
			R.LastFade = Fade;
		}
	}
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
	const float Width = bBuiltAsPlayer ? 2.6f : 6.f;
	const float MinSeg = bBuiltAsPlayer ? 35.f : 70.f;
	FLinearColor C = FMath::Lerp(GTrailColor, FLinearColor(1.f, 0.25f, 0.2f), BrakeLevel * 0.4f);
	C.A = Intensity * (bBuiltAsPlayer ? 0.10f : 0.35f);   // a hint: at full strength two red rails run from the bumper to the lens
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
	if (F.bWrecked || !SparkPool || (!bBuiltAsPlayer && !F.bNear))
	{
		return;
	}
	// A rooster tail of sparks streaming back off the contact patch while the car grinds along a wall.
	const FVector P = F.ActorXf.TransformPosition(ScrapeLocal);
	const FVector N = F.ActorXf.TransformVectorNoScale(ScrapeNormalLocal);
	ScrapeAccum += (bBuiltAsPlayer ? 160.f : 60.f) * ScrapeStrength * Dt;
	const int32 Count = FMath::Min(FMath::FloorToInt(ScrapeAccum), FMath::FloorToInt(SparkBudget));
	ScrapeAccum -= (float)FMath::FloorToInt(ScrapeAccum);
	SparkBudget -= (float)FMath::Max(Count, 0);
	for (int32 k = 0; k < Count; ++k)
	{
		FApexParticleSpawn S;
		S.Location = P + Rand.GetUnitVector() * 8.f + F.Fwd * Rand.FRandRange(-40.f, 20.f);
		S.Velocity = F.Velocity * Rand.FRandRange(0.4f, 0.7f) + N * Rand.FRandRange(80.f, 380.f)
			+ F.Up * Rand.FRandRange(60.f, 380.f) + Rand.GetUnitVector() * 160.f;
		S.Life = Rand.FRandRange(0.18f, 0.42f);
		S.Size0 = Rand.FRandRange(2.5f, 4.5f);
		S.Size1 = 1.f;
		S.Aspect = 3.f;
		S.StretchPerSpeed = 0.014f;
		S.Color = (k & 3) == 0 ? FLinearColor(1.f, 0.9f, 0.6f) : GSparkColor;
		S.GravityZ = -1500.f;
		S.Drag = 1.1f;
		S.GroundZ = F.GroundZ;
		S.Bounce = 0.3f;
		S.Align = EApexParticleAlign::Velocity;
		S.FadeIn = 0.f;
		S.FadeOut = 0.4f;
		SparkPool->Spawn(S);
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

void UApexVehicleFXComponent::SpawnSparks(const FVector& Location, const FVector& Normal, float Strength01)
{
	if (!SparkPool || (!bBuiltAsPlayer && !F.bNear))
	{
		return;
	}
	const float Str = FMath::Clamp(Strength01, 0.f, 1.f);
	const int32 Count = FMath::Min(FMath::RoundToInt(4.f + 26.f * Str), FMath::FloorToInt(SparkBudget));
	if (Count <= 0)
	{
		return;
	}
	SparkBudget -= Count;
	const FVector N = Normal.GetSafeNormal(UE_SMALL_NUMBER, F.Up);
	for (int32 k = 0; k < Count; ++k)
	{
		FApexParticleSpawn S;
		S.Location = Location + Rand.GetUnitVector() * 6.f;
		S.Velocity = F.Velocity * 0.35f + N * Rand.FRandRange(100.f, 500.f) + Rand.GetUnitVector() * Rand.FRandRange(250.f, 700.f) * (0.6f + 0.6f * Str) + F.Up * 200.f;
		S.Life = Rand.FRandRange(0.25f, 0.6f);
		S.Size0 = Rand.FRandRange(3.f, 5.f);
		S.Size1 = 1.5f;
		S.Aspect = 3.f;
		S.StretchPerSpeed = 0.012f;
		S.Color = GSparkColor;
		S.GravityZ = -1600.f;
		S.Drag = 1.2f;
		S.GroundZ = F.GroundZ;
		S.Bounce = 0.35f;
		S.Align = EApexParticleAlign::Velocity;
		S.FadeIn = 0.f;
		S.FadeOut = 0.4f;
		SparkPool->Spawn(S);
	}
}

void UApexVehicleFXComponent::SpawnDebris(int32 Count, const FVector& Origin, float Speed)
{
	if (!DebrisPool || (!bBuiltAsPlayer && !F.bNear))
	{
		return;
	}
	for (int32 k = 0; k < Count; ++k)
	{
		FApexParticleSpawn S;
		S.Location = Origin + Rand.GetUnitVector() * 40.f;
		S.Velocity = F.Velocity * 0.5f + Rand.GetUnitVector() * Speed * Rand.FRandRange(0.5f, 1.f) + F.Up * Rand.FRandRange(250.f, 650.f);
		S.Life = Rand.FRandRange(1.4f, 2.2f);
		const float Sz = Rand.FRandRange(10.f, 28.f);
		S.Size0 = S.Size1 = Sz;
		S.Aspect = Rand.FRandRange(1.f, 2.2f);
		S.Color = BuiltPaint;
		S.GravityZ = -1800.f;
		S.Drag = 0.4f;
		S.GroundZ = F.GroundZ > -1.0e8f ? F.GroundZ : Origin.Z - HalfH - 30.f;
		S.Bounce = 0.3f;
		S.Align = EApexParticleAlign::Tumble;
		S.Rotation = FQuat(Rand.GetUnitVector(), Rand.FRandRange(0.f, 2.f * PI));
		S.SpinAxis = Rand.GetUnitVector();
		S.SpinDegPerSec = Rand.FRandRange(200.f, 900.f);
		S.FadeIn = 0.f;
		S.FadeOut = 0.25f;
		DebrisPool->Spawn(S);
	}
}

void UApexVehicleFXComponent::SpawnRing(UApexParticlePool* Pool, int32 Segments, float Speed, float Thickness, float HeightOffset, float Life)
{
	if (!Pool)
	{
		return;
	}
	// Ring in the car's ground plane; each segment stays tangent while the ring expands.
	const FVector Center = F.Location + F.Up * (BottomZ + HeightOffset);
	for (int32 k = 0; k < Segments; ++k)
	{
		const float A = (float)k / Segments * 2.f * PI;
		const FVector Dir = F.Fwd * FMath::Cos(A) + F.Right * FMath::Sin(A);
		const FVector Tangent = FVector::CrossProduct(F.Up, Dir);
		FApexParticleSpawn S;
		S.Location = Center + Dir * 160.f;
		S.Velocity = F.Velocity + Dir * Speed;
		S.Drag = 3.f;
		S.Life = Life;
		S.Size0 = Thickness;
		S.Size1 = Thickness * 3.f;
		S.Aspect = 4.f;
		S.Align = EApexParticleAlign::Fixed;
		S.Rotation = FRotationMatrix::MakeFromXZ(Tangent, F.Up).ToQuat();
		S.Color = FLinearColor(Accent.R, Accent.G, Accent.B, 0.9f);
		S.FadeIn = 0.f;
		S.FadeOut = 0.5f;
		Pool->Spawn(S);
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
	{
		const FLinearColor ShockTint = FMath::Lerp(FLinearColor(1.f, 0.025f, 0.67f), GetFlameColor(EApexNitroTier::Shockwave, false), 0.3f) * 1.3f;
		// The ground ring goes last: AI cars pool a single ring, so the last spawn is the one they keep, and the wide
		// ring across the road is what reads from a distance.
		SpawnMeshRing(true, 60.f, 600.f, 0.42f, ShockTint, 3.2f);
		SpawnMeshRing(false, 150.f, 1800.f, 0.6f, ShockTint, 3.f);
	}

	if (bBuiltAsPlayer || F.bNear)
	{
		// The mesh rings carry the blast. The old particle ring came apart into separate blobs as it grew, and its spark
		// fountain rose through the bodywork; it stays only for builds without the ring mesh.
		if (Rings.Num() == 0)
		{
			SpawnRing(StreakPool ? StreakPool.Get() : SparkPool.Get(), bBuiltAsPlayer ? 56 : 32, 5200.f, 22.f, 25.f, 0.6f);
		}
		SpawnFlameBurst(bBuiltAsPlayer ? 18 : 8, 1.6f);

		if (SmokePool)
		{
			const int32 Puffs = bBuiltAsPlayer ? 14 : 6;
			for (int32 k = 0; k < Puffs; ++k)
			{
				const float A = (float)k / Puffs * 2.f * PI;
				const FVector Dir = F.Fwd * FMath::Cos(A) + F.Right * FMath::Sin(A);
				FLinearColor C = FMath::Lerp(GSmokeColor, Accent, 0.25f);
				C.A = 0.4f;
				SpawnPuff(F.Location + F.Up * (BottomZ + 25.f) + Dir * 120.f, F.Velocity * 0.5f + Dir * Rand.FRandRange(1200.f, 1800.f),
					Rand.FRandRange(0.6f, 1.0f), 80.f, Rand.FRandRange(280.f, 400.f), C, 20.f, 3.5f, 0.05f);
			}
		}
	}

	if (bBuiltAsPlayer)
	{
		BloomBurst = 1.f;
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
	// Shockwave burst: a ring blown back off the tail plus a flat one racing out across the road.
	const FLinearColor PerfectTint = FMath::Lerp(GetFlameColor(EApexNitroTier::Perfect, false), FLinearColor::White, 0.25f);
	SpawnMeshRing(true, 50.f, 400.f, 0.42f, PerfectTint, 2.5f);
	SpawnMeshRing(false, 120.f, 1000.f, 0.5f, PerfectTint, 3.f);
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
	SpawnDebris(bBuiltAsPlayer ? 8 : 4, Front, 600.f);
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

	SparkBudget = FMath::Max(SparkBudget, 48.f);
	SpawnSparks(F.Location, F.Up, 1.f);
	SpawnDebris(bBuiltAsPlayer ? 22 : 12, F.Location, 900.f);
	if (SmokePool && (bBuiltAsPlayer || F.bNear))
	{
		for (int32 k = 0; k < (bBuiltAsPlayer ? 14 : 7); ++k)
		{
			SpawnPuff(F.Location + Rand.GetUnitVector() * 80.f, F.Velocity * 0.3f + Rand.GetUnitVector() * 300.f + F.Up * 150.f,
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
	const float GroundZ = F.GroundZ > -1.0e8f ? F.GroundZ : F.Location.Z + BottomZ;

	if (SmokePool && (bBuiltAsPlayer || F.bNear))
	{
		const int32 Count = bBuiltAsPlayer ? FMath::RoundToInt(8.f + 12.f * Sev) : FMath::RoundToInt(4.f + 5.f * Sev);
		for (int32 k = 0; k < Count; ++k)
		{
			const float A = Rand.FRandRange(0.f, 2.f * PI);
			const FVector Dir = F.Fwd * FMath::Cos(A) + F.Right * FMath::Sin(A);
			FVector P = F.Location + Dir * Rand.FRandRange(80.f, HalfL);
			P.Z = GroundZ + 25.f;
			FLinearColor C = bNightTrackFX ? GSmokeColor : GDustColor;
			C.A = 0.45f;
			SpawnPuff(P, Dir * Rand.FRandRange(250.f, 650.f) * (0.6f + Sev) + F.Up * Rand.FRandRange(30.f, 120.f) + F.Velocity * 0.3f,
				Rand.FRandRange(0.7f, 1.2f), 80.f, Rand.FRandRange(260.f, 420.f) * (0.7f + 0.3f * Sev), C, 20.f, 2.8f, 0.06f);
		}
	}
	if (Sev > 0.45f)
	{
		// Bottoming out: sparks from under the chassis, and a faint impact ring across the road.
		SpawnSparks(FVector(F.Location.X, F.Location.Y, GroundZ + 5.f), F.Up, Sev);
		SpawnSparks(F.Location + F.Fwd * HalfL * 0.6f + F.Up * BottomZ, F.Up, Sev * 0.7f);
		SpawnMeshRing(false, 120.f, 500.f + 700.f * Sev, 0.4f, FMath::Lerp(Accent, FLinearColor::White, 0.3f), 2.f + 2.f * Sev);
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
		SpawnMeshRing(true, 30.f, 210.f, 0.28f, GetFlameColor(EApexNitroTier::Normal, false), 2.f); // ignition puff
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
			SpawnRing(StreakPool, 24, 1800.f, 10.f, HalfH, 0.45f); // trick halo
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
		SpawnMeshRing(true, 30.f, 230.f, 0.3f, FMath::Lerp(Accent, FLinearColor::White, 0.3f), 1.2f);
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
	// Respawn shimmer: a quick accent halo, and a soft whoosh for the player.
	GatherFrameState(0.016f);
	SpawnRing(StreakPool, bBuiltAsPlayer ? 32 : 16, 1400.f, 12.f, 20.f, 0.5f);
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
	const bool bGroundContact = FVector::DotProduct(N, F.Up) > 0.7f;

	// Speed along the contact surface (scraping a wall).
	const FVector Vel = F.Velocity;
	const FVector Tangential = Vel - N * FVector::DotProduct(Vel, N);
	const float ScrapeKmh = (float)Tangential.Size() * ApexConst::CmsToKmh;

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
	if (ScrapeKmh > 30.f && Dv < 900.f && !F.bWrecked)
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
