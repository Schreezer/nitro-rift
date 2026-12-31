// NEON APEX — procedural scenery around a track (system 3: track & world).
//
// Coordinates: X east, Y south, Z up (cm). Everything here is built once per track load; nothing ticks.
#include "ApexScenery.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexCatalog.h"
#include "ApexTypes.h"
#include "ApexAssetRegistry.h"
#include "ApexSetPieces.h"
#include "ApexCityGenerator.h"
#include "ApexCanyonKit.h"
#include "ApexWorldLife.h"
#include "ApexWaterReflection.h"
#include "ApexSignage.h"
#include "Async/ParallelFor.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "ProceduralMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Engine/CollisionProfile.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Math/RotationMatrix.h"
#include "UObject/ConstructorHelpers.h"
#include "HAL/PlatformTime.h"
#include "Templates/Function.h"

// Named (not anonymous) so a unity build that merges this file with others cannot clash.
namespace ApexSceneryTuning
{
	constexpr float Shoulder = 300.f;          // flat ground beyond the wall before slopes start
	constexpr float UnderRoad = -60.f;         // terrain sits this far under the road surface
	constexpr float SearchRange = 11000.f;     // how far beyond a road's edge its slopes may reach
	constexpr float LongTolerance = 220.f;     // a road point shapes ground only within this distance along it
	constexpr float QuayWidth = 1000.f;        // land-side quay block (also hides the seabed ramp)
	constexpr float TerrainMargin = 60000.f;   // terrain extends this far beyond the track
	constexpr float RingWidth = 300000.f;      // first ground ring (3 km)
	constexpr float HorizonWidth = 4000000.f;  // second ring, to the horizon (40 km)
	constexpr int32 TileQuads = 48;            // terrain tile size in quads (one PMC each)
	constexpr float OccupancyCell = 1000.f;
	constexpr float CanyonWallHeight = 9000.f; // far canyon walls rise this much above the ground
	constexpr int32 MaxPointLights = 12;
	constexpr float FloorHeight = 350.f;
	constexpr int32 MaxDistrictBuildings = 380;
	constexpr int32 HismMinInstances = 64;     // world sink: HISM only pays off past this many instances (and with LODs)
	constexpr int32 BudgetComponents = 300;    // §9: world ISM/HISM components
	constexpr int32 BudgetColliding = 3000;    // §9: colliding instances

	enum EKind : uint8 { KindShape = 0, KindGap = 1, KindTunnel = 2, KindViaduct = 3 };

	inline float Smooth01(float X)
	{
		X = FMath::Clamp(X, 0.f, 1.f);
		return X * X * (3.f - 2.f * X);
	}

	inline FVector To3(const FVector2D& V, float Z = 0.f)
	{
		return FVector(V.X, V.Y, Z);
	}

	inline FVector2D To2(const FVector& V)
	{
		return FVector2D(V.X, V.Y);
	}

	inline FBox2D Expand(const FBox2D& B, float W)
	{
		return FBox2D(B.Min - FVector2D(W, W), B.Max + FVector2D(W, W));
	}

	/** True if D lies in [A, B] on a loop of length Lap (or a plain range when Lap <= 0). */
	inline bool InLoopRange(float D, float A, float B, float Lap)
	{
		if (Lap <= 1.f)
		{
			return D >= A && D <= B;
		}
		float X = FMath::Fmod(D - A, Lap);
		if (X < 0.f)
		{
			X += Lap;
		}
		return X <= (B - A);
	}
}

static TAutoConsoleVariable<float> CVarCanyonFieldSize(TEXT("apex.Canyon.FieldSize"), 24.f,
	TEXT("Solar Canyon, fast lighting: scenery meshes smaller than this many metres stay out of the distance fields (far sun shadows). 0: all go in. Read when the track is built."));

// =================================================================================================== actor

AApexScenery::AApexScenery()
{
	PrimaryActorTick.bCanEverTick = false;
	SetCanBeDamaged(false);

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Static);
	RootComponent = Root;

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(ApexConst::CubeMesh);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylinderFinder(ApexConst::CylinderMesh);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereFinder(ApexConst::SphereMesh);
	if (CubeFinder.Succeeded())
	{
		CubeMesh = CubeFinder.Object;
	}
	if (CylinderFinder.Succeeded())
	{
		CylinderMesh = CylinderFinder.Object;
	}
	if (SphereFinder.Succeeded())
	{
		SphereMesh = SphereFinder.Object;
	}
}

void AApexScenery::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ClearScenery();
	Super::EndPlay(EndPlayReason);
}

template <typename FuncType>
void AApexScenery::ForEachRoadPoint(const FVector2D& XY, float Radius, FuncType&& Fn) const
{
	if (GridNX <= 0 || GridNY <= 0 || CellStart.Num() == 0)
	{
		return;
	}
	const int32 X0 = FMath::Clamp(FMath::FloorToInt((float)(XY.X - Radius - GridOrigin.X) / GridCell), 0, GridNX - 1);
	const int32 X1 = FMath::Clamp(FMath::FloorToInt((float)(XY.X + Radius - GridOrigin.X) / GridCell), 0, GridNX - 1);
	const int32 Y0 = FMath::Clamp(FMath::FloorToInt((float)(XY.Y - Radius - GridOrigin.Y) / GridCell), 0, GridNY - 1);
	const int32 Y1 = FMath::Clamp(FMath::FloorToInt((float)(XY.Y + Radius - GridOrigin.Y) / GridCell), 0, GridNY - 1);
	const float R2 = Radius * Radius;
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			const int32 C = Y * GridNX + X;
			for (int32 K = CellStart[C]; K < CellStart[C + 1]; ++K)
			{
				const FApexSceneryRoadPoint& P = RoadPoints[CellItems[K]];
				const float D2 = (float)FVector2D::DistSquared(XY, P.P);
				if (D2 <= R2)
				{
					Fn(P, D2);
				}
			}
		}
	}
}

void AApexScenery::ClearScenery()
{
	for (UActorComponent* C : Generated)
	{
		if (C)
		{
			C->DestroyComponent();
		}
	}
	Generated.Reset();
	Materials.Reset();
	Pending.Reset();
	ISMCache.Reset();
	Occupied.Reset();
	RoadPoints.Reset();
	Ravines.Reset();
	QuaySpots.Reset();
	TunnelMouths.Reset();
	CellStart.Reset();
	CellItems.Reset();
	CoarseDist.Reset();
	CoarseBase.Reset();
	Heights.Reset();
	GridNX = GridNY = CoarseNX = CoarseNY = TerrainNX = TerrainNY = 0;
	GlowMats.Reset();
	WindowMats.Reset();
	BuildingMats.Reset();
	RockMats.Reset();
	ContainerMats.Reset();
	GroundMat = WaterMat = DarkMat = ConcreteMat = CraneMat = CactusMat = BeaconMat = LampMat = nullptr;
	NumPointLights = 0;
	Layout = nullptr;

	// World pass.
	if (IsValid(Life))
	{
		Life->Destroy();
	}
	Life = nullptr;
	if (IsValid(WaterMirror))
	{
		WaterMirror->Destroy();
	}
	WaterMirror = nullptr;
	QuayFootMat = nullptr;
	WorldSink.Reset();
	Anchors = FApexWorldAnchors();
	FlightEnvelopes.Reset();
	BuiltTrack.Reset();
	bCranesBuilt = false;
	NumMovables = 0;
}

void AApexScenery::BuildForTrack(const AApexTrack* Track)
{
	ClearScenery();
	if (!Track || !Track->IsBuilt() || !Track->GetLayout() || Track->GetNumRoads() == 0)
	{
		UE_LOG(LogApex, Warning, TEXT("ApexScenery: track not built; no scenery."));
		return;
	}
	const double StartTime = FPlatformTime::Seconds();
	Layout = Track->GetLayout();
	WallThickness = Track->GetWallThickness();
	TunnelHeight = Track->GetTunnelHeight();

	// Guarded fallbacks: constructor finders can fail in odd cook setups.
	if (!CubeMesh)
	{
		CubeMesh = ApexAssets::LoadMesh(ApexConst::CubeMesh);
	}
	if (!CylinderMesh)
	{
		CylinderMesh = ApexAssets::LoadMesh(ApexConst::CylinderMesh);
	}
	if (!SphereMesh)
	{
		SphereMesh = ApexAssets::LoadMesh(ApexConst::SphereMesh);
	}

	Rng.Initialize((int32)(FCrc::StrCrc32(*Layout->Id.ToString().ToLower()) & 0x7fffffffu) ^ 0x2F6A);   // an FName's own hash changes per run
	CreateMaterials(Layout->Theme);
	GatherRoadPoints(Track);
	if (RoadPoints.Num() == 0)
	{
		return;
	}
	BuildRoadGrid();
	BuildCoarseFields();
	LoopPoly.Reset();
	LoopBox = FBox2D(ForceInit);
	if (Layout->bTerrainFollowsRoad && Track->GetRoad(0).bClosed)
	{
		const FApexTrackRoad& Main = Track->GetRoad(0);
		const int32 Step = FMath::Max(1, FMath::RoundToInt(2000.f / FMath::Max(Main.Spacing, 1.f)));
		for (int32 I = 0; I < Main.Samples.Num(); I += Step)
		{
			const FVector2D P(Main.Samples[I].Location.X, Main.Samples[I].Location.Y);
			LoopPoly.Add(P);
			LoopBox += P;
		}
	}
	BuildTunnelMouths(Track);   // before the terrain: it leaves holes at the mouths
	BuildTerrain();
	BuildGroundRing();
	BuildWater();

	// World pass (docs/world-pass-plan.md §2). This actor is the query, the instance sink and the procedural kit.
	BuiltTrack = Track;
	BuildFlightEnvelopes(Track);
	FApexWorldContext Ctx = MakeWorldContext(Track);

	// Set pieces run first so they claim their ground and flight envelopes before anything else is placed.
	FApexSetPieces SetPieces;
	SetPieces.Build(Ctx);

	// Barrel-roll landmarks reserve their ground before the fill props (unless a set piece already dressed every roll).
	if (!SetPieces.HandlesBarrelRollLandmarks())
	{
		BuildBarrelRollLandmarks(Track);
	}

	// The city generator replaces today's fill when the imported city kit exists (CanBuild is false without the JSON).
	FApexCityStats City;
	if (FApexCityGenerator::CanBuild(Ctx))
	{
		City = FApexCityGenerator().Build(Ctx);
	}
	const bool bCityReplacesFill = City.bReplacesFill;
	const bool bCityStreetLights = City.bStreetLights;

	if (!bCityReplacesFill)
	{
		// Today's look.
		BuildRoadsideGlyphs(Track);
		if (Layout->Style == EApexSceneryStyle::Harbor)
		{
			BuildHarbor(Track);
		}
		else
		{
			BuildCanyon(Track);
		}
	}
	else if (Layout->Style == EApexSceneryStyle::Canyon)
	{
		BuildCanyon(Track);   // mesas, rocks and cacti stay; the city profile adds on top
	}
	if (!bCityStreetLights)
	{
		BuildLightPoles(Track);
	}
	FlushInstances();
	FlushWorldSink();
	BuildLumenProxies(Track);
	BuildWaterMirror();

	// World life is spawned last: it reads the finished anchors (lights, lanes, crowds, flights, rotators). It is owned
	// by this actor (it asks the owner for ground heights) and destroyed by ClearScenery on rebuild and in EndPlay.
	if (UWorld* World = GetWorld())
	{
		FActorSpawnParameters LifeParams;
		LifeParams.Owner = this;
		LifeParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AApexWorldLife* WorldLife = World->SpawnActor<AApexWorldLife>(AApexWorldLife::StaticClass(), FTransform::Identity, LifeParams);
		if (WorldLife)
		{
			Life = WorldLife;
			WorldLife->Init(Track, Anchors, Ctx.Registry);
		}
	}
	UE_LOG(LogApex, Log, TEXT("ApexScenery: world context density %.2f, night %d, seed %08x, %d flight envelopes, anchors: %d lights %d lanes %d crowds."),
		Ctx.Density, Ctx.bNight ? 1 : 0, Ctx.TrackSeed, FlightEnvelopes.Num(), Anchors.Lights.Num(), Anchors.Lanes.Num(), Anchors.Crowds.Num());

	UE_LOG(LogApex, Log, TEXT("ApexScenery: '%s' in %.0f ms: terrain %dx%d @ %.0f cm, %d components, %d point lights."),
		*Layout->Id.ToString(), (FPlatformTime::Seconds() - StartTime) * 1000.0, TerrainNX, TerrainNY, TerrainSpacing,
		Generated.Num(), NumPointLights);
}

// =================================================================================================== materials

UMaterialInstanceDynamic* AApexScenery::MakeGlowMat(const FLinearColor& Color, float Strength)
{
	UMaterialInstanceDynamic* M = ApexAssets::MakeGlow(this, Color, Strength);
	if (M)
	{
		Materials.Add(M);
	}
	return M;
}

UMaterialInstanceDynamic* AApexScenery::MakePaintMat(const FLinearColor& Color, float Metallic, float Roughness)
{
	UMaterialInstanceDynamic* M = ApexAssets::MakePaint(this, Color, Metallic, Roughness);
	if (M)
	{
		Materials.Add(M);
	}
	return M;
}

void AApexScenery::CreateMaterials(const FApexTrackTheme& T)
{
	const float S = T.GlowStrength;
	GlowMats.Add(MakeGlowMat(T.GlowPrimary, S));
	GlowMats.Add(MakeGlowMat(T.GlowSecondary, S * 0.9f));
	GlowMats.Add(MakeGlowMat(T.GlowAccent, S * 1.1f));
	GlowMats.Add(MakeGlowMat(FLinearColor(1.f, 0.72f, 0.42f), S * 0.8f));

	// Window bands are deliberately dim next to the neon so the signs and the track read first.
	const float WindowStrength = T.bNight ? S * 0.22f : S * 0.06f;
	WindowMats.Add(MakeGlowMat(FLinearColor(1.f, 0.78f, 0.5f), WindowStrength));
	WindowMats.Add(MakeGlowMat(FLinearColor(0.55f, 0.75f, 1.f), WindowStrength * 0.9f));

	// Glassy dark towers: low roughness so the neon smears across them.
	BuildingMats.Add(MakePaintMat(T.BuildingColor * 0.7f, 0.5f, 0.22f));
	BuildingMats.Add(MakePaintMat(T.BuildingColor, 0.35f, 0.32f));
	BuildingMats.Add(MakePaintMat(T.BuildingColor * 1.45f, 0.2f, 0.5f));

	RockMats.Add(MakePaintMat(T.RockColor, 0.f, 0.92f));
	RockMats.Add(MakePaintMat(T.RockColor * 0.72f, 0.f, 0.95f));
	RockMats.Add(MakePaintMat(FLinearColor::LerpUsingHSV(T.RockColor, T.GroundColor, 0.5f) * 1.12f, 0.f, 0.9f));

	const float Cm = T.bNight ? 0.75f : 1.f;
	ContainerMats.Add(MakePaintMat(FLinearColor(0.36f, 0.04f, 0.03f) * Cm, 0.5f, 0.45f));
	ContainerMats.Add(MakePaintMat(FLinearColor(0.03f, 0.12f, 0.32f) * Cm, 0.5f, 0.45f));
	ContainerMats.Add(MakePaintMat(FLinearColor(0.05f, 0.2f, 0.08f) * Cm, 0.5f, 0.45f));
	ContainerMats.Add(MakePaintMat(FLinearColor(0.45f, 0.3f, 0.03f) * Cm, 0.5f, 0.45f));
	ContainerMats.Add(MakePaintMat(FLinearColor(0.2f, 0.2f, 0.22f) * Cm, 0.5f, 0.45f));

	DarkMat = MakePaintMat(FLinearColor(0.015f, 0.015f, 0.02f), 0.7f, 0.4f);
	ConcreteMat = MakePaintMat(FLinearColor::LerpUsingHSV(T.WallColor, T.GroundColor, 0.5f), 0.05f, 0.75f);
	QuayFootMat = MakePaintMat(FLinearColor::LerpUsingHSV(T.WallColor, T.GroundColor, 0.5f), 0.05f, 0.75f);   // the same, told apart by BuildWaterMirror
	CraneMat = MakePaintMat(T.bNight ? FLinearColor(0.2f, 0.05f, 0.03f) : FLinearColor(0.32f, 0.09f, 0.03f), 0.6f, 0.4f);
	CactusMat = MakePaintMat(FLinearColor(0.06f, 0.16f, 0.06f), 0.f, 0.85f);
	BeaconMat = MakeGlowMat(FLinearColor(1.f, 0.04f, 0.02f), S * 1.6f);
	LampMat = MakeGlowMat(FLinearColor(1.f, 0.88f, 0.7f), S * 1.5f);
	WaterMat = MakePaintMat(T.WaterColor, 0.f, 0.03f);   // near-mirror: Lumen reflects the neon skyline
	// World pass: the authored harbour water (Agent E) replaces the flat paint when it exists.
	if (UApexAssetRegistry* Registry = UApexAssetRegistry::Get(this))
	{
		UMaterialInterface* Water = Registry->GetSlotMaterial(FName(TEXT("HarborWater")), NAME_None);
		if (!Water)
		{
			Water = Registry->GetSlotMaterial(FName(TEXT("M_Water")), FName(TEXT("environment_city")));
		}
		if (Water)
		{
			WaterMat = Water;
		}
	}

	// Solar Canyon: the desert terrain material (sand, gravel hardpan, world strata on steep ground) replaces the grid.
	UApexAssetRegistry* TerrainRegistry = Layout && Layout->bTerrainFollowsRoad ? UApexAssetRegistry::Get(this) : nullptr;
	if (UMaterialInterface* Desert = TerrainRegistry ? TerrainRegistry->GetSlotMaterial(FName(TEXT("M_Canyon_Terrain")), NAME_None) : nullptr)
	{
		GroundMat = Desert;
		DayTrimMat = MakePaintMat(FLinearColor(0.42f, 0.40f, 0.37f), 0.f, 0.6f);
		return;
	}
	// Neon Harbor: wet asphalt, paving and bay lines (apex_harbor_look.py) instead of the glowing grid.
	UApexAssetRegistry* CityRegistry = Layout && Layout->Style == EApexSceneryStyle::Harbor ? UApexAssetRegistry::Get(this) : nullptr;
	if (UMaterialInterface* CityGround = CityRegistry ? CityRegistry->GetSlotMaterial(FName(TEXT("HarborGround")), NAME_None) : nullptr)
	{
		GroundMat = CityGround;
		return;
	}
	UMaterialInstanceDynamic* G = UMaterialInstanceDynamic::Create(ApexAssets::LoadMaterial(ApexConst::GroundMaterial), this);
	if (G)
	{
		G->SetVectorParameterValue(ApexConst::ParamColor, T.GroundColor);
		G->SetScalarParameterValue(ApexConst::ParamMetallic, 0.f);
		G->SetScalarParameterValue(ApexConst::ParamRoughness, T.bNight ? 0.55f : 0.92f);
		Materials.Add(G);
		GroundMat = G;
	}
	else
	{
		GroundMat = ApexAssets::LoadMaterial(ApexConst::GroundMaterial);
	}
}

// =================================================================================================== road data

void AApexScenery::GatherRoadPoints(const AApexTrack* Track)
{
	using namespace ApexSceneryTuning;
	RoadPoints.Reset();
	Ravines.Reset();
	FBox2D Bounds(ForceInit);
	MaxEdge = 0.f;

	for (int32 R = 0; R < Track->GetNumRoads(); ++R)
	{
		const FApexTrackRoad& Road = Track->GetRoad(R);
		const int32 N = Road.Samples.Num();
		if (N == 0)
		{
			continue;
		}
		// ~4 m between scenery points: plenty for 10 m terrain cells, half the work of the 2 m track table.
		const int32 Stride = FMath::Max(1, FMath::RoundToInt(400.f / FMath::Max(Road.Spacing, 1.f)));
		for (int32 I = 0; I < N; I += Stride)
		{
			const int32 Index = (I + Stride >= N && !Road.bClosed) ? N - 1 : I;   // keep the last sample of open roads
			const FApexTrackSample& S = Road.Samples[Index];
			FApexSceneryRoadPoint P;
			P.P = FVector2D(S.Location.X, S.Location.Y);
			const FVector2D R2(S.Right.X, S.Right.Y);
			const float RLen = (float)R2.Size();
			P.Right2D = RLen > KINDA_SMALL_NUMBER ? R2 / RLen : FVector2D(0.f, 1.f);
			P.Fwd2D = FVector2D(S.Forward.X, S.Forward.Y).GetSafeNormal();
			P.Z = (float)S.Location.Z;
			P.HalfWidth = S.HalfWidth;
			P.Edge = S.HalfWidth + WallThickness + Shoulder;
			// Bank > 0 lowers the right edge: the banked Right vector points down, so Z per cm of lateral is Right.Z / |Right2D|.
			P.BankSlope = RLen > KINDA_SMALL_NUMBER ? (float)S.Right.Z / RLen : 0.f;
			P.RoofZ = P.Z + TunnelHeight + 150.f;
			P.Curvature = S.Curvature;
			P.Road = R;
			P.Index = Index;
			if (!S.bRoad)
			{
				P.Kind = KindGap;
			}
			else if (S.bTunnel)
			{
				P.Kind = KindTunnel;
			}
			else if (!Layout->bTerrainFollowsRoad)
			{
				// Harbor: only roads near grade shape the ground; climbing roads fade their embankment out over 4 m of height.
				const float Above = P.Z - Layout->GroundZ;
				P.FillTaper = FMath::Clamp((Layout->TerrainNearGradeBand - Above) / 400.f, 0.f, 1.f);
				P.Kind = P.FillTaper > 0.f ? KindShape : KindViaduct;
			}
			RoadPoints.Add(P);
			MaxEdge = FMath::Max(MaxEdge, P.Edge);
			Bounds += P.P;
			if (Index == N - 1)
			{
				break;
			}
		}
	}
	if (!Bounds.bIsValid || RoadPoints.Num() == 0)
	{
		RoadPoints.Reset();
		return;
	}

	// Ravines under the big-jump gaps where the ground follows the road (the harbor jumps fly over water / viaduct).
	for (const FApexTrackFeature& F : Track->GetFeatures())
	{
		if (F.Type != EApexTrackFeatureType::BigJump || F.Gap <= 0.f)
		{
			continue;
		}
		const FTransform Lip = Track->GetRoadTransform(F.Road, F.Distance);
		const FTransform Land = Track->GetRoadTransform(F.Road, F.Distance + F.Gap);
		const FTransform Mid = Track->GetRoadTransform(F.Road, F.Distance + F.Gap * 0.5f);
		const float RoadZ = (float)FMath::Min(Lip.GetLocation().Z, Land.GetLocation().Z);
		if (!Layout->bTerrainFollowsRoad && RoadZ - Layout->GroundZ > Layout->TerrainNearGradeBand)
		{
			continue;
		}
		const FApexTrackRoad& Road = Track->GetRoad(F.Road);
		const int32 Idx = FMath::Clamp(FMath::RoundToInt(F.Distance / FMath::Max(Road.Spacing, 1.f)), 0, Road.Samples.Num() - 1);
		FApexSceneryRavine Rv;
		Rv.Center = To2(Mid.GetLocation());
		Rv.Fwd = To2(Mid.GetRotation().GetForwardVector()).GetSafeNormal();
		Rv.HalfLength = F.Gap * 0.5f;
		Rv.HalfLateral = 15000.f;
		Rv.RoadZ = RoadZ;
		Rv.FloorZ = RoadZ - 3200.f;
		Rv.RoadHalfWidth = Road.Samples.IsValidIndex(Idx) ? Road.Samples[Idx].HalfWidth : 1200.f;
		Ravines.Add(Rv);
	}

	// Terrain grid: ~10 m cells (coarser only for huge areas), bounds snapped to whole cells.
	TerrainBounds = Expand(Bounds, MaxEdge + TerrainMargin);
	const FVector2D Size = TerrainBounds.GetSize();
	TerrainSpacing = FMath::Max(1000.f, (float)FMath::Sqrt(Size.X * Size.Y / 140000.0));
	TerrainNX = FMath::CeilToInt((float)Size.X / TerrainSpacing) + 1;
	TerrainNY = FMath::CeilToInt((float)Size.Y / TerrainSpacing) + 1;
	TerrainOrigin = TerrainBounds.Min;
	TerrainBounds.Max = TerrainOrigin + FVector2D((TerrainNX - 1) * TerrainSpacing, (TerrainNY - 1) * TerrainSpacing);
}

