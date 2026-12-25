// NEON APEX — world pass city generator (docs/world-pass-plan.md §4, Agent B).
//
// Runs inside AApexScenery::BuildForTrack after the set pieces. Everything goes through FApexWorldContext:
// meshes come from the asset registry (every lookup may be null), placement asks IApexWorldQuery, instances go to
// IApexInstanceSink, and IApexProceduralKit supplies today's procedural look as the per-piece fallback.
//
// The build is a pipeline of stages (Sample -> Filter -> Select -> Spawn), driven by the profile tables in
// ApexCityProfiles.cpp:
//   landmark (Rift Spire / Solar Spire)  ->  overpasses, skyway, Bayline Bridge (harbor)  ->  cranes
//   ->  frontage band 0..40 m (sidewalks, shopfronts, back buildings, cross streets, closures, props, signs)
//   ->  overhead cables  ->  street lights on the rest of the lap  ->  roadside boards  ->  container yards
//   ->  near and mid band 25..1200 m (oriented-box Poisson packing, rooftops, roof signs, beacons)
//   ->  far band 1.2..2.5 km  ->  backdrop rings / mountain cards  ->  canyon profile (pylons, gantries,
//       solar fields, wind turbines).
// Ground claims: each stage checks IsOccupied against earlier stages and other modules, packs its own pieces with
// oriented boxes, then claims what it placed with TryOccupy, so later stages and modules keep off it.
#pragma once

#include "CoreMinimal.h"

#include "ApexWorldTypes.h"
#include "ApexAssetRegistry.h"
#include "UObject/StrongObjectPtr.h"

class UStaticMesh;
class UMaterialInterface;
struct FApexTrackSample;

struct FApexCityStats
{
	int32 Instances = 0;
	int32 Buildings = 0;
	int32 Props = 0;
	bool bReplacesFill = false;
	bool bStreetLights = false;
	bool bSkyline = false;
};

/** Profile tables (ApexCityProfiles.cpp). Plain data: names are registry asset names, distances in metres. */
namespace ApexCity
{
	enum class EZone : uint8 { Downtown, Docks, Market, OldTown, Strip, Solar, Wild, Num };

	struct FNameWeight
	{
		const TCHAR* Name = nullptr;
		float Weight = 1.f;
	};

	struct FZoneProfile
	{
		const TCHAR* Label = TEXT("");
		float FacadeShare = 0.3f;               // frontage blocks built as one facade building instead of shopfronts
		TArray<FNameWeight> Facades;            // facade buildings at the front line
		TArray<FNameWeight> Backs;              // buildings set back behind the shopfront row
		TArray<FNameWeight> Props;              // small sidewalk props
		float PropsPer10m = 1.f;                // mean count per 10 m of sidewalk (0..2)
		FVector2D SignEveryM = FVector2D(12.f, 25.f);
		float PalmEveryM = 0.f;                 // 0 = no palms
		float LitBonus = 0.f;                   // added to LitFraction on buildings in this zone
		bool bCables = false;                   // overhead cables + lanterns across the road
		bool bHoloPillars = true;
		bool bBackBuildings = true;
		FVector2D SetbackM = FVector2D(3.f, 12.f);
		FVector2D FallbackBackHeightM = FVector2D(18.f, 60.f);
		FVector2D FallbackFrontHeightM = FVector2D(10.f, 24.f);
		int32 SignsPerBack = 2;                 // glyph / strip signs on each back building's road face
		// street kit (environment_street): all optional, names that are not imported drop out
		TArray<FNameWeight> Trees;              // street trees, each in a tree pit near the curb
		float TreeEveryM = 0.f;                 // 0 = no trees
		TArray<FNameWeight> Planters;           // hedge / flower planters along the curb
		float PlanterEveryM = 0.f;
		TArray<FNameWeight> Stalls;             // food stalls, kiosks, bus shelters against the shop row
		float StallEveryM = 0.f;
		TArray<FNameWeight> Bikes;              // motorbikes parked nose to the shops in short rows near the curb
		float BikeRowEveryM = 0.f;
		TArray<FNameWeight> Clusters;           // pre-assembled 10 m corner clusters next to cross streets
		bool bUtilityPoles = false;             // timber poles + cable spans along one sidewalk
		bool bLanterns = false;                 // lantern strings across the cross streets
		float ScreenChance = 0.f;               // chance of an LED screen on a facade building's road face
	};

