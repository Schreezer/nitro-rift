// NEON APEX — neon_harbor set pieces (world pass, Agent C).
//
// Point indices verified against ApexTrackLayouts.cpp (66 main points, shortcut SC0..SC6):
//   BoostPad 1, 2, 8 · BigJump 9 (670, 330, +21 m, gap 42 m: rooftop leap) · ShortcutStart 17 · BarrelRoll 24 (lat +5 m)
//   ShortcutEnd 32 · Tunnel 39..44 · hairpin 48..56 around (-786, -240) m, apex 52 · Ramp 64 (lat -5.5 m)
//   · container yard on SC1..SC3 (9.6 m wide there; its tipped-container kicker is the shortcut's jump).
//
// Imported hero pieces (environment/setpieces MANIFEST, sockets in UE cm relative to each pivot):
//   Rooftop_Takeoff  pivot = lane centre at A's entry edge, roof deck z 0; lip (5400, 0, 282) 10 deg.
//   Rooftop_Landing / _Runout  pivot = B's gap edge (Takeoff + (9600, 0, -300)); runout to B-local X 54000 (`exit`, EXIT gantry at 52600).
//   ContainerYard    pivot = channel entry, slab top z 0; lip (9983, 0, 535) 14 deg; gantry_place (4000, 0, 0).
//   Metro_Viaduct_40m  segment start, deck top z 0; tracks at local Y +-200, rail top +43; pier at X 1870..2130.
//   Plaza            ramp toe; arch / jets at (4000, 0, 0), holo ring centre (4000, 0, 1400) spinning about X.
//   Overpass_Collapsed  ramp toe at ground; footprint X -2206..12400, Y +-1524.
// Every anchor goes through FApexSetPieces::ResolvePoint / ResolveNear, so a layout edit moves or skips a piece.
#include "ApexSetPieces.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexAssetRegistry.h"
#include "ApexTypes.h"
#include "ApexTrackPieces.h"
#include "Engine/StaticMesh.h"

namespace ApexSetPiecesHarbor
{
	namespace SPM = ApexSetPieceMat;
	using FB = FApexSetPieceBuilder;
	using FFrame = FApexSetPieceBuilder::FFrame;

	inline FVector To3(const FVector2D& V, float Z = 0.f) { return FVector(V.X, V.Y, Z); }
	inline FVector UpV() { return FVector::UpVector; }

	/** Direction from a roadside board toward oncoming traffic, toed ToeDeg toward the road. Side = the board's side. */
	FVector2D FacingTraffic(const FFrame& F, float Side, float ToeDeg)
	{
		const float T = FMath::DegreesToRadians(ToeDeg);
		return (-F.Fwd2D * FMath::Cos(T) - F.Right2D * (Side * FMath::Sin(T))).GetSafeNormal();
	}

	inline float YawX(const FVector2D& D) { return ApexWorldMath::YawForLocalX(D); }

	/**
	 * 16:9 hologram ad (environment/signage): SM_Holo_Projector + SM_Holo_Beam_16x9 + SM_Holo_Card_16x9 (or the _S
	 * pair) on one ground pivot. The card spans local X, so View (its local Y) is the direction it reads toward; the
	 * card is two-sided. Additive, no shadows, no collision except the projector housing. False when the kit is
	 * missing or the spot is taken.
	 */
	bool HoloCard(FB& B, const FVector2D& P, const FVector2D& View, bool bSmall, float Z = -1.e9f)
	{
		const FName Projector(TEXT("SM_Holo_Projector"));
		const FName Beam(bSmall ? TEXT("SM_Holo_Beam_16x9_S") : TEXT("SM_Holo_Beam_16x9"));
		const FName Card(bSmall ? TEXT("SM_Holo_Card_16x9_S") : TEXT("SM_Holo_Card_16x9"));
		const FVector2D Along(-View.Y, View.X);
		const float HalfW = bSmall ? 200.f : 450.f;
		if (!B.HasNamed(Projector) || !B.HasNamed(Card))
		{
			return false;
		}
		if (!B.Clear(P, Along, HalfW, 150.f, 50.f) || !B.Claim(P, 200.f))
		{
			UE_LOG(LogApex, Log, TEXT("ApexSetPieces: holo card (%s) at (%.0f, %.0f) skipped: spot taken"), bSmall ? TEXT("small") : TEXT("large"), P.X, P.Y);
			return false;
		}
		const FTransform X(FRotator(0.f, ApexWorldMath::YawForLocalY(View), 0.f), To3(P, Z > -1.e8f ? Z : B.Ground(P)));
		UE_LOG(LogApex, Log, TEXT("ApexSetPieces: holo card (%s) at (%.0f, %.0f, %.0f) yaw %.0f"), bSmall ? TEXT("small") : TEXT("large"),
			X.GetLocation().X, X.GetLocation().Y, X.GetLocation().Z, X.Rotator().Yaw);
		FApexSetPieceOpts O;
		O.bCollision = true;
		B.Named(Projector, X, O);
		FApexSetPieceOpts H;
		H.bShadow = false;
		H.bLumen = false;
		H.Phase = B.Rng.FRandRange(0.f, 10.f);
		H.Variant = (float)B.Rng.RandRange(0, 9);
		B.Named(Beam, X, H);
		B.Named(Card, X, H);
		++B.NumHoloCards;
		return true;
	}

	/** Side (+1 right, -1 left) on the OUTSIDE of the road's turn between two distances. */
	float OutsideOfTurn(FB& B, float D0, float D1)
	{
		const FFrame A = B.MainFrame(D0);
		const FFrame C = B.MainFrame(D1);
		const float Cross = (float)(A.Fwd2D.X * C.Fwd2D.Y - A.Fwd2D.Y * C.Fwd2D.X);   // > 0: turning right (yaw increasing)
		return Cross > 0.f ? -1.f : 1.f;
	}

	/** A cable stay: dark cable with cyan bead lights every ~18 m. */
	void Stay(FB& B, const FVector& A, const FVector& C)
	{
		const float Len = (float)FVector::Dist(A, C);
		B.Beam(SPM::Dark, A, C, 12.f);
		const int32 N = FMath::FloorToInt(Len / 1800.f);
		const FVector Dir = (C - A).GetSafeNormal();
		for (int32 i = 1; i < N; ++i)
		{
			B.Box(SPM::GlowPrimary, FMath::Lerp(A, C, (float)i / N), Dir, UpV(), FVector(48.f, 48.f, 48.f));
		}
	}

	/** Snapped deck end hanging below a jump edge. Dir = +1 hangs forward (lip end), -1 backward (landing end). */
	void BrokenEdge(FB& B, const FFrame& F, float Dir)
	{
		const FVector Up = UpV();
		const FVector Fw = F.Flat() * Dir;
		const FVector Rt = F.FlatRight();
		const FVector Hinge = F.Loc - Up * 95.f;
		const float A1 = FMath::DegreesToRadians(58.f);
		const FVector X1 = Fw * FMath::Cos(A1) - Up * FMath::Sin(A1);
		const FVector Z1 = Fw * FMath::Sin(A1) + Up * FMath::Cos(A1);
		B.Box(SPM::Concrete, Hinge + X1 * 420.f - Z1 * 45.f, X1, Z1, FVector(840.f, 2.f * F.HalfWidth - 150.f, 90.f));
		const float A2 = FMath::DegreesToRadians(80.f);
		const FVector X2 = Fw * FMath::Cos(A2) - Up * FMath::Sin(A2);
		const FVector Z2 = Fw * FMath::Sin(A2) + Up * FMath::Cos(A2);
		B.Box(SPM::Concrete, Hinge + X1 * 830.f + X2 * 260.f + Rt * (F.HalfWidth * 0.3f), X2, Z2, FVector(520.f, F.HalfWidth * 0.9f, 80.f));
		for (int32 i = -3; i <= 3; ++i)
		{
			const FVector S = Hinge + Rt * (i * F.HalfWidth / 3.5f) + Up * 20.f;
			B.Beam(SPM::Dark, S, S + Fw * 220.f + Up * ((i & 1) ? -40.f : -90.f), 6.f);
		}
		B.Box(SPM::GlowAccent, Hinge + Up * 30.f - Fw * 6.f, Rt, Up, FVector(2.f * F.HalfWidth, 10.f, 14.f));
	}

	/** Moored container ship under the jump gap, hull across the road, stacks capped under the flight envelope. */
	void Ship(FB& B, const FFrame& FL, float Gap, float LipZ)
	{
		const FVector Up = UpV();
		const float WZ = B.Query->GetWaterZ();
		if (WZ < -50000.f || B.Layout->WaterRects.Num() == 0)
		{
			return;
		}
		const FVector2D Ax = FL.Right2D;   // hull axis (stern toward +Ax, away from the road on the default spot)
		const float HalfLen = 7500.f;
		const float HalfBeam = 1100.f;
		const float AlongTry[4] = { Gap * 0.5f + 1500.f, Gap * 0.5f + 500.f, Gap * 0.5f - 500.f, Gap * 0.5f - 1500.f };
		const float LatTry[5] = { 2000.f, 4000.f, 0.f, -2000.f, -4000.f };
		FVector2D C = FVector2D::ZeroVector;
		float CLat = 0.f;
		bool bFound = false;
		for (int32 a = 0; a < 4 && !bFound; ++a)
		{
			for (int32 l = 0; l < 5 && !bFound; ++l)
			{
				const FVector2D Cand = FL.At2D(LatTry[l], AlongTry[a]);
				bool bOk = true;
				for (int32 i = -1; i <= 1 && bOk; i += 2)
				{
					for (int32 j = -1; j <= 1 && bOk; j += 2)
					{
						// Negative margin: the hull corner must sit at least 3 m inside open water.
						bOk = B.Query->InWater(Cand + Ax * (i * HalfLen) + FL.Fwd2D * (j * HalfBeam), -300.f);
					}
				}
				if (bOk)
				{
					C = Cand;
					CLat = LatTry[l];
					bFound = true;
				}
			}
		}
		if (!bFound)
		{
			return;
		}
		B.Claim(C, HalfLen);
		const FVector X3 = To3(Ax);
		const float DeckZ = WZ + 700.f;
		const int32 MaxLevels = FMath::Clamp(FMath::FloorToInt((LipZ - 600.f - DeckZ) / 259.f), 0, 4);
		const float Dim = B.Ctx.bNight ? 0.7f : 1.f;
		const FLinearColor Hull = FLinearColor(0.05f, 0.012f, 0.01f);
		const FLinearColor White = FLinearColor(0.5f, 0.5f, 0.52f) * Dim;

		// Hull, bow (a diamond makes the point), boot-top stripe, deck.
		B.Paint(Hull, SPM::Dark, To3(C + Ax * 700.f, WZ + 150.f), X3, Up, FVector(2.f * HalfLen - 1400.f, 2.f * HalfBeam, 1100.f));
		B.Paint(Hull, SPM::Dark, To3(C - Ax * (HalfLen - 1400.f), WZ + 150.f), X3.RotateAngleAxis(45.f, Up), Up, FVector(1556.f, 1556.f, 1100.f));
		B.Paint(FLinearColor(0.25f, 0.02f, 0.015f), SPM::Crane, To3(C + Ax * 700.f, WZ + 40.f), X3, Up, FVector(2.f * HalfLen - 1400.f, 2.f * HalfBeam + 14.f, 120.f));
		B.Paint(FLinearColor(0.08f, 0.08f, 0.09f), SPM::Concrete, To3(C + Ax * 400.f, DeckZ + 10.f), X3, Up, FVector(2.f * HalfLen - 1800.f, 2.f * HalfBeam - 40.f, 30.f));

		// Bridge house at the stern, windows facing the bow.
		const FVector2D Stern = C + Ax * (HalfLen - 2000.f);
		const float SternLat = CLat + HalfLen - 2000.f;
		const float BridgeH = 1500.f;
		B.Paint(White, SPM::Concrete, To3(Stern, DeckZ + BridgeH * 0.5f), X3, Up, FVector(1500.f, 1900.f, BridgeH));
		B.Paint(White, SPM::Concrete, To3(Stern - Ax * 300.f, DeckZ + BridgeH - 60.f), X3, Up, FVector(700.f, 2500.f, 120.f));
		B.Box(SPM::GlowWhite, To3(Stern - Ax * 756.f, DeckZ + BridgeH - 260.f), X3, Up, FVector(12.f, 1700.f, 110.f));
		B.Box(SPM::GlowWhite, To3(Stern - Ax * 756.f, DeckZ + BridgeH - 650.f), X3, Up, FVector(12.f, 1500.f, 70.f));
		if (SternLat > FL.HalfWidth + 3000.f)
		{
			// Funnel and mast only where they cannot reach into the jump's sight line.
			B.Paint(FLinearColor(0.03f, 0.03f, 0.035f), SPM::Dark, To3(Stern + Ax * 450.f, DeckZ + BridgeH + 350.f), X3, Up, FVector(500.f, 600.f, 700.f));
			B.Box(SPM::GlowSecondary, To3(Stern + Ax * 450.f, DeckZ + BridgeH + 520.f), X3, Up, FVector(510.f, 610.f, 50.f));
			B.Cyl(SPM::Dark, To3(Stern - Ax * 100.f, DeckZ + BridgeH + 400.f), Up, 30.f, 800.f);
			B.Cyl(SPM::Beacon, To3(Stern - Ax * 100.f, DeckZ + BridgeH + 830.f), Up, 50.f, 50.f);
		}

		// Container stacks (one box per stack column).
		if (MaxLevels > 0)
		{
			const FLinearColor Palette[6] = {
				FLinearColor(0.36f, 0.04f, 0.03f) * Dim, FLinearColor(0.03f, 0.12f, 0.32f) * Dim, FLinearColor(0.05f, 0.2f, 0.08f) * Dim,
				FLinearColor(0.45f, 0.3f, 0.03f) * Dim, FLinearColor(0.2f, 0.2f, 0.22f) * Dim, FLinearColor(0.45f, 0.12f, 0.02f) * Dim };
			for (float A = -HalfLen + 2700.f; A < HalfLen - 3700.f; A += 1250.f)
			{
				for (int32 r = 0; r < 8; ++r)
				{
					if (B.Rng.FRand() < 0.08f)
					{
						continue;
					}
					const int32 Levels = B.Rng.RandRange(FMath::Max(1, MaxLevels - 2), MaxLevels);
					const FVector2D P = C + Ax * A + FL.Fwd2D * ((r - 3.5f) * 262.f);
					B.Paint(Palette[B.Rng.RandRange(0, 5)], SPM::Crane, To3(P, DeckZ + 25.f + Levels * 129.5f), X3, Up,
						FVector(1220.f, 244.f, Levels * 259.f - 6.f), false, 150000.f);
				}
			}
		}
		// Deck floods and a warm work light over the stacks.
		for (int32 k = 0; k < 4; ++k)
		{
			const FVector2D P = C + Ax * (-HalfLen + 2400.f + k * 3000.f) + FL.Fwd2D * (HalfBeam - 60.f);
			B.Cyl(SPM::Dark, To3(P, DeckZ + 300.f), Up, 16.f, 600.f);
			B.Box(SPM::Lamp, To3(P, DeckZ + 610.f) - To3(FL.Fwd2D) * 30.f, To3(-FL.Fwd2D), Up, FVector(14.f, 120.f, 60.f));
		}
		B.Light(To3(C, DeckZ + 1600.f), FLinearColor(1.f, 0.82f, 0.6f), 6000.f, 4500.f);
		B.Light(To3(Stern, DeckZ + BridgeH + 300.f), FLinearColor(0.9f, 0.95f, 1.f), 3500.f, 2600.f);
	}


