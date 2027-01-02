// NEON APEX — runtime asset registry: reads Content/NeonApex/Data/imported_assets.json (written by
// Content/Python/apex_import_assets.py) and hands out imported meshes by name, group, prefix and semantic piece.
//
// Every lookup can fail (no JSON, a group not imported yet, an asset deleted): it then returns null / 0 / false and
// the caller uses its procedural fallback, so the game never looks worse than without imports.
#include "ApexAssetRegistry.h"
#include "ApexTypes.h"
#include "ApexGameInstance.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Misc/PackageName.h"
#include "UObject/UObjectGlobals.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "ApexTrack.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Components/MeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Math/RandomStream.h"
#include "Templates/UniquePtr.h"
#include "UObject/UObjectIterator.h"

// Named (not anonymous) so a unity build that merges this file with others cannot clash.
namespace ApexRegistryLocal
{
	const TCHAR* JsonRelPath = TEXT("NeonApex/Data/imported_assets.json");
	const TCHAR* WorldMaterialDir = TEXT("/Game/NeonApex/Materials/World/");

	TAutoConsoleVariable<float> CVarWorldDensity(
		TEXT("apex.World.Density"), 1.f,
		TEXT("World-pass instance density multiplier (city, set pieces, life). 1 = full budget, 0.7 = the first over-budget knob. ")
		TEXT("Read at track build. The -ApexWorldDensity=<x> command-line flag sets it at startup."),
		ECVF_Default);

	/**
	 * Semantic piece table: candidates in priority order, newest kits first.
	 *   ','  separates candidates inside one tier, '|' separates tiers, a trailing '*' makes a name prefix.
	 * The FIRST tier with at least one imported mesh supplies every variant of the piece, so a new kit replaces the
	 * older one as soon as it lands (no code change) instead of being diluted by it.
	 * Names checked against the importer plan (apex_import_assets.py --dry-run --include-wip) and the in-progress
	 * environment groups on disk (facades, signage, rooftops, setpieces, street, road_detail).
	 */
	struct FPieceSpec
	{
		EApexPiece Piece;
		const TCHAR* Spec;
	};

