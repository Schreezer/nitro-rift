// NEON APEX — set pieces: dispatch, layout checks and the shared placement toolbox (world pass, Agent C).
//
// Coordinates: X east, Y south, Z up (cm). Road frames come from AApexTrack::GetRoadTransform. Everything here runs
// once per scenery build, before the city generator, so the occupancy grid only holds set-piece claims.
#include "ApexSetPieces.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexAssetRegistry.h"
#include "ApexCatalog.h"
#include "ApexTypes.h"
#include "ApexTrackPieces.h"
#include "ApexStartLights.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Math/RotationMatrix.h"
#include "HAL/PlatformTime.h"
#include "UObject/Package.h"

namespace ApexSetPiecesCore
{
	inline FVector To3(const FVector2D& V, float Z = 0.f) { return FVector(V.X, V.Y, Z); }

	/** A Z axis that is safe to pass to MakeFromXZ together with X. */
	inline FVector SafeZ(const FVector& X, const FVector& Z)
	{
		const FVector Xn = X.GetSafeNormal();
		const FVector Zn = Z.GetSafeNormal();
		if (Zn.IsNearlyZero() || FMath::Abs(FVector::DotProduct(Xn, Zn)) > 0.98f)
		{
			return FMath::Abs(Xn.Z) < 0.9f ? FVector::UpVector : FVector::RightVector;
		}
		return Zn;
	}

	/** Loop-aware |A - B| on a closed road of length Lap (plain difference when Lap <= 0). */
	inline float LoopGap(float A, float B, float Lap)
	{
		float G = FMath::Abs(A - B);
		if (Lap > 1.f)
		{
			G = FMath::Fmod(G, Lap);
			G = FMath::Min(G, Lap - G);
		}
		return G;
	}

	constexpr float EnvelopeSampleStep = 800.f;   // cm between flight-envelope probe points on a collider
}

// =================================================================================================== dispatch

void FApexSetPieces::Build(FApexWorldContext& Ctx)
{
	BuiltMask = 0;
	bRollLandmarks = false;
	FApexSetPieceBuilder B(Ctx);
	if (!B.IsValid())
	{
		UE_LOG(LogApex, Warning, TEXT("ApexSetPieces: incomplete world context (track, query, sink, kit or anchors missing); no set pieces."));
		return;
	}
	const double StartTime = FPlatformTime::Seconds();
	const FName Id = B.Layout->Id;
	if (Id == FName(TEXT("neon_harbor")))
	{
		BuildHarbor(B);
	}
	else if (Id == FName(TEXT("solar_canyon")))
	{
		BuildCanyon(B);
	}
	else
	{
		UE_LOG(LogApex, Log, TEXT("ApexSetPieces: no set pieces authored for '%s'."), *Id.ToString());
		return;
	}
	int32 NumBuilt = 0;
	for (uint32 Bits = BuiltMask; Bits != 0; Bits &= Bits - 1)
	{
		++NumBuilt;
	}
	UE_LOG(LogApex, Log, TEXT("ApexSetPieces: '%s' pieces %d, instances %d (imported %d, colliding %d), lights %d, crowds %d, holo cards %d, claim conflicts %d in %.1f ms"),
		*Id.ToString(), NumBuilt, B.NumInstances, B.NumImported, B.NumColliders, B.NumLights, B.NumCrowds, B.NumHoloCards,
		B.NumClaimFails, (FPlatformTime::Seconds() - StartTime) * 1000.0);
}

bool FApexSetPieces::Built(EApexSetPiece Id) const
{
	return Id < EApexSetPiece::Num && (BuiltMask & (1u << (uint32)Id)) != 0;
}

bool FApexSetPieces::HandlesBarrelRollLandmarks() const
{
	return bRollLandmarks;
}

bool FApexSetPieces::OwnsJumpRamp(const AApexTrack& Track, const FApexTrackFeature& F)
{
	const FApexTrackLayout* L = Track.GetLayout();
	if (!L || F.Road != 0 || F.Type != EApexTrackFeatureType::BigJump || Track.GetNumRoads() == 0)
	{
		return false;
	}
	if (L->Id == FName(TEXT("neon_harbor")))
	{
		// RooftopLeap (ApexSetPiecesHarbor.cpp): same anchor (point 9, BigJump, 6 m tolerance) and the same meshes.
		UApexAssetRegistry* Registry = UApexAssetRegistry::Get(&Track);
		if (!Registry || !Registry->GetMesh(FName(TEXT("SM_SP_Rooftop_Takeoff"))) || !Registry->GetMesh(FName(TEXT("SM_SP_Rooftop_Landing"))))
		{
			return false;
		}
		const int32 P = ResolvePoint(*L, 9, EApexTrackFlag::BigJump);
		const TArray<float>& CD = Track.GetRoad(0).ControlDistances;
		return P != INDEX_NONE && CD.IsValidIndex(P) && FMath::Abs(CD[P] - F.Distance) <= 600.f;
	}
	return false;
}

int32 FApexSetPieces::ResolvePoint(const FApexTrackLayout& L, int32 Expected, uint8 Flag)
{
	const int32 N = L.Points.Num();
	if (N == 0)
	{
		return INDEX_NONE;
	}
	if (Flag == 0)
	{
		return L.Points.IsValidIndex(Expected) ? Expected : INDEX_NONE;
	}
	if (L.Points.IsValidIndex(Expected) && (L.Points[Expected].Flags & Flag) != 0)
	{
		return Expected;
	}
	int32 Best = INDEX_NONE;
	int32 BestGap = MAX_int32;
	for (int32 i = 0; i < N; ++i)
	{
		if ((L.Points[i].Flags & Flag) == 0)
		{
			continue;
		}
		const int32 Raw = FMath::Abs(i - Expected);
		const int32 Gap = FMath::Min(Raw, N - FMath::Min(Raw, N));
		if (Gap < BestGap)
		{
			BestGap = Gap;
			Best = i;
		}
	}
	if (Best != INDEX_NONE)
	{
		UE_LOG(LogApex, Warning, TEXT("ApexSetPieces: '%s' point %d does not carry flag 0x%02x; using point %d instead."),
			*L.Id.ToString(), Expected, (int32)Flag, Best);
	}
	else
	{
		UE_LOG(LogApex, Warning, TEXT("ApexSetPieces: '%s' has no point with flag 0x%02x; the set piece anchored at point %d is skipped."),
			*L.Id.ToString(), (int32)Flag, Expected);
	}
	return Best;
}

int32 FApexSetPieces::ResolveShortcutPoint(const FApexTrackLayout& L, int32 ShortcutIndex, int32 Expected, uint8 Flag)
{
	if (!L.Shortcuts.IsValidIndex(ShortcutIndex))
	{
		UE_LOG(LogApex, Warning, TEXT("ApexSetPieces: '%s' has no shortcut %d; its set piece is skipped."), *L.Id.ToString(), ShortcutIndex);
		return INDEX_NONE;
	}
	const TArray<FApexTrackPoint>& Pts = L.Shortcuts[ShortcutIndex].Points;
	if (Flag == 0)
	{
		return Pts.IsValidIndex(Expected) ? Expected : INDEX_NONE;
	}
	if (Pts.IsValidIndex(Expected) && (Pts[Expected].Flags & Flag) != 0)
	{
		return Expected;
	}
	int32 Best = INDEX_NONE;
	for (int32 j = 0; j < Pts.Num(); ++j)
	{
		if ((Pts[j].Flags & Flag) != 0 && (Best == INDEX_NONE || FMath::Abs(j - Expected) < FMath::Abs(Best - Expected)))
		{
			Best = j;
		}
	}
	const FString What = Best != INDEX_NONE ? FString::Printf(TEXT("using SC%d"), Best) : FString(TEXT("skipped"));
	UE_LOG(LogApex, Warning, TEXT("ApexSetPieces: '%s' shortcut %d point SC%d does not carry flag 0x%02x; %s."), *L.Id.ToString(), ShortcutIndex,
		Expected, (int32)Flag, *What);
	return Best;
}

