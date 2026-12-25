// NEON APEX — world pass city generator (docs/world-pass-plan.md §4, Agent B).
//
// Coordinates: X east, Y south, Z up (cm). Facing rules from ApexWorldTypes.h: N = Right2D * side points away from
// the road; fronts face local +Y; street-kit curbs face local -Y; props face local +X.
// Every registry lookup may be null: each imported piece has a procedural fallback (kit boxes / engine shapes).
#include "ApexCityGenerator.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexCatalog.h"
#include "ApexTypes.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "TimerManager.h"
#include "Engine/StaticMesh.h"
#include "HAL/IConsoleManager.h"
#include "Engine/StaticMeshSocket.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "StaticMeshResources.h"
#include "UObject/ObjectKey.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/AggregateGeom.h"
#include "Math/RotationMatrix.h"
#include "HAL/PlatformTime.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"

// Named (not anonymous) so it cannot clash with another file's helpers in any build mode.
namespace ApexCityGen
{
	inline FVector To3(const FVector2D& V, float Z = 0.f) { return FVector(V.X, V.Y, Z); }
	inline FVector2D To2(const FVector& V) { return FVector2D(V.X, V.Y); }
	inline FVector2D Flat(const FVector& V) { return FVector2D(V.X, V.Y).GetSafeNormal(); }
	/** UE yaw +90: X -> Y. The right of a forward vector, and local +Y of a yaw. */
	inline FVector2D Rot90(const FVector2D& V) { return FVector2D(-V.Y, V.X); }
	inline FVector2D YawDir(float YawDeg)
	{
		const float R = FMath::DegreesToRadians(YawDeg);
		return FVector2D(FMath::Cos(R), FMath::Sin(R));
	}
	inline FVector2D RotateLocal(const FVector2D& L, float YawDeg)
	{
		const FVector2D X = YawDir(YawDeg);
		return X * L.X + Rot90(X) * L.Y;
	}
	inline float Len2(const FVector2D& V) { return (float)V.Size(); }
	inline float Dot2(const FVector2D& A, const FVector2D& B) { return (float)FVector2D::DotProduct(A, B); }

	inline FName GroupCity() { static const FName N(TEXT("environment_city")); return N; }
	inline FName GroupProps() { static const FName N(TEXT("environment_props")); return N; }

	TAutoConsoleVariable<int32> CVarHarborScreens(
		TEXT("apex.World.HarborScreens"), 1,
		TEXT("Neon Harbor, build: LED screens in the towers' blank sign frames, on end walls and on tower faces. 0 leaves them out (A/B, low end)."),
		ECVF_Default);

	constexpr float SidewalkDepth = 500.f;
	constexpr float SidewalkTop = 18.f;
	constexpr float ShopDepth = 310.f;
	constexpr float CurbGap = 50.f;           // curb line = half width + wall + this
	constexpr float BigDist = 1.0e7f;
	constexpr float ObbCell = 5000.f;

	/** Weight for a landmark seen from distance Dm (metres): peaks 700..2000 m. */
	inline float ViewWeight(float Dm)
	{
		if (Dm < 300.f || Dm > 3500.f)
		{
			return 0.f;
		}
		if (Dm < 700.f)
		{
			return (Dm - 300.f) / 400.f;
		}
		if (Dm <= 2000.f)
		{
			return 1.f;
		}
		return 1.f - (Dm - 2000.f) / 1500.f;
	}

	inline bool StartsWith(const FName& N, const TCHAR* Prefix)
	{
		return N.ToString().StartsWith(Prefix);
	}

	/** Ground beside a road that counts as at grade. Harbor roads run 2..3 m above the natural ground on their own
	 *  embankment (the terrain only reaches road - 60 cm under the road and slopes off past the shoulder), so a
	 *  symmetric +-1.5 m test rejected almost every harbor sample. Viaducts (> 4.5 m up) and cut walls still fail. */
	inline bool AtGrade(float GroundZ, float RoadZ)
	{
		return GroundZ <= RoadZ + 150.f && GroundZ >= RoadZ - 450.f;
	}
}

using namespace ApexCityGen;

// =================================================================================================== lifecycle

FApexCityGenerator::FApexCityGenerator() = default;
FApexCityGenerator::~FApexCityGenerator() = default;

/** apex.City.Show 0|1 [filter] and apex.City.Shadow 0|1 [filter]: hide / show (or drop the shadows of) the imported world meshes
 *  whose path contains the filter, for GPU cost A/B (-ApexPerfAB). */
static void ForWorldMeshes(const TArray<FString>& Args, UWorld* World, TFunctionRef<void(UStaticMeshComponent&, bool)> Fn)
{
	const bool bOn = Args.Num() == 0 || Args[0] != TEXT("0");
	TArray<FString> Filters;   // "Pave|Pit" = either
	if (Args.Num() > 1)
	{
		Args[1].ParseIntoArray(Filters, TEXT("|"));
	}
	for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
	{
		if (It->GetWorld() == World && It->GetStaticMesh())
		{
			const FString Path = It->GetStaticMesh()->GetPathName();
			if (Path.Contains(TEXT("/Imported/environment/")) && !Path.Contains(TEXT("SkyDome")) && (Filters.Num() == 0 || Filters.ContainsByPredicate([&](const FString& F) { return Path.Contains(F); })))
			{
				Fn(**It, bOn);
			}
		}
	}
}
static FAutoConsoleCommandWithWorldAndArgs CmdCityShow(TEXT("apex.City.Show"), TEXT("0/1 [filter]: hide or show world meshes by path."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		ForWorldMeshes(Args, World, [](UStaticMeshComponent& C, bool bOn)
		{
			if (!bOn && C.IsVisible()) { C.ComponentTags.AddUnique(TEXT("CityHidden")); C.SetVisibility(false); }
			else if (bOn && C.ComponentTags.Remove(TEXT("CityHidden")) > 0) { C.SetVisibility(true); }   // only what this command hid
		});
	}));
static FAutoConsoleCommandWithWorldAndArgs CmdCityShadow(TEXT("apex.City.Shadow"), TEXT("0/1 [filter]: shadows of world meshes by path."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		ForWorldMeshes(Args, World, [](UStaticMeshComponent& C, bool bOn)
		{
			if (!bOn && C.CastShadow) { C.ComponentTags.AddUnique(TEXT("CityNoShadow")); C.SetCastShadow(false); }
			else if (bOn && C.ComponentTags.Remove(TEXT("CityNoShadow")) > 0) { C.SetCastShadow(true); }
		});
	}));

/** apex.City.ForceLod <0 = automatic, n = LOD n-1> [filter]: what the distance LODs of the matching world meshes are worth. */
static FAutoConsoleCommandWithWorldAndArgs CmdCityForceLod(TEXT("apex.City.ForceLod"), TEXT("0 auto, 1.. = LOD0.. [filter]: force a LOD by path."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		const int32 Lod = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 0;
		ForWorldMeshes(Args, World, [Lod](UStaticMeshComponent& C, bool) { C.SetForcedLodModel(Lod); });
	}));

/** apex.City.Mat <material path part> <material path>: put another material on every world mesh slot that uses a matching one (the
 *  old and the new version of a material side by side in one -ApexPerfAB run). */
static FAutoConsoleCommandWithWorldAndArgs CmdCityMat(TEXT("apex.City.Mat"), TEXT("<path part> <material path>: swap a world material."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UMaterialInterface* To = Args.Num() > 1 ? LoadObject<UMaterialInterface>(nullptr, *Args[1]) : nullptr;
		if (!To)
		{
			UE_LOG(LogApex, Warning, TEXT("apex.City.Mat: needs <path part> <material path>"));
			return;
		}
		int32 Num = 0;
		for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
		{
			for (int32 I = 0; It->GetWorld() == World && I < It->GetNumMaterials(); ++I)
			{
				const UMaterialInterface* M = It->GetMaterial(I);
				if (M && M != To && M->GetPathName().Contains(Args[0]))
				{
					It->SetMaterial(I, To);
					++Num;
				}
			}
		}
		UE_LOG(LogApex, Log, TEXT("apex.City.Mat: %d slots now use %s"), Num, *To->GetName());
	}));

/** apex.City.Tris [radius m]: which world meshes put the triangles around the camera (vertex work is what the scenery costs; its
 *  shading measured as nothing). Every instance in front of the camera within the radius counts with the LOD its size asks for. */
static FAutoConsoleCommandWithWorldAndArgs CmdCityTris(TEXT("apex.City.Tris"), TEXT("[radius m]: triangles in view by mesh."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		const APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		if (!PC || !PC->PlayerCameraManager)
		{
			return;
		}
		const FVector Eye = PC->PlayerCameraManager->GetCameraLocation();
		const FVector Fwd = PC->PlayerCameraManager->GetCameraRotation().Vector();
		const float ProjX = 1.f / FMath::Tan(FMath::DegreesToRadians(FMath::Max(PC->PlayerCameraManager->GetFOVAngle(), 10.f) * 0.5f));
		const float MaxDist = (Args.Num() > 0 ? FCString::Atof(*Args[0]) : 3000.f) * 100.f;
		struct FRow { int64 Tris = 0; int32 Seen = 0; int32 Lod0 = 0; int32 Lods = 0; float Cull = 0.f; };
		TMap<FString, FRow> Rows;
		int64 Total = 0;
		auto Count = [&](const UStaticMeshComponent& C, const FTransform& X)
		{
			const UStaticMesh* M = C.GetStaticMesh();
			const FStaticMeshRenderData* RD = M ? M->GetRenderData() : nullptr;
			if (!RD || RD->LODResources.Num() == 0)
			{
				return;
			}
			const FBoxSphereBounds B = M->GetBounds().TransformBy(X);
			const FVector To = B.Origin - Eye;
			const float D = FMath::Max((float)To.Size(), 1.f);
			const UInstancedStaticMeshComponent* I = Cast<UInstancedStaticMeshComponent>(&C);
			const float Cull = I ? (float)I->InstanceEndCullDistance : C.CachedMaxDrawDistance;
			if (D - B.SphereRadius > MaxDist || (Cull > 0.f && D > Cull) || FVector::DotProduct(To / D, Fwd) < 0.55f - B.SphereRadius / D)
			{
				return;
			}
			const float Size = 2.f * ProjX * B.SphereRadius / D;   // of the screen's width, as the engine measures it
			int32 Lod = 0;
			while (Lod + 1 < RD->LODResources.Num() && RD->ScreenSize[Lod + 1].GetValue() >= Size)
			{
				++Lod;
			}
			if (C.ForcedLodModel > 0)
			{
				Lod = FMath::Min(C.ForcedLodModel - 1, RD->LODResources.Num() - 1);
			}
			FRow& R = Rows.FindOrAdd(M->GetName());
			const int32 T = RD->LODResources[Lod].GetNumTriangles();
			R.Tris += T;
			Total += T;
			++R.Seen;
			R.Lod0 = RD->LODResources[0].GetNumTriangles();
			R.Lods = RD->LODResources.Num();
			R.Cull = Cull / 100.f;
		};
		for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
		{
			if (It->GetWorld() != World || !It->IsVisible() || !It->IsRegistered())
			{
				continue;
			}
			if (const UInstancedStaticMeshComponent* I = Cast<UInstancedStaticMeshComponent>(*It))
			{
				FTransform X;
				for (int32 K = 0; K < I->GetInstanceCount(); ++K)
				{
					I->GetInstanceTransform(K, X, true);
					Count(**It, X);
				}
			}
			else
			{
				Count(**It, It->GetComponentTransform());
			}
		}
		Rows.ValueSort([](const FRow& A, const FRow& B) { return A.Tris > B.Tris; });
		UE_LOG(LogApex, Display, TEXT("apex.City.Tris: %lld k in view from %s"), Total / 1000, *Eye.ToCompactString());
		int32 N = 0;
		for (const TPair<FString, FRow>& R : Rows)
		{
			if (++N > 34)
			{
				break;
			}
			UE_LOG(LogApex, Display, TEXT("apex.City.Tris:   %5lld k  %4d x %-40s lod0 %d, %d lods, cull %.0f m"), R.Value.Tris / 1000, R.Value.Seen, *R.Key, R.Value.Lod0, R.Value.Lods, R.Value.Cull);
		}
	}));

bool FApexCityGenerator::CanBuild(const FApexWorldContext& Ctx)
{
	if (!Ctx.Track || !Ctx.Registry || !Ctx.Query || !Ctx.Sink || !Ctx.Kit || !Ctx.Anchors || !Ctx.Track->IsBuilt() || Ctx.Track->GetNumRoads() == 0)
	{
		return false;
	}
	const FApexTrackLayout* L = Ctx.Layout ? Ctx.Layout : Ctx.Track->GetLayout();
	if (!L)
	{
		return false;
	}
	if (L->Style == EApexSceneryStyle::Harbor)
	{
		return Ctx.Registry->HasGroup(GroupCity());
	}
	return Ctx.Registry->HasGroup(GroupProps()) || Ctx.Registry->HasGroup(GroupCity());
}

FApexCityStats FApexCityGenerator::Build(FApexWorldContext& Ctx)
{
	Result = FApexCityStats();
	if (!CanBuild(Ctx))
	{
		return Result;
	}
	const double StartTime = FPlatformTime::Seconds();
	Setup(Ctx);

	BuildLandmark();
	FlushClaims();
	ComputeZones();

	if (bHarborStyle)
	{
		BuildOverpasses();
		FlushClaims();
		BuildSkyway();
		FlushClaims();
		BuildBaylineBridge();
		FlushClaims();
		BuildPort();
		FlushClaims();
	}

	FacadeEnds.Reset();
	// The canyon's start straight is a desert town; the neon shop row stays as the fallback without the outpost kit.
	const bool bTown = !bHarborStyle && BuildDesertTown();
	if (!bTown)
	{
		BuildFrontage();
		PlaceEndWallScreens();
	}
	BuildShoulderSteam();
	FlushClaims();
	UE_LOG(LogApex, Log, TEXT("ApexCity: frontage kit: modular buildings %d (%d modules), scaffolds %d, roadworks %d, hedges %d, socket steam %d / dust %d, pavement groups %d"),
		StatModular, StatModules, StatScaffolds, StatRoadworks, StatHedges, StatSocketSteam, StatSocketDust, StatPave);
	if (bHarborStyle)
	{
		BuildExpressway();
		FlushClaims();
		BuildCables();
		UE_LOG(LogApex, Log, TEXT("ApexCity: overhead: track spans %d (lantern %d) at m [%s ] (skipped: %s), cross-street lanterns %d (%d poles, %d of %d cross streets in lantern zones), sidewalk poles %d"),
			StatTrackSpans, StatTrackSpanLanterns, *StatSpanAt, *StatSpanReject, StatCrossLanterns, StatCrossLanternPoles, StatLanternStreets, StatCrossStreets, StatSidePoles);
	}
	Result.bStreetLights = PkStreetLight.Num() > 0;
	if (Result.bStreetLights)
	{
		BuildLapLights();
	}
	BuildRoadsideBoards();
	FlushClaims();
	if (bHarborStyle)
	{
		BuildStackYards();
		FlushClaims();
	}

	FacadeEnds.Reset();
	if (!bTown)
	{
		BuildNearBand();
	}
	PlaceEndWallScreens();
	FlushClaims();
	BuildFarBand();
	BuildBackdrop();

	if (!bHarborStyle)
	{
		BuildPylons();
		FlushClaims();
		BuildPipeGantries();
		FlushClaims();
		BuildSolarFields();
		FlushClaims();
		BuildWindTurbines();
		FlushClaims();
	}

	if (bHarborStyle)
	{
		BuildQuays();
	}

	SoftenLightsInTrees();
	Result.bReplacesFill = true;
	UE_LOG(LogApex, Log, TEXT("ApexCity: %s buildings %d props %d instances %d in %.0f ms (lights %d, lanes %d, vents %d, landmark %s)"),
		*LayoutPtr->Id.ToString(), Result.Buildings, Result.Props, Result.Instances, (FPlatformTime::Seconds() - StartTime) * 1000.0,
		Anchors->Lights.Num(), Anchors->Lanes.Num(), Anchors->SteamVents.Num(), bHasLandmark ? TEXT("yes") : TEXT("no"));
	return Result;
}

void FApexCityGenerator::Setup(FApexWorldContext& Ctx)
{
	WC = &Ctx;
	TrackPtr = Ctx.Track;
	LayoutPtr = Ctx.Layout ? Ctx.Layout : Ctx.Track->GetLayout();
	Reg = Ctx.Registry;
	Query = Ctx.Query;
	Sink = Ctx.Sink;
	Kit = Ctx.Kit;
	Anchors = Ctx.Anchors;
	DensityScale = FMath::Clamp(Ctx.Density, 0.1f, 3.f);
	bHarborStyle = LayoutPtr->Style == EApexSceneryStyle::Harbor;
	bNightTime = Ctx.bNight;
	WallT = TrackPtr->GetWallThickness();
	Terrain = Query->GetTerrainBounds();
	TerrainMid = Terrain.bIsValid ? Terrain.GetCenter() : FVector2D::ZeroVector;
	Stream = Ctx.MakeRng(0xC17A5EEDu);

	CubeShape = TrackPtr->GetCubeMesh() ? TrackPtr->GetCubeMesh() : ApexAssets::LoadMesh(ApexConst::CubeMesh);
	CylShape = TrackPtr->GetCylinderMesh() ? TrackPtr->GetCylinderMesh() : ApexAssets::LoadMesh(ApexConst::CylinderMesh);
	SphereShape = TrackPtr->GetSphereMesh() ? TrackPtr->GetSphereMesh() : ApexAssets::LoadMesh(ApexConst::SphereMesh);

	CreateMaterials();
	ResolvePieces();
	BuildField();

	LampSpots.Reset();
	Crowns.Reset();
	StatTrackSpans = 0;
	StatTrackSpanLanterns = 0;
	StatCrossLanterns = 0;
	StatSidePoles = 0;
	StatCrossStreets = 0;
	StatLanternStreets = 0;
	StatCrossLanternPoles = 0;
	StatModular = 0;
	StatModules = 0;
	StatScaffolds = 0;
	StatRoadworks = 0;
	StatHedges = 0;
	StatPave = 0;
	StatSocketSteam = 0;
	StatSocketDust = 0;
	StatSpanAt.Reset();
	StatSpanReject.Reset();
	NamedCache.Reset();
	NamedMisses.Reset();
	VfxSocketCache.Reset();
	FrontMask.SetNum(TrackPtr->GetNumRoads());
	for (int32 R = 0; R < TrackPtr->GetNumRoads(); ++R)
	{
		FrontMask[R].SetNumZeroed(TrackPtr->GetRoad(R).Samples.Num());
	}

	// Main loop outline for inside / outside tests (solar fields, skyway side).
	const FApexTrackRoad& Main = TrackPtr->GetRoad(0);
	const int32 Step = FMath::Max(1, FMath::RoundToInt(2500.f / FMath::Max(Main.Spacing, 1.f)));
	for (int32 I = 0; I < Main.Samples.Num(); I += Step)
	{
		LoopPoly.Add(To2(Main.Samples[I].Location));
	}
}

// =================================================================================================== materials

UMaterialInterface* FApexCityGenerator::HoldGlow(const FLinearColor& Color, float Strength, const TCHAR* WorldSlot)
{
	UMaterialInterface* M = nullptr;
	if (WorldSlot && Reg)
	{
		M = Reg->GetSlotMaterial(FName(WorldSlot), GroupCity());
	}
	if (!M)
	{
		M = ApexAssets::MakeGlow(GetTransientPackage(), Color, Strength);
	}
	if (M)
	{
		HeldMats.Emplace(M);
	}
	return M;
}

UMaterialInterface* FApexCityGenerator::HoldPaint(const FLinearColor& Color, float Metallic, float Roughness)
{
	UMaterialInterface* M = ApexAssets::MakePaint(GetTransientPackage(), Color, Metallic, Roughness);
	if (M)
	{
		HeldMats.Emplace(M);
	}
	return M;
}

void FApexCityGenerator::CreateMaterials()
{
	const FApexTrackTheme& T = LayoutPtr->Theme;
	const float S = FMath::Max(T.GlowStrength, 1.f);
	const float Neon = bNightTime ? S * 2.2f : S * 1.2f;

	Mats[CM_Dark] = HoldPaint(FLinearColor(0.015f, 0.015f, 0.02f), 0.7f, 0.4f);
	Mats[CM_Concrete] = HoldPaint(FLinearColor::LerpUsingHSV(T.WallColor, T.GroundColor, 0.5f) * 1.4f, 0.05f, 0.75f);
	Mats[CM_ConcreteLight] = HoldPaint(bNightTime ? FLinearColor(0.09f, 0.09f, 0.1f) : FLinearColor(0.32f, 0.29f, 0.26f), 0.f, bNightTime ? 0.45f : 0.85f);
	Mats[CM_Asphalt] = HoldPaint(FLinearColor(0.03f, 0.03f, 0.035f), 0.f, bNightTime ? 0.32f : 0.7f);
	Mats[CM_Steel] = HoldPaint(FLinearColor(0.22f, 0.24f, 0.27f), 0.85f, 0.35f);
	Mats[CM_White] = HoldPaint(FLinearColor(0.72f, 0.73f, 0.75f), 0.1f, 0.45f);
	Mats[CM_Glass] = HoldPaint(T.BuildingColor * 0.8f, 0.5f, 0.2f);
	Mats[CM_Mirror] = HoldPaint(FLinearColor(0.75f, 0.8f, 0.9f), 1.f, 0.03f);
	Mats[CM_Panel] = HoldPaint(FLinearColor(0.015f, 0.03f, 0.08f), 0.4f, 0.12f);
	Mats[CM_Frond] = HoldPaint(FLinearColor(0.03f, 0.1f, 0.04f), 0.f, 0.8f);
	Mats[CM_Trunk] = HoldPaint(FLinearColor(0.1f, 0.07f, 0.045f), 0.f, 0.9f);
	Mats[CM_BarrierRed] = HoldPaint(FLinearColor(0.5f, 0.03f, 0.02f), 0.1f, 0.5f);

	Mats[CM_WindowWarm] = HoldGlow(FLinearColor(1.f, 0.78f, 0.5f), bNightTime ? S * 0.4f : S * 0.1f, nullptr);
	Mats[CM_WindowCool] = HoldGlow(FLinearColor(0.55f, 0.75f, 1.f), bNightTime ? S * 0.36f : S * 0.09f, nullptr);
	Mats[CM_NeonCyan] = HoldGlow(ApexCity::SignColor(0), Neon, TEXT("M_Neon_Cyan"));
	Mats[CM_NeonMagenta] = HoldGlow(ApexCity::SignColor(1), Neon, TEXT("M_Neon_Magenta"));
	Mats[CM_NeonViolet] = HoldGlow(ApexCity::SignColor(2), Neon * 1.2f, TEXT("M_Neon_Violet"));
	Mats[CM_NeonAmber] = HoldGlow(ApexCity::SignColor(3), Neon * 0.9f, TEXT("M_Neon_Amber"));
	Mats[CM_NeonRed] = HoldGlow(ApexCity::SignColor(4), Neon, nullptr);
	Mats[CM_NeonWhite] = HoldGlow(ApexCity::SignColor(5), Neon * 0.7f, TEXT("M_Neon_White"));
	Mats[CM_NeonGreen] = HoldGlow(ApexCity::SignColor(6), Neon, nullptr);
	Mats[CM_Beacon] = HoldGlow(FLinearColor(1.f, 0.04f, 0.02f), S * 3.f, TEXT("M_Neon_Red"));   // MI_W_Neon_Red blinks
	Mats[CM_Lamp] = HoldGlow(FLinearColor(1.f, 0.88f, 0.7f), S * 1.6f, nullptr);
	Mats[CM_Receiver] = HoldGlow(FLinearColor(1.f, 0.62f, 0.12f), 40.f, nullptr);
	Mats[CM_PoliceRed] = HoldGlow(FLinearColor(1.f, 0.02f, 0.02f), S * 3.f, nullptr);
	Mats[CM_PoliceBlue] = HoldGlow(FLinearColor(0.05f, 0.2f, 1.f), S * 3.f, nullptr);

	// Wires: a tube that never gets thinner than a pixel and a half on screen (M_Apex_Cable).
	CableMat = Reg ? Reg->GetSlotMaterial(FName(bHarborStyle ? TEXT("M_Cable") : TEXT("M_Canyon_Cable")), NAME_None) : nullptr;
	if (CableMat)
	{
		HeldMats.Emplace(CableMat);
	}
}

int32 FApexCityGenerator::NeonMatFor(int32 ColorIndex) const
{
	static const int32 Map[] = { CM_NeonCyan, CM_NeonMagenta, CM_NeonViolet, CM_NeonAmber, CM_NeonRed, CM_NeonWhite, CM_NeonGreen };
	return Map[FMath::Abs(ColorIndex) % UE_ARRAY_COUNT(Map)];
}

// =================================================================================================== pieces

void FApexCityGenerator::FillRoofs(FPick& P) const
{
	const UBodySetup* BS = P.Mesh ? P.Mesh->GetBodySetup() : nullptr;
	if (!BS)
	{
		return;
	}
	for (const FKConvexElem& E : BS->AggGeom.ConvexElems)
	{
		const FBox& B = E.ElemBox;
		if (B.IsValid && (B.Max.X - B.Min.X) > 600.f && (B.Max.Y - B.Min.Y) > 600.f)
		{
			P.Roofs.Add(B);
		}
	}
	for (const FKBoxElem& E : BS->AggGeom.BoxElems)
	{
		if (E.Rotation.IsNearlyZero() && E.X > 600.f && E.Y > 600.f)
		{
			const FVector Half(E.X * 0.5f, E.Y * 0.5f, E.Z * 0.5f);
			P.Roofs.Add(FBox(E.Center - Half, E.Center + Half));
		}
	}
	P.Roofs.Sort([](const FBox& A, const FBox& B)
	{
		return (A.Max.X - A.Min.X) * (A.Max.Y - A.Min.Y) > (B.Max.X - B.Min.X) * (B.Max.Y - B.Min.Y);
	});
}

bool FApexCityGenerator::ResolveName(const TCHAR* Name, FPick& Out) const
{
	if (!Reg || !Name)
	{
		return false;
	}
	const FName N(Name);
	UStaticMesh* M = Reg->GetMesh(N);
	if (!M)
	{
		return false;
	}
	Out = FPick();
	Out.Mesh = M;
	Out.Name = N;
	const FApexAssetEntry* E = Reg->Find(N);
	Out.Group = E ? E->Group : NAME_None;
	Out.Box = M->GetBoundingBox();
	FillRoofs(Out);
	return true;
}

void FApexCityGenerator::ResolveNames(const TArray<ApexCity::FNameWeight>& Names, TArray<FPick>& Out) const
{
	Out.Reset();
	for (const ApexCity::FNameWeight& NW : Names)
	{
		FPick P;
		if (ResolveName(NW.Name, P))
		{
			P.Weight = NW.Weight;
			Out.Add(P);
		}
	}
}

void FApexCityGenerator::ResolvePiece(EApexPiece Piece, TArray<FPick>& Out) const
{
	Out.Reset();
	if (!Reg)
	{
		return;
	}
	const int32 Num = Reg->NumVariants(Piece);
	for (int32 V = 0; V < Num; ++V)
	{
		FPick P;
		P.Mesh = Reg->GetPiece(Piece, V);
		if (!P.Mesh)
		{
			continue;
		}
		P.Name = P.Mesh->GetFName();
		P.Group = Reg->GetPieceGroup(Piece, V);
		P.Box = P.Mesh->GetBoundingBox();
		FillRoofs(P);
		Out.Add(P);
	}
}

const FApexCityGenerator::FPick* FApexCityGenerator::Named(const TCHAR* Name)
{
	const FName N(Name);
	if (const TSharedPtr<FPick>* Hit = NamedCache.Find(N))
	{
		return Hit->Get();
	}
	if (NamedMisses.Contains(N))
	{
		return nullptr;
	}
	FPick P;
	if (!ResolveName(Name, P))
	{
		NamedMisses.Add(N);
		return nullptr;
	}
	return NamedCache.Add(N, MakeShared<FPick>(MoveTemp(P))).Get();
}

void FApexCityGenerator::ResolvePieces()
{
	ResolvePiece(EApexPiece::Shopfront, PkShopfront);
	// Eight more fronts (Game/SourceArt/HarborShops), so a block no longer repeats four shops.
	for (const TCHAR* Extra : { TEXT("SM_Env_Shopfront_E"), TEXT("SM_Env_Shopfront_F"), TEXT("SM_Env_Shopfront_G"), TEXT("SM_Env_Shopfront_H"),
		TEXT("SM_Env_Shopfront_I"), TEXT("SM_Env_Shopfront_J"), TEXT("SM_Env_Shopfront_K"), TEXT("SM_Env_Shopfront_L") })
	{
		FPick Pk;
		if (ResolveName(Extra, Pk))
		{
			PkShopfront.Add(Pk);
		}
	}
	FPick Bead;
	BeadShape = ResolveName(TEXT("SM_City_Bead"), Bead) ? Bead.Mesh : nullptr;   // Game/SourceArt/HarborSigns/build_blade.py
	ResolvePiece(EApexPiece::Sidewalk10, PkSidewalk10);
	ResolvePiece(EApexPiece::Sidewalk5, PkSidewalk5);
	ResolvePiece(EApexPiece::SidewalkCorner, PkCorner);
	ResolvePiece(EApexPiece::Plaza, PkPlaza);
	ResolvePiece(EApexPiece::PlazaNeon, PkPlazaNeon);
	ResolvePiece(EApexPiece::Palm, PkPalm);
	ResolvePiece(EApexPiece::StreetLight, PkStreetLight);
	ResolvePiece(EApexPiece::TrafficLight, PkTrafficLight);
	ResolvePiece(EApexPiece::BladeSign, PkBlade);
	// The kit's tube-letter blades are 4000 triangles of 2 cm tube each and unreadable from 60 m (two of them carry invented letters).
	// Lit word boxes take their place: 32 words in one mesh of 90 triangles (Game/SourceArt/HarborSigns), and the two light boxes.
	FPick Words;
	if (ResolveName(TEXT("SM_City_BladeSign"), Words))
	{
		PkBlade.RemoveAll([](const FPick& P) { return !P.Name.ToString().Contains(TEXT("GlyphLightbox")); });
		Words.Weight = 7.f;
		PkBlade.Add(Words);
	}
	ResolvePiece(EApexPiece::BoxSign, PkBox);
	ResolvePiece(EApexPiece::IconSign, PkIcon);
	ResolvePiece(EApexPiece::ScriptSign, PkScript);
	// The registry falls back to the ground pole signs for the wall-sign pieces. Those stand on a sidewalk (6 m pole)
	// and float when scaled up on a facade, so wall signs keep their procedural light boxes until real ones exist.
	for (TArray<FPick>* WallSigns : { &PkBox, &PkScript, &PkIcon })
	{
		WallSigns->RemoveAll([](const FPick& P) { return StartsWith(P.Name, TEXT("SM_Prop_NeonPoleSign")); });
	}
	ResolvePiece(EApexPiece::RoofSign, PkRoofSign);
	ResolvePiece(EApexPiece::TrafficPolice, PkPolice);
	ResolvePiece(EApexPiece::BarrierWater, PkWaterBarrier);
	ResolvePiece(EApexPiece::BillboardSmall, PkBillboardSmall);
	ResolvePiece(EApexPiece::BillboardGiant, PkBillboardGiant);
	ResolvePiece(EApexPiece::Elevated25, PkElevated25);
	ResolvePiece(EApexPiece::ExpansionJoint10, PkJoint10);
	ResolvePiece(EApexPiece::ElevatedPillar, PkPillar);
	ResolveNames(ApexCity::GetRoofProps(), PkRoofProp);
	if (PkRoofProp.Num() == 0)
	{
		ResolvePiece(EApexPiece::RoofProp, PkRoofProp);
	}
	ResolveNames(ApexCity::GetFarTowers(), PkFarTowers);
	ResolveNames(ApexCity::GetRoofClusters(), PkRoofClusters);
	ResolveNames(ApexCity::GetWallScreens(), PkScreens);
	ResolveNames({ ApexCity::FNameWeight{ TEXT("SM_Ovh_UtilityPole_A"), 1.f }, ApexCity::FNameWeight{ TEXT("SM_Ovh_UtilityPole_C"), 0.6f } }, PkPoles);
	ResolveName(TEXT("SM_Ovh_CableSpan_24m_Slack"), PkCableAcross);
	ResolveName(TEXT("SM_Ovh_CableSpan_24m_Taut"), PkCableAlong);
	ResolveName(TEXT("SM_Ovh_LanternString_20m_Red"), PkLantern20[0]);
	ResolveName(TEXT("SM_Ovh_LanternString_20m_Neon"), PkLantern20[1]);
	ResolveName(TEXT("SM_Ovh_LanternString_12m_Red"), PkLantern12);
	ResolveName(TEXT("SM_Ovh_TrafficSpan_20m"), PkTrafficSpan);
	ResolveName(TEXT("SM_Street_TreePit"), PkTreePit);

	FPick Holo;
	if (ResolveName(TEXT("SM_Prop_HoloAdPillar"), Holo))
	{
		PkHolo.Add(Holo);
	}

	TArray<FPick> Tmp;
	auto First = [this, &Tmp](EApexPiece Piece, FPick& Out)
	{
		ResolvePiece(Piece, Tmp);
		if (Tmp.Num() > 0)
		{
			Out = Tmp[0];
		}
	};
	First(EApexPiece::Spire, PkSpire);
	First(EApexPiece::SpireRing1, PkRing1);
	First(EApexPiece::SpireRing2, PkRing2);
	First(EApexPiece::SpireBeam, PkBeam);
	First(EApexPiece::MountainCard, PkMountainCard);
	First(EApexPiece::SkylineRing1, PkSkyline[0]);
	First(EApexPiece::SkylineRing2, PkSkyline[1]);
	First(EApexPiece::SkylineRing3, PkSkyline[2]);
}

const FApexCityGenerator::FPick* FApexCityGenerator::PickFrom(const TArray<FPick>& List, FRandomStream& R) const
{
	if (List.Num() == 0)
	{
		return nullptr;
	}
	float Total = 0.f;
	for (const FPick& P : List)
	{
		Total += FMath::Max(P.Weight, 0.f);
	}
	if (Total <= 0.f)
	{
		return &List[R.RandRange(0, List.Num() - 1)];
	}
	float X = R.FRand() * Total;
	for (const FPick& P : List)
	{
		X -= FMath::Max(P.Weight, 0.f);
		if (X <= 0.f)
		{
			return &P;
		}
	}
	return &List.Last();
}

// =================================================================================================== distance field

void FApexCityGenerator::BuildField()
{
	Seeds.Reset();
	for (int32 R = 0; R < TrackPtr->GetNumRoads(); ++R)
	{
		const FApexTrackRoad& Road = TrackPtr->GetRoad(R);
		for (int32 I = 0; I < Road.Samples.Num(); I += 2)
		{
			const FApexTrackSample& S = Road.Samples[I];
			FSeed Sd;
			Sd.P = To2(S.Location);
			Sd.Fwd = Flat(S.Forward);
			Sd.HalfWidth = S.HalfWidth;
			Sd.Z = (float)S.Location.Z;
			Sd.Road = R;
			Sd.Sample = I;
			Seeds.Add(Sd);
		}
	}
	if (Seeds.Num() == 0 || !Terrain.bIsValid)
	{
		FieldNX = FieldNY = 0;
		return;
	}
	const FBox2D B(Terrain.Min - FVector2D(100000.f, 100000.f), Terrain.Max + FVector2D(100000.f, 100000.f));
	FieldOrigin = B.Min;
	FieldNX = FMath::Max(2, FMath::CeilToInt((float)B.GetSize().X / FieldCell));
	FieldNY = FMath::Max(2, FMath::CeilToInt((float)B.GetSize().Y / FieldCell));
	FieldD.Init(BigDist, FieldNX * FieldNY);
	FieldS.Init(INDEX_NONE, FieldNX * FieldNY);

	auto CellCenter = [this](int32 X, int32 Y)
	{
		return FieldOrigin + FVector2D((X + 0.5f) * FieldCell, (Y + 0.5f) * FieldCell);
	};
	auto Metric = [this](const FVector2D& C, int32 SeedIdx)
	{
		const FSeed& Sd = Seeds[SeedIdx];
		return Len2(C - Sd.P) - Sd.HalfWidth;
	};
	for (int32 SI = 0; SI < Seeds.Num(); ++SI)
	{
		const int32 X = FMath::FloorToInt((float)(Seeds[SI].P.X - FieldOrigin.X) / FieldCell);
		const int32 Y = FMath::FloorToInt((float)(Seeds[SI].P.Y - FieldOrigin.Y) / FieldCell);
		if (X < 0 || Y < 0 || X >= FieldNX || Y >= FieldNY)
		{
			continue;
		}
		const int32 Cell = Y * FieldNX + X;
		const float Dm = Metric(CellCenter(X, Y), SI);
		if (Dm < FieldD[Cell])
		{
			FieldD[Cell] = Dm;
			FieldS[Cell] = SI;
		}
	}
	// Nearest-seed propagation (two forward/backward sweeps): close to exact Euclidean for road-like seeds.
	auto Relax = [&](int32 X, int32 Y, int32 NXo, int32 NYo)
	{
		const int32 QX = X + NXo;
		const int32 QY = Y + NYo;
		if (QX < 0 || QY < 0 || QX >= FieldNX || QY >= FieldNY)
		{
			return;
		}
		const int32 Seed = FieldS[QY * FieldNX + QX];
		if (Seed == INDEX_NONE)
		{
			return;
		}
		const int32 Cell = Y * FieldNX + X;
		const float Dm = Metric(CellCenter(X, Y), Seed);
		if (Dm < FieldD[Cell])
		{
			FieldD[Cell] = Dm;
			FieldS[Cell] = Seed;
		}
	};
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		for (int32 Y = 0; Y < FieldNY; ++Y)
		{
			for (int32 X = 0; X < FieldNX; ++X)
			{
				Relax(X, Y, -1, 0);
				Relax(X, Y, -1, -1);
				Relax(X, Y, 0, -1);
				Relax(X, Y, 1, -1);
			}
		}
		for (int32 Y = FieldNY - 1; Y >= 0; --Y)
		{
			for (int32 X = FieldNX - 1; X >= 0; --X)
			{
				Relax(X, Y, 1, 0);
				Relax(X, Y, 1, 1);
				Relax(X, Y, 0, 1);
				Relax(X, Y, -1, 1);
			}
		}
	}
}

