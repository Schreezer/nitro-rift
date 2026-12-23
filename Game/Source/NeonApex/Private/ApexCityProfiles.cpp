// NEON APEX — city generator profiles (docs/world-pass-plan.md §4, Agent B).
//
// 1. Profile tables: zones (frontage), rings (near/mid band), roof clutter, far towers and the neon palette.
//    Names are registry asset names; a name that is not imported simply drops out (procedural fallback).
// 2. The canyon profile stages: Solar Spire + heliostat field, power-line pylons, pipeline gantries, solar panel
//    fields and wind turbines. All procedural (no canyon meshes exist yet), all through the world context.
#include "ApexCityGenerator.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexTypes.h"
#include "Engine/StaticMesh.h"
#include "Components/StaticMeshComponent.h"
#include "Math/RotationMatrix.h"

// =================================================================================================== tables

namespace ApexCity
{
	namespace
	{
		using FNW = FNameWeight;

		TArray<FZoneProfile> MakeZones()
		{
			TArray<FZoneProfile> Z;
			Z.SetNum((int32)EZone::Num);

			// Street kit (environment_street): props face local +X (the road), pivot bottom centre. Nanite-only meshes
			// (bike rack full, clusters) are kept to the corner clusters: the Mac runtime is SM5 and draws their fallback.
			const TArray<FNW> DownProps = {
				FNW{ TEXT("SM_Prop_Bench"), 0.8f }, FNW{ TEXT("SM_Prop_TrashBin"), 1.f }, FNW{ TEXT("SM_Prop_VendingMachine"), 0.6f }, FNW{ TEXT("SM_Prop_Bollard"), 0.6f },
				FNW{ TEXT("SM_Prop_FireHydrant"), 0.3f }, FNW{ TEXT("SM_Street_Mailbox"), 0.5f }, FNW{ TEXT("SM_Street_ParkingMeter_Double"), 0.6f },
				FNW{ TEXT("SM_Street_ChargeBooth"), 0.5f }, FNW{ TEXT("SM_Street_SandwichBoard_A"), 0.5f }, FNW{ TEXT("SM_Street_PotPlant_Shrub"), 0.5f },
				FNW{ TEXT("SM_Street_UtilityCabinet"), 0.3f } };
			const TArray<FNW> OldProps = {
				FNW{ TEXT("SM_Prop_TrashBin"), 0.8f }, FNW{ TEXT("SM_Prop_FireHydrant"), 0.4f }, FNW{ TEXT("SM_Street_Mailbox"), 0.4f },
				FNW{ TEXT("SM_Street_ParkingMeter"), 0.6f }, FNW{ TEXT("SM_Street_UtilityCabinet"), 0.5f }, FNW{ TEXT("SM_Street_GarbageBag_A"), 0.6f },
				FNW{ TEXT("SM_Street_BoxPile"), 0.5f }, FNW{ TEXT("SM_Street_SandwichBoard_A"), 0.5f }, FNW{ TEXT("SM_Street_PotPlant_Shrub"), 0.5f },
				FNW{ TEXT("SM_Street_Dumpster_Closed"), 0.3f }, FNW{ TEXT("SM_Prop_VendingMachine"), 0.5f } };
			const TArray<FNW> Clusters = {
				FNW{ TEXT("SM_Street_Cluster_NoodleCorner"), 1.f }, FNW{ TEXT("SM_Street_Cluster_CafeTerrace"), 1.f }, FNW{ TEXT("SM_Street_Cluster_BusStop"), 0.8f },
				FNW{ TEXT("SM_Street_Cluster_MotoParking"), 1.f }, FNW{ TEXT("SM_Street_Cluster_BackAlley"), 0.6f } };
			const TArray<FNW> Bikes = {
				FNW{ TEXT("SM_Street_Motorbike_Cafe"), 1.f }, FNW{ TEXT("SM_Street_Motorbike_Cafe_B"), 1.f }, FNW{ TEXT("SM_Street_Motorbike_Sport"), 1.f },
				FNW{ TEXT("SM_Street_Bike_01"), 0.4f } };
			const TArray<FNW> Trees = { FNW{ TEXT("SM_Street_TreeA"), 1.f }, FNW{ TEXT("SM_Street_TreeB"), 1.f }, FNW{ TEXT("SM_Street_TreeC_Small"), 0.6f } };

			FZoneProfile& Down = Z[(int32)EZone::Downtown];
			Down.Label = TEXT("Downtown");
			Down.FacadeShare = 0.85f;
			Down.Facades = { FNW{ TEXT("SM_Env_FacBld_OfficeBlock"), 1.f }, FNW{ TEXT("SM_Env_FacBld_Tower16F"), 1.f }, FNW{ TEXT("SM_Env_FacBld_NeonArcade5F"), 0.8f },
				FNW{ TEXT("SM_Env_FacBld_Residential10F"), 0.6f }, FNW{ TEXT("SM_Env_FacBld_Shophouse4F"), 0.5f }, FNW{ TEXT("SM_Env_FacBld_CornerBuilding6F"), 0.3f } };
			Down.Backs = { FNW{ TEXT("SM_Env_Bld_TowerSlim01"), 1.f }, FNW{ TEXT("SM_Env_Bld_CurvedGlass01"), 0.6f }, FNW{ TEXT("SM_Env_Bld_TowerAngled01"), 0.6f }, FNW{ TEXT("SM_Env_Bld_MidriseWide01"), 0.8f }, FNW{ TEXT("SM_Env_Bld_BalconyStack01"), 0.6f } };
			Down.Props = DownProps;
			Down.PropsPer10m = 0.9f;
			Down.SignEveryM = FVector2D(10.f, 18.f);
			Down.PalmEveryM = 0.f;
			Down.LitBonus = 0.1f;
			Down.FallbackBackHeightM = FVector2D(40.f, 120.f);
			Down.FallbackFrontHeightM = FVector2D(14.f, 30.f);
			Down.SignsPerBack = 3;
			Down.Trees = Trees;
			Down.TreeEveryM = 16.f;
			Down.Stalls = { FNW{ TEXT("SM_Street_Kiosk"), 1.f }, FNW{ TEXT("SM_Street_BusShelter"), 0.8f }, FNW{ TEXT("SM_Street_CafeSet_Parasol"), 0.7f }, FNW{ TEXT("SM_Street_NoodleStand"), 0.4f } };
			Down.StallEveryM = 45.f;
			Down.Bikes = Bikes;
			Down.BikeRowEveryM = 70.f;
			Down.Planters = { FNW{ TEXT("SM_Street_Planter_Hedge_3m"), 1.f }, FNW{ TEXT("SM_Street_Hedge_2m"), 0.8f }, FNW{ TEXT("SM_Street_Planter_Flowers_3m"), 0.5f } };
			Down.PlanterEveryM = 28.f;
			Down.Clusters = Clusters;
			Down.ScreenChance = 0.45f;
			Down.bLanterns = true;    // neon lantern / festoon strings over the cross streets

			FZoneProfile& Docks = Z[(int32)EZone::Docks];
			Docks.Label = TEXT("Docks");
			Docks.FacadeShare = 0.75f;
			Docks.Facades = { FNW{ TEXT("SM_Env_FacBld_Warehouse3F"), 1.f }, FNW{ TEXT("SM_Env_FacBld_OfficeBlock"), 0.25f }, FNW{ TEXT("SM_Env_FacBld_Shophouse4F"), 0.2f } };
			Docks.Backs = { FNW{ TEXT("SM_Env_Bld_LowBlock01"), 1.f }, FNW{ TEXT("SM_Env_Bld_MidriseWide01"), 0.5f } };
			Docks.Props = { FNW{ TEXT("SM_Street_Dumpster_Open"), 0.8f }, FNW{ TEXT("SM_Street_Dumpster_Closed"), 0.6f }, FNW{ TEXT("SM_Prop_OilDrum"), 1.f }, FNW{ TEXT("SM_Prop_CrateStack"), 1.f },
				FNW{ TEXT("SM_Street_BoxPile"), 0.8f }, FNW{ TEXT("SM_Street_GarbageBag_A"), 0.6f }, FNW{ TEXT("SM_Street_UtilityCabinet"), 0.5f },
				FNW{ TEXT("SM_Prop_Bollard"), 0.6f }, FNW{ TEXT("SM_Prop_TrafficCone"), 0.4f } };
			Docks.PropsPer10m = 0.9f;
			Docks.SignEveryM = FVector2D(18.f, 30.f);
			Docks.bHoloPillars = false;
			Docks.FallbackFrontHeightM = FVector2D(9.f, 16.f);
			Docks.FallbackBackHeightM = FVector2D(12.f, 30.f);
			Docks.SignsPerBack = 1;
			Docks.Clusters = { FNW{ TEXT("SM_Street_Cluster_BackAlley"), 1.f }, FNW{ TEXT("SM_Street_Cluster_MotoParking"), 0.4f } };
			Docks.bUtilityPoles = true;
			Docks.Planters = { FNW{ TEXT("SM_Street_Hedge_2m"), 1.f } };
			Docks.PlanterEveryM = 90.f;
			Docks.ScreenChance = 0.05f;

			FZoneProfile& Market = Z[(int32)EZone::Market];
			Market.Label = TEXT("Market");
			Market.FacadeShare = 0.85f;
			Market.Facades = { FNW{ TEXT("SM_Env_FacBld_Shophouse4F"), 1.2f }, FNW{ TEXT("SM_Env_FacBld_NeonArcade5F"), 1.f }, FNW{ TEXT("SM_Env_FacBld_Residential10F"), 0.4f },
				FNW{ TEXT("SM_Env_FacBld_CornerBuilding6F"), 0.3f } };
			Market.Backs = { FNW{ TEXT("SM_Env_Bld_BalconyStack01"), 1.f }, FNW{ TEXT("SM_Env_Bld_LowBlock01"), 1.f }, FNW{ TEXT("SM_Env_Bld_MidriseL01"), 0.7f } };
			Market.Props = OldProps;
			Market.PropsPer10m = 1.2f;
			Market.SignEveryM = FVector2D(8.f, 14.f);
			Market.LitBonus = 0.05f;
			Market.bCables = true;
			Market.FallbackBackHeightM = FVector2D(16.f, 45.f);
			Market.SignsPerBack = 3;
			Market.Trees = { FNW{ TEXT("SM_Street_TreeC_Small"), 1.f } };
			Market.TreeEveryM = 32.f;
			Market.Stalls = { FNW{ TEXT("SM_Street_NoodleStand_Stools"), 1.2f }, FNW{ TEXT("SM_Street_NoodleStand"), 1.f }, FNW{ TEXT("SM_Street_Kiosk"), 0.6f },
				FNW{ TEXT("SM_Street_CafeSet_Parasol"), 0.5f } };
			Market.StallEveryM = 22.f;
			Market.Bikes = Bikes;
			Market.BikeRowEveryM = 40.f;
			Market.Planters = { FNW{ TEXT("SM_Street_Planter_Flowers_3m"), 1.f }, FNW{ TEXT("SM_Street_Hedge_2m"), 0.6f } };
			Market.PlanterEveryM = 50.f;
			Market.Clusters = { FNW{ TEXT("SM_Street_Cluster_NoodleCorner"), 1.2f }, FNW{ TEXT("SM_Street_Cluster_MotoParking"), 1.f }, FNW{ TEXT("SM_Street_Cluster_BackAlley"), 0.6f },
				FNW{ TEXT("SM_Street_Cluster_CafeTerrace"), 0.6f } };
			Market.bUtilityPoles = true;
			Market.bLanterns = true;
			Market.ScreenChance = 0.3f;

			FZoneProfile& Old = Z[(int32)EZone::OldTown];
			Old.Label = TEXT("OldTown");
			Old.FacadeShare = 0.75f;
			Old.Facades = { FNW{ TEXT("SM_Env_FacBld_Residential10F"), 1.f }, FNW{ TEXT("SM_Env_FacBld_Shophouse4F"), 0.8f }, FNW{ TEXT("SM_Env_FacBld_NeonArcade5F"), 0.5f },
				FNW{ TEXT("SM_Env_FacBld_OfficeBlock"), 0.4f }, FNW{ TEXT("SM_Env_FacBld_CornerBuilding6F"), 0.3f } };
			Old.Backs = { FNW{ TEXT("SM_Env_Bld_MidriseL01"), 1.f }, FNW{ TEXT("SM_Env_Bld_MidriseWide01"), 0.8f }, FNW{ TEXT("SM_Env_Bld_BalconyStack01"), 0.8f }, FNW{ TEXT("SM_Env_Bld_LowBlock01"), 0.8f }, FNW{ TEXT("SM_Env_Bld_TowerStepped01"), 0.4f } };
			Old.Props = OldProps;
			Old.PropsPer10m = 0.9f;
			Old.bCables = true;
			Old.Trees = Trees;
			Old.TreeEveryM = 22.f;
			Old.Planters = { FNW{ TEXT("SM_Street_Planter_Hedge_3m"), 1.f }, FNW{ TEXT("SM_Street_Planter_Flowers_3m"), 0.8f } };
			Old.PlanterEveryM = 40.f;
			Old.Stalls = { FNW{ TEXT("SM_Street_NoodleStand"), 1.f }, FNW{ TEXT("SM_Street_Kiosk"), 0.8f }, FNW{ TEXT("SM_Street_BusShelter"), 0.8f } };
			Old.StallEveryM = 65.f;
			Old.Bikes = Bikes;
			Old.BikeRowEveryM = 55.f;
			Old.Clusters = Clusters;
			Old.bUtilityPoles = true;
			Old.bLanterns = true;
			Old.ScreenChance = 0.2f;

			FZoneProfile& Strip = Z[(int32)EZone::Strip];
			Strip.Label = TEXT("Strip");
			Strip.FacadeShare = 0.15f;
			Strip.Facades = { FNW{ TEXT("SM_Env_FacBld_Shophouse4F"), 1.f } };
			Strip.Props = { FNW{ TEXT("SM_Prop_VendingMachine"), 0.6f }, FNW{ TEXT("SM_Prop_Bench"), 0.6f }, FNW{ TEXT("SM_Prop_TrashBin"), 0.8f }, FNW{ TEXT("SM_Prop_NewsStand"), 0.3f }, FNW{ TEXT("SM_Prop_OilDrum"), 0.5f }, FNW{ TEXT("SM_Prop_ParkedScooter"), 0.4f } };
			Strip.PropsPer10m = 0.6f;
			Strip.SignEveryM = FVector2D(14.f, 26.f);
			Strip.PalmEveryM = 20.f;
			Strip.bHoloPillars = false;
			Strip.bBackBuildings = false;
			Strip.FallbackFrontHeightM = FVector2D(6.f, 9.f);
			Strip.SignsPerBack = 1;

			Z[(int32)EZone::Solar].Label = TEXT("Solar");
			Z[(int32)EZone::Wild].Label = TEXT("Wild");
			return Z;
		}

