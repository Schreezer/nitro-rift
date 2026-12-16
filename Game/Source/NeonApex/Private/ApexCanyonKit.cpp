// NEON APEX — Solar Canyon desert kit placement. See ApexCanyonKit.h for the overview and the asset contract.
#include "ApexCanyonKit.h"

#include "ApexAssetRegistry.h"
#include "ApexScenery.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexTypes.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInterface.h"
#include "Math/RandomStream.h"
#include "UObject/UObjectGlobals.h"

namespace ApexCanyonKitImpl
{
	const FName GCliffs(TEXT("environment_canyon_cliffs"));
	const FName GForm(TEXT("environment_canyon_formations"));
	const FName GBoulders(TEXT("environment_canyon_boulders"));
	const FName GFlora(TEXT("environment_canyon_flora"));
	const FName GMesas(TEXT("environment_canyon_mesas"));
	const FName GGround(TEXT("environment_canyon_ground"));

	enum EProf : int32 { P15 = 0, P30 = 1, P60 = 2 };

	inline FVector2D To2(const FVector& V) { return FVector2D(V.X, V.Y); }
	inline FVector To3(const FVector2D& V, float Z) { return FVector(V.X, V.Y, Z); }
	inline FVector2D Flat(const FVector& V) { return FVector2D(V.X, V.Y).GetSafeNormal(); }
	inline float YawOf(const FVector2D& D) { return FMath::RadiansToDegrees(FMath::Atan2((float)D.Y, (float)D.X)); }
	inline FVector2D DirOf(float YawDeg) { const float R = FMath::DegreesToRadians(YawDeg); return FVector2D(FMath::Cos(R), FMath::Sin(R)); }
	inline float NormDeg(float A) { return FRotator::NormalizeAxis(A); }
	/** Heights snap to 4 m so the kit's geometry ledges (3/4, 7/8, 11/12 m) stay on the world strata band edges. */
	inline float SnapDown4m(float Z) { return FMath::FloorToFloat(Z / 400.f) * 400.f; }

	struct FObb
	{
		FVector2D C = FVector2D::ZeroVector;
		FVector2D AX = FVector2D(1.f, 0.f);
		FVector2D Half = FVector2D(100.f, 100.f);
		bool Contains(const FVector2D& P, float Margin) const
		{
			const FVector2D V = P - C;
			const FVector2D AY(-AX.Y, AX.X);
			return FMath::Abs((float)FVector2D::DotProduct(V, AX)) <= Half.X + Margin && FMath::Abs((float)FVector2D::DotProduct(V, AY)) <= Half.Y + Margin;
		}
	};

	/** World OBB of a mesh's local bounds under a yaw-only transform (scale applied). */
	inline FObb ObbOf(const FBox& LocalBox, const FTransform& X)
	{
		FObb O;
		const FVector S = X.GetScale3D();
		const FVector Lc = LocalBox.GetCenter() * S;
		O.C = To2(X.GetRotation().RotateVector(Lc) + X.GetLocation());
		O.AX = Flat(X.GetRotation().GetAxisX());
		const FVector E = LocalBox.GetExtent() * S.GetAbs();
		O.Half = FVector2D(E.X, E.Y);
		return O;
	}

	inline FTransform SocketOr(const UStaticMesh* Mesh, const TCHAR* Name, const FTransform& Fallback)
	{
		const FString Names[2] = { FString(Name), FString(TEXT("SOCKET_")) + Name };
		for (const FString& N : Names)
		{
			if (const UStaticMeshSocket* S = Mesh->FindSocket(FName(*N)))
			{
				return FTransform(S->RelativeRotation, S->RelativeLocation, FVector::OneVector);
			}
		}
		return Fallback;
	}

	/** One modular cliff piece (sockets read from the mesh, X = direction of travel from Start to End). */
	struct FCliffPiece
	{
		UStaticMesh* Mesh = nullptr;
		FTransform Start;
		FTransform End;
		int32 ProfStart = P30;
		int32 ProfEnd = P30;
		bool bCorner = false;
		FBox Box = FBox(ForceInit);
	};

	/** A piece as met when walking along it forward (left-side walls) or end to start (right-side walls, yawed 180). */
	struct FTraversal
	{
		FTransform Entry;
		FTransform Exit;
		int32 ProfIn = P30;
		int32 ProfOut = P30;
		float Turn = 0.f;          // exit heading - entry heading, deg
		FVector Advance = FVector::ZeroVector;   // exit position in the entry frame
	};

	inline FTraversal Traverse(const FCliffPiece& P, bool bReverse)
	{
		const FTransform Flip(FRotator(0.f, 180.f, 0.f));
		FTraversal T;
		T.Entry = bReverse ? Flip * P.End : P.Start;
		T.Exit = bReverse ? Flip * P.Start : P.End;
		T.ProfIn = bReverse ? P.ProfEnd : P.ProfStart;
		T.ProfOut = bReverse ? P.ProfStart : P.ProfEnd;
		const FTransform Rel = T.Exit * T.Entry.Inverse();
		T.Turn = NormDeg((float)Rel.Rotator().Yaw);
		T.Advance = Rel.GetLocation();
		return T;
	}

	struct FPlaced
	{
		const FCliffPiece* Piece = nullptr;
		FTransform X;
	};

}

using namespace ApexCanyonKitImpl;

struct FApexCanyonKit::FImpl
{
	FApexWorldContext Ctx;
	const TArray<FApexSceneryRavine>& Ravines;
	float Wall = 45.f;
	const AApexTrack* Track = nullptr;
	IApexWorldQuery* Q = nullptr;
	IApexInstanceSink* Sink = nullptr;
	UApexAssetRegistry* Reg = nullptr;
	FApexCanyonKitResult Res;

	TArray<FObb> Solids;                 // placed rock (walls, arch, buttes, hoodoos): scatter keeps out
	struct FToe { FTransform X; float HalfLen = 1500.f; };
	TArray<FToe> Toes;                   // wall pieces, for scree / rockfall dressing
	TArray<FVector2D> BoulderSpots;      // big boulders, flora likes their lee

	// cliff kit
	TArray<FCliffPiece> Pieces;
	const FCliffPiece* Straight[3][2] = { { nullptr, nullptr }, { nullptr, nullptr }, { nullptr, nullptr } };   // [profile][long, short]
	const FCliffPiece* Up[2] = { nullptr, nullptr };   // P15->P30, P30->P60
	TArray<const FCliffPiece*> Corners;
	const FCliffPiece* Convex60 = nullptr;

	FImpl(const FApexWorldContext& InCtx, const TArray<FApexSceneryRavine>& InRavines, float InWall)
		: Ctx(InCtx), Ravines(InRavines), Wall(InWall), Track(InCtx.Track), Q(InCtx.Query), Sink(InCtx.Sink), Reg(InCtx.Registry)
	{
	}

	// ------------------------------------------------------------------------------------------------ helpers
	UStaticMesh* Mesh(const TCHAR* Name) const { return Reg ? Reg->GetMesh(FName(Name)) : nullptr; }

	void Emit(UStaticMesh* M, FName Group, const FTransform& X, EApexWorldLayer Layer, bool bCollision, bool bShadow, float Cull, bool bLumen,
		float Variant = 0.f, UMaterialInterface* Mat0 = nullptr, int32 ForcedLod = 0)
	{
		FApexDrawKey K;
		K.Mesh = M;
		K.Material0 = Mat0;
		K.Group = Group;
		K.Layer = Layer;
		K.bCollision = bCollision;
		K.bShadow = bShadow;
		K.CullDistance = Cull;
		K.ForcedLod = ForcedLod;
		K.bLumen = bLumen;
		FApexInstanceDesc I;
		I.Xform = X;
		I.CD[ApexWorldCD::Variant] = Variant;
		I.CD[ApexWorldCD::Phase] = FMath::Frac(float(X.GetLocation().X * 0.00013 + X.GetLocation().Y * 0.00029));
		Sink->Add(K, I);
	}

	bool InSolid(const FVector2D& P, float Margin) const
	{
		for (const FObb& O : Solids)
		{
			if (O.Contains(P, Margin))
			{
				return true;
			}
		}
		return false;
	}

	float RoadLen(int32 Rd) const { return Track->GetRoad(Rd).Length; }

	const FApexTrackSample& SampleAt(int32 Rd, float D) const
	{
		const FApexTrackRoad& Road = Track->GetRoad(Rd);
		float Dd = D;
		if (Road.bClosed && Road.Length > 0.f)
		{
			Dd = FMath::Fmod(Dd + Road.Length * 4.f, Road.Length);
		}
		const int32 I = FMath::Clamp(FMath::RoundToInt(Dd / FMath::Max(Road.Spacing, 1.f)), 0, Road.Samples.Num() - 1);
		return Road.Samples[I];
	}

	/** Main-road distance window of the town ("Strip": control points 57..3, the start straight) plus a margin. */
	bool InStrip(float D) const
	{
		const FApexTrackRoad& Main = Track->GetRoad(0);
		if (!Ctx.Layout || Ctx.Layout->Points.Num() <= 57 || Main.ControlDistances.Num() <= 57)
		{
			return false;
		}
		const float A = Main.ControlDistances[57] - 6000.f;
		const float B = Main.ControlDistances[3] + 6000.f;
		const float L = Main.Length;
		const float Dd = FMath::Fmod(D + L * 4.f, L);
		const float Aa = FMath::Fmod(A + L * 4.f, L);
		const float Bb = FMath::Fmod(B + L * 4.f, L);
		return Aa <= Bb ? (Dd >= Aa && Dd <= Bb) : (Dd >= Aa || Dd <= Bb);
	}

	/** Tunnel portals and barrel rolls keep their surroundings (set pieces dress them). */
	bool NearReservedFeature(int32 Rd, float D) const
	{
		for (const FApexTrackFeature& F : Track->GetFeatures())
		{
			if (F.Road != Rd)
			{
				continue;
			}
			if (F.Type == EApexTrackFeatureType::TunnelPortal && FMath::Abs(D - F.Distance) < 8000.f)
			{
				return true;
			}
			if (F.Type == EApexTrackFeatureType::BarrelRoll && D > F.Distance - F.Length - 6000.f && D < F.Distance + 9000.f)
			{
				return true;
			}
		}
		return false;
	}