	const FPieceSpec PieceTable[] = {
		// city
		{ EApexPiece::FacadeBuilding,  TEXT("SM_Env_FacBld_*") },
		{ EApexPiece::Midrise,         TEXT("SM_Env_Bld_MidriseWide01,SM_Env_Bld_MidriseL01,SM_Env_Bld_LowBlock01,SM_Env_Bld_BalconyStack01") },
		{ EApexPiece::Tower,           TEXT("SM_Env_Bld_TowerTall01,SM_Env_Bld_TowerStepped01,SM_Env_Bld_TowerTwist01,SM_Env_Bld_TowerAngled01,SM_Env_Bld_CurvedGlass01,SM_Env_Bld_TowerSlim01") },
		{ EApexPiece::Shopfront,       TEXT("SM_Env_Shopfront_A,SM_Env_Shopfront_B,SM_Env_Shopfront_C,SM_Env_Shopfront_D") },
		{ EApexPiece::Sidewalk10,      TEXT("SM_Env_Sidewalk_10m") },
		{ EApexPiece::Sidewalk5,       TEXT("SM_Env_Sidewalk_5m") },
		{ EApexPiece::SidewalkCorner,  TEXT("SM_Env_Sidewalk_Corner") },
		{ EApexPiece::Plaza,           TEXT("SM_Env_Plaza_10x10") },
		{ EApexPiece::PlazaNeon,       TEXT("SM_Env_Plaza_10x10_Neon") },
		{ EApexPiece::Pier10,          TEXT("SM_Env_Pier_10m") },
		{ EApexPiece::Palm,            TEXT("SM_Env_Palm01,SM_Env_Palm02") },
		// rooftops kit first (placeable single props only: no railings, pipe runs, cables, or the 18 x 17 m merged
		// SM_Roof_Cluster_* pieces, which the city generator places by name on big roofs), then the city kit + props
		{ EApexPiece::RoofProp,        TEXT("SM_Roof_HVAC_*,SM_Roof_Vent_*,SM_Roof_WaterTank*,SM_Roof_CoolingTower_*,SM_Roof_SatDish_*,SM_Roof_AntennaMast_A,")
		                               TEXT("SM_Roof_AntennaMast_B,SM_Roof_ExhaustStack_*,SM_Roof_AccessHut_*,SM_Roof_GasBottles,SM_Roof_Crates,SM_Roof_SolarArray")
		                               TEXT("|SM_Env_Roof_HVAC01,SM_Env_Roof_WaterTank01,SM_Env_Roof_Antenna01,SM_Prop_RooftopAC,SM_Prop_SatelliteDish") },
		{ EApexPiece::RoofSign,        TEXT("SM_Sign_Roof_*|SM_Roof_SignFrame_*|SM_Env_Roof_SignFrame01") },
		// signage kit first, then the facade kit's own blade / lightbox modules, then the ground pole signs
		{ EApexPiece::BladeSign,       TEXT("SM_Sign_Blade_*|SM_Env_Fac_BladeSign*|SM_Prop_NeonPoleSignA,SM_Prop_NeonPoleSignB") },
		{ EApexPiece::BoxSign,         TEXT("SM_Sign_Box_*|SM_Env_Fac_LightboxSign_*|SM_Prop_NeonPoleSignA,SM_Prop_NeonPoleSignB") },
		// no SM_Sign_Arrow_Chevrons: on a facade it reads as a track turn marker
		{ EApexPiece::IconSign,        TEXT("SM_Sign_Icon_*,SM_Sign_Arrow_Bent,SM_Sign_Arrow_Straight|SM_Prop_NeonPoleSignA,SM_Prop_NeonPoleSignB") },
		// the signage kit also ships SM_Sign_Word_* (word marks): same use as the script signs
		{ EApexPiece::ScriptSign,      TEXT("SM_Sign_Script_*,SM_Sign_Word_*|SM_Prop_NeonPoleSignA,SM_Prop_NeonPoleSignB") },
		{ EApexPiece::StreetLight,     TEXT("SM_Prop_StreetlightSingle,SM_Prop_StreetlightDouble") },
		// one tier: the props kit plus the street kit's sidewalk furniture (props face local +X, the street)
		{ EApexPiece::StreetProp,      TEXT("SM_Prop_TrashBin,SM_Prop_Bench,SM_Prop_FireHydrant,SM_Prop_VendingMachine,SM_Prop_NewsStand,SM_Prop_Bollard,")
		                               TEXT("SM_Prop_ParkedScooter,SM_Prop_Dumpster,SM_Prop_HoloAdPillar,")
		                               TEXT("SM_Street_Mailbox,SM_Street_ParkingMeter*,SM_Street_ParcelLocker,SM_Street_TicketMachine,SM_Street_ChargeBooth,")
		                               TEXT("SM_Street_SandwichBoard_*,SM_Street_SidewalkSign_*,SM_Street_BikeRack,SM_Street_UtilityCabinet,SM_Street_Dumpster_*,")
		                               TEXT("SM_Street_Kiosk,SM_Street_BusShelter,SM_Street_NoodleStand*,SM_Street_CafeSet_Parasol,SM_Street_Motorbike_*,SM_Street_Bike_*") },
		{ EApexPiece::TrafficLight,    TEXT("SM_Prop_TrafficLightPole") },
		// traffic bodies (wheels / wrecks through GetTrafficInfo)
		{ EApexPiece::TrafficSedan,    TEXT("SM_Traffic_Sedan") },
		{ EApexPiece::TrafficHatchback, TEXT("SM_Traffic_Hatchback") },
		{ EApexPiece::TrafficTaxi,     TEXT("SM_Traffic_Taxi") },
		{ EApexPiece::TrafficVan,      TEXT("SM_Traffic_Van") },
		{ EApexPiece::TrafficBoxTruck, TEXT("SM_Traffic_BoxTruck") },
		{ EApexPiece::TrafficBus,      TEXT("SM_Traffic_Bus") },
		{ EApexPiece::TrafficPolice,   TEXT("SM_Traffic_Police") },
		// landmark + backdrop
		{ EApexPiece::Spire,           TEXT("SM_Env_RiftSpire") },
		{ EApexPiece::SpireRing1,      TEXT("SM_Env_RiftSpire_HoloRing") },
		{ EApexPiece::SpireRing2,      TEXT("SM_Env_RiftSpire_HoloRing02") },
		{ EApexPiece::SpireBeam,       TEXT("SM_Env_RiftSpire_Beam") },
		{ EApexPiece::SkylineRing1,    TEXT("SM_Env_SkylineRing_L1") },
		{ EApexPiece::SkylineRing2,    TEXT("SM_Env_SkylineRing_L2") },
		{ EApexPiece::SkylineRing3,    TEXT("SM_Env_SkylineRing_L3") },
		{ EApexPiece::SkylineArc1,     TEXT("SM_Env_SkylineArc_L1") },
		{ EApexPiece::SkylineArc2,     TEXT("SM_Env_SkylineArc_L2") },
		{ EApexPiece::SkylineArc3,     TEXT("SM_Env_SkylineArc_L3") },
		{ EApexPiece::MountainArc,     TEXT("SM_Env_MountainArc_Harbor") },
		{ EApexPiece::MountainCard,    TEXT("SM_Env_MountainCard") },
		{ EApexPiece::SkyDome,         TEXT("SM_Env_SkyDome") },
		{ EApexPiece::HarborWater,     TEXT("SM_Env_HarborWater") },
		// roadside (track_kit_roadside)
		{ EApexPiece::BarrierJersey,   TEXT("SM_Roadside_JerseyBarrier_10m") },
		{ EApexPiece::BarrierArmco,    TEXT("SM_Roadside_ArmcoRail_10m") },
		{ EApexPiece::BarrierNeonMagenta, TEXT("SM_Roadside_NeonBarrier_Magenta_10m") },
		{ EApexPiece::BarrierNeonCyan, TEXT("SM_Roadside_NeonBarrier_Cyan_10m") },
		{ EApexPiece::BarrierWater,    TEXT("SM_Roadside_WaterBarrier_10m") },
		{ EApexPiece::TireWall,        TEXT("SM_Roadside_TireWall_10m") },
		{ EApexPiece::CrashCushion,    TEXT("SM_Roadside_CrashCushion") },
		{ EApexPiece::CatchFence,      TEXT("SM_Roadside_CatchFence_10m") },
		{ EApexPiece::SpectatorFence,  TEXT("SM_Roadside_SpectatorFence_10m") },
		{ EApexPiece::Grandstand,      TEXT("SM_Roadside_Grandstand_20m") },
		{ EApexPiece::GrandstandCrowd, TEXT("SM_Roadside_GrandstandCrowd_20m") },
		{ EApexPiece::CrowdCard,       TEXT("SM_Roadside_CrowdCard") },
		{ EApexPiece::BillboardSmall,  TEXT("SM_Roadside_Billboard_Small") },
		{ EApexPiece::BillboardGiant,  TEXT("SM_Roadside_Billboard_Giant") },
		{ EApexPiece::OverheadGantry,  TEXT("SM_Roadside_OverheadGantrySign") },
		{ EApexPiece::TimingArch,      TEXT("SM_Roadside_TimingArch") },
		{ EApexPiece::StartGantry,     TEXT("SM_Roadside_StartFinishGantry") },
		{ EApexPiece::CheckpointHoloRing, TEXT("SM_Roadside_CheckpointHoloRing") },
		{ EApexPiece::ShortcutSign,    TEXT("SM_Roadside_ShortcutSign") },
		{ EApexPiece::ArcadeSign,      TEXT("SM_Roadside_ArcadeSign") },
		{ EApexPiece::HazardBoard,     TEXT("SM_Roadside_HazardBoard") },
		{ EApexPiece::ChevronL,        TEXT("SM_Roadside_ChevronSign_L") },
		{ EApexPiece::ChevronR,        TEXT("SM_Roadside_ChevronSign_R") },
		{ EApexPiece::TunnelPortalIn,  TEXT("SM_Roadside_TunnelPortal_Entrance") },
		{ EApexPiece::TunnelPortalOut, TEXT("SM_Roadside_TunnelPortal_Exit") },
		{ EApexPiece::JetFan,          TEXT("SM_Roadside_TunnelJetFan") },
		{ EApexPiece::LaneSign,        TEXT("SM_Roadside_TunnelLaneSign") },
		{ EApexPiece::WallSOS,         TEXT("SM_Roadside_TunnelWallSOS") },
		// elevated road kit (track_kit_road)
		{ EApexPiece::Elevated25,      TEXT("SM_Road_Elevated_25m") },
		{ EApexPiece::ExpansionJoint10, TEXT("SM_Road_ExpansionJoint_10m") },
		{ EApexPiece::ElevatedPillar,  TEXT("SM_Road_ElevatedPillar") },
		{ EApexPiece::ElevatedStart10, TEXT("SM_Road_ElevatedStart_10m") },
		{ EApexPiece::ElevatedEnd10,   TEXT("SM_Road_ElevatedEnd_10m") },
		// set pieces (environment_setpieces, slot in when it is imported)
		{ EApexPiece::SP_GantryCrane,  TEXT("SM_SP_GantryCrane") },
		{ EApexPiece::SP_ContainerYard, TEXT("SM_SP_ContainerYard") },
		{ EApexPiece::SP_Container40,  TEXT("SM_SP_Container40_*") },
		{ EApexPiece::SP_TowerCrane,   TEXT("SM_SP_TowerCrane") },
		{ EApexPiece::SP_ScaffoldBay,  TEXT("SM_SP_Scaffold_Bay") },
		{ EApexPiece::SP_ConstructionTower, TEXT("SM_SP_Construction_Tower") },
		{ EApexPiece::SP_MetroViaduct40, TEXT("SM_SP_Metro_Viaduct_40m") },
		{ EApexPiece::SP_MetroLead,    TEXT("SM_SP_Metro_Car_Lead") },
		{ EApexPiece::SP_MetroMid,     TEXT("SM_SP_Metro_Car_Mid") },
		{ EApexPiece::SP_MetroTail,    TEXT("SM_SP_Metro_Car_Tail") },
		{ EApexPiece::SP_OverpassCollapsed, TEXT("SM_SP_Overpass_Collapsed") },
		{ EApexPiece::SP_NeonArch,     TEXT("SM_SP_NeonArch") },
		{ EApexPiece::SP_NeonArchHolo, TEXT("SM_SP_NeonArch_Holo") },
		{ EApexPiece::SP_Plaza,        TEXT("SM_SP_Plaza") },
		{ EApexPiece::SP_FountainJets, TEXT("SM_SP_Fountain_Jets") },
		{ EApexPiece::SP_Rooftop,      TEXT("SM_SP_Rooftop_*") },
		// later kits
		{ EApexPiece::StreetCluster,   TEXT("SM_Street_Cluster_*") },
		{ EApexPiece::Foliage,         TEXT("SM_Street_TreeA,SM_Street_TreeB,SM_Street_TreeC_Small,SM_Street_GrassTuft_*,SM_Street_PotPlant_*,")
		                               TEXT("SM_Street_Planter_*,SM_Street_Hedge_*,SM_Street_MedianGrass_*") },
		// in-road hardware (the road-detail kit minus its 2-tri decal cards), else the street kit's roadworks props
		{ EApexPiece::RoadFurniture,   TEXT("SM_RoadDetail_Drain_*,SM_RoadDetail_Grate_*,SM_RoadDetail_Manhole_*,SM_RoadDetail_RoadPlate_*,SM_RoadDetail_RoadStud_*,")
		                               TEXT("SM_RoadDetail_SpeedBump_*,SM_RoadDetail_TrenchDrain_*")
		                               TEXT("|SM_Street_ArrowBoard_Trailer,SM_Street_ConstructionFence_3m_*,SM_Street_DelineatorPost,SM_Street_RoadSign_*") },
		{ EApexPiece::MeshDecal,       TEXT("SM_RoadDetail_Decal_*|SM_Decal_*") },
	};
	static_assert(UE_ARRAY_COUNT(PieceTable) == (int32)EApexPiece::Num, "every EApexPiece needs a row in PieceTable");