		FStyleProfile MakeHarbor()
		{
			FStyleProfile P;
			FRingProfile Near;
			Near.MinM = 25.f;
			Near.MaxM = 120.f;
			Near.Buildings = { FNW{ TEXT("SM_Env_Bld_MidriseWide01"), 1.f }, FNW{ TEXT("SM_Env_Bld_MidriseL01"), 1.f }, FNW{ TEXT("SM_Env_Bld_LowBlock01"), 1.f }, FNW{ TEXT("SM_Env_Bld_BalconyStack01"), 0.8f },
				FNW{ TEXT("SM_Env_FacBld_OfficeBlock"), 0.6f }, FNW{ TEXT("SM_Env_FacBld_Residential10F"), 0.6f }, FNW{ TEXT("SM_Env_FacBld_Tower16F"), 0.5f }, FNW{ TEXT("SM_Env_FacBld_CornerBuilding6F"), 0.4f }, FNW{ TEXT("SM_Env_FacBld_Warehouse3F"), 0.2f } };
			Near.FallbackSizeM = FVector2D(20.f, 45.f);
			Near.FallbackHeightM = FVector2D(18.f, 60.f);
			FRingProfile Mid;
			Mid.MinM = 120.f;
			Mid.MaxM = 400.f;
			Mid.Buildings = { FNW{ TEXT("SM_Env_Bld_TowerStepped01"), 1.f }, FNW{ TEXT("SM_Env_Bld_BalconyStack01"), 0.8f }, FNW{ TEXT("SM_Env_Bld_CurvedGlass01"), 0.8f }, FNW{ TEXT("SM_Env_Bld_TowerAngled01"), 0.8f },
				FNW{ TEXT("SM_Env_Bld_MidriseWide01"), 0.7f }, FNW{ TEXT("SM_Env_Bld_MidriseL01"), 0.6f }, FNW{ TEXT("SM_Env_Bld_LowBlock01"), 0.4f } };
			Mid.FallbackSizeM = FVector2D(24.f, 46.f);
			Mid.FallbackHeightM = FVector2D(40.f, 130.f);
			FRingProfile Outer;
			Outer.MinM = 400.f;
			Outer.MaxM = 1200.f;
			Outer.Buildings = { FNW{ TEXT("SM_Env_Bld_TowerTall01"), 1.f }, FNW{ TEXT("SM_Env_Bld_TowerSlim01"), 1.f }, FNW{ TEXT("SM_Env_Bld_TowerTwist01"), 1.f }, FNW{ TEXT("SM_Env_Bld_TowerStepped01"), 0.5f },
				FNW{ TEXT("SM_Env_Bld_CurvedGlass01"), 0.4f }, FNW{ TEXT("SM_Env_Bld_TowerAngled01"), 0.4f } };
			Outer.FallbackSizeM = FVector2D(28.f, 50.f);
			Outer.FallbackHeightM = FVector2D(80.f, 230.f);
			P.Rings = { Near, Mid, Outer };
			P.NearBuildings = 450;
			P.NearMaxM = 1200.f;
			P.FarTowers = 1000;
			P.FarRingM = FVector2D(1200.f, 2500.f);
			P.FallbackNearBuildings = 420;
			P.FallbackFarBuildings = 260;
			P.StreetLightEveryM = 30.f;
			P.LapLightEveryM = 50.f;
			P.BoardEveryM = 260.f;
			return P;
		}