int32 FApexSetPieces::ResolveNear(const FApexTrackLayout& L, int32 Expected, const FVector2D& ExpectedXY, float Tolerance)
{
	auto Dist = [&L, &ExpectedXY](int32 i)
	{
		return (float)FVector2D::Distance(FVector2D(L.Points[i].Location.X, L.Points[i].Location.Y), ExpectedXY);
	};
	if (L.Points.IsValidIndex(Expected) && Dist(Expected) <= Tolerance)
	{
		return Expected;
	}
	int32 Best = INDEX_NONE;
	float BestD = Tolerance * 3.f;
	for (int32 i = 0; i < L.Points.Num(); ++i)
	{
		const float Di = Dist(i);
		if (Di < BestD)
		{
			BestD = Di;
			Best = i;
		}
	}
	const FString What = Best != INDEX_NONE ? FString::Printf(TEXT("using point %d"), Best) : FString(TEXT("set piece skipped"));
	UE_LOG(LogApex, Warning, TEXT("ApexSetPieces: '%s' point %d is not near (%.0f, %.0f) m; %s."), *L.Id.ToString(), Expected,
		ExpectedXY.X / 100.0, ExpectedXY.Y / 100.0, *What);
	return Best;
}

// =================================================================================================== builder: track

FApexSetPieceBuilder::FApexSetPieceBuilder(FApexWorldContext& InCtx)
	: Ctx(InCtx)
	, Track(InCtx.Track)
	, Layout(InCtx.Layout)
	, Registry(InCtx.Registry)
	, Query(InCtx.Query)
	, Sink(InCtx.Sink)
	, Kit(InCtx.Kit)
	, Anchors(InCtx.Anchors)
	, Rng(InCtx.MakeRng(0x5E7C0DEu))
{
	if (!Layout && Track)
	{
		Layout = Track->GetLayout();
	}
	if (Track)
	{
		Wall = Track->GetWallThickness();
		CubeMesh = Track->GetCubeMesh();
	}
	Density = FMath::Clamp(InCtx.Density, 0.25f, 2.f);
}

bool FApexSetPieceBuilder::IsValid() const
{
	return Track && Track->IsBuilt() && Track->GetNumRoads() > 0 && Layout && Query && Sink && Kit && Anchors;
}

float FApexSetPieceBuilder::LapLength() const
{
	return Track ? Track->GetLapLength() : 0.f;
}

float FApexSetPieceBuilder::MainD(int32 Point) const
{
	const FApexTrackRoad& R = Track->GetRoad(0);
	return R.ControlDistances.IsValidIndex(Point) ? R.ControlDistances[Point] : -1.f;
}

int32 FApexSetPieceBuilder::ShortcutRoad(int32 ShortcutIndex) const
{
	for (int32 r = 1; r < Track->GetNumRoads(); ++r)
	{
		if (Track->GetRoad(r).ShortcutIndex == ShortcutIndex)
		{
			return r;
		}
	}
	return INDEX_NONE;
}

float FApexSetPieceBuilder::ShortcutD(int32 ShortcutIndex, int32 Interior) const
{
	const int32 R = ShortcutRoad(ShortcutIndex);
	if (R == INDEX_NONE)
	{
		return -1.f;
	}
	// Interior point j is spline point j + 2: the track adds two parallel anchors first.
	const TArray<float>& CD = Track->GetRoad(R).ControlDistances;
	return CD.IsValidIndex(Interior + 2) ? CD[Interior + 2] : -1.f;
}

FApexSetPieceBuilder::FFrame FApexSetPieceBuilder::MakeFrame(int32 Road, float D) const
{
	FFrame F;
	F.Road = Road;
	F.D = D;
	if (!Track || Road < 0 || Road >= Track->GetNumRoads())
	{
		return F;
	}
	const FTransform X = Track->GetRoadTransform(Road, D);
	const FQuat Q = X.GetRotation();
	F.Loc = X.GetLocation();
	F.Fwd = Q.GetForwardVector();
	F.Right = Q.GetRightVector();
	F.Up = Q.GetUpVector();
	F.Fwd2D = FVector2D(F.Fwd.X, F.Fwd.Y).GetSafeNormal();
	if (F.Fwd2D.IsNearlyZero())
	{
		F.Fwd2D = FVector2D(1.f, 0.f);
	}
	F.Right2D = FVector2D(-F.Fwd2D.Y, F.Fwd2D.X);
	const FApexTrackRoad& R = Track->GetRoad(Road);
	if (R.Samples.Num() > 0)
	{
		float Dw = D;
		if (R.bClosed && R.Length > 1.f)
		{
			Dw = FMath::Fmod(D, R.Length);
			if (Dw < 0.f)
			{
				Dw += R.Length;
			}
		}
		const int32 I = FMath::Clamp(FMath::RoundToInt(Dw / FMath::Max(R.Spacing, 1.f)), 0, R.Samples.Num() - 1);
		F.HalfWidth = R.Samples[I].HalfWidth;
	}
	return F;
}

FApexSetPieceBuilder::FFrame FApexSetPieceBuilder::Frame(int32 Road, float D) const
{
	return MakeFrame(Road, D);
}

const FApexTrackFeature* FApexSetPieceBuilder::FindFeature(uint8 Type, int32 Road, float D, float Tolerance) const
{
	const float Lap = Road == 0 ? LapLength() : 0.f;
	const FApexTrackFeature* Best = nullptr;
	float BestGap = Tolerance;
	for (const FApexTrackFeature& F : Track->GetFeatures())
	{
		if ((uint8)F.Type != Type || F.Road != Road)
		{
			continue;
		}
		const float G = ApexSetPiecesCore::LoopGap(F.Distance, D, Lap);
		if (G <= BestGap)
		{
			BestGap = G;
			Best = &F;
		}
	}
	return Best;
}

float FApexSetPieceBuilder::Ground(const FVector2D& P) const
{
	return Query ? Query->GroundHeight(P) : (Layout ? Layout->GroundZ : 0.f);
}

FVector FApexSetPieceBuilder::Roadside(const FFrame& F, float Side, float Beyond) const
{
	const FVector2D P = F.At2D(Side * (F.HalfWidth + Wall + Beyond));
	const float G = Ground(P);
	if ((float)F.Loc.Z - G > 300.f)
	{
		// Elevated road: stand on the wall top instead of floating over the ground far below.
		return F.At(Side * (F.HalfWidth + Wall * 0.5f), 110.f);
	}
	return FVector(P.X, P.Y, G);
}

int32 FApexSetPieceBuilder::Scaled(int32 N, int32 Min) const
{
	return FMath::Max(Min, FMath::RoundToInt((float)N * Density));
}

// =================================================================================================== builder: safety

bool FApexSetPieceBuilder::Claim(const FVector2D& C, float Radius)
{
	if (Query && Query->TryOccupy(C, Radius))
	{
		return true;
	}
	++NumClaimFails;
	return false;
}

bool FApexSetPieceBuilder::Clear(const FVector2D& C, const FVector2D& AxisX, float HalfX, float HalfY, float Margin) const
{
	return Query && Query->FootprintClear(C, AxisX, HalfX, HalfY, Margin);
}

bool FApexSetPieceBuilder::BoxInEnvelope(const FVector& C, const FVector& AxisX, const FVector& AxisZ, const FVector& Size) const
{
	using namespace ApexSetPiecesCore;
	if (!Query)
	{
		return false;
	}
	const FMatrix M = FRotationMatrix::MakeFromXZ(AxisX, SafeZ(AxisX, AxisZ));
	const FVector Ax[3] = { M.GetUnitAxis(EAxis::X), M.GetUnitAxis(EAxis::Y), M.GetUnitAxis(EAxis::Z) };
	int32 N[3];
	for (int32 k = 0; k < 3; ++k)
	{
		N[k] = FMath::Clamp(FMath::CeilToInt((float)Size[k] / EnvelopeSampleStep) + 1, 2, 9);
	}
	for (int32 i = 0; i < N[0]; ++i)
	{
		for (int32 j = 0; j < N[1]; ++j)
		{
			for (int32 k = 0; k < N[2]; ++k)
			{
				const FVector P = C + Ax[0] * (Size.X * ((float)i / (N[0] - 1) - 0.5f)) + Ax[1] * (Size.Y * ((float)j / (N[1] - 1) - 0.5f))
					+ Ax[2] * (Size.Z * ((float)k / (N[2] - 1) - 0.5f));
				if (Query->InFlightEnvelope(P, 0.f))
				{
					return true;
				}
			}
		}
	}
	return false;
}