	/** True when a rectangle is dry land, clear of every road by Margin and claimed by nobody (5 m probe grid). */
	bool AreaFree(FB& B, const FVector2D& C, const FVector2D& Ax, float HalfX, float HalfY, float Margin)
	{
		if (!B.Query || !B.Clear(C, Ax, HalfX, HalfY, Margin))
		{
			return false;
		}
		const FVector2D Ay(-Ax.Y, Ax.X);
		const int32 NX = FMath::Max(1, FMath::CeilToInt(HalfX / 500.f));
		const int32 NY = FMath::Max(1, FMath::CeilToInt(HalfY / 500.f));
		for (int32 i = -NX; i <= NX; ++i)
		{
			for (int32 j = -NY; j <= NY; ++j)
			{
				const FVector2D P = C + Ax * (HalfX * i / NX) + Ay * (HalfY * j / NY);
				if (B.Query->IsOccupied(P) || B.Query->InWater(P, 0.f))
				{
					return false;
				}
			}
		}
		return true;
	}

	/** Marks every occupancy cell of a rectangle (one TryOccupy per 5 m probe: overlapping big circles would fail). */
	void ClaimRect(FB& B, const FVector2D& C, const FVector2D& Ax, float HalfX, float HalfY)
	{
		if (!B.Query)
		{
			return;
		}
		const FVector2D Ay(-Ax.Y, Ax.X);
		for (float X = -HalfX; X <= HalfX + 1.f; X += 500.f)
		{
			for (float Y = -HalfY; Y <= HalfY + 1.f; Y += 500.f)
			{
				B.Query->TryOccupy(C + Ax * X + Ay * Y, 1.f);
			}
		}
	}

	/** A flat 2D unit vector from a transform's local X. */
	inline FVector2D Flat2D(const FTransform& X)
	{
		const FVector F = X.GetRotation().GetForwardVector();
		return FVector2D(F.X, F.Y).GetSafeNormal();
	}

	/** Verification gate across a road at D (HalfZ above the surface, centred HalfZ up). */
	void RoadProbe(FB& B, const FString& Label, int32 Road, float D, float HalfZ, float Lift = 0.f)
	{
		const FFrame F = B.Frame(Road, D);
		B.Probe(Label, FTransform(FRotator(0.f, YawX(F.Fwd2D), 0.f), F.At(0.f, Lift + HalfZ)), FVector(150.f, F.HalfWidth + 100.f, HalfZ));
	}

	// ============================================================================================ pieces