		FStyleProfile MakeCanyon()
		{
			FStyleProfile P;
			FRingProfile Town;
			Town.MinM = 25.f;
			Town.MaxM = 400.f;
			Town.Buildings = { FNW{ TEXT("SM_Env_Bld_LowBlock01"), 1.f }, FNW{ TEXT("SM_Env_Bld_MidriseWide01"), 0.3f }, FNW{ TEXT("SM_Env_FacBld_Warehouse3F"), 0.5f }, FNW{ TEXT("SM_Env_FacBld_Shophouse4F"), 0.4f } };
			Town.FallbackSizeM = FVector2D(14.f, 30.f);
			Town.FallbackHeightM = FVector2D(6.f, 18.f);
			P.Rings = { Town };
			P.NearBuildings = 40;
			P.NearMaxM = 400.f;
			P.FarTowers = 0;
			P.FallbackNearBuildings = 40;
			P.FallbackFarBuildings = 0;
			P.StreetLightEveryM = 35.f;
			P.LapLightEveryM = 80.f;
			P.BoardEveryM = 190.f;
			return P;
		}
	}

	const FZoneProfile& GetZoneProfile(EZone Zone)
	{
		static const TArray<FZoneProfile> Zones = MakeZones();
		return Zones[FMath::Clamp((int32)Zone, 0, Zones.Num() - 1)];
	}

	const FStyleProfile& GetStyleProfile(bool bHarbor)
	{
		static const FStyleProfile Harbor = MakeHarbor();
		static const FStyleProfile Canyon = MakeCanyon();
		return bHarbor ? Harbor : Canyon;
	}

	const TArray<FNameWeight>& GetRoofProps()
	{
		// environment_rooftops; when none of these is imported the generator falls back to the RoofProp piece.
		static const TArray<FNameWeight> List = {
			FNW{ TEXT("SM_Roof_HVAC_A"), 1.f }, FNW{ TEXT("SM_Roof_HVAC_D"), 1.f }, FNW{ TEXT("SM_Roof_HVAC_F"), 0.7f }, FNW{ TEXT("SM_Roof_Vent_Mushroom"), 0.6f },
			FNW{ TEXT("SM_Roof_Vent_Turbine"), 0.6f }, FNW{ TEXT("SM_Roof_WaterTankWood_A"), 0.9f }, FNW{ TEXT("SM_Roof_WaterTankSteel_A"), 0.6f },
			FNW{ TEXT("SM_Roof_CoolingTower_Box"), 0.4f }, FNW{ TEXT("SM_Roof_SatDish_SmallCluster"), 0.6f }, FNW{ TEXT("SM_Roof_AntennaMast_B"), 0.5f },
			FNW{ TEXT("SM_Roof_ExhaustStack_A"), 0.4f }, FNW{ TEXT("SM_Roof_SolarArray"), 0.3f } };
		return List;
	}