void AApexScenery::BuildRoadGrid()
{
	GridCell = 4000.f;
	GridOrigin = TerrainBounds.Min;
	const FVector2D Size = TerrainBounds.GetSize();
	GridNX = FMath::Max(1, FMath::CeilToInt((float)Size.X / GridCell) + 1);
	GridNY = FMath::Max(1, FMath::CeilToInt((float)Size.Y / GridCell) + 1);
	const int32 NumCells = GridNX * GridNY;
	CellStart.Init(0, NumCells + 1);
	TArray<int32> CellOf;
	CellOf.SetNumUninitialized(RoadPoints.Num());
	for (int32 i = 0; i < RoadPoints.Num(); ++i)
	{
		const FVector2D& P = RoadPoints[i].P;
		const int32 CX = FMath::Clamp(FMath::FloorToInt((float)(P.X - GridOrigin.X) / GridCell), 0, GridNX - 1);
		const int32 CY = FMath::Clamp(FMath::FloorToInt((float)(P.Y - GridOrigin.Y) / GridCell), 0, GridNY - 1);
		CellOf[i] = CY * GridNX + CX;
		++CellStart[CellOf[i] + 1];
	}
	for (int32 C = 0; C < NumCells; ++C)
	{
		CellStart[C + 1] += CellStart[C];
	}
	CellItems.SetNumUninitialized(RoadPoints.Num());
	TArray<int32> Cursor;
	Cursor.SetNumUninitialized(NumCells);
	for (int32 C = 0; C < NumCells; ++C)
	{
		Cursor[C] = CellStart[C];
	}
	for (int32 i = 0; i < RoadPoints.Num(); ++i)
	{
		CellItems[Cursor[CellOf[i]]++] = i;
	}
}

void AApexScenery::BuildCoarseFields()
{
	CoarseCell = 5000.f;
	CoarseOrigin = TerrainBounds.Min;
	const FVector2D Size = TerrainBounds.GetSize();
	CoarseNX = FMath::CeilToInt((float)Size.X / CoarseCell) + 1;
	CoarseNY = FMath::CeilToInt((float)Size.Y / CoarseCell) + 1;
	CoarseDist.SetNumUninitialized(CoarseNX * CoarseNY);
	CoarseBase.SetNumUninitialized(CoarseNX * CoarseNY);

	// Every ~20 m of road is plenty for a 50 m field.
	TArray<int32> Sub;
	for (int32 i = 0; i < RoadPoints.Num(); i += 5)
	{
		Sub.Add(i);
	}
	const float GroundZ = Layout->GroundZ;
	const double L2 = 8000.0 * 8000.0;
	ParallelFor(CoarseNY, [this, &Sub, GroundZ, L2](int32 Y)
	{
		for (int32 X = 0; X < CoarseNX; ++X)
		{
			const FVector2D XY = CoarseOrigin + FVector2D(X * CoarseCell, Y * CoarseCell);
			float Best = TNumericLimits<float>::Max();
			double WS = 0.0, WZ = 0.0;
			for (int32 Idx : Sub)
			{
				const FApexSceneryRoadPoint& P = RoadPoints[Idx];
				const double D2 = FVector2D::DistSquared(XY, P.P);
				Best = FMath::Min(Best, (float)FMath::Sqrt(D2) - P.HalfWidth - WallThickness);
				// Inverse-distance weights (softened by 80 m) give a smooth "road height" surface for the canyon.
				const double W = 1.0 / FMath::Square(D2 + L2);
				WS += W;
				WZ += W * P.Z;
			}
			const int32 I = Y * CoarseNX + X;
			CoarseDist[I] = FMath::Max(Best, 0.f);
			CoarseBase[I] = WS > 0.0 ? (float)(WZ / WS) : GroundZ;
		}
	});
}

float AApexScenery::SampleCoarse(const TArray<float>& Field, const FVector2D& XY) const
{
	if (CoarseNX < 2 || CoarseNY < 2 || Field.Num() != CoarseNX * CoarseNY)
	{
		return 0.f;
	}
	const float FX = FMath::Clamp((float)((XY.X - CoarseOrigin.X) / CoarseCell), 0.f, (float)CoarseNX - 1.001f);
	const float FY = FMath::Clamp((float)((XY.Y - CoarseOrigin.Y) / CoarseCell), 0.f, (float)CoarseNY - 1.001f);
	const int32 X0 = FMath::FloorToInt(FX);
	const int32 Y0 = FMath::FloorToInt(FY);
	const float AX = FX - X0;
	const float AY = FY - Y0;
	const float A = FMath::Lerp(Field[Y0 * CoarseNX + X0], Field[Y0 * CoarseNX + X0 + 1], AX);
	const float B = FMath::Lerp(Field[(Y0 + 1) * CoarseNX + X0], Field[(Y0 + 1) * CoarseNX + X0 + 1], AX);
	return FMath::Lerp(A, B, AY);
}

float AApexScenery::CoarseDistAt(const FVector2D& XY) const
{
	// Outside the field the distance keeps growing with the distance outside it.
	const float OutX = (float)FMath::Max(0.0, FMath::Max(TerrainBounds.Min.X - XY.X, XY.X - TerrainBounds.Max.X));
	const float OutY = (float)FMath::Max(0.0, FMath::Max(TerrainBounds.Min.Y - XY.Y, XY.Y - TerrainBounds.Max.Y));
	return SampleCoarse(CoarseDist, XY) + FMath::Sqrt(OutX * OutX + OutY * OutY);
}

float AApexScenery::CoarseBaseAt(const FVector2D& XY) const
{
	return SampleCoarse(CoarseBase, XY);
}

// =================================================================================================== water queries

float AApexScenery::WaterWeight(const FVector2D& XY) const
{
	using namespace ApexSceneryTuning;
	float Best = 0.f;
	for (const FBox2D& R : Layout->WaterRects)
	{
		const float Dx = (float)FMath::Max(R.Min.X - XY.X, XY.X - R.Max.X);
		const float Dy = (float)FMath::Max(R.Min.Y - XY.Y, XY.Y - R.Max.Y);
		if (Dx <= 0.f && Dy <= 0.f)
		{
			return 1.f;
		}
		const float Out = FMath::Sqrt(FMath::Square(FMath::Max(Dx, 0.f)) + FMath::Square(FMath::Max(Dy, 0.f)));
		Best = FMath::Max(Best, 1.f - Out / QuayWidth);   // the seabed ramp sits under the 10 m quay block
	}
	return FMath::Clamp(Best, 0.f, 1.f);
}

bool AApexScenery::InWater(const FVector2D& XY, float Margin) const
{
	for (const FBox2D& R : Layout->WaterRects)
	{
		if (XY.X >= R.Min.X - Margin && XY.X <= R.Max.X + Margin && XY.Y >= R.Min.Y - Margin && XY.Y <= R.Max.Y + Margin)
		{
			return true;
		}
	}
	return false;
}

float AApexScenery::WaterEdgeDistance(const FVector2D& XY) const
{
	float Best = TNumericLimits<float>::Max();
	for (const FBox2D& R : Layout->WaterRects)
	{
		const float Dx = (float)FMath::Max(0.0, FMath::Max(R.Min.X - XY.X, XY.X - R.Max.X));
		const float Dy = (float)FMath::Max(0.0, FMath::Max(R.Min.Y - XY.Y, XY.Y - R.Max.Y));
		Best = FMath::Min(Best, FMath::Sqrt(Dx * Dx + Dy * Dy));
	}
	return Best;
}

// =================================================================================================== terrain

bool AApexScenery::InsideLoop(const FVector2D& XY) const
{
	if (LoopPoly.Num() < 3 || !LoopBox.IsInside(XY))
	{
		return false;
	}
	bool bIn = false;
	for (int32 I = 0, J = LoopPoly.Num() - 1; I < LoopPoly.Num(); J = I++)
	{
		const FVector2D& A = LoopPoly[I];
		const FVector2D& B = LoopPoly[J];
		if ((A.Y > XY.Y) != (B.Y > XY.Y) && XY.X < (B.X - A.X) * (XY.Y - A.Y) / (B.Y - A.Y) + A.X)
		{
			bIn = !bIn;
		}
	}
	return bIn;
}

float AApexScenery::CanyonRim(float Dist)
{
	// (road distance, share of the wall height): steep risers (about 45-55 deg) between gently rising benches.
	static const FVector2f Steps[] = { { 22000.f, 0.f }, { 25000.f, 0.04f }, { 28000.f, 0.38f }, { 40000.f, 0.44f }, { 43000.f, 0.74f },
		{ 58000.f, 0.80f }, { 61000.f, 1.f } };
	if (Dist <= Steps[0].X)
	{
		return 0.f;
	}
	for (int32 I = 1; I < (int32)UE_ARRAY_COUNT(Steps); ++I)
	{
		if (Dist < Steps[I].X)
		{
			return FMath::Lerp(Steps[I - 1].Y, Steps[I].Y, (Dist - Steps[I - 1].X) / (Steps[I].X - Steps[I - 1].X));
		}
	}
	return 1.f;
}

float AApexScenery::WashAt(const FVector2D& XY) const
{
	// The beds follow the zero lines of two slow sums of sines: long meanders about 700 m apart, that fork and join, and a set
	// of side runnels half their width. Distance to a line = value / gradient.
	auto Line = [&XY](float K, float Px, float Py)
	{
		auto F = [K, Px, Py](double X, double Y)
		{
			const float A = (float)X * K + Px;
			const float B = (float)Y * K + Py;
			return FMath::Sin(A + 1.7f * FMath::Sin(B * 0.71f + 0.7f) + 0.45f * FMath::Sin(B * 2.9f + 0.6f * A)) + 0.9f * FMath::Sin(B * 1.13f + 1.4f * FMath::Sin(A * 0.83f + 2.2f) + 0.35f * FMath::Sin(A * 3.3f + 1.f)) - 0.12f;
		};
		const float V = F(XY.X, XY.Y);
		const float Dx = (F(XY.X + 300.0, XY.Y) - V) / 300.f;
		const float Dy = (F(XY.X, XY.Y + 300.0) - V) / 300.f;
		return FMath::Abs(V) / FMath::Max(FMath::Sqrt(Dx * Dx + Dy * Dy), 0.35f * K);
	};
	using namespace ApexSceneryTuning;
	const float Main = Line(0.00009f, 0.4f, 1.9f);
	const float Side = Line(0.00019f, 3.1f, 0.3f);
	const float W = FMath::Max(1.f - Main / 4500.f, 0.72f * (1.f - Side / 2600.f));
	// Not under the roads, not through the town, not on the rim.
	const float Dist = CoarseDistAt(XY);
	const float Road = Smooth01((Dist - 2500.f) / 7000.f) * (1.f - Smooth01((Dist - 17000.f) / 9000.f) * (InsideLoop(XY) ? 0.f : 1.f));
	const float Tx = (float)FMath::Max(FMath::Max(-19000.0 - XY.X, XY.X - 33000.0), 0.0);
	const float Ty = (float)FMath::Max(FMath::Abs(XY.Y) - 11500.0, 0.0);
	return FMath::Clamp(W, 0.f, 1.f) * Road * Smooth01(FMath::Max(Tx, Ty) / 6000.f);
}

float AApexScenery::WashOnGround(const FVector2D& XY) const
{
	if (Washes.Num() != TerrainNX * TerrainNY || TerrainNX < 2)
	{
		return 0.f;
	}
	const float FX = FMath::Clamp((float)((XY.X - TerrainOrigin.X) / TerrainSpacing), 0.f, (float)TerrainNX - 1.001f);
	const float FY = FMath::Clamp((float)((XY.Y - TerrainOrigin.Y) / TerrainSpacing), 0.f, (float)TerrainNY - 1.001f);
	const int32 X0 = FMath::FloorToInt(FX);
	const int32 Y0 = FMath::FloorToInt(FY);
	const float* W = &Washes[Y0 * TerrainNX + X0];
	return FMath::Lerp(FMath::Lerp(W[0], W[1], FX - X0), FMath::Lerp(W[TerrainNX], W[TerrainNX + 1], FX - X0), FY - Y0);
}

float AApexScenery::NaturalHeight(const FVector2D& XY) const
{
	using namespace ApexSceneryTuning;
	const float G = Layout->GroundZ;
	const float Noise = Layout->TerrainNoiseAmplitude *
		(0.65f * FMath::PerlinNoise2D(XY / 30000.0) + 0.35f * FMath::PerlinNoise2D(XY / 8000.0 + FVector2D(17.3, 4.1)));
	// Noise fades out over the last 150 m so the far ring meets the terrain edge cleanly.
	const float EdgeDist = (float)FMath::Min(FMath::Min(XY.X - TerrainBounds.Min.X, TerrainBounds.Max.X - XY.X),
		FMath::Min(XY.Y - TerrainBounds.Min.Y, TerrainBounds.Max.Y - XY.Y));
	const float Fade = Smooth01(EdgeDist / 15000.f);

	if (Layout->bTerrainFollowsRoad)
	{
		// Canyon: the ground follows a smoothed road height near the track. Outside the loop it climbs a terraced canyon rim
		// (three strata cliffs with benches, meandering 180-700 m out); inside it stays an open basin (the solar farm).
		const float Dist = CoarseDistAt(XY);
		const float Base = CoarseBaseAt(XY);
		const float Wall = G + CanyonWallHeight + 2500.f * FMath::PerlinNoise2D(XY / 60000.0 + FVector2D(3.7, 9.2));
		float T = 0.f;
		if (Dist > 14000.f && !InsideLoop(XY))
		{
			const float Meander = FMath::Clamp((Dist - 14000.f) / 12000.f, 0.f, 1.f)
				* (7500.f * FMath::PerlinNoise2D(XY / 26000.0 + FVector2D(1.3, 5.9)) + 3000.f * FMath::PerlinNoise2D(XY / 8500.0 + FVector2D(8.1, 2.2)));
			T = CanyonRim(Dist + Meander);
		}
		const float Calm = 0.35f + 0.65f * Smooth01((Dist - 2000.f) / 15000.f);   // calmer next to the road
		// Dry washes: a flat bed 3 m down between banks some 12 m wide, and the shallow swale that leads to it.
		const float Wash = WashAt(XY);
		const float Cut = 300.f * Smooth01((Wash - 0.45f) / 0.28f) + 130.f * Wash;
		return FMath::Lerp(Base, FMath::Max(Base, Wall), T) + Noise * Calm * Fade - Cut * Fade * (1.f - T);
	}

	float H = G + Noise * Fade;
	if (Layout->WaterRects.Num() > 0)
	{
		const float W = WaterWeight(XY);
		if (W > 0.f)
		{
			H = FMath::Lerp(H, Layout->SeabedZ, W);
		}
	}
	return H;
}

float AApexScenery::TerrainHeight(const FVector2D& XY) const
{
	using namespace ApexSceneryTuning;
	// Roads shape the natural ground in a fixed order so crossings and jumps always come out right:
	//   1. fills: embankment cones (slope FillSlope) raise the ground to each road;
	//   2. ravines: carve the jump gaps (canyon);
	//   3. support: directly under a terrain-shaping road the ground is exactly road - 60 cm;
	//   4. cuts: cut cones (slope CutSlope) lower the ground to each road - applied last, so a LOWER road is never
	//      buried by an upper road's embankment: where roads cross, the upper one spans the cut as a bridge;
	//   5. tunnel roofs: the ground is lifted over tunnels.
	// Distances are measured "capsule style" (lateral beyond the edge + along beyond the sample), so a road end such
	// as a jump lip only shapes the ground across itself, not 15 m out into the gap.
	const bool bCanyon = Layout->bTerrainFollowsRoad;
	const float FillSlope = bCanyon ? 0.6f : 0.5f;
	const float CutSlope = bCanyon ? 1.2f : 2.0f;
	const float CutFlatExtra = 1.5f * TerrainSpacing;
	const float Natural = NaturalHeight(XY);
	constexpr float Big = 1.0e9f;
	float Fill = -Big;
	float Cut = Big;
	float Support = -Big;
	float Roof = -Big;

	ForEachRoadPoint(XY, MaxEdge + SearchRange, [&](const FApexSceneryRoadPoint& P, float /*D2*/)
	{
		const FVector2D Off = XY - P.P;
		const float Lat = (float)FVector2D::DotProduct(Off, P.Right2D);
		const float Long = FMath::Abs((float)FVector2D::DotProduct(Off, P.Fwd2D));
		const float LongOut = FMath::Max(0.f, Long - LongTolerance);
		const float Out = FMath::Max(0.f, FMath::Abs(Lat) - P.Edge) + LongOut;
		// The cut stays flat at ZT for one diagonal terrain cell beyond the edge before it slopes up: a 10 m terrain
		// triangle spanning a vertex under the road and one already on the cut slope would otherwise interpolate up
		// through the asphalt near the road edge (dirt ramps over the outer lanes in deep trenches).
		const float CutOut = FMath::Max(0.f, FMath::Abs(Lat) - P.Edge - CutFlatExtra) + LongOut;
		if (P.Kind == KindTunnel)
		{
			if (FMath::Abs(Lat) < P.Edge + 300.f && LongOut <= 0.f)
			{
				Roof = FMath::Max(Roof, P.RoofZ);
			}
			return;
		}
		if (P.Kind == KindGap)
		{
			return;
		}
		const float ZT = P.Z + FMath::Clamp(Lat, -P.HalfWidth, P.HalfWidth) * P.BankSlope + UnderRoad;
		Cut = FMath::Min(Cut, ZT + CutOut * CutSlope);
		if (P.Kind == KindShape)
		{
			const float F = ZT - Out * FillSlope;
			if (F > Natural)
			{
				Fill = FMath::Max(Fill, Natural + P.FillTaper * (F - Natural));
			}
			if (Out <= 0.f && P.FillTaper >= 0.999f)
			{
				Support = FMath::Max(Support, ZT);
			}
		}
	});

	float H = FMath::Max(Natural, Fill);
	for (const FApexSceneryRavine& R : Ravines)
	{
		const FVector2D Off = XY - R.Center;
		const FVector2D Rt(-R.Fwd.Y, R.Fwd.X);
		const float Long = FMath::Abs((float)FVector2D::DotProduct(Off, R.Fwd));
		const float Lat = FMath::Abs((float)FVector2D::DotProduct(Off, Rt));
		// Steep walls (2.5:1) right at the lip and the landing; the ravine fades out 150 m to each side.
		const float Wall = FMath::Max(0.f, Long - R.HalfLength) * 2.5f + FMath::Max(0.f, Lat - R.HalfLateral) * 0.5f;
		H = FMath::Min(H, R.FloorZ + Wall);
	}
	H = FMath::Max(H, Support);
	H = FMath::Min(H, Cut);
	H = FMath::Max(H, Roof);
	return H;
}

float AApexScenery::GetGroundHeight(const FVector2D& XY) const
{
	if (TerrainNX < 2 || TerrainNY < 2 || Heights.Num() != TerrainNX * TerrainNY)
	{
		return Layout ? Layout->GroundZ : 0.f;
	}
	const float FX = FMath::Clamp((float)((XY.X - TerrainOrigin.X) / TerrainSpacing), 0.f, (float)TerrainNX - 1.001f);
	const float FY = FMath::Clamp((float)((XY.Y - TerrainOrigin.Y) / TerrainSpacing), 0.f, (float)TerrainNY - 1.001f);
	const int32 X0 = FMath::FloorToInt(FX);
	const int32 Y0 = FMath::FloorToInt(FY);
	const float AX = FX - X0;
	const float AY = FY - Y0;
	const float A = FMath::Lerp(Heights[Y0 * TerrainNX + X0], Heights[Y0 * TerrainNX + X0 + 1], AX);
	const float B = FMath::Lerp(Heights[(Y0 + 1) * TerrainNX + X0], Heights[(Y0 + 1) * TerrainNX + X0 + 1], AX);
	const float Border = FMath::Lerp(A, B, AY);
	if (Layout && Layout->bTerrainFollowsRoad)
	{
		// Canyon: outside the grid the ground is BuildGroundRing's two rings (far mesas stand on them).
		using namespace ApexSceneryTuning;
		const float Out = (float)FMath::Max(FMath::Max(TerrainBounds.Min.X - XY.X, XY.X - TerrainBounds.Max.X),
			FMath::Max(TerrainBounds.Min.Y - XY.Y, XY.Y - TerrainBounds.Max.Y));
		if (Out > 0.f)
		{
			const float Z1 = Layout->GroundZ + CanyonWallHeight + 4000.f;
			const float Z2 = Layout->GroundZ + 25000.f;
			return Out < RingWidth ? FMath::Lerp(Border, Z1, Out / RingWidth)
				: FMath::Lerp(Z1, Z2, FMath::Clamp((Out - RingWidth) / (HorizonWidth - RingWidth), 0.f, 1.f));
		}
	}
	return Border;
}