	float ProjectD(int32 Rd, const FVector2D& P, float DGuess) const
	{
		const FApexTrackRoad& Road = Track->GetRoad(Rd);
		const float Sp = FMath::Max(Road.Spacing, 1.f);
		const int32 N = Road.Samples.Num();
		const int32 I0 = FMath::RoundToInt(DGuess / Sp);
		float Best = TNumericLimits<float>::Max();
		int32 BestI = I0;
		for (int32 K = I0 - 25; K <= I0 + 80; ++K)
		{
			int32 I = K;
			if (Road.bClosed)
			{
				I = ((K % N) + N) % N;
			}
			else if (I < 0 || I >= N)
			{
				continue;
			}
			const float D2 = (float)FVector2D::DistSquared(To2(Road.Samples[I].Location), P);
			if (D2 < Best)
			{
				Best = D2;
				BestI = K;
			}
		}
		return BestI * Sp;
	}

	static UStaticMesh* LoadEngineCylinder()
	{
		return LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	}

	// ------------------------------------------------------------------------------------------------ cliff kit
	/** Turn = heading change from Start to End (deg, + toward the face). Socket positions come from the mesh; the socket
	 *  yaws are the contract's (+-Turn/2), so an FBX axis conversion of the empties cannot flip a piece. */
	bool AddPiece(const TCHAR* Name, int32 P0, int32 P1, bool bCorner, float NominalLen, float Turn = 0.f, float SocketY = 0.f)
	{
		UStaticMesh* M = Mesh(Name);
		if (!M)
		{
			return false;
		}
		FCliffPiece P;
		P.Mesh = M;
		P.Box = M->GetBoundingBox();
		const FVector S0 = SocketOr(M, TEXT("Start"), FTransform(FVector(-NominalLen * 0.5f, SocketY, 0.f))).GetLocation();
		const FVector S1 = SocketOr(M, TEXT("End"), FTransform(FVector(NominalLen * 0.5f, SocketY, 0.f))).GetLocation();
		P.Start = FTransform(FRotator(0.f, -Turn * 0.5f, 0.f), S0);
		P.End = FTransform(FRotator(0.f, Turn * 0.5f, 0.f), S1);
		P.ProfStart = P0;
		P.ProfEnd = P1;
		P.bCorner = bCorner;
		Pieces.Add(P);
		return true;
	}

	bool LoadCliffKit()
	{
		Pieces.Reserve(12);
		AddPiece(TEXT("SM_Canyon_Cliff_30m_P15_A"), P15, P15, false, 3000.f);
		AddPiece(TEXT("SM_Canyon_Cliff_40m_P30_A"), P30, P30, false, 4000.f);
		AddPiece(TEXT("SM_Canyon_Cliff_20m_P30_B"), P30, P30, false, 2000.f);
		AddPiece(TEXT("SM_Canyon_Cliff_40m_P60_A"), P60, P60, false, 4000.f);
		AddPiece(TEXT("SM_Canyon_Cliff_30m_P15toP30_A"), P15, P30, false, 3000.f);
		AddPiece(TEXT("SM_Canyon_Cliff_40m_P30toP60_A"), P30, P60, false, 4000.f);
		AddPiece(TEXT("SM_Canyon_CliffCorner_30_Concave"), P30, P30, true, 2484.66f, 30.f, 163.56f);
		AddPiece(TEXT("SM_Canyon_CliffCorner_30_Convex"), P30, P30, true, 2277.6f, -30.f, -149.93f);
		AddPiece(TEXT("SM_Canyon_CliffCorner_60_Concave"), P30, P30, true, 3600.f, 60.f, 482.31f);
		AddPiece(TEXT("SM_Canyon_CliffCorner_60_Convex"), P30, P30, true, 3600.f, -60.f, -482.31f);
		for (const FCliffPiece& P : Pieces)
		{
			const FString N = P.Mesh->GetName();
			const UStaticMeshSocket* RawStart = P.Mesh->FindSocket(FName(TEXT("Start")));
			UE_LOG(LogApex, Verbose, TEXT("ApexCanyonKit: %s start %s end %s (raw start socket rot %s) box %s"), *N, *P.Start.GetLocation().ToString(),
				*P.End.GetLocation().ToString(), RawStart ? *RawStart->RelativeRotation.ToString() : TEXT("none"), *P.Box.ToString());
			if (P.bCorner)
			{
				Corners.Add(&P);
				if (N.Contains(TEXT("60_Convex")))
				{
					Convex60 = &P;
				}
			}
			else if (P.ProfStart != P.ProfEnd)
			{
				Up[P.ProfStart] = &P;
			}
			else
			{
				const bool bShort = N.Contains(TEXT("_20m_"));
				Straight[P.ProfStart][bShort ? 1 : 0] = &P;
			}
		}
		// Walls need at least the P30 straight; everything else is optional (runs then use what exists).
		if (!Straight[P30][0] && Straight[P30][1])
		{
			Straight[P30][0] = Straight[P30][1];
		}
		return Straight[P30][0] != nullptr;
	}

	/** Wall toe line offset from the road centre line (cm). Pivot = face foot; the talus reaches ~3.3 m in front of it. */
	float WallOffset(int32 Rd, float Side, float D, bool bShortcut) const
	{
		const FApexTrackSample& S = SampleAt(Rd, D);
		const float N = 0.5f + 0.5f * FMath::PerlinNoise1D(D / 21000.f + Side * 13.1f + float(Ctx.TrackSeed % 97));
		const float Gap = bShortcut ? 850.f + 450.f * N : 160.f + 1100.f * N * N;
		return S.HalfWidth + Wall + Gap + 340.f;
	}

	FVector2D WallTarget(int32 Rd, float Side, float D, bool bShortcut) const
	{
		const FApexTrackSample& S = SampleAt(Rd, D);
		return To2(S.Location) + Flat(S.Right) * (Side * WallOffset(Rd, Side, D, bShortcut));
	}

	bool WantWall(int32 Rd, float Side, float D, bool bShortcut) const
	{
		const FApexTrackSample& S = SampleAt(Rd, D);
		if (S.bTunnel || NearReservedFeature(Rd, D))
		{
			return false;
		}
		if (bShortcut)
		{
			return true;
		}
		if (InStrip(D))
		{
			return false;
		}
		// Long walled stretches on each side, sometimes both (a corridor), sometimes neither (open vistas).
		const float N = FMath::PerlinNoise1D(D / 46000.f + Side * 31.7f + float(Ctx.TrackSeed % 53) * 0.37f);
		return N > -0.12f;
	}

	int32 WantProfile(float Side, float D, bool bShortcut) const
	{
		const float N = FMath::PerlinNoise1D(D / 30000.f + Side * 7.3f + 40.f);
		if (bShortcut)
		{
			return N > 0.05f ? P60 : P30;   // the quarry ledge runs under a high face
		}
		return N < -0.15f ? P15 : (N < 0.3f ? P30 : P60);
	}

	struct FCand
	{
		const FCliffPiece* P = nullptr;
		float Penalty = 0.f;
	};

