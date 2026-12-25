// NEON APEX — world life (world pass, Agent D): actor, MPC driver, light pool, crowds, steam, rain, rotators.
// Traffic and flights are in ApexWorldLifeMovers.cpp.
//
// Coordinates: X east, Y south, Z up (cm). Every ISM sits at the origin with absolute transforms, so instance
// transforms are world transforms (the rain ISM is the exception: it follows the camera).
#include "ApexWorldLife.h"
#include "ApexAssetRegistry.h"
#include "ApexCatalog.h"
#include "ApexScenery.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexTypes.h"
#include "ApexVehicle.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneComponent.h"
#include "Components/SpotLightComponent.h"
#include "GameFramework/Pawn.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Camera/PlayerCameraManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Stats/Stats.h"
#include "UObject/ConstructorHelpers.h"

DECLARE_STATS_GROUP(TEXT("ApexLife"), STATGROUP_ApexLife, STATCAT_Advanced);
DECLARE_CYCLE_STAT(TEXT("ApexLife Tick"), STAT_ApexLifeTick, STATGROUP_ApexLife);

static TAutoConsoleVariable<int32> CVarApexWorldLife(
	TEXT("apex.World.Life"), 1,
	TEXT("World life (side traffic, drones, flights, crowds, steam, rain, pooled lights). 0 hides it all."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarApexWorldRain(
	TEXT("apex.World.Rain"), -1,
	TEXT("Rain: -1 auto (on with -ApexRain or when the game asks), 0 off, 1 on."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarApexWorldCheapBatches(
	TEXT("apex.World.CheapBatches"), 1,
	TEXT("1: moving city batches (side traffic, flights, drone show, rain) send only their new instance transforms. ")
	TEXT("0: the old path, which rebuilt each batch's render proxy and buffers every frame (A/B)."),
	ECVF_Default);

bool ApexLife::CheapBatches()
{
	return CVarApexWorldCheapBatches.GetValueOnGameThread() != 0;
}

static TAutoConsoleVariable<int32> CVarApexWorldLightPool(
	TEXT("apex.World.LightPool"), 24,
	TEXT("Pooled unshadowed point lights that show the lamps and signs around the camera at night. 0 turns them off."),
	ECVF_Default);

static TAutoConsoleVariable<float> CVarApexWorldHeroLight(
	TEXT("apex.World.HeroLight"), 1.f,
	TEXT("Night: strength of the key and rim light on the player's car (they touch nothing else). 0 turns them off."),
	ECVF_Default);

// Per-feature switches, read when the world is built (useful to bisect a rendering or perf problem).
static TAutoConsoleVariable<int32> CVarApexWorldFlights(
	TEXT("apex.World.Flights"), 1,
	TEXT("Flights (traffic drones, airships, helicopters, balloons, birds, dust devils, metro train). 0 skips them. Read at world build."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarApexWorldDroneShow(
	TEXT("apex.World.DroneShow"), 1,
	TEXT("Harbor night drone show over the bay. 0 skips it. Read at world build."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarApexWorldSearchlights(
	TEXT("apex.World.Searchlights"), 1,
	TEXT("Harbor night searchlight beams on the landmark spire. 0 skips them. Read at world build."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarApexWorldSteam(
	TEXT("apex.World.Steam"), 1,
	TEXT("Steam plumes over the street vents. 0 hides them (runtime)."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarApexWorldSteamDebug(
	TEXT("apex.World.SteamDebug"), 0,
	TEXT("Diagnostic: 1 at world build adds one steam plume that stays 12 m in front of the camera (tells material from placement)."),
	ECVF_Default);

namespace ApexLifeTuning
{
	inline const TCHAR* MPCPath = TEXT("/Game/NeonApex/Materials/World/MPC_ApexWorld.MPC_ApexWorld");
	inline const FName MPCNames[5] = { FName(TEXT("Wetness")), FName(TEXT("RainAmount")), FName(TEXT("NeonPulse")), FName(TEXT("CrowdExcite")), FName(TEXT("WindStrength")) };
	enum EMPC : int32 { MPCWetness = 0, MPCRain, MPCPulse, MPCCrowd, MPCWind };

	// The pool's window: a circle whose centre runs ahead of the camera. A light's strength is a function of where the camera
	// is and of nothing else, so the road never pumps: it is full from 115 m ahead to 25 m behind and gone at 160 m.
	constexpr float PoolAhead = 4500.f;
	constexpr float PoolRadius = 11500.f;
	constexpr float PoolFull = 7100.f;
	constexpr float PoolEaseSeconds = 0.5f;
	constexpr float LampLux = 34.f;                // most light one lamp puts on the road under it
	constexpr float RoadLux = 58.f;                // most light the road gets in one place
	constexpr float HeroKeyCd = 1000.f, HeroRimCd = 1400.f;
	constexpr float RescoreSeconds = 0.2f;
	constexpr int32 MaxPoolLights = 64;
	constexpr int32 MaxInstanceUpdates = 1500;     // per frame, all movers + traffic
	constexpr double TickBudgetMs = 0.4;
	constexpr float RainHalfSize = 2000.f;         // 40 x 40 m
	constexpr float RainHeight = 2000.f;           // 20 m
	constexpr int32 RainCount = 4000;
	constexpr int32 SteamMaxVents = 300;
	constexpr float SteamCullCm = 22000.f;         // a 4-5 m plume is ~20 px tall at 220 m (1080p, 67% TSR)
	constexpr float SteamTintRange = 2500.f;       // light anchors within 25 m tint a plume
	constexpr int32 SteamCDFloats = ApexWorldCD::Num + 3;   // + plume centre (world X, Y, Z)

	inline float Smooth01(float X)
	{
		X = FMath::Clamp(X, 0.f, 1.f);
		return X * X * (3.f - 2.f * X);
	}
}

TWeakObjectPtr<AApexWorldLife> AApexWorldLife::Cached;

// =================================================================================================== actor

AApexWorldLife::AApexWorldLife()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics;

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Static);
	RootComponent = Root;

	// Constructor references so the basic shapes cook with the game.
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereFinder(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> ConeFinder(TEXT("/Engine/BasicShapes/Cone.Cone"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> PlaneFinder(TEXT("/Engine/BasicShapes/Plane.Plane"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylinderFinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	CubeMesh = CubeFinder.Object;
	SphereMesh = SphereFinder.Object;
	ConeMesh = ConeFinder.Object;
	PlaneMesh = PlaneFinder.Object;
	CylinderMesh = CylinderFinder.Object;
}

AApexWorldLife* AApexWorldLife::Find(const UObject* WorldContext)
{
	UWorld* World = GEngine ? GEngine->GetWorldFromContextObject(WorldContext, EGetWorldErrorMode::ReturnNull) : nullptr;
	if (!World)
	{
		return nullptr;
	}
	if (AApexWorldLife* C = Cached.Get())
	{
		if (C->GetWorld() == World && IsValid(C))
		{
			return C;
		}
	}
	TActorIterator<AApexWorldLife> It(World);
	if (!It)
	{
		return nullptr;
	}
	Cached = *It;
	return *It;
}

void AApexWorldLife::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (Cached.Get() == this)
	{
		Cached.Reset();
	}
	Super::EndPlay(EndPlayReason);
}

void AApexWorldLife::SetRainEnabled(bool bEnable)
{
	bRainRequested = bEnable;
}

void AApexWorldLife::SetLensClearance(const FVector& Lens, const FVector& Subject, float LensRadiusCm, float LineRadiusCm)
{
	bLensClear = LensRadiusCm > 0.f || LineRadiusCm > 0.f;
	LensLoc = Lens;
	LensSubject = Subject;
	LensRadius = FMath::Max(0.f, LensRadiusCm);
	LensLineRadius = FMath::Max(0.f, LineRadiusCm);
}

void AApexWorldLife::ClearLensClearance()
{
	if (bLensClear && NumLensHidden > 0)
	{
		UE_LOG(LogApex, Display, TEXT("ApexLife: lens clearance kept %d flyer / car updates out of the shot"), NumLensHidden);
	}
	bLensClear = false;
	NumLensHidden = 0;
}

void AApexWorldLife::LogLightPool(const FVector& View, const TCHAR* Tag) const
{
	int32 Lit = 0;
	for (const ApexLife::FPoolLight& P : PoolLights)
	{
		if (!P.Light || !PoolSources.IsValidIndex(P.Source))
		{
			continue;
		}
		const ApexLife::FPoolSource& S = PoolSources[P.Source];
		UE_LOG(LogApex, Log, TEXT("ApexLife: pool %s: anchor %d at %.1f m, %.0f cd (now %.0f), radius %.0f m, colour %s"), Tag, S.Anchor,
			FVector::Dist(S.Loc, View) / 100.f, S.Intensity, P.Light->Intensity, S.Radius / 100.f, *S.Color.ToString());
		++Lit;
	}
	UE_LOG(LogApex, Log, TEXT("ApexLife: pool %s: %d lit"), Tag, Lit);
}

bool AApexWorldLife::BlocksLens(const FVector& C, float R) const
{
	if (!bLensClear)
	{
		return false;
	}
	if (FVector::DistSquared(C, LensLoc) < FMath::Square(LensRadius + R))
	{
		return true;
	}
	return LensLineRadius > 0.f && FMath::PointDistToSegment(C, LensLoc, LensSubject) < LensLineRadius + R;
}

// =================================================================================================== init

void AApexWorldLife::Init(const AApexTrack* Track, const FApexWorldAnchors& InAnchors, UApexAssetRegistry* Registry)
{
	const double T0 = FPlatformTime::Seconds();
	UWorld* World = GetWorld();
	if (!Track || !Track->IsBuilt() || !Track->GetLayout() || !World)
	{
		UE_LOG(LogApex, Warning, TEXT("ApexLife: Init skipped (track not built)"));
		return;
	}

	// Re-init: drop everything from a previous build.
	for (UActorComponent* C : Generated)
	{
		if (C)
		{
			C->DestroyComponent();
		}
	}
	Generated.Reset();
	Materials.Reset();
	Batches.Reset();
	NamedBatches.Reset();
	PoolLights.Reset();
	PoolSources.Reset();
	HeroKey = nullptr;
	HeroRim = nullptr;
	HeroCar.Reset();
	Lanes.Reset();
	NearLanes.Reset();
	FlightPaths.Reset();
	Movers.Reset();
	Parts.Reset();
	for (TArray<FVector>& F : ShowFormations)
	{
		F.Reset();
	}
	for (TArray<FLinearColor>& F : ShowColors)
	{
		F.Reset();
	}
	HeliRoot = nullptr;
	HeliBeamPivot = nullptr;
	bHeliPlaced = false;
	ShowBatch = RainBatch = TrafficShadowBatch = TrafficLightBatch = FlightGlowBatch = SteamBatch = INDEX_NONE;
	SteamDebugBatches.Reset();
	bSteamVisible = true;
	bSteamDebugLogged = false;
	ShowFormation = -1;
	NumCars = NumTrailCars = NumTrailLanes = NumDrones = NumFlights = NumCrowd = NumSteam = NumRain = NumSearchlights = 0;
	LaneCursor = 0;

	TrackPtr = Track;
	WorldAnchors = InAnchors;
	AssetRegistry = Registry ? Registry : UApexAssetRegistry::Get(this);
	const FApexTrackLayout* Layout = Track->GetLayout();
	bHarbor = Layout->Style == EApexSceneryStyle::Harbor;
	bNight = Track->GetTheme().bNight;
	Density = FMath::Clamp(ApexWorldFlags::GetWorldDensity(), 0.1f, 2.f);
	Seed = GetTypeHash(Track->GetTrackId()) ^ 0x4C494645u;
	StartTime = World->GetTimeSeconds();
	bRainRequested = bRainRequested || FParse::Param(FCommandLine::Get(), TEXT("ApexRain"));

	InitMPC();
	bInitialized = true;

	if (CVarApexWorldLife.GetValueOnGameThread() == 0)
	{
		UE_LOG(LogApex, Log, TEXT("ApexLife: apex.World.Life 0, only the MPC driver runs"));
		bLifeVisible = false;
		return;
	}

	InitLightPool();
	InitCarTypes();
	BuildTraffic();
	if (CVarApexWorldFlights.GetValueOnGameThread() != 0)
	{
		BuildFlights();
	}
	if (CVarApexWorldDroneShow.GetValueOnGameThread() != 0)
	{
		BuildDroneShow();
	}
	BuildHeli();
	if (CVarApexWorldSearchlights.GetValueOnGameThread() != 0)
	{
		BuildSearchlights();
	}
	BuildCrowds();
	BuildSteam();
	BuildRain();
	FinishBatches();
	RefreshRacers();
	// Rotators turn every tick: a static component would refuse to move (and log every frame).
	for (const FApexRotator& R : WorldAnchors.Rotators)
	{
		USceneComponent* C = R.Component.Get();
		if (C && C->Mobility != EComponentMobility::Movable)
		{
			C->SetMobility(EComponentMobility::Movable);
		}
	}
	bLifeVisible = true;

	LogStats((FPlatformTime::Seconds() - T0) * 1000.0);
}

void AApexWorldLife::LogStats(double BuildMs) const
{
	int32 Instances = 0;
	for (const ApexLife::FBatch& B : Batches)
	{
		Instances += B.Xforms.Num();
	}
	UE_LOG(LogApex, Log, TEXT("ApexLife: lanes %d cars %d drones %d lights %d (trail lanes %d / cars %d, show %d, flights %d, crowd %d, steam quads %d, rain %d, searchlights %d, rotators %d, batches %d, instances %d, MPC %s, built in %.1f ms)"),
		Lanes.Num(), NumCars, NumDrones, PoolLights.Num(), NumTrailLanes, NumTrailCars,
		ShowBatch != INDEX_NONE ? Batches[ShowBatch].Xforms.Num() : 0, NumFlights, NumCrowd, NumSteam, NumRain, NumSearchlights,
		WorldAnchors.Rotators.Num(), Batches.Num(), Instances, MPCInstance.IsValid() ? TEXT("yes") : TEXT("missing"), BuildMs);
	UE_LOG(LogApex, Log, TEXT("ApexLife: switches traffic %.2f flights %d show %d searchlights %d lightpool %d"),
		IConsoleManager::Get().FindConsoleVariable(TEXT("apex.World.Traffic")) ? IConsoleManager::Get().FindConsoleVariable(TEXT("apex.World.Traffic"))->GetFloat() : -1.f,
		CVarApexWorldFlights.GetValueOnGameThread(), CVarApexWorldDroneShow.GetValueOnGameThread(),
		CVarApexWorldSearchlights.GetValueOnGameThread(), CVarApexWorldLightPool.GetValueOnGameThread());
}

// =================================================================================================== helpers

UMaterialInterface* AApexWorldLife::LoadWorldMaterial(const TCHAR* Name) const
{
	const FString Path = FString::Printf(TEXT("/Game/NeonApex/Materials/World/%s.%s"), Name, Name);
	return LoadObject<UMaterialInterface>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
}

UMaterialInterface* AApexWorldLife::Glow(const FLinearColor& Color, float Strength)
{
	UMaterialInstanceDynamic* M = ApexAssets::MakeGlow(this, Color, Strength);
	if (M)
	{
		Materials.Add(M);
	}
	return M;
}

UMaterialInterface* AApexWorldLife::Paint(const FLinearColor& Color, float Metallic, float Roughness)
{
	UMaterialInstanceDynamic* M = ApexAssets::MakePaint(this, Color, Metallic, Roughness);
	if (M)
	{
		Materials.Add(M);
	}
	return M;
}

UMaterialInterface* AApexWorldLife::SoftBeamMaterial(const FLinearColor& Color, float Opacity, float Strength)
{
	// M_Apex_Smoke: translucent unlit, fresnel-soft edges on round meshes, UVFalloff 1 for quads. No opaque fallback:
	// a solid cone or quad would look far worse than nothing.
	if (!ApexAssets::HasAuthoredMaterial(ApexConst::SmokeMaterial))
	{
		return nullptr;
	}
	UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(ApexConst::SmokeMaterial), this);
	if (!M)
	{
		return nullptr;
	}
	M->SetVectorParameterValue(ApexConst::ParamColor, Color);
	M->SetScalarParameterValue(ApexConst::ParamOpacity, Opacity);
	M->SetScalarParameterValue(ApexConst::ParamEmissive, Strength);
	Materials.Add(M);
	return M;
}

int32 AApexWorldLife::NewBatch(UStaticMesh* Mesh, UMaterialInterface* Material, FName SlotGroup, bool bMovable, float CullDistance, const TCHAR* Name)
{
	if (!Mesh)
	{
		return INDEX_NONE;
	}
	UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(this, MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), FName(Name)));
	if (!C)
	{
		return INDEX_NONE;
	}
	C->SetMobility(bMovable ? EComponentMobility::Movable : EComponentMobility::Static);
	C->SetUsingAbsoluteLocation(true);
	C->SetUsingAbsoluteRotation(true);
	C->SetUsingAbsoluteScale(true);
	C->SetStaticMesh(Mesh);
	if (SlotGroup != NAME_None && AssetRegistry)
	{
		AssetRegistry->ApplySlotMaterials(C, SlotGroup);
	}
	if (Material)
	{
		C->SetMaterial(0, Material);
	}
	// Purely visual: no collision, no shadows, not in Lumen / distance fields / ray tracing (§9: Life layer).
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
	C->SetGenerateOverlapEvents(false);
	C->SetCanEverAffectNavigation(false);
	C->SetCastShadow(false);
	C->bCastDynamicShadow = false;
	C->bReceivesDecals = false;
	C->bAffectDistanceFieldLighting = false;
	C->bAffectDynamicIndirectLighting = false;
	C->bVisibleInRayTracing = false;
	C->SetNumCustomDataFloats(ApexWorldCD::Num);
	if (CullDistance > 0.f)
	{
		C->SetCullDistances(0, FMath::RoundToInt(CullDistance));
	}
	C->SetupAttachment(Root);
	// Before registering: a registered Static component refuses to move (and logs a mobility warning).
	C->SetWorldTransform(FTransform::Identity);
	C->RegisterComponent();
	AddInstanceComponent(C);
	Generated.Add(C);

	ApexLife::FBatch& B = Batches.AddDefaulted_GetRef();
	B.ISM = C;
	return Batches.Num() - 1;
}

int32 AApexWorldLife::NamedBatch(FName Key, UStaticMesh* Mesh, TFunctionRef<UMaterialInterface*()> MakeMaterial, FName SlotGroup)
{
	if (const int32* Found = NamedBatches.Find(Key))
	{
		return *Found;
	}
	if (!Mesh)
	{
		return INDEX_NONE;
	}
	const int32 B = NewBatch(Mesh, MakeMaterial(), SlotGroup, true, 0.f, *Key.ToString());
	if (B != INDEX_NONE)
	{
		NamedBatches.Add(Key, B);
	}
	return B;
}

void AApexWorldLife::SetPlumeShape(int32 Batch, int32 Inst, float HalfWidthCm, float HeightCm, const FVector& Center)
{
	if (!Batches.IsValidIndex(Batch) || Inst < 0)
	{
		return;
	}
	ApexLife::FBatch& B = Batches[Batch];
	const int32 Base = Inst * B.NumCD;
	if (Base + B.NumCD > B.CD.Num())
	{
		return;
	}
	B.CD[Base + ApexWorldCD::LitFraction] = HalfWidthCm;
	B.CD[Base + ApexWorldCD::Extra] = HeightCm;
	if (B.NumCD >= ApexWorldCD::Num + 3)
	{
		B.CD[Base + ApexWorldCD::Num + 0] = (float)Center.X;
		B.CD[Base + ApexWorldCD::Num + 1] = (float)Center.Y;
		B.CD[Base + ApexWorldCD::Num + 2] = (float)Center.Z;
	}
}

int32 AApexWorldLife::AddInstance(int32 Batch, const FTransform& Xform, const FLinearColor& Tint, float Intensity, float Variant, float Phase)
{
	if (!Batches.IsValidIndex(Batch))
	{
		return INDEX_NONE;
	}
	ApexLife::FBatch& B = Batches[Batch];
	B.Xforms.Add(Xform);
	const float CD[ApexWorldCD::Num] = { Tint.R, Tint.G, Tint.B, Intensity, Variant, Phase, 0.3f, 0.f };
	B.CD.Append(CD, ApexWorldCD::Num);
	B.CD.AddZeroed(FMath::Max(0, B.NumCD - ApexWorldCD::Num));
	return B.Xforms.Num() - 1;
}

void AApexWorldLife::FinishBatches()
{
	for (ApexLife::FBatch& B : Batches)
	{
		if (!B.ISM)
		{
			continue;
		}
		if (B.Xforms.Num() == 0)
		{
			B.ISM->SetVisibility(false);
			continue;
		}
		B.ISM->AddInstances(B.Xforms, /*bShouldReturnIndices*/ false, /*bWorldSpace*/ false, /*bUpdateNavigation*/ false);
		const int32 N = B.Xforms.Num();
		for (int32 i = 0; i < N; ++i)
		{
			B.ISM->SetCustomData(i, TArrayView<const float>(B.CD.GetData() + i * B.NumCD, B.NumCD), false);
		}
		B.ISM->MarkRenderStateDirty();
		B.CD.Empty();
		B.bDirty = false;
	}
}

UStaticMeshComponent* AApexWorldLife::NewMeshComponent(USceneComponent* Parent, UStaticMesh* Mesh, UMaterialInterface* Material, const FTransform& Relative, const TCHAR* Name)
{
	if (!Mesh || !Parent)
	{
		return nullptr;
	}
	UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this, MakeUniqueObjectName(this, UStaticMeshComponent::StaticClass(), FName(Name)));
	if (!C)
	{
		return nullptr;
	}
	C->SetMobility(EComponentMobility::Movable);
	C->SetStaticMesh(Mesh);
	if (Material)
	{
		C->SetMaterial(0, Material);
	}
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetGenerateOverlapEvents(false);
	C->SetCanEverAffectNavigation(false);
	C->SetCastShadow(false);
	C->bReceivesDecals = false;
	C->bAffectDistanceFieldLighting = false;
	C->bAffectDynamicIndirectLighting = false;
	C->bVisibleInRayTracing = false;
	C->SetupAttachment(Parent);
	C->SetRelativeTransform(Relative);
	C->RegisterComponent();
	AddInstanceComponent(C);
	Generated.Add(C);
	return C;
}

float AApexWorldLife::GroundZ(const FVector2D& XY) const
{
	const AApexTrack* Track = TrackPtr.Get();
	const FApexTrackLayout* Layout = Track ? Track->GetLayout() : nullptr;
	const float Water = (Layout && Layout->WaterRects.Num() > 0) ? Layout->WaterZ : -1.0e9f;
	if (const AApexScenery* Scenery = Cast<AApexScenery>(GetOwner()))
	{
		return FMath::Max(Scenery->GetGroundHeight(XY), Water);
	}
	if (UWorld* World = GetWorld())
	{
		FHitResult Hit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(ApexLifeGround), false, this);
		const FVector From(XY.X, XY.Y, 200000.f);
		const FVector To(XY.X, XY.Y, -200000.f);
		if (World->LineTraceSingleByChannel(Hit, From, To, ECC_WorldStatic, Params))
		{
			return FMath::Max((float)Hit.ImpactPoint.Z, Water);
		}
	}
	return FMath::Max(Layout ? Layout->GroundZ : 0.f, Water);
}

FVector AApexWorldLife::NearestTrackPoint(const FVector& P) const
{
	const AApexTrack* Track = TrackPtr.Get();
	if (!Track || Track->GetNumRoads() == 0)
	{
		return P;
	}
	const TArray<FApexTrackSample>& S = Track->GetRoad(0).Samples;
	float Best = TNumericLimits<float>::Max();
	FVector BestP = P;
	for (int32 i = 0; i < S.Num(); i += 3)
	{
		const float D2 = (float)FVector::DistSquared2D(S[i].Location, P);
		if (D2 < Best)
		{
			Best = D2;
			BestP = S[i].Location;
		}
	}
	return BestP;
}

FBox2D AApexWorldLife::TrackBounds() const
{
	FBox2D B(ForceInit);
	if (const AApexTrack* Track = TrackPtr.Get())
	{
		for (int32 r = 0; r < Track->GetNumRoads(); ++r)
		{
			B += Track->GetRoad(r).Bounds;
		}
	}
	if (!B.bIsValid)
	{
		B = FBox2D(FVector2D(-100000.f, -100000.f), FVector2D(100000.f, 100000.f));
	}
	return B;
}

void AApexWorldLife::RefreshRacers()
{
	Racers.Reset();
	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<AApexVehicle> It(World); It; ++It)
		{
			Racers.Add(*It);
		}
	}
}

// =================================================================================================== MPC

void AApexWorldLife::InitMPC()
{
	using namespace ApexLifeTuning;
	WorldMPC = LoadObject<UMaterialParameterCollection>(nullptr, MPCPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
	MPCInstance.Reset();
	for (int32 i = 0; i < 5; ++i)
	{
		bMPCHas[i] = false;
		LastMPC[i] = -1.f;
	}
	if (!WorldMPC)
	{
		UE_LOG(LogApex, Log, TEXT("ApexLife: MPC_ApexWorld not found; wetness/rain/pulse/crowd parameters are not driven"));
		return;
	}
	if (UWorld* World = GetWorld())
	{
		MPCInstance = World->GetParameterCollectionInstance(WorldMPC);
	}
	for (int32 i = 0; i < 5; ++i)
	{
		bMPCHas[i] = WorldMPC->GetScalarParameterByName(MPCNames[i]) != nullptr;
	}
	// Start at the resting values so the road does not dry out / soak in during the countdown.
	Wetness = bHarbor ? 0.65f : 0.f;
	RainAmount = 0.f;
	CrowdExcite = CrowdTarget = 0.3f;
}

void AApexWorldLife::TickMPC(float Dt, double Now)
{
	using namespace ApexLifeTuning;
	const float WetTarget = bRainActive ? 1.f : (bHarbor ? 0.65f : 0.f);
	const float WetRate = WetTarget > Wetness ? 0.25f : 0.08f;   // soaks in over ~4 s, dries over ~12 s
	Wetness = FMath::FInterpConstantTo(Wetness, WetTarget, Dt, WetRate);
	RainAmount = FMath::FInterpConstantTo(RainAmount, bRainActive ? 1.f : 0.f, Dt, 0.5f);
	CrowdExcite += (CrowdTarget - CrowdExcite) * (1.f - FMath::Exp(-Dt / 0.5f));

	UMaterialParameterCollectionInstance* Inst = MPCInstance.Get();
	if (!Inst)
	{
		return;
	}
	const float Values[5] =
	{
		Wetness,
		RainAmount,
		0.5f + 0.5f * FMath::Sin(float(Now) * (2.f * UE_PI / 3.7f)),
		CrowdExcite,
		bHarbor ? 0.35f : 0.7f,
	};
	for (int32 i = 0; i < 5; ++i)
	{
		if (bMPCHas[i] && FMath::Abs(Values[i] - LastMPC[i]) > 0.002f)
		{
			Inst->SetScalarParameterValue(MPCNames[i], Values[i]);
			LastMPC[i] = Values[i];
		}
	}
}

// =================================================================================================== light pool

/**
 * What the lamps and signs do to paint, walls and dry stone. A saturated point light repaints everything it reaches in its own
 * colour (white vans went turquoise, the ramp walls solid cyan); a real sign tints edges and reflections, and a white car beside it
 * stays white. So the diffuse share of a coloured light is pale, weaker and shorter; its full colour lives in the wet road
 * (AApexTrack::BakeStreetLight reads the raw anchors) and in the tube itself. Lamps keep their sodium.
 * Then the list is thinned once, for the whole lap: nowhere on the road does the window hold more lights than the pool has, so no
 * light ever has to be taken away from a place the camera can see.
 */
void AApexWorldLife::BuildPoolSources()
{
	using namespace ApexLifeTuning;
	const AApexTrack* Track = TrackPtr.Get();
	PoolSources.Reset();
	if (!Track || PoolSize <= 0)
	{
		return;
	}
	struct FCandidate { ApexLife::FPoolSource S; FVector Road = FVector::ZeroVector; float Score = 0.f; };
	TArray<FCandidate> Candidates;
	TArray<FVector> Views;       // centre of the window for a camera every 10 m of every road
	for (int32 r = 0; r < Track->GetNumRoads(); ++r)
	{
		const FApexTrackRoad& R = Track->GetRoad(r);
		const int32 Step = FMath::Max(1, FMath::RoundToInt(1000.f / R.Spacing));
		for (int32 i = 0; i < R.Samples.Num(); i += Step)
		{
			Views.Add(R.Samples[i].Location + R.Samples[i].Forward * PoolAhead);
		}
	}
	for (int32 a = 0; a < WorldAnchors.Lights.Num(); ++a)
	{
		const FApexLightAnchor& A = WorldAnchors.Lights[a];
		FCandidate C;
		double Best = FMath::Square(9000.0);
		for (int32 r = 0; r < Track->GetNumRoads(); ++r)
		{
			const FApexTrackRoad& R = Track->GetRoad(r);
			for (int32 i = 0; i < R.Samples.Num(); i += 3)
			{
				const FApexTrackSample& Smp = R.Samples[i];
				const FVector D = A.Location - Smp.Location;
				const float Lat = FMath::Clamp((float)FVector::DotProduct(D, Smp.Right), -Smp.HalfWidth, Smp.HalfWidth);
				const FVector P = Smp.Location + Smp.Right * Lat;
				const double D2 = FVector::DistSquared(P, A.Location);
				if (D2 < Best)
				{
					Best = D2;
					C.Road = P;
				}
			}
		}
		if (Best >= FMath::Square(9000.0))
		{
			continue;             // 90 m from any road: its 20 m of light are nobody's foreground
		}
		const float Peak = FMath::Max3(A.Color.R, A.Color.G, FMath::Max(A.Color.B, 0.01f));
		const FLinearColor Hue = A.Color * (1.f / Peak);
		const float Sat = 1.f - FMath::Min3(Hue.R, Hue.G, Hue.B);
		const bool bWarm = Hue.R > 0.99f && Hue.G > 0.35f && Hue.B <= Hue.G * 1.05f;
		const float Strong = Smooth01((Sat - 0.45f) / 0.4f);        // 0: a lamp, 1: a neon tube
		const FLinearColor Pale = bWarm ? FLinearColor(1.f, 0.84f, 0.64f) : (Hue.R > Hue.B ? FLinearColor(1.f, 0.87f, 0.88f) : FLinearColor(0.82f, 0.92f, 1.f));
		C.S.Color = FMath::Lerp(Hue, FMath::Lerp(Pale, Hue, bWarm ? 0.4f : 0.16f), Strong);
		C.S.Color.A = 1.f;
		C.S.Radius = FMath::Clamp(A.Radius * FMath::Lerp(1.f, 0.75f, Strong), 700.f, 2400.f);
		C.S.Loc = A.Location;
		C.S.Anchor = a;
		const float RoadM2 = FMath::Max((float)Best / 1.e4f, 2.f);
		const float Raw = A.Intensity * FMath::Lerp(1.f, bWarm ? 0.6f : 0.32f, Strong);
		C.S.Intensity = FMath::Min(Raw, LampLux * RoadM2);
		C.Score = C.S.Intensity / RoadM2 * (bWarm ? 1.3f : 1.f) + 0.002f * C.S.Intensity + (float)A.Priority;
		Candidates.Add(C);
	}
	Candidates.Sort([](const FCandidate& X, const FCandidate& Y) { return X.Score > Y.Score; });

	const int32 Most = FMath::Max(1, PoolSize - 2);                // two spare: the camera is never exactly on the centre line
	TArray<uint8> Held;
	Held.SetNumZeroed(Views.Num());
	TArray<FVector> Lit;                                           // road points of the accepted lights
	TArray<int32, TInlineAllocator<96>> Hit;
	int32 Crowded = 0, Dimmed = 0;
	for (FCandidate& C : Candidates)
	{
		Hit.Reset();
		bool bFull = false;
		for (int32 v = 0; v < Views.Num() && !bFull; ++v)
		{
			if (FVector::DistSquared(Views[v], C.S.Loc) < FMath::Square(PoolRadius))
			{
				Hit.Add(v);
				bFull = Held[v] >= Most;
			}
		}
		// Light already on the road here: the newcomer only fills up to the cap.
		float Lux = 0.f;
		for (const ApexLife::FPoolSource& S : PoolSources)
		{
			const float D2 = (float)FVector::DistSquared(S.Loc, C.Road);
			if (D2 < S.Radius * S.Radius)
			{
				Lux += S.Intensity / FMath::Max(D2 / 1.e4f, 2.f) * FMath::Square(1.f - FMath::Square(D2 / (S.Radius * S.Radius)));
			}
		}
		const float RoadM2 = FMath::Max((float)FVector::DistSquared(C.S.Loc, C.Road) / 1.e4f, 2.f);
		const float Room = FMath::Max(RoadLux - Lux, 0.f) * RoadM2;
		if (bFull || Room < 0.15f * C.S.Intensity)
		{
			++Crowded;
			continue;
		}
		if (Room < C.S.Intensity)
		{
			C.S.Intensity = Room;
			++Dimmed;
		}
		for (const int32 v : Hit)
		{
			++Held[v];
		}
		PoolSources.Add(C.S);
	}
	int32 Max = 0;
	float Mean = 0.f;
	for (const uint8 N : Held)
	{
		Max = FMath::Max(Max, (int32)N);
		Mean += (float)N / FMath::Max(Held.Num(), 1);
	}
	UE_LOG(LogApex, Log, TEXT("ApexLife: light pool: %d of %d lamps and signs light the world (%d too many in one place, %d turned down); %.1f at a time, %d at most"),
		PoolSources.Num(), WorldAnchors.Lights.Num(), Crowded, Dimmed, Mean, Max);
}

void AApexWorldLife::InitLightPool()
{
	using namespace ApexLifeTuning;
	const int32 Wanted = FMath::Clamp(CVarApexWorldLightPool.GetValueOnGameThread(), 0, MaxPoolLights);
	PoolSize = bNight && WorldAnchors.Lights.Num() > 0 ? Wanted : 0;   // day: invisible in sunlight, ~3 ms of deferred light passes at the canyon
	BuildPoolSources();
	for (int32 i = 0; i < PoolSize; ++i)
	{
		UPointLightComponent* L = NewObject<UPointLightComponent>(this, MakeUniqueObjectName(this, UPointLightComponent::StaticClass(), FName(TEXT("LifePoolLight"))));
		if (!L)
		{
			continue;
		}
		L->SetupAttachment(Root);
		L->SetMobility(EComponentMobility::Movable);
		L->SetUsingAbsoluteLocation(true);
		L->IntensityUnits = ELightUnits::Candelas;   // UE-API-CHECK: ULocalLightComponent::IntensityUnits
		L->Intensity = 0.f;
		L->AttenuationRadius = 1500.f;
		L->SourceRadius = 30.f;
		L->CastShadows = false;
		L->bAffectTranslucentLighting = false;
		L->VolumetricScatteringIntensity = bNight ? 2.f : 1.f;
		// A point light mirrored in the wet road is a white blob; the emissive signs give the real reflections.
		L->SpecularScale = 0.35f;
		L->SetVisibility(false);
		L->RegisterComponent();
		AddInstanceComponent(L);
		Generated.Add(L);
		ApexLife::FPoolLight& P = PoolLights.AddDefaulted_GetRef();
		P.Light = L;
	}
}

void AApexWorldLife::TickLightPool(float Dt, const FVector& CamLoc, const FVector& CamFwd)
{
	using namespace ApexLifeTuning;
	if (PoolLights.Num() == 0 || PoolSources.Num() == 0)
	{
		return;
	}
	const int32 Active = FMath::Min(PoolLights.Num(), FMath::Clamp(CVarApexWorldLightPool.GetValueOnGameThread(), 0, MaxPoolLights));
	const FVector Centre = CamLoc + FVector(CamFwd.X, CamFwd.Y, 0.f).GetSafeNormal() * PoolAhead;
	const bool bCut = FVector::DistSquared(CamLoc, LastPoolCam) > FMath::Square(3000.f);
	LastPoolCam = CamLoc;
	auto Weight = [&Centre](const ApexLife::FPoolSource& S)
	{
		const float D2 = (float)FVector::DistSquared(S.Loc, Centre);
		return D2 >= PoolRadius * PoolRadius ? 0.f : 1.f - Smooth01((FMath::Sqrt(D2) - PoolFull) / (PoolRadius - PoolFull));
	};

	for (int32 l = 0; l < PoolLights.Num(); ++l)
	{
		ApexLife::FPoolLight& P = PoolLights[l];
		if (P.Source == INDEX_NONE)
		{
			continue;
		}
		ApexLife::FPoolSource& S = PoolSources[P.Source];
		const float W = l < Active ? Weight(S) : 0.f;
		if (W <= 0.f)
		{
			S.Light = INDEX_NONE;
			P.Source = INDEX_NONE;
			P.LastIntensity = -1.f;
			P.Light->SetIntensity(0.f);
			P.Light->SetVisibility(false);
			continue;
		}
		P.Ease = bCut ? 1.f : FMath::Min(1.f, P.Ease + Dt / PoolEaseSeconds);
		const float Intensity = S.Intensity * W * Smooth01(P.Ease);
		if (FMath::Abs(Intensity - P.LastIntensity) > FMath::Max(0.5f, 0.01f * P.LastIntensity))
		{
			P.Light->SetIntensity(Intensity);
			P.LastIntensity = Intensity;
		}
	}
	int32 Free = 0;
	for (int32 i = 0; i < PoolSources.Num(); ++i)
	{
		ApexLife::FPoolSource& S = PoolSources[i];
		const float W = S.Light == INDEX_NONE ? Weight(S) : 0.f;
		if (W <= 0.f)
		{
			continue;
		}
		while (Free < Active && PoolLights[Free].Source != INDEX_NONE)
		{
			++Free;
		}
		if (Free >= Active)
		{
			break;                // more than the lap ever holds (free cameras only)
		}
		ApexLife::FPoolLight& P = PoolLights[Free];
		S.Light = Free;
		P.Source = i;
		// Driving, a light joins at the rim of the window, at next to nothing: no ease needed there.
		P.Ease = bCut || W < 0.2f ? 1.f : 0.f;
		P.LastIntensity = S.Intensity * W * P.Ease;
		P.Light->SetWorldLocation(S.Loc);
		P.Light->SetLightColor(S.Color);
		P.Light->SetAttenuationRadius(S.Radius);
		P.Light->SetIntensity(P.LastIntensity);
		P.Light->SetVisibility(true);
	}
}

/**
 * The player's car leads the frame wherever it is. Two small spots travel with it, on lighting channel 1, which only its own
 * meshes listen to: a soft near-white key from behind the camera's shoulder and a cool rim from ahead that draws the roof and the
 * haunches against the dark street. Nothing falls on the road, on walls or on other cars.
 */
void AApexWorldLife::TickHeroLight(const FVector& CamLoc)
{
	const float Gain = bNight ? FMath::Clamp(CVarApexWorldHeroLight.GetValueOnGameThread(), 0.f, 4.f) : 0.f;
	APawn* Pawn = Gain > 0.f ? UGameplayStatics::GetPlayerPawn(this, 0) : nullptr;
	if (!Pawn || Pawn->IsHidden())
	{
		for (USpotLightComponent* L : { HeroKey.Get(), HeroRim.Get() })
		{
			if (L && L->IsVisible())
			{
				L->SetVisibility(false);
			}
		}
		return;
	}
	if (!HeroKey)
	{
		auto Make = [this](const TCHAR* Name, const FLinearColor& Color, float Specular)
		{
			USpotLightComponent* L = NewObject<USpotLightComponent>(this, MakeUniqueObjectName(this, USpotLightComponent::StaticClass(), FName(Name)));
			L->SetupAttachment(Root);
			L->SetMobility(EComponentMobility::Movable);
			L->SetUsingAbsoluteLocation(true);
			L->SetUsingAbsoluteRotation(true);
			L->IntensityUnits = ELightUnits::Candelas;
			L->Intensity = 0.f;
			L->AttenuationRadius = 900.f;
			L->InnerConeAngle = 18.f;                     // just the car: every lit pixel is paid for, road included
			L->OuterConeAngle = 26.f;
			L->SourceRadius = 60.f;                       // a soft box, not a pin prick on the clear coat
			L->SetLightFColor(Color.ToFColor(true));
			L->CastShadows = false;
			L->bAffectTranslucentLighting = false;
			L->VolumetricScatteringIntensity = 0.f;
			L->SpecularScale = Specular;
			L->LightingChannels.bChannel0 = false;
			L->LightingChannels.bChannel1 = true;
			L->RegisterComponent();
			AddInstanceComponent(L);
			Generated.Add(L);
			return L;
		};
		HeroKey = Make(TEXT("HeroKey"), FLinearColor(1.f, 0.93f, 0.84f), 0.5f);
		HeroRim = Make(TEXT("HeroRim"), FLinearColor(0.78f, 0.89f, 1.f), 1.f);
	}
	const UWorld* World = GetWorld();
	const float Now = World ? World->GetTimeSeconds() : 0.f;
	if (HeroCar.Get() != Pawn || Now >= HeroScan)
	{
		// Wheels, debris and effects parts come and go: join whatever is new. The base channel stays on for the street's own light.
		HeroCar = Pawn;
		HeroScan = Now + 1.f;
		TInlineComponentArray<UMeshComponent*> Parts3D(Pawn);
		for (UMeshComponent* M : Parts3D)
		{
			if (!M->LightingChannels.bChannel1)
			{
				M->SetLightingChannels(M->LightingChannels.bChannel0, true, M->LightingChannels.bChannel2);
			}
		}
	}
	const FVector P = Pawn->GetActorLocation();
	const FVector Look = FVector(P.X - CamLoc.X, P.Y - CamLoc.Y, 0.f).GetSafeNormal(UE_SMALL_NUMBER, Pawn->GetActorForwardVector());
	const FVector Side(-Look.Y, Look.X, 0.f);
	const FVector KeyAt = P - Look * 390.f + Side * 270.f + FVector(0.f, 0.f, 400.f);
	const FVector RimAt = P + Look * 430.f - Side * 330.f + FVector(0.f, 0.f, 330.f);
	HeroKey->SetWorldLocationAndRotation(KeyAt, (P - Look * 60.f - KeyAt).Rotation());
	HeroRim->SetWorldLocationAndRotation(RimAt, (P + FVector(0.f, 0.f, 40.f) - RimAt).Rotation());
	HeroKey->SetIntensity(ApexLifeTuning::HeroKeyCd * Gain);
	HeroRim->SetIntensity(ApexLifeTuning::HeroRimCd * Gain);
	HeroKey->SetVisibility(true);
	HeroRim->SetVisibility(true);
}

// =================================================================================================== crowds, steam, rain

void AApexWorldLife::BuildCrowds()
{
	if (WorldAnchors.Crowds.Num() == 0 || !AssetRegistry)
	{
		return;
	}
	UStaticMesh* Card = AssetRegistry->GetPiece(EApexPiece::CrowdCard);
	if (!Card)
	{
		Card = AssetRegistry->GetMesh(FName(TEXT("SM_Roadside_CrowdCard")));
	}
	if (!Card)
	{
		UE_LOG(LogApex, Log, TEXT("ApexLife: no SM_Roadside_CrowdCard, %d crowd zones left empty"), WorldAnchors.Crowds.Num());
		return;
	}
	FName Group = AssetRegistry->GetPieceGroup(EApexPiece::CrowdCard);
	if (Group == NAME_None)
	{
		Group = FName(TEXT("track_kit_roadside"));
	}
	const int32 Batch = NewBatch(Card, nullptr, Group, false, 45000.f, TEXT("LifeCrowd"));
	if (Batch == INDEX_NONE)
	{
		return;
	}

	float Requested = 0.f;
	for (const FApexCrowdZone& Z : WorldAnchors.Crowds)
	{
		Requested += FMath::Max(0, Z.Count) * Density;
	}
	const float MaxCards = (bHarbor ? 3000.f : 2000.f) * Density;
	const float Scale = Requested > MaxCards ? MaxCards / Requested : 1.f;

	FRandomStream Rng(int32(Seed ^ 0xC40Du));
	for (const FApexCrowdZone& Z : WorldAnchors.Crowds)
	{
		const int32 N = FMath::RoundToInt(FMath::Max(0, Z.Count) * Density * Scale);
		if (N <= 0)
		{
			continue;
		}
		const FVector C = Z.Xform.GetLocation();
		const FVector AxisX = Z.Xform.GetUnitAxis(EAxis::X).GetSafeNormal2D(1.e-4f, FVector::ForwardVector);
		const FVector AxisY(-AxisX.Y, AxisX.X, 0.f);
		FVector2D ToTrack = FVector2D(NearestTrackPoint(C) - C);
		if (!ToTrack.Normalize())
		{
			ToTrack = FVector2D(-AxisY);
		}
		// The card faces UE -Y: point local +Y away from the track so every spectator watches the cars.
		const float BaseYaw = ApexWorldMath::YawForLocalY(-ToTrack);
		const float SizeX = FMath::Max(100.f, (float)Z.SizeCm.X);
		const float SizeY = FMath::Max(100.f, (float)Z.SizeCm.Y);
		// People stand in groups: a few at the rail, others behind them looking over a shoulder, and open ground between the groups.
		float X = -0.5f * SizeX + Rng.FRandRange(0.f, 250.f);
		int32 ToPlace = N;
		const float Gap = FMath::Max(60.f, (SizeX - N * 42.f) / FMath::Max(1.f, N / 3.2f));
		while (ToPlace > 0)
		{
			const int32 People = FMath::Min(ToPlace, Rng.RandRange(1, 6));
			for (int32 g = 0; g < People; ++g)
			{
				const bool bBehind = g > 0 && Rng.FRand() < 0.4f;
				X += bBehind ? Rng.FRandRange(8.f, 26.f) : Rng.FRandRange(44.f, 72.f);
				const float LX = FMath::Fmod(X + 0.5f * SizeX, SizeX) - 0.5f * SizeX;
				const float LY = FMath::Clamp((bBehind ? 75.f : 0.f) + FMath::Abs(Rng.FRandRange(-1.f, 1.f) * Rng.FRandRange(0.f, 1.f)) * SizeY, 0.f, SizeY) - 0.5f * SizeY;
				const FVector P = C + AxisX * LX + AxisY * LY;
				const float Tall = Rng.FRandRange(0.92f, 1.07f);
				const FTransform Xf(FRotator(0.f, BaseYaw + Rng.FRandRange(-22.f, 22.f), 0.f), P, FVector(Tall));
				AddInstance(Batch, Xf, FLinearColor::White, 1.f, float(Rng.RandRange(0, 15)), Rng.FRandRange(0.f, 2.f * UE_PI));
				++NumCrowd;
			}
			ToPlace -= People;
			X += Rng.FRandRange(0.3f, 1.7f) * Gap;
		}
	}
}

FLinearColor AApexWorldLife::SteamTint(const FVector& P) const
{
	using namespace ApexLifeTuning;
	if (!bNight)
	{
		// Daylight: unlit steam has to carry the sun itself (the canyon exposure maps ~1.2 to mid grey).
		return FLinearColor(2.4f, 2.35f, 2.3f);
	}
	// Night: the street below lights the plume. Weighted average of the nearby light colours (each normalised to a
	// max channel of 1), and how much of it shows depends on how much light is around.
	FLinearColor Sum(0.f, 0.f, 0.f, 0.f);
	float SumW = 0.f;
	const float R2 = SteamTintRange * SteamTintRange;
	for (const FApexLightAnchor& L : WorldAnchors.Lights)
	{
		const float D2 = (float)FVector::DistSquared(L.Location, P);
		if (D2 > R2)
		{
			continue;
		}
		const float MaxC = FMath::Max3(L.Color.R, L.Color.G, L.Color.B);
		if (MaxC <= 1.e-3f)
		{
			continue;
		}
		// Coloured neon counts far more than white lamps: averaged evenly every plume came out grey.
		const float Sat = (MaxC - FMath::Min3(L.Color.R, L.Color.G, L.Color.B)) / MaxC;
		const float W = FMath::Clamp(L.Intensity / 1200.f, 0.2f, 4.f) / (1.f + D2 / FMath::Square(700.f)) * (0.08f + Sat * Sat);
		Sum += L.Color * (W / MaxC);
		SumW += W;
	}
	const FLinearColor Ambient(0.22f, 0.29f, 0.5f);   // moonlit haze when no neon is near
	if (SumW <= 1.e-4f)
	{
		return Ambient;
	}
	FLinearColor Neon = Sum / SumW;
	// Pink, cyan and amber signs side by side average to grey: take most of the common grey out, so a plume keeps the
	// hue of whichever sign dominates.
	const float Grey = 0.75f * FMath::Min3(Neon.R, Neon.G, Neon.B);
	Neon = FLinearColor(Neon.R - Grey, Neon.G - Grey, Neon.B - Grey);
	const float MaxN = FMath::Max3(Neon.R, Neon.G, Neon.B);
	Neon = MaxN > 1.e-3f ? Neon / MaxN : Ambient;
	const float Strength = SumW / (SumW + 0.5f);
	FLinearColor Out = FMath::Lerp(Ambient, Neon * 1.1f, Strength);
	Out.A = 1.f;
	return Out;
}

void AApexWorldLife::BuildSteam()
{
	using namespace ApexLifeTuning;
	const bool bDebug = CVarApexWorldSteamDebug.GetValueOnGameThread() != 0;
	if ((WorldAnchors.SteamVents.Num() == 0 && !bDebug) || !PlaneMesh)
	{
		return;
	}
	UMaterialInterface* Mat = LoadWorldMaterial(TEXT("MI_W_Steam"));
	const bool bAuthored = Mat != nullptr;
	if (!Mat)
	{
		Mat = SoftBeamMaterial(FLinearColor(0.55f, 0.6f, 0.7f), 0.22f, bNight ? 0.5f : 1.f);
		if (UMaterialInstanceDynamic* MID = Cast<UMaterialInstanceDynamic>(Mat))
		{
			MID->SetScalarParameterValue(TEXT("UVFalloff"), 1.f);
		}
	}
	if (!Mat)
	{
		UE_LOG(LogApex, Log, TEXT("ApexLife: no steam material, %d vents skipped"), WorldAnchors.SteamVents.Num());
		return;
	}
	// The authored M_Apex_Steam turns each quad to face the camera about Z (WPO) and shapes the plume from the
	// instance origin, half width (custom data 6) and height (custom data 7): one quad per vent, so the overdraw is
	// one layer of a small soft column. The smoke fallback is one-sided and flat: 2 planes back to back, crossed.
	const int32 QuadsPerVent = bAuthored ? 1 : 4;
	const float YawStep = 90.f;
	auto AddPlume = [&](int32 Batch, const FVector& Vent, float Yaw0, float Phase, float HalfW, float H, const FLinearColor& Tint) -> int32
	{
		int32 First = INDEX_NONE;
		for (int32 q = 0; q < QuadsPerVent; ++q)
		{
			// Plane: 100 cm in XY facing +Z. Roll 90 stands it up (local Y -> Z).
			const FTransform X(FRotator(0.f, Yaw0 + q * YawStep, 90.f), Vent + FVector(0.f, 0.f, H * 0.5f), FVector(HalfW / 50.f, H / 100.f, 1.f));
			const int32 Inst = AddInstance(Batch, X, Tint, 1.f, float(q), Phase);
			SetPlumeShape(Batch, Inst, HalfW, H, X.GetLocation());
			First = First == INDEX_NONE ? Inst : First;
		}
		return First;
	};

	if (WorldAnchors.SteamVents.Num() > 0)
	{
		SteamBatch = NewBatch(PlaneMesh, Mat, NAME_None, false, SteamCullCm, TEXT("LifeSteam"));
		if (Batches.IsValidIndex(SteamBatch))
		{
			Batches[SteamBatch].NumCD = SteamCDFloats;
			Batches[SteamBatch].ISM->SetNumCustomDataFloats(SteamCDFloats);
		}
	}
	if (Batches.IsValidIndex(SteamBatch))
	{
		Batches[SteamBatch].ISM->SetBoundsScale(3.f);   // the camera-facing turn and the sway are WPO
		Batches[SteamBatch].ISM->SetTranslucentSortPriority(-1);   // behind holo cards and rain
		const int32 MaxVents = FMath::Max(1, FMath::RoundToInt(SteamMaxVents * Density));
		const int32 Stride = FMath::Max(1, FMath::DivideAndRoundUp(WorldAnchors.SteamVents.Num(), MaxVents));
		FRandomStream Rng(int32(Seed ^ 0x57EAu));
		for (int32 v = 0; v < WorldAnchors.SteamVents.Num(); v += Stride)
		{
			const FVector Vent = WorldAnchors.SteamVents[v];
			const float Yaw0 = Rng.FRandRange(0.f, 90.f);
			const float Phase = Rng.FRandRange(0.f, 2.f * UE_PI);
			// The barrier hides the first metre or so: two in five plumes are tall enough to lean over the road's edge.
			const bool bBig = bNight && Rng.FRand() < 0.4f;
			const float H = bBig ? Rng.FRandRange(850.f, 1150.f) : Rng.FRandRange(480.f, 680.f);
			const float HalfW = bBig ? Rng.FRandRange(210.f, 290.f) : Rng.FRandRange(130.f, 180.f);
			AddPlume(SteamBatch, Vent, Yaw0, Phase, HalfW, H, SteamTint(Vent + FVector(0.f, 0.f, 150.f)));
			NumSteam += QuadsPerVent;
		}
	}

	if (bDebug)
	{
		// Four quads side by side 12 m ahead of the camera (TickSteam): an opaque glow card (placement), the plume
		// coordinates drawn solid with and without the camera-facing turn (MI_W_Steam_Debug / _DebugFlat), and the
		// real plume material. Tells a material problem from a placement problem in one shot.
		UMaterialInterface* DebugMats[4] = { Glow(FLinearColor(1.f, 0.9f, 0.6f), 3.f), LoadWorldMaterial(TEXT("MI_W_Steam_Debug")),
			LoadWorldMaterial(TEXT("MI_W_Steam_DebugFlat")), Mat };
		for (int32 i = 0; i < 4; ++i)
		{
			const int32 DB = DebugMats[i] ? NewBatch(PlaneMesh, DebugMats[i], NAME_None, true, 0.f, TEXT("LifeSteamDebug")) : INDEX_NONE;
			if (DB == INDEX_NONE)
			{
				continue;
			}
			Batches[DB].NumCD = SteamCDFloats;
			Batches[DB].ISM->SetNumCustomDataFloats(SteamCDFloats);
			Batches[DB].ISM->SetBoundsScale(3.f);
			const FVector P = GetActorLocation();
			AddPlume(DB, P, 0.f, 0.f, 120.f, 500.f, SteamTint(P));
			SteamDebugBatches.Add(DB);
		}
		UE_LOG(LogApex, Display, TEXT("ApexLife: apex.World.SteamDebug: %d test quads follow 12 m in front of the camera (%s plume material, debug MIs %s)"),
			SteamDebugBatches.Num(), bAuthored ? TEXT("authored") : TEXT("smoke fallback"), DebugMats[1] ? TEXT("found") : TEXT("missing"));
	}
}

void AApexWorldLife::TickSteam(const FVector& CamLoc, const FVector& CamFwd)
{
	const bool bWant = CVarApexWorldSteam.GetValueOnGameThread() != 0;
	if (bWant != bSteamVisible)
	{
		bSteamVisible = bWant;
		if (Batches.IsValidIndex(SteamBatch) && Batches[SteamBatch].ISM)
		{
			Batches[SteamBatch].ISM->SetVisibility(bWant);
		}
		for (const int32 DB : SteamDebugBatches)
		{
			if (Batches.IsValidIndex(DB) && Batches[DB].ISM)
			{
				Batches[DB].ISM->SetVisibility(bWant);
			}
		}
	}
	if (!bSteamVisible || SteamDebugBatches.Num() == 0)
	{
		return;
	}
	UWorld* World = GetWorld();
	const FVector Fwd = CamFwd.GetSafeNormal2D(1.e-4f, FVector::ForwardVector);
	const FVector Right(-Fwd.Y, Fwd.X, 0.f);
	for (int32 i = 0; i < SteamDebugBatches.Num(); ++i)
	{
		ApexLife::FBatch& B = Batches[SteamDebugBatches[i]];
		if (B.Xforms.Num() == 0)
		{
			continue;
		}
		const FVector XY = CamLoc + Fwd * 1200.f + Right * ((i - 1.5f) * 320.f);
		const float H = B.Xforms[0].GetScale3D().Y * 100.f;
		// The road can sit above the terrain height field (decks, ramps): trace for whatever is under the point.
		float Z = GroundZ(FVector2D(XY.X, XY.Y));
		FHitResult Hit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(ApexSteamDebug), false, this);
		if (World && World->LineTraceSingleByChannel(Hit, FVector(XY.X, XY.Y, CamLoc.Z + 300.f), FVector(XY.X, XY.Y, CamLoc.Z - 5000.f), ECC_Visibility, Params))
		{
			Z = (float)Hit.ImpactPoint.Z;
		}
		const FVector Center(XY.X, XY.Y, Z + H * 0.5f);
		for (FTransform& X : B.Xforms)
		{
			X.SetLocation(Center);
			X.SetRotation(FRotator(0.f, FMath::RadiansToDegrees(FMath::Atan2(Right.Y, Right.X)), 90.f).Quaternion());
		}
		B.bDirty = true;
		B.bTeleport = true;
		// The material reads the plume centre from custom data 8..10.
		if (B.ISM && B.ISM->GetInstanceCount() > 0 && B.ISM->NumCustomDataFloats >= ApexWorldCD::Num + 3)
		{
			B.ISM->SetCustomDataValue(0, ApexWorldCD::Num + 0, (float)Center.X, false);
			B.ISM->SetCustomDataValue(0, ApexWorldCD::Num + 1, (float)Center.Y, false);
			B.ISM->SetCustomDataValue(0, ApexWorldCD::Num + 2, (float)Center.Z, true);
		}
		if (!bSteamDebugLogged && World && World->GetTimeSeconds() - StartTime > 8.0)
		{
			const TArray<float>& CD = B.ISM->PerInstanceSMCustomData;
			UE_LOG(LogApex, Display, TEXT("ApexLife: steam debug quad %d at %s (camera %s, terrain %.0f), visible %d, instances %d, CD %d: %s"),
				i, *Center.ToString(), *CamLoc.ToString(), GroundZ(FVector2D(XY.X, XY.Y)), B.ISM->IsVisible() ? 1 : 0, B.ISM->GetInstanceCount(),
				CD.Num(), *FString::JoinBy(CD, TEXT(" "), [](float V) { return FString::SanitizeFloat(V, 0); }));
			if (i == SteamDebugBatches.Num() - 1)
			{
				bSteamDebugLogged = true;
				if (Batches.IsValidIndex(SteamBatch) && Batches[SteamBatch].ISM && WorldAnchors.SteamVents.Num() > 0)
				{
					const UInstancedStaticMeshComponent* SI = Batches[SteamBatch].ISM;
					const FVector V = WorldAnchors.SteamVents[0];
					float TraceZ = -1.e6f;
					if (World->LineTraceSingleByChannel(Hit, V + FVector(0.f, 0.f, 2000.f), V - FVector(0.f, 0.f, 5000.f), ECC_Visibility, Params))
					{
						TraceZ = (float)Hit.ImpactPoint.Z;
					}
					TArray<float> First;
					for (int32 k = 0; k < FMath::Min(SI->NumCustomDataFloats, SI->PerInstanceSMCustomData.Num()); ++k)
					{
						First.Add(SI->PerInstanceSMCustomData[k]);
					}
					UE_LOG(LogApex, Display, TEXT("ApexLife: steam vent 0 at %s (trace %.0f), batch visible %d, instances %d, CD floats %d, inst 0 CD: %s"),
						*V.ToString(), TraceZ, SI->IsVisible() ? 1 : 0, SI->GetInstanceCount(), SI->NumCustomDataFloats,
						*FString::JoinBy(First, TEXT(" "), [](float F) { return FString::SanitizeFloat(F, 0); }));
				}
			}
		}
	}
}

void AApexWorldLife::BuildRain()
{
	using namespace ApexLifeTuning;
	UMaterialInterface* Mat = LoadWorldMaterial(TEXT("MI_W_Rain"));
	if (!Mat || !PlaneMesh)
	{
		// No CPU fallback: 4,000 streaks moved on the game thread would blow the 0.4 ms budget. The MPC still
		// soaks the road (Wetness 1, RainAmount) when rain is on.
		return;
	}
	RainBatch = NewBatch(PlaneMesh, Mat, NAME_None, true, 0.f, TEXT("LifeRain"));
	if (RainBatch == INDEX_NONE)
	{
		return;
	}
	UInstancedStaticMeshComponent* ISM = Batches[RainBatch].ISM;
	ISM->SetBoundsScale(2.f);
	ISM->SetTranslucentSortPriority(1);
	const int32 N = FMath::RoundToInt(RainCount * FMath::Clamp(Density, 0.25f, 1.5f));
	FRandomStream Rng(int32(Seed ^ 0x9A1Du));
	for (int32 i = 0; i < N; ++i)
	{
		const FVector P(Rng.FRandRange(-RainHalfSize, RainHalfSize), Rng.FRandRange(-RainHalfSize, RainHalfSize), Rng.FRandRange(-RainHeight * 0.3f, RainHeight * 0.7f));
		const float Len = Rng.FRandRange(45.f, 80.f);
		// Vertical streak quad (2 cm x 45..80 cm); WPO in M_Apex_Rain handles the fall and the camera wrap.
		const FTransform X(FRotator(0.f, Rng.FRandRange(0.f, 360.f), 90.f), P, FVector(0.025f, Len / 100.f, 1.f));
		AddInstance(RainBatch, X, FLinearColor::White, 1.f, 0.f, Rng.FRandRange(0.f, 1.f));
		++NumRain;
	}
	ISM->SetVisibility(false);
}

void AApexWorldLife::TickRain(const FVector& CamLoc)
{
	const int32 Mode = CVarApexWorldRain.GetValueOnGameThread();
	bRainActive = bLifeVisible && (Mode < 0 ? bRainRequested : Mode > 0);
	if (!Batches.IsValidIndex(RainBatch) || !Batches[RainBatch].ISM)
	{
		return;
	}
	UInstancedStaticMeshComponent* ISM = Batches[RainBatch].ISM;
	if (ISM->IsVisible() != bRainActive)
	{
		ISM->SetVisibility(bRainActive);
	}
	if (bRainActive)
	{
		// Snap to a 2 m grid: the material wraps the streaks around the camera, the component only keeps them in view.
		const FVector Snapped(FMath::GridSnap(CamLoc.X, 200.0), FMath::GridSnap(CamLoc.Y, 200.0), FMath::GridSnap(CamLoc.Z, 200.0));
		if (!ISM->GetComponentLocation().Equals(Snapped, 1.0))
		{
			ISM->SetWorldLocation(Snapped);
		}
	}
}

// =================================================================================================== tick

void AApexWorldLife::TickRotators(float Dt)
{
	for (const FApexRotator& R : WorldAnchors.Rotators)
	{
		if (USceneComponent* C = R.Component.Get())
		{
			if (!R.RateDegPerSec.IsNearlyZero())
			{
				C->AddLocalRotation(R.RateDegPerSec * Dt);
			}
		}
	}
}

void AApexWorldLife::SetLifeVisible(bool bVisible)
{
	bLifeVisible = bVisible;
	SetActorHiddenInGame(!bVisible);
	for (ApexLife::FPoolLight& P : PoolLights)
	{
		if (PoolSources.IsValidIndex(P.Source))
		{
			PoolSources[P.Source].Light = INDEX_NONE;
		}
		P.Source = INDEX_NONE;
		P.LastIntensity = -1.f;
		if (P.Light)
		{
			P.Light->SetIntensity(0.f);
			P.Light->SetVisibility(false);
		}
	}
	RescoreTimer = 0.f;
}

void AApexWorldLife::PushDirtyBatches()
{
	// Without the dirty mark the instance data manager still sends the changed transforms (and new bounds) at the end of the
	// frame; the mark on top destroyed and rebuilt the whole proxy, about 25 of them every frame.
	const bool bRebuild = !ApexLife::CheapBatches();
	for (ApexLife::FBatch& B : Batches)
	{
		if (B.bDirty && B.ISM && B.Xforms.Num() > 0 && B.ISM->GetInstanceCount() == B.Xforms.Num())
		{
			B.ISM->BatchUpdateInstancesTransforms(0, B.Xforms, /*bWorldSpace*/ false, /*bMarkRenderStateDirty*/ bRebuild, B.bTeleport);
		}
		B.bDirty = false;
		B.bTeleport = false;
	}
}

void AApexWorldLife::Tick(float DeltaSeconds)
{
	SCOPE_CYCLE_COUNTER(STAT_ApexLifeTick);
	const double TickStart = FPlatformTime::Seconds();
	Super::Tick(DeltaSeconds);
	UWorld* World = GetWorld();
	if (!bInitialized || !World)
	{
		return;
	}
	const float Dt = FMath::Min(DeltaSeconds, 0.1f);
	const double Now = World->GetTimeSeconds() - StartTime;

	FVector CamLoc = GetActorLocation();
	FVector CamFwd = FVector::ForwardVector;
	if (APlayerCameraManager* PCM = UGameplayStatics::GetPlayerCameraManager(this, 0))
	{
		CamLoc = PCM->GetCameraLocation();
		CamFwd = PCM->GetCameraRotation().Vector();
	}

	// Life toggle (apex.World.Life) at runtime. Nothing was built when it was 0 at Init.
	const bool bWantLife = CVarApexWorldLife.GetValueOnGameThread() != 0 && Batches.Num() + PoolLights.Num() > 0;
	if (bWantLife != bLifeVisible)
	{
		SetLifeVisible(bWantLife);
	}

	RescoreTimer -= Dt;
	const bool bRescore = RescoreTimer <= 0.f;
	if (bRescore)
	{
		RescoreTimer = ApexLifeTuning::RescoreSeconds;
		RacerRefreshTimer -= ApexLifeTuning::RescoreSeconds;
		if (RacerRefreshTimer <= 0.f)
		{
			RacerRefreshTimer = 2.f;
			RefreshRacers();
		}
		// CrowdExcite: 1 when any racer is inside a crowd zone's radius, 0.3 otherwise (smoothed in TickMPC).
		CrowdTarget = 0.3f;
		for (const FApexCrowdZone& Z : WorldAnchors.Crowds)
		{
			const FVector C = Z.Xform.GetLocation();
			const float R2 = Z.ExciteRadius * Z.ExciteRadius;
			for (const TWeakObjectPtr<AActor>& Racer : Racers)
			{
				const AActor* A = Racer.Get();
				if (A && FVector::DistSquared(A->GetActorLocation(), C) < R2)
				{
					CrowdTarget = 1.f;
					break;
				}
			}
			if (CrowdTarget > 0.5f)
			{
				break;
			}
		}
	}

	TickRain(CamLoc);
	TickMPC(Dt, Now);

	TickHeroLight(CamLoc);
	if (bLifeVisible)
	{
		TickLightPool(Dt, CamLoc, CamFwd);
		TickSteam(CamLoc, CamFwd);
		TickRotators(Dt);
		int32 Used = TickDroneShow(Now);
		Used += TickMovers(Now);
		TickTraffic(Now, CamLoc, bRescore, FMath::Max(0, ApexLifeTuning::MaxInstanceUpdates - Used));
		TickHeli(Dt);
		PushDirtyBatches();
	}

	if (NumLensRestored > 0)
	{
		UE_LOG(LogApex, Display, TEXT("ApexLife: lens clearance released %d flyers / cars, %d of them pushed as teleports"), NumLensRestored,
			NumLensRestoredTeleport);
		NumLensRestoredTotal += NumLensRestored;
		NumLensRestored = 0;
		NumLensRestoredTeleport = 0;
	}
	if (NumTeleportPushes > 0 && Now - LastTeleportLog > 30.0)
	{
		UE_LOG(LogApex, Log, TEXT("ApexLife: %d stale or wrapped lane pushes sent as teleports in the last %.0f s"), NumTeleportPushes, Now - LastTeleportLog);
		NumTeleportPushes = 0;
		LastTeleportLog = Now;
	}

	const double Ms = (FPlatformTime::Seconds() - TickStart) * 1000.0;
	TickMsAvg = TickMsAvg <= 0.0 ? Ms : FMath::Lerp(TickMsAvg, Ms, 0.02);
	if (TickMsAvg > ApexLifeTuning::TickBudgetMs && Now - LastBudgetWarn > 30.0)
	{
		LastBudgetWarn = Now;
		UE_LOG(LogApex, Warning, TEXT("ApexLife: tick %.3f ms (avg) is over the %.1f ms budget; try apex.World.Traffic 0.5 or apex.World.LightPool 16"),
			TickMsAvg, ApexLifeTuning::TickBudgetMs);
	}
}