void AApexScenery::BuildTerrain()
{
	using namespace ApexSceneryTuning;
	if (TerrainNX < 2 || TerrainNY < 2)
	{
		return;
	}
	Heights.SetNumUninitialized(TerrainNX * TerrainNY);
	Washes.Reset();
	if (Layout->bTerrainFollowsRoad)
	{
		Washes.SetNumZeroed(TerrainNX * TerrainNY);
	}
	ParallelFor(TerrainNY, [this](int32 Y)
	{
		for (int32 X = 0; X < TerrainNX; ++X)
		{
			const FVector2D XY = TerrainOrigin + FVector2D(X * TerrainSpacing, Y * TerrainSpacing);
			if (Washes.Num() > 0)
			{
				Washes[Y * TerrainNX + X] = WashAt(XY);
			}
			Heights[Y * TerrainNX + X] = TerrainHeight(XY);
		}
	});

	// A height field has no vertical step, so at a tunnel mouth the quad between the high ground over the tunnel and
	// the trench floor outside would slope down across the open road (an invisible wedge with collision). Leave those
	// quads out; the wing walls from BuildTunnelMouths and the track's headwall hide the hole.
	TBitArray<> SkipQuad(false, TerrainNX * TerrainNY);
	if (TunnelMouths.Num() > 0)
	{
		for (int32 Y = 0; Y + 1 < TerrainNY; ++Y)
		{
			for (int32 X = 0; X + 1 < TerrainNX; ++X)
			{
				const float MaxZ = FMath::Max(FMath::Max(Heights[Y * TerrainNX + X], Heights[Y * TerrainNX + X + 1]),
					FMath::Max(Heights[(Y + 1) * TerrainNX + X], Heights[(Y + 1) * TerrainNX + X + 1]));
				const FVector2D C = TerrainOrigin + FVector2D((X + 0.5) * TerrainSpacing, (Y + 0.5) * TerrainSpacing);
				if (QuadOverhangsOpenRoad(C, MaxZ))
				{
					SkipQuad[Y * TerrainNX + X] = true;
				}
			}
		}
	}

	const bool bCanyon = Layout->bTerrainFollowsRoad;
	const bool bHasWater = Layout->WaterRects.Num() > 0;
	FApexMeshBuilder B;
	for (int32 TY = 0; TY < TerrainNY - 1; TY += TileQuads)
	{
		for (int32 TX = 0; TX < TerrainNX - 1; TX += TileQuads)
		{
			const int32 X1 = FMath::Min(TX + TileQuads, TerrainNX - 1);
			const int32 Y1 = FMath::Min(TY + TileQuads, TerrainNY - 1);
			const int32 W = X1 - TX + 1;
			B.Reset();
			for (int32 Y = TY; Y <= Y1; ++Y)
			{
				for (int32 X = TX; X <= X1; ++X)
				{
					const int32 XL = FMath::Max(X - 1, 0), XR = FMath::Min(X + 1, TerrainNX - 1);
					const int32 YD = FMath::Max(Y - 1, 0), YU = FMath::Min(Y + 1, TerrainNY - 1);
					const float H = Heights[Y * TerrainNX + X];
					const float DX = (Heights[Y * TerrainNX + XR] - Heights[Y * TerrainNX + XL]) / (TerrainSpacing * (float)(XR - XL));
					const float DY = (Heights[YU * TerrainNX + X] - Heights[YD * TerrainNX + X]) / (TerrainSpacing * (float)(YU - YD));
					const FVector N = FVector(-DX, -DY, 1.f).GetSafeNormal();
					const FVector P(TerrainOrigin.X + X * TerrainSpacing, TerrainOrigin.Y + Y * TerrainSpacing, H);
					// Vertex colour for materials that use it: canyon strata, darker seabed.
					float Tint = bCanyon ? 0.82f + 0.18f * FMath::Sin(H / 650.f) : 1.f;
					if (bHasWater && H < Layout->WaterZ)
					{
						Tint *= 0.5f;
					}
					// Canyon: alpha = 1 next to a road, 0 from 30 m out (M_Canyon_TerrainMaster's gravel shoulder).
					const float NearRoad = bCanyon ? 1.f - FMath::Clamp((CoarseDistAt(FVector2D(P.X, P.Y)) - 1200.f) / 3000.f, 0.f, 1.f) : 1.f;
					// Canyon: red = the washes (WashAt).
					const FLinearColor Vc = bCanyon ? FLinearColor(Washes[Y * TerrainNX + X], Tint, Tint, NearRoad) : FLinearColor(Tint, Tint, Tint, NearRoad);
					B.AddVertex(P, N, FVector2D(P.X / 1000.0, P.Y / 1000.0), Vc, FVector(1.f, 0.f, DX).GetSafeNormal());
				}
			}
			for (int32 Y = 0; Y < Y1 - TY; ++Y)
			{
				for (int32 X = 0; X < W - 1; ++X)
				{
					if (SkipQuad[(TY + Y) * TerrainNX + TX + X])
					{
						continue;
					}
					const int32 V00 = Y * W + X;
					B.AddQuad(V00, V00 + 1, V00 + 1 + W, V00 + W, FVector::UpVector);
				}
			}
			if (UProceduralMeshComponent* M = NewMesh(TEXT("Terrain"), true))
			{
				B.Commit(M, 0, true, GroundMat);
			}
		}
	}
}

bool AApexScenery::QuadOverhangsOpenRoad(const FVector2D& C, float MaxZ) const
{
	using namespace ApexSceneryTuning;
	for (const FApexSceneryTunnelMouth& M : TunnelMouths)
	{
		// Exact half-extent of the axis-aligned quad projected on Out (and on Right2D, which is Out turned 90 degrees),
		// so quads lying wholly inside the tunnel (under the headwall) are kept and the hole stays as small as possible.
		const float HalfDiag = 0.5f * TerrainSpacing * (FMath::Abs((float)M.Out.X) + FMath::Abs((float)M.Out.Y));
		const FVector2D Off = C - M.P;
		const float S = (float)FVector2D::DotProduct(Off, M.Out);              // + outside the tunnel
		const float Lat = FMath::Abs((float)FVector2D::DotProduct(Off, M.Right2D));
		// Quads that reach past the tunnel end and lie over the road corridor (road + walls), within the reach of the
		// high ground that a roof vertex up to LongTolerance outside the mouth can drag over the trench.
		if (S <= -HalfDiag || S >= 2.f * TerrainSpacing + LongTolerance || Lat >= M.HalfWidth + WallThickness + HalfDiag)
		{
			continue;
		}
		// Allow for a climbing trench (up to ~15%) so plain trench floor quads are never dropped.
		if (MaxZ > M.Z + UnderRoad + 150.f + 0.15f * FMath::Max(S, 0.f))
		{
			return true;
		}
	}
	return false;
}

void AApexScenery::BuildTunnelMouths(const AApexTrack* Track)
{
	using namespace ApexSceneryTuning;
	TunnelMouths.Reset();
	for (int32 R = 0; R < Track->GetNumRoads(); ++R)
	{
		const FApexTrackRoad& Road = Track->GetRoad(R);
		const int32 N = Road.Samples.Num();
		if (N < 2)
		{
			continue;
		}
		for (int32 I = 0; I < N; ++I)
		{
			if (!Road.bClosed && I == N - 1)
			{
				break;
			}
			const FApexTrackSample& A = Road.Samples[I];
			const FApexTrackSample& B = Road.Samples[(I + 1) % N];
			if (A.bTunnel == B.bTunnel)
			{
				continue;
			}
			// Entry: the mouth is at the first tunnel sample, facing back; exit: at the first open sample (the track's
			// tunnel zone ends one spacing past the last tunnel sample), facing forward.
			const bool bExit = A.bTunnel;
			const FApexTrackSample& S = B;
			FApexSceneryTunnelMouth M;
			M.P = FVector2D(S.Location.X, S.Location.Y);
			const FVector2D F2Raw(S.Forward.X, S.Forward.Y);
			const float F2Len = (float)F2Raw.Size();
			if (F2Len < KINDA_SMALL_NUMBER)
			{
				continue;
			}
			const FVector2D F2 = F2Raw / F2Len;
			M.Out = bExit ? F2 : -F2;
			M.Right2D = FVector2D(-F2.Y, F2.X);
			M.Z = (float)S.Location.Z;
			M.Grade = (bExit ? 1.f : -1.f) * (float)S.Forward.Z / F2Len;
			M.HalfWidth = S.HalfWidth;
			TunnelMouths.Add(M);
		}
	}

	// Wing walls beside each portal, in the plane of the track's headwall (60 + 160 cm outside the tunnel end, 3 m
	// thick), from below the trench floor up into the headwall. They hide the terrain hole at the mouth and close the
	// space under the ground beside the tunnel. They start outside the portal posts (Hw .. Hw + 80) so the neon frame
	// stays in view. In front of them a paved apron, 20 cm above the trench floor terrain and following the road's
	// grade, covers the part of the hole beside the road walls that a driver would otherwise see over the wall.
	const FVector Up = FVector::UpVector;
	const float Hw0 = WallThickness;
	const float WingOuter = FMath::Max(1500.f, 1.5f * TerrainSpacing + 300.f);
	const float HeadwallBottom = TunnelHeight + 60.f + 80.f;   // above the road: tunnel height + ceiling slab + portal beam
	for (const FApexSceneryTunnelMouth& M : TunnelMouths)
	{
		const float Hw = M.HalfWidth + Hw0;
		const float Inner = Hw + 80.f;
		const float Width = WingOuter - 80.f;
		const float Bottom = M.Z - 300.f;
		const float Top = M.Z + HeadwallBottom + 40.f;
		const FVector2D Plane = M.P + M.Out * 220.f;
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			const FVector2D C = Plane + M.Right2D * (Side * (Inner + Width * 0.5f));
			AddBox(ConcreteMat, To3(C, (Bottom + Top) * 0.5f), To3(M.Out), Up, FVector(300.f, Width, Top - Bottom), true);
		}
		// From the portal posts' outer face (60 + 40 cm out): the strip between post and wing (Hw .. Hw + 80, 100 .. 370
		// out) would otherwise look down into the hole; under the wings the apron is simply buried.
		const float ApexA = 100.f;
		const float ApexB = 1.5f * TerrainSpacing + LongTolerance + 300.f;   // past the farthest skipped quad
		const float Mid = 0.5f * (ApexA + ApexB);
		const FVector Out3 = FVector(M.Out.X, M.Out.Y, M.Grade).GetSafeNormal();
		const float Slope = FMath::Sqrt(1.f + M.Grade * M.Grade);
		const float ApronW = WingOuter;
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			const FVector2D C = M.P + M.Out * Mid + M.Right2D * (Side * (Hw + ApronW * 0.5f));
			const float TopZ = M.Z + M.Grade * Mid + UnderRoad + 20.f;
			AddBox(ConcreteMat, To3(C, TopZ - 100.f), Out3, Up, FVector((ApexB - ApexA) * Slope, ApronW, 200.f), true);
		}
	}
}

void AApexScenery::BuildLumenProxies(const AApexTrack* Track)
{
	// The project runs software Lumen. Lumen's scene holds only primitives with a mesh distance field and mesh cards
	// (static meshes / ISMs); the track's road, walls, neon edge lines and tunnel are UProceduralMeshComponents, so
	// without these stand-ins Lumen could only see them through screen traces: no neon bounce from off-screen strips,
	// no sky occlusion in the tunnel, no road in the water mirror. These boxes use the engine cube (it has a distance
	// field and cards), are never drawn (hidden, no shadow while hidden, no collision) and only feed Lumen
	// (bAffectIndirectLightingWhileHidden). Neon bars are flagged as emissive light sources so they are not culled
	// as small objects and are wider than the real 24 cm lines, which boosts the bounce onto the asphalt.
	if (!CubeMesh || !Track)
	{
		return;
	}
	auto MakeProxyISM = [this](UMaterialInterface* Material, bool bEmissive) -> UInstancedStaticMeshComponent*
	{
		UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(this,
			MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), FName(TEXT("LumenProxyISM"))));
		if (!C)
		{
			return nullptr;
		}
		C->SetStaticMesh(CubeMesh);
		if (Material)
		{
			C->SetMaterial(0, Material);
		}
		C->SetMobility(EComponentMobility::Static);
		C->SetCanEverAffectNavigation(false);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetGenerateOverlapEvents(false);
		C->SetVisibility(false);
		C->SetCastShadow(true);                       // distance-field representation; no shadow while hidden:
		C->SetCastHiddenShadow(false);
		C->SetAffectDistanceFieldLighting(true);
		C->SetAffectDynamicIndirectLighting(true);
		C->SetAffectIndirectLightingWhileHidden(true);
		C->SetEmissiveLightSource(bEmissive);
		CutFields(C, 0.f);
		C->SetupAttachment(Root);
		C->RegisterComponent();
		AddInstanceComponent(C);
		Generated.Add(C);
		return C;
	};

	UMaterialInterface* RoadProxyMat = MakePaintMat(FLinearColor(0.035f, 0.035f, 0.045f), 0.f, 0.5f);
	UMaterialInterface* NeonMat = GlowMats.Num() > 0 ? GlowMats[0].Get() : nullptr;
	TArray<FTransform> RoadX, WallX, NeonX;

	auto Box = [](TArray<FTransform>& Out, const FVector& Center, const FVector& AxisX, const FVector& AxisZ, const FVector& SizeCm)
	{
		Out.Add(FTransform(FRotationMatrix::MakeFromXZ(AxisX, AxisZ).ToQuat(), Center, SizeCm / 100.f));
	};

	for (int32 R = 0; R < Track->GetNumRoads(); ++R)
	{
		const FApexTrackRoad& Road = Track->GetRoad(R);
		const int32 N = Road.Samples.Num();
		if (N < 2)
		{
			continue;
		}
		// ~12 m boxes: short enough to follow the corners, few enough instances for the Lumen scene.
		const int32 Stride = FMath::Max(1, FMath::RoundToInt(1200.f / FMath::Max(Road.Spacing, 1.f)));
		const int32 Last = Road.bClosed ? N : N - 1;
		for (int32 I = 0; I < Last; I += Stride)
		{
			const FApexTrackSample& A = Road.Samples[I];
			const FApexTrackSample& B = Road.Samples[Road.bClosed ? (I + Stride) % N : FMath::Min(I + Stride, N - 1)];
			if (!A.bRoad || !B.bRoad)
			{
				continue;
			}
			const FVector D = B.Location - A.Location;
			const float Len = (float)D.Size();
			if (Len < 10.f)
			{
				continue;
			}
			const FVector X = D / Len;
			const FVector Up = (A.Up + B.Up).GetSafeNormal();
			const FVector Rt = FVector::CrossProduct(Up, X).GetSafeNormal();   // X forward, Z up -> Y right
			const FVector Mid = (A.Location + B.Location) * 0.5f;
			const float Hw = 0.5f * (A.HalfWidth + B.HalfWidth);
			const float L = Len + 40.f;   // overlap so no light leaks between boxes

			// Road slab, top 10 cm under the asphalt so the real surface does not trace into it.
			Box(RoadX, Mid - Up * 70.f, X, Up, FVector(L, 2.f * Hw, 120.f));
			// Neon edge lines.
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				Box(NeonX, Mid + Rt * (Side * (Hw - 50.f)), X, Up, FVector(L, 40.f, 24.f));
			}
			// Walls, set 10 cm back from the inner face; at least 60 cm thick so the distance field holds them.
			const bool bTunnel = A.bTunnel && B.bTunnel;
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				const bool bWall = Side < 0 ? (A.bWallL && B.bWallL) : (A.bWallR && B.bWallR);
				if (!bWall)
				{
					continue;
				}
				const float H = Side < 0 ? FMath::Min(A.WallHeightL, B.WallHeightL) : FMath::Min(A.WallHeightR, B.WallHeightR);
				const float T = FMath::Max(WallThickness, 60.f);
				Box(WallX, Mid + Rt * (Side * (Hw + 10.f + T * 0.5f)) + Up * ((H - 5.f) * 0.5f), X, Up, FVector(L, T, H - 5.f));
			}
			if (bTunnel)
			{
				// Ceiling slab above the light strips, and the two ceiling light strips plus the centre line.
				const float W = Hw + WallThickness;
				Box(WallX, Mid + Up * (TunnelHeight + 40.f), X, Up, FVector(L, 2.f * W, 80.f));
				for (int32 Side = -1; Side <= 1; Side += 2)
				{
					Box(NeonX, Mid + Rt * (Side * Hw * 0.42f) + Up * TunnelHeight, X, Up, FVector(L, 60.f, 24.f));
				}
			}
		}
	}

	auto Commit = [&](TArray<FTransform>& Xforms, UMaterialInterface* Material, bool bEmissive)
	{
		if (Xforms.Num() == 0)
		{
			return;
		}
		if (UInstancedStaticMeshComponent* C = MakeProxyISM(Material, bEmissive))
		{
			C->AddInstances(Xforms, false, true);   // world space
		}
	};
	Commit(RoadX, RoadProxyMat, false);
	Commit(WallX, ConcreteMat, false);
	Commit(NeonX, NeonMat, true);
}

void AApexScenery::BuildGroundRing()
{
	using namespace ApexSceneryTuning;
	if (TerrainNX < 2 || TerrainNY < 2)
	{
		return;
	}
	const bool bCanyon = Layout->bTerrainFollowsRoad;
	const float G = Layout->GroundZ;
	const float Z1 = bCanyon ? G + CanyonWallHeight + 4000.f : G - 50.f;
	const float Z2 = bCanyon ? G + 25000.f : G - 50.f;
	const FLinearColor C(bCanyon ? 0.f : 1.f, 1.f, 1.f, bCanyon ? 0.f : 1.f);
	auto V = [this](int32 X, int32 Y) -> FVector
	{
		return FVector(TerrainOrigin.X + X * TerrainSpacing, TerrainOrigin.Y + Y * TerrainSpacing, Heights[Y * TerrainNX + X]);
	};
	auto Out = [](const FVector& P, const FVector2D& N, float W, float Z) -> FVector
	{
		return FVector(P.X + N.X * W, P.Y + N.Y * W, Z);
	};

	FApexMeshBuilder B;
	const FVector Up = FVector::UpVector;
	const FVector2D NS(0.f, -1.f), NE(1.f, 0.f), NN(0.f, 1.f), NW(-1.f, 0.f);
	// Strips that start exactly on the terrain border vertices (no cracks).
	for (int32 X = 0; X < TerrainNX - 1; ++X)
	{
		const FVector A = V(X, 0), Bv = V(X + 1, 0);
		B.AddFlatQuad(A, Bv, Out(Bv, NS, RingWidth, Z1), Out(A, NS, RingWidth, Z1), Up, C, 0.0005f);
		const FVector A2 = V(X, TerrainNY - 1), B2 = V(X + 1, TerrainNY - 1);
		B.AddFlatQuad(A2, B2, Out(B2, NN, RingWidth, Z1), Out(A2, NN, RingWidth, Z1), Up, C, 0.0005f);
	}
	for (int32 Y = 0; Y < TerrainNY - 1; ++Y)
	{
		const FVector A = V(TerrainNX - 1, Y), Bv = V(TerrainNX - 1, Y + 1);
		B.AddFlatQuad(A, Bv, Out(Bv, NE, RingWidth, Z1), Out(A, NE, RingWidth, Z1), Up, C, 0.0005f);
		const FVector A2 = V(0, Y), B2 = V(0, Y + 1);
		B.AddFlatQuad(A2, B2, Out(B2, NW, RingWidth, Z1), Out(A2, NW, RingWidth, Z1), Up, C, 0.0005f);
	}
	// Corner patches.
	struct FCorner { int32 X; int32 Y; FVector2D A; FVector2D B; };
	const FCorner Corners[4] = {
		{ 0, 0, NS, NW }, { TerrainNX - 1, 0, NS, NE }, { TerrainNX - 1, TerrainNY - 1, NN, NE }, { 0, TerrainNY - 1, NN, NW } };
	for (const FCorner& K : Corners)
	{
		const FVector P = V(K.X, K.Y);
		B.AddFlatQuad(P, Out(P, K.A, RingWidth, Z1), Out(P, K.A + K.B, RingWidth, Z1), Out(P, K.B, RingWidth, Z1), Up, C, 0.0005f);
	}
	// Second ring to the horizon: trapezoids between the two expanded rectangles.
	const FBox2D R1 = Expand(TerrainBounds, RingWidth);
	const FBox2D R2 = Expand(TerrainBounds, HorizonWidth);
	B.AddFlatQuad(FVector(R1.Min.X, R1.Min.Y, Z1), FVector(R1.Max.X, R1.Min.Y, Z1), FVector(R2.Max.X, R2.Min.Y, Z2), FVector(R2.Min.X, R2.Min.Y, Z2), Up, C, 0.00005f);
	B.AddFlatQuad(FVector(R1.Max.X, R1.Min.Y, Z1), FVector(R1.Max.X, R1.Max.Y, Z1), FVector(R2.Max.X, R2.Max.Y, Z2), FVector(R2.Max.X, R2.Min.Y, Z2), Up, C, 0.00005f);
	B.AddFlatQuad(FVector(R1.Max.X, R1.Max.Y, Z1), FVector(R1.Min.X, R1.Max.Y, Z1), FVector(R2.Min.X, R2.Max.Y, Z2), FVector(R2.Max.X, R2.Max.Y, Z2), Up, C, 0.00005f);
	B.AddFlatQuad(FVector(R1.Min.X, R1.Max.Y, Z1), FVector(R1.Min.X, R1.Min.Y, Z1), FVector(R2.Min.X, R2.Min.Y, Z2), FVector(R2.Min.X, R2.Max.Y, Z2), Up, C, 0.00005f);

	if (UProceduralMeshComponent* M = NewMesh(TEXT("GroundRing"), false))
	{
		M->SetCastShadow(false);
		B.Commit(M, 0, false, GroundMat);
	}
}

void AApexScenery::BuildWater()
{
	using namespace ApexSceneryTuning;
	if (Layout->WaterRects.Num() == 0 || Layout->WaterZ <= Layout->SeabedZ + 1.f)
	{
		return;
	}
	const FBox2D Outer = Expand(TerrainBounds, RingWidth);
	// In tiles, so that the water behind the houses is occlusion culled: the mirror picture is only drawn while a tile is on screen.
	constexpr float Tile = 40000.f;
	auto AddTile = [&](const FBox2D& R)
	{
		FApexMeshBuilder B;
		const float Z = Layout->WaterZ;
		B.AddFlatQuad(FVector(R.Min.X, R.Min.Y, Z), FVector(R.Max.X, R.Min.Y, Z), FVector(R.Max.X, R.Max.Y, Z), FVector(R.Min.X, R.Max.Y, Z),
			FVector::UpVector, FLinearColor::White, 0.0002f);
		if (UProceduralMeshComponent* M = NewMesh(TEXT("Water"), false))
		{
			M->SetCastShadow(false);
			B.Commit(M, 0, false, WaterMat);
		}
	};
	for (const FBox2D& R0 : Layout->WaterRects)
	{
		// Water that reaches the terrain edge carries on over the ground ring.
		FBox2D R = R0;
		if (R.Min.X <= TerrainBounds.Min.X + 1.0) { R.Min.X = Outer.Min.X; }
		if (R.Max.X >= TerrainBounds.Max.X - 1.0) { R.Max.X = Outer.Max.X; }
		if (R.Min.Y <= TerrainBounds.Min.Y + 1.0) { R.Min.Y = Outer.Min.Y; }
		if (R.Max.Y >= TerrainBounds.Max.Y - 1.0) { R.Max.Y = Outer.Max.Y; }
		R.Min.X = FMath::Max(R.Min.X, Outer.Min.X);
		R.Min.Y = FMath::Max(R.Min.Y, Outer.Min.Y);
		R.Max.X = FMath::Min(R.Max.X, Outer.Max.X);
		R.Max.Y = FMath::Min(R.Max.Y, Outer.Max.Y);
		if (R.Min.X >= R.Max.X || R.Min.Y >= R.Max.Y)
		{
			continue;
		}
		// Tiles near the track, one strip each for what lies further out.
		TArray<double> Xs = { R.Min.X };
		TArray<double> Ys = { R.Min.Y };
		auto Cut = [Tile](TArray<double>& Out, double From, double To, double InFrom, double InTo)
		{
			const double A = FMath::Clamp(InFrom, From, To);
			const double Z1 = FMath::Clamp(InTo, From, To);
			if (A > From + 1.0) { Out.Add(A); }
			const int32 N = FMath::Max(1, FMath::RoundToInt((Z1 - A) / Tile));
			for (int32 I = 1; I <= N && Z1 > A + 1.0; ++I) { Out.Add(A + (Z1 - A) * I / N); }
			if (To > Out.Last() + 1.0) { Out.Add(To); }
		};
		Cut(Xs, R.Min.X, R.Max.X, R0.Min.X, R0.Max.X);
		Cut(Ys, R.Min.Y, R.Max.Y, R0.Min.Y, R0.Max.Y);
		for (int32 I = 0; I + 1 < Xs.Num(); ++I)
		{
			for (int32 K = 0; K + 1 < Ys.Num(); ++K)
			{
				AddTile(FBox2D(FVector2D(Xs[I], Ys[K]), FVector2D(Xs[I + 1], Ys[K + 1])));
			}
		}
	}

	// Quay walls: 10 m concrete blocks on the land side of every water edge (they hide the seabed ramp).
	// Skipped where a road crosses or where the other side is water too.
	const float TopZ = Layout->GroundZ + 40.f;
	const float BotZ = Layout->SeabedZ - 100.f;
	const FVector Up = FVector::UpVector;
	for (const FBox2D& R : Layout->WaterRects)
	{
		const FVector2D Corner[4] = { FVector2D(R.Min.X, R.Min.Y), FVector2D(R.Max.X, R.Min.Y), FVector2D(R.Max.X, R.Max.Y), FVector2D(R.Min.X, R.Max.Y) };
		const FVector2D Normal[4] = { FVector2D(0.f, -1.f), FVector2D(1.f, 0.f), FVector2D(0.f, 1.f), FVector2D(-1.f, 0.f) };
		for (int32 E = 0; E < 4; ++E)
		{
			const FVector2D A = Corner[E];
			const FVector2D Bc = Corner[(E + 1) % 4];
			const float Len = (float)FVector2D::Distance(A, Bc);
			if (Len < 100.f)
			{
				continue;
			}
			const FVector2D Along = (Bc - A) / Len;
			const int32 Count = FMath::Max(1, FMath::CeilToInt(Len / 2000.f));
			const float SegLen = Len / (float)Count;
			for (int32 S = 0; S < Count; ++S)
			{
				const FVector2D M = A + Along * (SegLen * (S + 0.5f));
				const FVector2D Land = M + Normal[E] * (QuayWidth * 0.5f);
				if (!TerrainBounds.IsInside(Land) || InWater(Land, -10.f) || RoadClearance(Land, 3000.f) < 600.f)
				{
					continue;
				}
				// In two at the waterline: the mirror shows the wall above it and must see past the foot below.
				AddBox(ConcreteMat, To3(Land, (TopZ + Layout->WaterZ) * 0.5f), To3(Along), Up, FVector(SegLen + 2.f, QuayWidth, TopZ - Layout->WaterZ), true);
				AddBox(QuayFootMat, To3(Land, (Layout->WaterZ + BotZ) * 0.5f), To3(Along), Up, FVector(SegLen + 2.f, QuayWidth, Layout->WaterZ - BotZ), true);
				FApexSceneryQuaySpot Q;
				Q.P = M;
				Q.LandNormal = Normal[E];
				Q.Along = Along;
				QuaySpots.Add(Q);
			}
		}
	}
}

