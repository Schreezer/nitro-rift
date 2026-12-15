// NITRO RIFT — road ribbon variants and road decals (environment_road_detail). See ApexRoadDecals.h.
//
// Data contract (assets-src/MANIFEST.md, "environment/road_detail"; staged ribbon.json / decals.json):
//  - Ribbon V = 0 at the LEFT outer curb edge, 1 at the right; the track road writes vertex colour R = 0..1 across its
//    full width, so the authored cross-section (19 m four-lane, 11 m two-lane) is stretched to the road's width.
//  - Mesh decals SM_RoadDetail_Decal_<item>: a quad of exactly size_m, X = along the road (image up = forward),
//    pivot at the centre on the road, geometry already lifted by the atlas z offset (0.3 .. 0.7 cm, per atlas).
//    Sizes are read from the mesh bounds, so a re-authored decal keeps working.
//  - Furniture SM_RoadDetail_* (manholes, drains): pivot bottom centre at road level, nothing below z 0.
// Placement works in road space (road index, distance, lateral cm; right +) through AApexTrack::GetRoadTransform, tilts
// each piece to the crown slope under it and lifts it by the deepest corner so nothing sinks into the crowned or
// banked ribbon (more than 4 cm needed = the spot is rejected).
#include "ApexRoadDecals.h"

#include "ApexAssetRegistry.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexTypes.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Math/RandomStream.h"
#include "Misc/CommandLine.h"
#include "Misc/Crc.h"
#include "Misc/Parse.h"

namespace ApexRoadDecalsLocal
{
	static TAutoConsoleVariable<int32> CVarRoadDecals(
		TEXT("apex.RoadDecals"), 1,
		TEXT("Road decals and drains on the track ribbon (read at track build). 0 = off (the ribbon variant still applies)."),
		ECVF_Default);

	const FName RoadDetailGroup(TEXT("environment_road_detail"));

	// ---------------------------------------------------------------------------------------------- ribbon variants

	/** One T_Road_Ribbon* set (ribbon.json "variants"). */
	struct FRibbonVariant
	{
		const TCHAR* Prefix;    // texture prefix: <Prefix>_BC / _N / _ORM
		const TCHAR* WetMask;   // shared wet mask of the 4-lane or 2-lane family
		float WidthM;           // authored cross-section width
		int32 Lanes;
		bool bNeon;             // has _E / _M (neon curb)
		bool bLines;            // markings baked into BC
	};

	const FRibbonVariant Ribbon4L      = { TEXT("T_Road_Ribbon"),        TEXT("T_Road_Ribbon_WetMask"),   19.f, 4, false, true };
	const FRibbonVariant RibbonClean   = { TEXT("T_Road_RibbonClean"),   TEXT("T_Road_Ribbon_WetMask"),   19.f, 4, false, false };
	const FRibbonVariant RibbonNeon    = { TEXT("T_Road_RibbonNeon"),    TEXT("T_Road_Ribbon_WetMask"),   19.f, 4, true,  true };
	const FRibbonVariant Ribbon2L      = { TEXT("T_Road_Ribbon2L"),      TEXT("T_Road_Ribbon2L_WetMask"), 11.f, 2, false, true };
	const FRibbonVariant Ribbon2LClean = { TEXT("T_Road_Ribbon2LClean"), TEXT("T_Road_Ribbon2L_WetMask"), 11.f, 2, false, false };

	// Cross-section (metres from the left curb edge, ribbon.json cross_section_m): curb top 0..0.3, gutter pan 0.3..0.5,
	// shoulder 0.5..1.5, deck 1.5..W-1.5.
	constexpr float CurbTopM = 0.30f;
	constexpr float ShoulderEndM = 1.50f;

	/** Night tracks are the wet neon city; day tracks the dusty desert. Lane count from the narrowest stretch. */
	const FRibbonVariant& PickVariant(bool bNight, float MinWidthCm, bool bHaveNeon)
	{
		const bool bFourLanes = MinWidthCm >= 1500.f;
		if (bNight)
		{
			return bFourLanes ? (bHaveNeon ? RibbonNeon : Ribbon4L) : Ribbon2L;
		}
		return bFourLanes ? RibbonClean : Ribbon2LClean;
	}

	/** Lane centres as ribbon V (ribbon.json lane_centres; two-lane: deck 1.5..9.5 m of 11 m). */
	void LaneCentresV(const FRibbonVariant& V, TArray<float>& Out)
	{
		Out.Reset();
		if (V.Lanes == 4)
		{
			Out = { 3.5f / 19.f, 7.5f / 19.f, 11.5f / 19.f, 15.5f / 19.f };
		}
		else
		{
			Out = { 3.5f / 11.f, 7.5f / 11.f };
		}
	}

	struct FRoadLook
	{
		float TileM = 10.f;
		float Seed = 0.f;
		float Paint = 0.f;
		float Wear = 0.f;
		float Dust = 0.f;
		float Neon = 0.f;
		float Puddles = 1.f;
		float DampCoat = 0.25f;
		float LineEmissive = 0.f;
		float ColorReference = 0.04f;   // M_Apex_Road: albedo tint = Color / ColorReference (master default 0.04)
		FLinearColor DustColor = FLinearColor(0.3f, 0.17f, 0.09f);
		FLinearColor LineColor = FLinearColor(0.85f, 0.85f, 0.9f);
	};

	void SetTex(UMaterialInstanceDynamic* MID, UApexAssetRegistry* Registry, const TCHAR* Param, const FString& Name)
	{
		if (UTexture* Tex = Registry->GetTexture(FName(*Name)))
		{
			MID->SetTextureParameterValue(FName(Param), Tex);
		}
		else
		{
			UE_LOG(LogApex, Warning, TEXT("ApexRoadDecals: %s not imported; %s keeps the master's default."), *Name, Param);
		}
	}