	const TArray<FNameWeight>& GetRoofClusters()
	{
		static const TArray<FNameWeight> List = {
			FNW{ TEXT("SM_Roof_Cluster_A_OldQuarter"), 1.f }, FNW{ TEXT("SM_Roof_Cluster_B_Telecom"), 1.f }, FNW{ TEXT("SM_Roof_Cluster_C_Plant"), 1.f },
			FNW{ TEXT("SM_Roof_Cluster_D_Billboard"), 0.8f } };
		return List;
	}

	const TArray<FNameWeight>& GetWallScreens()
	{
		static const TArray<FNameWeight> List = {
			FNW{ TEXT("SM_Screen_Wall16x9_S"), 1.f }, FNW{ TEXT("SM_Screen_Portrait_S"), 1.f }, FNW{ TEXT("SM_Screen_Wall16x9_L"), 0.5f } };
		return List;
	}

	bool GetFacadeRoof(const FName& Name, FFacadeRoof& Out)
	{
		// Data/src/environment_facades/<Name>_placement.json: footprint (front along +X from the front-left corner,
		// depth to -Y), roof slab at floors x 400 cm, stair hut (door-face centre, body 3.1 m behind it) and vents.
		// Avoid = (x, y, radius) in the building's local frame.
		struct FRow
		{
			const TCHAR* Name;
			float W;
			float D;
			float RoofZ;
			FVector Avoid[4];
			bool bChamferRight;
		};
		static const FRow Rows[] = {
			{ TEXT("SM_Env_FacBld_CornerBuilding6F"), 1600.f, 1600.f, 2400.f, { FVector(400.f, -1150.f, 340.f), FVector(1000.f, -1100.f, 170.f), FVector::ZeroVector, FVector::ZeroVector }, true },
			{ TEXT("SM_Env_FacBld_NeonArcade5F"), 1200.f, 1200.f, 2000.f, { FVector(900.f, -950.f, 340.f), FVector(400.f, -800.f, 170.f), FVector::ZeroVector, FVector::ZeroVector }, false },
			{ TEXT("SM_Env_FacBld_OfficeBlock"), 2000.f, 1600.f, 3200.f, { FVector(1500.f, -1150.f, 340.f), FVector(300.f, -1100.f, 170.f), FVector(700.f, -1100.f, 170.f), FVector(1100.f, -1100.f, 170.f) }, false },
			{ TEXT("SM_Env_FacBld_Residential10F"), 1600.f, 1200.f, 4000.f, { FVector(1200.f, -900.f, 340.f), FVector(400.f, -800.f, 170.f), FVector::ZeroVector, FVector::ZeroVector }, false },
			{ TEXT("SM_Env_FacBld_Shophouse4F"), 800.f, 1200.f, 1600.f, { FVector(550.f, -900.f, 340.f), FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector }, false },
			{ TEXT("SM_Env_FacBld_Tower16F"), 1200.f, 1200.f, 6400.f, { FVector(800.f, -950.f, 340.f), FVector(300.f, -800.f, 170.f), FVector::ZeroVector, FVector::ZeroVector }, false },
			{ TEXT("SM_Env_FacBld_Warehouse3F"), 2400.f, 1600.f, 1200.f, { FVector(2100.f, -1050.f, 340.f), FVector(600.f, -1100.f, 170.f), FVector(1200.f, -1100.f, 170.f), FVector(1800.f, -1100.f, 170.f) }, false },
		};
		for (const FRow& R : Rows)
		{
			if (Name != FName(R.Name))
			{
				continue;
			}
			Out = FFacadeRoof();
			Out.Size = FVector2D(R.W, R.D);
			Out.RoofZ = R.RoofZ;
			Out.bChamferRight = R.bChamferRight;
			for (const FVector& A : R.Avoid)
			{
				if (A.Z > 0.f)
				{
					Out.Avoid.Add(A);
				}
			}
			return true;
		}
		return false;
	}

	const TArray<FNameWeight>& GetFarTowers()
	{
		static const TArray<FNameWeight> List = {
			FNW{ TEXT("SM_Env_Bld_TowerTall01"), 1.f }, FNW{ TEXT("SM_Env_Bld_TowerSlim01"), 1.f }, FNW{ TEXT("SM_Env_Bld_TowerTwist01"), 1.f },
			FNW{ TEXT("SM_Env_Bld_TowerStepped01"), 1.f }, FNW{ TEXT("SM_Env_Bld_TowerAngled01"), 0.8f }, FNW{ TEXT("SM_Env_Bld_CurvedGlass01"), 0.8f },
			FNW{ TEXT("SM_Env_Bld_BalconyStack01"), 0.5f }, FNW{ TEXT("SM_Env_Bld_MidriseWide01"), 0.3f } };
		return List;
	}

	bool IsFlatRoofBuilding(const FName& Name)
	{
		static const FName Flat[] = { FName(TEXT("SM_Env_Bld_MidriseWide01")), FName(TEXT("SM_Env_Bld_MidriseL01")), FName(TEXT("SM_Env_Bld_LowBlock01")), FName(TEXT("SM_Env_Bld_BalconyStack01")) };
		for (const FName& F : Flat)
		{
			if (Name == F)
			{
				return true;
			}
		}
		return Name.ToString().StartsWith(TEXT("SM_Env_FacBld_"));
	}

	int32 NumSignColors()
	{
		return 7;
	}

	FLinearColor SignColor(int32 Index)
	{
		static const FLinearColor Colors[] = {
			FLinearColor(0.1f, 0.9f, 1.f),     // cyan
			FLinearColor(1.f, 0.17f, 0.84f),   // magenta
			FLinearColor(0.48f, 0.24f, 1.f),   // violet
			FLinearColor(1.f, 0.69f, 0.f),     // amber
			FLinearColor(1.f, 0.13f, 0.13f),   // red
			FLinearColor(0.91f, 0.96f, 1.f),   // white
			FLinearColor(0.2f, 1.f, 0.45f),    // green
		};
		return Colors[FMath::Abs(Index) % UE_ARRAY_COUNT(Colors)];
	}
}

// =================================================================================================== canyon profile

namespace ApexCityCanyon
{
	inline FVector To3(const FVector2D& V, float Z = 0.f) { return FVector(V.X, V.Y, Z); }
	inline FVector2D To2(const FVector& V) { return FVector2D(V.X, V.Y); }
	inline FVector2D Flat(const FVector& V) { return FVector2D(V.X, V.Y).GetSafeNormal(); }
	inline FVector2D Rot90(const FVector2D& V) { return FVector2D(-V.Y, V.X); }
	inline float Len2(const FVector2D& V) { return (float)V.Size(); }

	/** Unit vector toward the sun (the theme's azimuth is the direction the light travels toward). */
	inline FVector ToSun(const FApexTrackTheme& T)
	{
		const float El = FMath::DegreesToRadians(FMath::Clamp(T.SunElevationDeg, 2.f, 89.f));
		const float Az = FMath::DegreesToRadians(T.SunAzimuthDeg);
		const FVector Travel(FMath::Cos(El) * FMath::Cos(Az), FMath::Cos(El) * FMath::Sin(Az), -FMath::Sin(El));
		return -Travel;
	}
}