	/** Roof data of an assembled facade building (environment_facades *_placement.json). Local frame: front-left
	 *  footprint corner, footprint X 0..W, Y 0..-D, roof slab at RoofZ. */
	struct FFacadeRoof
	{
		FVector2D Size = FVector2D::ZeroVector;
		float RoofZ = 0.f;
		TArray<FVector> Avoid;                  // stair hut and roof vents: local X, Y and keep-out radius (cm)
		bool bChamferRight = false;             // the corner chamfer sits at the local +X end of the front
	};

	struct FRingProfile
	{
		float MinM = 0.f;
		float MaxM = 0.f;
		TArray<FNameWeight> Buildings;
		FVector2D FallbackSizeM = FVector2D(20.f, 40.f);
		FVector2D FallbackHeightM = FVector2D(20.f, 60.f);
	};

	struct FStyleProfile
	{
		TArray<FRingProfile> Rings;
		int32 NearBuildings = 450;              // near + mid band target (before Density)
		float NearMaxM = 1200.f;
		int32 FarTowers = 1000;
		FVector2D FarRingM = FVector2D(1200.f, 2500.f);
		int32 FallbackNearBuildings = 420;
		int32 FallbackFarBuildings = 260;
		float StreetLightEveryM = 30.f;
		float LapLightEveryM = 50.f;
		float BoardEveryM = 220.f;
	};

	const FZoneProfile& GetZoneProfile(EZone Zone);
	const FStyleProfile& GetStyleProfile(bool bHarbor);
	const TArray<FNameWeight>& GetRoofProps();
	/** 18 x 17 m merged rooftop clusters (environment_rooftops) for big flat roofs. */
	const TArray<FNameWeight>& GetRoofClusters();
	/** LED screens / tickers for building faces that look at the track (environment_signage). */
	const TArray<FNameWeight>& GetWallScreens();
	bool GetFacadeRoof(const FName& Name, FFacadeRoof& Out);
	const TArray<FNameWeight>& GetFarTowers();
	/** Buildings with flat roofs that take rooftop clutter (plus every facade building). */
	bool IsFlatRoofBuilding(const FName& Name);
	/** Neon sign palette (linear colours). */
	int32 NumSignColors();
	FLinearColor SignColor(int32 Index);
}

class NEONAPEX_API FApexCityGenerator
{
public:
	FApexCityGenerator();
	~FApexCityGenerator();

	/** Harbor: HasGroup(environment_city). Canyon: HasGroup(environment_props) or HasGroup(environment_city). */
	static bool CanBuild(const FApexWorldContext& Ctx);
	FApexCityStats Build(FApexWorldContext& Ctx);
	/** Best landmark site: scores a 100 m grid over the terrain bounds + 1 km by how much of the lap looks at it.
	 *  Returns FVector::ZeroVector when nothing qualifies (the start line itself can never qualify). Z = ground,
	 *  or water level when the site is in water. */
	static FVector ChooseLandmarkSite(const FApexWorldContext& Ctx, float FootprintRadiusCm, float MinClearanceCm);

private:
	// ------------------------------------------------------------------ data
	/** A resolved mesh: what to instance and its local footprint. */
	struct FPick
	{
		UStaticMesh* Mesh = nullptr;
		FName Name = NAME_None;
		FName Group = NAME_None;
		FBox Box = FBox(ForceInit);
		float Weight = 1.f;
		TArray<FBox> Roofs;            // flat tier tops from the UCX hulls (local), largest first
		bool IsValid() const { return Mesh != nullptr; }
	};

	/** A steam or dust emitter socket of a mesh, in mesh space. */
	struct FVfxPoint
	{
		FVector Local = FVector::ZeroVector;
		bool bDust = false;
	};

	/** Oriented 2D rectangle used to pack buildings densely (the occupancy grid is only 10 m). */
	struct FObb
	{
		FVector2D C = FVector2D::ZeroVector;
		FVector2D AX = FVector2D(1.f, 0.f);
		FVector2D Half = FVector2D::ZeroVector;
	};

	/** Road sample seen by the distance field. */
	struct FSeed
	{
		FVector2D P = FVector2D::ZeroVector;
		FVector2D Fwd = FVector2D(1.f, 0.f);
		float HalfWidth = 900.f;
		float Z = 0.f;
		int32 Road = 0;
		int32 Sample = 0;
	};

