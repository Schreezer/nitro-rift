// NEON APEX — solar_canyon set pieces (world pass, Agent C).
//
// Point indices verified against ApexTrackLayouts.cpp (60 main points, shortcut SC0..SC8):
//   BoostPad 1, 2, SC4 · BigJump 9 (620, 610, +40 m, gap 70 m) and 39 (-275.4, 1610.8, +38 m, gap 55 m)
//   ShortcutStart 16 (right fork) · ShortcutEnd 27 · BarrelRoll 29 (830, 1680, lat +6) and 48 (-915.4, 894.5, lat -6)
//   Ramp 57 (-430.8, 0, lat -6.5). Daytime sunset track: the sun sits low in the west.
#include "ApexSetPieces.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexAssetRegistry.h"
#include "ApexTypes.h"

namespace ApexSetPiecesCanyon
{
	namespace SPM = ApexSetPieceMat;
	using FB = FApexSetPieceBuilder;
	using FFrame = FApexSetPieceBuilder::FFrame;

	inline FVector To3(const FVector2D& V, float Z = 0.f) { return FVector(V.X, V.Y, Z); }
	inline FVector UpV() { return FVector::UpVector; }
	inline float YawX(const FVector2D& D) { return ApexWorldMath::YawForLocalX(D); }

	FVector2D FacingTraffic(const FFrame& F, float Side, float ToeDeg)
	{
		const float T = FMath::DegreesToRadians(ToeDeg);
		return (-F.Fwd2D * FMath::Cos(T) - F.Right2D * (Side * FMath::Sin(T))).GetSafeNormal();
	}

	FLinearColor Amber() { return FLinearColor(1.f, 0.55f, 0.08f); }

	/** A parked camper (van or box truck) with a procedural stand-in when the traffic kit is missing. */
	void Camper(FB& B, const FVector2D& P, float Yaw, bool bTruck, const FLinearColor& Paint)
	{
		const float G = B.Ground(P);
		const FTransform X(FRotator(0.f, Yaw, 0.f), To3(P, G));
		if (B.Vehicle(FName(bTruck ? TEXT("SM_Traffic_BoxTruck") : TEXT("SM_Traffic_Van")), X, false, Paint))
		{
			return;
		}
		const FVector Fw = X.GetRotation().GetForwardVector();
		const FVector Up = UpV();
		const float Len = bTruck ? 760.f : 540.f;
		const float H = bTruck ? 330.f : 240.f;
		B.Box(SPM::Dark, To3(P, G + 35.f), Fw, Up, FVector(Len - 80.f, 220.f, 70.f));
		B.Paint(Paint, SPM::Concrete, To3(P, G + 70.f + H * 0.5f), Fw, Up, FVector(Len, 240.f, H));
		B.Box(SPM::Dark, To3(P, G + 70.f + H * 0.72f) + Fw * (Len * 0.5f - 20.f), Fw, Up, FVector(50.f, 230.f, H * 0.3f));
	}

	// ============================================================================================ pieces