	/** A data file listed under "data_files" in the JSON. */
	struct FDataFileRef
	{
		FString Staged;   // relative to the project Content dir
		FString Source;   // relative to assets-src
	};

	/**
	 * State the frozen header has no room for, kept per registry instance.
	 * CONTRACT-REQUEST: a private `struct FImpl; TUniquePtr<FImpl> Impl;` (or these members) plus a Deinitialize()
	 * override in UApexAssetRegistry would replace this side table.
	 */
	struct FSidecar
	{
		bool bPiecesResolved = false;
		TArray<FName> PieceNames[(int32)EApexPiece::Num];
		TMap<FString, FDataFileRef> DataFiles;                 // key as written in the JSON (e.g. "vanta/car.json")
		TMap<FString, TSharedPtr<FJsonObject>> DataCache;      // nullptr = tried and failed
		TMap<FName, FApexTrafficVehicleInfo> TrafficCache;
		TSet<FName> TrafficMisses;
		TSet<FName> MissingMeshesLogged;
	};

	TMap<const UApexAssetRegistry*, TUniquePtr<FSidecar>>& Sidecars()
	{
		static TMap<const UApexAssetRegistry*, TUniquePtr<FSidecar>> Map;
		return Map;
	}

	FSidecar& SidecarFor(const UApexAssetRegistry* R)
	{
		TUniquePtr<FSidecar>& S = Sidecars().FindOrAdd(R);
		if (!S.IsValid())
		{
			S = MakeUnique<FSidecar>();
		}
		return *S;
	}

	void ResetSidecar(const UApexAssetRegistry* R)
	{
		Sidecars().FindOrAdd(R) = MakeUnique<FSidecar>();
	}

	FString JsonFilePath()
	{
		return FPaths::Combine(FPaths::ProjectContentDir(), JsonRelPath);
	}

	TSharedPtr<FJsonObject> ParseJsonFile(const FString& Path)
	{
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *Path))
		{
			return nullptr;
		}
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
		if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
		{
			UE_LOG(LogApex, Warning, TEXT("ApexAssetRegistry: could not parse %s"), *Path);
			return nullptr;
		}
		return Root;
	}

	void ReadNameArray(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, TArray<FName>& Out)
	{
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (!Obj.IsValid() || !Obj->TryGetArrayField(Field, Arr) || !Arr)
		{
			return;
		}
		for (const TSharedPtr<FJsonValue>& V : *Arr)
		{
			FString S;
			if (V.IsValid() && V->TryGetString(S) && !S.IsEmpty())
			{
				Out.Add(FName(*S));
			}
			else if (V.IsValid() && V->Type == EJson::Object)
			{
				// Tolerate {"name": "..."} socket / slot objects in a later importer version.
				const TSharedPtr<FJsonObject> O = V->AsObject();
				if (O.IsValid() && O->TryGetStringField(TEXT("name"), S) && !S.IsEmpty())
				{
					Out.Add(FName(*S));
				}
			}
		}
	}

	/** "M_Bld_Windows" -> "Bld_Windows". */
	FString SlotWithoutPrefix(FName SlotName)
	{
		FString S = SlotName.ToString();
		if (S.StartsWith(TEXT("M_"), ESearchCase::CaseSensitive))
		{
			S.RightChopInline(2);
		}
		return S;
	}

	/** Slots whose art was given a new material after the first import: the mesh keeps the old slot name and only the imported name
	 *  has the new one. Cooking drops imported names, so a packaged game needs them here. scripts/check_mesh_slots.py compares
	 *  this list with the meshes. */
	struct FRenamedSlot
	{
		const TCHAR* Mesh;
		int32 Index;
		const TCHAR* Name;
	};
	const FRenamedSlot RenamedSlots[] = {
		{ TEXT("SM_City_Barge"), 1, TEXT("M_Boat_Paint") },
		{ TEXT("SM_City_Jetty_36"), 3, TEXT("M_Neon_Amber") },
		{ TEXT("SM_City_Jetty_36"), 5, TEXT("M_Boat_Paint") },
		{ TEXT("SM_City_QuayRun_40"), 3, TEXT("M_Quay_Lit") },
		{ TEXT("SM_City_QuayRun_40"), 4, TEXT("M_Boat_Paint") },
		{ TEXT("SM_City_Tug"), 1, TEXT("M_Boat_Paint") },
		{ TEXT("SM_SP_ContainerYard_Runout"), 5, TEXT("M_City_YardDeck") },   // no such material: keeps the mesh's own
		{ TEXT("SM_Street_TreeA"), 0, TEXT("M_Street_Bark") },
		{ TEXT("SM_Street_TreeA"), 1, TEXT("M_Street_Leaves") },
		{ TEXT("SM_Street_TreeB"), 0, TEXT("M_Street_Bark") },
		{ TEXT("SM_Street_TreeB"), 1, TEXT("M_Street_Leaves") },
		{ TEXT("SM_Street_TreeC_Small"), 0, TEXT("M_Street_Bark") },
		{ TEXT("SM_Street_TreeC_Small"), 1, TEXT("M_Street_Leaves") },
	};

	/** The name of the material a slot is meant to have, the same in the editor and in a packaged game. */
	FName ArtSlotName(const UStaticMesh& Mesh, int32 Index)
	{
		const FStaticMaterial& Slot = Mesh.GetStaticMaterials()[Index];
		if (!Slot.ImportedMaterialSlotName.IsNone())
		{
			return Slot.ImportedMaterialSlotName;
		}
		const FString MeshName = Mesh.GetName();
		for (const FRenamedSlot& R : RenamedSlots)
		{
			if (R.Index == Index && MeshName == R.Mesh)
			{
				return FName(R.Name);
			}
		}
		return Slot.MaterialSlotName;
	}

	FString WorldMaterialPath(const FString& AssetName)
	{
		return FString::Printf(TEXT("%s%s.%s"), WorldMaterialDir, *AssetName, *AssetName);
	}

	FLinearColor HexToLinear(const FString& Hex)
	{
		return FLinearColor::FromSRGBColor(FColor::FromHex(Hex));
	}

	/**
	 * Meshes remade in this repo (Game/SourceArt, apex_life_materials.py) that stand in for an imported one of the same size,
	 * pivot and use. Their materials sit on the mesh. Null when there is none: the imported mesh is used.
	 */
	const TCHAR* const Swaps[][2] = {
		{ TEXT("SM_Roadside_CrowdCard"), TEXT("/Game/NeonApex/Crowd/SM_Crowd_Card") },
		{ TEXT("SM_Roadside_GrandstandCrowd_20m"), TEXT("/Game/NeonApex/Crowd/SM_Crowd_Stand_A") },
		{ TEXT("SM_SP_Plaza_Crowd"), TEXT("/Game/NeonApex/Crowd/SM_Crowd_Plaza") },
	};
	UStaticMesh* LoadRemade(const FString& Name)
	{
		FString Path;
		if (Name.StartsWith(TEXT("SM_Traffic_")))
		{
			Path = TEXT("/Game/NeonApex/Traffic/") + Name;
		}
		for (const auto& S : Swaps)
		{
			if (Name == S[0]) { Path = S[1]; }
		}
		if (Path.IsEmpty())
		{
			return nullptr;
		}
		return LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("%s.%s"), *Path, *FPaths::GetCleanFilename(Path)), nullptr, LOAD_NoWarn | LOAD_Quiet);
	}

	/** What people really drive, by body. Taxis and patrol cars wear one livery. */
	const TArray<FLinearColor>* RealPaints(const FString& MeshName)
	{
		static TMap<FString, TArray<FLinearColor>> Map;
		if (Map.Num() == 0)
		{
			auto Set = [](const TCHAR* Key, std::initializer_list<const TCHAR*> Hex)
			{
				for (const TCHAR* H : Hex) { Map.FindOrAdd(Key).Add(FLinearColor::FromSRGBColor(FColor::FromHex(H))); }
			};
			Set(TEXT("Sedan"), { TEXT("B9BDC1"), TEXT("E4E4DF"), TEXT("4A4E54"), TEXT("1B1D20"), TEXT("20304E"), TEXT("6B1A1E"), TEXT("8E8878"), TEXT("7C858C") });
			Set(TEXT("Hatchback"), { TEXT("A8221F"), TEXT("E4E4DF"), TEXT("2F5D73"), TEXT("C79A2B"), TEXT("51565B"), TEXT("5E7A58"), TEXT("1E2023"), TEXT("B7BBBF") });
			Set(TEXT("Taxi"), { TEXT("E9A60F") });
			Set(TEXT("Police"), { TEXT("16203A") });
			Set(TEXT("Van"), { TEXT("E6E6E1"), TEXT("E6E6E1"), TEXT("C9CCCE"), TEXT("E8DFC4"), TEXT("7F97A6") });
			Set(TEXT("BoxTruck"), { TEXT("D9DAD6"), TEXT("9C2A22"), TEXT("2C4A72"), TEXT("3C5B48"), TEXT("C9A23A") });
			Set(TEXT("Bus"), { TEXT("1F6E74"), TEXT("1F6E74"), TEXT("8A2430") });
		}
		FString Key = MeshName;
		Key.RemoveFromStart(TEXT("SM_Traffic_"));
		Key.RemoveFromEnd(TEXT("_Wrecked"));
		return Map.Find(Key);
	}

	bool ReadVec3(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, FVector& Out)
	{
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (!Obj.IsValid() || !Obj->TryGetArrayField(Field, Arr) || !Arr || Arr->Num() < 3)
		{
			return false;
		}
		Out = FVector((*Arr)[0]->AsNumber(), (*Arr)[1]->AsNumber(), (*Arr)[2]->AsNumber());
		return true;
	}
}