void FApexCityGenerator::BuildSolarSpire(const FVector& Site)
{
	using namespace ApexCityCanyon;
	const FVector2D C2 = To2(Site);
	const float G = (float)Site.Z;
	const FVector Up = FVector::UpVector;
	const FStyle Struct{ EApexWorldLayer::SetPiece, false, true, 0.f, true, 0 };
	const FStyle Glow{ EApexWorldLayer::SetPiece, false, false, 0.f, true, 0 };

	// The authored power tower (environment/canyon/solar), 1.3x: 181 m to the beacon, receiver at 147 m. FApexCanyonKit adds
	// the heliostats, the PV rows and the power line around it; the procedural versions below only without the group.
	if (UStaticMesh* TowerMesh = Reg ? Reg->GetMesh(FName(TEXT("SM_Canyon_SolarTower"))) : nullptr)
	{
		const float S = 1.3f;
		float GLow = G;
		for (int32 K = 0; K < 8; ++K)
		{
			GLow = FMath::Min(GLow, Query->GroundHeight(C2 + FVector2D(FMath::Cos(K * UE_PI / 4.f), FMath::Sin(K * UE_PI / 4.f)) * 4000.f));
		}
		FApexDrawKey Key;
		Key.Mesh = TowerMesh;
		Key.Group = FName(TEXT("environment_canyon_solar"));
		Key.Layer = EApexWorldLayer::SetPiece;
		FApexInstanceDesc Inst;
		Inst.Xform = FTransform(FRotator(0.f, 90.f, 0.f), To3(C2, GLow - 20.f), FVector(S));
		Sink->Add(Key, Inst);
		++Result.Instances;
		Light(To3(C2, GLow + 11325.f * S), FLinearColor(1.f, 0.62f, 0.12f), 30000.f, 15000.f, 3);
		Anchors->LandmarkLocation = To3(C2, G);
		Anchors->LandmarkHeight = 13940.f * S;
		Claim(C2, 6000.f);
		FObb Ob;
		Ob.C = C2;
		Ob.AX = FVector2D(1.f, 0.f);
		Ob.Half = FVector2D(6000.f, 6000.f);
		AddObb(Ob);
		++Result.Buildings;
		return;
	}

	// Power tower: tapered concrete shaft, service platforms, the glowing receiver drum, a mast and a beacon.
	Kit->AddCylinder(IApexProceduralKit::Concrete, To3(C2, G - 300.f + 3300.f), Up, 2400.f, 6600.f, false);
	Kit->AddCylinder(IApexProceduralKit::Concrete, To3(C2, G + 6300.f + 5800.f), Up, 1800.f, 11600.f, false);
	for (const float Pz : { 9000.f, 14500.f })
	{
		Cylinder(CM_Steel, To3(C2, G + Pz), Up, 2600.f, 150.f, Struct);
	}
	const float RecvBot = G + 17500.f;
	Cylinder(CM_Dark, To3(C2, RecvBot - 100.f), Up, 2600.f, 200.f, Struct);
	Cylinder(CM_Receiver, To3(C2, RecvBot + 1500.f), Up, 2400.f, 3000.f, Glow);
	Cylinder(CM_Dark, To3(C2, RecvBot + 3100.f), Up, 2600.f, 200.f, Struct);
	Cylinder(CM_Steel, To3(C2, RecvBot + 3500.f), Up, 1400.f, 600.f, Struct);
	Cylinder(CM_Dark, To3(C2, RecvBot + 4800.f), Up, 120.f, 2000.f, Struct);
	Ball(CM_Beacon, To3(C2, RecvBot + 5850.f), 220.f, Glow);
	const FVector Receiver = To3(C2, RecvBot + 1500.f);
	Light(Receiver, FLinearColor(1.f, 0.62f, 0.12f), 30000.f, 15000.f, 3);
	Anchors->LandmarkLocation = To3(C2, G);
	Anchors->LandmarkHeight = RecvBot + 5900.f - G;
	Claim(C2, 3000.f);
	{
		FObb O;
		O.C = C2;
		O.AX = FVector2D(1.f, 0.f);
		O.Half = FVector2D(1500.f, 1500.f);
		AddObb(O);
	}
	++Result.Buildings;

	// Heliostat field: mirror boxes in rings at 150..450 m, each tilted to bounce the sun into the receiver.
	const FVector Sun = ToSun(LayoutPtr->Theme);
	const FStyle Mirror{ EApexWorldLayer::Mid, false, false, 250000.f, false, 0 };
	const int32 Target = FMath::RoundToInt(3500 * DensityScale);
	const float Pitch = 1150.f;
	int32 Count = 0;
	for (float R = 15000.f; R <= 45000.f && Count < Target; R += Pitch)
	{
		const int32 N = FMath::FloorToInt(2.f * UE_PI * R / Pitch);
		const float Phase = Stream.FRandRange(0.f, 2.f * UE_PI);
		for (int32 J = 0; J < N && Count < Target; ++J)
		{
			const float A = Phase + 2.f * UE_PI * J / N;
			const FVector2D P = C2 + FVector2D(FMath::Cos(A), FMath::Sin(A)) * R;
			if (!Terrain.IsInside(P) || FieldDist(P) < 2500.f || Query->InWater(P, 0.f))
			{
				continue;
			}
			if (FieldDist(P) < 6000.f && Query->RoadClearance(P, 3000.f) < 1200.f)
			{
				continue;
			}
			const float Gp = Query->GroundHeight(P);
			if (FMath::Abs(Query->GroundHeight(P + FVector2D(500.f, 0.f)) - Gp) > 200.f || FMath::Abs(Query->GroundHeight(P + FVector2D(0.f, 500.f)) - Gp) > 200.f)
			{
				continue;
			}
			const FVector M = To3(P, Gp + 260.f);
			if (!AirClear(M, 400.f) || Query->IsOccupied(P))
			{
				continue;
			}
			const FVector ToRecv = (Receiver - M).GetSafeNormal();
			FVector Normal = (Sun + ToRecv).GetSafeNormal();
			if (Normal.Z < 0.15f)
			{
				Normal = (Normal + Up * 0.3f).GetSafeNormal();
			}
			FVector XAxis = FVector::CrossProduct(Up, Normal).GetSafeNormal();
			if (XAxis.IsNearlyZero())
			{
				XAxis = FVector::ForwardVector;
			}
			float CD[ApexWorldCD::Num] = { 1.f, 1.f, 1.f, 1.f, 0.f, 0.f, 0.3f, 0.f };
			CD[ApexWorldCD::Phase] = Stream.FRand();
			Box(CM_Mirror, M, XAxis, Normal, FVector(500.f, 400.f, 12.f), Mirror, CD);
			if ((Count & 3) == 0)
			{
				Claim(P, 500.f);
			}
			++Count;
		}
	}
	Result.Props += Count;
}