	bool SundownStart(FB& B)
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
			for (float D = -16000.f; D <= 22000.f; D += 2000.f)
			{
				B.Claim(B.MainFrame(D).At2D(S * (Edge + 1500.f)), 1200.f);
			}
		}
		if (ApexWorldFlags::UseImportedStartGantry(B.Track))
		{
			FApexSetPieceOpts O;
			O.bCollision = true;
			B.Piece(EApexPiece::StartGantry, FTransform(FRotator(0.f, YawX(F0.Fwd2D), 0.f), F0.Loc), O);
		}

		// Three grandstands on the mesa side (right, the infield), standing crowd along the fence in front.
		const float Mesa = 1.f;
		for (int32 k = 0; k < 3; ++k)
		{
			B.GrandstandModule(B.MainFrame(-5000.f - 2000.f * k), Mesa, Edge + 600.f, k);
		}
		{
			const FFrame FC = B.MainFrame(-7000.f);
			const FVector2D Front = FC.At2D(Mesa * (Edge + 150.f));
			B.Crowd(To3(Front, B.Ground(Front)), -FC.Right2D * Mesa, 6500.f, 350.f, 45, 8000.f);
			B.Light(To3(FC.At2D(Mesa * (Edge + 800.f)), B.Ground(Front) + 900.f), FLinearColor(1.f, 0.8f, 0.6f), 4000.f, 3500.f);
		}
		for (int32 S = -1; S <= 1; S += 2)
		{
			B.FenceRun(0, -12000.f, 3000.f, (float)S);
		}

		// Festival camp on the other side: tents with string lights, campers parked behind them.
		const float Camp = -Mesa;
		const int32 GlowCycle[3] = { SPM::GlowPrimary, SPM::GlowSecondary, SPM::GlowAccent };
		const float RowLat[2] = { Edge + 1600.f, Edge + 2800.f };
		const int32 RowCount[2] = { B.Scaled(8, 3), B.Scaled(5, 2) };
		for (int32 r = 0; r < 2; ++r)
		{
			FVector Prev = FVector::ZeroVector;
			bool bPrev = false;
			for (int32 k = 0; k < RowCount[r]; ++k)
			{
				const FFrame F = B.MainFrame(4000.f + k * 1900.f + r * 900.f);
				const FVector2D P = F.At2D(Camp * RowLat[r]);
				if (!B.Clear(P, F.Fwd2D, 300.f, 300.f, 400.f))
				{
					bPrev = false;
					continue;
				}
				B.Stall(P, -F.Right2D * Camp, 460.f, GlowCycle[(k + r) % 3], true);
				const FVector Ridge = To3(P, B.Ground(P) + 345.f);
				if (r == 0 && bPrev)
				{
					B.LanternString(Prev, Ridge, 5, SPM::GlowAccent);
				}
				if (r == 0 && (k % 2) == 0)
				{
					B.Light(Ridge + Up * 150.f, FLinearColor(1.f, 0.65f, 0.3f), 2500.f, 2000.f);
				}
				Prev = Ridge;
				bPrev = true;
			}
		}
		{
			const FFrame FC = B.MainFrame(12000.f);
			const FVector2D Front = FC.At2D(Camp * (Edge + 400.f));
			B.Crowd(To3(Front, B.Ground(Front)), -FC.Right2D * Camp, 15000.f, 600.f, 50, 8000.f);
		}
		const FLinearColor Paints[5] = { FLinearColor(0.8f, 0.78f, 0.7f), FLinearColor(0.12f, 0.4f, 0.5f), FLinearColor(0.75f, 0.35f, 0.12f),
			FLinearColor(0.55f, 0.6f, 0.62f), FLinearColor(0.6f, 0.15f, 0.12f) };
		const int32 NumCampers = B.Scaled(9, 3);
		for (int32 k = 0; k < NumCampers; ++k)
		{
			const FFrame F = B.MainFrame(3000.f + k * 2100.f);
			const FVector2D P = F.At2D(Camp * (Edge + 4300.f + (k % 2) * 300.f));
			if (!B.Clear(P, F.Fwd2D, 400.f, 200.f, 500.f))
			{
				continue;
			}
			Camper(B, P, YawX(F.Fwd2D) + 60.f * Camp + B.Rng.FRandRange(-8.f, 8.f), (k % 3) == 1, Paints[B.Rng.RandRange(0, 4)]);
		}

		// Giant screen at the foot of the downhill, facing the cars coming down.
		const FFrame FBd = B.MainFrame(-25000.f);
		const FVector2D Base = FBd.At2D(Camp * (Edge + 2600.f));
		B.GiantBillboard(Base, B.Ground(Base), FacingTraffic(FBd, Camp, 20.f), 4);
		return true;
	}

	bool SolarGate(FB& B)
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
		const float Gap = J->Gap > 0.f ? J->Gap : 7000.f;
		const FFrame FL = B.MainFrame(DLip);
		const float LipZ = (float)FL.Loc.Z + J->Height;
		const FFrame FG = B.MainFrame(DLip + Gap * 0.5f);
		const FVector Fw = FG.Flat();
		const FVector Rt = FG.FlatRight();
		const float TowerLat = FG.HalfWidth + 1000.f;
		B.Claim(FG.At2D(0.f), Gap * 0.5f + 2500.f);

		// Twin lattice towers rising out of the ravine, outside the flight envelope.
		for (int32 S = -1; S <= 1; S += 2)
		{
			const FVector2D Base = FG.At2D(S * TowerLat);
			B.LatticeTower(Base, B.Ground(Base) - 100.f, LipZ + 3400.f, 350.f, FG.Fwd2D, SPM::Crane, SPM::GlowPrimary);
			B.Light(To3(Base, LipZ + 3500.f), Amber(), 4000.f, 3000.f);
		}

		// The banner: a truss between the tower tops carrying solar panels, 28 m+ above the lip (envelope top is +25 m).
		const float ChordLo = LipZ + 2850.f;
		const float ChordHi = LipZ + 3300.f;
		const FVector A0 = To3(FG.At2D(-TowerLat), 0.f);
		const FVector A1 = To3(FG.At2D(TowerLat), 0.f);
		B.Beam(SPM::Crane, FVector(A0.X, A0.Y, ChordLo), FVector(A1.X, A1.Y, ChordLo), 60.f);
		B.Beam(SPM::Crane, FVector(A0.X, A0.Y, ChordHi), FVector(A1.X, A1.Y, ChordHi), 60.f);
		const int32 Bays = 10;
		for (int32 k = 0; k < Bays; ++k)
		{
			const float U0 = -TowerLat + 2.f * TowerLat * k / Bays;
			const float U1 = -TowerLat + 2.f * TowerLat * (k + 1) / Bays;
			B.Beam(SPM::Crane, FG.At(U0, 0.f) * FVector(1, 1, 0) + FVector(0, 0, (k % 2) ? ChordLo : ChordHi),
				FG.At(U1, 0.f) * FVector(1, 1, 0) + FVector(0, 0, (k % 2) ? ChordHi : ChordLo), 30.f);
		}
		// Panels face the approaching jumper, tilted back so they catch the sky.
		const float Tilt = FMath::DegreesToRadians(30.f);
		const FVector PanelN = (-Fw * FMath::Cos(Tilt) + Up * FMath::Sin(Tilt)).GetSafeNormal();
		const int32 NumPanels = FMath::Max(4, FMath::FloorToInt((2.f * TowerLat - 600.f) / 420.f));
		for (int32 k = 0; k < NumPanels; ++k)
		{
			const float U = -TowerLat + 300.f + (k + 0.5f) * (2.f * TowerLat - 600.f) / NumPanels;
			const FVector C = FG.At(U, 0.f) * FVector(1, 1, 0) + FVector(0, 0, ChordHi + 170.f) - Fw * 40.f;
			B.Box(SPM::Dark, C, Rt, PanelN, FVector(400.f, 260.f, 12.f));
			B.Box(SPM::GlowSecondary, C + PanelN * 8.f, Rt, PanelN, FVector(400.f, 6.f, 4.f));
		}
		B.Box(SPM::GlowPrimary, FG.At(0.f, 0.f) * FVector(1, 1, 0) + FVector(0, 0, ChordLo - 50.f) - Fw * 40.f, Rt, Up, FVector(2.f * TowerLat - 400.f, 10.f, 22.f));
		B.Glyph(FG.At(0.f, 0.f) * FVector(1, 1, 0) + FVector(0, 0, ChordLo + 220.f) - Fw * 90.f, -Fw, 360.f, B.Rng.RandRange(0, 7), 0, true);

		// Amber checkpoint ring 35 m past the lip, centred 7 m above it (static, so the tint applies).
		const FLinearColor RingTint = Amber();
		const FVector RingC = To3(B.MainFrame(DLip + 3500.f).At2D(0.f), LipZ + 700.f);
		B.HoloRing(RingC, FL.Fwd2D, 1.f, 0.f, 0.f, &RingTint, SPM::GlowPrimary);
		B.Light(RingC, RingTint, 5000.f, 4000.f);

		// Crowds and fences on both ravine rims.
		const float RimD[2] = { DLip - 1600.f, DLip + Gap + 1600.f };
		for (int32 e = 0; e < 2; ++e)
		{
			const FFrame Fr = B.MainFrame(RimD[e]);
			for (int32 S = -1; S <= 1; S += 2)
			{
				const FVector2D Front = Fr.At2D(S * (Fr.HalfWidth + B.Wall + 500.f));
				if (B.Query->RoadClearance(Front, 2000.f) < 300.f)
				{
					continue;
				}
				B.Crowd(To3(Front, B.Ground(Front)), -Fr.Right2D * (float)S, 2600.f, 450.f, 22, 8000.f);
			}
		}
		for (int32 S = -1; S <= 1; S += 2)
		{
			B.FenceRun(0, DLip - 3000.f, DLip - 300.f, (float)S);
		}

		// A wrecked box truck smoking on the ravine floor.
		const FVector2D WreckP = FG.At2D(-1500.f, 500.f);
		const float Gw = B.Ground(WreckP);
		if (LipZ - Gw > 800.f)
		{
			const FTransform WX(FRotator(0.f, YawX(FG.Fwd2D) + 35.f, 0.f), To3(WreckP, Gw));
			if (!B.Vehicle(FName(TEXT("SM_Traffic_BoxTruck")), WX, true, FLinearColor(0.7f, 0.68f, 0.6f)))
			{
				const FVector WF = WX.GetRotation().GetForwardVector();
				const FVector Roll = (Up + WX.GetRotation().GetRightVector() * 0.2f).GetSafeNormal();
				B.Box(SPM::Dark, To3(WreckP, Gw + 40.f), WF, Up, FVector(700.f, 230.f, 80.f));
				B.Paint(FLinearColor(0.55f, 0.52f, 0.46f), SPM::Concrete, To3(WreckP, Gw + 230.f) - WF * 90.f, WF, Roll, FVector(520.f, 270.f, 300.f));
				B.Paint(FLinearColor(0.3f, 0.06f, 0.03f), SPM::Crane, To3(WreckP, Gw + 170.f) + WF * 270.f, WF, Roll, FVector(190.f, 250.f, 230.f));
			}
			if (B.Anchors)
			{
				B.Anchors->SteamVents.Add(To3(WreckP, Gw + 250.f));
			}
		}
		return true;
	}

	bool QuarryLedge(FB& B)
	{
		const FApexTrackLayout& L = *B.Layout;
		const int32 PS = FApexSetPieces::ResolvePoint(L, 16, EApexTrackFlag::ShortcutStart);
		const int32 PE = FApexSetPieces::ResolvePoint(L, 27, EApexTrackFlag::ShortcutEnd);
		const int32 SR = B.ShortcutRoad(0);
		if (PS == INDEX_NONE || PE == INDEX_NONE || SR == INDEX_NONE || L.Shortcuts.Num() == 0)
		{
			return false;
		}
		const FVector Up = UpV();
		const FApexShortcutLayout& SL = L.Shortcuts[0];
		const float Sd = SL.Side >= 0.f ? 1.f : -1.f;   // fork side; the cliff is on the shortcut's same side (BuildCanyon)
		const float Cliff = Sd;
		const FApexTrackRoad& Road = B.Track->GetRoad(SR);
		const float Len = Road.Length;

		// SHORTCUT sign (arrow right) 120 m before the fork.
		const FFrame FS = B.MainFrame(B.MainD(PS) - 12000.f);
		const FVector SignBase = B.Roadside(FS, Sd, 250.f);
		B.TrafficSign(EApexPiece::ShortcutSign, SignBase, FS.Fwd2D, Sd > 0.f ? 1.f : 0.f, SPM::GlowPrimary, (int32)Sd);
		B.Light(SignBase + Up * 300.f, Amber(), 2500.f, 1800.f);

		// Claim the ledge corridor on the cliff side.
		for (float D = Len * 0.1f; D < Len * 0.9f; D += 2000.f)
		{
			B.Claim(B.Frame(SR, D).At2D(Cliff * (B.Frame(SR, D).HalfWidth + 600.f)), 700.f);
		}

		// Scaffold clusters against the cliff face (between the ledge wall and the cliff blocks).
		const bool bBays = B.HasPiece(EApexPiece::SP_ScaffoldBay);
		const float Fracs[3] = { 0.3f, 0.5f, 0.7f };
		for (float Fr : Fracs)
		{
			const FFrame F = B.Frame(SR, Len * Fr);
			const FVector Fw = F.Flat();
			const float Lat = Cliff * (F.HalfWidth + B.Wall + 220.f);
			const FVector2D C = F.At2D(Lat);
			if (!B.Clear(C, F.Fwd2D, 800.f, 80.f, 100.f))
			{
				continue;
			}
			const float G = FMath::Max(B.Ground(C), (float)F.Loc.Z - 60.f);
			const int32 Cols = 6;
			const int32 Rows = B.Scaled(5, 3);
			if (bBays)
			{
				FApexSetPieceOpts O;
				O.CullDistance = 60000.f;
				for (int32 c = 0; c < Cols; ++c)
				{
					for (int32 r = 0; r < Rows; ++r)
					{
						const FVector2D P = C + F.Fwd2D * ((c - (Cols - 1) * 0.5f) * 260.f);
						B.Piece(EApexPiece::SP_ScaffoldBay, FTransform(FRotator(0.f, YawX(F.Fwd2D), 0.f), To3(P, G + r * 220.f)), O);
					}
				}
			}
			else
			{
				const float H = Rows * 220.f;
				for (int32 c = 0; c <= Cols; ++c)
				{
					for (int32 d = -1; d <= 1; d += 2)
					{
						const FVector2D P = C + F.Fwd2D * ((c - Cols * 0.5f) * 260.f) + F.Right2D * (d * 60.f);
						B.Box(SPM::Crane, To3(P, G + H * 0.5f), Fw, Up, FVector(12.f, 12.f, H));
					}
				}
				for (int32 r = 1; r <= Rows; ++r)
				{
					B.Box(SPM::Crane, To3(C, G + r * 220.f), Fw, Up, FVector(Cols * 260.f, 130.f, 14.f));
					B.Beam(SPM::Crane, To3(C - F.Fwd2D * (Cols * 130.f), G + (r - 1) * 220.f), To3(C + F.Fwd2D * (Cols * 130.f), G + r * 220.f), 8.f);
				}
			}
			B.Box(SPM::Lamp, To3(C, G + Rows * 220.f + 60.f) - F.FlatRight() * (Cliff * 70.f), -F.FlatRight() * Cliff, Up, FVector(14.f, 300.f, 80.f));
			B.Light(To3(C, G + Rows * 220.f) - F.FlatRight() * (Cliff * 400.f), FLinearColor(1.f, 0.85f, 0.65f), 3500.f, 2500.f);
		}

		// Tower crane up on the mesa, jib reaching over the ledge.
		{
			const FFrame F = B.Frame(SR, Len * 0.5f);
			const FVector2D Base = F.At2D(Cliff * (F.HalfWidth + 4000.f));
			const FVector2D JibDir = -F.Right2D * Cliff;
			const float G = B.Ground(Base);
			B.Claim(Base, 800.f);
			FApexSetPieceOpts O;
			O.bCollision = true;   // footing and mast only (jib hulls are out of reach)
			if (!B.Piece(EApexPiece::SP_TowerCrane, FTransform(FRotator(0.f, YawX(JibDir), 0.f), To3(Base, G)), O))
			{
				const FVector J3 = To3(JibDir);
				const float MastH = 6000.f;
				B.Box(SPM::Concrete, To3(Base, G + 60.f), J3, Up, FVector(700.f, 700.f, 160.f), true);
				B.Box(SPM::Crane, To3(Base, G + MastH * 0.5f), J3, Up, FVector(200.f, 200.f, MastH), true);
				const FVector Top = To3(Base, G + MastH);
				B.Box(SPM::Crane, Top + Up * 150.f, J3, Up, FVector(400.f, 300.f, 300.f));
				B.Beam(SPM::Crane, Top + Up * 320.f - J3 * 1500.f, Top + Up * 320.f + J3 * 5500.f, 140.f);
				B.Box(SPM::Concrete, Top + Up * 220.f - J3 * 1350.f, J3, Up, FVector(300.f, 350.f, 300.f));
				B.Beam(SPM::Crane, Top + Up * 900.f, Top + Up * 390.f + J3 * 5200.f, 30.f);
				B.Beam(SPM::Crane, Top + Up * 900.f, Top + Up * 390.f - J3 * 1400.f, 30.f);
				B.Box(SPM::Crane, Top + Up * 600.f, J3, Up, FVector(120.f, 120.f, 600.f));
				B.Cyl(SPM::Beacon, Top + Up * 940.f, Up, 60.f, 60.f);
				B.Cyl(SPM::Beacon, Top + Up * 420.f + J3 * 5450.f, Up, 50.f, 50.f);
				const FVector Hook = Top + J3 * 3200.f;
				B.Beam(SPM::Dark, Hook + Up * 250.f, Hook - Up * 2500.f, 6.f);
				B.Paint(FLinearColor(0.45f, 0.3f, 0.04f), SPM::Crane, Hook - Up * 2700.f, J3, Up, FVector(600.f, 120.f, 120.f));
			}
		}

		// Conveyors crossing over the ledge road, 11 m+ above it, on trestles beyond both walls.
		const float ConvFr[2] = { 0.38f, 0.62f };
		for (float Fr : ConvFr)
		{
			const FFrame F = B.Frame(SR, Len * Fr);
			const FVector2D PHi = F.At2D(Cliff * (F.HalfWidth + 1500.f));
			const FVector2D PLo = F.At2D(-Cliff * (F.HalfWidth + 1800.f));
			const float ZHi = (float)F.Loc.Z + 2000.f;
			const float ZLo = (float)F.Loc.Z + 1100.f;
			const FVector A = To3(PHi, ZHi);
			const FVector C = To3(PLo, ZLo);
			if (B.Query->RoadClearance(PLo, 2000.f) < 300.f || B.Query->RoadClearance(PHi, 2000.f) < 300.f)
			{
				continue;
			}
			B.Beam(SPM::Crane, A, C, 160.f);
			B.Beam(SPM::Dark, A + Up * 95.f, C + Up * 95.f, 120.f);
			B.Beam(SPM::GlowAccent, A - Up * 90.f, C - Up * 90.f, 10.f);
			const FVector2D Ends[2] = { PHi, PLo };
			const float EndZ[2] = { ZHi, ZLo };
			for (int32 e = 0; e < 2; ++e)
			{
				const float G = B.Ground(Ends[e]);
				B.Box(SPM::Crane, To3(Ends[e], (G + EndZ[e]) * 0.5f), F.Flat(), Up, FVector(140.f, 140.f, EndZ[e] - G), true);
			}
			B.Box(SPM::Rock1, To3(PLo, B.Ground(PLo) + 150.f) - F.FlatRight() * (Cliff * 350.f), F.Flat(), Up, FVector(500.f, 450.f, 300.f));
		}

		// Floodlights on the open side, aimed at the cliff.
		const float FloodFr[3] = { 0.2f, 0.45f, 0.8f };
		for (float Fr : FloodFr)
		{
			const FFrame F = B.Frame(SR, Len * Fr);
			const FVector2D P = F.At2D(-Cliff * (F.HalfWidth + B.Wall + 500.f));
			if (B.Query->RoadClearance(P, 2000.f) < 300.f)
			{
				continue;
			}
			B.FloodMast(P, 1800.f, F.Right2D * Cliff, FLinearColor(1.f, 0.9f, 0.75f));
		}
		return true;
	}

	const FApexTrackFeature* ArchRoll(FB& B)
	{
		const int32 P = FApexSetPieces::ResolvePoint(*B.Layout, 29, EApexTrackFlag::BarrelRoll);
		if (P == INDEX_NONE)
		{
			return nullptr;
		}
		const FApexTrackFeature* F = B.FindFeature((uint8)EApexTrackFeatureType::BarrelRoll, 0, B.MainD(P), 600.f);
		if (!F)
		{
			return nullptr;
		}
		B.RollRockArch(*F);
		// Amber neon on the lintel: a glyph on the exit face and a strip along the underside.
		const FFrame Fr = B.MainFrame(F->Distance - F->Length * 0.5f);
		const float BeamZ = (float)Fr.Loc.Z + 2700.f;
		const FVector Up = UpV();
		B.Glyph(FVector(Fr.Loc.X, Fr.Loc.Y, BeamZ + 380.f) + Fr.Flat() * 460.f, Fr.Flat(), 520.f, B.Rng.RandRange(0, 7), 0, false);
		B.Box(SPM::GlowPrimary, FVector(Fr.Loc.X, Fr.Loc.Y, BeamZ - 12.f), Fr.FlatRight(), Up, FVector(2.f * (Fr.HalfWidth + B.Wall + 700.f), 40.f, 14.f));
		const FLinearColor Tint = Amber();
		B.RollHoloRing(*F, &Tint, SPM::GlowPrimary);
		B.Light(FVector(Fr.Loc.X, Fr.Loc.Y, BeamZ - 400.f), Tint, 4000.f, 3000.f);
		return F;
	}

	bool MesaTwoLeap(FB& B)
	{
		const FApexTrackLayout& L = *B.Layout;
		const int32 P = FApexSetPieces::ResolvePoint(L, 39, EApexTrackFlag::BigJump);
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
		const float Gap = J->Gap > 0.f ? J->Gap : 5500.f;

		// The receiver: the jump points west at the Solar Spire, so light the landing and frame it with glow pylons.
		const FFrame FR = B.MainFrame(DLip + Gap + 1200.f);
		B.Light(FR.At(0.f, 700.f), FLinearColor(1.f, 0.75f, 0.45f), 8000.f, 4500.f);
		const FFrame FP = B.MainFrame(DLip + Gap + J->LandingLength + 600.f);
		for (int32 S = -1; S <= 1; S += 2)
		{
			const FVector2D Base = FP.At2D(S * (FP.HalfWidth + B.Wall + 800.f));
			if (B.Query->RoadClearance(Base, 2000.f) < 400.f)
			{
				continue;
			}
			B.Claim(Base, 400.f);
			const float G = B.Ground(Base);
			const float H = (float)FP.Loc.Z - G + 1400.f;
			B.Box(SPM::Dark, To3(Base, G + H * 0.5f), FP.Flat(), Up, FVector(160.f, 160.f, H), true);
			B.Box(SPM::GlowPrimary, To3(Base, G + H * 0.5f) - To3(FP.Right2D) * (S * 82.f), FP.Flat(), Up, FVector(30.f, 8.f, H - 100.f));
			B.Cyl(SPM::Beacon, To3(Base, G + H + 60.f), Up, 70.f, 80.f);
			B.Light(To3(Base, G + H - 200.f), Amber(), 3500.f, 2500.f);
		}

		// Crowd on the mesa top flanking the run-up, behind fences, plus two screens facing the approach.
		const FFrame FC = B.MainFrame(DLip - 2500.f);
		for (int32 S = -1; S <= 1; S += 2)
		{
			const FVector2D Front = FC.At2D(S * (FC.HalfWidth + B.Wall + 500.f));
			if (B.Query->RoadClearance(Front, 2000.f) >= 300.f)
			{
				B.Claim(Front + FC.Right2D * (S * 300.f), 900.f);
				B.Crowd(To3(Front, B.Ground(Front)), -FC.Right2D * (float)S, 3000.f, 450.f, 26, 8000.f);
			}
			B.FenceRun(0, DLip - 4200.f, DLip - 800.f, (float)S);
			const FFrame FB2 = B.MainFrame(DLip - 6000.f);
			const FVector2D BB = FB2.At2D(S * (FB2.HalfWidth + B.Wall + 1200.f));
			if (B.Query->RoadClearance(BB, 2000.f) >= 600.f && B.Claim(BB, 500.f))
			{
				B.SmallBillboard(BB, B.Ground(BB), FacingTraffic(FB2, (float)S, 15.f), 2 + S);
			}
		}
		return true;
	}

	const FApexTrackFeature* CommsArray(FB& B)
	{
		const int32 P = FApexSetPieces::ResolvePoint(*B.Layout, 48, EApexTrackFlag::BarrelRoll);
		if (P == INDEX_NONE)
		{
			return nullptr;
		}
		const FApexTrackFeature* F = B.FindFeature((uint8)EApexTrackFeatureType::BarrelRoll, 0, B.MainD(P), 600.f);
		if (!F)
		{
			return nullptr;
		}
		const FVector Up = UpV();
		const FLinearColor Cyan = B.Layout->Theme.GlowSecondary;

		// Comms gantry over the roll: lattice masts outside the envelope, a truss 24..27 m up, small dishes, cyan strip.
		const FFrame Fr = B.MainFrame(F->Distance - F->Length * 0.5f);
		const float TowerLat = Fr.HalfWidth + B.Wall + 700.f + 175.f;
		bool bClear = true;
		for (int32 S = -1; S <= 1 && bClear; S += 2)
		{
			bClear = B.Query->RoadClearance(Fr.At2D(S * TowerLat), 3000.f) >= 400.f;
		}
		if (bClear)
		{
			B.Claim(Fr.At2D(0.f), TowerLat + 600.f);
			const float RoadZ = (float)Fr.Loc.Z;
			for (int32 S = -1; S <= 1; S += 2)
			{
				const FVector2D Base = Fr.At2D(S * TowerLat);
				B.LatticeTower(Base, B.Ground(Base) - 100.f, RoadZ + 3000.f, 350.f, Fr.Fwd2D, SPM::Dark, SPM::GlowSecondary);
			}
			const FVector A0 = Fr.At(-TowerLat, 2700.f);
			const FVector A1 = Fr.At(TowerLat, 2700.f);
			B.Beam(SPM::Dark, A0, A1, 70.f);
			B.Beam(SPM::Dark, A0 - Up * 300.f, A1 - Up * 300.f, 50.f);
			for (int32 k = 0; k <= 8; ++k)
			{
				const float T = (float)k / 8.f;
				B.Beam(SPM::Dark, FMath::Lerp(A0, A1, T) - Up * 300.f, FMath::Lerp(A0, A1, FMath::Min(1.f, T + 0.125f)), 18.f);
			}
			B.Box(SPM::GlowSecondary, Fr.At(0.f, 2380.f), Fr.FlatRight(), Up, FVector(2.f * TowerLat - 300.f, 40.f, 12.f));
			const FVector Face = -Fr.Flat();
			for (int32 k = -1; k <= 1; ++k)
			{
				const FVector Pd = Fr.At(k * TowerLat * 0.55f, 2740.f);
				FApexSetPieceOpts O;
				O.CullDistance = 80000.f;
				if (!B.Named(FName(TEXT("SM_Prop_SatelliteDish")), FTransform(FRotator(0.f, YawX(FVector2D(Face.X, Face.Y)), 0.f), Pd, FVector(2.5f)), O))
				{
					const FVector Axis = (Face + Up * 0.8f).GetSafeNormal();
					B.Cyl(SPM::Dark, Pd + Up * 120.f, Up, 30.f, 240.f);
					B.Cyl(SPM::Concrete, Pd + Up * 260.f, Axis, 260.f, 30.f);
				}
			}
			B.Light(Fr.At(0.f, 2200.f), Cyan, 5000.f, 3500.f);
		}
		else
		{
			B.RollRockArch(*F);
		}

		// The giant dish on the right rim, aimed over the road at the sky.
		const FFrame Fd = B.MainFrame(F->Distance + 3000.f);
		const FVector2D DishP = Fd.At2D(Fd.HalfWidth + 4500.f);
		if (B.Clear(DishP, Fd.Fwd2D, 1200.f, 1200.f, 600.f) && B.Claim(DishP, 1500.f))
		{
			const float G = B.Ground(DishP);
			const FVector2D Aim = -Fd.Right2D;   // toward the road
			FApexSetPieceOpts O;
			O.bCollision = true;
			if (!B.Named(FName(TEXT("SM_Prop_SatelliteDish")), FTransform(FRotator(0.f, YawX(Aim), 0.f), To3(DishP, G), FVector(15.f)), O))
			{
				const FVector A3 = To3(Aim);
				B.Box(SPM::Concrete, To3(DishP, G + 600.f), A3, Up, FVector(700.f, 700.f, 1200.f), true);
				B.Box(SPM::Dark, To3(DishP, G + 1350.f), A3, Up, FVector(300.f, 900.f, 300.f));
				const FVector Axis = (A3 * FMath::Cos(FMath::DegreesToRadians(40.f)) + Up * FMath::Sin(FMath::DegreesToRadians(40.f))).GetSafeNormal();
				const FVector Dc = To3(DishP, G + 1900.f);
				B.Cyl(SPM::Concrete, Dc, Axis, 2400.f, 200.f);
				B.Cyl(SPM::GlowSecondary, Dc - Axis * 20.f, Axis, 2470.f, 40.f);
				const FVector Focus = Dc + Axis * 900.f;
				const FVector Side = FVector::CrossProduct(Axis, Up).GetSafeNormal();
				const FVector Perp = FVector::CrossProduct(Side, Axis).GetSafeNormal();
				for (int32 k = 0; k < 3; ++k)
				{
					const float Ang = 2.f * UE_PI * k / 3.f;
					B.Beam(SPM::Dark, Dc + (Side * FMath::Cos(Ang) + Perp * FMath::Sin(Ang)) * 1150.f + Axis * 100.f, Focus, 20.f);
				}
				B.Cyl(SPM::Beacon, Focus, Axis, 90.f, 120.f);
			}
			for (int32 S = -1; S <= 1; S += 2)
			{
				const FVector2D Bp = DishP + Fd.Fwd2D * (S * 900.f);
				const float Gb = B.Ground(Bp);
				B.Cyl(SPM::Dark, To3(Bp, Gb + 900.f), Up, 30.f, 1800.f);
				B.Cyl(SPM::Beacon, To3(Bp, Gb + 1830.f), Up, 60.f, 60.f);
			}
			B.Light(To3(DishP, G + 2400.f) + To3(Aim) * 800.f, Cyan, 5000.f, 4000.f);
		}

		B.RollHoloRing(*F, nullptr, SPM::GlowSecondary);
		return F;
	}

	bool DownhillRun(FB& B)
	{
		const FApexTrackLayout& L = *B.Layout;
		const int32 P = FApexSetPieces::ResolvePoint(L, 57, EApexTrackFlag::Ramp);
		if (P == INDEX_NONE)
		{
			return false;
		}
		const float DR = B.MainD(P);
		const FApexTrackFeature* K = B.FindFeature((uint8)EApexTrackFeatureType::Kicker, 0, DR, 600.f);
		const float KLat = K ? K->Lateral : L.Points[P].FeatureLateral;
		const float KSide = KLat < 0.f ? -1.f : 1.f;
		const float KLen = K ? K->Length : 1600.f;

		// A row of screens down the open side of the hill, facing the cars.
		const int32 NumBoards = B.Scaled(4, 2);
		for (int32 k = 0; k < NumBoards; ++k)
		{
			const FFrame F = B.MainFrame(DR - 16000.f + k * 4500.f);
			const FVector2D Base = F.At2D(-KSide * (F.HalfWidth + B.Wall + 900.f));
			if (B.Query->RoadClearance(Base, 2000.f) < 500.f || !B.Claim(Base, 500.f))
			{
				continue;
			}
			B.SmallBillboard(Base, B.Ground(Base), FacingTraffic(F, -KSide, 15.f), k);
		}

		// Chevrons: on the kicker side they point at the kicker lane, on the far side they point the way round.
		const EApexPiece Toward = KSide < 0.f ? EApexPiece::ChevronL : EApexPiece::ChevronR;
		const EApexPiece Away = KSide < 0.f ? EApexPiece::ChevronR : EApexPiece::ChevronL;
		for (int32 k = 0; k < 2; ++k)
		{
			const FFrame F = B.MainFrame(DR - KLen - 5000.f + k * 2000.f);
			B.TrafficSign(Toward, B.Roadside(F, KSide, 150.f), F.Fwd2D, 0.f, SPM::GlowPrimary, (int32)KSide);
			B.TrafficSign(Away, B.Roadside(F, -KSide, 150.f), F.Fwd2D, 0.f, SPM::GlowPrimary, (int32)(-KSide));
		}

		// Hazard board just before the kicker.
		const FFrame FH = B.MainFrame(DR - KLen - 600.f);
		B.TrafficSign(EApexPiece::HazardBoard, B.Roadside(FH, KSide, 150.f), FH.Fwd2D, 0.f, SPM::GlowAccent, 0);
		B.Light(FH.At(KSide * (FH.HalfWidth + 300.f), 400.f), L.Theme.GlowAccent, 3000.f, 2200.f);
		return true;
	}
}