	void ApplyRibbon(UMaterialInstanceDynamic* MID, UApexAssetRegistry* Registry, const FRibbonVariant& V, const FRoadLook& L)
	{
		if (!MID)
		{
			return;
		}
		const FString P(V.Prefix);
		SetTex(MID, Registry, TEXT("RibbonBC"), P + TEXT("_BC"));
		SetTex(MID, Registry, TEXT("RibbonN"), P + TEXT("_N"));
		SetTex(MID, Registry, TEXT("RibbonORM"), P + TEXT("_ORM"));
		SetTex(MID, Registry, TEXT("RibbonWetMask"), FString(V.WetMask));
		if (V.bNeon)
		{
			SetTex(MID, Registry, TEXT("RibbonE"), P + TEXT("_E"));
			SetTex(MID, Registry, TEXT("RibbonM"), P + TEXT("_M"));
		}
		MID->SetScalarParameterValue(TEXT("RibbonTileMetres"), L.TileM);
		MID->SetScalarParameterValue(TEXT("WetMaskSeed"), L.Seed);
		// RibbonPaint: 0 off, 1 = 4-lane layout, 2 = 2-lane layout (the Clean variants carry no baked markings).
		const float PaintLayout = V.Lanes == 2 ? 2.f : 1.f;
		MID->SetScalarParameterValue(TEXT("RibbonPaint"), V.bLines ? 0.f : L.Paint * PaintLayout);
		MID->SetScalarParameterValue(TEXT("PaintWear"), L.Wear);
		MID->SetScalarParameterValue(TEXT("DustAmount"), L.Dust);
		MID->SetScalarParameterValue(TEXT("NeonCurbStrength"), V.bNeon ? L.Neon : 0.f);
		MID->SetScalarParameterValue(TEXT("PuddleAmount"), L.Puddles);
		MID->SetScalarParameterValue(TEXT("DampCoat"), L.DampCoat);
		MID->SetScalarParameterValue(TEXT("LineEmissive"), L.LineEmissive);
		MID->SetScalarParameterValue(TEXT("ColorReference"), L.ColorReference);
		MID->SetVectorParameterValue(TEXT("DustColor"), L.DustColor);
		MID->SetVectorParameterValue(TEXT("LineColor"), L.LineColor);
	}

	float MinRoadWidth(const FApexTrackRoad& R)
	{
		float W = TNumericLimits<float>::Max();
		for (const FApexTrackSample& S : R.Samples)
		{
			if (S.bRoad)
			{
				W = FMath::Min(W, 2.f * S.HalfWidth);
			}
		}
		return W < TNumericLimits<float>::Max() ? W : 2000.f;
	}

	// ---------------------------------------------------------------------------------------------- placement

	enum ELayer : uint8 { LDamage = 0, LSkid, LPuddle, LMarking, LFurniture, LNum };
	constexpr uint8 AllLayers = (1 << LNum) - 1;
	inline uint8 Bit(ELayer L) { return uint8(1 << L); }

	struct FPlace
	{
		int32 Road = 0;
		float D = 0.f;              // cm along the road
		float Lat = 0.f;            // cm from the centreline, right +
		FName Mesh;
		float YawDeg = 0.f;         // about the road normal, 0 = mesh X along the road
		ELayer Layer = LDamage;
		uint8 Blocks = 0;           // layers this piece may not overlap (its own layer is always included)
		float ScaleAlong = 1.f;
		float ScaleAcross = 1.f;
		float EdgeMargin = 60.f;    // cm the footprint stays inside the road edge
		float Cull = 12000.f;       // cm
		bool bIgnoreExclusions = false;
	};

	struct FFootprint
	{
		float D0, D1, L0, L1;
		uint8 Layer;
	};

	/** Loop-aware "D in [A, B]". */
	bool InRange(float D, float A, float B, float Lap)
	{
		if (Lap <= 0.f)
		{
			return D >= A && D <= B;
		}
		for (int32 k = -1; k <= 1; ++k)
		{
			const float X = D + (float)k * Lap;
			if (X >= A && X <= B)
			{
				return true;
			}
		}
		return false;
	}

	class FPlacer
	{
	public:
		FPlacer(const AApexTrack& InTrack, UApexAssetRegistry* InRegistry)
			: Track(InTrack), Registry(InRegistry)
		{
			Taken.SetNum(Track.GetNumRoads());
			Exclusions.SetNum(Track.GetNumRoads());
		}

		const AApexTrack& Track;
		UApexAssetRegistry* Registry = nullptr;
		TArray<TArray<FFootprint>> Taken;
		TArray<TArray<FVector2D>> Exclusions;   // per road: [A, B] distance ranges
		int32 NumPlaced = 0;
		int32 NumRejected = 0;

		/** Half extents (X along, Y across) of a mesh, cached. Zero if the mesh is missing. */
		FVector2D HalfSize(UStaticMesh* Mesh)
		{
			if (const FVector2D* Found = SizeCache.Find(Mesh))
			{
				return *Found;
			}
			FVector2D Out = FVector2D::ZeroVector;
			if (Mesh)
			{
				const FBox B = Mesh->GetBoundingBox();
				Out = FVector2D(FMath::Max(1.0, B.GetExtent().X), FMath::Max(1.0, B.GetExtent().Y));
			}
			SizeCache.Add(Mesh, Out);
			return Out;
		}

		UStaticMesh* GetMesh(FName Name)
		{
			return Registry ? Registry->GetMesh(Name) : nullptr;
		}

		float Length(int32 Road) const { return Track.GetRoad(Road).Length; }
		float Lap(int32 Road) const { return Track.GetRoad(Road).bClosed ? Track.GetRoad(Road).Length : 0.f; }

		const FApexTrackSample& SampleAt(int32 Road, float D) const
		{
			const FApexTrackRoad& R = Track.GetRoad(Road);
			const int32 N = R.Samples.Num();
			int32 I = FMath::RoundToInt(D / FMath::Max(R.Spacing, 1.f));
			I = R.bClosed ? ((I % N) + N) % N : FMath::Clamp(I, 0, N - 1);
			return R.Samples[I];
		}

		float HalfWidthAt(int32 Road, float D) const { return SampleAt(Road, D).HalfWidth; }

		bool Excluded(int32 Road, float D0, float D1) const
		{
			const float L = Lap(Road);
			for (const FVector2D& E : Exclusions[Road])
			{
				// Overlap of [D0, D1] with [E.X, E.Y] (loop-aware through the centre and both ends).
				if (InRange(D0, (float)E.X, (float)E.Y, L) || InRange(D1, (float)E.X, (float)E.Y, L)
					|| InRange((float)E.X, D0, D1, L))
				{
					return true;
				}
			}
			return false;
		}

		bool Overlaps(int32 Road, const FFootprint& F, uint8 Blocks) const
		{
			const float L = Lap(Road);
			for (const FFootprint& O : Taken[Road])
			{
				if (!(Blocks & (1 << O.Layer)))
				{
					continue;
				}
				if (O.L1 < F.L0 || O.L0 > F.L1)
				{
					continue;
				}
				for (int32 k = -1; k <= 1; ++k)
				{
					const float Shift = (float)k * L;
					if (L <= 0.f && k != 0)
					{
						continue;
					}
					if (!(O.D1 + Shift < F.D0 || O.D0 + Shift > F.D1))
					{
						return true;
					}
				}
			}
			return false;
		}

