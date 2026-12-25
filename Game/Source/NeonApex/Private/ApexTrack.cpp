#include "ApexTrack.h"
#include "ApexTrackPieces.h"
#include "ApexScenery.h"
#include "ApexEnvironment.h"
#include "ApexCatalog.h"
#include "ApexTypes.h"
#include "ApexAssetRegistry.h"
#include "ApexRoadDecals.h"
#include "ApexSetPieces.h"
#include "ApexTrafficCar.h"
#include "ApexVehicle.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/Texture2D.h"
#include "Kismet/GameplayStatics.h"
#include "TextureResource.h"
#include "Components/SceneComponent.h"
#include "Components/SplineComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "ProceduralMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Engine/CollisionProfile.h"
#include "EngineUtils.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Math/RotationMatrix.h"
#include "UObject/ConstructorHelpers.h"
#include "HAL/PlatformTime.h"

TWeakObjectPtr<AApexTrack> AApexTrack::CachedTrack;

namespace ApexTrackTuning
{
	constexpr float SampleSpacing = 200.f;        // cm between precomputed samples
	constexpr int32 SamplesPerChunk = 100;        // road / wall mesh chunk size (keeps collision cooking small)
	constexpr float WallHeight = 110.f;
	constexpr float StripTopCm = 9.f, StripLowCm = 13.f;   // barrier neon tubes
	const TCHAR* const BarrierNightMaterial = TEXT("/Game/NeonApex/Barrier/MI_Barrier_Night.MI_Barrier_Night");
	const TCHAR* const BarrierDayMaterial = TEXT("/Game/NeonApex/Barrier/MI_Barrier_Day.MI_Barrier_Day");
	const TCHAR* const TrackPaintMaterial = TEXT("/Game/NeonApex/Materials/World/M_Apex_TrackPaint.M_Apex_TrackPaint");
	constexpr float BarrierSheetCm = 400.f;       // height of the T_Barrier_* sheets
	constexpr float BarrierWearCm = 3200.f;       // length of T_Barrier_Wear
	constexpr float DeckSkinCm = 9.5f;            // the sky deck's top stands 7 to 8 cm over the road line
	constexpr float LampHeightCm = 236.f;         // wall washers on tall walls
	const TCHAR* const TrackNeonMaterial = TEXT("/Game/NeonApex/Materials/World/M_Apex_TrackNeon.M_Apex_TrackNeon");
	constexpr float CatchFenceHeight = 350.f;     // around big-jump landings
	constexpr float RampFenceHeight = 260.f;      // after kickers / barrel rolls
	constexpr int32 NumCheckpoints = 24;

	// Big jump takeoff. See the ballistics note in BuildFeatures() and JumpRampHeight01() for the face.
	// 10 deg at the lip in the world (BuildFeatures adds the road's grade to the length). The old 10 deg parabola ran
	// its curvature right up to the lip and its rows were spaced by road distance: the lip rows measured 14.6-16.2 deg
	// and cars left at 14-16 deg, rolling some. A 9 deg trial of this face launched them at 8.7-9.0 deg, untrimmed.
	constexpr float JumpLipHeight = 300.f;
	constexpr float JumpExitPitchDeg = 10.f;
	// Face curvature shape (fractions of the ramp length): eased in over the first 10 %, constant, eased out to zero
	// over the last 15 % so the car arrives at the lip with the springs back at ride height.
	constexpr float JumpFaceEaseIn = 0.10f, JumpFaceEaseOut = 0.15f;
	constexpr float JumpDefaultGap = 6000.f;
	constexpr float JumpLandingHeight = 180.f;
	constexpr float JumpLandingLength = 4200.f;

	// Kickers: gentle 7 deg on the main road (optional lane air), 15 deg on shortcuts (clear the obstacle).
	constexpr float KickerHeight = 100.f, KickerLength = 1600.f, KickerWidth = 700.f;
	constexpr float ShortcutKickerHeight = 200.f, ShortcutKickerLength = 1500.f;
	constexpr float ObstacleGapAfterLip = 1000.f;

	// Barrel roll: twisted ramp, 3 m at the centre of the lip, 25 deg cross-slope at the lip.
	constexpr float BarrelHeight = 300.f, BarrelLength = 3200.f, BarrelWidth = 900.f, BarrelTwistDeg = 25.f;

	// Recommended-speed model.
	constexpr float Gravity = 980.f;
	constexpr float LateralGrip = 1.85f * 980.f;  // arcade grip, cm/s^2
	constexpr float BrakeDecel = 1.15f * 980.f;
	constexpr float MinKmh = 85.f, MaxKmh = 420.f;
}

using namespace ApexTrackTuning;

static TAutoConsoleVariable<float> CVarStreetReflections(TEXT("apex.World.StreetReflections"), 1.f,
	TEXT("Night roads: strength of the street's analytic reflections in the wet asphalt. 0 turns them off (A/B)."));

namespace
{
	/** Big-jump face: normalised curvature along the ramp (S 0 at the toe, 1 at the lip), peak 1. */
	float JumpFaceCurvature(float S)
	{
		const auto Smooth = [](float X) { X = FMath::Clamp(X, 0.f, 1.f); return X * X * (3.f - 2.f * X); };
		if (S < JumpFaceEaseIn)
		{
			return Smooth(S / JumpFaceEaseIn);
		}
		return S > 1.f - JumpFaceEaseOut ? Smooth((1.f - S) / JumpFaceEaseOut) : 1.f;
	}

	/** Slope (C1) and height (C2) integrals of JumpFaceCurvature, tabulated once. */
	struct FJumpFaceTable
	{
		static constexpr int32 N = 512;
		float C1[N + 1];
		float C2[N + 1];
		FJumpFaceTable()
		{
			C1[0] = C2[0] = 0.f;
			for (int32 i = 0; i < N; ++i)
			{
				C1[i + 1] = C1[i] + JumpFaceCurvature(((float)i + 0.5f) / (float)N) / (float)N;
				C2[i + 1] = C2[i] + 0.5f * (C1[i] + C1[i + 1]) / (float)N;
			}
		}
		static const FJumpFaceTable& Get()
		{
			static const FJumpFaceTable Table;
			return Table;
		}
	};

	/** Face height at S as a fraction of the lip height (0 at the toe, 1 at the lip). */
	float JumpRampHeight01(float S)
	{
		const FJumpFaceTable& T = FJumpFaceTable::Get();
		const float X = FMath::Clamp(S, 0.f, 1.f) * (float)FJumpFaceTable::N;
		const int32 I = FMath::Min(FMath::FloorToInt(X), FJumpFaceTable::N - 1);
		return FMath::Lerp(T.C2[I], T.C2[I + 1], X - (float)I) / T.C2[FJumpFaceTable::N];
	}

	/** Ramp length for a lip height and lip angle: the face rises H with slope tan(Pitch) at the lip. */
	float JumpRampLength(float Height, float PitchDeg)
	{
		const FJumpFaceTable& T = FJumpFaceTable::Get();
		return Height * T.C1[FJumpFaceTable::N] / (T.C2[FJumpFaceTable::N] * FMath::Tan(FMath::DegreesToRadians(PitchDeg)));
	}
}

// =================================================================================================== mesh builder

void FApexMeshBuilder::Reset()
{
	Vertices.Reset();
	Triangles.Reset();
	Normals.Reset();
	UVs.Reset();
	Colors.Reset();
	Tangents.Reset();
	UV1s.Reset();
}

int32 FApexMeshBuilder::AddVertex(const FVector& P, const FVector& N, const FVector2D& UV, const FLinearColor& Color, const FVector& TangentX)
{
	Vertices.Add(P);
	Normals.Add(N);
	UVs.Add(UV);
	Colors.Add(Color);
	Tangents.Add(FProcMeshTangent(TangentX, false));
	return Vertices.Num() - 1;
}

void FApexMeshBuilder::AddTriangle(int32 A, int32 B, int32 C, const FVector& Facing)
{
	// Unreal's front faces are wound so that (B-A) x (C-A) points AWAY from the viewer (see DrawBox in
	// PrimitiveDrawingUtils.cpp and UKismetProceduralMeshLibrary::GenerateBoxMesh). Fix up the order so the
	// front face always looks along Facing, whatever order the caller listed the corners in.
	// UE-API-CHECK: if every procedural surface renders inside-out in 5.8, flip this comparison.
	const FVector Cross = FVector::CrossProduct(Vertices[B] - Vertices[A], Vertices[C] - Vertices[A]);
	if (FVector::DotProduct(Cross, Facing) > 0.0)
	{
		Triangles.Add(A); Triangles.Add(C); Triangles.Add(B);
	}
	else
	{
		Triangles.Add(A); Triangles.Add(B); Triangles.Add(C);
	}
}

void FApexMeshBuilder::AddQuad(int32 A, int32 B, int32 C, int32 D, const FVector& Facing)
{
	AddTriangle(A, B, C, Facing);
	AddTriangle(A, C, D, Facing);
}

void FApexMeshBuilder::AddFlatQuad(const FVector& A, const FVector& B, const FVector& C, const FVector& D, const FVector& Facing, const FLinearColor& Color, float UVScale)
{
	const FVector N = Facing.GetSafeNormal();
	const FVector T = (B - A).GetSafeNormal();
	const float LenU = (float)FVector::Dist(A, B) * UVScale;
	const float LenV = (float)FVector::Dist(A, D) * UVScale;
	const int32 IA = AddVertex(A, N, FVector2D(0.f, 0.f), Color, T);
	const int32 IB = AddVertex(B, N, FVector2D(LenU, 0.f), Color, T);
	const int32 IC = AddVertex(C, N, FVector2D(LenU, LenV), Color, T);
	const int32 ID = AddVertex(D, N, FVector2D(0.f, LenV), Color, T);
	AddQuad(IA, IB, IC, ID, N);
}

void FApexMeshBuilder::Commit(UProceduralMeshComponent* Mesh, int32 SectionIndex, bool bCollision, UMaterialInterface* Material) const
{
	if (!Mesh || IsEmpty())
	{
		return;
	}
	// Builders work in world space (track samples are world positions) but PMC vertices are component-local, so
	// convert when the owning actor is not at the origin with identity rotation / scale.
	const FTransform& ToWorld = Mesh->GetComponentTransform();
	const TArray<FVector2D> NoUV;
	// UE-API-CHECK: CreateMeshSection_LinearColor(Section, Verts, Tris, Normals, UV0, Colors, Tangents, bCreateCollision[, bSRGBConversion]).
	if (ToWorld.Equals(FTransform::Identity, 1.e-4))
	{
		Mesh->CreateMeshSection_LinearColor(SectionIndex, Vertices, Triangles, Normals, UVs, UV1s, NoUV, NoUV, Colors, Tangents, bCollision);
	}
	else
	{
		TArray<FVector> LocalVerts;
		TArray<FVector> LocalNormals;
		TArray<FProcMeshTangent> LocalTangents;
		LocalVerts.Reserve(Vertices.Num());
		LocalNormals.Reserve(Normals.Num());
		LocalTangents.Reserve(Tangents.Num());
		for (const FVector& V : Vertices)
		{
			LocalVerts.Add(ToWorld.InverseTransformPosition(V));
		}
		for (const FVector& N : Normals)
		{
			LocalNormals.Add(ToWorld.InverseTransformVectorNoScale(N));
		}
		for (const FProcMeshTangent& T : Tangents)
		{
			LocalTangents.Add(FProcMeshTangent(ToWorld.InverseTransformVectorNoScale(T.TangentX), T.bFlipTangentY));
		}
		Mesh->CreateMeshSection_LinearColor(SectionIndex, LocalVerts, Triangles, LocalNormals, UVs, UV1s, NoUV, NoUV, Colors, LocalTangents, bCollision);
	}
	if (Material)
	{
		Mesh->SetMaterial(SectionIndex, Material);
	}
}

// =================================================================================================== actor

AApexTrack::AApexTrack()
{
	PrimaryActorTick.bCanEverTick = true;           // only on wet night tracks: the cars in the road's reflections
	PrimaryActorTick.bStartWithTickEnabled = false;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork; // after the cars have moved
	SetCanBeDamaged(false);

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Static);
	RootComponent = Root;

	MainSpline = CreateDefaultSubobject<USplineComponent>(TEXT("MainSpline"));
	MainSpline->SetupAttachment(Root);
	MainSpline->SetClosedLoop(true);
	MainSpline->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(ApexConst::CubeMesh);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylinderFinder(ApexConst::CylinderMesh);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereFinder(ApexConst::SphereMesh);
	CubeMesh = CubeFinder.Succeeded() ? CubeFinder.Object : nullptr;
	CylinderMesh = CylinderFinder.Succeeded() ? CylinderFinder.Object : nullptr;
	SphereMesh = SphereFinder.Succeeded() ? SphereFinder.Object : nullptr;
}

AApexTrack* AApexTrack::Get(const UObject* WorldContext)
{
	if (!WorldContext || !GEngine)
	{
		return nullptr;
	}
	UWorld* World = GEngine->GetWorldFromContextObject(WorldContext, EGetWorldErrorMode::ReturnNull);
	if (!World)
	{
		return nullptr;
	}
	if (AApexTrack* Cached = CachedTrack.Get())
	{
		if (Cached->GetWorld() == World && !Cached->IsActorBeingDestroyed())
		{
			return Cached;
		}
	}
	for (TActorIterator<AApexTrack> It(World); It; ++It)
	{
		if (!It->IsActorBeingDestroyed())
		{
			CachedTrack = *It;
			return *It;
		}
	}
	return nullptr;
}

void AApexTrack::BeginPlay()
{
	Super::BeginPlay();
	if (!CachedTrack.IsValid())
	{
		CachedTrack = this;
	}
	if (bBuildOnBeginPlay && !bBuilt)
	{
		BuildTrack(DefaultTrackId);
	}
}

void AApexTrack::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (CachedTrack.Get() == this)
	{
		CachedTrack.Reset();
	}
	Super::EndPlay(EndPlayReason);
}

FName AApexTrack::GetTrackId() const
{
	return Layout ? Layout->Id : DefaultTrackId;
}

float AApexTrack::SmoothStep01(float X)
{
	X = FMath::Clamp(X, 0.f, 1.f);
	return X * X * (3.f - 2.f * X);
}

// =================================================================================================== build

void AApexTrack::BuildTrack(FName TrackId)
{
	const FApexTrackLayout* Found = ApexTrackLayouts::Find(TrackId);
	if (!Found)
	{
		UE_LOG(LogApex, Warning, TEXT("ApexTrack: unknown track '%s', using '%s'."), *TrackId.ToString(), *ApexTrackLayouts::GetAll()[0].Id.ToString());
	}
	const FApexTrackLayout& L = Found ? *Found : ApexTrackLayouts::GetAll()[0];
	if (bBuilt && Layout == &L)
	{
		return; // idempotent
	}

	const double StartTime = FPlatformTime::Seconds();
	ClearBuilt();
	Layout = &L;
	BuiltTrackId = L.Id;
	if (L.Points.Num() < 4)
	{
		UE_LOG(LogApex, Error, TEXT("ApexTrack: layout '%s' has too few points."), *L.Id.ToString());
		Layout = nullptr;
		return;
	}

	CreateMaterials();
	BuildMainRoad();
	BuildShortcutRoads();
	BuildFeatures();
	ApplyFeatureZonesToSamples();
	for (FApexTrackRoad& Road : Roads)
	{
		ComputeDriveData(Road);
	}

	// Cached tables.
	const float Lap = Roads[0].Length;
	MinZ = TNumericLimits<float>::Max();
	float MinHalfWidth = TNumericLimits<float>::Max();
	for (const FApexTrackRoad& Road : Roads)
	{
		for (const FApexTrackSample& S : Road.Samples)
		{
			MinZ = FMath::Min(MinZ, (float)S.Location.Z);
		}
	}
	for (const FApexTrackSample& S : Roads[0].Samples)
	{
		if (S.bRoad)
		{
			MinHalfWidth = FMath::Min(MinHalfWidth, S.HalfWidth);
		}
	}
	const float Lane = (MinHalfWidth * 2.f / 4.f) * 0.92f;
	TrafficLanes = { -1.5f * Lane, -0.5f * Lane, 0.5f * Lane, 1.5f * Lane };
	CheckpointDistances.SetNum(NumCheckpoints);
	for (int32 i = 0; i < NumCheckpoints; ++i)
	{
		CheckpointDistances[i] = Lap * (float)i / (float)NumCheckpoints;
	}

	for (int32 r = 0; r < Roads.Num(); ++r)
	{
		BuildRoadMeshes(r);
	}
	BuildTunnels();
	BuildBarrierLamps();
	BuildForkNoses();
	BuildRamps();
	BuildStartGantry();
	BuildCornerSigns();
	BuildPillars();
	SpawnPieces();

	bBuilt = true;
	ValidateLayout();
	SpawnScenery();
	ApexRoadDecals::Build(*this, Scenery, RoadMID, ShortcutRoadMID);   // ribbon variant per road + road decals
	if (Layout->Theme.bNight)
	{
		BakeStreetLight(0, RoadMID);
		if (Roads.Num() > 1)
		{
			BakeStreetLight(1, ShortcutRoadMID);
		}
	}
	SetActorTickEnabled(StreetTextures.Num() > 0);
	NotifyEnvironment();
	UE_LOG(LogApex, Log, TEXT("ApexTrack: built '%s' in %.0f ms (%d components, %d actors)."), *L.Id.ToString(),
		(FPlatformTime::Seconds() - StartTime) * 1000.0, GeneratedComponents.Num(), SpawnedActors.Num());
}

void AApexTrack::ClearBuilt()
{
	for (UActorComponent* C : GeneratedComponents)
	{
		if (C)
		{
			C->DestroyComponent();
		}
	}
	GeneratedComponents.Reset();
	for (AActor* A : SpawnedActors)
	{
		if (IsValid(A))
		{
			A->Destroy();
		}
	}
	SpawnedActors.Reset();
	Scenery = nullptr;
	for (USplineComponent* S : Shortcuts)
	{
		if (S)
		{
			S->DestroyComponent();
		}
	}
	Shortcuts.Reset();
	Roads.Reset();
	Features.Reset();
	NoRespawnZones.Reset();
	JumpZones.Reset();
	RampLines.Reset();
	GapZones.Reset();
	TunnelZones.Reset();
	CheckpointDistances.Reset();
	TrafficLanes.Reset();
	ContainerMIDs.Reset();
	StreetTextures.Reset();
	LampHoods.Reset();
	LampLenses.Reset();
	RoadCars.Reset();
	NextCarScan = 0.f;
	SetActorTickEnabled(false);
	if (MainSpline)
	{
		MainSpline->ClearSplinePoints(true);
	}
	bBuilt = false;
	Layout = nullptr;
}

void AApexTrack::CreateMaterials()
{
	const FApexTrackTheme& T = Layout->Theme;
	auto MakeSurface = [this](const TCHAR* Path, const FLinearColor& Color, float Metallic, float Roughness) -> UMaterialInstanceDynamic*
	{
		UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(Path), this);
		if (MID)
		{
			MID->SetVectorParameterValue(ApexConst::ParamColor, Color);
			MID->SetScalarParameterValue(ApexConst::ParamMetallic, Metallic);
			MID->SetScalarParameterValue(ApexConst::ParamRoughness, Roughness);
		}
		return MID;
	};

	// Slightly low roughness so the neon smears across the asphalt like a wet street.
	RoadMID = MakeSurface(ApexConst::RoadMaterial, T.RoadColor, 0.f, T.bNight ? 0.28f : 0.62f);
	ShortcutRoadMID = MakeSurface(ApexConst::RoadMaterial, T.RoadColor * 1.35f + T.GlowAccent * 0.01f, 0.f, 0.5f);
	UndersideMID = ApexAssets::MakePaint(this, T.UndersideColor, 0.1f, 0.75f);
	// Rough, low-metal concrete: a glossy wall mirrors the edge neon into a bright slab beside the camera.
	WallMID = nullptr;
	if (!T.bNight && Layout->bTerrainFollowsRoad)
	{
		// Desert day: stained sandy concrete (canyon roadside kit) on the wall UVs, which are in metres. Flat paint reads as
		// a blank cream slab in low sun.
		UApexAssetRegistry* Reg = UApexAssetRegistry::Get(this);
		if (UMaterialInterface* Concrete = Reg ? Reg->GetSlotMaterial(FName(TEXT("M_Canyon_Concrete")), FName(TEXT("environment_canyon_roadside"))) : nullptr)
		{
			WallMID = UMaterialInstanceDynamic::Create(Concrete, this);
			if (WallMID)
			{
				WallMID->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.66f, 0.6f, 0.58f));
				WallMID->SetScalarParameterValue(TEXT("UVScale"), 0.4f);
				WallMID->SetScalarParameterValue(TEXT("NormalUVScale"), 0.4f);
				WallMID->SetScalarParameterValue(TEXT("MacroVariation"), 0.6f);
			}
		}
	}
	if (!WallMID)
	{
		WallMID = ApexAssets::MakePaint(this, T.WallColor, 0.f, 0.85f);   // glossier, a passing underglow is a cyan slash on it
	}
	const TCHAR* const BarrierPath = T.bNight ? BarrierNightMaterial : BarrierDayMaterial;
	BarrierMat = ApexAssets::HasAuthoredMaterial(BarrierPath) ? ApexAssets::LoadMaterial(BarrierPath) : nullptr;
	RampMID = ApexAssets::MakePaint(this, T.WallColor * 0.6f + T.GlowAccent * 0.06f, 0.1f, 0.6f);
	// Ramp edges: a light strip at night, road-works orange by day (pink neon in full sun read as a rendering mistake).
	RampEdgeMID = T.bNight ? ApexAssets::MakeGlow(this, T.GlowAccent, T.GlowStrength * 0.7f) : ApexAssets::MakePaint(this, FLinearColor(0.62f, 0.17f, 0.02f), 0.f, 0.55f);
	// Paint on the ramp face: retroreflective at night (a fifth of the edge strip's light), flat paint by day.
	RampArrowMID = T.bNight ? ApexAssets::MakeGlow(this, T.GlowAccent, T.GlowStrength * 0.14f) : ApexAssets::MakePaint(this, FLinearColor(0.55f, 0.52f, 0.46f), 0.f, 0.6f);
	ReflectorMID = ApexAssets::MakeGlow(this, FLinearColor(1.f, 0.42f, 0.06f), T.bNight ? 1.6f : 0.35f);
	DarkMetalMID = ApexAssets::MakePaint(this, FLinearColor(0.03f, 0.03f, 0.036f), 0.8f, 0.3f);
	GlowPrimaryMID = ApexAssets::MakeGlow(this, T.GlowPrimary, T.GlowStrength);
	GlowSecondaryMID = ApexAssets::MakeGlow(this, T.GlowSecondary, T.GlowStrength * 0.85f);
	GlowAccentMID = ApexAssets::MakeGlow(this, T.GlowAccent, T.GlowStrength * 1.2f);
	GlowWhiteMID = ApexAssets::MakeGlow(this, FLinearColor(0.9f, 0.95f, 1.f), T.GlowStrength * 1.3f);
	// Wall-top neon sits right beside the chase camera: dimmer than the road-edge glow so bloom doesn't swamp the frame.
	WallGlowMID = ApexAssets::MakeGlow(this, T.GlowPrimary, T.GlowStrength * 0.6f);
	auto MakeStrip = [this](const FLinearColor& Color, float Strength, float WidthCm, float GrowDown, float MaxCm) -> UMaterialInstanceDynamic*
	{
		if (!ApexAssets::HasAuthoredMaterial(TrackNeonMaterial))
		{
			return ApexAssets::MakeGlow(this, Color, Strength);
		}
		UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(TrackNeonMaterial), this);
		if (MID)
		{
			MID->SetVectorParameterValue(ApexConst::ParamColor, Color);
			MID->SetScalarParameterValue(ApexConst::ParamEmissive, Strength);
			MID->SetScalarParameterValue(TEXT("WidthCm"), WidthCm);
			MID->SetScalarParameterValue(TEXT("GrowDown"), GrowDown);
			MID->SetScalarParameterValue(TEXT("MaxCm"), MaxCm);
		}
		return MID;
	};
	StripTopMID = MakeStrip(T.GlowPrimary, T.GlowStrength * 0.34f, StripTopCm, 1.f, 34.f);
	StripLowMID = MakeStrip(T.GlowSecondary, T.GlowStrength * 0.40f, StripLowCm, 0.f, 46.f);
	TunnelGuideMID = MakeStrip(T.GlowPrimary, T.GlowStrength * 0.22f, StripLowCm, 0.f, 46.f);
	// A chevron board has to read, not burn: at the wall-neon strength the arrows clipped to white.
	ChevronMID = ApexAssets::MakeGlow(this, T.GlowAccent, T.bNight ? 2.4f : 5.f);
	LaneDashMID = ApexAssets::MakeGlow(this, FLinearColor(0.75f, 0.8f, 0.9f), T.bNight ? 0.7f : 1.5f);

	const FLinearColor ContainerColors[] = {
		FLinearColor(0.45f, 0.06f, 0.03f), FLinearColor(0.02f, 0.25f, 0.3f), FLinearColor(0.6f, 0.4f, 0.02f),
		FLinearColor(0.04f, 0.08f, 0.35f), FLinearColor(0.5f, 0.5f, 0.52f),
	};
	for (const FLinearColor& C : ContainerColors)
	{
		ContainerMIDs.Add(ApexAssets::MakePaint(this, C, 0.35f, 0.55f));
	}
}