float FApexCityGenerator::FieldDist(const FVector2D& XY, int32* OutSeed) const
{
	if (OutSeed)
	{
		*OutSeed = INDEX_NONE;
	}
	if (FieldNX == 0)
	{
		return BigDist;
	}
	const int32 X = FMath::FloorToInt((float)(XY.X - FieldOrigin.X) / FieldCell);
	const int32 Y = FMath::FloorToInt((float)(XY.Y - FieldOrigin.Y) / FieldCell);
	if (X < 0 || Y < 0 || X >= FieldNX || Y >= FieldNY)
	{
		return BigDist;
	}
	const int32 Seed = FieldS[Y * FieldNX + X];
	if (Seed == INDEX_NONE)
	{
		return BigDist;
	}
	if (OutSeed)
	{
		*OutSeed = Seed;
	}
	// Exact distance to the cell's seed (the cell value is for the cell centre).
	return Len2(XY - Seeds[Seed].P) - Seeds[Seed].HalfWidth - WallT;
}

bool FApexCityGenerator::InLoop(const FVector2D& P) const
{
	bool bIn = false;
	const int32 Num = LoopPoly.Num();
	for (int32 I = 0, J = Num - 1; I < Num; J = I++)
	{
		const FVector2D& A = LoopPoly[I];
		const FVector2D& B = LoopPoly[J];
		if (((A.Y > P.Y) != (B.Y > P.Y)) && (P.X < (B.X - A.X) * (P.Y - A.Y) / (B.Y - A.Y) + A.X))
		{
			bIn = !bIn;
		}
	}
	return bIn;
}

// =================================================================================================== zones

float FApexCityGenerator::CtrlD(int32 PointIndex) const
{
	const FApexTrackRoad& Main = TrackPtr->GetRoad(0);
	return Main.ControlDistances.IsValidIndex(PointIndex) ? Main.ControlDistances[PointIndex] : -1.f;
}

bool FApexCityGenerator::InMainRange(float D, int32 FromPoint, int32 ToPoint) const
{
	const float A = CtrlD(FromPoint);
	const float B = CtrlD(ToPoint);
	if (A < 0.f || B < 0.f)
	{
		return false;
	}
	return A <= B ? (D >= A && D <= B) : (D >= A || D <= B);
}

void FApexCityGenerator::ComputeZones()
{
	using ApexCity::EZone;
	const FApexTrackRoad& Main = TrackPtr->GetRoad(0);
	const int32 NumSeg = FMath::Max(1, FMath::CeilToInt(Main.Length / MainSegLen));
	MainZones.SetNumZeroed(NumSeg);
	const FVector2D StartP = To2(Main.Samples[0].Location);
	for (int32 Sg = 0; Sg < NumSeg; ++Sg)
	{
		const float D = (Sg + 0.5f) * MainSegLen;
		const int32 I = FMath::Clamp(FMath::RoundToInt(D / FMath::Max(Main.Spacing, 1.f)), 0, Main.Samples.Num() - 1);
		const FApexTrackSample& S = Main.Samples[I];
		const FVector2D P = To2(S.Location);
		EZone Z;
		if (bHarborStyle)
		{
			const FVector2D R2 = Flat(S.Right);
			const float Off = S.HalfWidth + WallT + 3000.f;
			const float Water = FMath::Min(Query->WaterEdgeDistance(P + R2 * Off), Query->WaterEdgeDistance(P - R2 * Off));
			if (LayoutPtr->Points.Num() > 58 && InMainRange(D, 45, 58))
			{
				Z = EZone::Market;
			}
			else if (Len2(P - StartP) < 90000.f || (bHasLandmark && Len2(P - To2(LandmarkPos)) < 90000.f))
			{
				Z = EZone::Downtown;
			}
			else if (Water < 25000.f)
			{
				Z = EZone::Docks;
			}
			else
			{
				Z = EZone::OldTown;
			}
		}
		else
		{
			Z = (LayoutPtr->Points.Num() > 57 && InMainRange(D, 57, 3)) ? EZone::Strip : EZone::Wild;
		}
		MainZones[Sg] = (uint8)Z;
	}
}

ApexCity::EZone FApexCityGenerator::ZoneAt(int32 Road, int32 Sample) const
{
	using ApexCity::EZone;
	if (Road != 0)
	{
		return bHarborStyle ? EZone::Docks : EZone::Wild;
	}
	const FApexTrackRoad& Main = TrackPtr->GetRoad(0);
	if (MainZones.Num() == 0 || !Main.Samples.IsValidIndex(Sample))
	{
		return bHarborStyle ? EZone::OldTown : EZone::Wild;
	}
	const int32 Sg = FMath::Clamp(FMath::FloorToInt(Main.Samples[Sample].Distance / MainSegLen), 0, MainZones.Num() - 1);
	return (EZone)MainZones[Sg];
}

// =================================================================================================== primitives

static bool IsWireMesh(const FName& Name)
{
	const FString N = Name.ToString();
	return N.StartsWith(TEXT("SM_Ovh_CableSpan")) || N.StartsWith(TEXT("SM_Canyon_Outpost_Wire"));
}

/**
 * Distance (cm) at which a building swaps to a level without its neon tubes, 0 when every level has them. The tubes used to jump on
 * and off with the level; the material now dims them out before that distance (custom data Extra = 1 + km).
 */
static float NeonGoneAt(const UStaticMesh* Mesh)
{
	static TMap<TObjectKey<UStaticMesh>, float> Known;
	if (const float* Hit = Known.Find(Mesh))
	{
		return *Hit;
	}
	float Dist = 0.f;
	const FStaticMeshRenderData* RD = Mesh->GetRenderData();
	if (RD && RD->LODResources.Num() > 1)
	{
		const TArray<FStaticMaterial>& Mats = Mesh->GetStaticMaterials();
		auto NeonTris = [&](int32 Lod)
		{
			uint32 N = 0;
			for (const FStaticMeshSection& Sec : RD->LODResources[Lod].Sections)
			{
				N += Mats.IsValidIndex(Sec.MaterialIndex) && Mats[Sec.MaterialIndex].MaterialSlotName.ToString().Contains(TEXT("Neon")) ? Sec.NumTriangles : 0u;
			}
			return N;
		};
		const uint32 All = NeonTris(0);
		for (int32 Lod = 1; All > 0 && Lod < RD->LODResources.Num(); ++Lod)
		{
			if (NeonTris(Lod) * 4 < All)
			{
				// Screen size = projection x radius / distance; 1.2 is the projection at the widest field of view a chase camera uses.
				Dist = 0.9f * 1.2f * (float)Mesh->GetBounds().SphereRadius / FMath::Max(RD->ScreenSize[Lod].Default, 0.01f);
				break;
			}
		}
		UE_LOG(LogApex, Verbose, TEXT("ApexCity: %s loses its tubes at %.0f m"), *Mesh->GetName(), Dist / 100.f);
	}
	return Known.Add(Mesh, Dist);
}

void FApexCityGenerator::AddPiece(const FPick& P, const FTransform& X, const FStyle& St, const float* CD, UMaterialInterface* Override0)
{
	if (!P.Mesh || !Sink)
	{
		return;
	}
	FApexDrawKey Key;
	Key.Mesh = P.Mesh;
	Key.Material0 = !Override0 && CableMat && IsWireMesh(P.Name) ? CableMat : Override0;
	Key.Group = P.Group;
	Key.Layer = St.Layer;
	Key.bCollision = St.bCollision;
	Key.bShadow = St.bShadow;
	Key.CullDistance = St.Cull;
	Key.ForcedLod = St.ForcedLod;
	Key.bLumen = St.bLumen;
	FApexInstanceDesc Inst;
	Inst.Xform = X;
	if (CD)
	{
		FMemory::Memcpy(Inst.CD, CD, sizeof(Inst.CD));
		if (CD[ApexWorldCD::Extra] == 1.f && St.ForcedLod == 0)   // a building (BuildingCD)
		{
			Inst.CD[ApexWorldCD::Extra] = 1.f + NeonGoneAt(P.Mesh) * (float)X.GetMaximumAxisScale() * 1.e-5f;
		}
	}
	Sink->Add(Key, Inst);
	++Result.Instances;
	// Street kit pieces with SteamVFX / DustVFX sockets (vent grates and stacks, noodle stands, jackhammer digs and
	// the clusters built from them) feed ApexWorldLife's pooled steam quads, so the plume comes out of the prop.
	if (Anchors)
	{
		for (const FVfxPoint& V : VfxSockets(P.Mesh))
		{
			if (AddSteamAnchor(X.TransformPosition(V.Local), 2400.f))
			{
				++(V.bDust ? StatSocketDust : StatSocketSteam);
			}
		}
	}
}

const TArray<FApexCityGenerator::FVfxPoint>& FApexCityGenerator::VfxSockets(const UStaticMesh* Mesh)
{
	if (const TArray<FVfxPoint>* Hit = VfxSocketCache.Find(Mesh))
	{
		return *Hit;
	}
	TArray<FVfxPoint>& Out = VfxSocketCache.Add(Mesh);
	if (!Mesh)
	{
		return Out;
	}
	for (const UStaticMeshSocket* S : Mesh->Sockets)
	{
		if (!S)
		{
			continue;
		}
		const FString SName = S->SocketName.ToString();
		const bool bSteam = SName.Contains(TEXT("SteamVFX"));
		const bool bDust = !bSteam && SName.Contains(TEXT("DustVFX"));
		if (!bSteam && !bDust)
		{
			continue;
		}
		// Twin sockets (a noodle stand's two pots) would stack two plumes on one spot: keep one per 1.2 m.
		const FVector L = S->RelativeLocation;
		const bool bNear = Out.ContainsByPredicate([&L](const FVfxPoint& E) { return FVector::DistSquared(E.Local, L) < FMath::Square(120.f); });
		if (!bNear)
		{
			Out.Add(FVfxPoint{ L, bDust });
		}
	}
	return Out;
}

bool FApexCityGenerator::AddSteamAnchor(const FVector& P, float MinGapCm)
{
	if (!Anchors)
	{
		return false;
	}
	const float Gap2 = FMath::Square(MinGapCm);
	for (const FVector& V : Anchors->SteamVents)
	{
		if (FVector::DistSquared(V, P) < Gap2)
		{
			return false;
		}
	}
	Anchors->SteamVents.Add(P);
	return true;
}

void FApexCityGenerator::AddShape(UStaticMesh* Shape, int32 Mat, const FTransform& X, const FStyle& St, const float* CD)
{
	if (!Shape || !Sink || Mat < 0 || Mat >= CM_Num || !Mats[Mat])
	{
		return;
	}
	FApexDrawKey Key;
	Key.Mesh = Shape;
	Key.Material0 = Mats[Mat];
	Key.Layer = St.Layer;
	Key.bCollision = St.bCollision;
	Key.bShadow = St.bShadow;
	Key.CullDistance = St.Cull;
	Key.ForcedLod = St.ForcedLod;
	Key.bLumen = St.bLumen;
	FApexInstanceDesc Inst;
	Inst.Xform = X;
	if (CD)
	{
		FMemory::Memcpy(Inst.CD, CD, sizeof(Inst.CD));
	}
	Sink->Add(Key, Inst);
	++Result.Instances;
}

void FApexCityGenerator::Box(int32 Mat, const FVector& C, const FVector& AxisX, const FVector& AxisZ, const FVector& SizeCm, const FStyle& St, const float* CD)
{
	FVector X = AxisX.GetSafeNormal();
	FVector Z = AxisZ.GetSafeNormal();
	if (X.IsNearlyZero())
	{
		X = FVector::ForwardVector;
	}
	if (Z.IsNearlyZero() || FMath::Abs(FVector::DotProduct(X, Z)) > 0.999f)
	{
		Z = FMath::Abs(X.Z) < 0.9f ? FVector::UpVector : FVector::ForwardVector;
	}
	const FQuat Q = FRotationMatrix::MakeFromXZ(X, Z).ToQuat();
	AddShape(CubeShape, Mat, FTransform(Q, C, SizeCm / 100.f), St, CD);
}

void FApexCityGenerator::Beam(int32 Mat, const FVector& A, const FVector& B, float Thickness, const FStyle& St)
{
	const FVector D = B - A;
	const float L = (float)D.Size();
	if (L < 1.f)
	{
		return;
	}
	const FVector Dir = D / L;
	Box(Mat, (A + B) * 0.5f, Dir, FMath::Abs(Dir.Z) > 0.95f ? FVector::ForwardVector : FVector::UpVector, FVector(L, Thickness, Thickness), St);
}

void FApexCityGenerator::Cylinder(int32 Mat, const FVector& C, const FVector& Axis, float Diameter, float Length, const FStyle& St)
{
	const FVector A = Axis.GetSafeNormal().IsNearlyZero() ? FVector::UpVector : Axis.GetSafeNormal();
	const FQuat Q = FRotationMatrix::MakeFromZ(A).ToQuat();
	AddShape(CylShape, Mat, FTransform(Q, C, FVector(Diameter / 100.f, Diameter / 100.f, Length / 100.f)), St);
}

void FApexCityGenerator::Ball(int32 Mat, const FVector& C, float Diameter, const FStyle& St)
{
	// Lamps are points of light: 80 triangles do (the engine sphere has 960, and the beacons and bulbs were a seventh of the scene's).
	AddShape(BeadShape && Diameter < 300.f ? BeadShape : SphereShape, Mat, FTransform(FQuat::Identity, C, FVector(Diameter / 100.f)), St);
}

void FApexCityGenerator::Light(const FVector& P, const FLinearColor& Color, float Intensity, float Radius, uint8 Priority)
{
	if (!Anchors)
	{
		return;
	}
	FApexLightAnchor A;
	A.Location = P;
	A.Color = Color;
	A.Intensity = Intensity;
	A.Radius = Radius;
	A.Priority = Priority;
	Anchors->Lights.Add(A);
}

FLinearColor FApexCityGenerator::StreetGlow(int32 ColorIndex)
{
	// Light on walls and road beside a sign: lamps are sodium or tungsten, only the strong tubes tint anything.
	const int32 C = FMath::Abs(ColorIndex) % 7;
	const FLinearColor Sodium(1.f, 0.66f, 0.36f);
	return C == 0 || C == 1 || C == 4 ? FMath::Lerp(ApexCity::SignColor(C), Sodium, 0.25f) : (C == 5 ? FLinearColor(1.f, 0.86f, 0.70f) : Sodium);
}

void FApexCityGenerator::SoftenLightsInTrees()
{
	// A light half a metre from a crown burns its nearest leaves to a flat pale patch: the closer, the dimmer; inside
	// the crown it goes (a signal lamp in the leaves turned one tree into a neon bush).
	int32 Dimmed = 0;
	const int32 Before = Anchors->Lights.Num();
	Anchors->Lights.RemoveAll([this](const FApexLightAnchor& L)
	{
		return Crowns.ContainsByPredicate([&L](const FSphere& C) { return FVector::DistSquared(L.Location, C.Center) < C.W * C.W; });
	});
	const int32 Inside = Before - Anchors->Lights.Num();
	for (FApexLightAnchor& L : Anchors->Lights)
	{
		float Keep = 1.f;
		for (const FSphere& C : Crowns)
		{
			const float Gap = (float)(FVector::Dist(L.Location, C.Center) - C.W);
			Keep = FMath::Min(Keep, FMath::GetMappedRangeValueClamped(FVector2f(0.f, 300.f), FVector2f(0.06f, 1.f), Gap));
		}
		if (Keep < 0.99f)
		{
			L.Intensity *= Keep;
			++Dimmed;
		}
	}
	UE_LOG(LogApex, Log, TEXT("ApexCity: %d street trees, %d lights inside a crown removed, %d beside one turned down"), Crowns.Num(), Inside, Dimmed);
}

FTransform FApexCityGenerator::PlaceCentered(const FPick& P, const FVector2D& Center, float YawDeg, float BaseZ, const FVector& Scale) const
{
	const FVector BC = P.Box.GetCenter();
	const FVector2D Off = RotateLocal(FVector2D(BC.X * Scale.X, BC.Y * Scale.Y), YawDeg);
	const FVector2D Pivot = Center - Off;
	return FTransform(FRotator(0.f, YawDeg, 0.f), FVector(Pivot.X, Pivot.Y, BaseZ - P.Box.Min.Z * Scale.Z), Scale);
}

FTransform FApexCityGenerator::PlaceFront(const FPick& P, const FVector2D& A, const FVector2D& B, const FVector2D& FaceY, float BaseZ, float ScaleZ) const
{
	const float Yaw = ApexWorldMath::YawForLocalY(FaceY);
	const FVector2D X = YawDir(Yaw);
	const float Len = Len2(B - A);
	const float SizeX = FMath::Max((float)(P.Box.Max.X - P.Box.Min.X), 1.f);
	const float SX = FMath::Max(Len / SizeX, 0.05f);
	const FVector2D Start = Dot2(X, B - A) >= 0.f ? A : B;
	const FVector2D Pivot = Start - X * ((float)P.Box.Min.X * SX);
	return FTransform(FRotator(0.f, Yaw, 0.f), FVector(Pivot.X, Pivot.Y, BaseZ), FVector(SX, 1.f, ScaleZ));
}

void FApexCityGenerator::BuildingCD(float* CD, float LitBonus)
{
	// One lamp colour per building: warm for most, neutral white for a quarter, cool for a few.
	const float Kind = Stream.FRand();
	const float Vary = Stream.FRandRange(-1.f, 1.f);
	const float Sat = Stream.FRandRange(0.f, 1.f);
	const FLinearColor Tint = Kind < 0.62f ? FLinearColor(28.f + 5.f * Vary, 0.38f + 0.22f * Sat, 1.f).HSVToLinearRGB()
		: (Kind < 0.88f ? FLinearColor(38.f, 0.10f + 0.12f * Sat, 1.f).HSVToLinearRGB() : FLinearColor(200.f + 10.f * Vary, 0.18f + 0.18f * Sat, 1.f).HSVToLinearRGB());
	CD[ApexWorldCD::TintR] = Tint.R;
	CD[ApexWorldCD::TintG] = Tint.G;
	CD[ApexWorldCD::TintB] = Tint.B;
	CD[ApexWorldCD::Intensity] = Stream.FRandRange(0.6f, 1.2f);
	CD[ApexWorldCD::Variant] = (float)Stream.RandRange(0, 15) / 16.f;
	CD[ApexWorldCD::Phase] = Stream.FRand();
	// How awake it is: a quarter of the blocks are all but dark, half have a scatter of lights, a few are busy.
	const float U = Stream.FRandRange(0.f, 1.f);
	const float Lit = (U < 0.22f ? 0.03f + 0.2f * U : (U < 0.80f ? 0.13f + 0.32f * (U - 0.22f) : 0.36f + 0.9f * (U - 0.80f))) + 0.5f * LitBonus;
	CD[ApexWorldCD::LitFraction] = FMath::Clamp(bNightTime ? Lit : Lit * 0.4f, 0.f, 1.f);
	CD[ApexWorldCD::Extra] = 1.f;   // a building: M_Apex_CityNeon decides which crowns and edge tubes are on
}

// ------------------------------------------------------------------ packing

namespace ApexCityGen
{
	inline bool ObbOverlap(const FVector2D& CA, const FVector2D& AXA, const FVector2D& HA, const FVector2D& CB, const FVector2D& AXB, const FVector2D& HB, float Margin)
	{
		const FVector2D AYA = Rot90(AXA);
		const FVector2D AYB = Rot90(AXB);
		const FVector2D Axes[4] = { AXA, AYA, AXB, AYB };
		const FVector2D D = CB - CA;
		for (const FVector2D& L : Axes)
		{
			const float RA = (float)HA.X * FMath::Abs(Dot2(AXA, L)) + (float)HA.Y * FMath::Abs(Dot2(AYA, L));
			const float RB = (float)HB.X * FMath::Abs(Dot2(AXB, L)) + (float)HB.Y * FMath::Abs(Dot2(AYB, L));
			if (FMath::Abs(Dot2(D, L)) > RA + RB + Margin)
			{
				return false;
			}
		}
		return true;
	}

	inline void ObbCells(const FVector2D& C, const FVector2D& AX, const FVector2D& Half, float Pad, FIntPoint& Lo, FIntPoint& Hi)
	{
		const FVector2D AY = Rot90(AX);
		const float EX = FMath::Abs((float)AX.X) * (float)Half.X + FMath::Abs((float)AY.X) * (float)Half.Y + Pad;
		const float EY = FMath::Abs((float)AX.Y) * (float)Half.X + FMath::Abs((float)AY.Y) * (float)Half.Y + Pad;
		Lo = FIntPoint(FMath::FloorToInt((float)(C.X - EX) / ObbCell), FMath::FloorToInt((float)(C.Y - EY) / ObbCell));
		Hi = FIntPoint(FMath::FloorToInt((float)(C.X + EX) / ObbCell), FMath::FloorToInt((float)(C.Y + EY) / ObbCell));
	}
}

bool FApexCityGenerator::ObbFree(const FObb& O, float Margin) const
{
	FIntPoint Lo, Hi;
	ObbCells(O.C, O.AX, O.Half, Margin, Lo, Hi);
	for (int32 Y = Lo.Y; Y <= Hi.Y; ++Y)
	{
		for (int32 X = Lo.X; X <= Hi.X; ++X)
		{
			const TArray<int32>* List = ObbGrid.Find(FIntPoint(X, Y));
			if (!List)
			{
				continue;
			}
			for (const int32 Idx : *List)
			{
				const FObb& Q = Obbs[Idx];
				if (ObbOverlap(O.C, O.AX, O.Half, Q.C, Q.AX, Q.Half, Margin))
				{
					return false;
				}
			}
		}
	}
	return true;
}

void FApexCityGenerator::AddObb(const FObb& O)
{
	const int32 Idx = Obbs.Add(O);
	FIntPoint Lo, Hi;
	ObbCells(O.C, O.AX, O.Half, 0.f, Lo, Hi);
	for (int32 Y = Lo.Y; Y <= Hi.Y; ++Y)
	{
		for (int32 X = Lo.X; X <= Hi.X; ++X)
		{
			ObbGrid.FindOrAdd(FIntPoint(X, Y)).Add(Idx);
		}
	}
	// Claim the ground for other modules (flushed at the end of the stage).
	const FVector2D AY = Rot90(O.AX);
	const int32 NX = FMath::Max(1, FMath::CeilToInt((float)O.Half.X * 2.f / 1000.f));
	const int32 NY = FMath::Max(1, FMath::CeilToInt((float)O.Half.Y * 2.f / 1000.f));
	for (int32 J = 0; J < NY; ++J)
	{
		for (int32 I = 0; I < NX; ++I)
		{
			const float U = NX == 1 ? 0.f : -(float)O.Half.X + 2.f * (float)O.Half.X * I / (NX - 1);
			const float V = NY == 1 ? 0.f : -(float)O.Half.Y + 2.f * (float)O.Half.Y * J / (NY - 1);
			Claim(O.C + O.AX * U + AY * V, 400.f);
		}
	}
}

bool FApexCityGenerator::PriorClaimFree(const FObb& O) const
{
	const FVector2D AY = Rot90(O.AX);
	const int32 NX = FMath::Max(1, FMath::CeilToInt((float)O.Half.X * 2.f / 1000.f)) + 1;
	const int32 NY = FMath::Max(1, FMath::CeilToInt((float)O.Half.Y * 2.f / 1000.f)) + 1;
	for (int32 J = 0; J < NY; ++J)
	{
		for (int32 I = 0; I < NX; ++I)
		{
			const float U = -(float)O.Half.X * 0.9f + 1.8f * (float)O.Half.X * I / (NX - 1);
			const float V = -(float)O.Half.Y * 0.9f + 1.8f * (float)O.Half.Y * J / (NY - 1);
			if (Query->IsOccupied(O.C + O.AX * U + AY * V))
			{
				return false;
			}
		}
	}
	return true;
}

void FApexCityGenerator::Claim(const FVector2D& C, float Radius)
{
	PendingClaims.Add(FVector(C.X, C.Y, Radius));
}

void FApexCityGenerator::FlushClaims()
{
	for (const FVector& C : PendingClaims)
	{
		const FVector2D P(C.X, C.Y);
		const float R = (float)C.Z;
		if (Query->TryOccupy(P, R))
		{
			continue;
		}
		// TryOccupy is all-or-nothing: neighbours of one stage share cells, so a refused claim would leave the rest of
		// its footprint free for later modules (and the old canyon fill). Claim it point by point instead: a zero
		// radius claim takes exactly one occupancy cell, and a 5 m grid touches every cell of the square.
		constexpr float FillStep = 500.f;
		const int32 NumSteps = FMath::Max(1, FMath::CeilToInt(2.f * R / FillStep));
		for (int32 J = 0; J <= NumSteps; ++J)
		{
			for (int32 I = 0; I <= NumSteps; ++I)
			{
				Query->TryOccupy(P + FVector2D(-R + 2.f * R * I / NumSteps, -R + 2.f * R * J / NumSteps), 0.f);
			}
		}
	}
	PendingClaims.Reset();
}

bool FApexCityGenerator::AirClear(const FVector& P, float Radius) const
{
	return !Query->InFlightEnvelope(P, Radius);
}

void FApexCityGenerator::Catenary(int32 Mat, const FVector& A, const FVector& B, float Sag, int32 Segments, float Thickness, const FStyle& St, TArray<FVector>* OutPoints)
{
	const int32 N = FMath::Max(1, Segments);
	FVector Prev = A;
	if (OutPoints)
	{
		OutPoints->Add(A);
	}
	for (int32 K = 1; K <= N; ++K)
	{
		const float T = (float)K / N;
		const FVector P = FMath::Lerp(A, B, T) - FVector::UpVector * (Sag * 4.f * T * (1.f - T));
		Beam(Mat, Prev, P, Thickness, St);
		if (OutPoints)
		{
			OutPoints->Add(P);
		}
		Prev = P;
	}
}

void FApexCityGenerator::ProceduralPalm(const FVector& Base, float Height)
{
	const FStyle St{ EApexWorldLayer::Street, false, false, 40000.f, false, 0 };
	const float LeanYaw = Stream.FRandRange(0.f, 360.f);
	const FVector Lean = To3(YawDir(LeanYaw)) * Stream.FRandRange(0.03f, 0.12f);
	const FVector Axis = (FVector::UpVector + Lean).GetSafeNormal();
	const FVector Top = Base + Axis * Height;
	Cylinder(CM_Trunk, (Base + Top) * 0.5f, Axis, 34.f, Height, St);
	const int32 Fronds = 7;
	for (int32 K = 0; K < Fronds; ++K)
	{
		const FVector2D D2 = YawDir(LeanYaw + K * 360.f / Fronds + Stream.FRandRange(-12.f, 12.f));
		const FVector Dir = (To3(D2) - FVector::UpVector * Stream.FRandRange(0.25f, 0.55f)).GetSafeNormal();
		Box(CM_Frond, Top + Dir * 200.f, Dir, FVector::UpVector, FVector(420.f, 90.f, 8.f), St);
	}
}

void FApexCityGenerator::ProceduralBlade(const FVector2D& Wall, const FVector2D& Out, const FVector2D& Along, float Z, float Height, int32 ColorIndex)
{
	// A double-sided cabinet sticking out of the wall, its glowing faces read along the street.
	const FStyle Body{ EApexWorldLayer::Street, false, false, 70000.f, true, 0 };
	const FStyle Glow{ EApexWorldLayer::Street, false, false, 90000.f, true, 0 };
	const FVector C = To3(Wall + Out * 110.f, Z + Height * 0.5f);
	Box(CM_Dark, C, To3(Out), FVector::UpVector, FVector(140.f, 36.f, Height), Body);
	const int32 M = NeonMatFor(ColorIndex);
	for (int32 K = -1; K <= 1; K += 2)
	{
		Box(M, C + To3(Along) * (K * 20.f), To3(Out), FVector::UpVector, FVector(116.f, 4.f, Height - 30.f), Glow);
	}
	Box(NeonMatFor(ColorIndex + 1), To3(Wall + Out * 110.f, Z + Height + 12.f), To3(Out), FVector::UpVector, FVector(150.f, 44.f, 16.f), Glow);
	Beam(CM_Steel, To3(Wall, Z + Height - 20.f), To3(Wall + Out * 40.f, Z + Height - 20.f), 10.f, Body);
}

// =================================================================================================== landmark

FVector FApexCityGenerator::ChooseLandmarkSite(const FApexWorldContext& Ctx, float FootprintRadiusCm, float MinClearanceCm)
{
	if (!Ctx.Track || !Ctx.Query || Ctx.Track->GetNumRoads() == 0 || Ctx.Track->GetRoad(0).Samples.Num() < 4)
	{
		return FVector::ZeroVector;
	}
	const FApexTrackRoad& Main = Ctx.Track->GetRoad(0);
	struct FView
	{
		FVector2D P;
		FVector2D F;
		float W;
	};
	TArray<FView> Views;
	for (float D = 0.f; D < Main.Length; D += 5000.f)
	{
		const FTransform X = Ctx.Track->GetRoadTransform(0, D);
		Views.Add({ To2(X.GetLocation()), Flat(X.GetRotation().GetForwardVector()), 1.f });
	}
	const FTransform Start = Ctx.Track->GetRoadTransform(0, 0.f);
	Views.Add({ To2(Start.GetLocation()), Flat(Start.GetRotation().GetForwardVector()), 5.f });
	for (const FApexTrackFeature& F : Ctx.Track->GetFeatures())
	{
		if (F.Road == 0 && F.Type == EApexTrackFeatureType::BigJump)
		{
			const FTransform X = Ctx.Track->GetRoadTransform(0, F.Distance + 4000.f);
			Views.Add({ To2(X.GetLocation()), Flat(X.GetRotation().GetForwardVector()), 4.f });
		}
	}

	const FBox2D TB = Ctx.Query->GetTerrainBounds();
	if (!TB.bIsValid)
	{
		return FVector::ZeroVector;
	}
	const FVector2D StartP = To2(Start.GetLocation());
	const float Cos50 = FMath::Cos(FMath::DegreesToRadians(50.f));
	const float Step = 10000.f;
	float Best = 0.f;
	FVector2D BestP = FVector2D::ZeroVector;
	bool bFound = false;
	for (float Y = (float)TB.Min.Y - 100000.f; Y <= (float)TB.Max.Y + 100000.f; Y += Step)
	{
		for (float X = (float)TB.Min.X - 100000.f; X <= (float)TB.Max.X + 100000.f; X += Step)
		{
			const FVector2D C(X, Y);
			if (Len2(C - StartP) < 40000.f)
			{
				continue;
			}
			float Score = 0.f;
			for (const FView& V : Views)
			{
				const FVector2D Dv = C - V.P;
				const float Dist = Len2(Dv);
				if (Dist < 1.f || Dot2(V.F, Dv / Dist) < Cos50)
				{
					continue;
				}
				Score += V.W * ViewWeight(Dist / 100.f);
			}
			if (Score <= Best)
			{
				continue;
			}
			// Expensive checks only for a new best.
			if (Ctx.Query->RoadClearance(C, MinClearanceCm + 1000.f) < FMath::Max(MinClearanceCm, FootprintRadiusCm))
			{
				continue;
			}
			if (Ctx.Query->IsOccupied(C))
			{
				continue;
			}
			Best = Score;
			BestP = C;
			bFound = true;
		}
	}
	if (!bFound)
	{
		return FVector::ZeroVector;
	}
	const float Z = Ctx.Query->InWater(BestP, 0.f) ? Ctx.Query->GetWaterZ() : Ctx.Query->GroundHeight(BestP);
	return FVector(BestP.X, BestP.Y, Z);
}

void FApexCityGenerator::BuildLandmark()
{
	const float FootR = bHarborStyle ? 10000.f : 4000.f;
	FVector Site = ChooseLandmarkSite(*WC, FootR, 15000.f);
	// Solar Canyon: the authored plant stands in the open basin inside the loop, where half the lap looks over it.
	const FVector2D Basin(8000.f, 98000.f);
	if (!bHarborStyle && Reg && Reg->GetMesh(FName(TEXT("SM_Canyon_SolarTower"))) && Terrain.IsInside(Basin) && Query->RoadClearance(Basin, 40000.f) > 30000.f)
	{
		Site = FVector(Basin.X, Basin.Y, Query->GroundHeight(Basin));
	}
	if (Site.IsNearlyZero())
	{
		UE_LOG(LogApex, Warning, TEXT("ApexCity: no landmark site found for %s."), *LayoutPtr->Id.ToString());
		return;
	}
	bHasLandmark = true;
	LandmarkPos = Site;
	LandmarkRadius = FootR;
	if (bHarborStyle)
	{
		BuildRiftSpire(Site);
	}
	else
	{
		BuildSolarSpire(Site);
	}
}

void FApexCityGenerator::BuildRiftSpire(const FVector& Site)
{
	const FVector2D C2 = To2(Site);
	const bool bWater = Query->InWater(C2, 0.f);
	const float Top = bWater ? Query->GetWaterZ() + 200.f : (float)Site.Z + 200.f;
	const float Bottom = bWater ? LayoutPtr->SeabedZ - 200.f : (float)Site.Z - 400.f;
	const FVector Up = FVector::UpVector;
	const FStyle Struct{ EApexWorldLayer::SetPiece, false, true, 0.f, true, 0 };
	const FStyle Glow{ EApexWorldLayer::SetPiece, false, false, 0.f, true, 0 };
	const FStyle Holo{ EApexWorldLayer::SetPiece, false, false, 0.f, false, 0 };

	// Plinth island: concrete drum from the seabed, neon rim, lights around it.
	Kit->AddCylinder(IApexProceduralKit::Concrete, To3(C2, (Top + Bottom) * 0.5f), Up, 20000.f, Top - Bottom, false);
	const int32 RimSegs = 48;
	for (int32 K = 0; K < RimSegs; ++K)
	{
		const float A0 = 2.f * UE_PI * K / RimSegs;
		const float A1 = 2.f * UE_PI * (K + 1) / RimSegs;
		const FVector2D P0 = C2 + FVector2D(FMath::Cos(A0), FMath::Sin(A0)) * 10020.f;
		const FVector2D P1 = C2 + FVector2D(FMath::Cos(A1), FMath::Sin(A1)) * 10020.f;
		const FVector2D T = P1 - P0;
		Box(CM_NeonCyan, To3((P0 + P1) * 0.5f, Top - 30.f), To3(T), Up, FVector(Len2(T) * 1.03f, 40.f, 50.f), Glow);
		if ((K & 1) == 0)
		{
			Box(CM_NeonMagenta, To3((P0 + P1) * 0.5f, Top - 260.f), To3(T), Up, FVector(Len2(T) * 0.6f, 30.f, 30.f), Glow);
		}
		if (K % 8 == 0)
		{
			Light(To3((P0 + P1) * 0.5f, Top + 300.f), ApexCity::SignColor(0), 6000.f, 4000.f, 2);
		}
	}

	const FVector2D StartP = To2(TrackPtr->GetRoadTransform(0, 0.f).GetLocation());
	const float Yaw = ApexWorldMath::YawForLocalY(StartP - C2);
	float Height = 0.f;
	if (PkSpire.IsValid())
	{
		AddPiece(PkSpire, FTransform(FRotator(0.f, Yaw, 0.f), To3(C2, Top)), Struct);
		Height = (float)PkSpire.Box.Max.Z;
		const FPick* Rings[2] = { &PkRing1, &PkRing2 };
		const float RingZ[2] = { 30000.f, 39500.f };
		const float Rate[2] = { 4.f, -6.f };
		for (int32 K = 0; K < 2; ++K)
		{
			if (!Rings[K]->IsValid())
			{
				continue;
			}
			FApexDrawKey Key;
			Key.Mesh = Rings[K]->Mesh;
			Key.Group = Rings[K]->Group;
			Key.Layer = EApexWorldLayer::SetPiece;
			Key.bCollision = false;
			Key.bShadow = false;
			Key.bLumen = false;
			UStaticMeshComponent* Comp = Sink->AddMovable(Key, FTransform(FRotator(0.f, Yaw + K * 37.f, 0.f), To3(C2, Top + RingZ[K])));
			++Result.Instances;
			if (Comp)
			{
				FApexRotator Rot;
				Rot.Component = Comp;
				Rot.RateDegPerSec = FRotator(0.f, Rate[K], 0.f);
				Anchors->Rotators.Add(Rot);
			}
		}
		if (PkBeam.IsValid())
		{
			AddPiece(PkBeam, FTransform(FRotator(0.f, Yaw, 0.f), To3(C2, Top + 56600.f)), Holo);
		}
	}
	else
	{
		// Procedural spire: five glassy tiers with a magenta rift seam, cyan tier bands, a needle and a beacon.
		const float Widths[5] = { 7000.f, 5800.f, 4600.f, 3400.f, 2200.f };
		const float Heights[5] = { 11000.f, 10000.f, 9000.f, 8000.f, 7000.f };
		const FVector2D AX = YawDir(Yaw + 45.f);
		const FVector2D AY = Rot90(AX);
		float Z = Top;
		Kit->AddBox(IApexProceduralKit::Dark, To3(C2, Z + 1000.f), To3(AX), Up, FVector(12000.f, 12000.f, 2000.f), false);
		Z += 2000.f;
		for (int32 T = 0; T < 5; ++T)
		{
			const float W = Widths[T];
			const float H = Heights[T];
			Kit->AddBox(IApexProceduralKit::Building0, To3(C2, Z + H * 0.5f), To3(AX), Up, FVector(W, W, H), false);
			for (int32 K = -1; K <= 1; K += 2)
			{
				Box(CM_NeonMagenta, To3(C2 + AY * (K * (W * 0.5f + 25.f)), Z + H * 0.5f), To3(AX), Up, FVector(320.f, 60.f, H * 0.96f), Glow);
			}
			Box(CM_NeonCyan, To3(C2, Z + H - 150.f), To3(AX), Up, FVector(W + 60.f, W + 60.f, 120.f), Glow);
			Z += H;
		}
		Cylinder(CM_Dark, To3(C2, Z + 5000.f), Up, 300.f, 10000.f, Struct);
		Ball(CM_NeonWhite, To3(C2, Z + 10100.f), 600.f, Glow);
		Height = Z + 10200.f - Top;
		// Static holo rings (the rotating ones need the imported ring meshes).
		const float RingR[2] = { 8000.f, 5800.f };
		const float RingZ[2] = { 30000.f, 39500.f };
		const float Tilt[2] = { 8.f, -12.f };
		for (int32 Rg = 0; Rg < 2; ++Rg)
		{
			const int32 Segs = 40;
			const FQuat TiltQ = FQuat(To3(AX), FMath::DegreesToRadians(Tilt[Rg]));
			for (int32 K = 0; K < Segs; ++K)
			{
				const float A0 = 2.f * UE_PI * K / Segs;
				const float A1 = 2.f * UE_PI * (K + 1) / Segs;
				const FVector P0 = TiltQ.RotateVector(FVector(FMath::Cos(A0), FMath::Sin(A0), 0.f) * RingR[Rg]);
				const FVector P1 = TiltQ.RotateVector(FVector(FMath::Cos(A1), FMath::Sin(A1), 0.f) * RingR[Rg]);
				const FVector Mid = To3(C2, Top + RingZ[Rg]) + (P0 + P1) * 0.5f;
				Box(Rg == 0 ? CM_NeonCyan : CM_NeonMagenta, Mid, P1 - P0, TiltQ.RotateVector(Up), FVector((float)(P1 - P0).Size() * 1.02f, 60.f, Rg == 0 ? 1400.f : 1000.f) * FVector(1.f, 1.f, 0.08f), Holo);
			}
		}
		Cylinder(CM_NeonViolet, To3(C2, Top + Height + 30000.f), Up, 400.f, 60000.f, Holo);
	}

	Anchors->LandmarkLocation = To3(C2, Top);
	Anchors->LandmarkHeight = Height;
	Light(To3(C2, Top + Height * 0.55f), ApexCity::SignColor(1), 40000.f, 20000.f, 3);
	if (!Anchors->SkyStageBox.IsValid)
	{
		const FVector2D Stage = FMath::Lerp(C2, StartP, 0.4f);
		const float StageZ = (bWater ? Query->GetWaterZ() : (float)Site.Z) + 22000.f;
		Anchors->SkyStageBox = FBox(To3(Stage, StageZ) - FVector(12000.f, 12000.f, 5000.f), To3(Stage, StageZ) + FVector(12000.f, 12000.f, 5000.f));
	}
	Claim(C2, LandmarkRadius + 2000.f);
	FObb O;
	O.C = C2;
	O.AX = FVector2D(1.f, 0.f);
	O.Half = FVector2D(LandmarkRadius, LandmarkRadius);
	AddObb(O);
	++Result.Buildings;
}