		/** Validates a piece and computes its world transform. False = no room / no road / would sink. */
		bool Resolve(const FPlace& P, FTransform& Out, FFootprint& OutPrint)
		{
			UStaticMesh* Mesh = GetMesh(P.Mesh);
			if (!Mesh || P.Road < 0 || P.Road >= Track.GetNumRoads())
			{
				return false;
			}
			const FApexTrackRoad& R = Track.GetRoad(P.Road);
			if (R.Samples.Num() < 2)
			{
				return false;
			}
			const FVector2D Half = HalfSize(Mesh);
			const float HA = (float)Half.X * P.ScaleAlong;
			const float HC = (float)Half.Y * P.ScaleAcross;
			const float Yaw = FMath::DegreesToRadians(P.YawDeg);
			const float CY = FMath::Abs(FMath::Cos(Yaw)), SY = FMath::Abs(FMath::Sin(Yaw));
			const float HAr = CY * HA + SY * HC;   // footprint in road space
			const float HCr = SY * HA + CY * HC;

			float D = P.D;
			if (R.bClosed)
			{
				D = FMath::Fmod(D, R.Length);
				if (D < 0.f)
				{
					D += R.Length;
				}
			}
			else if (D - HAr < 0.f || D + HAr > R.Length)
			{
				return false;
			}
			// Real road under the whole piece (jump gaps have none).
			if (!SampleAt(P.Road, D - HAr).bRoad || !SampleAt(P.Road, D).bRoad || !SampleAt(P.Road, D + HAr).bRoad)
			{
				return false;
			}
			if (!P.bIgnoreExclusions && Excluded(P.Road, D - HAr, D + HAr))
			{
				return false;
			}
			const float Hw = FMath::Min(HalfWidthAt(P.Road, D - HAr), HalfWidthAt(P.Road, D + HAr));
			if (FMath::Abs(P.Lat) + HCr > Hw - P.EdgeMargin)
			{
				return false;
			}
			FFootprint Print{ D - HAr, D + HAr, P.Lat - HCr, P.Lat + HCr, (uint8)P.Layer };
			if (Overlaps(P.Road, Print, uint8(P.Blocks | Bit(P.Layer))))
			{
				return false;
			}

			// Frame: road frame at the centre, tilted to the crown slope under the piece, then yawed.
			const FTransform Base = Track.GetRoadTransform(P.Road, D, P.Lat);
			const FVector C = Base.GetLocation();
			const FVector Fwd = Base.GetUnitAxis(EAxis::X);
			const FVector Right = Base.GetUnitAxis(EAxis::Y);
			const FVector Up = Base.GetUnitAxis(EAxis::Z);
			const FVector PL = Track.GetRoadTransform(P.Road, D, P.Lat - 25.f).GetLocation();
			const FVector PR = Track.GetRoadTransform(P.Road, D, P.Lat + 25.f).GetLocation();
			const float Slope = (float)FVector::DotProduct(PR - PL, Up) / 50.f;
			const FVector N = (Up - Right * Slope).GetSafeNormal();
			const FQuat Frame = FRotationMatrix::MakeFromXZ(Fwd, N).ToQuat();
			const FQuat Q = FQuat(N, Yaw) * Frame;

			// Deepest point of the road under the piece's plane (corners, plus quarter points on long pieces).
			const float CosY = FMath::Cos(Yaw), SinY = FMath::Sin(Yaw);
			const int32 Steps = HA > 300.f ? 4 : 1;
			float Lift = 0.f;
			for (int32 i = -Steps; i <= Steps; ++i)
			{
				const float X = HA * (float)i / (float)Steps;
				for (int32 j = -1; j <= 1; j += 2)
				{
					const float Y = HC * (float)j;
					const float DA = X * CosY - Y * SinY;   // along
					const float DL = X * SinY + Y * CosY;   // across
					const FVector OnPlane = C + Q.RotateVector(FVector(X, Y, 0.f));
					const FVector OnRoad = Track.GetRoadTransform(P.Road, D + DA, P.Lat + DL).GetLocation();
					Lift = FMath::Max(Lift, (float)FVector::DotProduct(OnRoad - OnPlane, N));
				}
			}
			if (Lift > 4.f)
			{
				return false;
			}
			Out = FTransform(Q, C + N * (Lift + 0.15f), FVector(P.ScaleAlong, P.ScaleAcross, 1.f));
			OutPrint = Print;
			return true;
		}

		void Commit(const FPlace& P, const FTransform& X, const FFootprint& Print)
		{
			UStaticMesh* Mesh = GetMesh(P.Mesh);
			FBucket& B = Buckets.FindOrAdd(Mesh);
			B.Mesh = Mesh;
			B.Cull = FMath::Max(B.Cull, P.Cull);
			B.Xforms.Add(X);
			Taken[P.Road].Add(Print);
			++NumPlaced;
		}

		bool Place(const FPlace& P)
		{
			FTransform X;
			FFootprint Print;
			if (Resolve(P, X, Print))
			{
				Commit(P, X, Print);
				return true;
			}
			++NumRejected;
			return false;
		}

		/** All or nothing (skid chains, crosswalk rows). */
		bool PlaceAll(const TArray<FPlace>& Ps)
		{
			TArray<FTransform> Xs;
			TArray<FFootprint> Prints;
			for (const FPlace& P : Ps)
			{
				FTransform X;
				FFootprint Print;
				if (!Resolve(P, X, Print))
				{
					++NumRejected;
					return false;
				}
				Xs.Add(X);
				Prints.Add(Print);
			}
			for (int32 i = 0; i < Ps.Num(); ++i)
			{
				Commit(Ps[i], Xs[i], Prints[i]);
			}
			return Ps.Num() > 0;
		}

		int32 Flush(AActor* Owner)
		{
			int32 Comps = 0;
			USceneComponent* Root = Owner ? Owner->GetRootComponent() : nullptr;
			if (!Owner || !Root)
			{
				return 0;
			}
			for (TPair<UStaticMesh*, FBucket>& It : Buckets)
			{
				FBucket& B = It.Value;
				if (!B.Mesh || B.Xforms.Num() == 0)
				{
					continue;
				}
				UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(Owner,
					MakeUniqueObjectName(Owner, UInstancedStaticMeshComponent::StaticClass(), FName(TEXT("RoadDecalISM"))));
				if (!C)
				{
					continue;
				}
				C->SetStaticMesh(B.Mesh);
				C->SetMobility(EComponentMobility::Static);
				C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				C->SetGenerateOverlapEvents(false);
				C->SetCanEverAffectNavigation(false);
				C->SetCastShadow(false);
				C->bAffectDistanceFieldLighting = false;
				C->bAffectDynamicIndirectLighting = false;
				C->SetReceivesDecals(false);
				C->bVisibleInRayTracing = false;
				C->SetCullDistances(FMath::RoundToInt(B.Cull * 0.8f), FMath::RoundToInt(B.Cull));
				C->SetupAttachment(Root);
				C->RegisterComponent();
				Owner->AddInstanceComponent(C);
				if (Registry)
				{
					Registry->ApplySlotMaterials(C, RoadDetailGroup);
				}
				// UE-API-CHECK: AddInstances(Transforms, bShouldReturnIndices, bWorldSpace[, bUpdateNavigation]) in 5.9.
				C->AddInstances(B.Xforms, false, true, false);
				C->MarkRenderStateDirty();
				++Comps;
			}
			Buckets.Reset();
			return Comps;
		}