	/** A point on a frontage run's curb line. */
	struct FRunPt
	{
		FVector2D P = FVector2D::ZeroVector;   // curb line
		FVector2D N = FVector2D(0.f, 1.f);     // away from the road
		float Z = 0.f;                         // sidewalk pivot (road level of the street kit)
		float RoadZ = 0.f;
		int32 Sample = 0;
	};

	/** Cross streets of a frontage run, kept for the lantern strings hung once both corner buildings stand. */
	struct FCrossInfo
	{
		FVector2D C = FVector2D::ZeroVector;      // curb point at the street's centre line
		FVector2D N = FVector2D(0.f, 1.f);        // into the city
		FVector2D Along = FVector2D(1.f, 0.f);
		float Len = 0.f;
		ApexCity::EZone Zone = ApexCity::EZone::Downtown;
	};

	/** How an instance renders. */
	struct FStyle
	{
		EApexWorldLayer Layer = EApexWorldLayer::Near;
		bool bCollision = false;
		bool bShadow = true;
		float Cull = 0.f;
		bool bLumen = true;
		int32 ForcedLod = 0;
	};

	enum ECityMat : int32
	{
		CM_Dark, CM_Concrete, CM_ConcreteLight, CM_Asphalt, CM_Steel, CM_White, CM_Glass,
		CM_WindowWarm, CM_WindowCool,
		CM_NeonCyan, CM_NeonMagenta, CM_NeonViolet, CM_NeonAmber, CM_NeonRed, CM_NeonWhite, CM_NeonGreen,
		CM_Beacon, CM_Lamp, CM_Mirror, CM_Panel, CM_Receiver, CM_Frond, CM_Trunk, CM_BarrierRed, CM_PoliceRed, CM_PoliceBlue,
		CM_Num
	};

	// ------------------------------------------------------------------ setup (ApexCityGenerator.cpp)
	void Setup(FApexWorldContext& Ctx);
	void CreateMaterials();
	UMaterialInterface* HoldGlow(const FLinearColor& Color, float Strength, const TCHAR* WorldSlot);
	UMaterialInterface* HoldPaint(const FLinearColor& Color, float Metallic, float Roughness);
	void ResolvePieces();
	bool ResolveName(const TCHAR* Name, FPick& Out) const;
	void ResolveNames(const TArray<ApexCity::FNameWeight>& Names, TArray<FPick>& Out) const;
	void ResolvePiece(EApexPiece Piece, TArray<FPick>& Out) const;
	/** A registry mesh by exact name, resolved once and cached (nullptr when not imported). */
	const FPick* Named(const TCHAR* Name);
	void FillRoofs(FPick& P) const;
	const FPick* PickFrom(const TArray<FPick>& List, FRandomStream& R) const;
	void BuildField();
	float FieldDist(const FVector2D& XY, int32* OutSeed = nullptr) const;
	ApexCity::EZone ZoneAt(int32 Road, int32 Sample) const;
	void ComputeZones();
	float CtrlD(int32 PointIndex) const;
	bool InMainRange(float D, int32 FromPoint, int32 ToPoint) const;