// =================================================================================================== overpasses + skyway

void FApexCityGenerator::BuildOverpasses()
{
	const FApexTrackRoad& Main = TrackPtr->GetRoad(0);
	const float Lap = Main.Length;
	struct FCand
	{
		int32 Index;
		float Score;
	};
	TArray<FCand> Cands;
	const int32 Step = FMath::Max(1, FMath::RoundToInt(2000.f / FMath::Max(Main.Spacing, 1.f)));
	for (int32 I = 0; I < Main.Samples.Num(); I += Step)
	{
		const FApexTrackSample& S = Main.Samples[I];
		const float D = S.Distance;
		if (D < 25000.f || D > Lap - 25000.f || !S.bRoad || S.bTunnel || FMath::Abs(S.Curvature) > 1.f / 60000.f)
		{
			continue;
		}
		if (Query->NearTrackFeature(0, D, 15000.f))
		{
			continue;
		}
		const FVector2D P2 = To2(S.Location);
		const FVector2D R2 = Flat(S.Right);
		bool bGrade = true;
		for (int32 Side = -1; Side <= 1 && bGrade; Side += 2)
		{
			for (const float Off : { 500.f, 3000.f })
			{
				const float G = Query->GroundHeight(P2 + R2 * (Side * (S.HalfWidth + Off)));
				if (!AtGrade(G, (float)S.Location.Z))
				{
					bGrade = false;
				}
			}
		}
		if (!bGrade)
		{
			continue;
		}
		Cands.Add({ I, 1.f - FMath::Abs(S.Curvature) * 60000.f + Stream.FRand() * 0.5f });
	}
	Cands.Sort([](const FCand& A, const FCand& B) { return A.Score > B.Score; });
	const int32 Target = FMath::Clamp(FMath::RoundToInt(Stream.RandRange(2, 4) * FMath::Min(DensityScale, 1.f)), 1, 4);
	int32 Built = 0;
	for (const FCand& C : Cands)
	{
		if (Built >= Target)
		{
			break;
		}
		const float D = Main.Samples[C.Index].Distance;
		bool bFar = true;
		for (const float Other : OverpassDistances)
		{
			const float Dd = FMath::Abs(D - Other);
			if (FMath::Min(Dd, Lap - Dd) < 60000.f)
			{
				bFar = false;
			}
		}
		if (bFar && BuildOverpassAt(C.Index))
		{
			OverpassDistances.Add(D);
			++Built;
		}
	}
}

bool FApexCityGenerator::BuildOverpassAt(int32 SampleIndex)
{
	const FApexTrackSample& S = TrackPtr->GetRoad(0).Samples[SampleIndex];
	const FVector2D P2 = To2(S.Location);
	const FVector2D R2 = Flat(S.Right);
	const FVector2D F2 = Rot90(R2) * -1.f;   // forward
	const float RoadZ = (float)S.Location.Z;
	const float DeckZ = RoadZ + 1350.f;
	const FVector Up = FVector::UpVector;
	const int32 Joints = FMath::Max(3, FMath::CeilToInt((S.HalfWidth + WallT + 300.f) * 2.f / 1000.f));
	const float H = Joints * 500.f;   // half of the over-track span

	// Both sides: land for at least 150 m, then as far as 200..450 m while the ground stays usable.
	float SideLen[2] = { 0.f, 0.f };
	for (int32 K = 0; K < 2; ++K)
	{
		const float Side = K == 0 ? -1.f : 1.f;
		const float Want = Stream.FRandRange(20000.f, 45000.f);
		float Len = 0.f;
		for (float Dd = 1250.f; Dd <= Want; Dd += 2500.f)
		{
			const FVector2D Pt = P2 + R2 * (Side * (H + Dd));
			const float Self = H + Dd - S.HalfWidth - WallT;
			const float Rc = Query->RoadClearance(Pt, 3000.f);
			const bool bOk = Terrain.IsInside(Pt) && !Query->InWater(Pt, 600.f) && FMath::Abs(Query->GroundHeight(Pt) - RoadZ) < 500.f &&
				Rc >= FMath::Min(Self, 3000.f) - 300.f && !Query->IsOccupied(Pt) && AirClear(To3(Pt, DeckZ), 1000.f) &&
				FieldDist(Pt) > FMath::Min(Self, 2500.f) - 1500.f;
			if (!bOk)
			{
				break;
			}
			Len = Dd + 1250.f;
		}
		// The deck ends in a 42 x 42 m building (below): its whole footprint has to be free land, or it lands on
		// another road (the harbor shortcut by the yard kicker got a 58 m cube this way). Pull the end back until it fits.
		float Snapped = FMath::FloorToFloat(Len / 2500.f) * 2500.f;
		const FVector2D Dir = R2 * Side;
		auto EndFits = [&](float L)
		{
			const FVector2D BC = P2 + Dir * (H + L + 1800.f);
			if (!Query->FootprintClear(BC, Dir, 2100.f, 2100.f, 300.f) || Query->RoadClearance(BC, 6000.f) < 3300.f || FieldDist(BC) < 3600.f)
			{
				return false;
			}
			for (int32 Cx = -1; Cx <= 1; ++Cx)
			{
				for (int32 Cy = -1; Cy <= 1; ++Cy)
				{
					const FVector2D Pt = BC + Dir * (Cx * 2100.f) + Rot90(Dir) * (Cy * 2100.f);
					if (!Terrain.IsInside(Pt) || Query->InWater(Pt, 300.f) || Query->IsOccupied(Pt) || Query->RoadClearance(Pt, 1500.f) < 600.f ||
						FMath::Abs(Query->GroundHeight(Pt) - RoadZ) > 800.f)
					{
						return false;
					}
				}
			}
			return true;
		};
		while (Snapped >= 15000.f && !EndFits(Snapped))
		{
			Snapped -= 2500.f;
		}
		if (Len < 15000.f || Snapped < 15000.f)
		{
			return false;
		}
		SideLen[K] = Snapped;
	}
	for (float L = -H; L <= H; L += 500.f)
	{
		if (!AirClear(To3(P2 + R2 * L, DeckZ - 100.f), 600.f))
		{
			return false;
		}
	}

	const FStyle Deck{ EApexWorldLayer::Mid, true, true, 0.f, true, 0 };
	const FStyle Glow{ EApexWorldLayer::Mid, false, false, 0.f, true, 0 };
	const FStyle Pier{ EApexWorldLayer::Mid, false, true, 0.f, true, 0 };

	// Over the track: expansion joints, no pier.
	const float YawCross = ApexWorldMath::YawForLocalX(R2);
	for (int32 J = 0; J < Joints; ++J)
	{
		const FVector2D Start = P2 + R2 * (-H + J * 1000.f);
		if (PkJoint10.Num() > 0)
		{
			AddPiece(PkJoint10[0], FTransform(FRotator(0.f, YawCross, 0.f), To3(Start, DeckZ)), Deck);
		}
		else
		{
			Box(CM_Concrete, To3(Start + R2 * 500.f, DeckZ - 85.f), To3(R2), Up, FVector(1000.f, 1800.f, 170.f), Deck);
			for (int32 E = -1; E <= 1; E += 2)
			{
				Box(CM_NeonCyan, To3(Start + R2 * 500.f + F2 * (E * 880.f), DeckZ + 95.f), To3(R2), Up, FVector(1000.f, 18.f, 14.f), Glow);
			}
		}
	}
	Box(CM_NeonMagenta, To3(P2, DeckZ - 185.f), To3(R2), Up, FVector(2.f * H, 40.f, 20.f), Glow);

	// Outward chains with piers (the elevated piece carries its own hammerhead pier, 14 m deep).
	FVector2D Ends[2];
	for (int32 K = 0; K < 2; ++K)
	{
		const float Side = K == 0 ? -1.f : 1.f;
		const FVector2D Dir = R2 * Side;
		const float Yaw = ApexWorldMath::YawForLocalX(Dir);
		const int32 Pieces = FMath::RoundToInt(SideLen[K] / 2500.f);
		for (int32 Pc = 0; Pc < Pieces; ++Pc)
		{
			const FVector2D Start = P2 + Dir * (H + Pc * 2500.f);
			const FVector2D Mid = Start + Dir * 1250.f;
			const float G = Query->GroundHeight(Mid);
			if (PkElevated25.Num() > 0)
			{
				AddPiece(PkElevated25[0], FTransform(FRotator(0.f, Yaw, 0.f), To3(Start, DeckZ)), Deck);
				const float PierBottom = DeckZ - 1400.f;
				if (G < PierBottom - 30.f)
				{
					Cylinder(CM_Concrete, To3(Mid, (G + PierBottom) * 0.5f), Up, 220.f, PierBottom - G + 40.f, Pier);
				}
			}
			else
			{
				Box(CM_Concrete, To3(Mid, DeckZ - 85.f), To3(Dir), Up, FVector(2500.f, 1800.f, 170.f), Deck);
				for (int32 E = -1; E <= 1; E += 2)
				{
					Box(CM_NeonCyan, To3(Mid + Rot90(Dir) * (E * 880.f), DeckZ + 95.f), To3(Dir), Up, FVector(2500.f, 18.f, 14.f), Glow);
				}
				Cylinder(CM_Concrete, To3(Mid, (G + DeckZ - 170.f) * 0.5f), Up, 240.f, DeckZ - 170.f - G + 40.f, Pier);
			}
		}
		Ends[K] = P2 + Dir * (H + Pieces * 2500.f);
		// The deck runs into a building: no floating end.
		const FVector2D BC = Ends[K] + Dir * 1800.f;
		const float BH = Stream.FRandRange(4000.f, 9000.f);
		Kit->AddBuilding(BC, ApexWorldMath::YawForLocalX(Dir), 4200.f, 4200.f, BH, false, -Dir, false);
		FObb TB;
		TB.C = BC;
		TB.AX = Dir;
		TB.Half = FVector2D(2100.f, 2100.f);
		AddObb(TB);
		++Result.Buildings;
	}

	// Traffic both ways over the deck.
	for (int32 Dirn = 0; Dirn < 2; ++Dirn)
	{
		FApexLanePath Lane;
		Lane.SpeedKmh = 70.f;
		Lane.CarsPer100m = 2.f;
		const FVector2D A = Dirn == 0 ? Ends[0] : Ends[1];
		const FVector2D B = Dirn == 0 ? Ends[1] : Ends[0];
		const FVector2D Dv = (B - A).GetSafeNormal();
		const FVector2D Off = Rot90(Dv) * 350.f;
		const float L = Len2(B - A);
		for (float T = 0.f; T <= L + 1.f; T += 2500.f)
		{
			Lane.Points.Add(To3(A + Dv * T + Off, DeckZ));   // the deck pieces' road top is z 0: +30 had these cars hovering
		}
		Anchors->Lanes.Add(Lane);
	}
	for (int32 K = -1; K <= 1; ++K)
	{
		Light(To3(P2 + R2 * (K * 6000.f), DeckZ - 300.f), ApexCity::SignColor(K == 0 ? 1 : 0), 3500.f, 2500.f, 1);
	}

	FObb O;
	O.C = (Ends[0] + Ends[1]) * 0.5f;
	O.AX = R2;
	O.Half = FVector2D(Len2(Ends[1] - Ends[0]) * 0.5f, 1200.f);
	AddObb(O);
	return true;
}

void FApexCityGenerator::BuildSkyway()
{
	const FApexTrackRoad& Main = TrackPtr->GetRoad(0);
	if (Main.Samples.Num() < 8 || LoopPoly.Num() < 4)
	{
		return;
	}
	// Outward side of the loop: the interior lies on Rot90(F) (= Right2D) when the shoelace area is positive.
	double Area2 = 0.0;
	for (int32 I = 0, J = LoopPoly.Num() - 1; I < LoopPoly.Num(); J = I++)
	{
		Area2 += LoopPoly[J].X * LoopPoly[I].Y - LoopPoly[I].X * LoopPoly[J].Y;
	}
	const float OutSign = Area2 > 0.0 ? -1.f : 1.f;
	const float Phase = Stream.FRandRange(0.f, 2.f * UE_PI);

	struct FPt
	{
		FVector2D P;
		bool bOk;
	};
	TArray<FPt> Ring;
	for (float D = 0.f; D < Main.Length; D += 2500.f)
	{
		const FTransform X = TrackPtr->GetRoadTransform(0, D);
		const FVector2D P0 = To2(X.GetLocation());
		const FVector2D R2 = Flat(X.GetRotation().GetRightVector());
		const float Off = 26000.f + 14000.f * (0.5f + 0.5f * FMath::Sin(D / 47000.f + Phase));
		const FVector2D P = P0 + R2 * (OutSign * Off);
		bool bOk = Terrain.IsInside(P) && Len2(P - Terrain.Min) > 5000.f && !Query->InWater(P, 2500.f) && FieldDist(P) >= 9000.f;
		bOk = bOk && Query->RoadClearance(P, 9000.f) >= 8000.f && !Query->IsOccupied(P);
		bOk = bOk && !(bHasLandmark && Len2(P - To2(LandmarkPos)) < LandmarkRadius + 3000.f);
		Ring.Add({ P, bOk });
	}

	const FStyle Deck{ EApexWorldLayer::Mid, false, true, 0.f, true, 0 };
	const FStyle Glow{ EApexWorldLayer::Mid, false, false, 0.f, true, 0 };
	const FVector Up = FVector::UpVector;
	auto BuildChain = [&](const TArray<FVector2D>& Chain)
	{
		if (Chain.Num() < 5)
		{
			return;
		}
		TArray<float> G;
		G.SetNum(Chain.Num());
		for (int32 I = 0; I < Chain.Num(); ++I)
		{
			G[I] = Query->GroundHeight(Chain[I]);
		}
		TArray<FVector> P3;
		P3.SetNum(Chain.Num());
		for (int32 I = 0; I < Chain.Num(); ++I)
		{
			float Sum = 0.f;
			int32 Cnt = 0;
			for (int32 K = FMath::Max(0, I - 3); K <= FMath::Min(Chain.Num() - 1, I + 3); ++K)
			{
				Sum += G[K];
				++Cnt;
			}
			P3[I] = To3(Chain[I], FMath::Max(Sum / Cnt, G[I]) + 1600.f);
		}
		for (int32 I = 0; I + 1 < P3.Num(); ++I)
		{
			const FVector A = P3[I];
			const FVector B = P3[I + 1];
			const FVector D = B - A;
			const float L = (float)D.Size();
			const FVector2D Mid2 = (Chain[I] + Chain[I + 1]) * 0.5f;
			if (Query->RoadClearance(Mid2, 9000.f) < 8000.f)
			{
				continue;
			}
			const FQuat Q = FRotationMatrix::MakeFromXZ(D / L, Up).ToQuat();
			const float Gm = Query->GroundHeight(Mid2);
			const float DeckMid = (float)(A.Z + B.Z) * 0.5f;
			if (PkElevated25.Num() > 0)
			{
				AddPiece(PkElevated25[0], FTransform(Q, A, FVector(L / 2500.f, 1.f, 1.f)), Deck);
				const float PierBottom = DeckMid - 1400.f;
				if (Gm < PierBottom - 30.f)
				{
					Cylinder(CM_Concrete, To3(Mid2, (Gm + PierBottom) * 0.5f), Up, 220.f, PierBottom - Gm + 40.f, Deck);
				}
			}
			else
			{
				Box(CM_Concrete, (A + B) * 0.5f - Up * 80.f, D, Up, FVector(L, 1600.f, 160.f), Deck);
				const FVector Side = FVector::CrossProduct(Up, D / L).GetSafeNormal();
				for (int32 E = -1; E <= 1; E += 2)
				{
					Box(CM_NeonCyan, (A + B) * 0.5f + Side * (E * 780.f) + Up * 90.f, D, Up, FVector(L, 16.f, 14.f), Glow);
				}
				if ((I & 1) == 0)
				{
					Cylinder(CM_Concrete, To3(Mid2, (Gm + DeckMid - 160.f) * 0.5f), Up, 260.f, DeckMid - 160.f - Gm + 40.f, Deck);
				}
			}
			if (I % 8 == 4)
			{
				Light(To3(Mid2, DeckMid + 200.f), ApexCity::SignColor(0), 2500.f, 2500.f, 1);
			}
			FObb O;
			O.C = Mid2;
			O.AX = FVector2D(D.X, D.Y).GetSafeNormal();
			O.Half = FVector2D(L * 0.5f + 200.f, 1100.f);
			AddObb(O);
		}
		for (int32 Dirn = 0; Dirn < 2; ++Dirn)
		{
			FApexLanePath Lane;
			Lane.SpeedKmh = 80.f;
			Lane.CarsPer100m = 1.2f;
			for (int32 K = 0; K < P3.Num(); ++K)
			{
				const int32 I = Dirn == 0 ? K : P3.Num() - 1 - K;
				const int32 Nx = FMath::Clamp(Dirn == 0 ? I + 1 : I - 1, 0, P3.Num() - 1);
				const int32 Pv = FMath::Clamp(Dirn == 0 ? I - 1 : I + 1, 0, P3.Num() - 1);
				const FVector2D Dv = (To2(P3[Nx]) - To2(P3[Pv])).GetSafeNormal();
				Lane.Points.Add(P3[I] + To3(Rot90(Dv) * 350.f, 0.f));
			}
			Anchors->Lanes.Add(Lane);
		}
	};

	TArray<FVector2D> Chain;
	for (int32 I = 0; I < Ring.Num(); ++I)
	{
		bool bAppend = Ring[I].bOk;
		if (bAppend && Chain.Num() > 0)
		{
			const float L = Len2(Ring[I].P - Chain.Last());
			bAppend = L > 1000.f && L < 4500.f;
			if (bAppend && Chain.Num() > 1)
			{
				const FVector2D D0 = (Chain.Last() - Chain[Chain.Num() - 2]).GetSafeNormal();
				const FVector2D D1 = (Ring[I].P - Chain.Last()).GetSafeNormal();
				bAppend = Dot2(D0, D1) > FMath::Cos(FMath::DegreesToRadians(35.f));
			}
		}
		if (bAppend)
		{
			Chain.Add(Ring[I].P);
		}
		else
		{
			BuildChain(Chain);
			Chain.Reset();
			if (Ring[I].bOk)
			{
				Chain.Add(Ring[I].P);
			}
		}
	}
	BuildChain(Chain);
}

void FApexCityGenerator::BuildBaylineBridge()
{
	// Backdrop bridge across the east bay (north-south). Only where that bay exists.
	const float CandX[3] = { 115000.f, 125000.f, 105000.f };
	const FVector Up = FVector::UpVector;
	float X = 0.f;
	float Y0 = 0.f;
	float Y1 = 0.f;
	bool bOk = false;
	for (const float Cx : CandX)
	{
		if (bOk)
		{
			break;
		}
		const FVector2D Probe(Cx, 38000.f);
		if (!Query->InWater(Probe, 0.f))
		{
			continue;
		}
		float A = 38000.f;
		while (A > -50000.f && Query->InWater(FVector2D(Cx, A - 1000.f), 0.f))
		{
			A -= 1000.f;
		}
		float B = 38000.f;
		while (B < 150000.f && Query->InWater(FVector2D(Cx, B + 1000.f), 0.f))
		{
			B += 1000.f;
		}
		A -= 6000.f;
		B += 6000.f;
		if (B - A < 30000.f)
		{
			continue;
		}
		bool bClear = !(bHasLandmark && FMath::Abs((float)LandmarkPos.X - Cx) < LandmarkRadius + 8000.f);
		for (float Y = A; Y <= B && bClear; Y += 2500.f)
		{
			bClear = Query->RoadClearance(FVector2D(Cx, Y), 6000.f) >= 5000.f;
		}
		if (bClear)
		{
			X = Cx;
			Y0 = A;
			Y1 = B;
			bOk = true;
		}
	}
	if (!bOk)
	{
		return;
	}
	const float WaterZ = Query->GetWaterZ();
	const float DeckZ = WaterZ + 4000.f;
	const float Len = Y1 - Y0;
	const FVector AlongV(0.f, 1.f, 0.f);
	const FStyle Struct{ EApexWorldLayer::Backdrop, false, true, 0.f, true, 0 };
	const FStyle Glow{ EApexWorldLayer::Backdrop, false, false, 0.f, true, 0 };
	const FStyle Thin{ EApexWorldLayer::Backdrop, false, false, 0.f, false, 0 };

	// Deck in ~95 m girders, parapet neon full length, piers every ~100 m.
	const int32 Girders = FMath::Max(1, FMath::RoundToInt(Len / 9500.f));
	const float GL = Len / Girders;
	for (int32 K = 0; K < Girders; ++K)
	{
		Box(CM_Concrete, FVector(X, Y0 + GL * (K + 0.5f), DeckZ - 160.f), AlongV, Up, FVector(GL + 10.f, 2800.f, 320.f), Struct);
	}
	for (int32 E = -1; E <= 1; E += 2)
	{
		Box(CM_NeonCyan, FVector(X + E * 1380.f, (Y0 + Y1) * 0.5f, DeckZ + 90.f), AlongV, Up, FVector(Len, 24.f, 20.f), Glow);
		Box(CM_NeonMagenta, FVector(X + E * 1420.f, (Y0 + Y1) * 0.5f, DeckZ - 330.f), AlongV, Up, FVector(Len, 20.f, 20.f), Glow);
	}
	const float T1 = Y0 + Len * 0.27f;
	const float T2 = Y0 + Len * 0.73f;
	for (float Y = Y0 + 5000.f; Y < Y1 - 2000.f; Y += 10000.f)
	{
		if (FMath::Abs(Y - T1) < 4000.f || FMath::Abs(Y - T2) < 4000.f)
		{
			continue;
		}
		const FVector2D P(X, Y);
		const float Base = Query->InWater(P, 0.f) ? LayoutPtr->SeabedZ : Query->GroundHeight(P) - 200.f;
		Cylinder(CM_Concrete, FVector(X, Y, (Base + DeckZ - 320.f) * 0.5f), Up, 700.f, DeckZ - 320.f - Base, Struct);
	}

	// Towers: two legs, three crossbeams, beacons and neon on the inner faces.
	const float TopZ = WaterZ + 12000.f;
	const float Towers[2] = { T1, T2 };
	TArray<FVector> Tops[2];
	for (const float Ty : Towers)
	{
		for (int32 E = -1; E <= 1; E += 2)
		{
			const float Lx = X + E * 1700.f;
			const float Base = LayoutPtr->SeabedZ;
			Box(CM_Concrete, FVector(Lx, Ty, (Base + TopZ) * 0.5f), FVector(1.f, 0.f, 0.f), Up, FVector(600.f, 600.f, TopZ - Base), Struct);
			Box(CM_NeonCyan, FVector(X + E * 1390.f, Ty, (DeckZ + TopZ) * 0.5f), AlongV, Up, FVector(80.f, 20.f, TopZ - DeckZ - 400.f), Glow);
			Ball(CM_Beacon, FVector(Lx, Ty, TopZ + 200.f), 260.f, Glow);
			Tops[E < 0 ? 0 : 1].Add(FVector(Lx + E * -200.f, Ty, TopZ - 300.f));
		}
		for (const float Bz : { DeckZ - 500.f, WaterZ + 8000.f, TopZ - 700.f })
		{
			Box(CM_Concrete, FVector(X, Ty, Bz), FVector(1.f, 0.f, 0.f), Up, FVector(3400.f, 450.f, 400.f), Struct);
		}
		Light(FVector(X, Ty, DeckZ + 600.f), ApexCity::SignColor(0), 5000.f, 4000.f, 1);
	}

	// Main cables as cyan bead strings, plus suspenders on the main span.
	for (int32 C = 0; C < 2; ++C)
	{
		if (Tops[C].Num() < 2)
		{
			continue;
		}
		const float Cx = (float)Tops[C][0].X;
		const FVector Pts[4] = { FVector(Cx, Y0 + 1000.f, DeckZ + 200.f), Tops[C][0], Tops[C][1], FVector(Cx, Y1 - 1000.f, DeckZ + 200.f) };
		for (int32 Sp = 0; Sp < 3; ++Sp)
		{
			const float Span = (float)(Pts[Sp + 1] - Pts[Sp]).Size();
			const float Sag = Sp == 1 ? Span * 0.11f : Span * 0.04f;
			TArray<FVector> Line;
			Catenary(CM_Steel, Pts[Sp], Pts[Sp + 1], Sag, 10, 45.f, Thin, &Line);
			// Beads along the polyline every ~6 m.
			for (int32 Seg = 0; Seg + 1 < Line.Num(); ++Seg)
			{
				const float SL = (float)(Line[Seg + 1] - Line[Seg]).Size();
				const int32 NB = FMath::Max(1, FMath::RoundToInt(SL / 600.f));
				for (int32 B = 0; B < NB; ++B)
				{
					Ball(CM_NeonCyan, FMath::Lerp(Line[Seg], Line[Seg + 1], (B + 0.5f) / NB), 110.f, Thin);
				}
			}
			if (Sp == 1)
			{
				for (int32 Seg = 1; Seg + 1 < Line.Num(); ++Seg)
				{
					const FVector& P = Line[Seg];
					if (P.Z > DeckZ + 300.f)
					{
						Beam(CM_Steel, P, FVector(P.X, P.Y, DeckZ + 60.f), 18.f, Thin);
					}
				}
			}
		}
	}

	// End blocks: the deck runs into a building on each shore.
	for (const float Ey : { Y0 - 2500.f, Y1 + 2500.f })
	{
		Kit->AddBuilding(FVector2D(X, Ey), 0.f, 5000.f, 4000.f, Stream.FRandRange(5000.f, 8000.f), false, FVector2D(0.f, Ey < Y0 ? 1.f : -1.f), false);
		++Result.Buildings;
	}

	for (int32 Dirn = 0; Dirn < 2; ++Dirn)
	{
		FApexLanePath Lane;
		Lane.SpeedKmh = 70.f;
		Lane.CarsPer100m = 3.f;
		Lane.bLightTrailOnly = true;
		const float Lx = X + (Dirn == 0 ? -450.f : 450.f);
		for (float Y = 0.f; Y <= Len; Y += 2500.f)
		{
			Lane.Points.Add(FVector(Lx, Dirn == 0 ? Y1 - Y : Y0 + Y, DeckZ + 30.f));
		}
		Anchors->Lanes.Add(Lane);
	}
	FObb O;
	O.C = FVector2D(X, (Y0 + Y1) * 0.5f);
	O.AX = FVector2D(0.f, 1.f);
	O.Half = FVector2D(Len * 0.5f + 5000.f, 2500.f);
	AddObb(O);
}

// =================================================================================================== frontage

bool FApexCityGenerator::FrontageEligible(int32 Road, int32 Index, float Side) const
{
	const FApexTrackRoad& Rd = TrackPtr->GetRoad(Road);
	const FApexTrackSample& S = Rd.Samples[Index];
	if (!S.bRoad || S.bTunnel || FMath::Abs(S.Curvature) > 1.f / 8000.f)
	{
		return false;
	}
	if (!bHarborStyle && ZoneAt(Road, Index) != ApexCity::EZone::Strip)
	{
		return false;
	}
	const FVector2D P2 = To2(S.Location);
	const FVector2D N = Flat(S.Right) * Side;
	const float Z = (float)S.Location.Z;
	if (bHarborStyle && Z < LayoutPtr->GroundZ - 100.f)
	{
		return false;   // the open cut down to the bay tunnel: retaining walls stand there (ApexSetPiecesHarbor)
	}
	for (const float Off : { 100.f, 600.f, 1200.f })
	{
		if (!AtGrade(Query->GroundHeight(P2 + N * (S.HalfWidth + Off)), Z))
		{
			return false;
		}
	}
	if (Query->InWater(P2 + N * (S.HalfWidth + 1200.f), 300.f))
	{
		return false;
	}
	const float Base = S.HalfWidth + WallT;
	for (const float Off : { 1000.f, 2500.f, 4000.f })
	{
		if (Query->RoadClearance(P2 + N * (Base + Off), Off + 500.f) < Off - 300.f)
		{
			return false;   // another road is nearer than the band
		}
	}
	if (Query->NearTrackFeature(Road, S.Distance, 6000.f))
	{
		return false;
	}
	for (const float Off : { 300.f, 800.f, 2000.f })
	{
		if (Query->IsOccupied(P2 + N * (Base + CurbGap + Off)))
		{
			return false;
		}
	}
	return AirClear(To3(P2 + N * (Base + 800.f), Z + 500.f), 400.f);
}

void FApexCityGenerator::BuildFrontage()
{
	for (int32 R = 0; R < TrackPtr->GetNumRoads(); ++R)
	{
		const FApexTrackRoad& Road = TrackPtr->GetRoad(R);
		const int32 Num = Road.Samples.Num();
		if (Num < 8)
		{
			continue;
		}
		const int32 MinRun = FMath::CeilToInt(4000.f / FMath::Max(Road.Spacing, 1.f));
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			TArray<uint8> Ok;
			Ok.SetNumZeroed(Num);
			int32 FirstBad = INDEX_NONE;
			for (int32 I = 0; I < Num; ++I)
			{
				Ok[I] = FrontageEligible(R, I, (float)Side) ? 1 : 0;
				if (!Ok[I] && FirstBad == INDEX_NONE)
				{
					FirstBad = I;
				}
			}
			const int32 Start = (Road.bClosed && FirstBad != INDEX_NONE) ? FirstBad : 0;
			TArray<int32> Run;
			for (int32 K = 0; K < Num; ++K)
			{
				const int32 I = (Start + K) % Num;
				if (Ok[I])
				{
					Run.Add(I);
					continue;
				}
				if (Run.Num() >= MinRun)
				{
					BuildFrontRun(R, (float)Side, Run);
				}
				Run.Reset();
			}
			if (Run.Num() >= MinRun)
			{
				BuildFrontRun(R, (float)Side, Run);
			}
		}
	}
}

FApexCityGenerator::FRunPt FApexCityGenerator::RunAt(const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A) const
{
	if (Pts.Num() == 1)
	{
		return Pts[0];
	}
	const float X = FMath::Clamp(A, 0.f, Arc.Last());
	int32 Lo = 0;
	int32 Hi = Arc.Num() - 1;
	while (Hi - Lo > 1)
	{
		const int32 Mid = (Lo + Hi) / 2;
		if (Arc[Mid] <= X)
		{
			Lo = Mid;
		}
		else
		{
			Hi = Mid;
		}
	}
	const float Span = FMath::Max(Arc[Hi] - Arc[Lo], 0.01f);
	const float T = FMath::Clamp((X - Arc[Lo]) / Span, 0.f, 1.f);
	FRunPt Out;
	Out.P = FMath::Lerp(Pts[Lo].P, Pts[Hi].P, T);
	Out.N = FMath::Lerp(Pts[Lo].N, Pts[Hi].N, T).GetSafeNormal();
	Out.Z = FMath::Lerp(Pts[Lo].Z, Pts[Hi].Z, T);
	Out.RoadZ = FMath::Lerp(Pts[Lo].RoadZ, Pts[Hi].RoadZ, T);
	Out.Sample = T < 0.5f ? Pts[Lo].Sample : Pts[Hi].Sample;
	return Out;
}

