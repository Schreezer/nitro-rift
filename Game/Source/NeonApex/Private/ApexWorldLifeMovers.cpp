// NEON APEX — world life movers (world pass, Agent D): side traffic, light trails, drones, the drone show,
// airships, balloons, birds, dust devils, the metro train, the canyon news helicopter and the spire searchlights.
//
// Every mover writes world transforms into its batch's Xforms; traffic pushes per-lane ranges right away
// (BatchUpdateInstancesTransforms), flights mark their batch dirty and AApexWorldLife::PushDirtyBatches pushes it.
#include "ApexWorldLife.h"
#include "ApexAssetRegistry.h"
#include "ApexCatalog.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexTypes.h"
#include "ApexWheelMotion.h"
#include "ApexSignage.h"
#include "Algo/BinarySearch.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Math/RotationMatrix.h"

static TAutoConsoleVariable<float> CVarApexWorldTraffic(
	TEXT("apex.World.Traffic"), 1.f,
	TEXT("Side-traffic density multiplier, read when the world is built (0 = no side traffic)."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarApexWorldTrafficContact(
	TEXT("apex.World.TrafficContact"), 1,
	TEXT("Contact shadow under side-traffic cars (one instanced road decal per car). 0 leaves it out. Read at world build."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarApexWorldTrafficTeleport(
	TEXT("apex.World.TrafficTeleport"), 1,
	TEXT("Side-traffic lanes that were not pushed for 0.25 s (out of range, over budget, camera jump) or whose cars wrapped push with ")
	TEXT("bTeleport, so the renderer gets no bogus per-instance motion (also flyers that wrap or are lens-hidden). 0 restores the old behaviour (A/B for the beauty-shot artifact)."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarApexWorldDroneShowColors(
	TEXT("apex.World.DroneShowColors"), 1,
	TEXT("Drone show colour changes between formations (1). 0 keeps the first formation's colours (diagnostic)."),
	ECVF_Default);

namespace ApexLifeMovers
{
	struct FCarDef
	{
		const TCHAR* Name;
		EApexPiece Piece;
		int32 Weight;
		float L, W, H;           // procedural fallback size (cm), matches the imported kit's notes
		bool bTall;              // van / truck / bus: one box, no separate cabin
		const TCHAR* Paints[4];  // sRGB hex, from the kit's paint variants
	};

	// Spawn weights: Sedan 30, Hatch 20, Taxi 20, Van 10, BoxTruck 7, Bus 5, Police 3.
	static const FCarDef CarDefs[ApexLife::NumCarTypes] =
	{
		{ TEXT("SM_Traffic_Sedan"),     EApexPiece::TrafficSedan,     30,  489.f, 217.f, 147.f, false, { TEXT("AEB4BD"), TEXT("3A3F48"), TEXT("6E1230"), TEXT("EDEBE4") } },
		{ TEXT("SM_Traffic_Hatchback"), EApexPiece::TrafficHatchback, 20,  405.f, 209.f, 153.f, false, { TEXT("9BE22B"), TEXT("E9ECF0"), TEXT("FF5A4E"), TEXT("1B2340") } },
		{ TEXT("SM_Traffic_Taxi"),      EApexPiece::TrafficTaxi,      20,  495.f, 217.f, 152.f, false, { TEXT("FFB000"), TEXT("15171C"), TEXT("1EA672"), TEXT("2E6BD8") } },
		{ TEXT("SM_Traffic_Van"),       EApexPiece::TrafficVan,       10,  539.f, 225.f, 235.f, true,  { TEXT("E8EAEE"), TEXT("FFC21A"), TEXT("4C5563"), TEXT("5A2FC0") } },
		{ TEXT("SM_Traffic_BoxTruck"),  EApexPiece::TrafficBoxTruck,   7,  763.f, 245.f, 330.f, true,  { TEXT("E8EAEE"), TEXT("FF6A13"), TEXT("2F4F7A"), TEXT("245C3A") } },
		{ TEXT("SM_Traffic_Bus"),       EApexPiece::TrafficBus,        5, 1219.f, 255.f, 320.f, true,  { TEXT("14A3A8"), TEXT("C4202B"), TEXT("202640"), TEXT("E6E8EC") } },
		{ TEXT("SM_Traffic_Police"),    EApexPiece::TrafficPolice,     3,  498.f, 217.f, 152.f, false, { TEXT("141B33"), TEXT("E6E9EE"), TEXT("0E0F12"), TEXT("2246B8") } },
	};

	constexpr float NearLaneRange = 60000.f;    // street lanes update within 600 m of the camera
	constexpr float ContactRange = 14000.f;     // side-traffic contact shadows (a few pixels tall beyond this)
	constexpr float TrailLaneRange = 150000.f;  // light-trail lanes are 2 boxes per car, so they animate further out
	constexpr float ShowCycle = 15.f;           // drone show: one formation every 15 s
	constexpr float ShowMorph = 3.f;

	inline FLinearColor Hex(const TCHAR* H)
	{
		return FLinearColor(FColor::FromHex(FString(H)));
	}

	inline float Frac(float X)
	{
		return X - FMath::FloorToFloat(X);
	}

	inline float Smooth01(float X)
	{
		X = FMath::Clamp(X, 0.f, 1.f);
		return X * X * (3.f - 2.f * X);
	}

	/** An instance squashed to a point (hidden without a zero scale: zero-scale instances give the GPU scene a NaN inverse). */
	inline FTransform Collapsed(const FVector& At)
	{
		return FTransform(FQuat::Identity, At, FVector(1.e-3f));
	}

	inline float PositiveFmod(double X, float Len)
	{
		float R = (float)FMath::Fmod(X, (double)Len);
		if (R < 0.f)
		{
			R += Len;
		}
		return R;
	}

	/** N points spread evenly along a set of polylines (2D). OutStroke receives the stroke index of each point. */
	void DistributeOnStrokes(const TArray<TArray<FVector2D>>& Strokes, int32 N, TArray<FVector2D>& Out, TArray<int32>& OutStroke)
	{
		struct FSeg { FVector2D A, B; float Start, Len; int32 Stroke; };
		TArray<FSeg> Segs;
		float Total = 0.f;
		for (int32 s = 0; s < Strokes.Num(); ++s)
		{
			for (int32 i = 0; i + 1 < Strokes[s].Num(); ++i)
			{
				const float L = (float)FVector2D::Distance(Strokes[s][i], Strokes[s][i + 1]);
				if (L > UE_KINDA_SMALL_NUMBER)
				{
					Segs.Add({ Strokes[s][i], Strokes[s][i + 1], Total, L, s });
					Total += L;
				}
			}
		}
		Out.Reset();
		OutStroke.Reset();
		if (Segs.Num() == 0 || N <= 0)
		{
			return;
		}
		int32 Seg = 0;
		for (int32 k = 0; k < N; ++k)
		{
			const float T = (k + 0.5f) * Total / N;
			while (Seg + 1 < Segs.Num() && T > Segs[Seg].Start + Segs[Seg].Len)
			{
				++Seg;
			}
			const FSeg& S = Segs[Seg];
			const float A = FMath::Clamp((T - S.Start) / S.Len, 0.f, 1.f);
			Out.Add(FMath::Lerp(S.A, S.B, A));
			OutStroke.Add(S.Stroke);
		}
	}

	/** Arc from angle A0 to A1 (radians) around C, appended to a stroke. */
	void AppendArc(TArray<FVector2D>& Stroke, const FVector2D& C, float R, float A0, float A1, int32 Steps)
	{
		for (int32 i = 0; i <= Steps; ++i)
		{
			const float A = FMath::Lerp(A0, A1, float(i) / Steps);
			Stroke.Add(C + FVector2D(FMath::Cos(A), FMath::Sin(A)) * R);
		}
	}
}

// =================================================================================================== paths

bool ApexLife::FPath::Build(const TArray<FVector>& InPoints, bool bInLoop)
{
	Points.Reset();
	Cum.Reset();
	Length = 0.f;
	Bounds = FBox(ForceInit);
	bLoop = bInLoop;
	for (const FVector& P : InPoints)
	{
		if (Points.Num() == 0 || FVector::DistSquared(Points.Last(), P) > 1.f)
		{
			Points.Add(P);
		}
	}
	if (Points.Num() < 2)
	{
		return false;
	}
	if (bLoop && Points.Num() >= 3 && FVector::DistSquared(Points.Last(), Points[0]) > 1.f)
	{
		const FVector First = Points[0]; // copy: adding an element of the array being grown asserts
		Points.Add(First);
	}
	Cum.SetNumUninitialized(Points.Num());
	Cum[0] = 0.f;
	for (int32 i = 1; i < Points.Num(); ++i)
	{
		Cum[i] = Cum[i - 1] + (float)FVector::Dist(Points[i - 1], Points[i]);
	}
	for (const FVector& P : Points)
	{
		Bounds += P;
	}
	Length = Cum.Last();
	return Length > 1.f;
}

FVector ApexLife::FPath::Sample(float S, int32& InOutSeg, FVector* OutDir) const
{
	const int32 N = Points.Num();
	if (N < 2 || Length <= 0.f)
	{
		if (OutDir)
		{
			*OutDir = FVector::ForwardVector;
		}
		return N > 0 ? Points[0] : FVector::ZeroVector;
	}
	S = bLoop ? ApexLifeMovers::PositiveFmod(S, Length) : FMath::Clamp(S, 0.f, Length);
	if (InOutSeg < 0 || InOutSeg > N - 2 || S < Cum[InOutSeg])
	{
		InOutSeg = FMath::Clamp(Algo::UpperBound(Cum, S) - 1, 0, N - 2);
	}
	while (InOutSeg < N - 2 && S > Cum[InOutSeg + 1])
	{
		++InOutSeg;
	}
	const int32 Seg = InOutSeg;
	const float SegLen = Cum[Seg + 1] - Cum[Seg];
	const float A = SegLen > UE_KINDA_SMALL_NUMBER ? (S - Cum[Seg]) / SegLen : 0.f;
	const FVector D = Points[Seg + 1] - Points[Seg];
	if (OutDir)
	{
		// Blend toward the neighbouring segments near the corners so cars and drones turn instead of snapping.
		FVector Dir = D.GetSafeNormal(UE_KINDA_SMALL_NUMBER, FVector::ForwardVector);
		const bool bHasNext = Seg + 1 < N - 1 || bLoop;
		const bool bHasPrev = Seg > 0 || bLoop;
		if (A > 0.7f && bHasNext)
		{
			const int32 NextA = (Seg + 1 < N - 1) ? Seg + 1 : 0;
			const FVector Next = (Points[NextA + 1] - Points[NextA]).GetSafeNormal(UE_KINDA_SMALL_NUMBER, Dir);
			Dir = FMath::Lerp(Dir, Next, (A - 0.7f) / 0.3f * 0.5f).GetSafeNormal(UE_KINDA_SMALL_NUMBER, Dir);
		}
		else if (A < 0.3f && bHasPrev)
		{
			const int32 PrevA = Seg > 0 ? Seg - 1 : N - 2;
			const FVector Prev = (Points[PrevA + 1] - Points[PrevA]).GetSafeNormal(UE_KINDA_SMALL_NUMBER, Dir);
			Dir = FMath::Lerp(Dir, Prev, (0.3f - A) / 0.3f * 0.5f).GetSafeNormal(UE_KINDA_SMALL_NUMBER, Dir);
		}
		*OutDir = Dir;
	}
	return Points[Seg] + D * A;
}

// =================================================================================================== traffic

void AApexWorldLife::InitCarTypes()
{
	using namespace ApexLifeMovers;
	int32 ProcBody = INDEX_NONE;
	int32 ProcCabin = INDEX_NONE;
	const FName PaintSlot(TEXT("M_Paint"));

	for (int32 t = 0; t < ApexLife::NumCarTypes; ++t)
	{
		ApexLife::FCarType& CT = CarTypes[t];
		CT = ApexLife::FCarType();
		const FCarDef& Def = CarDefs[t];
		for (const TCHAR* H : Def.Paints)
		{
			CT.Paints.Add(Hex(H));
		}

		UStaticMesh* Body = nullptr;
		UStaticMesh* Wheel = nullptr;
		FApexTrafficVehicleInfo Info;
		bool bInfo = false;
		FName Group = NAME_None;
		if (AssetRegistry)
		{
			bInfo = AssetRegistry->GetTrafficInfo(FName(Def.Name), Info);
			Body = (bInfo && Info.Body) ? Info.Body.Get() : AssetRegistry->GetPiece(Def.Piece);
			if (!Body)
			{
				Body = AssetRegistry->GetMesh(FName(Def.Name));
			}
			Wheel = (bInfo && Info.Wheel) ? Info.Wheel.Get() : AssetRegistry->GetMesh(FName(*FString::Printf(TEXT("%s_Wheel"), Def.Name)));
			Group = AssetRegistry->GetPieceGroup(Def.Piece);
		}
		if (Group == NAME_None)
		{
			Group = FName(TEXT("environment_props"));
		}

		if (Body)
		{
			CT.BodyBatch = NewBatch(Body, nullptr, Group, true, 100000.f, TEXT("LifeCarBody"));
		}
		if (CT.BodyBatch != INDEX_NONE)
		{
			CT.bProcedural = false;
			// Without the world Paint MI the importer's throwaway material is the same grey on every car: give the
			// paint slot this type's first colour instead (per-car paint then needs MI_W_environment_props__Paint).
			if (!AssetRegistry->GetSlotMaterial(PaintSlot, Group))
			{
				UInstancedStaticMeshComponent* ISM = Batches[CT.BodyBatch].ISM;
				const int32 Slot = ISM->GetMaterialIndex(PaintSlot);
				if (Slot != INDEX_NONE)
				{
					ISM->SetMaterial(Slot, Paint(CT.Paints[0], 0.6f, 0.3f));
				}
			}
			const FBox BB = Body->GetBoundingBox();
			CT.Length = FMath::Max(200.f, (float)BB.GetSize().X);
			CT.Width = FMath::Max(120.f, (float)BB.GetSize().Y);
			const float H = FMath::Max(100.f, (float)BB.GetSize().Z);
			CT.HeadLocal = FVector(BB.Max.X, 0.f, BB.Min.Z + 0.45f * H);
			CT.TailLocal = FVector(BB.Min.X, 0.f, BB.Min.Z + 0.55f * H);
			if (bInfo && Info.Paints.Num() > 0)
			{
				CT.Paints = Info.Paints;
			}
			if (Wheel)
			{
				// Side traffic always cruises, so its wheels are drawn turning: the baked spinning wheel (round parts plus a
				// see-through swept rim, scripts/bake_wheel_spin.py) looks the same at every angle and needs no spin.
				UStaticMesh* SpinRim = nullptr;
				if (UStaticMesh* SpinBase = ApexWheelArt::Load(Wheel, SpinRim))
				{
					CT.WheelBatch = NewBatch(SpinBase, nullptr, Group, true, 100000.f, TEXT("LifeCarWheel"));
					CT.RimBatch = NewBatch(SpinRim, nullptr, NAME_None, true, 15000.f, TEXT("LifeCarRim"));
					ApexWheelArt::ShowFullySwept(Batches[CT.RimBatch].ISM);
				}
				else
				{
					CT.WheelBatch = NewBatch(Wheel, nullptr, Group, true, 100000.f, TEXT("LifeCarWheel"));
				}
				FVector Hubs[4];
				const bool bHubs = bInfo && !Info.WheelHubs[0].IsNearlyZero() && !Info.WheelHubs[3].IsNearlyZero();
				if (bHubs)
				{
					for (int32 k = 0; k < 4; ++k)
					{
						Hubs[k] = Info.WheelHubs[k];
					}
				}
				else
				{
					// Estimated from the kit's proportions (hub X ~ 0.29 L, Y ~ 0.36 W, Z = wheel radius).
					const float R = FMath::Max(20.f, (float)Wheel->GetBoundingBox().GetExtent().Z);
					const float X = 0.29f * CT.Length;
					const float Y = 0.36f * CT.Width;
					const float CX = (float)BB.GetCenter().X;
					Hubs[0] = FVector(CX + X, -Y, R);
					Hubs[1] = FVector(CX + X, Y, R);
					Hubs[2] = FVector(CX - X, -Y, R);
					Hubs[3] = FVector(CX - X, Y, R);
				}
				// One left-side wheel mesh per vehicle, pivot at the hub: right-side hubs use yaw 180 (traffic.json notes).
				for (int32 k = 0; k < 4; ++k)
				{
					CT.WheelLocal[k] = FTransform(FRotator(0.f, Hubs[k].Y > 0.f ? 180.f : 0.f, 0.f), Hubs[k]);
				}
			}
			continue;
		}

		// Procedural fallback: a body box (+ a dark cabin on cars) with emissive head and tail lights.
		if (ProcBody == INDEX_NONE)
		{
			UMaterialInterface* BodyMat = nullptr;
			if (UMaterialInterface* Surface = LoadWorldMaterial(TEXT("M_Apex_Surface")))
			{
				// M_Apex_Surface tints from custom data 0..2, so one material carries every paint.
				if (UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Surface, this))
				{
					MID->SetVectorParameterValue(ApexConst::ParamColor, FLinearColor::White);
					MID->SetScalarParameterValue(ApexConst::ParamMetallic, 0.5f);
					MID->SetScalarParameterValue(ApexConst::ParamRoughness, 0.35f);
					Materials.Add(MID);
					BodyMat = MID;
				}
			}
			if (!BodyMat)
			{
				BodyMat = Paint(FLinearColor(0.16f, 0.17f, 0.19f), 0.5f, 0.35f);
			}
			ProcBody = NewBatch(CubeMesh, BodyMat, NAME_None, true, 90000.f, TEXT("LifeCarProcBody"));
			ProcCabin = NewBatch(CubeMesh, Paint(FLinearColor(0.012f, 0.015f, 0.022f), 0.3f, 0.1f), NAME_None, true, 90000.f, TEXT("LifeCarProcCabin"));
		}
		CT.bProcedural = true;
		CT.BodyBatch = ProcBody;
		CT.Length = Def.L;
		CT.Width = Def.W;
		const float Clear = 0.12f * Def.H;
		const float LowerH = Def.bTall ? Def.H - Clear : 0.52f * Def.H;
		CT.BodyLocal = FTransform(FQuat::Identity, FVector(0.f, 0.f, Clear + LowerH * 0.5f), FVector(Def.L, Def.W, LowerH) / 100.f);
		if (!Def.bTall)
		{
			CT.CabinBatch = ProcCabin;
			const float CabinH = Def.H - Clear - LowerH;
			CT.CabinLocal = FTransform(FQuat::Identity, FVector(-0.05f * Def.L, 0.f, Clear + LowerH + CabinH * 0.5f), FVector(0.55f * Def.L, 0.9f * Def.W, CabinH) / 100.f);
		}
		CT.HeadLocal = FVector(Def.L * 0.5f, 0.f, Clear + LowerH * 0.6f);
		CT.TailLocal = FVector(-Def.L * 0.5f, 0.f, Clear + LowerH * 0.7f);
	}
}

void AApexWorldLife::BuildTraffic()
{
	using namespace ApexLifeMovers;
	const float TrafficScale = FMath::Clamp(CVarApexWorldTraffic.GetValueOnGameThread(), 0.f, 3.f);
	if (WorldAnchors.Lanes.Num() == 0 || TrafficScale <= 0.f)
	{
		return;
	}
	FRandomStream Rng(int32(Seed ^ 0x7AFFu));

	// Pass 1: paths and wanted counts (stored in Types.Num() until the caps are known).
	float WantedCars = 0.f;
	float WantedTrail = 0.f;
	for (const FApexLanePath& A : WorldAnchors.Lanes)
	{
		ApexLife::FLane L;
		if (!L.Path.Build(A.Points, A.bLoop) || L.Path.Length < 3000.f)
		{
			continue;
		}
		L.bTrail = A.bLightTrailOnly;
		L.SpeedCms = FMath::Max(5.f, A.SpeedKmh) * ApexConst::KmhToCms;
		const float MinSpacing = L.bTrail ? 900.f : 1600.f;
		int32 Count = FMath::FloorToInt(L.Path.Length / 10000.f * FMath::Max(0.f, A.CarsPer100m) * Density * TrafficScale);
		Count = FMath::Min(Count, FMath::FloorToInt(L.Path.Length / MinSpacing));
		if (Count <= 0)
		{
			continue;
		}
		L.Types.SetNumZeroed(Count);
		(L.bTrail ? WantedTrail : WantedCars) += Count;
		Lanes.Add(MoveTemp(L));
	}
	if (Lanes.Num() == 0)
	{
		return;
	}
	// §9: life ≤ 4,500 instances in the harbor, ≤ 600 in the canyon (cars are 5 instances, trails 2).
	const float MaxCars = (bHarbor ? 600.f : 80.f) * Density;
	const float MaxTrail = (bHarbor ? 700.f : 120.f) * Density;
	const float CarScale = WantedCars > MaxCars ? MaxCars / WantedCars : 1.f;
	const float TrailScale = WantedTrail > MaxTrail ? MaxTrail / WantedTrail : 1.f;

	TrafficLightBatch = NewBatch(CubeMesh, Glow(FLinearColor::White, bNight ? 30.f : 6.f), NAME_None, true, 0.f, TEXT("LifeTrafficLights"));
	if (CVarApexWorldTrafficContact.GetValueOnGameThread() != 0)
	{
		if (UMaterialInterface* ContactMat = LoadWorldMaterial(TEXT("M_Apex_LifeContact")))
		{
			TrafficShadowBatch = NewBatch(PlaneMesh, ContactMat, NAME_None, true, ContactRange, TEXT("LifeCarContact"));
		}
	}
	const FLinearColor HeadTint(1.f, 0.9f, 0.75f);
	const FLinearColor TailTint(1.f, 0.03f, 0.05f);
	const float HeadI = bNight ? 1.f : 0.3f;
	const float TailI = bNight ? 0.7f : 0.25f;

	int32 TotalWeight = 0;
	for (const FCarDef& D : CarDefs)
	{
		TotalWeight += D.Weight;
	}

	TArray<int32> Before;
	for (ApexLife::FLane& L : Lanes)
	{
		const int32 Count = FMath::Max(1, FMath::RoundToInt(L.Types.Num() * (L.bTrail ? TrailScale : CarScale)));
		L.Spacing = L.Path.Length / Count;
		L.Offset = Rng.FRandRange(0.f, L.Spacing);
		L.Types.SetNumZeroed(Count);
		L.Seg.Init(0, Count);
		L.BodyInst.Init(INDEX_NONE, Count);
		L.CabinInst.Init(INDEX_NONE, Count);
		L.WheelInst.Init(INDEX_NONE, Count);
		L.RimInst.Init(INDEX_NONE, Count);
		L.LightInst.Init(INDEX_NONE, Count);
		L.ShadowInst.Init(INDEX_NONE, Count);
		L.LensHidden.Init(0, Count);

		Before.SetNum(Batches.Num());
		for (int32 b = 0; b < Batches.Num(); ++b)
		{
			Before[b] = Batches[b].Xforms.Num();
		}
		for (int32 c = 0; c < Count; ++c)
		{
			if (L.bTrail)
			{
				L.LightInst[c] = AddInstance(TrafficLightBatch, FTransform::Identity, HeadTint, HeadI);
				AddInstance(TrafficLightBatch, FTransform::Identity, TailTint, TailI);
				continue;
			}
			int32 Pick = Rng.RandRange(0, TotalWeight - 1);
			int32 Type = 0;
			while (Type < ApexLife::NumCarTypes - 1 && Pick >= CarDefs[Type].Weight)
			{
				Pick -= CarDefs[Type].Weight;
				++Type;
			}
			const ApexLife::FCarType& CT = CarTypes[Type];
			L.Types[c] = uint8(Type);
			const FLinearColor PaintColor = CT.Paints.Num() > 0 ? CT.Paints[Rng.RandRange(0, CT.Paints.Num() - 1)] : FLinearColor::White;
			L.BodyInst[c] = AddInstance(CT.BodyBatch, FTransform::Identity, PaintColor, 1.f, float(Type));
			if (CT.CabinBatch != INDEX_NONE)
			{
				L.CabinInst[c] = AddInstance(CT.CabinBatch, FTransform::Identity);
			}
			if (CT.WheelBatch != INDEX_NONE)
			{
				L.WheelInst[c] = AddInstance(CT.WheelBatch, FTransform::Identity);
				for (int32 k = 1; k < 4; ++k)
				{
					AddInstance(CT.WheelBatch, FTransform::Identity);
				}
			}
			if (CT.RimBatch != INDEX_NONE)
			{
				L.RimInst[c] = AddInstance(CT.RimBatch, FTransform::Identity);
				for (int32 k = 1; k < 4; ++k)
				{
					AddInstance(CT.RimBatch, FTransform::Identity);
				}
			}
			if (TrafficShadowBatch != INDEX_NONE)
			{
				L.ShadowInst[c] = AddInstance(TrafficShadowBatch, FTransform::Identity);
			}
			if (CT.bProcedural)
			{
				L.LightInst[c] = AddInstance(TrafficLightBatch, FTransform::Identity, HeadTint, HeadI);
				AddInstance(TrafficLightBatch, FTransform::Identity, TailTint, TailI);
			}
		}
		L.InstancesPerUpdate = 0;
		for (int32 b = 0; b < Batches.Num(); ++b)
		{
			const int32 Added = Batches[b].Xforms.Num() - (b < Before.Num() ? Before[b] : 0);
			if (Added > 0)
			{
				L.Ranges.Add({ b, b < Before.Num() ? Before[b] : 0, Added });
				L.InstancesPerUpdate += Added;
			}
		}
		UpdateLane(L, 0.0, false);
		if (L.bTrail)
		{
			++NumTrailLanes;
			NumTrailCars += Count;
		}
		else
		{
			NumCars += Count;
		}
	}
}

void AApexWorldLife::UpdateLane(ApexLife::FLane& L, double Now, bool bPush)
{
	const float Len = L.Path.Length;
	if (Len <= 1.f)
	{
		return;
	}
	const double Base = double(L.Offset) + double(L.SpeedCms) * Now;
	const double PrevBase = double(L.Offset) + double(L.SpeedCms) * L.LastPush;
	const int32 N = L.Seg.Num();
	ApexLife::FBatch* LightBatch = Batches.IsValidIndex(TrafficLightBatch) ? &Batches[TrafficLightBatch] : nullptr;
	// Teleport (no motion vectors) when the lane was not pushed for a while (out of range, over budget, or the camera
	// jumped) or a car on an open lane wrapped back to its start: otherwise the renderer sees the whole jump as one
	// frame of motion.
	const bool bTeleportAllowed = CVarApexWorldTrafficTeleport.GetValueOnGameThread() != 0;
	bool bTeleport = bTeleportAllowed && (L.LastPush < 0.0 || Now - L.LastPush > 0.25);
	for (int32 c = 0; c < N; ++c)
	{
		// Constant spacing; past the far end a car teleports back to the start (hidden behind buildings / closures).
		const float S = ApexLifeMovers::PositiveFmod(Base + double(c) * L.Spacing, Len);
		if (bTeleportAllowed && !bTeleport && !L.Path.bLoop && S < ApexLifeMovers::PositiveFmod(PrevBase + double(c) * L.Spacing, Len))
		{
			bTeleport = true;
		}
		FVector Dir;
		const FVector P = L.Path.Sample(S, L.Seg[c], &Dir);
		const bool bHide = bLensClear && BlocksLens(P, L.bTrail ? 300.f : CarTypes[L.Types[c]].Length * 0.6f);
		if (L.LensHidden.IsValidIndex(c) && L.LensHidden[c] != uint8(bHide))
		{
			// Hidden <-> shown is a jump (from a point to the car or back), not motion: push the lane as a teleport,
			// or the restored car smears a frame of garbage velocity across the shot after the lens clearance ends.
			if (bTeleportAllowed)
			{
				bTeleport = true;
			}
			if (!bHide)
			{
				++NumLensRestored;
				NumLensRestoredTeleport += bTeleportAllowed ? 1 : 0;
			}
			L.LensHidden[c] = uint8(bHide);
		}
		if (bHide)
		{
			// Keep the lens clear for a staged shot: squash every instance of this car to a point.
			const FTransform Hidden = ApexLifeMovers::Collapsed(P);
			if (!L.bTrail)
			{
				const ApexLife::FCarType& HT = CarTypes[L.Types[c]];
				if (L.BodyInst[c] != INDEX_NONE)
				{
					Batches[HT.BodyBatch].Xforms[L.BodyInst[c]] = Hidden;
				}
				if (L.CabinInst[c] != INDEX_NONE)
				{
					Batches[HT.CabinBatch].Xforms[L.CabinInst[c]] = Hidden;
				}
				if (L.WheelInst[c] != INDEX_NONE)
				{
					for (int32 k = 0; k < 4; ++k)
					{
						Batches[HT.WheelBatch].Xforms[L.WheelInst[c] + k] = Hidden;
						if (L.RimInst[c] != INDEX_NONE) { Batches[HT.RimBatch].Xforms[L.RimInst[c] + k] = Hidden; }
					}
				}
			}
			if (L.ShadowInst[c] != INDEX_NONE)
			{
				Batches[TrafficShadowBatch].Xforms[L.ShadowInst[c]] = Hidden;
			}
			if (LightBatch && L.LightInst[c] != INDEX_NONE)
			{
				LightBatch->Xforms[L.LightInst[c]] = Hidden;
				LightBatch->Xforms[L.LightInst[c] + 1] = Hidden;
			}
			++NumLensHidden;
			continue;
		}
		const FQuat Q = FRotationMatrix::MakeFromXZ(Dir, FVector::UpVector).ToQuat();
		const FTransform Car(Q, P);
		if (L.bTrail)
		{
			if (LightBatch && L.LightInst[c] != INDEX_NONE)
			{
				// Streaks: 1.6 m long so they read as light trails at range.
				LightBatch->Xforms[L.LightInst[c]] = FTransform(Q, P + Q.RotateVector(FVector(220.f, 0.f, 70.f)), FVector(1.6f, 1.4f, 0.18f));
				LightBatch->Xforms[L.LightInst[c] + 1] = FTransform(Q, P + Q.RotateVector(FVector(-220.f, 0.f, 85.f)), FVector(1.6f, 1.4f, 0.18f));
			}
			continue;
		}
		const ApexLife::FCarType& CT = CarTypes[L.Types[c]];
		if (L.BodyInst[c] != INDEX_NONE)
		{
			Batches[CT.BodyBatch].Xforms[L.BodyInst[c]] = CT.BodyLocal * Car;
		}
		if (L.CabinInst[c] != INDEX_NONE)
		{
			Batches[CT.CabinBatch].Xforms[L.CabinInst[c]] = CT.CabinLocal * Car;
		}
		if (L.WheelInst[c] != INDEX_NONE)
		{
			TArray<FTransform>& W = Batches[CT.WheelBatch].Xforms;
			for (int32 k = 0; k < 4; ++k)
			{
				W[L.WheelInst[c] + k] = CT.WheelLocal[k] * Car;
				if (L.RimInst[c] != INDEX_NONE) { Batches[CT.RimBatch].Xforms[L.RimInst[c] + k] = CT.WheelLocal[k] * Car; }
			}
		}
		if (L.ShadowInst[c] != INDEX_NONE)
		{
			// The material fades to nothing over the outer 60 cm on every side.
			Batches[TrafficShadowBatch].Xforms[L.ShadowInst[c]] = FTransform(Q, P + Q.RotateVector(FVector(0.f, 0.f, 2.5f)),
				FVector((CT.Length + 120.f) * 0.01f, (CT.Width + 120.f) * 0.01f, 1.f));
		}
		if (LightBatch && L.LightInst[c] != INDEX_NONE)
		{
			const FVector LampScale(0.06f, CT.Width * 0.0075f, 0.12f);
			LightBatch->Xforms[L.LightInst[c]] = FTransform(Q, P + Q.RotateVector(CT.HeadLocal), LampScale);
			LightBatch->Xforms[L.LightInst[c] + 1] = FTransform(Q, P + Q.RotateVector(CT.TailLocal), LampScale);
		}
	}
	if (!bPush)
	{
		return;
	}
	const bool bRebuild = !ApexLife::CheapBatches();
	L.LastPush = Now;
	NumTeleportPushes += bTeleport ? 1 : 0;
	for (const ApexLife::FRange& R : L.Ranges)
	{
		ApexLife::FBatch& B = Batches[R.Batch];
		if (B.ISM && B.ISM->GetInstanceCount() >= R.Start + R.Count)
		{
			B.ISM->BatchUpdateInstancesTransforms(R.Start, TArrayView<const FTransform>(B.Xforms.GetData() + R.Start, R.Count),
				/*bWorldSpace*/ false, /*bMarkRenderStateDirty*/ bRebuild, bTeleport);
		}
	}
}

bool AApexWorldLife::GetLensTestSubject(bool bCar, int32 Pick, FVector& OutLoc, FVector& OutDir) const
{
	using namespace ApexLifeMovers;
	const UWorld* World = GetWorld();
	if (!bInitialized || !World)
	{
		return false;
	}
	// Same clock and sampling as TickMovers / UpdateLane, so the answer matches what is drawn this frame.
	const double Now = World->GetTimeSeconds() - StartTime;
	int32 Seen = 0;
	if (bCar)
	{
		for (const ApexLife::FLane& L : Lanes)
		{
			if (L.bTrail || L.Path.Length <= 1.f)
			{
				continue;
			}
			for (int32 c = 0; c < L.BodyInst.Num(); ++c)
			{
				if (L.BodyInst[c] == INDEX_NONE || Seen++ < Pick)
				{
					continue;
				}
				int32 Seg = 0;
				OutLoc = L.Path.Sample(PositiveFmod(double(L.Offset) + double(L.SpeedCms) * Now + double(c) * L.Spacing, L.Path.Length), Seg, &OutDir);
				return true;
			}
		}
		return false;
	}
	for (const ApexLife::FMover& M : Movers)
	{
		const bool bFlyer = M.Kind == EApexFlightKind::Drone || M.Kind == EApexFlightKind::Airship || M.Kind == EApexFlightKind::Balloon
			|| M.Kind == EApexFlightKind::Heli;
		if (!bFlyer || !FlightPaths.IsValidIndex(M.Path) || M.PartCount == 0 || Seen++ < Pick)
		{
			continue;
		}
		const ApexLife::FPath& Path = FlightPaths[M.Path];
		int32 Seg = 0;
		OutLoc = Path.Sample(PositiveFmod(double(M.S0) + double(M.SpeedCms) * Now, Path.Length), Seg, &OutDir);
		if (M.BobAmp > 0.f)
		{
			OutLoc.Z += M.BobAmp * FMath::Sin(2.f * UE_PI * M.BobHz * float(FMath::Fmod(Now, 3600.0)) + M.Phase);
		}
		return true;
	}
	return false;
}

int32 AApexWorldLife::TickTraffic(double Now, const FVector& CamLoc, bool bRescore, int32 Budget)
{
	using namespace ApexLifeMovers;
	if (Lanes.Num() == 0)
	{
		return 0;
	}
	if (bRescore)
	{
		NearLanes.Reset();
		for (int32 i = 0; i < Lanes.Num(); ++i)
		{
			ApexLife::FLane& L = Lanes[i];
			L.CamDist = FMath::Sqrt((float)L.Path.Bounds.ComputeSquaredDistanceToPoint(CamLoc));
			if (L.CamDist < (L.bTrail ? TrailLaneRange : NearLaneRange))
			{
				NearLanes.Add(i);
			}
		}
		NearLanes.Sort([this](int32 A, int32 B) { return Lanes[A].CamDist < Lanes[B].CamDist; });
		if (LaneCursor >= NearLanes.Num())
		{
			LaneCursor = 0;
		}
	}
	const int32 N = NearLanes.Num();
	int32 Used = 0;
	for (int32 k = 0; k < N; ++k)
	{
		const int32 Slot = (LaneCursor + k) % N;
		ApexLife::FLane& L = Lanes[NearLanes[Slot]];
		if (Used > 0 && Used + L.InstancesPerUpdate > Budget)
		{
			// Over the per-frame budget: the rest go first next frame (they keep their timeline, only refresh later).
			LaneCursor = Slot;
			return Used;
		}
		UpdateLane(L, Now, true);
		Used += L.InstancesPerUpdate;
	}
	return Used;
}

// =================================================================================================== flights: build

ApexLife::FPart* AApexWorldLife::AddPart(int32 Batch, const FTransform& Local, const FLinearColor& Tint, float Intensity)
{
	const int32 Inst = AddInstance(Batch, Local, Tint, Intensity, 0.f, FMath::FRand() * 2.f * UE_PI);
	if (Inst == INDEX_NONE)
	{
		return nullptr;
	}
	ApexLife::FPart& P = Parts.AddDefaulted_GetRef();
	P.Batch = Batch;
	P.Inst = Inst;
	P.Local = Local;
	return &P;
}

int32 AApexWorldLife::AddLoopPath(const FVector& Center, float RadiusX, float RadiusY, float YawDeg, float HeightAboveGround, int32 NumPoints, float Wobble, FRandomStream& Rng)
{
	TArray<FVector> Pts;
	Pts.Reserve(NumPoints);
	const FQuat Q(FVector::UpVector, FMath::DegreesToRadians(YawDeg));
	const float Dir = Rng.FRand() < 0.5f ? -1.f : 1.f;   // clockwise or not
	for (int32 i = 0; i < NumPoints; ++i)
	{
		const float A = Dir * 2.f * UE_PI * i / NumPoints;
		const float R = 1.f + Rng.FRandRange(-Wobble, Wobble);
		const FVector Off = Q.RotateVector(FVector(FMath::Cos(A) * RadiusX * R, FMath::Sin(A) * RadiusY * R, 0.f));
		const FVector XY = Center + Off;
		const float Z = GroundZ(FVector2D(XY)) + HeightAboveGround * (1.f + Rng.FRandRange(-0.08f, 0.08f));
		Pts.Add(FVector(XY.X, XY.Y, Z));
	}
	ApexLife::FPath P;
	if (!P.Build(Pts, true))
	{
		return INDEX_NONE;
	}
	return FlightPaths.Add(MoveTemp(P));
}

void AApexWorldLife::AddDrone(int32 PathIndex, float S0, float SpeedCms, FRandomStream& Rng)
{
	const int32 Body = NamedBatch(TEXT("LifeDroneBody"), CubeMesh, [this] { return Paint(FLinearColor(0.03f, 0.032f, 0.04f), 0.6f, 0.35f); });
	FlightGlowBatch = NamedBatch(TEXT("LifeFlightGlow"), CubeMesh, [this] { return Glow(FLinearColor::White, bNight ? 40.f : 12.f); });
	if (Body == INDEX_NONE)
	{
		return;
	}
	ApexLife::FMover M;
	M.Path = PathIndex;
	M.S0 = S0;
	M.SpeedCms = SpeedCms;
	M.BobAmp = 80.f;
	M.BobHz = Rng.FRandRange(0.15f, 0.35f);
	M.Phase = Rng.FRandRange(0.f, 2.f * UE_PI);
	M.Kind = EApexFlightKind::Drone;
	M.PartStart = Parts.Num();
	AddPart(Body, FTransform(FQuat::Identity, FVector::ZeroVector, FVector(1.1f, 1.1f, 0.25f)));
	AddPart(Body, FTransform(FRotator(0.f, 45.f, 0.f), FVector::ZeroVector, FVector(1.7f, 0.12f, 0.06f)));
	AddPart(Body, FTransform(FRotator(0.f, -45.f, 0.f), FVector::ZeroVector, FVector(1.7f, 0.12f, 0.06f)));
	AddPart(FlightGlowBatch, FTransform(FQuat::Identity, FVector(0.f, -70.f, 0.f), FVector(0.22f)), FLinearColor(1.f, 0.05f, 0.05f));
	AddPart(FlightGlowBatch, FTransform(FQuat::Identity, FVector(0.f, 70.f, 0.f), FVector(0.22f)), FLinearColor(0.05f, 1.f, 0.2f));
	if (ApexLife::FPart* Strobe = AddPart(FlightGlowBatch, FTransform(FQuat::Identity, FVector(0.f, 0.f, -22.f), FVector(0.3f)), FLinearColor::White, 1.5f))
	{
		Strobe->BlinkHz = 1.1f;
		Strobe->BlinkPhase = Rng.FRand();
	}
	M.PartCount = Parts.Num() - M.PartStart;
	Movers.Add(M);
	++NumDrones;
	++NumFlights;
}

void AApexWorldLife::AddPathHeli(int32 PathIndex, float S0, float SpeedCms, FRandomStream& Rng)
{
	const int32 Body = NamedBatch(TEXT("LifeHeliBody"), SphereMesh, [this] { return Paint(FLinearColor(0.05f, 0.08f, 0.16f), 0.5f, 0.35f); });
	const int32 Boom = NamedBatch(TEXT("LifeHeliBoom"), CubeMesh, [this] { return Paint(FLinearColor(0.05f, 0.08f, 0.16f), 0.5f, 0.35f); });
	const int32 Rotor = NamedBatch(TEXT("LifeHeliRotor"), CubeMesh, [this] { return Paint(FLinearColor(0.02f, 0.02f, 0.025f), 0.3f, 0.5f); });
	FlightGlowBatch = NamedBatch(TEXT("LifeFlightGlow"), CubeMesh, [this] { return Glow(FLinearColor::White, bNight ? 40.f : 12.f); });
	if (Body == INDEX_NONE || Boom == INDEX_NONE || Rotor == INDEX_NONE)
	{
		return;
	}
	ApexLife::FMover M;
	M.Path = PathIndex;
	M.S0 = S0;
	M.SpeedCms = SpeedCms;
	M.BobAmp = 100.f;
	M.BobHz = 0.2f;
	M.Phase = Rng.FRandRange(0.f, 2.f * UE_PI);
	M.Kind = EApexFlightKind::Heli;
	M.PartStart = Parts.Num();
	AddPart(Body, FTransform(FQuat::Identity, FVector::ZeroVector, FVector(3.6f, 1.7f, 1.7f)));
	AddPart(Boom, FTransform(FQuat::Identity, FVector(-400.f, 0.f, 40.f), FVector(4.2f, 0.35f, 0.35f)));
	for (int32 b = 0; b < 2; ++b)
	{
		if (ApexLife::FPart* Blade = AddPart(Rotor, FTransform(FRotator(0.f, b * 90.f, 0.f), FVector(0.f, 0.f, 120.f), FVector(10.5f, 0.25f, 0.04f))))
		{
			Blade->SpinDegPerSec = 700.f;
		}
	}
	if (ApexLife::FPart* Strobe = AddPart(FlightGlowBatch, FTransform(FQuat::Identity, FVector(0.f, 0.f, -95.f), FVector(0.3f)), FLinearColor(1.f, 0.1f, 0.1f), 1.5f))
	{
		Strobe->BlinkHz = 1.3f;
		Strobe->BlinkPhase = Rng.FRand();
	}
	M.PartCount = Parts.Num() - M.PartStart;
	Movers.Add(M);
	++NumFlights;
}

void AApexWorldLife::AddAirship(int32 PathIndex, float S0, float SpeedCms, FRandomStream& Rng)
{
	const int32 Hull = NamedBatch(TEXT("LifeAirHull"), SphereMesh, [this] { return Paint(FLinearColor(0.05f, 0.055f, 0.07f), 0.4f, 0.45f); });
	const int32 Fin = NamedBatch(TEXT("LifeAirFin"), CubeMesh, [this] { return Paint(FLinearColor(0.04f, 0.045f, 0.06f), 0.4f, 0.45f); });
	const int32 Gondola = NamedBatch(TEXT("LifeAirGondola"), CubeMesh, [this] { return Paint(FLinearColor(0.02f, 0.022f, 0.03f), 0.5f, 0.3f); });
	const int32 Screen = NamedBatch(TEXT("LifeAirScreen"), CubeMesh, [this]
	{
		UMaterialInterface* M = ApexSignage::ApprovedAdScreen(LoadWorldMaterial(TEXT("MI_W_BillboardScreen")));
		if (M)
		{
			Materials.Add(M);
			return M;
		}
		return Glow(FLinearColor(0.9f, 0.12f, 0.75f), 5.f);
	});
	FlightGlowBatch = NamedBatch(TEXT("LifeFlightGlow"), CubeMesh, [this] { return Glow(FLinearColor::White, bNight ? 40.f : 12.f); });
	if (Hull == INDEX_NONE || Fin == INDEX_NONE || Gondola == INDEX_NONE)
	{
		return;
	}
	ApexLife::FMover M;
	M.Path = PathIndex;
	M.S0 = S0;
	M.SpeedCms = SpeedCms;
	M.BobAmp = 250.f;
	M.BobHz = 0.04f;
	M.Phase = Rng.FRandRange(0.f, 2.f * UE_PI);
	M.Kind = EApexFlightKind::Airship;
	M.PartStart = Parts.Num();
	AddPart(Hull, FTransform(FQuat::Identity, FVector::ZeroVector, FVector(40.f, 11.f, 11.f)));
	AddPart(Fin, FTransform(FQuat::Identity, FVector(-1800.f, 0.f, 300.f), FVector(7.f, 0.3f, 5.f)));
	AddPart(Fin, FTransform(FQuat::Identity, FVector(-1800.f, 0.f, 0.f), FVector(7.f, 9.f, 0.3f)));
	AddPart(Gondola, FTransform(FQuat::Identity, FVector(100.f, 0.f, -620.f), FVector(9.f, 2.6f, 2.f)));
	if (Screen != INDEX_NONE)
	{
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			AddPart(Screen, FTransform(FQuat::Identity, FVector(0.f, Side * 555.f, 0.f), FVector(20.f, 0.1f, 5.5f)));
		}
	}
	AddPart(FlightGlowBatch, FTransform(FQuat::Identity, FVector(0.f, -560.f, -450.f), FVector(0.6f)), FLinearColor(1.f, 0.05f, 0.05f));
	AddPart(FlightGlowBatch, FTransform(FQuat::Identity, FVector(0.f, 560.f, -450.f), FVector(0.6f)), FLinearColor(0.05f, 1.f, 0.2f));
	if (ApexLife::FPart* Strobe = AddPart(FlightGlowBatch, FTransform(FQuat::Identity, FVector(2010.f, 0.f, 0.f), FVector(0.8f)), FLinearColor::White, 2.f))
	{
		Strobe->BlinkHz = 0.8f;
		Strobe->BlinkPhase = Rng.FRand();
	}
	M.PartCount = Parts.Num() - M.PartStart;
	Movers.Add(M);
	++NumFlights;
}

void AApexWorldLife::AddBalloon(int32 PathIndex, float S0, float SpeedCms, FRandomStream& Rng)
{
	// The moored balloons of the canyon camp, when the kit is there: patterned envelope, skirt, basket and lines in one mesh.
	const int32 Pattern = Rng.RandRange(0, 2);
	static const TCHAR* Kit[3] = { TEXT("SM_Canyon_Camp_Balloon_A"), TEXT("SM_Canyon_Camp_Balloon_B"), TEXT("SM_Canyon_Camp_Balloon_C") };
	if (UStaticMesh* Mesh = !bHarbor && AssetRegistry ? AssetRegistry->GetMesh(FName(Kit[Pattern])) : nullptr)
	{
		const int32 Whole = NamedBatch(FName(*FString::Printf(TEXT("LifeBalloonKit%d"), Pattern)), Mesh, [] { return static_cast<UMaterialInterface*>(nullptr); });
		if (Whole != INDEX_NONE)
		{
			ApexLife::FMover K;
			K.Path = PathIndex;
			K.S0 = S0;
			K.SpeedCms = SpeedCms;
			K.BobAmp = 500.f;
			K.BobHz = 0.025f;
			K.Phase = Rng.FRandRange(0.f, 2.f * UE_PI);
			K.Kind = EApexFlightKind::Balloon;
			K.PartStart = Parts.Num();
			AddPart(Whole, FTransform(FRotator(0.f, Rng.FRandRange(0.f, 360.f), 0.f), FVector::ZeroVector, FVector::OneVector));
			K.PartCount = Parts.Num() - K.PartStart;
			Movers.Add(K);
			++NumFlights;
			return;
		}
	}
	static const TCHAR* Colors[4] = { TEXT("E8462A"), TEXT("F2B705"), TEXT("2E86DE"), TEXT("C2185B") };
	const int32 ColorIndex = Rng.RandRange(0, 3);
	const FLinearColor Color = ApexLifeMovers::Hex(Colors[ColorIndex]);
	const int32 Envelope = NamedBatch(FName(*FString::Printf(TEXT("LifeBalloon%d"), ColorIndex)), SphereMesh, [this, Color] { return Paint(Color, 0.f, 0.65f); });
	const int32 Skirt = NamedBatch(TEXT("LifeBalloonSkirt"), ConeMesh, [this] { return Paint(FLinearColor(0.12f, 0.08f, 0.06f), 0.f, 0.8f); });
	const int32 Basket = NamedBatch(TEXT("LifeBalloonBasket"), CubeMesh, [this] { return Paint(FLinearColor(0.25f, 0.15f, 0.07f), 0.f, 0.85f); });
	FlightGlowBatch = NamedBatch(TEXT("LifeFlightGlow"), CubeMesh, [this] { return Glow(FLinearColor::White, bNight ? 40.f : 12.f); });
	if (Envelope == INDEX_NONE || Basket == INDEX_NONE)
	{
		return;
	}
	ApexLife::FMover M;
	M.Path = PathIndex;
	M.S0 = S0;
	M.SpeedCms = SpeedCms;
	M.BobAmp = 500.f;
	M.BobHz = 0.025f;
	M.Phase = Rng.FRandRange(0.f, 2.f * UE_PI);
	M.Kind = EApexFlightKind::Balloon;
	M.PartStart = Parts.Num();
	AddPart(Envelope, FTransform(FQuat::Identity, FVector(0.f, 0.f, 1500.f), FVector(16.f, 16.f, 19.f)));
	if (Skirt != INDEX_NONE)
	{
		// Cone tip up by default: flip it so the skirt narrows toward the basket.
		AddPart(Skirt, FTransform(FRotator(180.f, 0.f, 0.f), FVector(0.f, 0.f, 520.f), FVector(6.f, 6.f, 4.f)));
	}
	AddPart(Basket, FTransform(FQuat::Identity, FVector::ZeroVector, FVector(1.4f, 1.4f, 1.1f)));
	AddPart(FlightGlowBatch, FTransform(FQuat::Identity, FVector(0.f, 0.f, 250.f), FVector(0.5f)), FLinearColor(1.f, 0.55f, 0.15f), 0.6f);
	M.PartCount = Parts.Num() - M.PartStart;
	Movers.Add(M);
	++NumFlights;
}

void AApexWorldLife::AddBirdFlock(int32 PathIndex, int32 NumBirds, float SpeedCms, FRandomStream& Rng)
{
	const int32 Bird = NamedBatch(TEXT("LifeBird"), CubeMesh, [this] { return Paint(FLinearColor(0.015f, 0.015f, 0.018f), 0.f, 0.9f); });
	if (Bird == INDEX_NONE || NumBirds <= 0)
	{
		return;
	}
	ApexLife::FMover M;
	M.Path = PathIndex;
	M.SpeedCms = SpeedCms;
	M.BobAmp = 300.f;
	M.BobHz = 0.08f;
	M.Phase = Rng.FRandRange(0.f, 2.f * UE_PI);
	M.Kind = EApexFlightKind::Birds;
	M.PartStart = Parts.Num();
	for (int32 i = 0; i < NumBirds; ++i)
	{
		const FVector Off(Rng.FRandRange(-1500.f, 1500.f), Rng.FRandRange(-1500.f, 1500.f), Rng.FRandRange(-400.f, 400.f));
		if (ApexLife::FPart* P = AddPart(Bird, FTransform(FQuat::Identity, Off, FVector(0.22f, 0.9f, 0.035f))))
		{
			// No bird mesh or WPO flap material yet: the wing span pumps on the CPU (one instance per bird).
			P->FlapHz = Rng.FRandRange(2.5f, 4.f);
			P->BlinkPhase = Rng.FRandRange(0.f, 2.f * UE_PI);
			P->Wander = FVector(Rng.FRandRange(200.f, 500.f), Rng.FRandRange(200.f, 500.f), Rng.FRandRange(100.f, 250.f));
		}
	}
	M.PartCount = Parts.Num() - M.PartStart;
	Movers.Add(M);
	++NumFlights;
}

void AApexWorldLife::AddDustDevil(int32 PathIndex, float SpeedCms, FRandomStream& Rng)
{
	const FName Key(TEXT("LifeDust"));
	if (!NamedBatches.Contains(Key))
	{
		// The soft smoke quads (M_Apex_Smoke, UV disc), tinted per instance (custom data 0..2). Not M_Apex_Steam: that
		// measures its plume from a fixed centre in custom data, which a moving, spinning devil does not have.
		UMaterialInterface* Mat = SoftBeamMaterial(FLinearColor::White, 0.2f, 1.2f);
		if (UMaterialInstanceDynamic* MID = Cast<UMaterialInstanceDynamic>(Mat))
		{
			MID->SetScalarParameterValue(TEXT("UVFalloff"), 1.f);
		}
		if (!Mat)
		{
			return;   // an opaque fallback would be a solid column; skip instead
		}
		const int32 B = NewBatch(PlaneMesh, Mat, NAME_None, true, 0.f, TEXT("LifeDust"));
		if (B == INDEX_NONE)
		{
			return;
		}
		Batches[B].ISM->SetBoundsScale(2.f);
		NamedBatches.Add(Key, B);
	}
	const int32 Dust = NamedBatches[Key];
	const FLinearColor Sand(0.85f, 0.62f, 0.4f);
	ApexLife::FMover M;
	M.Path = PathIndex;
	M.SpeedCms = SpeedCms;
	M.Kind = EApexFlightKind::Balloon;   // slow ground drifter; Kind is informational only
	M.PartStart = Parts.Num();
	const float YawStep = 90.f;   // the smoke material is one-sided: planes back to back
	const float Spin = Rng.FRandRange(40.f, 80.f);
	for (int32 q = 0; q < 4; ++q)
	{
		if (ApexLife::FPart* P = AddPart(Dust, FTransform(FRotator(0.f, q * YawStep, 90.f), FVector(0.f, 0.f, 1500.f), FVector(8.f, 30.f, 1.f)), Sand))
		{
			P->SpinDegPerSec = Spin;
		}
	}
	for (int32 q = 0; q < 2; ++q)
	{
		if (ApexLife::FPart* P = AddPart(Dust, FTransform(FRotator(0.f, 45.f + q * YawStep, 90.f), FVector(0.f, 0.f, 350.f), FVector(16.f, 7.f, 1.f)), Sand))
		{
			P->SpinDegPerSec = Spin * 1.5f;
		}
	}
	M.PartCount = Parts.Num() - M.PartStart;
	Movers.Add(M);
	++NumFlights;
}

bool AApexWorldLife::AddTrain(int32 PathIndex, int32 NumTrainCars, float SpeedCms)
{
	if (!AssetRegistry || NumTrainCars <= 0)
	{
		return false;
	}
	UStaticMesh* Lead = AssetRegistry->GetPiece(EApexPiece::SP_MetroLead);
	if (!Lead)
	{
		return false;
	}
	UStaticMesh* Mid = AssetRegistry->GetPiece(EApexPiece::SP_MetroMid);
	UStaticMesh* Tail = AssetRegistry->GetPiece(EApexPiece::SP_MetroTail);
	const FName Group = AssetRegistry->GetPieceGroup(EApexPiece::SP_MetroLead);
	float Behind = 0.f;
	for (int32 c = 0; c < NumTrainCars; ++c)
	{
		UStaticMesh* Mesh = c == 0 ? Lead : (c == NumTrainCars - 1 && Tail ? Tail : (Mid ? Mid : Lead));
		const TCHAR* Key = Mesh == Lead ? TEXT("LifeMetroLead") : (Mesh == Tail ? TEXT("LifeMetroTail") : TEXT("LifeMetroMid"));
		const int32 B = NamedBatch(Key, Mesh, [] { return (UMaterialInterface*)nullptr; }, Group);
		if (B == INDEX_NONE)
		{
			continue;
		}
		const FBox BB = Mesh->GetBoundingBox();
		const float Len = FMath::Max(500.f, (float)BB.GetSize().X);
		ApexLife::FMover M;
		M.Path = PathIndex;
		M.S0 = -(Behind + Len * 0.5f);
		M.SpeedCms = SpeedCms;
		M.bPitch = true;
		M.Kind = EApexFlightKind::Train;
		M.PartStart = Parts.Num();
		AddPart(B, FTransform(FVector(-BB.GetCenter().X, -BB.GetCenter().Y, -BB.Min.Z)));
		M.PartCount = Parts.Num() - M.PartStart;
		Movers.Add(M);
		Behind += Len + 60.f;
	}
	++NumFlights;
	return true;
}

void AApexWorldLife::BuildFlights()
{
	using namespace ApexLifeMovers;
	const AApexTrack* Track = TrackPtr.Get();
	if (!Track || Track->GetNumRoads() == 0)
	{
		return;
	}
	FRandomStream Rng(int32(Seed ^ 0xF11Eu));
	bool bHasKind[6] = { false, false, false, false, false, false };

	// Paths the generators and set pieces asked for.
	for (const FApexFlightPath& F : WorldAnchors.Flights)
	{
		ApexLife::FPath P;
		if (!P.Build(F.Points, F.bLoop))
		{
			continue;
		}
		const int32 PathIndex = FlightPaths.Add(MoveTemp(P));
		const float Speed = FMath::Max(1.f, F.SpeedKmh) * ApexConst::KmhToCms;
		const int32 Count = FMath::Max(1, F.Count);
		const float Len = FlightPaths[PathIndex].Length;
		const int32 KindIndex = FMath::Clamp((int32)F.Kind, 0, 5);
		bHasKind[KindIndex] = true;
		switch (F.Kind)
		{
		case EApexFlightKind::Drone:
			for (int32 i = 0; i < Count; ++i)
			{
				AddDrone(PathIndex, Len * i / Count, Speed, Rng);
			}
			break;
		case EApexFlightKind::Airship:
			for (int32 i = 0; i < Count; ++i)
			{
				AddAirship(PathIndex, Len * i / Count, Speed, Rng);
			}
			break;
		case EApexFlightKind::Heli:
			for (int32 i = 0; i < Count; ++i)
			{
				AddPathHeli(PathIndex, Len * i / Count, Speed, Rng);
			}
			break;
		case EApexFlightKind::Balloon:
			for (int32 i = 0; i < Count; ++i)
			{
				AddBalloon(PathIndex, Len * i / Count, Speed, Rng);
			}
			break;
		case EApexFlightKind::Birds:
			AddBirdFlock(PathIndex, Count > 1 ? Count : FMath::Max(10, FMath::RoundToInt(30 * Density)), Speed, Rng);
			break;
		case EApexFlightKind::Train:
			// Only when the SP_Metro* pieces exist; Count = cars in the train (default 4).
			bHasKind[KindIndex] = AddTrain(PathIndex, Count > 1 ? Count : 4, Speed);
			break;
		default:
			break;
		}
	}

	// Defaults for whatever nobody asked for.
	const TArray<FApexTrackSample>& Main = Track->GetRoad(0).Samples;
	if (Main.Num() == 0)
	{
		return;
	}
	const FBox2D TB = TrackBounds();
	const FVector2D TC = TB.GetCenter();
	const FVector2D TE = TB.GetExtent();
	auto RandomRoadside = [&Main, &Rng](float MinOff, float MaxOff) -> FVector
	{
		const FApexTrackSample& S = Main[Rng.RandRange(0, Main.Num() - 1)];
		const float Side = Rng.FRand() < 0.5f ? -1.f : 1.f;
		return S.Location + S.Right.GetSafeNormal2D() * Side * Rng.FRandRange(MinOff, MaxOff);
	};

	if (bHarbor)
	{
		if (!bHasKind[(int32)EApexFlightKind::Drone])
		{
			// 40 traffic drones at 30..80 m, five per loop.
			const int32 Total = FMath::Max(5, FMath::RoundToInt(40.f * Density));
			int32 Made = 0;
			while (Made < Total)
			{
				const FVector C = RandomRoadside(5000.f, 45000.f);
				const int32 PathIndex = AddLoopPath(C, Rng.FRandRange(15000.f, 40000.f), Rng.FRandRange(10000.f, 30000.f), Rng.FRandRange(0.f, 180.f), Rng.FRandRange(3000.f, 8000.f), 20, 0.15f, Rng);
				if (PathIndex == INDEX_NONE)
				{
					break;
				}
				const float Speed = Rng.FRandRange(40.f, 70.f) * ApexConst::KmhToCms;
				const int32 K = FMath::Min(5, Total - Made);
				const float Len = FlightPaths[PathIndex].Length;
				for (int32 k = 0; k < K; ++k)
				{
					AddDrone(PathIndex, Len * (k + Rng.FRandRange(-0.2f, 0.2f)) / K, Speed, Rng);
				}
				Made += K;
			}
		}
		if (!bHasKind[(int32)EApexFlightKind::Airship])
		{
			// 5 airships circling at 250..400 m and 15 km/h.
			const int32 N = FMath::Max(2, FMath::RoundToInt(5.f * Density));
			const float BaseR = FMath::Clamp(0.35f * (float)TE.GetMax(), 80000.f, 160000.f);
			for (int32 i = 0; i < N; ++i)
			{
				const FVector C(TC.X + Rng.FRandRange(-0.35f, 0.35f) * TE.X, TC.Y + Rng.FRandRange(-0.35f, 0.35f) * TE.Y, 0.f);
				const float R = BaseR * Rng.FRandRange(0.8f, 1.2f);
				const int32 PathIndex = AddLoopPath(C, R, R * Rng.FRandRange(0.6f, 1.f), Rng.FRandRange(0.f, 180.f), Rng.FRandRange(25000.f, 40000.f), 32, 0.05f, Rng);
				if (PathIndex != INDEX_NONE)
				{
					AddAirship(PathIndex, Rng.FRand() * FlightPaths[PathIndex].Length, 15.f * ApexConst::KmhToCms, Rng);
				}
			}
		}
	}
	else
	{
		if (!bHasKind[(int32)EApexFlightKind::Balloon])
		{
			// 8 hot-air balloons drifting at 150..400 m.
			const int32 N = FMath::Max(3, FMath::RoundToInt(8.f * Density));
			for (int32 i = 0; i < N; ++i)
			{
				const FVector C(TC.X + Rng.FRandRange(-0.8f, 0.8f) * TE.X, TC.Y + Rng.FRandRange(-0.8f, 0.8f) * TE.Y, 0.f);
				const float R = Rng.FRandRange(25000.f, 60000.f);
				const int32 PathIndex = AddLoopPath(C, R, R * Rng.FRandRange(0.6f, 1.f), Rng.FRandRange(0.f, 180.f), Rng.FRandRange(15000.f, 40000.f), 24, 0.1f, Rng);
				if (PathIndex != INDEX_NONE)
				{
					AddBalloon(PathIndex, Rng.FRand() * FlightPaths[PathIndex].Length, Rng.FRandRange(6.f, 10.f) * ApexConst::KmhToCms, Rng);
				}
			}
		}
		if (!bHasKind[(int32)EApexFlightKind::Birds])
		{
			// 3 flocks of 30.
			for (int32 i = 0; i < 3; ++i)
			{
				const FVector C = RandomRoadside(10000.f, 60000.f);
				const float R = Rng.FRandRange(20000.f, 45000.f);
				const int32 PathIndex = AddLoopPath(C, R, R * Rng.FRandRange(0.5f, 1.f), Rng.FRandRange(0.f, 180.f), Rng.FRandRange(4000.f, 12000.f), 16, 0.2f, Rng);
				if (PathIndex != INDEX_NONE)
				{
					AddBirdFlock(PathIndex, FMath::Max(10, FMath::RoundToInt(30.f * Density)), 35.f * ApexConst::KmhToCms, Rng);
				}
			}
		}
		// 6 dust devils wandering in small loops on the desert floor.
		for (int32 i = 0; i < 6; ++i)
		{
			const FVector C = RandomRoadside(15000.f, 70000.f);
			const float R = Rng.FRandRange(3000.f, 8000.f);
			const int32 PathIndex = AddLoopPath(C, R, R * Rng.FRandRange(0.5f, 1.f), Rng.FRandRange(0.f, 180.f), 0.f, 12, 0.25f, Rng);
			if (PathIndex != INDEX_NONE)
			{
				AddDustDevil(PathIndex, Rng.FRandRange(300.f, 500.f), Rng);
			}
		}
	}

	// Bounding radius of each mover around its root (lens clearance for staged shots).
	for (ApexLife::FMover& M : Movers)
	{
		float R = 0.f;
		for (int32 i = M.PartStart; i < M.PartStart + M.PartCount; ++i)
		{
			const ApexLife::FPart& Part = Parts[i];
			const UInstancedStaticMeshComponent* ISM = Batches[Part.Batch].ISM;
			const float MeshR = (ISM && ISM->GetStaticMesh()) ? (float)ISM->GetStaticMesh()->GetBounds().SphereRadius : 87.f;
			R = FMath::Max(R, (float)Part.Local.GetTranslation().Size() + MeshR * (float)Part.Local.GetScale3D().GetAbsMax() + (float)Part.Wander.Size());
		}
		M.Radius = R + M.BobAmp;
	}

	// Place every mover once so nothing sits at the origin before the first tick.
	TickMovers(0.0);
}

// =================================================================================================== drone show

void AApexWorldLife::BuildDroneShow()
{
	using namespace ApexLifeMovers;
	const AApexTrack* Track = TrackPtr.Get();
	if (!bHarbor || !bNight || !SphereMesh || !Track)
	{
		return;
	}
	const FApexTrackLayout* Layout = Track->GetLayout();
	FBox Box = WorldAnchors.SkyStageBox;
	if (!Box.IsValid)
	{
		// Nobody claimed a sky stage: hang it 220 m over the biggest stretch of water (the bay).
		FVector C = FVector(TrackBounds().GetCenter(), (Layout ? Layout->GroundZ : 0.f) + 22000.f);
		double BestArea = 0.0;
		if (Layout)
		{
			for (const FBox2D& W : Layout->WaterRects)
			{
				const double Area = W.GetArea();
				if (Area > BestArea)
				{
					BestArea = Area;
					C = FVector(W.GetCenter(), Layout->WaterZ + 22000.f);
				}
			}
		}
		if (BestArea <= 0.0 && WorldAnchors.LandmarkHeight > 0.f)
		{
			C = WorldAnchors.LandmarkLocation + FVector(0.f, 0.f, WorldAnchors.LandmarkHeight + 12000.f);
		}
		Box = FBox::BuildAABB(C, FVector(15000.f, 15000.f, 6500.f));
	}
	ShowCenter = Box.GetCenter();
	const FVector Ext = Box.GetExtent();

	// Face the track: viewers look from the track centre toward the stage, +U is their right.
	FVector2D ViewFwd = FVector2D(ShowCenter) - TrackBounds().GetCenter();
	if (!ViewFwd.Normalize())
	{
		ViewFwd = FVector2D(1.f, 0.f);
	}
	ShowF = FVector(ViewFwd.X, ViewFwd.Y, 0.f);
	ShowU = FVector(-ViewFwd.Y, ViewFwd.X, 0.f);
	ShowV = FVector::UpVector;
	const float HalfW = (float)FMath::Max(Ext.X, Ext.Y);
	const float HalfH = (float)Ext.Z;
	ShowScale = FMath::Clamp(FMath::Min(HalfW / 1.7f, HalfH * 0.95f), 3000.f, 30000.f);
	ShowDotScale = FMath::Clamp(ShowScale / 2500.f, 1.5f, 5.f);
	const int32 N = FMath::Clamp(FMath::RoundToInt(200.f * Density), 120, 300);

	const FLinearColor Cyan(0.f, 0.85f, 1.f);
	const FLinearColor Magenta(1.f, 0.1f, 0.75f);
	const FLinearColor Amber(1.f, 0.5f, 0.05f);
	const FLinearColor White(1.f, 1.f, 1.f);
	TArray<FVector2D> Pts;
	TArray<int32> StrokeOf;

	// 0: the game's own "NR" monogram (N = one polyline, R = stem, bowl, leg).
	{
		TArray<TArray<FVector2D>> Strokes;
		Strokes.Add({ FVector2D(-1.f, -1.f), FVector2D(-1.f, 1.f), FVector2D(-0.2f, -1.f), FVector2D(-0.2f, 1.f) });
		Strokes.Add({ FVector2D(0.2f, -1.f), FVector2D(0.2f, 1.f) });
		TArray<FVector2D> Bowl = { FVector2D(0.2f, 1.f) };
		AppendArc(Bowl, FVector2D(0.55f, 0.5f), 0.5f, 0.5f * UE_PI, -0.5f * UE_PI, 12);
		Bowl.Add(FVector2D(0.2f, 0.f));
		Strokes.Add(Bowl);
		Strokes.Add({ FVector2D(0.45f, 0.f), FVector2D(1.f, -1.f) });
		DistributeOnStrokes(Strokes, N, Pts, StrokeOf);
		for (int32 i = 0; i < Pts.Num(); ++i)
		{
			ShowFormations[0].Add(FVector(Pts[i].X, Pts[i].Y, 0.f) * ShowScale);
			ShowColors[0].Add(StrokeOf[i] == 0 ? Cyan : Magenta);
		}
	}
	// 1: ring.
	for (int32 i = 0; i < N; ++i)
	{
		const float A = UE_PI - 2.f * UE_PI * i / N;
		ShowFormations[1].Add(FVector(FMath::Cos(A), FMath::Sin(A), 0.f) * 0.95f * ShowScale);
		ShowColors[1].Add((i / 10) % 2 == 0 ? Cyan : White);
	}
	// 2: double helix along U.
	{
		const int32 M = FMath::Max(2, (N + 1) / 2);
		for (int32 i = 0; i < N; ++i)
		{
			const int32 Strand = i % 2;
			const int32 J = i / 2;
			const float U = -1.6f + 3.2f * J / (M - 1);
			const float A = 2.f * UE_PI * 2.5f * J / M + Strand * UE_PI;
			ShowFormations[2].Add(FVector(U, 0.42f * FMath::Sin(A), 0.42f * FMath::Cos(A)) * ShowScale);
			ShowColors[2].Add(Strand == 0 ? Magenta : Cyan);
		}
	}
	// 3: arrow (pointing to the viewers' right).
	{
		TArray<TArray<FVector2D>> Strokes;
		Strokes.Add({ FVector2D(-1.4f, 0.f), FVector2D(1.f, 0.f) });
		Strokes.Add({ FVector2D(0.55f, 0.75f), FVector2D(1.4f, 0.f), FVector2D(0.55f, -0.75f) });
		DistributeOnStrokes(Strokes, N, Pts, StrokeOf);
		for (int32 i = 0; i < Pts.Num(); ++i)
		{
			ShowFormations[3].Add(FVector(Pts[i].X, Pts[i].Y, 0.f) * ShowScale);
			ShowColors[3].Add(StrokeOf[i] == 0 ? Amber : White);
		}
	}
	for (const TArray<FVector>& F : ShowFormations)
	{
		if (F.Num() != N)
		{
			return;   // a degenerate formation; skip the show rather than index out of range
		}
	}

	ShowBatch = NewBatch(SphereMesh, Glow(FLinearColor::White, 50.f), NAME_None, true, 0.f, TEXT("LifeDroneShow"));
	if (ShowBatch == INDEX_NONE)
	{
		return;
	}
	Batches[ShowBatch].ISM->SetBoundsScale(1.5f);
	// The first cycle morphs from the arrow (formation 3) into the monogram: start on the arrow.
	for (int32 i = 0; i < N; ++i)
	{
		const FVector O = ShowFormations[3][i];
		AddInstance(ShowBatch, FTransform(FQuat::Identity, ShowCenter + ShowU * O.X + ShowV * O.Y + ShowF * O.Z, FVector(ShowDotScale)), ShowColors[3][i]);
	}
	ShowFormation = 3;
}

int32 AApexWorldLife::TickDroneShow(double Now)
{
	using namespace ApexLifeMovers;
	if (!Batches.IsValidIndex(ShowBatch))
	{
		return 0;
	}
	ApexLife::FBatch& B = Batches[ShowBatch];
	const int32 N = B.Xforms.Num();
	if (N == 0 || !B.ISM || B.ISM->GetInstanceCount() != N)
	{
		return 0;
	}
	const int32 Cycle = FMath::FloorToInt(float(Now / ShowCycle));
	const int32 K = ((Cycle % 4) + 4) % 4;
	const int32 Prev = (K + 3) % 4;
	const float Local = float(Now - double(Cycle) * ShowCycle);
	const float T = float(FMath::Fmod(Now, 3600.0));

	// Colours switch halfway through the morph.
	const int32 ColorFormation = Local < ShowMorph * 0.5f ? Prev : K;
	if (ColorFormation != ShowFormation && CVarApexWorldDroneShowColors.GetValueOnGameThread() != 0)
	{
		ShowFormation = ColorFormation;
		const TArray<FLinearColor>& Colors = ShowColors[ColorFormation];
		for (int32 i = 0; i < N; ++i)
		{
			B.ISM->SetCustomDataValue(i, ApexWorldCD::TintR, Colors[i].R, false);
			B.ISM->SetCustomDataValue(i, ApexWorldCD::TintG, Colors[i].G, false);
			B.ISM->SetCustomDataValue(i, ApexWorldCD::TintB, Colors[i].B, false);
		}
		if (!ApexLife::CheapBatches())
		{
			B.ISM->MarkRenderStateDirty();
		}
	}

	const float Scale = ShowScale;
	auto Pos = [this, T, Scale](int32 F, int32 i) -> FVector
	{
		FVector O = ShowFormations[F][i];
		switch (F)
		{
		case 0:   // monogram: a gentle twinkle
			O.Y += Scale * 0.008f * FMath::Sin(3.f * T + i * 0.7f);
			break;
		case 1:   // ring turns in its plane
		{
			const float A = 0.25f * T;
			const float C = FMath::Cos(A);
			const float S = FMath::Sin(A);
			O = FVector(O.X * C - O.Y * S, O.X * S + O.Y * C, O.Z);
			break;
		}
		case 2:   // helix spins about its axis
		{
			const float A = 0.8f * T;
			const float C = FMath::Cos(A);
			const float S = FMath::Sin(A);
			O = FVector(O.X, O.Y * C - O.Z * S, O.Y * S + O.Z * C);
			break;
		}
		default:  // arrow pulses toward the viewers' right
			O.X += Scale * 0.06f * FMath::Sin(1.3f * T);
			break;
		}
		return O;
	};

	const float A = Smooth01(Local / ShowMorph);
	for (int32 i = 0; i < N; ++i)
	{
		const FVector O = A >= 1.f ? Pos(K, i) : FMath::Lerp(Pos(Prev, i), Pos(K, i), A);
		B.Xforms[i].SetLocation(ShowCenter + ShowU * O.X + ShowV * O.Y + ShowF * O.Z);
	}
	B.bDirty = true;
	return N;
}

// =================================================================================================== movers tick

int32 AApexWorldLife::TickMovers(double Now)
{
	using namespace ApexLifeMovers;
	int32 Count = 0;
	const float T = float(FMath::Fmod(Now, 3600.0));
	for (ApexLife::FMover& M : Movers)
	{
		if (!FlightPaths.IsValidIndex(M.Path))
		{
			continue;
		}
		const ApexLife::FPath& Path = FlightPaths[M.Path];
		// Movers always wrap, also on open paths (a train teleports back to the start out of view).
		const float S = PositiveFmod(double(M.S0) + double(M.SpeedCms) * Now, Path.Length);
		FVector Dir;
		FVector P = Path.Sample(S, M.Seg, &Dir);
		if (M.BobAmp > 0.f)
		{
			P.Z += M.BobAmp * FMath::Sin(2.f * UE_PI * M.BobHz * T + M.Phase);
		}
		const FQuat Q = M.bPitch ? FRotationMatrix::MakeFromXZ(Dir, FVector::UpVector).ToQuat() : FRotator(0.f, Dir.Rotation().Yaw, 0.f).Quaternion();
		const FTransform RootX(Q, P);
		// A wrap on an open path (the metro train) or a lens-clearance hide / show is a jump, not motion: push the
		// batches without motion vectors this tick (same reason as the side-traffic lanes, see UpdateLane).
		const bool bHide = bLensClear && BlocksLens(P, M.Radius);
		const bool bJump = (!Path.bLoop && M.LastS >= 0.f && S < M.LastS) || bHide != M.bLensHidden;
		if (M.bLensHidden && !bHide)
		{
			++NumLensRestored;
			NumLensRestoredTeleport += CVarApexWorldTrafficTeleport.GetValueOnGameThread() != 0 ? 1 : 0;
		}
		M.LastS = S;
		M.bLensHidden = bHide;
		if (bJump && CVarApexWorldTrafficTeleport.GetValueOnGameThread() != 0)
		{
			for (int32 i = M.PartStart; i < M.PartStart + M.PartCount; ++i)
			{
				Batches[Parts[i].Batch].bTeleport = true;
			}
		}
		if (bHide)
		{
			// Keep the lens clear for a staged shot (beauty director).
			const FTransform Hidden = Collapsed(P);
			for (int32 i = M.PartStart; i < M.PartStart + M.PartCount; ++i)
			{
				Batches[Parts[i].Batch].Xforms[Parts[i].Inst] = Hidden;
				Batches[Parts[i].Batch].bDirty = true;
			}
			Count += M.PartCount;
			++NumLensHidden;
			continue;
		}
		for (int32 i = M.PartStart; i < M.PartStart + M.PartCount; ++i)
		{
			const ApexLife::FPart& Part = Parts[i];
			ApexLife::FBatch& B = Batches[Part.Batch];
			FTransform X = Part.Local;
			if (Part.FlapHz > 0.f)
			{
				FVector Sc = X.GetScale3D();
				Sc.Y *= 0.25f + 0.75f * FMath::Abs(FMath::Sin(2.f * UE_PI * Part.FlapHz * T + Part.BlinkPhase));
				X.SetScale3D(Sc);
				const float Ph = Part.BlinkPhase;
				X.AddToTranslation(FVector(Part.Wander.X * FMath::Sin(0.31f * T + Ph), Part.Wander.Y * FMath::Cos(0.23f * T + 1.3f * Ph), Part.Wander.Z * FMath::Sin(0.47f * T + 0.7f * Ph)));
			}
			if (Part.SpinDegPerSec != 0.f)
			{
				const float Deg = FMath::Fmod(Part.SpinDegPerSec * T, 360.f);
				X = X * FTransform(FQuat(FVector::UpVector, FMath::DegreesToRadians(Deg)));
			}
			FTransform W = X * RootX;
			if (Part.BlinkHz > 0.f && Frac(T * Part.BlinkHz + Part.BlinkPhase) > 0.12f)
			{
				W = Collapsed(W.GetLocation());   // strobe off (never a zero scale: see Collapsed)
			}
			B.Xforms[Part.Inst] = W;
			B.bDirty = true;
			++Count;
		}
	}
	return Count;
}

// =================================================================================================== helicopter + searchlights

void AApexWorldLife::BuildHeli()
{
	if (bHarbor || !SphereMesh || !CubeMesh)
	{
		return;
	}
	auto NewPivot = [this](USceneComponent* Parent, const FTransform& Relative, const TCHAR* Name, bool bAbsolute) -> USceneComponent*
	{
		USceneComponent* S = NewObject<USceneComponent>(this, MakeUniqueObjectName(this, USceneComponent::StaticClass(), FName(Name)));
		S->SetMobility(EComponentMobility::Movable);
		if (bAbsolute)
		{
			S->SetUsingAbsoluteLocation(true);
			S->SetUsingAbsoluteRotation(true);
		}
		S->SetupAttachment(Parent);
		S->SetRelativeTransform(Relative);
		S->RegisterComponent();
		AddInstanceComponent(S);
		Generated.Add(S);
		return S;
	};

	// A news helicopter that trails the player at about 60 m with a spotlight cone (canyon).
	HeliRoot = NewPivot(Root, FTransform::Identity, TEXT("LifeHeli"), true);
	UMaterialInterface* BodyMat = Paint(FLinearColor(0.06f, 0.09f, 0.2f), 0.5f, 0.35f);
	UMaterialInterface* DarkMat = Paint(FLinearColor(0.02f, 0.02f, 0.025f), 0.3f, 0.5f);
	NewMeshComponent(HeliRoot, SphereMesh, BodyMat, FTransform(FQuat::Identity, FVector::ZeroVector, FVector(3.8f, 1.8f, 1.7f)), TEXT("LifeHeliBody"));
	NewMeshComponent(HeliRoot, CubeMesh, BodyMat, FTransform(FQuat::Identity, FVector(-420.f, 0.f, 40.f), FVector(4.5f, 0.35f, 0.35f)), TEXT("LifeHeliBoom"));
	NewMeshComponent(HeliRoot, CubeMesh, BodyMat, FTransform(FQuat::Identity, FVector(-640.f, 0.f, 130.f), FVector(0.8f, 0.1f, 1.4f)), TEXT("LifeHeliFin"));
	for (int32 Side = -1; Side <= 1; Side += 2)
	{
		NewMeshComponent(HeliRoot, CubeMesh, DarkMat, FTransform(FQuat::Identity, FVector(0.f, Side * 90.f, -110.f), FVector(2.8f, 0.1f, 0.08f)), TEXT("LifeHeliSkid"));
	}
	USceneComponent* RotorPivot = NewPivot(HeliRoot, FTransform(FVector(0.f, 0.f, 115.f)), TEXT("LifeHeliRotor"), false);
	for (int32 b = 0; b < 2; ++b)
	{
		NewMeshComponent(RotorPivot, CubeMesh, DarkMat, FTransform(FRotator(0.f, b * 90.f, 0.f), FVector::ZeroVector, FVector(11.f, 0.28f, 0.04f)), TEXT("LifeHeliBlade"));
	}
	FApexRotator Rotor;
	Rotor.Component = RotorPivot;
	Rotor.RateDegPerSec = FRotator(0.f, 1080.f, 0.f);
	WorldAnchors.Rotators.Add(Rotor);

	// Night only: in daylight the searchlight cone is a milky veil that follows the player's car and hides its shadow.
	if (UMaterialInterface* BeamMat = bNight ? SoftBeamMaterial(FLinearColor(1.f, 0.95f, 0.85f), 0.1f, 2.5f) : nullptr)
	{
		// Pivot X aims at the player each tick; the cone (tip +Z, 100 cm, centred) lies along +X from the pivot.
		HeliBeamPivot = NewPivot(HeliRoot, FTransform(FVector(150.f, 0.f, -100.f)), TEXT("LifeHeliBeam"), false);
		HeliBeamPivot->SetUsingAbsoluteRotation(true);
		const float L = 9000.f;
		const float R = 600.f;
		NewMeshComponent(HeliBeamPivot, ConeMesh, BeamMat, FTransform(FRotator(90.f, 0.f, 0.f), FVector(L * 0.5f, 0.f, 0.f), FVector(R / 50.f, R / 50.f, L / 100.f)), TEXT("LifeHeliCone"));
	}
	HeliRoot->SetVisibility(false, true);
	bHeliPlaced = false;
	++NumFlights;
}

void AApexWorldLife::TickHeli(float Dt)
{
	if (!HeliRoot)
	{
		return;
	}
	const APawn* Pawn = UGameplayStatics::GetPlayerPawn(this, 0);
	if (!Pawn)
	{
		return;
	}
	const FVector P = Pawn->GetActorLocation();
	const FVector Fwd = Pawn->GetActorForwardVector().GetSafeNormal2D(UE_KINDA_SMALL_NUMBER, FVector::ForwardVector);
	const FVector Right(-Fwd.Y, Fwd.X, 0.f);
	const FVector Desired = P - Fwd * 3500.f + Right * 1800.f + FVector(0.f, 0.f, 6000.f);
	FVector Loc = HeliRoot->GetComponentLocation();
	if (!bHeliPlaced || FVector::DistSquared(Loc, Desired) > FMath::Square(40000.f))
	{
		// First frame or after a respawn: snap.
		Loc = Desired;
		HeliVel = Pawn->GetVelocity();
		if (!bHeliPlaced)
		{
			HeliRoot->SetVisibility(true, true);
			bHeliPlaced = true;
		}
	}
	else
	{
		// Critically damped follow with the player's velocity fed forward: keeps up at speed, lags in corners.
		const float W = 1.6f;
		HeliVel += ((Desired - Loc) * (W * W) + (Pawn->GetVelocity() - HeliVel) * (2.f * W)) * Dt;
		Loc += HeliVel * Dt;
	}
	const FVector Look = (P - Loc).GetSafeNormal2D(UE_KINDA_SMALL_NUMBER, Fwd);
	const float Pitch = -FMath::Min(15.f, (float)HeliVel.Size2D() / 3000.f * 15.f);
	HeliRoot->SetWorldLocationAndRotation(Loc, FRotator(Pitch, Look.Rotation().Yaw, 0.f));
	if (HeliBeamPivot)
	{
		HeliBeamPivot->SetWorldRotation((P - HeliBeamPivot->GetComponentLocation()).Rotation());
	}
}

void AApexWorldLife::BuildSearchlights()
{
	if (!bHarbor || !bNight || WorldAnchors.LandmarkHeight <= 0.f || !ConeMesh)
	{
		return;
	}
	UMaterialInterface* Mat = SoftBeamMaterial(FLinearColor(0.7f, 0.85f, 1.f), 0.05f, 4.f);
	if (!Mat)
	{
		Mat = LoadWorldMaterial(TEXT("MI_W_Holo"));
		if (Mat)
		{
			Materials.Add(Mat);
		}
	}
	if (!Mat)
	{
		return;
	}
	USceneComponent* Pivot = NewObject<USceneComponent>(this, MakeUniqueObjectName(this, USceneComponent::StaticClass(), FName(TEXT("LifeSearchlights"))));
	Pivot->SetMobility(EComponentMobility::Movable);
	Pivot->SetUsingAbsoluteLocation(true);
	Pivot->SetUsingAbsoluteRotation(true);
	Pivot->SetupAttachment(Root);
	Pivot->SetWorldLocation(WorldAnchors.LandmarkLocation + FVector(0.f, 0.f, WorldAnchors.LandmarkHeight * 0.9f));
	Pivot->RegisterComponent();
	AddInstanceComponent(Pivot);
	Generated.Add(Pivot);

	const float L = 90000.f;
	const float R = 2500.f;
	for (int32 k = 0; k < 4; ++k)
	{
		USceneComponent* Arm = NewObject<USceneComponent>(this, MakeUniqueObjectName(this, USceneComponent::StaticClass(), FName(TEXT("LifeSearchArm"))));
		Arm->SetMobility(EComponentMobility::Movable);
		Arm->SetupAttachment(Pivot);
		Arm->SetRelativeRotation(FRotator(50.f + 10.f * (k % 2), k * 90.f + 20.f, 0.f));
		Arm->RegisterComponent();
		AddInstanceComponent(Arm);
		Generated.Add(Arm);
		NewMeshComponent(Arm, ConeMesh, Mat, FTransform(FRotator(90.f, 0.f, 0.f), FVector(L * 0.5f, 0.f, 0.f), FVector(R / 50.f, R / 50.f, L / 100.f)), TEXT("LifeSearchBeam"));
		++NumSearchlights;
	}
	FApexRotator Sweep;
	Sweep.Component = Pivot;
	Sweep.RateDegPerSec = FRotator(0.f, 7.f, 0.f);
	WorldAnchors.Rotators.Add(Sweep);
}