void AApexTrack::SampleSpline(USplineComponent* Spline, const TArray<FApexTrackPoint>& Points, FApexTrackRoad& Road)
{
	const int32 NP = Points.Num();
	const bool bClosed = Road.bClosed;
	Road.Length = Spline->GetSplineLength();
	Road.ControlDistances.SetNum(NP + (bClosed ? 1 : 0));
	for (int32 i = 0; i < NP; ++i)
	{
		Road.ControlDistances[i] = Spline->GetDistanceAlongSplineAtSplinePoint(i);
	}
	if (bClosed)
	{
		Road.ControlDistances[NP] = Road.Length;
	}

	const int32 NumSegs = bClosed ? NP : NP - 1;
	const int32 N = FMath::Max(8, FMath::RoundToInt(Road.Length / SampleSpacing));
	Road.Spacing = Road.Length / (float)N;
	const int32 Count = bClosed ? N : N + 1;
	Road.Samples.SetNum(Count);
	Road.Bounds = FBox2D(ForceInit);
	Road.MaxHalfWidth = 0.f;

	auto PointAt = [&](int32 i) -> const FApexTrackPoint&
	{
		return bClosed ? Points[((i % NP) + NP) % NP] : Points[FMath::Clamp(i, 0, NP - 1)];
	};
	auto CatmullRom = [](float P0, float P1, float P2, float P3, float T)
	{
		const float T2 = T * T, T3 = T2 * T;
		return 0.5f * ((2.f * P1) + (-P0 + P2) * T + (2.f * P0 - 5.f * P1 + 4.f * P2 - P3) * T2 + (-P0 + 3.f * P1 - 3.f * P2 + P3) * T3);
	};

	int32 Seg = 0;
	for (int32 k = 0; k < Count; ++k)
	{
		const float D = FMath::Min((float)k * Road.Spacing, Road.Length);
		while (Seg < NumSegs - 1 && D >= Road.ControlDistances[Seg + 1])
		{
			++Seg;
		}
		const float SegLen = FMath::Max(Road.ControlDistances[Seg + 1] - Road.ControlDistances[Seg], 1.f);
		const float T = FMath::Clamp((D - Road.ControlDistances[Seg]) / SegLen, 0.f, 1.f);
		const FApexTrackPoint& P0 = PointAt(Seg - 1);
		const FApexTrackPoint& P1 = PointAt(Seg);
		const FApexTrackPoint& P2 = PointAt(Seg + 1);
		const FApexTrackPoint& P3 = PointAt(Seg + 2);

		FApexTrackSample& S = Road.Samples[k];
		S.Distance = D;
		S.MainDistance = D;
		S.HalfWidth = 0.5f * FMath::Lerp(P1.Width, P2.Width, SmoothStep01(T));
		S.BankDeg = CatmullRom(P0.BankDeg, P1.BankDeg, P2.BankDeg, P3.BankDeg, T);
		S.bTunnel = (P1.Flags & EApexTrackFlag::Tunnel) && (P2.Flags & EApexTrackFlag::Tunnel);
		const bool bNoWall = (P1.Flags & EApexTrackFlag::NoWall) && (P2.Flags & EApexTrackFlag::NoWall);
		S.bWallL = S.bWallR = !bNoWall;
		S.WallHeightL = S.WallHeightR = S.bTunnel ? TunnelHeight : WallHeight;
		S.bRoad = true;

		S.Location = Spline->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World);
		S.Forward = Spline->GetDirectionAtDistanceAlongSpline(D, ESplineCoordinateSpace::World).GetSafeNormal();
		if (S.Forward.IsNearlyZero())
		{
			S.Forward = FVector::ForwardVector;
		}
		FVector Right0 = FVector::CrossProduct(FVector::UpVector, S.Forward).GetSafeNormal();
		if (Right0.IsNearlyZero())
		{
			Right0 = FVector::RightVector;
		}
		const FVector Up0 = FVector::CrossProduct(S.Forward, Right0).GetSafeNormal();
		const float B = FMath::DegreesToRadians(S.BankDeg);
		const float CB = FMath::Cos(B), SB = FMath::Sin(B);
		// Positive bank lowers the right edge: rotate Right down and Up toward the right.
		S.Right = (Right0 * CB - Up0 * SB).GetSafeNormal();
		S.Up = (Up0 * CB + Right0 * SB).GetSafeNormal();

		Road.Bounds += FVector2D(S.Location.X, S.Location.Y);
		Road.MaxHalfWidth = FMath::Max(Road.MaxHalfWidth, S.HalfWidth);
	}
	Road.Bounds = Road.Bounds.ExpandBy(Road.MaxHalfWidth + 2500.f);
}

namespace
{
	/**
	 * Clamped tangents clamp X and Y separately, which turns the direction at a control point by several degrees inside a
	 * corner: the road kinked at every point of every corner and the barrier on the inside folded over itself (up to 57 cm in
	 * 2 m, a visible jog in the wall line). Give the points of a corner the tangent of the circle through their neighbours,
	 * or of the straight that ends there. Points inside a straight keep the clamped tangents, so ramps, jumps and set pieces
	 * stay where they were.
	 */
	void RoundCorners(USplineComponent* Spline, bool bClosed)
	{
		const int32 N = Spline->GetNumberOfSplinePoints();
		auto At = [&](int32 i) { return Spline->GetLocationAtSplinePoint(((i % N) + N) % N, ESplineCoordinateSpace::World); };
		struct FTangent { int32 Point; FVector Arrive, Leave; };
		TArray<FTangent> Out;
		for (int32 i = bClosed ? 0 : 1; i < (bClosed ? N : N - 1); ++i)
		{
			const FVector P = At(i);
			const FVector2D A(P - At(i - 1)), B(At(i + 1) - P);
			const double La = A.Size(), Lb = B.Size();
			if (La < 1.0 || Lb < 1.0)
			{
				continue;
			}
			const FVector2D Da = A / La, Db = B / Lb;
			const auto Same = [](const FVector2D& U, const FVector2D& V) { return FVector2D::DotProduct(U, V) > 0.99999; };   // 0.25 deg
			if (Same(Da, Db))
			{
				continue;
			}
			FVector2D Dir = (A / (La * La) + B / (Lb * Lb)).GetSafeNormal();
			const bool bAfterStraight = (bClosed || i >= 2) && Same(Da, FVector2D(At(i - 1) - At(i - 2)).GetSafeNormal());
			const bool bBeforeStraight = (bClosed || i + 2 < N) && Same(Db, FVector2D(At(i + 2) - At(i + 1)).GetSafeNormal());
			if (bAfterStraight != bBeforeStraight)
			{
				Dir = bAfterStraight ? Da : Db;
			}
			// Grade: level at a crest or a dip, else the harmonic mean of the two slopes (never steeper than twice the gentler).
			const double Ga = (P.Z - At(i - 1).Z) / La, Gb = (At(i + 1).Z - P.Z) / Lb;
			const double Grade = Ga * Gb > 0.0 ? 2.0 * Ga * Gb / (Ga + Gb) : 0.0;
			// A Hermite segment runs a circular arc at even speed when its tangents are a little longer than the chord.
			const auto Length = [&Dir](const FVector2D& Chord, double L)
			{
				const double Cos = FMath::Clamp(FVector2D::DotProduct(Dir, Chord), 0.2, 1.0);
				return L * 2.0 / (1.0 + Cos);
			};
			const double Ta = Length(Da, La), Tb = Length(Db, Lb);
			Out.Add({ i, FVector(Dir.X * Ta, Dir.Y * Ta, Grade * Ta), FVector(Dir.X * Tb, Dir.Y * Tb, Grade * Tb) });
		}
		for (const FTangent& T : Out)
		{
			Spline->SetTangentsAtSplinePoint(T.Point, T.Arrive, T.Leave, ESplineCoordinateSpace::World, false);
		}
		Spline->UpdateSpline();
	}
}

void AApexTrack::BuildMainRoad()
{
	const TArray<FApexTrackPoint>& Points = Layout->Points;
	MainSpline->ClearSplinePoints(false);
	for (const FApexTrackPoint& P : Points)
	{
		MainSpline->AddSplinePoint(P.Location, ESplineCoordinateSpace::World, false);
	}
	for (int32 i = 0; i < Points.Num(); ++i)
	{
		MainSpline->SetSplinePointType(i, ESplinePointType::CurveClamped, false);
	}
	MainSpline->SetClosedLoop(true, false);
	MainSpline->ReparamStepsPerSegment = 32;
	MainSpline->UpdateSpline();
	RoundCorners(MainSpline, true);

	Roads.Reserve(1 + Layout->Shortcuts.Num());
	FApexTrackRoad& Road = Roads.AddDefaulted_GetRef();
	Road.bClosed = true;
	Road.ShortcutIndex = INDEX_NONE;
	SampleSpline(MainSpline, Points, Road);
}

float AApexTrack::WrapMain(float Distance) const
{
	const float Lap = Roads.Num() > 0 ? Roads[0].Length : 0.f;
	if (Lap <= 1.f)
	{
		return 0.f;
	}
	float D = FMath::Fmod(Distance, Lap);
	if (D < 0.f)
	{
		D += Lap;
	}
	return D;
}

namespace
{
	/** True if D lies in [A, B] on a loop of length Lap (B may exceed Lap). */
	bool InWrappedRange(float D, float A, float B, float Lap)
	{
		if (Lap <= 1.f)
		{
			return false;
		}
		float X = FMath::Fmod(D - A, Lap);
		if (X < 0.f)
		{
			X += Lap;
		}
		return X <= (B - A);
	}
}

void AApexTrack::BuildShortcutRoads()
{
	const float Lap = Roads[0].Length;
	for (int32 s = 0; s < Layout->Shortcuts.Num(); ++s)
	{
		const FApexShortcutLayout& SL = Layout->Shortcuts[s];
		if (!Layout->Points.IsValidIndex(SL.BranchPoint) || !Layout->Points.IsValidIndex(SL.RejoinPoint))
		{
			UE_LOG(LogApex, Warning, TEXT("ApexTrack: shortcut %d has invalid branch/rejoin points; skipped."), s);
			continue;
		}
		const float Db = Roads[0].ControlDistances[SL.BranchPoint];
		float Dr = Roads[0].ControlDistances[SL.RejoinPoint];
		if (Dr <= Db)
		{
			Dr += Lap;
		}
		const float Par = FMath::Clamp(SL.ParallelLength, 1000.f, (Dr - Db) * 0.25f);
		const float HalfSc = SL.Width * 0.5f;

		// Anchors run alongside the main road (overlapping its edge by 1 m, 3 cm higher so nothing z-fights).
		auto Anchor = [&](float D) -> FApexTrackPoint
		{
			const FApexTrackFrame F = FrameAt(0, WrapMain(D));
			const float Off = SL.Side * (F.HalfWidth + HalfSc - 100.f);
			FApexTrackPoint P;
			P.Location = F.Location + F.Right * Off + F.Up * 3.f;
			P.Width = SL.Width;
			// Same bank as the main deck, so the overlapping strip is coplanar (no step at the fork).
			P.BankDeg = Roads[0].Samples[F.SampleIndex].BankDeg;
			return P;
		};
		TArray<FApexTrackPoint> Pts;
		Pts.Add(Anchor(Db));
		Pts.Add(Anchor(Db + Par));
		Pts.Append(SL.Points);
		Pts.Add(Anchor(Dr - Par));
		Pts.Add(Anchor(Dr));

		USplineComponent* Spline = NewObject<USplineComponent>(this, MakeUniqueObjectName(this, USplineComponent::StaticClass(), FName(*FString::Printf(TEXT("ShortcutSpline%d"), s))));
		Spline->SetupAttachment(Root);
		Spline->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Spline->RegisterComponent();
		AddInstanceComponent(Spline);
		Spline->ClearSplinePoints(false);
		for (const FApexTrackPoint& P : Pts)
		{
			Spline->AddSplinePoint(P.Location, ESplineCoordinateSpace::World, false);
		}
		for (int32 i = 0; i < Pts.Num(); ++i)
		{
			Spline->SetSplinePointType(i, ESplinePointType::CurveClamped, false);
		}
		Spline->SetClosedLoop(false, false);
		// Lock the parallel stretches to the main road's heading so the fork is a clean Y.
		const FVector FwdB = FrameAt(0, WrapMain(Db)).Forward;
		const FVector FwdB1 = FrameAt(0, WrapMain(Db + Par)).Forward;
		const FVector FwdR1 = FrameAt(0, WrapMain(Dr - Par)).Forward;
		const FVector FwdR = FrameAt(0, WrapMain(Dr)).Forward;
		const int32 Last = Pts.Num() - 1;
		Spline->SetTangentAtSplinePoint(0, FwdB * Par, ESplineCoordinateSpace::World, false);
		Spline->SetTangentAtSplinePoint(1, FwdB1 * Par, ESplineCoordinateSpace::World, false);
		Spline->SetTangentAtSplinePoint(Last - 1, FwdR1 * Par, ESplineCoordinateSpace::World, false);
		Spline->SetTangentAtSplinePoint(Last, FwdR * Par, ESplineCoordinateSpace::World, false);
		Spline->ReparamStepsPerSegment = 32;
		Spline->UpdateSpline();
		RoundCorners(Spline, false);
		Shortcuts.Add(Spline);

		FApexTrackRoad& Road = Roads.AddDefaulted_GetRef();
		Road.bClosed = false;
		Road.ShortcutIndex = s;
		Road.BranchDistance = Db;
		Road.RejoinDistance = Dr;
		Road.ParallelLength = Par;
		Road.Side = SL.Side;
		SampleSpline(Spline, Pts, Road);

		// Main-distance mapping: 1:1 along the parallel stretches, linear in between. Progress stays monotonic.
		const float S1 = Road.ControlDistances[1];
		const float S2 = Road.ControlDistances[Last - 1];
		const float Ls = Road.Length;
		const bool bInnerIsRight = SL.Side < 0.f; // shortcut left of main -> main is on its right
		for (FApexTrackSample& S : Road.Samples)
		{
			const float X = S.Distance;
			float Md;
			if (X <= S1)
			{
				Md = Db + X * (Par / FMath::Max(S1, 1.f));
			}
			else if (X >= S2)
			{
				Md = Dr - (Ls - X) * (Par / FMath::Max(Ls - S2, 1.f));
			}
			else
			{
				Md = FMath::Lerp(Db + Par, Dr - Par, (X - S1) / FMath::Max(S2 - S1, 1.f));
			}
			S.MainDistance = WrapMain(Md);
		}

		// Open the walls between the two roads for as long as they share asphalt: walk away from each fork until the
		// shortcut's inner edge is clear of the main road's edge by two wall thicknesses + 1 m (never less than the
		// old fixed openings). Otherwise each road's wall comes back while it still stands on the other road.
		const float InnerSign = bInnerIsRight ? 1.f : -1.f;
		const float ClearGap = 2.f * WallThickness + 100.f;
		const float MidX = 0.5f * (S1 + S2);
		const float MaxWalk = 20000.f;
		const int32 NS = Road.Samples.Num();
		auto IsClear = [&](int32 i, float& OutMainD) -> bool
		{
			const FApexTrackSample& S = Road.Samples[i];
			const FVector P = S.Location + S.Right * (InnerSign * S.HalfWidth);
			float Metric = 0.f;
			const int32 Mi = FindNearestSample(Roads[0], P, Metric);
			if (Mi == INDEX_NONE)
			{
				OutMainD = S.MainDistance;
				return true;
			}
			const FApexTrackSample& M = Roads[0].Samples[Mi];
			OutMainD = M.Distance;
			// Measured along the deck normal: on a banked deck the overlapping shortcut edge sits well above / below the
			// main centre in world Z while still lying on the same plane.
			if (FMath::Abs((float)FVector::DotProduct(P - M.Location, M.Up)) > 300.f)
			{
				return true; // passing over / under the main road, not beside it
			}
			const float Lat = (float)FVector::DotProduct(P - M.Location, M.Right);
			return Lat * SL.Side - M.HalfWidth > ClearGap;
		};
		float OpenX1 = S1 + 1500.f, OpenM1 = Db + Par + 1000.f;
		for (int32 i = 0; i < NS; ++i)
		{
			const float X = Road.Samples[i].Distance;
			if (X < S1)
			{
				continue;
			}
			if (X > MidX || X > S1 + MaxWalk)
			{
				break;
			}
			float Md = 0.f;
			if (IsClear(i, Md))
			{
				OpenX1 = FMath::Max(OpenX1, X + Road.Spacing);
				OpenM1 = FMath::Max(OpenM1, FMath::Min(Db + WrapMain(Md - Db) + 300.f, Db + Par + 1.5f * (X - S1) + 2000.f));
				break;
			}
		}
		float OpenX2 = S2 - 1500.f, OpenM2 = Dr - Par - 1000.f;
		for (int32 i = NS - 1; i >= 0; --i)
		{
			const float X = Road.Samples[i].Distance;
			if (X > S2)
			{
				continue;
			}
			if (X < MidX || X < S2 - MaxWalk)
			{
				break;
			}
			float Md = 0.f;
			if (IsClear(i, Md))
			{
				OpenX2 = FMath::Min(OpenX2, X - Road.Spacing);
				OpenM2 = FMath::Min(OpenM2, FMath::Max(Dr - WrapMain(Dr - Md) - 300.f, Dr - Par - 1.5f * (S2 - X) - 2000.f));
				break;
			}
		}
		for (FApexTrackSample& S : Road.Samples)
		{
			if (S.Distance < OpenX1 || S.Distance > OpenX2)
			{
				(bInnerIsRight ? S.bWallR : S.bWallL) = false;
			}
		}

		// The shortcut's outer wall swings out from the main road's edge at the fork and closes the lane down to it again before
		// the rejoin. It used to stop 11 m to one side, and a car still on the shortcut met the main wall's bare end nose first.
		const float Aside = SL.Width - 100.f + 12.f;       // 12 cm behind the main wall's face, so the joint catches nothing
		const float TaperIn = 0.7f * S1, TaperOut = (Ls - S2) + 1500.f;
		for (FApexTrackSample& S : Road.Samples)
		{
			const float In = Aside * FMath::Max3(0.f, 1.f - S.Distance / FMath::Max(TaperIn, 1.f), 1.f - (Ls - S.Distance) / FMath::Max(TaperOut, 1.f));
			(bInnerIsRight ? S.WallInL : S.WallInR) = In;
			if (In > 0.f)
			{
				(bInnerIsRight ? S.bWallL : S.bWallR) = true;
			}
		}

		// Open the main road's wall on the fork side.
		for (FApexTrackSample& S : Roads[0].Samples)
		{
			if (InWrappedRange(S.Distance, Db + 1.f, OpenM1, Lap) || InWrappedRange(S.Distance, OpenM2, Dr + 1.f, Lap))
			{
				(SL.Side < 0.f ? S.bWallL : S.bWallR) = false;
			}
		}
	}
}

// ------------------------------------------------------------------------------------------------- features
//
// BALLISTICS — why the big jumps are sized the way they are (x along the road, z up, lip at the origin):
//   takeoff: quadratic ramp h(s) = H (s/L)^2, so the exit slope is 2H/L = tan(theta). H = 3 m, theta = 10 deg
//            -> L = 2H / tan(theta) = 34 m of ramp.
//   flight:  z(x) = x tan(theta) - g x^2 / (2 v^2 cos^2(theta))
//   landing: a slope whose top sits h_land = 1.8 m above the road at the far edge of the gap, so a car only has
//            to reach z >= h_land - H (+ any road height change across the gap) at x = gap.
//   minimum speed to clear a gap G:  v^2 >= g G^2 / (2 cos^2(theta) (G tan(theta) - (h_land - H)))
//     harbor  G = 60 m, g = 1.0 g:  v >= 39.6 m/s = 143 km/h     (cruise into it is 250+ km/h)
//     canyon  G = 70 m, g = 1.0 g:  v >= 43.1 m/s = 155 km/h,  G = 55 m: 135 km/h
//   flight distance back to road level, t = (vz + sqrt(vz^2 + 2 g H)) / g, x = v cos(theta) t:
//     250 km/h: 183 m @ 1.0 g, 213 m @ 0.85 g.   330 km/h (nitro): 299 m @ 1.0 g, ~340 m @ 0.85 g.
//   so every big jump sits on a dead-straight run of >= 300 m after the lip, with 3.5 m catch fences.
//   ValidateLayout() recomputes all of this from the built geometry and logs it.
// Kicker (main road, optional lane): H = 1 m, 7.1 deg (the old 16 m parabola's exit slope; the eased face is ~15.6 m
//   on level road). 250 km/h: ~1.9 s airtime, 130 m, 3.7 m apex.
// Shortcut kicker: H = 2 m, 14.9 deg (old 15 m parabola; eased face ~14.6 m on level road); clears a 2.6 m container stack 10..22 m past the lip from
//   ~90 km/h up (z(22 m) = 2 + 22 tan(15) - g 22^2 / (2 v^2 cos^2) >= 3.1 m).
// Barrel roll: lip centre 3 m, exit pitch atan(2*3/32) = 10.6 deg (eased face ~31 m on level road), 25 deg twist. At 200 km/h the car is in the
//   air ~2.3 s; AApexRampTrigger tops the roll rate up so the roll completes with ~15% of the flight to spare.

void AApexTrack::BuildFeatures()
{
	// Every ramp face (big jump, kicker, barrel-roll centre line) uses the eased JumpRampHeight01() profile and sits on
	// the road (lifted straight up off the plan heading), so its angle in the world is the road's grade at the lip plus
	// the face's own slope, over however much ground the ramp's distance span really covers. Both are measured here and
	// the length solved so the lip leaves at PitchDeg in the world with the face rising Height. Before this the canyon
	// big-jump lips measured 14.6-16.2 deg against a 9-10 deg nominal face. (The canyon 14.9 deg kicker that launches at
	// ~15.5 deg is the construction set piece's imported SM_SP_PlankKicker, not one of these.)
	auto SolveFaceLength = [this](int32 RoadIndex, float D, float Lateral, float Height, float PitchDeg, const TCHAR* What) -> float
	{
		const float LNom = JumpRampLength(Height, PitchDeg);
		const float TanTh = FMath::Tan(FMath::DegreesToRadians(PitchDeg));
		auto At = [this, RoadIndex, Lateral](float Dist)
		{
			const FApexTrackFrame Fr = FrameAt(RoadIndex, Dist);
			return Fr.Location + Fr.Right * Lateral;
		};
		const FVector PLip = At(D);
		const FVector PIn = At(D - 300.f);
		const float Run = FMath::Max((float)FVector::Dist2D(PLip, PIn), 1.f);
		const float Grade = (float)(PLip.Z - PIn.Z) / Run;
		float Len = LNom, Ratio = 1.f;
		for (int32 It = 0; It < 3; ++It)
		{
			Ratio = FMath::Clamp((float)FVector::Dist2D(PLip, At(D - Len)) / Len, 0.3f, 1.2f);
			const float FaceTan = FMath::Max(TanTh - Grade, FMath::Tan(FMath::DegreesToRadians(FMath::Min(4.f, PitchDeg * 0.5f))));
			Len = FMath::Clamp(LNom * (TanTh / FaceTan) / Ratio, 0.7f * LNom, 2.5f * LNom);
		}
		UE_LOG(LogApex, Log, TEXT("ApexTrack: %s at %.0f m: road grade at the lip %.1f deg, ground per metre of road %.2f -> ramp %.1f m (level-road nominal %.1f m), lip %.2f m @ %.1f deg."),
			What, D / 100.f, FMath::RadiansToDegrees(FMath::Atan(Grade)), Ratio, Len / 100.f, LNom / 100.f, Height / 100.f, PitchDeg);
		return Len;
	};

	auto AddForPoint = [this, &SolveFaceLength](int32 RoadIndex, const FApexTrackPoint& P, float D)
	{
		const FApexTrackFrame F = FrameAt(RoadIndex, D);
		const float W = F.HalfWidth * 2.f;
		const bool bShortcut = RoadIndex > 0;

		if (P.Flags & EApexTrackFlag::BoostPad)
		{
			FApexTrackFeature B;
			B.Type = EApexTrackFeatureType::BoostPad;
			B.Road = RoadIndex;
			B.Distance = D;
			B.Length = 900.f;
			if (FMath::IsNearlyZero(P.FeatureLateral))
			{
				B.Width = FMath::Min(520.f, W * 0.36f);
				B.Lateral = -W * 0.22f;
				Features.Add(B);
				B.Lateral = W * 0.22f;
				Features.Add(B);
			}
			else
			{
				B.Width = 520.f;
				B.Lateral = P.FeatureLateral;
				Features.Add(B);
			}
		}
		if (P.Flags & EApexTrackFlag::Ramp)
		{
			FApexTrackFeature K;
			K.Type = EApexTrackFeatureType::Kicker;
			K.Road = RoadIndex;
			K.Distance = D;
			K.Lateral = P.FeatureLateral;
			K.Width = FMath::IsNearlyZero(P.FeatureLateral) ? W - 160.f : KickerWidth;
			K.Height = bShortcut ? ShortcutKickerHeight : KickerHeight;
			// Intended angle: the old parabola's exit slope over the nominal length (7.1 deg main road, 14.9 deg shortcut).
			K.ExitPitchDeg = FMath::RadiansToDegrees(FMath::Atan(2.f * K.Height / (bShortcut ? ShortcutKickerLength : KickerLength)));
			K.Length = SolveFaceLength(RoadIndex, D, K.Lateral, K.Height, K.ExitPitchDeg, bShortcut ? TEXT("shortcut kicker") : TEXT("kicker"));
			K.ObstacleLength = P.FeatureLength;
			Features.Add(K);
		}
		if (P.Flags & EApexTrackFlag::BigJump)
		{
			FApexTrackFeature J;
			J.Type = EApexTrackFeatureType::BigJump;
			J.Road = RoadIndex;
			J.Distance = D;
			J.Lateral = 0.f;
			J.Width = W - 100.f;
			J.Height = JumpLipHeight;
			J.ExitPitchDeg = JumpExitPitchDeg;
			J.Length = SolveFaceLength(RoadIndex, D, J.Lateral, J.Height, J.ExitPitchDeg, TEXT("big jump"));   // ~33 m on level road
			J.Gap = P.FeatureLength > 0.f ? P.FeatureLength : JumpDefaultGap;
			J.LandingHeight = JumpLandingHeight;
			J.LandingLength = JumpLandingLength;
			Features.Add(J);
		}
		if (P.Flags & EApexTrackFlag::BarrelRoll)
		{
			FApexTrackFeature R;
			R.Type = EApexTrackFeatureType::BarrelRoll;
			R.Road = RoadIndex;
			R.Distance = D;
			R.Lateral = FMath::IsNearlyZero(P.FeatureLateral) ? W * 0.2f : P.FeatureLateral;
			R.Width = FMath::Min(BarrelWidth, W * 0.5f);
			R.Height = BarrelHeight;
			R.TwistDeg = BarrelTwistDeg;
			// Raise the outer edge: the tilted surface then pushes the car back toward the middle of the road.
			R.RaiseSide = R.Lateral >= 0.f ? 1.f : -1.f;
			R.ExitPitchDeg = FMath::RadiansToDegrees(FMath::Atan(2.f * R.Height / BarrelLength));   // 10.6 deg at the lip centre
			R.Length = SolveFaceLength(RoadIndex, D, R.Lateral, R.Height, R.ExitPitchDeg, TEXT("barrel roll"));
			Features.Add(R);
		}
	};

	for (int32 i = 0; i < Layout->Points.Num(); ++i)
	{
		AddForPoint(0, Layout->Points[i], Roads[0].ControlDistances[i]);
	}
	for (int32 r = 1; r < Roads.Num(); ++r)
	{
		const FApexShortcutLayout& SL = Layout->Shortcuts[Roads[r].ShortcutIndex];
		for (int32 j = 0; j < SL.Points.Num(); ++j)
		{
			// Interior point j is spline point j + 2 (two generated anchors come first).
			AddForPoint(r, SL.Points[j], Roads[r].ControlDistances[j + 2]);
		}
	}

	// Tunnel runs on the main loop.
	const FApexTrackRoad& Main = Roads[0];
	const int32 N = Main.Samples.Num();
	for (int32 i = 0; i < N; ++i)
	{
		if (Main.Samples[i].bTunnel && !Main.Samples[(i - 1 + N) % N].bTunnel)
		{
			int32 j = i;
			while (j + 1 < N && Main.Samples[j + 1].bTunnel)
			{
				++j;
			}
			TunnelZones.Add(FVector2D(Main.Samples[i].Distance, Main.Samples[j].Distance + Main.Spacing));
		}
	}
}

