// NEON APEX — solar_canyon set pieces (world pass, Agent C).
//
// Point indices verified against ApexTrackLayouts.cpp (60 main points, shortcut SC0..SC8):
//   BoostPad 1, 2, SC4 · BigJump 9 (620, 610, +40 m, gap 70 m) and 39 (-275.4, 1610.8, +38 m, gap 55 m)
//   ShortcutStart 16 (right fork) · ShortcutEnd 27 · BarrelRoll 29 (830, 1680, lat +6) and 48 (-915.4, 894.5, lat -6)
//   Point 57 (-430.8, 0): breakthrough billboard (launch ramp mesh at lat -6.5 m, no track kicker any more).
//   Daytime sunset track: the sun sits low in the west.
//
// Imported hero pieces (environment/setpieces MANIFEST, sockets in UE cm relative to each pivot):
//   Construction_Tower  pivot = ground-floor lane centre at the entry edge; level-1 slab top z 400, X 0..3000.
//     PlankRamp at (-4600, 0, 0) (toe; flat deck meets the slab at X 0), PlankKicker at (2500, 0, 400),
//     lip (3000, 0, 510) 12.4 deg, TowerCrane at (1500, -2200, 0).
//   BreakBillboard_Frame  pivot = road centre under the panel, panel plane X 0 (Y +-12 m, Z 3..15 m, faces -X);
//     LaunchRamp at (-4000, 0, 0), lip (-2400, 0, 320) 11.3 deg.
#include "ApexSetPieces.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexAssetRegistry.h"
#include "ApexTypes.h"
#include "ApexTrackPieces.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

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


	/** True when Lo <= D <= Hi (Lo < 0: no range). */
	inline bool InRange(float D, float Lo, float Hi) { return Lo >= 0.f && D >= Lo && D <= Hi; }

	/** Verification gate across a road at D (HalfZ above the surface, centred HalfZ up). */
	void RoadProbe(FB& B, const FString& Label, int32 Road, float D, float HalfZ)
	{
		const FFrame F = B.Frame(Road, D);
		B.Probe(Label, FTransform(FRotator(0.f, YawX(F.Fwd2D), 0.f), F.At(0.f, HalfZ)), FVector(150.f, F.HalfWidth + 100.f, HalfZ));
	}

	/** Marks every occupancy cell of a rectangle (one TryOccupy per 5 m probe). */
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

	inline FVector2D Flat2D(const FTransform& X)
	{
		const FVector F = X.GetRotation().GetForwardVector();
		return FVector2D(F.X, F.Y).GetSafeNormal();
	}

	/**
	 * CONSTRUCTION SITE on the cliff ledge shortcut (straight climb SC2..SC4): SM_SP_Construction_Tower straddles the
	 * shortcut ribbon (ground floor: 3.7 m headroom, 12 m between the columns). The plank ramp (8.2 m wide on the lane
	 * centre, the shortcut AI's line) climbs to the level-1 slab and the plank kicker launches off the slab edge; the
	 * 1.9 m strips beside the planks are too narrow to drive, so every car takes the upper line (it is the tower's
	 * drive-through floor). Assembly origin = plank toe 5 m past SC2.
	 * Returns the toe distance on the shortcut road, -1 when the tower mesh is missing.
	 */
	float ConstructionSite(FB& B, int32 SR, float Cliff)
	{
		const FApexShortcutLayout& SL = B.Layout->Shortcuts[0];
		if (!B.HasPiece(EApexPiece::SP_ConstructionTower) || !SL.Points.IsValidIndex(4))
		{
			return -1.f;
		}
		const float DToe = B.ShortcutD(0, 2) + 500.f;
		const FTransform XC = B.DeckOnRoad(SR, DToe, DToe + 7600.f, 0.f, 600.f);
		FApexSetPieceOpts O;
		O.bCollision = true;
		O.bDrivable = true;
		B.Piece(EApexPiece::SP_ConstructionTower, FTransform(XC.GetRotation(), XC.TransformPosition(FVector(4600.f, 0.f, 0.f))), O);
		const float PlankY = 0.f;   // MANIFEST sockets: plank line on the lane centre (the AI line), 1.8 m clear of the level-1 columns
		B.Named(FName(TEXT("SM_SP_PlankRamp")), FTransform(XC.GetRotation(), XC.TransformPosition(FVector(0.f, PlankY, 0.f))), O);
		B.Named(FName(TEXT("SM_SP_PlankKicker")), FTransform(XC.GetRotation(), XC.TransformPosition(FVector(7100.f, PlankY, 400.f))), O);
		const FVector2D Ax = Flat2D(XC);
		const FVector2D O2(XC.GetLocation().X, XC.GetLocation().Y);
		ClaimRect(B, O2 + Ax * 3800.f, Ax, 4000.f, 1700.f);

		// Tower crane beside the site on the open side (jib over +X), on the ground.
		const FVector CP = XC.TransformPosition(FVector(6100.f, -2200.f * Cliff, 0.f));
		const FVector2D CP2(CP.X, CP.Y);
		if (B.Query->RoadClearance(CP2, 2000.f) > 300.f)
		{
			FApexSetPieceOpts CO;
			CO.bCollision = true;
			const FVector X3 = XC.GetRotation().GetForwardVector();
			B.Piece(EApexPiece::SP_TowerCrane, FTransform(FRotator(0.f, YawX(FVector2D(X3.X, X3.Y)), 0.f), To3(CP2, B.Ground(CP2))), CO);
			B.Claim(CP2, 600.f);
		}
		B.Light(XC.TransformPosition(FVector(5500.f, 0.f, 900.f)), FLinearColor(0.6f, 0.95f, 1.f), 3500.f, 2600.f);
		B.Light(XC.TransformPosition(FVector(6000.f, 0.f, 250.f)), FLinearColor(1.f, 0.8f, 0.55f), 3000.f, 2200.f);
		B.Light(XC.TransformPosition(FVector(7600.f, PlankY, 700.f)), B.Layout->Theme.GlowAccent, 3000.f, 2200.f);
		// Launch governor over the plank ramp's crest (40 m S-curve to the 6 m flat deck at slab height): cars over
		// ~170 km/h left the crest at about twice its 8.5 deg (suspension rebound), met the level-2 soffit 7.7 m up and
		// wrecked ~1 s after the toe gate (runs rd_c1 / rd_c2). Held to 2 deg they stay under 2 m over the slab.
		const FVector GC = XC.TransformPosition(FVector(4300.f, PlankY, 550.f));
		const FVector GX = XC.GetRotation().GetForwardVector();
		B.Governor(TEXT("construction.crest"), FTransform(FRotator(0.f, YawX(FVector2D(GX.X, GX.Y)), 0.f), GC), FVector(400.f, 520.f, 300.f), 2.f);
		RoadProbe(B, TEXT("construction.toe"), SR, DToe + 800.f, 500.f);
		RoadProbe(B, TEXT("construction.exit"), SR, DToe + 7800.f, 900.f);
		RoadProbe(B, TEXT("construction.after"), SR, DToe + 20000.f, 1200.f);
		return DToe;
	}

	/**
	 * BREAKTHROUGH BILLBOARD on the downhill: SM_SP_BreakBillboard_LaunchRamp on the left half of the road (lip at DR),
	 * the frame across the road 24 m on, and an AApexSmashBillboard with the panel that every car flying off the ramp
	 * smashes (shards burst along its velocity, the panel comes back 7 s later). Cars on the road pass under the
	 * frame's bottom beam (2.4 m). False when the meshes are missing.
	 */
	/**
	 * Rest transforms of the split billboard chunks (environment/setpieces/billboard/chunks/chunks.json): each
	 * SM_SP_BreakBillboard_Chunk_NN pivot (its volume centroid) relative to the Frame pivot, UE cm / deg.
	 */
	TMap<FString, FTransform> ChunkRestTransforms(FB& B)
	{
		TMap<FString, FTransform> Out;
		const TSharedPtr<FJsonObject> Root = B.Registry ? B.Registry->GetDataFile(TEXT("chunks.json")) : nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Chunks = nullptr;
		if (!Root.IsValid() || !Root->TryGetArrayField(TEXT("chunks"), Chunks) || !Chunks)
		{
			return Out;
		}
		for (const TSharedPtr<FJsonValue>& V : *Chunks)
		{
			const TSharedPtr<FJsonObject> C = V.IsValid() ? V->AsObject() : nullptr;
			FString Name;
			const TArray<TSharedPtr<FJsonValue>>* Loc = nullptr;
			if (!C.IsValid() || !C->TryGetStringField(TEXT("name"), Name) || !C->TryGetArrayField(TEXT("location_cm"), Loc) || !Loc || Loc->Num() < 3)
			{
				continue;
			}
			FRotator Rot = FRotator::ZeroRotator;
			const TSharedPtr<FJsonObject>* RotObj = nullptr;
			if (C->TryGetObjectField(TEXT("rotation_deg"), RotObj) && RotObj && RotObj->IsValid())
			{
				double P = 0.0, Y = 0.0, R = 0.0;
				(*RotObj)->TryGetNumberField(TEXT("pitch"), P);
				(*RotObj)->TryGetNumberField(TEXT("yaw"), Y);
				(*RotObj)->TryGetNumberField(TEXT("roll"), R);
				Rot = FRotator(P, Y, R);
			}
			const FVector L((*Loc)[0]->AsNumber(), (*Loc)[1]->AsNumber(), (*Loc)[2]->AsNumber());
			Out.Add(Name, FTransform(Rot, L));
		}
		return Out;
	}

	bool Breakthrough(FB& B, float DR, float KLat)
	{
		UStaticMesh* RampM = B.NamedMesh(FName(TEXT("SM_SP_BreakBillboard_LaunchRamp")));
		UStaticMesh* FrameM = B.NamedMesh(FName(TEXT("SM_SP_BreakBillboard_Frame")));
		const FName PanelName(TEXT("SM_SP_BreakBillboard_Panel"));
		UStaticMesh* PanelM = B.NamedMesh(PanelName);
		if (!RampM || !FrameM || !PanelM)
		{
			return false;
		}
		const FVector Up = UpV();
		FApexSetPieceOpts O;
		O.bCollision = true;
		O.bDrivable = true;
		B.Named(FName(TEXT("SM_SP_BreakBillboard_LaunchRamp")), B.DeckOnRoad(0, DR - 1600.f, DR, KLat, 542.f), O);
		{
			// Its deck: welded chequer plate with painted arrows (the kit's was one stretched strip under neon tubes).
			FApexSetPieceOpts D;
			D.Tint = FLinearColor::Black;   // no lamp light of its own
			B.Named(FName(TEXT("SM_City_KickDeck")), B.DeckOnRoad(0, DR - 1600.f, DR, KLat, 542.f), D);
		}
		// The AI (and -ApexAutoplay) lines up on the ramp: the gag is every car going through the panel.
		B.Track->AddRampLine(DR - 1600.f, DR + 300.f, KLat);
		// Launch governor over the lip, for its heading clamp: the ramp's outer edge is 8 cm inside the left wall, and cars
		// that left it drifting left landed outside the wall and ground along it to the start arch, or clipped the frame's
		// left post (run aiq_c1: 2 wrecks). Its axis points 1.5 deg right of the road, so the +-1.5 deg clamp keeps every
		// flight between straight on and 3 deg right (a 250 m flight lands within 6.5 m right of the ramp line).
		{
			const FFrame FRp = B.MainFrame(DR);
			const FTransform XG(FRotator(0.f, YawX(FRp.Fwd2D) + 1.5f, 0.f), B.MainFrame(DR + 300.f).At(KLat, 400.f));
			B.Governor(TEXT("billboard"), XG, FVector(450.f, 650.f, 500.f), 9.f, 0.f);
		}

		// Frame: upright (yaw only) on the road centre 24 m past the lip; posts stand outside the walls.
		const float DF = DR + 2400.f;
		const FFrame F = B.MainFrame(DF);
		const FTransform XF(FRotator(0.f, YawX(F.Fwd2D), 0.f), F.Loc - Up * 6.f);
		FApexSetPieceOpts FO;
		FO.bCollision = true;
		FO.bDrivable = true;   // the bottom beam over the road is part of the gag (cars pass under it)
		B.Named(FName(TEXT("SM_SP_BreakBillboard_Frame")), XF, FO);
		ClaimRect(B, F.At2D(0.f, 300.f), F.Fwd2D, 700.f, 1700.f);

		// Shards: the per-chunk meshes when imported one per chunk; else scaled copies of the panel laid out like the
		// 34 chunks (UE rects from stats_billboard.json: Y0, Y1, Z0, Z1 in cm, frame-local).
		static const float Rects[34][4] = {
			{ 26.f, 258.f, 804.f, 1055.f }, { -475.f, -90.f, 1078.f, 1499.f }, { 281.f, 544.f, 489.f, 856.f }, { 129.f, 381.f, 691.f, 904.f },
			{ -36.f, 139.f, 378.f, 672.f }, { -388.f, 24.f, 301.f, 663.f }, { -291.f, -51.f, 490.f, 797.f }, { -170.f, 29.f, 789.f, 1111.f },
			{ -97.f, 145.f, 655.f, 861.f }, { 119.f, 360.f, 542.f, 716.f }, { -769.f, -328.f, 728.f, 1049.f }, { -374.f, -133.f, 932.f, 1108.f },
			{ -469.f, -316.f, 1017.f, 1392.f }, { 2.f, 462.f, 301.f, 546.f }, { -352.f, -126.f, 766.f, 1009.f }, { 208.f, 521.f, 852.f, 1177.f },
			{ 894.f, 1199.f, 301.f, 856.f }, { -89.f, 267.f, 1023.f, 1335.f }, { -403.f, 92.f, 1134.f, 1499.f }, { -718.f, -243.f, 301.f, 846.f },
			{ 635.f, 1010.f, 301.f, 715.f }, { 944.f, 1200.f, 1029.f, 1499.f }, { -1199.f, -673.f, 836.f, 1387.f }, { 763.f, 1199.f, 756.f, 1212.f },
			{ 684.f, 984.f, 1189.f, 1499.f }, { -1198.f, -439.f, 1251.f, 1500.f }, { 432.f, 905.f, 664.f, 994.f }, { -772.f, -460.f, 833.f, 1417.f },
			{ -1199.f, -690.f, 301.f, 1008.f }, { 472.f, 792.f, 935.f, 1282.f }, { 410.f, 689.f, 1146.f, 1499.f }, { 285.f, 496.f, 1176.f, 1499.f },
			{ 90.f, 397.f, 1152.f, 1499.f }, { 439.f, 894.f, 301.f, 737.f },
		};
		TArray<UStaticMesh*> ShardMeshes;
		TArray<FTransform> ShardLocal;
		int32 NumChunkMeshes = 0;
		const TMap<FString, FTransform> ChunkRest = ChunkRestTransforms(B);
		for (int32 i = 0; i < 34; ++i)
		{
			const FString ChunkName = FString::Printf(TEXT("SM_SP_BreakBillboard_Chunk_%02d"), i);
			UStaticMesh* Chunk = B.NamedMesh(FName(*ChunkName));
			const FTransform* Rest = ChunkRest.Find(ChunkName);
			if (Chunk && Rest)
			{
				// Split chunk (pivot at its own centroid) at its rest transform relative to the Frame pivot.
				ShardMeshes.Add(Chunk);
				ShardLocal.Add(*Rest);
				++NumChunkMeshes;
				continue;
			}
			// Panel: Y +-1200, Z 300..1500 (centre 900). Shrunk 12 % so neighbouring stand-ins do not overlap much,
			// and nudged in X so coplanar shards never z-fight.
			const float CY = (Rects[i][0] + Rects[i][1]) * 0.5f;
			const float CZ = (Rects[i][2] + Rects[i][3]) * 0.5f;
			const FVector Sc(1.f, 0.88f * (Rects[i][1] - Rects[i][0]) / 2400.f, 0.88f * (Rects[i][3] - Rects[i][2]) / 1200.f);
			ShardMeshes.Add(PanelM);
			ShardLocal.Add(FTransform(FQuat::Identity, FVector(0.4f * (i % 5), CY, CZ - Sc.Z * 900.f), Sc));
		}
		UWorld* W = B.World();
		if (!W)
		{
			return true;
		}
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (AApexSmashBillboard* Smash = W->SpawnActor<AApexSmashBillboard>(AApexSmashBillboard::StaticClass(), XF, SP))
		{
			const float Z0 = (float)B.MainFrame(DF).Loc.Z;
			const float Z1 = (float)B.MainFrame(DF + 3000.f).Loc.Z;
			Smash->FloorSlope = (Z1 - Z0) / 3000.f;
			Smash->Configure(PanelM, FTransform::Identity, ShardMeshes, ShardLocal, B.NamedGroup(PanelName), FVector(0.f, 0.f, 900.f), FVector(200.f, 1200.f, 600.f));
		}
		B.Light(XF.TransformPosition(FVector(-600.f, 0.f, 1600.f)), Amber(), 4500.f, 3500.f);
		B.Light(B.MainFrame(DR).At(KLat, 500.f), B.Layout->Theme.GlowAccent, 3000.f, 2200.f);
		RoadProbe(B, TEXT("billboard.lip"), 0, DR - 150.f, 600.f);
		RoadProbe(B, TEXT("billboard.panel"), 0, DF - 400.f, 900.f);
		RoadProbe(B, TEXT("billboard.after"), 0, DF + 15000.f, 1000.f);
		UE_LOG(LogApex, Log, TEXT("ApexSetPieces: breakthrough billboard at main D %.0f m (%d chunk meshes, %d panel stand-in shards)"),
			DF / 100.f, NumChunkMeshes, 34 - NumChunkMeshes);
		return true;
	}

	// ============================================================================================ pieces

	/** One mesh of the race camp kit on the ground, sunk Sink cm. Local +Y is every piece's front. */
	bool CampPiece(FB& B, const TCHAR* Name, const FVector2D& P, const FVector2D& Front, float Cull, float Sink = 2.f, bool bShadow = true)
	{
		FApexSetPieceOpts O;
		O.CullDistance = Cull;
		O.bShadow = bShadow;
		O.bLumen = false;
		return B.Named(FName(Name), FTransform(FRotator(0.f, ApexWorldMath::YawForLocalY(Front), 0.f), To3(P, B.Ground(P) - Sink)), O);
	}

	/** A mooring rope: a thin tube in the wire material, which widens and fades it with distance (a 5 cm box broke into dots). */
	void Mooring(FB& B, const FVector& From, const FVector& To)
	{
		UStaticMesh* Tube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
		UMaterialInterface* Mat = B.Registry ? B.Registry->GetSlotMaterial(FName(TEXT("M_Canyon_Cable")), NAME_None) : nullptr;
		if (!Tube || !Mat || !B.Sink)
		{
			return;
		}
		FApexDrawKey K;
		K.Mesh = Tube;
		K.Material0 = Mat;
		K.Layer = EApexWorldLayer::SetPiece;
		K.bShadow = false;
		K.bLumen = false;
		FApexInstanceDesc I;
		const FVector D = To - From;
		I.Xform = FTransform(FRotationMatrix::MakeFromZ(D).ToQuat(), (From + To) * 0.5, FVector(0.031, 0.031, D.Size() / 100.0));
		B.Sink->Add(K, I);
	}

	inline FVector2D Turned(const FVector2D& V, float Deg)
	{
		const float R = FMath::DegreesToRadians(Deg);
		return FVector2D(V.X * FMath::Cos(R) - V.Y * FMath::Sin(R), V.X * FMath::Sin(R) + V.Y * FMath::Cos(R));
	}

	/**
	 * SPECTATOR CAMP: camps of one or two campers with their awnings toward the road, pop-up canopies pitched side by side
	 * in front of them, chairs and coolers in the shade and dome tents behind; feather flags along the fence, two light
	 * towers, a race control tower and three balloons moored beyond the camp. Camps are unevenly spaced on purpose.
	 * False when the kit is not imported.
	 */
	bool RaceCamp(FB& B, float Camp, float Edge)
	{
		static const TCHAR* Tents[2] = { TEXT("SM_Canyon_Camp_Tent_Popup_Orange"), TEXT("SM_Canyon_Camp_Tent_Popup_Teal") };
		static const TCHAR* Vans[2] = { TEXT("SM_Canyon_Camp_RV_A"), TEXT("SM_Canyon_Camp_RV_B") };
		static const TCHAR* Flags[3] = { TEXT("SM_Canyon_Camp_Flag_A"), TEXT("SM_Canyon_Camp_Flag_B"), TEXT("SM_Canyon_Camp_Flag_C") };
		static const TCHAR* Balloons[3] = { TEXT("SM_Canyon_Camp_Balloon_A"), TEXT("SM_Canyon_Camp_Balloon_B"), TEXT("SM_Canyon_Camp_Balloon_C") };
		const TCHAR* Chair = TEXT("SM_Canyon_Camp_Chair");
		const TCHAR* Cooler = TEXT("SM_Canyon_Camp_Cooler");
		if (!B.HasNamed(Tents[0]) || !B.HasNamed(Tents[1]) || !B.HasNamed(Vans[0]) || !B.HasNamed(Vans[1]) || !B.HasNamed(Chair))
		{
			return false;
		}
		FRandomStream R(7741);
		int32 NumCamps = 0, NumPieces = 0;
		// Flags along the fence, where the road straightens: pairs of one team, a gap, the next team.
		for (int32 k = 0; k < B.Scaled(12, 4); ++k)
		{
			const FFrame F = B.MainFrame(3000.f + (k / 2) * 2900.f + (k % 2) * 620.f);
			const FVector2D P = F.At2D(Camp * (Edge + 820.f));
			if (B.Query->RoadClearance(P, 1500.f) > 300.f)
			{
				NumPieces += CampPiece(B, Flags[(k / 2) % 3], P, Turned(-F.Right2D * Camp, 90.f + R.FRandRange(-12.f, 12.f)), 30000.f);
			}
		}
		const int32 Camps = B.Scaled(7, 3);
		float D = 3600.f;
		for (int32 k = 0; k < Camps; ++k)
		{
			D += R.FRandRange(1900.f, 3300.f);
			const FFrame F = B.MainFrame(D);
			const FVector2D ToRoad = -F.Right2D * Camp;
			const float Deep = Edge + R.FRandRange(1550.f, 2050.f);           // the canopies' row
			if (!B.Clear(F.At2D(Camp * (Deep + 350.f)), F.Fwd2D, 800.f, 700.f, 300.f))
			{
				continue;
			}
			++NumCamps;
			const int32 Van = R.RandRange(0, 1);
			const float Skew = R.FRandRange(-16.f, 16.f);
			NumPieces += CampPiece(B, Vans[Van], F.At2D(Camp * (Deep + 800.f), R.FRandRange(-150.f, 150.f)), Turned(ToRoad, Skew), 60000.f, 4.f);
			const int32 NumTents = R.RandRange(1, 3);
			for (int32 t = 0; t < NumTents; ++t)
			{
				const FVector2D C = F.At2D(Camp * (Deep + R.FRandRange(-60.f, 60.f)), (t - 0.5f * (NumTents - 1)) * 395.f);
				NumPieces += CampPiece(B, Tents[(k + (t == 1)) % 2], C, Turned(ToRoad, Skew * 0.3f + R.FRandRange(-3.f, 3.f)), 45000.f);
				const int32 Seats = R.RandRange(2, 3);
				for (int32 c = 0; c < Seats; ++c)
				{
					const FVector2D Q = C + ToRoad * R.FRandRange(60.f, 210.f) + F.Fwd2D * ((c - 0.5f * (Seats - 1)) * 95.f + R.FRandRange(-12.f, 12.f));
					NumPieces += CampPiece(B, Chair, Q, Turned(ToRoad, R.FRandRange(-28.f, 28.f)), 9000.f, 1.f);
				}
				NumPieces += CampPiece(B, Cooler, C + ToRoad * R.FRandRange(-60.f, 30.f) + F.Fwd2D * R.FRandRange(-90.f, 90.f), Turned(ToRoad, R.FRandRange(-40.f, 40.f)), 9000.f, 1.f);
			}
			for (int32 t = 0; t < 2; ++t)
			{
				const FVector2D C = F.At2D(Camp * (Deep + R.FRandRange(200.f, 420.f)), (t ? 1.f : -1.f) * R.FRandRange(760.f, 940.f));
				if (R.FRand() < 0.75f && B.Clear(C, F.Fwd2D, 150.f, 150.f, 150.f))
				{
					NumPieces += CampPiece(B, TEXT("SM_Canyon_Camp_Tent_Dome"), C, Turned(ToRoad, R.FRandRange(-70.f, 70.f)), 25000.f);
				}
			}
			if (NumCamps == 1 || NumCamps == 4)
			{
				NumPieces += CampPiece(B, TEXT("SM_Canyon_Camp_LightTower"), F.At2D(Camp * (Deep - 420.f), 900.f), ToRoad, 60000.f);
				B.Light(To3(F.At2D(Camp * Deep, 0.f), B.Ground(F.At2D(Camp * Deep)) + 480.f), FLinearColor(1.f, 0.65f, 0.3f), 2500.f, 2000.f);
			}
			B.Claim(F.At2D(Camp * (Deep + 350.f)), 1100.f);
			D += NumTents * 200.f;
		}
		{
			const FFrame F = B.MainFrame(1300.f);
			const FVector2D P = F.At2D(Camp * (Edge + 1500.f));
			if (B.Clear(P, F.Fwd2D, 420.f, 320.f, 300.f))
			{
				NumPieces += CampPiece(B, TEXT("SM_Canyon_Camp_ControlTower"), P, -F.Right2D * Camp, 0.f, 6.f);
				NumPieces += CampPiece(B, TEXT("SM_Canyon_Camp_WindSock"), F.At2D(Camp * (Edge + 1250.f), 900.f), F.Fwd2D, 40000.f);
				B.Claim(P, 600.f);
			}
		}
		// Balloons moored behind the camp: along the straight (cm), out from the road, height of the basket.
		static const FVector Moor[3] = { FVector(56000.f, 11500.f, 7600.f), FVector(90000.f, 34000.f, 12500.f), FVector(70000.f, 36000.f, 5600.f) };
		for (int32 k = 0; k < 3; ++k)
		{
			const FFrame F = B.MainFrame(1500.f);
			const FVector2D P = F.At2D(Camp * Moor[k].Y, Moor[k].X);
			if (B.Query->RoadClearance(P, 12000.f) < 4000.f)
			{
				continue;
			}
			const float G = B.Ground(P);
			FApexSetPieceOpts O;
			O.bLumen = false;
			O.bShadow = false;
			if (B.Named(FName(Balloons[k]), FTransform(FRotator(1.5f * (k - 1), 47.f * k, 1.2f), To3(P, G + Moor[k].Z)), O))
			{
				Mooring(B, To3(P + F.Fwd2D * 900.f, G), To3(P, G + Moor[k].Z + 20.f));
				++NumPieces;
			}
		}
		UE_LOG(LogApex, Log, TEXT("ApexSetPieces: spectator camp of %d camps, %d pieces"), NumCamps, NumPieces);
		return NumCamps > 0;
	}

	/** The camp without its kit: peaked tents with string lights, vans behind them. */
	void BoxCamp(FB& B, float Camp, float Edge)
	{
		const FVector Up = UpV();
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

	}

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
			B.StartGantry(FTransform(FRotator(0.f, YawX(F0.Fwd2D), 0.f), F0.Loc));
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

		// Spectator camp on the other side: the race camp kit when it is imported, else tents built from kit boxes.
		const float Camp = -Mesa;
		if (!RaceCamp(B, Camp, Edge))
		{
			BoxCamp(B, Camp, Edge);
		}
		{
			const FFrame FC = B.MainFrame(12000.f);
			const FVector2D Front = FC.At2D(Camp * (Edge + 400.f));
			B.Crowd(To3(Front, B.Ground(Front)), -FC.Right2D * Camp, 15000.f, 600.f, 50, 8000.f);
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

		// Launch governor over the lip: 10 deg / 270 km/h lands ~260 m past the lip, ~120 m before the landing run ends
		// in the left sweeper. Ungoverned, the cars left the 16 deg ramp face at 14-15 deg, flew 270-330 m for 4.2-4.9 s
		// and landed at the end of the landing run or on their roofs (run aiq_c0: 3 wrecks at 1430-1500 m; a 349 km/h
		// car flew 526 m and rolled). The vehicle's lip trim already brought the cars it caught to ~10.6 deg. The face is
		// now 10 deg at the lip with its curvature eased out over the last 15 % (ApexTrack JumpRampHeight01), so the
		// springs are unloaded before the lip and the governor only catches stragglers.
		{
			const FTransform XG(FRotator(0.f, YawX(FL.Fwd2D), 0.f), To3(B.MainFrame(DLip + 300.f).At2D(0.f), LipZ + 150.f));
			B.Governor(TEXT("mesa1"), XG, FVector(450.f, FL.HalfWidth + 100.f, 450.f), 10.f, 270.f);
		}

		// The authored solar gateway (environment/canyon/solar): two 38 m lattice towers 38 m apart, a truss with a PV banner
		// facing the jumper, 26 m clear over its pivot. It stands mid-gap with the pivot at road height, its plinths on concrete
		// piers that rise out of the ravine. Jumps peak ~9 m over the lip (governor: 10 deg, 270 km/h), far under the girder.
		const FName GatewayName(TEXT("SM_Canyon_SolarGateway"));
		if (UStaticMesh* Gateway = B.NamedMesh(GatewayName))
		{
			const float BaseZ = (float)FL.Loc.Z;
			FApexSetPieceOpts O;
			O.bCollision = true;
			O.bDrivable = true;   // straddles the flight path on purpose (34 m between the towers)
			B.Named(GatewayName, FTransform(FRotator(0.f, YawX(FG.Fwd2D), 0.f), To3(FG.At2D(0.f), BaseZ)), O);
			for (int32 S = -1; S <= 1; S += 2)
			{
				const FVector2D Base = FG.At2D(S * 1900.f);
				const float G = B.Ground(Base) - 200.f;
				if (BaseZ - G > 60.f)
				{
					B.Box(SPM::Concrete, To3(Base, (G + BaseZ) * 0.5f), Fw, Up, FVector(560.f, 560.f, BaseZ - G), true);
					B.Box(SPM::Concrete, To3(Base, BaseZ - 60.f), Fw, Up, FVector(700.f, 700.f, 120.f));
					B.Box(SPM::Concrete, To3(Base, G + 260.f), Fw, Up, FVector(900.f, 900.f, 300.f));
				}
				B.Light(To3(Base, BaseZ + 2300.f), Amber(), 4000.f, 3000.f);
			}
			(void)Gateway;
		}
		else
		{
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
		}

		// Amber checkpoint ring 35 m past the lip, centred 7 m above it (static, so the tint applies).
		const FLinearColor RingTint = Amber();
		const FVector RingC = To3(B.MainFrame(DLip + 3500.f).At2D(0.f), LipZ + 700.f);
		B.HoloRing(RingC, FL.Fwd2D, 1.f, 0.f, 0.f, &RingTint, SPM::GlowPrimary);
		B.Light(RingC, RingTint, 5000.f, 4000.f);

		// Crowds and fences on both ravine rims, back on the level: the ground falls away within 25 m of the edge.
		const float RimD[2] = { DLip - 4100.f, DLip + Gap + 4100.f };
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

		// The construction site drive-through on the straight climb (skips the dressing it would collide with).
		const float DToe = ConstructionSite(B, SR, Cliff);
		const float SkipLo = DToe >= 0.f ? DToe - 1000.f : -1.f;
		const float SkipHi = DToe + 9000.f;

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
			if (InRange(Len * Fr, SkipLo, SkipHi))
			{
				continue;
			}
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

		// Tower crane up on the mesa, jib reaching over the ledge (the construction site brings its own).
		if (DToe < 0.f)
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
			if (InRange(Len * Fr, SkipLo - 2000.f, SkipHi + 1000.f))
			{
				continue;
			}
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
			if (InRange(Len * Fr, SkipLo, SkipHi))
			{
				continue;
			}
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
		// The Ember natural arch over the approach, its far face 12 m before the ramp: the cars are still on the ground under it
		// (34 x 20 m clear), then roll out of its shadow into the sun. The procedural block arch only without the mesh.
		const FFrame Fr = B.MainFrame(F->Distance - F->Length * 0.5f);
		const float BeamZ = (float)Fr.Loc.Z + 2700.f;
		const FVector Up = UpV();
		const FName ArchName(TEXT("SM_Canyon_Arch_Ember"));
		const float DA = F->Distance - F->Length - 1200.f - 1860.f;
		const FFrame FA = B.MainFrame(DA);
		bool bArch = B.HasNamed(ArchName) && FA.HalfWidth + B.Wall < 1650.f;
		for (int32 S = -1; S <= 1 && bArch; S += 2)
		{
			// Legs: 17.5-52 m out, 37 m deep. No road (the shortcut merges behind it) may pass through them.
			for (const float Lat : { 1900.f, 3000.f, 4100.f, 5100.f })
			{
				for (const float Along : { -1700.f, 0.f, 1700.f })
				{
					bArch &= B.Query->RoadClearance(FA.At2D(S * Lat, Along), 3000.f) > 350.f;
				}
			}
		}
		if (bArch)
		{
			float G = (float)FA.Loc.Z - 60.f;
			FApexSetPieceOpts O;
			O.bCollision = true;
			O.bDrivable = true;
			B.Named(ArchName, FTransform(FRotator(0.f, YawX(FA.Fwd2D), 0.f), To3(FA.At2D(0.f), G)), O);
			ClaimRect(B, FA.At2D(3500.f), FA.Fwd2D, 1900.f, 1700.f);
			ClaimRect(B, FA.At2D(-3500.f), FA.Fwd2D, 1900.f, 1700.f);
			B.Light(FA.At(-1500.f, 500.f), Amber(), 3500.f, 3000.f);
			B.Light(FA.At(1500.f, 500.f), Amber(), 3500.f, 3000.f);
		}
		else
		{
			B.RollRockArch(*F);
			// Amber neon on the lintel: a glyph on the exit face and a strip along the underside.
			B.Glyph(FVector(Fr.Loc.X, Fr.Loc.Y, BeamZ + 380.f) + Fr.Flat() * 460.f, Fr.Flat(), 520.f, B.Rng.RandRange(0, 7), 0, false);
			B.Box(SPM::GlowPrimary, FVector(Fr.Loc.X, Fr.Loc.Y, BeamZ - 12.f), Fr.FlatRight(), Up, FVector(2.f * (Fr.HalfWidth + B.Wall + 700.f), 40.f, 14.f));
		}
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

		// Launch governor: 10.5 deg / 290 km/h lands <= ~300 m past the lip, inside the 55 m gap + 320 m landing run (a
		// 334 km/h car flew 386 m and one off the 17 deg ramp face rolled 5.5 s out in run aiq_c0).
		{
			const FFrame FL = B.MainFrame(DLip);
			const float LipZ = (float)FL.Loc.Z + J->Height;
			const FTransform XG(FRotator(0.f, YawX(FL.Fwd2D), 0.f), To3(B.MainFrame(DLip + 300.f).At2D(0.f), LipZ + 150.f));
			B.Governor(TEXT("mesa2"), XG, FVector(450.f, FL.HalfWidth + 100.f, 450.f), 10.5f, 290.f);
		}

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
		const FFrame FC = B.MainFrame(DLip - 4300.f);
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
		// Point 57 has no flag any more (the launch ramp is a set piece): anchor by position.
		const int32 P = FApexSetPieces::ResolveNear(L, 57, FVector2D(-43080.f, 0.f), 3000.f);
		if (P == INDEX_NONE)
		{
			return false;
		}
		const float DR = B.MainD(P);
		const float KLat = -650.f;   // ramp Y +-542: its outer edge 8 cm inside the left wall
		const float KSide = -1.f;
		const float KLen = 1600.f;
		Breakthrough(B, DR, KLat);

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
