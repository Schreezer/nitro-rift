// NEON APEX — Solar Canyon desert kit placement. See ApexCanyonKit.h for the overview and the asset contract.
#include "ApexCanyonKit.h"

#include "ApexAssetRegistry.h"
#include "ApexScenery.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexTypes.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Async/ParallelFor.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInterface.h"
#include "Math/RandomStream.h"
#include "ProceduralMeshComponent.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UObjectIterator.h"

namespace ApexCanyonKitImpl
{
	/** apex.Canyon.Show 0|1 [name filter]: hides / shows the desert kit's meshes, for GPU cost A/B (-ApexPerfSweep). */
	static FAutoConsoleCommandWithWorldAndArgs CmdCanyonShow(
		TEXT("apex.Canyon.Show"),
		TEXT("0/1 [filter]: hide or show the Solar Canyon kit's meshes (only those whose path contains the filter; 'terrain' and 'dome' name the ground and the sky)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
		{
			const bool bShow = Args.Num() == 0 || Args[0] != TEXT("0");
			const bool bDome = Args.Num() > 1 && Args[1] == TEXT("dome");
			if (Args.Num() > 1 && Args[1] == TEXT("terrain"))
			{
				for (TObjectIterator<UProceduralMeshComponent> It; It; ++It)
				{
					if (It->GetWorld() == World && It->GetOwner() && It->GetOwner()->IsA<AApexScenery>() && (It->GetName().Contains(TEXT("Terrain")) || It->GetName().Contains(TEXT("GroundRing"))))
					{
						It->SetVisibility(bShow);
					}
				}
				return;
			}
			for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
			{
				if (It->GetWorld() != World || !It->GetStaticMesh())
				{
					continue;
				}
				const FString Path = It->GetStaticMesh()->GetPathName();
				if (bDome)
				{
					if (Path.Contains(TEXT("SM_Canyon_SkyDome")))
					{
						It->SetVisibility(bShow);
					}
				}
				else if (Path.Contains(TEXT("/environment/canyon/")) && !Path.Contains(TEXT("/sky/")) && !Path.Contains(TEXT("SkyDome")) && (Args.Num() < 2 || Path.Contains(Args[1])))
				{
					It->SetVisibility(bShow);
				}
			}
		}));

	/** apex.Canyon.Shadows 0|1 <filter>: shadow casting of the meshes whose path contains the filter, for GPU cost A/B. */
	static FAutoConsoleCommandWithWorldAndArgs CmdCanyonShadows(
		TEXT("apex.Canyon.Shadows"),
		TEXT("0/1 <filter>: stop or resume shadow casting of the canyon scenery meshes whose path contains the filter."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
		{
			static TSet<TWeakObjectPtr<UStaticMeshComponent>> Off;     // only what this command switched off comes back
			for (TObjectIterator<UStaticMeshComponent> It; It && Args.Num() > 1; ++It)
			{
				if (It->GetWorld() == World && It->GetStaticMesh() && It->GetStaticMesh()->GetPathName().Contains(Args[1]) && It->GetOwner() && It->GetOwner()->IsA<AApexScenery>())
				{
					if (Args[0] == TEXT("0") && It->CastShadow)
					{
						It->SetCastShadow(false);
						Off.Add(*It);
					}
					else if (Args[0] != TEXT("0") && Off.Remove(*It) > 0)
					{
						It->SetCastShadow(true);
					}
				}
			}
		}));

	/** apex.Canyon.Fields 0|1 [filter]: scenery meshes in or out of the distance fields (sky occlusion, far shadows), for GPU cost A/B. */
	static FAutoConsoleCommandWithWorldAndArgs CmdCanyonFields(
		TEXT("apex.Canyon.Fields"),
		TEXT("0/1 [filter]: take the meshes whose path contains the filter out of the distance fields, or put them back ('movable' = all that move, 'cut' = the scenery apex.Canyon.FieldSize leaves out)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
		{
			static TSet<TWeakObjectPtr<UStaticMeshComponent>> Off;
			const bool bOn = Args.Num() == 0 || Args[0] != TEXT("0");
			const FString Filter = Args.Num() > 1 ? Args[1] : FString();
			int32 Num = 0;
			for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
			{
				if (It->GetWorld() != World || !It->GetStaticMesh())
				{
					continue;
				}
				const bool bMoves = It->Mobility == EComponentMobility::Movable;
				const bool bMatch = Filter == TEXT("movable") ? bMoves
					: Filter == TEXT("cut") ? It->ComponentHasTag(TEXT("FieldsCut"))
					: Filter.IsEmpty() || It->GetStaticMesh()->GetPathName().Contains(Filter);
				if (!bMatch)
				{
					continue;
				}
				Num += It->bAffectDistanceFieldLighting ? 1 : 0;
				if (!bOn && It->bAffectDistanceFieldLighting)
				{
					It->SetAffectDistanceFieldLighting(false);
					Off.Add(*It);
				}
				else if (bOn && !It->bAffectDistanceFieldLighting && (Off.Remove(*It) > 0 || Filter == TEXT("cut")))
				{
					It->SetAffectDistanceFieldLighting(true);
				}
			}
			UE_LOG(LogApex, Verbose, TEXT("apex.Canyon.Fields: %d components matched"), Num);
		}));

	const FName GCliffs(TEXT("environment_canyon_cliffs"));
	const FName GForm(TEXT("environment_canyon_formations"));
	const FName GBoulders(TEXT("environment_canyon_boulders"));
	const FName GFlora(TEXT("environment_canyon_flora"));
	const FName GMesas(TEXT("environment_canyon_mesas"));
	const FName GGround(TEXT("environment_canyon_ground"));
	const FName GSolar(TEXT("environment_canyon_solar"));
	const FName GRoadside(TEXT("environment_canyon_roadside"));
	const FName GOutpost(TEXT("environment_canyon_outpost"));

	/** Authored wall stretches of the main road, by control point index of MakeSolarCanyon (fractions interpolate). The
	 *  low sun shines toward +X +Y, so tall faces go where they catch it (outside of the first sweepers, the inland side of the
	 *  west straight, the right side of the climb to the rim) and the other side stays open: lit rock, long shadows that
	 *  mostly fall away from the road, and vistas over the solar basin. Gap = wall face to road wall beyond the talus. */
	struct FWallSpan { float P0; float P1; float Side; int32 Prof; float Gap; };
	const FWallSpan WallSpans[] = {
		{ 3.3f, 5.0f, -1.f, 1, 450.f }, { 5.0f, 7.1f, -1.f, 2, 350.f }, { 7.1f, 8.3f, -1.f, 1, 700.f },    // first sweeper: lit wall ahead
		{ 4.6f, 6.2f, 1.f, 0, 1400.f },
		{ 11.0f, 12.1f, -1.f, 1, 1100.f },
		{ 12.0f, 12.9f, 1.f, 1, 500.f }, { 12.9f, 15.0f, 1.f, 2, 350.f }, { 15.0f, 15.6f, 1.f, 1, 900.f },  // left sweeper off mesa one
		{ 13.0f, 15.4f, -1.f, 0, 1100.f },
		{ 16.9f, 18.4f, -1.f, 1, 500.f }, { 18.4f, 22.4f, -1.f, 2, 300.f }, { 22.4f, 24.0f, -1.f, 1, 800.f }, { 24.0f, 26.7f, -1.f, 2, 400.f },
		{ 17.6f, 21.0f, 1.f, 1, 350.f }, { 21.6f, 25.2f, 1.f, 0, 700.f },                                    // round the quarry mesa
		{ 30.6f, 31.4f, -1.f, 1, 700.f }, { 31.4f, 33.4f, -1.f, 2, 400.f },                                  // west straight
		{ 33.4f, 36.2f, -1.f, 1, 260.f }, { 33.2f, 36.1f, 1.f, 1, 260.f },                                   // the cut up to mesa two
		{ 36.2f, 37.9f, -1.f, 0, 1300.f },
		{ 41.0f, 42.0f, -1.f, 1, 700.f }, { 42.0f, 44.6f, -1.f, 2, 600.f }, { 42.4f, 44.0f, 1.f, 0, 1200.f },
		{ 45.0f, 46.5f, 1.f, 2, 350.f }, { 46.5f, 47.3f, 1.f, 1, 700.f },                                    // climb to the rim, west side open
		{ 49.2f, 51.6f, 1.f, 2, 400.f }, { 50.3f, 51.5f, -1.f, 1, 350.f },
		{ 52.4f, 54.2f, 1.f, 1, 800.f }, { 54.4f, 55.9f, 1.f, 1, 450.f }, { 54.2f, 55.6f, -1.f, 1, 900.f },  // canyon mouth over the town
	};

	enum EProf : int32 { P15 = 0, P30 = 1, P60 = 2 };

#include "ApexCanyonKitScatter.inl"
	constexpr float SpotTile = 6400.f;   // cm, the tile of GCanyonSpots and of T_CanyonG_Scrub_M in the terrain material

	inline FVector2D To2(const FVector& V) { return FVector2D(V.X, V.Y); }
	inline FVector To3(const FVector2D& V, float Z) { return FVector(V.X, V.Y, Z); }
	inline FVector2D Flat(const FVector& V) { return FVector2D(V.X, V.Y).GetSafeNormal(); }
	inline float YawOf(const FVector2D& D) { return FMath::RadiansToDegrees(FMath::Atan2((float)D.Y, (float)D.X)); }
	inline FVector2D DirOf(float YawDeg) { const float R = FMath::DegreesToRadians(YawDeg); return FVector2D(FMath::Cos(R), FMath::Sin(R)); }
	inline float NormDeg(float A) { return FRotator::NormalizeAxis(A); }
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
		bool bMirror = false;      // drawn with X scale -1: a transition that steps the other way (cliffs MANIFEST, Chaining)
		FBox Box = FBox(ForceInit);
		TArray<UStaticMesh*, TInlineAllocator<4>> Looks;   // the mesh and its sisters: same sockets and end chimneys, other rock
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
	TFunction<float(const FVector2D&)> WashFn;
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
	const FCliffPiece* Up[4] = { nullptr, nullptr, nullptr, nullptr };   // P15->P30, P30->P60, and their mirrors P30->P15, P60->P30
	TArray<const FCliffPiece*> Corners;
	const FCliffPiece* Convex60 = nullptr;
	const FCliffPiece* Convex30 = nullptr;