	private:
		struct FBucket
		{
			UStaticMesh* Mesh = nullptr;
			float Cull = 0.f;
			TArray<FTransform> Xforms;
		};
		TMap<UStaticMesh*, FBucket> Buckets;
		TMap<UStaticMesh*, FVector2D> SizeCache;
	};

	FName DecalMesh(const TCHAR* Item) { return FName(*FString::Printf(TEXT("SM_RoadDetail_Decal_%s"), Item)); }
	FName FurnitureMesh(const TCHAR* Item) { return FName(*FString::Printf(TEXT("SM_RoadDetail_%s"), Item)); }

	/** Weighted pick from a static table. */
	struct FWeighted
	{
		const TCHAR* Item;
		float Weight;
		uint8 Kind;   // 0 free (any of 4 yaws), 1 lane-aligned (yaw 0 / 180), 2 edge (near the deck edge), 3 across (yaw 0)
	};

	const FWeighted& PickWeighted(const TArray<FWeighted>& Table, FRandomStream& Rng)
	{
		float Total = 0.f;
		for (const FWeighted& W : Table)
		{
			Total += W.Weight;
		}
		float X = Rng.FRand() * Total;
		for (const FWeighted& W : Table)
		{
			X -= W.Weight;
			if (X <= 0.f)
			{
				return W;
			}
		}
		return Table.Last();
	}

	// ---------------------------------------------------------------------------------------------- the build

	struct FTrackDecals
	{
		const AApexTrack& Track;
		const FApexTrackLayout& Layout;
		FPlacer& Placer;
		uint32 Seed = 0;
		bool bWet = true;      // night city: puddles, wet tracks, manholes
		TArray<const FRibbonVariant*> Variants;   // per road

		FRandomStream Rng(uint32 Salt, int32 Road) const
		{
			return FRandomStream(int32((Seed ^ (Salt * 2654435761u)) + uint32(Road) * 40503u));
		}

		float LatFromV(int32 Road, float D, float V) const
		{
			return (V - 0.5f) * 2.f * Placer.HalfWidthAt(Road, D);
		}

		/** Lateral (cm) of a cross-section position in metres from an edge (Side -1 left, +1 right), scaled to the road. */
		float LatFromEdge(int32 Road, float D, float Side, float MetresFromEdge) const
		{
			const float Hw = Placer.HalfWidthAt(Road, D);
			const float Scale = 2.f * Hw / (Variants[Road]->WidthM * 100.f);
			return Side * (Hw - MetresFromEdge * 100.f * Scale);
		}

		void BuildExclusions()
		{
			for (const FApexTrackFeature& F : Track.GetFeatures())
			{
				if (!Placer.Exclusions.IsValidIndex(F.Road))
				{
					continue;
				}
				float A = F.Distance - F.Length, B = F.Distance;
				switch (F.Type)
				{
				case EApexTrackFeatureType::Kicker:
				case EApexTrackFeatureType::BarrelRoll:
					B = F.Distance + 2500.f + F.ObstacleLength;
					break;
				case EApexTrackFeatureType::BigJump:
					B = F.Distance + F.Gap + F.LandingLength;
					break;
				case EApexTrackFeatureType::BoostPad:
					A = F.Distance - F.Length * 0.5f;
					B = F.Distance + F.Length * 0.5f;
					break;
				default:
					A = F.Distance - F.Length;
					B = F.Distance + F.Length;
					break;
				}
				Placer.Exclusions[F.Road].Add(FVector2D(A - 600.f, B + 600.f));
			}
			// Forks: the shortcut ribbon runs alongside / over the main road for ParallelLength at each end.
			for (int32 r = 1; r < Track.GetNumRoads(); ++r)
			{
				const FApexTrackRoad& S = Track.GetRoad(r);
				const float Lap = Track.GetRoad(0).Length;
				const float Rejoin = FMath::Fmod(S.RejoinDistance, Lap);
				Placer.Exclusions[0].Add(FVector2D(S.BranchDistance - 1500.f, S.BranchDistance + S.ParallelLength + 3000.f));
				Placer.Exclusions[0].Add(FVector2D(Rejoin - S.ParallelLength - 3000.f, Rejoin + 1500.f));
				Placer.Exclusions[r].Add(FVector2D(-1.f, S.ParallelLength + 3000.f));
				Placer.Exclusions[r].Add(FVector2D(S.Length - S.ParallelLength - 3000.f, S.Length + 1.f));
			}
			// The start / finish line.
			Placer.Exclusions[0].Add(FVector2D(-800.f, 800.f));
		}