bool FApexSetPieceBuilder::MeshInEnvelope(const UStaticMesh* Mesh, const FTransform& X) const
{
	using namespace ApexSetPiecesCore;
	if (!Mesh || !Query)
	{
		return false;
	}
	const FBox LB = Mesh->GetBoundingBox();
	const FVector Ext = LB.GetSize() * X.GetScale3D().GetAbs();
	int32 N[3];
	for (int32 k = 0; k < 3; ++k)
	{
		N[k] = FMath::Clamp(FMath::CeilToInt((float)Ext[k] / EnvelopeSampleStep) + 1, 2, 9);
	}
	for (int32 i = 0; i < N[0]; ++i)
	{
		for (int32 j = 0; j < N[1]; ++j)
		{
			for (int32 k = 0; k < N[2]; ++k)
			{
				const FVector Local(FMath::Lerp(LB.Min.X, LB.Max.X, (double)i / (N[0] - 1)), FMath::Lerp(LB.Min.Y, LB.Max.Y, (double)j / (N[1] - 1)),
					FMath::Lerp(LB.Min.Z, LB.Max.Z, (double)k / (N[2] - 1)));
				if (Query->InFlightEnvelope(X.TransformPosition(Local), 0.f))
				{
					return true;
				}
			}
		}
	}
	return false;
}

// =================================================================================================== builder: imported meshes

UStaticMesh* FApexSetPieceBuilder::PieceMesh(EApexPiece P, int32 Variant) const
{
	return Registry ? Registry->GetPiece(P, Variant) : nullptr;
}

bool FApexSetPieceBuilder::HasNamed(FName Asset) const
{
	return Registry && Registry->GetMesh(Asset) != nullptr;
}

void FApexSetPieceBuilder::AddMeshInstance(UStaticMesh* Mesh, FName Group, const FTransform& X, const FApexSetPieceOpts& Opts, bool bForceNoCollision)
{
	FApexDrawKey K;
	K.Mesh = Mesh;
	K.Material0 = nullptr;   // imported: slot MIs from the registry
	K.Group = Group;
	K.Layer = EApexWorldLayer::SetPiece;
	// Drivable pieces (ramps, decks laid on the road) keep their hulls inside a flight envelope: they ARE the jump.
	K.bCollision = Opts.bCollision && !bForceNoCollision && (Opts.bDrivable || !MeshInEnvelope(Mesh, X));
	K.bShadow = Opts.bShadow;
	K.CullDistance = Opts.CullDistance;
	K.bLumen = Opts.bLumen;
	FApexInstanceDesc I;
	I.Xform = X;
	I.CD[ApexWorldCD::TintR] = Opts.Tint.R;
	I.CD[ApexWorldCD::TintG] = Opts.Tint.G;
	I.CD[ApexWorldCD::TintB] = Opts.Tint.B;
	I.CD[ApexWorldCD::Intensity] = Opts.Intensity;
	I.CD[ApexWorldCD::Variant] = Opts.Variant;
	I.CD[ApexWorldCD::Phase] = Opts.Phase;
	Sink->Add(K, I);
	++NumInstances;
	++NumImported;
	if (K.bCollision)
	{
		++NumColliders;
	}
}

bool FApexSetPieceBuilder::Piece(EApexPiece P, const FTransform& X, const FApexSetPieceOpts& Opts, int32 Variant)
{
	UStaticMesh* Mesh = PieceMesh(P, Variant);
	if (!Mesh || !Sink)
	{
		return false;
	}
	// Holograms are drive-through: never collide, never shadow, never feed Lumen (translucent additive).
	const bool bHolo = P == EApexPiece::CheckpointHoloRing || P == EApexPiece::SpireRing1 || P == EApexPiece::SpireRing2
		|| P == EApexPiece::SP_NeonArchHolo || P == EApexPiece::CrowdCard || P == EApexPiece::GrandstandCrowd;
	if (bHolo)
	{
		FApexSetPieceOpts H = Opts;
		H.bShadow = false;
		H.bLumen = false;
		AddMeshInstance(Mesh, Registry->GetPieceGroup(P, Variant), X, H, true);
	}
	else
	{
		AddMeshInstance(Mesh, Registry->GetPieceGroup(P, Variant), X, Opts, false);
	}
	return true;
}

UStaticMesh* FApexSetPieceBuilder::NamedMesh(FName Asset) const
{
	return Registry ? Registry->GetMesh(Asset) : nullptr;
}

FName FApexSetPieceBuilder::NamedGroup(FName Asset) const
{
	const FApexAssetEntry* E = Registry ? Registry->Find(Asset) : nullptr;
	return E ? E->Group : NAME_None;
}

UWorld* FApexSetPieceBuilder::World() const
{
	return Track ? Track->GetWorld() : nullptr;
}

FTransform FApexSetPieceBuilder::DeckOnRoad(int32 Road, float D0, float D1, float Lateral, float HalfWidth, float Clearance, float* OutLift) const
{
	const FVector P0 = Track->GetRoadTransform(Road, D0, Lateral).GetLocation();
	const FVector P1 = Track->GetRoadTransform(Road, D1, Lateral).GetLocation();
	FVector X = P1 - P0;
	const FVector2D X2(X.X, X.Y);
	const float Horiz = (float)X2.Size();
	if (Horiz < 1.f)
	{
		return FTransform(P0);
	}
	const FVector2D Xn = X2 / Horiz;
	const float Slope = (float)(X.Z / Horiz);
	X = X.GetSafeNormal();
	const FQuat Q = FRotationMatrix::MakeFromXZ(X, FVector::UpVector).ToQuat();

	// Highest ribbon point above the chord plane (no roll: the plane height only depends on the distance along X).
	const float HalfRoad = MakeFrame(Road, D0).HalfWidth;
	const float Lats[4] = { Lateral - HalfWidth, Lateral, Lateral + HalfWidth, 0.f };
	float MaxAbove = -1.e9f;
	float AboveAt0 = 0.f;
	const int32 Steps = FMath::Clamp(FMath::CeilToInt((D1 - D0) / 200.f), 1, 400);
	for (int32 i = 0; i <= Steps; ++i)
	{
		const float D = FMath::Lerp(D0, D1, (float)i / Steps);
		for (int32 k = 0; k < 4; ++k)
		{
			if (k == 3 && FMath::Abs(Lateral) > HalfWidth)
			{
				continue;   // the crown peak is outside the piece
			}
			const float Lat = FMath::Clamp(Lats[k], -HalfRoad, HalfRoad);
			const FVector S = Track->GetRoadTransform(Road, D, Lat).GetLocation();
			const float Along = (float)FVector2D::DotProduct(FVector2D(S.X - P0.X, S.Y - P0.Y), Xn);
			const float Above = (float)S.Z - ((float)P0.Z + Slope * Along);
			MaxAbove = FMath::Max(MaxAbove, Above);
			if (i == 0)
			{
				AboveAt0 = FMath::Max(AboveAt0, Above);
			}
		}
	}
	const float Lift = FMath::Max(MaxAbove, 0.f) + Clearance;
	if (OutLift)
	{
		*OutLift = Lift - AboveAt0;
	}
	return FTransform(Q, P0 + FVector(0.f, 0.f, Lift));
}

AApexBoostPad* FApexSetPieceBuilder::SpeedPad(const FTransform& X, float Width, float Length, float MinKmh, const FLinearColor& Color)
{
	UWorld* W = World();
	if (!W)
	{
		return nullptr;
	}
	FActorSpawnParameters P;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	// The pad's trigger box is centred 1.6 m above the road (its visuals are offset back down).
	const FTransform At(X.GetRotation(), X.GetLocation() + X.GetRotation().GetUpVector() * 160.f);
	AApexBoostPad* Pad = W->SpawnActor<AApexBoostPad>(AApexBoostPad::StaticClass(), At, P);
	if (Pad)
	{
		Pad->MinExitSpeedKmh = MinKmh;
		Pad->Configure(Width, Length, Color, FLinearColor(0.02f, 0.02f, 0.03f), Ctx.bNight ? 8.f : 14.f);
	}
	return Pad;
}