void FApexCityGenerator::BuildPylon(const FVector& Base, const FVector2D& Along, float Height)
{
	using namespace ApexCityCanyon;
	const FStyle St{ EApexWorldLayer::Mid, false, true, 150000.f, true, 0 };
	const FVector A = To3(Along);
	const FVector P = To3(Rot90(Along));
	const FVector Up = FVector::UpVector;
	const float Waist = Height - 1000.f;
	auto Corner = [&](float Half, float Z, int32 I, int32 J)
	{
		return Base + A * (Half * I) + P * (Half * J) + Up * Z;
	};
	const int32 Sx[4] = { -1, 1, 1, -1 };
	const int32 Sy[4] = { -1, -1, 1, 1 };
	for (int32 K = 0; K < 4; ++K)
	{
		Beam(CM_Steel, Corner(450.f, 0.f, Sx[K], Sy[K]), Corner(120.f, Waist, Sx[K], Sy[K]), 30.f, St);
	}
	for (const float F : { 0.33f, 0.66f })
	{
		const float Z = Waist * F;
		const float Half = FMath::Lerp(450.f, 120.f, F);
		for (int32 K = 0; K < 4; ++K)
		{
			Beam(CM_Steel, Corner(Half, Z, Sx[K], Sy[K]), Corner(Half, Z, Sx[(K + 1) % 4], Sy[(K + 1) % 4]), 20.f, St);
		}
	}
	// X bracing on the two faces that look along the line.
	for (int32 Face = -1; Face <= 1; Face += 2)
	{
		for (const FVector2D Lv : { FVector2D(0.f, 0.33f), FVector2D(0.33f, 0.66f) })
		{
			const float Z0 = Waist * (float)Lv.X;
			const float Z1 = Waist * (float)Lv.Y;
			const float H0 = FMath::Lerp(450.f, 120.f, (float)Lv.X);
			const float H1 = FMath::Lerp(450.f, 120.f, (float)Lv.Y);
			Beam(CM_Steel, Corner(H0, Z0, Face, -1), Corner(H1, Z1, Face, 1), 16.f, St);
			Beam(CM_Steel, Corner(H0, Z0, Face, 1), Corner(H1, Z1, Face, -1), 16.f, St);
		}
	}
	Beam(CM_Steel, Base + Up * Waist, Base + Up * Height, 40.f, St);
	Beam(CM_Steel, Base + Up * Waist - P * 800.f, Base + Up * Waist + P * 800.f, 40.f, St);
	Beam(CM_Steel, Base + Up * (Height - 500.f) - P * 500.f, Base + Up * (Height - 500.f) + P * 500.f, 30.f, St);
	Ball(CM_Beacon, Base + Up * (Height + 60.f), 90.f, FStyle{ EApexWorldLayer::Mid, false, false, 0.f, false, 0 });
}

void FApexCityGenerator::BuildPylons()
{
	using namespace ApexCityCanyon;
	if (Reg && Reg->GetMesh(FName(TEXT("SM_Canyon_Pylon"))))
	{
		return;   // FApexCanyonKit strings the authored line
	}
	const float D0 = CtrlD(15);
	const float D1 = CtrlD(36);
	if (D0 < 0.f || D1 <= D0)
	{
		return;
	}
	const FApexTrackRoad& Main = TrackPtr->GetRoad(0);
	const FStyle Wire{ EApexWorldLayer::Mid, false, false, 120000.f, false, 0 };
	const float Spacing = 14000.f;
	const int32 Steps = FMath::FloorToInt((D1 - D0) / Spacing);
	// The line swaps sides twice, so its conductors cross the road (at 25 m or more, never near a jump/roll).
	const int32 Flip1 = Steps / 3;
	const int32 Flip2 = (2 * Steps) / 3;
	float Side = 1.f;
	bool bHavePrev = false;
	FVector PrevAttach[3];
	int32 Count = 0;
	for (int32 K = 0; K <= Steps; ++K)
	{
		const float D = D0 + K * Spacing;
		const int32 I = FMath::Clamp(FMath::RoundToInt(D / FMath::Max(Main.Spacing, 1.f)), 0, Main.Samples.Num() - 1);
		const FApexTrackSample& S = Main.Samples[I];
		bool bFlip = (K == Flip1 || K == Flip2) && K > 0;
		if (bFlip && Query->NearTrackFeature(0, D - Spacing * 0.5f, 15000.f))
		{
			bFlip = false;
		}
		if (bFlip)
		{
			Side = -Side;
		}
		const FVector2D P2 = To2(S.Location);
		const FVector2D R2 = Flat(S.Right);
		const FVector2D F2 = Flat(S.Forward);
		const FVector2D Pos = P2 + R2 * (Side * (S.HalfWidth + WallT + 4000.f + Stream.FRandRange(0.f, 1500.f)));
		const float G = Query->GroundHeight(Pos);
		const float H = 4000.f + Stream.FRandRange(0.f, 600.f);
		if (!Terrain.IsInside(Pos) || Query->RoadClearance(Pos, 3000.f) < 2000.f || Query->IsOccupied(Pos) || !AirClear(To3(Pos, G + 2000.f), 1500.f))
		{
			bHavePrev = false;
			continue;
		}
		const FVector Base = To3(Pos, G);
		BuildPylon(Base, F2, H);
		Claim(Pos, 800.f);
		const FVector Attach[3] = { Base + To3(Rot90(F2)) * -750.f + FVector(0.f, 0.f, H - 1050.f), Base + To3(Rot90(F2)) * 750.f + FVector(0.f, 0.f, H - 1050.f), Base + FVector(0.f, 0.f, H - 520.f) };
		if (bHavePrev)
		{
			// Lowest conductor point over the road must stay 25 m up and out of every flight envelope.
			bool bSpanOk = true;
			for (int32 C = 0; C < 3 && bSpanOk; ++C)
			{
				for (int32 T = 1; T < 8; ++T)
				{
					const float U = T / 8.f;
					const FVector Pt = FMath::Lerp(PrevAttach[C], Attach[C], U) - FVector(0.f, 0.f, 300.f * 4.f * U * (1.f - U));
					int32 SeedIdx = INDEX_NONE;
					const float Fd = FieldDist(To2(Pt), &SeedIdx);
					if (SeedIdx != INDEX_NONE && Fd < 500.f && (float)Pt.Z < Seeds[SeedIdx].Z + 2500.f)
					{
						bSpanOk = false;
					}
					if (!AirClear(Pt, 200.f))
					{
						bSpanOk = false;
					}
				}
			}
			if (bSpanOk)
			{
				for (int32 C = 0; C < 3; ++C)
				{
					Catenary(CM_Dark, PrevAttach[C], Attach[C], 300.f, 6, 8.f, Wire);
				}
			}
		}
		for (int32 C = 0; C < 3; ++C)
		{
			PrevAttach[C] = Attach[C];
		}
		bHavePrev = true;
		++Count;
	}
	Result.Props += Count;
}