void FApexSetPieces::BuildCanyon(FApexSetPieceBuilder& B)
{
	using namespace ApexSetPiecesCanyon;
	if (SundownStart(B))
	{
		MarkBuilt(EApexSetPiece::C_SundownStart);
	}
	if (SolarGate(B))
	{
		MarkBuilt(EApexSetPiece::C_SolarGate);
	}
	if (QuarryLedge(B))
	{
		MarkBuilt(EApexSetPiece::C_QuarryLedge);
	}
	TArray<const FApexTrackFeature*> Covered;
	if (const FApexTrackFeature* Roll = ArchRoll(B))
	{
		Covered.Add(Roll);
		MarkBuilt(EApexSetPiece::C_ArchRoll);
	}
	if (MesaTwoLeap(B))
	{
		MarkBuilt(EApexSetPiece::C_MesaTwoLeap);
	}
	if (const FApexTrackFeature* Roll = CommsArray(B))
	{
		Covered.Add(Roll);
		MarkBuilt(EApexSetPiece::C_CommsArray);
	}
	if (DownhillRun(B))
	{
		MarkBuilt(EApexSetPiece::C_DownhillRun);
	}
	// Any other barrel roll (a layout edit) keeps the classic rock arch, so the scenery can skip its own.
	const FLinearColor Tint = Amber();
	for (const FApexTrackFeature& F : B.Track->GetFeatures())
	{
		if (F.Type == EApexTrackFeatureType::BarrelRoll && !Covered.Contains(&F))
		{
			B.RollRockArch(F);
			B.RollHoloRing(F, &Tint, SPM::GlowPrimary);
		}
	}
	bRollLandmarks = true;
}