void FApexSetPieceBuilder::Probe(const FString& Label, const FTransform& X, const FVector& HalfExtent)
{
	UWorld* W = World();
	if (!W)
	{
		return;
	}
	FActorSpawnParameters P;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	if (AApexSetPieceProbe* Pr = W->SpawnActor<AApexSetPieceProbe>(AApexSetPieceProbe::StaticClass(), X, P))
	{
		Pr->Configure(Label, HalfExtent);
	}
}

void FApexSetPieceBuilder::Governor(const FString& Label, const FTransform& X, const FVector& HalfExtent, float MaxPitchDeg, float MaxSpeedKmh)
{
	UWorld* W = World();
	if (!W)
	{
		return;
	}
	FActorSpawnParameters P;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	if (AApexLaunchGovernor* G = W->SpawnActor<AApexLaunchGovernor>(AApexLaunchGovernor::StaticClass(), X, P))
	{
		// Hold 1 s: the car only counts as airborne ~0.15 s after leaving the lip, so with 0.45 s a 350 km/h car was
		// already 30 m past the lip and never clamped (run trk_h1: NIGHTJAR flew into the rooftop hotel sign).
		G->Configure(Label, HalfExtent, MaxPitchDeg, 1.f);
		G->MaxSpeedKmh = MaxSpeedKmh;
		G->MaxYawDeg = 1.5f;
	}
}

bool FApexSetPieceBuilder::Named(FName Asset, const FTransform& X, const FApexSetPieceOpts& Opts)
{
	UStaticMesh* Mesh = Registry ? Registry->GetMesh(Asset) : nullptr;
	if (!Mesh || !Sink)
	{
		return false;
	}
	const FApexAssetEntry* E = Registry->Find(Asset);
	AddMeshInstance(Mesh, E ? E->Group : NAME_None, X, Opts, false);
	return true;
}

UStaticMeshComponent* FApexSetPieceBuilder::Movable(EApexPiece P, const FTransform& X, const FRotator& RateDegPerSec)
{
	// Only used for holograms (rings): no collision, no shadow, no Lumen.
	UStaticMesh* Mesh = PieceMesh(P);
	if (!Mesh || !Sink || !Anchors)
	{
		return nullptr;
	}
	FApexDrawKey K;
	K.Mesh = Mesh;
	K.Group = Registry->GetPieceGroup(P);
	K.Layer = EApexWorldLayer::SetPiece;
	K.bCollision = false;
	K.bShadow = false;
	K.bLumen = false;
	UStaticMeshComponent* C = Sink->AddMovable(K, X);
	if (C)
	{
		FApexRotator R;
		R.Component = C;
		R.RateDegPerSec = RateDegPerSec;
		Anchors->Rotators.Add(R);
		++NumInstances;
		++NumImported;
	}
	return C;
}

bool FApexSetPieceBuilder::Vehicle(FName VehicleName, const FTransform& X, bool bWrecked, const FLinearColor& PaintColor)
{
	if (!Registry || !Sink)
	{
		return false;
	}
	FApexTrafficVehicleInfo Info;
	if (!Registry->GetTrafficInfo(VehicleName, Info))
	{
		return false;
	}
	UStaticMesh* Body = bWrecked ? Info.Wrecked.Get() : Info.Body.Get();
	if (!Body)
	{
		return false;
	}
	const FApexAssetEntry* E = Registry->Find(VehicleName);
	const FName Group = E ? E->Group : FName(TEXT("environment_props"));
	FApexSetPieceOpts O;
	O.Tint = PaintColor;
	O.CullDistance = 60000.f;
	AddMeshInstance(Body, Group, X, O, false);
	if (UStaticMesh* Wheel = Info.Wheel.Get())
	{
		FApexSetPieceOpts W;
		W.CullDistance = 40000.f;
		for (int32 i = 0; i < 4; ++i)
		{
			// One left-side wheel mesh per vehicle; right-side hubs (Y > 0) use yaw 180.
			const FVector Hub = Info.WheelHubs[i];
			const FTransform Local(FRotator(0.f, Hub.Y > 0.f ? 180.f : 0.f, 0.f), Hub);
			AddMeshInstance(Wheel, Group, Local * X, W, true);
		}
	}
	return true;
}

// =================================================================================================== builder: procedural kit

void FApexSetPieceBuilder::Box(int32 Mat, const FVector& C, const FVector& AxisX, const FVector& AxisZ, const FVector& Size, bool bCollision)
{
	using namespace ApexSetPiecesCore;
	const FVector Z = SafeZ(AxisX, AxisZ);
	const bool bCol = bCollision && !BoxInEnvelope(C, AxisX, Z, Size);
	Kit->AddBox(Mat, C, AxisX.GetSafeNormal(), Z, Size, bCol);
	++NumInstances;
	if (bCol)
	{
		++NumColliders;
	}
}

void FApexSetPieceBuilder::Beam(int32 Mat, const FVector& A, const FVector& B, float Thick, bool bCollision)
{
	const FVector D = B - A;
	const float Len = (float)D.Size();
	if (Len < 1.f)
	{
		return;
	}
	const FVector X = D / Len;
	const FVector Z = FMath::Abs(X.Z) > 0.95f ? FVector::RightVector : FVector::UpVector;
	Box(Mat, (A + B) * 0.5f, X, Z, FVector(Len, Thick, Thick), bCollision);
}

void FApexSetPieceBuilder::Cyl(int32 Mat, const FVector& C, const FVector& Axis, float Dia, float Len, bool bCollision)
{
	using namespace ApexSetPiecesCore;
	const FVector A = Axis.GetSafeNormal();
	const bool bCol = bCollision && !BoxInEnvelope(C, A, SafeZ(A, FVector::UpVector), FVector(Len, Dia, Dia));
	Kit->AddCylinder(Mat, C, A, Dia, Len, bCol);
	++NumInstances;
	if (bCol)
	{
		++NumColliders;
	}
}

void FApexSetPieceBuilder::Glyph(const FVector& C, const FVector& Normal, float Size, int32 Type, int32 ColorIndex, bool bBacking)
{
	Kit->AddGlyph(C, Normal, Size, Type, ColorIndex, bBacking);
	NumInstances += 6;   // a glyph is a handful of strokes
}

void FApexSetPieceBuilder::Paint(const FLinearColor& Color, int32 FallbackMat, const FVector& C, const FVector& AxisX, const FVector& AxisZ, const FVector& Size, bool bCollision, float CullDistance)
{
	using namespace ApexSetPiecesCore;
	UMaterialInterface* M = nullptr;
	if (CubeMesh)
	{
		const uint32 Key = Color.ToFColor(false).ToPackedARGB();
		if (UMaterialInterface** Found = PaintCache.Find(Key))
		{
			M = *Found;
		}
		else
		{
			// Kept alive by the instance components that use it (built in the same frame by the scenery's sink flush).
			M = ApexAssets::MakePaint(GetTransientPackage(), Color, 0.45f, 0.5f);
			PaintCache.Add(Key, M);
		}
	}
	if (!M)
	{
		Box(FallbackMat, C, AxisX, AxisZ, Size, bCollision);
		return;
	}
	const FVector Z = SafeZ(AxisX, AxisZ);
	FApexDrawKey K;
	K.Mesh = CubeMesh;
	K.Material0 = M;
	K.Layer = EApexWorldLayer::SetPiece;
	K.bCollision = bCollision && !BoxInEnvelope(C, AxisX, Z, Size);
	K.bShadow = true;
	K.CullDistance = CullDistance;
	FApexInstanceDesc I;
	I.Xform = FTransform(FRotationMatrix::MakeFromXZ(AxisX, Z).ToQuat(), C, Size / 100.f);   // BasicShapes cube: 100 cm, centred
	Sink->Add(K, I);
	++NumInstances;
	if (K.bCollision)
	{
		++NumColliders;
	}
}

// =================================================================================================== builder: anchors

void FApexSetPieceBuilder::Light(const FVector& P, const FLinearColor& Color, float Intensity, float Radius)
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
	A.Priority = 3;
	Anchors->Lights.Add(A);
	++NumLights;
}