// =================================================================================================== lifetime

UApexAssetRegistry* UApexAssetRegistry::Get(const UObject* WorldContext)
{
	if (const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr)
	{
		if (UGameInstance* GI = World->GetGameInstance())
		{
			if (UApexAssetRegistry* R = GI->GetSubsystem<UApexAssetRegistry>())
			{
				return R;
			}
		}
	}
	// Outside a game instance (editor utilities, tests): one rooted transient registry, loaded on first use.
	static UApexAssetRegistry* Fallback = nullptr;
	if (!Fallback)
	{
		Fallback = NewObject<UApexAssetRegistry>(GetTransientPackage(), NAME_None, RF_Transient);
		Fallback->AddToRoot();
		Fallback->Reload();
	}
	return Fallback;
}

void UApexAssetRegistry::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Reload();
	FCoreUObjectDelegates::PostLoadMapWithWorld.AddUObject(this, &UApexAssetRegistry::OnMapLoaded);
}

static FString PreloadListPath(FName TrackId)
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), FString::Printf(TEXT("ApexPreload_%s.txt"), *TrackId.ToString()));
}

void UApexAssetRegistry::Preload(FName TrackId)
{
	if (TrackId == PreloadedTrack || TrackId.IsNone())
	{
		return;
	}
	PreloadedTrack = TrackId;
	if (PreloadHandle.IsValid())
	{
		PreloadHandle->CancelHandle();
		PreloadHandle.Reset();
	}
	TArray<FString> Lines;
	// The list the last race on this track wrote; before the first one, the list that comes with the game.
	if (!FFileHelper::LoadFileToStringArray(Lines, *PreloadListPath(TrackId))
		&& !FFileHelper::LoadFileToStringArray(Lines, *(FPaths::ProjectContentDir() / FString::Printf(TEXT("NeonApex/Data/preload_%s.txt"), *TrackId.ToString()))))
	{
		return;
	}
	TArray<FSoftObjectPath> Paths;
	for (const FString& Line : Lines)
	{
		// The list may be from an older version of the game.
		if (Line.StartsWith(TEXT("/Game/")) && FPackageName::DoesPackageExist(FPackageName::ObjectPathToPackageName(Line)))
		{
			Paths.Emplace(Line);
		}
	}
	if (Paths.Num() == 0)
	{
		return;
	}
	const double Begin = FPlatformTime::Seconds();
	const int32 Num = Paths.Num();
	PreloadHandle = UAssetManager::GetStreamableManager().RequestAsyncLoad(MoveTemp(Paths), FStreamableDelegate::CreateLambda([TrackId, Num, Begin]()
	{
		UE_LOG(LogApex, Display, TEXT("ApexAssetRegistry: %d assets of %s loaded ahead in %.1f s"), Num, *TrackId.ToString(), FPlatformTime::Seconds() - Begin);
	}), FStreamableManager::DefaultAsyncLoadPriority);
}

void UApexAssetRegistry::OnMapLoaded(UWorld* World)
{
	if (!World || World->GetGameInstance() != GetGameInstance() || !World->GetMapName().Contains(TEXT("Race")))
	{
		return;
	}
	// The race holds its assets itself now.
	PreloadHandle.Reset();
	PreloadedTrack = NAME_None;
	const UApexGameInstance* GI = Cast<UApexGameInstance>(GetGameInstance());
	TArray<FString> Lines;
	for (const TPair<FName, TObjectPtr<UObject>>& It : Loaded)
	{
		if (It.Value)
		{
			Lines.Add(It.Value->GetPathName());
		}
	}
	if (!GI || Lines.Num() == 0)
	{
		return;
	}
	Lines.Sort();
	const FString Path = PreloadListPath(GI->GetSelectedTrack());
	TArray<FString> Old;
	FFileHelper::LoadFileToStringArray(Old, *Path);
	if (Old != Lines)
	{
		FFileHelper::SaveStringArrayToFile(Lines, *Path);
	}
}