		// --------------------------------------------------------------- cracks, patches, oil
		void Damage()
		{
			TArray<FWeighted> Table;
			if (bWet)
			{
				Table = {
					{ TEXT("Crack_Long_A"), 1.f, 1 }, { TEXT("Crack_Long_B"), 0.8f, 1 }, { TEXT("Crack_Trans_A"), 0.8f, 3 },
					{ TEXT("Crack_Trans_B"), 0.8f, 3 }, { TEXT("Crack_Sealed_A"), 1.f, 1 }, { TEXT("Crack_Sealed_B"), 0.7f, 3 },
					{ TEXT("Crack_Sealed_C"), 0.7f, 0 }, { TEXT("Crack_Branch_A"), 0.6f, 0 }, { TEXT("Patch_Rect_A"), 0.9f, 0 },
					{ TEXT("Patch_Rect_B"), 0.9f, 0 }, { TEXT("Patch_Square_A"), 0.8f, 0 }, { TEXT("Patch_Trench_A"), 0.6f, 1 },
					{ TEXT("Oil_Spot_A"), 1.2f, 1 }, { TEXT("Oil_Drips_A"), 1.0f, 1 }, { TEXT("Oil_Stain_Large_A"), 0.5f, 0 },
					{ TEXT("Pothole_A"), 0.15f, 0 },
				};
			}
			else
			{
				Table = {
					{ TEXT("Crack_Long_A"), 1.f, 1 }, { TEXT("Crack_Long_B"), 1.f, 1 }, { TEXT("Crack_Trans_A"), 1.2f, 3 },
					{ TEXT("Crack_Trans_B"), 1.2f, 3 }, { TEXT("Crack_Branch_A"), 0.9f, 0 }, { TEXT("Crack_Branch_B"), 0.9f, 0 },
					{ TEXT("Crack_Alligator_A"), 0.8f, 0 }, { TEXT("Crack_Alligator_B"), 0.8f, 0 }, { TEXT("Crack_Edge_A"), 1.2f, 2 },
					{ TEXT("Raveling_A"), 0.7f, 2 }, { TEXT("Crack_Sealed_A"), 0.8f, 1 }, { TEXT("Crack_Sealed_C"), 0.6f, 0 },
					{ TEXT("Patch_Irregular_A"), 0.5f, 0 }, { TEXT("Oil_Spot_A"), 0.4f, 1 }, { TEXT("Pothole_B"), 0.12f, 0 },
				};
			}
			const float Step = bWet ? 2200.f : 1500.f;
			for (int32 r = 0; r < Track.GetNumRoads(); ++r)
			{
				FRandomStream R = Rng(0xDA3A6E, r);
				const float Len = Placer.Length(r);
				const float StepR = r == 0 ? Step : Step * 1.3f;
				TArray<float> Lanes;
				LaneCentresV(*Variants[r], Lanes);
				for (float D = R.FRandRange(0.f, StepR); D < Len; D += StepR * R.FRandRange(0.5f, 1.5f))
				{
					const FWeighted& W = PickWeighted(Table, R);
					FPlace P;
					P.Road = r;
					P.D = D;
					P.Mesh = DecalMesh(W.Item);
					P.Layer = LDamage;
					P.Cull = 9000.f;
					P.EdgeMargin = 120.f;
					const float LaneV = Lanes[R.RandRange(0, Lanes.Num() - 1)];
					switch (W.Kind)
					{
					case 1:   // along a lane: in a wheel path or the lane centre
						P.Lat = LatFromV(r, D, LaneV) + R.FRandRange(-120.f, 120.f);
						P.YawDeg = R.FRand() < 0.5f ? 0.f : 180.f;
						break;
					case 2:   // at the deck edge
					{
						const float Side = R.FRand() < 0.5f ? -1.f : 1.f;
						P.Lat = LatFromEdge(r, D, Side, ShoulderEndM + R.FRandRange(-0.2f, 0.6f));
						P.YawDeg = Side > 0.f ? 0.f : 180.f;
						P.EdgeMargin = 40.f;
						break;
					}
					case 3:   // across the lane
						P.Lat = LatFromV(r, D, LaneV) + R.FRandRange(-60.f, 60.f);
						P.YawDeg = R.FRand() < 0.5f ? 0.f : 180.f;
						break;
					default:
						P.Lat = LatFromV(r, D, LaneV) + R.FRandRange(-150.f, 150.f);
						P.YawDeg = 90.f * (float)R.RandRange(0, 3) + R.FRandRange(-8.f, 8.f);
						break;
					}
					Placer.Place(P);
				}
			}
		}

		// --------------------------------------------------------------- puddles (wet tracks)
		void Puddles()
		{
			if (!bWet)
			{
				return;
			}
			static const TCHAR* Items[] = { TEXT("Puddle_A"), TEXT("Puddle_B"), TEXT("Puddle_C"), TEXT("Puddle_D"),
				TEXT("Puddle_E"), TEXT("Puddle_F"), TEXT("Puddle_G"), TEXT("Puddle_H") };
			for (int32 r = 0; r < Track.GetNumRoads(); ++r)
			{
				FRandomStream R = Rng(0x9DD1E5, r);
				const float Len = Placer.Length(r);
				TArray<float> Lanes;
				LaneCentresV(*Variants[r], Lanes);
				for (float D = R.FRandRange(0.f, 2000.f); D < Len; D += R.FRandRange(1300.f, 3200.f))
				{
					if (Placer.SampleAt(r, D).bTunnel)
					{
						continue;   // dry under the bay
					}
					const int32 Cluster = R.FRand() < 0.3f ? R.RandRange(2, 3) : 1;
					const bool bEdge = R.FRand() < 0.65f;
					const float Side = R.FRand() < 0.5f ? -1.f : 1.f;
					float Lat = bEdge ? LatFromEdge(r, D, Side, R.FRandRange(0.9f, 2.6f))
						: LatFromV(r, D, Lanes[R.RandRange(0, Lanes.Num() - 1)]) + R.FRandRange(-150.f, 150.f);
					float DC = D;
					for (int32 c = 0; c < Cluster; ++c)
					{
						FPlace P;
						P.Road = r;
						P.D = DC;
						P.Lat = Lat;
						P.Mesh = DecalMesh(Items[R.RandRange(0, int32(UE_ARRAY_COUNT(Items)) - 1)]);
						P.YawDeg = R.FRandRange(0.f, 360.f);
						P.Layer = LPuddle;
						P.Blocks = Bit(LMarking) | Bit(LFurniture);
						P.Cull = 16000.f;
						P.EdgeMargin = 35.f;
						Placer.Place(P);
						DC += R.FRandRange(180.f, 380.f);
						Lat += R.FRandRange(-120.f, 120.f);
					}
				}
			}
		}