void FApexSetPieceBuilder::Crowd(const FVector& FrontCenter, const FVector2D& Toward, float Length, float Depth, int32 Count, float ExciteRadius)
{
	if (!Anchors)
	{
		return;
	}
	const FVector2D Away = -Toward.GetSafeNormal();
	FApexCrowdZone Z;
	Z.Xform = FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(Away), 0.f), FrontCenter);
	Z.SizeCm = FVector2D(Length, Depth);
	Z.Count = Scaled(Count, 4);
	Z.ExciteRadius = ExciteRadius;
	Anchors->Crowds.Add(Z);
	++NumCrowds;
}

// =================================================================================================== shared composites

void FApexSetPieceBuilder::HoloRing(const FVector& Center, const FVector2D& Travel, float Scale, float RollDeg, float SpinDegPerSec, const FLinearColor* Tint, int32 FallbackMat)
{
	const FVector2D T = Travel.GetSafeNormal();
	const FRotator R(0.f, ApexWorldMath::YawForLocalX(T), RollDeg);
	const FTransform X(R, Center, FVector(Scale));
	// A spinning ring is a movable component (no per-instance tint); a tinted ring is a static instance.
	if (!Tint && SpinDegPerSec != 0.f && Movable(EApexPiece::CheckpointHoloRing, X, FRotator(0.f, 0.f, SpinDegPerSec)))
	{
		return;
	}
	FApexSetPieceOpts O;
	O.bShadow = false;
	O.bLumen = false;
	if (Tint)
	{
		O.Tint = *Tint;
	}
	if (Piece(EApexPiece::CheckpointHoloRing, X, O))
	{
		return;
	}
	// Fallback: a dashed ring of glow segments (radius matches the kit ring, ~10.5 m at scale 1). No collision.
	const FMatrix M = FRotationMatrix(R);
	const FVector AX = M.GetUnitAxis(EAxis::X);
	const FVector AY = M.GetUnitAxis(EAxis::Y);
	const FVector AZ = M.GetUnitAxis(EAxis::Z);
	const float Rad = 1050.f * Scale;
	const int32 Segs = 28;
	const float SegLen = 2.f * UE_PI * Rad / Segs * 0.62f;
	for (int32 k = 0; k < Segs; ++k)
	{
		const float A = 2.f * UE_PI * k / Segs;
		const FVector Dir = AY * FMath::Cos(A) + AZ * FMath::Sin(A);
		const FVector Tan = -AY * FMath::Sin(A) + AZ * FMath::Cos(A);
		Box(FallbackMat, Center + Dir * Rad, Tan, AX, FVector(SegLen, 45.f * Scale + 10.f, 30.f), false);
	}
}

void FApexSetPieceBuilder::GiantBillboard(const FVector2D& Base, float BaseZ, const FVector2D& View, int32 Ad)
{
	using namespace ApexSetPiecesCore;
	namespace SPM = ApexSetPieceMat;
	const FVector2D V = View.GetSafeNormal();
	const FVector2D LX(-V.Y, V.X);   // local X of a board whose local -Y faces V
	const float G = Ground(Base);
	const float Z = FMath::Max(BaseZ, G);
	const FVector Up = FVector::UpVector;
	const FVector V3 = To3(V);
	const FVector LX3 = To3(LX);
	const FTransform X(FRotator(0.f, ApexWorldMath::YawForLocalY(-V), 0.f), To3(Base, Z));
	FApexSetPieceOpts O;
	O.Variant = (float)Ad;
	O.Phase = Rng.FRandRange(0.f, 10.f);
	const bool bImported = Piece(EApexPiece::BillboardGiant, X, O);
	if (Z > G + 80.f)
	{
		// Raised to read above a viaduct: two plinths under the lattice legs.
		for (int32 S = -1; S <= 1; S += 2)
		{
			const FVector2D P = Base + LX * (S * 700.f);
			const float Gp = Ground(P) - 60.f;
			Box(SPM::Concrete, To3(P, (Gp + Z) * 0.5f), LX3, Up, FVector(320.f, 320.f, Z - Gp), false);
			Box(SPM::GlowSecondary, To3(P + V * 165.f, Z - 120.f), LX3, Up, FVector(330.f, 10.f, 18.f), false);
		}
	}
	if (!bImported)
	{
		for (int32 S = -1; S <= 1; S += 2)
		{
			Box(SPM::Dark, To3(Base + LX * (S * 700.f), Z + 500.f), LX3, Up, FVector(80.f, 80.f, 1000.f), false);
		}
		const FVector ScreenC = To3(Base, Z + 1000.f);
		Box(SPM::Dark, ScreenC, LX3, Up, FVector(2000.f, 60.f, 800.f), false);
		Box(SPM::GlowSecondary, ScreenC + V3 * 34.f + Up * 405.f, LX3, Up, FVector(2040.f, 14.f, 22.f), false);
		Box(SPM::GlowSecondary, ScreenC + V3 * 34.f - Up * 405.f, LX3, Up, FVector(2040.f, 14.f, 22.f), false);
		Box(SPM::GlowPrimary, ScreenC + V3 * 34.f + LX3 * 1010.f, LX3, Up, FVector(22.f, 14.f, 830.f), false);
		Box(SPM::GlowPrimary, ScreenC + V3 * 34.f - LX3 * 1010.f, LX3, Up, FVector(22.f, 14.f, 830.f), false);
		Glyph(ScreenC + V3 * 40.f - LX3 * 520.f, V3, 640.f, Ad % 8, Ad % 3, false);
		Glyph(ScreenC + V3 * 40.f + LX3 * 520.f, V3, 560.f, (Ad + 3) % 8, (Ad + 1) % 3, false);
		Box(SPM::Lamp, ScreenC + V3 * 160.f - Up * 470.f, V3, Up, FVector(60.f, 900.f, 20.f), false);
	}
	Light(To3(Base + V * 700.f, Z + 900.f), Layout->Theme.GlowSecondary, 5000.f, 3200.f);
}

void FApexSetPieceBuilder::SmallBillboard(const FVector2D& Base, float BaseZ, const FVector2D& View, int32 Ad)
{
	using namespace ApexSetPiecesCore;
	namespace SPM = ApexSetPieceMat;
	const FVector2D V = View.GetSafeNormal();
	const FVector2D LX(-V.Y, V.X);
	const float Z = FMath::Max(BaseZ, Ground(Base));
	const FVector Up = FVector::UpVector;
	const FVector V3 = To3(V);
	const FVector LX3 = To3(LX);
	FApexSetPieceOpts O;
	O.Variant = (float)Ad;
	O.Phase = Rng.FRandRange(0.f, 10.f);
	O.CullDistance = 80000.f;
	if (Piece(EApexPiece::BillboardSmall, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(-V), 0.f), To3(Base, Z)), O))
	{
		return;
	}
	for (int32 S = -1; S <= 1; S += 2)
	{
		Cyl(SPM::Dark, To3(Base + LX * (S * 180.f), Z + 240.f), Up, 22.f, 480.f, false);
	}
	const FVector ScreenC = To3(Base, Z + 480.f);
	Box(SPM::Dark, ScreenC, LX3, Up, FVector(600.f, 30.f, 300.f), false);
	Box(SPM::GlowPrimary, ScreenC + V3 * 18.f + Up * 155.f, LX3, Up, FVector(610.f, 8.f, 12.f), false);
	Box(SPM::GlowPrimary, ScreenC + V3 * 18.f - Up * 155.f, LX3, Up, FVector(610.f, 8.f, 12.f), false);
	Glyph(ScreenC + V3 * 22.f, V3, 260.f, Ad % 8, Ad % 3, false);
}