void UApexAssetRegistry::Reload()
{
	using namespace ApexRegistryLocal;
	Entries.Reset();
	Groups.Reset();
	Loaded.Reset();
	bAvailable = false;
	ResetSidecar(this);
	FSidecar& Side = SidecarFor(this);

	const FString Path = JsonFilePath();
	if (!IFileManager::Get().FileExists(*Path))
	{
		UE_LOG(LogApex, Warning, TEXT("ApexAssetRegistry: %s not found; imported assets are off and every piece uses its procedural fallback."), *Path);
		return;
	}
	const TSharedPtr<FJsonObject> Root = ParseJsonFile(Path);
	if (!Root.IsValid())
	{
		return;
	}
	int32 Schema = 0;
	Root->TryGetNumberField(TEXT("schema"), Schema);
	if (Schema < 2)
	{
		UE_LOG(LogApex, Warning, TEXT("ApexAssetRegistry: %s has schema %d (need >= 2); imported assets are off."), *Path, Schema);
		return;
	}

	const TSharedPtr<FJsonObject>* GroupsObj = nullptr;
	if (Root->TryGetObjectField(TEXT("groups"), GroupsObj) && GroupsObj && GroupsObj->IsValid())
	{
		for (const auto& It : (*GroupsObj)->Values)
		{
			Groups.Add(FName(*It.Key));
		}
	}

	const TSharedPtr<FJsonObject>* AssetsObj = nullptr;
	if (Root->TryGetObjectField(TEXT("assets"), AssetsObj) && AssetsObj && AssetsObj->IsValid())
	{
		TArray<TPair<FName, FApexAssetEntry>> Scoped;   // "name@group" keys: also stored under the bare name if free
		for (const auto& It : (*AssetsObj)->Values)
		{
			const TSharedPtr<FJsonObject> A = It.Value.IsValid() ? It.Value->AsObject() : nullptr;
			if (!A.IsValid())
			{
				continue;
			}
			FApexAssetEntry E;
			FString Key(*It.Key);
			FString Bare = Key;
			FString GroupFromKey;
			const bool bScoped = Key.Split(TEXT("@"), &Bare, &GroupFromKey);
			E.Name = FName(*Bare);

			FString Str;
			E.Group = A->TryGetStringField(TEXT("group"), Str) ? FName(*Str) : FName(*GroupFromKey);
			if (A->TryGetStringField(TEXT("path"), Str))
			{
				E.ObjectPath = Str;
			}
			if (A->TryGetStringField(TEXT("source"), Str))
			{
				E.Source = Str;
			}
			E.bMesh = !A->TryGetStringField(TEXT("kind"), Str) || Str == TEXT("mesh");

			const TSharedPtr<FJsonObject>* ImportObj = nullptr;
			if (A->TryGetObjectField(TEXT("import"), ImportObj) && ImportObj && ImportObj->IsValid())
			{
				const TSharedPtr<FJsonObject>& Imp = *ImportObj;
				int32 Tris = 0;
				if (Imp->TryGetNumberField(TEXT("tris_lod0"), Tris))
				{
					E.TrisLOD0 = Tris;
				}
				bool bNanite = false;
				if (Imp->TryGetBoolField(TEXT("nanite"), bNanite))
				{
					E.bNanite = bNanite;
				}
				const TArray<TSharedPtr<FJsonValue>>* Lods = nullptr;
				E.NumLods = 1 + ((Imp->TryGetArrayField(TEXT("lods"), Lods) && Lods) ? Lods->Num() : 0);
				ReadNameArray(Imp, TEXT("sockets"), E.Sockets);
				ReadNameArray(Imp, TEXT("material_slots"), E.MaterialSlots);
			}
			if (E.ObjectPath.IsEmpty())
			{
				continue;
			}
			if (!E.Group.IsNone())
			{
				Groups.Add(E.Group);
			}
			Entries.Add(FName(*Key), E);
			if (bScoped)
			{
				Scoped.Emplace(E.Name, E);
			}
		}
		for (const TPair<FName, FApexAssetEntry>& S : Scoped)
		{
			if (!Entries.Contains(S.Key))
			{
				Entries.Add(S.Key, S.Value);
			}
		}
	}

	const TSharedPtr<FJsonObject>* DataObj = nullptr;
	if (Root->TryGetObjectField(TEXT("data_files"), DataObj) && DataObj && DataObj->IsValid())
	{
		for (const auto& It : (*DataObj)->Values)
		{
			const TSharedPtr<FJsonObject> D = It.Value.IsValid() ? It.Value->AsObject() : nullptr;
			if (!D.IsValid())
			{
				continue;
			}
			FDataFileRef Ref;
			D->TryGetStringField(TEXT("staged"), Ref.Staged);
			D->TryGetStringField(TEXT("source"), Ref.Source);
			Side.DataFiles.Add(FString(*It.Key), Ref);
		}
	}

	bAvailable = Entries.Num() > 0;
	int32 NumMeshes = 0;
	for (const TPair<FName, FApexAssetEntry>& It : Entries)
	{
		NumMeshes += It.Value.bMesh ? 1 : 0;
	}
	UE_LOG(LogApex, Log, TEXT("ApexAssetRegistry: %d entries (%d meshes, %d textures) in %d groups, %d data files (schema %d) from %s"),
		Entries.Num(), NumMeshes, Entries.Num() - NumMeshes, Groups.Num(), Side.DataFiles.Num(), Schema, *Path);
}

// =================================================================================================== lookups

bool UApexAssetRegistry::IsAvailable() const
{
	return bAvailable;
}

bool UApexAssetRegistry::HasGroup(FName GroupSlug) const
{
	return Groups.Contains(GroupSlug);
}

void UApexAssetRegistry::ReleaseLoaded()
{
	int32 Released = 0;
	for (auto It = Loaded.CreateIterator(); It; ++It)
	{
		if (It.Value())          // nulls stay: a missing asset is still only looked for once
		{
			++Released;
			It.RemoveCurrent();
		}
	}
	// Plain pointers into the same assets.
	ApexRegistryLocal::SidecarFor(this).TrafficCache.Reset();
	CarPaint.Reset();
	UE_LOG(LogApex, Display, TEXT("ApexAssetRegistry: released %d assets of the last track"), Released);
}

const FApexAssetEntry* UApexAssetRegistry::Find(FName AssetName) const
{
	return Entries.Find(AssetName);
}

UStaticMesh* UApexAssetRegistry::GetMesh(FName AssetName)
{
	using namespace ApexRegistryLocal;
	if (AssetName.IsNone())
	{
		return nullptr;
	}
	if (const TObjectPtr<UObject>* Cached = Loaded.Find(AssetName))
	{
		return Cast<UStaticMesh>(Cached->Get());
	}
	if (UStaticMesh* Remade = LoadRemade(AssetName.ToString()))
	{
		Loaded.Add(AssetName, Remade);
		return Remade;
	}
	const FApexAssetEntry* E = Entries.Find(AssetName);
	if (!E || !E->bMesh)
	{
		return nullptr;
	}
	UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *E->ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
	Loaded.Add(AssetName, Mesh);   // nulls too, so a missing asset is only looked for once
	if (!Mesh)
	{
		FSidecar& Side = SidecarFor(this);
		if (!Side.MissingMeshesLogged.Contains(AssetName))
		{
			Side.MissingMeshesLogged.Add(AssetName);
			UE_LOG(LogApex, Warning, TEXT("ApexAssetRegistry: %s is listed but %s did not load; using the fallback."), *AssetName.ToString(), *E->ObjectPath);
		}
	}
	return Mesh;
}