		// --------------------------------------------------------------- manholes, drains, trench drains
		void Furniture()
		{
			TArray<float> Lanes;
			for (int32 r = 0; r < Track.GetNumRoads(); ++r)
			{
				LaneCentresV(*Variants[r], Lanes);
				const float Len = Placer.Length(r);
				// Manholes: city streets at grade only (not on the expressway decks), between the wheel paths.
				if (bWet)
				{
					static const TCHAR* Holes[] = { TEXT("Manhole_Round_A"), TEXT("Manhole_Round_B"), TEXT("Manhole_Square_C") };
					FRandomStream R = Rng(0x3A2B01, r);
					for (float D = R.FRandRange(0.f, 6000.f); D < Len; D += R.FRandRange(5000.f, 11000.f))
					{
						if ((float)Placer.SampleAt(r, D).Location.Z > Layout.GroundZ + 600.f)
						{
							continue;
						}
						FPlace P;
						P.Road = r;
						P.D = D;
						P.Lat = LatFromV(r, D, Lanes[R.RandRange(0, Lanes.Num() - 1)]) + R.FRandRange(-40.f, 40.f);
						P.Mesh = FurnitureMesh(Holes[R.RandRange(0, int32(UE_ARRAY_COUNT(Holes)) - 1)]);
						P.YawDeg = R.FRandRange(0.f, 360.f);
						P.Layer = LFurniture;
						P.Blocks = AllLayers;
						P.Cull = 8000.f;
						Placer.Place(P);
					}
				}
				// Curb drains in the gutter pan, both sides; wet streaks down the gutter after some of them.
				{
					FRandomStream R = Rng(0xD4A1, r);
					const float Lo = bWet ? 2200.f : 6000.f, Hi = bWet ? 3600.f : 9000.f;
					for (int32 SideI = 0; SideI < 2; ++SideI)
					{
						const float Side = SideI == 0 ? -1.f : 1.f;
						for (float D = R.FRandRange(0.f, Hi); D < Len; D += R.FRandRange(Lo, Hi))
						{
							FPlace P;
							P.Road = r;
							P.D = D;
							// Against the curb face: half the drain's width (0.45 m) inside the curb top.
							P.Lat = LatFromEdge(r, D, Side, CurbTopM) - Side * 24.f;
							P.Mesh = FurnitureMesh(TEXT("Drain_Curb_A"));
							P.Layer = LFurniture;
							P.Blocks = AllLayers;
							P.EdgeMargin = 0.f;
							P.Cull = 7000.f;
							if (Placer.Place(P) && bWet && R.FRand() < 0.4f)
							{
								FPlace S = P;
								S.Mesh = DecalMesh(R.FRand() < 0.5f ? TEXT("WaterStreak_Curb_A") : TEXT("WaterStreak_Curb_B"));
								S.D = D - 380.f;
								S.Lat = P.Lat + Side * 8.f;
								S.YawDeg = Side > 0.f ? 0.f : 180.f;
								S.Layer = LDamage;
								S.Blocks = Bit(LFurniture);
								S.Cull = 9000.f;
								Placer.Place(S);
							}
						}
					}
				}
			}
			// Trench drains across the road at both tunnel portals (water running into the trench).
			const FApexTrackRoad& Main = Track.GetRoad(0);
			const int32 N = Main.Samples.Num();
			for (int32 i = 0; i < N; ++i)
			{
				const bool bIn = Main.Samples[i].bTunnel;
				const bool bPrev = Main.Samples[(i - 1 + N) % N].bTunnel;
				if (bIn == bPrev)
				{
					continue;
				}
				const float D = Main.Samples[i].Distance + (bIn ? -800.f : 600.f);
				const float Hw = Placer.HalfWidthAt(0, D);
				const float Usable = 2.f * Hw - 2.f * 100.f * CurbTopM * (2.f * Hw / (Variants[0]->WidthM * 100.f)) - 20.f;
				const int32 Pieces = FMath::Max(1, FMath::FloorToInt(Usable / 200.f));
				TArray<FPlace> Row;
				for (int32 k = 0; k < Pieces; ++k)
				{
					FPlace P;
					P.Road = 0;
					P.D = D;
					P.Lat = (-0.5f * (float)Pieces + 0.5f + (float)k) * 200.f;
					P.Mesh = FurnitureMesh(TEXT("TrenchDrain_2m"));
					P.YawDeg = 90.f;
					P.Layer = LFurniture;
					P.Blocks = AllLayers;
					P.EdgeMargin = 0.f;
					P.Cull = 9000.f;
					Row.Add(P);
				}
				Placer.PlaceAll(Row);
			}
		}

		// --------------------------------------------------------------- skid marks in braking zones
		void SkidChain(int32 Road, float DStart, float Length, float Lat0, float Lat1, bool bWetTracks)
		{
			TArray<TPair<const TCHAR*, float>> Pieces;   // item, length (cm)
			if (bWetTracks)
			{
				const int32 Tiles = FMath::Max(2, FMath::RoundToInt(Length / 300.f));
				for (int32 k = 0; k < Tiles; ++k)
				{
					Pieces.Add({ TEXT("Tracks_Wet_Tile"), 300.f });
				}
			}
			else
			{
				const int32 Tiles = FMath::Max(1, FMath::RoundToInt((Length - 350.f) / 300.f));
				Pieces.Add({ TEXT("Skid_Straight_Start"), 150.f });
				for (int32 k = 0; k < Tiles; ++k)
				{
					Pieces.Add({ TEXT("Skid_Straight_Tile"), 300.f });
				}
				Pieces.Add({ TEXT("Skid_Straight_End"), 200.f });
			}
			float Total = 0.f;
			for (const TPair<const TCHAR*, float>& Pc : Pieces)
			{
				Total += Pc.Value;
			}
			const float YawDeg = FMath::RadiansToDegrees(FMath::Atan2(Lat1 - Lat0, FMath::Max(Total, 1.f)));
			TArray<FPlace> Chain;
			float Cursor = DStart;
			for (const TPair<const TCHAR*, float>& Pc : Pieces)
			{
				const float Centre = Cursor + 0.5f * Pc.Value;
				FPlace P;
				P.Road = Road;
				P.D = Centre;
				P.Lat = FMath::Lerp(Lat0, Lat1, (Centre - DStart) / FMath::Max(Total, 1.f));
				P.Mesh = DecalMesh(Pc.Key);
				P.YawDeg = YawDeg;
				P.Layer = LSkid;
				P.Blocks = Bit(LFurniture);
				P.Cull = 15000.f;
				P.EdgeMargin = 140.f;
				Chain.Add(P);
				Cursor += Pc.Value;
			}
			Placer.PlaceAll(Chain);
		}

		/** Corners: contiguous runs with radius under ~450 m. X = entry distance, Y = apex distance, Z = min radius (cm). */
		void FindCorners(int32 Road, TArray<FVector>& Out) const
		{
			Out.Reset();
			const FApexTrackRoad& R = Track.GetRoad(Road);
			const int32 N = R.Samples.Num();
			const float KMin = 1.f / 45000.f;
			int32 i = 0;
			while (i < N)
			{
				if (FMath::Abs(R.Samples[i].Curvature) < KMin)
				{
					++i;
					continue;
				}
				const int32 Start = i;
				float KMax = 0.f;
				int32 Apex = i;
				while (i < N && FMath::Abs(R.Samples[i].Curvature) >= KMin)
				{
					if (FMath::Abs(R.Samples[i].Curvature) > KMax)
					{
						KMax = FMath::Abs(R.Samples[i].Curvature);
						Apex = i;
					}
					++i;
				}
				if ((i - Start) * R.Spacing >= 2000.f)
				{
					Out.Add(FVector(R.Samples[Start].Distance, R.Samples[Apex].Distance, 1.f / FMath::Max(KMax, 1e-7f)));
				}
			}
		}