void AApexTrack::ApplyFeatureZonesToSamples()
{
	const float Lap = Roads[0].Length;
	auto ForRange = [this, Lap](int32 RoadIndex, float A, float B, TFunctionRef<void(FApexTrackSample&, float /*Into*/)> Fn)
	{
		FApexTrackRoad& Road = Roads[RoadIndex];
		for (FApexTrackSample& S : Road.Samples)
		{
			if (Road.bClosed)
			{
				if (InWrappedRange(S.Distance, A, B, Lap))
				{
					float Into = FMath::Fmod(S.Distance - A, Lap);
					if (Into < 0.f) { Into += Lap; }
					Fn(S, Into);
				}
			}
			else if (S.Distance >= A && S.Distance <= B)
			{
				Fn(S, S.Distance - A);
			}
		}
	};
	auto RaiseWalls = [&ForRange](int32 RoadIndex, float A, float B, float Height)
	{
		const float Ramp = 2000.f;
		ForRange(RoadIndex, A - Ramp, B + Ramp, [&](FApexTrackSample& S, float Into)
		{
			const float Total = (B - A) + 2.f * Ramp;
			const float Edge = FMath::Min(Into, Total - Into);
			const float H = FMath::Lerp(WallHeight, Height, SmoothStep01(Edge / Ramp));
			if (!S.bTunnel)
			{
				S.WallHeightL = FMath::Max(S.WallHeightL, H);
				S.WallHeightR = FMath::Max(S.WallHeightR, H);
			}
		});
	};

	for (const FApexTrackFeature& F : Features)
	{
		const bool bMain = F.Road == 0;
		switch (F.Type)
		{
		case EApexTrackFeatureType::BigJump:
			ForRange(F.Road, F.Distance + 1.f, F.Distance + F.Gap - 1.f, [](FApexTrackSample& S, float)
			{
				S.bRoad = false;
				S.bWallL = S.bWallR = false;
			});
			RaiseWalls(F.Road, F.Distance - F.Length, F.Distance + F.Gap + 33000.f, CatchFenceHeight);
			if (bMain)
			{
				GapZones.Add(FVector2D(F.Distance, F.Distance + F.Gap));
				NoRespawnZones.Add(FVector2D(F.Distance - F.Length - 2000.f, F.Distance + F.Gap + F.LandingLength + 3000.f));
				JumpZones.Add(FVector2D(F.Distance - F.Length, F.Distance + F.Gap + F.LandingLength));
			}
			break;
		case EApexTrackFeatureType::BarrelRoll:
			RaiseWalls(F.Road, F.Distance - F.Length, F.Distance + 20000.f, RampFenceHeight);
			if (bMain)
			{
				NoRespawnZones.Add(FVector2D(F.Distance - F.Length - 1000.f, F.Distance + 1500.f));
				JumpZones.Add(FVector2D(F.Distance - F.Length, F.Distance + 500.f));
			}
			break;
		case EApexTrackFeatureType::Kicker:
			RaiseWalls(F.Road, F.Distance, F.Distance + 15000.f, RampFenceHeight);
			if (bMain)
			{
				NoRespawnZones.Add(FVector2D(F.Distance - F.Length - 500.f, F.Distance + 800.f));
				JumpZones.Add(FVector2D(F.Distance - F.Length, F.Distance + 300.f));
			}
			break;
		default:
			break;
		}
	}
}

void AApexTrack::ComputeDriveData(FApexTrackRoad& Road)
{
	TArray<FApexTrackSample>& S = Road.Samples;
	const int32 N = S.Num();
	if (N < 16)
	{
		return;
	}
	const bool bClosed = Road.bClosed;
	auto Idx = [N, bClosed](int32 i) { return bClosed ? ((i % N) + N) % N : FMath::Clamp(i, 0, N - 1); };

	// 1) Signed curvature from the heading change across +-3 samples (+ = right), then a +-5 sample box filter.
	TArray<float> Raw;
	Raw.SetNumZeroed(N);
	for (int32 i = 0; i < N; ++i)
	{
		const int32 A = Idx(i - 3), B = Idx(i + 3);
		const FVector& FA = S[A].Forward;
		const FVector& FB = S[B].Forward;
		const float HA = FMath::Atan2((float)FA.Y, (float)FA.X);
		const float HB = FMath::Atan2((float)FB.Y, (float)FB.X);
		const int32 Steps = bClosed ? 6 : FMath::Max(B - A, 1);
		Raw[i] = FMath::FindDeltaAngleRadians(HA, HB) / (Steps * Road.Spacing);
	}
	for (int32 i = 0; i < N; ++i)
	{
		float Sum = 0.f;
		for (int32 o = -5; o <= 5; ++o)
		{
			Sum += Raw[Idx(i + o)];
		}
		S[i].Curvature = Sum / 11.f;
	}

	// 2) Recommended speed: v = sqrt(a_lat / |k|), with a bonus for banking into the corner, then a backward
	//    braking pass so the table already "sees" corners ahead.
	//    Crests: over a convex vertical curve (curvature kv < 0) the tyres carry g + v^2 kv, so grip falls with speed:
	//    v^2 = a_lat / (|k| + a_lat (-kv) / g). Only in real corners (r < 600 m): a light straight crest is fine.
	//    (The descending right-hander after the harbor rooftop runout crests at ~250 km/h; AI cars overran it.)
	const int32 VStep = 5;
	const float VSpan = VStep * Road.Spacing;
	for (int32 i = 0; i < N; ++i)
	{
		const float AbsK = FMath::Max(FMath::Abs(S[i].Curvature), 1e-7f);
		const float BankS = FMath::Sin(FMath::DegreesToRadians(FMath::Abs(S[i].BankDeg)));
		const bool bInto = S[i].BankDeg * S[i].Curvature > 0.f;
		const float ALat = LateralGrip + Gravity * BankS * (bInto ? 1.f : -0.5f);
		float Den = AbsK;
		const int32 Ia = Idx(i - VStep), Ib = Idx(i + VStep);
		if (S[i].bRoad && S[Ia].bRoad && S[Ib].bRoad && AbsK > 1.f / 60000.f && (bClosed || (i - VStep >= 0 && i + VStep < N)))
		{
			const float Kv = (float)(S[Ib].Location.Z - 2.0 * S[i].Location.Z + S[Ia].Location.Z) / (VSpan * VSpan);
			Den += ALat * FMath::Max(-Kv, 0.f) / Gravity;
		}
		const float V = FMath::Sqrt(ALat / Den);
		S[i].RecommendedKmh = FMath::Clamp(V * ApexConst::CmsToKmh, MinKmh, MaxKmh);
	}
	const int32 Passes = bClosed ? 2 : 1;
	for (int32 Pass = 0; Pass < Passes; ++Pass)
	{
		for (int32 i = N - 1; i >= 0; --i)
		{
			const int32 Next = i + 1;
			if (!bClosed && Next >= N)
			{
				continue;
			}
			const float VNext = S[Idx(Next)].RecommendedKmh * ApexConst::KmhToCms;
			// Downhill eats into the braking: a - g * sin(grade).
			const float Drop = (float)(S[i].Location.Z - S[Idx(Next)].Location.Z) / Road.Spacing;
			const float Decel = FMath::Max(BrakeDecel - Gravity * FMath::Clamp(Drop, 0.f, 0.3f), 0.5f * BrakeDecel);
			const float VMax = FMath::Sqrt(VNext * VNext + 2.f * Decel * Road.Spacing);
			S[i].RecommendedKmh = FMath::Min(S[i].RecommendedKmh, VMax * ApexConst::CmsToKmh);
		}
	}

	// 3) Racing line: outside on entry, inside at the apex, outside on exit. Wide curvature (+-40 m) compared
	//    with the curvature 70 m ahead and behind.
	TArray<float> Wide;
	Wide.SetNumZeroed(N);
	for (int32 i = 0; i < N; ++i)
	{
		float Sum = 0.f;
		for (int32 o = -20; o <= 20; ++o)
		{
			Sum += S[Idx(i + o)].Curvature;
		}
		Wide[i] = Sum / 41.f;
	}
	const int32 Look = FMath::Max(1, FMath::RoundToInt(7000.f / Road.Spacing));
	const float KRef = 1.f / 15000.f; // a 150 m radius corner earns the full offset
	TArray<float> Offset;
	Offset.SetNumZeroed(N);
	for (int32 i = 0; i < N; ++i)
	{
		const float Score = (2.f * Wide[i] - Wide[Idx(i + Look)] - Wide[Idx(i - Look)]) / KRef;
		const float Usable = FMath::Max(S[i].HalfWidth - 300.f, 0.f);
		Offset[i] = FMath::Clamp(Score, -1.f, 1.f) * Usable * 0.8f;
	}
	for (int32 i = 0; i < N; ++i)
	{
		float Sum = 0.f;
		for (int32 o = -15; o <= 15; ++o)
		{
			Sum += Offset[Idx(i + o)];
		}
		S[i].RacingOffset = Sum / 31.f;
	}

	// Line up dead-centre for big jumps (from well before the takeoff until after the landing).
	const int32 RoadIndex = (int32)(&Road - Roads.GetData());
	const float Lap = Roads[0].Length;
	for (const FApexTrackFeature& F : Features)
	{
		if (F.Type != EApexTrackFeatureType::BigJump || F.Road != RoadIndex)
		{
			continue;
		}
		const float A = F.Distance - F.Length - 15000.f;
		const float B = F.Distance + F.Gap + F.LandingLength + 3000.f;
		for (FApexTrackSample& Smp : S)
		{
			float Into = Smp.Distance - A;
			if (bClosed)
			{
				Into = FMath::Fmod(Into, Lap);
				if (Into < 0.f) { Into += Lap; }
			}
			if (Into >= 0.f && Into <= B - A)
			{
				const float Edge = FMath::Min(Into, (B - A) - Into);
				Smp.RacingOffset *= 1.f - SmoothStep01(Edge / 6000.f);
			}
		}
	}
}

// ------------------------------------------------------------------------------------------------- frames

AApexTrack::FApexTrackFrame AApexTrack::FrameAt(int32 RoadIndex, float Distance) const
{
	FApexTrackFrame F;
	if (!Roads.IsValidIndex(RoadIndex) || Roads[RoadIndex].Samples.Num() == 0)
	{
		F.Location = GetActorLocation();
		return F;
	}
	const FApexTrackRoad& R = Roads[RoadIndex];
	const int32 N = R.Samples.Num();
	float D;
	if (R.bClosed)
	{
		D = FMath::Fmod(Distance, R.Length);
		if (D < 0.f)
		{
			D += R.Length;
		}
	}
	else
	{
		D = FMath::Clamp(Distance, 0.f, R.Length);
	}
	const float X = D / R.Spacing;
	int32 I0 = FMath::FloorToInt(X);
	float A = X - (float)I0;
	int32 I1;
	if (R.bClosed)
	{
		I0 = ((I0 % N) + N) % N;
		I1 = (I0 + 1) % N;
	}
	else
	{
		I0 = FMath::Clamp(I0, 0, N - 1);
		I1 = FMath::Min(I0 + 1, N - 1);
		if (I0 == N - 1)
		{
			A = 0.f;
		}
	}
	const FApexTrackSample& S0 = R.Samples[I0];
	const FApexTrackSample& S1 = R.Samples[I1];
	F.Location = FMath::Lerp(S0.Location, S1.Location, A);
	F.Forward = FMath::Lerp(S0.Forward, S1.Forward, A).GetSafeNormal();
	const FVector UpL = FMath::Lerp(S0.Up, S1.Up, A).GetSafeNormal();
	F.Right = FVector::CrossProduct(UpL, F.Forward).GetSafeNormal();
	F.Up = FVector::CrossProduct(F.Forward, F.Right).GetSafeNormal();
	F.HalfWidth = FMath::Lerp(S0.HalfWidth, S1.HalfWidth, A);
	F.Distance = D;
	F.SampleIndex = A < 0.5f ? I0 : I1;
	return F;
}

float AApexTrack::CrownHeight(float Lateral, float HalfWidth) const
{
	const float T = HalfWidth > 1.f ? Lateral / HalfWidth : 0.f;
	return FMath::Max(0.f, CrownCm * (1.f - T * T));
}

float AApexTrack::DeckSkinAt(int32 RoadIndex, float Distance) const
{
	if (RoadIndex != 0 || DeckSkin.Y <= DeckSkin.X)
	{
		return 0.f;
	}
	// up through the slab over its first metres, down again past its far edge
	return FMath::Clamp(FMath::Min((Distance - (float)DeckSkin.X) / 300.f, ((float)DeckSkin.Y + 600.f - Distance) / 600.f), 0.f, 1.f);
}

FTransform AApexTrack::GetSurfaceTransform(int32 Road, float Distance, float LateralOffset) const
{
	FTransform X = GetRoadTransform(Road, Distance, LateralOffset);
	const FApexTrackFrame F = FrameAt(Road, Distance);
	X.AddToTranslation(F.Up * ((DeckSkinCm - CrownHeight(LateralOffset, F.HalfWidth)) * DeckSkinAt(Road, Distance)));
	return X;
}

FTransform AApexTrack::GetRoadTransform(int32 Road, float Distance, float LateralOffset) const
{
	const FApexTrackFrame F = FrameAt(Road, Distance);
	const FVector Loc = F.Location + F.Right * LateralOffset + F.Up * CrownHeight(LateralOffset, F.HalfWidth);
	return FTransform(FRotationMatrix::MakeFromXZ(F.Forward, F.Up).ToQuat(), Loc);
}

// ------------------------------------------------------------------------------------------------- component helpers

/** One flat panel of cast concrete, drawn from the barrier sheet: feet, tops, facing, and metres along it (cm). */
static void CastQuad(FApexMeshBuilder& M, const FVector& FootA, const FVector& FootB, const FVector& TopB, const FVector& TopA, const FVector& Facing, float UA, float UB)
{
	const FVector N = Facing.GetSafeNormal();
	const FVector T = (FootB - FootA).GetSafeNormal() * (FVector::DotProduct(FVector::CrossProduct(FVector::UpVector, N), FootB - FootA) > 0.0 ? 1.f : -1.f);
	const float Sign = FVector::DotProduct(T, FootB - FootA) > 0.0 ? 1.f : -1.f;
	const FLinearColor VC(0.35f, 0.f, 0.f, 0.12f);
	const FVector P[4] = { FootA, FootB, TopB, TopA };
	const float U[4] = { UA, UB, UB, UA };
	int32 Ix[4];
	for (int32 q = 0; q < 4; ++q)
	{
		const float Z = q < 2 ? 0.f : (float)FVector::Dist(P[q], P[3 - q]);
		Ix[q] = M.AddVertex(P[q], N, FVector2D(Sign * U[q] / BarrierSheetCm, FMath::Min(Z, 380.f) / BarrierSheetCm), VC, T);
		M.UV1s.Add(FVector2D(U[q] / BarrierWearCm, 0.f));
	}
	M.AddQuad(Ix[0], Ix[1], Ix[2], Ix[3], N);
}

UProceduralMeshComponent* AApexTrack::NewMeshComponent(const TCHAR* BaseName, bool bCollision, bool bBlockCamera)
{
	UProceduralMeshComponent* M = NewObject<UProceduralMeshComponent>(this, MakeUniqueObjectName(this, UProceduralMeshComponent::StaticClass(), FName(BaseName)));
	M->bUseAsyncCooking = false;            // collision must exist before cars drop onto the grid
	M->bUseComplexAsSimpleCollision = true;
	M->SetMobility(EComponentMobility::Static);
	M->SetupAttachment(Root);
	M->SetCanEverAffectNavigation(false);
	if (bCollision)
	{
		M->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		if (!bBlockCamera)
		{
			M->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
		}
		M->SetGenerateOverlapEvents(false);
	}
	else
	{
		M->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		M->SetGenerateOverlapEvents(false);
	}
	M->RegisterComponent();
	AddInstanceComponent(M);
	GeneratedComponents.Add(M);
	return M;
}

UInstancedStaticMeshComponent* AApexTrack::NewInstancedComponent(const TCHAR* BaseName, UStaticMesh* Mesh, UMaterialInterface* Material, bool bCollision)
{
	if (!Mesh)
	{
		return nullptr;
	}
	UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(this, MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), FName(BaseName)));
	C->SetStaticMesh(Mesh);
	if (Material)
	{
		C->SetMaterial(0, Material);
	}
	C->SetMobility(EComponentMobility::Static);
	C->SetupAttachment(Root);
	C->SetCanEverAffectNavigation(false);
	C->SetCastShadow(bCollision);
	if (bCollision)
	{
		C->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		C->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	}
	else
	{
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	C->SetGenerateOverlapEvents(false);
	C->RegisterComponent();
	AddInstanceComponent(C);
	GeneratedComponents.Add(C);
	return C;
}

namespace
{
	/** Cube (100 cm, centred) instance transform spanning SizeCm, oriented by X / Z axes. */
	FTransform BoxXform(const FVector& Center, const FVector& AxisX, const FVector& AxisZ, const FVector& SizeCm)
	{
		return FTransform(FRotationMatrix::MakeFromXZ(AxisX, AxisZ).ToQuat(), Center, SizeCm / 100.f);
	}

	void AddInstancesSafe(UInstancedStaticMeshComponent* C, const TArray<FTransform>& Xforms)
	{
		if (C && Xforms.Num() > 0)
		{
			// UE-API-CHECK: AddInstances(Transforms, bShouldReturnIndices, bWorldSpace[, bUpdateNavigation]) in 5.8.
			C->AddInstances(Xforms, false, true);
		}
	}
}

// ------------------------------------------------------------------------------------------------- road meshes

void AApexTrack::BuildRoadMeshes(int32 RoadIndex)
{
	const FApexTrackRoad& R = Roads[RoadIndex];
	if (R.Samples.Num() < 2)
	{
		return;
	}

	// Gaps on this road, sorted.
	TArray<FVector2D> Gaps;
	for (const FApexTrackFeature& F : Features)
	{
		if (F.Type == EApexTrackFeatureType::BigJump && F.Road == RoadIndex)
		{
			Gaps.Add(FVector2D(F.Distance, FMath::Min(F.Distance + F.Gap, R.Length)));
		}
	}
	Gaps.Sort([](const FVector2D& A, const FVector2D& B) { return A.X < B.X; });

	struct FInterval { float A; float B; bool bCapA; bool bCapB; };
	TArray<FInterval> Intervals;
	float Cursor = 0.f;
	bool bCapCursor = !R.bClosed;
	for (const FVector2D& G : Gaps)
	{
		if (G.X > Cursor + 10.f)
		{
			Intervals.Add({ Cursor, (float)G.X, bCapCursor, true });
		}
		Cursor = (float)G.Y;
		bCapCursor = true;
	}
	if (R.Length > Cursor + 10.f)
	{
		Intervals.Add({ Cursor, R.Length, bCapCursor, !R.bClosed });
	}

	const bool bMain = RoadIndex == 0;
	if (bMain)
	{
		// The 440 m sky deck behind the harbor's rooftop jump (B-local X 100 to 540 m, ApexSetPiecesHarbor.cpp).
		DeckSkin = FVector2D::ZeroVector;
		UApexAssetRegistry* Reg = UApexAssetRegistry::Get(this);
		for (const FApexTrackFeature& F : Features)
		{
			if (F.Type == EApexTrackFeatureType::BigJump && F.Road == 0 && Layout->Style == EApexSceneryStyle::Harbor && FApexSetPieces::OwnsJumpRamp(*this, F)
				&& Reg && Reg->GetMesh(FName(TEXT("SM_SP_Rooftop_Runout"))))
			{
				DeckSkin = FVector2D(F.Distance + F.Gap + 10000.f, F.Distance + F.Gap + 54000.f);
			}
		}
	}
	const bool bDashes = !ApexAssets::HasAuthoredMaterial(ApexConst::RoadMaterial);
	// With the road ribbon (ApexRoadDecals swaps T_Road_Ribbon* into the road MIDs whenever the road-detail group is
	// imported) the ribbon carries its own curbs / neon edge, and the gutter drains sit where this strip would be.
	UApexAssetRegistry* Registry = UApexAssetRegistry::Get(this);
	const bool bEdgeLines = !(Registry && Registry->HasGroup(FName(TEXT("environment_road_detail"))));
	const FLinearColor RoadTag(0.f, 0.f, 0.f, 1.f);
	constexpr int32 Cols = 9;

	TArray<FApexTrackFrame> Frames;
	int32 ChunkId = 0;
	for (const FInterval& Iv : Intervals)
	{
		// Distances: exact interval ends plus every sample in between.
		TArray<float> Dists;
		Dists.Add(Iv.A);
		const int32 K0 = FMath::CeilToInt(Iv.A / R.Spacing);
		for (int32 k = K0; (float)k * R.Spacing < Iv.B - 1.f; ++k)
		{
			const float D = (float)k * R.Spacing;
			if (D > Iv.A + 1.f)
			{
				Dists.Add(D);
			}
		}
		Dists.Add(Iv.B);

		for (int32 Start = 0; Start < Dists.Num() - 1; Start += SamplesPerChunk)
		{
			const int32 End = FMath::Min(Start + SamplesPerChunk, Dists.Num() - 1);
			Frames.Reset();
			for (int32 k = Start; k <= End; ++k)
			{
				FApexTrackFrame F = FrameAt(RoadIndex, Dists[k]);
				F.Distance = Dists[k]; // keep unwrapped for UVs (the loop seam sits under the start line)
				Frames.Add(F);
			}
			const bool bCapStart = Iv.bCapA && Start == 0;
			const bool bCapEnd = Iv.bCapB && End == Dists.Num() - 1;

			FApexMeshBuilder Top, Under, Edge, Dash, SlabEnd;
			const int32 NF = Frames.Num();
			// Rebase V per chunk by whole ribbon periods: mesh UVs are stored at half precision, so raw
			// lap metres (several km) round to multi-metre steps and smear the road texture into streaks.
			// The road material repeats exactly every RibbonUVPeriodCm, so the rebase leaves no seams.
			const float UVPeriodCm = ApexRoadDecals::RibbonUVPeriodCm(*this, RoadIndex);
			const float UVPeriods = NF > 0 ? FMath::FloorToFloat(Frames[0].Distance / UVPeriodCm) : 0.f;
			const float UVBaseCm = UVPeriods * UVPeriodCm;
			for (int32 k = 0; k < NF; ++k)
			{
				const FApexTrackFrame& F = Frames[k];
				const float Hw = F.HalfWidth;
				const float V = (F.Distance - UVBaseCm) / 100.f;
				// Rain blows some 25 m into the tunnel, then the road dries out.
				float Dry = 1.f;
				if (R.Samples[F.SampleIndex].bTunnel)
				{
					int32 In = 0;
					const int32 NS = R.Samples.Num();
					while (In < 13 && R.Samples[(F.SampleIndex + In) % NS].bTunnel && R.Samples[(F.SampleIndex - In + NS) % NS].bTunnel)
					{
						++In;
					}
					Dry = 1.f - SmoothStep01((float)In / 13.f);
				}
				// Raised spans carry steel joints and slot drains (vertex blue). Over the sky deck behind the rooftop jump the road lies
				// flat on top of the set piece's own slab: the same wet asphalt all the way, and the deck's paint no longer shows.
				const float Skin = DeckSkinAt(RoadIndex, F.Distance);
				const bool bRaised = !Layout->bTerrainFollowsRoad && !R.Samples[F.SampleIndex].bTunnel && (float)F.Location.Z > Layout->GroundZ + 500.f;
				// Road surface: 9 columns with a slight crown.
				for (int32 j = 0; j < Cols; ++j)
				{
					const float T = -1.f + 2.f * (float)j / (float)(Cols - 1);
					const float Lat = T * Hw;
					const FVector P = F.Location + F.Right * Lat + F.Up * FMath::Lerp(CrownHeight(Lat, Hw), DeckSkinCm, Skin);
					const FVector N = (F.Up + F.Right * (2.f * CrownCm * Lat / FMath::Max(Hw * Hw, 1.f))).GetSafeNormal();
					FLinearColor C = RoadTag;
					C.R = 0.5f * (T + 1.f);
					C.G = (2.f * Hw) / 4000.f;
					C.B = bRaised ? 1.f : 0.f;
					C.A = Dry;
					Top.AddVertex(P, N, FVector2D((Lat + Hw) / 100.f, V), C, F.Right);
					Top.UV1s.Add(FVector2D(0.f, UVPeriods));
				}
				// Underside: left face, bottom, right face (separate verts for flat shading).
				const FVector Lt = F.Location - F.Right * Hw;
				const FVector Rt = F.Location + F.Right * Hw;
				const FVector Lb = Lt - F.Up * RoadThickness;
				const FVector Rb = Rt - F.Up * RoadThickness;
				Under.AddVertex(Lt, -F.Right, FVector2D(0.f, V), FLinearColor::White, F.Forward);
				Under.AddVertex(Lb, -F.Right, FVector2D(RoadThickness / 100.f, V), FLinearColor::White, F.Forward);
				Under.AddVertex(Lb, -F.Up, FVector2D(0.f, V), FLinearColor::White, F.Forward);
				Under.AddVertex(Rb, -F.Up, FVector2D(2.f * Hw / 100.f, V), FLinearColor::White, F.Forward);
				Under.AddVertex(Rt, F.Right, FVector2D(0.f, V), FLinearColor::White, F.Forward);
				Under.AddVertex(Rb, F.Right, FVector2D(RoadThickness / 100.f, V), FLinearColor::White, F.Forward);
				// Neon edge lines just inside each edge.
				for (int32 Side = -1; Side <= 1 && bEdgeLines; Side += 2)
				{
					// 12 cm line: wider strips bloom and mirror into the wall as one solid cyan sheet.
					const float LatA = Side * (Hw - 56.f);
					const float LatB = Side * (Hw - 44.f);
					Edge.AddVertex(F.Location + F.Right * LatA + F.Up * (CrownHeight(LatA, Hw) + 1.2f), F.Up, FVector2D(0.f, V), FLinearColor::White, F.Forward);
					Edge.AddVertex(F.Location + F.Right * LatB + F.Up * (CrownHeight(LatB, Hw) + 1.2f), F.Up, FVector2D(1.f, V), FLinearColor::White, F.Forward);
				}
			}
			for (int32 k = 0; k + 1 < NF; ++k)
			{
				const FVector Up = Frames[k].Up;
				for (int32 j = 0; j + 1 < Cols; ++j)
				{
					const int32 A = k * Cols + j, B = k * Cols + j + 1, C = (k + 1) * Cols + j + 1, D = (k + 1) * Cols + j;
					Top.AddQuad(A, B, C, D, Up);
				}
				const int32 U0 = k * 6, U1 = (k + 1) * 6;
				Under.AddQuad(U0 + 0, U0 + 1, U1 + 1, U1 + 0, -Frames[k].Right);
				Under.AddQuad(U0 + 2, U0 + 3, U1 + 3, U1 + 2, -Up);
				Under.AddQuad(U0 + 4, U0 + 5, U1 + 5, U1 + 4, Frames[k].Right);
				if (bEdgeLines)
				{
					const int32 E0 = k * 4, E1 = (k + 1) * 4;
					Edge.AddQuad(E0 + 0, E0 + 1, E1 + 1, E1 + 0, Up);
					Edge.AddQuad(E0 + 2, E0 + 3, E1 + 3, E1 + 2, Up);
				}
			}
			// End caps where the road stops at a jump gap (reads as a slab edge).
			auto Cap = [&](const FApexTrackFrame& F, const FVector& Facing)
			{
				const FVector Lt = F.Location - F.Right * F.HalfWidth;
				const FVector Rt = F.Location + F.Right * F.HalfWidth;
				if (!BarrierMat)
				{
					Under.AddFlatQuad(Lt, Rt, Rt - F.Up * RoadThickness, Lt - F.Up * RoadThickness, Facing);
					return;
				}
				const int32 NC = FMath::Max(1, FMath::RoundToInt(2.f * F.HalfWidth / BarrierSheetCm));
				for (int32 c = 0; c < NC; ++c)
				{
					const FVector A = FMath::Lerp(Lt, Rt, (float)c / NC), B = FMath::Lerp(Lt, Rt, (float)(c + 1) / NC);
					CastQuad(SlabEnd, A - F.Up * RoadThickness, B - F.Up * RoadThickness, B, A, Facing, c * BarrierSheetCm, (c + 1) * BarrierSheetCm);
				}
			};
			if (bCapStart) { Cap(Frames[0], -Frames[0].Forward); }
			if (bCapEnd) { Cap(Frames[NF - 1], Frames[NF - 1].Forward); }

			// Lane dashes (only when the authored road material isn't there to draw them).
			if (bDashes)
			{
				const float D0 = Frames[0].Distance, D1 = Frames[NF - 1].Distance;
				const float Period = 1200.f, DashLen = 300.f, DashHalfW = 7.f;
				for (float S = FMath::CeilToFloat(D0 / Period) * Period; S + DashLen <= D1; S += Period)
				{
					const FApexTrackFrame A = FrameAt(RoadIndex, S);
					const FApexTrackFrame B = FrameAt(RoadIndex, S + DashLen);
					const int32 NumLanes = bMain ? 3 : 1;
					for (int32 l = 0; l < NumLanes; ++l)
					{
						const float Frac = bMain ? (-0.5f + 0.5f * l) : 0.f;
						const float LatA = Frac * A.HalfWidth, LatB = Frac * B.HalfWidth;
						const FVector PA = A.Location + A.Right * LatA + A.Up * (CrownHeight(LatA, A.HalfWidth) + 1.f);
						const FVector PB = B.Location + B.Right * LatB + B.Up * (CrownHeight(LatB, B.HalfWidth) + 1.f);
						Dash.AddFlatQuad(PA - A.Right * DashHalfW, PA + A.Right * DashHalfW, PB + B.Right * DashHalfW, PB - B.Right * DashHalfW, A.Up);
					}
				}
			}

			UProceduralMeshComponent* PMC = NewMeshComponent(bMain ? TEXT("RoadChunk") : TEXT("ShortcutChunk"), true, true);
			// Non-colliding sections first: every CreateMeshSection call re-cooks the component's collision.
			Under.Commit(PMC, 0, false, UndersideMID);
			Edge.Commit(PMC, 1, false, WallGlowMID ? WallGlowMID.Get() : GlowPrimaryMID.Get());
			Dash.Commit(PMC, 2, false, LaneDashMID);
			SlabEnd.Commit(PMC, 4, false, BarrierMat);
			Top.Commit(PMC, 3, true, bMain ? RoadMID : ShortcutRoadMID);

			// Neighbouring frames on the same continuous ribbon (other chunk / across the loop seam), so walls only get
			// end caps where they really stop, not at every chunk boundary.
			int32 PrevSample = INDEX_NONE, NextSample = INDEX_NONE;
			if (Start > 0)
			{
				PrevSample = FrameAt(RoadIndex, Dists[Start - 1]).SampleIndex;
			}
			else if (!Iv.bCapA && R.bClosed)
			{
				PrevSample = FrameAt(RoadIndex, Iv.A - R.Spacing).SampleIndex;
			}
			if (End < Dists.Num() - 1)
			{
				NextSample = FrameAt(RoadIndex, Dists[End + 1]).SampleIndex;
			}
			else if (!Iv.bCapB && R.bClosed)
			{
				NextSample = FrameAt(RoadIndex, Iv.B + R.Spacing).SampleIndex;
			}
			BuildWallChunk(RoadIndex, Frames, ChunkId++, PrevSample, NextSample);
		}
	}
}