UTexture* UApexAssetRegistry::GetTexture(FName AssetName)
{
	if (AssetName.IsNone())
	{
		return nullptr;
	}
	if (const TObjectPtr<UObject>* Cached = Loaded.Find(AssetName))
	{
		return Cast<UTexture>(Cached->Get());
	}
	const FApexAssetEntry* E = Entries.Find(AssetName);
	if (!E || E->bMesh)
	{
		return nullptr;
	}
	UTexture* Tex = LoadObject<UTexture>(nullptr, *E->ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
	Loaded.Add(AssetName, Tex);
	return Tex;
}

TArray<FName> UApexAssetRegistry::FindNames(FName GroupSlug, const FString& Prefix) const
{
	TArray<FName> Out;
	for (const TPair<FName, FApexAssetEntry>& It : Entries)
	{
		const FApexAssetEntry& E = It.Value;
		if (It.Key != E.Name)
		{
			continue;   // "name@group" duplicate; the bare key is the canonical one
		}
		if (!GroupSlug.IsNone() && E.Group != GroupSlug)
		{
			continue;
		}
		if (!Prefix.IsEmpty() && !E.Name.ToString().StartsWith(Prefix, ESearchCase::CaseSensitive))
		{
			continue;
		}
		Out.Add(E.Name);
	}
	Out.Sort([](const FName& A, const FName& B) { return A.ToString() < B.ToString(); });
	return Out;
}

// =================================================================================================== pieces

namespace ApexRegistryLocal
{
	/** Resolves the piece table against the loaded entries (meshes only). */
	void ResolvePieces(const UApexAssetRegistry& R, FSidecar& Side)
	{
		Side.bPiecesResolved = true;
		for (TArray<FName>& Names : Side.PieceNames)
		{
			Names.Reset();
		}
		if (!R.IsAvailable())
		{
			return;
		}
		int32 NumResolved = 0;
		for (const FPieceSpec& Row : PieceTable)
		{
			TArray<FName>& Out = Side.PieceNames[(int32)Row.Piece];
			TArray<FString> Tiers;
			FString(Row.Spec).ParseIntoArray(Tiers, TEXT("|"), true);
			for (const FString& Tier : Tiers)
			{
				TArray<FString> Cands;
				Tier.ParseIntoArray(Cands, TEXT(","), true);
				for (FString Cand : Cands)
				{
					Cand.TrimStartAndEndInline();
					if (Cand.EndsWith(TEXT("*")))
					{
						Cand.LeftChopInline(1);
						for (const FName& N : R.FindNames(NAME_None, Cand))
						{
							const FApexAssetEntry* E = R.Find(N);
							if (E && E->bMesh)
							{
								Out.AddUnique(N);
							}
						}
					}
					else
					{
						const FName N(*Cand);
						const FApexAssetEntry* E = R.Find(N);
						if (E && E->bMesh)
						{
							Out.AddUnique(N);
						}
					}
				}
				if (Out.Num() > 0)
				{
					break;   // first tier with anything imported wins
				}
			}
			NumResolved += Out.Num() > 0 ? 1 : 0;
		}
		UE_LOG(LogApex, Log, TEXT("ApexAssetRegistry: %d of %d semantic pieces have imported meshes."), NumResolved, (int32)EApexPiece::Num);
	}

	const TArray<FName>& PieceNames(const UApexAssetRegistry& R, EApexPiece Piece)
	{
		static const TArray<FName> Empty;
		if (Piece >= EApexPiece::Num)
		{
			return Empty;
		}
		FSidecar& Side = SidecarFor(&R);
		if (!Side.bPiecesResolved)
		{
			ResolvePieces(R, Side);
		}
		return Side.PieceNames[(int32)Piece];
	}
}

int32 UApexAssetRegistry::NumVariants(EApexPiece Piece)
{
	return ApexRegistryLocal::PieceNames(*this, Piece).Num();
}

UStaticMesh* UApexAssetRegistry::GetPiece(EApexPiece Piece, int32 Variant)
{
	const TArray<FName>& Names = ApexRegistryLocal::PieceNames(*this, Piece);
	if (Names.Num() == 0)
	{
		return nullptr;
	}
	// Variants wrap, so a caller can pass any index (e.g. a hash) and still get a stable mesh.
	const int32 Index = ((Variant % Names.Num()) + Names.Num()) % Names.Num();
	return GetMesh(Names[Index]);
}

UStaticMesh* UApexAssetRegistry::PickPiece(EApexPiece Piece, FRandomStream& Rng)
{
	const TArray<FName>& Names = ApexRegistryLocal::PieceNames(*this, Piece);
	const int32 N = Names.Num();
	if (N == 0)
	{
		return nullptr;
	}
	// Exactly one draw from the stream whatever happens, so callers stay deterministic.
	const int32 Start = Rng.RandRange(0, N - 1);
	for (int32 K = 0; K < N; ++K)
	{
		if (UStaticMesh* M = GetMesh(Names[(Start + K) % N]))
		{
			return M;
		}
	}
	return nullptr;
}

FName UApexAssetRegistry::GetPieceGroup(EApexPiece Piece, int32 Variant)
{
	const TArray<FName>& Names = ApexRegistryLocal::PieceNames(*this, Piece);
	if (Names.Num() == 0)
	{
		return NAME_None;
	}
	const int32 Index = ((Variant % Names.Num()) + Names.Num()) % Names.Num();
	const FApexAssetEntry* E = Entries.Find(Names[Index]);
	return E ? E->Group : NAME_None;
}

// =================================================================================================== materials

UMaterialInterface* UApexAssetRegistry::GetSlotMaterial(FName SlotName, FName GroupSlug)
{
	using namespace ApexRegistryLocal;
	if (SlotName.IsNone())
	{
		return nullptr;
	}
	const FString Slot = SlotWithoutPrefix(SlotName);
	TArray<FString, TInlineAllocator<2>> Candidates;
	if (!GroupSlug.IsNone())
	{
		Candidates.Add(FString::Printf(TEXT("MI_W_%s__%s"), *GroupSlug.ToString(), *Slot));
	}
	Candidates.Add(FString::Printf(TEXT("MI_W_%s"), *Slot));
	for (const FString& Name : Candidates)
	{
		const FString Path = WorldMaterialPath(Name);
		const FName Key(*Path);
		UMaterialInterface* M = nullptr;
		if (const TObjectPtr<UObject>* Cached = Loaded.Find(Key))
		{
			M = Cast<UMaterialInterface>(Cached->Get());
		}
		else
		{
			M = LoadObject<UMaterialInterface>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
			Loaded.Add(Key, M);
		}
		if (M)
		{
			return M;
		}
	}
	return nullptr;
}

void UApexAssetRegistry::ApplySlotMaterials(UMeshComponent* Comp, FName GroupSlug)
{
	if (!Comp)
	{
		return;
	}
	if (UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(Comp))
	{
		const UStaticMesh* Mesh = SMC->GetStaticMesh();
		if (!Mesh)
		{
			return;
		}
		for (int32 I = 0; I < Mesh->GetStaticMaterials().Num(); ++I)
		{
			if (UMaterialInterface* M = GetSlotMaterial(ApexRegistryLocal::ArtSlotName(*Mesh, I), GroupSlug))
			{
				SMC->SetMaterial(I, M);
			}
		}
		ApplyRemadeMaterials(SMC, Mesh);
		return;
	}
	const TArray<FName> Slots = Comp->GetMaterialSlotNames();
	for (int32 I = 0; I < Slots.Num(); ++I)
	{
		if (UMaterialInterface* M = GetSlotMaterial(Slots[I], GroupSlug))
		{
			Comp->SetMaterial(I, M);
		}
	}
}

void UApexAssetRegistry::ApplyRemadeMaterials(UStaticMeshComponent* Comp, const UStaticMesh* Mesh)
{
	const FString Path = Mesh->GetPathName();
	if (Path.Contains(TEXT("SM_Roadside_Grandstand_")))
	{
		// Folding plastic seats faded by weather; the saturated blue and magenta read as coloured noise between the people.
		static const TPair<const TCHAR*, FLinearColor> Seats[] = { { TEXT("SeatAccent"), FLinearColor(0.115f, 0.055f, 0.050f) }, { TEXT("Seat"), FLinearColor(0.040f, 0.052f, 0.068f) } };
		for (int32 I = 0; I < Comp->GetNumMaterials(); ++I)
		{
			const UMaterialInterface* M = Comp->GetMaterial(I);
			for (const auto& S : Seats)
			{
				if (M && M->GetName().EndsWith(S.Key))
				{
					Comp->CreateDynamicMaterialInstance(I)->SetVectorParameterValue(ApexConst::ParamColor, S.Value);
					break;
				}
			}
		}
		return;
	}
	const bool bTraffic = Path.StartsWith(TEXT("/Game/NeonApex/Traffic/"));
	const bool bCrowd = Path.StartsWith(TEXT("/Game/NeonApex/Crowd/"));
	if (!bTraffic && !bCrowd)
	{
		return;
	}
	const AApexTrack* Track = AApexTrack::Get(Comp);
	const bool bNight = !Track || Track->GetTheme().bNight;
	if (bCrowd)
	{
		static const TCHAR* const Day = TEXT("/Game/NeonApex/Crowd/MI_Spectators_Day.MI_Spectators_Day");
		if (!bNight)
		{
			if (UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, Day, nullptr, LOAD_NoWarn | LOAD_Quiet)) { Comp->SetMaterial(0, M); }
		}
		return;
	}
	const int32 Slot = Comp->GetMaterialIndex(FName(TEXT("M_TrafficBody")));
	UMaterialInterface* Sheet = Slot != INDEX_NONE ? Mesh->GetMaterial(Slot) : nullptr;
	if (!Sheet)
	{
		return;   // a wheel
	}
	// Batches take their paint per instance; a single car gets one of the body's real colours and keeps it when it is wrecked.
	const bool bBatch = Comp->IsA<UInstancedStaticMeshComponent>();
	const bool bWreck = Mesh->GetName().EndsWith(TEXT("_Wrecked"));
	TWeakObjectPtr<UMaterialInstanceDynamic>& Kept = CarPaint.FindOrAdd(Comp);
	UMaterialInstanceDynamic* MID = Kept.Get();
	const UMaterialInstanceDynamic* Before = MID;
	if (!MID || MID->Parent != Sheet)
	{
		MID = UMaterialInstanceDynamic::Create(Sheet, Comp);
		Kept = MID;
		if (!MID)
		{
			return;
		}
		MID->SetScalarParameterValue(TEXT("LampGain"), bNight ? 14.f : 3.f);
		MID->SetScalarParameterValue(TEXT("NightEnv"), bNight ? 1.f : 0.f);
		MID->SetScalarParameterValue(TEXT("Dust"), bNight ? 0.f : 0.12f);
	}
	FLinearColor Color = FLinearColor::White;
	if (!bBatch)
	{
		const TArray<FLinearColor>* Paints = ApexRegistryLocal::RealPaints(Mesh->GetName());
		if (bWreck && Before)
		{
			Before->GetVectorParameterValue(FName(ApexConst::ParamColor), Color);
		}
		else if (Paints)
		{
			Color = (*Paints)[FMath::RandRange(0, Paints->Num() - 1)];
		}
	}
	MID->SetVectorParameterValue(ApexConst::ParamColor, Color);
	Comp->SetMaterial(Slot, MID);
}

