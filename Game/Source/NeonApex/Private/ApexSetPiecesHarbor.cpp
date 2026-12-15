// NEON APEX — neon_harbor set pieces (world pass, Agent C).
//
// Point indices verified against ApexTrackLayouts.cpp (66 main points, shortcut SC0..SC6):
//   BoostPad 1, 2, 8 · BigJump 10 (670, 640, +22 m, gap 60 m) · ShortcutStart 17 · BarrelRoll 24 (lat +5 m)
//   ShortcutEnd 32 · Tunnel 39..44 · hairpin 48..56 around (-786, -240) m, apex 52 · Ramp 64 (lat -5.5 m) · SC2 kicker.
// Every anchor goes through FApexSetPieces::ResolvePoint / ResolveNear, so a layout edit moves or skips a piece.
#include "ApexSetPieces.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexAssetRegistry.h"
#include "ApexTypes.h"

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

	// ============================================================================================ pieces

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
		for (int32 S = -1; S <= 1; S += 2)
		{
			for (float D = -15000.f; D <= 6000.f; D += 2000.f)
			{
				B.Claim(B.MainFrame(D).At2D(S * (Edge + 1100.f)), 1000.f);
			}
		}

		// Start / finish gantry (the track skips its procedural arches when this mesh exists).
		if (ApexWorldFlags::UseImportedStartGantry(B.Track))
		{
			FApexSetPieceOpts O;
			O.bCollision = true;
			B.Piece(EApexPiece::StartGantry, FTransform(FRotator(0.f, YawX(F0.Fwd2D), 0.f), F0.Loc), O);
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

		// Grandstands: 4 x 20 m per side from D -40 to -120 m, front face 6 m beyond the wall.
		const float Setback = Edge + 600.f;
		for (int32 S = -1; S <= 1; S += 2)
		{
			for (int32 k = 0; k < 4; ++k)
			{
				B.GrandstandModule(B.MainFrame(-5000.f - 2000.f * k), (float)S, Setback, k + (S > 0 ? 4 : 0));
			}
			// Standing crowd along the fence in front of the stands (D -25 .. -135 m).
			const FFrame FC = B.MainFrame(-8000.f);
			const FVector2D Front = FC.At2D(S * (Edge + 150.f));
			B.Crowd(To3(Front, B.Ground(Front)), -FC.Right2D * (float)S, 11000.f, 350.f, 70, 8000.f);
			B.FenceRun(0, -15000.f, 4000.f, (float)S);
		}

		// Two giant screens at D -215 m facing the cars that come off the boulevard, toed 20 degrees.
		for (int32 S = -1; S <= 1; S += 2)
		{
			const FFrame FBd = B.MainFrame(-21500.f);
			const FVector2D Base = FBd.At2D(S * (Edge + 2600.f));
			B.GiantBillboard(Base, B.Ground(Base), FacingTraffic(FBd, (float)S, 20.f), S > 0 ? 0 : 1);
		}

		// Holo ad pillars along the plaza.
		const float PillarD[3] = { 2500.f, 5500.f, -15000.f };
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
				B.Light(To3(P, Z + 300.f), S > 0 ? L.Theme.GlowPrimary : L.Theme.GlowSecondary, 2500.f, 1800.f);
			}
		}

		// Floodlight masts just outside the grandstand span.
		const float MastD[2] = { -1500.f, -14000.f };
		for (int32 S = -1; S <= 1; S += 2)
		{
			for (float D : MastD)
			{
				const FFrame Fm = B.MainFrame(D);
				B.FloodMast(Fm.At2D(S * (Edge + 420.f)), 2400.f, (-Fm.Right2D * (float)S + Fm.Fwd2D * 0.2f), FLinearColor(0.85f, 0.9f, 1.f));
			}
		}
		return true;
	}

	bool SeveredSpan(FB& B)
	{
		const FApexTrackLayout& L = *B.Layout;
		const int32 P = FApexSetPieces::ResolvePoint(L, 10, EApexTrackFlag::BigJump);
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
		const FLinearColor Magenta = L.Theme.GlowSecondary;

		// SHORTCUT sign 120 m before the fork on the shortcut side, facing traffic (arrow toward the fork).
		const FFrame FS = B.MainFrame(B.MainD(PS) - 12000.f);
		const FVector SignBase = B.Roadside(FS, Sd, 250.f);
		B.TrafficSign(EApexPiece::ShortcutSign, SignBase, FS.Fwd2D, Sd > 0.f ? 1.f : 0.f, SPM::GlowAccent, (int32)Sd);
		B.Light(SignBase + Up * 300.f, L.Theme.GlowAccent, 2500.f, 1800.f);

		// Gantry cranes straddling the shortcut at SC1 and SC4 (a container hangs from the first one).
		TArray<float> CraneD;
		const int32 CraneJ[2] = { 1, 4 };
		for (int32 c = 0; c < 2; ++c)
		{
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
						B.Light(F.At(0.f, 1500.f), Magenta, 5000.f, 3500.f);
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
			if (bNearCrane)
			{
				continue;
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
			const FFrame F = B.Frame(SR, DA + (DEnd - DA) * (0.12f + 0.25f * k));
			const float S = (k % 2 == 0) ? 1.f : -1.f;
			const FVector2D P = F.At2D(S * (F.HalfWidth + B.Wall + 900.f));
			if (B.Query->RoadClearance(P, 3000.f) < 500.f)
			{
				continue;
			}
			B.FloodMast(P, 2000.f, -F.Right2D * S + F.Fwd2D * 0.3f, FLinearColor(1.f, 0.85f, 0.65f));
		}

		// Hazard boards before the SC2 kicker.
		const int32 J2 = FApexSetPieces::ResolveShortcutPoint(L, 0, 2, EApexTrackFlag::Ramp);
		if (J2 != INDEX_NONE)
		{
			const float DK = B.ShortcutD(0, J2);
			const FApexTrackFeature* K = B.FindFeature((uint8)EApexTrackFeatureType::Kicker, SR, DK, 600.f);
			const FFrame Fh = B.Frame(SR, DK - (K ? K->Length : 1500.f) - 3000.f);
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
			B.Piece(EApexPiece::TunnelPortalIn, XA, O);
			FTransform XB = B.Track->GetRoadTransform(0, ZB);
			XB.SetScale3D(FVector(1.f, 1.15f, 1.f));
			B.Piece(EApexPiece::TunnelPortalOut, XB, O);
		}
		B.Light(B.MainFrame(ZA - 1500.f).At(0.f, 900.f), L.Theme.GlowSecondary, 6000.f, 4000.f);
		B.Light(B.MainFrame(ZB + 1500.f).At(0.f, 900.f), L.Theme.GlowPrimary, 6000.f, 4000.f);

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

		// Neon murals on retaining walls along the open trench at both ends.
		const float GZ = L.GroundZ;
		const float Spans[2][2] = { { ZA - 20000.f, ZA - 600.f }, { ZB + 600.f, ZB + 20000.f } };
		int32 Panel = 0;
		for (int32 s = 0; s < 2; ++s)
		{
			for (float D = Spans[s][0]; D < Spans[s][1]; D += 1000.f)
			{
				const FFrame F = B.MainFrame(D);
				const float Depth = GZ - (float)F.Loc.Z;
				if (Depth < 250.f)
				{
					continue;
				}
				for (int32 S = -1; S <= 1; S += 2)
				{
					const FVector2D P = F.At2D(S * (F.HalfWidth + B.Wall + 350.f));
					const FVector In = -F.FlatRight() * (float)S;
					const float Bottom = (float)F.Loc.Z - 50.f;
					const float TopZ = GZ + 80.f;
					if ((Panel % 2) == 0)
					{
						B.Claim(P, 600.f);
					}
					B.Box(SPM::Concrete, To3(P, (Bottom + TopZ) * 0.5f), F.Flat(), UpV(), FVector(1010.f, 60.f, TopZ - Bottom));
					B.Box((s == 0) ? SPM::GlowSecondary : SPM::GlowPrimary, To3(P, TopZ - 20.f) + In * 35.f, F.Flat(), UpV(), FVector(1010.f, 10.f, 12.f));
					if ((Panel % 3) == 0 && Depth > 400.f)
					{
						const FVector GC = To3(P, (float)F.Loc.Z + FMath::Min(Depth * 0.55f, 500.f)) + In * 40.f;
						B.Glyph(GC, In, FMath::Clamp(Depth * 0.6f, 250.f, 600.f), B.Rng.RandRange(0, 7), (Panel / 3) % 3, false);
						if ((Panel % 6) == 0)
						{
							B.Light(GC + In * 300.f, (Panel / 3) % 2 ? L.Theme.GlowPrimary : L.Theme.GlowSecondary, 3000.f, 2200.f);
						}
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
			B.Light(FA.At(S * (FA.HalfWidth + 200.f), 700.f), L.Theme.GlowSecondary, 4500.f, 3000.f);
		}
		B.Light(FA.At(0.f, 1500.f), L.Theme.GlowPrimary, 5000.f, 3500.f);
		return true;
	}
}

void FApexSetPieces::BuildHarbor(FApexSetPieceBuilder& B)
{
	using namespace ApexSetPiecesHarbor;
	if (StartPlaza(B))
	{
		MarkBuilt(EApexSetPiece::H_StartPlaza);
	}
	if (SeveredSpan(B))
	{
		MarkBuilt(EApexSetPiece::H_SeveredSpan);
	}
	if (StackYard(B))
	{
		MarkBuilt(EApexSetPiece::H_StackYard);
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