void FApexCityGenerator::BuildFrontRun(int32 Road, float Side, const TArray<int32>& Indices)
{
	using ApexCity::EZone;
	const FApexTrackRoad& Rd = TrackPtr->GetRoad(Road);
	TArray<FRunPt> Pts;
	Pts.Reserve(Indices.Num());
	for (const int32 I : Indices)
	{
		const FApexTrackSample& S = Rd.Samples[I];
		FRunPt Pt;
		Pt.N = Flat(S.Right) * Side;
		Pt.P = To2(S.Location) + Pt.N * (S.HalfWidth + WallT + CurbGap);
		Pt.RoadZ = (float)S.Location.Z;
		Pt.Z = Query->GroundHeight(Pt.P + Pt.N * 250.f) + 40.f;
		Pt.Sample = I;
		Pts.Add(Pt);
		FrontMask[Road][I] |= Side > 0.f ? 2 : 1;
	}
	// Smooth the sidewalk level and keep it near the road.
	TArray<float> Zs;
	Zs.SetNum(Pts.Num());
	for (int32 K = 0; K < Pts.Num(); ++K)
	{
		float Sum = 0.f;
		int32 Cnt = 0;
		for (int32 J = FMath::Max(0, K - 3); J <= FMath::Min(Pts.Num() - 1, K + 3); ++J)
		{
			Sum += Pts[J].Z;
			++Cnt;
		}
		Zs[K] = FMath::Clamp(Sum / Cnt, Pts[K].RoadZ - 160.f, Pts[K].RoadZ + 30.f);
	}
	TArray<float> Arc;
	Arc.SetNum(Pts.Num());
	Arc[0] = 0.f;
	for (int32 K = 0; K < Pts.Num(); ++K)
	{
		Pts[K].Z = Zs[K];
		if (K > 0)
		{
			Arc[K] = Arc[K - 1] + Len2(Pts[K].P - Pts[K - 1].P);
		}
	}
	const float L = Arc.Last();
	if (L < 4000.f)
	{
		return;
	}

	// 1. Cross streets every 90..160 m (validated: the corridor must reach usable ground).
	struct FSeg
	{
		float A0;
		float A1;
		bool bCross;
	};
	TArray<FSeg> Segs;
	float BlockStart = 0.f;
	float NextCross = Stream.FRandRange(9000.f, 16000.f);
	for (float Pos = NextCross; Pos + 1400.f + 3000.f <= L; Pos += 1000.f)
	{
		if (Pos < NextCross || Pos - BlockStart < 3000.f)
		{
			continue;
		}
		const EZone Zc = ZoneAt(Road, RunAt(Pts, Arc, Pos + 700.f).Sample);
		if (PlaceCrossStreet(Pts, Arc, Pos, Pos + 1400.f, Zc, true))
		{
			Segs.Add({ BlockStart, Pos, false });
			Segs.Add({ Pos, Pos + 1400.f, true });
			BlockStart = Pos + 1400.f;
			NextCross = BlockStart + Stream.FRandRange(9000.f, 16000.f);
			Pos = BlockStart - 1000.f;
		}
		else
		{
			NextCross = Pos + 3000.f;
		}
	}
	Segs.Add({ BlockStart, L, false });

	const bool bCorners = PkCorner.Num() > 0;
	RunReserved.Reset();
	FacadeArcs.Reset();
	RunCross.Reset();
	for (int32 Sg = 0; Sg < Segs.Num(); ++Sg)
	{
		const FSeg& Seg = Segs[Sg];
		if (Seg.bCross)
		{
			const EZone Zc = ZoneAt(Road, RunAt(Pts, Arc, (Seg.A0 + Seg.A1) * 0.5f).Sample);
			PlaceCrossStreet(Pts, Arc, Seg.A0, Seg.A1, Zc, false);
			continue;
		}
		if (Seg.A1 - Seg.A0 < 500.f)
		{
			continue;
		}
		const bool bPrevCross = Sg > 0 && Segs[Sg - 1].bCross;
		const bool bNextCross = Sg + 1 < Segs.Num() && Segs[Sg + 1].bCross;
		const float SwA0 = Seg.A0 + (bPrevCross && bCorners ? 1000.f : 0.f);
		const float SwA1 = Seg.A1 - (bNextCross && bCorners ? 1000.f : 0.f);
		PlaceSidewalks(Road, Side, Pts, Arc, SwA0, SwA1);

		const EZone Zone = ZoneAt(Road, RunAt(Pts, Arc, (Seg.A0 + Seg.A1) * 0.5f).Sample);
		const ApexCity::FZoneProfile& Zp = ApexCity::GetZoneProfile(Zone);
		TArray<FPick> Facades;
		ResolveNames(Zp.Facades, Facades);

		// Corner building: its chamfer (local front-right, the +X end) goes to the cross street. Local +X runs with the
		// arc on one side of the road and against it on the other, so the corner sits at the block end or the start.
		const FPick* CornerPk = nullptr;
		for (const FPick& F : Facades)
		{
			ApexCity::FFacadeRoof Fr;
			if (ApexCity::GetFacadeRoof(F.Name, Fr) && Fr.bChamferRight)
			{
				CornerPk = &F;
			}
		}
		const FRunPt Pmid = RunAt(Pts, Arc, (Seg.A0 + Seg.A1) * 0.5f);
		const FVector2D LocalX = YawDir(ApexWorldMath::YawForLocalY(-Pmid.N));
		const FVector2D ArcDir = RunAt(Pts, Arc, FMath::Min(Seg.A1, (Seg.A0 + Seg.A1) * 0.5f + 200.f)).P - RunAt(Pts, Arc, FMath::Max(Seg.A0, (Seg.A0 + Seg.A1) * 0.5f - 200.f)).P;
		const bool bXWithArc = Dot2(LocalX, ArcDir) >= 0.f;

		float A = Seg.A0;
		float ALim = Seg.A1;
		if (CornerPk && bNextCross && bXWithArc && Stream.FRand() < 0.75f)
		{
			const float Wc = (float)(CornerPk->Box.Max.X - CornerPk->Box.Min.X);
			if (Seg.A1 - Seg.A0 >= Wc + 1000.f && PlaceFacadeBuilding(Pts, Arc, Seg.A1 - Wc, Wc, Zone, CornerPk) > 0.f)
			{
				FacadeArcs.Add(FVector2D(Seg.A1 - Wc, Seg.A1));
				ALim = Seg.A1 - Wc;
			}
		}
		if (CornerPk && bPrevCross && !bXWithArc && Stream.FRand() < 0.75f)
		{
			const float Used = PlaceFacadeBuilding(Pts, Arc, A, ALim - A, Zone, CornerPk);
			if (Used > 0.f)
			{
				FacadeArcs.Add(FVector2D(A, A + Used));
				A += Used;
			}
		}
		if (bPrevCross)
		{
			PlaceCorners(Road, Pts, Arc, Seg.A0, Seg.A1, true, Zone);
		}
		if (bNextCross)
		{
			PlaceCorners(Road, Pts, Arc, Seg.A0, Seg.A1, false, Zone);
		}

		int32 Serial = 0;
		const bool bAlleys = Zone == EZone::OldTown || Zone == EZone::Market;
		while (ALim - A >= 800.f)
		{
			// A construction lot (hoarding, dig, skip, scaffold) in place of a building, away from the corners.
			if ((Zone == EZone::OldTown || Zone == EZone::Market || Zone == EZone::Docks) && A > Seg.A0 + 1500.f && ALim - A >= 2800.f && Stream.FRand() < 0.06f)
			{
				const FRunPt Pc = RunAt(Pts, Arc, A + 650.f);
				const FVector2D LotAlong = (RunAt(Pts, Arc, A + 1300.f).P - RunAt(Pts, Arc, A).P).GetSafeNormal();
				FObb Lot;
				Lot.C = Pc.P + Pc.N * (SidewalkDepth + 800.f);
				Lot.AX = LotAlong;
				Lot.Half = FVector2D(650.f, 800.f);
				if (!LotAlong.IsNearlyZero() && ObbFree(Lot, 20.f) && PriorClaimFree(Lot))
				{
					PlaceRoadworks(Pc.P, LotAlong, Pc.N, Pc.Z + SidewalkTop);
					AddObb(Lot);
					RunReserved.Add(FVector2D(A, A + 1300.f));
					FacadeArcs.Add(FVector2D(A, A + 1300.f));
					A += 1300.f;
					continue;
				}
			}
			const bool bWantFacade = Stream.FRand() < (Facades.Num() > 0 ? Zp.FacadeShare : Zp.FacadeShare * 0.6f) || PkShopfront.Num() == 0 || ALim - A < 1000.f;
			if (bWantFacade)
			{
				const float Used = PlaceFacadeBuilding(Pts, Arc, A, ALim - A, Zone);
				if (Used > 0.f)
				{
					FacadeArcs.Add(FVector2D(A, A + Used));
					A += Used;
					// Now and then a narrow service alley between two buildings.
					if (bAlleys && ALim - A > 2000.f && Stream.FRand() < 0.12f)
					{
						A += 300.f;
					}
					continue;
				}
			}
			if (ALim - A < 1000.f)
			{
				break;
			}
			const int32 Mods = Stream.RandRange(2, 4);
			for (int32 M = 0; M < Mods && ALim - A >= 1000.f; ++M)
			{
				PlaceShopModule(RunAt(Pts, Arc, A), RunAt(Pts, Arc, A + 1000.f), Zone, Serial++);
				A += 1000.f;
			}
		}
		if (Zp.bBackBuildings)
		{
			PlaceBackBuildings(Pts, Arc, Seg.A0, Seg.A1, Zone);
		}
		PlaceStreetDressing(Road, Pts, Arc, Seg.A0, Seg.A1, Zone, 800.f);
	}

	// Lantern strings over the cross streets, between the two corner buildings (both stand by now).
	for (const FCrossInfo& Cs : RunCross)
	{
		PlaceCrossLanterns(Cs);
	}
}

void FApexCityGenerator::PlaceSidewalks(int32 Road, float Side, const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float A1)
{
	const FApexTrackRoad& Rd = TrackPtr->GetRoad(Road);
	float A = A0;
	while (A1 - A >= 150.f)
	{
		const float Rem = A1 - A;
		const float Len = Rem >= 1000.f ? 1000.f : (Rem >= 500.f ? 500.f : Rem);
		const FRunPt P0 = RunAt(Pts, Arc, A);
		const FRunPt P1 = RunAt(Pts, Arc, A + Len);
		const FApexTrackSample& S = Rd.Samples[P0.Sample];
		const bool bWall = Side > 0.f ? S.bWallR : S.bWallL;
		const FStyle St{ EApexWorldLayer::Street, !bWall, false, 80000.f, true, 0 };
		const FVector2D N = (P0.N + P1.N).GetSafeNormal();
		const float Z = (P0.Z + P1.Z) * 0.5f;
		const FPick* Pk = nullptr;
		if (Len >= 1000.f && PkSidewalk10.Num() > 0)
		{
			Pk = &PkSidewalk10[0];
		}
		else if (PkSidewalk5.Num() > 0)
		{
			Pk = &PkSidewalk5[0];
		}
		else if (PkSidewalk10.Num() > 0)
		{
			Pk = &PkSidewalk10[0];
		}
		if (Pk)
		{
			AddPiece(*Pk, PlaceFront(*Pk, P0.P, P1.P, N, Z, 1.f), St);
		}
		else
		{
			const FVector2D Along = P1.P - P0.P;
			Box(CM_ConcreteLight, To3((P0.P + P1.P) * 0.5f + N * (SidewalkDepth * 0.5f), Z + SidewalkTop - 34.f), To3(Along), FVector::UpVector,
				FVector(Len2(Along) + 4.f, SidewalkDepth, 68.f), St);
		}
		// Podium: beside an embanked road the ground falls away under the sidewalk and the shop row behind it.
		// A concrete block from the ground up to just under the paving keeps both from floating.
		{
			const float Depth = SidewalkDepth + ShopDepth + 60.f;
			float GMin = TNumericLimits<float>::Max();
			for (const FVector2D& Edge : { P0.P, P1.P })
			{
				GMin = FMath::Min(GMin, Query->GroundHeight(Edge + N * (SidewalkDepth * 0.5f)));
				GMin = FMath::Min(GMin, Query->GroundHeight(Edge + N * Depth));
			}
			const float Top = Z + SidewalkTop - 2.f;
			if (Top - GMin > 60.f)
			{
				const FVector2D Along = P1.P - P0.P;
				const float Bottom = GMin - 50.f;
				Box(CM_Concrete, To3((P0.P + P1.P) * 0.5f + N * (20.f + (Depth - 20.f) * 0.5f), (Top + Bottom) * 0.5f), To3(Along), FVector::UpVector,
					FVector(Len2(Along) + 4.f, Depth - 20.f, Top - Bottom), FStyle{ EApexWorldLayer::Street, false, true, 80000.f, true, 0 });
			}
		}
		A += Len;
	}
}

void FApexCityGenerator::PlaceShopModule(const FRunPt& P0, const FRunPt& P1, ApexCity::EZone Zone, int32 Serial)
{
	const FVector2D A = P0.P + P0.N * SidewalkDepth;
	const FVector2D B = P1.P + P1.N * SidewalkDepth;
	const FVector2D Along = (B - A).GetSafeNormal();
	FVector2D N = Rot90(Along);
	if (Dot2(N, P0.N) < 0.f)
	{
		N = -N;
	}
	const float Width = Len2(B - A);
	const float Z = (P0.Z + P1.Z) * 0.5f + SidewalkTop;
	const FVector2D Mid = (A + B) * 0.5f;
	const FStyle Shop{ EApexWorldLayer::Street, true, true, 60000.f, true, 0 };
	if (PkShopfront.Num() > 0)
	{
		// A shop never repeats within 70 m: least recently used, by where its last three copies stand.
		(void)Stream.RandRange(0, 1);   // the layout after this keeps its random sequence
		FRandomStream Choose(Serial * 104729 + int32(A.X * 0.1f) + int32(A.Y * 0.07f));
		int32 Best = 0;
		float BestScore = -1.f;
		for (int32 K = 0; K < PkShopfront.Num(); ++K)
		{
			float Near = 60000.f;
			for (const TPair<int32, FVector2D>& Seen : ShopSpots)
			{
				if (Seen.Key == K)
				{
					Near = FMath::Min(Near, (float)FVector2D::Distance(Seen.Value, Mid));
				}
			}
			const float Score = Near * Choose.FRandRange(0.6f, 1.f);
			if (Score > BestScore)
			{
				BestScore = Score;
				Best = K;
			}
		}
		ShopSpots.Emplace(Best, Mid);
		const FPick& Pk = PkShopfront[Best];
		// Custom data 4 = 7 marks a shopfront for M_Apex_CityNeon: the blade box shows a word instead of a blank slab.
		// The neon runs at under half strength here, or the 3D letters bloom into a white bar.
		// (own stream: the city layout after this must not depend on it)
		FRandomStream Look(Serial * 7919 + int32(A.X));
		float CD[ApexWorldCD::Num] = { 1.f, 1.f, 1.f, Look.FRandRange(0.36f, 0.5f), 7.f, Look.FRand(), 0.3f, 0.f };
		AddPiece(Pk, PlaceFront(Pk, A, B, -N, Z, 1.f), Shop, CD);
	}
	else
	{
		const FStyle Glow{ EApexWorldLayer::Street, false, false, 70000.f, true, 0 };
		const FVector Up = FVector::UpVector;
		Box(CM_Dark, To3(Mid + N * (ShopDepth * 0.5f), Z + 380.f), To3(Along), Up, FVector(Width, ShopDepth, 760.f), Shop);
		Box(Stream.FRand() < 0.6f ? CM_WindowWarm : CM_WindowCool, To3(Mid - N * 6.f, Z + 220.f), To3(Along), Up, FVector(Width * 0.84f, 8.f, 300.f), Glow);
		const int32 Col = Stream.RandRange(0, ApexCity::NumSignColors() - 1);
		Box(NeonMatFor(Col), To3(Mid - N * 10.f, Z + 560.f), To3(Along), Up, FVector(Width * 0.7f, 12.f, 70.f), Glow);
		Box(NeonMatFor(Col + 1), To3(Mid - N * 70.f, Z + 430.f), To3(Along), Up, FVector(Width * 0.96f, 140.f, 14.f), Glow);
	}
	if (Serial % 3 == 1)
	{
		Light(To3(Mid - N * 430.f, Z + 380.f), FLinearColor(1.f, 0.8f, 0.58f), 750.f, 1500.f, 1);
	}
	FObb O;
	O.C = Mid + N * (ShopDepth * 0.5f);
	O.AX = Along;
	O.Half = FVector2D(Width * 0.5f, ShopDepth * 0.5f + 20.f);
	AddObb(O);
	++Result.Buildings;
}

float FApexCityGenerator::PlaceFacadeBuilding(const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float MaxLen, ApexCity::EZone Zone, const FPick* Forced)
{
	const ApexCity::FZoneProfile& Zp = ApexCity::GetZoneProfile(Zone);
	TArray<FPick> Facades;
	if (!Forced)
	{
		ResolveNames(Zp.Facades, Facades);
		// The corner building's chamfer only reads at a corner (PlaceCorners / BuildFrontRun put it there).
		Facades.RemoveAll([](const FPick& F)
		{
			ApexCity::FFacadeRoof Fr;
			return ApexCity::GetFacadeRoof(F.Name, Fr) && Fr.bChamferRight;
		});
	}
	const FStyle St{ EApexWorldLayer::Street, true, true, 0.f, true, 0 };
	for (int32 Try = 0; Try < (Forced ? 1 : 3); ++Try)
	{
		const FPick* Pk = Forced ? Forced : PickFrom(Facades, Stream);
		const float W = Pk ? (float)(Pk->Box.Max.X - Pk->Box.Min.X) : Stream.FRandRange(1200.f, 2400.f);
		const float Dp = Pk ? (float)(Pk->Box.Max.Y - Pk->Box.Min.Y) : Stream.FRandRange(1200.f, 2000.f);
		if (W > MaxLen + 1.f || W < 400.f)
		{
			continue;
		}
		const FRunPt P0 = RunAt(Pts, Arc, A0);
		const FRunPt P1 = RunAt(Pts, Arc, A0 + W);
		const FVector2D A = P0.P + P0.N * SidewalkDepth;
		const FVector2D B = P1.P + P1.N * SidewalkDepth;
		const FVector2D Along = (B - A).GetSafeNormal();
		FVector2D N = Rot90(Along);
		if (Dot2(N, P0.N) < 0.f)
		{
			N = -N;
		}
		// Wide buildings need a straight front: the curb chord may not bow more than 60 cm away from the arc.
		if (W > 1100.f)
		{
			const FRunPt Pm = RunAt(Pts, Arc, A0 + W * 0.5f);
			const FVector2D ChordMid = (P0.P + P1.P) * 0.5f;
			if (FMath::Abs(Dot2(Pm.P - ChordMid, N)) > 60.f)
			{
				continue;
			}
		}
		FObb O;
		O.C = (A + B) * 0.5f + N * (Dp * 0.5f);
		O.AX = Along;
		O.Half = FVector2D(Len2(B - A) * 0.5f, Dp * 0.5f);
		if (!ObbFree(O, 20.f) || !PriorClaimFree(O) || Query->InWater(O.C + N * (Dp * 0.5f), 300.f) || !Terrain.IsInside(O.C))
		{
			continue;
		}
		const float Z = (P0.Z + P1.Z) * 0.5f + SidewalkTop;
		if (Pk)
		{
			float CD[ApexWorldCD::Num];
			BuildingCD(CD, Zp.LitBonus);
			const FTransform X = PlaceFront(*Pk, A, B, -N, Z, 1.f);
			AddPiece(*Pk, X, St, CD);
			ApexCity::FFacadeRoof Fr;
			if (ApexCity::GetFacadeRoof(Pk->Name, Fr))
			{
				PlaceFacadeRoof(*Pk, X, -N, Zone);
				PlaceFacadeSigns(*Pk, X, Zone);
				FacadeEnds.Add({ O.C, Along, N, O.Half, Z, Fr.RoofZ });
				// Now and then a building under repair: scaffolding up its front, over the sidewalk.
				const float ScaffoldChance = Zone == ApexCity::EZone::Downtown ? 0.06f : (Zone == ApexCity::EZone::Strip ? 0.f : 0.12f);
				if (Stream.FRand() < ScaffoldChance)
				{
					PlaceScaffold(FTransform(X.GetRotation(), X.GetLocation()), W, Fr.RoofZ);
					RunReserved.Add(FVector2D(A0, A0 + W));
				}
				if ((Result.Buildings & 1) == 0)
				{
					// Warm spill from the ground-floor shops onto the sidewalk.
					Light(To3(O.C - N * (Dp * 0.5f + 430.f), Z + 380.f), FLinearColor(1.f, 0.8f, 0.58f), 750.f, 1500.f, 1);
				}
			}
			else
			{
				PlaceRoofDressing(*Pk, X, -N, 0.f);
				PlaceBuildingSigns(O.C - N * (Dp * 0.5f), -N, Along, W, Z, (float)Pk->Box.Max.Z, 1);
			}
		}
		else
		{
			const float H = Stream.FRandRange(Zp.FallbackFrontHeightM.X, Zp.FallbackFrontHeightM.Y) * 100.f;
			Kit->AddBuilding(O.C, ApexWorldMath::YawForLocalX(Along), Len2(B - A), Dp, H, true, -N, false);
			PlaceBuildingSigns(O.C - N * (Dp * 0.5f), -N, Along, W, Z, H, 1);
		}
		AddObb(O);
		++Result.Buildings;
		return W;
	}
	return 0.f;
}

// ------------------------------------------------------------------ facade buildings: signs, roofs

namespace ApexCityGen
{
	/** Sign slots on the assembled facade buildings, in the building's local frame (front along +X at Y = 0, Z up).
	 *  Picked from the placement JSONs where the facade has no balcony, AC unit, awning or built-in blade. */
	enum class ESlot : uint8 { Blade, Box, Script, Icon, Screen };
	struct FSignSlot
	{
		float X;
		float Z;
		ESlot Kind;
	};
	struct FSlotRow
	{
		const TCHAR* Name;
		FSignSlot Slots[5];
		int32 Num;
	};
	inline const FSlotRow* SignSlotsFor(const FName& Name)
	{
		static const FSlotRow Rows[] = {
			{ TEXT("SM_Env_FacBld_NeonArcade5F"), { { 600.f, 1320.f, ESlot::Script }, { 200.f, 1640.f, ESlot::Icon }, { 1000.f, 1640.f, ESlot::Icon }, { 1140.f, 1000.f, ESlot::Blade }, { 60.f, 1000.f, ESlot::Blade } }, 5 },
			{ TEXT("SM_Env_FacBld_OfficeBlock"), { { 40.f, 520.f, ESlot::Blade }, { 1000.f, 1250.f, ESlot::Screen }, { 1600.f, 330.f, ESlot::Box }, { 300.f, 2250.f, ESlot::Icon }, { 1700.f, 2250.f, ESlot::Script } }, 5 },
			{ TEXT("SM_Env_FacBld_Tower16F"), { { 600.f, 900.f, ESlot::Screen }, { 600.f, 2500.f, ESlot::Script }, { 600.f, 4300.f, ESlot::Icon }, { 0.f, 0.f, ESlot::Box }, { 0.f, 0.f, ESlot::Box } }, 3 },
			{ TEXT("SM_Env_FacBld_Warehouse3F"), { { 700.f, 760.f, ESlot::Script }, { 40.f, 500.f, ESlot::Blade }, { 1700.f, 760.f, ESlot::Icon }, { 0.f, 0.f, ESlot::Box }, { 0.f, 0.f, ESlot::Box } }, 3 },
			{ TEXT("SM_Env_FacBld_CornerBuilding6F"), { { 30.f, 960.f, ESlot::Blade }, { 300.f, 1100.f, ESlot::Icon }, { 0.f, 0.f, ESlot::Box }, { 0.f, 0.f, ESlot::Box }, { 0.f, 0.f, ESlot::Box } }, 2 },
			{ TEXT("SM_Env_FacBld_Residential10F"), { { 800.f, 3850.f, ESlot::Icon }, { 0.f, 0.f, ESlot::Box }, { 0.f, 0.f, ESlot::Box }, { 0.f, 0.f, ESlot::Box }, { 0.f, 0.f, ESlot::Box } }, 1 },
		};
		for (const FSlotRow& R : Rows)
		{
			if (Name == FName(R.Name))
			{
				return &R;
			}
		}
		return nullptr;
	}

	/** Attach length of an overhead span from its name ("..._24m_..." -> 2400 cm). */
	inline float SpanLength(const FName& Name)
	{
		TArray<FString> Parts;
		Name.ToString().ParseIntoArray(Parts, TEXT("_"));
		for (const FString& Part : Parts)
		{
			if (Part.Len() >= 2 && Part.EndsWith(TEXT("m")) && FChar::IsDigit(Part[0]))
			{
				return FCString::Atof(*Part.LeftChop(1)) * 100.f;
			}
		}
		return 0.f;
	}

	/** Wire attach point (local) of a utility pole: the crossarm runs along local Y, wires leave along local X. */
	inline FVector PoleWireTop(const FName& Name, float Lateral)
	{
		if (StartsWith(Name, TEXT("SM_Ovh_UtilityPole_C")))
		{
			return FVector(16.f, Lateral * 145.f, 996.f);
		}
		if (StartsWith(Name, TEXT("SM_Ovh_UtilityPole_B")))
		{
			return FVector(18.f, Lateral * 105.f, 1130.f);
		}
		return FVector(17.5f, Lateral * 110.f, 1080.f);
	}
}

void FApexCityGenerator::PlaceFacadeSigns(const FPick& P, const FTransform& X, ApexCity::EZone Zone)
{
	const ApexCityGen::FSlotRow* Row = ApexCityGen::SignSlotsFor(P.Name);
	if (!Row)
	{
		return;
	}
	const ApexCity::FZoneProfile& Zp = ApexCity::GetZoneProfile(Zone);
	const FStyle Sign{ EApexWorldLayer::Street, false, false, 60000.f, true, 0 };
	const FStyle Screen{ EApexWorldLayer::Street, false, false, 100000.f, true, 0 };
	const float Yaw = (float)X.Rotator().Yaw;
	const FVector2D Face = YawDir(Yaw + 90.f);   // local +Y: toward the road
	const float FillChance = Zone == ApexCity::EZone::Docks ? 0.45f : 0.8f;
	int32 Lit = 0;
	bool bScreen = false;
	for (int32 K = 0; K < Row->Num; ++K)
	{
		const ApexCityGen::FSignSlot& Sl = Row->Slots[K];
		const TArray<FPick>* List = nullptr;
		float Scale = Stream.FRandRange(1.f, 1.25f);
		const FStyle* Style = &Sign;
		switch (Sl.Kind)
		{
		case ApexCityGen::ESlot::Blade: List = &PkBlade; break;
		case ApexCityGen::ESlot::Box: List = &PkBox; break;
		case ApexCityGen::ESlot::Script: List = Stream.FRand() < 0.5f ? &PkScript : &PkBox; Scale = Stream.FRandRange(1.3f, 1.8f); break;
		case ApexCityGen::ESlot::Icon: List = &PkIcon; Scale = Stream.FRandRange(1.4f, 2.f); break;
		case ApexCityGen::ESlot::Screen: List = &PkScreens; Scale = 1.f; Style = &Screen; break;
		}
		const bool bWant = Sl.Kind == ApexCityGen::ESlot::Screen ? (!bScreen && Stream.FRand() < Zp.ScreenChance) : Stream.FRand() < FillChance;
		if (!bWant || !List)
		{
			continue;
		}
		const FPick* Pk = PickFrom(*List, Stream);
		if (!Pk || StartsWith(Pk->Name, TEXT("SM_Prop_NeonPoleSign")))
		{
			continue;
		}
		if (Sl.Kind == ApexCityGen::ESlot::Screen)
		{
			// Screens must fit the free wall: the big 17 m one only on the wide office front.
			const float Wd = (float)(Pk->Box.Max.X - Pk->Box.Min.X);
			const float FrontW = (float)(P.Box.Max.X - P.Box.Min.X);
			if (Wd > FrontW * 0.6f)
			{
				continue;
			}
			bScreen = true;
		}
		const FVector W = X.TransformPosition(FVector(Sl.X, 6.f, Sl.Z));
		AddPiece(*Pk, FTransform(FRotator(0.f, Yaw, 0.f), W, FVector(Scale)), *Style);
		++Result.Props;
		if ((Lit++ & 1) == 0)
		{
			const int32 Col = Stream.RandRange(0, ApexCity::NumSignColors() - 1);
			const float Out = FMath::Max(380.f, (float)Pk->Box.Max.Y * Scale + 230.f);
			Light(W + To3(Face) * Out + FVector(0.f, 0.f, (float)Pk->Box.Max.Z * Scale * 0.5f), StreetGlow(Col), 1100.f, 1800.f, 1);
		}
	}
}

void FApexCityGenerator::PlaceFacadeRoof(const FPick& P, const FTransform& X, const FVector2D& ToRoad, ApexCity::EZone Zone)
{
	ApexCity::FFacadeRoof Fr;
	if (!ApexCity::GetFacadeRoof(P.Name, Fr))
	{
		return;
	}
	const FStyle Roof{ EApexWorldLayer::Near, false, false, 60000.f, false, 0 };
	const float Yaw = (float)X.Rotator().Yaw;
	// Clutter on the roof slab (not the parapet top), at least 1.5 m inside the parapet, off the stair hut and vents.
	TArray<FVector> Taken = Fr.Avoid;
	if (PkRoofProp.Num() > 0)
	{
		const float Area = Fr.Size.X * Fr.Size.Y / 1.0e4f;   // m2
		const int32 Want = FMath::Clamp(FMath::RoundToInt(Area / 70.f * FMath::Min(DensityScale, 1.5f)), 2, 7);
		int32 Placed = 0;
		for (int32 Try = 0; Try < Want * 4 && Placed < Want; ++Try)
		{
			const FPick* Prop = PickFrom(PkRoofProp, Stream);
			if (!Prop)
			{
				break;
			}
			const FVector Ext = Prop->Box.GetExtent();
			const float R = (float)FMath::Max(Ext.X, Ext.Y);
			const float Margin = 150.f + R;
			if (Fr.Size.X - 2.f * Margin < 0.f || Fr.Size.Y - 2.f * Margin < 0.f)
			{
				continue;
			}
			const FVector Lp(Stream.FRandRange(Margin, Fr.Size.X - Margin), -Stream.FRandRange(Margin, Fr.Size.Y - Margin), Fr.RoofZ);
			bool bFree = true;
			for (const FVector& T : Taken)
			{
				bFree &= FVector2D::Distance(FVector2D(Lp.X, Lp.Y), FVector2D(T.X, T.Y)) > (float)T.Z + R + 60.f;
			}
			if (!bFree)
			{
				continue;
			}
			Taken.Add(FVector(Lp.X, Lp.Y, R));
			const FVector W = X.TransformPosition(Lp);
			AddPiece(*Prop, FTransform(FRotator(0.f, Yaw + Stream.RandRange(0, 3) * 90.f, 0.f), W), Roof);
			++Placed;
			++Result.Props;
		}
	}
	// Now and then a lit roof sign along a wide front, behind the parapet, facing the road.
	if (Fr.Size.X >= 1600.f && Zone != ApexCity::EZone::Docks && Stream.FRand() < 0.3f)
	{
		for (const FPick& Sign : PkRoofSign)
		{
			const float Wd = (float)(Sign.Box.Max.X - Sign.Box.Min.X);
			if (!StartsWith(Sign.Name, TEXT("SM_Sign_Roof_")) || Wd > Fr.Size.X - 100.f)
			{
				continue;
			}
			const FVector W = X.TransformPosition(FVector(Fr.Size.X * 0.5f, -150.f, Fr.RoofZ));
			AddPiece(Sign, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(ToRoad), 0.f), W), FStyle{ EApexWorldLayer::Near, false, false, 0.f, true, 0 });
			Light(W + FVector(0.f, 0.f, 500.f) + To3(ToRoad) * 400.f, ApexCity::SignColor(1), 6000.f, 3500.f, 2);
			++Result.Props;
			break;
		}
	}
}

void FApexCityGenerator::PlaceBackBuildings(const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float A1, ApexCity::EZone Zone)
{
	const ApexCity::FZoneProfile& Zp = ApexCity::GetZoneProfile(Zone);
	TArray<FPick> Backs;
	ResolveNames(Zp.Backs, Backs);
	float A = A0 + Stream.FRandRange(0.f, 600.f);
	int32 Guard = 0;
	// Share of the back row built from the facade kit's modules (detailed walls instead of the low-poly city blocks).
	float ModShare = 0.f;
	FIntPoint ModFloors(3, 6);
	switch (Zone)
	{
	case ApexCity::EZone::OldTown: ModShare = 0.5f; ModFloors = FIntPoint(4, 7); break;
	case ApexCity::EZone::Market: ModShare = 0.5f; ModFloors = FIntPoint(3, 6); break;
	case ApexCity::EZone::Docks: ModShare = 0.35f; ModFloors = FIntPoint(2, 4); break;
	case ApexCity::EZone::Downtown: ModShare = 0.35f; ModFloors = FIntPoint(6, 10); break;
	default: break;
	}
	while (A < A1 - 800.f && Guard++ < 80)
	{
		const bool bModular = Stream.FRand() < ModShare;
		const int32 ModBays = Stream.RandRange(3, 6);
		const int32 ModDepth = Stream.RandRange(3, 4);
		const FPick* Pk = bModular ? nullptr : PickFrom(Backs, Stream);
		const float S = Stream.FRandRange(0.92f, 1.08f);
		const float SZ = Stream.FRandRange(0.95f, 1.08f);
		const float W = bModular ? ModBays * 400.f : (Pk ? (float)(Pk->Box.Max.X - Pk->Box.Min.X) * S : Stream.FRandRange(2000.f, 4200.f));
		const float Dp = bModular ? ModDepth * 400.f : (Pk ? (float)(Pk->Box.Max.Y - Pk->Box.Min.Y) * S : Stream.FRandRange(1800.f, 3200.f));
		const FRunPt P0 = RunAt(Pts, Arc, A);
		const FRunPt P1 = RunAt(Pts, Arc, FMath::Min(A + W, Arc.Last()));
		FVector2D Along = (P1.P - P0.P).GetSafeNormal();
		if (Along.IsNearlyZero())
		{
			Along = Rot90(P0.N) * -1.f;
		}
		FVector2D N = Rot90(Along);
		if (Dot2(N, P0.N) < 0.f)
		{
			N = -N;
		}
		const float Setback = Stream.FRandRange(Zp.SetbackM.X, Zp.SetbackM.Y) * 100.f;
		const FVector2D Front = P0.P + Along * (W * 0.5f) + N * (SidewalkDepth + ShopDepth + Setback);
		const FVector2D C = Front + N * (Dp * 0.5f);
		FObb O;
		O.C = C;
		O.AX = Along;
		O.Half = FVector2D(W * 0.5f, Dp * 0.5f);
		const bool bOk = Terrain.IsInside(C) && !Query->InWater(C, FMath::Max(W, Dp) * 0.5f + 500.f) && ObbFree(O, 250.f) &&
			Query->FootprintClear(C, Along, W * 0.5f, Dp * 0.5f, 1000.f) && PriorClaimFree(O);
		if (!bOk)
		{
			A += 1000.f;
			continue;
		}
		float GZ = Query->GroundHeight(C);
		for (int32 I = -1; I <= 1; I += 2)
		{
			for (int32 J = -1; J <= 1; J += 2)
			{
				GZ = FMath::Min(GZ, Query->GroundHeight(C + Along * (W * 0.5f * I) + N * (Dp * 0.5f * J)));
			}
		}
		GZ -= 100.f;
		const float Yaw = ApexWorldMath::YawForLocalY(-N);
		if (bModular)
		{
			// Front faces the road (-N): local +X = Rot90(N). The ground floor sits on the front's own ground.
			const FVector2D MX = Rot90(N);
			const float FrontZ = FMath::Min(Query->GroundHeight(Front - MX * (W * 0.45f)), Query->GroundHeight(Front + MX * (W * 0.45f))) - 15.f;
			const int32 Floors = Stream.RandRange(ModFloors.X, ModFloors.Y);
			if (PlaceModularBuilding(Front - MX * (W * 0.5f), MX, FrontZ, ModBays, ModDepth, Floors, Zone))
			{
				AddObb(O);
				++Result.Buildings;
				A += W + Stream.FRandRange(200.f, 800.f);
				continue;
			}
		}
		float H;
		if (Pk)
		{
			float CD[ApexWorldCD::Num];
			BuildingCD(CD, Zp.LitBonus);
			const FTransform X = PlaceCentered(*Pk, C, Yaw, GZ, FVector(S, S, SZ));
			AddPiece(*Pk, X, FStyle{ EApexWorldLayer::Near, true, true, 0.f, true, 0 }, CD);
			H = (float)Pk->Box.Max.Z * SZ;
			PlaceRoofDressing(*Pk, X, -N, Setback + SidewalkDepth);
		}
		else
		{
			H = Stream.FRandRange(Zp.FallbackBackHeightM.X, Zp.FallbackBackHeightM.Y) * 100.f;
			Kit->AddBuilding(C, ApexWorldMath::YawForLocalX(Along), W, Dp, H, true, -N, false);
		}
		PlaceBuildingSigns(Front, -N, Along, W, GZ, H, Zp.SignsPerBack);
		AddObb(O);
		++Result.Buildings;
		A += W + Stream.FRandRange(200.f, 800.f);
	}
}

// ------------------------------------------------------------------ modular buildings (environment_facades kit)

namespace ApexCityGen
{
	/** One wall style of the facade kit (names without the SM_Env_Fac_ prefix). */
	struct FModStyle
	{
		const TCHAR* Win[3];       // window modules, the first one dominant
		const TCHAR* Side[3];      // side walls past the first bay (party walls / plain)
		const TCHAR* Corner;       // outer corner
		const TCHAR* Top;          // cornice / parapet along the roof line
		const TCHAR* TopCorner;
		bool bLedges;
		bool bNeon;
	};
	inline const FModStyle& ModStyle(int32 Index)
	{
		static const FModStyle Styles[] = {
			{ { TEXT("Win_Punched_Brick_4m"), TEXT("Win_Punched_Brick_4m"), TEXT("Win_Shutter_Plaster_4m_A") },
				{ TEXT("Wall_Party_Brick_4m_A"), TEXT("Wall_Party_Brick_4m_B"), TEXT("Wall_Brick_4m") }, TEXT("Corner_Outer_Quoin"), TEXT("Cornice_4m"), TEXT("Cornice_Corner"), true, false },
			{ { TEXT("Win_Punched_Plaster_4m"), TEXT("Win_Shutter_Plaster_4m_A"), TEXT("Win_Shutter_Plaster_4m_B") },
				{ TEXT("Wall_Party_Plaster_4m_A"), TEXT("Wall_Party_Plaster_4m_B"), TEXT("Wall_Plaster_4m") }, TEXT("Corner_Outer_Stone"), TEXT("Cornice_4m"), TEXT("Cornice_Corner"), true, false },
			{ { TEXT("Win_Punched_Concrete_4m"), TEXT("Win_Punched_Concrete_4m"), TEXT("Win_Grid_4m") },
				{ TEXT("Wall_Concrete_4m"), TEXT("Wall_Tile_4m"), TEXT("Wall_Concrete_4m") }, TEXT("Corner_Outer_Alu"), TEXT("Parapet_Metal_4m"), TEXT("Parapet_Metal_Corner"), false, false },
			{ { TEXT("Win_Grid_4m"), TEXT("Win_Fins_4m"), TEXT("Win_Ribbon_4m") },
				{ TEXT("Wall_Pilaster_4m"), TEXT("Wall_Concrete_4m"), TEXT("Wall_Concrete_4m") }, TEXT("Corner_Outer_Alu"), TEXT("Parapet_Plain_4m"), TEXT("Parapet_Plain_Corner"), false, false },
			{ { TEXT("Win_Ribbon_Neon_4m"), TEXT("Win_Ribbon_Neon_4m_B"), TEXT("Win_Ribbon_4m") },
				{ TEXT("Wall_Metal_4m"), TEXT("Wall_Metal_4m"), TEXT("Wall_Concrete_4m") }, TEXT("Corner_Outer_Metal_Neon"), TEXT("Parapet_Metal_4m"), TEXT("Parapet_Metal_Corner"), false, true },
			{ { TEXT("Win_Louver_4m"), TEXT("Win_Ribbon_4m"), TEXT("Win_Punched_Concrete_4m") },
				{ TEXT("Wall_Metal_4m"), TEXT("Wall_Concrete_4m"), TEXT("Wall_Metal_4m") }, TEXT("Corner_Outer_Stone"), TEXT("Parapet_Plain_4m"), TEXT("Parapet_Plain_Corner"), false, false },
		};
		return Styles[FMath::Clamp(Index, 0, (int32)UE_ARRAY_COUNT(Styles) - 1)];
	}
	inline FString FacName(const TCHAR* Short)
	{
		return FString(TEXT("SM_Env_Fac_")) + Short;
	}
}