AApexTrack::FBarrierCast AApexTrack::BarrierCastAt(int32 RoadIndex, int32 Cast, int32 Side) const
{
	FBarrierCast C;
	const FApexTrackRoad& R = Roads[RoadIndex];
	const int32 NumCasts = FMath::Max(1, R.Samples.Num() / 2);
	Cast = R.bClosed ? ((Cast % NumCasts) + NumCasts) % NumCasts : FMath::Clamp(Cast, 0, NumCasts - 1);
	const FApexTrackSample& S = R.Samples[FMath::Min(Cast * 2, R.Samples.Num() - 1)];
	auto Rnd = [RoadIndex, Side](int32 N, uint32 Salt)
	{
		uint32 H = ((uint32)N + 1u) * 2654435761u ^ (Salt * 40503u + (uint32)(Side + 2) * 9176u + (uint32)RoadIndex * 131071u);
		H ^= H >> 15; H *= 2246822519u; H ^= H >> 13; H *= 3266489917u; H ^= H >> 16;
		return (float)(H & 0xFFFFFFu) / 16777216.f;
	};
	C.Variant = (Cast + (int32)(Rnd(Cast / 2, 1u) * 3.f)) & 3;
	C.Shade = Rnd(Cast, 2u);
	// Four sheets in a row read as wallpaper on a straight: half of the bare casts are turned round, and the 32 m of stains start
	// somewhere else every few casts (a joint hides the change).
	C.bFlip = Rnd(Cast, 11u) < 0.5f;
	C.Wear = Rnd(Cast / 5, 12u);
	if (S.bTunnel)
	{
		C.bLowTube = true;   // the guide line at the kerb: the lining (FApexSetPiecesHarbor) leaves it free and is baked with its light
		return C;
	}
	const bool bNight = Layout && Layout->Theme.bNight;
	const float Outside = S.Curvature > 0.f ? -1.f : 1.f;
	const bool bCorner = FMath::Abs(S.Curvature) > 1.f / 30000.f;
	const bool bOuter = bCorner && Outside == (float)Side;
	C.Rubber = FMath::Lerp(0.10f, 0.45f, Rnd(Cast / 7, 3u)) + (bOuter ? 0.55f * FMath::Clamp(FMath::Abs(S.Curvature) * 12000.f, 0.4f, 1.f) : 0.f);

	bool bRunUp = false, bLanding = false;
	if (RoadIndex == 0)
	{
		for (const FVector2D& Z : JumpZones)
		{
			bRunUp |= InWrappedRange(S.Distance, (float)Z.X - 9000.f, (float)Z.X, R.Length);
			bLanding |= InWrappedRange(S.Distance, (float)Z.Y - 5000.f, (float)Z.Y + 9000.f, R.Length);
		}
	}
	if (bLanding)
	{
		C.Rubber = FMath::Max(C.Rubber, 0.8f);
	}
	const float H = Side < 0 ? S.WallHeightL : S.WallHeightR;
	C.bLamp = bNight && H > LampHeightCm + 18.f && Cast % 3 == 1;

	// Light tubes only where they tell the driver something: the outside of a corner, the run-up to a jump, a shortcut.
	if (bNight)
	{
		C.bTopTube = bOuter && (Cast & 3) < 2;
		C.bLowTube = (bRunUp && (Cast & 1) == 0) || (RoadIndex > 0 && (Cast & 3) == 0);
	}
	C.bReflector = !C.bTopTube && Cast % 4 == 2;

	// Paint: arrows round the outside of the bends, stripes on the run-up, a name in short runs on the rest.
	if (bOuter)
	{
		C.Name = Cast % 3 == 0 ? 11 : 0;
	}
	else if (bRunUp)
	{
		C.Name = Cast % 4 == 0 ? 12 : 0;
	}
	else
	{
		const int32 Block = Cast / 14, In = Cast % 14;
		const bool bUsed = Rnd(Block, 5u) < 0.62f;
		if (bUsed && (In == 4 || In == 6 || (In == 8 && Rnd(Block, 6u) < 0.5f)))
		{
			C.Name = 1 + (int32)(Rnd(Block, 7u) * 9.99f);
		}
		else if (In == 12 && Rnd(Block, 8u) < 0.3f)
		{
			C.Name = 13 + (int32)(Rnd(Block, 9u) * 2.99f);
		}
	}
	return C;
}

void AApexTrack::BuildWallChunk(int32 RoadIndex, const TArray<FApexTrackFrame>& Frames, int32 ChunkId, int32 PrevSample, int32 NextSample)
{
	const FApexTrackRoad& R = Roads[RoadIndex];
	// Body is the smooth wall cars slide along (and the picture too when the barrier art is missing). Shell is what is seen
	// otherwise: a foot, a face that leans back, a ledge under tall walls and a coping, never in front of Body.
	FApexMeshBuilder Body, Shell, TopStrip, Stripe, Guide, Reflect;
	const int32 NF = Frames.Num();
	const float CastCm = BarrierCastCm(RoadIndex);

	for (int32 Side = -1; Side <= 1; Side += 2)
	{
		auto HeightAt = [&](int32 i) { const FApexTrackSample& S = R.Samples[Frames[i].SampleIndex]; return Side < 0 ? S.WallHeightL : S.WallHeightR; };
		auto EdgeOf = [&](const FApexTrackFrame& F) { const FApexTrackSample& S = R.Samples[F.SampleIndex]; return F.HalfWidth - (Side < 0 ? S.WallInL : S.WallInR); };
		int32 k = 0;
		while (k < NF)
		{
			auto HasWall = [&](int32 i)
			{
				const FApexTrackSample& S = R.Samples[Frames[i].SampleIndex];
				return Side < 0 ? S.bWallL : S.bWallR;
			};
			if (!HasWall(k))
			{
				++k;
				continue;
			}
			int32 End = k;
			while (End + 1 < NF && HasWall(End + 1))
			{
				++End;
			}
			if (End > k)
			{
				const int32 Base = Body.Vertices.Num();
				for (int32 i = k; i <= End; ++i)
				{
					const FApexTrackFrame& F = Frames[i];
					const float H = HeightAt(i);
					const FVector Out = F.Right * (float)Side;            // away from the road
					const FVector E = F.Location + Out * EdgeOf(F);
					const FVector O = E + Out * WallThickness;
					const float V = F.Distance / 100.f;
					// inner face, top, outer face (4 verts each pair, flat-shaded)
					Body.AddVertex(E - F.Up * 25.f, -Out, FVector2D(0.f, V), FLinearColor::White, F.Forward);
					Body.AddVertex(E + F.Up * H, -Out, FVector2D(H / 100.f, V), FLinearColor::White, F.Forward);
					Body.AddVertex(E + F.Up * H, F.Up, FVector2D(0.f, V), FLinearColor::White, F.Forward);
					Body.AddVertex(O + F.Up * H, F.Up, FVector2D(WallThickness / 100.f, V), FLinearColor::White, F.Forward);
					Body.AddVertex(O + F.Up * H, Out, FVector2D(0.f, V), FLinearColor::White, F.Forward);
					Body.AddVertex(O - F.Up * RoadThickness, Out, FVector2D((H + RoadThickness) / 100.f, V), FLinearColor::White, F.Forward);
				}
				for (int32 i = 0; i < End - k; ++i)
				{
					const FApexTrackFrame& F = Frames[k + i];
					const FVector Out = F.Right * (float)Side;
					const int32 A = Base + i * 6, B = Base + (i + 1) * 6;
					Body.AddQuad(A + 0, A + 1, B + 1, B + 0, -Out);
					Body.AddQuad(A + 2, A + 3, B + 3, B + 2, F.Up);
					Body.AddQuad(A + 4, A + 5, B + 5, B + 4, Out);
				}

				// One cast at a time: its own vertices, so the joint is sharp and the sheet can change from cast to cast.
				int32 P0 = k;
				while (P0 < End)
				{
					const int32 Id = FMath::FloorToInt(Frames[P0].Distance / CastCm + 0.02f);
					int32 P1 = P0 + 1;
					while (P1 < End && FMath::FloorToInt(Frames[P1].Distance / CastCm + 0.02f) == Id)
					{
						++P1;
					}
					const FBarrierCast C = BarrierCastAt(RoadIndex, Id, Side);
					const float Start = Id * CastCm;
					const float WearOffset = 0.37f * (float)(Side + 1) + (float)RoadIndex * 0.21f + C.Wear;
					const float WearBase = FMath::FloorToFloat(Start / BarrierWearCm);
					// Seen from the road the travel direction runs right on the left wall and left on the right one: turn the sheet
					// round there so that lettering reads. Arrows are the exception, they have to point down the road.
					const bool bTurn = C.Name == 0 ? C.bFlip : (Side > 0 && C.Name != 11);
					const float LampVC = C.bLamp && FMath::Min(HeightAt(P0), HeightAt(P1)) > LampHeightCm + 18.f ? 1.f : 0.f;
					const FLinearColor VC(FMath::Clamp(C.Rubber, 0.f, 1.f), LampVC, (float)C.Name / 255.f, ((float)C.Variant + FMath::Lerp(0.03f, 0.95f, C.Shade)) * 0.25f);

					if (BarrierMat)
					{
						constexpr int32 NumFaces = 9;
						const int32 CBase = Shell.Vertices.Num();
						for (int32 i = P0; i <= P1; ++i)
						{
							const FApexTrackFrame& F = Frames[i];
							const float H = HeightAt(i);
							const FVector Out = F.Right * (float)Side;
							const FVector E = F.Location + Out * EdgeOf(F);
							const float T = FMath::Clamp((F.Distance - Start) / CastCm, 0.f, 1.f);
							const float U = bTurn ? 1.f - T : T;
							const FVector Tan = bTurn ? -F.Forward : F.Forward;
							const float Wear = F.Distance / BarrierWearCm - WearBase + WearOffset;
							const float Ledge = FMath::Min(107.f, H - 15.f);
							// x: cm outwards from the collision wall, y: cm above the road
							const FVector2D Pt[NumFaces + 1] = {
								{ 0.f, -25.f }, { 0.5f, 9.f }, { 5.f, 34.f }, { 7.f, Ledge }, { 11.f, Ledge + 5.f }, { 11.f, H - 12.f },
								{ 2.f, H - 9.f }, { 2.f, H }, { WallThickness, H }, { WallThickness, -RoadThickness } };
							const float SheetV[NumFaces][2] = {
								{ -25.f, 9.f }, { 9.f, 34.f }, { 34.f, Ledge }, { Ledge, Ledge + 5.f }, { Ledge + 5.f, FMath::Min(H - 12.f, 382.f) },
								{ 385.f, 386.f }, { 386.f, 390.f }, { 390.f, 399.f }, { FMath::Min(H, 382.f), 2.f } };
							for (int32 f = 0; f < NumFaces; ++f)
							{
								const FVector2D Along = Pt[f + 1] - Pt[f];
								// normal of the edge, turned towards the road (x runs away from it)
								const FVector2D N2 = FVector2D(-Along.Y, Along.X).GetSafeNormal();
								const FVector N = (Out * N2.X + F.Up * N2.Y).GetSafeNormal();
								for (int32 e = 0; e < 2; ++e)
								{
									const FVector2D& Q = Pt[f + e];
									Shell.AddVertex(E + Out * Q.X + F.Up * Q.Y, N, FVector2D(U, FMath::Max(SheetV[f][e], 0.f) / BarrierSheetCm), VC, Tan);
									Shell.UV1s.Add(FVector2D(Wear, 0.f));
								}
							}
						}
						for (int32 i = 0; i < P1 - P0; ++i)
						{
							for (int32 f = 0; f < NumFaces; ++f)
							{
								const int32 A = CBase + i * NumFaces * 2 + f * 2, B = A + NumFaces * 2;
								Shell.AddQuad(A, A + 1, B + 1, B, Shell.Normals[A]);
							}
						}
						if (LampVC > 0.f)
						{
							const FApexTrackFrame F = FrameAt(RoadIndex, Start + 0.5f * CastCm);
							const FVector Out = F.Right * (float)Side;
							const FVector E = F.Location + Out * EdgeOf(F);
							LampHoods.Add(BoxXform(E + Out * 5.f + F.Up * LampHeightCm, F.Forward, F.Up, FVector(58.f, 15.f, 8.f)));
							LampLenses.Add(BoxXform(E + Out * 4.f + F.Up * (LampHeightCm - 4.6f), F.Forward, F.Up, FVector(46.f, 8.f, 2.f)));
						}
					}

					// Tubes: one length per cast with a dark gap at both ends. In the tunnel only an unbroken guide line at the kerb:
					// its own white and sodium lamps light it (BuildTunnels), and neon at three heights dyed walls and cars one colour.
					const bool bTunnel = R.Samples[Frames[P0].SampleIndex].bTunnel;
					const bool bWhole = bTunnel || !BarrierMat;
					const bool bTop = C.bTopTube || !BarrierMat, bLow = C.bLowTube || !BarrierMat;
					auto Tube = [&](FApexMeshBuilder& M, float Z0, float Z1, bool bFromTop, float Proud)
					{
						const int32 TBase = M.Vertices.Num();
						const float Inset = bWhole ? 0.f : 28.f;
						for (int32 i = P0; i <= P1; ++i)
						{
							const FApexTrackFrame& F = Frames[i];
							const FVector Out = F.Right * (float)Side;
							const float H = HeightAt(i);
							const float Shift = i == P0 ? Inset : i == P1 ? -Inset : 0.f;
							const FVector E = F.Location + Out * (EdgeOf(F) - Proud) + F.Forward * Shift + F.Up * (bFromTop ? H : 0.f);
							const FLinearColor Across(0.5f + 0.5f * (float)F.Up.X, 0.5f + 0.5f * (float)F.Up.Y, 0.5f + 0.5f * (float)F.Up.Z);
							const float V = (F.Distance - Start + Shift) / 100.f;
							M.AddVertex(E + F.Up * Z0, -Out, FVector2D(0.f, V), Across, F.Forward);
							M.AddVertex(E + F.Up * Z1, -Out, FVector2D(1.f, V), Across, F.Forward);
						}
						for (int32 i = 0; i < P1 - P0; ++i)
						{
							const int32 A = TBase + i * 2;
							M.AddQuad(A, A + 1, A + 3, A + 2, -Frames[P0 + i].Right * (float)Side);
						}
					};
					if (bTop && !bTunnel)
					{
						Tube(TopStrip, 1.f - StripTopCm, 1.f, true, 2.f);
					}
					if (bLow)
					{
						Tube(bTunnel ? Guide : Stripe, 30.f, 30.f + StripLowCm, false, 1.5f);
						if (bWhole && !bTunnel && HeightAt(P0) > 200.f)
						{
							const float M0 = HeightAt(P0) * 0.5f;
							Tube(Stripe, M0, M0 + 14.f, false, 1.5f);
						}
					}
					if (C.bReflector && BarrierMat)
					{
						const FApexTrackFrame& F = Frames[P0];
						const FVector Out = F.Right * (float)Side;
						const FVector Q = F.Location + Out * (EdgeOf(F) + 0.8f) + F.Forward * 60.f + F.Up * (HeightAt(P0) - 4.5f);
						Reflect.AddFlatQuad(Q - F.Forward * 6.f - F.Up * 2.6f, Q + F.Forward * 6.f - F.Up * 2.6f, Q + F.Forward * 6.f + F.Up * 2.6f, Q - F.Forward * 6.f + F.Up * 2.6f, -Out);
					}
					P0 = P1;
				}

				// End caps so the wall reads as a solid block where it stops.
				auto Cap = [&](const FApexTrackFrame& F, const FVector& Facing)
				{
					const FApexTrackSample& S = R.Samples[F.SampleIndex];
					const float H = Side < 0 ? S.WallHeightL : S.WallHeightR;
					const FVector Out = F.Right * (float)Side;
					const FVector E = F.Location + Out * EdgeOf(F);
					const FVector O = E + Out * WallThickness;
					Body.AddFlatQuad(E - F.Up * 25.f, E + F.Up * H, O + F.Up * H, O - F.Up * RoadThickness, Facing);
					if (BarrierMat)
					{
						const FVector Ei = E + Out * 7.f;
						const FLinearColor VC(0.2f, 0.f, 0.f, 0.12f);
						const float V1 = FMath::Min(H, 380.f) / BarrierSheetCm;
						const FVector P[4] = { E - F.Up * 25.f, Ei + F.Up * H, O + F.Up * H, O - F.Up * RoadThickness };
						const FVector2D UV[4] = { { 0.1f, 0.f }, { 0.1f, V1 }, { 0.22f, V1 }, { 0.22f, 0.f } };
						int32 Ix[4];
						for (int32 q = 0; q < 4; ++q)
						{
							Ix[q] = Shell.AddVertex(P[q], Facing, UV[q], VC, Out);
							Shell.UV1s.Add(FVector2D(0.1f, 0.f));
						}
						Shell.AddQuad(Ix[0], Ix[1], Ix[2], Ix[3], Facing);
					}
				};
				// Only where the wall really stops: a run touching the chunk seam continues in the next chunk when
				// the neighbouring frame there has a wall too (two facing caps at the seam snag scraping cars).
				auto SampleHasWall = [&](int32 SampleIndex)
				{
					if (!R.Samples.IsValidIndex(SampleIndex))
					{
						return false;
					}
					const FApexTrackSample& S = R.Samples[SampleIndex];
					return Side < 0 ? S.bWallL : S.bWallR;
				};
				if (k > 0 || !SampleHasWall(PrevSample))
				{
					Cap(Frames[k], -Frames[k].Forward);
				}
				if (End < NF - 1 || !SampleHasWall(NextSample))
				{
					Cap(Frames[End], Frames[End].Forward);
				}
			}
			k = End + 1;
		}
	}

	if (Body.IsEmpty())
	{
		return;
	}
	UProceduralMeshComponent* PMC = NewMeshComponent(TEXT("WallChunk"), true, false);
	TopStrip.Commit(PMC, 0, false, StripTopMID);
	Stripe.Commit(PMC, 1, false, StripLowMID);
	Reflect.Commit(PMC, 3, false, ReflectorMID);
	Guide.Commit(PMC, 5, false, TunnelGuideMID);
	Shell.Commit(PMC, 4, false, BarrierMat);
	Body.Commit(PMC, 2, true, WallMID);
	if (!Shell.IsEmpty())
	{
		PMC->SetMeshSectionVisible(2, false);   // still collides
	}
}

/** apex.Near.Barrier 0|1: the plain extruded wall or the cast barrier, for GPU cost A/B (-ApexPerfAB). */
static FAutoConsoleCommandWithWorldAndArgs CmdNearBarrier(TEXT("apex.Near.Barrier"), TEXT("0/1: plain wall or cast barrier."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		const bool bCast = Args.Num() == 0 || Args[0] != TEXT("0");
		const AApexTrack* Track = AApexTrack::Get(World);
		if (!Track)
		{
			return;
		}
		TInlineComponentArray<UProceduralMeshComponent*> Chunks(Track);
		for (UProceduralMeshComponent* C : Chunks)
		{
			if (C->GetName().StartsWith(TEXT("WallChunk")) && C->GetNumSections() > 4)
			{
				C->SetMeshSectionVisible(2, !bCast);
				C->SetMeshSectionVisible(4, bCast);
			}
		}
	}));

/** apex.Near.Road <material path>|0: draws the main road with another build of its master, for GPU cost A/B (-ApexPerfAB). 0 = the real one. */
static FAutoConsoleCommandWithWorldAndArgs CmdNearRoad(TEXT("apex.Near.Road"), TEXT("<material path>|0: another master for the main road (cost A/B)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		static TWeakObjectPtr<UMaterialInstanceDynamic> Real, Other;
		const AApexTrack* Track = AApexTrack::Get(World);
		if (!Track || Args.Num() == 0)
		{
			return;
		}
		TInlineComponentArray<UProceduralMeshComponent*> Chunks(Track);
		for (UProceduralMeshComponent* C : Chunks)
		{
			if (!C->GetName().StartsWith(TEXT("RoadChunk")) || C->GetNumSections() < 4)
			{
				continue;
			}
			if (!Real.IsValid())
			{
				Real = Cast<UMaterialInstanceDynamic>(C->GetMaterial(3));
			}
			if (!Other.IsValid() && Args[0] != TEXT("0") && Real.IsValid())
			{
				UMaterialInterface* Master = LoadObject<UMaterialInterface>(nullptr, *Args[0]);
				Other = Master ? UMaterialInstanceDynamic::Create(Master, C) : nullptr;
				if (Other.IsValid())
				{
					Other->K2_CopyMaterialInstanceParameters(Real.Get(), true);
				}
				UE_LOG(LogApex, Display, TEXT("apex.Near.Road: %s"), Other.IsValid() ? *Args[0] : TEXT("no such material"));
			}
			UMaterialInstanceDynamic* Want = Args[0] == TEXT("0") ? Real.Get() : Other.Get();
			if (Want)
			{
				C->SetMaterial(3, Want);
			}
		}
	}));

void AApexTrack::BuildBarrierLamps()
{
	if (LampHoods.Num() == 0)
	{
		return;
	}
	UInstancedStaticMeshComponent* Hoods = NewInstancedComponent(TEXT("BarrierLampHoods"), CubeMesh, DarkMetalMID, false);
	UInstancedStaticMeshComponent* Lenses = NewInstancedComponent(TEXT("BarrierLampLenses"), CubeMesh, ApexAssets::MakeGlow(this, FLinearColor(1.f, 0.72f, 0.42f), 9.f), false);
	for (UInstancedStaticMeshComponent* C : { Hoods, Lenses })
	{
		if (C) { C->SetCullDistances(0, 30000); }
	}
	AddInstancesSafe(Hoods, LampHoods);
	AddInstancesSafe(Lenses, LampLenses);
	UE_LOG(LogApex, Log, TEXT("ApexTrack: %d barrier lamps."), LampHoods.Num());
}