		void Skids()
		{
			TArray<FVector> Corners;
			for (int32 r = 0; r < Track.GetNumRoads(); ++r)
			{
				FRandomStream R = Rng(0x5C1D, r);
				FindCorners(r, Corners);
				for (const FVector& Cn : Corners)
				{
					const float Entry = (float)Cn.X, Radius = (float)Cn.Z;
					const int32 Chains = 1 + (Radius < 25000.f ? 1 : 0) + (Radius < 12000.f ? 1 : 0) + R.RandRange(0, 1);
					for (int32 c = 0; c < Chains; ++c)
					{
						const float Len = R.FRandRange(1000.f, 2800.f);
						const float End = Entry - R.FRandRange(-300.f, 1500.f);
						const float Start = End - Len;
						const float Racing = r == 0 ? Track.GetRacingLineOffset(Start) : 0.f;
						const float Lat0 = Racing + R.FRandRange(-180.f, 180.f);
						const float Lat1 = Lat0 + R.FRandRange(-90.f, 90.f);
						SkidChain(r, Start, Len, Lat0, Lat1, bWet && R.FRand() < 0.35f);
					}
					// A drift arc through the apex on the outside, and the odd veer on the way out.
					if (R.FRand() < 0.55f)
					{
						const float ApexD = (float)Cn.Y;
						const float Side = Placer.SampleAt(r, ApexD).Curvature > 0.f ? -1.f : 1.f;
						FPlace P;
						P.Road = r;
						P.D = ApexD;
						P.Lat = Side * Placer.HalfWidthAt(r, ApexD) * R.FRandRange(0.2f, 0.5f);
						P.Mesh = DecalMesh(TEXT("Skid_Curve_Drift_A"));
						P.YawDeg = Side > 0.f ? 0.f : 180.f;
						P.Layer = LSkid;
						P.Blocks = Bit(LFurniture);
						P.Cull = 15000.f;
						Placer.Place(P);
					}
				}
			}
			// Burnouts behind the grid slots.
			FRandomStream R = Rng(0xB0A7, 0);
			for (int32 Slot = 0; Slot < 8; ++Slot)
			{
				if (R.FRand() > 0.6f)
				{
					continue;
				}
				const FVector L = Track.GetGridTransform(Slot).GetLocation();
				FPlace P;
				P.Road = 0;
				P.D = Track.GetDistanceAlongTrack(L) - 180.f;
				P.Lat = Track.GetLateralOffset(L) + R.FRandRange(-30.f, 30.f);
				P.Mesh = DecalMesh(TEXT("Skid_Burnout_A"));
				P.YawDeg = R.FRandRange(-6.f, 6.f);
				P.Layer = LSkid;
				P.bIgnoreExclusions = true;
				P.Cull = 12000.f;
				Placer.Place(P);
			}
		}

		// --------------------------------------------------------------- markings
		void LaneRow(int32 Road, float D, const TFunctionRef<const TCHAR*(int32 Lane, int32 NumLanes)>& ItemFor, float Cull)
		{
			TArray<float> Lanes;
			LaneCentresV(*Variants[Road], Lanes);
			for (int32 l = 0; l < Lanes.Num(); ++l)
			{
				const TCHAR* Item = ItemFor(l, Lanes.Num());
				if (!Item)
				{
					continue;
				}
				FPlace P;
				P.Road = Road;
				P.D = D;
				P.Lat = LatFromV(Road, D, Lanes[l]);
				P.Mesh = DecalMesh(Item);
				P.Layer = LMarking;
				P.Blocks = Bit(LFurniture) | Bit(LPuddle);
				P.Cull = Cull;
				P.EdgeMargin = 100.f;
				Placer.Place(P);
			}
		}

		void Markings()
		{
			const float Lap = Placer.Length(0);
			// Arrows before each fork (main road) and merge arrows before each rejoin (on the shortcut).
			for (int32 r = 1; r < Track.GetNumRoads(); ++r)
			{
				const FApexTrackRoad& S = Track.GetRoad(r);
				const bool bLeft = S.Side < 0.f;
				for (const float Back : { 7000.f, 14000.f })
				{
					LaneRow(0, S.BranchDistance - Back, [bLeft](int32 Lane, int32 NumLanes) -> const TCHAR*
					{
						const bool bForkLane = bLeft ? Lane == 0 : Lane == NumLanes - 1;
						return bForkLane ? (bLeft ? TEXT("Arrow_StraightLeft") : TEXT("Arrow_StraightRight")) : TEXT("Arrow_Straight");
					}, 30000.f);
				}
				LaneRow(r, S.ParallelLength + 4500.f, [](int32, int32) -> const TCHAR* { return TEXT("Arrow_Straight"); }, 30000.f);
				LaneRow(r, S.Length - S.ParallelLength - 4500.f, [bLeft](int32, int32) -> const TCHAR*
				{
					return bLeft ? TEXT("Arrow_MergeRight") : TEXT("Arrow_MergeLeft");
				}, 30000.f);
			}
			// Nitro chevrons leading into every boost pad.
			for (const FApexTrackFeature& F : Track.GetFeatures())
			{
				if (F.Type != EApexTrackFeatureType::BoostPad)
				{
					continue;
				}
				FPlace P;
				P.Road = F.Road;
				P.D = F.Distance - 0.5f * F.Length - 550.f;
				P.Lat = F.Lateral;
				P.Mesh = DecalMesh(TEXT("Lane_Chevrons_Nitro_4m"));
				P.Layer = LMarking;
				P.Blocks = AllLayers;
				P.ScaleAcross = FMath::Clamp(F.Width / 400.f, 0.8f, 1.3f);
				P.bIgnoreExclusions = true;
				P.Cull = 30000.f;
				P.EdgeMargin = 60.f;
				Placer.Place(P);
			}
			// SLOW before the tightest corner of the main loop (8.6 m legends, readable at speed).
			TArray<FVector> Corners;
			FindCorners(0, Corners);
			const FVector* Tight = nullptr;
			for (const FVector& Cn : Corners)
			{
				if (!Tight || Cn.Z < Tight->Z)
				{
					Tight = &Cn;
				}
			}
			if (Tight)
			{
				for (const float Back : { 9000.f, 13000.f, 6000.f })
				{
					const int32 Before = Placer.NumPlaced;
					LaneRow(0, (float)Tight->X - Back, [](int32, int32) -> const TCHAR* { return TEXT("Text_SLOW_Long"); }, 30000.f);
					if (Placer.NumPlaced - Before >= 2)
					{
						break;
					}
				}
			}
			// Crosswalks on the city street (night track): straight, at grade, away from features and the start.
			if (bWet)
			{
				const FApexTrackRoad& Main = Track.GetRoad(0);
				FRandomStream R = Rng(0xC055, 0);
				TArray<float> Candidates;
				for (float D = 0.f; D < Lap; D += 1000.f)
				{
					if (InRange(D, -12000.f, 8000.f, Lap))
					{
						continue;
					}
					bool bGood = true;
					for (float O = -2000.f; O <= 2000.f && bGood; O += 1000.f)
					{
						const FApexTrackSample& S = Placer.SampleAt(0, D + O);
						bGood = S.bRoad && !S.bTunnel && FMath::Abs(S.Curvature) < 1.f / 80000.f
							&& (float)S.Location.Z < Layout.GroundZ + 500.f;
					}
					if (bGood && !Placer.Excluded(0, D - 4000.f, D + 4000.f))
					{
						Candidates.Add(D);
					}
				}
				TArray<float> Chosen;
				for (int32 Tries = 0; Tries < 40 && Chosen.Num() < 3 && Candidates.Num() > 0; ++Tries)
				{
					const float D = Candidates[R.RandRange(0, Candidates.Num() - 1)];
					bool bFar = true;
					for (const float C : Chosen)
					{
						bFar &= !InRange(D, C - 25000.f, C + 25000.f, Lap);
					}
					if (!bFar)
					{
						continue;
					}
					if (Crosswalk(D, R.FRand() < 0.5f))
					{
						Chosen.Add(D);
					}
				}
				UE_LOG(LogApex, Log, TEXT("ApexRoadDecals: %d crosswalks (%d candidate spots) on %.0f m of road %d samples."),
					Chosen.Num(), Candidates.Num(), Main.Length / 100.f, Main.Samples.Num());
			}
		}