void AApexScenery::BuildWaterMirror()
{
	using namespace ApexSceneryTuning;
	TArray<UPrimitiveComponent*> Tiles;
	TArray<UPrimitiveComponent*> Submerged;
	for (UActorComponent* A : Generated)
	{
		UPrimitiveComponent* C = Cast<UPrimitiveComponent>(A);
		if (!C)
		{
			continue;
		}
		const FString Name = C->GetName();
		if (Name.StartsWith(TEXT("Water")))
		{
			Tiles.Add(C);
		}
		else if (Name.StartsWith(TEXT("Terrain")) || Name.StartsWith(TEXT("GroundRing")) || (QuayFootMat && C->GetMaterial(0) == QuayFootMat))
		{
			Submerged.Add(C);   // the ground is one-sided, but nothing of it can show in the mirror: do not draw it
		}
	}
	UWorld* World = GetWorld();
	if (!World || Tiles.Num() == 0 || !WaterMat || WaterMat->IsA<UMaterialInstanceDynamic>())   // the plain paint used without M_Apex_Water
	{
		return;
	}
	// The cube map is taken 9 m over the open water beside the stretch of road that runs over it.
	FVector2D Over = FVector2D::ZeroVector;
	int32 Num = 0;
	for (const FApexSceneryRoadPoint& P : RoadPoints)
	{
		if (InWater(P.P, 0.f))
		{
			Over += P.P;
			++Num;
		}
	}
	FVector2D Spot = Num > 0 ? Over / Num : Layout->WaterRects[0].GetCenter();
	FVector2D Nearest = Layout->WaterRects[0].GetCenter();
	for (const FBox2D& R : Layout->WaterRects)
	{
		if (FVector2D::DistSquared(R.GetCenter(), Spot) < FVector2D::DistSquared(Nearest, Spot)) { Nearest = R.GetCenter(); }
	}
	for (int32 I = 0; I < 12 && (RoadClearance(Spot, 14000.f) < 12000.f || !InWater(Spot, -4000.f)); ++I)
	{
		Spot = FMath::Lerp(Spot, Nearest, 0.2);
	}
	FActorSpawnParameters Params;
	Params.Owner = this;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	if (AApexWaterReflection* Actor = World->SpawnActor<AApexWaterReflection>(AApexWaterReflection::StaticClass(), FTransform::Identity, Params))
	{
		WaterMirror = Actor;
		Actor->Init(Tiles, Submerged, WaterMat, Layout->WaterZ, To3(Spot, Layout->WaterZ + 900.f), Layout->WaterRects);
	}
}

// =================================================================================================== placement queries

float AApexScenery::RoadClearance(const FVector2D& XY, float SearchRadius) const
{
	return RoadClearanceNearest(XY, SearchRadius, nullptr);
}

float AApexScenery::RoadClearanceNearest(const FVector2D& XY, float SearchRadius, int32* OutNearest) const
{
	float Best = SearchRadius;
	int32 BestIdx = INDEX_NONE;
	const FApexSceneryRoadPoint* Base = RoadPoints.GetData();
	ForEachRoadPoint(XY, SearchRadius + MaxEdge, [&](const FApexSceneryRoadPoint& P, float D2)
	{
		const float C = FMath::Sqrt(D2) - P.HalfWidth - WallThickness;
		if (C < Best)
		{
			Best = C;
			BestIdx = (int32)(&P - Base);
		}
	});
	if (OutNearest)
	{
		*OutNearest = BestIdx;
	}
	return Best;
}

bool AApexScenery::FootprintClear(const FVector2D& C, const FVector2D& AxisX, float HalfX, float HalfY, float Margin) const
{
	const FVector2D AX = AxisX.GetSafeNormal();
	const FVector2D AY(-AX.Y, AX.X);
	// Centre, corners and edge midpoints: a road (>= 12 m wide) cannot slip between them unnoticed.
	for (int32 I = -1; I <= 1; ++I)
	{
		for (int32 J = -1; J <= 1; ++J)
		{
			const FVector2D P = C + AX * (HalfX * I) + AY * (HalfY * J);
			if (RoadClearance(P, Margin + 2000.f) < Margin)
			{
				return false;
			}
		}
	}
	return true;
}

bool AApexScenery::NearTrackFeature(const AApexTrack* Track, int32 Road, float Distance, float Margin) const
{
	using namespace ApexSceneryTuning;
	const FApexTrackRoad& R = Track->GetRoad(Road);
	const float Lap = R.bClosed ? R.Length : 0.f;
	for (const FApexTrackFeature& F : Track->GetFeatures())
	{
		if (F.Road != Road)
		{
			continue;
		}
		float A = 0.f, B = 0.f;
		switch (F.Type)
		{
		case EApexTrackFeatureType::Kicker:
		case EApexTrackFeatureType::BarrelRoll:
			A = F.Distance - F.Length;
			B = F.Distance + 4000.f + F.ObstacleLength;
			break;
		case EApexTrackFeatureType::BigJump:
			A = F.Distance - F.Length;
			B = F.Distance + F.Gap + F.LandingLength;
			break;
		case EApexTrackFeatureType::Landing:
			A = F.Distance - F.Length;
			B = F.Distance + F.Length;
			break;
		case EApexTrackFeatureType::Obstacle:
			A = F.Distance - F.ObstacleLength * 0.5f - F.Length;
			B = F.Distance + F.ObstacleLength * 0.5f + F.Length;
			break;
		default:
			continue;
		}
		if (InLoopRange(Distance, A - Margin, B + Margin, Lap))
		{
			return true;
		}
	}
	return false;
}

bool AApexScenery::TryOccupy(const FVector2D& Center, float Radius)
{
	using namespace ApexSceneryTuning;
	const int32 X0 = FMath::FloorToInt((float)(Center.X - Radius) / OccupancyCell);
	const int32 X1 = FMath::FloorToInt((float)(Center.X + Radius) / OccupancyCell);
	const int32 Y0 = FMath::FloorToInt((float)(Center.Y - Radius) / OccupancyCell);
	const int32 Y1 = FMath::FloorToInt((float)(Center.Y + Radius) / OccupancyCell);
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			if (Occupied.Contains(FIntPoint(X, Y)))
			{
				return false;
			}
		}
	}
	for (int32 Y = Y0; Y <= Y1; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			Occupied.Add(FIntPoint(X, Y));
		}
	}
	return true;
}

bool AApexScenery::IsOccupied(const FVector2D& Center) const
{
	using namespace ApexSceneryTuning;
	return Occupied.Contains(FIntPoint(FMath::FloorToInt((float)Center.X / OccupancyCell), FMath::FloorToInt((float)Center.Y / OccupancyCell)));
}

// =================================================================================================== instancing

UProceduralMeshComponent* AApexScenery::NewMesh(const TCHAR* BaseName, bool bCollision)
{
	UProceduralMeshComponent* M = NewObject<UProceduralMeshComponent>(this, MakeUniqueObjectName(this, UProceduralMeshComponent::StaticClass(), FName(BaseName)));
	if (!M)
	{
		return nullptr;
	}
	M->bUseAsyncCooking = false;              // the ground must be solid before cars spawn
	M->bUseComplexAsSimpleCollision = true;
	M->SetMobility(EComponentMobility::Static);
	M->SetupAttachment(Root);
	M->SetCanEverAffectNavigation(false);
	if (bCollision)
	{
		M->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		M->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);   // the chase camera never snags on embankments
	}
	else
	{
		M->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	M->SetGenerateOverlapEvents(false);
	M->RegisterComponent();
	AddInstanceComponent(M);
	Generated.Add(M);
	return M;
}

UInstancedStaticMeshComponent* AApexScenery::GetISM(UStaticMesh* Mesh, UMaterialInterface* Material, bool bCollision, bool bShadow, float CullDistance)
{
	const FString Key = FString::Printf(TEXT("%p|%p|%d|%d|%d"), Mesh, Material, bCollision ? 1 : 0, bShadow ? 1 : 0, FMath::RoundToInt(CullDistance));
	if (UInstancedStaticMeshComponent** Found = ISMCache.Find(Key))
	{
		return *Found;
	}
	UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(this, MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), FName(TEXT("SceneryISM"))));
	if (!C)
	{
		return nullptr;
	}
	C->SetStaticMesh(Mesh);
	if (Material)
	{
		C->SetMaterial(0, Material);
	}
	C->SetMobility(EComponentMobility::Static);
	C->SetCanEverAffectNavigation(false);
	C->SetCastShadow(bShadow);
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
	if (CullDistance > 0.f)
	{
		C->SetCullDistances(0, FMath::RoundToInt(CullDistance));   // UE-API-CHECK: UInstancedStaticMeshComponent::SetCullDistances(int32, int32)
	}
	C->SetupAttachment(Root);
	C->RegisterComponent();
	AddInstanceComponent(C);
	Generated.Add(C);
	ISMCache.Add(Key, C);
	return C;
}

void AApexScenery::AddMesh(UStaticMesh* Mesh, UMaterialInterface* Material, const FTransform& Xform, bool bCollision, bool bShadow, float CullDistance)
{
	if (!Mesh)
	{
		return;
	}
	if (UInstancedStaticMeshComponent* C = GetISM(Mesh, Material, bCollision, bShadow, CullDistance))
	{
		Pending.FindOrAdd(C).Add(Xform);
	}
}

void AApexScenery::AddBox(UMaterialInterface* Material, const FVector& Center, const FVector& AxisX, const FVector& AxisZ, const FVector& SizeCm, bool bCollision, bool bShadow, float CullDistance)
{
	// BasicShapes cube: 100 cm, centred.
	const FTransform X(FRotationMatrix::MakeFromXZ(AxisX, AxisZ).ToQuat(), Center, SizeCm / 100.f);
	AddMesh(CubeMesh, Material, X, bCollision, bShadow, CullDistance);
}

void AApexScenery::AddBeam(UMaterialInterface* Material, const FVector& A, const FVector& B, float Thickness, bool bCollision, bool bShadow)
{
	const FVector D = B - A;
	const float Len = (float)D.Size();
	if (Len < 1.f)
	{
		return;
	}
	const FVector X = D / Len;
	const FVector Z = FMath::Abs(X.Z) > 0.95f ? FVector::RightVector : FVector::UpVector;
	AddBox(Material, (A + B) * 0.5f, X, Z, FVector(Len, Thickness, Thickness), bCollision, bShadow);
}

void AApexScenery::AddCylinder(UMaterialInterface* Material, const FVector& Center, const FVector& Axis, float Diameter, float Length, bool bCollision, bool bShadow, float CullDistance)
{
	// BasicShapes cylinder: 100 cm diameter, 100 cm tall along Z, centred.
	const FTransform X(FRotationMatrix::MakeFromZ(Axis).ToQuat(), Center, FVector(Diameter / 100.f, Diameter / 100.f, Length / 100.f));
	AddMesh(CylinderMesh, Material, X, bCollision, bShadow, CullDistance);
}

void AApexScenery::FlushInstances()
{
	for (TPair<UInstancedStaticMeshComponent*, TArray<FTransform>>& It : Pending)
	{
		if (It.Key && It.Value.Num() > 0)
		{
			// UE-API-CHECK: AddInstances(Transforms, bShouldReturnIndices, bWorldSpace[, bUpdateNavigation]) in 5.8.
			It.Key->AddInstances(It.Value, false, true);
		}
	}
	Pending.Reset();
}

// =================================================================================================== props

void AApexScenery::AddGlyph(const FVector& Center, const FVector& Normal, float Size, int32 Type, int32 ColorIndex, bool bBacking)
{
	// Abstract neon marks built from glowing strokes. Deliberately no letters, numbers or logos.
	if (GlowMats.Num() == 0)
	{
		return;
	}
	const FVector N = Normal.GetSafeNormal();
	FVector U = FVector::CrossProduct(FVector::UpVector, N);
	if (!U.Normalize())
	{
		U = FVector::RightVector;
	}
	const FVector V = FVector::CrossProduct(N, U).GetSafeNormal();
	UMaterialInterface* Mat = GlowMats[FMath::Abs(ColorIndex) % FMath::Min(3, GlowMats.Num())];
	const float T = FMath::Max(Size * 0.06f, 18.f);
	const float Depth = 24.f;
	const FVector Face = Center + N * (Depth * 0.5f + 2.f);
	auto Stroke = [&](float AX, float AY, float BX, float BY)
	{
		const FVector PA = Face + (U * AX + V * AY) * Size;
		const FVector PB = Face + (U * BX + V * BY) * Size;
		const FVector D = PB - PA;
		const float Len = (float)D.Size();
		if (Len < 1.f)
		{
			return;
		}
		AddBox(Mat, (PA + PB) * 0.5f, D / Len, N, FVector(Len + T, T, Depth), false, false);
	};
	auto Poly = [&](const FVector2D* Pts, int32 Num, bool bClosed)
	{
		for (int32 i = 0; i + 1 < Num; ++i)
		{
			Stroke((float)Pts[i].X, (float)Pts[i].Y, (float)Pts[i + 1].X, (float)Pts[i + 1].Y);
		}
		if (bClosed && Num > 2)
		{
			Stroke((float)Pts[Num - 1].X, (float)Pts[Num - 1].Y, (float)Pts[0].X, (float)Pts[0].Y);
		}
	};

	switch (Type & 7)
	{
	case 0: // ring
	{
		FVector2D Pts[8];
		for (int32 K = 0; K < 8; ++K)
		{
			const float A = (K + 0.5f) * UE_PI / 4.f;
			Pts[K] = FVector2D(FMath::Cos(A) * 0.42f, FMath::Sin(A) * 0.42f);
		}
		Poly(Pts, 8, true);
		break;
	}
	case 1: // triangle with a bar
	{
		const FVector2D Pts[3] = { FVector2D(0.f, 0.42f), FVector2D(0.4f, -0.3f), FVector2D(-0.4f, -0.3f) };
		Poly(Pts, 3, true);
		Stroke(-0.16f, -0.05f, 0.16f, -0.05f);
		break;
	}
	case 2: // double chevron
		for (int32 K = 0; K < 2; ++K)
		{
			const float O = K == 0 ? -0.18f : 0.18f;
			Stroke(O - 0.15f, 0.3f, O + 0.15f, 0.f);
			Stroke(O + 0.15f, 0.f, O - 0.15f, -0.3f);
		}
		break;
	case 3: // diamond with a core
	{
		const FVector2D Pts[4] = { FVector2D(0.f, 0.45f), FVector2D(0.45f, 0.f), FVector2D(0.f, -0.45f), FVector2D(-0.45f, 0.f) };
		Poly(Pts, 4, true);
		Stroke(-0.06f, 0.f, 0.06f, 0.f);
		break;
	}
	case 4: // square around a diamond
	{
		const FVector2D Outer[4] = { FVector2D(-0.42f, -0.42f), FVector2D(0.42f, -0.42f), FVector2D(0.42f, 0.42f), FVector2D(-0.42f, 0.42f) };
		const FVector2D Inner[4] = { FVector2D(0.f, 0.24f), FVector2D(0.24f, 0.f), FVector2D(0.f, -0.24f), FVector2D(-0.24f, 0.f) };
		Poly(Outer, 4, true);
		Poly(Inner, 4, true);
		break;
	}
	case 5: // bolt
	{
		const FVector2D Pts[4] = { FVector2D(0.15f, 0.45f), FVector2D(-0.2f, 0.02f), FVector2D(0.2f, -0.02f), FVector2D(-0.15f, -0.45f) };
		Poly(Pts, 4, false);
		break;
	}
	case 6: // three bars
		Stroke(-0.25f, -0.42f, -0.25f, 0.08f);
		Stroke(0.f, -0.42f, 0.f, 0.43f);
		Stroke(0.25f, -0.42f, 0.25f, -0.07f);
		break;
	default: // two waves
		for (int32 Row = 0; Row < 2; ++Row)
		{
			FVector2D Pts[7];
			for (int32 K = 0; K < 7; ++K)
			{
				const float X = -0.45f + 0.15f * K;
				Pts[K] = FVector2D(X, 0.12f * FMath::Sin(X * 2.f * UE_PI) + (Row == 0 ? 0.15f : -0.15f));
			}
			Poly(Pts, 7, false);
		}
		break;
	}

	if (bBacking && DarkMat)
	{
		AddBox(DarkMat, Center - N * 15.f, U, N, FVector(Size * 1.15f, Size * 1.15f, 30.f), false, true);
	}
}

void AApexScenery::AddBuilding(const FVector2D& C, float YawDeg, float SX, float SY, float H, bool bFrontRow, const FVector2D& Facing, bool bFar)
{
	using namespace ApexSceneryTuning;
	if (BuildingMats.Num() == 0 || WindowMats.Num() < 2 || GlowMats.Num() < 3)
	{
		return;
	}
	const float Yaw = FMath::DegreesToRadians(YawDeg);
	const FVector2D AX(FMath::Cos(Yaw), FMath::Sin(Yaw));
	const FVector2D AY(-AX.Y, AX.X);
	const FVector XAxis = To3(AX);
	const FVector Up = FVector::UpVector;

	float GZ;
	if (bFar)
	{
		GZ = Layout->GroundZ - 300.f;
	}
	else
	{
		// Stand on the lowest corner so no corner floats on a slope.
		GZ = GetGroundHeight(C);
		for (int32 I = -1; I <= 1; I += 2)
		{
			for (int32 J = -1; J <= 1; J += 2)
			{
				GZ = FMath::Min(GZ, GetGroundHeight(C + AX * (SX * 0.5f * I) + AY * (SY * 0.5f * J)));
			}
		}
		GZ -= 150.f;
	}

	UMaterialInterface* Body = BuildingMats[Rng.RandRange(0, BuildingMats.Num() - 1)];
	const bool bShadow = !bFar;
	const bool bTiered = H > 9000.f && Rng.FRand() < 0.6f;
	const int32 Style = Rng.RandRange(0, 9);   // 0-4 warm windows, 5-7 cool windows, 8-9 neon bands
	const int32 Accent = Rng.RandRange(0, 2);
	UMaterialInterface* BandMat = Style <= 4 ? WindowMats[0] : (Style <= 7 ? WindowMats[1] : GlowMats[Accent]);
	const int32 Every = bFar ? 4 : (Style >= 8 ? 6 : Rng.RandRange(2, 3));
	const float BandH = Style >= 8 ? 45.f : 110.f;
	const int32 MaxBands = bFar ? 8 : 14;
	const bool bCorners = !bFar && (Style >= 8 || Rng.FRand() < 0.15f);

	float Z0 = GZ;
	float TierSX = SX, TierSY = SY;
	float LastSX = SX, LastSY = SY;
	const int32 Tiers = bTiered ? 2 : 1;
	for (int32 T = 0; T < Tiers; ++T)
	{
		const float TierH = (T == 0 ? (bTiered ? H * 0.58f : H) + 150.f : H * 0.42f);
		AddBox(Body, FVector(C.X, C.Y, Z0 + TierH * 0.5f), XAxis, Up, FVector(TierSX, TierSY, TierH), bFrontRow && T == 0 && !bFar, bShadow);

		// Window bands wrap the tier (a box 8 cm proud of each face), spread evenly up the facade.
		const int32 Floors = FMath::FloorToInt((TierH - 500.f) / FloorHeight);
		const int32 NumBands = FMath::Min(Floors / Every, MaxBands);
		if (NumBands > 0)
		{
			const float Pitch = (TierH - 500.f) / (float)NumBands;
			for (int32 B = 0; B < NumBands; ++B)
			{
				const float Z = Z0 + 400.f + Pitch * (B + 0.5f);
				AddBox(BandMat, FVector(C.X, C.Y, Z), XAxis, Up, FVector(TierSX + 16.f, TierSY + 16.f, BandH), false, false);
			}
		}
		if (bCorners)
		{
			for (int32 I = -1; I <= 1; I += 2)
			{
				for (int32 J = -1; J <= 1; J += 2)
				{
					const FVector2D P = C + AX * (I * (TierSX * 0.5f + 4.f)) + AY * (J * (TierSY * 0.5f + 4.f));
					AddBox(GlowMats[Accent], To3(P, Z0 + TierH * 0.5f), XAxis, Up, FVector(26.f, 26.f, TierH), false, false);
				}
			}
		}
		Z0 += TierH;
		LastSX = TierSX;
		LastSY = TierSY;
		TierSX *= Rng.FRandRange(0.6f, 0.8f);
		TierSY *= Rng.FRandRange(0.6f, 0.8f);
	}

	const float TopZ = Z0;
	if (!bFar && Rng.FRand() < 0.35f)
	{
		AddBox(GlowMats[(Accent + 1) % 3], FVector(C.X, C.Y, TopZ - 60.f), XAxis, Up, FVector(LastSX + 30.f, LastSY + 30.f, 40.f), false, false);
	}
	if (H > 15000.f && !bFar && Rng.FRand() < 0.5f)
	{
		AddCylinder(DarkMat, FVector(C.X, C.Y, TopZ + 1200.f), Up, 60.f, 2400.f, false, true);
		AddMesh(SphereMesh, BeaconMat, FTransform(FQuat::Identity, FVector(C.X, C.Y, TopZ + 2450.f), FVector(1.2f)), false, false);
	}
	else if (H > 7000.f)
	{
		AddMesh(SphereMesh, BeaconMat, FTransform(FQuat::Identity, FVector(C.X, C.Y, TopZ + 120.f), FVector(1.6f)), false, false);
	}
	else if (!bFar)
	{
		AddBox(DarkMat, To3(C + AX * (LastSX * 0.15f), TopZ + 150.f), XAxis, Up, FVector(LastSX * 0.3f, LastSY * 0.3f, 300.f), false, true);
	}

	// A neon glyph on the facade that faces the road.
	if (bFrontRow && !Facing.IsNearlyZero() && Rng.FRand() < 0.6f)
	{
		const float DX = (float)FVector2D::DotProduct(Facing, AX);
		const float DY = (float)FVector2D::DotProduct(Facing, AY);
		FVector2D N2;
		float HalfN, FaceW;
		if (FMath::Abs(DX) >= FMath::Abs(DY))
		{
			N2 = AX * FMath::Sign(DX);
			HalfN = SX * 0.5f;
			FaceW = SY;
		}
		else
		{
			N2 = AY * FMath::Sign(DY);
			HalfN = SY * 0.5f;
			FaceW = SX;
		}
		const float FirstTierH = bTiered ? H * 0.58f : H;
		const float Size = FMath::Min3(FaceW * 0.7f, 1500.f, FirstTierH * 0.45f);
		if (Size > 400.f)
		{
			const float Lo = 900.f + Size * 0.5f;
			const float Hi = FMath::Max(Lo, FirstTierH - Size * 0.6f);
			const float Zc = GZ + FMath::Clamp(FirstTierH * 0.55f, Lo, Hi);
			AddGlyph(To3(C + N2 * (HalfN + 40.f), Zc), To3(N2), Size, Rng.RandRange(0, 7), Rng.RandRange(0, 2), true);
		}
	}
}