	/**
	 * The start as a street circuit: pit garages with crews and a hospitality deck on the left, the pit wall in front of them, team
	 * tents, a transporter, marshals, barriers with photographers, and concrete under all of it. The light of its lamps is baked
	 * into the meshes (Game/SourceArt/HarborLine/build_paddock.py), so nothing here adds a light.
	 */
	void StartPaddock(FB& B, float Edge)
	{
		const FName Pit(TEXT("SM_City_PitRow_22"));
		if (!B.HasNamed(Pit))
		{
			return;
		}
		const FLinearColor Flood(0.90f, 0.95f, 1.f);
		int32 Placed = 0;
		// Front (+Y) toward the road, Beyond = distance of the pivot from the wall.
		auto Put = [&](const TCHAR* Name, float D, int32 S, float Beyond, float Fill, float Cull, bool bShadow, float Turn = 0.f)
		{
			const FFrame F = B.MainFrame(D);
			const FVector2D P = F.At2D(S * (Edge + Beyond));
			if (B.Query->InWater(P, 100.f))
			{
				return;
			}
			FApexSetPieceOpts O;
			O.bShadow = bShadow;
			O.bLumen = false;
			O.CullDistance = Cull;
			O.Tint = Flood;
			O.Intensity = Fill;
			Placed += B.Named(FName(Name), FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(-F.Right2D * (float)S) + Turn, 0.f), To3(P, B.Ground(P))), O) ? 1 : 0;
		};
		// The shopfronts begin 25 m past the line: everything stands before that.
		for (float D = -4500.f; D <= 1900.f; D += 1000.f)
		{
			Put(TEXT("SM_City_Apron_10"), D, -1, 530.f, 0.60f, 40000.f, false);
			Put(TEXT("SM_City_Apron_10"), D, -1, 1530.f, 0.40f, 40000.f, false);
			Put(TEXT("SM_City_Apron_10"), D, 1, 530.f, 0.50f, 40000.f, false);
			Put(TEXT("SM_City_Apron_10"), D, 1, 1530.f, 0.40f, 40000.f, false);
		}
		// Left: garages from the grid to the line, a tent and the marshals past them.
		Put(TEXT("SM_City_PitRow_22"), -2600.f, -1, 960.f, 0.45f, 90000.f, true);
		Put(TEXT("SM_City_PitRow_22"), -380.f, -1, 960.f, 0.45f, 90000.f, true);
		for (float D = -3300.f; D < 700.f; D += 1000.f)
		{
			Put(TEXT("SM_City_PitWall_10"), D, -1, 110.f, 0.50f, 40000.f, false);
		}
		Put(TEXT("SM_City_TeamTent"), 1480.f, -1, 820.f, 0.50f, 50000.f, true);
		Put(TEXT("SM_City_TyreStacks"), 1020.f, -1, 420.f, 0.50f, 25000.f, false);
		Put(TEXT("SM_City_MarshalPost"), 1500.f, -1, 130.f, 0.55f, 40000.f, false);
		// Right: low enough for the intro camera to pass over.
		for (float D = -3400.f; D < 0.f; D += 1000.f)
		{
			Put(TEXT("SM_City_BarrierRow_10"), D, 1, 70.f, 0.55f, 30000.f, false);
		}
		Put(TEXT("SM_City_MarshalPost"), 500.f, 1, 130.f, 0.55f, 40000.f, false);
		Put(TEXT("SM_City_BarrierRow_10"), 1500.f, 1, 70.f, 0.55f, 30000.f, false);
		Put(TEXT("SM_City_ServiceVan"), -3600.f, 1, 560.f, 0.55f, 40000.f, true);
		Put(TEXT("SM_City_TyreStacks"), -2700.f, 1, 600.f, 0.50f, 25000.f, false);
		Put(TEXT("SM_City_TeamTent_B"), -1700.f, 1, 820.f, 0.50f, 50000.f, true);
		Put(TEXT("SM_City_TeamTent"), -1020.f, 1, 820.f, 0.50f, 50000.f, true);
		Put(TEXT("SM_City_Transporter"), 900.f, 1, 1050.f, 0.55f, 60000.f, true);
		const FFrame F0 = B.MainFrame(0.f);
		UE_LOG(LogApex, Log, TEXT("ApexCity: paddock %d pieces; wall %.0f cm from the centre, ground %.0f / %.0f / %.0f under a road at %.0f"), Placed, Edge,
			B.Ground(F0.At2D(-(Edge + 150.f))), B.Ground(F0.At2D(-(Edge + 960.f))), B.Ground(F0.At2D(-(Edge + 1700.f))), (float)F0.Loc.Z);
	}

	bool StartPlaza(FB& B)
	{
		const FApexTrackLayout& L = *B.Layout;
		if (L.Points.Num() < 3)
		{
			return false;
		}
		const FVector Up = UpV();
		const FFrame F0 = B.MainFrame(0.f);
		const float Edge = F0.HalfWidth + B.Wall;
		// 16:9 hologram ads over the plaza 40 m past the line (before the plaza claims below take the ground), toed 30
		// degrees toward the grid; they read from the start and from the boulevard behind.
		for (int32 S = -1; S <= 1; S += 2)
		{
			const FFrame Fh = B.MainFrame(4000.f + (S > 0 ? 0.f : 1200.f));
			HoloCard(B, Fh.At2D(S * (Edge + 1500.f)), FacingTraffic(Fh, (float)S, 30.f), false);
		}
		for (int32 S = -1; S <= 1; S += 2)
		{
			for (float D = -15000.f; D <= 6000.f; D += 2000.f)
			{
				B.Claim(B.MainFrame(D).At2D(S * (Edge + 1100.f)), 1000.f);
			}
		}

		// Start / finish gantry (the track skips its procedural arches when this mesh exists), with lights that work.
		if (ApexWorldFlags::UseImportedStartGantry(B.Track))
		{
			B.StartGantry(FTransform(FRotator(0.f, YawX(F0.Fwd2D), 0.f), F0.Loc));
		}

		// Timing arch 60 m past the first boost pad.
		const int32 P1 = FApexSetPieces::ResolvePoint(L, 1, EApexTrackFlag::BoostPad);
		if (P1 != INDEX_NONE)
		{
			const FFrame FT = B.MainFrame(B.MainD(P1) + 6000.f);
			FApexSetPieceOpts O;
			O.bCollision = true;
			if (!B.Piece(EApexPiece::TimingArch, FTransform(FRotator(0.f, YawX(FT.Fwd2D), 0.f), FT.Loc), O))
			{
				const float Lat = FT.HalfWidth + B.Wall + 160.f;
				const FVector Fw = FT.Flat();
				for (int32 S = -1; S <= 1; S += 2)
				{
					B.Box(SPM::Dark, FT.At(S * Lat, 450.f), Fw, Up, FVector(110.f, 110.f, 960.f), true);
					B.Box(SPM::GlowSecondary, FT.At(S * (Lat - 58.f), 450.f), Fw, Up, FVector(60.f, 8.f, 860.f));
				}
				B.Box(SPM::Dark, FT.At(0.f, 940.f), Fw, Up, FVector(90.f, 2.f * Lat + 110.f, 120.f));
				B.Box(SPM::GlowPrimary, FT.At(0.f, 940.f) - Fw * 48.f, Fw, Up, FVector(6.f, 2.f * Lat - 200.f, 40.f));
				B.Box(SPM::GlowPrimary, FT.At(0.f, 940.f) + Fw * 48.f, Fw, Up, FVector(6.f, 2.f * Lat - 200.f, 40.f));
			}
			B.Light(FT.At(0.f, 850.f), L.Theme.GlowPrimary, 4000.f, 3000.f);
		}

		// Grandstands: 20 m modules from D -40 to -120 m, front face 6 m beyond the wall. The right-hand one at the grid stays
		// out: the intro camera swings through there, and the pit lane is what it looks at.
		const float Setback = Edge + 600.f;
		for (int32 S = -1; S <= 1; S += 2)
		{
			for (int32 k = S > 0 ? 1 : 0; k < 4; ++k)
			{
				B.GrandstandModule(B.MainFrame(-5000.f - 2000.f * k), (float)S, Setback, k + (S > 0 ? 4 : 0));
			}
			// Standing crowd along the fence in front of the stands (D -40 .. -135 m).
			const FFrame FC = B.MainFrame(-8800.f);
			const FVector2D Front = FC.At2D(S * (Edge + 150.f));
			B.Crowd(To3(Front, B.Ground(Front)), -FC.Right2D * (float)S, 9400.f, 350.f, 64, 8000.f);
			B.FenceRun(0, -15000.f, S > 0 ? -4000.f : -3900.f, (float)S);
		}
		StartPaddock(B, Edge);

		// Two giant screens at D -215 m facing the cars that come off the boulevard, toed 20 degrees.
		for (int32 S = -1; S <= 1; S += 2)
		{
			const FFrame FBd = B.MainFrame(-21500.f);
			const FVector2D Base = FBd.At2D(S * (Edge + 2600.f));
			B.GiantBillboard(Base, B.Ground(Base), FacingTraffic(FBd, (float)S, 20.f), S > 0 ? 0 : 1);
		}

		// Holo ad pillars along the plaza.
		const float PillarD[2] = { 6400.f, -15000.f };
		for (int32 S = -1; S <= 1; S += 2)
		{
			for (float D : PillarD)
			{
				const FFrame Fp = B.MainFrame(D);
				const FVector2D P = Fp.At2D(S * (Edge + 300.f));
				const float Z = B.Ground(P);
				FApexSetPieceOpts O;
				O.CullDistance = 60000.f;
				O.Phase = B.Rng.FRandRange(0.f, 10.f);
				if (!B.Named(FName(TEXT("SM_Prop_HoloAdPillar")), FTransform(FRotator(0.f, YawX(-Fp.Right2D * (float)S), 0.f), To3(P, Z)), O))
				{
					B.Cyl(SPM::Dark, To3(P, Z + 50.f), Up, 150.f, 100.f);
					B.Cyl(S > 0 ? SPM::GlowPrimary : SPM::GlowSecondary, To3(P, Z + 260.f), Up, 90.f, 320.f);
					B.Cyl(SPM::Dark, To3(P, Z + 440.f), Up, 150.f, 40.f);
				}
				B.Light(To3(P, Z + 300.f), S > 0 ? L.Theme.GlowPrimary : L.Theme.GlowSecondary, 1000.f, 1800.f);
			}
		}

		// Floodlight masts just outside the grandstand span; the pair at the grid stands where the intro camera does not look through it.
		for (int32 S = -1; S <= 1; S += 2)
		{
			for (float D : { S > 0 ? 2100.f : 1950.f, -14000.f })
			{
				const FFrame Fm = B.MainFrame(D);
				B.FloodMast(Fm.At2D(S * (Edge + 420.f)), 2400.f, (-Fm.Right2D * (float)S + Fm.Fwd2D * (D > 0.f ? -0.9f : 0.2f)), FLinearColor(0.85f, 0.9f, 1.f));
			}
		}
		return true;
	}


	/**
	 * ROOFTOP LEAP on the expressway jump (point 9): SM_SP_Rooftop_Takeoff with its kicker lip on the track's lip,
	 * SM_SP_Rooftop_Landing + _Runout on the landing edge (42 m gap), both decks fitted onto the ribbon. A speed-floor
	 * pad on roof A tops every car (AI included) up to 165 km/h before the ramp; a launch governor over the lip holds
	 * the climb to 6.5 deg and the flight to 300 km/h.
	 * False when the meshes are missing: the severed bridge span is built instead.
	 */
	bool RooftopLeap(FB& B)
	{
		const FName NTake(TEXT("SM_SP_Rooftop_Takeoff"));
		const FName NLand(TEXT("SM_SP_Rooftop_Landing"));
		const FName NRun(TEXT("SM_SP_Rooftop_Runout"));
		if (!B.HasNamed(NTake) || !B.HasNamed(NLand))
		{
			return false;
		}
		const FApexTrackLayout& L = *B.Layout;
		const int32 P = FApexSetPieces::ResolvePoint(L, 9, EApexTrackFlag::BigJump);
		if (P == INDEX_NONE)
		{
			return false;
		}
		const float DLip = B.MainD(P);
		const FApexTrackFeature* J = B.FindFeature((uint8)EApexTrackFeatureType::BigJump, 0, DLip, 600.f);
		if (!J)
		{
			return false;
		}
		const float Gap = J->Gap > 0.f ? J->Gap : 4200.f;
		const FFrame FL = B.MainFrame(DLip);
		const float LipZ = (float)FL.Loc.Z + J->Height;
		const FLinearColor Cyan = L.Theme.GlowPrimary;
		const FLinearColor Magenta = L.Theme.GlowSecondary;

		FApexSetPieceOpts Deck;
		Deck.bCollision = true;
		Deck.bDrivable = true;

		// Building A: kicker lip (local X 5400) on the track's lip, roof deck 1 cm over the ribbon crown.
		const float DA0 = DLip - 5400.f;
		const FTransform XA = B.DeckOnRoad(0, DA0, DLip, 0.f, 760.f);
		B.Named(NTake, XA, Deck);
		// The ramp itself: steel plates on a frame, 6 m of it before the kicker, lit by its own work lamps (HarborRoof/build_ramp.py).
		const FLinearColor Sodium(1.f, 0.68f, 0.38f);
		FApexSetPieceOpts Steel;
		Steel.bLumen = false;
		Steel.Tint = FLinearColor(1.f, 0.80f, 0.58f);
		Steel.Intensity = 0.24f;
		Steel.CullDistance = 60000.f;
		B.Named(FName(TEXT("SM_City_JumpRamp")), XA, Steel);
		FApexSetPieceOpts Dress;
		Dress.bCollision = true;
		Dress.CullDistance = 80000.f;
		B.Named(FName(TEXT("SM_SP_Rooftop_GapDressing")), XA, Dress);

		// Building B (and the 440 m runout sky deck, B-local X 100..540 m): B's gap edge on the track's landing edge.
		// The deck's `exit` (B-local X 540 m) is layout point 12, the last point of the straight (asset f33705d moved
		// it +220 m; the layout's lip, sweeper and corner moved with it).
		const float DB0 = DLip + Gap;
		const bool bRunout = B.HasNamed(NRun);
		const float LenB = bRunout ? 54000.f : 10000.f;
		const FTransform XB = B.DeckOnRoad(0, DB0, DB0 + LenB, 0.f, 860.f);
		B.Named(NLand, XB, Deck);
		B.Named(FName(TEXT("SM_City_LandRamp")), XB, Steel);
		FApexSetPieceOpts Tower;
		Tower.CullDistance = 120000.f;
		B.Named(FName(TEXT("SM_SP_Rooftop_Tower")), XB, Tower);   // sign pylons and water tower (Game/SourceArt/HarborRoof)
		if (bRunout)
		{
			B.Named(NRun, XB, Deck);
		}
		{
			// Fit check: how far the ribbon's centre line strays from the straight deck (B-local Y) and how far below
			// the deck top it runs, roof to `exit`.
			float MaxLat = 0.f, MinDz = 1.e9f, MaxDz = -1.e9f;
			for (float D = DB0; D <= DB0 + LenB + 1.f; D += 1000.f)
			{
				const FVector Lc = XB.InverseTransformPosition(B.Track->GetRoadTransform(0, D).GetLocation());
				MaxLat = FMath::Max(MaxLat, FMath::Abs((float)Lc.Y));
				MinDz = FMath::Min(MinDz, (float)Lc.Z);
				MaxDz = FMath::Max(MaxDz, (float)Lc.Z);
			}
			UE_LOG(LogApex, Log, TEXT("ApexSetPieces: rooftop B deck %.0f m on the ribbon: centre line within %.0f cm laterally, ribbon %.0f..%.0f cm under the deck pivot."),
				LenB / 100.f, MaxLat, -MaxDz, -MinDz);
		}
		const FVector2D AxA = Flat2D(XA);
		const FVector2D AxB = Flat2D(XB);
		const FVector2D A0(XA.GetLocation().X, XA.GetLocation().Y);
		const FVector2D B0(XB.GetLocation().X, XB.GetLocation().Y);
		ClaimRect(B, A0 + AxA * 2800.f, AxA, 3000.f, 2000.f);
		ClaimRect(B, A0 + AxA * 7600.f, AxA, 2000.f, 2000.f);
		ClaimRect(B, B0 + AxB * 5000.f, AxB, 5200.f, 2400.f);
		if (bRunout)
		{
			ClaimRect(B, B0 + AxB * 32000.f, AxB, 22000.f, 1200.f);
		}

		// Speed floor pad 39 m before the lip (A-local X 15, flat roof, just ahead of the ramp): chevrons; slower cars
		// are topped up to 165 km/h (MANIFEST minimum 115). No upper trim any more: it slowed the player down on the
		// run-up, and the launch governor below already caps the flight at 300 km/h. The cars leave the lip at ~20 deg (suspension rebound off the ramp's curvature), not 10: a launch
		// governor over the lip holds airborne cars to 8 deg and 300 km/h. At 11.5 deg (run spc_h4) every jumper hit the
		// hotel sign's hull (B-local X 82, 22 m up, ~124 m past the lip, 0.85 g air gravity); at 8 deg / 300 km/h the
		// car is ~14 m above B's deck there and lands ~270 m past the lip (runout ends 582 m past it); 165 km/h lands ~100 m.
		{
			const FTransform XP = B.Track->GetRoadTransform(0, DLip - 3900.f);
			const FTransform XPad(XP.GetRotation(), XP.GetLocation() + XP.GetRotation().GetUpVector() * 9.f);
			if (AApexBoostPad* Pad = B.SpeedPad(XPad, 1300.f, 900.f, 165.f, Cyan))
			{
				Pad->ExtraSpeedKmh = 0.f;
				Pad->MaxExitSpeedKmh = 0.f;
			}
			const FTransform XG(FRotator(0.f, YawX(FL.Fwd2D), 0.f), To3(B.MainFrame(DLip + 300.f).At2D(0.f), LipZ + 150.f));
			// 8.5 deg / 300 km/h (was 6.5 deg): the hotel sign's hull now sits 33 m above B's deck (was 22 m), so the sign
			// no longer limits the climb (rooftop_jump.json: 10 deg arcs clear it by >= 11.8 m). The runout's EXIT gantry
			// used to (B-local X 306 m: in game 10 deg / 320 km/h carried 354-373 m and one car flew into it, run rimp_hb);
			// it now stands at B-local X 526 m, 568 m past the lip, past every margin-model landing (14 deg / 324 km/h:
			// 514 m). Kept at 8.5 deg / 300 km/h anyway: it lands ~280 m past the lip, mid-deck, and the hotel sign's
			// clearance and the touchdown loads stay where they were tuned.
			B.Governor(TEXT("rooftop"), XG, FVector(450.f, FL.HalfWidth + 100.f, 450.f), 8.5f, 300.f);
		}

		// Checkpoint ring over the gap, 21 m past the lip, 4 m above it (the 165-324 km/h arcs pass 2.5-3.4 m up).
		const FVector RingC = To3(B.MainFrame(DLip + 2100.f).At2D(0.f), LipZ + 400.f);
		B.HoloRing(RingC, FL.Fwd2D, 1.f, 0.f, 18.f, nullptr, SPM::GlowPrimary);
		B.Light(RingC, FMath::Lerp(Cyan, FLinearColor::White, 0.6f), 2500.f, 3000.f);
		B.Light(XA.TransformPosition(FVector(3300.f, 0.f, 800.f)), FLinearColor(1.f, 0.84f, 0.64f), 4000.f, 3000.f);
		// The roof and the sky deck are lit like roofs are: sodium floods, a lamp under the water tower, the hotel sign's own pink.
		B.Light(XB.TransformPosition(FVector(1500.f, 0.f, 800.f)), Sodium, 4500.f, 3200.f);
		B.Light(XB.TransformPosition(FVector(6600.f, -1150.f, 330.f)), Sodium, 1800.f, 1500.f);
		B.Light(XB.TransformPosition(FVector(7600.f, 0.f, 1000.f)), FMath::Lerp(Magenta, FLinearColor::White, 0.45f), 1100.f, 2200.f);
		for (float X = 12000.f; X < LenB; X += 9000.f)
		{
			B.Light(XB.TransformPosition(FVector(X, 0.f, 900.f)), Sodium, 3000.f, 2500.f);
		}

		// Hazard boards on the wall tops 40 m before the roof.
		const FFrame Fa = B.MainFrame(DA0 - 4000.f);
		for (int32 S = -1; S <= 1; S += 2)
		{
			B.TrafficSign(EApexPiece::HazardBoard, B.Roadside(Fa, (float)S, 200.f), Fa.Fwd2D, 0.f, SPM::GlowAccent, 0);
		}

		// Verification gates (log only with -ApexAutoplay / -ApexSetPieceLog).
		RoadProbe(B, TEXT("rooftop.lip"), 0, DLip - 200.f, 500.f);
		RoadProbe(B, TEXT("rooftop.landing"), 0, DB0 + 6000.f, 900.f);
		RoadProbe(B, TEXT("rooftop.exit"), 0, DB0 + LenB + 1000.f, 500.f);
		return true;
	}

	bool SeveredSpan(FB& B)
	{
		const FApexTrackLayout& L = *B.Layout;
		const int32 P = FApexSetPieces::ResolvePoint(L, 9, EApexTrackFlag::BigJump);
		if (P == INDEX_NONE)
		{
			return false;
		}
		const float DLip = B.MainD(P);
		const FApexTrackFeature* J = B.FindFeature((uint8)EApexTrackFeatureType::BigJump, 0, DLip, 600.f);
		if (!J)
		{
			return false;
		}
		const FVector Up = UpV();
		const float Gap = J->Gap > 0.f ? J->Gap : 6000.f;
		const FFrame FL = B.MainFrame(DLip);
		const float LipZ = (float)FL.Loc.Z + J->Height;
		const FLinearColor Cyan = L.Theme.GlowPrimary;
		B.Claim(FL.At2D(0.f, Gap * 0.5f), Gap * 0.5f + 2000.f);

		// 1. A-pylon pair, one each side of the gap, both outside the flight envelope (before the ramp, after the landing).
		const float PylonD[2] = { DLip - J->Length - 1800.f, DLip + Gap + J->LandingLength + 1500.f };
		for (int32 End = 0; End < 2; ++End)
		{
			const FFrame FP = B.MainFrame(PylonD[End]);
			const float DeckP = (float)FP.Loc.Z;
			const float FootLat = FP.HalfWidth + 800.f;
			const FVector Fp = FP.Flat();
			const FVector Rp = FP.FlatRight();
			const FVector ApexP = FP.At(0.f, 7000.f);
			B.Claim(FP.At2D(0.f), FootLat + 700.f);
			for (int32 S = -1; S <= 1; S += 2)
			{
				const FVector2D Foot2 = FP.At2D(S * FootLat);
				const float BaseZ = B.Query->InWater(Foot2, 0.f) ? B.Query->GetWaterZ() - 300.f : B.Ground(Foot2) - 100.f;
				const FVector Foot = To3(Foot2, DeckP - 200.f);
				const FVector Top = ApexP + Rp * (S * 220.f) - Up * 200.f;
				const FVector In = -Rp * (float)S;
				B.Box(SPM::Concrete, To3(Foot2, (BaseZ + DeckP - 200.f) * 0.5f), Fp, Up, FVector(380.f, 380.f, DeckP - 200.f - BaseZ));
				B.Beam(SPM::Concrete, Foot, Top, 300.f);
				B.Beam(SPM::GlowPrimary, Foot + In * 165.f + Up * 300.f, Top + In * 165.f - Up * 600.f, 18.f);
				B.Light(FP.At(S * (FP.HalfWidth + 300.f), 600.f), Cyan, 5000.f, 3500.f);
			}
			B.Beam(SPM::Concrete, FP.At(-FootLat, -350.f), FP.At(FootLat, -350.f), 280.f);
			// Upper crossbeam where the legs pass 42 m (well above the envelope).
			const float T = (4200.f + 200.f) / 7000.f;
			const float CrossLat = FootLat + (220.f - FootLat) * T;
			B.Beam(SPM::Concrete, FP.At(-CrossLat, 4200.f), FP.At(CrossLat, 4200.f), 220.f);
			B.Box(SPM::GlowSecondary, FP.At(0.f, 4200.f) - Fp * (End == 0 ? 115.f : -115.f), Rp, Up, FVector(2.f * CrossLat - 200.f, 10.f, 22.f));
			B.Box(SPM::Concrete, ApexP + Up * 100.f, Fp, Up, FVector(520.f, 760.f, 600.f));
			B.Box(SPM::GlowSecondary, ApexP + Up * 250.f, Fp, Up, FVector(540.f, 780.f, 40.f));
			B.Cyl(SPM::Beacon, ApexP + Up * 480.f, Up, 90.f, 90.f);

			// Stays: four back-stays per plane, one intact front stay, two snapped ones dangling toward the gap.
			const float Away = End == 0 ? -1.f : 1.f;
			for (int32 S = -1; S <= 1; S += 2)
			{
				const FVector Anchor0 = ApexP + Rp * (S * 200.f) - Up * 100.f;
				for (int32 k = 1; k <= 4; ++k)
				{
					const FFrame Fa = B.MainFrame(PylonD[End] + Away * 1600.f * k);
					Stay(B, Anchor0, Fa.At(S * (Fa.HalfWidth + 60.f), 80.f));
				}
				const FFrame Fi = B.MainFrame(PylonD[End] - Away * 1600.f);
				Stay(B, Anchor0, Fi.At(S * (Fi.HalfWidth + 60.f), 80.f));
				for (int32 k = 2; k <= 3; ++k)
				{
					const FFrame Ft = B.MainFrame(PylonD[End] - Away * 1600.f * k);
					const FVector Broken = FMath::Lerp(Anchor0, Ft.At(S * (Ft.HalfWidth + 60.f), 80.f), 0.45f + 0.1f * k);
					Stay(B, Anchor0, Broken);
					B.Beam(SPM::Dark, Broken, Broken - Up * (700.f + 300.f * k) - Fp * (Away * 120.f), 10.f);
					B.Cyl(SPM::Beacon, Broken, Up, 30.f, 30.f);
				}
			}
		}

		// 2. Snapped deck ends hanging below the lip and the landing edge.
		BrokenEdge(B, FL, 1.f);
		BrokenEdge(B, B.MainFrame(DLip + Gap), -1.f);

		// 3. Spinning checkpoint ring over the gap, 30 m past the lip, centred 7 m above the lip.
		const FVector RingC = To3(B.MainFrame(DLip + 3000.f).At2D(0.f), LipZ + 700.f);
		B.HoloRing(RingC, FL.Fwd2D, 1.f, 0.f, 18.f, nullptr, SPM::GlowPrimary);
		B.Light(RingC, Cyan, 6000.f, 4000.f);

		// 4. Hazard beacons on the wall tops at the lip and at the landing edge (catch fences there).
		const float EdgeD[2] = { DLip, DLip + Gap };
		const float EdgeH[2] = { 135.f, 375.f };
		for (int32 e = 0; e < 2; ++e)
		{
			const FFrame Fh = B.MainFrame(EdgeD[e]);
			for (int32 S = -1; S <= 1; S += 2)
			{
				const FVector Pb = Fh.At(S * (Fh.HalfWidth + B.Wall * 0.5f), EdgeH[e]);
				B.Cyl(SPM::Beacon, Pb, Up, 45.f, 55.f);
				B.Box(SPM::GlowAccent, Pb - Up * 40.f - Fh.Flat() * (e == 0 ? 200.f : -200.f), Fh.Flat(), Up, FVector(400.f, 50.f, 12.f));
				B.Light(Pb + Up * 120.f, L.Theme.GlowAccent, 3000.f, 2200.f);
			}
		}

		// 5. Hazard boards on the wall tops before the ramp.
		const FFrame Fa = B.MainFrame(DLip - J->Length - 6000.f);
		for (int32 S = -1; S <= 1; S += 2)
		{
			B.TrafficSign(EApexPiece::HazardBoard, B.Roadside(Fa, (float)S, 200.f), Fa.Fwd2D, 0.f, SPM::GlowAccent, 0);
		}

		// 6. The moored container ship the jumpers fly over.
		Ship(B, FL, Gap, LipZ);

		// 7. Giant screen on the landing pier, 150 m on, on the outside of the next corner, facing the jumper.
		const float DB = DLip + Gap + 15000.f;
		const FFrame FBd = B.MainFrame(DB);
		const float Side = OutsideOfTurn(B, DB, DB + 15000.f);
		const FVector2D Base = FBd.At2D(Side * (FBd.HalfWidth + B.Wall + 2600.f));
		B.Claim(Base, 1100.f);
		B.GiantBillboard(Base, (float)FBd.Loc.Z - 300.f, FacingTraffic(FBd, Side, 15.f), 2);
		return true;
	}

	bool StackYard(FB& B)
	{
		const FApexTrackLayout& L = *B.Layout;
		const int32 PS = FApexSetPieces::ResolvePoint(L, 17, EApexTrackFlag::ShortcutStart);
		const int32 PE = FApexSetPieces::ResolvePoint(L, 32, EApexTrackFlag::ShortcutEnd);
		const int32 SR = B.ShortcutRoad(0);
		if (PS == INDEX_NONE || PE == INDEX_NONE || SR == INDEX_NONE || L.Shortcuts.Num() == 0)
		{
			return false;
		}
		const FVector Up = UpV();
		const FApexShortcutLayout& SL = L.Shortcuts[0];
		const float Sd = SL.Side >= 0.f ? 1.f : -1.f;
		const FApexTrackRoad& Road = B.Track->GetRoad(SR);
		const FLinearColor Flood(1.f, 0.74f, 0.46f);     // working yards stand under sodium floods: magenta dyed crane, wall and road alike

		// SHORTCUT sign 120 m before the fork on the shortcut side, facing traffic (arrow toward the fork).
		const FFrame FS = B.MainFrame(B.MainD(PS) - 12000.f);
		const FVector SignBase = B.Roadside(FS, Sd, 250.f);
		B.TrafficSign(EApexPiece::ShortcutSign, SignBase, FS.Fwd2D, Sd > 0.f ? 1.f : 0.f, SPM::GlowAccent, (int32)Sd);
		B.Light(SignBase + Up * 300.f, L.Theme.GlowAccent, 2500.f, 1800.f);

		// The imported yard: channel entry 5 m past SC1, slab fitted onto the 9.6 m shortcut ribbon (SC1..SC3), the
		// gantry crane at its socket straddling the channel. Its tipped-container kicker (lip 5.35 m, 14 deg, centred:
		// the shortcut AI's line) is the shortcut's jump; 150 m of open shortcut follow it.
		float YardD0 = -1.f;
		float YardEndX = 15000.f;   // yard-local X the yard's own dressing reaches (69000 with the runout)
		if (B.HasPiece(EApexPiece::SP_ContainerYard) && SL.Points.IsValidIndex(3))
		{
			YardD0 = B.ShortcutD(0, 1) + 500.f;
			const FTransform XY = B.DeckOnRoad(SR, YardD0, YardD0 + 9980.f, 0.f, 480.f);
			FApexSetPieceOpts O;
			O.bCollision = true;
			O.bDrivable = true;
			B.Piece(EApexPiece::SP_ContainerYard, XY, O);
			const FVector2D AxY = Flat2D(XY);
			const FVector2D Y0(XY.GetLocation().X, XY.GetLocation().Y);
			ClaimRect(B, Y0 + AxY * 4400.f, AxY, 5800.f, 1400.f);
			FApexSetPieceOpts G;
			G.bCollision = true;
			if (B.Piece(EApexPiece::SP_GantryCrane, FTransform(XY.GetRotation(), XY.TransformPosition(FVector(4000.f, 0.f, 0.f))), G))
			{
				ClaimRect(B, Y0 + AxY * 4000.f, AxY, 3200.f, 2200.f);
				B.Light(XY.TransformPosition(FVector(4000.f, 0.f, 1800.f)), Flood, 4200.f, 3500.f);
			}
			// The 530 m ground-level quay runout (yard X 160..690 m, SM_SP_ContainerYard_Runout pivot at yard (16000, 0, 0),
			// yaw 0): its 30 m lane deck lies in the shortcut ribbon's plane (SC0..SC6 are one straight constant-grade
			// line), the exit funnel (runout X 500..526) ends at yard X 690 m, 5 m before SC6, where the 16 m road goes
			// on straight to the rejoin. The mesh only carries the lane deck, so a level concrete quay slab (top 3 cm
			// under the deck, down to the harbor ground) fills the footprint under its stacks, masts, cranes and funnel:
			// 82 m wide to runout X 490 (stacks / crane rails end at 496), 62 m to 500, then 36 m around the funnel, where
			// the main road's basin bend closes in on the right (its edge is ~22 m off the lane at the exit).
			if (B.HasNamed(FName(TEXT("SM_SP_ContainerYard_Runout"))))
			{
				FTransform XR(XY.GetRotation(), XY.TransformPosition(FVector(16000.f, 0.f, 0.f)));
				// The ribbon lies in the yard's plane by layout; lift the deck by whatever the spline still bows above it
				// (the ends of a Catmull-Rom line pick up a few cm from their off-line neighbours) so no road pokes through.
				float RunLift = 0.f;
				float RunLat = 0.f;   // how far the ribbon's centre strays from the deck's centre line (log only)
				for (float D = YardD0 + 16000.f; D <= FMath::Min(YardD0 + 69000.f, Road.Length); D += 250.f)
				{
					const float Hw = B.Frame(SR, D).HalfWidth;
					for (int32 k = -1; k <= 1; ++k)
					{
						const FVector S = XR.InverseTransformPosition(B.Track->GetRoadTransform(SR, D, k * Hw).GetLocation());
						RunLift = FMath::Max(RunLift, (float)S.Z + 1.f);
						if (k == 0)
						{
							RunLat = FMath::Max(RunLat, FMath::Abs((float)S.Y));
						}
					}
				}
				XR.AddToTranslation(XY.GetRotation().GetUpVector() * RunLift);
				FApexSetPieceOpts RO;
				RO.bCollision = true;
				RO.bDrivable = true;
				if (B.Named(FName(TEXT("SM_SP_ContainerYard_Runout")), XR, RO))
				{
					YardEndX = 69000.f;
					const FVector AxX = XY.GetRotation().GetForwardVector();
					const FVector AxZ = XY.GetRotation().GetUpVector();
					float Depth = 300.f;
					for (float X = 16000.f; X <= 69000.f; X += 7500.f)
					{
						const float Hy = X < 65000.f ? 4100.f : 1800.f;
						for (int32 S = -1; S <= 1; ++S)
						{
							const FVector Top = XY.TransformPosition(FVector(X, S * Hy, 0.f));
							Depth = FMath::Max(Depth, (float)Top.Z - B.Ground(FVector2D(Top.X, Top.Y)) + 200.f);
						}
					}
					// Runout-local X spans and half widths (cm) of the slab pieces.
					const float SlabX[4] = { 0.f, 49000.f, 50000.f, 53000.f };
					const float SlabHy[3] = { 4103.f, 3100.f, 1800.f };
					for (int32 k = 0; k < 3; ++k)
					{
						B.Box(SPM::Concrete, XR.TransformPosition(FVector(0.5f * (SlabX[k] + SlabX[k + 1]), 0.f, -3.f - 0.5f * Depth)), AxX, AxZ,
							FVector(SlabX[k + 1] - SlabX[k], 2.f * SlabHy[k], Depth), true);
					}
					ClaimRect(B, Y0 + AxY * 40500.f, AxY, 24500.f, 4600.f);
					ClaimRect(B, Y0 + AxY * 67000.f, AxY, 2000.f, 1800.f);
					for (float X = 22000.f; X < 69000.f; X += 15000.f)
					{
						B.Light(XY.TransformPosition(FVector(X, 0.f, 1400.f)), X < 40000.f ? Flood : FMath::Lerp(L.Theme.GlowAccent, FLinearColor::White, 0.4f), 3400.f, 3500.f);
					}
					// Yard X 620 m, ~40 m before the exit funnel: the governed arcs (13 deg / 300 km/h) land ~400 m out (yard
					// X ~500), so a probe at X 400 m saw the jumpers still >10 m up and never fired.
					B.Probe(TEXT("yard.runout"), FTransform(XY.GetRotation(), XY.TransformPosition(FVector(62000.f, 0.f, 500.f))), FVector(150.f, 1600.f, 500.f));
					RoadProbe(B, TEXT("yard.exit"), SR, YardD0 + 70500.f, 500.f);
					UE_LOG(LogApex, Log, TEXT("ApexSetPieces: container yard runout at yard X 160..690 m (deck lifted %.1f cm over the ribbon, ribbon centre within %.0f cm of the lane), quay slab %.1f m deep"),
						RunLift, RunLat, Depth / 100.f);
				}
			}
			// Chevron pad in the channel (25 m in, nitro top-up only) and a launch governor over the kicker lip. The
			// kicker used to throw cars at ~2x its 14 deg (suspension rebound) into the rejoin walls; the vehicle's air fix
			// brought the climb back to 11-14 deg. With the runout the governor holds 13 deg / 300 km/h (horizontal) and the
			// runout's heading. In game the arcs carry further than the asset's raw model (run rvr: 321 km/h at 14.6 deg
			// landed 504 m past the lip; a car held to 324 km/h at 14.3 deg hit the old exit structure 10 m up, 5.4 s out).
			// The runout is now 530 m (f33705d): with the in-game carry margin (gravity / 1.171) its worst touchdown is yard
			// X 654 m at 14 deg / 324 km/h, short of the funnel (660) and the EXIT gantry (672). Kept at 13 deg / 300 km/h:
			// ~400 m out, ~160 m before the funnel. Without the runout: 6 deg / 270 km/h, aimed at the shortcut ~180 m past the lip.
			{
				const FTransform XP = B.Track->GetRoadTransform(SR, YardD0 + 2500.f);
				const FTransform XPad(XP.GetRotation(), XP.GetLocation() + XP.GetRotation().GetUpVector() * 9.f);
				if (AApexBoostPad* Pad = B.SpeedPad(XPad, 800.f, 900.f, 0.f, L.Theme.GlowSecondary))
				{
					Pad->ExtraSpeedKmh = 0.f;
					Pad->MaxExitSpeedKmh = 0.f;
				}
				const FVector GL = XY.TransformPosition(FVector(10300.f, 0.f, 650.f));
				// 8 deg / 290 km/h still flew ~250 m and put cars off the shortcut or into its dressing (run trk_h1, 2 of 6 yard
				// jumpers); 6 deg / 270 km/h is ~180 m of air with a 2 m lower apex. The governor holds the flight's heading,
				// so aim it at the shortcut ~180 m past the lip, not along the channel: the shortcut bends right after the
				// yard and the channel heading landed every jumper outside its left wall, where they slid along it to the
				// rejoin and wrecked behind the main road's wall (run trk_h3: 4 wrecks at 3096-3133 m).
				if (YardEndX > 20000.f)
				{
					B.Governor(TEXT("yard"), FTransform(FRotator(0.f, YawX(AxY), 0.f), GL), FVector(450.f, 500.f, 450.f), 13.f, 300.f);
				}
				else
				{
					const FVector LandP = B.Track->GetRoadTransform(SR, FMath::Min(YardD0 + 9980.f + 18000.f, Road.Length - 100.f)).GetLocation();
					const FVector2D AimY = FVector2D(LandP.X - GL.X, LandP.Y - GL.Y).GetSafeNormal();
					const FVector2D GovAx = AimY.IsNearlyZero() ? AxY : AimY;
					B.Governor(TEXT("yard"), FTransform(FRotator(0.f, YawX(GovAx), 0.f), GL), FVector(450.f, 500.f, 450.f), 6.f, 270.f);
				}
			}
			B.Light(XY.TransformPosition(FVector(1500.f, 0.f, 900.f)), FLinearColor(1.f, 0.85f, 0.65f), 3500.f, 2800.f);
			B.Light(XY.TransformPosition(FVector(9000.f, 0.f, 900.f)), L.Theme.GlowAccent, 3500.f, 2800.f);
			RoadProbe(B, TEXT("yard.channel"), SR, YardD0 + 1000.f, 500.f);
			RoadProbe(B, TEXT("yard.lip"), SR, YardD0 + 9900.f, 700.f);
			RoadProbe(B, TEXT("yard.after"), SR, YardD0 + 25000.f, 1200.f);
		}
		else if (SL.Points.IsValidIndex(2))
		{
			// No yard mesh: a plated kicker of kit boxes at SC2 (2 m lip over 15 m, 7.6 m wide, collides).
			const float DK = B.ShortcutD(0, 2);
			const FTransform XK = B.DeckOnRoad(SR, DK - 1500.f, DK, 0.f, 380.f);
			const float Pitch = FMath::Atan2(200.f, 1500.f);
			const FVector Ax = XK.GetRotation().GetForwardVector();
			const FVector Az = XK.GetRotation().GetUpVector();
			const FVector RX = Ax * FMath::Cos(Pitch) + Az * FMath::Sin(Pitch);
			const FVector RZ = Az * FMath::Cos(Pitch) - Ax * FMath::Sin(Pitch);
			const float Len = FMath::Sqrt(1500.f * 1500.f + 200.f * 200.f);
			B.Paint(FLinearColor(0.45f, 0.12f, 0.02f), SPM::Crane, XK.GetLocation() + RX * (Len * 0.5f) - RZ * 30.f, RX, RZ, FVector(Len, 760.f, 60.f), true);
			B.Box(SPM::GlowAccent, XK.GetLocation() + Ax * 1500.f + Az * 120.f, Ax, Az, FVector(8.f, 740.f, 120.f));
			RoadProbe(B, TEXT("yard.lip"), SR, DK - 100.f, 600.f);
		}

		// Gantry cranes straddling the shortcut at SC1 and SC4 (a container hangs from the first one), only without the
		// yard mesh.
		TArray<float> CraneD;
		const int32 CraneJ[2] = { 1, 4 };
		for (int32 c = 0; c < 2; ++c)
		{
			if (YardD0 >= 0.f)
			{
				continue;   // the yard's gantry replaces SC1's; SC4's stood in the kicker's flight path (26 m up at 330 km/h)
			}
			const float D = SL.Points.IsValidIndex(CraneJ[c]) ? B.ShortcutD(0, CraneJ[c]) : -1.f;
			if (D < 0.f)
			{
				continue;
			}
			const FFrame F = B.Frame(SR, D);
			CraneD.Add(D);
			B.Claim(F.At2D(0.f), 2200.f);
			bool bDone = false;
			if (B.HasPiece(EApexPiece::SP_GantryCrane))
			{
				bool bLegsClear = true;
				for (int32 A = -1; A <= 1 && bLegsClear; A += 2)
				{
					for (int32 Bb = -1; Bb <= 1 && bLegsClear; Bb += 2)
					{
						bLegsClear = B.Query->RoadClearance(F.At2D(A * 1750.f, Bb * 2500.f), 3000.f) >= 300.f;
					}
				}
				if (bLegsClear)
				{
					FApexSetPieceOpts O;
					O.bCollision = true;
					bDone = B.Piece(EApexPiece::SP_GantryCrane, FTransform(FRotator(0.f, YawX(F.Fwd2D), 0.f), To3(F.At2D(0.f), B.Ground(F.At2D(0.f)))), O);
					if (bDone)
					{
						B.Light(F.At(0.f, 1500.f), Flood, 4200.f, 3500.f);
					}
				}
			}
			if (!bDone)
			{
				B.PortalCrane(F, F.HalfWidth + B.Wall + 300.f, 2200.f, 600.f, SPM::GlowSecondary, c == 0);
			}
		}

		// Container walls lining both sides (stacks with gaps so the yard reads as a yard, not a wall).
		const float DA = FMath::Max(B.ShortcutD(0, 0), 0.f);
		const float DEnd = SL.Points.IsValidIndex(6) ? B.ShortcutD(0, 6) : Road.Length * 0.85f;
		const bool bMeshes = B.HasPiece(EApexPiece::SP_Container40);
		const int32 NumVar = bMeshes && B.Registry ? FMath::Max(1, B.Registry->NumVariants(EApexPiece::SP_Container40)) : 1;
		const float Dim = B.Ctx.bNight ? 0.75f : 1.f;
		const FLinearColor Palette[6] = {
			FLinearColor(0.36f, 0.04f, 0.03f) * Dim, FLinearColor(0.03f, 0.12f, 0.32f) * Dim, FLinearColor(0.05f, 0.2f, 0.08f) * Dim,
			FLinearColor(0.45f, 0.3f, 0.03f) * Dim, FLinearColor(0.2f, 0.2f, 0.22f) * Dim, FLinearColor(0.45f, 0.12f, 0.02f) * Dim };
		for (float D = DA + 600.f; D < DEnd; D += 1350.f)
		{
			bool bNearCrane = false;
			for (float Cd : CraneD)
			{
				bNearCrane |= FMath::Abs(D - Cd) < 1800.f;
			}
			if (bNearCrane || (YardD0 >= 0.f && D > YardD0 - 1500.f && D < YardD0 + YardEndX + 1500.f))
			{
				continue;   // the yard mesh has its own container walls (and needs the landing zone open)
			}
			const FFrame F = B.Frame(SR, D);
			for (int32 S = -1; S <= 1; S += 2)
			{
				if (B.Rng.FRand() < 0.25f / B.Density)
				{
					continue;
				}
				const FVector2D P = F.At2D(S * (F.HalfWidth + B.Wall + 420.f));
				if (!B.Clear(P, F.Fwd2D, 640.f, 140.f, 250.f))
				{
					continue;
				}
				const int32 Levels = B.Rng.RandRange(1, 3);
				const float G = B.Ground(P);
				if (bMeshes)
				{
					for (int32 Lv = 0; Lv < FMath::Min(Levels, 2); ++Lv)
					{
						FApexSetPieceOpts O;
						O.CullDistance = 90000.f;
						const FVector2D J = P + F.Fwd2D * B.Rng.FRandRange(-40.f, 40.f);
						B.Piece(EApexPiece::SP_Container40, FTransform(FRotator(0.f, YawX(F.Fwd2D) + B.Rng.FRandRange(-2.f, 2.f), 0.f), To3(J, G + Lv * 259.f)), O,
							B.Rng.RandRange(0, NumVar - 1));
					}
				}
				else
				{
					B.Paint(Palette[B.Rng.RandRange(0, 5)], SPM::Crane, To3(P, G + Levels * 129.5f - 5.f), F.Flat(), Up, FVector(1220.f, 244.f, Levels * 259.f - 6.f), false, 90000.f);
				}
			}
		}

		// Flood masts, alternating sides, aimed across the shortcut.
		for (int32 k = 0; k < 4; ++k)
		{
			const float DM = DA + (DEnd - DA) * (0.12f + 0.25f * k);
			if (YardD0 >= 0.f && DM > YardD0 - 1500.f && DM < YardD0 + YardEndX + 2000.f)
			{
				continue;
			}
			const FFrame F = B.Frame(SR, DM);
			const float S = (k % 2 == 0) ? 1.f : -1.f;
			const FVector2D P = F.At2D(S * (F.HalfWidth + B.Wall + 900.f));
			if (B.Query->RoadClearance(P, 3000.f) < 500.f)
			{
				continue;
			}
			B.FloodMast(P, 2000.f, -F.Right2D * S + F.Fwd2D * 0.3f, FLinearColor(1.f, 0.85f, 0.65f));
		}

		// Hazard boards 40 m before the yard's entry funnel.
		if (YardD0 >= 0.f)
		{
			const FFrame Fh = B.Frame(SR, YardD0 - 4000.f);
			for (int32 S = -1; S <= 1; S += 2)
			{
				B.TrafficSign(EApexPiece::HazardBoard, B.Roadside(Fh, (float)S, 150.f), Fh.Fwd2D, 0.f, SPM::GlowAccent, 0);
			}
		}
		return true;
	}

	const FApexTrackFeature* CraneLoop(FB& B)
	{
		const int32 P = FApexSetPieces::ResolvePoint(*B.Layout, 24, EApexTrackFlag::BarrelRoll);
		if (P == INDEX_NONE)
		{
			return nullptr;
		}
		const FApexTrackFeature* F = B.FindFeature((uint8)EApexTrackFeatureType::BarrelRoll, 0, B.MainD(P), 600.f);
		if (!F)
		{
			return nullptr;
		}
		B.RollCraneGantry(*F, SPM::GlowSecondary);
		B.RollHoloRing(*F, nullptr, SPM::GlowPrimary);
		return F;
	}

	bool BayTunnel(FB& B)
	{
		const FApexTrackLayout& L = *B.Layout;
		const int32 P0 = FApexSetPieces::ResolvePoint(L, 39, EApexTrackFlag::Tunnel);
		const int32 P1 = FApexSetPieces::ResolvePoint(L, 44, EApexTrackFlag::Tunnel);
		if (P0 == INDEX_NONE || P1 == INDEX_NONE)
		{
			return false;
		}
		// Tunnel zone from the samples (same rule as AApexTrack::BuildFeatures), the one around the flagged points.
		const FApexTrackRoad& R = B.Track->GetRoad(0);
		const int32 N = R.Samples.Num();
		const float Want = (B.MainD(P0) + B.MainD(P1)) * 0.5f;
		float ZA = -1.f, ZB = -1.f;
		for (int32 i = 0; i < N; ++i)
		{
			if (!R.Samples[i].bTunnel || R.Samples[(i - 1 + N) % N].bTunnel)
			{
				continue;
			}
			int32 j = i;
			while (j + 1 < N && R.Samples[j + 1].bTunnel)
			{
				++j;
			}
			const float A = R.Samples[i].Distance;
			const float Bd = R.Samples[j].Distance + R.Spacing;
			if (ZA < 0.f || (Want >= A && Want <= Bd))
			{
				ZA = A;
				ZB = Bd;
			}
		}
		if (ZA < 0.f || ZB <= ZA)
		{
			return false;
		}
		const FVector Up = UpV();
		const float TH = B.Track->GetTunnelHeight();

		// Imported portals (scaled 1.15 across: collision line 9.5 -> 10.9 m, outside the 10.45 m wall face).
		if (ApexWorldFlags::UseImportedTunnelPortals(B.Track))
		{
			FApexSetPieceOpts O;
			O.bCollision = true;
			FTransform XA = B.Track->GetRoadTransform(0, ZA);
			XA.SetScale3D(FVector(1.f, 1.15f, 1.f));
			if (!B.Named(FName(TEXT("SM_City_TunnelPortal_In")), XA, O))   // the kit's portal without its neon bands
			{
				B.Piece(EApexPiece::TunnelPortalIn, XA, O);
			}
			FTransform XB = B.Track->GetRoadTransform(0, ZB);
			XB.SetScale3D(FVector(1.f, 1.15f, 1.f));
			if (!B.Named(FName(TEXT("SM_City_TunnelPortal_Out")), XB, O))
			{
				B.Piece(EApexPiece::TunnelPortalOut, XB, O);
			}
		}
		const FLinearColor SodiumLamp(1.f, 0.72f, 0.42f);
		B.Light(B.MainFrame(ZA - 1500.f).At(0.f, 750.f), SodiumLamp, 3200.f, 3200.f);
		B.Light(B.MainFrame(ZB + 1500.f).At(0.f, 750.f), SodiumLamp, 3200.f, 3200.f);
		// Sign bridge 48 m before the portal: lane signals, height bar, the tunnel's name.
		{
			const FFrame Fg = B.MainFrame(ZA - 4800.f);
			FApexSetPieceOpts O;
			O.bLumen = false;
			O.Tint = SodiumLamp;
			O.Intensity = 0.35f;
			O.CullDistance = 60000.f;
			B.Named(FName(TEXT("SM_City_TunnelGantry")), FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(-Fg.Fwd2D), 0.f), Fg.Loc), O);
		}

		// The lining, in 25 m bays from light rib to light rib (AApexTrack::BuildTunnels): enamel panels, cable tray and
		// luminaires on the walls, ducts on the ceiling, with the tunnel's light baked in. The panels stand 7 cm proud and
		// leave the track's neon lines free; the collision wall behind them is unchanged.
		{
			FApexSetPieceOpts O;
			O.bShadow = false;
			O.CullDistance = 60000.f;
			// One straight piece of lining from D to D + Len. False where the road bends or crests within it.
			auto Line = [&](float D, float Len, const TCHAR* WallR, const TCHAR* WallL, const TCHAR* Ceiling, float MaxSag) -> bool
			{
				const FTransform X0 = B.Track->GetRoadTransform(0, D);
				const FTransform X1 = B.Track->GetRoadTransform(0, D + Len);
				const FTransform Xm = B.Track->GetRoadTransform(0, D + Len * 0.5f);
				const FVector Mid = (X0.GetLocation() + X1.GetLocation()) * 0.5f;
				if (FVector::Dist(Mid, Xm.GetLocation()) > MaxSag)
				{
					return false;
				}
				const FVector Fw = (X1.GetLocation() - X0.GetLocation()).GetSafeNormal();
				const FVector UpM = (Fw ^ (Xm.GetRotation().GetUpVector() ^ Fw)).GetSafeNormal();
				const FVector Rt = (UpM ^ Fw).GetSafeNormal();
				const float Hw = B.MainFrame(D + Len * 0.5f).HalfWidth;
				for (int32 S = -1; S <= 1; S += 2)
				{
					const FQuat Q = FRotationMatrix::MakeFromYZ(Rt * (float)-S, UpM).ToQuat();   // front (+Y) toward the road
					B.Named(FName(S > 0 ? WallR : WallL), FTransform(Q, Mid + Rt * (S * Hw)), O);
					const FQuat Qc = FRotationMatrix::MakeFromYZ(Rt * (float)S, UpM).ToQuat();
					B.Named(FName(Ceiling), FTransform(Qc, Mid + UpM * (TH - 14.f), FVector(1.f, Hw / 1000.f, 1.f)), O);
				}
				return true;
			};
			auto Short = [&](float D)
			{
				Line(D, 500.f, TEXT("SM_City_TunnelWall_5m"), TEXT("SM_City_TunnelWall_5m"), TEXT("SM_City_TunnelCeiling_5m"), 1000.f);
			};
			// An escape door every 150 m a side, a telephone bay half way between, plain lining otherwise.
			static const TCHAR* const Kinds[6] = { TEXT("SM_City_TunnelWall_C"), TEXT("SM_City_TunnelWall_B"), TEXT("SM_City_TunnelWall_C"),
				TEXT("SM_City_TunnelWall_C"), TEXT("SM_City_TunnelWall_A"), TEXT("SM_City_TunnelWall_C") };
			Short(ZA + 200.f);
			Short(ZA + 700.f);
			float D = ZA + 1200.f;
			for (int32 Bay = 0; D + 2500.f < ZB; D += 2500.f, ++Bay)
			{
				if (!Line(D, 2500.f, Kinds[(Bay + 1) % 6], Kinds[Bay % 6], TEXT("SM_City_TunnelCeiling"), 5.f))
				{
					for (int32 K = 0; K < 5; ++K)
					{
						Short(D + K * 500.f);
					}
				}
			}
			for (; D + 500.f <= ZB; D += 500.f)
			{
				Short(D);
			}
		}

		// Jet fans every 40 m on the ceiling.
		FApexSetPieceOpts Ceil;
		Ceil.bShadow = false;
		for (float D = ZA + 2000.f; D < ZB - 1000.f; D += 4000.f)
		{
			const FFrame F = B.MainFrame(D);
			const FVector Top = F.Loc + Up * TH;
			if (B.Piece(EApexPiece::JetFan, FTransform(FRotator(0.f, YawX(F.Fwd2D), 0.f), Top), Ceil))
			{
				continue;
			}
			const FVector Fw = F.Flat();
			const FVector Rt = F.FlatRight();
			B.Box(SPM::Dark, Top - Up * 15.f, Fw, Up, FVector(150.f, 400.f, 30.f));
			for (int32 S = -1; S <= 1; S += 2)
			{
				B.Cyl(SPM::Dark, Top - Up * 100.f + Rt * (S * 120.f), Fw, 110.f, 420.f);
				B.Cyl(SPM::GlowPrimary, Top - Up * 100.f + Rt * (S * 120.f) - Fw * 205.f, Fw, 114.f, 14.f);
			}
		}

		// Lane-control signs, one per lane every 120 m.
		const TArray<float> Lanes = B.Track->GetTrafficLaneOffsets();
		for (float D = ZA + 6000.f; D < ZB - 2000.f; D += 12000.f)
		{
			for (float Lane : Lanes)
			{
				const FTransform X = B.Track->GetRoadTransform(0, D, Lane);
				const FVector Top = X.GetLocation() + Up * TH;
				const FVector2D F2 = FVector2D(X.GetRotation().GetForwardVector().X, X.GetRotation().GetForwardVector().Y).GetSafeNormal();
				if (B.Piece(EApexPiece::LaneSign, FTransform(FRotator(0.f, YawX(F2), 0.f), Top), Ceil))
				{
					continue;
				}
				const FVector Fw = To3(F2);
				B.Box(SPM::Dark, Top - Up * 90.f, Fw, Up, FVector(8.f, 130.f, 130.f));
				B.Box(SPM::GlowPrimary, Top - Up * 90.f - Fw * 6.f, Fw, Up, FVector(4.f, 24.f, 70.f));
			}
		}

		// The open cut at both ends: 10 m panels of stained concrete with a plinth, cable trays and a luminaire each (their light is
		// baked), as high as the cut is deep there, a coping with a rail on top. A plain block behind keeps the shadow and the back.
		const float GZ = L.GroundZ;
		const float Spans[2][2] = { { ZA - 20000.f, ZA - 600.f }, { ZB + 600.f, ZB + 20000.f } };
		static const int32 Heights[6] = { 3, 5, 7, 9, 11, 13 };
		static const TCHAR Kind[8] = { TEXT('A'), TEXT('B'), TEXT('A'), TEXT('C'), TEXT('A'), TEXT('A'), TEXT('B'), TEXT('A') };
		int32 Panel = 0;
		FApexSetPieceOpts Wo;
		Wo.bShadow = false;
		Wo.bLumen = false;
		Wo.CullDistance = 50000.f;
		Wo.Tint = SodiumLamp;
		Wo.Intensity = 0.32f;
		for (int32 s = 0; s < 2; ++s)
		{
			for (float D = Spans[s][0]; D < Spans[s][1]; D += 1000.f)
			{
				const FFrame F = B.MainFrame(D);
				const float Depth = GZ - (float)F.Loc.Z;
				if (Depth < 150.f)
				{
					continue;
				}
				const float Top = Depth + 10.f;   // above the road
				int32 Size = 0;
				for (int32 i = 1; i < 6; ++i)
				{
					Size = FMath::Abs(Heights[i] * 100.f - 60.f - Top) < FMath::Abs(Heights[Size] * 100.f - 60.f - Top) ? i : Size;
				}
				const float ScaleZ = Top / (Heights[Size] * 100.f - 60.f);
				for (int32 S = -1; S <= 1; S += 2)
				{
					const FVector2D P = F.At2D(S * (F.HalfWidth + B.Wall + 350.f));
					const FVector In = -F.FlatRight() * (float)S;
					const float Bottom = (float)F.Loc.Z - 50.f;
					if ((Panel % 2) == 0)
					{
						B.Claim(P, 600.f);
					}
					const TCHAR K = Size == 0 ? TEXT('A') : Kind[((Panel >> 1) + (S > 0 ? 3 : 0)) % 8];
					const FTransform Xw(FRotator(0.f, ApexWorldMath::YawForLocalY(FVector2D(In.X, In.Y)), 0.f), To3(P, (float)F.Loc.Z) + In * 30.f, FVector(1.f, 1.f, ScaleZ));
					const bool bPanel = B.Named(FName(*FString::Printf(TEXT("SM_City_TrenchWall_%02d%c"), Heights[Size], K)), Xw, Wo);
					const float BackTop = GZ + (bPanel ? 6.f : 80.f);
					B.Box(SPM::Concrete, To3(P, (Bottom + BackTop) * 0.5f) - In * (bPanel ? 12.f : 0.f), F.Flat(), UpV(), FVector(1010.f, 60.f, BackTop - Bottom));
					if (bPanel)
					{
						B.Named(FName(TEXT("SM_City_TrenchCope")), FTransform(Xw.GetRotation(), To3(P, GZ + 10.f) + In * 30.f), Wo);
					}
					// One real lamp for every eight panels, the colour of the luminaires.
					if (Depth > 420.f && Panel % 8 == (S > 0 ? 5 : 0))
					{
						B.Light(To3(P, (float)F.Loc.Z + 420.f) + In * 380.f, Panel % 16 < 8 ? SodiumLamp : FLinearColor(0.88f, 0.95f, 1.f), 1500.f, 1900.f);
					}
					++Panel;
				}
			}
		}
		return true;
	}

	bool NeonMarket(FB& B)
	{
		const FApexTrackLayout& L = *B.Layout;
		const int32 PC = FApexSetPieces::ResolveNear(L, 52, FVector2D(-78600.f, -30200.f), 1500.f);
		if (PC == INDEX_NONE || !L.Points.IsValidIndex(PC - 5) || !L.Points.IsValidIndex(PC + 4))
		{
			return false;
		}
		const FVector Up = UpV();
		const FVector2D Apex2(L.Points[PC].Location.X, L.Points[PC].Location.Y);
		const FVector2D In2(L.Points[PC - 4].Location.X, L.Points[PC - 4].Location.Y);
		const FVector2D Out2(L.Points[PC + 4].Location.X, L.Points[PC + 4].Location.Y);
		const FVector2D Cc = (In2 + Out2) * 0.5f;                 // hairpin centre, (-786, -240) m today
		const float Rad = (float)FVector2D::Distance(Apex2, Cc);  // 62 m
		const FVector2D Open = (Cc - Apex2).GetSafeNormal();      // from the apex into the infield
		const FVector2D Across(Open.Y, -Open.X);
		const FFrame FApex = B.MainFrame(B.MainD(PC));
		const float Hw = FApex.HalfWidth;
		const float Wm = Rad - Hw - B.Wall - 700.f;              // usable half width of the infield
		if (Wm < 1500.f)
		{
			return false;
		}
		const float VMax = 9000.f;                               // infield depth past the centre (to y -150 m today)
		auto Inside = [&Cc, &Across, &Open, Wm, VMax](const FVector2D& P)
		{
			const float U = (float)FVector2D::DotProduct(P - Cc, Across);
			const float V = (float)FVector2D::DotProduct(P - Cc, Open);
			if (FMath::Abs(U) > Wm || V > VMax)
			{
				return false;
			}
			return V >= 0.f || (U * U + V * V) <= Wm * Wm;
		};
		B.Claim(Cc, Wm);
		B.Claim(Cc + Open * (VMax * 0.6f), Wm);

		// Neon plaza tiles over the infield (10 m grid, pivot at the tile corner).
		const float GBase = B.Ground(Cc);
		const bool bTiles = B.HasPiece(EApexPiece::PlazaNeon);
		const float Cell = bTiles ? 1000.f : 2000.f;
		for (float V = -Wm; V < VMax; V += Cell)
		{
			for (float U = -Wm; U < Wm; U += Cell)
			{
				const FVector2D C = Cc + Across * (U + Cell * 0.5f) + Open * (V + Cell * 0.5f);
				const float H = Cell * 0.5f;
				if (!Inside(C - Across * H - Open * H) || !Inside(C + Across * H - Open * H) || !Inside(C - Across * H + Open * H) || !Inside(C + Across * H + Open * H))
				{
					continue;
				}
				if (!B.Clear(C, Across, H, H, 200.f))
				{
					continue;
				}
				const float Z = B.Ground(C) + 3.f;
				if (bTiles)
				{
					FApexSetPieceOpts O;
					O.bShadow = false;
					O.CullDistance = 60000.f;
					B.Piece(EApexPiece::PlazaNeon, FTransform(FRotator(0.f, YawX(Across), 0.f), To3(C - Across * H - Open * H, Z)), O);
				}
				else
				{
					B.Box(SPM::Concrete, To3(C, Z - 10.f), To3(Across), Up, FVector(Cell - 20.f, Cell - 20.f, 30.f));
					B.Box(((int32)((U + V) / Cell) & 1) ? SPM::GlowSecondary : SPM::GlowPrimary, To3(C - Across * H, Z + 6.f), To3(Open), Up, FVector(Cell - 40.f, 14.f, 4.f));
				}
			}
		}

		// Two rows of stalls along a central aisle, lanterns strung across it.
		const int32 NumStalls = B.Scaled(7, 3);
		const float Step = (VMax + Wm * 0.4f) / NumStalls;
		const int32 GlowCycle[3] = { SPM::GlowPrimary, SPM::GlowSecondary, SPM::GlowAccent };
		for (int32 k = 0; k < NumStalls; ++k)
		{
			const float V = -Wm * 0.4f + (k + 0.5f) * Step;
			for (int32 S = -1; S <= 1; S += 2)
			{
				const FVector2D C = Cc + Across * (S * 650.f) + Open * V;
				if (Inside(C) && B.Clear(C, Open, 300.f, 300.f, 300.f))
				{
					B.Stall(C, -Across * (float)S, 520.f, GlowCycle[(k + (S > 0 ? 1 : 0)) % 3], false);
				}
			}
			if (k % 2 == 0)
			{
				const FVector2D A = Cc - Across * 650.f + Open * V;
				const FVector2D C = Cc + Across * 650.f + Open * V;
				B.LanternString(To3(A, B.Ground(A) + 330.f), To3(C, B.Ground(C) + 330.f), 7, k % 4 == 0 ? SPM::GlowAccent : SPM::GlowWhite);
				B.Light(To3(Cc + Open * V, GBase + 300.f), FLinearColor(1.f, 0.6f, 0.25f), 2500.f, 1800.f);
			}
		}

		// A neon totem toward the apex: stacked glyph boards on a pole, the market's landmark.
		const FVector2D Totem = Cc - Open * (Wm * 0.45f);
		if (Inside(Totem))
		{
			const float Gt = B.Ground(Totem);
			B.Cyl(SPM::Dark, To3(Totem, Gt + 700.f), Up, 60.f, 1400.f);
			for (int32 k = 0; k < 3; ++k)
			{
				const float Ang = 120.f * k + 30.f;
				const FVector N = To3(-Open).RotateAngleAxis(Ang, Up);
				B.Glyph(To3(Totem, Gt + 650.f + k * 330.f) + N * 60.f, N, 300.f, B.Rng.RandRange(0, 7), k, true);
			}
			B.Light(To3(Totem, Gt + 1000.f), L.Theme.GlowSecondary, 5000.f, 3500.f);
		}

		// Crowds: browsing the aisle, and leaning on the apex wall to watch the hairpin.
		B.Crowd(To3(Cc + Open * (VMax * 0.35f) - Across * 250.f, GBase), Across, VMax * 0.8f, 500.f, 50, 6000.f);
		const FVector2D ApexFront = Cc - Open * (Rad - Hw - B.Wall - 250.f);
		B.Crowd(To3(ApexFront, B.Ground(ApexFront)), -Open, 4000.f, 400.f, 40, 8000.f);

		// Giant screen behind the outer wall at the end of the braking zone (point 47), facing the braking cars.
		const float D47 = B.MainD(PC - 5);
		const FFrame F47 = B.MainFrame(D47 + 1000.f);
		const float Out = OutsideOfTurn(B, D47, B.MainD(PC));
		const FVector2D BillBase = F47.At2D(Out * (F47.HalfWidth + B.Wall + 2600.f));
		if (B.Claim(BillBase, 1000.f) || B.Query->RoadClearance(BillBase, 3000.f) > 1500.f)
		{
			B.GiantBillboard(BillBase, B.Ground(BillBase), FacingTraffic(F47, Out, 22.f), 3);
		}

		// Tire walls stacked behind the outer wall from point 50 to 54, a crash cushion where the run starts.
		const float DT0 = B.MainD(PC - 2);
		const float DT1 = B.MainD(PC + 2);
		const float TireLat = Hw + B.Wall + 5.f + 32.5f;
		FApexSetPieceOpts TO;
		TO.CullDistance = 50000.f;
		for (float D = DT0; D + 999.f <= DT1; D += 1000.f)
		{
			const FFrame Fa = B.MainFrame(D);
			const FFrame Fb = B.MainFrame(D + 1000.f);
			const FVector2D A = Fa.At2D(Out * TireLat);
			const FVector2D C = Fb.At2D(Out * TireLat);
			const FVector2D Dir = (C - A).GetSafeNormal();
			const FVector2D Away = FVector2D(-Dir.Y, Dir.X) * Out;
			const FVector2D LX(Away.Y, -Away.X);
			const FVector2D Pivot = FVector2D::DotProduct(LX, Dir) > 0.f ? A : C;
			const float Z = (float)Fa.Loc.Z - 5.f;
			bool bImported = false;
			for (int32 Layer = 0; Layer < 2; ++Layer)
			{
				bImported |= B.Piece(EApexPiece::TireWall, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(Away), 0.f), To3(Pivot, Z + Layer * 110.f)), TO);
			}
			if (!bImported)
			{
				const FVector2D M = (A + C) * 0.5f + Away * 30.f;
				B.Box(SPM::Dark, To3(M, Z + 110.f), To3(Dir), Up, FVector(1000.f, 110.f, 220.f));
				for (int32 k = -1; k <= 1; ++k)
				{
					B.Box(SPM::GlowWhite, To3(M + Dir * (k * 330.f) - Away * 57.f, Z + 165.f), To3(Dir), Up, FVector(140.f, 6.f, 40.f));
				}
			}
		}
		{
			const FFrame Fc = B.MainFrame(DT0);
			const FVector Base = To3(Fc.At2D(Out * TireLat), (float)Fc.Loc.Z - 5.f);
			if (!B.Piece(EApexPiece::CrashCushion, FTransform(FRotator(0.f, YawX(Fc.Fwd2D), 0.f), Base), TO))
			{
				B.Box(SPM::Dark, Base - Fc.Flat() * 215.f + Up * 60.f, Fc.Flat(), Up, FVector(430.f, 100.f, 110.f));
				B.Box(SPM::GlowAccent, Base - Fc.Flat() * 432.f + Up * 60.f, Fc.Flat(), Up, FVector(6.f, 90.f, 90.f));
			}
		}
		return true;
	}

	bool BoulevardArch(FB& B)
	{
		const FApexTrackLayout& L = *B.Layout;
		const int32 P = FApexSetPieces::ResolvePoint(L, 64, EApexTrackFlag::Ramp);
		if (P == INDEX_NONE)
		{
			return false;
		}
		const FVector Up = UpV();
		const float DR = B.MainD(P);
		const FApexTrackFeature* K = B.FindFeature((uint8)EApexTrackFeatureType::Kicker, 0, DR, 600.f);
		const float KLat = K ? K->Lateral : L.Points[P].FeatureLateral;
		const float KSide = KLat < 0.f ? -1.f : 1.f;
		const float KLen = K ? K->Length : 1600.f;

		// Hazard board and a BOOST arcade sign beside the kicker.
		const FFrame FH = B.MainFrame(DR - KLen - 800.f);
		B.TrafficSign(EApexPiece::HazardBoard, B.Roadside(FH, KSide, 150.f), FH.Fwd2D, 0.f, SPM::GlowAccent, 0);
		const FFrame FAr = B.MainFrame(DR - 4500.f);
		const FVector ArcBase = B.Roadside(FAr, KSide, 250.f);
		B.TrafficSign(EApexPiece::ArcadeSign, ArcBase, FAr.Fwd2D, 3.f, SPM::GlowSecondary, (int32)(-KSide));
		B.Light(ArcBase + Up * 300.f, L.Theme.GlowSecondary, 2500.f, 1800.f);

		// Hologram ads on the boulevard: a large card opposite the kicker 90 m before it, and a small pair 35 m before
		// the arch (inside its plinths' 16 m), all toed toward the traffic.
		{
			const FFrame Fk = B.MainFrame(DR - 9000.f);
			const float Ek = Fk.HalfWidth + B.Wall;
			HoloCard(B, Fk.At2D(-KSide * (Ek + 1000.f)), FacingTraffic(Fk, -KSide, 30.f), false);
			const FFrame Fa = B.MainFrame(DR + 11500.f);
			const float Ea = Fa.HalfWidth + B.Wall;
			for (int32 S = -1; S <= 1; S += 2)
			{
				HoloCard(B, Fa.At2D(S * (Ea + 500.f)), FacingTraffic(Fa, (float)S, 35.f), true);
			}
		}

		// Neon arch over the boulevard 150 m after the kicker, at least 12 m clear.
		const FFrame FA = B.MainFrame(DR + 15000.f);
		const FVector Fw = FA.Flat();
		const float RoadZ = (float)FA.Loc.Z;
		bool bImported = false;
		if (B.HasPiece(EApexPiece::SP_NeonArch) && FA.HalfWidth + B.Wall + 250.f < 1600.f)
		{
			// The kit arch is a 32 m ring on legs at +-16 m whose band dips to 1.1 m: raise it 11.5 m onto plinths.
			const float Raise = 1150.f;
			for (int32 S = -1; S <= 1; S += 2)
			{
				B.Claim(FA.At2D(S * 1600.f), 300.f);
				B.Box(SPM::Concrete, FA.At(S * 1600.f, Raise * 0.5f - 60.f), Fw, Up, FVector(420.f, 420.f, Raise + 120.f), true);
				for (int32 k = 1; k <= 3; ++k)
				{
					B.Box(SPM::GlowSecondary, FA.At(S * 1600.f, Raise * k / 4.f), Fw, Up, FVector(430.f, 430.f, 24.f));
				}
			}
			FApexSetPieceOpts O;
			bImported = B.Piece(EApexPiece::SP_NeonArch, FTransform(FRotator(0.f, YawX(FA.Fwd2D), 0.f), FA.At(0.f, Raise)), O);
			if (bImported)
			{
				const FTransform HX(FRotator(0.f, YawX(FA.Fwd2D), 0.f), FA.At(0.f, Raise + 1400.f));
				if (!B.Movable(EApexPiece::SP_NeonArchHolo, HX, FRotator(0.f, 0.f, 20.f)))
				{
					B.Piece(EApexPiece::SP_NeonArchHolo, HX, O);
				}
			}
		}
		if (!bImported)
		{
			const float LegLat = FA.HalfWidth + B.Wall + 350.f;
			const float BeamZ = 1750.f;
			for (int32 S = -1; S <= 1; S += 2)
			{
				B.Claim(FA.At2D(S * LegLat), 300.f);
				const float G = FMath::Min(B.Ground(FA.At2D(S * LegLat)), RoadZ) - 50.f;
				const FVector2D P2 = FA.At2D(S * LegLat);
				B.Box(SPM::Dark, To3(P2, (G + RoadZ + BeamZ + 130.f) * 0.5f), Fw, Up, FVector(300.f, 300.f, RoadZ + BeamZ + 130.f - G), true);
				B.Box(SPM::GlowSecondary, FA.At(S * (LegLat - 155.f), BeamZ * 0.5f), Fw, Up, FVector(40.f, 12.f, BeamZ - 100.f));
				B.Box(SPM::GlowPrimary, FA.At(S * LegLat, BeamZ * 0.5f) - Fw * 155.f, Fw, Up, FVector(12.f, 40.f, BeamZ - 100.f));
			}
			B.Box(SPM::Dark, FA.At(0.f, BeamZ), Fw, Up, FVector(300.f, 2.f * LegLat + 300.f, 260.f));
			B.Box(SPM::GlowSecondary, FA.At(0.f, BeamZ - 135.f), Fw, Up, FVector(40.f, 2.f * LegLat - 300.f, 12.f));
			B.Box(SPM::GlowPrimary, FA.At(0.f, BeamZ) - Fw * 155.f, Fw, Up, FVector(12.f, 2.f * LegLat, 30.f));
			for (int32 S = -1; S <= 1; S += 2)
			{
				B.Glyph(FA.At(S * LegLat * 0.5f, BeamZ) - Fw * 165.f, -Fw, 230.f, B.Rng.RandRange(0, 7), S > 0 ? 0 : 1, false);
			}
			// A spinning ring standing on the beam.
			B.HoloRing(FA.At(0.f, BeamZ + 130.f + 820.f), FA.Fwd2D, 0.68f, 0.f, 15.f, nullptr, SPM::GlowPrimary);
		}
		for (int32 S = -1; S <= 1; S += 2)
		{
			B.Light(FA.At(S * (FA.HalfWidth + 200.f), 700.f), FMath::Lerp(L.Theme.GlowSecondary, FLinearColor::White, 0.45f), 3400.f, 3000.f);
		}
		B.Light(FA.At(0.f, 1500.f), L.Theme.GlowPrimary, 5000.f, 3500.f);
		return true;
	}

	/**
	 * METRO LINE: a 320 m elevated viaduct (SM_SP_Metro_Viaduct_40m) crossing the start boulevard square to the road,
	 * deck 12 m over it, ending in a covered station block at each end. Two train paths (one per track, opposite
	 * directions) go to AApexWorldLife, which runs the SP_Metro_Car_* trains on them; the paths start and end inside
	 * the station blocks, so a train's wrap back to its start is never seen.
	 */
	bool MetroLine(FB& B)
	{
		UStaticMesh* Seg = B.PieceMesh(EApexPiece::SP_MetroViaduct40);
		if (!Seg || !B.HasPiece(EApexPiece::SP_MetroLead) || !B.Anchors)
		{
			return false;
		}
		const FApexTrackLayout& L = *B.Layout;
		const FVector Up = UpV();
		const float SegLen = 4000.f;
		const int32 K0 = -6;   // segments K0 .. K1-1: local X from K0 * 40 m to K1 * 40 m (local +X = road right)
		const int32 K1 = 2;
		const float XL = K0 * SegLen;
		const float XR = K1 * SegLen;
		const float Clear = 1200.f;   // deck top over the road
		const float PierBottom = (float)Seg->GetBoundingBox().Min.Z;
		const float Lap = B.LapLength();
		const float Cands[3] = { 23500.f, 32000.f, Lap - 26000.f };
		for (float D : Cands)
		{
			const FFrame F = B.MainFrame(D);
			if (FVector2D::DotProduct(B.MainFrame(D - 3000.f).Fwd2D, B.MainFrame(D + 3000.f).Fwd2D) < 0.995f
				|| FMath::Abs((float)F.Loc.Z - B.Ground(F.At2D(0.f))) > 300.f)
			{
				continue;
			}
			const float DeckZ = (float)F.Loc.Z + Clear;
			const float Edge = F.HalfWidth + B.Wall + 300.f;
			bool bOk = true;
			for (float X = XL - 800.f; X <= XR + 800.f && bOk; X += 500.f)
			{
				if (FMath::Abs(X) < Edge + 600.f)
				{
					continue;   // the piers next to the road are checked by the road's own clearance
				}
				for (int32 A = -1; A <= 1 && bOk; ++A)
				{
					const FVector2D P = F.At2D(X, A * 600.f);
					bOk = !B.Query->IsOccupied(P) && B.Query->RoadClearance(P, 3000.f) > 600.f
						&& !B.Query->InFlightEnvelope(To3(P, DeckZ), 600.f);
				}
			}
			if (!bOk)
			{
				continue;
			}

			const FRotator Rot(0.f, YawX(F.Right2D), 0.f);
			const FTransform XO(Rot, To3(F.At2D(0.f), DeckZ));
			FApexSetPieceOpts O;
			O.bCollision = true;
			O.CullDistance = 150000.f;
			const float WZ = B.Query->GetWaterZ();
			for (int32 k = K0; k < K1; ++k)
			{
				B.Piece(EApexPiece::SP_MetroViaduct40, FTransform(Rot, XO.TransformPosition(FVector(k * SegLen, 0.f, 0.f))), O);
				// Pier extension down to the ground / seabed where the mesh's pier stops short.
				const FVector Pier = XO.TransformPosition(FVector(k * SegLen + 2000.f, 0.f, 0.f));
				const FVector2D P2(Pier.X, Pier.Y);
				const bool bWet = WZ > -50000.f && B.Query->InWater(P2, 0.f);
				const float Base = bWet ? FMath::Min(B.Ground(P2), WZ - 300.f) : B.Ground(P2) - 50.f;
				const float Top = DeckZ + PierBottom + 30.f;
				if (Top > Base + 20.f)
				{
					B.Box(SPM::Concrete, To3(P2, (Top + Base) * 0.5f), To3(F.Right2D), Up, FVector(240.f, 240.f, Top - Base), true);
				}
				if ((k - K0) % 3 == 1)
				{
					B.Light(XO.TransformPosition(FVector(k * SegLen + 2000.f, 0.f, -400.f)), L.Theme.GlowPrimary, 3000.f, 2500.f);
				}
			}
			// Station blocks: the line runs into a covered, lit station at each end (hides the trains' wrap).
			const float EndX[2] = { XL + 1100.f, XR - 1100.f };
			for (int32 e = 0; e < 2; ++e)
			{
				const FVector C = XO.TransformPosition(FVector(EndX[e], 0.f, 0.f));
				const FVector2D C2(C.X, C.Y);
				const bool bWet = WZ > -50000.f && B.Query->InWater(C2, 0.f);
				const float Base = bWet ? FMath::Min(B.Ground(C2), WZ - 300.f) : B.Ground(C2) - 50.f;
				const FVector AxX = To3(F.Right2D);
				B.Box(SPM::Concrete, To3(C2, DeckZ + 300.f), AxX, Up, FVector(3800.f, 1400.f, 1100.f), true);
				B.Box(SPM::Dark, To3(C2, DeckZ + 880.f), AxX, Up, FVector(4000.f, 1600.f, 60.f));
				B.Box(e == 0 ? SPM::GlowSecondary : SPM::GlowPrimary, To3(C2, DeckZ + 830.f), AxX, Up, FVector(4010.f, 1610.f, 30.f));
				B.Box(SPM::GlowWhite, To3(C2, DeckZ + 300.f), AxX, Up, FVector(3000.f, 1420.f, 60.f));
				B.Box(SPM::Concrete, To3(C2, (DeckZ - 250.f + Base) * 0.5f), AxX, Up, FVector(1800.f, 900.f, DeckZ - 250.f - Base), true);
				B.Glyph(To3(C2, DeckZ + 520.f) - To3(F.Fwd2D) * 712.f, -To3(F.Fwd2D), 380.f, 2, e, true);
				B.Glyph(To3(C2, DeckZ + 520.f) + To3(F.Fwd2D) * 712.f, To3(F.Fwd2D), 380.f, 2, e, true);
				B.Light(To3(C2, DeckZ + 1100.f), FMath::Lerp(e == 0 ? L.Theme.GlowSecondary : L.Theme.GlowPrimary, FLinearColor::White, 0.6f), 3000.f, 3000.f);
			}
			// Occupancy: the line and both stations.
			for (float X = XL - 1000.f; X <= XR + 1000.f; X += 500.f)
			{
				if (FMath::Abs(X) >= Edge)
				{
					for (int32 A = -2; A <= 2; ++A)
					{
						B.Query->TryOccupy(F.At2D(X, A * 500.f), 1.f);
					}
				}
			}

			// Train paths on the rail tops (track centres at local Y -+200, rail top +43): outbound on -Y, back on +Y.
			for (int32 t = 0; t < 2; ++t)
			{
				const float Y = t == 0 ? -200.f : 200.f;
				const float XA = t == 0 ? XL + 500.f : XR - 500.f;
				const float XB = t == 0 ? XR - 500.f : XL + 500.f;
				FApexFlightPath Path;
				for (int32 i = 0; i <= 8; ++i)
				{
					Path.Points.Add(XO.TransformPosition(FVector(FMath::Lerp(XA, XB, i / 8.f), Y, 43.f)));
				}
				Path.bLoop = false;
				Path.SpeedKmh = t == 0 ? 72.f : 64.f;
				Path.Kind = EApexFlightKind::Train;
				Path.Count = 3;
				B.Anchors->Flights.Add(Path);
			}
			UE_LOG(LogApex, Log, TEXT("ApexSetPieces: metro viaduct over main D %.0f m (%d segments, 2 trains)"), D / 100.f, K1 - K0);
			return true;
		}
		return false;
	}

	/**
	 * NEON PLAZA (Lumen Ring): SM_SP_Plaza beside the boulevard with the arch, its spinning holo ring, the fountain
	 * jets and the pre-placed crowd at the MANIFEST sockets. A landmark off the racing line (behind the wall).
	 */
	bool NeonPlaza(FB& B)
	{
		if (!B.HasPiece(EApexPiece::SP_Plaza))
		{
			return false;
		}
		const FApexTrackLayout& L = *B.Layout;
		const int32 P = FApexSetPieces::ResolvePoint(L, 64, EApexTrackFlag::Ramp);
		if (P == INDEX_NONE)
		{
			return false;
		}
		const float DR = B.MainD(P);
		const float Offs[6] = { -9000.f, -14000.f, -4000.f, 26000.f, 32000.f, -19000.f };
		for (float Off : Offs)
		{
			const float D = DR + Off;
			const FFrame F = B.MainFrame(D);
			if (FVector2D::DotProduct(F.Fwd2D, B.MainFrame(D + 7600.f).Fwd2D) < 0.995f)
			{
				continue;
			}
			for (int32 S = -1; S <= 1; S += 2)
			{
				const float Lat = S * (F.HalfWidth + B.Wall + 3500.f);
				const FVector2D C = F.At2D(Lat, 3500.f);
				if (!AreaFree(B, C, F.Fwd2D, 4300.f, 3000.f, 300.f))
				{
					continue;
				}
				const FVector2D Pv = F.At2D(Lat);
				const float G = B.Ground(Pv);
				bool bFlat = true;
				for (int32 i = -1; i <= 1 && bFlat; i += 2)
				{
					for (int32 j = -1; j <= 1 && bFlat; j += 2)
					{
						bFlat = FMath::Abs(B.Ground(C + F.Fwd2D * (4000.f * i) + F.Right2D * (2700.f * j)) - G) < 150.f;
					}
				}
				if (!bFlat)
				{
					continue;
				}
				const FTransform X(FRotator(0.f, YawX(F.Fwd2D), 0.f), To3(Pv, G));
				FApexSetPieceOpts O;
				O.bCollision = true;
				O.CullDistance = 120000.f;
				B.Piece(EApexPiece::SP_Plaza, X, O);
				ClaimRect(B, C, F.Fwd2D, 4300.f, 3000.f);
				FApexSetPieceOpts Arch;
				Arch.bCollision = true;
				Arch.CullDistance = 150000.f;
				const FTransform XArch(X.GetRotation(), X.TransformPosition(FVector(4000.f, 0.f, 0.f)));
				B.Piece(EApexPiece::SP_NeonArch, XArch, Arch);
				const FTransform XHolo(X.GetRotation(), X.TransformPosition(FVector(4000.f, 0.f, 1400.f)));
				if (!B.Movable(EApexPiece::SP_NeonArchHolo, XHolo, FRotator(0.f, 0.f, 20.f)))
				{
					B.Piece(EApexPiece::SP_NeonArchHolo, XHolo);
				}
				FApexSetPieceOpts Soft;
				Soft.bShadow = false;
				Soft.CullDistance = 60000.f;
				B.Piece(EApexPiece::SP_FountainJets, XArch, Soft);
				B.Named(FName(TEXT("SM_SP_Plaza_Crowd")), X, Soft);
				B.Light(X.TransformPosition(FVector(4000.f, 0.f, 1400.f)), L.Theme.GlowSecondary, 4000.f, 4500.f);
				B.Light(X.TransformPosition(FVector(1500.f, 0.f, 900.f)), L.Theme.GlowPrimary, 1500.f, 3000.f)   /* 4000 cd at 7 m clipped the ramp to white */;
				B.Light(X.TransformPosition(FVector(6500.f, 0.f, 800.f)), FLinearColor(1.f, 0.7f, 0.4f), 1500.f, 2800.f);
				UE_LOG(LogApex, Log, TEXT("ApexSetPieces: neon plaza at main D %.0f m, side %d"), D / 100.f, S);
				return true;
			}
		}
		return false;
	}

	/**
	 * COLLAPSED OVERPASS: SM_SP_Overpass_Collapsed as a landmark parallel to a straight at-grade stretch, behind the
	 * wall. Not on the route: its landing deck is elevated (+14 m) and needs 300 m of elevated road after it.
	 */
	bool CollapsedOverpass(FB& B)
	{
		UStaticMesh* M = B.PieceMesh(EApexPiece::SP_OverpassCollapsed);
		if (!M)
		{
			return false;
		}
		const FBox LB = M->GetBoundingBox();
		const float HalfX = (float)LB.GetExtent().X;
		const float HalfY = (float)LB.GetExtent().Y;
		const float CX = (float)LB.GetCenter().X;
		const FVector Up = UpV();
		const float Lap = B.LapLength();
		for (float Fr = 0.30f; Fr < 1.30f; Fr += 0.02f)
		{
			const float D = FMath::Fmod(Fr, 1.f) * Lap;
			const FFrame F = B.MainFrame(D);
			const FFrame FE = B.MainFrame(D + 2.f * CX);
			if (FVector2D::DotProduct(F.Fwd2D, FE.Fwd2D) < 0.997f || FVector2D::DotProduct(F.Fwd2D, B.MainFrame(D + CX).Fwd2D) < 0.997f
				|| FMath::Abs((float)F.Loc.Z - B.Ground(F.At2D(0.f))) > 250.f)
			{
				continue;
			}
			for (int32 S = -1; S <= 1; S += 2)
			{
				const float Lat = S * (F.HalfWidth + B.Wall + HalfY + 1800.f);
				const FVector2D Pv = F.At2D(Lat);
				const FVector2D C = Pv + F.Fwd2D * CX;
				if (!AreaFree(B, C, F.Fwd2D, HalfX + 300.f, HalfY + 300.f, 800.f))
				{
					continue;
				}
				const float G = B.Ground(Pv);
				bool bFlat = true;
				for (int32 i = -1; i <= 1 && bFlat; ++i)
				{
					for (int32 j = -1; j <= 1 && bFlat; j += 2)
					{
						bFlat = FMath::Abs(B.Ground(C + F.Fwd2D * (HalfX * i) + F.Right2D * (HalfY * j)) - G) < 200.f;
					}
				}
				if (!bFlat || B.BoxInEnvelope(To3(C, G + 1400.f), To3(F.Fwd2D), Up, FVector(2.f * HalfX, 2.f * HalfY, 2800.f)))
				{
					continue;
				}
				FApexSetPieceOpts O;
				O.bCollision = true;
				O.CullDistance = 150000.f;
				const FTransform X(FRotator(0.f, YawX(F.Fwd2D), 0.f), To3(Pv, G));
				B.Piece(EApexPiece::SP_OverpassCollapsed, X, O);
				ClaimRect(B, C, F.Fwd2D, HalfX + 300.f, HalfY + 300.f);
				// Work lights and beacons on the broken ends.
				B.Light(X.TransformPosition(FVector(5200.f, 0.f, 1800.f)), FLinearColor(1.f, 0.75f, 0.45f), 4500.f, 3500.f);
				B.Light(X.TransformPosition(FVector(9000.f, 0.f, 2000.f)), B.Layout->Theme.GlowAccent, 3500.f, 2800.f);
				B.Cyl(SPM::Beacon, X.TransformPosition(FVector(5200.f, -1300.f, 1400.f)), Up, 50.f, 50.f);
				B.Cyl(SPM::Beacon, X.TransformPosition(FVector(8600.f, 1300.f, 1500.f)), Up, 50.f, 50.f);
				UE_LOG(LogApex, Log, TEXT("ApexSetPieces: collapsed overpass beside main D %.0f m, side %d"), D / 100.f, S);
				return true;
			}
		}
		return false;
	}
}