UStaticMesh* UApexAssetRegistry::SwapRemade(const UStaticMesh* Mesh, bool bRemade) const
{
	using namespace ApexRegistryLocal;
	const FString Path = Mesh ? Mesh->GetPathName() : FString();
	FString Name = Mesh ? Mesh->GetName() : FString();
	if (Path.StartsWith(TEXT("/Game/NeonApex/")) == bRemade)
	{
		return nullptr;
	}
	if (bRemade)
	{
		return LoadRemade(Name);
	}
	for (const auto& S : Swaps)
	{
		if (Path.StartsWith(S[1])) { Name = S[0]; }
	}
	const FApexAssetEntry* E = Entries.Find(FName(*Name));
	return E && E->bMesh ? LoadObject<UStaticMesh>(nullptr, *E->ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet) : nullptr;
}

/** apex.Near.Remade 0|1 [name part]: the imported civilian cars and crowds, or the remade ones, for GPU cost A/B (-ApexPerfAB). */
static FAutoConsoleCommandWithWorldAndArgs CmdNearRemade(TEXT("apex.Near.Remade"), TEXT("0/1 [name part]: imported or remade cars and crowds."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UApexAssetRegistry* Registry = UApexAssetRegistry::Get(World);
		const bool bRemade = Args.Num() == 0 || Args[0] != TEXT("0");
		for (TObjectIterator<UStaticMeshComponent> It; Registry && It; ++It)
		{
			const FString Name = It->GetWorld() == World && It->GetStaticMesh() ? It->GetStaticMesh()->GetName() : FString();
			if (!(Name.StartsWith(TEXT("SM_Traffic_")) || Name.Contains(TEXT("Crowd"))) || Name.Contains(TEXT("_Wheel")) || (Args.Num() > 1 && !Name.Contains(Args[1])))
			{
				continue;
			}
			if (UStaticMesh* To = Registry->SwapRemade(It->GetStaticMesh(), bRemade))
			{
				It->EmptyOverrideMaterials();
				It->SetStaticMesh(To);
				Registry->ApplyRemadeMaterials(*It, To);
			}
		}
	}));

// =================================================================================================== data files

TSharedPtr<FJsonObject> UApexAssetRegistry::GetDataFile(const FString& FileName)
{
	using namespace ApexRegistryLocal;
	if (FileName.IsEmpty())
	{
		return nullptr;
	}
	FSidecar& Side = SidecarFor(this);
	if (const TSharedPtr<FJsonObject>* Cached = Side.DataCache.Find(FileName))
	{
		return *Cached;
	}

	// The JSON keys data files by their path under the group ("traffic.json", "vanta/car.json"); accept either form.
	const FDataFileRef* Ref = Side.DataFiles.Find(FileName);
	if (!Ref)
	{
		const FString Clean = FPaths::GetCleanFilename(FileName);
		for (const TPair<FString, FDataFileRef>& It : Side.DataFiles)
		{
			if (FPaths::GetCleanFilename(It.Key) == Clean)
			{
				Ref = &It.Value;
				break;
			}
		}
	}

	TArray<FString> Paths;
	if (Ref && !Ref->Staged.IsEmpty())
	{
		Paths.Add(FPaths::Combine(FPaths::ProjectContentDir(), Ref->Staged));
	}
	else
	{
		// No JSON entry (registry missing or an older importer): look for a staged copy by file name.
		TArray<FString> Found;
		const FString StagedRoot = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("NeonApex/Data/src"));
		IFileManager::Get().FindFilesRecursive(Found, *StagedRoot, *FPaths::GetCleanFilename(FileName), true, false, false);
		Found.Sort();
		Paths.Append(Found);
	}