void FApexCityGenerator::BuildPipeGantries()
{
	using namespace ApexCityCanyon;
	if (Reg && Reg->HasGroup(FName(TEXT("environment_canyon_solar"))))
	{
		return;   // box-and-cylinder stand-ins: they sat in front of the authored cliffs and the Ember arch
	}
	const FApexTrackRoad& Main = TrackPtr->GetRoad(0);
	const float Lap = Main.Length;
	TArray<int32> Cands;
	const int32 Step = FMath::Max(1, FMath::RoundToInt(2000.f / FMath::Max(Main.Spacing, 1.f)));
	for (int32 I = 0; I < Main.Samples.Num(); I += Step)
	{
		const FApexTrackSample& S = Main.Samples[I];
		if (!S.bRoad || S.bTunnel || FMath::Abs(S.Curvature) > 1.f / 40000.f || FMath::Min(S.Distance, Lap - S.Distance) < 30000.f)
		{
			continue;
		}
		if (ZoneAt(0, I) != ApexCity::EZone::Wild || Query->NearTrackFeature(0, S.Distance, 10000.f))
		{
			continue;
		}
		const FVector2D P2 = To2(S.Location);
		const FVector2D R2 = Flat(S.Right);
		bool bGrade = true;
		for (int32 Sd = -1; Sd <= 1; Sd += 2)
		{
			bGrade &= FMath::Abs(Query->GroundHeight(P2 + R2 * (Sd * (S.HalfWidth + 800.f))) - (float)S.Location.Z) < 300.f;
		}
		if (bGrade)
		{
			Cands.Add(I);
		}
	}
	for (int32 K = Cands.Num() - 1; K > 0; --K)
	{
		Cands.Swap(K, Stream.RandRange(0, K));
	}
	const FStyle St{ EApexWorldLayer::Mid, true, true, 0.f, true, 0 };
	const FStyle Pipe{ EApexWorldLayer::Mid, false, true, 0.f, true, 0 };
	const FStyle Glow{ EApexWorldLayer::Mid, false, false, 0.f, true, 0 };
	const FVector Up = FVector::UpVector;
	TArray<float> Built;
	for (const int32 I : Cands)
	{
		if (Built.Num() >= 2)
		{
			break;
		}
		const FApexTrackSample& S = Main.Samples[I];
		bool bFar = true;
		for (const float Bd : Built)
		{
			const float Dd = FMath::Abs(Bd - S.Distance);
			bFar &= FMath::Min(Dd, Lap - Dd) > 80000.f;
		}
		if (!bFar)
		{
			continue;
		}
		const FVector2D P2 = To2(S.Location);
		const FVector2D R2 = Flat(S.Right);
		const FVector2D F2 = Flat(S.Forward);
		const float RoadZ = (float)S.Location.Z;
		const float TrussZ = RoadZ + 1300.f;
		const float Off = S.HalfWidth + WallT + 600.f;
		bool bClear = true;
		for (float L = -Off - 500.f; L <= Off + 500.f; L += 400.f)
		{
			bClear &= AirClear(To3(P2 + R2 * L, TrussZ + 150.f), 300.f);
		}
		for (int32 Sd = -1; Sd <= 1 && bClear; Sd += 2)
		{
			bClear &= !Query->IsOccupied(P2 + R2 * (Sd * Off));
		}
		if (!bClear)
		{
			continue;
		}
		// Towers.
		for (int32 Sd = -1; Sd <= 1; Sd += 2)
		{
			const FVector2D T = P2 + R2 * (Sd * Off);
			const float G = Query->GroundHeight(T);
			for (int32 Cx = -1; Cx <= 1; Cx += 2)
			{
				for (int32 Cy = -1; Cy <= 1; Cy += 2)
				{
					const FVector2D Leg = T + F2 * (Cx * 150.f) + R2 * (Cy * 150.f);
					Box(CM_Steel, To3(Leg, (G + TrussZ + 250.f) * 0.5f), To3(F2), Up, FVector(40.f, 40.f, TrussZ + 250.f - G), St);
				}
			}
			for (float Z = G + 400.f; Z < TrussZ; Z += 450.f)
			{
				Beam(CM_Steel, To3(T - F2 * 150.f - R2 * 150.f, Z), To3(T + F2 * 150.f + R2 * 150.f, Z + 400.f), 14.f, Pipe);
			}
			Claim(T, 500.f);
			// Pipes drop to tanks beside the tower.
			const FVector2D Tank = T + R2 * (Sd * 2500.f);
			const float Gt = Query->GroundHeight(Tank);
			if (!Query->IsOccupied(Tank) && Query->RoadClearance(Tank, 2000.f) > 1200.f)
			{
				Cylinder(CM_White, To3(Tank, Gt + 600.f), Up, 900.f, 1200.f, St);
				Beam(CM_Steel, To3(T, TrussZ + 260.f), To3(T + R2 * (Sd * 2050.f), TrussZ + 260.f), 90.f, Pipe);
				Beam(CM_Steel, To3(T + R2 * (Sd * 2050.f), TrussZ + 260.f), To3(T + R2 * (Sd * 2050.f), Gt + 1200.f), 90.f, Pipe);
				Claim(Tank, 600.f);
			}
		}
		// Truss and pipes across the road (clearance >= 12 m).
		const FVector2D LA = P2 - R2 * (Off + 200.f);
		const FVector2D LB = P2 + R2 * (Off + 200.f);
		for (const float Fo : { -150.f, 150.f })
		{
			Beam(CM_Steel, To3(LA + F2 * Fo, TrussZ), To3(LB + F2 * Fo, TrussZ), 40.f, Pipe);
			Beam(CM_Steel, To3(LA + F2 * Fo, TrussZ + 220.f), To3(LB + F2 * Fo, TrussZ + 220.f), 30.f, Pipe);
		}
		const float Dia[3] = { 120.f, 90.f, 60.f };
		for (int32 Pp = 0; Pp < 3; ++Pp)
		{
			const FVector2D O = F2 * (-120.f + Pp * 120.f);
			const FVector2D Mid = (LA + LB) * 0.5f + O;
			Cylinder(Pp == 1 ? CM_White : CM_Steel, To3(Mid, TrussZ + 250.f + Dia[Pp] * 0.5f), To3(R2), Dia[Pp], Len2(LB - LA), Pipe);
		}
		for (int32 Hz = -1; Hz <= 1; ++Hz)
		{
			const FVector P = To3(P2 + R2 * (Hz * Off * 0.6f), TrussZ - 40.f);
			Ball(CM_NeonAmber, P, 50.f, Glow);
		}
		Light(To3(P2, TrussZ - 100.f), FLinearColor(1.f, 0.6f, 0.1f), 2500.f, 2000.f, 2);
		Built.Add(S.Distance);
		Result.Props += 1;
	}
}