	// ------------------------------------------------------------------ primitives
	void AddPiece(const FPick& P, const FTransform& X, const FStyle& St, const float* CD = nullptr, UMaterialInterface* Override0 = nullptr);
	/** Local positions of a mesh's steam/dust VFX sockets (SteamVFX*, *_SteamVFX_A, DustVFX ...), sockets closer than
	 *  1.2 m merged into one plume. Cached per mesh; empty for meshes without them. */
	const TArray<FVfxPoint>& VfxSockets(const UStaticMesh* Mesh);
	/** Adds a steam anchor (ApexWorldLife's pooled steam batch) unless one already sits within MinGapCm. True when added. */
	bool AddSteamAnchor(const FVector& P, float MinGapCm);
	void AddShape(UStaticMesh* Shape, int32 Mat, const FTransform& X, const FStyle& St, const float* CD = nullptr);
	void Box(int32 Mat, const FVector& C, const FVector& AxisX, const FVector& AxisZ, const FVector& SizeCm, const FStyle& St, const float* CD = nullptr);
	void Beam(int32 Mat, const FVector& A, const FVector& B, float Thickness, const FStyle& St);
	void Cylinder(int32 Mat, const FVector& C, const FVector& Axis, float Diameter, float Length, const FStyle& St);
	void Ball(int32 Mat, const FVector& C, float Diameter, const FStyle& St);
	void Light(const FVector& P, const FLinearColor& Color, float Intensity, float Radius, uint8 Priority);
	FTransform PlaceCentered(const FPick& P, const FVector2D& Center, float YawDeg, float BaseZ, const FVector& Scale) const;
	/** Lines a piece's local X range up with A..B (scaled to fit), local Y = 0 on that line, local +Y facing FaceY. */
	FTransform PlaceFront(const FPick& P, const FVector2D& A, const FVector2D& B, const FVector2D& FaceY, float BaseZ, float ScaleZ) const;
	void BuildingCD(float* CD, float LitBonus);
	bool ObbFree(const FObb& O, float Margin) const;
	void AddObb(const FObb& O);
	bool PriorClaimFree(const FObb& O) const;
	void Claim(const FVector2D& C, float Radius);
	void FlushClaims();
	bool AirClear(const FVector& P, float Radius) const;
	int32 NeonMatFor(int32 ColorIndex) const;
	void Catenary(int32 Mat, const FVector& A, const FVector& B, float Sag, int32 Segments, float Thickness, const FStyle& St, TArray<FVector>* OutPoints = nullptr);
	void ProceduralPalm(const FVector& Base, float Height);
	void ProceduralBlade(const FVector2D& Wall, const FVector2D& Out, const FVector2D& Along, float Z, float Height, int32 ColorIndex);
	bool InLoop(const FVector2D& P) const;

	// ------------------------------------------------------------------ stages (ApexCityGenerator.cpp)
	void BuildLandmark();
	void BuildRiftSpire(const FVector& Site);
	void BuildOverpasses();
	bool BuildOverpassAt(int32 SampleIndex);
	void BuildSkyway();
	void BuildBaylineBridge();
	void BuildFrontage();
	bool FrontageEligible(int32 Road, int32 Index, float Side) const;
	void BuildFrontRun(int32 Road, float Side, const TArray<int32>& Indices);
	FRunPt RunAt(const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A) const;
	void PlaceSidewalks(int32 Road, float Side, const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float A1);
	void PlaceShopModule(const FRunPt& P0, const FRunPt& P1, ApexCity::EZone Zone, int32 Serial);
	float PlaceFacadeBuilding(const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float MaxLen, ApexCity::EZone Zone, const FPick* Forced = nullptr);
	void PlaceFacadeSigns(const FPick& P, const FTransform& X, ApexCity::EZone Zone);
	void PlaceFacadeRoof(const FPick& P, const FTransform& X, const FVector2D& ToRoad, ApexCity::EZone Zone);
	void PlaceCorners(int32 Road, const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float A1, bool bAtStart, ApexCity::EZone Zone);
	/** Facade buildings of the frontage, kept for PlaceEndWallScreens once every neighbour stands. */
	struct FFacadeEnd
	{
		FVector2D C = FVector2D::ZeroVector;
		FVector2D Along = FVector2D(1.f, 0.f);
		FVector2D N = FVector2D(0.f, 1.f);        // into the block
		FVector2D Half = FVector2D::ZeroVector;
		float Z = 0.f;
		float Height = 0.f;
	};
	TArray<FFacadeEnd> FacadeEnds;
	void PlaceEndWallScreens();
	/** Steam anchors just outside the barrier on stretches without frontage (harbor, night). */
	void BuildShoulderSteam();
	void PlaceUtilityPoles(const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float A1);
	/** Hangs a span mesh (pivot = start attach point, far end at local +X, length from its name) from A to B. */
	void PlaceSpan(const FPick& Span, const FVector& A, const FVector& B, const FStyle& St);
	void PlaceCrossLanterns(const FCrossInfo& Cs);
	bool IsReserved(float A, float Half) const;
	bool NearLamp(const FVector2D& P, float Radius) const;
	void PlaceBackBuildings(const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float A1, ApexCity::EZone Zone);
	bool PlaceCrossStreet(const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float A1, ApexCity::EZone Zone, bool bValidateOnly);
	void PlaceStreetDressing(int32 Road, const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float A1, ApexCity::EZone Zone, float FacadeZTop);
	void PlaceBuildingSigns(const FVector2D& FaceCenter, const FVector2D& FaceN, const FVector2D& FaceAlong, float FaceWidth, float BaseZ, float Height, int32 Count);
	/** LED screens in the blank sign panels modelled into the city buildings and roof sign frames. */
	void FillSignFrame(const FPick& P, const FTransform& X);
	void PlaceRoofDressing(const FPick& P, const FTransform& X, const FVector2D& ToRoad, float RoadDist);
	void BuildExpressway();
	void BuildCables();
	/** One imported pole-and-span crossing near a main-road sample (slides up to 10 m). True = a span was hung. */
	bool BuildSpanAcross(int32 SampleIndex, int32& Count);
	/** Today's procedural cable + bulbs across the road (only when the overhead kit is not imported). */
	bool BuildProceduralSpan(int32 SampleIndex, int32& Count);
	/** A building assembled from the environment_facades modules (4 m bays, 4 m floors): detailed front and side
	 *  walls, a plain core behind them, parapet / cornice, attachments. FrontLeft = front-left footprint corner at
	 *  ground level, AX = along the front (local +X); the front faces Rot90(AX), the footprint runs to -Y. */
	bool PlaceModularBuilding(const FVector2D& FrontLeft, const FVector2D& AX, float BaseZ, int32 Bays, int32 DepthBays, int32 Floors, ApexCity::EZone Zone);
	/** Scaffolding up the front of a facade building (local frame of the building, front along +X at Y = 0). */
	void PlaceScaffold(const FTransform& BuildingX, float FrontWidth, float Height);
	/** A roadworks dig on a cross street (fence line, signs, compressor, skip) or the merged RoadWorks cluster. */
	void PlaceRoadworks(const FVector2D& Center, const FVector2D& Along, const FVector2D& N, float Z);
	void BuildLapLights();
	void BuildRoadsideBoards();
	void BuildNearBand();
	void BuildFarBand();
	void BuildBackdrop();