bool FApexCityGenerator::PlaceModularBuilding(const FVector2D& FrontLeft, const FVector2D& AX, float BaseZ, int32 Bays, int32 DepthBays, int32 Floors, ApexCity::EZone Zone)
{
	using ApexCity::EZone;
	auto Fac = [this](const TCHAR* Short) { return Named(*FacName(Short)); };
	if (!Fac(TEXT("Wall_Concrete_4m")) || !Fac(TEXT("GF_Wall_4m")) || Bays < 2 || DepthBays < 2 || Floors < 2)
	{
		return false;
	}
	// Style by zone.
	const float R = Stream.FRand();
	int32 StyleIdx;
	switch (Zone)
	{
	case EZone::OldTown: StyleIdx = R < 0.4f ? 0 : (R < 0.8f ? 1 : 2); break;
	case EZone::Market:  StyleIdx = R < 0.35f ? 1 : (R < 0.65f ? 0 : 4); break;
	case EZone::Docks:   StyleIdx = R < 0.5f ? 5 : (R < 0.8f ? 0 : 2); break;
	default:             StyleIdx = R < 0.35f ? 3 : (R < 0.65f ? 2 : 4); break;
	}
	const ApexCityGen::FModStyle& Ms = ApexCityGen::ModStyle(StyleIdx);
	const float W = Bays * 400.f;
	const float D = DepthBays * 400.f;
	const float H = Floors * 400.f;
	const FTransform B(FRotator(0.f, ApexWorldMath::YawForLocalX(AX), 0.f), To3(FrontLeft, BaseZ));
	// Wall skins: no collision (the core box carries it), no shadow (the core casts it), no Lumen cards. The skins go
	// at 350 m (the core reads as the building's mass beyond that), attachments at 120 m, neon at 500 m.
	const FStyle Skin{ EApexWorldLayer::Near, false, false, 35000.f, false, 0 };
	const FStyle Detail{ EApexWorldLayer::Near, false, false, 12000.f, false, 0 };
	const FStyle Glow{ EApexWorldLayer::Near, false, false, 50000.f, false, 0 };
	float CD[ApexWorldCD::Num];
	BuildingCD(CD, ApexCity::GetZoneProfile(Zone).LitBonus);
	auto Put = [&](const FPick* Pk, float X, float Y, float Z, float Yaw, const FStyle& St)
	{
		if (!Pk)
		{
			return;
		}
		AddPiece(*Pk, FTransform(FRotator(0.f, Yaw, 0.f), FVector(X, Y, Z)) * B, St, CD);
		++StatModules;
	};

	// Window pick per floor (mostly the dominant one), plain-wall columns at the edges of wide fronts.
	const FPick* WinMain = Fac(Ms.Win[0]);
	const FPick* WinAlt = Fac(Ms.Win[Stream.RandRange(1, 2)]);
	const FPick* SideWin = WinMain;
	const bool bEdgeWall = Bays >= 4 && Stream.FRand() < 0.4f;
	const FPick* PlainFront = Fac(Ms.Side[2]);

	// Ground floor modules by zone.
	TArray<const TCHAR*, TInlineAllocator<6>> Gf;
	switch (Zone)
	{
	case EZone::Docks: Gf = { TEXT("GF_Garage_4m"), TEXT("GF_Garage_4m_Open"), TEXT("GF_ShutterShop_4m"), TEXT("GF_Wall_4m"), TEXT("GF_AlleyGate_4m") }; break;
	case EZone::Downtown: Gf = { TEXT("GF_Shopfront_4m_A"), TEXT("GF_Shopfront_4m_B"), TEXT("GF_Shopfront_4m_C"), TEXT("GF_Lobby_4m") }; break;
	default: Gf = { TEXT("GF_Shopfront_4m_A"), TEXT("GF_Shopfront_4m_B"), TEXT("GF_Shopfront_4m_C"), TEXT("GF_ShutterShop_4m"), TEXT("GF_ShutterShop_4m") }; break;
	}
	const bool bAwnings = (Zone == EZone::OldTown || Zone == EZone::Market) && Stream.FRand() < 0.6f;
	static const TCHAR* AwningNames[] = { TEXT("Awning_Fabric_4m_Red"), TEXT("Awning_Fabric_4m_Teal"), TEXT("Awning_Fabric_4m_Mustard"), TEXT("Awning_Metal_4m") };
	const TCHAR* AwningName = AwningNames[Stream.RandRange(0, 3)];

	// Front (local +Y faces the street).
	const int32 FireBay = (Ms.bLedges && Floors >= 4 && Bays >= 3 && Stream.FRand() < 0.4f) ? Stream.RandRange(1, Bays - 2) : -1;
	for (int32 Bx = 0; Bx < Bays; ++Bx)
	{
		const float X = Bx * 400.f;
		const TCHAR* GfName = Gf[Stream.RandRange(0, Gf.Num() - 1)];
		const FPick* GfPk = Fac(GfName);
		Put(GfPk, X, 0.f, 0.f, 0.f, Skin);
		const bool bShop = FCString::Strstr(GfName, TEXT("Shop")) != nullptr;
		if (bAwnings && bShop && Stream.FRand() < 0.7f)
		{
			Put(Fac(AwningName), X, 0.f, 330.f, 0.f, Detail);
		}
		const bool bWallColumn = bEdgeWall && (Bx == 0 || Bx == Bays - 1);
		for (int32 F = 1; F < Floors; ++F)
		{
			const FPick* Win = bWallColumn ? PlainFront : ((F % 3 == 0 && WinAlt) ? WinAlt : WinMain);
			Put(Win ? Win : PlainFront, X, 0.f, F * 400.f, 0.f, Skin);
			if (Ms.bLedges)
			{
				Put(Fac(TEXT("Ledge_4m")), X, 0.f, F * 400.f - 20.f, 0.f, Detail);
			}
			if (Bx == FireBay)
			{
				Put(Fac(F == 1 ? TEXT("FireEscape_Bottom_4m") : (F == Floors - 1 ? TEXT("FireEscape_Top_4m") : TEXT("FireEscape_Mid_4m"))), X, 0.f, F * 400.f, 0.f, Detail);
			}
			else if (!bWallColumn && Stream.FRand() < 0.16f)
			{
				Put(Fac(Stream.FRand() < 0.75f ? TEXT("AC_Unit") : TEXT("AC_Unit_Big")), X + 150.f, 0.f, F * 400.f + 40.f, 0.f, Detail);
			}
			else if (!bWallColumn && StyleIdx == 1 && Stream.FRand() < 0.12f)
			{
				Put(Fac(TEXT("WindowPlanter")), X + 200.f, 0.f, F * 400.f + 60.f, 0.f, Detail);
			}
			else if (!bWallColumn && StyleIdx == 2 && Stream.FRand() < 0.2f)
			{
				Put(Fac(TEXT("Balcony_Rail_4m")), X, 0.f, F * 400.f, 0.f, Detail);
			}
			if (Ms.bNeon && (F % 2) == 0)
			{
				Put(Fac(Stream.FRand() < 0.5f ? TEXT("NeonBand_4m_CyanViolet") : TEXT("NeonBand_4m_Magenta")), X, 0.f, F * 400.f - 14.f, 0.f, Glow);
			}
		}
		Put(Fac(Ms.Top), X, 0.f, H, 0.f, Skin);
	}
	// Front signage: a tall blade at one end, now and then an LED screen or a lit wall cable run.
	if (Zone != EZone::Docks && Stream.FRand() < 0.6f)
	{
		static const TCHAR* Blades[] = { TEXT("BladeSign_Tall"), TEXT("BladeSign_Tall_B"), TEXT("BladeSign_Tall_Dots"), TEXT("BladeSign"), TEXT("BladeSign_B"), TEXT("BladeSign_C") };
		const bool bLeft = Stream.FRand() < 0.5f;
		const float Zb = 400.f + 40.f;
		Put(Fac(Blades[Stream.RandRange(0, 5)]), bLeft ? 70.f : W - 70.f, 0.f, Zb, 0.f, Glow);
		if ((SignSerial++ & 1) == 0)
		{
			Light(B.TransformPosition(FVector(bLeft ? 70.f : W - 70.f, 380.f, Zb + 250.f)), StreetGlow(Stream.RandRange(0, 2) * 2), 1000.f, 1600.f, 1);
		}
	}
	if ((Zone == EZone::Downtown || Ms.bNeon) && Floors >= 4 && Stream.FRand() < 0.3f)
	{
		Put(Fac(TEXT("LEDScreen_4x6")), (Stream.RandRange(0, Bays - 1) + 0.5f) * 400.f, 0.f, 820.f, 0.f, Glow);
	}
	if ((Zone == EZone::OldTown || Zone == EZone::Market) && Bays >= 2 && Stream.FRand() < 0.5f)
	{
		Put(Fac(TEXT("Cables_8m")), Stream.RandRange(0, Bays - 2) * 400.f, 0.f, 760.f, 0.f, Detail);
	}

	// Sides: the bay next to the street gets windows, the second one a party / plain wall; the rest of the side is the
	// core's own face (seen only at a grazing angle from the street).
	const int32 SideBays = FMath::Min(DepthBays, 2);
	for (int32 J = 0; J < SideBays; ++J)
	{
		const bool bFrontBay = J == 0;
		const FPick* Party = Fac(Ms.Side[Stream.RandRange(0, 2)]);
		for (int32 F = 0; F < Floors; ++F)
		{
			const FPick* Pk = F == 0 ? Fac(TEXT("GF_Wall_4m")) : (bFrontBay ? SideWin : Party);
			// Left face: yaw 90 (module +X runs to +Y), pivot at the bay's back end. Right face: yaw 270 from the front.
			Put(Pk, 0.f, -(J + 1) * 400.f, F * 400.f, 90.f, Skin);
			Put(Pk, W, -J * 400.f, F * 400.f, 270.f, Skin);
		}
		Put(Fac(Ms.Top), 0.f, -(J + 1) * 400.f, H, 90.f, Skin);
		Put(Fac(Ms.Top), W, -J * 400.f, H, 270.f, Skin);
	}
	// The plain second bay of each side is a big blank wall from the driving line: hang an LED screen on it.
	if (Floors >= 4 && SideBays == 2)
	{
		FRandomStream Look(int32(FrontLeft.X * 0.41 + FrontLeft.Y * 0.67));   // own stream: the layout stays put
		const FPick* Tall = Named(TEXT("SM_Screen_Portrait_S"));
		for (int32 K = 0; K < 2 && Tall && ApexCityGen::CVarHarborScreens.GetValueOnGameThread() != 0; ++K)
		{
			if (Look.FRand() < 0.35f)
			{
				continue;
			}
			// Left face looks along -X (yaw 90 turns local +Y to it), right face along +X.
			const FTransform Local(FRotator(0.f, K == 0 ? 90.f : -90.f, 0.f), FVector(K == 0 ? -12.f : W + 12.f, -600.f, 560.f), FVector(1.02f));
			float ScCD[ApexWorldCD::Num] = { 1.f, 1.f, 1.f, 0.8f, (float)Look.RandRange(1, 2), Look.FRand(), 0.3f, 0.f };
			AddPiece(*Tall, Local * B, Glow, ScCD);
			++StatModules;
		}
	}
	// Front corners up the full height (front-left yaw 90, front-right yaw 0) and their cornice / parapet caps.
	const FPick* Corner = Fac(Ms.Corner);
	const FPick* TopCorner = Fac(Ms.TopCorner);
	for (int32 K = 0; K < 2; ++K)
	{
		const float Cx = K == 0 ? 0.f : W;
		const float Cy = K == 0 ? 90.f : 0.f;
		for (int32 F = 0; F < Floors; ++F)
		{
			Put(Corner, Cx, 0.f, F * 400.f, Cy, Skin);
		}
		Put(TopCorner, Cx, 0.f, H, Cy, Skin);
	}

	// Core (collision + shadow + Lumen): behind the skinned front part, upper floors 25 cm behind the skins and the
	// ground floor behind the 3.3 m shop interiors; past the skinned side bays a full-width block to the back.
	const FStyle Core{ EApexWorldLayer::Near, true, true, 0.f, true, 0 };
	const FVector Up = FVector::UpVector;
	const FVector AX3 = B.GetRotation().GetForwardVector();
	const float FrontD = SideBays * 400.f;
	Box(CM_Concrete, B.TransformPosition(FVector(W * 0.5f, -(FrontD + 25.f) * 0.5f, 400.f + (H - 400.f) * 0.5f)), AX3, Up, FVector(W - 50.f, FrontD - 25.f, H - 400.f + 4.f), Core);
	Box(CM_Dark, B.TransformPosition(FVector(W * 0.5f, -(FrontD + 340.f) * 0.5f, 200.f)), AX3, Up, FVector(W - 50.f, FrontD - 340.f, 404.f), Core);
	if (D > FrontD + 10.f)
	{
		Box(CM_Concrete, B.TransformPosition(FVector(W * 0.5f, -(D + FrontD) * 0.5f, H * 0.5f)), AX3, Up, FVector(W, D - FrontD, H + 2.f), Core);
	}

	// Roof: stair hut, vents, plant; a lit roof sign toward the street on some.
	const FStyle Roof{ EApexWorldLayer::Near, false, false, 60000.f, true, 0 };
	if (Stream.FRand() < 0.6f)
	{
		Put(Fac(TEXT("Roof_StairHut")), Stream.FRandRange(260.f, FMath::Max(260.f, W - 260.f)), -D + 420.f, H, 180.f, Roof);
	}
	const int32 NumRoof = Stream.RandRange(1, 3);
	for (int32 K = 0; K < NumRoof; ++K)
	{
		const FPick* Prop = PickFrom(PkRoofProp, Stream);
		const FVector Lp(Stream.FRandRange(200.f, W - 200.f), Stream.FRandRange(-D + 250.f, -250.f), H);
		if (Prop && (Prop->Box.Max.X - Prop->Box.Min.X) < W * 0.5f && (Prop->Box.Max.Y - Prop->Box.Min.Y) < D * 0.5f)
		{
			AddPiece(*Prop, FTransform(FRotator(0.f, Stream.RandRange(0, 3) * 90.f, 0.f), Lp) * B, Roof);
			++Result.Props;
		}
	}
	if (Zone != EZone::Docks && Stream.FRand() < 0.35f)
	{
		if (const FPick* Sign = PickFrom(PkRoofSign, Stream))
		{
			const FVector2D Face = Rot90(AX);
			const FTransform SignX(FRotator(0.f, ApexWorldMath::YawForLocalY(Face), 0.f), B.TransformPosition(FVector(W * 0.5f, -150.f, H)));
			AddPiece(*Sign, SignX, Roof);
			FillSignFrame(*Sign, SignX);
			Light(B.TransformPosition(FVector(W * 0.5f, 400.f, H + 500.f)), ApexCity::SignColor(Stream.RandRange(0, 2)), 5000.f, 3000.f, 2);
			++Result.Props;
		}
	}
	++StatModular;
	return true;
}

void FApexCityGenerator::PlaceScaffold(const FTransform& BuildingX, float FrontWidth, float Height)
{
	// Building local frame: front along +X from 0 to FrontWidth, facing +Y. Scaffold towers (5.4 m wide, 7.1 m tall,
	// outer face +X) stand on the sidewalk against the front, with stackable 2.8 m bays above them.
	const FPick* Tower = Named(TEXT("SM_Street_Scaffold_Tower"));
	const FPick* Bay = Named(TEXT("SM_Street_Scaffold_Bay"));
	if (!Tower || FrontWidth < 600.f)
	{
		return;
	}
	const FStyle St{ EApexWorldLayer::Street, true, true, 40000.f, false, 0 };
	const int32 NumTowers = FMath::Clamp(FMath::FloorToInt(FrontWidth / 560.f), 1, 3);
	const float X0 = (FrontWidth - NumTowers * 560.f) * 0.5f + 280.f;
	const int32 Lifts = Bay ? FMath::Clamp(FMath::FloorToInt((Height - 800.f) / 212.f), 0, 3) : 0;
	for (int32 T = 0; T < NumTowers; ++T)
	{
		const float X = X0 + T * 560.f;
		// Tower local +X is its outer face: point it along the building's +Y (yaw 90 in the building frame).
		AddPiece(*Tower, FTransform(FRotator(0.f, 90.f, 0.f), FVector(X, 75.f, 0.f)) * BuildingX, St);
		for (int32 L = 0; L < Lifts; ++L)
		{
			for (int32 K = 0; K < 2; ++K)
			{
				AddPiece(*Bay, FTransform(FRotator(0.f, 90.f, 0.f), FVector(X - 140.f + K * 280.f, 68.f, 710.f + L * 212.f)) * BuildingX, St);
			}
		}
		Result.Props += 1 + Lifts * 2;
	}
	if (NumTowers > 0)
	{
		Light(BuildingX.TransformPosition(FVector(FrontWidth * 0.5f, 250.f, 450.f)), FLinearColor(1.f, 0.85f, 0.55f), 700.f, 1200.f, 1);
	}
	++StatScaffolds;
	UE_LOG(LogApex, Log, TEXT("ApexCity: scaffold at %s"), *BuildingX.GetLocation().ToCompactString());
}

void FApexCityGenerator::PlaceRoadworks(const FVector2D& Center, const FVector2D& Along, const FVector2D& N, float Z)
{
	// A construction lot on the frontage line: printed hoarding along the building line, a dig, compressor, skip and a
	// scaffold tower behind it, work signs and delineators on the sidewalk. Center = curb point at the lot's middle,
	// Along = the street direction, N = away from the road. Props face local +X (the road).
	const FStyle St{ EApexWorldLayer::Street, true, true, 30000.f, false, 0 };
	const FStyle Small{ EApexWorldLayer::Street, false, false, 15000.f, false, 0 };
	const float FaceYaw = ApexWorldMath::YawForLocalX(-N);
	auto At = [&](float Lat, float Lon) { return To3(Center + N * Lat + Along * Lon, Z); };
	const FPick* FenceA = Named(TEXT("SM_Street_ConstructionFence_3m_A"));
	const FPick* FenceB = Named(TEXT("SM_Street_ConstructionFence_3m_B"));
	int32 Placed = 0;
	if (FenceA || FenceB)
	{
		for (int32 K = -2; K <= 1; ++K)
		{
			const FPick* F = ((K & 1) && FenceB) ? FenceB : (FenceA ? FenceA : FenceB);
			AddPiece(*F, FTransform(FRotator(0.f, FaceYaw, 0.f), At(SidewalkDepth + 20.f, (K + 0.5f) * 305.f)), St);
			++Placed;
		}
	}
	struct FItem
	{
		const TCHAR* Name;
		float Lat;
		float Lon;
		float Yaw;
	};
	static const FItem Items[] = {
		{ TEXT("SM_Street_JackhammerPit"), 900.f, -250.f, 0.f },
		{ TEXT("SM_Street_Compressor"), 820.f, 280.f, 90.f },
		{ TEXT("SM_Street_SkipBin_Debris"), 1150.f, 350.f, 0.f },
		{ TEXT("SM_Street_Scaffold_Tower"), 1300.f, -380.f, 180.f },
		{ TEXT("SM_Street_RoadSign_Workers"), 260.f, -520.f, 0.f },
		{ TEXT("SM_Street_RoadSign_Detour"), 300.f, 560.f, 0.f },
		{ TEXT("SM_Street_ArrowBoard_Trailer"), 330.f, 0.f, 0.f },
		{ TEXT("SM_Street_SteamVent_Stack"), 700.f, 520.f, 0.f },
	};
	for (const FItem& It : Items)
	{
		if (const FPick* Pk = Named(It.Name))
		{
			AddPiece(*Pk, FTransform(FRotator(0.f, FaceYaw + It.Yaw, 0.f), At(It.Lat, It.Lon)), St);
			++Placed;
		}
	}
	if (const FPick* Post = Named(TEXT("SM_Street_DelineatorPost")))
	{
		for (int32 K = -3; K <= 3; ++K)
		{
			AddPiece(*Post, FTransform(FRotator(0.f, FaceYaw, 0.f), At(70.f, K * 190.f)), Small);
			++Placed;
		}
	}
	if (const FPick* Cone = Named(TEXT("SM_Prop_TrafficCone")))
	{
		for (int32 K = 0; K < 3; ++K)
		{
			AddPiece(*Cone, FTransform(FRotator(0.f, Stream.FRandRange(0.f, 360.f), 0.f), At(Stream.FRandRange(150.f, 400.f), Stream.FRandRange(-600.f, 600.f))), Small);
			++Placed;
		}
	}
	if (Placed > 0)
	{
		Result.Props += Placed;
		// Amber work light over the dig (the arrow board's own lamp is emissive only).
		Light(At(600.f, 0.f) + FVector(0.f, 0.f, 350.f), FLinearColor(1.f, 0.6f, 0.15f), 2200.f, 1400.f, 1);
		++StatRoadworks;
	}
}

void FApexCityGenerator::PlaceBuildingSigns(const FVector2D& FaceCenter, const FVector2D& FaceN, const FVector2D& FaceAlong, float FaceWidth, float BaseZ, float Height, int32 Count)
{
	const FStyle Glow{ EApexWorldLayer::Near, false, false, 0.f, true, 0 };
	const FStyle Sign{ EApexWorldLayer::Near, false, false, 120000.f, true, 0 };
	const FVector Up = FVector::UpVector;
	for (int32 K = 0; K < Count; ++K)
	{
		const int32 Col = Stream.RandRange(0, ApexCity::NumSignColors() - 1);
		const float Roll = Stream.FRand();
		FVector P;
		if (Roll < 0.45f && Height > 1500.f)
		{
			// Abstract neon glyph high on the facade.
			const float Size = FMath::Clamp(FaceWidth * 0.4f, 500.f, 1200.f) * Stream.FRandRange(0.7f, 1.f);
			const float Zc = BaseZ + FMath::Clamp(Stream.FRandRange(1000.f, Height - Size), 900.f + Size * 0.5f, FMath::Max(900.f + Size * 0.5f, Height - Size * 0.6f));
			const float U = Stream.FRandRange(-1.f, 1.f) * FMath::Max(0.f, FaceWidth * 0.5f - Size * 0.6f);
			P = To3(FaceCenter + FaceAlong * U + FaceN * 45.f, Zc);
			// An LED screen that fits the wall (up to a 20 x 40 m media facade); the stroke glyph only without the kit.
			const FPick* Screen = nullptr;
			const TCHAR* const ScreenNames[] = { TEXT("SM_Screen_MediaFacade_20x40"), TEXT("SM_Screen_Wall16x9_L"), TEXT("SM_Screen_Portrait_S"), TEXT("SM_Screen_Wall16x9_S") };
			const int32 GlyphType = Stream.RandRange(0, 7);
			FRandomStream Look(SignSerial * 6271 + int32(FaceCenter.X));   // own stream: keeps the city layout as it was
			for (int32 T = Look.FRand() < 0.4f ? 0 : 1; T < 4 && !Screen && ApexCityGen::CVarHarborScreens.GetValueOnGameThread() != 0; ++T)
			{
				const FPick* Cand = Named(ScreenNames[T]);
				if (Cand && (float)(Cand->Box.Max.X - Cand->Box.Min.X) < FaceWidth * 0.85f && (float)Cand->Box.Max.Z < Height - 1100.f)
				{
					Screen = Cand;
				}
			}
			if (Screen)
			{
				const float ScW = (float)(Screen->Box.Max.X - Screen->Box.Min.X);
				const float ScH = (float)Screen->Box.Max.Z;
				const float Us = Look.FRandRange(-1.f, 1.f) * FMath::Max(0.f, (FaceWidth - ScW) * 0.5f - 100.f);
				const float Zs = BaseZ + Look.FRandRange(900.f, FMath::Max(901.f, FMath::Min(Height - ScH - 200.f, 2600.f)));
				// The towers' ledges and fins stand up to 0.9 m proud of the glass.
				const FVector At = To3(FaceCenter + FaceAlong * Us + FaceN * 95.f, Zs);
				float CD[ApexWorldCD::Num] = { 1.f, 1.f, 1.f, 1.f, (float)(1 + (SignSerial % 4)), Look.FRand(), 0.3f, 0.f };
				AddPiece(*Screen, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(FaceN), 0.f), At), Sign, CD);
				P = At + FVector(0.f, 0.f, ScH * 0.5f);
			}
			else
			{
				Kit->AddGlyph(P, To3(FaceN), Size, GlyphType, Col % 3, true);
			}
		}
		else if (Roll < 0.8f && Height > 1200.f)
		{
			// Vertical neon strip near a facade edge.
			const float Top = BaseZ + Height * Stream.FRandRange(0.55f, 0.95f);
			const float Bot = BaseZ + Stream.FRandRange(500.f, 1200.f);
			const float U = (Stream.FRand() < 0.5f ? -1.f : 1.f) * FMath::Max(0.f, FaceWidth * 0.5f - 150.f);
			P = To3(FaceCenter + FaceAlong * U + FaceN * 30.f, (Top + Bot) * 0.5f);
			// A slim tube on a dark fin: the old 80 cm bars read as flat white slabs.
			const float StripH = FMath::Max(Top - Bot, 300.f);
			// Three walls in five go without: a neon line on every edge outshone the street. (own stream: the layout stays put)
			FRandomStream Look(SignSerial * 4513 + int32(P.X * 0.31 + P.Y * 0.17));
			if (Look.FRand() < 0.4f)
			{
			static const int32 Tubes[] = { CM_NeonCyan, CM_NeonWhite, CM_NeonAmber, CM_NeonRed };
			const int32 Tube = Tubes[Look.RandRange(0, 3)];
			Box(CM_Dark, P, To3(FaceAlong), Up, FVector(90.f, 40.f, StripH + 60.f), Sign);
			Box(Tube, P + To3(FaceN) * 28.f, To3(FaceAlong), Up, FVector(22.f, 16.f, StripH), Glow);
			}
		}
		else
		{
			// A wall sign (box / script / icon) scaled up for the building, or a procedural light box.
			const TArray<FPick>* Lists[3] = { &PkBox, &PkScript, &PkIcon };
			const TArray<FPick>& L = *Lists[Stream.RandRange(0, 2)];
			const float Zb = BaseZ + Stream.FRandRange(900.f, FMath::Max(1000.f, FMath::Min(Height - 400.f, 2400.f)));
			const float U = Stream.FRandRange(-0.35f, 0.35f) * FaceWidth;
			const FVector2D Wall = FaceCenter + FaceAlong * U;
			if (const FPick* Pk = PickFrom(L, Stream))
			{
				const float Sc = Stream.FRandRange(2.f, 3.2f);
				AddPiece(*Pk, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(FaceN), 0.f), To3(Wall, Zb), FVector(Sc)), Sign);
				P = To3(Wall + FaceN * 60.f, Zb + (float)Pk->Box.Max.Z * Sc * 0.5f);
			}
			else
			{
				const float W = Stream.FRandRange(400.f, 900.f);
				const float H = Stream.FRandRange(150.f, 300.f);
				P = To3(Wall + FaceN * 30.f, Zb + H * 0.5f);
				Box(CM_Dark, P, To3(FaceAlong), Up, FVector(W + 40.f, 40.f, H + 40.f), Sign);
				Box(NeonMatFor(Col), P + To3(FaceN) * 22.f, To3(FaceAlong), Up, FVector(W, 6.f, H), Glow);
			}
		}
		++Result.Props;
		if ((SignSerial++ & 1) == 0)
		{
			Light(P + To3(FaceN) * 500.f, StreetGlow(Col), 1600.f, 2200.f, 1);
		}
	}
}

void FApexCityGenerator::FillSignFrame(const FPick& P, const FTransform& X)
{
	// Blank sign panels modelled into the city kit (mesh space, cm): left X, width, front face Y, bottom Z, screens side
	// by side and their scale. SM_Screen_Wall16x9_L is 17.0 x 9.9 m, pivot bottom centre on the wall plane, facing +Y.
	struct FFrame { const TCHAR* Name; float X0; float W; float Y; float Z; int32 Num; float Scale; };
	static const FFrame Frames[] = {
		{ TEXT("SM_Env_Bld_MidriseWide01"), -2300.f, 3400.f, 590.f, 5255.f, 2, 0.96f },
		{ TEXT("SM_Env_Bld_MidriseL01"), -2900.f, 1400.f, 1390.f, 6430.f, 1, 0.78f },
		{ TEXT("SM_Env_Bld_LowBlock01"), -1300.f, 2600.f, 390.f, 3430.f, 2, 0.75f },
		{ TEXT("SM_Env_Roof_SignFrame01"), -1000.f, 2000.f, -10.f, 330.f, 2, 0.57f },
	};
	const FPick* Screen = Named(TEXT("SM_Screen_Wall16x9_L"));
	if (!Screen || !bHarborStyle || ApexCityGen::CVarHarborScreens.GetValueOnGameThread() == 0)
	{
		return;
	}
	for (const FFrame& F : Frames)
	{
		if (P.Name != FName(F.Name))
		{
			continue;
		}
		FRandomStream Look(int32(X.GetLocation().X * 0.37 + X.GetLocation().Y * 0.71));   // own stream: the layout stays put
		const int32 Clip = Look.RandRange(0, 3);
		const float Phase = Look.FRand();
		for (int32 K = 0; K < F.Num; ++K)
		{
			const FTransform Local(FRotator::ZeroRotator, FVector(F.X0 + F.W * (K + 0.5f) / F.Num, F.Y, F.Z), FVector(F.Scale));
			float CD[ApexWorldCD::Num] = { 1.f, 1.f, 1.f, 0.7f, (float)(1 + (Clip + K) % 4), Phase + K * 0.37f, 0.3f, 0.f };
			AddPiece(*Screen, Local * X, FStyle{ EApexWorldLayer::Near, false, false, 90000.f, false, 0 }, CD);
			++Result.Props;
		}
	}
}

void FApexCityGenerator::PlaceRoofDressing(const FPick& P, const FTransform& X, const FVector2D& ToRoad, float RoadDist)
{
	if (RoadDist < 60000.f)
	{
		FillSignFrame(P, X);
	}
	const FVector Scale = X.GetScale3D();
	const float TopZ = (float)X.GetLocation().Z + (float)P.Box.Max.Z * (float)Scale.Z;
	const float BaseZ = (float)X.GetLocation().Z + (float)P.Box.Min.Z * (float)Scale.Z;
	const FStyle Roof{ EApexWorldLayer::Near, false, false, 90000.f, true, 0 };
	const FStyle Glow{ EApexWorldLayer::Mid, false, false, 0.f, false, 0 };
	const bool bFlat = ApexCity::IsFlatRoofBuilding(P.Name);
	{
		// Assembled facade buildings: their UCX top is the parapet, so they use the roof slab table instead.
		ApexCity::FFacadeRoof Fr;
		if (ApexCity::GetFacadeRoof(P.Name, Fr))
		{
			PlaceFacadeRoof(P, X, ToRoad, ApexCity::EZone::Downtown);
			return;
		}
	}

	// A merged rooftop cluster (plant, telecom, water tanks...) on a big open roof, its +X edge toward the road.
	bool bCluster = false;
	if (bFlat && P.Roofs.Num() > 0 && PkRoofClusters.Num() > 0 && Stream.FRand() < 0.6f)
	{
		const FBox& Rf = P.Roofs[0];
		bool bOpen = (Rf.Max.X - Rf.Min.X) * Scale.X >= 2050.f && (Rf.Max.Y - Rf.Min.Y) * Scale.Y >= 2050.f;
		for (const FBox& Other : P.Roofs)
		{
			bOpen &= !(Other.Max.Z > Rf.Max.Z + 50.f && Other.Min.X < Rf.Max.X && Other.Max.X > Rf.Min.X && Other.Min.Y < Rf.Max.Y && Other.Max.Y > Rf.Min.Y);
		}
		if (bOpen)
		{
			if (const FPick* Cl = PickFrom(PkRoofClusters, Stream))
			{
				const FVector W = X.TransformPosition(FVector(Rf.GetCenter().X, Rf.GetCenter().Y, Rf.Max.Z));
				AddPiece(*Cl, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX(ToRoad), 0.f), W), Roof);
				++Result.Props;
				bCluster = true;
			}
		}
	}

	if (bFlat && !bCluster && P.Roofs.Num() > 0 && PkRoofProp.Num() > 0)
	{
		const int32 Count = FMath::Max(1, FMath::RoundToInt(Stream.RandRange(3, 8) * FMath::Min(DensityScale, 1.5f)));
		for (int32 K = 0; K < Count; ++K)
		{
			const FBox& Rf = P.Roofs[Stream.RandRange(0, FMath::Min(P.Roofs.Num(), 3) - 1)];
			const FVector Lp(Stream.FRandRange((float)Rf.Min.X + 250.f, (float)Rf.Max.X - 250.f), Stream.FRandRange((float)Rf.Min.Y + 250.f, (float)Rf.Max.Y - 250.f), Rf.Max.Z);
			bool bCovered = false;
			for (const FBox& Other : P.Roofs)
			{
				if (Other.Max.Z > Rf.Max.Z + 50.f && Lp.X > Other.Min.X && Lp.X < Other.Max.X && Lp.Y > Other.Min.Y && Lp.Y < Other.Max.Y)
				{
					bCovered = true;
				}
			}
			if (bCovered)
			{
				continue;
			}
			const FPick* Prop = PickFrom(PkRoofProp, Stream);
			if (!Prop || (Prop->Box.Max.X - Prop->Box.Min.X) > (Rf.Max.X - Rf.Min.X) * 0.6f * Scale.X)
			{
				continue;
			}
			const FVector W = X.TransformPosition(Lp);
			const float Yaw = (float)X.Rotator().Yaw + Stream.RandRange(0, 3) * 90.f;
			AddPiece(*Prop, FTransform(FRotator(0.f, Yaw, 0.f), W), Roof);
			++Result.Props;
		}
	}

	// A lit roof sign facing the track on near buildings.
	if (bFlat && RoadDist < 25000.f && P.Roofs.Num() > 0 && Stream.FRand() < 0.7f)
	{
		FBox Top = P.Roofs[0];
		for (const FBox& Rf : P.Roofs)
		{
			if (Rf.Max.Z > Top.Max.Z && (Rf.Max.X - Rf.Min.X) > 1500.f && (Rf.Max.Y - Rf.Min.Y) > 800.f)
			{
				Top = Rf;
			}
		}
		const FVector2D LocalRoad = RotateLocal(ToRoad, -(float)X.Rotator().Yaw);
		const FVector Ext = Top.GetExtent();
		const FVector2D Edge = FVector2D(Top.GetCenter().X, Top.GetCenter().Y) + FVector2D(LocalRoad.X * FMath::Max(0.f, (float)Ext.X - 300.f), LocalRoad.Y * FMath::Max(0.f, (float)Ext.Y - 300.f));
		const FVector W = X.TransformPosition(FVector(Edge.X, Edge.Y, Top.Max.Z));
		const int32 Col = Stream.RandRange(0, ApexCity::NumSignColors() - 1);
		if (const FPick* Sign = PickFrom(PkRoofSign, Stream))
		{
			const FTransform SignX(FRotator(0.f, ApexWorldMath::YawForLocalY(ToRoad), 0.f), W);
			AddPiece(*Sign, SignX, FStyle{ EApexWorldLayer::Near, false, false, 0.f, true, 0 });
			FillSignFrame(*Sign, SignX);
			Light(W + FVector(0.f, 0.f, 500.f) + To3(ToRoad) * 400.f, ApexCity::SignColor(1), 6000.f, 3500.f, 2);
		}
		else
		{
			const float Size = Stream.FRandRange(700.f, 1300.f);
			Box(CM_Dark, W + FVector(0.f, 0.f, Size * 0.5f + 150.f), To3(Rot90(ToRoad)), FVector::UpVector, FVector(Size * 1.2f, 40.f, Size + 300.f), Roof);
			Kit->AddGlyph(W + FVector(0.f, 0.f, Size * 0.5f + 150.f) + To3(ToRoad) * 30.f, To3(ToRoad), Size, Stream.RandRange(0, 7), Col % 3, false);
			Light(W + FVector(0.f, 0.f, Size * 0.5f) + To3(ToRoad) * 400.f, ApexCity::SignColor(Col % 3), 6000.f, 3500.f, 2);
		}
		++Result.Props;
	}

	// Aviation beacon on anything taller than 120 m.
	if (TopZ - BaseZ > 12000.f)
	{
		Ball(CM_Beacon, FVector(X.GetLocation().X, X.GetLocation().Y, TopZ + 150.f) + To3(RotateLocal(FVector2D(P.Box.GetCenter().X, P.Box.GetCenter().Y) * Scale.X, (float)X.Rotator().Yaw)), 240.f, Glow);
	}
}