void FApexCityGenerator::BuildSolarFields()
{
	using namespace ApexCityCanyon;
	if (Reg && Reg->GetMesh(FName(TEXT("SM_Canyon_PVRow_20m"))))
	{
		return;   // FApexCanyonKit lays out the authored PV rows
	}
	const int32 Target = FMath::RoundToInt(6000 * DensityScale);
	if (Target <= 0 || !Terrain.bIsValid)
	{
		return;
	}
	const FVector Sun = ToSun(LayoutPtr->Theme);
	FVector2D Face = FVector2D(Sun.X, Sun.Y).GetSafeNormal();
	if (Face.IsNearlyZero())
	{
		Face = FVector2D(1.f, 0.f);
	}
	const FVector2D Row = Rot90(Face);
	const float Tilt = FMath::DegreesToRadians(25.f);
	const FVector PanelN = (FVector::UpVector * FMath::Cos(Tilt) + To3(Face) * FMath::Sin(Tilt)).GetSafeNormal();
	const FStyle St{ EApexWorldLayer::Mid, false, false, 160000.f, false, 0 };

	struct FCell
	{
		FVector2D C;
		float Key;
	};
	TArray<FCell> Cells;
	const float Cell = 4000.f;
	for (float Y = (float)Terrain.Min.Y + 3000.f; Y < (float)Terrain.Max.Y - 3000.f; Y += Cell)
	{
		for (float X = (float)Terrain.Min.X + 3000.f; X < (float)Terrain.Max.X - 3000.f; X += Cell)
		{
			const FVector2D C(X, Y);
			const float D = FieldDist(C);
			if (D < 15000.f || D > 60000.f || Query->IsOccupied(C))
			{
				continue;
			}
			if (bHasLandmark && Len2(C - To2(LandmarkPos)) < 48000.f)
			{
				continue;   // the heliostat field
			}
			const float G = Query->GroundHeight(C);
			float Lo = G;
			float Hi = G;
			for (int32 I = -1; I <= 1; I += 2)
			{
				for (int32 J = -1; J <= 1; J += 2)
				{
					const float Gc = Query->GroundHeight(C + FVector2D(I * 1800.f, J * 1800.f));
					Lo = FMath::Min(Lo, Gc);
					Hi = FMath::Max(Hi, Gc);
				}
			}
			if (Hi - Lo > 250.f)
			{
				continue;
			}
			// Loop interior (the Solar zone) first.
			Cells.Add({ C, (InLoop(C) ? 0.f : 1.f) + Stream.FRand() * 0.5f });
		}
	}
	Cells.Sort([](const FCell& A, const FCell& B) { return A.Key < B.Key; });
	int32 Count = 0;
	for (const FCell& Cl : Cells)
	{
		if (Count >= Target)
		{
			break;
		}
		FObb O;
		O.C = Cl.C;
		O.AX = Row;
		O.Half = FVector2D(1900.f, 1900.f);
		if (!ObbFree(O, 300.f) || !PriorClaimFree(O))
		{
			continue;
		}
		for (int32 R = 0; R < 6; ++R)
		{
			for (int32 C = 0; C < 6; ++C)
			{
				const FVector2D P = Cl.C + Face * (-1500.f + R * 600.f) + Row * (-1500.f + C * 600.f);
				Box(CM_Panel, To3(P, Query->GroundHeight(P) + 150.f), To3(Row), PanelN, FVector(560.f, 200.f, 8.f), St);
				++Count;
			}
		}
		AddObb(O);
	}
	Result.Props += Count;
}

void FApexCityGenerator::BuildWindTurbines()
{
	using namespace ApexCityCanyon;
	const int32 Target = FMath::RoundToInt(14 * DensityScale);
	if (Target <= 0 || !Terrain.bIsValid)
	{
		return;
	}
	struct FSite
	{
		FVector2D P;
		float G;
		float Score;
	};
	TArray<FSite> Sites;
	for (float Y = (float)Terrain.Min.Y + 5000.f; Y < (float)Terrain.Max.Y - 5000.f; Y += 10000.f)
	{
		for (float X = (float)Terrain.Min.X + 5000.f; X < (float)Terrain.Max.X - 5000.f; X += 10000.f)
		{
			const FVector2D P(X + Stream.FRandRange(-3000.f, 3000.f), Y + Stream.FRandRange(-3000.f, 3000.f));
			int32 SeedIdx = INDEX_NONE;
			const float D = FieldDist(P, &SeedIdx);
			if (SeedIdx == INDEX_NONE || D < 20000.f || Query->IsOccupied(P))
			{
				continue;
			}
			if (bHasLandmark && Len2(P - To2(LandmarkPos)) < 50000.f)
			{
				continue;
			}
			const float G = Query->GroundHeight(P);
			const float Above = G - Seeds[SeedIdx].Z;
			if (Above < 3000.f)
			{
				continue;   // high ground only: 30 m above the nearest road
			}
			Sites.Add({ P, G, Above + Stream.FRand() * 2000.f });
		}
	}
	Sites.Sort([](const FSite& A, const FSite& B) { return A.Score > B.Score; });
	const float WindYaw = LayoutPtr->Theme.SunAzimuthDeg + 60.f;
	const FVector2D Wind2(FMath::Cos(FMath::DegreesToRadians(WindYaw)), FMath::Sin(FMath::DegreesToRadians(WindYaw)));
	const FVector Wind = To3(Wind2);
	const FVector Up = FVector::UpVector;
	const FStyle St{ EApexWorldLayer::Mid, false, true, 0.f, true, 0 };
	const FStyle Glow{ EApexWorldLayer::Mid, false, false, 0.f, false, 0 };
	TArray<FVector2D> Placed;
	for (const FSite& S : Sites)
	{
		if (Placed.Num() >= Target)
		{
			break;
		}
		bool bFar = true;
		for (const FVector2D& Q : Placed)
		{
			bFar &= Len2(Q - S.P) > 25000.f;
		}
		if (!bFar || !AirClear(To3(S.P, S.G + 4000.f), 4500.f))
		{
			continue;
		}
		const float HubZ = S.G + 8100.f;
		Cylinder(CM_White, To3(S.P, S.G + 4000.f), Up, 380.f, 8000.f, St);
		Box(CM_White, To3(S.P, HubZ) - Wind * 150.f, Wind, Up, FVector(1000.f, 400.f, 400.f), St);
		const FVector Hub = To3(S.P, HubZ) + Wind * 450.f;
		Ball(CM_White, Hub, 320.f, St);
		Ball(CM_Beacon, To3(S.P, HubZ + 260.f) - Wind * 400.f, 90.f, Glow);
		// Rotor: one long blade box through the hub spins around the wind axis (local X): a two-blade rotor.
		if (CubeShape && Mats[CM_White])
		{
			FApexDrawKey Key;
			Key.Mesh = CubeShape;
			Key.Material0 = Mats[CM_White];
			Key.Layer = EApexWorldLayer::Mid;
			Key.bCollision = false;
			Key.bShadow = true;
			const FQuat Q = FRotationMatrix::MakeFromXZ(Wind, Up).ToQuat() * FQuat(FVector::ForwardVector, Stream.FRandRange(0.f, UE_PI));
			UStaticMeshComponent* Rotor = Sink->AddMovable(Key, FTransform(Q, Hub + Wind * 120.f, FVector(0.5f, 76.f, 1.8f)));
			++Result.Instances;
			if (Rotor)
			{
				FApexRotator Rot;
				Rot.Component = Rotor;
				Rot.RateDegPerSec = FRotator(0.f, 0.f, Stream.FRandRange(18.f, 26.f));   // roll = spin about local X
				Anchors->Rotators.Add(Rot);
			}
		}
		Claim(S.P, 1500.f);
		Placed.Add(S.P);
		++Result.Props;
	}
}