void AApexTrack::BuildForkNoses()
{
	const FApexTrackRoad& Main = Roads[0];
	const int32 NM = Main.Samples.Num();
	UMaterialInterface* Steel = nullptr;
	UMaterialInterface* Dark = nullptr;
	UMaterialInterface* Yellow = nullptr;
	for (int32 r = 1; r < Roads.Num(); ++r)
	{
		const FApexTrackRoad& Sc = Roads[r];
		const float Side = Sc.Side < 0.f ? -1.f : 1.f;          // where the shortcut lies, seen from the main road
		auto MainWall = [Side](const FApexTrackSample& S) { return Side < 0.f ? S.bWallL : S.bWallR; };
		auto ScWall = [Side](const FApexTrackSample& S) { return Side < 0.f ? S.bWallR : S.bWallL; };
		auto MainAt = [&](float D) { return FMath::RoundToInt(WrapMain(D) / Main.Spacing) % NM; };

		// The first pair of wall ends after the fork, and the last pair before the rejoin.
		const int32 Reach = FMath::RoundToInt(30000.f / Main.Spacing);
		int32 M0 = INDEX_NONE, M1 = INDEX_NONE, S0 = INDEX_NONE, S1 = INDEX_NONE;
		for (int32 k = 3, i0 = MainAt(Sc.BranchDistance), i1 = MainAt(Sc.RejoinDistance); k < Reach; ++k)
		{
			if (M0 == INDEX_NONE && MainWall(Main.Samples[(i0 + k) % NM])) { M0 = (i0 + k) % NM; }
			if (M1 == INDEX_NONE && MainWall(Main.Samples[(i1 - k + NM) % NM])) { M1 = (i1 - k + NM) % NM; }
		}
		for (int32 i = 0; i < Sc.Samples.Num() && S0 == INDEX_NONE; ++i)
		{
			if (ScWall(Sc.Samples[i])) { S0 = i; }
		}
		for (int32 i = Sc.Samples.Num() - 1; i >= 0 && S1 == INDEX_NONE; --i)
		{
			if (ScWall(Sc.Samples[i])) { S1 = i; }
		}
		auto EdgeMain = [&](int32 i) { const FApexTrackSample& S = Main.Samples[i]; return S.Location + S.Right * (Side * S.HalfWidth); };
		auto EdgeSc = [&](int32 i) { const FApexTrackSample& S = Sc.Samples[i]; return S.Location - S.Right * (Side * S.HalfWidth); };

		// ---- the painted island between the two roads. Where they part, one ribbon ends and the other has not begun: a car's width
		// of open air, down to the water, on the line everybody takes into the fork. Asphalt with white bars, laid edge to edge.
		if (S0 != INDEX_NONE && S1 != INDEX_NONE)
		{
			const float UVPeriodCm = ApexRoadDecals::RibbonUVPeriodCm(*this, 0);
			for (int32 End = 0; End < 2; ++End)
			{
				const int32 From = End == 0 ? 0 : S1 + 1, To = End == 0 ? S0 + 1 : Sc.Samples.Num() - 1;
				struct FRow { FVector Q, P, Up; float S = 0.f, G = 0.f, D = 0.f, H = 0.f; };
				TArray<FRow> Rows;
				float MaxStep = 0.f;
				for (int32 i = FMath::Max(From, 0); i <= FMath::Min(To, Sc.Samples.Num() - 1); ++i)
				{
					const FVector P = EdgeSc(i);
					int32 Best = MainAt(End == 0 ? Sc.BranchDistance + (float)i * Sc.Spacing : Sc.RejoinDistance - (float)(Sc.Samples.Num() - 1 - i) * Sc.Spacing);
					for (int32 Turn = 0; Turn < 8; ++Turn)
					{
						const int32 Move = FMath::RoundToInt((float)FVector::DotProduct(P - Main.Samples[Best].Location, Main.Samples[Best].Forward) / Main.Spacing);
						if (Move == 0) { break; }
						Best = ((Best + Move) % NM + NM) % NM;
					}
					const FApexTrackSample& M = Main.Samples[Best];
					FRow R;
					R.Q = EdgeMain(Best);
					R.Q += M.Forward * FVector::DotProduct(P - R.Q, M.Forward);
					R.Up = M.Up;
					R.G = (float)FVector::DotProduct(P - R.Q, M.Right) * Side;
					R.P = P;
					R.D = M.Distance;
					// Where one road still climbs away from the other its edge was a kerb up to a metre high (a slab hanging over the
					// shoulder at the canyon rejoin): the fill leans against it as a bank, at most as far in as the edge line.
					const float Climb = (float)FVector::DotProduct(P - R.Q, R.Up);
					if ((R.G <= 2.f && Climb < 3.f) || R.G < -900.f || R.G > 900.f)
					{
						if (Rows.Num() > 0 && End == 0) { Rows.Reset(); }
						if (Rows.Num() > 0 && End == 1) { break; }
						continue;
					}
					// Tucked 6 cm under both ribbons.
					const float In = R.G > 2.f ? FMath::Clamp(2.5f * Climb - R.G, 6.f, 160.f) : FMath::Min(2.5f * Climb, 160.f) - R.G;
					R.Q += M.Right * (Side * -In) + R.Up * (CrownHeight(M.HalfWidth - In, M.HalfWidth) - 1.f);
					R.P += Sc.Samples[i].Right * (Side * 6.f) - R.Up * 1.f;
					R.S = Rows.Num() > 0 ? Rows.Last().S + (float)FVector::Dist(R.P, Rows.Last().P) : 0.f;
					R.G = FMath::Max((float)FVector::DotProduct(R.P - R.Q, M.Right) * Side, 1.f);
					R.H = FMath::Abs(Climb);
					MaxStep = FMath::Max(MaxStep, R.H);
					Rows.Add(R);
				}
				if (Rows.Num() < 2)
				{
					continue;
				}
				constexpr int32 NU = 4;
				FApexMeshBuilder Fill, Bars;
				const float UVPeriods = FMath::FloorToFloat(Rows[0].D / UVPeriodCm);
				for (const FRow& R : Rows)
				{
					const FVector Across = (R.P - R.Q).GetSafeNormal();
					FVector N = R.Up - Across * FVector::DotProduct(R.Up, Across);
					N = N.GetSafeNormal();
					for (int32 j = 0; j <= NU; ++j)
					{
						// The bare strip between the edge line and the first lane line of the ribbon (V 0.10 to 0.27).
						const float T = (float)j / NU, Wide = FMath::Min(R.G, 320.f);
						FVector2D Uv(0.8f + T * Wide / 100.f, (Rows[0].D + R.S - UVPeriods * UVPeriodCm) / 100.f);
						Fill.AddVertex(FMath::Lerp(R.Q, R.P, T), N, Uv, FLinearColor(0.10f + 0.17f * T * Wide / 320.f, 19.f / 40.f, 0.f, 1.f), Across * Side);
						Fill.UV1s.Add(FVector2D(0.f, UVPeriods));
					}
				}
				for (int32 i = 0; i + 1 < Rows.Num(); ++i)
				{
					for (int32 j = 0; j < NU; ++j)
					{
						const int32 V0 = i * (NU + 1) + j, V1 = V0 + NU + 1;
						Fill.AddQuad(V0, V0 + 1, V1 + 1, V1, Rows[i].Up);
					}
				}
				// White bars slanting back from the point where the roads part.
				auto On = [&Rows](float S, float T, float& G) -> FVector
				{
					int32 i = 0;
					while (i + 2 < Rows.Num() && Rows[i + 1].S < S) { ++i; }
					const float K = FMath::Clamp((S - Rows[i].S) / FMath::Max(Rows[i + 1].S - Rows[i].S, 1.f), 0.f, 1.f);
					G = FMath::Lerp(Rows[i].G, Rows[i + 1].G, K);
					return FMath::Lerp(FMath::Lerp(Rows[i].Q, Rows[i + 1].Q, K), FMath::Lerp(Rows[i].P, Rows[i + 1].P, K), T) + Rows[i].Up * 1.8f;
				};
				constexpr float Every = 320.f, Bar = 55.f, Slant = 150.f;
				for (float S = Slant + 60.f; S + Bar + Slant < Rows.Last().S; S += Every)
				{
					float G = 0.f, Tmp = 0.f;
					On(S, 0.f, G);
					const FRow* Near = Rows.FindByPredicate([S](const FRow& R) { return R.S >= S; });
					if (G < 70.f || !Near || Near->H > 0.3f * G)      // no paint on a bank
					{
						continue;
					}
					const float In = 14.f / G;
					for (int32 q = 0; q < 6; ++q)
					{
						const float T0 = FMath::Lerp(In, 1.f - In, (float)q / 6.f), T1 = FMath::Lerp(In, 1.f - In, (float)(q + 1) / 6.f);
						const float L = FMath::Min(Slant, 0.6f * G) * (End == 0 ? 1.f : -1.f);
						const float O0 = L * (T0 - 0.5f), O1 = L * (T1 - 0.5f);
						Bars.AddFlatQuad(On(S + O0, T0, Tmp), On(S + O1, T1, Tmp), On(S + O1 + Bar, T1, Tmp), On(S + O0 + Bar, T0, Tmp), Rows[0].Up);
					}
				}
				UProceduralMeshComponent* PMC = NewMeshComponent(TEXT("ForkIsland"), true, false);
				Fill.Commit(PMC, 0, true, RoadMID);
				if (End == 1 && FVector::DotProduct(Rows[0].P - Rows[0].Q, Rows[0].Up) > 20.0 && BarrierMat)
				{
					// The bank starts beside the walls' last block: close its end with concrete, or one looks in under it.
					const FRow& R = Rows[0];
					const FVector Foot = R.P - R.Up * R.H;
					FApexMeshBuilder Cap;
					CastQuad(Cap, R.Q - R.Up * 20.f, Foot - R.Up * 20.f, R.P, R.Q, FVector::CrossProduct(R.Up, R.P - R.Q).GetSafeNormal() * Side, 0.f, R.G);
					Cap.Commit(PMC, 2, true, BarrierMat);
				}
				Bars.Commit(PMC, 1, false, ApexAssets::MakePaint(this, FLinearColor(0.42f, 0.42f, 0.40f), 0.f, 0.55f));
				UE_LOG(LogApex, Log, TEXT("ApexTrack: painted island at the %s, main %.0f to %.0f m, up to %.1f m wide, largest height step %.0f cm."), End == 0 ? TEXT("fork") : TEXT("rejoin"),
					Rows[0].D / 100.f, Rows.Last().D / 100.f, FMath::Max(Rows[0].G, Rows.Last().G) / 100.f, MaxStep);
			}
		}

		// ---- crash cushion: a steel box that folds up like a telescope, slick flanks, a striped nose. Cars glance off it.
		if (M0 != INDEX_NONE && S0 != INDEX_NONE && FVector::Dist2D(EdgeMain(M0), EdgeSc(S0)) < 1500.f)
		{
			if (!Steel)
			{
				Steel = ApexAssets::MakePaint(this, FLinearColor(0.34f, 0.35f, 0.36f), 0.5f, 0.42f);
				Dark = ApexAssets::MakePaint(this, FLinearColor(0.012f, 0.012f, 0.014f), 0.f, 0.6f);
				Yellow = ApexAssets::MakePaint(this, FLinearColor(0.78f, 0.40f, 0.012f), 0.f, 0.45f);
			}
			const FApexTrackSample& MS = Main.Samples[M0];
			const FVector Up = (MS.Up + Sc.Samples[S0].Up).GetSafeNormal();
			const FVector A = EdgeMain(M0), B = EdgeSc(S0);
			const FVector Fwd = (MS.Forward + Sc.Samples[S0].Forward).GetSafeNormal();
			const FVector Rt = FVector::CrossProduct(Up, Fwd).GetSafeNormal();
			const float Back = FMath::Min((float)FVector::DotProduct(A - B, Fwd), 0.f);        // the end that comes first
			const FVector Mid = B + (A - B) * 0.5f + Fwd * (Back - 0.5f * (float)FVector::DotProduct(A - B, Fwd));
			constexpr float Len = 800.f, Nose = 34.f, High = 98.f;
			const FVector Tip = Mid - Fwd * Len;
			FApexMeshBuilder Rail, Black, Paint, Wall;
			for (int32 q = 0; q < 2; ++q)
			{
				const FVector End = q == 0 ? A : B;
				const float S = FVector::DotProduct(End - Tip, Rt) > 0.0 ? 1.f : -1.f;
				const FVector From = Tip + Rt * (S * Nose);
				const FVector Dir = (End - From).GetSafeNormal();
				const float L = (float)FVector::Dist(From, End);
				const FVector N = (Rt * S - Dir * FVector::DotProduct(Rt * S, Dir)).GetSafeNormal();
				// two W rails; x outwards, y above the road
				const FVector2D Pt[] = { { 0.f, 14.f }, { 0.f, 22.f }, { 7.f, 29.f }, { 7.f, 37.f }, { 1.f, 43.f }, { 1.f, 46.f }, { 7.f, 52.f }, { 7.f, 60.f },
					{ 1.f, 66.f }, { 1.f, 69.f }, { 7.f, 75.f }, { 7.f, 83.f }, { 0.f, 90.f }, { 0.f, High } };
				constexpr int32 Bays = 5;
				for (int32 b = 0; b < Bays; ++b)
				{
					const FVector P0 = From + Dir * (L * b / Bays) + N * (1.6f * (Bays - 1 - b)), P1 = From + Dir * (L * (b + 1) / Bays + (b + 1 < Bays ? 14.f : 0.f)) + N * (1.6f * (Bays - 1 - b));
					for (int32 f = 0; f + 1 < UE_ARRAY_COUNT(Pt); ++f)
					{
						const FVector2D E = Pt[f + 1] - Pt[f];
						const FVector Facing = N * E.Y - Up * E.X;
						Rail.AddFlatQuad(P0 + N * Pt[f].X + Up * Pt[f].Y, P1 + N * Pt[f].X + Up * Pt[f].Y, P1 + N * Pt[f + 1].X + Up * Pt[f + 1].Y, P0 + N * Pt[f + 1].X + Up * Pt[f + 1].Y, Facing);
					}
					Black.AddFlatQuad(P0 - Dir * 1.f + Up * 14.f, P0 - Dir * 1.f + Up * High, P0 - Dir * 1.f + N * 8.f + Up * High, P0 - Dir * 1.f + N * 8.f + Up * 14.f, -Dir);
				}
				Black.AddFlatQuad(From - N * 4.f - Up * 10.f, End - N * 4.f - Up * 10.f, End - N * 4.f + Up * 15.f, From - N * 4.f + Up * 15.f, N);
				Wall.AddFlatQuad(From + N * 6.f - Up * 20.f, End + N * 1.f - Up * 20.f, End + N * 1.f + Up * 110.f, From + N * 6.f + Up * 110.f, N);
			}
			Rail.AddFlatQuad(Tip - Rt * Nose + Up * High, A + Up * High, B + Up * High, Tip + Rt * Nose + Up * High, Up);
			Rail.AddFlatQuad(Tip + Rt * Nose + Up * High, A + Up * High, B + Up * High, Tip - Rt * Nose + Up * High, Up);
			// Nose: a half drum with stripes that run down to both sides.
			constexpr int32 Around = 48, Rows = 56;      // fine enough that the stripes' edges look cut, not stepped
			for (int32 a = 0; a < Around; ++a)
			{
				for (int32 z = 0; z < Rows; ++z)
				{
					auto At = [&](int32 i, int32 j)
					{
						const float Ang = UE_PI * (float)i / Around;
						return Tip + Rt * (FMath::Cos(Ang) * (Nose + 6.f)) - Fwd * (FMath::Sin(Ang) * (Nose + 6.f)) + Up * (6.f + (High - 6.f) * (float)j / Rows);
					};
					const float Off = FMath::Abs((float)a + 0.5f - 0.5f * Around);
					const bool bStripe = FMath::Fmod(Off * (20.f / Around) + ((float)z + 0.5f) * (14.f / Rows), 8.f) < 4.f;
					const float Ang = UE_PI * ((float)a + 0.5f) / Around;
					(bStripe ? Black : Paint).AddFlatQuad(At(a, z), At(a + 1, z), At(a + 1, z + 1), At(a, z + 1), Rt * FMath::Cos(Ang) - Fwd * FMath::Sin(Ang));
					if (z == Rows - 1)
					{
						Paint.AddFlatQuad(At(a, Rows), At(a + 1, Rows), Tip + Up * High, Tip + Up * High, Up);
					}
				}
			}
			// What cars touch at the front is a sharp prow, half a metre ahead of the drum: a hit on the nose slides off to one side
			// instead of stopping the car dead. A lid keeps a car that comes down from above out of the box.
			const FVector Prow = Tip - Fwd * 95.f;
			for (float S : { -1.f, 1.f })
			{
				const FVector Heel = Tip + Rt * (S * (Nose + 6.f));
				Wall.AddFlatQuad(Prow - Up * 20.f, Heel - Up * 20.f, Heel + Up * 110.f, Prow + Up * 110.f, Rt * S - Fwd * 0.4f);
			}
			Wall.AddFlatQuad(Tip - Rt * (Nose + 6.f) + Up * 110.f, Tip + Rt * (Nose + 6.f) + Up * 110.f,
				(FVector::DotProduct(A - B, Rt) > 0.0 ? A : B) + Up * 110.f, (FVector::DotProduct(A - B, Rt) > 0.0 ? B : A) + Up * 110.f, Up);
			UProceduralMeshComponent* PMC = NewMeshComponent(TEXT("ForkCushion"), true, false);
			Rail.Commit(PMC, 0, false, Steel);
			Black.Commit(PMC, 1, false, Dark);
			Paint.Commit(PMC, 2, false, Yellow);
			Wall.Commit(PMC, 3, true, Steel);
			PMC->SetMeshSectionVisible(3, false);     // collides only: two smooth flanks and a nose
			UE_LOG(LogApex, Log, TEXT("ApexTrack: crash cushion at the fork, main %.0f m, %.1f m wide at the back."), MS.Distance / 100.f, FVector::Dist2D(A, B) / 100.f);
		}

		// ---- where they come back together: the two walls run out in one tapered block instead of two square stumps.
		if (M1 != INDEX_NONE && S1 != INDEX_NONE && BarrierMat && FVector::Dist2D(EdgeMain(M1), EdgeSc(S1)) < 1500.f)
		{
			const FApexTrackSample& MS = Main.Samples[M1];
			const FVector Up = (MS.Up + Sc.Samples[S1].Up).GetSafeNormal();
			FVector A = EdgeMain(M1), B = EdgeSc(S1);
			// Where one road is still a storey above the other (canyon) the block belongs to the lower one: stretched up to both it was
			// a slab of concrete standing on edge. The upper road's wall simply ends, and nobody ever drives towards that end.
			const float Rise = (float)FVector::DotProduct(B - A, Up);
			if (Rise > 100.f) { B -= Up * Rise; }
			if (Rise < -100.f) { A += Up * Rise; }
			const FVector Fwd = (MS.Forward + Sc.Samples[S1].Forward).GetSafeNormal();
			const FVector Rt = FVector::CrossProduct(Up, Fwd).GetSafeNormal();
			const float Ahead = FMath::Max((float)FVector::DotProduct(A - B, Fwd), 0.f);
			const FVector Tip = B + (A - B) * 0.5f + Fwd * (Ahead - 0.5f * (float)FVector::DotProduct(A - B, Fwd) + 500.f);
			constexpr float Half = 22.f, HighEnd = 62.f;
			FApexMeshBuilder Block;
			const float SA = FVector::DotProduct(A - Tip, Rt) > 0.0 ? 1.f : -1.f;
			const FVector TA = Tip + Rt * (SA * Half), TB = Tip - Rt * (SA * Half);
			const float LA = (float)FVector::Dist(A, TA), LB = (float)FVector::Dist(B, TB);
			CastQuad(Block, A - Up * 20.f, TA - Up * 20.f, TA + Up * HighEnd, A + Up * MS.WallHeightL, Rt * SA, 0.f, LA);
			CastQuad(Block, B - Up * 20.f, TB - Up * 20.f, TB + Up * HighEnd, B + Up * MS.WallHeightL, Rt * -SA, 0.f, LB);
			CastQuad(Block, TA - Up * 20.f, TB - Up * 20.f, TB + Up * HighEnd, TA + Up * HighEnd, Fwd, 0.f, 2.f * Half);
			CastQuad(Block, TA + Up * HighEnd, TB + Up * HighEnd, B + Up * MS.WallHeightL, A + Up * MS.WallHeightL, Up, 0.f, 2.f * Half);
			UProceduralMeshComponent* PMC = NewMeshComponent(TEXT("ForkTail"), true, false);
			Block.Commit(PMC, 0, true, BarrierMat);
			UE_LOG(LogApex, Log, TEXT("ApexTrack: tapered end at the rejoin, main %.0f m, %.1f m wide."), MS.Distance / 100.f, FVector::Dist2D(A, B) / 100.f);
		}
	}
}

// ------------------------------------------------------------------------------------------------- the street in the wet road

namespace
{
	/** Street-light texture layout, shared with ROAD_STREET_HLSL (apex_world_materials.py). */
	constexpr int32 StreetRows = 32, StreetBanks = 4, StreetMips = 4;
	constexpr float StreetTopM = 40.f;        // height of the last row; row r is at 40 m x ((r + 0.5) / 32)^2
	constexpr float StreetFacadeCm = 800.f;   // the building plane stands this far behind the kerb plane

	struct FStreetImage
	{
		int32 W = 0;
		TArray<FLinearColor> Px;

		explicit FStreetImage(int32 InW) : W(InW) { Px.Init(FLinearColor(0.f, 0.f, 0.f, 1.f), W * StreetRows * StreetBanks); }

		static float RowHeight(int32 Row) { return StreetTopM * FMath::Square(((float)Row + 0.5f) / (float)StreetRows); }

		/** Gaussian blob: S0 / SigmaS in metres along the lap, H0 / SigmaH metres above the road. */
		void Splat(int32 Bank, float S0, float SigmaS, float H0, float SigmaH, const FLinearColor& C, float LapM, bool bClosed)
		{
			const float Texel = LapM / (float)W;
			SigmaS = FMath::Max(SigmaS, 0.6f * Texel);
			const int32 C0 = FMath::FloorToInt(S0 / Texel);
			const int32 Reach = FMath::CeilToInt(3.f * SigmaS / Texel);
			for (int32 Row = 0; Row < StreetRows; ++Row)
			{
				// The bottom rows are finer than the blob, the top ones coarser: never narrower than a row.
				const float H = RowHeight(Row);
				const float RowH = StreetTopM * (2.f * (float)Row + 1.f) / FMath::Square((float)StreetRows);
				const float Sh = FMath::Max(SigmaH, 0.6f * RowH);
				const float KH = FMath::Exp(-0.5f * FMath::Square((H - H0) / Sh)) * SigmaH / Sh;
				if (KH < 0.004f)
				{
					continue;
				}
				for (int32 x = C0 - Reach; x <= C0 + Reach; ++x)
				{
					if (!bClosed && (x < 0 || x >= W))
					{
						continue;
					}
					const float K = KH * FMath::Exp(-0.5f * FMath::Square((((float)x + 0.5f) * Texel - S0) / SigmaS));
					FLinearColor& P = Px[(Bank * StreetRows + Row) * W + ((x % W) + W) % W];
					P.R += C.R * K;
					P.G += C.G * K;
					P.B += C.B * K;
				}
			}
		}

		UTexture2D* MakeTexture() const
		{
			const int32 H = StreetRows * StreetBanks;
			UTexture2D* Tex = UTexture2D::CreateTransient(W, H, PF_FloatRGBA);
			if (!Tex)
			{
				return nullptr;
			}
			Tex->SRGB = false;
			Tex->Filter = TF_Trilinear;
			Tex->AddressX = TA_Wrap;
			Tex->AddressY = TA_Clamp;
			Tex->NeverStream = true;
			FTexturePlatformData* PD = Tex->GetPlatformData();
			TArray<FLinearColor> Src = Px;
			int32 MW = W, MH = H;
			for (int32 m = 0; m < StreetMips; ++m)
			{
				if (m > 0)
				{
					TArray<FLinearColor> Dst;
					Dst.SetNumUninitialized((MW / 2) * (MH / 2));
					for (int32 y = 0; y < MH / 2; ++y)
					{
						for (int32 x = 0; x < MW / 2; ++x)
						{
							const int32 A = 2 * y * MW + 2 * x;
							Dst[y * (MW / 2) + x] = (Src[A] + Src[A + 1] + Src[A + MW] + Src[A + MW + 1]) * 0.25f;
						}
					}
					Src = MoveTemp(Dst);
					MW /= 2;
					MH /= 2;
					FTexture2DMipMap* Mip = new FTexture2DMipMap();
					Mip->SizeX = (uint16)MW;
					Mip->SizeY = (uint16)MH;
					Mip->SizeZ = 1;
					PD->Mips.Add(Mip);
				}
				FTexture2DMipMap& Mip = PD->Mips[m];
				const int64 Bytes = (int64)MW * MH * sizeof(FFloat16Color);
				Mip.BulkData.Lock(LOCK_READ_WRITE);
				FFloat16Color* Out = reinterpret_cast<FFloat16Color*>(Mip.BulkData.Realloc(Bytes));
				for (int32 i = 0; i < MW * MH; ++i)
				{
					Out[i] = FFloat16Color(Src[i]);
				}
				Mip.BulkData.Unlock();
			}
			Tex->UpdateResource();
			return Tex;
		}
	};
}

void AApexTrack::BakeStreetLight(int32 RoadIndex, UMaterialInstanceDynamic* MID)
{
	if (!MID || !Scenery || !Roads.IsValidIndex(RoadIndex) || !ApexAssets::HasAuthoredMaterial(ApexConst::RoadMaterial))
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	const FApexTrackRoad& R = Roads[RoadIndex];
	const float LapM = R.Length / 100.f;
	FStreetImage Sharp(RoadIndex == 0 ? 8192 : 2048), Soft(RoadIndex == 0 ? 4096 : 1024);
	int32 Used = 0;

	auto Splat = [&](int32 Bank, float S, float SigmaS, float H, float SigmaH, const FLinearColor& C)
	{
		Sharp.Splat(Bank, S, SigmaS, H, SigmaH, C, LapM, R.bClosed);
		// Rough film: the lobe reaches further up and down the taller the source stands, and the light thins out with it.
		const float SoftH = FMath::Sqrt(FMath::Square(SigmaH) + FMath::Square(0.45f + 0.34f * H));
		const float SoftS = FMath::Sqrt(FMath::Square(SigmaS) + 0.7f);
		Soft.Splat(Bank, S, SoftS, H, SoftH, C * FMath::Pow(SigmaH * SigmaS / (SoftH * SoftS), 0.62f), LapM, R.bClosed);
	};

	// Lamps, signs, shopfronts, screens.
	const float Reach = 3800.f;   // cm beyond the kerb
	for (const FApexLightAnchor& A : Scenery->GetAnchors().Lights)
	{
		const FVector2D XY(A.Location.X, A.Location.Y);
		if (!R.Bounds.ExpandBy(Reach).IsInside(XY))
		{
			continue;
		}
		int32 Best = INDEX_NONE;
		double BestD2 = FMath::Square(Reach + R.MaxHalfWidth);
		for (int32 i = 0; i < R.Samples.Num(); i += 4)
		{
			const FVector& L = R.Samples[i].Location;
			const double D2 = FMath::Square(L.X - A.Location.X) + FMath::Square(L.Y - A.Location.Y);
			if (D2 < BestD2 && FMath::Abs(L.Z - A.Location.Z) < 4200.0)
			{
				BestD2 = D2;
				Best = i;
			}
		}
		if (Best == INDEX_NONE || R.Samples[Best].bTunnel)
		{
			continue;
		}
		const FApexTrackSample& S = R.Samples[Best];
		const FVector D = A.Location - S.Location;
		const float Lat = (float)FVector::DotProduct(D, S.Right);
		const float HeightM = (float)FVector::DotProduct(D, S.Up) / 100.f;
		const float Along = (S.Distance + (float)FVector::DotProduct(D, S.Forward)) / 100.f;
		const float Beyond = FMath::Abs(Lat) - S.HalfWidth;   // cm past the kerb, negative over the road
		if (HeightM < 0.3f || HeightM > StreetTopM || Beyond > Reach)
		{
			continue;
		}
		const float Peak = FMath::Max3(A.Color.R, A.Color.G, FMath::Max(A.Color.B, 0.01f));
		const FLinearColor C = A.Color * (1.f / Peak);
		const float White = FMath::Min3(C.R, C.G, C.B);        // lamps are near white, signs are not
		const bool bLamp = White > 0.35f && HeightM > 5.f;
		const float Power = FMath::Clamp(FMath::Sqrt(A.Intensity / 1500.f), 0.5f, 2.f);
		const bool bFacade = Beyond > 0.5f * StreetFacadeCm;
		const int32 Bank = (Lat > 0.f ? 1 : 0) + (bFacade ? 2 : 0);
		if (bLamp)
		{
			Splat(Bank, Along, 0.5f, HeightM, 0.35f, C * (22.f * Power));
		}
		else
		{
			Splat(Bank, Along, 0.9f, HeightM, FMath::Clamp(0.22f * HeightM, 0.7f, 2.2f), C * (7.f * Power));
		}
		++Used;
	}

	// The barriers' own light: lengths of tube and wall washers, cast by cast (BarrierCastAt).
	const FApexTrackTheme& T = Layout->Theme;
	const float CastM = BarrierCastCm(RoadIndex) / 100.f;
	const int32 NumCasts = FMath::FloorToInt(LapM / CastM);
	for (int32 Id = 0; Id < NumCasts; ++Id)
	{
		const float S = ((float)Id + 0.5f) * CastM;
		const FApexTrackSample& Smp = R.Samples[FMath::Clamp(FMath::RoundToInt(S * 100.f / R.Spacing), 0, R.Samples.Num() - 1)];
		for (int32 Side = 0; Side < 2; ++Side)
		{
			if (Smp.bRoad && (Side == 0 ? Smp.bWallL : Smp.bWallR))
			{
				const float H = (Side == 0 ? Smp.WallHeightL : Smp.WallHeightR) / 100.f;
				const FBarrierCast C = BarrierCastAt(RoadIndex, Id, Side == 0 ? -1 : 1);
				if (C.bLowTube)
				{
					Splat(Side, S, 0.40f * CastM, 0.36f, 0.07f, Smp.bTunnel ? T.GlowPrimary * (T.GlowStrength * 0.16f) : T.GlowSecondary * (T.GlowStrength * 0.30f));
				}
				if (C.bTopTube && !Smp.bTunnel)
				{
					Splat(Side, S, 0.40f * CastM, H, 0.06f, T.GlowPrimary * (T.GlowStrength * 0.24f));
				}
				if (C.bLamp)
				{
					// the lens, and the lit patch of concrete under it
					Splat(Side, S, 0.45f, LampHeightCm / 100.f, 0.25f, FLinearColor(1.f, 0.72f, 0.42f) * 6.f);
					Splat(Side, S, 0.8f, 1.5f, 0.6f, FLinearColor(1.f, 0.66f, 0.38f) * 0.8f);
				}
			}
		}
	}

	UTexture2D* SharpTex = Sharp.MakeTexture();
	UTexture2D* SoftTex = Soft.MakeTexture();
	if (!SharpTex || !SoftTex)
	{
		return;
	}
	StreetTextures.Add(SharpTex);
	StreetTextures.Add(SoftTex);
	MID->SetTextureParameterValue(TEXT("StreetTex"), SharpTex);
	MID->SetTextureParameterValue(TEXT("StreetSoftTex"), SoftTex);
	MID->SetScalarParameterValue(TEXT("StreetLapM"), LapM);
	LastStreetGain = -1.f;   // Tick sets the gain
	UE_LOG(LogApex, Log, TEXT("ApexTrack: street light of road %d for the wet asphalt: %d of %d lights, %.1f ms."), RoadIndex, Used,
		Scenery->GetAnchors().Lights.Num(), (FPlatformTime::Seconds() - T0) * 1000.0);
}