bool FApexCityGenerator::PlaceCrossStreet(const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float A1, ApexCity::EZone Zone, bool bValidateOnly)
{
	const FRunPt P0 = RunAt(Pts, Arc, A0);
	const FRunPt P1 = RunAt(Pts, Arc, A1);
	const FRunPt Pm = RunAt(Pts, Arc, (A0 + A1) * 0.5f);
	const FVector2D N = Pm.N;
	FVector2D Along = (P1.P - P0.P).GetSafeNormal();
	if (Along.IsNearlyZero())
	{
		return false;
	}
	// How far the street can run out into the city.
	// The corridor's ground steps are measured from 10 m out: harbor roads sit on a 2-3 m embankment, so the curb
	// point itself is on its slope and a 2.5 m step there rejected every cross street. (Harbor only: the canyon strip
	// keeps the check from the curb.)
	float Len = 0.f;
	float PrevG = Query->GroundHeight(bHarborStyle ? Pm.P + N * 1000.f : Pm.P);
	for (float D = 1000.f; D <= 22000.f; D += 1000.f)
	{
		const FVector2D Pt = Pm.P + N * D;
		const float G = Query->GroundHeight(Pt);
		const bool bOk = Terrain.IsInside(Pt) && !Query->InWater(Pt, 900.f) && !Query->IsOccupied(Pt) && FMath::Abs(G - PrevG) < 250.f &&
			(D < 2500.f || Query->RoadClearance(Pt, 2500.f) >= 1600.f) && ObbFree(FObb{ Pt, N, FVector2D(500.f, 900.f) }, 0.f);
		if (!bOk)
		{
			break;
		}
		PrevG = G;
		Len = D;
	}
	if (Len < 6000.f)
	{
		return false;
	}
	if (bValidateOnly)
	{
		return true;
	}

	const FVector Up = FVector::UpVector;
	const FStyle Ground{ EApexWorldLayer::Street, false, false, 90000.f, true, 0 };
	const FStyle Prop{ EApexWorldLayer::Street, false, false, 30000.f, false, 0 };
	const FStyle Lamp{ EApexWorldLayer::Street, false, false, 90000.f, true, 0 };
	const FStyle Glow{ EApexWorldLayer::Street, false, false, 60000.f, true, 0 };

	// Asphalt following the ground.
	for (float D = 0.f; D < Len; D += 2000.f)
	{
		const float D1 = FMath::Min(D + 2000.f, Len);
		const FVector2D Pa = Pm.P + N * D;
		const FVector2D Pb = Pm.P + N * D1;
		const FVector A3 = To3(Pa, Query->GroundHeight(Pa) + 4.f);
		const FVector B3 = To3(Pb, Query->GroundHeight(Pb) + 4.f);
		Box(CM_Asphalt, (A3 + B3) * 0.5f - Up * 20.f, B3 - A3, Up, FVector((float)(B3 - A3).Size() + 20.f, 1400.f, 40.f), Ground);
	}

	// Corners and the street's own sidewalks.
	const FVector2D Corners[2] = { P0.P, P1.P };
	const FVector2D IntoBlock[2] = { -Along, Along };
	for (int32 K = 0; K < 2; ++K)
	{
		const FVector2D Dk = IntoBlock[K];
		const float Zc = K == 0 ? P0.Z : P1.Z;
		float SwStart = 500.f;
		if (PkCorner.Num() > 0)
		{
			const FVector2D LX = Dot2(Rot90(Dk), N) > 0.f ? Dk : N;
			AddPiece(PkCorner[0], FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX(LX), 0.f), To3(Corners[K], Zc)), Ground);
			SwStart = 1000.f;
		}
		const FPick* Sw = PkSidewalk10.Num() > 0 ? &PkSidewalk10[0] : nullptr;
		for (float D = SwStart; D + 1000.f <= FMath::Min(Len, 3000.f + SwStart); D += 1000.f)
		{
			const FVector2D Pa = Corners[K] + N * D;
			const FVector2D Pb = Corners[K] + N * (D + 1000.f);
			const float Z = Query->GroundHeight((Pa + Pb) * 0.5f) + 40.f;
			if (Sw)
			{
				AddPiece(*Sw, PlaceFront(*Sw, Pa, Pb, Dk, Z, 1.f), Ground);
			}
			else
			{
				Box(CM_ConcreteLight, To3((Pa + Pb) * 0.5f + Dk * 250.f, Z + SidewalkTop - 34.f), To3(N), Up, FVector(1000.f, 500.f, 68.f), Ground);
			}
		}
	}

	// Traffic lights on both corners (arms over the street).
	for (int32 K = 0; K < 2; ++K)
	{
		const FVector2D Arm = -IntoBlock[K];
		const FVector2D Pos = Corners[K] + N * 250.f + IntoBlock[K] * 150.f;
		const float Z = (K == 0 ? P0.Z : P1.Z) + SidewalkTop;
		if (PkTrafficLight.Num() > 0)
		{
			AddPiece(PkTrafficLight[0], FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX(Arm), 0.f), To3(Pos, Z)), Lamp);
		}
		else
		{
			Cylinder(CM_Steel, To3(Pos, Z + 325.f), Up, 24.f, 650.f, Prop);
			Beam(CM_Steel, To3(Pos, Z + 620.f), To3(Pos + Arm * 600.f, Z + 620.f), 14.f, Prop);
			Box(CM_Dark, To3(Pos + Arm * 520.f, Z + 560.f), To3(Arm), Up, FVector(40.f, 40.f, 110.f), Prop);
			Ball(K == 0 ? CM_NeonRed : CM_NeonGreen, To3(Pos + Arm * 520.f + N * 22.f, Z + 590.f), 24.f, Glow);
		}
		// (a signal lens is a few hundred candela: at 1200 the green one lit a whole tree like a lantern)
		Light(To3(Pos + Arm * 500.f, Z + 600.f), K == 0 ? FLinearColor(1.f, 0.1f, 0.05f) : FLinearColor(0.1f, 1.f, 0.3f), 260.f, 700.f, 1);
	}

	// Roadworks in one lane (the merged RoadWorks cluster: hoarding, dig, compressor, arrow board) instead of the
	// police closure on some cross streets. Pivot on the street's curb, +X into the lane, 11 to 21 m from the track.
	const FPick* RoadWorks = bHarborStyle && Zone != ApexCity::EZone::Downtown ? Named(TEXT("SM_Street_Cluster_RoadWorks")) : nullptr;
	if (RoadWorks && Stream.FRand() < 0.4f)
	{
		const int32 K = Stream.RandRange(0, 1);
		const FVector2D Curb = Corners[K] + N * 1650.f;
		const float Zr = Query->GroundHeight(Curb) + 40.f + SidewalkTop;
		AddPiece(*RoadWorks, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX(-IntoBlock[K]), 0.f), To3(Curb, Zr)), FStyle{ EApexWorldLayer::Street, false, true, 40000.f, false, 0 });
		for (float D = 1100.f; D <= 2200.f; D += 550.f)
		{
			LampSpots.Add(Corners[K] + N * D + IntoBlock[K] * 180.f);   // keep the lantern poles off it
		}
		Light(To3(Curb - IntoBlock[K] * 300.f, Zr + 400.f), FLinearColor(1.f, 0.6f, 0.15f), 2200.f, 1400.f, 1);
		++StatRoadworks;
		++Result.Props;
	}
	else
	{
		// Closure 18 m back from the wall: water barriers and a parked patrol car with its lights.
		const float Dc = 1750.f;
		const FVector2D Left = P0.P + N * Dc;
		const float Zg = Query->GroundHeight(Left + Along * 700.f);
		if (PkWaterBarrier.Num() > 0)
		{
			for (int32 K = 0; K < 2; ++K)
			{
				AddPiece(PkWaterBarrier[0], FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX(Along), 0.f), To3(Left + Along * (K * 700.f), Zg),
					FVector(0.7f, 1.f, 1.f)), FStyle{ EApexWorldLayer::Street, true, false, 30000.f, false, 0 });
			}
		}
		else
		{
			for (int32 K = 0; K < 7; ++K)
			{
				Box((K & 1) ? CM_White : CM_BarrierRed, To3(Left + Along * (100.f + K * 200.f), Zg + 50.f), To3(Along), Up, FVector(190.f, 60.f, 100.f), Prop);
			}
		}
		const FVector2D CarPos = Pm.P + N * (Dc + 650.f) + Along * Stream.FRandRange(-200.f, 200.f);
		const float CarYaw = ApexWorldMath::YawForLocalX(Along) + Stream.FRandRange(15.f, 35.f);
		const float Zcar = Query->GroundHeight(CarPos);
		if (PkPolice.Num() > 0)
		{
			AddPiece(PkPolice[0], FTransform(FRotator(0.f, CarYaw, 0.f), To3(CarPos, Zcar)), Prop);
		}
		else
		{
			const FVector2D Cf = YawDir(CarYaw);
			Box(CM_Dark, To3(CarPos, Zcar + 75.f), To3(Cf), Up, FVector(480.f, 210.f, 130.f), Prop);
			Box(CM_PoliceRed, To3(CarPos - Rot90(Cf) * 30.f, Zcar + 150.f), To3(Cf), Up, FVector(40.f, 50.f, 14.f), Glow);
			Box(CM_PoliceBlue, To3(CarPos + Rot90(Cf) * 30.f, Zcar + 150.f), To3(Cf), Up, FVector(40.f, 50.f, 14.f), Glow);
		}
		Light(To3(CarPos - Along * 40.f, Zcar + 180.f), FLinearColor(1.f, 0.05f, 0.05f), 3000.f, 1200.f, 2);
		Light(To3(CarPos + Along * 40.f, Zcar + 180.f), FLinearColor(0.1f, 0.25f, 1.f), 3000.f, 1200.f, 2);
		Result.Props += 3;
	}

	// Side traffic beyond the closure (drive on the right).
	if (Len > 6500.f)
	{
		FApexLanePath In;
		In.SpeedKmh = 18.f;
		In.CarsPer100m = 2.5f;
		FApexLanePath Out;
		Out.SpeedKmh = 50.f;
		Out.CarsPer100m = 1.5f;
		const float DEnd = FMath::Min(Len, 22000.f) - 500.f;
		for (float D = DEnd; D >= 3000.f; D -= 1000.f)
		{
			const FVector2D Pt = Pm.P + N * D - Rot90(N) * 350.f;
			In.Points.Add(To3(Pt, Query->GroundHeight(Pt) + 5.f));
		}
		for (float D = 3000.f; D <= DEnd; D += 1000.f)
		{
			const FVector2D Pt = Pm.P + N * D + Rot90(N) * 350.f;
			Out.Points.Add(To3(Pt, Query->GroundHeight(Pt) + 5.f));
		}
		if (In.Points.Num() > 1)
		{
			Anchors->Lanes.Add(In);
		}
		if (Out.Points.Num() > 1)
		{
			Anchors->Lanes.Add(Out);
		}
	}

	// Narrow planted median islands (1.8 x 10 m, curbed, z 0 = road surface) down the centre of the 14 m street past the
	// closure: the side-traffic lanes run 3.5 m either side, so they keep 1.6 m to the curb. Long axis = local Y.
	if (const FPick* Median = bHarborStyle ? Named(TEXT("SM_Street_Cluster_MedianIsland_Narrow")) : nullptr)
	{
		const float MedianYaw = ApexWorldMath::YawForLocalX(Along);
		int32 NumIslands = 0;
		for (float D = 3400.f; D + 600.f <= Len - 1200.f && NumIslands < 4; D += 1500.f)
		{
			const FVector2D Pos = Pm.P + N * D;
			AddPiece(*Median, FTransform(FRotator(0.f, MedianYaw, 0.f), To3(Pos, Query->GroundHeight(Pos) + 4.f)),
				FStyle{ EApexWorldLayer::Street, false, false, 40000.f, false, 0 });
			++NumIslands;
			++Result.Props;
		}
	}

	// Street lights receding into the city: corridors of light between the blocks.
	if (PkStreetLight.Num() > 0)
	{
		int32 Cnt = 0;
		for (float D = 4000.f; D < Len - 500.f; D += 4000.f)
		{
			const float Sd = (Cnt & 1) ? 1.f : -1.f;
			const FVector2D Pos = Pm.P + N * D + Along * (Sd * 800.f);
			const float Z = Query->GroundHeight(Pos);
			const FTransform X(FRotator(0.f, ApexWorldMath::YawForLocalX(-Along * Sd), 0.f), To3(Pos, Z));
			AddPiece(PkStreetLight[0], X, Lamp);
			if ((Cnt++ & 1) == 0)
			{
				Light(X.TransformPosition(FVector(255.f, 0.f, 849.f)), FLinearColor(FColor(255, 227, 176)), 2200.f, 1600.f, 1);
			}
			++Result.Props;
		}
	}
	++StatCrossStreets;
	FCrossInfo Cs;
	Cs.C = Pm.P;
	Cs.N = N;
	Cs.Along = Along;
	Cs.Len = Len;
	Cs.Zone = Zone;
	RunCross.Add(Cs);

	// Keep the asphalt itself free; the corner (frontage) buildings stand flush with the street edge (700 cm from its
	// centre). Past the frontage depth (sidewalk + deepest facade building) keep the cross street's own sidewalks and
	// its lamps (800 cm out) clear as before, so back / near-band buildings do not swallow them.
	const float NearD = FMath::Min(Len, 2600.f);
	FObb O;
	O.C = Pm.P + N * (NearD * 0.5f);
	O.AX = N;
	O.Half = FVector2D(NearD * 0.5f, 660.f);
	AddObb(O);
	if (Len > NearD + 100.f)
	{
		FObb Far;
		Far.C = Pm.P + N * ((NearD + Len) * 0.5f);
		Far.AX = N;
		Far.Half = FVector2D((Len - NearD) * 0.5f, 1300.f);
		AddObb(Far);
	}

	// The side street's own walls past the frontage depth: modular buildings facing it from both sides, so the view
	// down the street from the track ends in lit windows and signs instead of the near band's blocks.
	if (Zone != ApexCity::EZone::Strip)
	{
		for (int32 K = 0; K < 2; ++K)
		{
			const FVector2D Out = K == 0 ? -Along : Along;
			const FVector2D Face = -Out;
			const FVector2D MX = -Rot90(Face);
			float D = NearD + Stream.FRandRange(100.f, 400.f);
			for (int32 Bld = 0; Bld < 2 && D < FMath::Min(Len, 6500.f) - 1200.f; ++Bld)
			{
				const int32 Bays = Stream.RandRange(3, 5);
				const int32 Depth = Stream.RandRange(3, 4);
				const float Wb = Bays * 400.f;
				const float Db = Depth * 400.f;
				const FVector2D FrontMid = Pm.P + N * (D + Wb * 0.5f) + Out * 1340.f;
				FObb Ob;
				Ob.C = FrontMid + Out * (Db * 0.5f);
				Ob.AX = N;
				Ob.Half = FVector2D(Wb * 0.5f, Db * 0.5f);
				if (Terrain.IsInside(Ob.C) && !Query->InWater(Ob.C, Db) && ObbFree(Ob, 150.f) && PriorClaimFree(Ob) && Query->FootprintClear(Ob.C, N, Wb * 0.5f, Db * 0.5f, 500.f))
				{
					// Local +X must run so that local +Y faces the street: MX = -Rot90(Face); front-left = mid - MX * W / 2.
					const float Zb = FMath::Min(Query->GroundHeight(FrontMid - N * (Wb * 0.45f)), Query->GroundHeight(FrontMid + N * (Wb * 0.45f))) - 15.f;
					if (PlaceModularBuilding(FrontMid - MX * (Wb * 0.5f), MX, Zb, Bays, Depth, Stream.RandRange(3, Zone == ApexCity::EZone::Downtown ? 10 : 6), Zone))
					{
						AddObb(Ob);
						++Result.Buildings;
					}
				}
				D += Wb + Stream.FRandRange(150.f, 500.f);
			}
		}
	}
	return true;
}

void FApexCityGenerator::PlaceCrossLanterns(const FCrossInfo& Cs)
{
	const ApexCity::FZoneProfile& Zp = ApexCity::GetZoneProfile(Cs.Zone);
	if (!Zp.bLanterns)
	{
		return;
	}
	++StatLanternStreets;
	// Lantern / festoon strings across the mouth of the cross street, seen from the track: the first one at shopfront
	// depth (under the shop roofs), then every ~6 m into the street. Each end hooks onto the building face on that side
	// (shop modules are only 3.1 m deep and the block's last building may stop short of the corner); a side without a
	// face within 6 m of the street edge gets a pole on the cross street's sidewalk instead, so every lantern-zone cross
	// street is strung.
	const bool bNeon = Cs.Zone == ApexCity::EZone::Downtown || Stream.FRand() < 0.35f;
	const FPick* Strings[3] = {
		Named(bNeon ? TEXT("SM_Ovh_LanternString_12m_Neon") : TEXT("SM_Ovh_LanternString_12m_Red")),
		Named(TEXT("SM_Ovh_BulbString_16m")),
		Named(bNeon ? TEXT("SM_Ovh_LanternString_20m_Neon") : TEXT("SM_Ovh_LanternString_20m_Red")) };
	if (!Strings[0] && PkLantern12.IsValid())
	{
		Strings[0] = &PkLantern12;
	}
	if (!Strings[0] && !Strings[1] && !Strings[2])
	{
		return;
	}
	const FPick* Pole = PkPoles.Num() > 0 ? &PkPoles[0] : nullptr;
	const FStyle SpanSt{ EApexWorldLayer::Street, false, false, 40000.f, true, 0 };
	const FStyle PoleSt{ EApexWorldLayer::Street, false, true, 40000.f, false, 0 };
	const float ShopTop = PkShopfront.Num() > 0 ? (float)PkShopfront[0].Box.Max.Z : 760.f;
	auto FaceAt = [&](const FVector2D& Mid, const FVector2D& Dir)
	{
		for (float Lat = 700.f; Lat <= 1300.f; Lat += 40.f)
		{
			if (!ObbFree(FObb{ Mid + Dir * Lat, Dir, FVector2D(20.f, 20.f) }, 0.f))
			{
				return Lat - 20.f;
			}
		}
		return -1.f;
	};
	int32 Hung = 0;
	const float D0 = SidewalkDepth + ShopDepth * 0.5f;
	for (float D = D0; D <= D0 + 1900.f && D < Cs.Len - 300.f; D += Stream.FRandRange(550.f, 700.f))
	{
		if (Hung > 0 && Stream.FRand() < 0.2f)
		{
			continue;
		}
		const FVector2D Mid = Cs.C + Cs.N * D;
		const float GZ = Query->GroundHeight(Mid);
		const bool bShopDepth = D < SidewalkDepth + ShopDepth + 50.f;
		const float AttachZ = GZ + (bShopDepth ? FMath::Min(820.f, ShopTop - 60.f) : 820.f);
		FVector Ends[2];
		bool bPole[2] = { false, false };
		for (int32 K = 0; K < 2; ++K)
		{
			const FVector2D Dir = K == 0 ? -Cs.Along : Cs.Along;
			const float Face = FaceAt(Mid, Dir);
			if (Face > 0.f)
			{
				Ends[K] = To3(Mid + Dir * Face, AttachZ);
			}
			else
			{
				// The pole stands on the cross street's sidewalk, 2 m in from its curb; the string hooks onto the shaft.
				Ends[K] = To3(Mid + Dir * 880.f, AttachZ);
				bPole[K] = true;
			}
		}
		if ((bPole[0] || bPole[1]) && (!Pole || NearLamp(To2(Ends[bPole[0] ? 0 : 1]), 250.f)))
		{
			continue;
		}
		const float Width = (float)FVector2D(Ends[1].X - Ends[0].X, Ends[1].Y - Ends[0].Y).Size();
		const FPick* Pk = nullptr;
		float BestErr = TNumericLimits<float>::Max();
		for (const FPick* Cand : Strings)
		{
			if (!Cand)
			{
				continue;
			}
			const float Scale = Width / FMath::Max(SpanLength(Cand->Name), 100.f);
			const float Err = FMath::Abs(FMath::Loge(FMath::Max(Scale, 0.01f)));
			if (Scale >= 0.8f && Scale <= 1.3f && Err < BestErr)
			{
				BestErr = Err;
				Pk = Cand;
			}
		}
		if (!Pk || AttachZ - FMath::Max(-(float)Pk->Box.Min.Z, 100.f) < GZ + 450.f)
		{
			continue;
		}
		Ends[1].Z += Stream.FRandRange(-50.f, 50.f);
		if (!AirClear((Ends[0] + Ends[1]) * 0.5f, 300.f))
		{
			continue;
		}
		for (int32 K = 0; K < 2; ++K)
		{
			if (!bPole[K])
			{
				continue;
			}
			const FVector2D In = (K == 0 ? Cs.Along : -Cs.Along);
			const FVector Foot = To3(To2(Ends[K]), Query->GroundHeight(To2(Ends[K])) + SidewalkTop);
			AddPiece(*Pole, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX(In), 0.f), Foot), PoleSt);
			LampSpots.Add(To2(Ends[K]));
			Ends[K] += To3(In) * 15.f;
			++StatCrossLanternPoles;
			++Result.Props;
		}
		PlaceSpan(*Pk, Ends[0], Ends[1], SpanSt);
		++StatCrossLanterns;
		if ((Hung++ & 1) == 0)
		{
			Light((Ends[0] + Ends[1]) * 0.5f - FVector(0.f, 0.f, 200.f), Pk == Strings[1] ? FLinearColor(1.f, 0.85f, 0.6f) : ApexCity::SignColor(bNeon ? 1 : 4), 1600.f, 1400.f, 1);
		}
	}
}

void FApexCityGenerator::PlaceSpan(const FPick& Span, const FVector& A, const FVector& B, const FStyle& St)
{
	if (!Span.IsValid())
	{
		return;
	}
	const float L = SpanLength(Span.Name) > 0.f ? SpanLength(Span.Name) : FMath::Max((float)Span.Box.Max.X, 100.f);
	const FVector D = B - A;
	const float Horiz = (float)FVector2D(D.X, D.Y).Size();
	const float Yaw = FMath::RadiansToDegrees(FMath::Atan2((float)D.Y, (float)D.X));
	const float Pitch = FMath::RadiansToDegrees(FMath::Atan2((float)D.Z, Horiz));
	AddPiece(Span, FTransform(FRotator(Pitch, Yaw, 0.f), A, FVector((float)D.Size() / L, 1.f, 1.f)), St);
	++Result.Props;
}

bool FApexCityGenerator::IsReserved(float A, float Half) const
{
	for (const FVector2D& R : RunReserved)
	{
		if (A + Half > R.X && A - Half < R.Y)
		{
			return true;
		}
	}
	return false;
}

bool FApexCityGenerator::NearLamp(const FVector2D& P, float Radius) const
{
	const double R2 = (double)Radius * Radius;
	for (const FVector2D& L : LampSpots)
	{
		if (FVector2D::DistSquared(L, P) < R2)
		{
			return true;
		}
	}
	return false;
}

void FApexCityGenerator::PlaceCorners(int32 Road, const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float A1, bool bAtStart, ApexCity::EZone Zone)
{
	// A merged street cluster (noodle corner, cafe terrace, bus stop, moto parking...) on the race sidewalk's first
	// 10 m run past the corner piece. Pivot on the curb line mid-run, +X toward the road, content 0..5 m back.
	const ApexCity::FZoneProfile& Zp = ApexCity::GetZoneProfile(Zone);
	if (Zp.Clusters.Num() == 0 || A1 - A0 < 4000.f || Stream.FRand() > 0.6f)
	{
		return;
	}
	TArray<FPick> Clusters;
	ResolveNames(Zp.Clusters, Clusters);
	const FPick* Pk = PickFrom(Clusters, Stream);
	if (!Pk)
	{
		return;
	}
	const float Lead = PkCorner.Num() > 0 ? 1000.f : 300.f;
	const float Mid = bAtStart ? A0 + Lead + 500.f : A1 - Lead - 500.f;
	const FRunPt P = RunAt(Pts, Arc, Mid);
	const FRunPt Pa = RunAt(Pts, Arc, Mid - 500.f);
	const FRunPt Pb = RunAt(Pts, Arc, Mid + 500.f);
	// Straight curb only: the cluster is a rigid 10 m piece.
	if (FMath::Abs(Dot2(P.P - (Pa.P + Pb.P) * 0.5f, P.N)) > 40.f)
	{
		return;
	}
	(void)Road;
	AddPiece(*Pk, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX(-P.N), 0.f), To3(P.P, P.Z + SidewalkTop)), FStyle{ EApexWorldLayer::Street, false, true, 30000.f, false, 0 });
	RunReserved.Add(FVector2D(Mid - 550.f, Mid + 550.f));
	++Result.Props;
}


void FApexCityGenerator::PlaceStreetDressing(int32 Road, const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float A1, ApexCity::EZone Zone, float FacadeZTop)
{
	const ApexCity::FZoneProfile& Zp = ApexCity::GetZoneProfile(Zone);
	const FStyle Lamp{ EApexWorldLayer::Street, false, false, 90000.f, true, 0 };
	const FStyle Prop{ EApexWorldLayer::Street, false, false, 25000.f, false, 0 };
	const FStyle Palm{ EApexWorldLayer::Street, false, false, 40000.f, false, 0 };
	const FStyle Sign{ EApexWorldLayer::Street, false, false, 90000.f, true, 0 };
	const FVector Up = FVector::UpVector;
	const float LightEvery = ApexCity::GetStyleProfile(bHarborStyle).StreetLightEveryM * 100.f;
	const float Lap = TrackPtr->GetRoad(0).Length;
	const TArray<FApexTrackSample>& Samples = TrackPtr->GetRoad(Road).Samples;
	(void)FacadeZTop;

	// Street lights (arm over the road) every 30 m; a light anchor at every 3rd.
	if (PkStreetLight.Num() > 0)
	{
		for (float A = A0 + 600.f; A < A1 - 300.f; A += LightEvery)
		{
			if (IsReserved(A, 150.f))
			{
				continue;
			}
			const FRunPt P = RunAt(Pts, Arc, A);
			const FTransform X(FRotator(0.f, ApexWorldMath::YawForLocalX(-P.N), 0.f), To3(P.P + P.N * 70.f, P.Z + SidewalkTop));
			AddPiece(PkStreetLight[0], X, Lamp);
			LampSpots.Add(P.P + P.N * 70.f);
			++Result.Props;
			const bool bStart = Road == 0 && Samples.IsValidIndex(P.Sample) && FMath::Min(Samples[P.Sample].Distance, Lap - Samples[P.Sample].Distance) < 25000.f;
			if ((LightSerial++ % 3) == 0 || bStart)
			{
				Light(X.TransformPosition(FVector(255.f, 0.f, 849.f)), FLinearColor(FColor(255, 214, 156)), 1700.f, 1900.f, bStart ? 3 : 1);
			}
			for (int32 J = -8; J <= 8; ++J)
			{
				if (FrontMask[Road].IsValidIndex(P.Sample + J))
				{
					FrontMask[Road][P.Sample + J] |= 4;
				}
			}
		}
	}

	// Lamp arcs of this block, so the street furniture below keeps 3 m off the lamp posts.
	auto OffLamps = [&](float A, float Clear)
	{
		const float FromLamp = FMath::Fmod(A - A0 - 600.f + LightEvery * 10.f, LightEvery);
		return PkStreetLight.Num() == 0 || (FromLamp >= Clear && FromLamp <= LightEvery - Clear);
	};
	const FStyle Tree{ EApexWorldLayer::Street, false, true, 30000.f, false, 0 };
	const FStyle Furniture{ EApexWorldLayer::Street, false, true, 20000.f, false, 0 };
	const FStyle Small{ EApexWorldLayer::Street, false, false, 15000.f, false, 0 };

	// Utility poles with cables strung pole to pole along the sidewalk (old town, market, docks).
	if (Zp.bUtilityPoles && Stream.FRand() < 0.6f)
	{
		PlaceUtilityPoles(Pts, Arc, A0, A1);
	}

	const int32 TreesFrom = RunReserved.Num();
	// Street trees in pits, between the lamps (1.8 m in from the curb so the crowns stay over the sidewalk).
	if (Zp.TreeEveryM > 0.f)
	{
		TArray<FPick> Trees;
		ResolveNames(Zp.Trees, Trees);
		for (float A = A0 + Stream.FRandRange(400.f, 1000.f); A < A1 - 400.f; A += Zp.TreeEveryM * 100.f * Stream.FRandRange(0.85f, 1.15f))
		{
			if (!OffLamps(A, 350.f) || IsReserved(A, 250.f))
			{
				continue;
			}
			const FPick* Pk = PickFrom(Trees, Stream);
			if (!Pk)
			{
				break;
			}
			const FRunPt P = RunAt(Pts, Arc, A);
			const FVector Base = To3(P.P + P.N * 180.f, P.Z + SidewalkTop);
			const float Yaw = ApexWorldMath::YawForLocalX(-P.N);
			if (PkTreePit.IsValid())
			{
				AddPiece(PkTreePit, FTransform(FRotator(0.f, Yaw, 0.f), Base), Small);
			}
			// Wet bark at night is dark: at full albedo a trunk 2 m from a lamp shone like bone (the tint darkens leaves too).
			const float TreeCD[ApexWorldCD::Num] = { 0.55f, 0.53f, 0.5f, 1.f, 0.f, 0.f, 0.3f, 0.f };
			AddPiece(*Pk, FTransform(FRotator(0.f, Yaw + Stream.FRandRange(-40.f, 40.f), 0.f), Base, FVector(Stream.FRandRange(0.9f, 1.12f))), Tree, TreeCD);
			Crowns.Add(FSphere(Base + FVector(0.f, 0.f, (float)Pk->Box.Max.Z * 0.65f), FMath::Max((float)Pk->Box.GetExtent().Size2D() * 0.75f, 200.f)));
			RunReserved.Add(FVector2D(A - 250.f, A + 250.f));
			Result.Props += 2;
		}
	}

	const int32 TreesTo = RunReserved.Num();

	// Planters / hedges along the building line (long axis along the street).
	if (Zp.PlanterEveryM > 0.f)
	{
		TArray<FPick> Planters;
		ResolveNames(Zp.Planters, Planters);
		for (float A = A0 + Stream.FRandRange(800.f, 2000.f); A < A1 - 400.f; A += Zp.PlanterEveryM * 100.f * Stream.FRandRange(0.8f, 1.2f))
		{
			if (IsReserved(A, 200.f))
			{
				continue;
			}
			const FPick* Pk = PickFrom(Planters, Stream);
			if (!Pk)
			{
				break;
			}
			const FRunPt P = RunAt(Pts, Arc, A);
			AddPiece(*Pk, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX(Rot90(P.N)), 0.f), To3(P.P + P.N * 420.f, P.Z + SidewalkTop)), Small);
			StatHedges += Pk->Name.ToString().Contains(TEXT("Hedge")) ? 1 : 0;
			RunReserved.Add(FVector2D(A - 200.f, A + 200.f));
			++Result.Props;
		}
	}

	// Food stalls, kiosks, bus shelters and cafe sets facing the road.
	if (Zp.StallEveryM > 0.f)
	{
		TArray<FPick> Stalls;
		ResolveNames(Zp.Stalls, Stalls);
		for (float A = A0 + Stream.FRandRange(1000.f, 2500.f); A < A1 - 500.f; A += Zp.StallEveryM * 100.f * Stream.FRandRange(0.75f, 1.25f))
		{
			if (!OffLamps(A, 300.f) || IsReserved(A, 280.f))
			{
				continue;
			}
			const FPick* Pk = PickFrom(Stalls, Stream);
			if (!Pk)
			{
				break;
			}
			const FRunPt P = RunAt(Pts, Arc, A);
			AddPiece(*Pk, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX(-P.N), 0.f), To3(P.P + P.N * 340.f, P.Z + SidewalkTop)), Furniture);
			RunReserved.Add(FVector2D(A - 280.f, A + 280.f));
			++Result.Props;
		}
	}

	// Rows of parked motorbikes on the sidewalk edge, nose to the shops.
	if (Zp.BikeRowEveryM > 0.f)
	{
		TArray<FPick> Bikes;
		ResolveNames(Zp.Bikes, Bikes);
		for (float A = A0 + Stream.FRandRange(1500.f, 3000.f); A < A1 - 800.f; A += Zp.BikeRowEveryM * 100.f * Stream.FRandRange(0.8f, 1.2f))
		{
			const int32 Num = Stream.RandRange(3, 5);
			const float Half = Num * 55.f + 50.f;
			if (!OffLamps(A, Half + 120.f) || IsReserved(A, Half))
			{
				continue;
			}
			for (int32 K = 0; K < Num; ++K)
			{
				const FPick* Pk = PickFrom(Bikes, Stream);
				if (!Pk)
				{
					break;
				}
				const float Ab = A - Half + 100.f + K * 110.f;
				const FRunPt P = RunAt(Pts, Arc, Ab);
				AddPiece(*Pk, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX(P.N) + Stream.FRandRange(-8.f, 8.f), 0.f), To3(P.P + P.N * 190.f, P.Z + SidewalkTop)), Small);
				++Result.Props;
			}
			RunReserved.Add(FVector2D(A - Half, A + Half));
		}
	}

	if (bHarborStyle)
	{
		PlacePavementLife(Pts, Arc, A0, A1, Zone, TreesFrom, TreesTo);
	}

	// Small props, 0..2 per 10 m by zone weight, kept off the lamp and palm spots.
	TArray<FPick> Props;
	ResolveNames(Zp.Props, Props);
	if (Props.Num() > 0)
	{
		for (float A = A0; A + 1000.f <= A1; A += 1000.f)
		{
			const int32 Count = FMath::Clamp(FMath::FloorToInt(Zp.PropsPer10m + Stream.FRand()), 0, 2);
			for (int32 C = 0; C < Count; ++C)
			{
				const float Ap = A + Stream.FRandRange(100.f, 900.f);
				if (!OffLamps(Ap, 200.f) || IsReserved(Ap, 120.f))
				{
					continue;
				}
				const FRunPt P = RunAt(Pts, Arc, Ap);
				const FPick* Pk = PickFrom(Props, Stream);
				if (!Pk)
				{
					continue;
				}
				const float Lat = Stream.FRandRange(230.f, 420.f);
				const float Yaw = ApexWorldMath::YawForLocalX(-P.N) + (Stream.FRand() < 0.3f ? 90.f : 0.f) + Stream.FRandRange(-6.f, 6.f);
				AddPiece(*Pk, FTransform(FRotator(0.f, Yaw, 0.f), To3(P.P + P.N * Lat, P.Z + SidewalkTop)), StartsWith(Pk->Name, TEXT("SM_Street_")) ? Small : Prop);
				++Result.Props;
			}
		}
	}

	// Palms (Downtown, Strip).
	if (Zp.PalmEveryM > 0.f)
	{
		for (float A = A0 + Stream.FRandRange(300.f, 1200.f); A < A1 - 200.f; A += Zp.PalmEveryM * 100.f)
		{
			const float FromLamp = FMath::Fmod(A - A0 - 600.f + LightEvery * 10.f, LightEvery);
			if (FromLamp < 300.f || FromLamp > LightEvery - 300.f)
			{
				continue;
			}
			const FRunPt P = RunAt(Pts, Arc, A);
			const FVector Base = To3(P.P + P.N * 160.f, P.Z + SidewalkTop);
			if (const FPick* Pk = PickFrom(PkPalm, Stream))
			{
				AddPiece(*Pk, FTransform(FRotator(0.f, Stream.FRandRange(0.f, 360.f), 0.f), Base, FVector(Stream.FRandRange(0.9f, 1.15f))), Palm);
			}
			else
			{
				ProceduralPalm(Base, Stream.FRandRange(800.f, 1100.f));
			}
			++Result.Props;
		}
	}

	// Holo ad pillars every ~120 m.
	if (Zp.bHoloPillars)
	{
		int32 Cnt = 0;
		for (float A = A0 + Stream.FRandRange(2000.f, 6000.f); A < A1 - 500.f; A += 12000.f)
		{
			const FRunPt P = RunAt(Pts, Arc, A);
			const FVector Base = To3(P.P + P.N * 280.f, P.Z + SidewalkTop);
			if (PkHolo.Num() > 0)
			{
				AddPiece(PkHolo[0], FTransform(FRotator(0.f, Stream.FRandRange(0.f, 360.f), 0.f), Base), Sign);
			}
			else
			{
				Cylinder(CM_Dark, Base + Up * 40.f, Up, 150.f, 80.f, Prop);
				Cylinder(CM_NeonCyan, Base + Up * 240.f, Up, 110.f, 320.f, Sign);
			}
			if ((Cnt++ & 1) == 0)
			{
				Light(Base + Up * 250.f, FLinearColor(1.f, 0.84f, 0.76f), 420.f, 1000.f, 1);
			}
			++Result.Props;
		}
	}

	// Blade signs on the facades every 12..25 m (a light anchor at every 2nd).
	int32 SignCount = 0;
	for (float A = A0 + Stream.FRandRange(300.f, 1200.f); A < A1 - 300.f; A += Stream.FRandRange(Zp.SignEveryM.X, Zp.SignEveryM.Y) * 100.f)
	{
		// Facade buildings carry their own blades and wall signs (PlaceFacadeSigns).
		bool bOnFacade = false;
		for (const FVector2D& F : FacadeArcs)
		{
			bOnFacade |= A > F.X - 150.f && A < F.Y + 150.f;
		}
		if (bOnFacade)
		{
			continue;
		}
		const FRunPt P = RunAt(Pts, Arc, A);
		const FVector2D Wall = P.P + P.N * SidewalkDepth;
		const FVector2D Along = Rot90(P.N);
		const int32 Col = Stream.RandRange(0, ApexCity::NumSignColors() - 1);
		const float Z = P.Z + SidewalkTop + Stream.FRandRange(450.f, 750.f);
		// Clear of the sign: a light 1.5 m off the wall sat inside the blade and burned a white spot into its edge.
		FVector LightPos = To3(Wall - P.N * 430.f, Z + 150.f);
		if (const FPick* Pk = PickFrom(PkBlade, Stream))
		{
			if (StartsWith(Pk->Name, TEXT("SM_Prop_NeonPoleSign")))
			{
				// Ground pole sign on the sidewalk, blade toward the road.
				const FVector Base = To3(P.P + P.N * 120.f, P.Z + SidewalkTop);
				AddPiece(*Pk, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(P.N), 0.f), Base), Sign);
				LightPos = Base - To3(P.N) * 280.f + Up * 500.f;
			}
			else
			{
				AddPiece(*Pk, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(-P.N), 0.f), To3(Wall, Z)), Sign);
			}
		}
		else
		{
			ProceduralBlade(Wall, -P.N, Along, Z, Stream.FRandRange(250.f, 420.f), Col);
		}
		if ((SignCount++ & 1) == 0)
		{
			Light(LightPos, StreetGlow(Col), 1000.f, 1600.f, 1);
		}
		++Result.Props;
	}

	// Roadside billboards behind the motel row (canyon strip).
	if (Zone == ApexCity::EZone::Strip)
	{
		for (float A = A0 + Stream.FRandRange(1500.f, 3000.f); A < A1 - 1000.f; A += Stream.FRandRange(5000.f, 7000.f))
		{
			const FRunPt P = RunAt(Pts, Arc, A);
			const FVector2D Pos = P.P + P.N * 1600.f;
			FObb O;
			O.C = Pos;
			O.AX = Rot90(P.N);
			O.Half = FVector2D(600.f, 300.f);
			if (!ObbFree(O, 100.f) || Query->IsOccupied(Pos))
			{
				continue;
			}
			const FPick* Pk = PickFrom(PkBillboardSmall, Stream);
			const float G = Query->GroundHeight(Pos);
			if (Pk)
			{
				AddPiece(*Pk, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(P.N), 0.f), To3(Pos, G)), Sign);
			}
			else
			{
				const float Size = Stream.FRandRange(600.f, 900.f);
				for (int32 K = -1; K <= 1; K += 2)
				{
					Cylinder(CM_Dark, To3(Pos + Rot90(P.N) * (K * Size * 0.35f), G + 300.f), Up, 30.f, 600.f, Prop);
				}
				Kit->AddGlyph(To3(Pos, G + 600.f + Size * 0.5f), To3(-P.N), Size, Stream.RandRange(0, 7), Stream.RandRange(0, 2), true);
			}
			AddObb(O);
			++Result.Props;
		}
	}

	// Steam vents at the curb every 60..120 m.
	for (float A = A0 + Stream.FRandRange(1000.f, 4000.f); A < A1 - 200.f; A += Stream.FRandRange(6000.f, 12000.f))
	{
		const FRunPt P = RunAt(Pts, Arc, A);
		const FVector V = To3(P.P + P.N * 90.f, P.Z + SidewalkTop + 2.f);
		if (const FPick* Grate = Named(TEXT("SM_Street_SteamVent_Grate")))
		{
			// The imported grate (flush, 1.2 x 0.85 m); its SteamVFX socket adds the steam anchor in AddPiece.
			AddPiece(*Grate, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX(Rot90(P.N)), 0.f), To3(P.P + P.N * 90.f, P.Z + SidewalkTop)), Prop);
			if (VfxSockets(Grate->Mesh).Num() == 0)
			{
				AddSteamAnchor(V, 2400.f);
			}
		}
		else
		{
			AddSteamAnchor(V, 2400.f);
			Box(CM_Steel, V, To3(Rot90(P.N)), Up, FVector(120.f, 60.f, 6.f), Prop);
		}
	}
	// One plume every 60..120 m never landed in front of the camera at 200+ km/h: grates every 26..44 m in between
	// (own stream, so the city layout does not change).
	if (bHarborStyle)
	{
		FRandomStream Look(int32(A0 * 3.7f + Arc.Num() * 131 + Pts[0].P.X));
		const FPick* Grate = Named(TEXT("SM_Street_SteamVent_Grate"));
		for (float A = A0 + Look.FRandRange(600.f, 2200.f); A < A1 - 200.f; A += Look.FRandRange(2600.f, 4400.f))
		{
			const FRunPt P = RunAt(Pts, Arc, A);
			const FVector V = To3(P.P + P.N * 110.f, P.Z + SidewalkTop);
			if (AddSteamAnchor(V + Up * 2.f, Look.FRandRange(3200.f, 7000.f)) && Grate)
			{
				FApexDrawKey Key;   // placed directly: AddPiece would add the socket's plume a second time
				Key.Mesh = Grate->Mesh;
				Key.Group = Grate->Group;
				Key.Layer = Prop.Layer;
				Key.bShadow = false;
				Key.CullDistance = 8000.f;
				Key.bLumen = false;
				FApexInstanceDesc Inst;
				Inst.Xform = FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX(Rot90(P.N)), 0.f), V);
				Sink->Add(Key, Inst);
			}
		}
	}
}