void AApexScenery::AddCrane(const FVector& Base, const FVector& Along, const FVector& BoomDir, float Span, float Height)
{
	// Ship-to-shore crane: a portal on four legs straddling the quay edge, a boom reaching out over the water,
	// an A-frame with stays, red aircraft beacons and a neon strip under the boom.
	const FVector Up = FVector::UpVector;
	const float HalfW = 700.f;
	const float TopZ = (float)Base.Z + Height;
	for (int32 A = -1; A <= 1; A += 2)
	{
		for (int32 B = -1; B <= 1; B += 2)
		{
			const FVector P = Base + Along * (A * HalfW) + BoomDir * (B * Span * 0.5f);
			const float GZ = GetGroundHeight(FVector2D(P.X, P.Y)) - 100.f;
			AddBox(CraneMat, FVector(P.X, P.Y, (GZ + TopZ) * 0.5f), Along, Up, FVector(150.f, 150.f, TopZ - GZ), true);
		}
		// Portal beams along the boom direction, plus a mid-height brace.
		const FVector S0 = Base + Along * (A * HalfW) - BoomDir * (Span * 0.5f);
		const FVector S1 = Base + Along * (A * HalfW) + BoomDir * (Span * 0.5f);
		AddBeam(CraneMat, FVector(S0.X, S0.Y, TopZ), FVector(S1.X, S1.Y, TopZ), 200.f);
		AddBeam(CraneMat, FVector(S0.X, S0.Y, TopZ * 0.5f + Base.Z * 0.5f), FVector(S1.X, S1.Y, TopZ * 0.5f + Base.Z * 0.5f), 110.f);
	}
	for (int32 B = -1; B <= 1; B += 2)
	{
		const FVector M = Base + BoomDir * (B * Span * 0.5f);
		AddBeam(CraneMat, FVector(M.X, M.Y, TopZ) - Along * HalfW, FVector(M.X, M.Y, TopZ) + Along * HalfW, 160.f);
	}
	// Boom.
	const float BoomZ = TopZ + 350.f;
	const FVector Back = FVector(Base.X, Base.Y, BoomZ) - BoomDir * 2400.f;
	const FVector Tip = FVector(Base.X, Base.Y, BoomZ) + BoomDir * (Span * 0.5f + 4800.f);
	AddBeam(CraneMat, Back, Tip, 260.f);
	if (GlowMats.Num() > 0)
	{
		AddBox(GlowMats[0], (Back + Tip) * 0.5f - Up * 140.f, BoomDir, Up, FVector((float)FVector::Dist(Back, Tip) * 0.9f, 60.f, 14.f), false, false);
	}
	// Counterweight house at the back.
	AddBox(CraneMat, Back + BoomDir * 300.f + Up * 250.f, BoomDir, Up, FVector(700.f, 900.f, 450.f));
	// A-frame and stays.
	const FVector Apex = FVector(Base.X, Base.Y, TopZ + 1900.f);
	for (int32 A = -1; A <= 1; A += 2)
	{
		AddBeam(CraneMat, FVector(Base.X, Base.Y, TopZ) + Along * (A * HalfW), Apex, 120.f);
	}
	AddBeam(GlowMats.Num() > 3 ? GlowMats[3].Get() : DarkMat.Get(), Apex, Tip, 18.f, false, false);
	AddBeam(GlowMats.Num() > 3 ? GlowMats[3].Get() : DarkMat.Get(), Apex, Back, 18.f, false, false);
	AddMesh(SphereMesh, BeaconMat, FTransform(FQuat::Identity, Apex + Up * 80.f, FVector(1.4f)), false, false);
	AddMesh(SphereMesh, BeaconMat, FTransform(FQuat::Identity, Tip + Up * 160.f, FVector(1.2f)), false, false);
}

void AApexScenery::AddContainerYard(const FVector2D& C, const FVector2D& AlongIn, int32 Rows, int32 Cols)
{
	using namespace ApexSceneryTuning;
	if (ContainerMats.Num() == 0)
	{
		return;
	}
	const FVector2D Along = AlongIn.GetSafeNormal();
	const FVector2D Across(-Along.Y, Along.X);
	const FVector Up = FVector::UpVector;
	const float L = 1220.f, W = 244.f, Hc = 259.f;   // 40 ft boxes
	const float PitchX = 1350.f, PitchY = 290.f;
	for (int32 R = 0; R < Rows; ++R)
	{
		for (int32 Cc = 0; Cc < Cols; ++Cc)
		{
			const float OX = (Cc - (Cols - 1) * 0.5f) * PitchX;
			float OY = (R - (Rows - 1) * 0.5f) * PitchY;
			if (Rows >= 2)
			{
				OY += (R * 2 >= Rows) ? 300.f : -300.f;   // straddle-carrier aisle
			}
			const FVector2D P = C + Along * OX + Across * OY;
			const float GZ = GetGroundHeight(P);
			const int32 Levels = Rng.RandRange(1, 4);
			for (int32 Lv = 0; Lv < Levels; ++Lv)
			{
				const FVector2D J = P + Along * Rng.FRandRange(-40.f, 40.f);
				AddBox(ContainerMats[Rng.RandRange(0, ContainerMats.Num() - 1)], To3(J, GZ + Hc * 0.5f + Lv * Hc - 10.f), To3(Along), Up,
					FVector(L, W, Hc - 4.f), false, true, 90000.f);
			}
		}
	}
	// Flood mast at one corner of the yard.
	const FVector2D M2 = C + Along * (Cols * PitchX * 0.5f + 400.f) + Across * (Rows * PitchY * 0.5f + 400.f);
	if (RoadClearance(M2, 2000.f) > 500.f)
	{
		const float GZ = GetGroundHeight(M2);
		AddCylinder(DarkMat, To3(M2, GZ + 1300.f), Up, 50.f, 2600.f, false, true);
		AddBox(LampMat, To3(M2, GZ + 2600.f), To3(Along), Up, FVector(320.f, 90.f, 60.f), false, false);
	}
}

// Solar Canyon sandstone (world pass): eroded mesas, buttes and cliff walls built from jittered, yawed engine cubes.
// A mass is a slope-forming base, cliff strata with thin hard ledges, an optional set-back bench and a dark caprock.
// Lobes (offset, yawed sub-blocks) break the plan outline and end at different heights, so the silhouette steps.
namespace ApexCanyonRock
{
	// Indices into AApexScenery::RockMats. 0..2 are the shared kit rocks; BuildCanyon appends the strata palette.
	enum EStrataMat : int32 { Rust = 0, Dark = 1, Sandy = 2, Buff = 3, DeepRed = 4, Shale = 5, Orange = 6, Varnish = 7, Talus = 8, NumStrataMats = 9 };

	struct FMassSpec
	{
		FVector2D Center = FVector2D::ZeroVector;
		float YawRad = 0.f;          // local X; local Y = X rotated +90 deg
		float HalfX = 1000.f;        // core footprint half extents
		float HalfY = 1000.f;
		float GroundZ = 0.f;         // where scree mounds sit
		float BaseZ = 0.f;           // bottom of the mass (buried a little)
		float Height = 1000.f;       // BaseZ .. top of the caprock
		bool bButte = false;
		bool bFar = false;           // fewer layers, no scree or pinnacles
		bool bCollision = false;     // core of the two lowest layers
		bool bCollideAllLayers = false;  // ... or the core of every layer (cliffs beside a road)
		bool bPinnacles = true;
		float KeepOutNegY = -1.f;    // > 0: no piece reaches below local Y = -KeepOutNegY (a cliff keeps its road face)
	};

	/** Shape 0 = cube, 1 = sphere (both BasicShapes, 100 cm, centred). */
	using FEmit = TFunctionRef<void(int32 Shape, int32 Mat, const FTransform& Xform, bool bCollision)>;

	/** Soft strata colour from world height, so bands line up from one mesa to the next like real bedding. */
	inline int32 SoftMatAt(float Z)
	{
		static const int32 Cycle[8] = { Rust, Orange, DeepRed, Buff, Rust, Sandy, Orange, DeepRed };
		const int32 Band = FMath::FloorToInt((Z + 100000.f) / 2300.f);
		return Cycle[((Band % 8) + 8) % 8];
	}

	inline int32 HardMatAt(float Z)
	{
		return (FMath::FloorToInt((Z + 100000.f) / 3100.f) & 1) ? Buff : Shale;
	}

	struct FLobe
	{
		FVector2D Off;
		FVector2D Half;
		float YawDeg;
		float TopFr;    // fraction of the cliff section this lobe reaches
	};

	struct FLayer
	{
		float Z0;
		float H;
		float Width;
		int32 Mat;
		bool bCliff;    // lobes can end here (soft or hard cliff strata)
	};

	void BuildMass(FRandomStream& Rng, const FMassSpec& S, FEmit Emit)
	{
		const FVector2D AX(FMath::Cos(S.YawRad), FMath::Sin(S.YawRad));
		const FVector2D AY(-AX.Y, AX.X);
		const float BaseYawDeg = FMath::RadiansToDegrees(S.YawRad);
		const float H = FMath::Max(S.Height, 600.f);

		// ---- lobes (index 0 = the core, always full height)
		TArray<FLobe, TInlineAllocator<6>> Lobes;
		Lobes.Add({ FVector2D::ZeroVector, FVector2D(S.HalfX, S.HalfY), 0.f, 1.f });
		if (!S.bButte)
		{
			// A slightly smaller twin of the core, yawed 25-45 deg: cuts the corners so no layer reads as a plain rectangle.
			const float Sign = Rng.FRand() < 0.5f ? -1.f : 1.f;
			Lobes.Add({ FVector2D::ZeroVector, FVector2D(S.HalfX, S.HalfY) * Rng.FRandRange(0.74f, 0.84f), Sign * Rng.FRandRange(25.f, 45.f),
				S.KeepOutNegY > 0.f ? 1.f : Rng.FRandRange(0.55f, 1.f) });
		}
		const int32 NumLobes = S.bFar ? 2 : (S.bButte ? 2 : Rng.RandRange(2, 4));
		for (int32 K = 0; K < NumLobes; ++K)
		{
			FLobe L;
			if (S.bButte)
			{
				// Buttes: near-coincident blocks yawed 25-65 deg apart read as a rough, many-sided column.
				const float A = Rng.FRandRange(0.f, 2.f * UE_PI);
				L.Off = FVector2D(FMath::Cos(A) * S.HalfX, FMath::Sin(A) * S.HalfY) * Rng.FRandRange(0.08f, 0.2f);
				L.Half = FVector2D(S.HalfX, S.HalfY) * Rng.FRandRange(0.78f, 0.92f);
				L.YawDeg = (K + 1) * Rng.FRandRange(25.f, 40.f);
				L.TopFr = Rng.FRandRange(0.6f, 1.f);
			}
			else
			{
				float A = Rng.FRandRange(0.f, 2.f * UE_PI);
				if (S.KeepOutNegY > 0.f && FMath::Sin(A) < 0.f)
				{
					A = -A;   // cliffs grow buttresses away from the road only
				}
				L.Off = FVector2D(FMath::Cos(A) * S.HalfX, FMath::Sin(A) * S.HalfY) * Rng.FRandRange(0.3f, 0.5f);
				L.Half = FVector2D(S.HalfX * Rng.FRandRange(0.4f, 0.65f), S.HalfY * Rng.FRandRange(0.4f, 0.65f));
				L.YawDeg = Rng.FRandRange(-35.f, 35.f);
				L.TopFr = Rng.FRandRange(0.3f, 1.f);
			}
			Lobes.Add(L);
		}

		// ---- layers, bottom to top
		TArray<FLayer, TInlineAllocator<16>> Layers;
		float Z = S.BaseZ;
		const float CapH = FMath::Max(250.f, H * Rng.FRandRange(0.03f, 0.05f));
		if (S.bButte)
		{
			const float Hb = H * Rng.FRandRange(0.1f, 0.16f);
			Layers.Add({ Z, Hb, 1.32f, Shale, false });
			Z += Hb;
		}
		else
		{
			const int32 NumBase = S.bFar ? 1 : 2;
			const float BaseW[2] = { 1.18f, 1.08f };
			const int32 BaseM[2] = { Shale, DeepRed };
			for (int32 K = 0; K < NumBase; ++K)
			{
				const float Hb = H * Rng.FRandRange(0.06f, 0.1f);
				Layers.Add({ Z, Hb, BaseW[K], BaseM[K], false });
				Z += Hb;
			}
		}
		const float CliffZ0 = Z;
		const float CliffH = FMath::Max(S.BaseZ + H - CapH - Z, 200.f);
		const int32 NumSoft = S.bFar ? 3 : Rng.RandRange(3, 5);
		float Weights[5];
		float WSum = 0.f;
		for (int32 K = 0; K < NumSoft; ++K)
		{
			Weights[K] = Rng.FRandRange(0.7f, 1.4f);
			WSum += Weights[K];
		}
		const int32 BenchAt = (!S.bButte && Rng.FRand() < 0.55f) ? Rng.RandRange(1, NumSoft - 1) : -1;
		float W = 1.f;
		const float HardH = FMath::Clamp(H * 0.022f, 120.f, 600.f);
		for (int32 K = 0; K < NumSoft; ++K)
		{
			float Hs = CliffH * Weights[K] / WSum;
			const bool bHard = K > 0 && !S.bFar && Rng.FRand() < 0.75f;
			if (K == BenchAt)
			{
				W *= Rng.FRandRange(0.7f, 0.84f);   // set-back bench: the stepped ledge
			}
			if (bHard)
			{
				// A thin resistant band sticks out as a ledge over the soft layer below.
				Layers.Add({ Z, HardH, W * Rng.FRandRange(1.03f, 1.06f), HardMatAt(Z), true });
				Z += HardH;
				Hs = FMath::Max(Hs - HardH, 100.f);
			}
			Layers.Add({ Z, Hs, W, SoftMatAt(Z + Hs * 0.5f), true });
			Z += Hs;
			W *= Rng.FRandRange(0.93f, 0.99f);
		}
		Layers.Add({ Z, CapH, W * 1.04f, Rng.FRand() < 0.75f ? Varnish : Buff, true });
		const float TopZ = Z + CapH;

		// ---- pieces
		auto EmitPiece = [&](const FLobe& L, const FLayer& Ly, float Z0, float Hp, int32 Mat, float WidthMul, bool bColl)
		{
			// Small per-layer jitter only: the faces must read as one cliff with bands, not as a stack of crates.
			const float Jx = Rng.FRandRange(0.98f, 1.02f);
			const float Jy = Rng.FRandRange(0.98f, 1.02f);
			const float Hx = L.Half.X * Ly.Width * WidthMul * Jx;
			const float Hy = L.Half.Y * Ly.Width * WidthMul * Jy;
			const float RelYaw = L.YawDeg + Rng.FRandRange(-1.5f, 1.5f);
			FVector2D Lc = L.Off * Ly.Width + FVector2D(Rng.FRandRange(-0.012f, 0.012f) * S.HalfX, Rng.FRandRange(-0.012f, 0.012f) * S.HalfY);
			if (S.KeepOutNegY > 0.f)
			{
				const float R = FMath::DegreesToRadians(RelYaw);
				const float ExtY = FMath::Abs(FMath::Sin(R)) * Hx + FMath::Abs(FMath::Cos(R)) * Hy;
				Lc.Y = FMath::Max((float)Lc.Y, ExtY - S.KeepOutNegY);
			}
			const FVector2D P = S.Center + AX * Lc.X + AY * Lc.Y;
			const FTransform X(FRotator(0.f, BaseYawDeg + RelYaw, 0.f), FVector(P.X, P.Y, Z0 + Hp * 0.5f),
				FVector(2.f * Hx / 100.f, 2.f * Hy / 100.f, (Hp + 12.f) / 100.f));
			Emit(0, Mat, X, bColl);
		};
		for (int32 Li = 0; Li < Layers.Num(); ++Li)
		{
			const FLayer& Ly = Layers[Li];
			const bool bCap = Li == Layers.Num() - 1;
			const float FrBottom = (Ly.Z0 - CliffZ0) / FMath::Max(TopZ - CliffZ0, 1.f);
			const float FrTop = (Ly.Z0 + Ly.H - CliffZ0) / FMath::Max(TopZ - CliffZ0, 1.f);
			for (int32 Lo = 0; Lo < Lobes.Num(); ++Lo)
			{
				const FLobe& L = Lobes[Lo];
				if (Ly.bCliff && L.TopFr < FrBottom)
				{
					continue;   // this lobe already ended lower down
				}
				const bool bColl = S.bCollision && Lo == 0 && (Li < 2 || S.bCollideAllLayers);
				EmitPiece(L, Ly, Ly.Z0, Ly.H, Ly.Mat, 1.f, bColl);
				if (!bCap && Ly.bCliff && L.TopFr >= FrBottom && L.TopFr < FrTop)
				{
					// The lobe ends inside this layer: give the lower step its own thin caprock.
					EmitPiece(L, Ly, Ly.Z0 + Ly.H - 40.f, FMath::Max(180.f, CapH * 0.6f), Varnish, 1.04f, false);
				}
			}
		}

		if (S.bFar)
		{
			return;
		}

		// ---- talus: faceted debris slopes leaning on each face (never on a cliff's road side)
		const FVector2D FaceN[4] = { FVector2D(1.f, 0.f), FVector2D(-1.f, 0.f), FVector2D(0.f, 1.f), FVector2D(0.f, -1.f) };
		const float FaceGrow = S.bButte ? 1.2f : 1.f;
		for (int32 Fi = 0; Fi < 4; ++Fi)
		{
			const FVector2D N = FaceN[Fi];
			if (S.KeepOutNegY > 0.f && N.Y < 0.f)
			{
				continue;
			}
			const bool bAlongX = FMath::Abs(N.X) > 0.5f;
			const float FaceDist = (bAlongX ? S.HalfX : S.HalfY) * FaceGrow;
			const float FaceHalf = bAlongX ? S.HalfY : S.HalfX;
			const int32 NumSlabs = Rng.RandRange(1, 2);
			for (int32 Sl = 0; Sl < NumSlabs; ++Sl)
			{
				const float Slope = FMath::DegreesToRadians(Rng.FRandRange(28.f, 38.f));
				const float Out = FMath::Min(H * Rng.FRandRange(0.14f, 0.24f), FaceDist * 0.35f);
				const float Rise = Out * FMath::Tan(Slope);
				const float Thick = Rise * 1.2f + 200.f;
				const FVector2D T(-N.Y, N.X);
				// On a cliff's end faces (along local Y) keep the slab on the back half so it never pokes past the road face.
				const bool bGuardRoad = S.KeepOutNegY > 0.f && bAlongX;
				const float AlongFace = (bGuardRoad ? Rng.FRandRange(0.15f, 0.45f) * (T.Y >= 0.f ? 1.f : -1.f) : Rng.FRandRange(-0.45f, 0.45f)) * FaceHalf;
				const float SlabW = 2.f * FaceHalf * (bGuardRoad ? Rng.FRandRange(0.4f, 0.7f) : Rng.FRandRange(0.5f, 0.9f));
				const FVector2D Lc = N * (FaceDist + Out * 0.5f) + T * AlongFace;
				const FVector2D P = S.Center + AX * Lc.X + AY * Lc.Y;
				const FVector2D Nw = AX * N.X + AY * N.Y;
				const float YawN = FMath::RadiansToDegrees(FMath::Atan2((float)Nw.Y, (float)Nw.X)) + (bGuardRoad ? 0.f : Rng.FRandRange(-10.f, 10.f));
				const FRotator Rot(-FMath::RadiansToDegrees(Slope), YawN, 0.f);
				const FVector TopC(P.X, P.Y, S.GroundZ + Rise * 0.5f);
				const FVector Zl = Rot.RotateVector(FVector::UpVector);
				const FTransform X(Rot, TopC - Zl * (Thick * 0.5f),
					FVector((Out / FMath::Cos(Slope) + 150.f) / 100.f, SlabW / 100.f, Thick / 100.f));
				Emit(0, Talus, X, false);
			}
		}

		// ---- pinnacles: a detached spire or two standing off the mesa wall
		if (!S.bPinnacles || S.bButte || S.KeepOutNegY > 0.f || Rng.FRand() < 0.45f)
		{
			return;
		}
		const int32 NumPin = Rng.RandRange(1, 2);
		for (int32 K = 0; K < NumPin; ++K)
		{
			const float A = Rng.FRandRange(0.f, 2.f * UE_PI);
			const FVector2D Lc(FMath::Cos(A) * S.HalfX * 1.22f, FMath::Sin(A) * S.HalfY * 1.22f);
			const FVector2D P = S.Center + AX * Lc.X + AY * Lc.Y;
			const float Base = FMath::Clamp(FMath::Min(S.HalfX, S.HalfY) * Rng.FRandRange(0.12f, 0.2f), 500.f, 2200.f);
			const float Hp = H * Rng.FRandRange(0.4f, 0.75f);
			float Zp = S.BaseZ;
			float Wp = Base;
			const int32 Segs = 4;
			for (int32 Sg = 0; Sg < Segs; ++Sg)
			{
				const bool bTop = Sg == Segs - 1;
				const float Hs = bTop ? FMath::Max(200.f, Hp * 0.07f) : (Hp * 0.93f) / (Segs - 1);
				const float Ws = bTop ? Wp * 1.35f : Wp;
				const FTransform X(FRotator(0.f, Rng.FRandRange(0.f, 90.f), 0.f), FVector(P.X, P.Y, Zp + Hs * 0.5f),
					FVector(2.f * Ws / 100.f, 2.f * Ws * Rng.FRandRange(0.75f, 1.f) / 100.f, (Hs + 10.f) / 100.f));
				Emit(0, bTop ? Varnish : SoftMatAt(Zp + Hs * 0.5f), X, false);
				Zp += Hs;
				Wp *= Rng.FRandRange(0.72f, 0.88f);
			}
		}
	}
}