	FImpl(const FApexWorldContext& InCtx, const TArray<FApexSceneryRavine>& InRavines, float InWall, TFunction<float(const FVector2D&)> InWash)
		: Ctx(InCtx), Ravines(InRavines), Wall(InWall), WashFn(MoveTemp(InWash)), Track(InCtx.Track), Q(InCtx.Query), Sink(InCtx.Sink), Reg(InCtx.Registry)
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
		if (M && Layer != EApexWorldLayer::Far && (bCollision || bShadow))
		{
			Audits.Add({ M, X, Group, bCollision });
		}
		FApexInstanceDesc I;
		I.Xform = X;
		I.CD[ApexWorldCD::Variant] = Variant;
		I.CD[ApexWorldCD::Phase] = FMath::Frac(float(X.GetLocation().X * 0.00013 + X.GetLocation().Y * 0.00029));
		Sink->Add(K, I);
	}

	/** Ground growth: no shadow of its own (the terrain paints it), shrinks away before its draw distance (custom data 7). */
	void EmitGrowth(UStaticMesh* M, FName Group, const FTransform& X, float Cull, float Variant, UMaterialInterface* Mat0)
	{
		FApexDrawKey K;
		K.Mesh = M;
		K.Material0 = Mat0;
		K.Group = Group;
		K.Layer = EApexWorldLayer::Street;
		K.bShadow = false;
		K.CullDistance = Cull;
		K.bLumen = false;
		FApexInstanceDesc I;
		I.Xform = X;
		I.CD[ApexWorldCD::Variant] = Variant;
		I.CD[ApexWorldCD::Extra] = Cull / 100.f;
		Sink->Add(K, I);
	}

	struct FAudit { UStaticMesh* Mesh; FTransform X; FName Group; bool bCollision; };
	TArray<FAudit> Audits;               // every rock / plant / panel with collision or a shadow, for AuditPlacement

	/** Self-check after the build, one log line per group: pieces whose base hangs over the ground, pieces whose footprint
	 *  comes too close to a road, pieces inside a jump's flight envelope. */
	void AuditPlacement() const
	{
		struct FRow { int32 Num = 0; int32 Floating = 0; float WorstGap = -1.e9f; FString WorstName; int32 OnRoad = 0; float MinClear = 1.e9f; int32 InFlight = 0; };
		TMap<FName, FRow> Rows;
		for (const FAudit& A : Audits)
		{
			FRow& R = Rows.FindOrAdd(A.Group);
			++R.Num;
			const FBox B = A.Mesh->GetBoundingBox();
			const FObb O = ObbOf(B, A.X);
			const FVector2D AY(-O.AX.Y, O.AX.X);
			const bool bArch = A.Mesh->GetName().Contains(TEXT("Arch"));
			const bool bCliff = A.Group == GCliffs;
			const float BaseZ = (float)(A.X.GetLocation().Z + (bCliff ? FMath::Max(B.Min.Z, -60.0) : B.Min.Z) * A.X.GetScale3D().Z);
			const float BackZ = (float)(A.X.GetLocation().Z + B.Min.Z * A.X.GetScale3D().Z);   // a wall reaches further down behind
			const FVector AxT = A.X.GetRotation().GetAxisX();
			const float Rise = (float)(AxT.Z / FMath::Max((double)FVector2D(AxT.X, AxT.Y).Size(), 0.2));   // a row pitched along a slope
			// Gap: the base over the lowest ground inside the inner 70 % of the footprint (the rim is feathered talus).
			const bool bStem = A.Group == GFlora || A.Mesh->GetName().Contains(TEXT("Heliostat"));   // stands on its pivot
			const float Sp = bStem ? 0.05f : 0.35f;
			float Gap = -TNumericLimits<float>::Max();
			for (int32 I = -2; I <= 2; ++I)
			{
				for (int32 J = -2; J <= 2; ++J)
				{
					const FVector2D P = (bStem ? To2(A.X.GetLocation()) : O.C) + O.AX * (O.Half.X * I * Sp) + AY * (O.Half.Y * J * Sp);
					const bool bLeg = !bArch || FMath::Abs(J) == 2;
					if (bLeg)
					{
						Gap = FMath::Max(Gap, (bCliff && J < 0 ? BackZ : BaseZ) + Rise * (float)FVector2D::DotProduct(P - To2(A.X.GetLocation()), O.AX) - Q->GroundHeight(P));
					}
				}
			}
			R.Floating += Gap > 15.f ? 1 : 0;
			if (Gap > R.WorstGap)
			{
				R.WorstGap = Gap;
				R.WorstName = FString::Printf(TEXT("%s (%.0f, %.0f)"), *A.Mesh->GetName(), A.X.GetLocation().X / 100.0, A.X.GetLocation().Y / 100.0);
			}
			if (!A.bCollision || bArch)
			{
				continue;
			}
			const int32 Nx = FMath::Clamp(FMath::CeilToInt((float)O.Half.X / 400.f), 1, 20);
			const int32 Ny = FMath::Clamp(FMath::CeilToInt((float)O.Half.Y / 400.f), 1, 20);
			float Clear = TNumericLimits<float>::Max();
			bool bFlight = false;
			for (int32 I = -Nx; I <= Nx; ++I)
			{
				for (int32 J = -Ny; J <= Ny; ++J)
				{
					const FVector2D P = O.C + O.AX * (O.Half.X * I / Nx) + AY * (O.Half.Y * J / Ny);
					Clear = FMath::Min(Clear, Q->RoadClearance(P, 3000.f));
					bFlight |= Q->InFlightEnvelope(To3(P, BaseZ + (float)B.GetSize().Z * 0.6f), 0.f);
				}
			}
			for (const FCliffPiece* Corner : Corners)
			{
				if (Corner->Mesh == A.Mesh && Corner->End.GetLocation().Y < 0.0)
				{
					Clear = ArcClearance(*Corner, A.X);   // convex: the box overstates it on the road side
				}
			}
			R.OnRoad += Clear < 40.f ? 1 : 0;
			R.MinClear = FMath::Min(R.MinClear, Clear);
			R.InFlight += bFlight ? 1 : 0;
		}
		for (const TPair<FName, FRow>& It : Rows)
		{
			UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: audit %s: %d pieces, %d over the ground by > 15 cm (worst %.0f cm, %s), %d within 40 cm of a road wall (min %.0f cm), %d in a flight envelope."),
				*It.Key.ToString(), It.Value.Num, It.Value.Floating, It.Value.WorstGap, *It.Value.WorstName, It.Value.OnRoad, It.Value.MinClear, It.Value.InFlight);
		}
	}

	TMap<const FCliffPiece*, int32> LookTurn;

	/** The next of a piece's meshes, in turn: two neighbours in a wall are never the same rock. */
	UStaticMesh* NextLook(const FCliffPiece* P)
	{
		return P->Looks.Num() > 1 ? P->Looks[LookTurn.FindOrAdd(P)++ % P->Looks.Num()] : P->Mesh;
	}

	void EmitCliff(const FPlaced& P, float Variant)
	{
		if (!P.Piece->bMirror)
		{
			Emit(NextLook(P.Piece), GCliffs, P.X, EApexWorldLayer::Near, true, true, 0.f, true, Variant);
			return;
		}
		// Instances cannot flip their winding one by one: a mirrored piece is a component of its own.
		FApexDrawKey K;
		K.Mesh = P.Piece->Mesh;
		K.Group = GCliffs;
		K.Layer = EApexWorldLayer::Near;
		K.bCollision = true;
		K.bShadow = true;
		Audits.Add({ K.Mesh, P.X, GCliffs, true });
		if (UStaticMeshComponent* C = Sink->AddMovable(K, FTransform(P.X.GetRotation(), P.X.GetLocation(), FVector(-1.f, 1.f, 1.f))))
		{
			C->SetMobility(EComponentMobility::Static);   // it never moves: keeps the distance fields and shadow caches quiet
		}
		++Res.WallMirrored;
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

	/** Lowest ground under the inner part of a mesh footprint (nothing on a slope or a ravine lip may hang over). */
	float FootGround(const FBox& B, const FVector2D& P, float Yaw, float S, float Inner = 0.75f) const
	{
		float G = Q->GroundHeight(P);
		const FVector2D Ax = DirOf(Yaw);
		const FVector2D Ay(-Ax.Y, Ax.X);
		for (int32 I = -1; I <= 1; ++I)
		{
			for (int32 J = -1; J <= 1; ++J)
			{
				const float Lx = (float)(B.GetCenter().X + B.GetExtent().X * Inner * I) * S;
				const float Ly = (float)(B.GetCenter().Y + B.GetExtent().Y * Inner * J) * S;
				G = FMath::Min(G, Q->GroundHeight(P + Ax * Lx + Ay * Ly));
			}
		}
		return G;
	}

	/** Main-road distance of a (fractional) control point index, -1 when the layout has changed. */
	float PointD(float Index) const
	{
		const TArray<float>& C = Track->GetRoad(0).ControlDistances;
		const int32 I = FMath::FloorToInt(Index);
		if (!C.IsValidIndex(I) || !C.IsValidIndex(I + 1))
		{
			return C.IsValidIndex(I) ? C[I] : -1.f;
		}
		return FMath::Lerp(C[I], C[I + 1], Index - (float)I);
	}

	const FWallSpan* SpanAt(float Side, float D) const
	{
		for (const FWallSpan& W : WallSpans)
		{
			if (W.Side * Side > 0.f && D >= PointD(W.P0) && D < PointD(W.P1))
			{
				return &W;
			}
		}
		return nullptr;
	}

	/** FootprintClear for big masses: samples every ~12 m, so no road can slip between the probes. */
	bool BigFootprintClear(const FVector2D& C, const FVector2D& AxisX, float HalfX, float HalfY, float Margin) const
	{
		const FVector2D AY(-AxisX.Y, AxisX.X);
		const int32 Nx = FMath::Max(2, FMath::CeilToInt(HalfX / 1200.f)) * 2;
		const int32 Ny = FMath::Max(2, FMath::CeilToInt(HalfY / 1200.f)) * 2;
		for (int32 I = 0; I <= Nx; ++I)
		{
			for (int32 J = 0; J <= Ny; ++J)
			{
				const FVector2D P = C + AxisX * (HalfX * (2.f * I / Nx - 1.f)) + AY * (HalfY * (2.f * J / Ny - 1.f));
				if (Q->RoadClearance(P, Margin + 2000.f) < Margin)
				{
					return false;
				}
			}
		}
		return true;
	}

	/** Lowest and highest ground under a rectangle (6x6 probes). */
	void GroundRange(const FVector2D& C, const FVector2D& AxisX, float HalfX, float HalfY, float& OutMin, float& OutMax) const
	{
		const FVector2D AY(-AxisX.Y, AxisX.X);
		OutMin = TNumericLimits<float>::Max();
		OutMax = -TNumericLimits<float>::Max();
		for (int32 I = 0; I < 6; ++I)
		{
			for (int32 J = 0; J < 6; ++J)
			{
				const float G = Q->GroundHeight(C + AxisX * (HalfX * (I / 2.5f - 1.f)) + AY * (HalfY * (J / 2.5f - 1.f)));
				OutMin = FMath::Min(OutMin, G);
				OutMax = FMath::Max(OutMax, G);
			}
		}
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
		P.Looks.Add(M);
		for (const TCHAR* Sister : { TEXT("_B"), TEXT("_C") })
		{
			// SM_..._P60_A has sisters _P60_B and _P60_C (Game/SourceArt/CanyonRock/rock/build_rock.py).
			const FString N(Name);
			UStaticMesh* S = N.EndsWith(TEXT("_A")) ? Mesh(*(N.LeftChop(2) + Sister)) : nullptr;
			if (S)
			{
				P.Looks.Add(S);
				P.Box += S->GetBoundingBox();
			}
		}
		// The meshes run 5 m past their sockets, inside their neighbours, and their backs spread out at the foot: neither counts
		// when a wall is fitted.
		const double Past = bCorner ? 200.0 : 50.0;     // the toe of a convex corner swings out
		P.Box.Min.X = FMath::Max(P.Box.Min.X, FMath::Min(S0.X, S1.X) - Past);
		P.Box.Max.X = FMath::Min(P.Box.Max.X, FMath::Max(S0.X, S1.X) + Past);
		P.Box.Min.Y = FMath::Max(P.Box.Min.Y, FMath::Min3(S0.Y, S1.Y, 0.0) - 1850.0);
		P.Box.Min.Z = FMath::Max(P.Box.Min.Z, -60.0);
		Pieces.Add(P);
		return true;
	}

	bool LoadCliffKit()
	{
		Pieces.Reserve(16);   // pointers into it are kept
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
		for (int32 I = 0, Num = Pieces.Num(); I < Num; ++I)
		{
			if (!Pieces[I].bCorner && Pieces[I].ProfStart != Pieces[I].ProfEnd)
			{
				FCliffPiece M = Pieces[I];   // a straight piece: the sockets sit at -L/2 and +L/2, so only the profiles swap
				M.bMirror = true;
				Swap(M.ProfStart, M.ProfEnd);
				M.Box = FBox(FVector(-M.Box.Max.X, M.Box.Min.Y, M.Box.Min.Z), FVector(-M.Box.Min.X, M.Box.Max.Y, M.Box.Max.Z));
				Pieces.Add(M);
			}
		}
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
				if (N.Contains(TEXT("30_Convex")))
				{
					Convex30 = &P;
				}
			}
			else if (P.ProfStart != P.ProfEnd)
			{
				Up[P.bMirror ? 2 + P.ProfEnd : P.ProfStart] = &P;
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
		float Gap = 850.f + 450.f * N;
		if (!bShortcut)
		{
			// The span's gap, eased over 60 m toward the neighbouring span so a run never kinks where the gap changes.
			float Sum = 0.f;
			int32 Num = 0;
			for (float Dd = D - 6000.f; Dd <= D + 6000.f; Dd += 2000.f)
			{
				if (const FWallSpan* W = SpanAt(Side, Dd))
				{
					Sum += W->Gap;
					++Num;
				}
			}
			Gap = (Num > 0 ? Sum / Num : 900.f) + 260.f * N;
		}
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
		return SpanAt(Side, D) != nullptr;
	}

	int32 WantProfile(float Side, float D, bool bShortcut) const
	{
		if (bShortcut)
		{
			return FMath::PerlinNoise1D(D / 30000.f + Side * 7.3f + 40.f) > 0.05f ? P60 : P30;   // the quarry ledge runs under a high face
		}
		const FWallSpan* W = SpanAt(Side, D);
		int32 Prof = W ? W->Prof : P30;
		// A wall steps down toward its open ends (60 -> 30 -> 15 m): a tall piece ending in the open shows its flat cut end.
		if (!SpanAt(Side, D + 5000.f) || !SpanAt(Side, D - 3000.f))
		{
			Prof = FMath::Min(Prof, (int32)P15);
		}
		else if (!SpanAt(Side, D + 11000.f) || !SpanAt(Side, D - 8000.f))
		{
			Prof = FMath::Min(Prof, (int32)P30);
		}
		return Prof;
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
				FinishRun(Run, Side, bShortcut, ShadesStart);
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
				Prof = bShortcut ? WantProfile(Side, D, bShortcut) : FMath::Max(WantProfile(Side, D, bShortcut) - 1, (int32)P15);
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
				for (int32 U = 0; U < 4; ++U)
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
				AddStraights(Prof + Step, 16.f);   // a plain step shows the taller piece's flat end: only when nothing else follows the road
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
				AddStraights(P30, 14.f);   // tight bends: the short P30 piece follows them best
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
			// Pull each piece back into the one before it: butted edges show pinholes of sky along the seam, and where the wall
			// bends away from the road the faces (up to 3 m in front of the joint) open a wedge.
			const float Overlap = Run.Num() == 0 ? 0.f : 8.f + 300.f * FMath::Sin(FMath::DegreesToRadians(FMath::Abs(NormDeg(BestHeading - Heading))));
			const FTransform J(FRotator(0.f, BestHeading, 0.f), To3(JPos - DirOf(BestHeading) * Overlap, 0.f));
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
				for (const float Ly : { 300.f, 100.f, -100.f })
				{
					const float G = Q->GroundHeight(To2(W.TransformPosition(FVector(Lx, Ly, 0.f))));
					GToeMin = FMath::Min(GToeMin, G);
					GToeMax = FMath::Max(GToeMax, G);
				}
				GBackMin = FMath::Min(GBackMin, Q->GroundHeight(To2(W.TransformPosition(FVector(Lx, -1500.f, 0.f)))));
			}
			const float Height = (float)Best->Box.Max.Z;
			float Z = GToeMin - 60.f;
			if (Run.Num() > 0 && ZPrev <= GToeMin - 60.f && GToeMax - ZPrev < Height * 0.12f)
			{
				Z = ZPrev;   // keep the run level while the ground allows, but do not drown the talus
			}
			bool bOk = (GToeMax - Z) < Height * 0.6f && (Z - GBackMin) < 350.f;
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

	/** Road clearance of a convex corner along its real arc: its bounding box pokes out toward the road where the rock curves away. */
	float ArcClearance(const FCliffPiece& P, const FTransform& X) const
	{
		float Min = 4000.f;
		const FVector S = P.Start.GetLocation();
		const FVector E = P.End.GetLocation();
		const float Half = FMath::DegreesToRadians(FMath::Abs(NormDeg((float)(P.End.Rotator().Yaw - P.Start.Rotator().Yaw)))) * 0.5f;
		const float R = (float)(E.X - S.X) * 0.5f / FMath::Max(FMath::Sin(Half), 0.05f);
		for (int32 I = -4; I <= 4; ++I)
		{
			const float A = Half * I / 4.f;
			const FVector N(FMath::Sin(A), FMath::Cos(A), 0.f);
			for (const float Out : { 330.f, -700.f, -1800.f })
			{
				const FVector L = FVector(0.f, -R, 0.f) + N * (R + Out);
				Min = FMath::Min(Min, Q->RoadClearance(To2(X.TransformPosition(L)), 4000.f));
			}
		}
		return Min;
	}

	/** How much of a flat cut (facing Face) the cars on the main road see ahead of them from 30-500 m: a sum of the view
	 *  cosines, weighted down with distance. 0 = never seen. */
	float CutSeen(const FVector2D& Cut, const FVector2D& Face) const
	{
		const FApexTrackRoad& Main = Track->GetRoad(0);
		const int32 Step = FMath::Max(1, FMath::RoundToInt(2000.f / FMath::Max(Main.Spacing, 1.f)));
		float Sum = 0.f;
		for (int32 I = 0; I < Main.Samples.Num(); I += Step)
		{
			const FApexTrackSample& S = Main.Samples[I];
			const FVector2D To = Cut - To2(S.Location);
			const float Dist = (float)To.Size();
			if (Dist < 3000.f || Dist > 50000.f || FVector2D::DotProduct(To, Flat(S.Forward)) < Dist * 0.6f)
			{
				continue;
			}
			Sum += FMath::Max(0.f, (float)-FVector2D::DotProduct(To, Face) / Dist) * (3000.f / Dist);
		}
		return Sum;
	}

	/** A cliff piece's end is a flat cut, 21 m deep. Where the next piece is lower (or there is none) and the traffic can see
	 *  it, the wall turns the corner away from the road. P30: the kit's convex corners, chained on the sockets (60 + 60, 60 + 30,
	 *  60, 30 + 30 or 30 deg). P15 / P60 have no corners: one or two straights of the same height turn away from the road,
	 *  45 deg each. End = -1 / +1: local X. */
	void WrapEnd(const FPlaced& P, int32 End, FApexCanyonShadeTest ShadesStart, TArray<FPlaced>& Out, bool bQuiet = false)
	{
		const int32 Pr = End < 0 ? P.Piece->ProfStart : P.Piece->ProfEnd;
		const FTransform Sock = End < 0 ? P.Piece->Start : P.Piece->End;
		const FTransform EndW = Sock * P.X;
		const FVector Outward = EndW.TransformVectorNoScale(FVector((float)End, 0.f, 0.f));
		const float Bare = CutSeen(To2(EndW.GetLocation()), To2(Outward));
		if (Bare < 0.15f)
		{
			return;
		}
		const float Zw = (float)P.X.GetLocation().Z;
		struct FOption { TArray<FPlaced, TInlineAllocator<2>> Set; float Score = 0.f; };
		TArray<FOption> Options;
		int32 Why = 0;
		// Ground, road, flight and start-light checks; lowers the whole set together. 0 = fits.
		auto Fit = [&](FOption& Opt)
		{
			float GMin = TNumericLimits<float>::Max();
			for (const FPlaced& C : Opt.Set)
			{
				const float H2 = (float)C.Piece->Box.GetExtent().X;
				for (int32 K = 0; K <= 4; ++K)
				{
					for (const float Ly : { 200.f, -100.f, -1200.f })
					{
						GMin = FMath::Min(GMin, Q->GroundHeight(To2(C.X.TransformPosition(FVector((K / 2.f - 1.f) * (H2 - 150.f), Ly, 0.f)))));
					}
				}
			}
			const float Z = FMath::Min(Zw, GMin - 60.f);
			if (Zw - Z > (Pr == P60 ? 2100.f : (Pr == P30 ? 1300.f : 450.f)))
			{
				return 1;
			}
			Opt.Score += (Zw - Z) * 0.002f;   // a lower corner leaves the top of the cut bare
			for (FPlaced& C : Opt.Set)
			{
				C.X.SetLocation(FVector(C.X.GetLocation().X, C.X.GetLocation().Y, Z));
				const FObb O = ObbOf(C.Piece->Box, C.X);
				const float Top = Z + (float)C.Piece->Box.Max.Z;
				if (!(C.Piece->bCorner ? ArcClearance(*C.Piece, C.X) >= 120.f : BigFootprintClear(O.C, O.AX, (float)O.Half.X, (float)O.Half.Y, 120.f)))
				{
					return 2;
				}
				if (Q->InFlightEnvelope(To3(O.C, Z + 800.f), 1200.f) || Q->InFlightEnvelope(To3(O.C, Top), 1200.f))
				{
					return 3;
				}
				if (ShadesStart(O.C, (float)O.Half.GetMax(), Top))
				{
					return 4;
				}
			}
			return 0;
		};
		if (Pr == P30 && Convex60)
		{
			const FCliffPiece* Chains[5][2] = { { Convex60, Convex60 }, { Convex60, Convex30 }, { Convex60, nullptr }, { Convex30, Convex30 }, { Convex30, nullptr } };
			for (int32 K = 0; K < (Convex30 ? 5 : 1); ++K)
			{
				FOption Opt;
				FTransform At = EndW;
				for (const FCliffPiece* C : Chains[K])
				{
					if (C)
					{
						// 8 cm into the rock before it, like the joints of the run.
						At.AddToTranslation(At.TransformVectorNoScale(FVector(-8.f * End, 0.f, 0.f)));
						const FTransform W = (End > 0 ? C->Start : C->End).Inverse() * At;
						Opt.Set.Add({ C, W });
						At = (End > 0 ? C->End : C->Start) * W;
					}
				}
				Opt.Score = CutSeen(To2(At.GetLocation()), To2(At.TransformVectorNoScale(FVector((float)End, 0.f, 0.f)))) + 0.02f * Opt.Set.Num();
				const int32 Bad = Fit(Opt);
				if (Bad == 0)
				{
					Options.Add(Opt);
				}
				else
				{
					Why = Bad;
				}
			}
		}
		if (Options.Num() == 0)
		{
			const FCliffPiece* Ret = Straight[Pr][Pr == P30 && Straight[Pr][1] ? 1 : 0];
			const float Lean = Pr == P60 ? 1340.f : (Pr == P30 ? 840.f : 460.f);   // lip setback (rocklib.py TAB ylip)
			for (const float Turn : { 45.f, 36.f, 54.f })
			{
				for (int32 Num = 2; Num >= 1 && Ret; --Num)
				{
					const float H2 = (float)Ret->Box.GetExtent().X;
					const float Rad = FMath::DegreesToRadians(Turn);
					const FVector2D Dir(End * FMath::Cos(Rad), -FMath::Sin(Rad));
					FOption Opt;
					FTransform At = EndW;
					for (int32 K = 0; K < Num; ++K)
					{
						// Out by the lean, so its face covers the cut, and back by part of it, so its own near end stays inside the rock.
						const FVector C(End * Lean * FMath::Sin(Rad) + Dir.X * H2, -0.42f * Lean + Dir.Y * H2, 0.f);
						const FTransform W(FRotator(0.f, At.Rotator().Yaw - End * Turn, 0.f), At.TransformPosition(C));
						Opt.Set.Add({ Ret, W });
						At = (End < 0 ? Ret->Start : Ret->End) * W;
					}
					Opt.Score = CutSeen(To2(At.GetLocation()), To2(At.TransformVectorNoScale(FVector((float)End, 0.f, 0.f)))) + 0.02f * Num;
					const int32 Bad = Fit(Opt);
					if (Bad == 0)
					{
						Options.Add(Opt);
					}
					else
					{
						Why = Bad;
					}
				}
			}
		}
		const FOption* Best = nullptr;
		for (const FOption& O : Options)
		{
			if (!Best || O.Score < Best->Score - 0.03f)
			{
				Best = &O;
			}
		}
		if (Best)
		{
			Out.Append(Best->Set);
			return;
		}
		++Res.WallBareCuts;
		if (bQuiet)
		{
			return;
		}
		UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: bare cut left at (%.0f, %.0f) m, profile %d, seen %.2f: last reason %s."), EndW.GetLocation().X / 100.0, EndW.GetLocation().Y / 100.0, Pr, Bare,
			Why == 1 ? TEXT("ground falls away") : Why == 2 ? TEXT("road") : Why == 3 ? TEXT("flight") : TEXT("shades the start"));
	}

	/** Emits a finished run, dresses its toe and caps, and records it for scatter. */
	void FinishRun(const TArray<FPlaced>& InRun, float Side, bool bShortcut, FApexCanyonShadeTest ShadesStart)
	{
		// An end whose cut cannot be wrapped (the road bends too close) stops the run one to three pieces earlier.
		TArray<FPlaced> Run = InRun;
		for (const bool bLast : { false, true })
		{
			TArray<FPlaced> Trial = Run;
			for (int32 K = 0; K < 4 && Trial.Num() > 1; ++K)
			{
				const int32 Before = Res.WallBareCuts;
				TArray<FPlaced> Unused;
				WrapEnd(bLast ? Trial.Last() : Trial[0], (bLast ? 1 : -1) * (Side > 0.f ? -1 : 1), ShadesStart, Unused, true);
				const bool bBare = Res.WallBareCuts > Before;
				Res.WallBareCuts = Before;
				if (!bBare)
				{
					Run = Trial;
					break;
				}
				Trial.RemoveAt(bLast ? Trial.Num() - 1 : 0);
			}
		}
		FRandomStream R = Ctx.MakeRng(0x5C1EE0u + uint32(Run.Num()) * 977u + uint32(FMath::Abs(Run[0].X.GetLocation().X)) % 65521u);
		for (const FPlaced& P : Run)
		{
			EmitCliff(P, R.FRand());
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
		// Corners round every exposed cut: run ends and plain height steps.
		{
			TArray<FPlaced> Wraps;
			const int32 Ahead = Side > 0.f ? -1 : 1;   // right-side walls are yawed 180: their Start is the far end
			for (int32 I = 0; I < Run.Num(); ++I)
			{
				for (const int32 Dir : { -1, 1 })
				{
					const int32 End = Dir * Ahead;
					const int32 Pr = End < 0 ? Run[I].Piece->ProfStart : Run[I].Piece->ProfEnd;
					if (Run.IsValidIndex(I + Dir))
					{
						const FPlaced& N = Run[I + Dir];
						if ((End > 0 ? N.Piece->ProfStart : N.Piece->ProfEnd) >= Pr)
						{
							continue;
						}
					}
					WrapEnd(Run[I], End, ShadesStart, Wraps);
				}
			}
			if (FParse::Param(FCommandLine::Get(), TEXT("ApexCanyonDump")))
			{
				// Plan of the walls for offline checks: piece, x y z (m), yaw, wrap.
				auto Dump = [this](const FPlaced& P, int32 bWrap)
				{
					const FVector L = P.X.GetLocation() / 100.0;
					UE_LOG(LogApex, Log, TEXT("ApexCanyonDump: %s %.1f %.1f %.1f %.1f %d"), *P.Piece->Mesh->GetName(), L.X, L.Y, L.Z, P.X.Rotator().Yaw, bWrap);
				};
				for (const FPlaced& P : Run) { Dump(P, 0); }
				for (const FPlaced& P : Wraps) { Dump(P, 1); }
			}
			for (const FPlaced& P : Wraps)
			{
				EmitCliff(P, R.FRand());
				Solids.Add(ObbOf(P.Piece->Box, P.X));
				Q->TryOccupy(To2(P.X.TransformPosition(FVector(0.f, -900.f, 0.f))), 900.f);
				++Res.WallPieces;
				++Res.WallCorners;
			}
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
			const FTransform X(FRotator(0.f, Yaw, 0.f), To3(B2, FootGround(MB, B2, Yaw, 1.f) - 20.f));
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
				Emit(M, GBoulders, FTransform(FRotator(0.f, Yaw, 0.f), To3(P2, FootGround(MB, P2, Yaw, S) - 6.f), FVector(S)), EApexWorldLayer::Near, false, false, 30000.f, false);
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
					const FTransform X(FRotator(R.FRandRange(-5.f, 5.f), Yaw, R.FRandRange(-5.f, 5.f)), To3(P2, FootGround(MB, P2, Yaw, 1.f) - (float)MB.GetSize().Z * 0.12f));
					Emit(M, GBoulders, X, EApexWorldLayer::Near, Q->RoadClearance(P2, 3000.f) < 1500.f, true, 60000.f, true);
					BoulderSpots.Add(P2);
					++Res.Boulders;
				}
			}
		}
	}

	/** Clads both walls of every jump ravine with 30 m cliff pieces (the terrain grid alone gives a flat 2.5:1 plane) and piles
	 *  fallen rock along their feet. The pieces stay under the lip and carry no collision: a car that gets there respawns. */
	void BuildRavineWalls()
	{
		const FCliffPiece* Long = Straight[P30][0];
		const FCliffPiece* Short = Straight[P30][1] ? Straight[P30][1] : Long;
		if (!Long)
		{
			return;
		}
		FRandomStream R = Ctx.MakeRng(0x4A71Eu);
		int32 NWall = 0;
		for (const FApexSceneryRavine& Rv : Ravines)
		{
			const FVector2D Rt(-Rv.Fwd.Y, Rv.Fwd.X);
			for (const float End : { -1.f, 1.f })
			{
				// The face (local +Y) looks into the gap; local +X runs along Ax.
				const float Yaw = ApexWorldMath::YawForLocalY(Rv.Fwd * -End);
				const FVector2D Ax = DirOf(Yaw);
				const float Reach = Rv.HalfLateral + 2500.f;
				bool bShort = R.FRand() < 0.5f;
				for (float U = -Reach; U < Reach; bShort = !bShort)
				{
					const FCliffPiece* P = bShort ? Short : Long;
					const float Len = (float)(P->End.GetLocation().X - P->Start.GetLocation().X);
					const float Lat = U + Len * 0.5f;
					U += Len - 10.f;
					// Toe 5 m inside the lip line under the road, wandering a little further in away from it.
					const float Off = FMath::Abs(Lat) - Rv.RoadHalfWidth - 800.f - Len * 0.5f;
					const float In = 500.f + FMath::Clamp(Off / 3000.f, 0.f, 1.f) * 260.f * (1.f + FMath::PerlinNoise1D(Lat / 5200.f + End * 3.7f));
					const FVector2D C = Rv.Center + Rv.Fwd * (End * (Rv.HalfLength - In)) + Ax * Lat;
					float Behind = TNumericLimits<float>::Max();
					for (const float Lx : { -0.45f, 0.f, 0.45f })
					{
						// The scarp in the ground is one or two terrain cells wide: the plain is what lies behind it.
						float Plain = -TNumericLimits<float>::Max();
						for (const float Back : { 1500.f, 2200.f, 3000.f, 3800.f })
						{
							Plain = FMath::Max(Plain, Q->GroundHeight(C + Ax * (Lx * Len) + Rv.Fwd * (End * Back)));
						}
						Behind = FMath::Min(Behind, Plain);
					}
					// Top of the piece: just under the deck near the road, a little over the plain elsewhere, so that the wall hides the scarp.
					const float Top = Off < 0.f ? FMath::Min(Behind + 60.f, Rv.RoadZ - 130.f) : FMath::Min(Behind + 120.f, Rv.RoadZ + 500.f);
					if (Top - 50.f < Rv.FloorZ + 700.f)
					{
						continue;   // the ravine has run out
					}
					// Stretched a little where the ravine is deeper than the piece is high: its foot stays in the ground.
					float Toe = TNumericLimits<float>::Max();
					for (const float Lx : { -0.45f, 0.f, 0.45f })
					{
						for (const float Ly : { -200.f, 100.f, 300.f })
						{
							Toe = FMath::Min(Toe, Q->GroundHeight(C + Ax * (Lx * Len) - Rv.Fwd * (End * Ly)));
						}
					}
					const float Tall = FMath::Clamp((Top - Toe + 30.f) / 3050.f, 1.f, 1.3f);
					const float Z = Top - 3050.f * Tall;
					const FTransform X(FRotator(0.f, Yaw, 0.f), To3(C, Z) - FRotator(0.f, Yaw, 0.f).RotateVector((P->Start.GetLocation() + P->End.GetLocation()) * 0.5), FVector(1.f, 1.f, Tall));
					Emit(NextLook(P), GCliffs, X, EApexWorldLayer::Near, false, true, 90000.f, true, R.FRand());
					++NWall;
				}
				// A second, lower course behind the first: its flat top covers the scarp in the ground between the wall and the plain.
				if (const FCliffPiece* Low = Straight[P15][0])
				{
					const float Len = (float)(Low->End.GetLocation().X - Low->Start.GetLocation().X);
					for (float Lat = -Reach + R.FRandRange(0.f, 900.f); Lat < Reach; Lat += Len - 10.f)
					{
						const FVector2D C = Rv.Center + Rv.Fwd * (End * (Rv.HalfLength + 700.f)) + Ax * Lat;
						float Plain = TNumericLimits<float>::Max();
						for (const float Lx : { -0.45f, 0.f, 0.45f })
						{
							Plain = FMath::Min(Plain, Q->GroundHeight(C + Ax * (Lx * Len) + Rv.Fwd * (End * 2300.f)));
						}
						const float Top = FMath::Min(Plain + 25.f, Rv.RoadZ - 130.f + (FMath::Abs(Lat) > Rv.RoadHalfWidth + 800.f + Len * 0.5f ? 500.f : 0.f));
						if (Top < Rv.FloorZ + 1500.f)
						{
							continue;
						}
						float Toe = TNumericLimits<float>::Max();
						for (const float Lx : { -0.45f, 0.f, 0.45f })
						{
							for (const float Ly : { -900.f, -400.f, 100.f, 300.f })
							{
								Toe = FMath::Min(Toe, Q->GroundHeight(C + Ax * (Lx * Len) - Rv.Fwd * (End * Ly)));
							}
						}
						const float Tall = FMath::Clamp((Top - Toe + 30.f) / 1530.f, 1.f, 1.9f);
						Emit(NextLook(Low), GCliffs, FTransform(FRotator(0.f, Yaw, 0.f), To3(C, Top - 1530.f * Tall), FVector(1.f, 1.f, Tall)), EApexWorldLayer::Near, false, true, 90000.f, true, R.FRand());
						++NWall;
					}
				}
				// Rockfall and scree at the foot.
				static const TCHAR* Falls[7] = { TEXT("SM_Canyon_Rockfall_01"), TEXT("SM_Canyon_Rockfall_02"), TEXT("SM_Canyon_Rockfall_03"), TEXT("SM_Canyon_Scree_01"),
					TEXT("SM_Canyon_Scree_03"), TEXT("SM_Canyon_Boulder_XL_01"), TEXT("SM_Canyon_Boulder_L_02") };
				for (int32 K = 0; K < 13; ++K)
				{
					UStaticMesh* M = Mesh(Falls[R.RandRange(0, 6)]);
					if (!M)
					{
						continue;
					}
					const FVector2D C = Rv.Center + Rv.Fwd * (End * (Rv.HalfLength - R.FRandRange(900.f, 1700.f))) + Rt * R.FRandRange(-Rv.HalfLateral, Rv.HalfLateral);
					const FBox MB = M->GetBoundingBox();
					const float S = R.FRandRange(0.9f, 1.5f);
					const float Yr = Yaw + R.FRandRange(-25.f, 25.f);
					Emit(M, GBoulders, FTransform(FRotator(0.f, Yr, 0.f), To3(C, FootGround(MB, C, Yr, S) - 25.f), FVector(S)), EApexWorldLayer::Near, false, true, 50000.f, false);
				}
			}
		}
		UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: %d ravines clad with %d wall pieces."), Ravines.Num(), NWall);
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
			// The barrel-roll set piece has its own arch (ApexSetPiecesCanyon ArchRoll): keep this one half a lap away.
			const float DRoll = PointD(28.5f);
			if (DRoll > 0.f && FMath::Abs(D - DRoll) < 60000.f)
			{
				continue;
			}
			// Straight, level road under the span, and a straight approach so it reads from far away.
			float MaxK = 0.f;
			for (float Dd = D - 9000.f; Dd <= D + 4000.f; Dd += 1000.f)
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
			const float Score = -FMath::Abs(D - PointD(45.9f));   // the climb to the rim, sun full on its west face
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
		const float Low = FootGround(B, P, Yaw, S) - 30.f;
		if (BaseZ - Low > H.H * S * 0.3f)
		{
			return false;   // half over a ravine lip
		}
		BaseZ = FMath::Min(BaseZ, Low);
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

	/** S = scale per axis. Variant shifts the rock's tone. bSatellite: a smaller mass grown into one that already stands. */
	bool PlaceMesa(UStaticMesh* M, const FVector2D& P, float Yaw, const FVector& S, bool bForceSite, FApexCanyonShadeTest ShadesStart, float Variant, bool bSatellite = false)
	{
		const FBox B = M->GetBoundingBox();
		const FVector2D Ax = DirOf(Yaw);
		const FVector2D C = P + Ax * (float)(B.GetCenter().X * S.X) + FVector2D(-Ax.Y, Ax.X) * (float)(B.GetCenter().Y * S.Y);
		const float Hx = (float)(B.GetExtent().X * S.X);
		const float Hy = (float)(B.GetExtent().Y * S.Y);
		if (!BigFootprintClear(C, Ax, Hx, Hy, 2500.f) || (!bSatellite && InSolid(C, FMath::Min(Hx, Hy))))
		{
			return false;
		}
		if (Ctx.Anchors && Ctx.Anchors->LandmarkHeight > 0.f && FVector2D::Distance(C, To2(Ctx.Anchors->LandmarkLocation)) < FMath::Max(Hx, Hy) + 20000.f)
		{
			return false;   // the solar farm
		}
		float GMin = 0.f;
		float GMax = 0.f;
		GroundRange(C, Ax, Hx, Hy, GMin, GMax);
		const float H = (float)(B.Max.Z * S.Z);
		if (GMax - GMin > H * (bForceSite ? 0.55f : 0.35f) || ShadesStart(C, FMath::Max(Hx, Hy), GMin + H))
		{
			return false;
		}
		for (int32 K = 0; K <= 4; ++K)
		{
			if (Q->InFlightEnvelope(To3(C + Ax * (Hx * (K / 2.f - 1.f)), GMin + H * 0.4f), Hy))
			{
				return false;
			}
		}
		// On the lowest ground under it (4 m steps keep the ledges on the strata): higher ground buries its talus, no gap.
		const FTransform X(FRotator(0.f, Yaw, 0.f), To3(P, SnapDown4m(GMin - 40.f) - (bSatellite ? 400.f : 0.f)), S);
		Emit(M, GMesas, X, EApexWorldLayer::Mid, Q->RoadClearance(C, Hx + Hy + 4000.f) < FMath::Max(Hx, Hy) + 3000.f, true, 0.f, true, Variant);
		Solids.Add(ObbOf(B, X));
		const float R = FMath::Min(Hx, Hy) * 0.7f;
		for (float U = -Hx * 0.7f; U <= Hx * 0.7f; U += R)
		{
			Q->TryOccupy(C + Ax * U, R * 0.5f);
		}
		return true;
	}

	void BuildMesas(FApexCanyonShadeTest ShadesStart)
	{
		static const TCHAR* Names[7] = { TEXT("SM_Canyon_Mesa_Anvil"), TEXT("SM_Canyon_Mesa_Sentinel"), TEXT("SM_Canyon_Mesa_Terrace"), TEXT("SM_Canyon_Mesa_Twins"),
			TEXT("SM_Canyon_Mesa_Fin"), TEXT("SM_Canyon_Mesa_Broken"), TEXT("SM_Canyon_Mesa_Prow") };
		enum { Anvil = 0, Sentinel, Terrace, Twins, Fin, Broken, Prow };
		UStaticMesh* ByName[7];
		TArray<UStaticMesh*> Mesas;
		for (int32 K = 0; K < 7; ++K)
		{
			ByName[K] = Mesh(Names[K]);
			if (ByName[K])
			{
				Mesas.Add(ByName[K]);
			}
		}
		if (Mesas.Num() == 0)
		{
			return;
		}
		// Hero sites (metres, track space): each closes a straight's vanishing point or stands over the solar basin.
		// Scales differ per axis, so no two sites show one silhouette twice; heights stay near the strata's steps.
		struct FSite { int32 M; float X; float Y; float Yaw; float SX; float SY; float SZ; };
		static const FSite Sites[] = {
			{ Prow, 1010.f, -40.f, 180.f, 1.f, 1.f, 1.f },       // down the start straight, its prow toward the cars, sun full on it
			{ Twins, 600.f, 1440.f, 20.f, 1.15f, 0.8f, 0.86f },       // over the landing of mesa jump one
			{ Anvil, 1560.f, 1190.f, 200.f, 1.f, 1.f, 1.f },     // end of the quarry straight
			{ Sentinel, 1010.f, 1420.f, 60.f, 1.5f, 1.25f, 0.62f },   // inside the quarry loop
			{ Fin, 1520.f, 1560.f, 110.f, 1.f, 1.15f, 0.9f },
			{ Prow, -1290.f, 1660.f, 10.f, 1.3f, 1.1f, 0.84f },      // end of the west straight, against the sunset
			{ Terrace, -560.f, 1920.f, 175.f, 1.f, 1.f, 1.f },   // north of mesa jump two
			{ Broken, 260.f, 1960.f, 5.f, 1.f, 1.f, 1.f },
			{ Broken, -1330.f, 820.f, 80.f, 1.2f, 0.9f, 0.75f },     // across the open west side of the rim climb
			{ Twins, -1230.f, 1250.f, 100.f, 0.9f, 1.3f, 1.12f },
			{ Sentinel, -1190.f, 520.f, 30.f, 2.1f, 1.5f, 0.5f },
			{ Terrace, -940.f, -330.f, 95.f, 1.25f, 0.85f, 0.8f },    // ahead on the climb
			{ Sentinel, -660.f, 640.f, 0.f, 1.f, 1.f, 1.f },     // inside the rim
			{ Twins, 860.f, 760.f, 70.f, 0.85f, 1.05f, 0.7f },        // behind mesa jump one
			{ Fin, 330.f, 640.f, 95.f, 1.3f, 1.f, 1.12f },
			{ Anvil, 250.f, -520.f, 30.f, 1.2f, 0.95f, 0.72f },       // over the town
			{ Sentinel, 700.f, -330.f, 0.f, 1.7f, 1.35f, 0.66f } };
		FRandomStream R = Ctx.MakeRng(0x3E5Au);
		int32 Mid = 0;
		int32 NSat = 0;
		for (const FSite& St : Sites)
		{
			if (!ByName[St.M])
			{
				continue;
			}
			// The site first, then a few nudges around it.
			bool bPlaced = false;
			for (int32 Try = 0; Try < 13 && !bPlaced; ++Try)
			{
				const float A = Try * 1.047f;
				const float Off = Try == 0 ? 0.f : (Try <= 6 ? 5000.f : 10000.f);
				bPlaced = PlaceMesa(ByName[St.M], FVector2D(St.X * 100.f, St.Y * 100.f) + FVector2D(FMath::Cos(A), FMath::Sin(A)) * Off, St.Yaw, FVector(St.SX, St.SY, St.SZ), true, ShadesStart, R.FRand());
			}
			Mid += bPlaced ? 1 : 0;
			if (bPlaced && R.FRand() < 0.62f)
			{
				// A lower mass of another shape grown into its flank: outcrops come in families, not on plinths.
				const FObb O = Solids.Last();
				UStaticMesh* Sat = ByName[(St.M + 2 + R.RandRange(0, 3)) % 7];
				if (Sat)
				{
					const float A = R.FRandRange(0.f, 2.f * UE_PI);
					const FVector2D Dir = O.AX * FMath::Cos(A) * O.Half.X + FVector2D(-O.AX.Y, O.AX.X) * FMath::Sin(A) * O.Half.Y;
					const float K = R.FRandRange(0.4f, 0.62f);
					NSat += PlaceMesa(Sat, O.C + Dir * 0.92f, R.FRandRange(0.f, 360.f), FVector(K * R.FRandRange(0.9f, 1.5f), K * R.FRandRange(0.8f, 1.2f), K * R.FRandRange(0.6f, 0.95f)), true, ShadesStart, R.FRand(), true) ? 1 : 0;
				}
			}
			if (!bPlaced)
			{
				UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: no room for %s at (%.0f, %.0f) m."), Names[St.M], St.X, St.Y);
			}
		}
		const int32 Heroes = Mid;
		for (int32 A = 0; A < 400 && Mid < Heroes + 5; ++A)
		{
			FVector2D P;
			UStaticMesh* M = Mesas[R.RandRange(0, Mesas.Num() - 1)];
			if (RoadBandPoint(R, 26000.f, 55000.f, 1.f, P) && PlaceMesa(M, P, R.FRandRange(0.f, 360.f), FVector(R.FRandRange(0.8f, 1.5f), R.FRandRange(0.8f, 1.3f), R.FRandRange(0.55f, 1.1f)), false, ShadesStart, R.FRand()))
			{
				++Mid;
			}
		}
		// Far band: on the ground ring outside the terrain, scaled up, LOD2 forced, no shadows.
		const FBox2D TB = Q->GetTerrainBounds();
		const FVector2D C = TB.GetCenter();
		const FVector2D Half = TB.GetExtent();
		int32 Far = 0;
		for (int32 K = 0; K < 44; ++K)
		{
			UStaticMesh* M = Mesas[R.RandRange(0, Mesas.Num() - 1)];
			const float Ang = 2.f * UE_PI * (K + R.FRandRange(-0.4f, 0.4f)) / 44.f;
			const bool bNear = (K & 1) == 0;
			const FVector2D Dir(FMath::Cos(Ang), FMath::Sin(Ang));
			const float Edge = (float)FMath::Min(Half.X / FMath::Max(FMath::Abs(Dir.X), 1e-3), Half.Y / FMath::Max(FMath::Abs(Dir.Y), 1e-3));
			const float S = bNear ? R.FRandRange(1.3f, 2.f) : R.FRandRange(2.4f, 4.2f);
			const FVector2D P = C + Dir * (Edge + (bNear ? R.FRandRange(15000.f, 60000.f) : R.FRandRange(110000.f, 260000.f)));
			const float Rad = (float)M->GetBoundingBox().GetExtent().Size2D() * S;
			float GMin = 0.f;
			float GMax = 0.f;
			GroundRange(P, FVector2D(1.f, 0.f), Rad * 0.7f, Rad * 0.7f, GMin, GMax);
			if (ShadesStart(P, Rad, GMin + (float)M->GetBoundingBox().Max.Z * S))
			{
				continue;
			}
			Emit(M, GMesas, FTransform(FRotator(0.f, R.FRandRange(0.f, 360.f), 0.f), To3(P, GMin - 200.f), FVector(S * R.FRandRange(0.85f, 1.6f), S * R.FRandRange(0.8f, 1.25f), S * R.FRandRange(0.42f, 0.95f))), EApexWorldLayer::Far, false, false, 0.f, false, R.FRand(),
				nullptr, 3);
			++Far;
		}
		Res.Mesas = Mid + Far;
		Res.bMesas = Mid >= 3;
		UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: mesas: %d of %d hero sites with %d flank masses, %d random, %d far."), Heroes, (int32)UE_ARRAY_COUNT(Sites), NSat, Mid - Heroes, Far);
	}

	// ------------------------------------------------------------------------------------------------ solar farm
	/** Heliostats around the power tower (the city's landmark stage placed it), PV rows in the basin, a switch yard and a
	 *  power line that leaves the plant across the road. */
	void BuildSolarFarm()
	{
		const FApexWorldAnchors* An = Ctx.Anchors;
		UStaticMesh* Helio = Mesh(TEXT("SM_Canyon_Heliostat"));
		UStaticMesh* Row = Mesh(TEXT("SM_Canyon_PVRow_20m"));
		if (!An || An->LandmarkHeight <= 0.f || !Helio)
		{
			return;
		}
		const FVector2D Tower = To2(An->LandmarkLocation);
		FRandomStream R = Ctx.MakeRng(0x501A2u);
		int32 NHelio = 0;
		auto Flatish = [this](const FVector2D& P, float Reach, float MaxStep)
		{
			const float G = Q->GroundHeight(P);
			return FMath::Abs(Q->GroundHeight(P + FVector2D(Reach, 0.f)) - G) < MaxStep && FMath::Abs(Q->GroundHeight(P + FVector2D(0.f, Reach)) - G) < MaxStep;
		};
		// Staggered rings 90-330 m out; every mirror (local -Y) turns to the tower. Aisles every 60 deg.
		const int32 Target = FMath::RoundToInt(620.f * FMath::Clamp(Ctx.Density, 0.3f, 1.5f));
		int32 Ring = 0;
		for (float Rr = 9000.f; Rr <= 33000.f && NHelio < Target; Rr += Rr < 18000.f ? 1500.f : 1900.f, ++Ring)
		{
			const int32 N = FMath::FloorToInt(2.f * UE_PI * Rr / 1450.f);
			for (int32 K = 0; K < N && NHelio < Target; ++K)
			{
				const float A = 2.f * UE_PI * (K + 0.5f * (Ring & 1)) / N;
				const float Aisle = FMath::Abs(FMath::Fmod(A + 0.52f, UE_PI / 3.f) - UE_PI / 6.f) * Rr;
				if (Aisle < 700.f)
				{
					continue;
				}
				const FVector2D P = Tower + FVector2D(FMath::Cos(A), FMath::Sin(A)) * Rr;
				if (Q->RoadClearance(P, 4000.f) < 1500.f || Q->IsOccupied(P) || InSolid(P, 600.f) || !Flatish(P, 500.f, 160.f) || Q->InFlightEnvelope(To3(P, Q->GroundHeight(P) + 400.f), 500.f))
				{
					continue;
				}
				const FVector2D ToTower = (Tower - P).GetSafeNormal();
				Emit(Helio, GSolar, FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(-ToTower) + R.FRandRange(-4.f, 4.f), 0.f), To3(P, Q->GroundHeight(P) - 15.f)),
					EApexWorldLayer::Mid, false, Rr < 24000.f, 140000.f, false, R.FRand());
				++NHelio;
			}
		}
		// PV rows (20 m tables, 7 m pitch) in rectangular blocks: they follow the ground along the row.
		int32 NRows = 0;
		if (Row)
		{
			const float SunYaw = Ctx.Layout ? Ctx.Layout->Theme.SunAzimuthDeg : 0.f;   // light travels this way
			const float RowYaw = ApexWorldMath::YawForLocalY(DirOf(SunYaw));            // local -Y looks into the sun
			const FVector2D Ax = DirOf(RowYaw);
			const FVector2D Ay(-Ax.Y, Ax.X);
			const int32 WantBlocks = FMath::RoundToInt(22.f * FMath::Clamp(Ctx.Density, 0.3f, 1.5f));
			int32 Blocks = 0;
			for (int32 A = 0; A < 700 && Blocks < WantBlocks; ++A)
			{
				FVector2D C;
				if (!RoadBandPoint(R, 4500.f, 42000.f, 1.2f, C) || FVector2D::Distance(C, Tower) < 36000.f || InStripXY(C))
				{
					continue;
				}
				const int32 Cols = R.RandRange(2, 4);
				const int32 Rows = R.RandRange(4, 7);
				const float Hx = Cols * 1050.f;
				const float Hy = Rows * 380.f;
				if (!BigFootprintClear(C, Ax, Hx, Hy, 1200.f) || InSolid(C, FMath::Max(Hx, Hy)))
				{
					continue;
				}
				float GMin = 0.f;
				float GMax = 0.f;
				GroundRange(C, Ax, Hx, Hy, GMin, GMax);
				if (GMax - GMin > 450.f || Q->IsOccupied(C) || Q->InFlightEnvelope(To3(C, GMax + 300.f), FMath::Max(Hx, Hy)))
				{
					continue;
				}
				for (int32 I = 0; I < Cols; ++I)
				{
					for (int32 J = 0; J < Rows; ++J)
					{
						const FVector2D P = C + Ax * ((I - (Cols - 1) * 0.5f) * 2060.f) + Ay * ((J - (Rows - 1) * 0.5f) * 720.f);
						const float G0 = Q->GroundHeight(P - Ax * 900.f);
						const float G1 = Q->GroundHeight(P + Ax * 900.f);
						const float Slope = (G1 - G0) / 1800.f;
						const float Pitch = FMath::RadiansToDegrees(FMath::Atan(Slope));
						// Every post reaches the ground: the table sits on the lowest point under the whole of it, back posts included.
						const FBox RowBox = Row->GetBoundingBox();
						float Base = Q->GroundHeight(P);
						for (int32 K = -4; K <= 4; ++K)
						{
							for (int32 E = -1; E <= 1; ++E)
							{
								const float U = (float)RowBox.GetExtent().X * K / 4.f;
								Base = FMath::Min(Base, Q->GroundHeight(P + Ax * U + Ay * ((float)RowBox.GetExtent().Y * 0.75f * E)) - Slope * U);
							}
						}
						if (Q->GroundHeight(P) - Base > 45.f)
						{
							continue;   // too uneven: the panels' lower edge would drown
						}
						Emit(Row, GSolar, FTransform(FRotator(Pitch, RowYaw, 0.f), To3(P, Base - (float)RowBox.Min.Z - 8.f)),
							EApexWorldLayer::Mid, false, true, 90000.f, false, R.FRand());
						++NRows;
					}
				}
				FObb O;
				O.C = C;
				O.AX = Ax;
				O.Half = FVector2D(Hx, Hy);
				Solids.Add(O);
				Q->TryOccupy(C, FMath::Min(Hx, Hy) * 0.7f);
				++Blocks;
			}
		}
		const int32 NPylons = BuildPowerLine(Tower);
		UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: solar farm: %d heliostats, %d PV rows, %d pylons, tower at (%.0f, %.0f) m."),
			NHelio, NRows, NPylons, Tower.X / 100.f, Tower.Y / 100.f);
	}

	/** The town's ground (start straight +-150 m either side). */
	bool InStripXY(const FVector2D& P) const
	{
		const FApexTrackSample& S = SampleAt(0, 0.f);
		const FVector2D V = P - To2(S.Location);
		return FMath::Abs((float)FVector2D::DotProduct(V, Flat(S.Right))) < 22000.f && FMath::Abs((float)FVector2D::DotProduct(V, Flat(S.Forward))) < 55000.f;
	}

	/** A straight 120 m pitch line from a switch yard beside the heliostats out over the rim; the heading with the most legal towers wins. */
	int32 BuildPowerLine(const FVector2D& Tower)
	{
		UStaticMesh* Pylon = Mesh(TEXT("SM_Canyon_Pylon"));
		UStaticMesh* Span = Mesh(TEXT("SM_Canyon_CableSpan_120m"));
		if (!Pylon || !Span)
		{
			return 0;
		}
		const float Pitch = 12000.f;
		const FBox2D TB = Q->GetTerrainBounds();
		const FBox PB = Pylon->GetBoundingBox();
		auto PylonOk = [this, &PB](const FVector2D& P, const FVector2D& Dir)
		{
			// The four legs stand on one level: no ravine lips or terrace edges.
			float GMin = 0.f;
			float GMax = 0.f;
			GroundRange(P, Dir, (float)PB.GetExtent().X * 0.5f, (float)PB.GetExtent().Y * 0.5f, GMin, GMax);
			if (GMax - GMin > 120.f)
			{
				return false;
			}
			if (Q->RoadClearance(P, 3000.f) < 1200.f || Q->IsOccupied(P) || InSolid(P, 900.f))
			{
				return false;
			}
			const float G = Q->GroundHeight(P);
			return !Q->InFlightEnvelope(To3(P, G + 2500.f), 2600.f);
		};
		auto SpanOk = [this](const FVector2D& A, const FVector2D& B)
		{
			const float Ga = Q->GroundHeight(A);
			const float Gb = Q->GroundHeight(B);
			for (int32 K = 1; K < 24; ++K)
			{
				const float U = K / 24.f;
				const FVector2D P = FMath::Lerp(A, B, U);
				const float Zc = FMath::Lerp(Ga, Gb, U) + 2660.f - 4.f * U * (1.f - U) * 420.f;   // lowest conductor
				if (Zc < Q->GroundHeight(P) + 900.f || Q->InFlightEnvelope(To3(P, Zc), 900.f))
				{
					return false;
				}
			}
			return true;
		};
		float BestScore = 0.f;
		TArray<FVector2D> Best;
		for (int32 H = 0; H < 48; ++H)
		{
			const FVector2D Dir = DirOf(H * 7.5f);
			for (int32 Sh = 0; Sh < 6; ++Sh)
			{
				TArray<FVector2D> Line;
				FVector2D P = Tower + Dir * (36000.f + Sh * 2000.f);
				while (Line.Num() < 16 && TB.IsInside(P) && PylonOk(P, Dir) && (Line.Num() == 0 || SpanOk(Line.Last(), P)))
				{
					Line.Add(P);
					P += Dir * Pitch;
				}
				if (Line.Num() > BestScore)
				{
					BestScore = Line.Num();
					Best = Line;
				}
			}
		}
		if (Best.Num() < 3)
		{
			return 0;
		}
		const FVector2D Dir = (Best[1] - Best[0]).GetSafeNormal();
		const float Yaw = YawOf(Dir);
		for (int32 K = 0; K < Best.Num(); ++K)
		{
			const float G = FootGround(PB, Best[K], Yaw, 1.f, 0.6f) - 30.f;
			Emit(Pylon, GSolar, FTransform(FRotator(0.f, Yaw, 0.f), To3(Best[K], G)), EApexWorldLayer::Mid, Q->RoadClearance(Best[K], 3000.f) < 2500.f, true, 0.f, false);
			Q->TryOccupy(Best[K], 700.f);
			if (K + 1 < Best.Num())
			{
				const float G1 = FootGround(PB, Best[K + 1], Yaw, 1.f, 0.6f) - 30.f;
				const float Len = FMath::Sqrt(Pitch * Pitch + FMath::Square(G1 - G));
				// Shear is not available: pitching about the pylon foot moves the wires by z * sin, corrected by the offset.
				const float Pt = FMath::Atan2(G1 - G, Pitch);
				const float WireZ = 3600.f;
				const FVector Foot = To3(Best[K], G) + To3(Dir, 0.f) * (WireZ * FMath::Sin(Pt)) + FVector(0.f, 0.f, WireZ * (1.f - FMath::Cos(Pt)));
				Emit(Span, GSolar, FTransform(FRotator(FMath::RadiansToDegrees(Pt), Yaw, 0.f), Foot, FVector(Len / Pitch, 1.f, 1.f)), EApexWorldLayer::Mid, false, false, 0.f, false,
					0.f, Reg->GetSlotMaterial(FName(TEXT("M_Canyon_Span")), NAME_None));
			}
		}
		if (UStaticMesh* Yard = Mesh(TEXT("SM_Canyon_SwitchYard")))
		{
			const FBox B = Yard->GetBoundingBox();
			for (int32 T = 0; T < 6; ++T)
			{
				const FVector2D P = Best[0] - Dir * (4500.f + 600.f * T);
				float GMin = 0.f;
				float GMax = 0.f;
				GroundRange(P, Dir, (float)B.GetExtent().X, (float)B.GetExtent().Y, GMin, GMax);
				if (GMax - GMin < 180.f && BigFootprintClear(P, Dir, (float)B.GetExtent().X, (float)B.GetExtent().Y, 1500.f) && !Q->IsOccupied(P) && !InSolid(P, 2000.f))
				{
					const FTransform X(FRotator(0.f, Yaw, 0.f), To3(P, GMin + 30.f));
					Emit(Yard, GSolar, X, EApexWorldLayer::Mid, false, true, 0.f, false);
					Solids.Add(ObbOf(B, X));
					break;
				}
			}
		}
		return Best.Num();
	}

	// ------------------------------------------------------------------------------------------------ roadside kit
	/** Rockfall fences at the foot of the tall walls, sand fences on open desert, a few warning signs. All behind the road walls. */
	void BuildRoadside()
	{
		FRandomStream R = Ctx.MakeRng(0x20AD5u);
		int32 NFence = 0;
		int32 NSand = 0;
		int32 NSigns = 0;
		if (UStaticMesh* Sand = Mesh(TEXT("SM_Canyon_SandFence_6m")))
		{
			for (int32 A = 0; A < 400 && NSand < 90; ++A)
			{
				FVector2D P;
				if (!RoadBandPoint(R, 700.f, 3500.f, 1.f, P) || InStripXY(P))
				{
					continue;
				}
				const float Yaw = R.FRandRange(0.f, 360.f);
				const int32 N = R.RandRange(3, 6);
				for (int32 K = 0; K < N; ++K)
				{
					const FVector2D C = P + DirOf(Yaw) * (K * 600.f);
					if (Q->RoadClearance(C, 3000.f) < 500.f || Q->IsOccupied(C) || InSolid(C, 250.f))
					{
						continue;
					}
					Emit(Sand, GRoadside, FTransform(FRotator(0.f, Yaw, 0.f), To3(C, FMath::Min(Q->GroundHeight(C - DirOf(Yaw) * 280.f), Q->GroundHeight(C + DirOf(Yaw) * 280.f)) - 12.f)),
						EApexWorldLayer::Street, false, false, 16000.f, false);
					++NSand;
				}
			}
		}
		if (UStaticMesh* Fence = Mesh(TEXT("SM_Canyon_CatchFence_10m")))
		{
			// The net leans uphill (+Y = away from the road); cliff local +Y is toward the road, so it is yawed 180 from the cliff.
			for (const FToe& T : Toes)
			{
				if (T.HalfLen < 1800.f || R.FRand() > 0.28f)
				{
					continue;
				}
				for (int32 K = -1; K <= 1; ++K)
				{
					const FVector P = T.X.TransformPosition(FVector(K * 1000.f, 620.f, 0.f));
					const FVector2D P2 = To2(P);
					const float Yaw = (float)T.X.Rotator().Yaw + 180.f;
					if (Q->RoadClearance(P2, 3000.f) < 180.f || Q->IsOccupied(P2))
					{
						continue;
					}
					Emit(Fence, GRoadside, FTransform(FRotator(0.f, Yaw, 0.f), To3(P2, FootGround(Fence->GetBoundingBox(), P2, Yaw, 1.f, 0.9f) - 10.f)), EApexWorldLayer::Street, false, true, 22000.f, false);
					++NFence;
				}
			}
		}
		// Pictogram signs just behind the road wall, 90 m before what they warn about.
		const TPair<const TCHAR*, float> Signs[] = { { TEXT("SM_Canyon_SignWarn_Curve"), 3.0f }, { TEXT("SM_Canyon_SignWarn_Rockfall"), 11.6f }, { TEXT("SM_Canyon_SignWarn_Rockfall"), 17.5f },
			{ TEXT("SM_Canyon_SignWarn_Cattle"), 27.6f }, { TEXT("SM_Canyon_SignWarn_Rockfall"), 32.9f }, { TEXT("SM_Canyon_SignWarn_Curve"), 40.8f }, { TEXT("SM_Canyon_SignWarn_Wind"), 47.4f },
			{ TEXT("SM_Canyon_MileMarker_12"), 8.0f }, { TEXT("SM_Canyon_MileMarker_37"), 36.9f } };
		for (const TPair<const TCHAR*, float>& Sg : Signs)
		{
			UStaticMesh* M = Mesh(Sg.Key);
			const float D = PointD(Sg.Value);
			if (!M || D < 0.f)
			{
				continue;
			}
			const FApexTrackSample& S = SampleAt(0, D);
			for (const float Sd : { 1.f, -1.f })
			{
				const FVector2D P = To2(S.Location) + Flat(S.Right) * (Sd * (S.HalfWidth + Wall + 160.f));
				if (Q->IsOccupied(P) || Q->RoadClearance(P, 2000.f) < 100.f)
				{
					continue;
				}
				// Faces look along local -X (delineator note): local +X follows the road. Scaled so they read over the wall at speed.
				Emit(M, GRoadside, FTransform(FRotator(0.f, YawOf(Flat(S.Forward)), 0.f), To3(P, FMath::Min(Q->GroundHeight(P), (float)S.Location.Z) - 10.f), FVector(1.7f)),
					EApexWorldLayer::Street, false, true, 40000.f, false);
				++NSigns;
				break;
			}
		}
		UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: roadside: %d catch fences, %d sand fences, %d signs."), NFence, NSand, NSigns);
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
		const int32 Target = FMath::RoundToInt(560.f * FMath::Clamp(Ctx.Density, 0.3f, 2.f));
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
			// Room for the stretch and the tip below as well.
			const float Room = 1.25f * S;
			if (!Q->FootprintClear(P, DirOf(Yaw), (float)B.GetExtent().X * Room, (float)B.GetExtent().Y * Room, 60.f) || InSolid(P, (float)B.GetExtent().X * S * 0.5f)
				|| Q->InFlightEnvelope(To3(P, Q->GroundHeight(P) + (float)B.GetSize().Z * S * 0.7f), (float)B.GetExtent().Size2D() * Room))
			{
				return false;
			}
			const float G = FootGround(B, P, Yaw, S);
			// Lying as it fell: tipped, some of it in the ground, no two of the same proportions.
			const float Tip = R.FRandRange(0.f, 24.f);
			const float TipDir = R.FRandRange(0.f, 2.f * UE_PI);
			const float Buried = R.FRandRange(0.14f, 0.24f) + 0.55f * FMath::Sin(FMath::DegreesToRadians(Tip));
			const FVector RockScale(S * R.FRandRange(0.85f, 1.2f), S * R.FRandRange(0.8f, 1.1f), S * R.FRandRange(0.72f, 1.1f));
			const FTransform X(FRotator(Tip * FMath::Cos(TipDir), Yaw, Tip * FMath::Sin(TipDir)), To3(P, G - (float)B.GetSize().Z * (float)RockScale.Z * Buried), RockScale);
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
			const int32 Cls = Clear < 2000.f ? (U < 0.78f ? 1 : 2) : (U < 0.52f ? 1 : (U < 0.86f ? 2 : 3));   // the small stones come with BuildGrowth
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
				const float Gp = Q->GroundHeight(P);
				if (Clear < (float)B.GetExtent().Size2D() * S || (Sp.bCollideNear && Q->InFlightEnvelope(To3(P, Gp + 200.f), 300.f))
					|| FMath::Abs(Q->GroundHeight(P + FVector2D(250.f, 0.f)) - Gp) > 110.f || FMath::Abs(Q->GroundHeight(P + FVector2D(0.f, 250.f)) - Gp) > 110.f)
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
		Res.bFlora = Species >= 2 && Planted > 100;
	}

	// ------------------------------------------------------------------------------------------------ verge
	/** Growth on the desert floor, 0..1. The same sum of sines as CANYON_DENSITY_HLSL (apex_canyon_materials.py): change both. */
	float Growth(const FVector2D& P, float RoadNear) const
	{
		const float X = (float)P.X;
		const float Y = (float)P.Y;
		const float N = 0.6f * FMath::Sin(X * 0.00021f + 1.3f + 1.7f * FMath::Sin(Y * 0.00013f + 0.4f)) * FMath::Sin(Y * 0.00017f + 2.1f + 1.3f * FMath::Sin(X * 0.00016f))
			+ 0.4f * FMath::Sin(X * 0.00071f + 0.8f * FMath::Sin(Y * 0.00052f)) * FMath::Sin(Y * 0.00063f + 0.9f);
		const float W = WashFn ? WashFn(P) : 0.f;
		const float Bank = FMath::SmoothStep(0.10f, 0.36f, W) * (1.f - FMath::SmoothStep(0.50f, 0.66f, W));
		return FMath::Clamp(0.26f + 0.46f * RoadNear + 0.52f * N + 0.62f * Bank - 0.8f * FMath::SmoothStep(0.56f, 0.74f, W), 0.f, 1.f);
	}

	/** The town's lanes and forecourts, 0..1: the same lines as in CANYON_DENSITY_HLSL. */
	static float Trampled(const FVector2D& P)
	{
		constexpr float X0 = -12000.f;       // MI_W_Canyon_Terrain TownX0 / TownX1, AApexScenery::LayOutTown
		constexpr float X1 = 27500.f;
		const float X = (float)P.X;
		const float Y = (float)P.Y;
		const float Ay = FMath::Abs(Y);
		const float Outx = FMath::Max3(X0 - X, X - X1, 0.f);
		if (Outx > 42000.f || Ay > 26000.f)
		{
			return 0.f;
		}
		// Past the last house the lanes run on as two dirt tracks that drift away from the road.
		const float Drift = FMath::Clamp(Outx / 9000.f, 0.f, 1.f);
		const float W1 = 75.f * FMath::Sin(X * 0.0021f) + 35.f * FMath::Sin(X * 0.0053f + 1.f);
		const float W2 = 75.f * FMath::Sin(X * 0.0017f + 2.f) + 35.f * FMath::Sin(X * 0.0047f) + Outx * 0.30f + Drift * 900.f * FMath::Sin(X * 0.00031f + (Y > 0.f ? 0.f : 2.f));
		const float Cx = (FMath::Frac((X + (Y > 0.f ? 1200.f : 5600.f)) / 9300.f) - 0.5f) * 9300.f + 90.f * FMath::Sin(Y * 0.0019f);
		const float In = Outx <= 0.f ? 1.f : 0.f;
		const float Dl = FMath::Min3(In > 0.f ? FMath::Abs(Ay - 3950.f - W1) : 1.e5f, FMath::Abs(Ay - 8300.f - W2), In > 0.f && Ay > 1300.f && Ay < 8400.f ? FMath::Abs(Cx) : 1.e5f);
		const float Lane = (1.f - FMath::SmoothStep(150.f, 320.f, Dl)) * (1.f - FMath::SmoothStep(34000.f, 42000.f, Outx));
		const float Yard = FMath::SmoothStep(1250.f, 1450.f, Ay) * (1.f - FMath::SmoothStep(2200.f, 3000.f, Ay)) * 0.96f
			* FMath::SmoothStep(X0 - 9000.f, X0 - 7000.f, X) * (1.f - FMath::SmoothStep(X1, X1 + 2500.f, X));
		return FMath::Max(Lane, Yard);
	}

	/** The creosote meshes stand in for mesquite when they are grown to tree size. */
	TArray<UStaticMesh*> ShadeTrees() const
	{
		TArray<UStaticMesh*> Out;
		for (const TCHAR* N : { TEXT("SM_Canyon_Plant_Creosote_01"), TEXT("SM_Canyon_Plant_Creosote_02"), TEXT("SM_Canyon_Plant_Creosote_03") })
		{
			if (UStaticMesh* M = Mesh(N))
			{
				Out.Add(M);
			}
		}
		return Out;
	}

	void PlantTree(UStaticMesh* M, const FVector2D& P, float HeightCm, FRandomStream& R)
	{
		const float S = HeightCm / FMath::Max((float)M->GetBoundingBox().GetSize().Z, 1.f);
		Emit(M, GFlora, FTransform(FRotator(0.f, R.FRandRange(0.f, 360.f), 0.f), To3(P, Q->GroundHeight(P) - 8.f), FVector(S * R.FRandRange(0.95f, 1.25f), S * R.FRandRange(0.95f, 1.25f), S)),
			EApexWorldLayer::Near, false, true, 65000.f, false, R.FRand());
	}

	/** A civilian car of the traffic set, parked: body and four wheels, paint faded by the sun. Yaw = where its nose points. */
	bool ParkCar(const FVector2D& P, float Yaw, FRandomStream& R)
	{
		static const TCHAR* Names[] = { TEXT("SM_Traffic_Sedan"), TEXT("SM_Traffic_Hatchback"), TEXT("SM_Traffic_Van"), TEXT("SM_Traffic_Sedan"), TEXT("SM_Traffic_Hatchback") };
		static const FLinearColor Paints[] = { FLinearColor(0.55f, 0.52f, 0.46f), FLinearColor(0.30f, 0.075f, 0.05f), FLinearColor(0.10f, 0.17f, 0.22f), FLinearColor(0.36f, 0.29f, 0.19f), FLinearColor(0.62f, 0.62f, 0.60f), FLinearColor(0.13f, 0.17f, 0.12f) };
		const FName Name(Names[R.RandRange(0, UE_ARRAY_COUNT(Names) - 1)]);
		FApexTrafficVehicleInfo Info;
		if (!Reg->GetTrafficInfo(Name, Info) || !Info.Body)
		{
			return false;
		}
		const FApexAssetEntry* E = Reg->Find(Name);
		const FName Group = E ? E->Group : FName(TEXT("environment_props"));
		const FVector2D F = DirOf(Yaw);
		const float G0 = Q->GroundHeight(P - F * 140.f);
		const float G1 = Q->GroundHeight(P + F * 140.f);
		const FTransform X(FRotator(FMath::RadiansToDegrees(FMath::Atan2(G1 - G0, 280.f)), Yaw, 0.f), To3(P, (G0 + G1) * 0.5f - 2.f));
		const FLinearColor Paint = Paints[R.RandRange(0, UE_ARRAY_COUNT(Paints) - 1)];
		auto Put = [&](UStaticMesh* M, const FTransform& At, float Cull, bool bPaint)
		{
			FApexDrawKey K;
			K.Mesh = M;
			K.Group = Group;
			K.Layer = EApexWorldLayer::Street;
			K.bShadow = true;
			K.CullDistance = Cull;
			K.bLumen = false;
			FApexInstanceDesc I;
			I.Xform = At;
			if (bPaint)
			{
				I.CD[ApexWorldCD::TintR] = Paint.R;
				I.CD[ApexWorldCD::TintG] = Paint.G;
				I.CD[ApexWorldCD::TintB] = Paint.B;
			}
			Sink->Add(K, I);
		};
		Put(Info.Body, X, 45000.f, true);
		for (int32 I = 0; I < 4 && Info.Wheel; ++I)
		{
			const FVector Hub = Info.WheelHubs[I];
			Put(Info.Wheel, FTransform(FRotator(0.f, Hub.Y > 0.f ? 180.f : 0.f, 0.f), Hub) * X, 25000.f, false);
		}
		return true;
	}

	/** Two stretches where the road runs towards the low sun between tall cottonwoods. The trees stand behind the barrier and clear of
	 *  every jump; the crowns on the sun's side are close enough together that the light reaches the road only through their gaps. */
	void BuildGroves()
	{
		// Control points from / to; no canyon wall on either side there (WallSpans).
		static const float Stretch[][2] = { { 26.9f, 30.5f }, { 47.45f, 49.0f } };
		const FName GGrove(TEXT("environment_canyon_grove"));   // daylight bark and leaves (apex_cinematic_materials.py)
		TArray<UStaticMesh*> Trees;
		for (const TCHAR* N : { TEXT("SM_Street_TreeA"), TEXT("SM_Street_TreeB") })
		{
			if (UStaticMesh* M = Mesh(N))
			{
				Trees.Add(M);
			}
		}
		if (Trees.Num() == 0 || !Ctx.Layout || !Ctx.Anchors || !Reg->GetSlotMaterial(FName(TEXT("M_Street_Leaves")), GGrove))
		{
			return;
		}
		const float Az = FMath::DegreesToRadians(Ctx.Layout->Theme.SunAzimuthDeg);
		const FVector2D Light(FMath::Cos(Az), FMath::Sin(Az));   // the way it travels
		FRandomStream R = Ctx.MakeRng(0x6E0Eu);
		int32 NTrees = 0;
		for (const float (&Ends)[2] : Stretch)
		{
			const float D0 = PointD(Ends[0]);
			const float D1 = PointD(Ends[1]);
			for (float D = D0; D <= D1; D += 2500.f)
			{
				Ctx.Anchors->GroveSpots.Add(SampleAt(0, D).Location);
			}
			for (const float Side : { -1.f, 1.f })
			{
				const FApexTrackSample& Mid = SampleAt(0, (D0 + D1) * 0.5f);
				const bool bSunSide = FVector2D::DotProduct(Flat(Mid.Right) * Side, Light) < 0.f;
				for (int32 Row = 0; Row < (bSunSide ? 4 : 2); ++Row)
				{
					// Light on the crown of the road crosses the rows 5 to 11 m up: the crowns fill that band.
					const float Step = bSunSide ? 820.f + Row * 60.f : 1500.f;
					FVector Last = FVector::ZeroVector;
					for (float D = D0 + R.FRandRange(0.f, Step); D < D1; D += Step * R.FRandRange(0.7f, 1.4f))
					{
						UStaticMesh* M = Trees[R.RandRange(0, Trees.Num() - 1)];
						const FBox B = M->GetBoundingBox();
						const float S = R.FRandRange(1300.f, 1800.f) / FMath::Max((float)B.GetSize().Z, 1.f);
						const float Crown = (float)B.GetExtent().Size2D() * 0.7f * S;
						const FApexTrackSample& At = SampleAt(0, D);
						const float Clear = Crown * 0.55f + (bSunSide ? 120.f + Row * 760.f : 300.f + Row * 900.f) + R.FRandRange(0.f, 300.f);
						const FVector2D P = To2(At.Location) + Flat(At.Right) * (Side * (At.HalfWidth + Wall + Clear));
						const float G = Q->GroundHeight(P);
						if (Q->IsOccupied(P) || InSolid(P, 150.f) || Q->RoadClearance(P, 6000.f) < Crown * 0.5f || FMath::Abs(G - (float)At.Location.Z) > 900.f
							|| Q->InFlightEnvelope(To3(P, G + 700.f), Crown * 0.4f) || !Q->TryOccupy(P, 220.f))
						{
							continue;
						}
						const float Yaw = R.FRandRange(0.f, 360.f);
						Emit(M, GGrove, FTransform(FRotator(R.FRandRange(-2.5f, 2.5f), Yaw, R.FRandRange(-2.5f, 2.5f)), To3(P, G - 12.f), FVector(S * R.FRandRange(0.9f, 1.15f), S, S)),
							EApexWorldLayer::Near, false, true, 90000.f, false, R.FRand());
						++NTrees;
						const FVector Top = To3(P, G + (float)B.GetSize().Z * S * R.FRandRange(0.45f, 0.8f));
						if (bSunSide && Row <= 1 && !Last.IsZero() && FVector::Dist(Last, Top) < 3000.f)
						{
							for (int32 K = 0; K < 3; ++K)
							{
								Ctx.Anchors->GroveGaps.Add(FMath::Lerp(Last, Top, (K + R.FRandRange(0.2f, 0.8f)) / 3.f) + FVector(0.f, 0.f, R.FRandRange(-300.f, 350.f)));
							}
						}
						Last = Top;
					}
				}
			}
		}
		UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: groves: %d trees, %d gaps."), NTrees, Ctx.Anchors->GroveGaps.Num());
	}

	/** Along the washes: mesquite and big creosote on the banks out to 550 m from the road, and low ledges of bedded rock where the
	 *  ground steps down: the same wall pieces, sunk until only their top beds show. */
	void BuildWashes()
	{
		if (!WashFn)
		{
			return;
		}
		FRandomStream R = Ctx.MakeRng(0x3A54u);
		const TArray<UStaticMesh*> Trees = ShadeTrees();
		int32 NTrees = 0;
		const int32 Want = FMath::RoundToInt(620.f * FMath::Clamp(Ctx.Density, 0.3f, 1.5f));
		for (int32 A = 0; A < Want * 30 && NTrees < Want && Trees.Num() > 0; ++A)
		{
			FVector2D P;
			if (!RoadBandPoint(R, 1500.f, 55000.f, 1.15f, P))
			{
				continue;
			}
			const float W = WashFn(P);
			if (W < 0.24f || W > 0.60f || R.FRand() > 0.35f + 0.65f * FMath::Frac(FMath::Abs(FMath::PerlinNoise2D(P / 5200.0)) * 3.f) || Q->IsOccupied(P) || InSolid(P, 100.f) || Q->RoadClearance(P, 4000.f) < 1200.f)
			{
				continue;
			}
			PlantTree(Trees[R.RandRange(0, Trees.Num() - 1)], P, FMath::Lerp(150.f, 430.f, FMath::Square(R.FRand())), R);
			++NTrees;
		}
		// Ledges: where the ground falls at least 2 m over the piece's 18 m depth, with its back buried on the uphill side.
		int32 NLedges = 0;
		const FCliffPiece* Ledge = Straight[P15][0];
		for (int32 A = 0; A < 9000 && NLedges < 46 && Ledge; ++A)
		{
			FVector2D P;
			if (!RoadBandPoint(R, 3500.f, 45000.f, 1.2f, P))
			{
				continue;
			}
			const FVector2D Grad((Q->GroundHeight(P + FVector2D(1200.f, 0.f)) - Q->GroundHeight(P - FVector2D(1200.f, 0.f))) / 2400.f,
				(Q->GroundHeight(P + FVector2D(0.f, 1200.f)) - Q->GroundHeight(P - FVector2D(0.f, 1200.f))) / 2400.f);
			const float Slope = (float)Grad.Size();
			if (Slope < 0.13f || Slope > 0.45f)
			{
				continue;
			}
			const FVector2D Down = -Grad / Slope;
			const float Yaw = ApexWorldMath::YawForLocalY(Down);   // the face looks downhill
			const FVector2D Ax = DirOf(Yaw);
			float Back = TNumericLimits<float>::Max();
			float Front = TNumericLimits<float>::Max();
			for (int32 K = -2; K <= 2; ++K)
			{
				Back = FMath::Min(Back, Q->GroundHeight(P + Ax * (K * 720.f) - Down * 1750.f));
				Front = FMath::Min(Front, Q->GroundHeight(P + Ax * (K * 720.f) - Down * 300.f));
			}
			const float Show = Back - 25.f - Front;   // how much of the face stands clear
			if (Show < 110.f || Show > 700.f || !BigFootprintClear(P - Down * 800.f, Ax, 1600.f, 1100.f, 1500.f) || InSolid(P - Down * 800.f, 1200.f) || Q->IsOccupied(P) || Q->InFlightEnvelope(To3(P, Back + 300.f), 1800.f))
			{
				continue;
			}
			const FTransform X(FRotator(0.f, Yaw, 0.f), To3(P, Back - 25.f - (float)Ledge->Box.Max.Z + 60.f));
			Emit(NextLook(Ledge), GMesas, X, EApexWorldLayer::Mid, false, true, 0.f, true, R.FRand());
			FObb O = ObbOf(Ledge->Box, X);
			Solids.Add(O);
			++NLedges;
		}
		UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: washes: %d trees, %d ledges."), NTrees, NLedges);
	}

	/** Behind the houses of the back streets: low mud walls round a yard, an oven, what a yard collects. The generator placed the
	 *  houses (AApexScenery hands them over); everything here stays off the lanes. */
	void BuildYards(const TArray<FTransform>& Houses)
	{
		UStaticMesh* YardWall = Mesh(TEXT("SM_Canyon_Town_YardWall_6m"));
		UStaticMesh* Oven = Mesh(TEXT("SM_Canyon_Town_Oven"));
		static const TCHAR* Junk[] = { TEXT("SM_Canyon_Outpost_DrumGroup"), TEXT("SM_Canyon_Outpost_CrateStack"), TEXT("SM_Canyon_Outpost_Pallet"), TEXT("SM_Canyon_Outpost_Wreck_Pickup"),
			TEXT("SM_Canyon_Outpost_Crate"), TEXT("SM_Canyon_Outpost_Drum") };
		if (!YardWall)
		{
			return;
		}
		FRandomStream R = Ctx.MakeRng(0x7A2Du);
		int32 NWalls = 0;
		int32 NThings = 0;
		int32 NTrees = 0;
		int32 NCars = 0;
		const TArray<UStaticMesh*> Shade = ShadeTrees();
		TArray<FVector2D> Kept;     // yard things and trees a parked car must clear
		TArray<TPair<FVector2D, FVector2D>> Runs;     // wall pieces: middle, direction
		TArray<FVector2D> Cars;
		// The occupancy grid is 10 m a cell, too coarse beside a house: cars are fitted against what really stands there.
		auto CarFits = [&](const FVector2D& P, const FVector2D& F)
		{
			if (Q->RoadClearance(P, 3000.f) < 900.f || InSolid(P, 250.f) || FMath::Abs(Q->GroundHeight(P + F * 200.f) - Q->GroundHeight(P - F * 200.f)) > 60.f)
			{
				return false;
			}
			const FVector2D L(-F.Y, F.X);
			if (FMath::Abs(Q->GroundHeight(P + L * 90.f) - Q->GroundHeight(P - L * 90.f)) > 18.f)
			{
				return false;
			}
			for (int32 K = -1; K <= 1; ++K)
			{
				const FVector2D C = P + F * (K * 170.f);
				for (const FTransform& T : Houses)
				{
					const FVector Lp = T.InverseTransformPositionNoScale(FVector(C.X, C.Y, T.GetLocation().Z));
					if (FMath::Abs(Lp.X) < 740.f && FMath::Abs(Lp.Y) < 640.f)
					{
						return false;
					}
				}
				for (const TPair<FVector2D, FVector2D>& W : Runs)
				{
					const float U = FMath::Clamp((float)FVector2D::DotProduct(C - W.Key, W.Value), -300.f, 300.f);
					if (FVector2D::DistSquared(C, W.Key + W.Value * U) < FMath::Square(150.f))
					{
						return false;
					}
				}
				for (const FVector2D& T : Kept)
				{
					if (FVector2D::DistSquared(C, T) < FMath::Square(230.f))
					{
						return false;
					}
				}
			}
			for (const FVector2D& T : Cars)
			{
				if (FVector2D::DistSquared(P, T) < FMath::Square(700.f))
				{
					return false;
				}
			}
			return true;
		};
		for (int32 H = 0; H < Houses.Num(); ++H)
		{
			const FTransform& X = Houses[H];
			const FVector2D O = To2(X.GetLocation());
			const FVector2D Ax = Flat(X.GetRotation().GetAxisX());
			const FVector2D Ay(-Ax.Y, Ax.X);
			auto At = [&](float U, float V) { return O + Ax * U + Ay * V; };
			auto Free = [&](const FVector2D& P, float Reach)
			{
				return Q->RoadClearance(P, 3000.f) > 900.f && !Q->IsOccupied(P) && Trampled(P) < 0.25f && Trampled(P + Ax * Reach) < 0.4f && Trampled(P - Ax * Reach) < 0.4f
					&& FMath::Abs(Q->GroundHeight(P + Ax * 300.f) - Q->GroundHeight(P - Ax * 300.f)) < 60.f && FMath::Abs(Q->GroundHeight(P + Ay * 300.f) - Q->GroundHeight(P - Ay * 300.f)) < 60.f;
			};
			auto PutWall = [&](float U, float V, float Turn)
			{
				const FVector2D P = At(U, V);
				if (!Free(P, 100.f))
				{
					return;
				}
				const float Yaw = YawOf(Ax) + Turn + R.FRandRange(-2.5f, 2.5f);
				const FVector2D D = DirOf(Yaw);
				Emit(YardWall, GOutpost, FTransform(FRotator(0.f, Yaw, 0.f), To3(P, FMath::Min(Q->GroundHeight(P - D * 290.f), Q->GroundHeight(P + D * 290.f)) - 12.f), FVector(1.f, 1.f, R.FRandRange(0.8f, 1.15f))),
					EApexWorldLayer::Street, false, true, 40000.f, false, 0.f);
				Runs.Emplace(P, D);
				++NWalls;
			};
			// Local +Y is the front: the yard lies behind (-Y), house back at about -4.6 m, 8 m deep: side walls on the lot lines, a
			// back wall on the alley, a gap where one drives in.
			const float Side = R.FRand() < 0.5f ? 1.f : -1.f;
			const bool bBackStreet = FMath::Abs((float)O.Y) > 4000.f && FMath::Abs((float)O.Y) < 8000.f;
			const float Deep = bBackStreet ? 1240.f : 1090.f;
			PutWall(-770.f * Side, -790.f, 90.f);
			PutWall(-480.f * Side, -Deep, 0.f);
			if (R.FRand() < 0.72f)
			{
				PutWall(120.f * Side, -Deep, 0.f);
			}
			if (R.FRand() < 0.45f)
			{
				PutWall(-770.f * Side, -160.f, 90.f);
			}
			if (Oven && R.FRand() < 0.45f && Free(At(250.f * Side, -850.f), 100.f))
			{
				const FVector2D P = At(250.f * Side, -850.f);
				Kept.Add(P);
				Emit(Oven, GOutpost, FTransform(FRotator(0.f, R.FRandRange(0.f, 360.f), 0.f), To3(P, Q->GroundHeight(P) - 5.f)), EApexWorldLayer::Street, false, true, 30000.f, false, 0.f);
				++NThings;
			}
			for (int32 K = 0; K < 2; ++K)
			{
				const FVector2D P = At(R.FRandRange(-420.f, 420.f), R.FRandRange(-1000.f, -640.f));
				UStaticMesh* M = Mesh(Junk[R.RandRange(0, UE_ARRAY_COUNT(Junk) - 1)]);
				if (M && Free(P, 150.f) && Q->TryOccupy(P, 90.f))
				{
					const float Yaw = R.FRandRange(0.f, 360.f);
					Emit(M, GOutpost, FTransform(FRotator(0.f, Yaw, 0.f), To3(P, FootGround(M->GetBoundingBox(), P, Yaw, 1.f) - 5.f)), EApexWorldLayer::Street, false, true, 26000.f, false, 0.f);
					Kept.Add(P);
					++NThings;
				}
			}
			// A mesquite for shade, in the yard's corner or before the door.
			if (Shade.Num() > 0 && R.FRand() < 0.55f)
			{
				const FVector2D P = R.FRand() < 0.7f ? At(-540.f * Side, -960.f) : At(700.f * Side, 420.f);
				if (Q->RoadClearance(P, 3000.f) > 900.f && Trampled(P) < 0.3f)
				{
					PlantTree(Shade[R.RandRange(0, Shade.Num() - 1)], P, R.FRandRange(380.f, 620.f), R);
					Kept.Add(P);
					++NTrees;
				}
			}
		}
		// A car beside every third house, nose to the lane or away from it.
		for (const FTransform& X : Houses)
		{
			const FVector2D Ax = Flat(X.GetRotation().GetAxisX());
			const FVector2D Ay(-Ax.Y, Ax.X);
			for (int32 K = 0; K < 2 && R.FRand() < 0.5f; ++K)
			{
				const FVector2D P = To2(X.GetLocation()) + Ax * ((K ? -1.f : 1.f) * R.FRandRange(845.f, 900.f)) + Ay * R.FRandRange(60.f, 420.f);
				if (CarFits(P, Ay) && ParkCar(P, YawOf(Ay) + (R.FRand() < 0.5f ? 180.f : 0.f) + R.FRandRange(-7.f, 7.f), R))
				{
					Cars.Add(P);
					break;
				}
			}
		}
		// And some along the lanes, two wheels in the dust of the verge.
		for (float X = -11000.f; X < 27000.f; X += R.FRandRange(1800.f, 4200.f))
		{
			const float Sd = R.FRand() < 0.5f ? -1.f : 1.f;
			const FVector2D P(X, Sd * (R.FRand() < 0.55f ? 3950.f + (R.FRand() < 0.5f ? 330.f : -330.f) : 8300.f - 330.f));
			if (CarFits(P, FVector2D(1.f, 0.f)) && !(FMath::Abs(P.Y) < 3700.f && Q->IsOccupied(P)) && ParkCar(P, (R.FRand() < 0.5f ? 180.f : 0.f) + R.FRandRange(-4.f, 4.f), R))
			{
				Cars.Add(P);
			}
		}
		NCars = Cars.Num();
		UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: yards behind %d houses: %d wall pieces, %d things, %d trees, %d parked cars."), Houses.Num(), NWalls, NThings, NTrees, NCars);
	}

	/** Dry grass, sage, creosote and stones on the spots the terrain material paints a litter skirt and an evening shadow for
	 *  (GCanyonSpots, one 64 m world tile; a spot is there when its rank beats the density). Dense along the road, thinning into
	 *  the open; past the draw distance the terrain shows the same spots as plants. Seven meshes, seven components. */
	void BuildGrowth()
	{
		auto Load = [this](std::initializer_list<const TCHAR*> Names)
		{
			TArray<UStaticMesh*> Out;
			for (const TCHAR* N : Names)
			{
				if (UStaticMesh* M = Mesh(N))
				{
					Out.Add(M);
				}
			}
			return Out;
		};
		const TArray<UStaticMesh*> Kinds[3] = {
			Load({ TEXT("SM_Canyon_Grass_A"), TEXT("SM_Canyon_Grass_B"), TEXT("SM_Canyon_Grass_A"), TEXT("SM_Canyon_Grass_C") }),
			Load({ TEXT("SM_Canyon_Plant_Sagebrush_01"), TEXT("SM_Canyon_Plant_Creosote_01"), TEXT("SM_Canyon_Plant_Sagebrush_02"), TEXT("SM_Canyon_Plant_Creosote_02"),
				TEXT("SM_Canyon_Plant_Sagebrush_01"), TEXT("SM_Canyon_Plant_PricklyPear_01") }),
			Load({ TEXT("SM_Canyon_Boulder_S_01"), TEXT("SM_Canyon_Boulder_S_02"), TEXT("SM_Canyon_Boulder_S_03"), TEXT("SM_Canyon_Boulder_S_04") }) };
		static const float Reach[3] = { 3800.f, 11000.f, 4200.f };
		static const float Cull[3] = { 10500.f, 21000.f, 10500.f };
		static const float Size[3] = { 1.75f, 1.15f, 1.05f };       // mesh radius over the painted footprint
		if (Track->GetNumRoads() == 0 || Kinds[0].Num() == 0 || Track->GetRoad(0).Samples.Num() == 0)
		{
			return;
		}
		const float Edge = Track->GetRoad(0).Samples[0].HalfWidth + Wall;
		const float Thin = FMath::Clamp(Ctx.Density, 0.3f, 1.f);
		const FBox2D TB = Q->GetTerrainBounds();
		TArray<FIntPoint> Tiles;
		for (int32 X = FMath::FloorToInt(TB.Min.X / SpotTile); X * SpotTile < TB.Max.X; ++X)
		{
			for (int32 Y = FMath::FloorToInt(TB.Min.Y / SpotTile); Y * SpotTile < TB.Max.Y; ++Y)
			{
				const FVector2D C((X + 0.5) * SpotTile, (Y + 0.5) * SpotTile);
				if (Q->RoadClearance(C, 17000.f) < Reach[1] + SpotTile * 0.71f)
				{
					Tiles.Add(FIntPoint(X, Y));
				}
			}
		}
		struct FPut { FVector P; float R; float Var; uint8 Kind; uint8 Pick; };
		TArray<TArray<FPut>> Out;
		Out.SetNum(Tiles.Num());
		ParallelFor(Tiles.Num(), [&](int32 T)
		{
			const FVector2D O(Tiles[T].X * SpotTile, Tiles[T].Y * SpotTile);
			const uint32 Hash = HashCombine(::GetTypeHash(Tiles[T].X), ::GetTypeHash(Tiles[T].Y));
			for (int32 K = 0; K < UE_ARRAY_COUNT(GCanyonSpots); ++K)
			{
				const FCanyonSpot& Sp = GCanyonSpots[K];
				const FVector2D P = O + FVector2D(Sp.X, Sp.Y);
				const float Rank = Sp.Rank / 255.f;
				if (Rank < 1.f - Growth(P, 1.f) * Thin)
				{
					continue;   // not even at the roadside
				}
				const float Clear = Q->RoadClearance(P, 12000.f);
				const float Near = 1.f - FMath::Clamp((Clear + Edge - 1200.f) / 3000.f, 0.f, 1.f);
				if (Clear > Reach[Sp.Kind] || Clear < Sp.R * 1.3f + 20.f || Rank < 1.f - Growth(P, Near) * Thin * (1.f - 0.92f * Trampled(P)) || Q->IsOccupied(P) || InSolid(P, 20.f) || Q->InWater(P, 0.f))
				{
					continue;
				}
				const float G = Q->GroundHeight(P);
				if (FMath::Abs(Q->GroundHeight(P + FVector2D(200.f, 0.f)) - G) > 95.f || FMath::Abs(Q->GroundHeight(P + FVector2D(0.f, 200.f)) - G) > 95.f)
				{
					continue;   // the material fades the spots out on slopes too
				}
				const uint32 H = HashCombine(Hash, ::GetTypeHash(K));
				Out[T].Add({ To3(P, G), (float)Sp.R, (H & 0xffff) / 65535.f, Sp.Kind, (uint8)((H >> 16) & 0xff) });
			}
		});
		UMaterialInterface* StoneMat = Reg->GetSlotMaterial(FName(TEXT("M_Canyon_Stone")), NAME_None);
		int32 Count[3] = { 0, 0, 0 };
		for (const TArray<FPut>& Puts : Out)
		{
			for (const FPut& I : Puts)
			{
				const TArray<UStaticMesh*>& Set = Kinds[I.Kind];
				if (Set.Num() == 0)
				{
					continue;
				}
				UStaticMesh* M = Set[I.Pick % Set.Num()];
				const FBox B = M->GetBoundingBox();
				const float S = I.R * Size[I.Kind] / FMath::Max((float)(B.GetExtent().X + B.GetExtent().Y) * 0.5f, 1.f);
				const float Tall = I.Kind == 0 ? FMath::Lerp(0.85f, 1.3f, FMath::Frac(I.Var * 5.f)) : 1.f;
				const float Sink01 = I.Kind == 2 ? 0.22f : 0.f;
				EmitGrowth(M, I.Kind == 2 ? GBoulders : GFlora,
					FTransform(FRotator(0.f, I.Var * 360.f, 0.f), I.P - FVector(0.f, 0.f, 3.f + (float)B.GetSize().Z * S * Sink01), FVector(S, S, S * Tall)), Cull[I.Kind], FMath::Frac(I.Var * 13.f), I.Kind == 2 ? StoneMat : nullptr);
				++Count[I.Kind];
			}
		}
		Res.Plants += Count[0] + Count[1];
		Res.Boulders += Count[2];
		UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: growth: %d grass, %d bushes, %d stones on %d tiles."), Count[0], Count[1], Count[2], Tiles.Num());
	}

	/** Along the right of way: ranch fences and the things people left. */
	void BuildVerge()
	{
		if (Track->GetNumRoads() == 0)
		{
			return;
		}
		FRandomStream R = Ctx.MakeRng(0x7E26Eu);
		const FApexTrackRoad& Main = Track->GetRoad(0);

		// Ranch fence along the right of way in a few long stretches: wires only close by (they would break into dashes further
		// out), posts to 200 m. The runs stop at rock, ravines and the town.
		UStaticMesh* Post = Mesh(TEXT("SM_Canyon_Outpost_Fence_Post"));
		UStaticMesh* Bay = Mesh(TEXT("SM_Canyon_Outpost_Fence_4m"));
		UStaticMesh* Brace = Mesh(TEXT("SM_Canyon_Outpost_Fence_Brace"));
		int32 NBays = 0;
		if (Bay && Post)
		{
			for (int32 Sd = -1; Sd <= 1; Sd += 2)
			{
				bool bRun = false;
				FVector2D Prev = FVector2D::ZeroVector;
				float PrevZ = 0.f;
				for (float D = 0.f; D < Main.Length; D += 400.f)
				{
					const FApexTrackSample& S = SampleAt(0, D);
					const FVector2D P = To2(S.Location) + Flat(S.Right) * (Sd * (S.HalfWidth + Wall + 1150.f));
					const float G = Q->GroundHeight(P);
					const bool bWant = S.bRoad && !S.bTunnel && !InStrip(D) && FMath::PerlinNoise1D(D / 21000.f + Sd * 11.7f + 3.f) > -0.05f && FMath::Abs(G - (float)S.Location.Z) < 420.f
						&& Q->RoadClearance(P, 4000.f) > 800.f && !Q->IsOccupied(P) && !InSolid(P, 200.f);
					if (bWant && bRun && FVector2D::Distance(P, Prev) < 560.f && FVector2D::Distance(P, Prev) > 250.f && FMath::Abs(G - PrevZ) < 130.f)
					{
						const FVector2D V = P - Prev;
						const float Len = (float)V.Size();
						const FRotator Rot(FMath::RadiansToDegrees(FMath::Atan2(G - PrevZ, Len)), YawOf(V / Len), 0.f);
						const FBox B = Bay->GetBoundingBox();
						const FVector Mid = (To3(Prev, PrevZ) + To3(P, G)) * 0.5;
						const float Sx = Len / 400.f;
						Emit(Bay, GRoadside, FTransform(Rot, Mid - Rot.RotateVector(FVector(B.GetCenter().X * Sx, 0.f, 0.f)) - FVector(0.f, 0.f, 6.f), FVector(Sx, 1.f, 1.f)), EApexWorldLayer::Street, false, false, 5500.f, false);
						++NBays;
					}
					if (bWant)
					{
						const bool bEnd = !bRun && Brace;
						Emit(bEnd ? Brace : Post, GRoadside, FTransform(FRotator(0.f, YawOf(Flat(S.Forward)), 0.f), To3(P, G - 6.f)),   // stands exactly in the bay's own first post
							EApexWorldLayer::Street, false, false, 20000.f, false);
					}
					bRun = bWant;
					Prev = P;
					PrevZ = G;
				}
			}
		}
		// Things people left: a wreck, drums, a pallet pile, seen from the road and well apart.
		static const TCHAR* Left[] = { TEXT("SM_Canyon_Outpost_Wreck_Pickup"), TEXT("SM_Canyon_Outpost_DrumGroup"), TEXT("SM_Canyon_Outpost_Wreck_Sedan"), TEXT("SM_Canyon_Outpost_Pallet"),
			TEXT("SM_Canyon_Outpost_CrateStack"), TEXT("SM_Canyon_Outpost_Trailer"), TEXT("SM_Canyon_Outpost_Billboard"), TEXT("SM_Canyon_Outpost_WindPump") };
		int32 NLeft = 0;
		for (int32 K = 0; K < 16; ++K)
		{
			const int32 Kind = K % UE_ARRAY_COUNT(Left);
			UStaticMesh* M = Mesh(Left[Kind]);
			if (!M)
			{
				continue;
			}
			const FBox B = M->GetBoundingBox();
			const float HX = (float)B.GetExtent().X;
			const float HY = (float)B.GetExtent().Y;
			const bool bTall = Kind >= 5;
			for (int32 A = 0; A < 24; ++A)
			{
				const float D = Main.Length * (K + R.FRandRange(0.15f, 0.85f)) / 16.f;
				const FApexTrackSample& S = SampleAt(0, D);
				if (InStrip(D) || S.bTunnel || !S.bRoad)
				{
					continue;
				}
				const float Sd = R.FRand() < 0.5f ? -1.f : 1.f;
				const FVector2D P = To2(S.Location) + Flat(S.Right) * (Sd * (S.HalfWidth + Wall + (bTall ? R.FRandRange(2200.f, 5000.f) : R.FRandRange(450.f, 900.f)) + HY));
				// Billboards face oncoming cars; the rest lies as it was left.
				const float Yaw = Kind == 6 ? ApexWorldMath::YawForLocalY((-Flat(S.Forward) - Flat(S.Right) * (Sd * 0.35f)).GetSafeNormal()) : YawOf(Flat(S.Forward)) + R.FRandRange(-35.f, 35.f);
				const float G = FootGround(B, P, Yaw, 1.f);
				if (!Q->FootprintClear(P, DirOf(Yaw), HX, HY, 60.f) || Q->IsOccupied(P) || InSolid(P, HX) || Q->GroundHeight(P) - G > 50.f || FMath::Abs(G - (float)S.Location.Z) > 500.f
					|| Q->InFlightEnvelope(To3(P, G + (float)B.Max.Z), HX))
				{
					continue;
				}
				Emit(M, GRoadside, FTransform(FRotator(0.f, Yaw, 0.f), To3(P, G - 8.f)), EApexWorldLayer::Street, false, true, bTall ? 60000.f : 22000.f, false);
				if (Kind == 7)
				{
					if (UStaticMesh* Wheel = Mesh(TEXT("SM_Canyon_Outpost_WindPump_Wheel")))
					{
						FTransform At = FTransform(FRotator(0.f, Yaw, 0.f), To3(P, G - 8.f));
						if (const UStaticMeshSocket* Sk = M->FindSocket(TEXT("wheel")))
						{
							At = FTransform(Sk->RelativeRotation, Sk->RelativeLocation) * At;
							Emit(Wheel, GRoadside, At, EApexWorldLayer::Street, false, true, 60000.f, false);
						}
					}
				}
				Q->TryOccupy(P, FMath::Max(HX, HY));
				++NLeft;
				break;
			}
		}
		UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: verge: %d fence bays, %d traces."), NBays, NLeft);
	}

	// ------------------------------------------------------------------------------------------------ ground (pending group)
	void BuildGround()
	{
		FRandomStream R = Ctx.MakeRng(0x6A0Du);
		// What the desert puts back over the asphalt: blown sand, silt and gravel washed through under the wall, grit, drifts. 16 m
		// strips that fade out at their ends (SourceArt/CanyonGround/bake_verge.py), overlapped at odd spacings along both walls.
		UStaticMesh* Verge[4] = { Mesh(TEXT("SM_Canyon_Decal_Verge_A")), Mesh(TEXT("SM_Canyon_Decal_Verge_B")), Mesh(TEXT("SM_Canyon_Decal_Verge_C")), Mesh(TEXT("SM_Canyon_Decal_Verge_D")) };
		if (Verge[0] && Verge[1] && Verge[2] && Verge[3])
		{
			const FApexTrackRoad& Main = Track->GetRoad(0);
			for (int32 Sd = -1; Sd <= 1; Sd += 2)
			{
				for (float D = R.FRandRange(0.f, 1200.f); D < Main.Length - 800.f; D += R.FRandRange(650.f, 1700.f))
				{
					const FApexTrackSample& S = SampleAt(0, D);
					if (S.bTunnel || !S.bRoad || Q->NearTrackFeature(0, D, 1800.f))
					{
						continue;
					}
					// Heavy where the wind has a clear run, light in the town, grit under the cliffs.
					const float Wind = 0.66f + 0.9f * FMath::PerlinNoise1D(D / 16000.f + Sd * 5.1f + 11.f) + 0.35f * FMath::PerlinNoise1D(D / 3900.f + Sd * 2.3f);
					const bool bTown = InStrip(D);
					const float Pick = R.FRand();
					int32 K = 2;
					if (SpanAt((float)Sd, D) && Pick < 0.6f)
					{
						K = Pick < 0.18f ? 1 : 2;
					}
					else if (Pick < Wind * (bTown ? 0.35f : 0.62f))
					{
						K = 0;
					}
					else if (Pick < Wind * (bTown ? 0.40f : 0.85f))
					{
						K = 3;
					}
					else if (Pick > (bTown ? 0.97f : 0.90f))
					{
						K = 1;
					}
					else if (Pick > 0.55f + 0.4f * Wind)
					{
						continue;
					}
					// Laid on the road as it is there: along the edge's chord, up the crown, and high enough to clear what bulges between.
					auto Asphalt = [&](float Along, float In) { return Track->GetRoadTransform(0, D + Along, Sd * (S.HalfWidth - 2.f - In)).GetLocation(); };
					const FVector Foot = Asphalt(0.f, 0.f);
					const FVector AxX = (Asphalt(600.f, 0.f) - Asphalt(-600.f, 0.f)).GetSafeNormal() * Sd;
					const FMatrix Lie = FRotationMatrix::MakeFromXY(AxX, Foot - Asphalt(0.f, 380.f));     // local -Y runs to the lanes
					const FVector Above = Lie.GetUnitAxis(EAxis::Z);
					float Lift = 1.f;
					for (const float Along : { -700.f, -350.f, 0.f, 350.f, 700.f })
					{
						for (const float In : { 0.f, 130.f, 260.f, 380.f })
						{
							Lift = FMath::Max(Lift, (float)FVector::DotProduct(Asphalt(Along, In) - Foot, Above) + 0.6f);
						}
					}
					// On a bend the strip is short: its chord would leave the wall.
					const float Turn = FMath::Abs(NormDeg(YawOf(Flat(SampleAt(0, D + 800.f).Forward)) - YawOf(Flat(SampleAt(0, D - 800.f).Forward))));
					const float Sx = R.FRandRange(0.75f, 1.5f) * (Turn > 5.f ? 0.6f : 1.f);
					Emit(Verge[K], GGround, FTransform(Lie.ToQuat(), Foot + Above * FMath::Min(Lift, 7.f), FVector(Sx, R.FRandRange(0.85f, 1.65f), 1.f)), EApexWorldLayer::Street, false, false, 22000.f, false);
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
		UMaterialInterface* MudMat = Reg->GetSlotMaterial(FName(TEXT("M_Canyon_DecalMud")), NAME_None);   // the slot's own MI is the sand atlas
		int32 Muds = 0;
		for (int32 A = 0; A < 900 && Mud.Num() > 0 && MudMat && Muds < 260; ++A)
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
				EApexWorldLayer::Street, false, false, 15000.f, false, 0.f, MudMat);
			++Res.Decals;
			++Muds;
		}
		// Dunes and ripple mounds in the open.
		const TPair<const TCHAR*, FVector4f> Dunes[4] = {
			{ TEXT("SM_Canyon_Dune_Barchan"), FVector4f(8.f, 8000.f, 40000.f, 0.f) },
			{ TEXT("SM_Canyon_Dune_Ridge"), FVector4f(6.f, 9000.f, 40000.f, 0.f) },
			{ TEXT("SM_Canyon_Dune_RippleMound_A"), FVector4f(6.f, 6000.f, 16000.f, 30000.f) },      // close by, a lone smooth cone reads as a placeholder
			{ TEXT("SM_Canyon_Dune_RippleMound_B"), FVector4f(6.f, 6000.f, 16000.f, 30000.f) } };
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
				// Seated on the lowest ground under the whole foot: only where that ground is near flat (the washes cut deep edges).
				float G = TNumericLimits<float>::Max();
				float GMax = -TNumericLimits<float>::Max();
				const FVector2D DX = DirOf(Yaw);
				const FVector2D DY(-DX.Y, DX.X);
				for (int32 C = 0; C < 81; ++C)
				{
					const float H = Q->GroundHeight(P + DX * (B.GetCenter().X + B.GetExtent().X * ((C % 9) * 0.25f - 1.f)) + DY * (B.GetCenter().Y + B.GetExtent().Y * ((C / 9) * 0.25f - 1.f)));
					G = FMath::Min(G, H);
					GMax = FMath::Max(GMax, H);
				}
				if (GMax - G > FMath::Min(180.f, (float)B.GetSize().Z * 0.5f))
				{
					continue;
				}
				Emit(M, GGround, FTransform(FRotator(0.f, Yaw, 0.f), To3(P, G - 25.f)), EApexWorldLayer::Near, false, Dn.Value.W == 0.f, Dn.Value.W, true);
				++Got;
				++Res.Dunes;
			}
		}
	}

	// ------------------------------------------------------------------------------------------------ build
	FApexCanyonKitResult Build(FApexCanyonShadeTest ShadesStart, const TArray<FTransform>& TownHouses)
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
		if (bCliffs)
		{
			BuildRavineWalls();
		}
		BuildRavineHoodoos();
		BuildMesas(ShadesStart);
		BuildSolarFarm();
		if (bCliffs && !Res.bMesas)
		{
			BuildButtes(ShadesStart, StrataMaterial(Reg, false), StrataMaterial(Reg, true));
		}
		BuildHoodooClusters(ShadesStart);
		BuildGroves();     // before the scatter: the trees claim their ground
		BuildWashes();
		DressToes();
		BuildBoulders();
		BuildFlora();
		BuildVerge();
		BuildGround();
		BuildRoadside();
		BuildYards(TownHouses);
		BuildGrowth();     // last: grass fills in round everything that claimed its ground
		AuditPlacement();
		UE_LOG(LogApex, Log, TEXT("ApexCanyonKit: walls %d pieces (%d in corners, %d mirrored, %d bare cuts, road %d, shortcut %d), arch %d, buttes %d, mesas %d, hoodoos %d, boulders %d, plants %d, decals %d, dunes %d in %.0f ms."),
			Res.WallPieces, Res.WallCorners, Res.WallMirrored, Res.WallBareCuts, Res.bRoadWalls ? 1 : 0, Res.bShortcutWalls ? 1 : 0, Res.bArch ? 1 : 0, Res.Buttes, Res.Mesas, Res.Hoodoos, Res.Boulders, Res.Plants, Res.Decals, Res.Dunes,
			(FPlatformTime::Seconds() - T0) * 1000.0);
		return Res;
	}
};

FApexCanyonKit::FApexCanyonKit(const FApexWorldContext& InCtx, const TArray<FApexSceneryRavine>& InRavines, float InWallThickness, TFunction<float(const FVector2D&)> InWash)
	: Impl(MakeUnique<FImpl>(InCtx, InRavines, InWallThickness, MoveTemp(InWash)))
{
}

FApexCanyonKit::~FApexCanyonKit() = default;

FApexCanyonKitResult FApexCanyonKit::Build(FApexCanyonShadeTest ShadesStart, const TArray<FTransform>& TownHouses)
{
	return Impl->Build(ShadesStart, TownHouses);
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