void FApexCityGenerator::PlaceEndWallScreens()
{
	// The side walls of the facade buildings are plain concrete. Where no neighbour hides one (block ends, cross
	// streets) it is a dark slab in front of the driver: hang a portrait LED screen near its street corner.
	const FPick* Tall = Named(TEXT("SM_Screen_Portrait_S"));
	if (!bHarborStyle || !Tall || ApexCityGen::CVarHarborScreens.GetValueOnGameThread() == 0)
	{
		return;
	}
	int32 Num = 0;
	for (const FFacadeEnd& E : FacadeEnds)
	{
		FRandomStream Look(int32(E.C.X * 0.53 + E.C.Y * 0.29));   // own stream: the layout stays put
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			const FVector2D Out = E.Along * (float)Side;
			const FVector2D Wall = E.C - E.N * FMath::Max(0.f, (float)E.Half.Y - 480.f) + Out * E.Half.X;
			FObb O;
			O.C = Wall + Out * 260.f;
			O.AX = E.Along;
			O.Half = FVector2D(200.f, 350.f);
			if (!ObbFree(O, 0.f) || Look.FRand() < 0.15f)
			{
				continue;
			}
			const float Scale = E.Height >= 2400.f ? 1.45f : 1.f;
			float CD[ApexWorldCD::Num] = { 1.f, 1.f, 1.f, 0.75f, (float)Look.RandRange(1, 2), Look.FRand(), 0.3f, 0.f };
			AddPiece(*Tall, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(Out), 0.f), To3(Wall + Out * 15.f, E.Z + (E.Height >= 2400.f ? 900.f : 480.f)), FVector(Scale)),
				FStyle{ EApexWorldLayer::Street, false, false, 60000.f, false, 0 }, CD);
			++Num;
		}
	}
	UE_LOG(LogApex, Log, TEXT("ApexCity: end-wall screens %d on %d facade buildings"), Num, FacadeEnds.Num());
}

void FApexCityGenerator::BuildShoulderSteam()
{
	if (!bHarborStyle || !bNightTime)
	{
		return;
	}
	// Bends and ramps have no frontage: drains just outside the barrier steam there, where the ground is at road level.
	FRandomStream Look(int32(0x57EA1));
	const FApexTrackRoad& Rd = TrackPtr->GetRoad(0);
	float Next = 3000.f;
	int32 Num = 0;
	FString At;
	for (int32 I = 0; I < Rd.Samples.Num(); ++I)
	{
		const FApexTrackSample& S = Rd.Samples[I];
		if (S.Distance < Next || !S.bRoad || S.bTunnel || Query->NearTrackFeature(0, S.Distance, 3000.f))
		{
			continue;
		}
		const float Side = Look.FRand() < 0.5f ? -1.f : 1.f;
		const FVector2D P = To2(S.Location) + Flat(S.Right) * Side * (S.HalfWidth + WallT + 220.f);
		// (the clearance keeps the vents off shortcut and ramp lanes that run beside the main road)
		if (!AtGrade(Query->GroundHeight(P), (float)S.Location.Z) || Query->InWater(P, 200.f) || Query->RoadClearance(P, 1500.f) < 120.f)
		{
			continue;
		}
		if (AddSteamAnchor(To3(P, (float)S.Location.Z), 1800.f))
		{
			++Num;
			At += FString::Printf(TEXT("%.0f "), S.Distance / 100.f);
		}
		Next = S.Distance + Look.FRandRange(4500.f, 8000.f);
	}
	UE_LOG(LogApex, Log, TEXT("ApexCity: steam vents %d (%d on the shoulder at m [ %s])"), Anchors ? Anchors->SteamVents.Num() : 0, Num, *At);
}

void FApexCityGenerator::PlaceUtilityPoles(const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float A1)
{
	if (PkPoles.Num() == 0 || !PkCableAlong.IsValid() || A1 - A0 < 5000.f)
	{
		return;
	}
	// Poles 1 m in from the curb every ~24 m, nudged off the lamps; two cables per bay from crossarm to crossarm.
	const FStyle Pole{ EApexWorldLayer::Street, false, true, 40000.f, false, 0 };
	const FStyle Wire{ EApexWorldLayer::Street, false, false, 40000.f, false, 0 };
	const FPick* Pk = PickFrom(PkPoles, Stream);
	if (!Pk)
	{
		return;
	}
	bool bHavePrev = false;
	FTransform Prev;
	float PrevA = 0.f;
	for (float A = A0 + Stream.FRandRange(600.f, 1500.f); A < A1 - 600.f; A += 2400.f)
	{
		float Ap = A;
		FRunPt P = RunAt(Pts, Arc, Ap);
		for (int32 Nudge = 0; Nudge < 3 && (NearLamp(P.P + P.N * 100.f, 300.f) || IsReserved(Ap, 150.f)); ++Nudge)
		{
			Ap += 250.f;
			P = RunAt(Pts, Arc, Ap);
		}
		if (NearLamp(P.P + P.N * 100.f, 300.f) || IsReserved(Ap, 150.f) || Ap > A1 - 400.f)
		{
			bHavePrev = false;
			continue;
		}
		// Local X along the street (direction of increasing arc), crossarm across it.
		const FVector2D Along = (RunAt(Pts, Arc, Ap + 100.f).P - RunAt(Pts, Arc, Ap - 100.f).P).GetSafeNormal();
		const FTransform X(FRotator(0.f, ApexWorldMath::YawForLocalX(Along), 0.f), To3(P.P + P.N * 100.f, P.Z + SidewalkTop));
		// Keep the poles and their wires out of any jump's flight envelope (kickers on the shortcuts).
		if (!AirClear(X.TransformPosition(PoleWireTop(Pk->Name, 0.f)), 400.f))
		{
			bHavePrev = false;
			continue;
		}
		AddPiece(*Pk, X, Pole);
		RunReserved.Add(FVector2D(Ap - 150.f, Ap + 150.f));
		LampSpots.Add(P.P + P.N * 100.f);   // the track-crossing spans (BuildSpanAcross) keep their poles off this one
		++Result.Props;
		++StatSidePoles;
		if (bHavePrev)
		{
			const float Gap = Ap - PrevA;
			if (Gap > 1900.f && Gap < 3000.f)
			{
				for (const float Lat : { -1.f, 1.f })
				{
					// Previous pole's +X faces this one; this pole's wires leave its back (-X) side.
					const FVector Fa = Prev.TransformPosition(PoleWireTop(Pk->Name, Lat));
					FVector Lb = PoleWireTop(Pk->Name, Lat);
					Lb.X = -Lb.X;
					PlaceSpan(PkCableAlong, Fa, X.TransformPosition(Lb), Wire);
				}
			}
		}
		Prev = X;
		PrevA = Ap;
		bHavePrev = true;
	}
}

// =================================================================================================== cables, lap lights, boards

/** The stretches without a street front (the viaduct up to the rooftop jump, the deck after it, the bends down to the quay) had
 *  nothing nearer than the skyline. Two things give them scale at speed: apartment and office fronts standing right beside the
 *  raised road, their lit floors at deck level, and steel light portals over the road at an even beat. */
void FApexCityGenerator::BuildExpressway()
{
	const FApexTrackRoad& Main = TrackPtr->GetRoad(0);
	const int32 N = Main.Samples.Num();
	if (N < 8)
	{
		return;
	}
	const FRandomStream Saved = Stream;   // the rest of the city keeps its layout
	Stream.Initialize(0x3E7A51);
	int32 NumFronts = 0;
	int32 NumPortals = 0;
	int32 NumMasts = 0;

	// ---- fronts beside the raised road
	const FStyle St{ EApexWorldLayer::Street, false, true, 0.f, true, 0 };
	TArray<FPick> Fronts;
	ResolveNames({ ApexCity::FNameWeight{ TEXT("SM_Env_FacBld_OfficeBlock"), 1.f }, ApexCity::FNameWeight{ TEXT("SM_Env_FacBld_Residential10F"), 1.f },
		ApexCity::FNameWeight{ TEXT("SM_Env_FacBld_Tower16F"), 0.7f } }, Fronts);
	for (const float Side : { -1.f, 1.f })
	{
		FName Last;
		for (float D = 50000.f + Stream.FRandRange(0.f, 1500.f); D < Main.Length - 30000.f && Fronts.Num() > 0;)
		{
			const FApexTrackSample& S = Main.Samples[FMath::Clamp(FMath::RoundToInt(D / FMath::Max(Main.Spacing, 1.f)), 0, N - 1)];
			D += 800.f;
			const FVector2D P = To2(S.Location);
			const FVector2D Nr = Flat(S.Right) * Side;
			if (S.bTunnel || (float)S.Location.Z - Query->GroundHeight(P + Nr * (S.HalfWidth + 1500.f)) < 600.f)
			{
				continue;
			}
			const FPick* Pk = PickFrom(Fronts, Stream);
			if (!Pk || Pk->Name == Last)
			{
				Pk = PickFrom(Fronts, Stream);
			}
			const float Wd = (float)(Pk->Box.Max.X - Pk->Box.Min.X);
			const float Dp = (float)(Pk->Box.Max.Y - Pk->Box.Min.Y);
			const float Gap = Stream.FRandRange(350.f, 1000.f);
			const FVector2D Along = Flat(S.Forward);
			FObb O;
			O.C = P + Nr * (S.HalfWidth + WallT + Gap + Dp * 0.5f);
			O.AX = Along;
			O.Half = FVector2D(Wd * 0.5f, Dp * 0.5f);
			const FVector2D Fr0 = O.C - Nr * (Dp * 0.5f);
			bool bOk = Terrain.IsInside(O.C) && !Query->InWater(O.C, 300.f) && ObbFree(O, 150.f) && PriorClaimFree(O);
			float G = Query->GroundHeight(O.C);
			for (int32 K = -1; K <= 1 && bOk; ++K)
			{
				const FVector2D F = Fr0 + Along * (K * Wd * 0.5f);
				bOk = Query->RoadClearance(F, 3000.f) >= WallT + 200.f && Query->RoadClearance(F + Nr * Dp, 3000.f) >= WallT + 200.f && Query->RoadClearance(F + Nr * (Dp * 0.5f), 3000.f) >= WallT + 200.f;
				for (const float H : { 300.f, 1200.f, 2400.f })
				{
					bOk = bOk && AirClear(To3(F, (float)S.Location.Z + H), 350.f);
				}
				G = FMath::Min(G, FMath::Min(Query->GroundHeight(F), Query->GroundHeight(F + Nr * Dp)));
			}
			ApexCity::FFacadeRoof Roof;
			if (!bOk || !ApexCity::GetFacadeRoof(Pk->Name, Roof) || G + Roof.RoofZ < (float)S.Location.Z + 700.f)
			{
				continue;
			}
			float CD[ApexWorldCD::Num];
			BuildingCD(CD, 0.12f);
			const FTransform X = PlaceFront(*Pk, Fr0 - Along * (Wd * 0.5f), Fr0 + Along * (Wd * 0.5f), -Nr, G - 40.f, 1.f);
			AddPiece(*Pk, X, St, CD);
			PlaceFacadeRoof(*Pk, X, -Nr, ApexCity::EZone::Downtown);
			PlaceFacadeSigns(*Pk, X, ApexCity::EZone::Downtown);
			AddObb(O);
			++Result.Buildings;
			++NumFronts;
			Last = Pk->Name;
			// Mostly shoulder to shoulder, with an opening to the skyline now and then.
			D += Wd * 0.5f + (Stream.FRand() < 0.3f ? Stream.FRandRange(2500.f, 6000.f) : Stream.FRandRange(500.f, 1500.f));
		}
	}

	// ---- portals
	const FPick* Lights = Named(TEXT("SM_City_Portal_Lights"));
	const FPick* Signs = Named(TEXT("SM_City_Portal_Signs"));
	const FStyle PortalSt{ EApexWorldLayer::Street, false, false, 70000.f, true, 0 };
	float Next = 0.f;
	for (int32 I = 0; I < N && Lights; ++I)
	{
		const FApexTrackSample& S = Main.Samples[I];
		if (S.Distance < Next || !S.bRoad || S.bTunnel || FMath::Min(S.Distance, Main.Length - S.Distance) < 30000.f || (FrontMask[0][I] & 3) != 0
			|| Query->NearTrackFeature(0, S.Distance, 5500.f))
		{
			continue;
		}
		bool bClear = true;
		for (const float Od : OverpassDistances)
		{
			bClear &= FMath::Abs(Od - S.Distance) > 3500.f;
		}
		// Cars leave the big jump at 290 km/h and fly far past the landing the envelope covers: nothing over the road until they are down.
		for (const FApexTrackFeature& F : TrackPtr->GetFeatures())
		{
			const float Past = S.Distance - F.Distance;
			bClear &= F.Road != 0 || Past < -6000.f || Past > (F.Type == EApexTrackFeatureType::BigJump ? F.Gap + 33000.f : 16000.f);
		}
		const float Reach = S.HalfWidth + WallT + 120.f;
		const FVector2D R2 = Flat(S.Right);
		for (const float U : { -1.f, 0.f, 1.f })
		{
			bClear = bClear && AirClear(To3(To2(S.Location) + R2 * (U * Reach), (float)S.Location.Z + 1000.f), 250.f);
		}
		if (!bClear || NearLamp(To2(S.Location) + R2 * Reach, 500.f) || NearLamp(To2(S.Location) - R2 * Reach, 500.f))
		{
			continue;
		}
		const float Drop = FMath::Abs(FMath::Sin(FMath::DegreesToRadians(S.BankDeg))) * Reach;
		const FTransform X(FRotator(0.f, ApexWorldMath::YawForLocalX(Flat(S.Forward)), 0.f), S.Location - FVector(0.f, 0.f, Drop), FVector(1.f, Reach / 1200.f, 1.f));
		AddPiece(Signs && NumPortals % 4 == 1 ? *Signs : *Lights, X, PortalSt);
		LampSpots.Add(To2(S.Location) + R2 * Reach);
		LampSpots.Add(To2(S.Location) - R2 * Reach);
		Light(S.Location + FVector(0.f, 0.f, 880.f - Drop), FLinearColor(1.f, 0.9f, 0.76f), 3200.f, 2300.f, 2);
		++NumPortals;
		Next = S.Distance + (FMath::Abs(S.Curvature) > 1.f / 30000.f ? 4000.f : 5000.f);
	}

	// ---- floodlight masts behind the wall where the road runs at grade past yards and quays
	if (const FPick* Mast = Named(TEXT("SM_City_FloodMast")))
	{
		const FStyle MastSt{ EApexWorldLayer::Mid, false, false, 0.f, true, 0 };
		float NextM = 0.f;
		for (int32 I = 0; I < N; ++I)
		{
			const FApexTrackSample& S = Main.Samples[I];
			if (S.Distance < NextM || !S.bRoad || S.bTunnel || (FrontMask[0][I] & 3) != 0 || FMath::Min(S.Distance, Main.Length - S.Distance) < 30000.f)
			{
				continue;
			}
			const float Side = (NumMasts & 1) ? 1.f : -1.f;
			const FVector2D Nr = Flat(S.Right) * Side;
			const FVector2D P = To2(S.Location) + Nr * (S.HalfWidth + WallT + 900.f);
			const float G = Query->GroundHeight(P);
			if (FMath::Abs(G - (float)S.Location.Z) > 400.f || Query->InWater(P, 200.f) || Query->IsOccupied(P) || Query->RoadClearance(P, 3000.f) < 500.f || !AirClear(To3(P, G + 1800.f), 500.f))
			{
				continue;
			}
			AddPiece(*Mast, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX((-Nr * 0.8f - Flat(S.Forward) * 0.6f).GetSafeNormal()), 0.f), To3(P, G - 20.f)), MastSt);
			Claim(P, 250.f);
			++NumMasts;
			NextM = S.Distance + 11000.f;
		}
	}
	Stream = Saved;
	Result.Props += NumPortals + NumMasts;
	UE_LOG(LogApex, Log, TEXT("ApexCity: expressway: %d fronts beside the raised road, %d light portals, %d flood masts."), NumFronts, NumPortals, NumMasts);
}

void FApexCityGenerator::BuildCables()
{
	// Spans across the track wherever at least one side has frontage (the far side's pole stands on the ground beyond
	// the wall, or on the wall top). Every zone but the strip gets them; the span type follows the zone. Jumps are
	// kept clear by the flight envelopes (AirClear), so only a short margin around the features themselves.
	const FApexTrackRoad& Main = TrackPtr->GetRoad(0);
	const float Lap = Main.Length;
	const bool bKit = PkPoles.Num() > 0 && PkCableAcross.IsValid();
	const int32 MaxSpans = FMath::Max(4, FMath::RoundToInt(15.f * FMath::Min(DensityScale, 1.25f)));
	// Why a 10 m step cannot take a span: 0 = it can, 1 = no frontage, 2 = zone, 3 = near a feature / overpass.
	auto Reject = [&](float D, int32& OutI, ApexCity::EZone& OutZone) -> int32
	{
		OutI = FMath::Clamp(FMath::RoundToInt(D / FMath::Max(Main.Spacing, 1.f)), 0, Main.Samples.Num() - 1);
		const FApexTrackSample& S = Main.Samples[OutI];
		if (S.bTunnel || !S.bRoad || (FrontMask[0][OutI] & 3) == 0)
		{
			return 1;
		}
		OutZone = ZoneAt(0, OutI);
		if (OutZone == ApexCity::EZone::Strip || OutZone == ApexCity::EZone::Solar || OutZone == ApexCity::EZone::Wild)
		{
			return 2;
		}
		bool bNearOverpass = false;
		for (const float Od : OverpassDistances)
		{
			const float Dd = FMath::Abs(Od - S.Distance);
			bNearOverpass |= FMath::Min(Dd, Lap - Dd) < 3000.f;
		}
		return (bNearOverpass || Query->NearTrackFeature(0, S.Distance, 2500.f)) ? 3 : 0;
	};
	// Spread the per-lap budget over the whole lap: the pitch comes from the eligible length, so a fixed short pitch
	// does not use up the budget in the first half of the lap and leave the rest bare.
	const float D0 = 6000.f;
	const float D1 = Lap - 6000.f;
	int32 EligibleSteps = 0;
	for (float D = D0; D < D1; D += 1000.f)
	{
		int32 Ie = 0;
		ApexCity::EZone Ze = ApexCity::EZone::Wild;
		EligibleSteps += Reject(D, Ie, Ze) == 0 ? 1 : 0;
	}
	const float Pitch = FMath::Max(3000.f, EligibleSteps * 1000.f / (float)FMath::Max(MaxSpans, 1));
	int32 Count = 0;
	int32 RjFront = 0, RjZone = 0, RjFeature = 0, RjSite = 0;
	float NextD = D0 + Stream.FRandRange(0.f, 2000.f);
	for (float D = D0; D < D1 && StatTrackSpans < MaxSpans; D += 1000.f)
	{
		if (D < NextD)
		{
			continue;
		}
		int32 I = 0;
		ApexCity::EZone Zone = ApexCity::EZone::Wild;
		const int32 Why = Reject(D, I, Zone);
		if (Why != 0)
		{
			RjFront += Why == 1 ? 1 : 0;
			RjZone += Why == 2 ? 1 : 0;
			RjFeature += Why == 3 ? 1 : 0;
			continue;
		}
		const bool bPlaced = bKit ? BuildSpanAcross(I, Count) : BuildProceduralSpan(I, Count);
		if (bPlaced)
		{
			// Market and old town streets get them closer together, the rest of the lap further apart.
			const bool bDense = ApexCity::GetZoneProfile(Zone).bCables;
			NextD = D + Pitch * (bDense ? Stream.FRandRange(0.55f, 0.85f) : Stream.FRandRange(1.05f, 1.45f));
		}
		else
		{
			++RjSite;
		}
	}
	StatSpanReject = FString::Printf(TEXT("no frontage %d, zone %d, feature %d, site %d; eligible %d m, pitch %.0f m"), RjFront, RjZone, RjFeature, RjSite, EligibleSteps * 10, Pitch / 100.f);
}

bool FApexCityGenerator::BuildProceduralSpan(int32 SampleIndex, int32& Count)
{
	const FApexTrackRoad& Main = TrackPtr->GetRoad(0);
	const FApexTrackSample& S = Main.Samples[SampleIndex];
	if ((FrontMask[0][SampleIndex] & 3) != 3 || !ApexCity::GetZoneProfile(ZoneAt(0, SampleIndex)).bCables)
	{
		return false;
	}
	const FStyle Wire{ EApexWorldLayer::Street, false, false, 60000.f, false, 0 };
	const FStyle Glow{ EApexWorldLayer::Street, false, false, 60000.f, true, 0 };
	const FVector Up = FVector::UpVector;
	const FVector2D P2 = To2(S.Location);
	const FVector2D R2 = Flat(S.Right);
	const float Off = S.HalfWidth + WallT + CurbGap + 450.f;
	const float Z = (float)S.Location.Z + Stream.FRandRange(1100.f, 1400.f);
	const FVector L = To3(P2 - R2 * Off, Z);
	const FVector R = To3(P2 + R2 * Off, Z + Stream.FRandRange(-80.f, 80.f));
	if (!AirClear((L + R) * 0.5f, 300.f))
	{
		return false;
	}
	for (const FVector& End : { L, R })
	{
		const float G = Query->GroundHeight(To2(End));
		Cylinder(CM_Dark, FVector(End.X, End.Y, (G + End.Z) * 0.5f), Up, 22.f, (float)End.Z - G + 40.f, Wire);
	}
	TArray<FVector> Line;
	Catenary(CM_Dark, L, R, Stream.FRandRange(80.f, 160.f), 6, 6.f, Wire, &Line);
	const bool bBulbs = Stream.FRand() < 0.3f;
	const float Pitch = bBulbs ? 110.f : 260.f;
	for (int32 Seg = 0; Seg + 1 < Line.Num(); ++Seg)
	{
		const float SL = (float)(Line[Seg + 1] - Line[Seg]).Size();
		const int32 NB = FMath::Max(1, FMath::RoundToInt(SL / Pitch));
		for (int32 B = 0; B < NB; ++B)
		{
			const FVector P = FMath::Lerp(Line[Seg], Line[Seg + 1], (B + 0.5f) / NB);
			if (bBulbs)
			{
				Ball(CM_NeonWhite, P - Up * 12.f, 16.f, Glow);
			}
			else
			{
				Ball(((Seg + B) & 1) ? CM_NeonRed : CM_NeonAmber, P - Up * 40.f, 46.f, Glow);
			}
		}
	}
	if ((Count++ & 1) == 0)
	{
		Light((L + R) * 0.5f - Up * 150.f, bBulbs ? FLinearColor(1.f, 0.9f, 0.75f) : ApexCity::SignColor(3), 1800.f, 1500.f, 1);
	}
	++Result.Props;
	++StatTrackSpans;
	return true;
}

bool FApexCityGenerator::BuildSpanAcross(int32 SampleIndex, int32& Count)
{
	// Imported kit: a utility pole 1 m in from each curb (or, on a side without frontage, on the ground just past the
	// wall or on the wall top) and a span between the crossarms, ~10 m up: lantern strings, festoon bulbs, a race
	// banner, a traffic-signal span or plain cables, by zone. The lowest point stays 7.5 m over the road.
	// The pole sites keep 3 m off the street lamps and the sidewalk utility poles: slide up to ~10 m along the road.
	const FApexTrackRoad& Main = TrackPtr->GetRoad(0);
	const int32 Step = FMath::Max(1, FMath::RoundToInt(200.f / FMath::Max(Main.Spacing, 1.f)));
	const FPick* SteelPole = Named(TEXT("SM_Ovh_UtilityPole_C"));
	int32 Found = INDEX_NONE;
	FVector Base[2];
	bool bOnWall[2] = { false, false };
	for (int32 Try = 0; Try < 11 && Found == INDEX_NONE; ++Try)
	{
		const int32 J = SampleIndex + ((Try & 1) ? 1 : -1) * ((Try + 1) / 2) * Step;
		if (!Main.Samples.IsValidIndex(J) || !FrontMask[0].IsValidIndex(J) || (FrontMask[0][J] & 3) == 0 || Main.Samples[J].bTunnel || !Main.Samples[J].bRoad)
		{
			continue;
		}
		const FApexTrackSample& Sj = Main.Samples[J];
		const FVector2D Pj = To2(Sj.Location);
		const FVector2D Rj = Flat(Sj.Right);
		const float RoadZ = (float)Sj.Location.Z;
		bool bClear = true;
		for (int32 K = 0; K < 2 && bClear; ++K)
		{
			const float Side = K == 0 ? -1.f : 1.f;
			bOnWall[K] = false;
			if (FrontMask[0][J] & (Side > 0.f ? 2 : 1))
			{
				const FVector2D Pp = Pj + Rj * (Side * (Sj.HalfWidth + WallT + CurbGap + 100.f));
				bClear = !NearLamp(Pp, 300.f) && !Query->InWater(Pp, 100.f);
				const float G = FMath::Clamp(Query->GroundHeight(Pp + Rj * (Side * 150.f)) + 40.f, RoadZ - 160.f, RoadZ + 30.f);
				Base[K] = To3(Pp, G + SidewalkTop);
				continue;
			}
			// No frontage: the ground just past the wall when it is at road level, else the wall top (steel pole).
			const FVector2D Pg = Pj + Rj * (Side * (Sj.HalfWidth + WallT + 160.f));
			const float Gg = Query->GroundHeight(Pg);
			if (FMath::Abs(Gg - RoadZ) < 250.f && !Query->InWater(Pg, 150.f) && !Query->IsOccupied(Pg) && !NearLamp(Pg, 300.f) &&
				Query->RoadClearance(Pg, 1000.f) >= 100.f)
			{
				Base[K] = To3(Pg, Gg);
				continue;
			}
			const bool bWall = Side > 0.f ? Sj.bWallR : Sj.bWallL;
			const float WallH = Side > 0.f ? Sj.WallHeightR : Sj.WallHeightL;
			const FVector Top = Sj.Location + Sj.Right * (Side * (Sj.HalfWidth + WallT * 0.5f)) + Sj.Up * WallH;
			if (SteelPole && bWall && WallH > 40.f && !NearLamp(To2(Top), 300.f))
			{
				Base[K] = Top;
				bOnWall[K] = true;
				continue;
			}
			bClear = false;
		}
		if (bClear)
		{
			Found = J;
		}
	}
	if (Found == INDEX_NONE)
	{
		return false;
	}
	const FApexTrackSample& S = Main.Samples[Found];
	const FVector2D R2 = Flat(S.Right);
	const FPick* Pole = (bOnWall[0] || bOnWall[1]) ? SteelPole : PickFrom(PkPoles, Stream);
	if (!Pole)
	{
		return false;
	}
	const FStyle PoleSt{ EApexWorldLayer::Street, false, true, 40000.f, false, 0 };
	const FStyle WireSt{ EApexWorldLayer::Street, false, false, 40000.f, false, 0 };
	const FStyle GlowSt{ EApexWorldLayer::Street, false, false, 40000.f, true, 0 };
	// Each pole's +X looks across the road at the other one.
	const FTransform XL(FRotator(0.f, ApexWorldMath::YawForLocalX(R2), 0.f), Base[0]);
	const FTransform XR(FRotator(0.f, ApexWorldMath::YawForLocalX(-R2), 0.f), Base[1]);
	const ApexCity::EZone Zone = ZoneAt(0, Found);
	// The crossarm wire attach points: Lat +1 on the left pole faces Lat -1 on the right one (both +X inward).
	const FVector A = XL.TransformPosition(PoleWireTop(Pole->Name, 0.f));
	const FVector B = XR.TransformPosition(PoleWireTop(Pole->Name, 0.f));
	const float Gap = (float)(B - A).Size();
	// Span families by zone, preferred first; the plain cable is always the last resort. Each family offers its
	// lengths, and the one that hangs best (scale 0.8..1.25) is used.
	struct FFamily
	{
		const TCHAR* Names[3];
		bool bGlow;
	};
	static const FFamily Lanterns{ { TEXT("SM_Ovh_LanternString_20m_Red"), TEXT("SM_Ovh_LanternString_12m_Red"), nullptr }, true };
	static const FFamily LanternsNeon{ { TEXT("SM_Ovh_LanternString_20m_Neon"), TEXT("SM_Ovh_LanternString_12m_Neon"), nullptr }, true };
	static const FFamily Bulbs{ { TEXT("SM_Ovh_BulbString_16m"), nullptr, nullptr }, true };
	static const FFamily Banner{ { TEXT("SM_Ovh_BannerSpan_16m_QuorvaneCup"), nullptr, nullptr }, false };
	static const FFamily Signals{ { TEXT("SM_Ovh_TrafficSpan_20m"), TEXT("SM_Ovh_TrafficSpan_28m"), nullptr }, false };
	static const FFamily Telecom{ { TEXT("SM_Ovh_TelecomBundle_24m"), TEXT("SM_Ovh_TelecomBundle_12m"), nullptr }, false };
	static const FFamily Cables{ { TEXT("SM_Ovh_CableSpan_24m_Slack"), TEXT("SM_Ovh_CableSpan_16m_Slack"), TEXT("SM_Ovh_CableSpan_32m_Slack") }, false };
	TArray<const FFamily*, TInlineAllocator<4>> Order;
	const float Roll = Stream.FRand();
	switch (Zone)
	{
	case ApexCity::EZone::Market:
	case ApexCity::EZone::OldTown:
		Order.Add(Roll < 0.45f ? &Lanterns : (Roll < 0.65f ? &LanternsNeon : (Roll < 0.8f ? &Bulbs : (Roll < 0.9f ? &Signals : &Telecom))));
		break;
	case ApexCity::EZone::Downtown:
		Order.Add(Roll < 0.4f ? &LanternsNeon : (Roll < 0.55f ? &Banner : (Roll < 0.75f ? &Signals : &Bulbs)));
		break;
	default:
		Order.Add(Roll < 0.3f ? &Signals : (Roll < 0.55f ? &Bulbs : &Telecom));
		break;
	}
	Order.Add(&Cables);
	const FPick* Span = nullptr;
	const FFamily* Fam = nullptr;
	float Hang = 0.f;
	for (const FFamily* F : Order)
	{
		float BestErr = TNumericLimits<float>::Max();
		for (const TCHAR* Name : F->Names)
		{
			const FPick* Pk = Name ? Named(Name) : nullptr;
			if (!Pk)
			{
				continue;
			}
			const float Scale = Gap / FMath::Max(SpanLength(Pk->Name), 100.f);
			const float H = FMath::Max(-(float)Pk->Box.Min.Z, 100.f);
			if (Scale < 0.8f || Scale > 1.3f || FMath::Min(A.Z, B.Z) - H < (float)S.Location.Z + 750.f)
			{
				continue;
			}
			const float Err = FMath::Abs(FMath::Loge(Scale));
			if (Err < BestErr)
			{
				BestErr = Err;
				Span = Pk;
				Hang = H;
			}
		}
		if (Span)
		{
			Fam = F;
			break;
		}
	}
	if (!Span)
	{
		return false;
	}
	if (!AirClear((A + B) * 0.5f - FVector(0.f, 0.f, Hang), 400.f) || !AirClear(A, 300.f) || !AirClear(B, 300.f))
	{
		return false;
	}
	AddPiece(*Pole, XL, PoleSt);
	AddPiece(*Pole, XR, PoleSt);
	for (int32 K = 0; K < 2; ++K)
	{
		LampSpots.Add(To2(Base[K]));
		Claim(To2(Base[K]), 100.f);
	}
	Result.Props += 2;
	PlaceSpan(*Span, A, B, Fam->bGlow ? GlowSt : WireSt);
	++StatTrackSpans;
	StatTrackSpanLanterns += (Fam == &Lanterns || Fam == &LanternsNeon) ? 1 : 0;
	if (StatSpanAt.Len() < 240)
	{
		StatSpanAt += FString::Printf(TEXT(" %.0f%s"), S.Distance / 100.f, (Fam == &Lanterns || Fam == &LanternsNeon) ? TEXT("L") : (Fam == &Signals ? TEXT("S") : (Fam == &Bulbs ? TEXT("B") : TEXT(""))));
	}
	// A second plain cable beside the lanterns / signals / banner, so the span reads as part of the street's wiring.
	if (Fam != &Cables)
	{
		PlaceSpan(PkCableAcross, XL.TransformPosition(PoleWireTop(Pole->Name, 1.f)), XR.TransformPosition(PoleWireTop(Pole->Name, -1.f)), WireSt);
	}
	if (Fam->bGlow && (Count++ & 1) == 0)
	{
		Light((A + B) * 0.5f - FVector(0.f, 0.f, Hang + 100.f), Fam == &Bulbs ? FLinearColor(1.f, 0.85f, 0.6f) : ApexCity::SignColor(3), 1800.f, 1500.f, 1);
	}
	return true;
}

void FApexCityGenerator::BuildLapLights()
{
	if (PkStreetLight.Num() == 0)
	{
		return;
	}
	const ApexCity::FStyleProfile& SP = ApexCity::GetStyleProfile(bHarborStyle);
	const float Spacing = SP.LapLightEveryM * 100.f * (bNightTime ? 1.f : 1.6f);
	const float Lap = TrackPtr->GetLapLength();
	const FStyle Lamp{ EApexWorldLayer::Street, false, false, 90000.f, true, 0 };
	int32 Count = 0;
	for (int32 R = 0; R < TrackPtr->GetNumRoads(); ++R)
	{
		const FApexTrackRoad& Road = TrackPtr->GetRoad(R);
		if (Road.Samples.Num() < 2)
		{
			continue;
		}
		for (float D = Spacing * 0.5f; D < Road.Length - 100.f; D += Spacing)
		{
			const int32 I = FMath::Clamp(FMath::RoundToInt(D / FMath::Max(Road.Spacing, 1.f)), 0, Road.Samples.Num() - 1);
			const FApexTrackSample& S = Road.Samples[I];
			if (!S.bRoad || S.bTunnel || (FrontMask[R][I] & 4))
			{
				continue;
			}
			if (R == 0 && FMath::Min(D, Lap - D) < 4500.f)
			{
				continue;   // start gantry
			}
			if (Query->NearTrackFeature(R, S.Distance, 2500.f))
			{
				continue;
			}
			// Inside of corners (the chevrons sit outside); alternate on straights; skip a side with frontage lights.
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
			const FVector Top = S.Location + S.Right * (Side * (S.HalfWidth + WallT * 0.5f)) + S.Up * WallH;
			if (NearLamp(To2(Top), 300.f))
			{
				continue;   // a track-crossing span pole stands here
			}
			const FVector2D In = -Flat(S.Right) * Side;
			const FTransform X(FRotator(0.f, ApexWorldMath::YawForLocalX(In), 0.f), Top);
			const FVector Head = X.TransformPosition(FVector(255.f, 0.f, 849.f));
			if (!AirClear(Head, 300.f))
			{
				continue;
			}
			AddPiece(PkStreetLight[0], X, Lamp);
			++Result.Props;
			const bool bStart = R == 0 && FMath::Min(D, Lap - D) < 25000.f;
			if ((Count & 1) == 0 || bStart)
			{
				Light(Head - FVector(0.f, 0.f, 40.f), FLinearColor(FColor(255, 227, 176)), bNightTime ? 2600.f : 900.f, 2200.f, bStart ? 3 : 1);
			}
		}
	}
}