#if WITH_EDITOR
	// Editor builds can read the source tree directly (packaged builds only have the staged copy).
	if (Ref && !Ref->Source.IsEmpty())
	{
		Paths.Add(FPaths::Combine(FPaths::ProjectDir(), TEXT(".."), TEXT("assets-src"), Ref->Source));
	}
#endif

	TSharedPtr<FJsonObject> Result;
	for (const FString& P : Paths)
	{
		if (IFileManager::Get().FileExists(*P))
		{
			Result = ParseJsonFile(P);
			if (Result.IsValid())
			{
				break;
			}
		}
	}
	if (!Result.IsValid())
	{
		UE_LOG(LogApex, Log, TEXT("ApexAssetRegistry: data file '%s' not found (%d candidate paths)."), *FileName, Paths.Num());
	}
	Side.DataCache.Add(FileName, Result);
	return Result;
}

bool UApexAssetRegistry::GetTrafficInfo(FName Vehicle, FApexTrafficVehicleInfo& Out)
{
	using namespace ApexRegistryLocal;
	if (Vehicle.IsNone())
	{
		return false;
	}
	// Accept "Sedan" as well as "SM_Traffic_Sedan".
	FString Base = Vehicle.ToString();
	if (!Base.StartsWith(TEXT("SM_Traffic_")))
	{
		Base = TEXT("SM_Traffic_") + Base;
	}
	const FName Key(*Base);
	FSidecar& Side = SidecarFor(this);
	if (const FApexTrafficVehicleInfo* Cached = Side.TrafficCache.Find(Key))
	{
		Out = *Cached;
		return true;
	}
	if (Side.TrafficMisses.Contains(Key))
	{
		return false;
	}

	FApexTrafficVehicleInfo Info;
	Info.Body = GetMesh(Key);
	if (!Info.Body)
	{
		Side.TrafficMisses.Add(Key);
		return false;
	}
	Info.Wheel = GetMesh(FName(*(Base + TEXT("_Wheel"))));
	Info.Wrecked = GetMesh(FName(*(Base + TEXT("_Wrecked"))));

	// Defaults from the body bounds (pivot on the ground at the wheelbase midpoint, +X forward), replaced by
	// traffic.json when it is there.
	const FBox B = Info.Body->GetBoundingBox();
	const float HalfBase = (float)B.GetExtent().X * 0.62f;
	const float HalfTrack = (float)B.GetExtent().Y * 0.72f;
	Info.WheelRadius = 33.f;
	const float Sx[4] = { 1.f, 1.f, -1.f, -1.f };   // FL, FR, RL, RR
	const float Sy[4] = { -1.f, 1.f, -1.f, 1.f };
	for (int32 W = 0; W < 4; ++W)
	{
		Info.WheelHubs[W] = FVector(Sx[W] * HalfBase, Sy[W] * HalfTrack, Info.WheelRadius);
	}

	bool bFromJson = false;
	const TSharedPtr<FJsonObject> Traffic = GetDataFile(TEXT("traffic.json"));
	const TSharedPtr<FJsonObject>* Vehicles = nullptr;
	const TSharedPtr<FJsonObject>* V = nullptr;
	if (Traffic.IsValid() && Traffic->TryGetObjectField(TEXT("vehicles"), Vehicles) && Vehicles && Vehicles->IsValid()
		&& (*Vehicles)->TryGetObjectField(Base, V) && V && V->IsValid())
	{
		bFromJson = true;
		double Radius = 0.0;
		if ((*V)->TryGetNumberField(TEXT("wheel_radius_cm"), Radius) && Radius > 1.0)
		{
			Info.WheelRadius = (float)Radius;
		}
		const TSharedPtr<FJsonObject>* Hubs = nullptr;
		if ((*V)->TryGetObjectField(TEXT("wheel_hubs_cm"), Hubs) && Hubs && Hubs->IsValid())
		{
			const TCHAR* HubNames[4] = { TEXT("FL"), TEXT("FR"), TEXT("RL"), TEXT("RR") };
			for (int32 W = 0; W < 4; ++W)
			{
				ReadVec3(*Hubs, HubNames[W], Info.WheelHubs[W]);
			}
		}
		const TArray<TSharedPtr<FJsonValue>>* Paints = nullptr;
		if ((*V)->TryGetArrayField(TEXT("paint_variants"), Paints) && Paints)
		{
			for (const TSharedPtr<FJsonValue>& P : *Paints)
			{
				const TSharedPtr<FJsonObject> PO = P.IsValid() ? P->AsObject() : nullptr;
				FString Hex;
				if (PO.IsValid() && PO->TryGetStringField(TEXT("base_hex"), Hex) && !Hex.IsEmpty())
				{
					Info.Paints.Add(HexToLinear(Hex));
				}
			}
		}
	}
	if (Info.Body->GetPathName().StartsWith(TEXT("/Game/NeonApex/Traffic/")))
	{
		if (const TArray<FLinearColor>* Real = RealPaints(Base)) { Info.Paints = *Real; }
	}
	if (Info.Paints.Num() == 0)
	{
		Info.Paints.Add(FLinearColor(0.8f, 0.8f, 0.82f));
	}
	if (!bFromJson)
	{
		UE_LOG(LogApex, Log, TEXT("ApexAssetRegistry: no traffic.json entry for %s; wheel hubs estimated from the body bounds."), *Base);
	}
	Side.TrafficCache.Add(Key, Info);
	Out = Info;
	return true;
}

// =================================================================================================== flags

namespace ApexWorldFlags
{
	bool UseImportedStartGantry(const UObject* Ctx)
	{
		return UApexAssetRegistry::Get(Ctx)->GetPiece(EApexPiece::StartGantry) != nullptr;
	}

	bool UseImportedTunnelPortals(const UObject* Ctx)
	{
		UApexAssetRegistry* R = UApexAssetRegistry::Get(Ctx);
		return R->GetPiece(EApexPiece::TunnelPortalIn) != nullptr && R->GetPiece(EApexPiece::TunnelPortalOut) != nullptr;
	}

	bool UseImportedPillars(const UObject* Ctx)
	{
		return UApexAssetRegistry::Get(Ctx)->GetPiece(EApexPiece::ElevatedPillar) != nullptr;
	}

	float GetWorldDensity()
	{
		using namespace ApexRegistryLocal;
		static bool bCommandLineRead = false;
		if (!bCommandLineRead)
		{
			bCommandLineRead = true;
			float Value = 1.f;
			if (FParse::Value(FCommandLine::Get(), TEXT("ApexWorldDensity="), Value))
			{
				CVarWorldDensity->Set(Value, ECVF_SetByCommandline);
				UE_LOG(LogApex, Log, TEXT("ApexWorld: density %.2f from -ApexWorldDensity="), Value);
			}
		}
		return FMath::Clamp(CVarWorldDensity.GetValueOnGameThread(), 0.05f, 4.f);
	}
}