	/** Lays the chained wall along one side of one road between two distances. */
	void BuildWalls(int32 Rd, float Side, float DFrom, float DTo, bool bShortcut, FApexCanyonShadeTest ShadesStart)
	{
		const bool bReverse = Side > 0.f;   // right-side walls face -Right: yawed 180, met end first
		const float MaxKink = 9.f;
		const float Lap = RoadLen(Rd);
		float D = DFrom;
		bool bRun = false;
		FVector2D JPos = FVector2D::ZeroVector;
		float Heading = 0.f;
		int32 Prof = P30;
		float ZPrev = 0.f;
		TArray<FPlaced> Run;
		int32 Guard = 0;
		int32 Rej[7] = { 0, 0, 0, 0, 0, 0, 0 };   // ground, road, occupied, flight, sun, no fitting piece, short runs dropped
		const int32 PiecesBefore = Res.WallPieces;
		auto EndRun = [&]()
		{
			// A run shorter than ~70 m reads as a lone striped tower, not a canyon wall: drop it.
			float RunLen = 0.f;
			for (const FPlaced& Pl : Run)
			{
				RunLen += (float)Pl.Piece->Box.GetSize().X;
			}
			if (RunLen >= 7000.f)
			{
				FinishRun(Run, Side, bShortcut);
			}
			else if (Run.Num() > 0)
			{
				++Rej[6];
			}
			Run.Reset();
			bRun = false;
		};
		while (D < DTo && Guard++ < 6000)
		{
			if (!WantWall(Rd, Side, D, bShortcut))
			{
				EndRun();
				D += 1000.f;
				continue;
			}
			if (!bRun)
			{
				JPos = WallTarget(Rd, Side, D, bShortcut);
				Heading = YawOf(Flat(SampleAt(Rd, D).Forward));
				Prof = WantProfile(Side, D, bShortcut);
				bRun = true;
			}
			const int32 Want = WantProfile(Side, D, bShortcut);
			TArray<FCand, TInlineAllocator<10>> Cands;
			auto AddStraights = [&](int32 Pr, float Pen)
			{
				if (Pr >= P15 && Pr <= P60)
				{
					for (int32 K = 0; K < 2; ++K)
					{
						if (Straight[Pr][K])
						{
							Cands.Add({ Straight[Pr][K], Pen + K * 1.5f });
						}
					}
				}
			};
			if (Run.Num() == 0)
			{
				AddStraights(Prof, 0.f);
			}
			else if (Want == Prof)
			{
				AddStraights(Prof, 0.f);
			}
			else
			{
				const int32 Step = Want > Prof ? 1 : -1;
				// A transition piece when one runs this way on this side, else a plain step (the end caps close it).
				for (int32 U = 0; U < 2; ++U)
				{
					if (Up[U])
					{
						const FTraversal T = Traverse(*Up[U], bReverse);
						if (T.ProfIn == Prof && T.ProfOut == Prof + Step)
						{
							Cands.Add({ Up[U], 0.f });
						}
					}
				}
				AddStraights(Prof + Step, 0.5f);
				AddStraights(Prof, 3.f);
			}
			if (Prof == P30 || Want == P30)
			{
				for (const FCliffPiece* C : Corners)
				{
					Cands.Add({ C, Prof == P30 ? 2.f : 4.f });
				}
			}
			if (Prof != P30)
			{
				AddStraights(P30, 6.f);   // tight bends: the short P30 piece follows them best
			}

			// Score each candidate: kink at the joint, heading error at its exit, profile preference.
			const FCliffPiece* Best = nullptr;
			float BestScore = TNumericLimits<float>::Max();
			float BestHeading = 0.f;
			for (const FCand& C : Cands)
			{
				const FTraversal T = Traverse(*C.P, bReverse);
				const float Chord = (float)FVector2D(T.Advance.X, T.Advance.Y).Size();
				if (Chord < 500.f)
				{
					continue;
				}
				// Aim point: the first target-line point a chord length ahead.
				FVector2D Aim = JPos + DirOf(Heading) * Chord;
				float DExit = D;
				for (float Dd = D; Dd < D + Chord * 2.5f; Dd += 200.f)
				{
					const FVector2D Tp = WallTarget(Rd, Side, Dd, bShortcut);
					if (FVector2D::Distance(Tp, JPos) >= Chord)
					{
						Aim = Tp;
						DExit = Dd;
						break;
					}
				}
				const float H = YawOf(Aim - JPos) - YawOf(FVector2D(T.Advance.X, T.Advance.Y));
				const float Kink = Run.Num() == 0 ? 0.f : FMath::Abs(NormDeg(H - Heading));
				const float ExitErr = FMath::Abs(NormDeg(H + T.Turn - YawOf(Flat(SampleAt(Rd, DExit).Forward))));
				if (Kink > MaxKink || ExitErr > 14.f)
				{
					continue;
				}
				const float Score = Kink + 0.4f * ExitErr + C.Penalty;
				if (Score < BestScore)
				{
					BestScore = Score;
					Best = C.P;
					BestHeading = H;
				}
			}
			if (!Best)
			{
				++Rej[5];
				EndRun();
				D += 2000.f;
				continue;
			}
			const FTraversal T = Traverse(*Best, bReverse);
			const FTransform J(FRotator(0.f, BestHeading, 0.f), To3(JPos, 0.f));
			FTransform W = T.Entry.Inverse() * J;
			W.SetScale3D(FVector::OneVector);

			// Height: the toe (face foot and talus) must not float and the face must not drown; ground rising behind
			// the wall just buries its back, ground falling away behind may leave a little of the back bottom open.
			float GToeMin = TNumericLimits<float>::Max();
			float GToeMax = -TNumericLimits<float>::Max();
			float GBackMin = TNumericLimits<float>::Max();
			const float X0 = (float)Best->Box.Min.X;
			const float X1 = (float)Best->Box.Max.X;
			for (int32 K = 0; K <= 4; ++K)
			{
				const float Lx = FMath::Lerp(X0 + 150.f, X1 - 150.f, K / 4.f);
				for (const float Ly : { 200.f, -100.f })
				{
					const float G = Q->GroundHeight(To2(W.TransformPosition(FVector(Lx, Ly, 0.f))));
					GToeMin = FMath::Min(GToeMin, G);
					GToeMax = FMath::Max(GToeMax, G);
				}
				GBackMin = FMath::Min(GBackMin, Q->GroundHeight(To2(W.TransformPosition(FVector(Lx, -1500.f, 0.f)))));
			}
			const float Height = (float)Best->Box.Max.Z;
			float Z = SnapDown4m(GToeMin - 60.f);
			if (Run.Num() > 0 && ZPrev <= GToeMin - 60.f && GToeMax - ZPrev < Height * 0.4f)
			{
				Z = ZPrev;   // keep the run level while the ground allows
			}
			bool bOk = (GToeMax - Z) < Height * 0.6f && (Z - GBackMin) < 700.f;
			if (!bOk)
			{
				++Rej[0];
			}
			W.SetLocation(W.GetLocation() + FVector(0.f, 0.f, Z));
			const FObb O = ObbOf(Best->Box, W);
			if (bOk)
			{
				bOk = Q->FootprintClear(O.C, O.AX, (float)O.Half.X, (float)O.Half.Y, 100.f);
				Rej[1] += bOk ? 0 : 1;
			}
			if (bOk)
			{
				// Other stages' claims (gantries, pylons, set pieces) inside the rock body. The toe is left out: road-side
				// furniture claims cells there, and the quarry ledge claims the shortcut's ledge and wants this cliff behind it.
				for (int32 K = 0; K <= 2 && bOk; ++K)
				{
					const float Lx = FMath::Lerp(X0 + 300.f, X1 - 300.f, K / 2.f);
					for (const float Ly : { -700.f, -1500.f })
					{
						if (Q->IsOccupied(To2(W.TransformPosition(FVector(Lx, Ly, 0.f)))))
						{
							bOk = false;
						}
					}
				}
				Rej[2] += bOk ? 0 : 1;
			}
			if (bOk)
			{
				for (int32 K = 0; K <= 3 && bOk; ++K)
				{
					const FVector P = W.TransformPosition(FVector(FMath::Lerp(X0, X1, K / 3.f), 250.f, 200.f));
					bOk = !Q->InFlightEnvelope(P, 300.f) && !Q->InFlightEnvelope(P + FVector(0.f, 0.f, Height * 0.5f), 300.f);
				}
				Rej[3] += bOk ? 0 : 1;
			}
			if (bOk && Best->ProfEnd == P60 && ShadesStart(O.C, (float)O.Half.GetMax(), Z + Height))
			{
				bOk = false;
				++Rej[4];
			}
			if (!bOk)
			{
				EndRun();
				D += 2500.f;
				continue;
			}
			Run.Add({ Best, W });
			ZPrev = Z;
			const FTransform Next = T.Exit * W;
			JPos = To2(Next.GetLocation());
			Heading = BestHeading + T.Turn;
			Prof = T.ProfOut;
			const float DNew = ProjectD(Rd, JPos, D);
			D = DNew > D + 100.f ? DNew : D + 100.f;
			if (Rd == 0 && D >= Lap)
			{
				break;
			}
		}
		EndRun();
		UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: walls road %d side %+.0f: %d pieces; rejected ground %d, road %d, occupied %d, flight %d, sun %d, no fit %d; short runs dropped %d."),
			Rd, Side, Res.WallPieces - PiecesBefore, Rej[0], Rej[1], Rej[2], Rej[3], Rej[4], Rej[5], Rej[6]);
	}

	/** Emits a finished run, dresses its toe and caps, and records it for scatter. */
	void FinishRun(const TArray<FPlaced>& Run, float Side, bool bShortcut)
	{
		FRandomStream R = Ctx.MakeRng(0x5C1EE0u + uint32(Run.Num()) * 977u + uint32(FMath::Abs(Run[0].X.GetLocation().X)) % 65521u);
		for (const FPlaced& P : Run)
		{
			Emit(P.Piece->Mesh, GCliffs, P.X, EApexWorldLayer::Near, true, true, 0.f, true, R.FRand());
			Solids.Add(ObbOf(P.Piece->Box, P.X));
			FToe T;
			T.X = P.X;
			T.HalfLen = (float)P.Piece->Box.GetExtent().X;
			Toes.Add(T);
			// Claim the back of the wall for later stages (the toe stays free for flora and scree).
			for (const float Lx : { -0.3f, 0.3f })
			{
				Q->TryOccupy(To2(P.X.TransformPosition(FVector(Lx * T.HalfLen * 2.f, -1300.f, 0.f))), 300.f);
			}
			++Res.WallPieces;
		}
		if (bShortcut)
		{
			Res.bShortcutWalls = true;
		}
		else
		{
			Res.bRoadWalls = true;
		}
		// Rockfall at the run ends: a run start faces the player head on.
		static const TCHAR* Falls[3] = { TEXT("SM_Canyon_Rockfall_01"), TEXT("SM_Canyon_Rockfall_02"), TEXT("SM_Canyon_Rockfall_03") };
		for (int32 E = 0; E < 2; ++E)
		{
			const FPlaced& P = E == 0 ? Run[0] : Run.Last();
			UStaticMesh* M = Mesh(Falls[R.RandRange(0, 2)]);
			if (!M)
			{
				break;
			}
			// The run's open end along the road: entry end for the first piece, exit end for the last.
			const bool bAtMinX = (E == 0) != (Side > 0.f);
			const float Lx = bAtMinX ? (float)P.Piece->Box.Min.X - 250.f : (float)P.Piece->Box.Max.X + 250.f;
			const FVector Base = P.X.TransformPosition(FVector(Lx, R.FRandRange(-300.f, 50.f), 0.f));
			const FVector2D B2 = To2(Base);
			const FBox MB = M->GetBoundingBox();
			const float Yaw = (float)P.X.Rotator().Yaw + R.FRandRange(-35.f, 35.f);
			if (!Q->FootprintClear(B2, DirOf(Yaw), (float)MB.GetExtent().X, (float)MB.GetExtent().Y, 80.f))
			{
				continue;
			}
			const FTransform X(FRotator(0.f, Yaw, 0.f), To3(B2, Q->GroundHeight(B2) - 20.f));
			Emit(M, GBoulders, X, EApexWorldLayer::Near, Q->RoadClearance(B2, 4000.f) < 2500.f, true, 60000.f, true);
			Solids.Add(ObbOf(MB, X));
		}
	}

	void DressToes()
	{
		TArray<UStaticMesh*> Scree;
		for (const TCHAR* N : { TEXT("SM_Canyon_Scree_01"), TEXT("SM_Canyon_Scree_02"), TEXT("SM_Canyon_Scree_03"), TEXT("SM_Canyon_Scree_04") })
		{
			if (UStaticMesh* M = Mesh(N))
			{
				Scree.Add(M);
			}
		}
		TArray<UStaticMesh*> Big;
		for (const TCHAR* N : { TEXT("SM_Canyon_Boulder_M_01"), TEXT("SM_Canyon_Boulder_M_04"), TEXT("SM_Canyon_Boulder_L_01"), TEXT("SM_Canyon_Boulder_L_02"),
			TEXT("SM_Canyon_Boulder_L_04"), TEXT("SM_Canyon_Boulder_XL_01"), TEXT("SM_Canyon_Boulder_XL_04") })
		{
			if (UStaticMesh* M = Mesh(N))
			{
				Big.Add(M);
			}
		}
		if (Scree.Num() == 0 && Big.Num() == 0)
		{
			return;
		}
		FRandomStream R = Ctx.MakeRng(0x70E5u);
		for (const FToe& T : Toes)
		{
			// Scree aprons against the toe: local -Y (the thick edge) toward the cliff, +Y toward the road.
			for (float Lx = -T.HalfLen + R.FRandRange(200.f, 900.f); Lx < T.HalfLen - 300.f && Scree.Num() > 0; Lx += R.FRandRange(900.f, 1800.f))
			{
				if (R.FRand() < 0.35f)
				{
					continue;
				}
				UStaticMesh* M = Scree[R.RandRange(0, Scree.Num() - 1)];
				const FBox MB = M->GetBoundingBox();
				const FVector P = T.X.TransformPosition(FVector(Lx, (float)MB.GetExtent().Y * 0.6f - 50.f, 0.f));
				const FVector2D P2 = To2(P);
				const float Yaw = (float)T.X.Rotator().Yaw + R.FRandRange(-12.f, 12.f);
				if (!Q->FootprintClear(P2, DirOf(Yaw), (float)MB.GetExtent().X, (float)MB.GetExtent().Y, 20.f))
				{
					continue;
				}
				const float S = R.FRandRange(0.85f, 1.25f);
				Emit(M, GBoulders, FTransform(FRotator(0.f, Yaw, 0.f), To3(P2, Q->GroundHeight(P2) - 6.f), FVector(S)), EApexWorldLayer::Near, false, false, 30000.f, false);
			}
			// A fallen block now and then.
			if (Big.Num() > 0 && R.FRand() < 0.45f)
			{
				const int32 N = R.RandRange(1, 3);
				for (int32 K = 0; K < N; ++K)
				{
					UStaticMesh* M = Big[R.RandRange(0, Big.Num() - 1)];
					const FBox MB = M->GetBoundingBox();
					const FVector P = T.X.TransformPosition(FVector(R.FRandRange(-T.HalfLen, T.HalfLen), R.FRandRange(150.f, 700.f), 0.f));
					const FVector2D P2 = To2(P);
					const float Yaw = R.FRandRange(0.f, 360.f);
					if (!Q->FootprintClear(P2, DirOf(Yaw), (float)MB.GetExtent().X, (float)MB.GetExtent().Y, 60.f))
					{
						continue;
					}
					const FTransform X(FRotator(R.FRandRange(-5.f, 5.f), Yaw, R.FRandRange(-5.f, 5.f)), To3(P2, Q->GroundHeight(P2) - (float)MB.GetSize().Z * 0.12f));
					Emit(M, GBoulders, X, EApexWorldLayer::Near, Q->RoadClearance(P2, 3000.f) < 1500.f, true, 60000.f, true);
					BoulderSpots.Add(P2);
					++Res.Boulders;
				}
			}
		}
	}

	// ------------------------------------------------------------------------------------------------ arch
	void BuildArch(FApexCanyonShadeTest ShadesStart)
	{
		UStaticMesh* Arch = Mesh(TEXT("SM_Canyon_Arch_Ember"));
		if (!Arch || Track->GetNumRoads() == 0)
		{
			return;
		}
		const FApexTrackRoad& Main = Track->GetRoad(0);
		const FBox AB = Arch->GetBoundingBox();
		const float HalfX = (float)FMath::Max(FMath::Abs(AB.Min.X), FMath::Abs(AB.Max.X));
		const float LegOut = (float)FMath::Max(FMath::Abs(AB.Min.Y), FMath::Abs(AB.Max.Y));
		const float LegIn = 1750.f;   // clearance box |y| <= 17 m
		float BestScore = -TNumericLimits<float>::Max();
		float BestD = -1.f;
		for (float D = 0.f; D < Main.Length; D += 1000.f)
		{
			const FApexTrackSample& S = SampleAt(0, D);
			if (InStrip(D) || S.bTunnel || !S.bRoad || S.HalfWidth + Wall > LegIn - 100.f || FMath::Abs(S.BankDeg) > 3.f
				|| Q->NearTrackFeature(0, D, 15000.f) || NearReservedFeature(0, D))
			{
				continue;
			}
			// Straight, level road under the span, and a straight approach so it reads from far away.
			float MaxK = 0.f;
			for (float Dd = D - 25000.f; Dd <= D + 6000.f; Dd += 1000.f)
			{
				MaxK = FMath::Max(MaxK, FMath::Abs(SampleAt(0, Dd).Curvature));
			}
			if (MaxK > 1.f / 90000.f)
			{
				continue;
			}
			const float Grade = FMath::Abs((float)(SampleAt(0, D + HalfX).Location.Z - SampleAt(0, D - HalfX).Location.Z));
			if (Grade > 120.f)
			{
				continue;
			}
			const FVector2D C = To2(S.Location);
			const FVector2D F = Flat(S.Forward);
			const FVector2D Rt = Flat(S.Right);
			const float RoadZ = (float)S.Location.Z;
			bool bOk = true;
			for (int32 Sd = -1; Sd <= 1 && bOk; Sd += 2)
			{
				const FVector2D LegC = C + Rt * (Sd * 0.5f * (LegIn + LegOut));
				bOk = Q->FootprintClear(LegC, F, HalfX, 0.5f * (LegOut - LegIn), 150.f);
				for (int32 I = 0; I < 3 && bOk; ++I)
				{
					for (int32 K = 0; K < 3 && bOk; ++K)
					{
						const FVector2D P = C + Rt * (Sd * FMath::Lerp(LegIn + 200.f, LegOut - 300.f, I / 2.f)) + F * FMath::Lerp(-HalfX * 0.7f, HalfX * 0.7f, K / 2.f);
						const float G = Q->GroundHeight(P);
						bOk = G > RoadZ - 150.f && G < RoadZ + 2000.f && !Q->IsOccupied(P);
					}
				}
			}
			if (!bOk || Q->InFlightEnvelope(To3(C, RoadZ + 1000.f), LegOut) || ShadesStart(C, LegOut, RoadZ + (float)AB.Max.Z))
			{
				continue;
			}
			const float Score = -MaxK * 1.0e6f - FMath::Abs(D / Main.Length - 0.55f) * 0.5f;
			if (Score > BestScore)
			{
				BestScore = Score;
				BestD = D;
			}
		}
		if (BestD < 0.f)
		{
			UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: no site for the road arch (needs a straight, level, unobstructed 104 m stretch)."));
			return;
		}
		const FApexTrackSample& S = SampleAt(0, BestD);
		const FTransform X(FRotator(0.f, YawOf(Flat(S.Forward)), 0.f), FVector(S.Location.X, S.Location.Y, S.Location.Z - 40.f));
		Emit(Arch, GForm, X, EApexWorldLayer::Near, true, true, 0.f, true);
		const FVector2D Rt = Flat(S.Right);
		for (int32 Sd = -1; Sd <= 1; Sd += 2)
		{
			const FVector2D LegC = To2(S.Location) + Rt * (Sd * 0.5f * (LegIn + LegOut));
			Q->TryOccupy(LegC, 0.5f * (LegOut - LegIn));
			FObb O;
			O.C = LegC;
			O.AX = Flat(S.Forward);
			O.Half = FVector2D(HalfX, 0.5f * (LegOut - LegIn));
			Solids.Add(O);
		}
		Res.bArch = true;
		UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: road arch at main distance %.0f m."), BestD / 100.f);
	}

	// ------------------------------------------------------------------------------------------------ hoodoos
	struct FHoodoo { UStaticMesh* Mesh = nullptr; float H = 0.f; float Weight = 1.f; };
	TArray<FHoodoo> Hoodoos;

	void LoadHoodoos()
	{
		const TPair<const TCHAR*, float> Names[6] = { { TEXT("SM_Canyon_Hoodoo_Goblin"), 3.f }, { TEXT("SM_Canyon_Hoodoo_Sentinel"), 2.f }, { TEXT("SM_Canyon_Hoodoo_Perch"), 2.f },
			{ TEXT("SM_Canyon_Hoodoo_Needle"), 1.f }, { TEXT("SM_Canyon_Hoodoo_Totem"), 1.2f }, { TEXT("SM_Canyon_Hoodoo_Trio"), 1.f } };
		for (const TPair<const TCHAR*, float>& N : Names)
		{
			if (UStaticMesh* M = Mesh(N.Key))
			{
				Hoodoos.Add({ M, (float)M->GetBoundingBox().Max.Z, N.Value });
			}
		}
	}

	const FHoodoo* PickHoodoo(FRandomStream& R, float MinH) const
	{
		float Sum = 0.f;
		for (const FHoodoo& H : Hoodoos)
		{
			Sum += H.H >= MinH ? H.Weight : 0.f;
		}
		if (Sum <= 0.f)
		{
			return nullptr;
		}
		float Pick = R.FRand() * Sum;
		for (const FHoodoo& H : Hoodoos)
		{
			if (H.H < MinH)
			{
				continue;
			}
			Pick -= H.Weight;
			if (Pick <= 0.f)
			{
				return &H;
			}
		}
		return nullptr;
	}

	/** Places one hoodoo (uniform scale S) if it clears roads, flights and other rock. */
	bool PlaceHoodoo(const FHoodoo& H, const FVector2D& P, float Yaw, float S, float BaseZ, bool bClaim)
	{
		const FBox B = H.Mesh->GetBoundingBox();
		const FTransform X(FRotator(0.f, Yaw, 0.f), To3(P, BaseZ), FVector(S));
		const FObb O = ObbOf(B, X);
		if (!Q->FootprintClear(O.C, O.AX, (float)O.Half.X, (float)O.Half.Y, 150.f) || InSolid(O.C, (float)O.Half.GetMax() * 0.6f))
		{
			return false;
		}
		for (int32 K = 1; K <= 3; ++K)
		{
			if (Q->InFlightEnvelope(To3(O.C, BaseZ + H.H * S * K / 3.f), (float)O.Half.GetMax()))
			{
				return false;
			}
		}
		if (bClaim && !Q->TryOccupy(O.C, (float)O.Half.GetMax()))
		{
			return false;
		}
		const float Clear = Q->RoadClearance(O.C, 4000.f);
		Emit(H.Mesh, GForm, X, Clear < 4000.f ? EApexWorldLayer::Near : EApexWorldLayer::Mid, Clear < 3000.f, true, Clear < 4000.f ? 0.f : 160000.f, true);
		Solids.Add(O);
		++Res.Hoodoos;
		return true;
	}

	void BuildRavineHoodoos()
	{
		if (Hoodoos.Num() == 0)
		{
			return;
		}
		FRandomStream R = Ctx.MakeRng(0x400D0u);
		int32 Placed = 0;
		for (const FApexSceneryRavine& Rv : Ravines)
		{
			const FVector2D Rt(-Rv.Fwd.Y, Rv.Fwd.X);
			// Sentinels on the rims at both ends of the gap, both sides: they frame the jump.
			for (int32 Sd = -1; Sd <= 1; Sd += 2)
			{
				for (int32 End = -1; End <= 1; End += 2)
				{
					for (int32 Try = 0; Try < 4; ++Try)
					{
						const FVector2D P = Rv.Center + Rt * (Sd * (Rv.RoadHalfWidth + Wall + R.FRandRange(900.f, 2400.f))) + Rv.Fwd * (End * (Rv.HalfLength + R.FRandRange(500.f, 2200.f)));
						const float G = Q->GroundHeight(P);
						const FHoodoo* H = PickHoodoo(R, FMath::Max(1100.f, Rv.RoadZ + 900.f - G));
						if (H && PlaceHoodoo(*H, P, R.FRandRange(0.f, 360.f), R.FRandRange(0.95f, 1.15f), G - 40.f, true))
						{
							++Placed;
							break;
						}
					}
				}
			}
			// Spires standing in the ravine floor, rising past the road: scaled-up needles and totems.
			for (int32 K = 0; K < 3; ++K)
			{
				const float Sd = R.FRand() < 0.5f ? -1.f : 1.f;
				const float MaxLat = FMath::Max(Rv.HalfLateral - 2000.f, 4500.f);
				const FVector2D P = Rv.Center + Rt * (Sd * R.FRandRange(3500.f, FMath::Min(MaxLat, 9000.f))) + Rv.Fwd * (R.FRandRange(-0.6f, 0.6f) * Rv.HalfLength);
				const float G = Q->GroundHeight(P);
				const FHoodoo* H = PickHoodoo(R, 2400.f);
				if (!H)
				{
					break;
				}
				const float S = FMath::Clamp((Rv.RoadZ + R.FRandRange(600.f, 1800.f) - G) / H->H, 1.f, 2.1f);
				if (PlaceHoodoo(*H, P, R.FRandRange(0.f, 360.f), S, G - 60.f, true))
				{
					++Placed;
				}
			}
		}
		Res.bRavineHoodoos = Ravines.Num() == 0 || Placed >= Ravines.Num() * 2;
	}

	/** A random point at a clearance band from a random road (density biased toward the near edge by Bias > 1). */
	bool RoadBandPoint(FRandomStream& R, float CMin, float CMax, float Bias, FVector2D& Out) const
	{
		const int32 NR = Track->GetNumRoads();
		const int32 Rd = (NR > 1 && R.FRand() < 0.12f) ? R.RandRange(1, NR - 1) : 0;
		const FApexTrackRoad& Road = Track->GetRoad(Rd);
		if (Road.Samples.Num() < 2)
		{
			return false;
		}
		const FApexTrackSample& S = Road.Samples[R.RandRange(0, Road.Samples.Num() - 1)];
		const float C = CMin + (CMax - CMin) * FMath::Pow(R.FRand(), Bias);
		const float Sd = R.FRand() < 0.5f ? -1.f : 1.f;
		Out = To2(S.Location) + Flat(S.Right) * (Sd * (S.HalfWidth + Wall + C)) + Flat(S.Forward) * R.FRandRange(-500.f, 500.f);
		return Ctx.Track && Q->GetTerrainBounds().IsInside(Out);
	}

	void BuildHoodooClusters(FApexCanyonShadeTest ShadesStart)
	{
		if (Hoodoos.Num() == 0)
		{
			return;
		}
		FRandomStream R = Ctx.MakeRng(0xC105u);
		const int32 Target = FMath::RoundToInt(16.f * FMath::Clamp(Ctx.Density, 0.3f, 2.f));
		int32 Clusters = 0;
		for (int32 A = 0; A < 900 && Clusters < Target; ++A)
		{
			FVector2D P;
			if (!RoadBandPoint(R, 2500.f, 30000.f, 1.6f, P))
			{
				continue;
			}
			const float Clear = Q->RoadClearance(P, 8000.f);
			if (Clear < 2200.f || Q->IsOccupied(P) || InSolid(P, 2500.f) || ShadesStart(P, 2500.f, Q->GroundHeight(P) + 3200.f))
			{
				continue;
			}
			if (!Q->FootprintClear(P, FVector2D(1.f, 0.f), 2200.f, 2200.f, 300.f) || !Q->TryOccupy(P, 1500.f))
			{
				continue;
			}
			const int32 N = R.RandRange(3, 6);
			int32 Got = 0;
			for (int32 K = 0; K < N * 3 && Got < N; ++K)
			{
				const FHoodoo* H = PickHoodoo(R, Got == 0 ? 1600.f : 0.f);
				if (!H)
				{
					break;
				}
				const float Ang = R.FRandRange(0.f, 2.f * UE_PI);
				const FVector2D Pm = P + (Got == 0 ? FVector2D::ZeroVector : FVector2D(FMath::Cos(Ang), FMath::Sin(Ang)) * R.FRandRange(500.f, 2200.f));
				const FBox B = H->Mesh->GetBoundingBox();
				float G = TNumericLimits<float>::Max();
				for (int32 C = 0; C < 4; ++C)
				{
					G = FMath::Min(G, Q->GroundHeight(Pm + FVector2D((C & 1) ? B.Max.X : B.Min.X, (C & 2) ? B.Max.Y : B.Min.Y) * 0.7f));
				}
				if (PlaceHoodoo(*H, Pm, R.FRandRange(0.f, 360.f), R.FRandRange(0.9f, 1.12f), G - 40.f, false))
				{
					++Got;
				}
			}
			Clusters += Got > 0 ? 1 : 0;
		}
	}

	// ------------------------------------------------------------------------------------------------ buttes / mesas
	void BuildButtes(FApexCanyonShadeTest ShadesStart, UMaterialInterface* CapMat, UMaterialInterface* FarCapMat)
	{
		if (!Convex60)
		{
			return;
		}
		// Ring of six convex 60-degree corners (faces out), optionally stretched by two straights on opposite sides.
		auto MakeRing = [this](bool bLong, TArray<FPlaced>& Out) -> bool
		{
			Out.Reset();
			FTransform J = FTransform::Identity;
			const FCliffPiece* Mid = Straight[P30][0];
			for (int32 K = 0; K < 6; ++K)
			{
				const FTraversal T = Traverse(*Convex60, false);
				FTransform W = T.Entry.Inverse() * J;
				Out.Add({ Convex60, W });
				J = T.Exit * W;
				J.SetLocation(FVector(J.GetLocation().X, J.GetLocation().Y, 0.f));
				if (bLong && Mid && (K == 0 || K == 3))
				{
					const FTraversal Ts = Traverse(*Mid, false);
					FTransform Ws = Ts.Entry.Inverse() * J;
					Out.Add({ Mid, Ws });
					J = Ts.Exit * Ws;
					J.SetLocation(FVector(J.GetLocation().X, J.GetLocation().Y, 0.f));
				}
			}
			if (J.GetLocation().Size2D() > 80.f)
			{
				return false;   // sockets do not close a ring
			}
			FVector Sum = FVector::ZeroVector;
			for (const FPlaced& P : Out)
			{
				Sum += P.X.GetLocation();
			}
			const FVector C = Sum / float(Out.Num());
			for (FPlaced& P : Out)
			{
				P.X.SetLocation(P.X.GetLocation() - FVector(C.X, C.Y, 0.f));
			}
			return true;
		};
		TArray<FPlaced> Rings[2];
		const bool bRing0 = MakeRing(false, Rings[0]);
		const bool bRing1 = MakeRing(true, Rings[1]);
		if (!bRing0)
		{
			UE_LOG(LogApex, Warning, TEXT("ApexCanyonKit: CliffCorner_60_Convex sockets do not close a ring; no kit buttes."));
			return;
		}
		auto RingRadius = [](const TArray<FPlaced>& Ring) -> float
		{
			float Rmax = 0.f;
			for (const FPlaced& P : Ring)
			{
				const FBox& B = P.Piece->Box;
				for (int32 C = 0; C < 4; ++C)
				{
					const FVector L((C & 1) ? B.Max.X : B.Min.X, (C & 2) ? B.Max.Y : B.Min.Y, 0.f);
					Rmax = FMath::Max(Rmax, (float)P.X.TransformPosition(L).Size2D());
				}
			}
			return Rmax;
		};
		// Inner face-foot radius: joints sit on the face foot line.
		auto JointRadius = [](const TArray<FPlaced>& Ring) -> float
		{
			float Rmin = TNumericLimits<float>::Max();
			for (const FPlaced& P : Ring)
			{
				Rmin = FMath::Min(Rmin, (float)P.X.TransformPosition(P.Piece->Start.GetLocation()).Size2D());
			}
			return Rmin;
		};
		UStaticMesh* Cyl = CapMat ? LoadEngineCylinder() : nullptr;
		FRandomStream R = Ctx.MakeRng(0xB077Eu);
		const int32 Target = FMath::RoundToInt(9.f * FMath::Clamp(Ctx.Density, 0.3f, 1.5f));
		const FApexWorldAnchors* An = Ctx.Anchors;
		for (int32 A = 0; A < 700 && Res.Buttes < Target; ++A)
		{
			const bool bLong = bRing1 && R.FRand() < 0.45f;
			const TArray<FPlaced>& Ring = Rings[bLong ? 1 : 0];
			const float Rout = RingRadius(Ring);
			FVector2D P;
			if (!RoadBandPoint(R, 12000.f + Rout, 60000.f, 1.3f, P))
			{
				continue;
			}
			const float Clear = Q->RoadClearance(P, 80000.f);
			if (Clear < Rout + 9000.f)
			{
				continue;
			}
			if (An && An->LandmarkHeight > 0.f && FVector2D::Distance(P, To2(An->LandmarkLocation)) < 48000.f + Rout)
			{
				continue;   // the Solar Spire and its heliostat rings
			}
			if (!Q->FootprintClear(P, FVector2D(1.f, 0.f), Rout, Rout, 4000.f) || InSolid(P, Rout + 1000.f))
			{
				continue;
			}
			bool bFree = true;
			float GMin = TNumericLimits<float>::Max();
			float GMax = -TNumericLimits<float>::Max();
			for (int32 K = 0; K < 13 && bFree; ++K)
			{
				const FVector2D Pk = K == 12 ? P : P + FVector2D(FMath::Cos(K * UE_PI / 6.f), FMath::Sin(K * UE_PI / 6.f)) * (Rout * 0.92f);
				bFree = !Q->IsOccupied(Pk) && !Q->InWater(Pk, 0.f);
				const float G = Q->GroundHeight(Pk);
				GMin = FMath::Min(GMin, G);
				GMax = FMath::Max(GMax, G);
			}
			if (!bFree || GMax - GMin > 2600.f)
			{
				continue;
			}
			const int32 Tiers = R.FRand() < 0.7f ? 2 : 1;
			const float Z0 = SnapDown4m(GMin - 120.f);
			const float TierH = 2800.f;
			const float Top = Z0 + TierH * Tiers + 300.f;
			if (ShadesStart(P, Rout, Top) || Q->InFlightEnvelope(To3(P, Z0 + 1500.f), Rout) || !Q->TryOccupy(P, Rout + 1500.f))
			{
				continue;
			}
			const float Yaw = R.FRandRange(0.f, 360.f);
			const FTransform Place(FRotator(0.f, Yaw, 0.f), To3(P, 0.f));
			const float Rj = JointRadius(Ring);
			float Scale = 1.f;
			for (int32 T = 0; T < Tiers; ++T)
			{
				const float Z = Z0 + TierH * T;
				const FVector S(Scale, Scale, 1.f);   // XY only: the 4 m ledges stay on the world strata
				const FTransform TierX(FRotator(0.f, T * 60.f, 0.f), FVector(0.f, 0.f, Z), S);   // 60: hexagon faces stay aligned
				for (const FPlaced& Pc : Ring)
				{
					const FTransform X = Pc.X * TierX * Place;
					Emit(Pc.Piece->Mesh, GCliffs, X, EApexWorldLayer::Mid, false, true, 0.f, true, R.FRand());
				}
				if (Cyl)
				{
					// Under the rim, behind the lip (7 m in from the face foot), over the hollow (18 m in).
					const float CapR = FMath::Max((Rj - 900.f) * Scale, 600.f);
					const FTransform CapX(FQuat::Identity, To3(P, Z + 2880.f), FVector(CapR * 2.f / 100.f, CapR * 2.f / 100.f, 2.f));
					Emit(Cyl, NAME_None, CapX, EApexWorldLayer::Mid, false, true, 0.f, true, 0.f, CapMat);
				}
				Scale *= R.FRand() < 0.6f ? 1.f : 0.84f;   // straight-sided buttes, sometimes one narrow step
			}
			FObb O;
			O.C = P;
			O.Half = FVector2D(Rout, Rout);
			Solids.Add(O);
			++Res.Buttes;
		}
		Res.bButtes = Res.Buttes >= 3;

		// Horizon band: the same rings scaled up 2-3.5x (bands stay world-aligned, ledges no longer matter that far),
		// LOD2, no shadows, no collision. Replaces the procedural box mesas unless imported mesas take over.
		if (Res.bMesas)
		{
			return;
		}
		UStaticMesh* FarCyl = FarCapMat ? LoadEngineCylinder() : nullptr;
		const FBox2D TB = Q->GetTerrainBounds();
		const FVector2D Ctr = TB.GetCenter();
		const float Rh = 0.5f * (float)TB.GetSize().Size();
		const float GroundZ = Ctx.Layout ? Ctx.Layout->GroundZ : 0.f;
		const int32 NFar = 30;
		int32 Far = 0;
		for (int32 K = 0; K < NFar; ++K)
		{
			const bool bLong = bRing1 && R.FRand() < 0.5f;
			const TArray<FPlaced>& Ring = Rings[bLong ? 1 : 0];
			const float S = R.FRandRange(2.2f, 3.6f);
			const float Ang = 2.f * UE_PI * (K + R.FRandRange(-0.35f, 0.35f)) / NFar;
			const FVector2D P = Ctr + FVector2D(FMath::Cos(Ang), FMath::Sin(Ang)) * (Rh + R.FRandRange(25000.f, 220000.f));
			const int32 Tiers = R.FRand() < 0.55f ? 2 : 1;
			const float Z0 = GroundZ - 1500.f;
			const float Top = Z0 + 2800.f * S * Tiers + 300.f * S;
			if (ShadesStart(P, RingRadius(Ring) * S, Top))
			{
				continue;
			}
			const FTransform Place(FRotator(0.f, R.FRandRange(0.f, 360.f), 0.f), To3(P, 0.f));
			const float Rj = JointRadius(Ring);
			for (int32 T = 0; T < Tiers; ++T)
			{
				const float Z = Z0 + 2800.f * S * T;
				const FTransform TierX(FRotator(0.f, T * 60.f, 0.f), FVector(0.f, 0.f, Z), FVector(S));
				for (const FPlaced& Pc : Ring)
				{
					Emit(Pc.Piece->Mesh, GCliffs, Pc.X * TierX * Place, EApexWorldLayer::Far, false, false, 0.f, false, R.FRand(), nullptr, 3);
				}
				if (FarCyl)
				{
					const float CapR = FMath::Max((Rj - 900.f) * S, 600.f);
					Emit(FarCyl, NAME_None, FTransform(FQuat::Identity, To3(P, Z + 2880.f * S), FVector(CapR * 2.f / 100.f, CapR * 2.f / 100.f, 2.f * S)),
						EApexWorldLayer::Far, false, false, 0.f, false, 0.f, FarCapMat);
				}
			}
			++Far;
		}
		Res.Mesas += Far;
		Res.bFarMesas = Far >= 10;
	}

	void BuildMesas(FApexCanyonShadeTest ShadesStart)
	{
		TArray<UStaticMesh*> Mesas;
		for (const TCHAR* N : { TEXT("SM_Canyon_Mesa_Anvil"), TEXT("SM_Canyon_Mesa_Sentinel"), TEXT("SM_Canyon_Mesa_Terrace"), TEXT("SM_Canyon_Mesa_Twins"),
			TEXT("SM_Canyon_Mesa_Fin"), TEXT("SM_Canyon_Mesa_Broken"), TEXT("SM_Canyon_Mesa_Prow") })
		{
			if (UStaticMesh* M = Mesh(N))
			{
				Mesas.Add(M);
			}
		}
		if (Mesas.Num() == 0)
		{
			return;
		}
		FRandomStream R = Ctx.MakeRng(0x3E5Au);
		// Mid band: 200-800 m out, full detail, shadows.
		int32 Mid = 0;
		for (int32 A = 0; A < 600 && Mid < 7; ++A)
		{
			UStaticMesh* M = Mesas[R.RandRange(0, Mesas.Num() - 1)];
			const FBox B = M->GetBoundingBox();
			const float Rad = (float)B.GetExtent().Size2D();
			FVector2D P;
			if (!RoadBandPoint(R, 20000.f + Rad, 80000.f, 1.f, P))
			{
				continue;
			}
			const float Yaw = R.FRandRange(0.f, 360.f);
			if (Q->RoadClearance(P, 100000.f) < Rad + 8000.f || InSolid(P, Rad) || !Q->FootprintClear(P, DirOf(Yaw), (float)B.GetExtent().X, (float)B.GetExtent().Y, 6000.f))
			{
				continue;
			}
			const float G = Q->GroundHeight(P);
			if (ShadesStart(P, Rad, G + (float)B.Max.Z) || !Q->TryOccupy(P, Rad))
			{
				continue;
			}
			const FTransform X(FRotator(0.f, Yaw, 0.f), To3(P, SnapDown4m(G - 300.f)));
			Emit(M, GMesas, X, EApexWorldLayer::Mid, false, true, 0.f, true);
			Solids.Add(ObbOf(B, X));
			++Mid;
		}
		// Far band: on the horizon ring outside the terrain, scaled up, LOD1 forced, no shadows.
		const FBox2D TB = Q->GetTerrainBounds();
		const FVector2D C = TB.GetCenter();
		const float Rh = 0.5f * (float)TB.GetSize().Size();
		int32 Far = 0;
		for (int32 K = 0; K < 22; ++K)
		{
			UStaticMesh* M = Mesas[R.RandRange(0, Mesas.Num() - 1)];
			const float Ang = 2.f * UE_PI * (K + R.FRandRange(-0.3f, 0.3f)) / 22.f;
			const FVector2D P = C + FVector2D(FMath::Cos(Ang), FMath::Sin(Ang)) * (Rh + R.FRandRange(20000.f, 160000.f));
			const float S = R.FRandRange(1.6f, 3.2f);
			if (ShadesStart(P, (float)M->GetBoundingBox().GetExtent().Size2D() * S, Ctx.Layout ? Ctx.Layout->GroundZ + (float)M->GetBoundingBox().Max.Z * S : 0.f))
			{
				continue;
			}
			const float Z = (Ctx.Layout ? Ctx.Layout->GroundZ : 0.f) - 1500.f;
			Emit(M, GMesas, FTransform(FRotator(0.f, R.FRandRange(0.f, 360.f), 0.f), To3(P, Z), FVector(S)), EApexWorldLayer::Far, false, false, 0.f, false, 0.f, nullptr, 2);
			++Far;
		}
		Res.Mesas = Mid + Far;
		Res.bMesas = Mid >= 3;
	}

	// ------------------------------------------------------------------------------------------------ boulders
	void BuildBoulders()
	{
		const TCHAR* Classes[4] = { TEXT("S"), TEXT("M"), TEXT("L"), TEXT("XL") };
		TArray<UStaticMesh*> ByClass[4];
		for (int32 C = 0; C < 4; ++C)
		{
			for (int32 V = 1; V <= 4; ++V)
			{
				if (UStaticMesh* M = Mesh(*FString::Printf(TEXT("SM_Canyon_Boulder_%s_%02d"), Classes[C], V)))
				{
					ByClass[C].Add(M);
				}
			}
		}
		if (ByClass[0].Num() + ByClass[1].Num() + ByClass[2].Num() + ByClass[3].Num() == 0)
		{
			return;
		}
		const float Cull[4] = { 12000.f, 26000.f, 55000.f, 90000.f };
		FRandomStream R = Ctx.MakeRng(0xB01Du);
		const int32 Target = FMath::RoundToInt(720.f * FMath::Clamp(Ctx.Density, 0.3f, 2.f));
		int32 Placed = 0;
		auto PlaceOne = [&](int32 Cls, const FVector2D& P, float Clear) -> bool
		{
			if (ByClass[Cls].Num() == 0)
			{
				return false;
			}
			UStaticMesh* M = ByClass[Cls][R.RandRange(0, ByClass[Cls].Num() - 1)];
			const FBox B = M->GetBoundingBox();
			const float S = R.FRandRange(0.8f, 1.35f) * (Cls == 3 && Clear > 6000.f ? R.FRandRange(1.f, 1.8f) : 1.f);
			const float Yaw = R.FRandRange(0.f, 360.f);
			if (!Q->FootprintClear(P, DirOf(Yaw), (float)B.GetExtent().X * S, (float)B.GetExtent().Y * S, 40.f) || InSolid(P, (float)B.GetExtent().X * S * 0.5f))
			{
				return false;
			}
			const float G = Q->GroundHeight(P);
			const FTransform X(FRotator(R.FRandRange(-6.f, 6.f), Yaw, R.FRandRange(-6.f, 6.f)), To3(P, G - (float)B.GetSize().Z * S * R.FRandRange(0.06f, 0.16f)), FVector(S));
			const bool bColl = Cls >= 2 && Clear < 2000.f;
			Emit(M, GBoulders, X, EApexWorldLayer::Near, bColl, Cls >= 1, Cull[Cls], Cls >= 2, R.FRand());
			if (Cls >= 2)
			{
				BoulderSpots.Add(P);
			}
			++Placed;
			return true;
		};
		for (int32 A = 0; A < Target * 6 && Placed < Target; ++A)
		{
			FVector2D P;
			if (!RoadBandPoint(R, 150.f, 45000.f, 2.4f, P))
			{
				continue;
			}
			const float Clear = Q->RoadClearance(P, 50000.f);
			if (Clear < 120.f || Q->IsOccupied(P) || Q->InWater(P, 0.f))
			{
				continue;
			}
			const float U = R.FRand();
			const int32 Cls = Clear < 2000.f ? (U < 0.55f ? 0 : (U < 0.9f ? 1 : 2)) : (U < 0.3f ? 0 : (U < 0.68f ? 1 : (U < 0.9f ? 2 : 3)));
			if (!PlaceOne(Cls, P, Clear))
			{
				continue;
			}
			// Big blocks shed a few smaller pieces around them.
			if (Cls >= 2 && R.FRand() < 0.55f)
			{
				const int32 N = R.RandRange(2, 4);
				for (int32 K = 0; K < N; ++K)
				{
					const float Ang = R.FRandRange(0.f, 2.f * UE_PI);
					const FVector2D Pk = P + FVector2D(FMath::Cos(Ang), FMath::Sin(Ang)) * R.FRandRange(250.f, 700.f);
					PlaceOne(R.RandRange(0, 1), Pk, Q->RoadClearance(Pk, 4000.f));
				}
			}
		}
		Res.Boulders += Placed;
		Res.bBoulders = Placed > Target / 4;
	}

	// ------------------------------------------------------------------------------------------------ flora
	void BuildFlora()
	{
		struct FSpec
		{
			const TCHAR* Names[3];
			int32 Count;
			float CMin, CMax, Bias, Cull, SMin, SMax;
			bool bShadow;
			bool bCollideNear;
			float NearBoulder;   // share placed in the lee of big boulders
		};
		const FSpec Specs[] = {
			{ { TEXT("SM_Canyon_Plant_DryGrass_01"), TEXT("SM_Canyon_Plant_DryGrass_02"), TEXT("SM_Canyon_Plant_DryGrass_03") }, 1200, 40.f, 1600.f, 1.6f, 7500.f, 0.8f, 1.45f, false, false, 0.15f },
			{ { TEXT("SM_Canyon_Plant_Sagebrush_01"), TEXT("SM_Canyon_Plant_Sagebrush_02"), nullptr }, 520, 120.f, 7000.f, 2.f, 18000.f, 0.8f, 1.25f, false, false, 0.1f },
			{ { TEXT("SM_Canyon_Plant_Creosote_01"), TEXT("SM_Canyon_Plant_Creosote_02"), TEXT("SM_Canyon_Plant_Creosote_03") }, 440, 300.f, 14000.f, 1.8f, 24000.f, 0.8f, 1.3f, false, false, 0.1f },
			{ { TEXT("SM_Canyon_Plant_PricklyPear_01"), nullptr, nullptr }, 170, 200.f, 7000.f, 1.7f, 18000.f, 0.75f, 1.3f, false, false, 0.25f },
			{ { TEXT("SM_Canyon_Plant_Saguaro_01"), TEXT("SM_Canyon_Plant_Saguaro_02"), TEXT("SM_Canyon_Plant_Saguaro_03") }, 280, 400.f, 40000.f, 2.2f, 80000.f, 0.85f, 1.2f, true, true, 0.f },
			{ { TEXT("SM_Canyon_Plant_DeadTree_01"), nullptr, nullptr }, 18, 1500.f, 20000.f, 1.4f, 60000.f, 0.8f, 1.2f, true, true, 0.f },
			{ { TEXT("SM_Canyon_Plant_Tumbleweed_01"), TEXT("SM_Canyon_Plant_Tumbleweed_02"), nullptr }, 50, 40.f, 2000.f, 1.5f, 12000.f, 0.8f, 1.3f, false, false, 0.3f },
		};
		FRandomStream R = Ctx.MakeRng(0xF10Au);
		int32 Planted = 0;
		int32 Species = 0;
		for (const FSpec& Sp : Specs)
		{
			TArray<UStaticMesh*> Ms;
			for (const TCHAR* N : Sp.Names)
			{
				if (N)
				{
					if (UStaticMesh* M = Mesh(N))
					{
						Ms.Add(M);
					}
				}
			}
			if (Ms.Num() == 0)
			{
				continue;
			}
			++Species;
			const int32 Target = FMath::RoundToInt(Sp.Count * FMath::Clamp(Ctx.Density, 0.3f, 2.f));
			int32 Got = 0;
			for (int32 A = 0; A < Target * 5 && Got < Target; ++A)
			{
				FVector2D P;
				if (BoulderSpots.Num() > 0 && R.FRand() < Sp.NearBoulder)
				{
					const float Ang = R.FRandRange(0.f, 2.f * UE_PI);
					P = BoulderSpots[R.RandRange(0, BoulderSpots.Num() - 1)] + FVector2D(FMath::Cos(Ang), FMath::Sin(Ang)) * R.FRandRange(250.f, 600.f);
				}
				else if (!RoadBandPoint(R, Sp.CMin, Sp.CMax, Sp.Bias, P))
				{
					continue;
				}
				const float Clear = Q->RoadClearance(P, Sp.CMax + 3000.f);
				if (Clear < Sp.CMin * 0.7f || Q->IsOccupied(P) || InSolid(P, 60.f) || Q->InWater(P, 0.f))
				{
					continue;
				}
				UStaticMesh* M = Ms[R.RandRange(0, Ms.Num() - 1)];
				const float S = R.FRandRange(Sp.SMin, Sp.SMax);
				const FBox B = M->GetBoundingBox();
				if (Clear < (float)B.GetExtent().Size2D() * S)
				{
					continue;
				}
				const FTransform X(FRotator(0.f, R.FRandRange(0.f, 360.f), 0.f), To3(P, Q->GroundHeight(P) - 8.f), FVector(S));
				Emit(M, GFlora, X, EApexWorldLayer::Street, Sp.bCollideNear && Clear < 2500.f, Sp.bShadow, Sp.Cull, false, R.FRand());
				++Got;
			}
			Planted += Got;
		}
		Res.Plants = Planted;
		Res.bFlora = Species >= 3 && Planted > 300;
	}

	// ------------------------------------------------------------------------------------------------ ground (pending group)
	void BuildGround()
	{
		UStaticMesh* Tile = Mesh(TEXT("SM_Canyon_Decal_SandEdge_Tile"));
		UStaticMesh* TileA = Mesh(TEXT("SM_Canyon_Decal_SandEdge_TileStart"));
		UStaticMesh* TileB = Mesh(TEXT("SM_Canyon_Decal_SandEdge_TileEnd"));
		UStaticMesh* Tongue = Mesh(TEXT("SM_Canyon_Decal_SandEdge_Tongues"));
		UStaticMesh* Drift = Mesh(TEXT("SM_Canyon_Decal_SandDrift_Road"));
		FRandomStream R = Ctx.MakeRng(0x6A0Du);
		if (Tile && Track->GetNumRoads() > 0)
		{
			// Sand drifted onto the asphalt edge in stretches (more under walls), chained 8 m tiles.
			const FApexTrackRoad& Main = Track->GetRoad(0);
			for (int32 Sd = -1; Sd <= 1; Sd += 2)
			{
				bool bOn = false;
				for (float D = 0.f; D < Main.Length - 800.f; D += 800.f)
				{
					const FApexTrackSample& S = SampleAt(0, D);
					const bool bWant = !InStrip(D) && !S.bTunnel && S.bRoad && FMath::PerlinNoise1D(D / 9000.f + Sd * 5.1f + 11.f) > 0.18f;
					const bool bNextWant = bWant && FMath::PerlinNoise1D((D + 800.f) / 9000.f + Sd * 5.1f + 11.f) > 0.18f;
					if (!bWant)
					{
						bOn = false;
						continue;
					}
					UStaticMesh* M = !bOn && TileA ? TileA : (!bNextWant && TileB ? TileB : (Tongue && R.FRand() < 0.25f ? Tongue : Tile));
					bOn = true;
					const FTransform RT = Track->GetRoadTransform(0, D + 400.f, Sd * (S.HalfWidth - 85.f));
					// Yaw 0 on the +Y (right) edge, 180 on the left: a local yaw, so the road's bank stays right.
					const FQuat Rq = Sd < 0 ? RT.GetRotation() * FQuat(FVector::UpVector, UE_PI) : RT.GetRotation();
					Emit(M, GGround, FTransform(Rq, RT.GetLocation() + RT.GetRotation().GetAxisZ() * 3.f), EApexWorldLayer::Street, false, false, 25000.f, false);
					++Res.Decals;
				}
			}
			if (Drift)
			{
				for (int32 K = 0; K < 14; ++K)
				{
					const float D = R.FRandRange(0.f, Main.Length);
					const FApexTrackSample& S = SampleAt(0, D);
					if (InStrip(D) || S.bTunnel || !S.bRoad || Q->NearTrackFeature(0, D, 6000.f))
					{
						continue;
					}
					const FTransform RT = Track->GetRoadTransform(0, D, R.FRandRange(-0.5f, 0.5f) * S.HalfWidth);
					const FQuat Rq = RT.GetRotation() * FQuat(FVector::UpVector, FMath::DegreesToRadians(R.FRandRange(-20.f, 20.f)));
					Emit(Drift, GGround, FTransform(Rq, RT.GetLocation() + RT.GetRotation().GetAxisZ() * 3.f), EApexWorldLayer::Street, false, false, 25000.f, false);
					++Res.Decals;
				}
			}
		}
		// Cracked mud in flat pockets.
		TArray<UStaticMesh*> Mud;
		for (const TCHAR* N : { TEXT("SM_Canyon_Decal_MudA_Plates"), TEXT("SM_Canyon_Decal_MudB_Crackle"), TEXT("SM_Canyon_Decal_MudC_DriedPond"), TEXT("SM_Canyon_Decal_MudD_SandBuried") })
		{
			if (UStaticMesh* M = Mesh(N))
			{
				Mud.Add(M);
			}
		}
		for (int32 A = 0; A < 900 && Mud.Num() > 0 && Res.Decals < 400; ++A)
		{
			FVector2D P;
			if (!RoadBandPoint(R, 1500.f, 15000.f, 1.5f, P) || Q->IsOccupied(P) || InSolid(P, 400.f))
			{
				continue;
			}
			const float G = Q->GroundHeight(P);
			if (FMath::Abs(Q->GroundHeight(P + FVector2D(400.f, 0.f)) - G) > 40.f || FMath::Abs(Q->GroundHeight(P + FVector2D(0.f, 400.f)) - G) > 40.f)
			{
				continue;
			}
			Emit(Mud[R.RandRange(0, Mud.Num() - 1)], GGround, FTransform(FRotator(0.f, R.FRandRange(0.f, 360.f), 0.f), To3(P, G + 4.f), FVector(R.FRandRange(0.8f, 1.6f))),
				EApexWorldLayer::Street, false, false, 15000.f, false);
			++Res.Decals;
		}
		// Dunes and ripple mounds in the open.
		const TPair<const TCHAR*, FVector4f> Dunes[4] = {
			{ TEXT("SM_Canyon_Dune_Barchan"), FVector4f(8.f, 8000.f, 40000.f, 0.f) },
			{ TEXT("SM_Canyon_Dune_Ridge"), FVector4f(6.f, 9000.f, 40000.f, 0.f) },
			{ TEXT("SM_Canyon_Dune_RippleMound_A"), FVector4f(50.f, 1500.f, 8000.f, 30000.f) },
			{ TEXT("SM_Canyon_Dune_RippleMound_B"), FVector4f(60.f, 1200.f, 8000.f, 20000.f) } };
		for (const TPair<const TCHAR*, FVector4f>& Dn : Dunes)
		{
			UStaticMesh* M = Mesh(Dn.Key);
			if (!M)
			{
				continue;
			}
			const FBox B = M->GetBoundingBox();
			int32 Got = 0;
			for (int32 A = 0; A < 400 && Got < (int32)Dn.Value.X; ++A)
			{
				FVector2D P;
				const float Yaw = R.FRandRange(0.f, 360.f);
				if (!RoadBandPoint(R, Dn.Value.Y, Dn.Value.Z, 1.3f, P) || Q->IsOccupied(P) || InSolid(P, (float)B.GetExtent().Size2D())
					|| !Q->FootprintClear(P, DirOf(Yaw), (float)B.GetExtent().X, (float)B.GetExtent().Y, 300.f))
				{
					continue;
				}
				float G = TNumericLimits<float>::Max();
				for (int32 C = 0; C < 4; ++C)
				{
					G = FMath::Min(G, Q->GroundHeight(P + DirOf(Yaw + 45.f + 90.f * C) * (float)B.GetExtent().Size2D() * 0.7f));
				}
				Emit(M, GGround, FTransform(FRotator(0.f, Yaw, 0.f), To3(P, G - 25.f)), EApexWorldLayer::Near, false, Dn.Value.W == 0.f, Dn.Value.W, true);
				++Got;
				++Res.Dunes;
			}
		}
	}

	// ------------------------------------------------------------------------------------------------ build
	FApexCanyonKitResult Build(FApexCanyonShadeTest ShadesStart)
	{
		if (!Track || !Q || !Sink || !Reg || Track->GetNumRoads() == 0)
		{
			return Res;
		}
		const double T0 = FPlatformTime::Seconds();
		LoadHoodoos();
		const bool bCliffs = LoadCliffKit();
		BuildArch(ShadesStart);
		if (bCliffs)
		{
			const FApexTrackRoad& Main = Track->GetRoad(0);
			BuildWalls(0, -1.f, 0.f, Main.Length, false, ShadesStart);
			BuildWalls(0, 1.f, 0.f, Main.Length, false, ShadesStart);
			for (int32 Rd = 1; Rd < Track->GetNumRoads(); ++Rd)
			{
				const FApexTrackRoad& Road = Track->GetRoad(Rd);
				if (Road.Samples.Num() > 1)
				{
					BuildWalls(Rd, Road.Side >= 0.f ? 1.f : -1.f, Road.Length * 0.12f, Road.Length * 0.88f, true, ShadesStart);
				}
			}
		}
		BuildRavineHoodoos();
		BuildMesas(ShadesStart);
		if (bCliffs)
		{
			BuildButtes(ShadesStart, StrataMaterial(Reg, false), StrataMaterial(Reg, true));
		}
		BuildHoodooClusters(ShadesStart);
		DressToes();
		BuildBoulders();
		BuildFlora();
		BuildGround();
		UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: walls %d pieces (road %d, shortcut %d), arch %d, buttes %d, mesas %d, hoodoos %d, boulders %d, plants %d, decals %d, dunes %d in %.0f ms."),
			Res.WallPieces, Res.bRoadWalls ? 1 : 0, Res.bShortcutWalls ? 1 : 0, Res.bArch ? 1 : 0, Res.Buttes, Res.Mesas, Res.Hoodoos, Res.Boulders, Res.Plants, Res.Decals, Res.Dunes,
			(FPlatformTime::Seconds() - T0) * 1000.0);
		return Res;
	}
};

FApexCanyonKit::FApexCanyonKit(const FApexWorldContext& InCtx, const TArray<FApexSceneryRavine>& InRavines, float InWallThickness)
	: Impl(MakeUnique<FImpl>(InCtx, InRavines, InWallThickness))
{
}

FApexCanyonKit::~FApexCanyonKit() = default;

FApexCanyonKitResult FApexCanyonKit::Build(FApexCanyonShadeTest ShadesStart)
{
	return Impl->Build(ShadesStart);
}

UMaterialInterface* FApexCanyonKit::StrataMaterial(UApexAssetRegistry* Registry, bool bFar)
{
	if (!Registry)
	{
		return nullptr;
	}
	if (bFar)
	{
		if (UMaterialInterface* M = Registry->GetSlotMaterial(FName(TEXT("M_Canyon_RockFar")), NAME_None))
		{
			return M;
		}
	}
	return Registry->GetSlotMaterial(FName(TEXT("M_Canyon_Rock")), NAME_None);
}