void FApexCityGenerator::BuildRoadsideBoards()
{
	// Today's roadside glyph boards are skipped when the city replaces the fill: put boards back wherever a
	// side of the road has no frontage (viaducts excepted).
	const FApexTrackRoad& Main = TrackPtr->GetRoad(0);
	if (Main.Samples.Num() < 2)
	{
		return;
	}
	const float Spacing = ApexCity::GetStyleProfile(bHarborStyle).BoardEveryM * 100.f;
	const FStyle Board{ EApexWorldLayer::Near, false, true, 0.f, true, 0 };
	const FVector Up = FVector::UpVector;
	int32 Count = 0;
	for (float D = 9000.f; D < Main.Length - 9000.f; D += Spacing * Stream.FRandRange(0.8f, 1.2f))
	{
		const int32 I = FMath::Clamp(FMath::RoundToInt(D / FMath::Max(Main.Spacing, 1.f)), 0, Main.Samples.Num() - 1);
		const FApexTrackSample& S = Main.Samples[I];
		if (!S.bRoad || S.bTunnel || Query->NearTrackFeature(0, S.Distance, 4000.f))
		{
			continue;
		}
		const float Side = FMath::Abs(S.Curvature) > 1.f / 50000.f ? (S.Curvature > 0.f ? -1.f : 1.f) : ((Count++ & 1) ? 1.f : -1.f);
		if (FrontMask[0][I] & (Side > 0.f ? 2 : 1))
		{
			continue;
		}
		const FVector2D P2 = To2(S.Location);
		const FVector2D R2 = Flat(S.Right);
		const FVector2D F2 = Flat(S.Forward);
		const float Size = Stream.FRandRange(600.f, 1000.f);
		const FVector2D C = P2 + R2 * (Side * (S.HalfWidth + WallT + 900.f + Size * 0.5f));
		if (Query->InWater(C, 500.f) || !Terrain.IsInside(C) || Query->IsOccupied(C))
		{
			continue;
		}
		const float GZ = Query->GroundHeight(C);
		if ((float)S.Location.Z - GZ > 1200.f)
		{
			continue;
		}
		if (Query->RoadClearance(C, Size + 3000.f) < Size * 0.55f + 500.f)
		{
			continue;
		}
		FObb O;
		O.C = C;
		O.AX = F2;
		O.Half = FVector2D(Size * 0.5f, Size * 0.3f);
		if (!ObbFree(O, 100.f))
		{
			continue;
		}
		// Face oncoming traffic, toed 20 degrees toward the road.
		const FVector2D N2 = (-F2 * 0.94f + (-R2 * Side) * 0.34f).GetSafeNormal();
		const TArray<FPick>& List = (Count % 3 == 0 && PkBillboardGiant.Num() > 0) ? PkBillboardGiant : PkBillboardSmall;
		const FPick* Pk = PickFrom(List, Stream);
		if (Pk && (float)S.Location.Z - GZ < 400.f)
		{
			// Screen on local -Y: point -Y at the viewer.
			const FTransform X(FRotator(0.f, ApexWorldMath::YawForLocalY(-N2), 0.f), To3(C, GZ));
			AddPiece(*Pk, X, Board);
			Light(To3(C + N2 * 400.f, GZ + (float)Pk->Box.Max.Z * 0.7f), FLinearColor(0.8f, 0.85f, 1.f), 4000.f, 2500.f, 2);
		}
		else
		{
			const FVector N = To3(N2);
			const FVector U = FVector::CrossProduct(Up, N).GetSafeNormal();
			const float CenterZ = FMath::Max(GZ, (float)S.Location.Z) + 350.f + Size * 0.5f;
			for (int32 K = -1; K <= 1; K += 2)
			{
				Kit->AddCylinder(IApexProceduralKit::Dark, To3(C, (GZ + CenterZ) * 0.5f) + U * (K * Size * 0.35f), Up, 30.f, CenterZ - GZ + 100.f, false);
			}
			const int32 Col = Stream.RandRange(0, 2);
			Kit->AddGlyph(To3(C, CenterZ), N, Size, Stream.RandRange(0, 7), Col, true);
			Light(To3(C + N2 * 300.f, CenterZ), ApexCity::SignColor(Col == 0 ? 0 : (Col == 1 ? 1 : 3)), 3000.f, 2000.f, 2);
		}
		AddObb(O);
		++Result.Props;
	}
}

// =================================================================================================== near, mid, far, backdrop

void FApexCityGenerator::BuildNearBand()
{
	const ApexCity::FStyleProfile& SP = ApexCity::GetStyleProfile(bHarborStyle);
	TArray<TArray<FPick>> RingPicks;
	RingPicks.SetNum(SP.Rings.Num());
	bool bAnyImported = false;
	for (int32 K = 0; K < SP.Rings.Num(); ++K)
	{
		ResolveNames(SP.Rings[K].Buildings, RingPicks[K]);
		bAnyImported |= RingPicks[K].Num() > 0;
	}
	const int32 Target = FMath::Max(1, FMath::RoundToInt((bAnyImported ? SP.NearBuildings : SP.FallbackNearBuildings) * DensityScale));
	const float MaxD = SP.NearMaxM * 100.f;

	// Candidates on a jittered 30 m grid, processed near-to-far with noise so the road-side rings fill first.
	struct FCand
	{
		FVector2D P;
		float Key;
	};
	TArray<FCand> Cands;
	const float Step = 3000.f;
	for (float Y = (float)Terrain.Min.Y + 2000.f; Y < (float)Terrain.Max.Y - 2000.f; Y += Step)
	{
		for (float X = (float)Terrain.Min.X + 2000.f; X < (float)Terrain.Max.X - 2000.f; X += Step)
		{
			const FVector2D P(X + Stream.FRandRange(-1200.f, 1200.f), Y + Stream.FRandRange(-1200.f, 1200.f));
			int32 SeedIdx = INDEX_NONE;
			const float D = FieldDist(P, &SeedIdx);
			if (D < 2500.f || D > MaxD || SeedIdx == INDEX_NONE)
			{
				continue;
			}
			if (!bHarborStyle && ZoneAt(Seeds[SeedIdx].Road, Seeds[SeedIdx].Sample) != ApexCity::EZone::Strip)
			{
				continue;   // canyon: only a small town around the strip
			}
			Cands.Add({ P, D + Stream.FRandRange(0.f, 25000.f) });
		}
	}
	Cands.Sort([](const FCand& A, const FCand& B) { return A.Key < B.Key; });

	int32 Placed = 0;
	for (const FCand& Cd : Cands)
	{
		if (Placed >= Target)
		{
			break;
		}
		const FVector2D C = Cd.P;
		int32 SeedIdx = INDEX_NONE;
		const float D = FieldDist(C, &SeedIdx);
		if (SeedIdx == INDEX_NONE || Query->InWater(C, 1500.f) || (bHasLandmark && Len2(C - To2(LandmarkPos)) < LandmarkRadius + 4000.f))
		{
			continue;
		}
		const FSeed& Sd = Seeds[SeedIdx];
		int32 Ring = INDEX_NONE;
		for (int32 K = 0; K < SP.Rings.Num(); ++K)
		{
			if (D >= SP.Rings[K].MinM * 100.f && D < SP.Rings[K].MaxM * 100.f)
			{
				Ring = K;
			}
		}
		if (Ring == INDEX_NONE)
		{
			continue;
		}
		const ApexCity::FRingProfile& Rp = SP.Rings[Ring];
		const FPick* Pk = PickFrom(RingPicks[Ring], Stream);
		const float S = Stream.FRandRange(0.92f, 1.08f);
		const float SZ = Stream.FRandRange(0.95f, 1.08f);
		// The first rows beside the track (where no frontage stands: bends, viaduct ends) are often assembled from the
		// facade kit's modules, so the walls seen from the road carry real windows, shops and signs.
		const bool bModular = bHarborStyle && Ring == 0 && D < 6000.f && Stream.FRand() < 0.4f;
		const int32 MBays = Stream.RandRange(4, 7);
		const int32 MDepth = Stream.RandRange(3, 5);
		const float W = bModular ? MBays * 400.f : (Pk ? (float)(Pk->Box.Max.X - Pk->Box.Min.X) * S : Stream.FRandRange(Rp.FallbackSizeM.X, Rp.FallbackSizeM.Y) * 100.f);
		const float Dp = bModular ? MDepth * 400.f : (Pk ? (float)(Pk->Box.Max.Y - Pk->Box.Min.Y) * S : Stream.FRandRange(Rp.FallbackSizeM.X, Rp.FallbackSizeM.Y) * 100.f);
		const float H = Pk ? (float)Pk->Box.Max.Z * SZ : Stream.FRandRange(Rp.FallbackHeightM.X, Rp.FallbackHeightM.Y) * 100.f;

		// Yaw: front (+Y) toward the nearest road, snapped to the road's 90-degree grid, +-3 degrees.
		const FVector2D ToRoad = (Sd.P - C).GetSafeNormal();
		const float Base = ApexWorldMath::YawForLocalX(Sd.Fwd);
		const float Want = ApexWorldMath::YawForLocalY(ToRoad);
		const float Snap = FMath::RoundToFloat(FMath::FindDeltaAngleDegrees(Base, Want) / 90.f) * 90.f;
		const float Yaw = Base + Snap + Stream.FRandRange(-3.f, 3.f);
		const FVector2D AX = YawDir(Yaw);
		FObb O;
		O.C = C;
		O.AX = AX;
		O.Half = FVector2D(W * 0.5f, Dp * 0.5f);
		const float HalfDiag = 0.5f * FMath::Sqrt(W * W + Dp * Dp);
		if (!Terrain.IsInside(C) || !ObbFree(O, D < 12000.f ? 600.f : 800.f))
		{
			continue;
		}
		if (D < HalfDiag + 6000.f && !Query->FootprintClear(C, AX, W * 0.5f, Dp * 0.5f, 1500.f))
		{
			continue;
		}
		bool bDry = true;
		float GZ = Query->GroundHeight(C);
		for (int32 I = -1; I <= 1; I += 2)
		{
			for (int32 J = -1; J <= 1; J += 2)
			{
				const FVector2D Corner = C + AX * (W * 0.5f * I) + Rot90(AX) * (Dp * 0.5f * J);
				bDry &= !Query->InWater(Corner, 600.f);
				GZ = FMath::Min(GZ, Query->GroundHeight(Corner));
				if (D < 8000.f)
				{
					for (float Zo = 0.f; Zo <= 3000.f; Zo += 1000.f)
					{
						bDry &= AirClear(To3(Corner, Sd.Z + Zo), 200.f);
					}
				}
			}
		}
		if (!bDry || !PriorClaimFree(O))
		{
			continue;
		}
		GZ -= 100.f;
		const ApexCity::EZone Zone = ZoneAt(Sd.Road, Sd.Sample);
		const float LitBonus = ApexCity::GetZoneProfile(Zone).LitBonus;
		if (bModular)
		{
			// Local +Y (the front) is the face nearest the road (the yaw snap above); front-left corner from the centre.
			const int32 Floors = Zone == ApexCity::EZone::Downtown ? Stream.RandRange(6, 11) : (Zone == ApexCity::EZone::Docks ? Stream.RandRange(2, 5) : Stream.RandRange(4, 8));
			if (PlaceModularBuilding(C + Rot90(AX) * (Dp * 0.5f) - AX * (W * 0.5f), AX, GZ + 85.f, MBays, MDepth, Floors, Zone))
			{
				AddObb(O);
				++Result.Buildings;
				++Placed;
				continue;
			}
		}
		if (Pk)
		{
			float CD[ApexWorldCD::Num];
			BuildingCD(CD, LitBonus);
			const FTransform X = PlaceCentered(*Pk, C, Yaw, GZ, FVector(S, S, SZ));
			AddPiece(*Pk, X, FStyle{ D < 12000.f ? EApexWorldLayer::Near : EApexWorldLayer::Mid, D < 6000.f, D < 40000.f, 0.f, true, 0 }, CD);
			PlaceRoofDressing(*Pk, X, ToRoad, D);
			ApexCity::FFacadeRoof Fr;
			if (D < 9000.f && ApexCity::GetFacadeRoof(Pk->Name, Fr))
			{
				FacadeEnds.Add({ C, AX, -Rot90(AX), O.Half, GZ + 100.f, Fr.RoofZ * SZ });
			}
		}
		else
		{
			Kit->AddBuilding(C, ApexWorldMath::YawForLocalX(AX), W, Dp, H, D < 6000.f, ToRoad, false);
		}
		// Neon on the face that looks at the road for the first rows.
		if (D < 30000.f)
		{
			const float LY = FMath::Abs(Dot2(Rot90(AX), ToRoad));
			const bool bYFace = LY >= FMath::Abs(Dot2(AX, ToRoad));
			const FVector2D FaceN = bYFace ? Rot90(AX) * FMath::Sign(Dot2(Rot90(AX), ToRoad)) : AX * FMath::Sign(Dot2(AX, ToRoad));
			const float FaceW = bYFace ? W : Dp;
			const float HalfN = bYFace ? Dp * 0.5f : W * 0.5f;
			PlaceBuildingSigns(C + FaceN * HalfN, FaceN, Rot90(FaceN), FaceW, GZ, H, D < 12000.f ? 2 : 1);
		}
		AddObb(O);
		++Result.Buildings;
		++Placed;
	}
}

void FApexCityGenerator::BuildQuays()
{
	// The bay's shoreline was a ruler line with a tube on it. A working quay: lamps on the edge, finger jetties, barges and tugs
	// alongside, all of it standing in its own light (Game/SourceArt/HarborQuay).
	const FPick* Run = Named(TEXT("SM_City_QuayRun_40"));
	const FPick* Jetty = Named(TEXT("SM_City_Jetty_36"));
	const FPick* Barge = Named(TEXT("SM_City_Barge"));
	const FPick* Tug = Named(TEXT("SM_City_Tug"));
	if (!Run)
	{
		return;
	}
	const FStyle Edge{ EApexWorldLayer::Near, false, false, 0.f, false, 0 };
	const float WaterZ = Query->GetWaterZ();
	FRandomStream Look(0x0BAE);   // own stream: the layout stays put
	int32 Runs = 0, Boats = 0, Jetties = 0;
	for (const FBox2D& W : LayoutPtr->WaterRects)
	{
		const FVector2D Cn[4] = { W.Min, FVector2D(W.Max.X, W.Min.Y), W.Max, FVector2D(W.Min.X, W.Max.Y) };
		for (int32 E = 0; E < 4; ++E)
		{
			const FVector2D A = Cn[E], B = Cn[(E + 1) % 4];
			const FVector2D Along = (B - A).GetSafeNormal();
			const FVector2D In = Rot90(Along);   // counter-clockwise corners: the water is on the left
			const float Len = Len2(B - A);
			float Busy = 0.f;                    // berth taken up to here
			for (float D = 2000.f; D < Len - 2000.f; D += 4000.f)
			{
				const FVector2D P = A + Along * D;
				const FVector2D Land = P - In * 400.f;
				if (Query->InWater(Land, 0.f) || !Query->InWater(P + In * 600.f, 0.f) || Query->RoadClearance(P, 6000.f) < 2600.f)
				{
					continue;
				}
				const float G = LayoutPtr->GroundZ + 40.f;   // coping of the scenery's quay wall
				if (!Terrain.IsInside(Land) || Query->GroundHeight(P - In * 1500.f) > G + 150.f)
				{
					continue;
				}
				// Local +Y looks out over the water, pivot on the coping.
				const float Yaw = ApexWorldMath::YawForLocalY(In);
				float CD[ApexWorldCD::Num] = { 1.f, 1.f, 1.f, Look.FRandRange(0.8f, 1.2f), 0.f, Look.FRand(), 0.3f, 0.f };
				AddPiece(*Run, FTransform(FRotator(0.f, Yaw, 0.f), To3(P, G)), Edge, CD);
				++Runs;
				const float Roll = Look.FRand();
				if (D < Busy || Query->RoadClearance(P + In * 2000.f, 6000.f) < 4500.f || PortBerths.ContainsByPredicate([&](const FBox2D& Bx) { return Bx.IsInside(P); }))
				{
					continue;
				}
				if (Roll < 0.24f && Jetty)
				{
					AddPiece(*Jetty, FTransform(FRotator(0.f, Yaw, 0.f), To3(P, G - 40.f)), Edge, CD);
					Busy = D + 4000.f;
					++Jetties;
				}
				else if (Roll < 0.52f && Barge && Tug)
				{
					const bool bTug = Look.FRand() < 0.45f;
					const FPick& Boat = bTug ? *Tug : *Barge;
					const float Off = (float)Boat.Box.Max.Y + 160.f + Look.FRandRange(0.f, 120.f);
					const float Turn = Look.FRand() < 0.5f ? 180.f : 0.f;
					AddPiece(Boat, FTransform(FRotator(0.f, Yaw + Turn + Look.FRandRange(-1.5f, 1.5f), 0.f), To3(P + In * Off + Along * Look.FRandRange(-600.f, 600.f), WaterZ)), Edge, CD);
					Busy = D + (bTug ? 4000.f : 8000.f);
					++Boats;
				}
			}
		}
	}
	UE_LOG(LogApex, Log, TEXT("ApexCity: quays %d runs, %d jetties, %d boats"), Runs, Jetties, Boats);
}

void FApexCityGenerator::BuildPort()
{
	// Everything here carries the light of its own lamps in its vertices (Game/SourceArt/HarborQuay/build_port.py): a port of some
	// two hundred sodium lamps without one light in the scene.
	PortBerths.Reset();
	const FPick* Crane[2] = { Named(TEXT("SM_City_STSCrane")), Named(TEXT("SM_City_STSCrane_B")) };
	const FPick* Stacks[3] = { Named(TEXT("SM_City_StackC")), Named(TEXT("SM_City_StackA")), Named(TEXT("SM_City_StackB")) };
	const FPick* Slab = Named(TEXT("SM_City_PortSlab_40"));
	const FPick* Mast = Named(TEXT("SM_City_YardMast"));
	const FPick* Rtg = Named(TEXT("SM_City_RTG"));
	const FPick* Truck = Named(TEXT("SM_City_YardTruck"));
	const FPick* Ship = Named(TEXT("SM_City_PortShip"));
	const TArray<FApexTrackFeature>& Features = TrackPtr->GetFeatures();
	const FApexTrackFeature* Jump = Features.FindByPredicate([](const FApexTrackFeature& F) { return F.Type == EApexTrackFeatureType::BigJump && F.Road == 0; });
	if (!Crane[0] || !Crane[1] || !Stacks[0] || !Stacks[1] || !Stacks[2] || !Slab || !Jump)
	{
		return;
	}
	const FVector2D Lip = To2(TrackPtr->GetRoadTransform(0, Jump->Distance).GetLocation());
	const float WaterZ = Query->GetWaterZ();
	const FStyle Big{ EApexWorldLayer::Near, false, false, 0.f, false, 0 };
	const FStyle Yard{ EApexWorldLayer::Near, false, false, 110000.f, false, 0 };
	const FStyle Small{ EApexWorldLayer::Near, false, false, 45000.f, false, 0 };
	FRandomStream Look(0x0907);
	auto Put = [&](const FPick* P, const FVector2D& At, float Z, float Yaw, const FStyle& St, float Fill, const FLinearColor& Tint)
	{
		if (P)
		{
			const float CD[ApexWorldCD::Num] = { Tint.R, Tint.G, Tint.B, Fill, 1.f, 0.f, 0.3f, 0.f };   // variant 1 = yard light
			AddPiece(*P, FTransform(FRotator(0.f, Yaw, 0.f), To3(At, Z)), St, CD);
		}
	};
	const FLinearColor Sodium(1.f, 0.72f, 0.42f);
	constexpr float Cell = 4000.f;
	int32 Cells = 0, Cranes = 0, Ships = 0;
	for (const FBox2D& W : LayoutPtr->WaterRects)
	{
		// The far (south) shore of the jump: water to the north of it.
		const float Shore = W.Max.Y;
		const FVector2D In(0.f, -1.f);
		const float YawIn = ApexWorldMath::YawForLocalY(In);
		TArray<float> Free;   // centres of the yard cells along the quay
		for (float X = W.Min.X + 0.5f * Cell; X < W.Max.X; X += Cell)
		{
			const float FromJump = FMath::Abs(X - (float)Lip.X);
			if (FromJump < 8500.f || FromJump > 56000.f)
			{
				continue;
			}
			const FVector2D C(X, Shore + 200.f + Cell * 0.5f);
			FObb O;
			O.C = C;
			O.AX = FVector2D(1.f, 0.f);
			O.Half = FVector2D(Cell * 0.5f - 10.f, Cell * 0.5f - 10.f);
			if (Query->RoadClearance(C, 9000.f) < 3600.f || Query->InWater(C, Cell * 0.5f) || !Query->InWater(FVector2D(X, Shore - 3000.f), 0.f)
				|| !Terrain.IsInside(C) || !PriorClaimFree(O) || !ObbFree(O, 0.f) || !AirClear(To3(C, 1500.f), 2500.f))
			{
				continue;
			}
			AddObb(O);
			Free.Add(X);
			++Cells;
			const float G = Query->GroundHeight(C) + 4.f;
			Put(Slab, C, G, 0.f, Yard, 5.2f, Sodium);
			if (Truck)
			{
				const float Dir = Look.FRand() < 0.5f ? 0.f : 180.f;
				Put(Truck, C + FVector2D(Look.FRandRange(-1200.f, 1200.f), Dir > 0.f ? 420.f : 900.f), G + 6.f, Dir, Small, 3.2f, Sodium);
			}
			// Second row: stacks under a yard gantry.
			const FVector2D C2(X, Shore + 200.f + Cell * 1.5f);
			O.C = C2;
			if (Query->RoadClearance(C2, 9000.f) > 3600.f && !Query->InWater(C2, Cell * 0.5f) && PriorClaimFree(O) && ObbFree(O, 0.f) && AirClear(To3(C2, 1500.f), 2500.f))
			{
				AddObb(O);
				const float G2 = Query->GroundHeight(C2) + 4.f;
				Put(Slab, C2, G2, 0.f, Yard, 3.8f, Sodium);
				Put(Stacks[0], C2 + FVector2D(0.f, -900.f), G2, 0.f, Yard, 5.0f, Sodium);
				Put(Stacks[Look.RandRange(0, 2)], C2 + FVector2D(Look.FRandRange(-300.f, 300.f), 900.f), G2, Look.FRand() < 0.5f ? 180.f : 0.f, Yard, 4.6f, Sodium);
				if (Free.Num() % 2 == 1)
				{
					Put(Rtg, C2 + FVector2D(Look.FRandRange(-1100.f, 1100.f), -900.f), G2 + 5.f, 0.f, Yard, 2.2f, Sodium);
				}
				if (Free.Num() % 2 == 0)
				{
					Put(Mast, C2 + FVector2D(Cell * 0.5f, -Cell * 0.5f), G2, 0.f, Big, 1.5f, Sodium);
				}
			}
		}
		// Berths of three cells: two cranes and a ship.
		for (int32 i = 0; i + 2 < Free.Num(); i += 3)
		{
			if (Free[i + 2] - Free[i] > 2.5f * Cell)
			{
				i -= 2;   // a gap in the quay: try from the next cell
				continue;
			}
			const float Mid = Free[i + 1];
			const float G = Query->GroundHeight(FVector2D(Mid, Shore + 1500.f)) + 4.f;
			const FVector2D Dock(Mid, Shore - 1050.f);
			if (Query->RoadClearance(Dock, 9000.f) < 6000.f)
			{
				continue;
			}
			for (int32 K = 0; K < 2; ++K)
			{
				const FVector2D At(Mid + (K ? 2300.f : -2100.f) + Look.FRandRange(-250.f, 250.f), Shore + 300.f);
				Put(Crane[(Cranes / 2) & 1], At, G, YawIn, Big, 1.5f, Sodium);
				++Cranes;
			}
			PortBerths.Add(FBox2D(FVector2D(Mid - 6500.f, Shore - 3500.f), FVector2D(Mid + 6500.f, Shore + 500.f)));
			Put(Ship, Dock, WaterZ, Look.FRand() < 0.5f ? 0.f : 180.f, Big, 1.9f, Sodium);
			++Ships;
		}
	}
	UE_LOG(LogApex, Log, TEXT("ApexCity: port %d cells, %d cranes, %d ships"), Cells, Cranes, Ships);
}

void FApexCityGenerator::BuildStackYards()
{
	const FPick* Stacks[3] = { Named(TEXT("SM_City_StackC")), Named(TEXT("SM_City_StackA")), Named(TEXT("SM_City_StackB")) };
	const FPick* Mast = Named(TEXT("SM_City_YardMast"));
	const FPick* Truck = Named(TEXT("SM_City_YardTruck"));
	if (!Stacks[0] || !Stacks[1] || !Stacks[2])
	{
		return;
	}
	const FStyle Yard{ EApexWorldLayer::Near, false, false, 80000.f, false, 0 };
	const FStyle Small{ EApexWorldLayer::Near, false, false, 40000.f, false, 0 };
	const float CD[ApexWorldCD::Num] = { 1.f, 0.72f, 0.42f, 1.9f, 1.f, 0.f, 0.3f, 0.f };
	FRandomStream Look(0x57AC);
	int32 Yards = 0;
	for (float Y = (float)Terrain.Min.Y + 4000.f; Y < Terrain.Max.Y - 4000.f && Yards < 26; Y += 6400.f)
	{
		for (float X = (float)Terrain.Min.X + 4000.f; X < Terrain.Max.X - 4000.f && Yards < 26; X += 6400.f)
		{
			const FVector2D C(X + Look.FRandRange(-1600.f, 1600.f), Y + Look.FRandRange(-1600.f, 1600.f));
			if (!Query->InWater(C, 14000.f) || Query->InWater(C, 2600.f) || Query->IsOccupied(C) || Look.FRand() > 0.7f || Query->RoadClearance(C, 6000.f) < 2900.f)
			{
				continue;
			}
			FObb O;
			O.C = C;
			O.AX = YawDir(Look.RandRange(0, 1) * 90.f);
			O.Half = FVector2D(1950.f, 1500.f);
			const float G = Query->GroundHeight(C);
			if (!PriorClaimFree(O) || !ObbFree(O, 200.f) || !AirClear(To3(C, G + 700.f), 2400.f))
			{
				continue;
			}
			AddObb(O);
			const FVector2D AY = Rot90(O.AX);
			const float Yaw = FMath::RadiansToDegrees(FMath::Atan2((float)O.AX.Y, (float)O.AX.X));
			for (int32 K = -1; K <= 1; K += 2)
			{
				AddPiece(*Stacks[Look.RandRange(0, 2)], FTransform(FRotator(0.f, Yaw + (Look.FRand() < 0.5f ? 180.f : 0.f), 0.f), To3(C + AY * (K * 850.f) + O.AX * Look.FRandRange(-300.f, 300.f), G)), Yard, CD);
			}
			if (Truck && Look.FRand() < 0.6f)
			{
				AddPiece(*Truck, FTransform(FRotator(0.f, Yaw, 0.f), To3(C + O.AX * Look.FRandRange(-700.f, 700.f), G)), Small, CD);
			}
			if (Mast && Yards % 2 == 0)
			{
				AddPiece(*Mast, FTransform(FRotator(0.f, Yaw, 0.f), To3(C + O.AX * 2050.f, G)), Yard, CD);
			}
			++Yards;
		}
	}
	UE_LOG(LogApex, Log, TEXT("ApexCity: harbor stack yards %d"), Yards);
}

void FApexCityGenerator::PlacePavementLife(const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float A1, ApexCity::EZone Zone, int32 TreesFrom, int32 TreesTo)
{
	// Half length along the kerb, distance of the pivot from the kerb, row: 0 against the shops (behind the trees), 1 in the middle of
	// the pavement, 2 on the kerb between the lamps. Front (+Y) looks at the road.
	struct FKind { const TCHAR* Name; float Half; float Off; int32 Row; };
	static const FKind Kinds[] = {
		{ TEXT("SM_City_Pave_Vending"), 290.f, 385.f, 0 }, { TEXT("SM_City_Pave_Grocer"), 260.f, 375.f, 0 }, { TEXT("SM_City_Pave_Cart"), 260.f, 340.f, 0 },
		{ TEXT("SM_City_Pave_Walkers"), 270.f, 250.f, 1 }, { TEXT("SM_City_Pave_Walkers2"), 170.f, 230.f, 1 },
		{ TEXT("SM_City_Pave_Bikes"), 305.f, 125.f, 2 }, { TEXT("SM_City_Pave_Stop"), 310.f, 150.f, 2 }, { TEXT("SM_City_Pave_Van"), 430.f, 45.f, 2 } };
	constexpr int32 Num = UE_ARRAY_COUNT(Kinds);
	const FPick* Picks[Num];
	for (int32 i = 0; i < Num; ++i)
	{
		Picks[i] = Named(Kinds[i].Name);
		if (!Picks[i])
		{
			return;
		}
	}
	const FStyle St{ EApexWorldLayer::Street, false, false, 22000.f, false, 0 };
	const float LightEvery = ApexCity::GetStyleProfile(bHarborStyle).StreetLightEveryM * 100.f;
	const bool bQuiet = Zone == ApexCity::EZone::Docks;
	FRandomStream Look(int32(A0 * 1.9f + Arc.Num() * 77 + Pts[0].P.Y));   // own stream: the rest of the street stays as it was
	const int32 NumBefore = RunReserved.Num();
	TArray<FVector2D> Taken;
	auto Free = [&](const FKind& Kd, float Mid)
	{
		const float H = Kd.Half + 30.f;
		for (int32 i = 0; i < NumBefore; ++i)
		{
			const bool bTree = i >= TreesFrom && i < TreesTo;
			if (!(bTree && Kd.Row == 0) && Mid + H > RunReserved[i].X && Mid - H < RunReserved[i].Y)
			{
				return false;
			}
		}
		return true;
	};
	auto Put = [&](int32 K, float Mid)
	{
		const FRunPt P = RunAt(Pts, Arc, Mid);
		const float CD[ApexWorldCD::Num] = { 1.f, 0.80f, 0.58f, Look.FRandRange(0.45f, 0.70f), 0.f, 0.f, 0.3f, 0.f };
		AddPiece(*Picks[K], FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(-P.N), 0.f), To3(P.P + P.N * Kinds[K].Off, P.Z + SidewalkTop)), St, CD);
		Taken.Add(FVector2D(Mid - Kinds[K].Half, Mid + Kinds[K].Half));
		++Result.Props;
		++StatPave;
	};
	// Along the shops and among them.
	int32 Last = -1;
	for (float A = A0 + Look.FRandRange(250.f, 600.f); A < A1 - 350.f;)
	{
		bool bPlaced = false;
		for (int32 Try = 0; Try < 6 && !bPlaced; ++Try)
		{
			const int32 K = Look.RandRange(0, 4);
			const FKind& Kd = Kinds[K];
			if (K == Last || (bQuiet && Kd.Row == 0 && K != 0) || A + 2.f * Kd.Half > A1 || !Free(Kd, A + Kd.Half))
			{
				continue;
			}
			Put(K, A + Kd.Half);
			Last = K;
			A += 2.f * Kd.Half + Look.FRandRange(60.f, 280.f) * (bQuiet ? 5.f : 1.f);
			bPlaced = true;
		}
		A += bPlaced ? 0.f : 120.f;
	}
	// On the kerb, clear of lamps and trees.
	for (float A = A0 + Look.FRandRange(400.f, 1200.f); A < A1 - 400.f; A += 150.f)
	{
		const int32 K = Look.RandRange(5, Num - 1);
		const FKind& Kd = Kinds[K];
		const float Mid = A + Kd.Half;
		const float FromLamp = FMath::Fmod(Mid - A0 - 600.f + LightEvery * 10.f, LightEvery);
		const bool bLamp = PkStreetLight.Num() > 0 && (FromLamp < Kd.Half + 40.f || FromLamp > LightEvery - Kd.Half - 40.f);
		if (A + 2.f * Kd.Half < A1 && !bLamp && Free(Kd, Mid))
		{
			Put(K, Mid);
			A += 2.f * Kd.Half + Look.FRandRange(500.f, 1300.f);
		}
	}
	RunReserved.Append(Taken);
}

void FApexCityGenerator::BuildFarBand()
{
	const ApexCity::FStyleProfile& SP = ApexCity::GetStyleProfile(bHarborStyle);
	const bool bImported = PkFarTowers.Num() > 0;
	const int32 Target = FMath::RoundToInt((bImported ? SP.FarTowers : SP.FallbackFarBuildings) * DensityScale);
	if (Target <= 0)
	{
		return;
	}
	const FStyle Far{ EApexWorldLayer::Far, false, false, 0.f, false, 2 };
	const float R0 = SP.FarRingM.X * 100.f;
	const float R1 = SP.FarRingM.Y * 100.f;
	int32 Placed = 0;
	for (int32 Attempt = 0; Attempt < Target * 6 && Placed < Target; ++Attempt)
	{
		const float Ang = Stream.FRandRange(0.f, 2.f * UE_PI);
		const float Rad = FMath::Sqrt(Stream.FRandRange(R0 * R0, R1 * R1));
		const FVector2D P = TerrainMid + FVector2D(FMath::Cos(Ang), FMath::Sin(Ang)) * Rad;
		const bool bInside = Terrain.IsInside(P);
		if (bInside && (FieldDist(P) < 15000.f || Query->InWater(P, 2500.f)))
		{
			continue;
		}
		if (bHasLandmark && Len2(P - To2(LandmarkPos)) < LandmarkRadius + 20000.f)
		{
			continue;
		}
		const FPick* Pk = PickFrom(PkFarTowers, Stream);
		const float S = Stream.FRandRange(0.9f, 1.25f);
		const float SZ = Stream.FRandRange(0.75f, 1.35f);
		const float W = Pk ? (float)(Pk->Box.Max.X - Pk->Box.Min.X) * S : Stream.FRandRange(3000.f, 9000.f);
		const float Dp = Pk ? (float)(Pk->Box.Max.Y - Pk->Box.Min.Y) * S : Stream.FRandRange(3000.f, 9000.f);
		const float Yaw = Stream.FRandRange(0.f, 90.f);
		FObb O;
		O.C = P;
		O.AX = YawDir(Yaw);
		O.Half = FVector2D(W * 0.5f, Dp * 0.5f);
		if (!ObbFree(O, 1500.f) || !Query->TryOccupy(P, FMath::Min(W, Dp) * 0.5f))
		{
			continue;
		}
		const float Z = bInside ? Query->GroundHeight(P) - 200.f : LayoutPtr->GroundZ - 300.f;
		if (Pk)
		{
			float CD[ApexWorldCD::Num];
			BuildingCD(CD, 0.05f);
			AddPiece(*Pk, PlaceCentered(*Pk, P, Yaw, Z, FVector(S, S, SZ)), Far, CD);
		}
		else
		{
			Kit->AddBuilding(P, Yaw, W, Dp, Stream.FRandRange(9000.f, 34000.f), false, FVector2D::ZeroVector, true);
		}
		AddObb(O);
		++Result.Buildings;
		++Placed;
	}
}

void FApexCityGenerator::BuildBackdrop()
{
	const FStyle Back{ EApexWorldLayer::Backdrop, false, false, 0.f, false, 0 };
	if (bHarborStyle)
	{
		const float Yaw = Stream.FRandRange(0.f, 360.f);
		for (int32 K = 0; K < 3; ++K)
		{
			if (PkSkyline[K].IsValid())
			{
				AddPiece(PkSkyline[K], FTransform(FRotator(0.f, Yaw + K * 47.f, 0.f), To3(TerrainMid, LayoutPtr->GroundZ)), Back);
				Result.bSkyline = true;
			}
		}
		if (!Result.bSkyline)
		{
			// Fallback: a ring of procedural silhouettes past the far band.
			const int32 Num = FMath::RoundToInt(120 * DensityScale);
			for (int32 K = 0; K < Num; ++K)
			{
				const float Ang = Stream.FRandRange(0.f, 2.f * UE_PI);
				const FVector2D P = TerrainMid + FVector2D(FMath::Cos(Ang), FMath::Sin(Ang)) * Stream.FRandRange(280000.f, 360000.f);
				Kit->AddBuilding(P, Stream.FRandRange(0.f, 90.f), Stream.FRandRange(4000.f, 10000.f), Stream.FRandRange(4000.f, 10000.f),
					Stream.FRandRange(12000.f, 40000.f), false, FVector2D::ZeroVector, true);
			}
		}
		return;
	}
	if (!PkMountainCard.IsValid() || (Reg && Reg->HasGroup(FName(TEXT("environment_canyon_mesas")))))
	{
		return;   // BuildCanyon's far mesas carry the horizon
	}
	// CONTRACT-REQUEST: the canyon sunset MI for the mountain card has no fixed name in the plan; try the likely
	// slot names and fall back to the card's own slot material.
	UMaterialInterface* Sunset = nullptr;
	for (const TCHAR* Slot : { TEXT("M_Mountains_Sunset"), TEXT("M_MountainCard_Sunset"), TEXT("M_Mountains_Canyon") })
	{
		if (!Sunset && Reg)
		{
			Sunset = Reg->GetSlotMaterial(FName(Slot), PkMountainCard.Group);
		}
	}
	const float Phase = Stream.FRandRange(0.f, 60.f);
	for (int32 K = 0; K < 6; ++K)
	{
		const float AngDeg = Phase + K * 60.f + Stream.FRandRange(-6.f, 6.f);
		const FVector2D P = TerrainMid + YawDir(AngDeg) * 700000.f;
		const FTransform X(FRotator(0.f, ApexWorldMath::YawForLocalY(TerrainMid - P), 0.f), To3(P, LayoutPtr->GroundZ - 2000.f),
			FVector(1.3f, 1.f, Stream.FRandRange(0.85f, 1.15f)));
		AddPiece(PkMountainCard, X, Back, nullptr, Sunset);
	}
	Result.bSkyline = true;
}