void AApexTrack::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const float Gain = StreetPathGain * FMath::Max(0.f, CVarStreetReflections.GetValueOnGameThread());
	if (Gain != LastStreetGain)
	{
		LastStreetGain = Gain;
		for (UMaterialInstanceDynamic* MID : { RoadMID.Get(), ShortcutRoadMID.Get() })
		{
			if (MID)
			{
				MID->SetScalarParameterValue(TEXT("StreetGain"), Gain);
			}
		}
	}
	UpdateRoadCars();
}

void AApexTrack::UpdateRoadCars()
{
	constexpr int32 NumSlots = 8;
	static const FName ParamA[NumSlots] = { TEXT("CarA0"), TEXT("CarA1"), TEXT("CarA2"), TEXT("CarA3"), TEXT("CarA4"), TEXT("CarA5"), TEXT("CarA6"), TEXT("CarA7") };
	static const FName ParamB[NumSlots] = { TEXT("CarB0"), TEXT("CarB1"), TEXT("CarB2"), TEXT("CarB3"), TEXT("CarB4"), TEXT("CarB5"), TEXT("CarB6"), TEXT("CarB7") };
	UWorld* World = GetWorld();
	if (!World || !RoadMID)
	{
		return;
	}
	const float Now = World->GetTimeSeconds();
	if (Now >= NextCarScan)
	{
		NextCarScan = Now + 1.f;
		RoadCars.Reset();
		for (TActorIterator<AApexVehicle> It(World); It; ++It) { RoadCars.Add(*It); }
		for (TActorIterator<AApexTrafficCar> It(World); It; ++It) { RoadCars.Add(*It); }
	}
	const APlayerCameraManager* Cam = UGameplayStatics::GetPlayerCameraManager(World, 0);
	const FVector Eye = Cam ? Cam->GetCameraLocation() : FVector::ZeroVector;
	const FVector Look = Cam ? Cam->GetCameraRotation().Vector() : FVector::ForwardVector;

	const AActor* Own = UGameplayStatics::GetPlayerPawn(World, 0);

	struct FNear { float D; const AActor* Car; };
	TArray<FNear, TInlineAllocator<64>> Near;
	for (const TWeakObjectPtr<AActor>& W : RoadCars)
	{
		const AActor* Car = W.Get();
		if (!Car || Car->IsHidden())
		{
			continue;
		}
		const FVector To = Car->GetActorLocation() - Eye;
		const float D = (float)To.Size();
		if (D < 9000.f && (D < 1500.f || FVector::DotProduct(To, Look) > 0.0))
		{
			Near.Add({ D, Car });
		}
	}
	Near.Sort([](const FNear& A, const FNear& B) { return A.D < B.D; });
	// The ninth car fades in from nothing: the last slot's weight falls to zero as another car comes as close as it is.
	const float Limit = Near.Num() > NumSlots ? Near[NumSlots].D : 9000.f;
	for (int32 i = 0; i < NumSlots; ++i)
	{
		FLinearColor A(0.f, 0.f, 0.f), B(1.f, 0.f, 0.f);
		if (Near.IsValidIndex(i))
		{
			const AActor* Car = Near[i].Car;
			const FVector P = Car->GetActorLocation();
			const FVector2D F = FVector2D(Car->GetActorForwardVector()).GetSafeNormal();
			const float Weight = SmoothStep01(FMath::Min((Limit - Near[i].D) / 800.f, (9000.f - Near[i].D) / 3000.f));
			A = FLinearColor((float)P.X, (float)P.Y, Weight);
			// The player's own lamps already have the ground decal's wash right under the camera.
			B = FLinearColor((float)F.X, (float)F.Y, Car == Own ? 0.3f : 1.f);
		}
		for (UMaterialInstanceDynamic* MID : { RoadMID.Get(), ShortcutRoadMID.Get() })
		{
			if (MID && (Near.IsValidIndex(i) || i < LastCarSlots))
			{
				MID->SetVectorParameterValue(ParamA[i], A);
				MID->SetVectorParameterValue(ParamB[i], B);
			}
		}
	}
	LastCarSlots = FMath::Min(Near.Num(), NumSlots);
}

// ------------------------------------------------------------------------------------------------- tunnels

void AApexTrack::BuildTunnels()
{
	if (TunnelZones.Num() == 0)
	{
		return;
	}
	const FApexTrackRoad& Main = Roads[0];
	// World pass: the set pieces place the imported portal meshes (which also hide the terrain seam), so the
	// procedural portal frames and headwalls are skipped then. Gated so the track never loses its portals.
	const bool bImportedPortals = ApexWorldFlags::UseImportedTunnelPortals(this) && AApexScenery::SetPiecesPlaceTrackDressing(this);
	// White strips and sodium ribs, whatever the track's accent colours: a tunnel is lit to be driven through.
	TunnelStripMID = ApexAssets::MakeGlow(this, FLinearColor(1.f, 0.93f, 0.82f), Layout->Theme.GlowStrength * 0.75f);
	TunnelRibMID = ApexAssets::MakeGlow(this, FLinearColor(1.f, 0.56f, 0.20f), Layout->Theme.GlowStrength * 0.55f);
	UInstancedStaticMeshComponent* RibISM = NewInstancedComponent(TEXT("TunnelRibs"), CubeMesh, TunnelRibMID, false);
	UInstancedStaticMeshComponent* PortalISM = bImportedPortals ? nullptr : NewInstancedComponent(TEXT("TunnelPortals"), CubeMesh, GlowAccentMID, false);
	UInstancedStaticMeshComponent* HeadwallISM = bImportedPortals ? nullptr : NewInstancedComponent(TEXT("TunnelHeadwalls"), CubeMesh, WallMID, true);
	TArray<FTransform> Ribs, Portals, Headwalls;
	const float H = TunnelHeight;
	const float Slab = 60.f;

	for (const FVector2D& Z : TunnelZones)
	{
		const float A = (float)Z.X, B = (float)Z.Y;
		TArray<FApexTrackFrame> Frames;
		for (float D = A; D < B; D += Main.Spacing)
		{
			FApexTrackFrame F = FrameAt(0, D);
			F.Distance = D;
			Frames.Add(F);
		}
		FApexTrackFrame FE = FrameAt(0, B);
		FE.Distance = B;
		Frames.Add(FE);
		const int32 NF = Frames.Num();
		if (NF < 2)
		{
			continue;
		}

		FApexMeshBuilder SlabB, Lights, Center;
		for (int32 k = 0; k < NF; ++k)
		{
			const FApexTrackFrame& F = Frames[k];
			const float W = F.HalfWidth + WallThickness;
			const float V = F.Distance / 100.f;
			const FVector L0 = F.Location - F.Right * W + F.Up * H;
			const FVector R0 = F.Location + F.Right * W + F.Up * H;
			const FVector L1 = L0 + F.Up * Slab;
			const FVector R1 = R0 + F.Up * Slab;
			SlabB.AddVertex(L0, -F.Up, FVector2D(0.f, V), FLinearColor::White, F.Right);
			SlabB.AddVertex(R0, -F.Up, FVector2D(2.f * W / 100.f, V), FLinearColor::White, F.Right);
			SlabB.AddVertex(L1, F.Up, FVector2D(0.f, V), FLinearColor::White, F.Right);
			SlabB.AddVertex(R1, F.Up, FVector2D(2.f * W / 100.f, V), FLinearColor::White, F.Right);
			SlabB.AddVertex(L0, -F.Right, FVector2D(0.f, V), FLinearColor::White, F.Forward);
			SlabB.AddVertex(L1, -F.Right, FVector2D(Slab / 100.f, V), FLinearColor::White, F.Forward);
			SlabB.AddVertex(R0, F.Right, FVector2D(0.f, V), FLinearColor::White, F.Forward);
			SlabB.AddVertex(R1, F.Right, FVector2D(Slab / 100.f, V), FLinearColor::White, F.Forward);
			// Two long light strips on the ceiling and a thinner centre line.
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				const float C = Side * F.HalfWidth * 0.42f;
				Lights.AddVertex(F.Location + F.Right * (C - 25.f) + F.Up * (H - 2.f), -F.Up, FVector2D(0.f, V), FLinearColor::White, F.Forward);
				Lights.AddVertex(F.Location + F.Right * (C + 25.f) + F.Up * (H - 2.f), -F.Up, FVector2D(1.f, V), FLinearColor::White, F.Forward);
			}
			Center.AddVertex(F.Location - F.Right * 10.f + F.Up * (H - 2.f), -F.Up, FVector2D(0.f, V), FLinearColor::White, F.Forward);
			Center.AddVertex(F.Location + F.Right * 10.f + F.Up * (H - 2.f), -F.Up, FVector2D(1.f, V), FLinearColor::White, F.Forward);
		}
		for (int32 k = 0; k + 1 < NF; ++k)
		{
			const FApexTrackFrame& F = Frames[k];
			const int32 SA = k * 8, SB = (k + 1) * 8;
			SlabB.AddQuad(SA + 0, SA + 1, SB + 1, SB + 0, -F.Up);
			SlabB.AddQuad(SA + 2, SA + 3, SB + 3, SB + 2, F.Up);
			SlabB.AddQuad(SA + 4, SA + 5, SB + 5, SB + 4, -F.Right);
			SlabB.AddQuad(SA + 6, SA + 7, SB + 7, SB + 6, F.Right);
			const int32 LA = k * 4, LB = (k + 1) * 4;
			Lights.AddQuad(LA + 0, LA + 1, LB + 1, LB + 0, -F.Up);
			Lights.AddQuad(LA + 2, LA + 3, LB + 3, LB + 2, -F.Up);
			Center.AddQuad(k * 2, k * 2 + 1, (k + 1) * 2 + 1, (k + 1) * 2, -F.Up);
		}
		UProceduralMeshComponent* PMC = NewMeshComponent(TEXT("TunnelCeiling"), true, false);
		Lights.Commit(PMC, 0, false, TunnelStripMID);
		Center.Commit(PMC, 1, false, TunnelRibMID);
		SlabB.Commit(PMC, 2, true, WallMID);

		// Light ribs every 25 m: they strobe past at speed, which sells the velocity.
		for (float D = A + 1200.f; D < B - 600.f; D += 2500.f)
		{
			const FApexTrackFrame F = FrameAt(0, D);
			const float Hw = F.HalfWidth;
			Ribs.Add(BoxXform(F.Location - F.Right * (Hw - 10.f) + F.Up * (H * 0.5f), F.Forward, F.Up, FVector(16.f, 18.f, H)));
			Ribs.Add(BoxXform(F.Location + F.Right * (Hw - 10.f) + F.Up * (H * 0.5f), F.Forward, F.Up, FVector(16.f, 18.f, H)));
			Ribs.Add(BoxXform(F.Location + F.Up * (H - 10.f), F.Forward, F.Up, FVector(16.f, 2.f * Hw, 18.f)));
		}
		// Portal frames + a headwall above each mouth to hide the terrain seam.
		for (int32 End = 0; End < 2; ++End)
		{
			const float D = End == 0 ? A : B;
			const FApexTrackFrame F = FrameAt(0, D);
			const float Hw = F.HalfWidth + WallThickness;
			const float Out = End == 0 ? -1.f : 1.f;
			const FVector Mouth = F.Location + F.Forward * (Out * 60.f);
			Portals.Add(BoxXform(Mouth - F.Right * (Hw + 40.f) + F.Up * ((H + Slab) * 0.5f), F.Forward, F.Up, FVector(80.f, 80.f, H + Slab)));
			Portals.Add(BoxXform(Mouth + F.Right * (Hw + 40.f) + F.Up * ((H + Slab) * 0.5f), F.Forward, F.Up, FVector(80.f, 80.f, H + Slab)));
			Portals.Add(BoxXform(Mouth + F.Up * (H + Slab + 40.f), F.Forward, F.Up, FVector(80.f, 2.f * Hw + 160.f, 80.f)));
			const float Top = FMath::Max((float)F.Location.Z + H + Slab + 80.f, Layout->GroundZ + 400.f);
			const float Bottom = (float)F.Location.Z + H + Slab + 80.f;
			const float HwH = FMath::Max(Top - Bottom, 200.f);
			const FVector WallC = FVector(Mouth.X, Mouth.Y, Bottom + HwH * 0.5f) + F.Forward * (Out * 160.f);
			Headwalls.Add(BoxXform(WallC, F.Forward.GetSafeNormal2D(), FVector::UpVector, FVector(300.f, 2.f * Hw + 3000.f, HwH)));
		}
	}
	AddInstancesSafe(RibISM, Ribs);
	AddInstancesSafe(PortalISM, Portals);
	AddInstancesSafe(HeadwallISM, Headwalls);
}

// ------------------------------------------------------------------------------------------------- ramps

void AApexTrack::BuildRamps()
{
	for (const FApexTrackFeature& F : Features)
	{
		switch (F.Type)
		{
		case EApexTrackFeatureType::Kicker:
		case EApexTrackFeatureType::BigJump:
		case EApexTrackFeatureType::BarrelRoll:
			if (FApexSetPieces::OwnsJumpRamp(*this, F))
			{
				// A set piece lays its own ramp + landing deck here (harbor rooftop leap). The procedural lip stood 18 cm
				// above the imported one (cars launched off it) and the landing wedge poked through roof B's deck.
				UE_LOG(LogApex, Log, TEXT("ApexTrack: jump at %.0f m is a set piece; no procedural ramp / landing."), F.Distance / 100.f);
				break;
			}
			BuildRampMesh(F);
			if (F.Type == EApexTrackFeatureType::BigJump)
			{
				FApexTrackFeature Land = F;
				Land.Type = EApexTrackFeatureType::Landing;
				BuildRampMesh(Land);
			}
			if (F.Type == EApexTrackFeatureType::Kicker && F.ObstacleLength > 0.f)
			{
				BuildObstacle(F);
			}
			break;
		default:
			break;
		}
	}
}

void AApexTrack::BuildRampMesh(const FApexTrackFeature& F)
{
	const bool bLanding = F.Type == EApexTrackFeatureType::Landing;
	const bool bBarrel = F.Type == EApexTrackFeatureType::BarrelRoll;
	const float Len = bLanding ? F.LandingLength : F.Length;
	const float H = bLanding ? F.LandingHeight : F.Height;
	const float D0 = bLanding ? F.Distance + F.Gap : F.Distance - F.Length;
	const int32 NS = FMath::Max(8, FMath::CeilToInt(Len / 100.f));
	const int32 NU = bBarrel ? 8 : 4;

	auto Profile = [&](float S, float U) -> float
	{
		if (bLanding)
		{
			return H * FMath::Square(1.f - S);
		}
		if (bBarrel)
		{
			// Centre pitches up like a kicker (eased face) while the cross-slope winds in toward the lip.
			const float Centre = H * JumpRampHeight01(S);
			const float Twist = FMath::Tan(FMath::DegreesToRadians(F.TwistDeg * FMath::Pow(S, 1.3f)));
			const float Across = U * F.Width * 0.5f * F.RaiseSide;
			return FMath::Max(0.f, Centre + Across * Twist);
		}
		// Big jumps and kickers: eased face (curvature back to zero at the lip), length solved in BuildFeatures().
		return H * JumpRampHeight01(S);
	};

	// Grid of surface points and their road-surface footprints.
	TArray<FVector> Surf, Foot;
	TArray<FApexTrackFrame> Frames;
	Surf.SetNum((NS + 1) * (NU + 1));
	Foot.SetNum((NS + 1) * (NU + 1));
	Frames.SetNum(NS + 1);
	for (int32 i = 0; i <= NS; ++i)
	{
		Frames[i] = FrameAt(F.Road, D0 + (float)i / (float)NS * Len);
	}
	// Every ramp (big jump, kicker, barrel roll, landing): the profile runs over the ground the rows really cover
	// (cumulative plan distance along the line, not the nominal road distance) and lifts straight up off the road's plan
	// heading (no back-lean on a grade), so the face angle in the world is the profile's own plus the road's grade. The
	// canyon lips measured 13-16 deg against a 9-10 deg profile when the rows were placed by road distance and lifted
	// along the road normal.
	TArray<float> RowS;
	RowS.SetNum(NS + 1);
	{
		float Cum = 0.f;
		RowS[0] = 0.f;
		for (int32 i = 1; i <= NS; ++i)
		{
			const FVector A = Frames[i - 1].Location + Frames[i - 1].Right * F.Lateral;
			const FVector B = Frames[i].Location + Frames[i].Right * F.Lateral;
			Cum += (float)FVector::Dist2D(A, B);
			RowS[i] = Cum;
		}
		for (int32 i = 0; i <= NS; ++i)
		{
			RowS[i] = Cum > 1.f ? RowS[i] / Cum : (float)i / (float)NS;
		}
	}
	for (int32 i = 0; i <= NS; ++i)
	{
		const float S = RowS[i];
		const FApexTrackFrame& Fr = Frames[i];
		const FVector Fwd2 = FVector(Fr.Forward.X, Fr.Forward.Y, 0.f).GetSafeNormal();
		const FVector Lift = (Fr.Up - Fwd2 * FVector::DotProduct(Fr.Up, Fwd2)).GetSafeNormal();
		for (int32 j = 0; j <= NU; ++j)
		{
			const float U = -1.f + 2.f * (float)j / (float)NU;
			const float Lat = F.Lateral + U * F.Width * 0.5f;
			const FVector Base = Fr.Location + Fr.Right * Lat + Fr.Up * CrownHeight(Lat, Fr.HalfWidth);
			Foot[i * (NU + 1) + j] = Base - Fr.Up * 5.f;
			Surf[i * (NU + 1) + j] = Base + Lift * (Profile(S, U) + 1.5f);
		}
	}

	// The driving face is road: same asphalt, lane lines and lap-distance UVs as the ribbon under it (see BuildRoadMeshes).
	// Glossy ramp paint mirrored the whole sky and the car like a sheet of glass.
	const float UVPeriodCm = ApexRoadDecals::RibbonUVPeriodCm(*this, F.Road);
	const float UVPeriods = FMath::FloorToFloat(D0 / UVPeriodCm);

	FApexMeshBuilder Surface, Body, Glow, Face;
	auto Grid = [&](int32 i, int32 j) { return Surf[i * (NU + 1) + j]; };
	{
		// Face check along the centre line of the ramp (world pitch of each row): for a ramp the steepest row should be
		// the lip's; a landing's steepest row is its leading (top) edge.
		const int32 jC = NU / 2;
		float MaxDeg = -90.f, EndDeg = 0.f;
		for (int32 i = 0; i < NS; ++i)
		{
			const FVector D = Grid(i + 1, jC) - Grid(i, jC);
			const float Deg = FMath::RadiansToDegrees(FMath::Atan2((float)D.Z, FMath::Max((float)D.Size2D(), 1.f)));
			MaxDeg = FMath::Max(MaxDeg, bLanding ? -Deg : Deg);
			if (bLanding ? i == 0 : i == NS - 1)
			{
				EndDeg = bLanding ? -Deg : Deg;
			}
		}
		const TCHAR* Kind = bLanding ? TEXT("landing wedge") : bBarrel ? TEXT("barrel-roll ramp")
			: F.Type == EApexTrackFeatureType::BigJump ? TEXT("big-jump ramp") : F.Road > 0 ? TEXT("shortcut kicker") : TEXT("kicker");
		const float Nominal = bLanding ? FMath::RadiansToDegrees(FMath::Atan(2.f * H / Len)) : F.ExitPitchDeg;
		const FVector Toe = Grid(0, jC), Lip = Grid(NS, jC);
		const int32 iA = bLanding ? 0 : NS - 1;
		const float EndRow = (float)FVector::Dist2D(Frames[iA].Location, Frames[iA + 1].Location);
		const float EndRoad = (float)(Frames[iA + 1].Location.Z - Frames[iA].Location.Z);
		UE_LOG(LogApex, Log, TEXT("ApexTrack: %s at %.0f m: %s row %.0f cm on the ground (nominal %.0f), road %+.1f cm over it."),
			Kind, F.Distance / 100.f, bLanding ? TEXT("first") : TEXT("last"), EndRow, Len / NS, EndRoad);
		const float RoadRise = (float)(Frames[NS].Location.Z - Frames[0].Location.Z);
		UE_LOG(LogApex, Log, TEXT("ApexTrack: %s at %.0f m: %.1f m long (%.1f m on the ground), rises %.2f m (road %.2f m), face max %.1f deg, %s row %.1f deg (nominal %.1f)."),
			Kind, F.Distance / 100.f, Len / 100.f, (float)FVector::Dist2D(Toe, Lip) / 100.f, (float)(Lip.Z - Toe.Z) / 100.f, RoadRise / 100.f, MaxDeg,
			bLanding ? TEXT("first") : TEXT("last"), EndDeg, Nominal);
	}
	for (int32 i = 0; i <= NS; ++i)
	{
		for (int32 j = 0; j <= NU; ++j)
		{
			const FVector& P = Grid(i, j);
			const FVector DS = Grid(FMath::Min(i + 1, NS), j) - Grid(FMath::Max(i - 1, 0), j);
			const FVector DU = Grid(i, FMath::Min(j + 1, NU)) - Grid(i, FMath::Max(j - 1, 0));
			FVector N = FVector::CrossProduct(DS, DU).GetSafeNormal();
			if (FVector::DotProduct(N, Frames[i].Up) < 0.0)
			{
				N = -N;
			}
			const float Lat = F.Lateral + (-1.f + 2.f * (float)j / (float)NU) * F.Width * 0.5f;
			const float Hw = FMath::Max(Frames[i].HalfWidth, 1.f);
			const float Along = D0 + (float)i / (float)NS * Len - UVPeriods * UVPeriodCm;
			// Alpha = wetness: water runs off a slope, so the film is thinner and little of it stands.
			Surface.AddVertex(P, N, FVector2D((Lat + Hw) / 100.f, Along / 100.f),
				FLinearColor(FMath::Clamp(0.5f * (Lat / Hw + 1.f), 0.f, 1.f), 2.f * Hw / 4000.f, 0.f, 0.6f), Frames[i].Right);
			Surface.UV1s.Add(FVector2D(0.f, UVPeriods));
		}
	}
	for (int32 i = 0; i < NS; ++i)
	{
		for (int32 j = 0; j < NU; ++j)
		{
			const int32 A = i * (NU + 1) + j, B = A + 1, C = A + (NU + 1) + 1, D = A + (NU + 1);
			Surface.AddQuad(A, B, C, D, Frames[i].Up);
		}
	}
	// Sides: cast like the barriers (the same sheet, 4 m casts from the toe on), foot at the bottom of the picture.
	for (int32 i = 0; i < NS; ++i)
	{
		const int32 jL = 0, jR = NU;
		const FVector& FR = Frames[i].Right;
		CastQuad(Body, Foot[i * (NU + 1) + jL], Foot[(i + 1) * (NU + 1) + jL], Grid(i + 1, jL), Grid(i, jL), -FR, RowS[i] * Len, RowS[i + 1] * Len);
		CastQuad(Body, Foot[i * (NU + 1) + jR], Foot[(i + 1) * (NU + 1) + jR], Grid(i + 1, jR), Grid(i, jR), FR, RowS[i] * Len, RowS[i + 1] * Len);
	}
	// Tall end: the lip face for ramps, the leading face for landings (solid, you hit it if short). Both are ramp body:
	// a fully emissive lip face read as a 3 x 23 m solid neon panel from the landing side (canyon jump2 camera).
	// Ramps get a 14 cm glowing band along the top of the face instead.
	const int32 iEnd = bLanding ? 0 : NS;
	const FVector EndFacing = bLanding ? -Frames[0].Forward : Frames[NS].Forward;
	for (int32 j = 0; j < NU; ++j)
	{
		const FVector A = Foot[iEnd * (NU + 1) + j], B = Foot[iEnd * (NU + 1) + j + 1];
		const FVector C = Grid(iEnd, j + 1), D = Grid(iEnd, j);
		CastQuad(bLanding ? Body : Face, A, B, C, D, EndFacing, (float)j * F.Width / NU, (float)(j + 1) * F.Width / NU);
		if (!bLanding)
		{
			const FVector Out = EndFacing.GetSafeNormal() * 1.5f;
			const FVector Band = Frames[iEnd].Up * FMath::Min(14.f, (float)FVector::Dist(A, D) * 0.5f);
			Glow.AddFlatQuad(D - Band + Out, C - Band + Out, C + Out, D + Out, EndFacing);
		}
	}
	// Glowing lip strip across the top edge and thin strips along both top sides.
	{
		const int32 iLip = bLanding ? 0 : NS;
		const int32 iIn = bLanding ? 1 : NS - 1;
		for (int32 j = 0; j < NU; ++j)
		{
			const FVector Up = Frames[iLip].Up * 1.5f;
			const FVector A = Grid(iLip, j) + Up, B = Grid(iLip, j + 1) + Up;
			const FVector C = FMath::Lerp(Grid(iLip, j + 1), Grid(iIn, j + 1), 0.45f) + Up;
			const FVector D = FMath::Lerp(Grid(iLip, j), Grid(iIn, j), 0.45f) + Up;
			Glow.AddFlatQuad(A, B, C, D, Frames[iLip].Up);
		}
		for (int32 i = 0; i < NS; ++i)
		{
			for (int32 Side = 0; Side < 2; ++Side)
			{
				const int32 jE = Side == 0 ? 0 : NU;
				const int32 jI = Side == 0 ? 1 : NU - 1;
				const FVector Up = Frames[i].Up * 1.5f;
				const FVector A = Grid(i, jE) + Up, B = Grid(i + 1, jE) + Up;
				const FVector C = FMath::Lerp(Grid(i + 1, jE), Grid(i + 1, jI), 0.12f) + Up;
				const FVector D = FMath::Lerp(Grid(i, jE), Grid(i, jI), 0.12f) + Up;
				Glow.AddFlatQuad(A, B, C, D, Frames[i].Up);
			}
		}
	}

	// Three painted arrows up the driving face: at night a bare wet ramp was a black wedge between two glowing edges, and nothing
	// said "drive up here". They lie on the face's own grid, 1.2 cm proud, and are cut into short pieces to follow its bend.
	FApexMeshBuilder Arrows;
	if (!bLanding && Len > 1200.f && F.Width > 300.f)
	{
		auto OnFace = [&](float Along, float U) -> FVector
		{
			const float Fi = FMath::Clamp(Along / Len, 0.f, 1.f) * (float)NS, Fj = FMath::Clamp(0.5f * (U + 1.f), 0.f, 1.f) * (float)NU;
			const int32 i = FMath::Min((int32)Fi, NS - 1), j = FMath::Min((int32)Fj, NU - 1);
			return FMath::Lerp(FMath::Lerp(Grid(i, j), Grid(i, j + 1), Fj - (float)j), FMath::Lerp(Grid(i + 1, j), Grid(i + 1, j + 1), Fj - (float)j), Fi - (float)i)
				+ Frames[i].Up * 1.2f;
		};
		const float Reach = FMath::Min(0.62f, 260.f / (F.Width * 0.5f)), Sweep = 190.f, Bar = 75.f;
		for (int32 k = 0; k < 3; ++k)
		{
			const float Tip = Len * (0.34f + 0.2f * (float)k) + Bar;
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				for (int32 q = 0; q < 6; ++q)
				{
					const float V0 = (float)q / 6.f, V1 = (float)(q + 1) / 6.f;
					const float U0 = (float)Side * Reach * V0, U1 = (float)Side * Reach * V1;
					const float A0 = Tip - Sweep * V0, A1 = Tip - Sweep * V1;
					Arrows.AddFlatQuad(OnFace(A0 - Bar, U0), OnFace(A1 - Bar, U1), OnFace(A1, U1), OnFace(A0, U0),
						Frames[FMath::Clamp((int32)(A0 / Len * (float)NS), 0, NS)].Up);
				}
			}
		}
	}

	UProceduralMeshComponent* PMC = NewMeshComponent(bLanding ? TEXT("LandingRamp") : TEXT("Ramp"), true, false);
	UMaterialInterface* const SideMat = BarrierMat ? BarrierMat.Get() : RampMID.Get();
	Glow.Commit(PMC, 0, false, RampEdgeMID);
	Face.Commit(PMC, 3, false, SideMat);   // lip face: as before, no collision (only reachable from the gap)
	Body.Commit(PMC, 1, true, SideMat);
	Surface.Commit(PMC, 2, true, F.Road == 0 ? RoadMID : ShortcutRoadMID);
	Arrows.Commit(PMC, 4, false, RampArrowMID);
}