void AApexScenery::AddMesa(const FVector2D& C, float Radius, float Height, bool bButte, bool bFar, bool bCollision)
{
	using namespace ApexCanyonRock;
	if (RockMats.Num() < 3)
	{
		return;
	}
	FMassSpec S;
	S.Center = C;
	S.YawRad = Rng.FRandRange(0.f, 2.f * UE_PI);
	// Core extents leave room for lobes and the wider base so the whole mass stays within ~1.2 x Radius (as before).
	S.HalfX = Radius * (bButte ? Rng.FRandRange(0.5f, 0.62f) : Rng.FRandRange(0.75f, 1.f));
	S.HalfY = Radius * (bButte ? Rng.FRandRange(0.45f, 0.58f) : Rng.FRandRange(0.6f, 0.85f));
	S.GroundZ = bFar ? Layout->GroundZ : GetGroundHeight(C);
	S.BaseZ = bFar ? Layout->GroundZ - 2000.f : S.GroundZ - 800.f;
	// Mesas are wider than tall; buttes may stand up to ~3x their width.
	const float MaxH = (S.HalfX + S.HalfY) * (bButte ? 3.f : 1.1f);
	S.Height = FMath::Min(Height, MaxH) + (bFar ? 2000.f : 800.f);
	S.bButte = bButte;
	S.bFar = bFar;
	S.bCollision = bCollision;
	const bool bShadow = !bFar;
	// World-aligned strata (MI_W_Canyon_Rock / RockFar) when the canyon materials exist, so these blocks band like the kit.
	UMaterialInterface* Strata = FApexCanyonKit::StrataMaterial(UApexAssetRegistry::Get(this), bFar);
	BuildMass(Rng, S, [this, bShadow, Strata](int32 Shape, int32 Mat, const FTransform& X, bool bColl)
	{
		UMaterialInterface* M = Strata ? Strata : RockMats[RockMats.IsValidIndex(Mat) ? Mat : Mat % 3].Get();
		AddMesh(Shape == 1 ? SphereMesh.Get() : CubeMesh.Get(), M, X, bColl, bShadow);
	});
}

// =================================================================================================== themes

void AApexScenery::BuildBarrelRollLandmarks(const AApexTrack* Track)
{
	using namespace ApexSceneryTuning;
	const FVector Up = FVector::UpVector;
	const bool bHarbor = Layout->Style == EApexSceneryStyle::Harbor;
	for (const FApexTrackFeature& F : Track->GetFeatures())
	{
		if (F.Type != EApexTrackFeatureType::BarrelRoll)
		{
			continue;
		}
		const FApexTrackRoad& Road = Track->GetRoad(F.Road);
		const float D = F.Distance - F.Length * 0.5f;
		const FTransform X = Track->GetRoadTransform(F.Road, D);
		const FVector L = X.GetLocation();
		const FVector Fw = X.GetRotation().GetForwardVector().GetSafeNormal2D();
		const FVector Rt = FVector::CrossProduct(Up, Fw).GetSafeNormal();
		const int32 Idx = FMath::Clamp(FMath::RoundToInt(D / FMath::Max(Road.Spacing, 1.f)), 0, Road.Samples.Num() - 1);
		const float Hw = Road.Samples.IsValidIndex(Idx) ? Road.Samples[Idx].HalfWidth : 1200.f;
		const float LegLat = Hw + WallThickness + 700.f;
		bool bClear = true;
		for (int32 A = -1; A <= 1; A += 2)
		{
			for (int32 B = -1; B <= 1; B += 2)
			{
				bClear &= RoadClearance(To2(L + Rt * (A * LegLat) + Fw * (B * 500.f)), 3000.f) >= 400.f;
			}
		}
		if (!bClear)
		{
			continue;
		}
		TryOccupy(To2(L), LegLat + 600.f);
		// 27 m clear above the road: the barrel-roll flight peaks well under 10 m.
		const float BeamZ = (float)L.Z + 2700.f;

		if (bHarbor)
		{
			// Crane gantry straddling the ramp, with a neon ring hung over the flight path.
			for (int32 A = -1; A <= 1; A += 2)
			{
				for (int32 B = -1; B <= 1; B += 2)
				{
					const FVector P = L + Rt * (A * LegLat) + Fw * (B * 500.f);
					const float GZ = GetGroundHeight(To2(P)) - 100.f;
					AddBox(CraneMat, FVector(P.X, P.Y, (GZ + BeamZ) * 0.5f), Fw, Up, FVector(160.f, 160.f, BeamZ - GZ), true);
					for (int32 K = 1; K <= 3; ++K)
					{
						AddBox(GlowMats[2], FVector(P.X, P.Y, L.Z + 500.f * K), Fw, Up, FVector(172.f, 172.f, 40.f), false, false);
					}
				}
				const FVector S0 = L + Rt * (A * LegLat) - Fw * 500.f;
				const FVector S1 = L + Rt * (A * LegLat) + Fw * 500.f;
				AddBeam(CraneMat, FVector(S0.X, S0.Y, BeamZ), FVector(S1.X, S1.Y, BeamZ), 180.f);
				AddMesh(SphereMesh, BeaconMat, FTransform(FQuat::Identity, FVector(S1.X, S1.Y, BeamZ + 180.f), FVector(1.2f)), false, false);
			}
			for (int32 B = -1; B <= 1; B += 2)
			{
				const FVector M = L + Fw * (B * 500.f);
				AddBeam(CraneMat, FVector(M.X, M.Y, BeamZ) - Rt * LegLat, FVector(M.X, M.Y, BeamZ) + Rt * LegLat, 220.f);
				AddBox(GlowMats[1], FVector(M.X, M.Y, BeamZ - 125.f), Rt, Up, FVector(2.f * LegLat, 50.f, 14.f), false, false);
			}
			AddBox(CraneMat, FVector(L.X, L.Y, BeamZ + 260.f), Fw, Up, FVector(900.f, 700.f, 300.f));
			const FVector RingC(L.X, L.Y, L.Z + 1950.f);
			AddGlyph(RingC, -Fw, 1000.f, 0, 0, false);
			for (int32 A = -1; A <= 1; A += 2)
			{
				AddBeam(DarkMat, RingC + Rt * (A * 300.f) + Up * 400.f, FVector(L.X, L.Y, BeamZ - 110.f) + Rt * (A * 300.f), 12.f, false, false);
			}
		}
		else
		{
			// Canyon: a natural rock arch over the ramp, with a neon glyph on the lintel.
			for (int32 A = -1; A <= 1; A += 2)
			{
				const FVector P = L + Rt * (A * (LegLat + 300.f));
				const float GZ = GetGroundHeight(To2(P)) - 300.f;
				const FVector Fj = Fw.RotateAngleAxis(Rng.FRandRange(-10.f, 10.f), Up);
				AddBox(RockMats[0], FVector(P.X, P.Y, (GZ + BeamZ + 300.f) * 0.5f), Fj, Up, FVector(900.f, 750.f, BeamZ + 300.f - GZ), true);
				AddBox(RockMats[1], FVector(P.X, P.Y, GZ + (BeamZ - GZ) * 0.35f) + Rt * (A * 250.f), Fj.RotateAngleAxis(25.f, Up), Up,
					FVector(800.f, 900.f, (BeamZ - GZ) * 0.7f), false);
			}
			const float Span = 2.f * (LegLat + 300.f) + 900.f;
			AddBox(RockMats[2], FVector(L.X, L.Y, BeamZ + 350.f), Rt, Up, FVector(Span, 900.f, 700.f), true);
			AddBox(RockMats[0], FVector(L.X, L.Y, BeamZ + 800.f), Rt.RotateAngleAxis(4.f, Up), Up, FVector(Span * 0.8f, 800.f, 500.f), false);
			AddGlyph(FVector(L.X, L.Y, BeamZ + 350.f) - Fw * 460.f, -Fw, 550.f, Rng.RandRange(0, 7), 2, false);
		}
	}
}

void AApexScenery::BuildCraneRow()
{
	using namespace ApexSceneryTuning;
	if (bCranesBuilt)
	{
		return;
	}
	bCranesBuilt = true;
	int32 Since = 99;
	for (const FApexSceneryQuaySpot& Q : QuaySpots)
	{
		if (++Since < 7)
		{
			continue;
		}
		const float Span = 1600.f;
		const FVector2D Base2 = Q.P + Q.LandNormal * (Span * 0.5f + 300.f);
		const FVector2D Mid2 = Q.P - Q.LandNormal * 2600.f;
		const FVector2D Tip2 = Q.P - Q.LandNormal * 5200.f;
		const FVector2D Back2 = Q.P + Q.LandNormal * (Span + 2700.f);
		if (RoadClearance(Base2, 4000.f) < 2500.f || RoadClearance(Mid2, 3000.f) < 2000.f || RoadClearance(Tip2, 3000.f) < 2000.f ||
			RoadClearance(Back2, 3000.f) < 1500.f)
		{
			continue;
		}
		if (!TryOccupy(Base2, 1500.f))
		{
			continue;
		}
		Since = 0;
		AddCrane(To3(Base2, Layout->GroundZ), To3(Q.Along), To3(-Q.LandNormal), Span, Rng.FRandRange(3600.f, 4600.f));
	}
}

void AApexScenery::BuildHarbor(const AApexTrack* Track)
{
	using namespace ApexSceneryTuning;

	// 1. Quay cranes every ~140 m along the water edges, booms out over the water.
	BuildCraneRow();

	// 2. Front row: buildings lining every road, set back 16-30 m from the wall, facing it.
	for (int32 R = 0; R < Track->GetNumRoads(); ++R)
	{
		const FApexTrackRoad& Road = Track->GetRoad(R);
		if (Road.Samples.Num() < 2)
		{
			continue;
		}
		float D = Rng.FRandRange(0.f, 3000.f);
		while (D < Road.Length)
		{
			const int32 I = FMath::Clamp(FMath::RoundToInt(D / FMath::Max(Road.Spacing, 1.f)), 0, Road.Samples.Num() - 1);
			const FApexTrackSample& S = Road.Samples[I];
			D += Rng.FRandRange(4200.f, 7000.f);
			if (S.bTunnel)
			{
				continue;
			}
			const FVector2D P2(S.Location.X, S.Location.Y);
			const FVector2D R2 = FVector2D(S.Right.X, S.Right.Y).GetSafeNormal();
			const FVector2D F2 = FVector2D(S.Forward.X, S.Forward.Y).GetSafeNormal();
			const float Yaw = FMath::RadiansToDegrees(FMath::Atan2((float)F2.Y, (float)F2.X));
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				const float SX = Rng.FRandRange(2200.f, 4200.f);   // along the road
				const float SY = Rng.FRandRange(1800.f, 3200.f);   // depth
				const float Offset = S.HalfWidth + WallThickness + Rng.FRandRange(1600.f, 3000.f) + SY * 0.5f;
				const FVector2D C = P2 + R2 * (Side * Offset);
				const float HalfDiag = 0.5f * FMath::Sqrt(SX * SX + SY * SY);
				if (InWater(C, HalfDiag + QuayWidth) || !TerrainBounds.IsInside(C))
				{
					continue;
				}
				if (!FootprintClear(C, F2, SX * 0.5f, SY * 0.5f, 1200.f))
				{
					continue;
				}
				if (!TryOccupy(C, HalfDiag + 300.f))
				{
					continue;
				}
				const float Height = Rng.FRand() < 0.15f ? Rng.FRandRange(9000.f, 14000.f) : Rng.FRandRange(1800.f, 6500.f);
				AddBuilding(C, Yaw, SX, SY, Height, true, -R2 * (float)Side, false);
			}
		}
	}

	// 3. Districts: towers inland, container yards near the quays. Candidates are shuffled so the cap spreads evenly.
	TArray<FVector2D> Candidates;
	const float Step = 5600.f;
	for (float Y = (float)TerrainBounds.Min.Y + 4000.f; Y < TerrainBounds.Max.Y - 4000.f; Y += Step)
	{
		for (float X = (float)TerrainBounds.Min.X + 4000.f; X < TerrainBounds.Max.X - 4000.f; X += Step)
		{
			Candidates.Add(FVector2D(X + Rng.FRandRange(-1500.f, 1500.f), Y + Rng.FRandRange(-1500.f, 1500.f)));
		}
	}
	for (int32 i = Candidates.Num() - 1; i > 0; --i)
	{
		Candidates.Swap(i, Rng.RandRange(0, i));
	}
	int32 Placed = 0;
	for (const FVector2D& C : Candidates)
	{
		if (Placed >= MaxDistrictBuildings)
		{
			break;
		}
		if (InWater(C, 2500.f) || IsOccupied(C))
		{
			continue;
		}
		const float Dist = CoarseDistAt(C);
		if (Dist < 1500.f || Dist > 45000.f)
		{
			continue;
		}
		int32 Nearest = INDEX_NONE;
		const float Clear = RoadClearanceNearest(C, 12000.f, &Nearest);
		const FVector2D Along = (Nearest != INDEX_NONE && Clear < 12000.f) ? RoadPoints[Nearest].Fwd2D : FVector2D(1.f, 0.f);
		const float Quay = WaterEdgeDistance(C);
		if (Quay < 14000.f && Rng.FRand() < 0.7f)
		{
			const int32 Rows = Rng.RandRange(2, 4);
			const int32 Cols = Rng.RandRange(3, 5);
			const float HX = Cols * 1350.f * 0.5f + 400.f;
			const float HY = Rows * 290.f * 0.5f + 700.f;
			if (!FootprintClear(C, Along, HX, HY, 1200.f) || InWater(C, FMath::Max(HX, HY)) || !TryOccupy(C, FMath::Sqrt(HX * HX + HY * HY)))
			{
				continue;
			}
			AddContainerYard(C, Along, Rows, Cols);
			continue;
		}
		const bool bTower = Dist > 9000.f && Rng.FRand() < 0.45f;
		const float SX = bTower ? Rng.FRandRange(2600.f, 4400.f) : Rng.FRandRange(2400.f, 4800.f);
		const float SY = bTower ? Rng.FRandRange(2600.f, 4400.f) : Rng.FRandRange(2000.f, 3600.f);
		const float H = bTower ? Rng.FRandRange(8000.f, 22000.f) : Rng.FRandRange(1500.f, 6000.f);
		const float HalfDiag = 0.5f * FMath::Sqrt(SX * SX + SY * SY);
		if (InWater(C, HalfDiag + QuayWidth) || !FootprintClear(C, Along, SX * 0.5f, SY * 0.5f, 1200.f) || !TryOccupy(C, HalfDiag + 300.f))
		{
			continue;
		}
		const FVector2D Facing = Nearest != INDEX_NONE ? (RoadPoints[Nearest].P - C).GetSafeNormal() : FVector2D::ZeroVector;
		AddBuilding(C, FMath::RadiansToDegrees(FMath::Atan2((float)Along.Y, (float)Along.X)), SX, SY, H, false, Facing, false);
		++Placed;
	}

	// 4. Far skyline: silhouettes with dim window bands beyond the terrain (no collision, no shadows).
	const FVector2D Center = TerrainBounds.GetCenter();
	const float Rh = 0.5f * (float)TerrainBounds.GetSize().Size();
	for (int32 i = 0; i < 140; ++i)
	{
		const float Ang = Rng.FRandRange(0.f, 2.f * UE_PI);
		const float Rad = Rh + Rng.FRandRange(-0.1f * Rh, 220000.f);
		const FVector2D P = Center + FVector2D(FMath::Cos(Ang), FMath::Sin(Ang)) * Rad;
		if ((TerrainBounds.IsInside(P) && CoarseDistAt(P) < 40000.f) || InWater(P, 3000.f))
		{
			continue;
		}
		const float SX = Rng.FRandRange(3000.f, 9000.f);
		const float SY = Rng.FRandRange(3000.f, 9000.f);
		const float H = Rng.FRandRange(9000.f, 34000.f);
		AddBuilding(P, Rng.FRandRange(0.f, 90.f), SX, SY, H, false, FVector2D::ZeroVector, true);
	}
}

void AApexScenery::LayOutTown(UStaticMesh* House)
{
	UApexAssetRegistry* Registry = UApexAssetRegistry::Get(this);
	UStaticMesh* Trailer = Registry ? Registry->GetMesh(FName(TEXT("SM_Canyon_Outpost_Trailer"))) : nullptr;
	UStaticMesh* Store = Registry ? Registry->GetMesh(FName(TEXT("SM_Canyon_Town_AdobeStore"))) : nullptr;
	constexpr float X0 = -12000.f;       // FApexCanyonKit::Trampled
	constexpr float X1 = 27500.f;
	FApexDrawKey HouseKey;
	FApexDrawKey TrailerKey;
	struct FSpot { FVector2D P; float R; };
	TArray<FSpot> Taken;
	int32 Lifted = 0;
	for (TPair<FApexDrawKey, TArray<FApexInstanceDesc>>& It : WorldSink)
	{
		UStaticMesh* M = It.Key.Mesh;
		const bool bBack = M && (M == House || M == Trailer || M == Store);
		if (M == House) { HouseKey = It.Key; }
		if (M && M == Trailer) { TrailerKey = It.Key; }
		const float Reach = M ? (float)M->GetBoundingBox().GetExtent().Size2D() : 0.f;
		for (int32 I = It.Value.Num() - 1; I >= 0; --I)
		{
			const FVector L = It.Value[I].Xform.GetLocation();
			if (L.X < X0 - 9000.f || L.X > X1 + 9000.f || FMath::Abs(L.Y) > 13000.f)
			{
				continue;
			}
			if (bBack && FMath::Abs(L.Y) > 3300.f)
			{
				It.Value.RemoveAtSwap(I);
				++Lifted;
			}
			else if (Reach > 170.f && Reach < 4000.f && !It.Key.Group.ToString().Contains(TEXT("flora")))
			{
				const FVector C = It.Value[I].Xform.TransformPosition(M->GetBoundingBox().GetCenter());
				Taken.Add({ FVector2D(C.X, C.Y), Reach * (float)It.Value[I].Xform.GetScale3D().GetMax() });
			}
		}
	}
	if (!HouseKey.Mesh)
	{
		return;
	}
	// Four rows a side: two face each lane (3950 and 8300 cm out), backs to a shared alley of yards. Later rows have more gaps.
	struct FRow { float Y; float Toward; float Vacant; };
	static const FRow Rows[] = { { 4830.f, -1.f, 0.10f }, { 7420.f, 1.f, 0.16f }, { 9180.f, -1.f, 0.34f } };
	// Limewash, clay, ochre, faded blue: factors on the ochre plaster (ApexCityProfiles.cpp).
	static const FLinearColor Washing[] = { FLinearColor(1.f, 1.f, 1.f), FLinearColor(1.12f, 1.3f, 1.65f), FLinearColor(0.86f, 0.62f, 0.52f), FLinearColor(1.05f, 0.86f, 0.62f),
		FLinearColor(1.f, 0.95f, 0.9f), FLinearColor(0.80f, 1.f, 1.3f), FLinearColor(0.76f, 0.70f, 0.66f), FLinearColor(1.1f, 1.12f, 1.2f) };
	FRandomStream R(0x70A1);
	int32 Built = 0;
	for (int32 Side = -1; Side <= 1; Side += 2)
	{
		for (int32 K = 0; K < (int32)UE_ARRAY_COUNT(Rows); ++K)
		{
			const FRow& Row = Rows[K];
			for (float X = X0 - 1800.f + R.FRandRange(0.f, 900.f); X < X1 + 1800.f; X += R.FRandRange(1560.f, 2150.f))
			{
				const float Cross = (FMath::Frac((X + (Side > 0 ? 1200.f : 5600.f)) / 9300.f) - 0.5f) * 9300.f;
				if (FMath::Abs(Cross) < 1080.f || R.FRand() < Row.Vacant)
				{
					continue;
				}
				const bool bTrailer = TrailerKey.Mesh && R.FRand() < 0.13f;
				const FApexDrawKey& Key = bTrailer ? TrailerKey : HouseKey;
				const FBox Box = Key.Mesh->GetBoundingBox();
				const FVector2D C(X, Side * (Row.Y + R.FRandRange(-70.f, 130.f) * -Row.Toward));
				const float Yaw = ApexWorldMath::YawForLocalY(FVector2D(0.f, Side * Row.Toward)) + R.FRandRange(-3.f, 3.f);
				const FVector2D Ax(FMath::Cos(FMath::DegreesToRadians(Yaw)), FMath::Sin(FMath::DegreesToRadians(Yaw)));
				const FVector2D Ay(-Ax.Y, Ax.X);
				const FVector Ext = Box.GetExtent();
				bool bFree = RoadClearance(C, 3000.f) > 1500.f && !InFlightEnvelope(FVector(C.X, C.Y, GetGroundHeight(C) + 500.f), 900.f);
				for (int32 T = 0; T < Taken.Num() && bFree; ++T)
				{
					bFree = FVector2D::Distance(Taken[T].P, C) > Taken[T].R * 0.85f + 660.f;
				}
				float GMin = TNumericLimits<float>::Max();
				float GMax = -TNumericLimits<float>::Max();
				for (int32 I = -2; I <= 2; ++I)
				{
					for (int32 J = -1; J <= 1; ++J)
					{
						const float G = GetGroundHeight(C + Ax * (Ext.X * I * 0.5) + Ay * (Ext.Y * J));
						GMin = FMath::Min(GMin, G);
						GMax = FMath::Max(GMax, G);
					}
				}
				if (!bFree || GMax - GMin > 170.f)
				{
					continue;
				}
				const FRotator Rot(0.f, Yaw, 0.f);
				FApexInstanceDesc D;
				D.Xform = FTransform(Rot, FVector(C.X, C.Y, FMath::Max(GMin, GMax - 45.f) - 6.f) - Rot.RotateVector(FVector(Box.GetCenter().X, Box.GetCenter().Y, 0.f)));
				if (!bTrailer)
				{
					const FLinearColor Wash = Washing[(Built * 5 + 3) % UE_ARRAY_COUNT(Washing)];
					D.CD[0] = Wash.R;
					D.CD[1] = Wash.G;
					D.CD[2] = Wash.B;
				}
				D.CD[ApexWorldCD::Variant] = R.FRand();
				WorldSink.FindOrAdd(Key).Add(D);
				Taken.Add({ C, (float)Ext.Size2D() * 0.9f });
				TryOccupy(C, 500.f);
				++Built;
			}
		}
	}
	UE_LOG(LogApex, Log, TEXT("ApexScenery: town: %d scattered houses lifted, %d built along the lanes."), Lifted, Built);
}

/** The desert town after the city generator placed it: every third adobe house stays, the others become its two sisters (one mesh
 *  forty times over is what made the town read as copies), and soil is banked against every adobe wall down to the real ground. */