	// ------------------------------------------------------------------ canyon profile (ApexCityProfiles.cpp)
	/** The start straight as a desert town (outpost kit + the adobe pieces of SourceArt/CanyonTown). False when the kit is not imported. */
	bool BuildDesertTown();
	void BuildSolarSpire(const FVector& Site);
	void BuildPylons();
	void BuildPylon(const FVector& Base, const FVector2D& Along, float Height);
	void BuildPipeGantries();
	void BuildSolarFields();
	void BuildWindTurbines();

	// ------------------------------------------------------------------ state
	FApexWorldContext* WC = nullptr;
	const AApexTrack* TrackPtr = nullptr;
	const FApexTrackLayout* LayoutPtr = nullptr;
	UApexAssetRegistry* Reg = nullptr;
	IApexWorldQuery* Query = nullptr;
	IApexInstanceSink* Sink = nullptr;
	IApexProceduralKit* Kit = nullptr;
	FApexWorldAnchors* Anchors = nullptr;
	float DensityScale = 1.f;
	bool bHarborStyle = true;
	bool bNightTime = true;
	float WallT = 45.f;
	FBox2D Terrain = FBox2D(ForceInit);
	FVector2D TerrainMid = FVector2D::ZeroVector;
	FRandomStream Stream;
	FApexCityStats Result;
	FVector LandmarkPos = FVector::ZeroVector;
	float LandmarkRadius = 0.f;
	bool bHasLandmark = false;

	UStaticMesh* CubeShape = nullptr;
	UStaticMesh* CylShape = nullptr;
	UStaticMesh* SphereShape = nullptr;
	UStaticMesh* BeadShape = nullptr;       // low-poly stand-in for small lamps
	TArray<TStrongObjectPtr<UMaterialInterface>> HeldMats;
	UMaterialInterface* CableMat = nullptr;   // held by HeldMats
	UMaterialInterface* Mats[CM_Num] = {};