void AApexTrack::BuildObstacle(const FApexTrackFeature& F)
{
	if (!CubeMesh || ContainerMIDs.Num() == 0)
	{
		return;
	}
	// A row of shipping containers (12.2 x 2.44 x 2.6 m) lying along the road, filling the width.
	const float ContL = 1220.f, ContW = 244.f, ContH = 260.f;
	const float Center = F.Distance + ObstacleGapAfterLip + F.ObstacleLength * 0.5f;
	const FApexTrackFrame Fr = FrameAt(F.Road, Center);
	const int32 Count = FMath::Max(1, FMath::FloorToInt((Fr.HalfWidth * 2.f - 60.f) / (ContW + 8.f)));
	const float Span = Count * (ContW + 8.f);
	const float Along = FMath::Max(F.ObstacleLength, ContL) / ContL;
	for (int32 c = 0; c < Count; ++c)
	{
		const float Lat = -Span * 0.5f + (c + 0.5f) * (ContW + 8.f);
		const FVector Loc = Fr.Location + Fr.Right * Lat + Fr.Up * (ContH * 0.5f + 2.f);
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this, MakeUniqueObjectName(this, UStaticMeshComponent::StaticClass(), FName(TEXT("Container"))));
		C->SetStaticMesh(CubeMesh);
		C->SetMaterial(0, ContainerMIDs[c % ContainerMIDs.Num()]);
		C->SetMobility(EComponentMobility::Static);
		C->SetupAttachment(Root);
		C->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		C->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
		C->SetWorldTransform(BoxXform(Loc, Fr.Forward, Fr.Up, FVector(ContL * Along, ContW, ContH)));
		C->RegisterComponent();
		AddInstanceComponent(C);
		GeneratedComponents.Add(C);
	}
	// Glowing hazard bar along the leading top edge so it reads from a distance.
	UInstancedStaticMeshComponent* Hazard = NewInstancedComponent(TEXT("ObstacleHazard"), CubeMesh, GlowAccentMID, false);
	const FApexTrackFrame Lead = FrameAt(F.Road, Center - F.ObstacleLength * 0.5f);
	TArray<FTransform> X;
	X.Add(BoxXform(Lead.Location + Lead.Up * (ContH + 6.f) - Lead.Forward * 5.f, Lead.Forward, Lead.Up, FVector(20.f, Span, 14.f)));
	X.Add(BoxXform(Lead.Location + Lead.Up * (ContH * 0.5f) - Lead.Forward * 8.f, Lead.Forward, Lead.Up, FVector(8.f, Span, 16.f)));
	AddInstancesSafe(Hazard, X);
}

// ------------------------------------------------------------------------------------------------- start gantry

void AApexTrack::BuildStartGantry()
{
	const FApexTrackFrame F = FrameAt(0, 0.f);
	const FVector Fh = F.Forward.GetSafeNormal2D();
	const FVector Rh = FVector::CrossProduct(FVector::UpVector, Fh).GetSafeNormal();
	const FVector Up = FVector::UpVector;
	const float Hw = F.HalfWidth;

	// Glowing arches: square-section tubes along a superellipse (squarish, very readable from a distance).
	auto BuildArch = [&](float Offset, float Span, float Height, float Thick, UMaterialInterface* Mat)
	{
		FApexMeshBuilder M;
		const int32 Segs = 44;
		const float Exp = 2.f / 3.2f;
		const FVector C = F.Location + Fh * Offset;
		TArray<FVector> Pts;
		Pts.Add(C - Rh * Span - Up * 400.f); // foot buried below the road
		for (int32 i = 0; i <= Segs; ++i)
		{
			const float Th = UE_PI * (1.f - (float)i / Segs);
			const float Cs = FMath::Cos(Th), Sn = FMath::Sin(Th);
			const float X = Span * FMath::Sign(Cs) * FMath::Pow(FMath::Abs(Cs), Exp);
			const float Z = Height * FMath::Pow(FMath::Abs(Sn), Exp);
			Pts.Add(C + Rh * X + Up * Z);
		}
		Pts.Add(C + Rh * Span - Up * 400.f);
		const int32 NP = Pts.Num();
		for (int32 i = 0; i + 1 < NP; ++i)
		{
			auto Corners = [&](int32 k, FVector Out[4])
			{
				const FVector T = (Pts[FMath::Min(k + 1, NP - 1)] - Pts[FMath::Max(k - 1, 0)]).GetSafeNormal();
				const FVector Nn = FVector::CrossProduct(Fh, T).GetSafeNormal();
				const float H2 = Thick * 0.5f;
				Out[0] = Pts[k] - Fh * H2 - Nn * H2;
				Out[1] = Pts[k] + Fh * H2 - Nn * H2;
				Out[2] = Pts[k] + Fh * H2 + Nn * H2;
				Out[3] = Pts[k] - Fh * H2 + Nn * H2;
			};
			FVector A[4], B[4];
			Corners(i, A);
			Corners(i + 1, B);
			for (int32 f = 0; f < 4; ++f)
			{
				const int32 g = (f + 1) % 4;
				const FVector Mid = (A[f] + A[g] + B[f] + B[g]) * 0.25f;
				const FVector Facing = Mid - (Pts[i] + Pts[i + 1]) * 0.5f;
				M.AddFlatQuad(A[f], A[g], B[g], B[f], Facing);
			}
		}
		UProceduralMeshComponent* PMC = NewMeshComponent(TEXT("StartArch"), false, false);
		M.Commit(PMC, 0, false, Mat);
		PMC->SetCastShadow(false);
	};
	// World pass: when the set pieces place SM_Roadside_StartFinishGantry at D 0, the procedural arches, towers and
	// banner beam would stand inside it, so only the chequered line and the lights are kept.
	const bool bImportedGantry = ApexWorldFlags::UseImportedStartGantry(this) && AApexScenery::SetPiecesPlaceTrackDressing(this);
	if (!bImportedGantry)
	{
		UMaterialInstanceDynamic* ArchMID = ApexAssets::MakeGlow(this, Layout->Theme.GlowPrimary, Layout->Theme.GlowStrength * 2.2f);
		BuildArch(0.f, Hw + 380.f, 1550.f, 90.f, ArchMID);
		BuildArch(-1100.f, Hw + 300.f, 1250.f, 55.f, GlowSecondaryMID);
		BuildArch(1100.f, Hw + 300.f, 1250.f, 55.f, GlowSecondaryMID);
	}

	// Towers at the arch feet, a banner beam with abstract chevrons, and the chequered line.
	UInstancedStaticMeshComponent* Towers = bImportedGantry ? nullptr : NewInstancedComponent(TEXT("GantryTowers"), CubeMesh, DarkMetalMID, true);
	UInstancedStaticMeshComponent* Bands = bImportedGantry ? nullptr : NewInstancedComponent(TEXT("GantryBands"), CubeMesh, GlowAccentMID, false);
	TArray<FTransform> TowerX, BandX, CheckX;
	UInstancedStaticMeshComponent* Checks = ApexAssets::HasAuthoredMaterial(TrackPaintMaterial) ? nullptr : NewInstancedComponent(TEXT("StartLine"), CubeMesh, GlowWhiteMID, false);
	if (!Checks)
	{
		BuildStartLine();
	}
	const float TowerOff = Hw + 520.f;
	for (int32 Side = -1; Side <= 1; Side += 2)
	{
		const FVector Base = F.Location + Rh * (Side * TowerOff);
		TowerX.Add(BoxXform(Base + Up * 900.f, Fh, Up, FVector(260.f, 260.f, 2200.f)));
		for (int32 b = 0; b < 4; ++b)
		{
			BandX.Add(BoxXform(Base + Up * (350.f + b * 420.f), Fh, Up, FVector(275.f, 275.f, 28.f)));
		}
	}
	const float BeamZ = 1080.f;
	TowerX.Add(BoxXform(F.Location + Up * BeamZ + Fh * 150.f, Fh, Up, FVector(110.f, 2.f * TowerOff, 170.f)));
	for (int32 c = -6; c <= 6; ++c)
	{
		// ">>" glyphs on the beam's back face, readable by the grid
		const FVector P = F.Location + Up * BeamZ + Fh * (150.f - 60.f) + Rh * (c * 2.f * TowerOff / 14.f);
		BandX.Add(BoxXform(P + Up * 30.f, -Fh, (Up + Rh * 0.8f).GetSafeNormal(), FVector(8.f, 70.f, 16.f)));
		BandX.Add(BoxXform(P - Up * 30.f, -Fh, (Up - Rh * 0.8f).GetSafeNormal(), FVector(8.f, 70.f, 16.f)));
	}
	const int32 NumSq = FMath::Max(4, FMath::FloorToInt(2.f * Hw / 100.f));
	const float Sq = 2.f * Hw / NumSq;
	for (int32 Row = 0; Row < 3; ++Row)
	{
		const float D = -150.f + (Row + 0.5f) * 100.f;
		const FApexTrackFrame R = FrameAt(0, D);
		for (int32 c = 0; c < NumSq; ++c)
		{
			if (((Row + c) & 1) == 0)
			{
				const float Lat = -Hw + (c + 0.5f) * Sq;
				const FVector P = R.Location + R.Right * Lat + R.Up * (CrownHeight(Lat, R.HalfWidth) + 1.f);
				CheckX.Add(BoxXform(P, R.Forward, R.Up, FVector(98.f, Sq - 2.f, 2.f)));
			}
		}
	}
	AddInstancesSafe(Towers, TowerX);
	AddInstancesSafe(Bands, BandX);
	AddInstancesSafe(Checks, CheckX);

	// Two real lights on the gantry so the grid is lit at night (the rest of the track is emissive only). Not by day: in
	// the theme's amber they laid an orange sheet over the whole canyon grid.
	for (int32 Side = -1; Side <= 1 && Layout->Theme.bNight; Side += 2)
	{
		UPointLightComponent* L = NewObject<UPointLightComponent>(this, MakeUniqueObjectName(this, UPointLightComponent::StaticClass(), FName(TEXT("GantryLight"))));
		L->SetupAttachment(Root);
		L->SetMobility(EComponentMobility::Movable);
		L->IntensityUnits = ELightUnits::Candelas; // UE-API-CHECK: ULocalLightComponent::IntensityUnits
		L->Intensity = 2500.f;
		L->AttenuationRadius = 4500.f;
		L->SetLightColor(FLinearColor(1.f, 0.88f, 0.74f));   // floodlights: in the theme's cyan they dyed the whole grid
		L->SetSpecularScale(0.2f);                                  // or two white panels stand in the wet road behind the car
		L->SetCastShadows(false);
		L->SetWorldLocation(F.Location + Rh * (Side * (Hw * 0.6f)) + Up * 1300.f);
		L->RegisterComponent();
		AddInstanceComponent(L);
		GeneratedComponents.Add(L);
	}
}

void AApexTrack::BuildStartLine()
{
	// Paint on the asphalt: a strip following the crown, drawn as a decal so the grain and the wet film of the road stay. The old
	// line was a row of glowing white boxes.
	constexpr int32 Cols = 12;
	constexpr float Half = 150.f;
	FApexMeshBuilder M;
	for (int32 Row = 0; Row < 2; ++Row)
	{
		const FApexTrackFrame F = FrameAt(0, Row == 0 ? -Half : Half);
		for (int32 c = 0; c <= Cols; ++c)
		{
			const float Lat = (-1.f + 2.f * (float)c / Cols) * (F.HalfWidth - 60.f);
			M.AddVertex(F.Location + F.Right * Lat + F.Up * (CrownHeight(Lat, F.HalfWidth) + 0.8f), F.Up,
				FVector2D((Lat + F.HalfWidth) / 100.f, Row * 2.f * Half / 100.f), FLinearColor::White, F.Right);
		}
	}
	for (int32 c = 0; c < Cols; ++c)
	{
		M.AddQuad(c, c + 1, Cols + 1 + c + 1, Cols + 1 + c, FVector::UpVector);
	}
	UProceduralMeshComponent* PMC = NewMeshComponent(TEXT("StartLine"), false, false);
	PMC->SetCastShadow(false);
	M.Commit(PMC, 0, false, ApexAssets::LoadMaterial(TrackPaintMaterial));
}

// ------------------------------------------------------------------------------------------------- chevrons & pillars

void AApexTrack::BuildCornerSigns()
{
	const FApexTrackRoad& Main = Roads[0];
	// Painted reflective boards on two posts; the plain dark box with glowing bars only when their art is missing.
	const FString SheetPath = GetTheme().bNight ? TEXT("/Game/NeonApex/Barrier/MI_CornerBoard_Night.MI_CornerBoard_Night")
		: TEXT("/Game/NeonApex/Barrier/MI_CornerBoard_Day.MI_CornerBoard_Day");
	UMaterialInterface* Sheet = ApexAssets::HasAuthoredMaterial(*SheetPath) ? ApexAssets::LoadMaterial(*SheetPath) : nullptr;
	FApexMeshBuilder Faces;
	UInstancedStaticMeshComponent* Boards = NewInstancedComponent(TEXT("ChevronBoards"), CubeMesh, Sheet ? ApexAssets::MakePaint(this, FLinearColor(0.26f, 0.26f, 0.27f), 0.6f, 0.5f) : DarkMetalMID.Get(), false);
	UInstancedStaticMeshComponent* Arrows = Sheet ? nullptr : NewInstancedComponent(TEXT("ChevronArrows"), CubeMesh, ChevronMID, false);
	TArray<FTransform> BoardX, ArrowX;
	const float Lap = Main.Length;
	float LastPlaced = -1e9f;
	for (const FApexTrackSample& S : Main.Samples)
	{
		const float AbsK = FMath::Abs(S.Curvature);
		if (AbsK < 1.f / 30000.f || S.bTunnel || !S.bRoad)
		{
			continue;
		}
		bool bInJump = false;
		for (const FVector2D& Z : JumpZones)
		{
			bInJump |= InWrappedRange(S.Distance, (float)Z.X - 3000.f, (float)Z.Y + 3000.f, Lap);
		}
		if (bInJump || S.Distance - LastPlaced < 2600.f)
		{
			continue;
		}
		const float Turn = S.Curvature > 0.f ? 1.f : -1.f;   // + right
		const float Outside = -Turn;
		const bool bWall = Outside < 0.f ? S.bWallL : S.bWallR;
		if (!bWall)
		{
			continue;
		}
		LastPlaced = S.Distance;
		const float WallH = Outside < 0.f ? S.WallHeightL : S.WallHeightR;
		const FVector Fh = S.Forward.GetSafeNormal2D();
		const FVector Rh = FVector::CrossProduct(FVector::UpVector, Fh).GetSafeNormal();
		const FVector Top = S.Location + S.Right * (Outside * (S.HalfWidth + WallThickness * 0.5f)) + S.Up * WallH;
		const FVector Board = Top + FVector::UpVector * 140.f;
		if (Sheet)
		{
			const FVector Along = Rh * Turn;            // the way the arrows point; the sheet is drawn pointing to +U
			const FVector C = Board - Fh * 3.2f, U = Along * 150.f, V = FVector::UpVector * 57.5f;
			const FVector P[4] = { C - U - V, C + U - V, C + U + V, C - U + V };
			const FVector2D Uv[4] = { { 0.0, 1.0 }, { 1.0, 1.0 }, { 1.0, 0.0 }, { 0.0, 0.0 } };
			int32 Ix[4];
			for (int32 q = 0; q < 4; ++q) { Ix[q] = Faces.AddVertex(P[q], -Fh, Uv[q], FLinearColor::White, Along); }
			Faces.AddQuad(Ix[0], Ix[1], Ix[2], Ix[3], -Fh);
			BoardX.Add(BoxXform(Board, -Fh, FVector::UpVector, FVector(6.f, 300.f, 115.f)));
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				BoardX.Add(BoxXform(Board + Along * (95.f * Side) + Fh * 6.f - FVector::UpVector * 45.f, Fh, FVector::UpVector, FVector(7.f, 7.f, 200.f)));
				BoardX.Add(BoxXform(Top + Along * (95.f * Side) + Fh * 6.f + FVector::UpVector * 1.5f, Fh, FVector::UpVector, FVector(18.f, 18.f, 3.f)));
			}
			continue;
		}
		BoardX.Add(BoxXform(Board, -Fh, FVector::UpVector, FVector(12.f, 300.f, 115.f)));
		BoardX.Add(BoxXform(Top + FVector::UpVector * 40.f, Fh, FVector::UpVector, FVector(14.f, 14.f, 80.f)));
		// Two ">" glyphs pointing into the corner.
		const FVector Dir = Rh * Turn;
		for (int32 c = 0; c < 2; ++c)
		{
			const float O = (c == 0 ? -55.f : 55.f);
			const FVector Tip = Board - Fh * 8.f + Dir * (O + 28.f);
			for (int32 v = -1; v <= 1; v += 2)
			{
				const FVector EndP = Board - Fh * 8.f + Dir * (O - 28.f) + FVector::UpVector * (38.f * v);
				const FVector Axis = (Tip - EndP).GetSafeNormal();
				ArrowX.Add(BoxXform((Tip + EndP) * 0.5f, Axis, -Fh, FVector((float)FVector::Dist(Tip, EndP) + 14.f, 16.f, 6.f)));
			}
		}
	}
	AddInstancesSafe(Boards, BoardX);
	AddInstancesSafe(Arrows, ArrowX);
	if (Sheet && !Faces.IsEmpty())
	{
		UProceduralMeshComponent* PMC = NewMeshComponent(TEXT("CornerBoards"), false, false);
		PMC->SetCastShadow(false);
		Faces.Commit(PMC, 0, false, Sheet);
	}
}

void AApexTrack::BuildPillars()
{
	if (!Layout->bBridgePillars)
	{
		return;
	}
	// World pass: the imported hammerhead pier (SM_Road_ElevatedPillar, pivot at the deck's road top, footing at
	// -14 m, 17.5 m wide) replaces the procedural column + cap + ring; a plain column extends it to the ground
	// under taller decks.
	UApexAssetRegistry* Registry = ApexWorldFlags::UseImportedPillars(this) ? UApexAssetRegistry::Get(this) : nullptr;
	UStaticMesh* PierMesh = Registry ? Registry->GetPiece(EApexPiece::ElevatedPillar) : nullptr;
	if (PierMesh)
	{
		UInstancedStaticMeshComponent* Piers = NewInstancedComponent(TEXT("PillarPiers"), PierMesh, nullptr, true);
		if (Piers)
		{
			Registry->ApplySlotMaterials(Piers, Registry->GetPieceGroup(EApexPiece::ElevatedPillar));
		}
		UInstancedStaticMeshComponent* Extensions = NewInstancedComponent(TEXT("PillarExtensions"), CylinderMesh, UndersideMID, true);
		TArray<FTransform> PierX, ExtX;
		constexpr float PierHeight = 1400.f;     // pivot (road top) to the footing's ground line
		constexpr float KitDeckWidth = 1750.f;   // the kit's elevated deck is 17.5 m wide
		// The kit's girder is deeper than our deck: lift the pier so its cap top meets our underside.
		const float CapTopZ = (float)PierMesh->GetBoundingBox().Max.Z;
		const float Lift = FMath::Clamp(-RoadThickness - CapTopZ, -RoadThickness, 200.f);
		const float BaseZ = FMath::Max(Layout->GroundZ, Layout->WaterZ);
		for (int32 r = 0; r < Roads.Num(); ++r)
		{
			const FApexTrackRoad& Road = Roads[r];
			const int32 Step = FMath::Max(1, FMath::RoundToInt(4000.f / Road.Spacing));
			for (int32 i = Step / 2; i < Road.Samples.Num(); i += Step)
			{
				const FApexTrackSample& S = Road.Samples[i];
				if (!S.bRoad || S.bTunnel || S.Location.Z - Layout->GroundZ < 700.f)
				{
					continue;
				}
				const FVector Pivot = S.Location + S.Up * Lift;
				PierX.Add(FTransform(FRotationMatrix::MakeFromXZ(S.Forward, S.Up).ToQuat(), Pivot, FVector(1.f, 2.f * S.HalfWidth / KitDeckWidth, 1.f)));
				if ((float)S.Location.Z - BaseZ > PierHeight)
				{
					const float TopZ = (float)Pivot.Z - PierHeight + 50.f;   // overlaps the footing a little
					const float BottomZ = Layout->GroundZ - 2500.f;           // buried, also below the seabed
					ExtX.Add(FTransform(FQuat::Identity, FVector(S.Location.X, S.Location.Y, (TopZ + BottomZ) * 0.5f), FVector(2.6f, 2.6f, (TopZ - BottomZ) / 100.f)));
				}
			}
		}
		AddInstancesSafe(Piers, PierX);
		AddInstancesSafe(Extensions, ExtX);
		return;
	}

	UInstancedStaticMeshComponent* Columns = NewInstancedComponent(TEXT("PillarColumns"), CylinderMesh, UndersideMID, true);
	UInstancedStaticMeshComponent* Caps = NewInstancedComponent(TEXT("PillarCaps"), CubeMesh, UndersideMID, true);
	UInstancedStaticMeshComponent* Rings = NewInstancedComponent(TEXT("PillarRings"), CylinderMesh, GlowSecondaryMID, false);
	TArray<FTransform> ColX, CapX, RingX;
	const float GroundZ = Layout->GroundZ;
	for (int32 r = 0; r < Roads.Num(); ++r)
	{
		const FApexTrackRoad& Road = Roads[r];
		const int32 Step = FMath::Max(1, FMath::RoundToInt(4000.f / Road.Spacing));
		for (int32 i = Step / 2; i < Road.Samples.Num(); i += Step)
		{
			const FApexTrackSample& S = Road.Samples[i];
			if (!S.bRoad || S.bTunnel || S.Location.Z - GroundZ < 700.f)
			{
				continue;
			}
			const float TopZ = (float)S.Location.Z - RoadThickness - 120.f;
			const float BottomZ = GroundZ - 2500.f;
			// Column runs up into the cap (hidden inside it) so a tilted cap never leaves a gap above the column.
			const float ColTopZ = TopZ + 60.f;
			const float ColLen = ColTopZ - BottomZ;
			ColX.Add(FTransform(FQuat::Identity, FVector(S.Location.X, S.Location.Y, (ColTopZ + BottomZ) * 0.5f), FVector(2.6f, 2.6f, ColLen / 100.f)));
			// Cap follows the deck's bank and pitch (sample Forward / Up) so it sits flush under the underside; a level
			// box pokes up through the low side of a banked deck.
			CapX.Add(BoxXform(S.Location - S.Up * (RoadThickness + 60.f), S.Forward, S.Up, FVector(300.f, S.HalfWidth * 1.8f, 120.f)));
			const float RingZ = FMath::Max(GroundZ, Layout->WaterZ) + 450.f;
			if (RingZ < TopZ - 200.f)
			{
				RingX.Add(FTransform(FQuat::Identity, FVector(S.Location.X, S.Location.Y, RingZ), FVector(2.75f, 2.75f, 0.3f)));
			}
		}
	}
	AddInstancesSafe(Columns, ColX);
	AddInstancesSafe(Caps, CapX);
	AddInstancesSafe(Rings, RingX);
}