		bool Crosswalk(float D, bool bLadder)
		{
			const float Hw = Placer.HalfWidthAt(0, D);
			const float Scale = 2.f * Hw / (Variants[0]->WidthM * 100.f);
			const float Deck = 2.f * Hw - 2.f * ShoulderEndM * 100.f * Scale;
			const int32 Tiles = FMath::Max(1, FMath::RoundToInt(Deck / 400.f));
			const float TileW = Deck / (float)Tiles;
			TArray<FPlace> Row;
			for (int32 k = 0; k < Tiles; ++k)
			{
				const float Lat = -0.5f * Deck + TileW * (0.5f + (float)k);
				FPlace P;
				P.Road = 0;
				P.D = D;
				P.Lat = Lat;
				P.Mesh = DecalMesh(bLadder ? TEXT("Crosswalk_Ladder_4m") : TEXT("Crosswalk_Zebra_4m"));
				P.ScaleAcross = TileW / 400.f;
				P.Layer = LMarking;
				P.Blocks = AllLayers;
				P.EdgeMargin = 20.f;
				P.Cull = 30000.f;
				Row.Add(P);
				FPlace Stop = P;
				Stop.D = D - 200.f - 120.f;
				Stop.Mesh = DecalMesh(TEXT("StopLine_4m"));
				Row.Add(Stop);
			}
			return Placer.PlaceAll(Row);
		}
	};
}

float ApexRoadDecals::RibbonUVPeriodCm(const AApexTrack& Track, int32 RoadIndex)
{
	constexpr float DefaultPeriodCm = 4000.f;   // 4 x 10 m BC tiles
	if (RoadIndex != 0 || Track.GetNumRoads() == 0 || !Track.GetRoad(0).bClosed)
	{
		return DefaultPeriodCm;
	}
	const float LenCm = Track.GetRoad(0).Length;
	const int32 Periods = FMath::Max(1, FMath::RoundToInt(LenCm / DefaultPeriodCm));
	return LenCm / (float)Periods;
}

void ApexRoadDecals::Build(const AApexTrack& Track, AActor* Owner, UMaterialInstanceDynamic* MainRoadMID, UMaterialInstanceDynamic* ShortcutRoadMID)
{
	using namespace ApexRoadDecalsLocal;
	const double StartTime = FPlatformTime::Seconds();
	const FApexTrackLayout* Layout = Track.GetLayout();
	UApexAssetRegistry* Registry = UApexAssetRegistry::Get(&Track);
	if (!Layout || Track.GetNumRoads() == 0 || !Registry || !Registry->HasGroup(RoadDetailGroup))
	{
		return;
	}
	const FApexTrackTheme& Theme = Layout->Theme;
	// String CRC, not GetTypeHash(FName): an FName hash follows name-table registration order, so it can change
	// between runs and builds and the "deterministic" placement would move.
	const uint32 Seed = FCrc::StrCrc32(*Layout->Id.ToString().ToLower()) ^ 0x6F1D2C5Bu;

	// ---- 1. ribbon variant per road
	const bool bHaveNeon = Registry->GetTexture(FName(TEXT("T_Road_RibbonNeon_E"))) != nullptr;
	TArray<const FRibbonVariant*> Variants;
	for (int32 r = 0; r < Track.GetNumRoads(); ++r)
	{
		Variants.Add(&PickVariant(Theme.bNight, MinRoadWidth(Track.GetRoad(r)), bHaveNeon));
	}
	for (int32 r = 0; r < FMath::Min(2, Track.GetNumRoads()); ++r)
	{
		const FRibbonVariant& V = *Variants[r];
		FRoadLook L;
		const float LenM = Track.GetRoad(r).Length / 100.f;
		// One wet-mask tile = 4 BC tiles (a whole number of them per lap on the main loop: no seam under the start line).
		L.TileM = RibbonUVPeriodCm(Track, r) / 400.f;
		FRandomStream R(int32(Seed + uint32(r) * 977u));
		L.Seed = R.FRand();
		if (Theme.bNight)
		{
			L.Neon = 9.f;
			L.Puddles = 1.f;
			L.DampCoat = 0.25f;
		}
		else
		{
			// Sun-baked desert road: worn paint, dust drifting in from the shoulders, no standing water.
			L.Paint = 1.f;
			L.Wear = 0.55f;
			L.Dust = r == 0 ? 0.35f : 0.6f;
			L.DustColor = Theme.GroundColor * 0.55f;
			L.LineColor = FLinearColor(0.62f, 0.58f, 0.48f);
			L.Puddles = 0.f;
			L.DampCoat = 0.f;
			// Sun-bleached asphalt: the canyon RoadColor (0.05) over the master's 0.04 reference left the ribbon at ~0.025
			// linear albedo, so the near-black skid marks, cracks and patch seams had nothing to darken. ~0.042 is aged
			// desert asphalt and gives the decals their contrast.
			L.ColorReference = 0.024f;
		}
		// The shortcut MID is shared by every shortcut road; the first one decides its look (all are narrow).
		ApplyRibbon(r == 0 ? MainRoadMID : ShortcutRoadMID, Registry, V, L);
		UE_LOG(LogApex, Log, TEXT("ApexRoadDecals: road %d (%.0f m, min width %.1f m) uses %s, tile %.3f m."),
			r, LenM, MinRoadWidth(Track.GetRoad(r)) / 100.f, V.Prefix, L.TileM);
	}

	// ---- 2. decals
	if (CVarRoadDecals.GetValueOnGameThread() == 0 || FParse::Param(FCommandLine::Get(), TEXT("ApexNoRoadDecals")) || !Owner)
	{
		return;
	}
	FPlacer Placer(Track, Registry);
	FTrackDecals Decals{ Track, *Layout, Placer, Seed, Theme.bNight, Variants };
	Decals.BuildExclusions();
	// Order = priority: furniture and markings claim their spots first, then skids, puddles and damage fill in.
	Decals.Furniture();
	Decals.Markings();
	Decals.Skids();
	Decals.Puddles();
	Decals.Damage();
	const int32 Placed = Placer.NumPlaced, Rejected = Placer.NumRejected;
	const int32 Comps = Placer.Flush(Owner);
	UE_LOG(LogApex, Log, TEXT("ApexRoadDecals: '%s' %d pieces in %d ISMs (%d spots rejected) in %.1f ms."),
		*Layout->Id.ToString(), Placed, Comps, Rejected, (FPlatformTime::Seconds() - StartTime) * 1000.0);
}