void FApexSetPieceBuilder::TrafficSign(EApexPiece P, const FVector& Base, const FVector2D& TrafficDir, float Variant, int32 FallbackGlowMat, int32 ArrowDir)
{
	using namespace ApexSetPiecesCore;
	namespace SPM = ApexSetPieceMat;
	const FVector2D A = TrafficDir.GetSafeNormal();
	FApexSetPieceOpts O;
	O.Variant = Variant;
	O.CullDistance = 70000.f;
	if (Piece(P, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX(A), 0.f), Base), O))
	{
		return;
	}
	// Fallback: a dark board on two posts facing oncoming traffic, with glowing chevrons / stripes.
	float W = 320.f, H = 105.f, Z = 160.f;
	switch (P)
	{
	case EApexPiece::ShortcutSign: W = 520.f; H = 130.f; Z = 260.f; break;
	case EApexPiece::ArcadeSign: W = 180.f; H = 180.f; Z = 300.f; break;
	case EApexPiece::ChevronL:
	case EApexPiece::ChevronR: W = 250.f; H = 125.f; Z = 170.f; break;
	default: break;
	}
	const FVector Up = FVector::UpVector;
	const FVector Face = -To3(A);               // the board's front looks at the traffic
	const FVector Lat = To3(FVector2D(-A.Y, A.X));   // traffic's right
	const FVector C = Base + Up * Z;
	for (int32 S = -1; S <= 1; S += 2)
	{
		Cyl(SPM::Dark, Base + Lat * (S * W * 0.35f) + Up * (Z * 0.5f), Up, 12.f, Z, false);
	}
	Box(SPM::Dark, C, Face, Up, FVector(10.f, W, H), false);
	if (ArrowDir != 0)
	{
		const FVector L = Lat * (float)FMath::Sign(ArrowDir);
		const int32 NumChev = W > 400.f ? 3 : 2;
		for (int32 k = 0; k < NumChev; ++k)
		{
			const FVector Mid = C + Face * 8.f + L * ((k - (NumChev - 1) * 0.5f) * H * 0.7f);
			Beam(FallbackGlowMat, Mid - L * (H * 0.18f) + Up * (H * 0.3f), Mid + L * (H * 0.18f), 14.f, false);
			Beam(FallbackGlowMat, Mid - L * (H * 0.18f) - Up * (H * 0.3f), Mid + L * (H * 0.18f), 14.f, false);
		}
	}
	else
	{
		for (int32 k = -1; k <= 1; ++k)
		{
			const FVector Mid = C + Face * 8.f + Lat * (k * W * 0.28f);
			Beam(FallbackGlowMat, Mid - Lat * (H * 0.2f) - Up * (H * 0.38f), Mid + Lat * (H * 0.2f) + Up * (H * 0.38f), 16.f, false);
		}
	}
	if (P == EApexPiece::ShortcutSign || P == EApexPiece::HazardBoard)
	{
		for (int32 S = -1; S <= 1; S += 2)
		{
			Cyl(SPM::Beacon, C + Lat * (S * W * 0.46f) + Up * (H * 0.5f + 18.f), Up, 22.f, 26.f, false);
		}
	}
}

void FApexSetPieceBuilder::FloodMast(const FVector2D& P, float Height, const FVector2D& Aim, const FLinearColor& LightColor)
{
	using namespace ApexSetPiecesCore;
	namespace SPM = ApexSetPieceMat;
	const FVector Up = FVector::UpVector;
	const FVector A3 = To3(Aim.GetSafeNormal());
	const FVector L3 = FVector::CrossProduct(Up, A3).GetSafeNormal();
	const float G = Ground(P);
	const FVector Head = To3(P, G + Height);
	Cyl(SPM::Dark, To3(P, G + Height * 0.5f), Up, 45.f, Height, false);
	Box(SPM::Dark, Head, A3, Up, FVector(50.f, 380.f, 220.f), false);
	const float Tilt = FMath::DegreesToRadians(25.f);
	const FVector LampX = A3 * FMath::Cos(Tilt) - Up * FMath::Sin(Tilt);
	const FVector LampZ = A3 * FMath::Sin(Tilt) + Up * FMath::Cos(Tilt);
	for (int32 i = -1; i <= 1; i += 2)
	{
		for (int32 j = -1; j <= 1; j += 2)
		{
			Box(SPM::Lamp, Head + A3 * 40.f + L3 * (i * 92.f) + Up * (j * 52.f), LampX, LampZ, FVector(12.f, 160.f, 88.f), false);
		}
	}
	Light(Head + A3 * 700.f - Up * (Height * 0.45f), LightColor, 6000.f, 3800.f);
}

void FApexSetPieceBuilder::StartGantry(const FTransform& X)
{
	FApexSetPieceOpts O;
	O.bCollision = true;
	UStaticMesh* Rig = NamedMesh(FName(TEXT("SM_City_StartLights")));
	if (!Rig || !Named(FName(TEXT("SM_City_StartGantry")), X, O))
	{
		Piece(EApexPiece::StartGantry, X, O);
		return;
	}
	if (UWorld* W = World())
	{
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		const FTransform At(X.GetRotation(), X.TransformPosition(FVector(0.f, 0.f, 550.f)));   // hangers reach the truss at 8.25 m
		if (AApexStartLights* L = W->SpawnActor<AApexStartLights>(AApexStartLights::StaticClass(), At, P))
		{
			L->Configure(Rig);
		}
	}
}

void FApexSetPieceBuilder::GrandstandModule(const FFrame& Mid, float Side, float Setback, int32 Index)
{
	using namespace ApexSetPiecesCore;
	namespace SPM = ApexSetPieceMat;
	const FVector2D Away = Mid.Right2D * Side;
	const FVector2D LX(Away.Y, -Away.X);   // local X for yaw YawForLocalY(Away): the module runs along +LX from its pivot
	const FVector2D Front = Mid.At2D(Side * Setback);
	const float Z = Ground(Front);
	const FTransform X(FRotator(0.f, ApexWorldMath::YawForLocalY(Away), 0.f), To3(Front - LX * 1000.f, Z));
	FApexSetPieceOpts O;
	if (Piece(EApexPiece::Grandstand, X, O))
	{
		FApexSetPieceOpts C;
		C.bShadow = false;
		C.Phase = (float)Index;
		Piece(EApexPiece::GrandstandCrowd, X, C);
		return;
	}
	// Fallback: stepped concrete tiers, a neon parapet, a cantilever roof with lamps.
	const FVector Up = FVector::UpVector;
	const FVector A3 = To3(Away);
	const FVector L3 = To3(LX);
	const FVector F3 = To3(Front, Z);
	for (int32 t = 0; t < 6; ++t)
	{
		const float Top = 80.f + t * 105.f;
		Box(SPM::Concrete, F3 + A3 * (130.f + t * 220.f) + Up * (Top * 0.5f), L3, Up, FVector(2000.f, 222.f, Top), false);
		if (t % 2 == 1)
		{
			Box(SPM::Dark, F3 + A3 * (100.f + t * 220.f) + Up * (Top + 22.f), L3, Up, FVector(1960.f, 110.f, 44.f), false);
		}
	}
	Box(SPM::GlowSecondary, F3 - A3 * 4.f + Up * 95.f, L3, Up, FVector(2000.f, 10.f, 16.f), false);
	for (int32 S = -1; S <= 1; S += 2)
	{
		Cyl(SPM::Dark, F3 + A3 * 1400.f + L3 * (S * 900.f) + Up * 560.f, Up, 40.f, 1120.f, false);
	}
	const float RoofZ = 1120.f;
	Box(SPM::Dark, F3 + A3 * 760.f + Up * RoofZ, L3, (Up - A3 * 0.12f).GetSafeNormal(), FVector(2000.f, 1500.f, 40.f), false);
	Box(SPM::GlowPrimary, F3 + Up * (RoofZ + 80.f), L3, Up, FVector(2000.f, 12.f, 22.f), false);
	for (int32 k = 0; k < 2; ++k)
	{
		Box(SPM::Lamp, F3 + A3 * 120.f + L3 * ((k - 0.5f) * 1000.f) + Up * (RoofZ + 40.f), L3, Up, FVector(260.f, 60.f, 14.f), false);
	}
}