// ------------------------------------------------------------------------------------------------- gameplay actors

void AApexTrack::SpawnPieces()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	FActorSpawnParameters P;
	P.Owner = this;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	const FApexTrackTheme& T = Layout->Theme;

	for (const FApexTrackFeature& F : Features)
	{
		if (F.Type == EApexTrackFeatureType::BoostPad)
		{
			const FTransform X = GetRoadTransform(F.Road, F.Distance, F.Lateral);
			const FVector Up = X.GetRotation().GetUpVector();
			if (AApexBoostPad* Pad = World->SpawnActor<AApexBoostPad>(AApexBoostPad::StaticClass(), FTransform(X.GetRotation(), X.GetLocation() + Up * 160.f), P))
			{
				Pad->Configure(F.Width, F.Length, T.GlowPrimary, T.RoadColor * 0.5f, T.GlowStrength * 1.6f);
				SpawnedActors.Add(Pad);
			}
		}
		else if (F.Type == EApexTrackFeatureType::BarrelRoll)
		{
			const FTransform X = GetRoadTransform(F.Road, F.Distance + 350.f, F.Lateral);
			const FVector Up = X.GetRotation().GetUpVector();
			if (AApexRampTrigger* Trig = World->SpawnActor<AApexRampTrigger>(AApexRampTrigger::StaticClass(), FTransform(X.GetRotation(), X.GetLocation() + Up * (F.Height + 120.f)), P))
			{
				// Natural roll: the car leaves the lip already twisted by TwistDeg, and the ramp spins it at about
				// TwistDeg over the time it spends on the last half of the ramp (~40 deg/s at 200 km/h).
				Trig->Configure(FVector(350.f, F.Width * 0.5f, 420.f), F.RaiseSide, F.Height, F.ExitPitchDeg, F.TwistDeg, 40.f);
				SpawnedActors.Add(Trig);
			}
		}
		else if (F.Type == EApexTrackFeatureType::Kicker && !FApexSetPieces::OwnsJumpRamp(*this, F))
		{
			// Launch governor over the lip: the raycast suspension threw cars off the 1 m / 7 deg boulevard kicker at
			// ~2x its angle, 2-4 s of air at 190-330 km/h, landing on the roof or in the start gantry (run trk_h1).
			// Held to 4.5 deg, the spin damped and the heading kept, a main-road kicker hop is ~1-1.5 s of air.
			const FTransform X = GetRoadTransform(F.Road, F.Distance + 300.f, F.Lateral);
			const FVector Fh = X.GetRotation().GetForwardVector().GetSafeNormal2D();
			const FVector Loc = X.GetLocation() + FVector::UpVector * (F.Height + 150.f);
			if (AApexLaunchGovernor* Gov = World->SpawnActor<AApexLaunchGovernor>(AApexLaunchGovernor::StaticClass(), FTransform(FRotationMatrix::MakeFromXZ(Fh, FVector::UpVector).ToQuat(), Loc), P))
			{
				Gov->Configure(FString::Printf(TEXT("kicker%.0f"), F.Distance / 100.f), FVector(450.f, F.Width * 0.5f + 150.f, 400.f),
					F.Road == 0 ? FMath::Min(F.ExitPitchDeg, 4.5f) : F.ExitPitchDeg, 1.f);   // shortcut kickers clear obstacles
				Gov->MaxYawDeg = 3.f;
				SpawnedActors.Add(Gov);
			}
		}
		else if (F.Type == EApexTrackFeatureType::BigJump)
		{
			// Anything that drops into the gap respawns at once (on the landing side, see GetRespawnTransform).
			const FTransform X = GetRoadTransform(F.Road, F.Distance + F.Gap * 0.5f, 0.f);
			const FApexTrackFrame Fr = FrameAt(F.Road, F.Distance + F.Gap * 0.5f);
			const float Depth = 6000.f;
			const FVector Loc = X.GetLocation() - FVector::UpVector * (500.f + Depth);
			if (AApexRespawnZone* Zone = World->SpawnActor<AApexRespawnZone>(AApexRespawnZone::StaticClass(), FTransform(FRotationMatrix::MakeFromXZ(Fr.Forward.GetSafeNormal2D(), FVector::UpVector).ToQuat(), Loc), P))
			{
				Zone->Configure(FVector(F.Gap * 0.5f + 1500.f, Fr.HalfWidth + 2500.f, Depth));
				SpawnedActors.Add(Zone);
			}
		}
	}

	if (bSpawnCheckpointTriggers)
	{
		for (int32 i = 0; i < CheckpointDistances.Num(); ++i)
		{
			const float D = CheckpointDistances[i];
			const FTransform X = GetRoadTransform(0, D, 0.f);
			const float Hw = GetWidthAtDistance(D) * 0.5f;
			const FVector Up = X.GetRotation().GetUpVector();
			if (AApexCheckpoint* CP = World->SpawnActor<AApexCheckpoint>(AApexCheckpoint::StaticClass(), FTransform(X.GetRotation(), X.GetLocation() + Up * 500.f), P))
			{
				CP->Configure(i, D, FVector(150.f, Hw + 300.f, 700.f));
				SpawnedActors.Add(CP);
			}
		}
	}
}

// ------------------------------------------------------------------------------------------------- validation

void AApexTrack::ValidateLayout() const
{
	const FApexTrackRoad& Main = Roads[0];
	const float Lap = Main.Length;
	int32 Warnings = 0;
	UE_LOG(LogApex, Log, TEXT("ApexTrack '%s': lap %.2f km, %d samples, %d shortcut(s), %d features, min Z %.1f m."),
		*Layout->Id.ToString(), Lap / 100000.f, Main.Samples.Num(), Roads.Num() - 1, Features.Num(), MinZ / 100.f);

	// Closure: the spline is closed, so just make sure the authored first/last points aren't on top of each other.
	if (FVector::Dist(Layout->Points[0].Location, Layout->Points.Last().Location) < 500.f)
	{
		UE_LOG(LogApex, Warning, TEXT("  last control point duplicates the first; the loop will kink at the line."));
		++Warnings;
	}

	// Banking must lean into the corner.
	for (int32 i = 0; i < Layout->Points.Num(); ++i)
	{
		const float Bank = Layout->Points[i].BankDeg;
		const FApexTrackSample& S = Main.Samples[FMath::Clamp(FMath::RoundToInt(Main.ControlDistances[i] / Main.Spacing), 0, Main.Samples.Num() - 1)];
		if (FMath::Abs(Bank) > 2.f && FMath::Abs(S.Curvature) > 1.f / 150000.f && Bank * S.Curvature < 0.f)
		{
			UE_LOG(LogApex, Warning, TEXT("  point %d banks %.1f deg away from its corner (radius %.0f m)."), i, Bank, 1.f / FMath::Abs(S.Curvature) / 100.f);
			++Warnings;
		}
	}

	// Grade and smoothness.
	float MaxGrade = 0.f, MaxGradeAt = 0.f, MinRadius = 1e9f, MinRadiusAt = 0.f;
	for (int32 i = 0; i < Main.Samples.Num(); ++i)
	{
		const FApexTrackSample& A = Main.Samples[i];
		const FApexTrackSample& B = Main.Samples[(i + 1) % Main.Samples.Num()];
		const float Grade = FMath::Abs((float)(B.Location.Z - A.Location.Z)) / Main.Spacing;
		if (Grade > MaxGrade) { MaxGrade = Grade; MaxGradeAt = A.Distance; }
		if (FMath::Abs(A.Curvature) > 1e-7f && 1.f / FMath::Abs(A.Curvature) < MinRadius) { MinRadius = 1.f / FMath::Abs(A.Curvature); MinRadiusAt = A.Distance; }
	}
	UE_LOG(LogApex, Log, TEXT("  max grade %.1f%% at %.0f m, tightest radius %.0f m at %.0f m."), MaxGrade * 100.f, MaxGradeAt / 100.f, MinRadius / 100.f, MinRadiusAt / 100.f);
	if (MaxGrade > 0.12f) { UE_LOG(LogApex, Warning, TEXT("  grade above 12%%.")); ++Warnings; }

	// Plan-view conflicts: two stretches overlapping in XY must be >= 12 m apart vertically.
	struct FProbe { FVector P; float Hw; int32 Road; int32 Index; float Dist; };
	TArray<FProbe> Probes;
	for (int32 r = 0; r < Roads.Num(); ++r)
	{
		const FApexTrackRoad& Road = Roads[r];
		for (int32 i = 0; i < Road.Samples.Num(); i += 4)
		{
			const FApexTrackSample& S = Road.Samples[i];
			if (!S.bRoad)
			{
				continue;
			}
			// Skip the fork stretches of shortcuts: they are meant to touch the main road.
			if (r > 0 && (S.Distance < Road.ParallelLength + 4000.f || S.Distance > Road.Length - Road.ParallelLength - 4000.f))
			{
				continue;
			}
			Probes.Add({ S.Location, S.HalfWidth, r, i, S.Distance });
		}
	}
	int32 Conflicts = 0;
	for (int32 a = 0; a < Probes.Num(); ++a)
	{
		for (int32 b = a + 1; b < Probes.Num(); ++b)
		{
			const FProbe& A = Probes[a];
			const FProbe& B = Probes[b];
			if (A.Road == B.Road)
			{
				const float Sep = FMath::Abs(A.Dist - B.Dist);
				const float Along = Roads[A.Road].bClosed ? FMath::Min(Sep, Lap - Sep) : Sep;
				if (Along < 16000.f)
				{
					continue;
				}
			}
			const float H2 = (float)FVector::DistSquared2D(A.P, B.P);
			const float Need = A.Hw + B.Hw + 300.f;
			if (H2 < Need * Need && FMath::Abs((float)(A.P.Z - B.P.Z)) < 1200.f)
			{
				if (Conflicts++ < 5)
				{
					UE_LOG(LogApex, Warning, TEXT("  roads overlap: road %d @ %.0f m and road %d @ %.0f m (%.1f m apart, %.1f m vertical)."),
						A.Road, A.Dist / 100.f, B.Road, B.Dist / 100.f, FMath::Sqrt(H2) / 100.f, FMath::Abs((float)(A.P.Z - B.P.Z)) / 100.f);
				}
			}
		}
	}
	Warnings += Conflicts;

	// Jumps: recompute the ballistics from the real geometry.
	for (const FApexTrackFeature& F : Features)
	{
		if (F.Type != EApexTrackFeatureType::BigJump)
		{
			continue;
		}
		const float Th = FMath::DegreesToRadians(F.ExitPitchDeg);
		const float G1 = 980.f, G085 = 833.f;
		const FApexTrackFrame Lip = FrameAt(F.Road, F.Distance);
		const FApexTrackFrame Far = FrameAt(F.Road, F.Distance + F.Gap);
		const float Target = (float)(Far.Location.Z - Lip.Location.Z) + F.LandingHeight - F.Height; // z needed at x = gap, rel. lip
		const float Denom = F.Gap * FMath::Tan(Th) - Target;
		const float VMin = Denom > 0.f ? FMath::Sqrt(G1 * F.Gap * F.Gap / (2.f * FMath::Square(FMath::Cos(Th)) * Denom)) : -1.f;
		auto Flight = [&](float Kmh, float G)
		{
			const float V = Kmh * ApexConst::KmhToCms;
			const float Vz = V * FMath::Sin(Th);
			const float T = (Vz + FMath::Sqrt(Vz * Vz + 2.f * G * F.Height)) / G;
			return V * FMath::Cos(Th) * T;
		};
		const float X250 = Flight(250.f, G085), X330 = Flight(330.f, G085);
		// How far the road stays straight after the lip.
		const float Yaw0 = FMath::Atan2((float)Lip.Forward.Y, (float)Lip.Forward.X);
		float Straight = 0.f;
		for (float D = 0.f; D < 50000.f; D += 500.f)
		{
			const FApexTrackFrame Fr = FrameAt(F.Road, F.Distance + D);
			if (FMath::Abs(FMath::RadiansToDegrees(FMath::FindDeltaAngleRadians(Yaw0, FMath::Atan2((float)Fr.Forward.Y, (float)Fr.Forward.X)))) > 4.f)
			{
				break;
			}
			Straight = D;
		}
		UE_LOG(LogApex, Log, TEXT("  jump @ %.0f m: gap %.0f m, lip %.1f m @ %.1f deg -> clears from %.0f km/h (1 g); flight %.0f m @ 250, %.0f m @ 330 km/h (0.85 g); straight for %.0f m."),
			F.Distance / 100.f, F.Gap / 100.f, F.Height / 100.f, F.ExitPitchDeg, VMin > 0.f ? VMin * ApexConst::CmsToKmh : -1.f,
			X250 / 100.f, X330 / 100.f, Straight / 100.f);
		if (VMin < 0.f || VMin * ApexConst::CmsToKmh > 200.f)
		{
			UE_LOG(LogApex, Warning, TEXT("  jump @ %.0f m needs more than 200 km/h to clear."), F.Distance / 100.f);
			++Warnings;
		}
		if (Straight < X250)
		{
			UE_LOG(LogApex, Warning, TEXT("  jump @ %.0f m: road turns before a 250 km/h landing."), F.Distance / 100.f);
			++Warnings;
		}
	}

	for (int32 r = 1; r < Roads.Num(); ++r)
	{
		const FApexTrackRoad& Road = Roads[r];
		UE_LOG(LogApex, Log, TEXT("  shortcut %d: %.0f m vs %.0f m of main road (saves %.0f m)."), Road.ShortcutIndex,
			Road.Length / 100.f, (Road.RejoinDistance - Road.BranchDistance) / 100.f, (Road.RejoinDistance - Road.BranchDistance - Road.Length) / 100.f);
	}
	UE_LOG(LogApex, Log, TEXT("ApexTrack '%s': validation done, %d warning(s)."), *Layout->Id.ToString(), Warnings);
}

void AApexTrack::SpawnScenery()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	FActorSpawnParameters P;
	P.Owner = this;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Scenery = World->SpawnActor<AApexScenery>(AApexScenery::StaticClass(), FTransform::Identity, P);
	if (Scenery)
	{
		Scenery->BuildForTrack(this);
		SpawnedActors.Add(Scenery);
	}
}

void AApexTrack::NotifyEnvironment()
{
	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<AApexEnvironment> It(World); It; ++It)
		{
			It->ApplyTheme(GetTheme());
		}
	}
}

// =================================================================================================== queries

int32 AApexTrack::FindNearestSample(const FApexTrackRoad& Road, const FVector& P, float& OutMetric) const
{
	const int32 N = Road.Samples.Num();
	OutMetric = TNumericLimits<float>::Max();
	if (N == 0)
	{
		return INDEX_NONE;
	}
	// Vertical distance counts 3x so stacked roads (bridges over roads) never get confused.
	auto Metric = [&Road, &P](int32 i)
	{
		const FVector D = P - Road.Samples[i].Location;
		return (float)(D.X * D.X + D.Y * D.Y + 9.0 * D.Z * D.Z);
	};
	constexpr int32 Stride = 6;
	int32 C1 = 0, C2 = INDEX_NONE;
	float M1 = TNumericLimits<float>::Max(), M2 = TNumericLimits<float>::Max();
	for (int32 i = 0; i < N; i += Stride)
	{
		const float M = Metric(i);
		if (M < M1)
		{
			C2 = C1; M2 = M1;
			C1 = i; M1 = M;
		}
		else if (M < M2)
		{
			C2 = i; M2 = M;
		}
	}
	int32 Best = C1;
	float BestM = M1;
	auto Refine = [&](int32 C)
	{
		for (int32 o = -Stride; o <= Stride; ++o)
		{
			int32 i = C + o;
			if (Road.bClosed)
			{
				i = ((i % N) + N) % N;
			}
			else if (i < 0 || i >= N)
			{
				continue;
			}
			const float M = Metric(i);
			if (M < BestM)
			{
				BestM = M;
				Best = i;
			}
		}
	};
	Refine(C1);
	if (C2 != INDEX_NONE)
	{
		Refine(C2);
	}
	OutMetric = BestM;
	return Best;
}

float AApexTrack::ProjectToRoad(const FApexTrackRoad& Road, int32 SampleIndex, const FVector& WorldLoc) const
{
	const FApexTrackSample& S = Road.Samples[SampleIndex];
	const float Along = FMath::Clamp((float)FVector::DotProduct(WorldLoc - S.Location, S.Forward), -Road.Spacing, Road.Spacing);
	const float D = S.Distance + Along;
	if (Road.bClosed)
	{
		float W = FMath::Fmod(D, Road.Length);
		return W < 0.f ? W + Road.Length : W;
	}
	return FMath::Clamp(D, 0.f, Road.Length);
}

float AApexTrack::GetLapLength() const
{
	return Roads.Num() > 0 ? Roads[0].Length : 0.f;
}

float AApexTrack::GetDistanceAlongTrack(const FVector& WorldLoc) const
{
	if (Roads.Num() == 0)
	{
		return 0.f;
	}
	float BestMetric;
	const int32 I = FindNearestSample(Roads[0], WorldLoc, BestMetric);
	if (I == INDEX_NONE)
	{
		return 0.f;
	}
	float Result = ProjectToRoad(Roads[0], I, WorldLoc);
	const float Lap = Roads[0].Length;

	// On a shortcut? Use its monotonic main-distance mapping so progress never jumps backwards.
	const FVector2D P2(WorldLoc);
	for (int32 r = 1; r < Roads.Num(); ++r)
	{
		const FApexTrackRoad& R = Roads[r];
		if (!R.Bounds.IsInside(P2))
		{
			continue;
		}
		float M;
		const int32 J = FindNearestSample(R, WorldLoc, M);
		if (J == INDEX_NONE || M >= BestMetric)
		{
			continue;
		}
		const FApexTrackSample& S = R.Samples[J];
		if (FMath::Abs((float)FVector::DotProduct(WorldLoc - S.Location, S.Right)) > S.HalfWidth + 600.f)
		{
			continue;
		}
		const float Ds = ProjectToRoad(R, J, WorldLoc);
		const float X = Ds / R.Spacing;
		const int32 K0 = FMath::Clamp(FMath::FloorToInt(X), 0, R.Samples.Num() - 1);
		const int32 K1 = FMath::Min(K0 + 1, R.Samples.Num() - 1);
		const float A = FMath::Clamp(X - (float)K0, 0.f, 1.f);
		float M0 = R.Samples[K0].MainDistance, M1 = R.Samples[K1].MainDistance;
		if (M1 < M0 - Lap * 0.5f) { M1 += Lap; }
		Result = WrapMain(FMath::Lerp(M0, M1, A));
		BestMetric = M;
	}
	return Result;
}

FTransform AApexTrack::GetTransformAtDistance(float Distance, float LateralOffset) const
{
	if (Roads.Num() == 0)
	{
		return GetActorTransform();
	}
	return GetRoadTransform(0, Distance, LateralOffset);
}

FVector AApexTrack::GetRightVectorAtDistance(float Distance) const
{
	return Roads.Num() > 0 ? FrameAt(0, Distance).Right : GetActorRightVector();
}

float AApexTrack::GetWidthAtDistance(float Distance) const
{
	return Roads.Num() > 0 ? FrameAt(0, Distance).HalfWidth * 2.f : 1800.f;
}

float AApexTrack::GetLateralOffset(const FVector& WorldLoc) const
{
	if (Roads.Num() == 0)
	{
		return 0.f;
	}
	float M;
	const int32 I = FindNearestSample(Roads[0], WorldLoc, M);
	if (I == INDEX_NONE)
	{
		return 0.f;
	}
	const FApexTrackFrame F = FrameAt(0, ProjectToRoad(Roads[0], I, WorldLoc));
	return (float)FVector::DotProduct(WorldLoc - F.Location, F.Right);
}

bool AApexTrack::IsOffTrack(const FVector& WorldLoc) const
{
	if (Roads.Num() == 0)
	{
		return false;
	}
	auto OnRoad = [this, &WorldLoc](int32 r)
	{
		float M;
		const int32 I = FindNearestSample(Roads[r], WorldLoc, M);
		if (I == INDEX_NONE)
		{
			return false;
		}
		const FApexTrackFrame F = FrameAt(r, ProjectToRoad(Roads[r], I, WorldLoc));
		const FVector Rel = WorldLoc - F.Location;
		const float Lat = FMath::Abs((float)FVector::DotProduct(Rel, F.Right));
		const float H = (float)FVector::DotProduct(Rel, F.Up);
		// A car-width of shoulder is fine; so is flying high over a jump. Dropping below the deck is not.
		return Lat <= F.HalfWidth + 250.f && H > -600.f && H < 6000.f;
	};
	if (OnRoad(0))
	{
		return false;
	}
	const FVector2D P2(WorldLoc);
	for (int32 r = 1; r < Roads.Num(); ++r)
	{
		if (Roads[r].Bounds.IsInside(P2) && OnRoad(r))
		{
			return false;
		}
	}
	return true;
}

bool AApexTrack::IsInNoRespawnZone(float Distance, float& OutZoneEnd) const
{
	const float Lap = GetLapLength();
	for (const FVector2D& Z : NoRespawnZones)
	{
		if (InWrappedRange(Distance, (float)Z.X, (float)Z.Y, Lap))
		{
			OutZoneEnd = (float)Z.Y;
			return true;
		}
	}
	return false;
}

FTransform AApexTrack::GetRespawnTransform(float Distance) const
{
	if (Roads.Num() == 0)
	{
		return GetActorTransform();
	}
	float D = WrapMain(Distance);
	float ZoneEnd = 0.f;
	// Never respawn on a ramp or over a gap: move forward past it (a free jump is better than a failed one).
	for (int32 Guard = 0; Guard < 4 && IsInNoRespawnZone(D, ZoneEnd); ++Guard)
	{
		D = WrapMain(ZoneEnd + 1000.f);
	}
	FTransform T = GetRoadTransform(0, D, 0.f);
	T.AddToTranslation(T.GetRotation().GetUpVector() * 120.f);
	return T;
}

FTransform AApexTrack::GetGridTransform(int32 SlotIndex) const
{
	if (Roads.Num() == 0)
	{
		return GetActorTransform();
	}
	const int32 Slot = FMath::Max(SlotIndex, 0);
	const int32 Row = Slot / 2;
	const int32 Col = Slot % 2;
	const float Width = GetWidthAtDistance(0.f);
	// Pole sits 9 m behind the line; rows every 10 m, right column staggered 5 m back.
	const float D = -(900.f + Row * 1000.f + Col * 500.f);
	const float Lat = (Col == 0 ? -1.f : 1.f) * Width * 0.22f;
	FTransform T = GetRoadTransform(0, WrapMain(D), Lat);
	T.AddToTranslation(T.GetRotation().GetUpVector() * 70.f);
	return T;
}

int32 AApexTrack::GetNumCheckpoints() const
{
	return CheckpointDistances.Num() > 0 ? CheckpointDistances.Num() : NumCheckpoints;
}

float AApexTrack::GetCheckpointDistance(int32 Index) const
{
	if (CheckpointDistances.Num() == 0)
	{
		return 0.f;
	}
	return CheckpointDistances[((Index % CheckpointDistances.Num()) + CheckpointDistances.Num()) % CheckpointDistances.Num()];
}

float AApexTrack::GetRecommendedSpeedKmh(float Distance) const
{
	if (Roads.Num() == 0 || Roads[0].Samples.Num() == 0)
	{
		return 300.f;
	}
	const FApexTrackRoad& R = Roads[0];
	const float X = WrapMain(Distance) / R.Spacing;
	const int32 I0 = FMath::FloorToInt(X) % R.Samples.Num();
	const int32 I1 = (I0 + 1) % R.Samples.Num();
	return FMath::Lerp(R.Samples[I0].RecommendedKmh, R.Samples[I1].RecommendedKmh, X - FMath::FloorToFloat(X));
}

float AApexTrack::GetRacingLineOffset(float Distance) const
{
	if (Roads.Num() == 0 || Roads[0].Samples.Num() == 0)
	{
		return 0.f;
	}
	const FApexTrackRoad& R = Roads[0];
	const float X = WrapMain(Distance) / R.Spacing;
	const int32 I0 = FMath::FloorToInt(X) % R.Samples.Num();
	const int32 I1 = (I0 + 1) % R.Samples.Num();
	return FMath::Lerp(R.Samples[I0].RacingOffset, R.Samples[I1].RacingOffset, X - FMath::FloorToFloat(X));
}

bool AApexTrack::GetShortcutAhead(float Distance, float LookAhead, int32& OutShortcutIndex) const
{
	OutShortcutIndex = INDEX_NONE;
	float Best = TNumericLimits<float>::Max();
	for (int32 r = 1; r < Roads.Num(); ++r)
	{
		const float Ahead = WrapMain(Roads[r].BranchDistance - Distance);
		if (Ahead <= LookAhead && Ahead < Best)
		{
			Best = Ahead;
			OutShortcutIndex = Roads[r].ShortcutIndex;
		}
	}
	return OutShortcutIndex != INDEX_NONE;
}

USplineComponent* AApexTrack::GetShortcutSpline(int32 Index) const
{
	return Shortcuts.IsValidIndex(Index) ? Shortcuts[Index].Get() : nullptr;
}

float AApexTrack::GetMinZ() const
{
	return Roads.Num() > 0 ? MinZ : GetActorLocation().Z;
}

const FApexTrackTheme& AApexTrack::GetTheme() const
{
	return Layout ? Layout->Theme : ApexTrackLayouts::GetAll()[0].Theme;
}

bool AApexTrack::IsJumpAhead(float Distance, float LookAhead) const
{
	const float Lap = GetLapLength();
	const float D = WrapMain(Distance);
	for (const FVector2D& Z : JumpZones)
	{
		if (InWrappedRange(D, (float)Z.X, (float)Z.Y, Lap) || WrapMain((float)Z.X - D) <= LookAhead)
		{
			return true;
		}
	}
	return false;
}

float AApexTrack::GetDistanceToGap(float Distance) const
{
	const float D = WrapMain(Distance);
	float Best = TNumericLimits<float>::Max();
	for (const FVector2D& Z : GapZones)
	{
		Best = FMath::Min(Best, WrapMain((float)Z.X - D));
	}
	return Best;
}

TArray<float> AApexTrack::GetTrafficLaneOffsets() const
{
	if (TrafficLanes.Num() > 0)
	{
		return TrafficLanes;
	}
	return { -600.f, -200.f, 200.f, 600.f };
}

bool AApexTrack::IsInJumpGap(float Distance) const
{
	const float Lap = GetLapLength();
	for (const FVector2D& Z : GapZones)
	{
		if (InWrappedRange(Distance, (float)Z.X, (float)Z.Y, Lap))
		{
			return true;
		}
	}
	return false;
}

float AApexTrack::GetCeilingHeight(float Distance) const
{
	if (Roads.Num() == 0)
	{
		return 0.f;
	}
	const FApexTrackFrame F = FrameAt(0, Distance);
	return Roads[0].Samples[F.SampleIndex].bTunnel ? TunnelHeight : 0.f;
}