	// resolved pieces
	TArray<FPick> PkShopfront, PkSidewalk10, PkSidewalk5, PkCorner, PkPlaza, PkPlazaNeon, PkPalm;
	TArray<TPair<int32, FVector2D>> ShopSpots;   // variant and place of every shopfront so far
	TArray<FPick> PkStreetLight, PkTrafficLight, PkHolo, PkBlade, PkBox, PkIcon, PkScript, PkRoofSign, PkRoofProp;
	TArray<FPick> PkPolice, PkWaterBarrier, PkBillboardSmall, PkBillboardGiant;
	TArray<FPick> PkElevated25, PkJoint10, PkPillar;
	TArray<FPick> PkFarTowers, PkRoofClusters, PkScreens, PkPoles;
	FPick PkCableAlong, PkCableAcross, PkLantern20[2], PkLantern12, PkTrafficSpan, PkTreePit;
	FPick PkSpire, PkRing1, PkRing2, PkBeam, PkMountainCard;
	FPick PkSkyline[3];

	// road distance field (25 m cells, nearest road sample per cell)
	TArray<FSeed> Seeds;
	FVector2D FieldOrigin = FVector2D::ZeroVector;
	float FieldCell = 2500.f;
	int32 FieldNX = 0;
	int32 FieldNY = 0;
	TArray<float> FieldD;
	TArray<int32> FieldS;

	// zones per main-road 50 m segment
	TArray<uint8> MainZones;
	float MainSegLen = 5000.f;

	// packing + claims
	TArray<FObb> Obbs;
	TMap<FIntPoint, TArray<int32>> ObbGrid;
	TArray<FVector> PendingClaims;   // X, Y, radius
	TArray<FVector2D> LoopPoly;      // main loop outline (every ~25 m) for inside/outside tests

	// frontage bookkeeping per road sample: bit 1 = left frontage, 2 = right frontage, 4 = street light nearby
	TArray<TArray<uint8>> FrontMask;
	TArray<float> OverpassDistances;   // main-road distances of the overpass crossings
	TArray<FVector2D> RunReserved;     // arc ranges of the current frontage run kept free of sidewalk props (clusters)
	TArray<FVector2D> FacadeArcs;      // arc ranges of the current run fronted by facade buildings (they carry their own blades)
	TArray<FSphere> Crowns;            // street tree crowns: a sign's light inside one is turned down (SoftenLightsInTrees)
	static FLinearColor StreetGlow(int32 ColorIndex);
	void BuildQuays();
	/** Container port on the bay's far shore, in sight of the rooftop jump: cranes, ships, stacks, yard gantries, masts. */
	void BuildPort();
	/** Container stacks on free ground near the quays (they replace the scenery's untextured yards). */
	void BuildStackYards();
	/** Vending machines, stalls, bikes, vans and people on the pavement, every 6 to 9 m between the shopfronts and the barrier. */
	void PlacePavementLife(const TArray<FRunPt>& Pts, const TArray<float>& Arc, float A0, float A1, ApexCity::EZone Zone, int32 TreesFrom, int32 TreesTo);
	TArray<FBox2D> PortBerths;   // water and quay edge the port uses: no jetty or barge there
	void SoftenLightsInTrees();
	TArray<FVector2D> LampSpots;       // frontage street lamps and sidewalk utility poles (2D), so other poles keep off them
	// overhead stats for the build log
	int32 StatTrackSpans = 0;
	int32 StatTrackSpanLanterns = 0;
	int32 StatCrossLanterns = 0;
	int32 StatSidePoles = 0;
	int32 StatCrossStreets = 0;
	int32 StatLanternStreets = 0;
	int32 StatCrossLanternPoles = 0;
	int32 StatModular = 0;
	int32 StatModules = 0;
	int32 StatScaffolds = 0;
	int32 StatRoadworks = 0;
	int32 StatHedges = 0;
	int32 StatPave = 0;
	int32 StatSocketSteam = 0;         // steam anchors from SteamVFX sockets of placed street meshes
	int32 StatSocketDust = 0;          // ... and from DustVFX sockets (roadworks digs)
	TMap<const UStaticMesh*, TArray<FVfxPoint>> VfxSocketCache;   // local steam/dust socket points per mesh
	FString StatSpanReject;
	TMap<FName, TSharedPtr<FPick>> NamedCache;   // shared: pointers handed out stay valid while the map grows
	TSet<FName> NamedMisses;
	FString StatSpanAt;
	TArray<FCrossInfo> RunCross;       // cross streets of the current run
	int32 SignSerial = 0;
	int32 LightSerial = 0;
};