void FApexSetPieceBuilder::FenceRun(int32 Road, float D0, float D1, float Side)
{
	using namespace ApexSetPiecesCore;
	namespace SPM = ApexSetPieceMat;
	const FVector Up = FVector::UpVector;
	FApexSetPieceOpts O;
	O.CullDistance = 50000.f;
	for (float D = D0; D + 999.f <= D1; D += 1000.f)
	{
		const FFrame F0 = Frame(Road, D);
		const FFrame F1 = Frame(Road, D + 1000.f);
		const FVector2D P0 = F0.At2D(Side * (F0.HalfWidth + Wall + 60.f));
		const FVector2D P1 = F1.At2D(Side * (F1.HalfWidth + Wall + 60.f));
		const FVector2D Dir = (P1 - P0).GetSafeNormal();
		if (Dir.IsNearlyZero())
		{
			continue;
		}
		const FVector2D Away = FVector2D(-Dir.Y, Dir.X) * Side;   // chord normal, away from the road
		const FVector2D LX(Away.Y, -Away.X);
		const FVector2D Pivot = FVector2D::DotProduct(LX, Dir) > 0.f ? P0 : P1;
		const float Z = Ground(Pivot);
		if (Piece(EApexPiece::SpectatorFence, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(Away), 0.f), To3(Pivot, Z)), O))
		{
			continue;
		}
		const float Z0 = Ground(P0);
		const float Z1 = Ground(P1);
		Cyl(SPM::Dark, To3(P0, Z0 + 110.f), Up, 10.f, 220.f, false);
		Beam(SPM::Dark, To3(P0, Z0 + 215.f), To3(P1, Z1 + 215.f), 8.f, false);
		Beam(SPM::GlowPrimary, To3(P0, Z0 + 45.f), To3(P1, Z1 + 45.f), 8.f, false);
	}
}

void FApexSetPieceBuilder::PortalCrane(const FFrame& F, float LegLat, float BeamZ, float HalfAlong, int32 GlowMat, bool bHangContainer)
{
	using namespace ApexSetPiecesCore;
	namespace SPM = ApexSetPieceMat;
	const FVector Up = FVector::UpVector;
	const FVector Fw = F.Flat();
	const FVector Rt = F.FlatRight();
	const FVector L = F.Loc;
	const float TopZ = (float)L.Z + BeamZ;
	for (int32 A = -1; A <= 1; A += 2)
	{
		for (int32 B = -1; B <= 1; B += 2)
		{
			const FVector2D P = F.At2D(A * LegLat, B * HalfAlong);
			const float G = Ground(P) - 100.f;
			Box(SPM::Crane, To3(P, (G + TopZ) * 0.5f), Fw, Up, FVector(160.f, 160.f, TopZ - G), true);
			for (int32 K = 1; K <= 3; ++K)
			{
				Box(SPM::GlowAccent, To3(P, (float)L.Z + 500.f * K), Fw, Up, FVector(172.f, 172.f, 40.f), false);
			}
		}
		const FVector S0 = L + Rt * (A * LegLat) - Fw * HalfAlong;
		const FVector S1 = L + Rt * (A * LegLat) + Fw * HalfAlong;
		Beam(SPM::Crane, FVector(S0.X, S0.Y, TopZ), FVector(S1.X, S1.Y, TopZ), 180.f);
		Cyl(SPM::Beacon, FVector(S1.X, S1.Y, TopZ + 150.f), Up, 70.f, 70.f);
	}
	for (int32 B = -1; B <= 1; B += 2)
	{
		const FVector M = L + Fw * (B * HalfAlong);
		Beam(SPM::Crane, FVector(M.X, M.Y, TopZ) - Rt * LegLat, FVector(M.X, M.Y, TopZ) + Rt * LegLat, 220.f);
		Box(GlowMat, FVector(M.X, M.Y, TopZ - 125.f), Rt, Up, FVector(2.f * LegLat, 50.f, 14.f));
	}
	// Trolley house riding on the beams.
	Box(SPM::Crane, FVector(L.X, L.Y, TopZ + 260.f), Fw, Up, FVector(2.f * HalfAlong - 100.f, 700.f, 300.f));
	Box(GlowMat, FVector(L.X, L.Y, TopZ + 260.f) - Fw * HalfAlong, Fw, Up, FVector(12.f, 600.f, 30.f));
	if (bHangContainer)
	{
		// A container hanging from the spreader, well above any car.
		const float CZ = TopZ - 900.f;
		Paint(FLinearColor(0.42f, 0.16f, 0.02f), SPM::Crane, FVector(L.X, L.Y, CZ), Fw, Up, FVector(260.f, 1220.f, 260.f));
		Box(SPM::Dark, FVector(L.X, L.Y, CZ + 170.f), Fw, Up, FVector(300.f, 1240.f, 40.f));
		for (int32 S = -1; S <= 1; S += 2)
		{
			Beam(SPM::Dark, FVector(L.X, L.Y, CZ + 190.f) + Rt * (S * 500.f), FVector(L.X, L.Y, TopZ + 100.f) + Rt * (S * 200.f), 10.f);
		}
	}
	Light(FVector(L.X, L.Y, TopZ - 300.f), Layout->Theme.GlowSecondary, 5000.f, 3500.f);
}

void FApexSetPieceBuilder::LatticeTower(const FVector2D& Base, float BaseZ, float TopZ, float Width, const FVector2D& AxisX, int32 Mat, int32 GlowMat)
{
	using namespace ApexSetPiecesCore;
	namespace SPM = ApexSetPieceMat;
	const FVector Up = FVector::UpVector;
	const FVector AX = To3(AxisX.GetSafeNormal());
	const FVector AY = FVector::CrossProduct(Up, AX).GetSafeNormal();
	const float H = TopZ - BaseZ;
	if (H < 200.f)
	{
		return;
	}
	const FVector2D Corner2[4] = {
		Base + AxisX.GetSafeNormal() * (Width * 0.5f) + FVector2D(AY.X, AY.Y) * (Width * 0.5f),
		Base + AxisX.GetSafeNormal() * (Width * 0.5f) - FVector2D(AY.X, AY.Y) * (Width * 0.5f),
		Base - AxisX.GetSafeNormal() * (Width * 0.5f) - FVector2D(AY.X, AY.Y) * (Width * 0.5f),
		Base - AxisX.GetSafeNormal() * (Width * 0.5f) + FVector2D(AY.X, AY.Y) * (Width * 0.5f) };
	for (int32 c = 0; c < 4; ++c)
	{
		Box(Mat, To3(Corner2[c], BaseZ + H * 0.5f), AX, Up, FVector(45.f, 45.f, H), true);
	}
	const int32 Levels = FMath::Clamp(FMath::RoundToInt(H / 1200.f), 3, 8);
	for (int32 k = 1; k <= Levels; ++k)
	{
		const float Z0 = BaseZ + H * (float)(k - 1) / Levels;
		const float Z1 = BaseZ + H * (float)k / Levels;
		for (int32 c = 0; c < 4; ++c)
		{
			const FVector2D& A = Corner2[c];
			const FVector2D& B = Corner2[(c + 1) % 4];
			Beam(Mat, To3(A, Z1), To3(B, Z1), 22.f);
			// One diagonal per face, alternating direction per level.
			if ((k + c) % 2 == 0)
			{
				Beam(Mat, To3(A, Z0), To3(B, Z1), 16.f);
			}
			else
			{
				Beam(Mat, To3(B, Z0), To3(A, Z1), 16.f);
			}
		}
	}
	Box(GlowMat, To3(Base, TopZ + 30.f), AX, Up, FVector(Width + 40.f, Width + 40.f, 50.f));
	Cyl(SPM::Beacon, To3(Base, TopZ + 140.f), Up, 80.f, 90.f);
}