void AApexScenery::DressTown(TArray<FTransform>& OutHouses)
{
	struct FRect { float X0, X1, Y0, Y1; bool bSolid; };       // metres, mesh space (UE: +Y is the front); not solid = a porch slab
	static const TArray<FRect> Plans[4] = {
		{ { -5.f, 1.7f, -3.4f, 2.8f, true }, { 1.2f, 6.f, -4.4f, 1.5f, true }, { -4.9f, 1.4f, 2.7f, 5.05f, false } },
		{ { -5.2f, 0.6f, -4.6f, 0.6f, true }, { 0.f, 5.4f, -1.9f, 4.4f, true }, { 0.9f, 5.f, -5.f, -1.3f, true }, { 5.35f, 6.25f, -0.7f, 2.9f, true } },
		{ { -4.2f, 2.f, -2.8f, 2.4f, true }, { -5.6f, -3.7f, -3.4f, -0.2f, true } },
		{ { -5.f, 3.f, -4.2f, 3.2f, true }, { 2.6f, 6.2f, -3.6f, 2.f, true }, { -5.2f, 3.2f, 3.1f, 4.8f, false } } };
	static const TCHAR* Names[4] = { TEXT("SM_Canyon_Town_AdobeHouse"), TEXT("SM_Canyon_Town_AdobeHouse_B"), TEXT("SM_Canyon_Town_AdobeHouse_C"), TEXT("SM_Canyon_Town_AdobeStore") };
	UApexAssetRegistry* Registry = UApexAssetRegistry::Get(this);
	UStaticMesh* Meshes[4] = { nullptr, nullptr, nullptr, nullptr };
	for (int32 K = 0; K < 4; ++K)
	{
		Meshes[K] = Registry ? Registry->GetMesh(FName(Names[K])) : nullptr;
	}
	if (!Meshes[0])
	{
		return;
	}
	LayOutTown(Meshes[0]);
	struct FMove { FApexDrawKey Key; FApexInstanceDesc Inst; };
	TArray<FMove> Moves;
	TArray<TPair<int32, FTransform>> Placed;
	for (TPair<FApexDrawKey, TArray<FApexInstanceDesc>>& It : WorldSink)
	{
		if (Meshes[3] && It.Key.Mesh == Meshes[3])
		{
			for (const FApexInstanceDesc& I : It.Value)
			{
				Placed.Emplace(3, I.Xform);
			}
		}
		if (It.Key.Mesh != Meshes[0])
		{
			continue;
		}
		const FVector C0 = Meshes[0]->GetBoundingBox().GetCenter() * FVector(1.f, 1.f, 0.f);
		TArray<FApexInstanceDesc> Keep;
		for (int32 I = 0; I < It.Value.Num(); ++I)
		{
			const int32 K = (I * 2 + I / 3) % 3;       // no two neighbours alike along a street
			FApexInstanceDesc D = It.Value[I];
			if (K == 0 || !Meshes[K])
			{
				Keep.Add(D);
				Placed.Emplace(0, D.Xform);
			}
			else
			{
				// The same lot: footprints share a centre.
				const FVector Ck = Meshes[K]->GetBoundingBox().GetCenter() * FVector(1.f, 1.f, 0.f);
				D.Xform.SetLocation(D.Xform.GetLocation() + D.Xform.GetRotation().RotateVector(C0 - Ck));
				FMove M;
				M.Key = It.Key;
				M.Key.Mesh = Meshes[K];
				M.Inst = D;
				Moves.Add(M);
				Placed.Emplace(K, D.Xform);
			}
			OutHouses.Add(D.Xform);
		}
		It.Value = MoveTemp(Keep);
	}
	for (const FMove& M : Moves)
	{
		Add(M.Key, M.Inst);
	}

	// Soil banked against the walls: a ring round every solid block, high at the plaster, running out on the terrain. World
	// projected like the terrain itself, so there is no seam.
	FApexMeshBuilder B;
	const FLinearColor Vc(0.f, 1.f, 1.f, 0.f);
	for (const TPair<int32, FTransform>& H : Placed)
	{
		const TArray<FRect>& Plan = Plans[H.Key];
		const float BaseZ = (float)H.Value.GetLocation().Z;
		for (int32 R = 0; R < Plan.Num(); ++R)
		{
			const FRect& Rc = Plan[R];
			if (!Rc.bSolid)
			{
				continue;
			}
			// Plan points anticlockwise with their outward normals, one every metre and three round each corner.
			TArray<TPair<FVector2D, FVector2D>> Ring;
			const FVector2D Cn[4] = { { Rc.X0, Rc.Y0 }, { Rc.X1, Rc.Y0 }, { Rc.X1, Rc.Y1 }, { Rc.X0, Rc.Y1 } };
			for (int32 S = 0; S < 4; ++S)
			{
				const FVector2D A = Cn[S];
				const FVector2D V = Cn[(S + 1) % 4] - A;
				const float Len = (float)V.Size();
				const FVector2D T = V / Len;
				const FVector2D N(T.Y, -T.X);
				const int32 Num = FMath::Max(2, FMath::RoundToInt((Len - 1.f) / 1.1f));
				for (int32 K = 0; K <= Num; ++K)
				{
					Ring.Emplace(A + T * (0.5f + (Len - 1.f) * K / Num), N);
				}
				Ring.Emplace(Cn[(S + 1) % 4] - T * 0.146f - FVector2D(-T.Y, T.X) * -0.146f, (N + T).GetSafeNormal());
			}
			auto Covered = [&Plan, R](const FVector2D& P)
			{
				for (int32 K = 0; K < Plan.Num(); ++K)
				{
					if (K != R && P.X > Plan[K].X0 && P.X < Plan[K].X1 && P.Y > Plan[K].Y0 && P.Y < Plan[K].Y1)
					{
						return true;
					}
				}
				return false;
			};
			constexpr int32 Rows = 4;
			const int32 First = B.Vertices.Num();
			for (const TPair<FVector2D, FVector2D>& Pt : Ring)
			{
				const FVector N3 = H.Value.GetRotation().RotateVector(FVector(Pt.Value.X, Pt.Value.Y, 0.f));
				const FVector W0 = H.Value.TransformPosition(FVector(Pt.Key.X * 100.f, Pt.Key.Y * 100.f, 0.f));
				const float Noise = 0.5f + 0.5f * FMath::PerlinNoise2D(FVector2D(W0.X, W0.Y) / 330.f);
				const float G0 = GetGroundHeight(FVector2D(W0.X, W0.Y));
				const float Top = FMath::Max(BaseZ + 10.f + 26.f * Noise, G0 + 14.f);
				const float Reach = 110.f + 110.f * Noise + 1.6f * FMath::Max(0.f, Top - 30.f - G0);
				const FVector W1 = W0 + N3 * Reach;
				const float G1 = GetGroundHeight(FVector2D(W1.X, W1.Y)) - 5.f;
				for (int32 K = 0; K < Rows; ++K)
				{
					const float U = K / (float)(Rows - 1);
					const float F = (1.f - U) * (1.f - U);          // hollow profile, like blown soil
					const FVector P = FVector(W0 + N3 * FMath::Lerp(-22.f, Reach, U)) * FVector(1.f, 1.f, 0.f) + FVector(0.f, 0.f, G1 + (Top - G1) * F);
					const float Slope = 2.f * (1.f - U) * (Top - G1) / FMath::Max(Reach, 1.f);
					B.AddVertex(P, (FVector::UpVector + N3 * Slope).GetSafeNormal(), FVector2D(P.X, P.Y) / 1000.f, Vc, FVector::ForwardVector);
				}
			}
			for (int32 K = 0; K < Ring.Num(); ++K)
			{
				const int32 J = (K + 1) % Ring.Num();
				if (Covered(Ring[K].Key + Ring[K].Value * 0.25f) || Covered(Ring[J].Key + Ring[J].Value * 0.25f))
				{
					continue;
				}
				for (int32 Row = 0; Row + 1 < Rows; ++Row)
				{
					B.AddQuad(First + K * Rows + Row, First + J * Rows + Row, First + J * Rows + Row + 1, First + K * Rows + Row + 1, FVector::UpVector);
				}
			}
		}
	}
	if (!B.IsEmpty())
	{
		if (UProceduralMeshComponent* M = NewMesh(TEXT("TownBanks"), false))
		{
			M->SetCastShadow(false);
			M->LDMaxDrawDistance = 30000.f;
			M->SetCachedMaxDrawDistance(30000.f);
			B.Commit(M, 0, false, GroundMat);
		}
	}
	UE_LOG(LogApex, Log, TEXT("ApexScenery: town: %d adobe buildings (%d swapped for a sister mesh), %d bank triangles."), Placed.Num(), Moves.Num(), B.Triangles.Num() / 3);
}

void AApexScenery::BuildCanyon(const AApexTrack* Track)
{
	using namespace ApexSceneryTuning;
	const FVector Up = FVector::UpVector;
	if (RockMats.Num() < 3)
	{
		return;
	}
	// Sandstone strata palette (ApexCanyonRock::EStrataMat 3..8), appended once after the three shared kit rocks.
	if (RockMats.Num() == 3)
	{
		const FLinearColor Rock = Layout->Theme.RockColor;
		const FLinearColor Ground = Layout->Theme.GroundColor;
		RockMats.Add(MakePaintMat(FLinearColor(0.72f, 0.48f, 0.3f), 0.f, 0.9f));                                 // Buff: pale hard band
		RockMats.Add(MakePaintMat(Rock * FLinearColor(0.7f, 0.5f, 0.55f), 0.f, 0.93f));                         // DeepRed
		RockMats.Add(MakePaintMat(FLinearColor(0.16f, 0.07f, 0.075f), 0.f, 0.95f));                             // Shale: purple-brown
		RockMats.Add(MakePaintMat(FLinearColor::LerpUsingHSV(Rock, FLinearColor(0.6f, 0.26f, 0.06f), 0.6f), 0.f, 0.9f)); // Orange
		RockMats.Add(MakePaintMat(FLinearColor(0.13f, 0.065f, 0.045f), 0.f, 0.85f));                           // Varnish: dark caprock
		RockMats.Add(MakePaintMat(FLinearColor::LerpUsingHSV(Rock, Ground, 0.65f) * 1.05f, 0.f, 0.95f));        // Talus
	}

	// The low sun rakes straight down the start straight (it sits behind the grid), so nothing tall may stand in the
	// sun-ward corridor behind the start: a mesa there drops the whole grid, gantry and grandstands into shadow.
	const FApexTrackTheme& Th = Layout->Theme;
	const float SunEl = FMath::DegreesToRadians(FMath::Clamp(Th.SunElevationDeg, 1.f, 89.f));
	const float SunAz = FMath::DegreesToRadians(Th.SunAzimuthDeg);
	const FVector2D ToSun2D = -FVector2D(FMath::Cos(SunAz), FMath::Sin(SunAz));   // azimuth is the direction light travels
	const float TanEl = FMath::Tan(SunEl);
	TArray<FVector, TInlineAllocator<64>> StartProbes;
	if (Track->GetNumRoads() > 0 && Track->GetRoad(0).Length > 0.f)
	{
		const float RoadLen = Track->GetRoad(0).Length;
		for (float D = -20000.f; D <= 35000.f; D += 2500.f)
		{
			for (const float Lat : { -6000.f, 0.f, 6000.f })
			{
				StartProbes.Add(Track->GetRoadTransform(0, FMath::Fmod(D + RoadLen, RoadLen), Lat).GetLocation());
			}
		}
	}
	auto ShadesStart = [&StartProbes, &ToSun2D, TanEl](const FVector2D& P, float Reach, float TopZ) -> bool
	{
		for (const FVector& Sp : StartProbes)
		{
			const FVector2D V = P - FVector2D(Sp.X, Sp.Y);
			const float Along = (float)FVector2D::DotProduct(V, ToSun2D);
			const float Across = FMath::Abs((float)FVector2D::CrossProduct(V, ToSun2D));
			if (Along < -Reach || Across > Reach + 2000.f)
			{
				continue;
			}
			// Height of the probe's sun ray where it first meets the mass's footprint, with a 10 m margin.
			if (TopZ > (float)Sp.Z + FMath::Max(Along - Reach, 0.f) * TanEl - 1000.f)
			{
				return true;
			}
		}
		return false;
	};

	// The Solar Canyon desert kit (cliff walls, arch, buttes, hoodoos, boulders, flora, ground decals) goes first;
	// every part it could not place from imported meshes keeps its procedural version below.
	UApexAssetRegistry* CanyonRegistry = UApexAssetRegistry::Get(this);
	UMaterialInterface* StrataNear = FApexCanyonKit::StrataMaterial(CanyonRegistry, false);
	auto RockMatAt = [this, StrataNear](int32 Mi) -> UMaterialInterface*
	{
		return StrataNear ? StrataNear : RockMats[RockMats.IsValidIndex(Mi) ? Mi : Mi % 3].Get();
	};
	FApexCanyonKitResult KitResult;
	{
		FApexCanyonKit CanyonKit(MakeWorldContext(Track), Ravines, WallThickness, [this](const FVector2D& P) { return WashOnGround(P); });
		TArray<FTransform> TownHouses;
		DressTown(TownHouses);
		KitResult = CanyonKit.Build(ShadesStart, TownHouses);
	}

	// 1. Cliff blocks on the outer side of each shortcut: the ledge road runs along a cliff face.
	for (int32 R = 1; R < Track->GetNumRoads() && !KitResult.bShortcutWalls; ++R)
	{
		const FApexTrackRoad& Road = Track->GetRoad(R);
		if (Road.Samples.Num() < 2)
		{
			continue;
		}
		const float Side = Road.Side >= 0.f ? 1.f : -1.f;
		for (float D = Road.Length * 0.12f; D < Road.Length * 0.88f; D += Rng.FRandRange(3000.f, 4500.f))
		{
			const int32 I = FMath::Clamp(FMath::RoundToInt(D / FMath::Max(Road.Spacing, 1.f)), 0, Road.Samples.Num() - 1);
			const FApexTrackSample& S = Road.Samples[I];
			const FVector2D P2(S.Location.X, S.Location.Y);
			const FVector2D R2 = FVector2D(S.Right.X, S.Right.Y).GetSafeNormal();
			const FVector2D F2 = FVector2D(S.Forward.X, S.Forward.Y).GetSafeNormal();
			const float Depth = Rng.FRandRange(3000.f, 5500.f);
			const float Len = Rng.FRandRange(3500.f, 5500.f);
			const FVector2D C = P2 + R2 * (Side * (S.HalfWidth + WallThickness + Rng.FRandRange(500.f, 1200.f) + Depth * 0.5f));
			const float YawJ = FMath::DegreesToRadians(Rng.FRandRange(-8.f, 8.f));
			const FVector2D Fj(F2.X * FMath::Cos(YawJ) - F2.Y * FMath::Sin(YawJ), F2.X * FMath::Sin(YawJ) + F2.Y * FMath::Cos(YawJ));
			if (!FootprintClear(C, Fj, Len * 0.5f, Depth * 0.5f, 300.f))
			{
				continue;
			}
			TryOccupy(C, 0.5f * FMath::Sqrt(Len * Len + Depth * Depth));   // overlapping cliff blocks are fine
			const float Top = (float)S.Location.Z + Rng.FRandRange(2500.f, 7000.f);
			const float GZ = GetGroundHeight(C) - 600.f;
			const float Hh = Top - GZ;
			// Strata cliff: local +Y points away from the road and nothing crosses the road face (KeepOutNegY).
			ApexCanyonRock::FMassSpec Spec;
			Spec.Center = C;
			const FVector2D Ax = Side > 0.f ? Fj : -Fj;
			Spec.YawRad = FMath::Atan2((float)Ax.Y, (float)Ax.X);
			Spec.HalfX = Len * 0.5f;
			Spec.HalfY = Depth * 0.5f;
			Spec.GroundZ = GZ + 600.f;
			Spec.BaseZ = GZ;
			Spec.Height = Hh + 350.f;
			Spec.bCollision = true;
			Spec.bCollideAllLayers = true;
			Spec.bPinnacles = false;
			Spec.KeepOutNegY = Depth * 0.5f;
			ApexCanyonRock::BuildMass(Rng, Spec, [this, &RockMatAt](int32 Shape, int32 Mat, const FTransform& X, bool bColl)
			{
				AddMesh(Shape == 1 ? SphereMesh.Get() : CubeMesh.Get(), RockMatAt(Mat), X, bColl, true);
			});
		}
	}

	// 2. Hoodoo pillars framing each jump ravine.
	const TArray<FApexSceneryRavine> NoRavines;
	for (const FApexSceneryRavine& Rv : KitResult.bRavineHoodoos ? NoRavines : Ravines)
	{
		const FVector2D Rt(-Rv.Fwd.Y, Rv.Fwd.X);
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			for (int32 End = -1; End <= 1; End += 2)
			{
				const FVector2D P = Rv.Center + Rt * (Side * (Rv.RoadHalfWidth + WallThickness + Rng.FRandRange(2200.f, 3200.f))) + Rv.Fwd * (End * Rv.HalfLength * 0.5f);
				if (RoadClearance(P, 4000.f) < 1500.f)
				{
					continue;
				}
				TryOccupy(P, 800.f);
				const float Base = GetGroundHeight(P) - 300.f;
				const float Top = Rv.RoadZ + Rng.FRandRange(1500.f, 3500.f);
				const float H = Top - Base;
				const float Fr[3] = { 0.45f, 0.4f, 0.15f };
				const float Dia[3] = { 900.f, 680.f, 1050.f };
				// Each section is two square blocks yawed ~45 deg apart (a rough eight-sided column) in strata colours,
				// with a pale hard band at the neck and a dark caprock wider than the neck.
				auto RockAt = [&RockMatAt](int32 Mi) { return RockMatAt(Mi); };
				const float Yaw0 = Rng.FRandRange(0.f, 90.f);
				float Z = Base;
				for (int32 K = 0; K < 3; ++K)
				{
					const float Hs = H * Fr[K];
					const float Half = Dia[K] * 0.5f * Rng.FRandRange(0.85f, 1.15f) * 0.86f;
					const int32 Mi = K == 2 ? (int32)ApexCanyonRock::Varnish : ApexCanyonRock::SoftMatAt(Z + Hs * 0.5f);
					for (int32 Q = 0; Q < 2; ++Q)
					{
						const FRotator Rq(0.f, Yaw0 + Q * Rng.FRandRange(38.f, 52.f), 0.f);
						AddMesh(CubeMesh, RockAt(Mi), FTransform(Rq, To3(P, Z + Hs * 0.5f), FVector(2.f * Half * Rng.FRandRange(0.9f, 1.f) / 100.f, 2.f * Half / 100.f, (Hs + 10.f) / 100.f)),
							K == 0 && Q == 0, true);
					}
					if (K == 0)
					{
						AddMesh(CubeMesh, RockAt(ApexCanyonRock::Buff), FTransform(FRotator(0.f, Yaw0 + 20.f, 0.f), To3(P, Z + Hs - 60.f), FVector(2.f * Half * 1.06f / 100.f, 2.f * Half * 1.06f / 100.f, 1.6f)), false, true);
					}
					Z += Hs;
				}
			}
		}
	}

	// 3. Mesas and buttes between the road and the canyon walls.
	// The kit's ring buttes (or imported mesas) take the mid band; procedural mesas fill it only without them.
	int32 Placed = 0;
	const int32 MidMesas = (KitResult.bButtes || KitResult.bMesas) ? 0 : 50;
	for (int32 A = 0; A < 900 && Placed < MidMesas; ++A)
	{
		const FVector2D P(Rng.FRandRange((float)TerrainBounds.Min.X + 5000.f, (float)TerrainBounds.Max.X - 5000.f),
			Rng.FRandRange((float)TerrainBounds.Min.Y + 5000.f, (float)TerrainBounds.Max.Y - 5000.f));
		const float Dist = CoarseDistAt(P);
		if (Dist < 9000.f || Dist > 80000.f)
		{
			continue;
		}
		const float Rad = Rng.FRandRange(2500.f, 8000.f) * (0.6f + Dist / 80000.f);
		const float MesaH = Rng.FRandRange(3000.f, 9000.f) + Dist * 0.12f;
		if (Dist < Rad + 6000.f || RoadClearance(P, Rad + 7000.f) < Rad + 5000.f || ShadesStart(P, Rad * 1.25f, GetGroundHeight(P) + MesaH)
			|| !TryOccupy(P, Rad + 1500.f))
		{
			continue;
		}
		AddMesa(P, Rad, MesaH, Rng.FRand() < 0.35f, false, Dist < 30000.f);
		++Placed;
	}
	// Far mesas on the horizon ring (no collision, no shadows).
	const FVector2D Center = TerrainBounds.GetCenter();
	const float Rh = 0.5f * (float)TerrainBounds.GetSize().Size();
	for (int32 i = 0; i < ((KitResult.bMesas || KitResult.bFarMesas) ? 0 : 45); ++i)
	{
		const float Ang = Rng.FRandRange(0.f, 2.f * UE_PI);
		const FVector2D P = Center + FVector2D(FMath::Cos(Ang), FMath::Sin(Ang)) * (Rh + Rng.FRandRange(5000.f, 250000.f));
		if (TerrainBounds.IsInside(P) && CoarseDistAt(P) < 60000.f)
		{
			continue;
		}
		AddMesa(P, Rng.FRandRange(8000.f, 30000.f), Rng.FRandRange(16000.f, 42000.f), Rng.FRand() < 0.3f, true, false);
	}

	// 4. Rocks, denser near the road (but never on it).
	Placed = 0;
	for (int32 A = 0; A < 4000 && Placed < (KitResult.bBoulders ? 0 : 650); ++A)
	{
		const FVector2D P(Rng.FRandRange((float)TerrainBounds.Min.X, (float)TerrainBounds.Max.X), Rng.FRandRange((float)TerrainBounds.Min.Y, (float)TerrainBounds.Max.Y));
		const float Dist = CoarseDistAt(P);
		if (Dist < 1000.f || Dist > 45000.f || Rng.FRand() > FMath::Exp(-Dist / 14000.f))
		{
			continue;
		}
		const float Size = Rng.FRandRange(80.f, 650.f);
		if (IsOccupied(P) || RoadClearance(P, Size + 2500.f) < Size + 500.f)
		{
			continue;
		}
		const float GZ = GetGroundHeight(P);
		const FVector Scale(Size / 100.f, Size * Rng.FRandRange(0.6f, 1.2f) / 100.f, Size * Rng.FRandRange(0.35f, 0.8f) / 100.f);
		const FRotator Rot(Rng.FRandRange(-12.f, 12.f), Rng.FRandRange(0.f, 360.f), Rng.FRandRange(-12.f, 12.f));
		UStaticMesh* Mesh = Rng.FRand() < 0.7f ? SphereMesh.Get() : CubeMesh.Get();
		AddMesh(Mesh, RockMatAt(Rng.RandRange(0, 2)), FTransform(Rot, FVector(P.X, P.Y, GZ + Scale.Z * 20.f), Scale), false, true, 60000.f);
		++Placed;
	}

	// 5. Saguaro-style cacti.
	Placed = 0;
	for (int32 A = 0; A < 3000 && Placed < (KitResult.bFlora ? 0 : 240); ++A)
	{
		const FVector2D P(Rng.FRandRange((float)TerrainBounds.Min.X, (float)TerrainBounds.Max.X), Rng.FRandRange((float)TerrainBounds.Min.Y, (float)TerrainBounds.Max.Y));
		const float Dist = CoarseDistAt(P);
		if (Dist < 1200.f || Dist > 30000.f || Rng.FRand() > FMath::Exp(-Dist / 12000.f))
		{
			continue;
		}
		if (IsOccupied(P) || RoadClearance(P, 3000.f) < 700.f)
		{
			continue;
		}
		const float GZ = GetGroundHeight(P);
		const float H = Rng.FRandRange(350.f, 850.f);
		const float Dm = Rng.FRandRange(55.f, 85.f);
		AddCylinder(CactusMat, FVector(P.X, P.Y, GZ + H * 0.5f - 30.f), Up, Dm, H, false, true, 45000.f);
		AddMesh(SphereMesh, CactusMat, FTransform(FQuat::Identity, FVector(P.X, P.Y, GZ + H - 30.f), FVector(Dm / 100.f)), false, true, 45000.f);
		const int32 Arms = Rng.RandRange(0, 2);
		for (int32 K = 0; K < Arms; ++K)
		{
			const float Yaw = Rng.FRandRange(0.f, 2.f * UE_PI);
			const FVector Dir(FMath::Cos(Yaw), FMath::Sin(Yaw), 0.f);
			const FVector Joint(P.X, P.Y, GZ + H * Rng.FRandRange(0.35f, 0.65f));
			const float Reach = 90.f + Dm * 0.5f;
			const float Rise = Rng.FRandRange(120.f, 280.f);
			AddCylinder(CactusMat, Joint + Dir * (Reach * 0.5f), Dir, Dm * 0.7f, Reach, false, true, 45000.f);
			AddCylinder(CactusMat, Joint + Dir * Reach + Up * (Rise * 0.5f), Up, Dm * 0.7f, Rise, false, true, 45000.f);
			AddMesh(SphereMesh, CactusMat, FTransform(FQuat::Identity, Joint + Dir * Reach + Up * Rise, FVector(Dm * 0.7f / 100.f)), false, true, 45000.f);
		}
		++Placed;
	}
}

// =================================================================================================== both themes