void FApexSetPieces::BuildHarbor(FApexSetPieceBuilder& B)
{
	using namespace ApexSetPiecesHarbor;
	if (StartPlaza(B))
	{
		MarkBuilt(EApexSetPiece::H_StartPlaza);
	}
	if (RooftopLeap(B))
	{
		MarkBuilt(EApexSetPiece::H_RooftopLeap);
	}
	else if (SeveredSpan(B))
	{
		MarkBuilt(EApexSetPiece::H_SeveredSpan);
	}
	if (StackYard(B))
	{
		MarkBuilt(EApexSetPiece::H_StackYard);
	}
	if (MetroLine(B))
	{
		MarkBuilt(EApexSetPiece::H_MetroLine);
	}
	TArray<const FApexTrackFeature*> Covered;
	if (const FApexTrackFeature* Roll = CraneLoop(B))
	{
		Covered.Add(Roll);
		MarkBuilt(EApexSetPiece::H_CraneLoop);
	}
	if (BayTunnel(B))
	{
		MarkBuilt(EApexSetPiece::H_BayTunnel);
	}
	if (NeonMarket(B))
	{
		MarkBuilt(EApexSetPiece::H_NeonMarket);
	}
	if (BoulevardArch(B))
	{
		MarkBuilt(EApexSetPiece::H_BoulevardArch);
	}
	if (NeonPlaza(B))
	{
		MarkBuilt(EApexSetPiece::H_NeonPlaza);
	}
	if (CollapsedOverpass(B))
	{
		MarkBuilt(EApexSetPiece::H_Overpass);
	}
	// Any other barrel roll (a layout edit) still gets the classic crane gantry, so the scenery can skip its own.
	for (const FApexTrackFeature& F : B.Track->GetFeatures())
	{
		if (F.Type == EApexTrackFeatureType::BarrelRoll && !Covered.Contains(&F))
		{
			B.RollCraneGantry(F, SPM::GlowSecondary);
		}
	}
	bRollLandmarks = true;
}