void FApexSetPieceBuilder::Stall(const FVector2D& C, const FVector2D& Facing, float Width, int32 GlowMat, bool bTent)
{
	using namespace ApexSetPiecesCore;
	namespace SPM = ApexSetPieceMat;
	const FVector Up = FVector::UpVector;
	const FVector F3 = To3(Facing.GetSafeNormal());
	const FVector L3 = FVector::CrossProduct(Up, F3).GetSafeNormal();
	const float G = Ground(C);
	const FVector B = To3(C, G);
	Box(SPM::Dark, B + F3 * 90.f + Up * 55.f, F3, Up, FVector(80.f, Width, 110.f), false);
	Box(GlowMat, B + F3 * 132.f + Up * 100.f, F3, Up, FVector(6.f, Width - 20.f, 10.f), false);
	if (bTent)
	{
		// Peaked festival tent: two roof slopes meeting over the middle, glowing ridge.
		const float Half = 230.f;
		const float Tilt = FMath::DegreesToRadians(28.f);
		for (int32 S = -1; S <= 1; S += 2)
		{
			// Slope runs down and away from the ridge; its Z axis stays in the facing/up plane, pointing up.
			const FVector Slope = F3 * (S * FMath::Cos(Tilt)) - Up * FMath::Sin(Tilt);
			const FVector SlopeUp = F3 * (S * FMath::Sin(Tilt)) + Up * FMath::Cos(Tilt);
			Box(SPM::Concrete, B + Up * 330.f + Slope * (Half * 0.5f / FMath::Cos(Tilt)), Slope, SlopeUp,
				FVector(Half / FMath::Cos(Tilt), Width + 40.f, 10.f), false);
			Cyl(SPM::Dark, B + F3 * (S * Half) + Up * 120.f + L3 * (Width * 0.5f), Up, 10.f, 240.f, false);
			Cyl(SPM::Dark, B + F3 * (S * Half) + Up * 120.f - L3 * (Width * 0.5f), Up, 10.f, 240.f, false);
		}
		Box(GlowMat, B + Up * 335.f, L3, Up, FVector(Width + 40.f, 12.f, 12.f), false);
	}
	else
	{
		Box(SPM::Building0, B - F3 * 110.f + Up * 150.f, F3, Up, FVector(60.f, Width, 300.f), false);
		for (int32 S = -1; S <= 1; S += 2)
		{
			Cyl(SPM::Dark, B + F3 * 180.f + L3 * (S * Width * 0.5f) + Up * 140.f, Up, 10.f, 280.f, false);
		}
		const float Tilt = FMath::DegreesToRadians(15.f);
		const FVector AwX = (F3 * FMath::Cos(Tilt) - Up * FMath::Sin(Tilt)).GetSafeNormal();
		const FVector AwZ = (F3 * FMath::Sin(Tilt) + Up * FMath::Cos(Tilt)).GetSafeNormal();
		Box(SPM::Dark, B + F3 * 50.f + Up * 300.f, AwX, AwZ, FVector(330.f, Width + 40.f, 10.f), false);
		Box(GlowMat, B + F3 * 210.f + Up * 258.f, L3, Up, FVector(Width + 40.f, 10.f, 12.f), false);
		Glyph(B - F3 * 75.f + Up * 260.f, F3, 110.f, Rng.RandRange(0, 7), Rng.RandRange(0, 2), false);
	}
}

void FApexSetPieceBuilder::LanternString(const FVector& A, const FVector& B, int32 Count, int32 GlowMat)
{
	namespace SPM = ApexSetPieceMat;
	const float Len = (float)FVector::Dist(A, B);
	const float Sag = FMath::Clamp(Len * 0.08f, 30.f, 160.f);
	const FVector Mid = (A + B) * 0.5f - FVector(0.f, 0.f, Sag);
	Beam(SPM::Dark, A, Mid, 3.f, false);
	Beam(SPM::Dark, Mid, B, 3.f, false);
	const int32 N = FMath::Max(2, Count);
	for (int32 i = 1; i <= N; ++i)
	{
		const float T = (float)i / (N + 1);
		const FVector P = FMath::Lerp(A, B, T) - FVector(0.f, 0.f, Sag * 4.f * T * (1.f - T) + 22.f);
		Box(GlowMat, P, FVector::ForwardVector, FVector::UpVector, FVector(28.f, 28.f, 36.f), false);
	}
}

void FApexSetPieceBuilder::RollCraneGantry(const FApexTrackFeature& F, int32 BeamGlowMat)
{
	using namespace ApexSetPiecesCore;
	const FFrame Fr = Frame(F.Road, F.Distance - F.Length * 0.5f);
	const float LegLat = Fr.HalfWidth + Wall + 700.f;
	// Legs must stand clear of every road (the scenery's old landmark used the same test).
	for (int32 A = -1; A <= 1; A += 2)
	{
		for (int32 B = -1; B <= 1; B += 2)
		{
			if (Query->RoadClearance(Fr.At2D(A * LegLat, B * 500.f), 3000.f) < 400.f)
			{
				return;
			}
		}
	}
	Claim(Fr.At2D(0.f), LegLat + 600.f);
	// Imported gantry crane: 32 m clear span, legs at about +-17 m, which matches hw + wall + 7 m on these roads.
	if (HasPiece(EApexPiece::SP_GantryCrane) && LegLat > 1500.f && LegLat < 1900.f)
	{
		const float G = FMath::Min(Ground(Fr.At2D(-LegLat)), Ground(Fr.At2D(LegLat)));
		FApexSetPieceOpts O;
		O.bCollision = true;   // dropped automatically: the beam crosses the roll's flight envelope
		if (Piece(EApexPiece::SP_GantryCrane, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalX(Fr.Fwd2D), 0.f), To3(Fr.At2D(0.f), G)), O))
		{
			Light(Fr.At(0.f, 2400.f), Layout->Theme.GlowSecondary, 6000.f, 4000.f);
			return;
		}
	}
	// 27 m clear above the road: the barrel-roll flight peaks well under 10 m.
	PortalCrane(Fr, LegLat, 2700.f, 500.f, BeamGlowMat, false);
}

void FApexSetPieceBuilder::RollRockArch(const FApexTrackFeature& F)
{
	using namespace ApexSetPiecesCore;
	namespace SPM = ApexSetPieceMat;
	// Same natural arch the scenery built before the world pass (kept so the canyon keeps its signature roll).
	const FVector Up = FVector::UpVector;
	const FFrame Fr = Frame(F.Road, F.Distance - F.Length * 0.5f);
	const FVector L = Fr.Loc;
	const FVector Fw = Fr.Flat();
	const FVector Rt = Fr.FlatRight();
	const float LegLat = Fr.HalfWidth + Wall + 700.f;
	for (int32 A = -1; A <= 1; A += 2)
	{
		if (Query->RoadClearance(Fr.At2D(A * (LegLat + 300.f)), 3000.f) < 400.f)
		{
			return;
		}
	}
	Claim(Fr.At2D(0.f), LegLat + 900.f);
	const float BeamZ = (float)L.Z + 2700.f;
	for (int32 A = -1; A <= 1; A += 2)
	{
		const FVector P = L + Rt * (A * (LegLat + 300.f));
		const float G = Ground(P) - 300.f;
		const FVector Fj = Fw.RotateAngleAxis(Rng.FRandRange(-10.f, 10.f), Up);
		Box(SPM::Rock0, FVector(P.X, P.Y, (G + BeamZ + 300.f) * 0.5f), Fj, Up, FVector(900.f, 750.f, BeamZ + 300.f - G), true);
		Box(SPM::Rock1, FVector(P.X, P.Y, G + (BeamZ - G) * 0.35f) + Rt * (A * 250.f), Fj.RotateAngleAxis(25.f, Up), Up,
			FVector(800.f, 900.f, (BeamZ - G) * 0.7f), false);
	}
	const float Span = 2.f * (LegLat + 300.f) + 900.f;
	// The lintel is above the envelope's top (lip + 25 m) on these ramps; Box() drops its collision if a layout edit changes that.
	Box(SPM::Rock2, FVector(L.X, L.Y, BeamZ + 350.f), Rt, Up, FVector(Span, 900.f, 700.f), true);
	Box(SPM::Rock0, FVector(L.X, L.Y, BeamZ + 800.f), Rt.RotateAngleAxis(4.f, Up), Up, FVector(Span * 0.8f, 800.f, 500.f), false);
	Glyph(FVector(L.X, L.Y, BeamZ + 350.f) - Fw * 460.f, -Fw, 550.f, Rng.RandRange(0, 7), 2, false);
}

void FApexSetPieceBuilder::RollHoloRing(const FApexTrackFeature& F, const FLinearColor* Tint, int32 FallbackMat)
{
	// Hung 20 m past the lip, over the ramp's lane, 8 m up, rolled against the twist (raised right edge -> -27 deg).
	const FFrame Fr = Frame(F.Road, F.Distance + 2000.f);
	const float Roll = -27.f * (F.RaiseSide >= 0.f ? 1.f : -1.f);
	HoloRing(Fr.At(F.Lateral, 800.f), Fr.Fwd2D, 0.7f, Roll, 0.f, Tint, FallbackMat);
	Light(Fr.At(F.Lateral, 800.f), Tint ? *Tint : Layout->Theme.GlowPrimary, 4500.f, 3000.f);
}