void AApexScenery::BuildLightPoles(const AApexTrack* Track)
{
	using namespace ApexSceneryTuning;
	const bool bNight = Layout->Theme.bNight;
	const float Spacing = bNight ? 5000.f : 8000.f;
	const float Lap = Track->GetLapLength();
	const FVector Up = FVector::UpVector;
	int32 Count = 0;
	for (int32 R = 0; R < Track->GetNumRoads(); ++R)
	{
		const FApexTrackRoad& Road = Track->GetRoad(R);
		if (Road.Samples.Num() < 2)
		{
			continue;
		}
		for (float D = Spacing * 0.5f; D < Road.Length - 100.f; D += Spacing)
		{
			const int32 I = FMath::Clamp(FMath::RoundToInt(D / FMath::Max(Road.Spacing, 1.f)), 0, Road.Samples.Num() - 1);
			const FApexTrackSample& S = Road.Samples[I];
			if (!S.bRoad || S.bTunnel)
			{
				continue;
			}
			if (R == 0 && FMath::Min(D, Lap - D) < 4500.f)
			{
				continue;   // start gantry
			}
			if (NearTrackFeature(Track, R, S.Distance, 2500.f))
			{
				continue;
			}
			// Inside of corners (the track's chevron boards sit on the outside wall); alternate on straights.
			float Side = FMath::Abs(S.Curvature) > 1.f / 40000.f ? (S.Curvature > 0.f ? 1.f : -1.f) : ((Count & 1) ? 1.f : -1.f);
			++Count;
			bool bWall = Side > 0.f ? S.bWallR : S.bWallL;
			if (!bWall)
			{
				Side = -Side;
				bWall = Side > 0.f ? S.bWallR : S.bWallL;
			}
			if (!bWall)
			{
				continue;
			}
			const float WallH = Side > 0.f ? S.WallHeightR : S.WallHeightL;
			const FVector Top = S.Location + S.Right * (Side * (S.HalfWidth + WallThickness * 0.5f)) + S.Up * WallH;
			const FVector In = -FVector(S.Right.X, S.Right.Y, 0.f).GetSafeNormal() * Side;
			const float PoleH = 950.f;
			AddCylinder(DarkMat, Top + Up * (PoleH * 0.5f), Up, 26.f, PoleH, false, true);
			const FVector ArmStart = Top + Up * (PoleH - 20.f);
			const FVector ArmEnd = ArmStart + In * 280.f + Up * 25.f;
			AddBeam(DarkMat, ArmStart, ArmEnd, 16.f, false, false);
			const FVector Head = ArmEnd - Up * 12.f;
			AddBox(LampMat, Head, In, Up, FVector(150.f, 50.f, 14.f), false, false);
			AddBox(GlowMats[Count % 2], Top + Up * 300.f, In, Up, FVector(34.f, 34.f, 25.f), false, false);

			// Real lights only around the start line (the grid); the rest of the lap is emissive.
			if (R == 0 && NumPointLights < MaxPointLights && FMath::Min(D, Lap - D) < 25000.f)
			{
				UPointLightComponent* PL = NewObject<UPointLightComponent>(this, MakeUniqueObjectName(this, UPointLightComponent::StaticClass(), FName(TEXT("PoleLight"))));
				if (PL)
				{
					PL->SetupAttachment(Root);
					PL->SetMobility(EComponentMobility::Movable);
					PL->IntensityUnits = ELightUnits::Candelas;   // UE-API-CHECK: ULocalLightComponent::IntensityUnits
					PL->Intensity = bNight ? 1600.f : 600.f;
					PL->AttenuationRadius = 2800.f;
					PL->SourceRadius = 40.f;
					PL->SetLightColor(FLinearColor(1.f, 0.85f, 0.68f));
					PL->SetCastShadows(false);
					PL->SetWorldLocation(Head - Up * 40.f);
					PL->RegisterComponent();
					AddInstanceComponent(PL);
					Generated.Add(PL);
					++NumPointLights;
				}
			}
		}
	}
}

void AApexScenery::BuildRoadsideGlyphs(const AApexTrack* Track)
{
	using namespace ApexSceneryTuning;
	const FApexTrackRoad& Main = Track->GetRoad(0);
	if (Main.Samples.Num() < 2)
	{
		return;
	}
	const bool bHarbor = Layout->Style == EApexSceneryStyle::Harbor;
	const float Spacing = bHarbor ? 26000.f : 19000.f;
	const FVector Up = FVector::UpVector;
	int32 Count = 0;
	for (float D = 9000.f; D < Main.Length - 9000.f; D += Spacing * Rng.FRandRange(0.8f, 1.2f))
	{
		const int32 I = FMath::Clamp(FMath::RoundToInt(D / FMath::Max(Main.Spacing, 1.f)), 0, Main.Samples.Num() - 1);
		const FApexTrackSample& S = Main.Samples[I];
		if (!S.bRoad || S.bTunnel || NearTrackFeature(Track, 0, S.Distance, 4000.f))
		{
			continue;
		}
		// Outside of corners, where the eye goes; alternate on straights.
		const float Side = FMath::Abs(S.Curvature) > 1.f / 50000.f ? (S.Curvature > 0.f ? -1.f : 1.f) : ((Count++ & 1) ? 1.f : -1.f);
		const FVector2D P2(S.Location.X, S.Location.Y);
		const FVector2D R2 = FVector2D(S.Right.X, S.Right.Y).GetSafeNormal();
		const FVector2D F2 = FVector2D(S.Forward.X, S.Forward.Y).GetSafeNormal();
		const float Size = Rng.FRandRange(600.f, 1000.f);
		const FVector2D C = P2 + R2 * (Side * (S.HalfWidth + WallThickness + 900.f + Size * 0.5f));
		if (InWater(C, 500.f) || !TerrainBounds.IsInside(C))
		{
			continue;
		}
		const float GZ = GetGroundHeight(C);
		if ((float)S.Location.Z - GZ > 1200.f)
		{
			continue;   // road on a viaduct here: a board on 15 m stilts would look silly
		}
		if (RoadClearance(C, Size + 3000.f) < Size * 0.55f + 500.f || !TryOccupy(C, Size * 0.6f))
		{
			continue;
		}
		// Face oncoming traffic, toed 20 degrees toward the road.
		const FVector2D N2 = (-F2 * 0.94f + (-R2 * Side) * 0.34f).GetSafeNormal();
		const FVector N = To3(N2);
		const FVector U = FVector::CrossProduct(Up, N).GetSafeNormal();
		const float CenterZ = FMath::Max(GZ, (float)S.Location.Z) + 350.f + Size * 0.5f;
		for (int32 K = -1; K <= 1; K += 2)
		{
			const FVector Post = To3(C, (GZ + CenterZ) * 0.5f) + U * (K * Size * 0.35f);
			AddCylinder(DarkMat, Post, Up, 30.f, CenterZ - GZ + 100.f, false, true);
		}
		AddGlyph(To3(C, CenterZ), N, Size, Rng.RandRange(0, 7), Rng.RandRange(0, 2), true);
	}
}

// =================================================================================================== world pass: context + queries

bool AApexScenery::SetPiecesPlaceTrackDressing(const AApexTrack* Track)
{
	// BuildForTrack always runs FApexSetPieces::Build, which places the imported StartGantry (both tracks) and
	// TunnelPortal meshes (neon_harbor's bay tunnel) for the tracks it authors pieces for (see FApexSetPieces::Build).
	const FApexTrackLayout* L = Track ? Track->GetLayout() : nullptr;
	return L && (L->Id == FName(TEXT("neon_harbor")) || L->Id == FName(TEXT("solar_canyon")));
}

FApexWorldContext AApexScenery::MakeWorldContext(const AApexTrack* Track)
{
	FApexWorldContext Ctx;
	Ctx.Track = Track;
	Ctx.Layout = Layout;
	Ctx.Registry = UApexAssetRegistry::Get(this);
	Ctx.Query = this;
	Ctx.Sink = this;
	Ctx.Kit = this;
	Ctx.Anchors = &Anchors;
	Ctx.Density = ApexWorldFlags::GetWorldDensity();
	Ctx.bNight = Layout ? Layout->Theme.bNight : true;
	bNightTrack = Ctx.bNight;
	// A string hash (not the FName index) so the seed is the same in every run, editor or packaged.
	Ctx.TrackSeed = Layout ? FCrc::StrCrc32(*Layout->Id.ToString().ToLower()) : 0u;
	return Ctx;
}

float AApexScenery::GroundHeight(const FVector2D& XY) const
{
	return GetGroundHeight(XY);
}

bool AApexScenery::NearTrackFeature(int32 Road, float Distance, float Margin) const
{
	const AApexTrack* Track = BuiltTrack.Get();
	if (!Track || Road < 0 || Road >= Track->GetNumRoads())
	{
		return false;
	}
	return NearTrackFeature(Track, Road, Distance, Margin);
}

float AApexScenery::GetWaterZ() const
{
	if (!Layout || Layout->WaterRects.Num() == 0)
	{
		return -10000000.f;
	}
	return Layout->WaterZ;
}

void AApexScenery::GetQuayEdge(TArray<FVector2D>& OutPoints, TArray<FVector2D>& OutLandNormals) const
{
	OutPoints.Reset(QuaySpots.Num());
	OutLandNormals.Reset(QuaySpots.Num());
	for (const FApexSceneryQuaySpot& Q : QuaySpots)
	{
		OutPoints.Add(Q.P);
		OutLandNormals.Add(Q.LandNormal);
	}
}

void AApexScenery::BuildFlightEnvelopes(const AApexTrack* Track)
{
	// One envelope per jump / roll / kicker: [ramp start, landing end] along its road, the road half width + 4 m
	// either side, and from 2 m under to 25 m over the higher of the lip and the local road (a superset of the
	// contract's lip-Z band, so nothing solid sits on a ramp that climbs to the lip).
	FlightEnvelopes.Reset();
	for (const FApexTrackFeature& F : Track->GetFeatures())
	{
		float D0 = 0.f, D1 = 0.f;
		switch (F.Type)
		{
		case EApexTrackFeatureType::BigJump:
			D0 = F.Distance - F.Length;
			D1 = F.Distance + F.Gap + F.LandingLength;
			break;
		case EApexTrackFeatureType::BarrelRoll:
		case EApexTrackFeatureType::Kicker:
			D0 = F.Distance - F.Length;
			D1 = F.Distance + 4000.f + F.ObstacleLength;   // same flight reach NearTrackFeature uses
			break;
		default:
			continue;
		}
		if (F.Road < 0 || F.Road >= Track->GetNumRoads())
		{
			continue;
		}
		const FApexTrackRoad& Road = Track->GetRoad(F.Road);
		if (Road.Samples.Num() < 2)
		{
			continue;
		}
		const float LipZ = (float)Track->GetRoadTransform(F.Road, F.Distance, F.Lateral).GetLocation().Z + F.Height;
		FApexSceneryFlightEnvelope Env;
		const int32 Steps = FMath::Max(1, FMath::CeilToInt((D1 - D0) / Env.Step));
		const float Step = (D1 - D0) / (float)Steps;
		Env.Step = Step;
		for (int32 K = 0; K <= Steps; ++K)
		{
			const float D = D0 + Step * K;
			const FTransform X = Track->GetRoadTransform(F.Road, D);
			const FVector L = X.GetLocation();
			const FVector R = X.GetRotation().GetRightVector();
			const int32 Idx = FMath::Clamp(FMath::RoundToInt(D / FMath::Max(Road.Spacing, 1.f)), 0, Road.Samples.Num() - 1);
			FApexSceneryFlightEnvelope::FSample S;
			S.P = FVector2D(L.X, L.Y);
			S.Right2D = FVector2D(R.X, R.Y).GetSafeNormal();
			if (S.Right2D.IsNearlyZero())
			{
				S.Right2D = FVector2D(0.f, 1.f);
			}
			S.HalfLateral = Road.Samples[Idx].HalfWidth + 400.f + FMath::Abs(F.Lateral);
			S.ZLo = FMath::Min((float)L.Z, LipZ) - 200.f;
			S.ZHi = FMath::Max((float)L.Z, LipZ) + 2500.f;
			Env.Samples.Add(S);
			Env.Bounds += S.P + S.Right2D * S.HalfLateral;
			Env.Bounds += S.P - S.Right2D * S.HalfLateral;
		}
		if (Env.Samples.Num() > 0)
		{
			FlightEnvelopes.Add(MoveTemp(Env));
		}
	}
}

bool AApexScenery::InFlightEnvelope(const FVector& P, float Radius) const
{
	const FVector2D P2(P.X, P.Y);
	const float R = FMath::Max(Radius, 0.f);
	for (const FApexSceneryFlightEnvelope& Env : FlightEnvelopes)
	{
		if (P2.X < Env.Bounds.Min.X - R || P2.X > Env.Bounds.Max.X + R || P2.Y < Env.Bounds.Min.Y - R || P2.Y > Env.Bounds.Max.Y + R)
		{
			continue;
		}
		// Each sample covers a slab half a step either side of it along the road.
		const float HalfStep = Env.Step * 0.5f + R;
		for (const FApexSceneryFlightEnvelope::FSample& S : Env.Samples)
		{
			const FVector2D Off = P2 - S.P;
			const FVector2D Fwd(S.Right2D.Y, -S.Right2D.X);
			if (FMath::Abs((float)FVector2D::DotProduct(Off, Fwd)) > HalfStep)
			{
				continue;
			}
			if (FMath::Abs((float)FVector2D::DotProduct(Off, S.Right2D)) > S.HalfLateral + R)
			{
				continue;
			}
			if (P.Z + R >= S.ZLo && P.Z - R <= S.ZHi)
			{
				return true;
			}
		}
	}
	return false;
}

// =================================================================================================== world pass: instance sink

void AApexScenery::Add(const FApexDrawKey& Key, const FApexInstanceDesc& Inst)
{
	if (!Key.Mesh)
	{
		return;
	}
	WorldSink.FindOrAdd(Key).Add(Inst);
}

void AApexScenery::CutFields(UStaticMeshComponent* C, float SizeCm) const
{
	// On the canyon the distance fields only carry the sun's shadows from 400 m out: a rock wall or a mesa matters there, a
	// boulder, a house or one of Lumen's hidden stand-ins does not, and each instance is culled and traced every frame.
	static const IConsoleVariable* FullGI = IConsoleManager::Get().FindConsoleVariable(TEXT("apex.World.FullGI"));
	const bool bLumen = FullGI && FullGI->GetInt() == 1;
	const float MinSize = CVarCanyonFieldSize.GetValueOnGameThread() * 100.f;
	if (!bNightTrack && !bLumen && SizeCm < MinSize && C->bAffectDistanceFieldLighting)
	{
		C->bAffectDistanceFieldLighting = false;
		C->ComponentTags.Add(TEXT("FieldsCut"));   // apex.Canyon.Fields 1 cut puts them back for a cost A/B
	}
}

void AApexScenery::ConfigureWorldComponent(UStaticMeshComponent* C, const FApexDrawKey& Key) const
{
	C->SetStaticMesh(Key.Mesh);
	C->SetCanEverAffectNavigation(false);
	C->SetCastShadow(Key.bShadow);
	if (Key.bCollision)
	{
		C->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		C->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);   // the chase camera never snags on props
	}
	else
	{
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	C->SetGenerateOverlapEvents(false);
	if (Key.ForcedLod > 0)
	{
		C->SetForcedLodModel(Key.ForcedLod);
	}
	if (!Key.bLumen)
	{
		C->bAffectDistanceFieldLighting = false;
		C->bAffectDynamicIndirectLighting = false;
	}
	CutFields(C, Key.Mesh->GetBounds().BoxExtent.GetMax() * 2.f);
	if (Key.Material0)
	{
		C->SetMaterial(0, Key.Material0);
	}
	else if (UApexAssetRegistry* Registry = UApexAssetRegistry::Get(this))
	{
		Registry->ApplySlotMaterials(C, Key.Group);
	}
	// Billboard screens: only the invented ads (some imported ad textures carry real brand names).
	ApexSignage::ApplyApprovedAds(C);
	// By day the neon tubes along the grandstand roofs are off: pale painted trim.
	if (DayTrimMat && Key.Mesh->GetName().StartsWith(TEXT("SM_Roadside_Grandstand_")))
	{
		const TArray<FName> Slots = C->GetMaterialSlotNames();
		for (int32 I = 0; I < Slots.Num(); ++I)
		{
			if (Slots[I].ToString().Contains(TEXT("Neon")))
			{
				C->SetMaterial(I, DayTrimMat);
			}
		}
	}
}

UStaticMeshComponent* AApexScenery::AddMovable(const FApexDrawKey& Key, const FTransform& Xform)
{
	if (!Key.Mesh)
	{
		return nullptr;
	}
	UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this, MakeUniqueObjectName(this, UStaticMeshComponent::StaticClass(), FName(TEXT("WorldMovable"))));
	if (!C)
	{
		return nullptr;
	}
	C->SetMobility(EComponentMobility::Movable);
	ConfigureWorldComponent(C, Key);
	// Turning things (rings, rotors) stay out of the distance fields: each one makes the global field re-render every frame.
	C->bAffectDistanceFieldLighting = false;
	if (Key.CullDistance > 0.f)
	{
		C->SetCachedMaxDrawDistance(Key.CullDistance);
		C->LDMaxDrawDistance = Key.CullDistance;
	}
	C->SetupAttachment(Root);
	C->SetWorldTransform(Xform);
	C->RegisterComponent();
	AddInstanceComponent(C);
	Generated.Add(C);
	++NumMovables;
	return C;
}

void AApexScenery::FlushWorldSink()
{
	using namespace ApexSceneryTuning;
	int32 NumComps = 0, NumHism = 0, NumInstances = 0, NumColliding = 0;
	for (TPair<FApexDrawKey, TArray<FApexInstanceDesc>>& It : WorldSink)
	{
		const FApexDrawKey& Key = It.Key;
		const TArray<FApexInstanceDesc>& Insts = It.Value;
		if (!Key.Mesh || Insts.Num() == 0)
		{
			continue;
		}
		// HISM (per-cluster culling + LOD) only pays off for many instances of a non-Nanite mesh with real LODs.
		// So it does for a few pieces of rock 40 m and more across, spread over the whole map: a plain ISM draws them all at one LOD.
		const bool bBigRock = Key.Mesh->GetNumLODs() >= 3 && Insts.Num() > 2 && (Key.Group == TEXT("environment_canyon_cliffs") || Key.Group == TEXT("environment_canyon_mesas"));
		const bool bHism = !Key.Mesh->HasValidNaniteData() && Key.Mesh->GetNumLODs() >= 2 && (Insts.Num() > HismMinInstances || bBigRock);
		UInstancedStaticMeshComponent* C = bHism
			? NewObject<UHierarchicalInstancedStaticMeshComponent>(this, MakeUniqueObjectName(this, UHierarchicalInstancedStaticMeshComponent::StaticClass(), FName(TEXT("WorldHISM"))))
			: NewObject<UInstancedStaticMeshComponent>(this, MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), FName(TEXT("WorldISM"))));
		if (!C)
		{
			continue;
		}
		C->SetMobility(EComponentMobility::Static);
		ConfigureWorldComponent(C, Key);
		C->SetNumCustomDataFloats(ApexWorldCD::Num);
		if (Key.CullDistance > 0.f)
		{
			C->SetCullDistances(FMath::RoundToInt(Key.CullDistance * 0.9f), FMath::RoundToInt(Key.CullDistance));
		}
		if (Key.Mesh->GetName().StartsWith(TEXT("SM_Canyon_Decal_Verge")))
		{
			C->SetTranslucentSortPriority(5);   // sand lies on the painted lines and the road ribbon's own edge, not under them
		}
		C->SetupAttachment(Root);
		C->RegisterComponent();
		AddInstanceComponent(C);
		Generated.Add(C);

		TArray<FTransform> Xforms;
		Xforms.Reserve(Insts.Num());
		for (const FApexInstanceDesc& I : Insts)
		{
			Xforms.Add(I.Xform);
		}
		// UE-API-CHECK: AddInstances(Transforms, bShouldReturnIndices, bWorldSpace[, bUpdateNavigation]) in 5.9.
		C->AddInstances(Xforms, false, true, false);
		for (int32 I = 0; I < Insts.Num(); ++I)
		{
			C->SetCustomData(I, MakeArrayView(Insts[I].CD, ApexWorldCD::Num), false);
		}
		C->MarkRenderStateDirty();

		++NumComps;
		NumHism += bHism ? 1 : 0;
		NumInstances += Insts.Num();
		NumColliding += Key.bCollision ? Insts.Num() : 0;
	}
	WorldSink.Reset();
	if (NumComps > 0 || NumMovables > 0)
	{
		UE_LOG(LogApex, Log, TEXT("ApexScenery: world sink %d comps (%d HISM), %d instances, %d colliding, %d movables."),
			NumComps, NumHism, NumInstances, NumColliding, NumMovables);
	}
	if (NumComps > BudgetComponents || NumColliding > BudgetColliding)
	{
		UE_LOG(LogApex, Warning, TEXT("ApexScenery: world sink over budget (%d/%d components, %d/%d colliding instances)."),
			NumComps, BudgetComponents, NumColliding, BudgetColliding);
	}
}

// =================================================================================================== world pass: procedural kit

UMaterialInterface* AApexScenery::KitMaterial(int32 MatId) const
{
	auto Pick = [](const TArray<TObjectPtr<UMaterialInterface>>& Arr, int32 I) -> UMaterialInterface*
	{
		return Arr.Num() > 0 ? Arr[FMath::Clamp(I, 0, Arr.Num() - 1)].Get() : nullptr;
	};
	UMaterialInterface* M = nullptr;
	switch (MatId)
	{
	case IApexProceduralKit::Dark:          M = DarkMat; break;
	case IApexProceduralKit::Concrete:      M = ConcreteMat; break;
	case IApexProceduralKit::Crane:         M = CraneMat; break;
	case IApexProceduralKit::GlowPrimary:   M = Pick(GlowMats, 0); break;
	case IApexProceduralKit::GlowSecondary: M = Pick(GlowMats, 1); break;
	case IApexProceduralKit::GlowAccent:    M = Pick(GlowMats, 2); break;
	case IApexProceduralKit::GlowWhite:     M = Pick(GlowMats, 3); break;
	case IApexProceduralKit::Beacon:        M = BeaconMat; break;
	case IApexProceduralKit::Lamp:          M = LampMat; break;
	case IApexProceduralKit::Rock0:         M = Pick(RockMats, 0); break;
	case IApexProceduralKit::Rock1:         M = Pick(RockMats, 1); break;
	case IApexProceduralKit::Rock2:         M = Pick(RockMats, 2); break;
	default:
		// Building0, Building0 + 1, ... cycle through the building paints.
		if (MatId >= IApexProceduralKit::Building0 && BuildingMats.Num() > 0)
		{
			M = BuildingMats[(MatId - IApexProceduralKit::Building0) % BuildingMats.Num()];
		}
		break;
	}
	return M ? M : DarkMat.Get();
}

void AApexScenery::AddBox(int32 MatId, const FVector& Center, const FVector& AxisX, const FVector& AxisZ, const FVector& SizeCm, bool bCollision)
{
	// Emissive pieces cast no shadow (same rule as the existing builders).
	const bool bGlow = MatId >= IApexProceduralKit::GlowPrimary && MatId <= IApexProceduralKit::Lamp;
	AddBox(KitMaterial(MatId), Center, AxisX, AxisZ, SizeCm, bCollision, !bGlow);
}

void AApexScenery::AddCylinder(int32 MatId, const FVector& Center, const FVector& Axis, float Diameter, float Length, bool bCollision)
{
	const bool bGlow = MatId >= IApexProceduralKit::GlowPrimary && MatId <= IApexProceduralKit::Lamp;
	AddCylinder(KitMaterial(MatId), Center, Axis, Diameter, Length, bCollision, !bGlow);
}
