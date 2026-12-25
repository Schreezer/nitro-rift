#include "ApexDirector.h"
#include "ApexTypes.h"
#include "ApexCatalog.h"
#include "ApexGameInstance.h"
#include "ApexRaceGameMode.h"
#include "ApexCarGround.h"
#include "ApexVehicle.h"
#include "ApexAIDriverComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "UnrealClient.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexUpscaler.h"
#include "ApexVideo.h"
#include "Camera/CameraActor.h"
#include "ContentStreaming.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/HUD.h"
#include "GameFramework/WorldSettings.h"
#include "EngineUtils.h"
#include "RenderTimer.h"
#include "DynamicRHI.h"
#include "HAL/PlatformTime.h"
#include "CollisionQueryParams.h"
#include "Engine/HitResult.h"
#include "Engine/EngineTypes.h"
#include "Engine/StaticMesh.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "UObject/UObjectIterator.h"
#include "ApexTrafficCar.h"
#include "ApexWorldLife.h"
#include "ApexScenery.h"
#include "ShaderCompiler.h"
#include "CoreGlobals.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "HighResScreenshot.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "UnrealEngine.h"
#include "Widgets/SWindow.h"

namespace
{
	/** A spot relative to a road control point: metres along the road from the point, lateral (+ right), height above the surface. */
	struct FRoadPos
	{
		float OffM;
		float LatM;
		float HM;
	};

	/** Where the player car is posed for a shot (frozen in preview mode). Yaw/pitch/roll are relative to the road frame. */
	struct FCarPose
	{
		bool bShow;
		float OffM;
		float LatM;
		float HM;          // height of the car's wheels above the road surface (mid-jump > 0)
		float YawDeg;      // + nose to the right (drift angle)
		float PitchDeg;    // + nose up
		float RollDeg;
	};

	/**
	 * A beauty camera defined from track data only, so it frames the same spot before and after a world pass.
	 * Road: 0 main, 1 shortcut (control point j of the shortcut interior -> index j + 2);
	 *      -1 legacy aerial over the track centre; -2 world coordinates in metres (Cam / Look are X, Y, Z).
	 */
	struct FBeautyCam
	{
		const TCHAR* Name;
		int32 Road;
		int32 Point;
		float FovDeg;
		FRoadPos Cam;
		FRoadPos Look;
		FCarPose Car;
	};

	constexpr FCarPose NoCar = { false, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f };

	// Framing rule of thumb (Asphalt poster): the hero car 7-12 m from a low lens (0.4-0.6 m) so it spans a third of the
	// frame or more, slightly below the car looking up, with a layered background and nothing between lens and car. The
	// log line "beauty <cam>: car X m from the camera, frame x a..b y c..d" gives the car's screen box for each shot.
	const FBeautyCam HarborCams[] = {
		// Behind-left of the car on the grid at bumper height, a 3/4 rear view with the START gantry over it and the
		// boulevard running away to the right of it. (At 0.55 m looking straight down the lane the wet road filled the
		// lower half of the frame with the gantry's cyan; the look target sits 4.5 m up so the whole START panel fits.)
		{ TEXT("grid"),       0,  0, 56.f, { -30.f,  -6.f,   1.1f  }, {  20.f,   5.f,  4.5f }, { true, -21.f, -2.5f, 0.f,   0.f,  0.f,   0.f } },
		// Long lens down the neon boulevard toward the start gantry, car in the foreground (15 m: a third of the frame).
		{ TEXT("boulevard"),  0, 62, 32.f, {   0.f,   3.f,   0.7f }, { 570.f,   1.f,  6.f }, { true,  15.f,  1.2f, 0.f,  -3.f,  0.f,   0.f } },
		{ TEXT("expressway"), 0,  5, 70.f, {  -6.f,  -5.f,   0.5f }, { 100.f,  -1.f,  8.f }, { true,  1.5f, -2.5f, 0.f,   0.f,  0.f,   0.f } },
		// Rooftop leap (lip at point 9, 42 m gap to tower B): low on tower A's roof deck behind the car, the lip, the
		// checkpoint ring over the gap and B's sky deck ahead.
		{ TEXT("jump_appr"),  0,  9, 62.f, { -62.f,  -5.f,   0.5f }, {  15.f,   0.f,  6.f }, { true, -54.f, -3.2f, 0.f,   0.f,  0.f,   0.f } },
		// Beside the car a metre and a half under it, on the east side of the gap just past tower A's lip: looking west at
		// the car rising off the lip (nose turned a touch toward the lens), the downtown towers behind it. The checkpoint
		// ring (21 m on) and its light stay at the left edge. (From the gap 33 m out the ring light's fog filled the frame.)
		{ TEXT("midair"),     0,  9, 52.f, {   8.f, -10.5f,  1.5f }, {  9.5f,  1.5f, 4.f  }, { true,  9.f,  0.f,  3.5f, -6.f,  5.f,   0.f } },
		{ TEXT("fork"),       0, 17, 60.f, { -52.f,  -3.f,   0.5f }, {  40.f,  -5.f,  3.f }, { true, -44.5f, -2.5f, 0.f, -4.f,  0.f,   0.f } },
		// Container yard (SM_SP_ContainerYard from 5 m past SC1: tipped-container lip ~25 m before point 4, gantry crane
		// ~85 m before it; the 450 m runout dock starts ~35 m after it). From the runout deck 40 m past point 4, lens at
		// the car's height, looking back up the shortcut: the car 12 m out, coming down off the kicker in a 3/4 front
		// view, the tipped containers and the crane behind it, the runout lanes in front. (From inside the channel the
		// kicker blocked the view at 33 m and the car sat small and high over it, its underside to the lens.)
		{ TEXT("yard"),       1,  4, 45.f, {  40.f,  -1.5f,  4.0f }, { -60.f,   1.f,  6.f }, { true,  28.f,  0.5f, 4.0f, 22.f, -4.f,   0.f } },
		// Ahead of the car on the ramp side, at its height, looking back: the car 9 m out a quarter of the way through the
		// roll with its roof and livery to the lens, the twisted ramp and the crane leg behind it. Looking west (the
		// way the car flies) put the holo ring's cyan light and fog behind the car; from below the lens saw its underside.
		{ TEXT("roll"),       0, 24, 55.f, {  19.f,   7.5f,  4.0f }, {   8.f,   3.f,  5.2f }, { true,  11.f,  4.f,  4.2f,  0.f,  4.f,  65.f } },
		{ TEXT("tunnel"),     0, 38, 60.f, { -40.f,   6.f,   0.7f }, {  60.f,   0.f,  1.f }, { true, -29.f,  2.5f, 0.f,   0.f,  0.f,   0.f } },
		// From outside the hairpin apex, 3.5 m up: the car drifting past the neon market and the crowd. (At 2.2-3 m the
		// tyre stack on the outside wall sat in the bottom-right corner; at 58 deg looking straight at (-9, 0) a sliver of
		// it stayed there, so the lens is a little tighter and turned ~2 deg left.)
		{ TEXT("hairpin"),    0, 52, 53.f, {   4.f, -13.f,   3.5f }, { -8.6f,  0.45f, 0.8f }, { true,  -2.f, -5.f,  0.f,  30.f,  0.f,  -2.f } },
		// Low at the right kerb looking across the boulevard: the car close in front, the storefronts, neon plaza and the
		// arch down the street behind it.
		{ TEXT("sidewalk"),   0, 63, 55.f, {   0.f,   9.f,   0.6f }, {  40.f,  -6.f,  3.f }, { true,  9.5f,  3.5f, 0.f,  -6.f,  0.f,   0.f } },
		// Establishing shot: 9 m over the expressway sweeper where it climbs out over the east bay, the car on the ribbon
		// below, the water, the skyline, the Rift Spire and the drone show (its stage hangs ~220 m over the rooftop leap).
		// (The old wide from 1.1 km out over the bay was a flat wall of towers over empty water, with no car.)
		{ TEXT("aerial"),     0,  5, 80.f, { -25.f,  -8.f,   9.f  }, { 150.f, -14.f,  3.f }, { true,   0.f,  2.5f, 0.f,   0.f,  0.f,   0.f } },
	};
	const FBeautyCam CanyonCams[] = {
		// Ahead of the grid looking back into the low sun: the car backlit under the start gantry.
		{ TEXT("grid"),        0,  0, 65.f, {   28.f,   1.5f, 0.6f }, {  -20.f,  0.f, 3.f }, { true,  19.5f, -1.2f, 0.f,  0.f,  0.f,    0.f } },
		{ TEXT("sweeper"),     0,  5, 70.f, {   -1.f,   4.8f, 0.5f }, {   60.f, -7.f, 3.f }, { true,  8.f,   2.5f, 0.f,  0.f,  0.f,    0.f } },
		// Low behind the car on mesa one's run-up, the jump gantry and the checkpoint ring ahead.
		{ TEXT("jump_appr"),   0,  9, 65.f, { -110.f,  -1.8f, 0.5f }, {   20.f, -0.5f, 6.f }, { true, -102.5f, -0.3f, 0.f, 0.f,  0.f,    0.f } },
		// Solar gate (twin lattice towers at mid-gap, 22 m out, panel truss overhead): low on the landing run looking
		// back, the car through the gate and coming down at the lens.
		{ TEXT("midair"),      0,  9, 55.f, {   70.f,   3.5f, 3.5f }, {   35.f,  0.f, 11.f }, { true,  60.f,  0.f,  4.5f, 0.f, -1.f,    0.f } },
		{ TEXT("fork"),        0, 16, 60.f, {  -47.f,   2.2f, 0.5f }, {   40.f,  8.f, 3.f }, { true, -38.f,  4.5f, 0.f,  3.f,  0.f,    0.f } },
		// Construction site on the cliffside shortcut (plank ramp from 5 m past SC2, the road through the tower's ground
		// floor, the plank kicker off the level-1 slab): out past the tower looking back, the car leaving the ground floor.
		{ TEXT("quarry"),      1,  6, 58.f, {    2.f,   3.5f, 1.5f }, {  -50.f,  0.f, 6.f }, { true, -10.f,  2.f,  0.f,  0.f,  0.f,    0.f } },
		// Ahead of the car at its height with the low sun behind the lens, looking back east: the car 10 m out, rolled
		// 60 deg with its sunlit roof to the lens, the twisted ramp and the mesas behind it. (Looking west from below,
		// the lens saw the car's underside silhouetted against the sun.)
		{ TEXT("roll"),        0, 29, 55.f, {   18.f,  -1.5f, 4.0f }, {    8.f,  6.3f, 4.6f }, { true,  11.f,  5.f,  4.2f, 0.f,  4.f,  -60.f } },
		// Reverse angle from the landing ramp (55 m on, 1.8 m tall at its leading edge, falling over 42 m; the lens sits
		// 0.85 m over its surface): the car coming down at the camera over the edge, lit by the sun behind it.
		{ TEXT("jump2_appr"),  0, 39, 50.f, {   66.f,   4.5f, 1.8f }, {   40.f,  0.f, 6.f }, { true,  54.f,  0.f,  3.5f, 0.f, -2.f,    0.f } },
		// Ahead of the car on the ramp (west) side at its height, sun behind the lens, looking back south-east: the car
		// 9 m out mid-roll with its roof to the lens, the ramp and the sunlit mesas behind it.
		{ TEXT("rim_roll"),    0, 48, 55.f, {   19.f, -10.f,  4.0f }, {    9.f, -4.f, 5.0f }, { true,  12.f, -5.f,  4.2f, 0.f,  4.f,  -60.f } },
		{ TEXT("rim_sweeper"), 0, 54, 65.f, {    0.f,  -5.f,  0.5f }, {   90.f,  0.f, 3.f }, { true,  9.f,  -2.f,  0.f,  0.f,  0.f,    0.f } },
		// The downhill finish straight, just past the breakthrough billboard (launch ramp lip at point 57; panel 24 m on,
		// facing uphill, so its unlit back and the low sun are all a reverse angle gets): low behind the car looking down
		// the 9% hill, the neon strip, the START gantry and the mesas below.
		{ TEXT("downhill"),    0, 57, 62.f, {   31.f,  -3.f,  1.0f }, {  130.f, -1.f, -3.5f }, { true,  39.f, -1.5f, 0.f,  0.f,  0.f,    0.f } },
		{ TEXT("aerial"),     -1,  0, 80.f, {    0.f,   0.f,  0.f  }, {    0.f,  0.f, 0.f }, NoCar },
	};

	/** Beauty-run state that lives only in this file (one director per map). */
	// Seconds each beauty camera renders before its shot (-ApexBeautySettle=<s>). The flat-colour / black-block
	// garbage after a 2 km camera jump was not a settle problem: side-traffic lanes that had been out of range were
	// pushed without bTeleport, so their stale previous transforms became huge motion vectors (fixed in AApexWorldLife).
	float BeautySettleSeconds = 5.f;

	struct FBeautyCarState
	{
		TWeakObjectPtr<AApexVehicle> Car;
		float RideOffsetCm = 50.f;   // actor origin above the ground under the wheels
		FBox LocalBox = FBox(ForceInit);   // the car's body meshes in actor space (FX helpers left out)
		bool bPrepared = false;
		bool bFirstShot = true;
		bool bStreamed = false;   // streaming flushed for the current shot
		float ShaderWait = 0.f;
		TArray<TWeakObjectPtr<AActor>> Hidden;   // traffic / rivals hidden for the current shot
	};
	FBeautyCarState GBeautyCar;

	/** Hides traffic and rival cars that would sit on the lens or on top of the posed car (re-run every frame of a shot). */
	void HideBlockers(UWorld* World, const FVector& CamLoc, const AApexVehicle* Car, bool bCarShown)
	{
		const FVector CarLoc = (Car && bCarShown) ? Car->GetActorLocation() : CamLoc;
		auto Check = [&](AActor* A)
		{
			if (!A || A == Car || A->IsHidden())
			{
				return;
			}
			const FVector P = A->GetActorLocation();
			const float NearCam = FVector::Dist(P, CamLoc);
			const float NearLine = FMath::PointDistToSegment(P, CamLoc, CarLoc);
			if (NearCam < 4000.f || FVector::Dist(P, CarLoc) < 1500.f || NearLine < 600.f)
			{
				A->SetActorHiddenInGame(true);
				GBeautyCar.Hidden.Add(A);
			}
		};
		for (TActorIterator<AApexTrafficCar> It(World); It; ++It)
		{
			Check(*It);
		}
		for (TActorIterator<AApexVehicle> It(World); It; ++It)
		{
			Check(*It);
		}
		// World-life flyers and side traffic are instances, not actors: the life layer squashes the ones that come
		// within 15 m of the lens or 5 m of the line to the car.
		if (AApexWorldLife* Life = AApexWorldLife::Find(World))
		{
			Life->SetLensClearance(CamLoc, CarLoc, 1500.f, 500.f);
		}
	}

	void UnhideBlockers(UWorld* World)
	{
		if (AApexWorldLife* Life = AApexWorldLife::Find(World))
		{
			Life->ClearLensClearance();
		}
		for (const TWeakObjectPtr<AActor>& A : GBeautyCar.Hidden)
		{
			if (AActor* Actor = A.Get())
			{
				Actor->SetActorHiddenInGame(false);
			}
		}
		GBeautyCar.Hidden.Reset();
	}

	/** True while shaders are still compiling (editor binaries): the first shot would show default materials. */
	bool ShadersBusy()
	{
#if WITH_EDITOR
		return GShaderCompilingManager && GShaderCompilingManager->GetNumRemainingJobs() > 0;
#else
		return false;
#endif
	}

	/** Where the car's box lands in the shot: "frame x 0.31..0.66 y 0.40..0.71" (0..1 across / down), "CLIPPED" if it leaves the frame. */
	FString CarFraming(const FVector& CamLoc, const FRotator& CamRot, float FovDeg, const FTransform& CarX, const FBox& LocalBox);

	/** -ApexBeautyOnly=name,name: shoot only these cameras (handy when tuning one shot). */
	bool BeautyCamWanted(const TCHAR* Name)
	{
		FString Only;
		if (!FParse::Value(FCommandLine::Get(), TEXT("ApexBeautyOnly="), Only, false) || Only.IsEmpty())
		{
			return true;
		}
		TArray<FString> Names;
		Only.ParseIntoArray(Names, TEXT(","), true);
		return Names.ContainsByPredicate([Name](const FString& N) { return N.TrimStartAndEnd().Equals(Name, ESearchCase::IgnoreCase); });
	}

	FVector RoadPoint(const AApexTrack* Track, int32 Road, float BaseCm, const FRoadPos& P, FQuat* OutRot = nullptr)
	{
		const FTransform T = Track->GetRoadTransform(Road, BaseCm + P.OffM * 100.f, P.LatM * 100.f);
		if (OutRot)
		{
			*OutRot = T.GetRotation();
		}
		return T.GetLocation() + T.GetRotation().GetUpVector() * (P.HM * 100.f);
	}

	/** -ApexBeautyProbe: logs every mesh (or mesh instance) whose bounds contain the camera, to find what a black shot is inside. */
	void LogContainers(UWorld* World, const FVector& Loc, const TCHAR* CamName)
	{
		if (!FParse::Param(FCommandLine::Get(), TEXT("ApexBeautyProbe")))
		{
			return;
		}
		int32 Logged = 0;
		for (TObjectIterator<UStaticMeshComponent> It; It && Logged < 40; ++It)
		{
			UStaticMeshComponent* SMC = *It;
			if (SMC->GetWorld() != World || !SMC->IsRegistered() || !SMC->GetStaticMesh() || !SMC->IsVisible())
			{
				continue;
			}
			if (!SMC->Bounds.GetBox().IsInside(Loc))
			{
				continue;
			}
			if (UInstancedStaticMeshComponent* ISM = Cast<UInstancedStaticMeshComponent>(SMC))
			{
				const FBox MeshBox = ISM->GetStaticMesh()->GetBoundingBox();
				for (int32 I = 0; I < ISM->GetInstanceCount() && Logged < 40; ++I)
				{
					FTransform X;
					if (ISM->GetInstanceTransform(I, X, true) && MeshBox.TransformBy(X).IsInside(Loc))
					{
						const FBox IB = MeshBox.TransformBy(X);
						UE_LOG(LogApex, Display, TEXT("ApexDirector: probe %s: inside %s instance %d of %s (%s) box %s .. %s"), CamName, *GetNameSafe(ISM->GetOwner()), I,
							*ISM->GetStaticMesh()->GetName(), *ISM->GetName(), *IB.Min.ToString(), *IB.Max.ToString());
						++Logged;
					}
				}
			}
			else
			{
				UE_LOG(LogApex, Display, TEXT("ApexDirector: probe %s: inside %s / %s (%s)"), CamName, *GetNameSafe(SMC->GetOwner()), *SMC->GetName(),
					*SMC->GetStaticMesh()->GetName());
				++Logged;
			}
		}
		UE_LOG(LogApex, Display, TEXT("ApexDirector: probe %s at %s: %d containing meshes"), CamName, *Loc.ToString(), Logged);
	}

	/** Logs the first thing between the camera and a target, so a blocked shot is easy to diagnose from the log. */
	void LogBlocker(UWorld* World, const FVector& From, const FVector& To, const AActor* Ignore, const TCHAR* What, const TCHAR* CamName)
	{
		FCollisionQueryParams Q(SCENE_QUERY_STAT(ApexBeautyProbe), true);
		if (Ignore)
		{
			Q.AddIgnoredActor(Ignore);
		}
		FHitResult Hit;
		if (World->LineTraceSingleByChannel(Hit, From, To, ECC_Visibility, Q))
		{
			UE_LOG(LogApex, Display, TEXT("ApexDirector: beauty %s: %s blocked %.1f m from the camera by %s / %s"), CamName, What,
				Hit.Distance / 100.f, *GetNameSafe(Hit.GetActor()), *GetNameSafe(Hit.GetComponent()));
		}
	}

	/** -ResX/-ResY from the command line, (0, 0) when absent. */
	FIntPoint CommandLineWindowRes()
	{
		int32 X = 0;
		int32 Y = 0;
		const TCHAR* Cmd = FCommandLine::Get();
		if (FParse::Value(Cmd, TEXT("ResX="), X) && FParse::Value(Cmd, TEXT("ResY="), Y) && X > 0 && Y > 0)
		{
			return FIntPoint(X, Y);
		}
		return FIntPoint::ZeroValue;
	}

	/** Size every screenshot should have: -ApexShotRes=WxH, else -ResX/-ResY, else (0, 0) = whatever the window is. */
	FIntPoint WantedShotRes()
	{
		FString Value;
		if (FParse::Value(FCommandLine::Get(), TEXT("ApexShotRes="), Value))
		{
			FString W;
			FString H;
			if (Value.Split(TEXT("x"), &W, &H, ESearchCase::IgnoreCase))
			{
				const FIntPoint Res(FCString::Atoi(*W), FCString::Atoi(*H));
				if (Res.X >= 320 && Res.Y >= 200 && Res.X <= 7680 && Res.Y <= 4320)
				{
					return Res;
				}
			}
			UE_LOG(LogApex, Warning, TEXT("ApexDirector: ignoring -ApexShotRes=%s (want e.g. 2560x1440)"), *Value);
		}
		return CommandLineWindowRes();
	}

	FString CarFraming(const FVector& CamLoc, const FRotator& CamRot, float FovDeg, const FTransform& CarX, const FBox& LocalBox)
	{
		if (!LocalBox.IsValid)
		{
			return TEXT("frame unknown");
		}
		const FIntPoint Res = WantedShotRes();
		const float Aspect = Res.Y > 0 ? float(Res.X) / float(Res.Y) : 16.f / 9.f;
		const FRotationMatrix M(CamRot);
		const FVector Fwd = M.GetUnitAxis(EAxis::X);
		const FVector Right = M.GetUnitAxis(EAxis::Y);
		const FVector Up = M.GetUnitAxis(EAxis::Z);
		// The camera's field of view is horizontal.
		const float TanH = FMath::Tan(FMath::DegreesToRadians(FovDeg * 0.5f));
		const float TanV = TanH / Aspect;
		FBox2D Screen(ForceInit);
		bool bBehind = false;
		for (int32 Corner = 0; Corner < 8; ++Corner)
		{
			const FVector Local((Corner & 1) ? LocalBox.Max.X : LocalBox.Min.X, (Corner & 2) ? LocalBox.Max.Y : LocalBox.Min.Y,
				(Corner & 4) ? LocalBox.Max.Z : LocalBox.Min.Z);
			const FVector D = CarX.TransformPosition(Local) - CamLoc;
			const float X = float(D | Fwd);
			if (X < 10.f)
			{
				bBehind = true;
				continue;
			}
			Screen += FVector2D(0.5f + 0.5f * float(D | Right) / X / TanH, 0.5f - 0.5f * float(D | Up) / X / TanV);
		}
		if (!Screen.bIsValid)
		{
			return TEXT("frame: car behind the camera");
		}
		const bool bClipped = bBehind || Screen.Min.X < 0.f || Screen.Max.X > 1.f || Screen.Min.Y < 0.f || Screen.Max.Y > 1.f;
		return FString::Printf(TEXT("frame x %.2f..%.2f y %.2f..%.2f%s"), Screen.Min.X, Screen.Max.X, Screen.Min.Y, Screen.Max.Y,
			bClipped ? TEXT(" CLIPPED") : TEXT(""));
	}

	FViewport* GameViewport()
	{
		return GEngine && GEngine->GameViewport ? GEngine->GameViewport->Viewport : nullptr;
	}

	/** One window fix per process (the director is spawned again in every map). */
	bool GWindowResChecked = false;
	bool GHighResShotUsed = false;

	bool HasAnyApexFlag()
	{
		const TCHAR* Cmd = FCommandLine::Get();
		return FCString::Stristr(Cmd, TEXT("-Apex")) != nullptr;
	}
}

AApexDirector::AApexDirector()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bTickEvenWhenPaused = true;
	SetCanBeDamaged(false);
}

bool AApexDirector::WantsAutoplay()
{
	return FParse::Param(FCommandLine::Get(), TEXT("ApexAutoplay"));
}

void AApexDirector::ApplySelectionFlags(UObject* WorldContext)
{
	UApexGameInstance* GI = UApexGameInstance::Get(WorldContext);
	if (!GI)
	{
		return;
	}
	const TCHAR* Cmd = FCommandLine::Get();
	FString Value;
	if (FParse::Value(Cmd, TEXT("ApexTrack="), Value))
	{
		GI->SelectTrack(FName(*Value));
	}
	if (FParse::Value(Cmd, TEXT("ApexCar="), Value))
	{
		const int32 Index = ApexCatalog::FindCarIndex(FName(*Value));
		if (Index != INDEX_NONE)
		{
			if (!GI->IsCarOwned(Index))
			{
				GI->AddCredits(ApexCatalog::GetCar(Index).Price);
				GI->BuyCar(Index);
			}
			GI->SelectCar(Index);
		}
	}
	int32 IntValue = 0;
	if (FParse::Value(Cmd, TEXT("ApexOpponents="), IntValue))
	{
		GI->NumOpponents = FMath::Clamp(IntValue, 0, 11);
	}
	if (FParse::Value(Cmd, TEXT("ApexLaps="), IntValue))
	{
		GI->LapOverride = FMath::Clamp(IntValue, 1, 9);
	}
	if (FParse::Param(Cmd, TEXT("ApexNoTraffic")))
	{
		GI->bTrafficEnabled = false;
	}
}

AApexDirector* AApexDirector::MaybeSpawn(UWorld* World, bool bIsRaceMap)
{
	if (!World || !HasAnyApexFlag())
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AApexDirector* Director = World->SpawnActor<AApexDirector>(AApexDirector::StaticClass(), FTransform::Identity, Params);
	if (!Director)
	{
		return nullptr;
	}
	Director->bRaceMap = bIsRaceMap;
	const TCHAR* Cmd = FCommandLine::Get();
	FParse::Value(Cmd, TEXT("ApexShotEvery="), Director->ShotEvery);
	FParse::Value(Cmd, TEXT("ApexQuitAfter="), Director->QuitAfter);
	if (!FParse::Value(Cmd, TEXT("ApexShotPrefix="), Director->ShotPrefix))
	{
		Director->ShotPrefix = TEXT("apex");
	}
	Director->NextShot = Director->ShotEvery;
	if (bIsRaceMap)
	{
		Director->LoadSequences();
	}
	Director->bBeauty = bIsRaceMap && FParse::Param(Cmd, TEXT("ApexBeautyShots"));
	Director->bPerfLog = bIsRaceMap && FParse::Param(Cmd, TEXT("ApexPerfLog"));
	Director->bLensTest = Director->bBeauty && FParse::Param(Cmd, TEXT("ApexLensTest"));
	float Dilation = 1.f;
	FParse::Value(Cmd, TEXT("ApexBeautySettle="), BeautySettleSeconds);
	if (FParse::Value(Cmd, TEXT("ApexTimeDilation="), Dilation) && Dilation > 0.f)
	{
		Director->FlagTimeDilation = Dilation;
		UGameplayStatics::SetGlobalTimeDilation(World, Dilation);
	}
	UE_LOG(LogApex, Display, TEXT("ApexDirector active (race=%d shotEvery=%.1f quitAfter=%.1f autoplay=%d)"),
		bIsRaceMap ? 1 : 0, Director->ShotEvery, Director->QuitAfter, WantsAutoplay() ? 1 : 0);
	return Director;
}

void AApexDirector::TryAttachAutoplay()
{
	if (bAutoplayAttached || !bRaceMap || !WantsAutoplay())
	{
		return;
	}
	AApexRaceGameMode* GM = AApexRaceGameMode::Get(this);
	if (!GM || GM->GetPhase() != EApexRacePhase::Racing)
	{
		return;
	}
	AApexVehicle* Car = GM->GetPlayerVehicle();
	if (!Car)
	{
		return;
	}
	bAutoplayAttached = true;
	if (Car->FindComponentByClass<UApexAIDriverComponent>())
	{
		return;
	}
	UApexAIDriverComponent* AI = NewObject<UApexAIDriverComponent>(Car, UApexAIDriverComponent::StaticClass(), TEXT("DirectorAutopilot"));
	AI->SetAutopilot(true);
	AI->SetPersonality(1.0f, 0.6f, 0.f);
	if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
	{
		AI->AddTickPrerequisiteActor(PC);
	}
	Car->AddInstanceComponent(AI);
	AI->RegisterComponent();
	UE_LOG(LogApex, Display, TEXT("ApexDirector: autopilot attached to player car"));
}

void AApexDirector::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	// Real seconds, so time dilation / slow-mo don't stretch the schedule.
	const float RealDt = FApp::GetDeltaTime();
	Elapsed += RealDt;

	if (!bRaceMap && !bQuickRaceFired && FParse::Param(FCommandLine::Get(), TEXT("ApexQuickRace")) && Elapsed > 1.5f)
	{
		bQuickRaceFired = true;
		ApplySelectionFlags(this);
		if (UApexGameInstance* GI = UApexGameInstance::Get(this))
		{
			UE_LOG(LogApex, Display, TEXT("ApexDirector: quick race"));
			GI->StartRace();
			return;
		}
	}

	// The engine fitted a -windowed -ResX/-ResY window into the desktop work area at startup (1920x1080 -> 1280x720 on a
	// small Retina desktop). Ask for the command-line size once more: r.setres does not re-run that fit.
	if (!GWindowResChecked && Elapsed > 0.5f)
	{
		FViewport* VP = GameViewport();
		const FIntPoint Want = CommandLineWindowRes();
		if (VP && VP->GetSizeXY().X > 0)
		{
			GWindowResChecked = true;
			const FIntPoint Have = VP->GetSizeXY();
			const bool bWindowed = GEngine->GameViewport->GetWindow().IsValid() && GEngine->GameViewport->GetWindow()->GetWindowMode() == EWindowMode::Windowed;
			if (Want.X > 0 && Have != Want && bWindowed)
			{
				UE_LOG(LogApex, Display, TEXT("ApexDirector: window is %dx%d but -ResX/-ResY ask for %dx%d; requesting %dx%d windowed"),
					Have.X, Have.Y, Want.X, Want.Y, Want.X, Want.Y);
				FSystemResolution::RequestResolutionChange(Want.X, Want.Y, EWindowMode::Windowed);
			}
			else
			{
				UE_LOG(LogApex, Display, TEXT("ApexDirector: viewport %dx%d"), Have.X, Have.Y);
			}
		}
	}

	TryAttachAutoplay();
	if (bBeauty)
	{
		TickBeauty(RealDt);
	}
	if (bPerfLog)
	{
		TickPerf(RealDt);
	}

	// Slow-mo end, RestartRace etc. reset global dilation to 1; restore the soak-test dilation when no slow-mo is active.
	if (!FMath::IsNearlyEqual(FlagTimeDilation, 1.f) && FMath::IsNearlyEqual(UGameplayStatics::GetGlobalTimeDilation(this), 1.f))
	{
		UGameplayStatics::SetGlobalTimeDilation(this, FlagTimeDilation);
	}

	if (Sequences.Num() > 0)
	{
		TickSequences();
	}

	if (ShotEvery > 0.f && Elapsed >= NextShot && SeqActive == INDEX_NONE)
	{
		NextShot += ShotEvery;
		const FString Name = FString::Printf(TEXT("%s_%s_%03d.png"), *ShotPrefix, bRaceMap ? TEXT("race") : TEXT("menu"), ShotIndex++);
		TakeShot(Name, /*bShowUI=*/true);
	}

	if (QuitAfter > 0.f && Elapsed >= QuitAfter)
	{
		UE_LOG(LogApex, Display, TEXT("ApexDirector: quitting after %.1f s"), Elapsed);
		if (bPerfLog)
		{
			LogPerfSummary();
		}
		QuitAfter = 0.f;
		if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
		{
			PC->ConsoleCommand(TEXT("quit"));
		}
		else
		{
			FPlatformMisc::RequestExit(false);
		}
	}
}

void AApexDirector::LoadSequences()
{
	const TCHAR* Cmd = FCommandLine::Get();
	auto Load = [this, Cmd](const TCHAR* Key, bool bMetres)
	{
		FString List;
		if (!FParse::Value(Cmd, Key, List, /*bShouldStopOnSeparator=*/false))
		{
			return;
		}
		TArray<FString> Items;
		List.ParseIntoArray(Items, TEXT(","));
		for (const FString& Item : Items)
		{
			FSequence& S = Sequences.AddDefaulted_GetRef();
			S.bMetres = bMetres;
			S.At = FCString::Atof(*Item);
		}
	};
	Load(TEXT("ApexSeqAt="), true);
	Load(TEXT("ApexSeqTime="), false);
	FParse::Value(Cmd, TEXT("ApexSeqFrames="), SeqFrames);
	FParse::Value(Cmd, TEXT("ApexSeqFps="), SeqFps);
	SeqFrames = FMath::Clamp(SeqFrames, 1, 600);
	SeqFps = FMath::Clamp(SeqFps, 10.f, 240.f);
}

void AApexDirector::SetSequenceStep(bool bOn)
{
	// FApp's fixed step had no effect in -game runs (each saved frame advanced the world by its real 0.4 s). The world clamps
	// its own step to these limits, so pinning both makes every frame exactly 1 / SeqFps of game time.
	AWorldSettings* WS = GetWorldSettings();
	if (!WS)
	{
		return;
	}
	if (bOn)
	{
		SeqSavedMinDt = WS->MinUndilatedFrameTime;
		SeqSavedMaxDt = WS->MaxUndilatedFrameTime;
	}
	WS->MinUndilatedFrameTime = bOn ? 1.f / SeqFps : SeqSavedMinDt;
	WS->MaxUndilatedFrameTime = bOn ? 1.f / SeqFps : SeqSavedMaxDt;
}

void AApexDirector::TickSequences()
{
	const float Metres = PlayerLapMetres();
	if (SeqActive == INDEX_NONE)
	{
		for (int32 i = 0; i < Sequences.Num(); ++i)
		{
			FSequence& S = Sequences[i];
			// Metres count only while racing and only when the car crosses the mark, not when it starts beyond it.
			const bool bHit = S.bMetres
				? (bAutoplayAttached || !WantsAutoplay()) && SeqLastMetres >= 0.f && SeqLastMetres < S.At && Metres >= S.At && Metres - SeqLastMetres < 100.f
				: Elapsed >= S.At;
			if (!S.bDone && bHit)
			{
				S.bDone = true;
				SeqActive = i;
				SeqFrame = 0;
				SeqSkip = 8; // let the change of step settle in the temporal history first
				SetSequenceStep(true);
				UE_LOG(LogApex, Display, TEXT("ApexDirector: sequence %d starts (%.0f m, %.1f s): %d frames at %.0f fps"), i, Metres, Elapsed, SeqFrames, SeqFps);
				break;
			}
		}
		SeqLastMetres = Metres;
		return;
	}
	SeqLastMetres = Metres;
	if (SeqSkip > 0)
	{
		--SeqSkip;
		return;
	}
	if (ShotPending())
	{
		return;
	}
	if (SeqFrame >= SeqFrames)
	{
		SetSequenceStep(false);
		UE_LOG(LogApex, Display, TEXT("ApexDirector: sequence %d done"), SeqActive);
		SeqActive = INDEX_NONE;
		return;
	}
	FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("%s_seq%d_%03d.png"), *ShotPrefix, SeqActive, SeqFrame++), /*bShowUI=*/true, /*bAddFilenameSuffix=*/false);
}

bool AApexDirector::ShotPending()
{
	return GIsHighResScreenshot || FScreenshotRequest::IsScreenshotRequested();
}

void AApexDirector::TakeShot(const FString& Name, bool bShowUI)
{
	PerfIgnoreUntil = Elapsed + 0.5f;   // reading the frame back stalls it
	FViewport* VP = GameViewport();
	const FIntPoint Have = VP ? VP->GetSizeXY() : FIntPoint::ZeroValue;
	const FIntPoint Want = WantedShotRes();
	if (VP && Want.X > 0 && Have != Want)
	{
		// The window is not the size asked for: render the view at exactly that size (HighResShot). It renders a few
		// frames at the new size first so TSR / Lumen history settles (r.HighResScreenshotDelay, raised for this).
		if (!GHighResShotUsed)
		{
			GHighResShotUsed = true;
			if (IConsoleVariable* Delay = IConsoleManager::Get().FindConsoleVariable(TEXT("r.HighResScreenshotDelay")))
			{
				Delay->Set(12, ECVF_SetByCode);
			}
		}
		FHighResScreenshotConfig& HRS = GetHighResScreenshotConfig();
		HRS.SetResolution(uint32(Want.X), uint32(Want.Y));
		HRS.SetFilename(FPaths::ConvertRelativePathToFull(FPaths::ScreenShotDir() / Name));
		HRS.SetMaskEnabled(false);
		HRS.SetHDRCapture(false);
		HRS.bDateTimeBasedNaming = false;
		VP->TakeHighResScreenShot();
		UE_LOG(LogApex, Display, TEXT("ApexDirector: screenshot %s (HighResShot %dx%d, viewport %dx%d)"), *Name, Want.X, Want.Y, Have.X, Have.Y);
		return;
	}
	FScreenshotRequest::RequestScreenshot(Name, bShowUI, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogApex, Display, TEXT("ApexDirector: screenshot %s (%dx%d)"), *Name, Have.X, Have.Y);
}

bool AApexDirector::TickLensTest(float RealDt)
{
	struct FPhase
	{
		bool bCar;
		bool bClear;
		const TCHAR* Tag;
	};
	static const FPhase Phases[] = {
		{ false, true,  TEXT("lens_flyer_on") },
		{ false, false, TEXT("lens_flyer_off") },
		{ true,  true,  TEXT("lens_car_on") },
		{ true,  false, TEXT("lens_car_off") },
	};
	constexpr int32 NumPhases = UE_ARRAY_COUNT(Phases);
	UWorld* World = GetWorld();
	AApexWorldLife* Life = AApexWorldLife::Find(World);
	if (!Life || !BeautyCam)
	{
		UE_LOG(LogApex, Warning, TEXT("ApexDirector: lens test skipped (no world life)"));
		return true;
	}
	LensTimer -= RealDt;
	if (LensPhase < 0 || (bLensShotTaken && LensTimer <= 0.f && !ShotPending()))
	{
		if (LensPhase >= 0 && Phases[LensPhase].bClear)
		{
			UE_LOG(LogApex, Display, TEXT("ApexDirector: lens test %s: %d flyer / car updates hidden"), Phases[LensPhase].Tag, Life->GetLensHiddenCount());
		}
		++LensPhase;
		bLensShotTaken = false;
		LensTimer = 2.5f;
		if (LensPhase >= NumPhases)
		{
			Life->ClearLensClearance();
			UE_LOG(LogApex, Display, TEXT("ApexDirector: lens test done, %d flyers / cars restored after the clearance"), Life->GetLensRestoredCount());
			return true;
		}
		if (!Phases[LensPhase].bClear)
		{
			Life->ClearLensClearance();
		}
	}
	const FPhase& Ph = Phases[LensPhase];
	FVector Subject;
	FVector Dir;
	if (!Life->GetLensTestSubject(Ph.bCar, 0, Subject, Dir))
	{
		UE_LOG(LogApex, Warning, TEXT("ApexDirector: lens test %s: no subject"), Ph.Tag);
		bLensShotTaken = true;
		LensTimer = 0.f;
		return false;
	}
	// Chase the subject every frame from 9 m behind, so it stays inside the 15 m lens radius for the whole phase.
	Dir.Z = 0.f;
	Dir = Dir.GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
	const FVector Right = FVector::CrossProduct(FVector::UpVector, Dir);
	const FVector Cam = Subject - Dir * 900.f + Right * 250.f + FVector::UpVector * (Ph.bCar ? 150.f : 120.f);
	const FVector Look = Subject + Dir * 300.f;
	BeautyCam->GetCameraComponent()->SetFieldOfView(70.f);
	BeautyCam->SetActorLocationAndRotation(Cam, (Look - Cam).Rotation());
	if (Ph.bClear)
	{
		Life->SetLensClearance(Cam, Look, 1500.f, 500.f);
	}
	if (!bLensShotTaken && LensTimer <= 0.f)
	{
		const FString Name = FString::Printf(TEXT("%s_%s.png"), *ShotPrefix, Ph.Tag);
		TakeShot(Name, /*bShowUI=*/false);
		UE_LOG(LogApex, Display, TEXT("ApexDirector: lens test %s: subject at %s, %.1f m from the lens"), Ph.Tag, *Subject.ToString(),
			FVector::Dist(Subject, Cam) / 100.f);
		bLensShotTaken = true;
		LensTimer = 0.8f;
	}
	return false;
}

void AApexDirector::TickBeauty(float RealDt)
{
	if (bBeautyDone)
	{
		return;
	}
	UWorld* World = GetWorld();
	APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
	TActorIterator<AApexTrack> TrackIt(World);
	AApexTrack* Track = TrackIt ? *TrackIt : nullptr;
	// Give the world a few seconds to build and Lumen / TSR to converge on the first frame.
	if (!PC || !Track || !Track->GetLayout() || Elapsed < 5.f)
	{
		return;
	}
	const bool bCanyon = Track->GetLayout()->Id == FName(TEXT("solar_canyon"));
	const FBeautyCam* Cams = bCanyon ? CanyonCams : HarborCams;
	const int32 NumCams = bCanyon ? UE_ARRAY_COUNT(CanyonCams) : UE_ARRAY_COUNT(HarborCams);

	if (!BeautyCam)
	{
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		BeautyCam = World->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform::Identity, P);
		if (!BeautyCam)
		{
			bBeautyDone = true;
			return;
		}
		BeautyCam->GetCameraComponent()->SetFieldOfView(80.f);
		BeautyCam->GetCameraComponent()->bConstrainAspectRatio = false;
		if (PC->MyHUD)
		{
			PC->MyHUD->bShowHUD = false;
		}
		// Engine warnings (e.g. the sky-dome coverage notice) are drawn on screen; keep them out of the shots.
		PC->ConsoleCommand(TEXT("DisableAllScreenMessages"));
		if (FParse::Param(FCommandLine::Get(), TEXT("ApexBeautyProbe")))
		{
			for (TActorIterator<AApexScenery> It(World); It; ++It)
			{
				const FApexWorldAnchors& A = It->GetAnchors();
				UE_LOG(LogApex, Display, TEXT("ApexDirector: probe anchors: landmark %s (height %.0f m), sky stage %s .. %s"), *A.LandmarkLocation.ToString(),
					A.LandmarkHeight / 100.f, *A.SkyStageBox.Min.ToString(), *A.SkyStageBox.Max.ToString());
			}
		}
		BeautyIndex = -1;
		BeautyTimer = 0.f;
		GBeautyCar = FBeautyCarState();
	}

	// Freeze the player car so it can be posed in each shot (preview mode: no physics, input or camera).
	if (!GBeautyCar.bPrepared)
	{
		GBeautyCar.bPrepared = true;
		AApexRaceGameMode* GM = AApexRaceGameMode::Get(this);
		AApexVehicle* Car = GM ? GM->GetPlayerVehicle() : nullptr;
		if (!Car)
		{
			for (TActorIterator<AApexVehicle> It(World); It; ++It)
			{
				if (It->IsPlayerCar())
				{
					Car = *It;
					break;
				}
			}
		}
		if (Car)
		{
			Car->SetPreviewMode(true);
			// Ride height: actor origin above the lowest point of the car's meshes (wheels at rest), measured upright.
			const FTransform Saved = Car->GetActorTransform();
			Car->SetActorRotation(FRotator::ZeroRotator, ETeleportType::TeleportPhysics);
			TInlineComponentArray<UStaticMeshComponent*> Meshes(Car);
			for (UStaticMeshComponent* M : Meshes)
			{
				if (M && M->IsRegistered() && M->IsVisible() && M->GetStaticMesh())
				{
					M->UpdateBounds();
					const FBox MB = M->Bounds.GetBox();
					UE_LOG(LogApex, Verbose, TEXT("ApexDirector: beauty car part %s (%s) z %.0f..%.0f"), *M->GetName(), *M->GetStaticMesh()->GetName(), MB.Min.Z, MB.Max.Z);
					// Ignore FX helpers (exhaust smoke sphere, heat shimmer card) and anything taller than a car.
					if (!M->GetName().StartsWith(TEXT("FX_")) && MB.GetSize().Z < 250.f)
					{
						GBeautyCar.LocalBox += MB.ShiftBy(-Car->GetActorLocation());
					}
				}
			}
			GBeautyCar.RideOffsetCm = FMath::Clamp(ApexCarStance::TyreBottom(Car, -Car->GetGroundLocalZ()) - 0.4f, 0.f, 150.f);
			Car->SetActorTransform(Saved, false, nullptr, ETeleportType::TeleportPhysics);
			GBeautyCar.Car = Car;
			UE_LOG(LogApex, Display, TEXT("ApexDirector: beauty car %s, ride offset %.1f cm"), *Car->GetName(), GBeautyCar.RideOffsetCm);
		}
	}

	if (bInLensTest)
	{
		if (PC->GetViewTarget() != BeautyCam)
		{
			PC->SetViewTarget(BeautyCam);
		}
		if (TickLensTest(RealDt))
		{
			bBeautyDone = true;
			UE_LOG(LogApex, Display, TEXT("ApexDirector: beauty shots done"));
			PC->ConsoleCommand(TEXT("quit"));
		}
		return;
	}

	BeautyTimer -= RealDt;
	if (BeautyIndex < 0 || (bBeautyShotTaken && BeautyTimer <= 0.f && !ShotPending()))
	{
		++BeautyIndex;
		while (BeautyIndex < NumCams && !BeautyCamWanted(Cams[BeautyIndex].Name))
		{
			++BeautyIndex;
		}
		bBeautyShotTaken = false;
		if (BeautyIndex >= NumCams)
		{
			UnhideBlockers(World);
			if (bLensTest)
			{
				bInLensTest = true;
				if (AApexVehicle* Parked = GBeautyCar.Car.Get())
				{
					const FTransform T = Track->GetRoadTransform(0, -900.f, 0.f);
					Parked->SetActorLocationAndRotation(T.GetLocation() + T.GetRotation().GetUpVector() * GBeautyCar.RideOffsetCm, T.GetRotation(),
						false, nullptr, ETeleportType::TeleportPhysics);
				}
				return;
			}
			bBeautyDone = true;
			UE_LOG(LogApex, Display, TEXT("ApexDirector: beauty shots done"));
			PC->ConsoleCommand(TEXT("quit"));
			return;
		}
		UnhideBlockers(World);
		const FBeautyCam& C = Cams[BeautyIndex];
		FVector Loc, Look;
		AApexVehicle* Car = GBeautyCar.Car.Get();
		if (C.Road == -1)
		{
			const FBox2D B = Track->GetRoad(0).Bounds;
			const FVector2D Ctr = B.GetCenter();
			const float Span = FMath::Max(B.GetSize().X, B.GetSize().Y);
			const float Z = Track->GetTransformAtDistance(0.f).GetLocation().Z;
			Look = FVector(Ctr.X, Ctr.Y, Z);
			Loc = Look + FVector(0.f, -Span * 0.55f, 35000.f);
		}
		else if (C.Road == -2)
		{
			Loc = FVector(C.Cam.OffM, C.Cam.LatM, C.Cam.HM) * 100.f;
			Look = FVector(C.Look.OffM, C.Look.LatM, C.Look.HM) * 100.f;
		}
		else
		{
			const int32 Road = FMath::Clamp(C.Road, 0, Track->GetNumRoads() - 1);
			const TArray<float>& CD = Track->GetRoad(Road).ControlDistances;
			const float Base = CD.IsValidIndex(C.Point) ? CD[C.Point] : 0.f;
			Loc = RoadPoint(Track, Road, Base, C.Cam);
			Look = RoadPoint(Track, Road, Base, C.Look);
			if (Car && C.Car.bShow)
			{
				FQuat RoadRot;
				const FRoadPos CarAt = { C.Car.OffM, C.Car.LatM, C.Car.HM };
				const FVector Wheels = RoadPoint(Track, Road, Base, CarAt, &RoadRot);
				const FQuat Rot = RoadRot * FQuat(FRotator(C.Car.PitchDeg, C.Car.YawDeg, C.Car.RollDeg));
				// Roll about the car's centre, not its wheels: lift the origin along the car's own up axis.
				const FVector Centre = Wheels + RoadRot.GetUpVector() * GBeautyCar.RideOffsetCm;
				Car->SetActorLocationAndRotation(Centre, Rot, false, nullptr, ETeleportType::TeleportPhysics);
				UE_LOG(LogApex, Display, TEXT("ApexDirector: beauty %s: car %.1f m from the camera, %s"), C.Name, FVector::Dist(Loc, Centre) / 100.f,
					*CarFraming(Loc, (Look - Loc).Rotation(), C.FovDeg, Car->GetActorTransform(), GBeautyCar.LocalBox));
				LogBlocker(World, Loc, Centre, Car, TEXT("car"), C.Name);
			}
		}
		if (Car && !C.Car.bShow)
		{
			// Park the car out of shot (under the start) so a frozen car never sits in an aerial or a wide.
			const FTransform T = Track->GetRoadTransform(0, -900.f, 0.f);
			Car->SetActorLocationAndRotation(T.GetLocation() + T.GetRotation().GetUpVector() * GBeautyCar.RideOffsetCm, T.GetRotation(), false, nullptr, ETeleportType::TeleportPhysics);
		}
		LogBlocker(World, Loc, Look, Car, TEXT("look target"), C.Name);
		LogContainers(World, Loc, C.Name);
		BeautyCam->GetCameraComponent()->SetFieldOfView(C.FovDeg);
		BeautyCam->SetActorLocationAndRotation(Loc, (Look - Loc).Rotation());
		// Settle: TSR history, Lumen surface cache, VSM pages. The first shot also waits out shader / texture warm-up.
		BeautyTimer = GBeautyCar.bFirstShot ? 6.f : BeautySettleSeconds;
		GBeautyCar.bFirstShot = false;
		GBeautyCar.bStreamed = false;
	}

	if (!bBeautyShotTaken && BeautyIndex >= 0 && BeautyIndex < NumCams)
	{
		HideBlockers(World, BeautyCam->GetActorLocation(), GBeautyCar.Car.Get(), Cams[BeautyIndex].Car.bShow && Cams[BeautyIndex].Road >= 0);
		if (BeautyTimer <= 0.f && ShadersBusy() && GBeautyCar.ShaderWait < 60.f)
		{
			GBeautyCar.ShaderWait += RealDt;
			BeautyTimer = 0.1f;
		}
	}

	// Re-assert every tick: the pre-race orbit and the vehicle camera both try to take the view.
	if (PC->GetViewTarget() != BeautyCam)
	{
		PC->SetViewTarget(BeautyCam);
	}

	if (!bBeautyShotTaken && BeautyTimer <= 0.f && !GBeautyCar.bStreamed)
	{
		// Finish texture / mesh streaming for the new view before the shot (blocks up to 3 s; beauty mode only).
		IStreamingManager::Get().StreamAllResources(3.f);
		GBeautyCar.bStreamed = true;
		BeautyTimer = 0.25f;   // a few frames to render with the full mips
	}
	if (!bBeautyShotTaken && BeautyTimer <= 0.f)
	{
		const bool bCanyonId = bCanyon;
		const FString Name = FString::Printf(TEXT("%s_%s_%02d_%s.png"), *ShotPrefix, bCanyonId ? TEXT("solar_canyon") : TEXT("neon_harbor"),
			BeautyIndex + 1, Cams[BeautyIndex].Name);
		TakeShot(Name, /*bShowUI=*/false);
		UE_LOG(LogApex, Display, TEXT("ApexDirector: beauty %s"), *Name);
		if (FParse::Param(FCommandLine::Get(), TEXT("ApexBeautyProbe")))
		{
			if (const AApexWorldLife* Life = AApexWorldLife::Find(World))
			{
				Life->LogLightPool(BeautyCam->GetActorLocation(), Cams[BeautyIndex].Name);
			}
		}
		bBeautyShotTaken = true;
		BeautyTimer = 0.6f;
	}
}

float AApexDirector::PlayerLapMetres() const
{
	const AApexRaceGameMode* GM = AApexRaceGameMode::Get(this);
	const AApexVehicle* Car = GM ? GM->GetPlayerVehicle() : nullptr;
	const AApexTrack* Track = AApexTrack::Get(this);
	if (!Car || !Track || !Track->IsBuilt())
	{
		return -1.f;
	}
	return Track->GetDistanceAlongTrack(Car->GetActorLocation()) / 100.f;
}

void AApexDirector::TickPerf(float RealDt)
{
	// Skip the first seconds of a map (shader/PSO warm-up, world build hitch).
	if (Elapsed < 6.f)
	{
		return;
	}
	if (!bPerfStarted)
	{
		bPerfStarted = true;
		PerfWindowStartS = Elapsed;
		PerfWindowStartM = PlayerLapMetres();
		LoadSweep();
	}
	// One GPU pass breakdown into the log at 30 s, and up to three more on slow frames (ProfileGPU dumps
	// per-pass timings), spaced 8 s apart so each catches a different stretch of the lap. Not during a sweep:
	// the dump itself is a long frame.
	// -ApexPerfNoDump: no ProfileGPU at all, for pass/fail runs.
	static const bool bNoDump = FParse::Param(FCommandLine::Get(), TEXT("ApexPerfNoDump"));
	const bool bSlowFrame = !bNoDump && SweepVariants.Num() == 0 && RealDt > 0.033f && PerfSpikeProfiles < 3 && Elapsed - LastSpikeProfileTime > 8.f && Elapsed > 10.f;
	if ((!bNoDump && SweepVariants.Num() == 0 && Elapsed >= 30.f && Elapsed - RealDt < 30.f) || bSlowFrame)
	{
		if (bSlowFrame)
		{
			++PerfSpikeProfiles;
			LastSpikeProfileTime = Elapsed;
			UE_LOG(LogApex, Log, TEXT("ApexPerf: slow frame %.1f ms at %.1f s (%.0f m), dumping ProfileGPU"), RealDt * 1000.f, Elapsed, PlayerLapMetres());
		}
		if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
		{
			PC->ConsoleCommand(TEXT("r.ProfileGPU.ShowUI 0"));
			PC->ConsoleCommand(TEXT("ProfileGPU"));
			PerfIgnoreUntil = Elapsed + 0.5f;   // the dump is a long frame of its own
		}
	}
	// The GPU number everyone reads is the whole GPU frame: MetalFX has its own command buffer and is not in
	// RHIGetGPUFrameCycles. The render number includes waiting for the GPU; take real render-thread cost from a trace.
	const float GpuTotalMs = float(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles())) + ApexUpscaler::LastGpuMs();
	if (Elapsed < PerfIgnoreUntil)
	{
		return;   // just after a ProfileGPU dump or a screenshot: the test harness's own cost
	}
	if (RealDt > 0.1f)
	{
		UE_LOG(LogApex, Display, TEXT("ApexPerf: hitch %.0f ms at %.1f s (%.0f m) | game %.1f render %.1f gpu %.1f | shader jobs %d"),
			RealDt * 1000.f, Elapsed, PlayerLapMetres(), FPlatformTime::ToMilliseconds(GGameThreadTime), FPlatformTime::ToMilliseconds(GRenderThreadTime),
			GpuTotalMs, GShaderCompilingManager ? GShaderCompilingManager->GetNumRemainingJobs() : 0);
	}
	PerfFrameMs.Add(RealDt * 1000.f);
	PerfAllFrameMs.Add(RealDt * 1000.f);
	PerfGameMs.Add(float(FPlatformTime::ToMilliseconds(GGameThreadTime)));
	PerfRenderMs.Add(float(FPlatformTime::ToMilliseconds(GRenderThreadTime)));
	PerfGpuMs.Add(GpuTotalMs);
	PerfAllGpuMs.Add(GpuTotalMs);
	{
		FIntPoint RenderSize, OutputSize;
		ApexVideo::CurrentSizes(RenderSize, OutputSize);
		++PerfLines.FindOrAdd(RenderSize.Y);
	}
	TickSweep(RealDt);
	TickPerfAB(RealDt, GpuTotalMs);
	PerfWindow += RealDt;
	if (PerfWindow < 5.f)
	{
		return;
	}
	auto Stats = [](TArray<float>& V, float& OutAvg, float& OutP95)
	{
		OutAvg = 0.f;
		for (const float X : V)
		{
			OutAvg += X;
		}
		OutAvg /= FMath::Max(1, V.Num());
		V.Sort();
		OutP95 = V.Num() ? V[FMath::Min(V.Num() - 1, int32(V.Num() * 0.95f))] : 0.f;
	};
	float FA, FP, GA, GP, RA, RP, UA, UP;
	Stats(PerfFrameMs, FA, FP);   // sorts PerfFrameMs
	const float F99 = PerfFrameMs.Num() ? PerfFrameMs[FMath::Min(PerfFrameMs.Num() - 1, int32(PerfFrameMs.Num() * 0.99f))] : 0.f;
	const float FMax = PerfFrameMs.Num() ? PerfFrameMs.Last() : 0.f;
	Stats(PerfGameMs, GA, GP);
	Stats(PerfRenderMs, RA, RP);
	Stats(PerfGpuMs, UA, UP);
	const float EndM = PlayerLapMetres();
	UE_LOG(LogApex, Display, TEXT("ApexPerf: %d frames | frame %.1f ms avg (%.0f fps) p95 %.1f p99 %.1f max %.1f | game %.1f/%.1f | render %.1f/%.1f | gpu %.1f/%.1f | t %.0f s | %.0f-%.0f m"),
		PerfFrameMs.Num(), FA, 1000.f / FMath::Max(FA, 0.01f), FP, F99, FMax, GA, GP, RA, RP, UA, UP, PerfWindowStartS, PerfWindowStartM, EndM);
	PerfWindows.Add({PerfWindowStartS, FA, F99, FMax, UA, PerfWindowStartM, EndM});
	PerfWindowStartS = Elapsed;
	PerfWindowStartM = EndM;
	PerfFrameMs.Reset();
	PerfGameMs.Reset();
	PerfRenderMs.Reset();
	PerfGpuMs.Reset();
	PerfWindow = 0.f;
}

void AApexDirector::LogPerfSummary()
{
	if (bPerfSummaryLogged || PerfAllFrameMs.Num() == 0)
	{
		return;
	}
	bPerfSummaryLogged = true;
	TArray<float> V = PerfAllFrameMs;
	double Sum = 0.0;
	for (const float X : V)
	{
		Sum += X;
	}
	const float Avg = float(Sum / V.Num());
	V.Sort();
	// 1% low = average frame time of the slowest 1% of frames, as fps.
	const int32 Worst = FMath::Max(1, V.Num() / 100);
	double WorstSum = 0.0;
	for (int32 i = V.Num() - Worst; i < V.Num(); ++i)
	{
		WorstSum += V[i];
	}
	const float WorstAvg = float(WorstSum / Worst);
	const float P99 = V[FMath::Min(V.Num() - 1, int32(V.Num() * 0.99f))];
	int32 Over33 = 0, Over50 = 0, Over100 = 0;
	for (const float X : V)
	{
		Over33 += X > 33.4f ? 1 : 0;
		Over50 += X > 50.f ? 1 : 0;
		Over100 += X > 100.f ? 1 : 0;
	}
	UE_LOG(LogApex, Display, TEXT("ApexPerf: SUMMARY %d frames | avg %.2f ms (%.1f fps) | 1%% low %.1f fps (worst 1%% avg %.1f ms) | p99 %.1f ms (%.1f fps) | max %.0f ms | >33ms %d >50ms %d >100ms %d"),
		V.Num(), Avg, 1000.f / Avg, 1000.f / WorstAvg, WorstAvg, P99, 1000.f / P99, V.Last(), Over33, Over50, Over100);
	// Other apps share this GPU, so the average says more about them than about the game. The best quartile is the
	// number to compare between runs; a best quartile far under the median means the run was contended.
	TArray<float> G = PerfAllGpuMs;
	G.Sort();
	FIntPoint RenderSize, OutputSize;
	ApexVideo::CurrentSizes(RenderSize, OutputSize);
	auto Q = [](const TArray<float>& A, float F) { return A.Num() ? A[FMath::Min(A.Num() - 1, int32(A.Num() * F))] : 0.f; };
	UE_LOG(LogApex, Display, TEXT("ApexPerf: SUMMARY gpu+upscaler p25 %.2f p50 %.2f p95 %.2f ms | frame p25 %.2f p50 %.2f p95 %.2f ms | 3D %dx%d -> %dx%d"),
		Q(G, 0.25f), Q(G, 0.5f), Q(G, 0.95f), Q(V, 0.25f), Q(V, 0.5f), Q(V, 0.95f), RenderSize.X, RenderSize.Y, OutputSize.X, OutputSize.Y);
	// How long the race was shaded at each size: with dynamic resolution the last size alone says little.
	FString Sizes;
	PerfLines.KeySort(TGreater<int32>());
	for (const TPair<int32, int32>& L : PerfLines) { Sizes += FString::Printf(TEXT(" %d: %.0f%%"), L.Key, 100.f * L.Value / V.Num()); }
	UE_LOG(LogApex, Display, TEXT("ApexPerf: SUMMARY lines shaded%s"), *Sizes);
	if (bPerfAB)
	{
		LogPerfAB();
	}
	TArray<FPerfWindow> W = PerfWindows;
	W.Sort([](const FPerfWindow& A, const FPerfWindow& B) { return A.AvgMs > B.AvgMs; });
	for (int32 i = 0; i < FMath::Min(3, W.Num()); ++i)
	{
		UE_LOG(LogApex, Display, TEXT("ApexPerf: SUMMARY worst window %d: t %.0f s, %.0f-%.0f m | avg %.1f ms (%.0f fps) p99 %.1f max %.1f gpu %.1f"),
			i + 1, W[i].StartS, W[i].StartM, W[i].EndM, W[i].AvgMs, 1000.f / FMath::Max(W[i].AvgMs, 0.01f), W[i].P99Ms, W[i].MaxMs, W[i].GpuMs);
	}
}

void AApexDirector::LoadSweep()
{
	FString Path;
	if (FParse::Value(FCommandLine::Get(), TEXT("ApexPerfAB="), Path))
	{
		bPerfAB = true;
	}
	else if (!FParse::Value(FCommandLine::Get(), TEXT("ApexPerfSweep="), Path))
	{
		return;
	}
	TArray<FString> Lines;
	if (!FFileHelper::LoadFileToStringArray(Lines, *Path))
	{
		UE_LOG(LogApex, Warning, TEXT("ApexPerfSweep: cannot read %s"), *Path);
		return;
	}
	for (const FString& Line : Lines)
	{
		const FString Trimmed = Line.TrimStartAndEnd();
		if (Trimmed.IsEmpty() || Trimmed.StartsWith(TEXT("#")))
		{
			continue;
		}
		TArray<FString> Parts;
		Trimmed.ParseIntoArray(Parts, TEXT("|"), /*InCullEmpty=*/false);
		if (Parts.Num() < 3)
		{
			continue;
		}
		FSweepVariant Var;
		Var.Label = Parts[0].TrimStartAndEnd();
		auto Split = [](const FString& In, TArray<FString>& Out)
		{
			TArray<FString> Cmds;
			In.ParseIntoArray(Cmds, TEXT(";"), /*InCullEmpty=*/true);
			for (const FString& C : Cmds)
			{
				const FString T = C.TrimStartAndEnd();
				if (!T.IsEmpty())
				{
					Out.Add(T);
				}
			}
		};
		Split(Parts[1], Var.Apply);
		Split(Parts[2], Var.Undo);
		if (Parts.Num() > 3 && !Parts[3].TrimStartAndEnd().IsEmpty())
		{
			Var.BlockFrames = FMath::Clamp(FCString::Atoi(*Parts[3]), 8, 240);
		}
		SweepVariants.Add(MoveTemp(Var));
	}
	if (bPerfAB)
	{
		// The null line changes nothing. If it does not read zero, the run was too disturbed to judge the others.
		FSweepVariant Null;
		Null.Label = TEXT("null");
		SweepVariants.Insert(MoveTemp(Null), 0);
	}
	UE_LOG(LogApex, Display, TEXT("ApexPerfSweep: %d variants from %s"), SweepVariants.Num(), *Path);
}

// Interleaved A-B-B-A comparison: blocks of a few frames, so both sides see the same metres of road and the same load from
// other apps, and any steady drift cancels inside each group of four. The first half of a block is dropped (the GPU
// counter runs a few frames late). One paired difference per group; the summary gives the median and its 95% interval.
void AApexDirector::TickPerfAB(float RealDt, float GpuTotalMs)
{
	if (!bPerfAB || SweepVariants.Num() == 0 || Elapsed < 15.f)
	{
		return;
	}
	FSweepVariant& Var = SweepVariants[ABLine];
	if (ABFrame == 0 && ABBlock == 0 && ABSamples[0].Num() == 0)
	{
		ABValue.Init(0.f, 8);
	}
	if (++ABFrame > Var.BlockFrames / 2)
	{
		ABSamples[0].Add(GpuTotalMs);
		ABSamples[1].Add(RealDt * 1000.f);
		ABSamples[2].Add(float(FPlatformTime::ToMilliseconds(GRHIThreadTime)));
		ABSamples[3].Add(float(FPlatformTime::ToMilliseconds(GGameThreadTime)));   // already without its waits
	}
	if (ABFrame < Var.BlockFrames)
	{
		return;
	}
	const int32 Side = (ABBlock == 1 || ABBlock == 2) ? 1 : 0;   // A B B A
	for (int32 m = 0; m < 4; ++m)
	{
		ABSamples[m].Sort();
		const float BlockValue = ABSamples[m][ABSamples[m].Num() / 4];
		ABValue[Side * 4 + m] += 0.5f * BlockValue;
		if (m == 0)
		{
			ABBlockGpu[ABBlock] = BlockValue;
		}
		ABSamples[m].Reset();
	}
	ABFrame = 0;
	++ABBlock;
	if (ABBlock == 1)
	{
		SweepAutoUndo.Reset();
		if (Var.Undo.Num() == 0)
		{
			for (const FString& C : Var.Apply)
			{
				FString Name, Rest;
				const IConsoleVariable* CVar = C.Split(TEXT(" "), &Name, &Rest) ? IConsoleManager::Get().FindConsoleVariable(*Name) : nullptr;
				if (CVar)
				{
					SweepAutoUndo.Add(Name + TEXT(" ") + CVar->GetString());
				}
				else if (Var.Diff[0].Num() == 0)
				{
					UE_LOG(LogApex, Warning, TEXT("ApexPerfAB: [%s] \"%s\" is not a console variable and has no undo"), *Var.Label, *C);
				}
			}
		}
		RunCommands(Var.Apply);
	}
	else if (ABBlock == 3)
	{
		RunCommands(Var.Undo.Num() ? Var.Undo : SweepAutoUndo);
	}
	else if (ABBlock == 4)
	{
		// The two blocks of one side saw the same settings. If they disagree, something outside the game moved.
		auto Agree = [](float X, float Y) { return FMath::Abs(X - Y) < 0.12f * FMath::Min(X, Y); };
		if (Agree(ABBlockGpu[0], ABBlockGpu[3]) && Agree(ABBlockGpu[1], ABBlockGpu[2]))
		{
			for (int32 m = 0; m < 4; ++m)
			{
				Var.Diff[m].Add(ABValue[4 + m] - ABValue[m]);
			}
			Var.BaseGpu.Add(ABValue[0]);
		}
		else
		{
			++Var.Rejected;
		}
		ABValue.Init(0.f, 8);
		ABBlock = 0;
		ABLine = (ABLine + 1) % SweepVariants.Num();
	}
}

void AApexDirector::LogPerfAB()
{
	auto Median = [](TArray<float>& V) { V.Sort(); return V.Num() ? V[V.Num() / 2] : 0.f; };
	for (FSweepVariant& Var : SweepVariants)
	{
		const int32 N = Var.Diff[0].Num();
		if (N < 4)
		{
			UE_LOG(LogApex, Display, TEXT("ApexPerfAB: [%s] only %d groups, no result"), *Var.Label, N);
			continue;
		}
		static const TCHAR* Names[4] = { TEXT("gpu"), TEXT("frame"), TEXT("rhi"), TEXT("game") };
		FString Line;
		for (int32 m = 0; m < 4; ++m)
		{
			FRandomStream Rng(1234 + m);
			TArray<float> Boot, Pick;
			for (int32 b = 0; b < 600; ++b)
			{
				Pick.Reset();
				for (int32 i = 0; i < N; ++i)
				{
					Pick.Add(Var.Diff[m][Rng.RandHelper(N)]);
				}
				Boot.Add(Median(Pick));
			}
			Boot.Sort();
			TArray<float> D = Var.Diff[m];
			Line += FString::Printf(TEXT(" | %s %+.2f [%+.2f %+.2f]"), Names[m], Median(D), Boot[15], Boot[584]);
		}
		UE_LOG(LogApex, Display, TEXT("ApexPerfAB: RESULT [%s]%s | base gpu %.2f | %d groups of 4x%d frames, %d thrown out"), *Var.Label, *Line, Median(Var.BaseGpu), N, Var.BlockFrames, Var.Rejected);
	}
}

void AApexDirector::RunCommands(const TArray<FString>& Cmds)
{
	APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
	for (const FString& C : Cmds)
	{
		if (PC)
		{
			PC->ConsoleCommand(C);
		}
		else if (GEngine)
		{
			GEngine->Exec(GetWorld(), *C);
		}
	}
}

void AApexDirector::TickSweep(float RealDt)
{
	if (bPerfAB || SweepVariants.Num() == 0 || Elapsed < 15.f)
	{
		return;
	}
	constexpr float SlotSeconds = 3.f;
	constexpr float SettleSeconds = 0.75f;
	if (SweepSlot < 0)
	{
		SweepSlot = 0;
		SweepSlotTime = 0.f;
	}
	SweepSlotTime += RealDt;
	if (SweepSlotTime > SettleSeconds)
	{
		SweepGpu.Add(float(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles())) + ApexUpscaler::LastGpuMs());
		SweepFrame.Add(RealDt * 1000.f);
	}
	if (SweepSlotTime < SlotSeconds)
	{
		return;
	}
	// Best quartile, not the mean: other apps' GPU bursts only ever add time.
	SweepGpu.Sort();
	SweepFrame.Sort();
	const float Gpu = SweepGpu.Num() ? SweepGpu[SweepGpu.Num() / 4] : 0.f;
	const float Frame = SweepFrame.Num() ? SweepFrame[SweepFrame.Num() / 4] : 0.f;
	const bool bBaseline = (SweepSlot % 2) == 0;
	const int32 VarIndex = (SweepSlot / 2) % SweepVariants.Num();
	if (bBaseline)
	{
		if (SweepPendingVariant >= 0 && SweepPrevBaseGpu > 0.f)
		{
			const float BaseGpu = 0.5f * (SweepPrevBaseGpu + Gpu);
			const float BaseFrame = 0.5f * (SweepPrevBaseFrame + Frame);
			UE_LOG(LogApex, Display, TEXT("ApexPerfSweep: [%s] dGPU %+.2f ms dFrame %+.2f ms | base gpu %.2f frame %.2f | var gpu %.2f frame %.2f | %.0f m"),
				*SweepVariants[SweepPendingVariant].Label, SweepPendingGpu - BaseGpu, SweepPendingFrame - BaseFrame, BaseGpu, BaseFrame,
				SweepPendingGpu, SweepPendingFrame, SweepPendingM);
		}
		SweepPrevBaseGpu = Gpu;
		SweepPrevBaseFrame = Frame;
		SweepPendingVariant = -1;
		// Next slot runs this variant.
		const FSweepVariant& Var = SweepVariants[VarIndex];
		SweepAutoUndo.Reset();
		if (Var.Undo.Num() == 0)
		{
			for (const FString& C : Var.Apply)
			{
				FString Name;
				FString Rest;
				if (!C.Split(TEXT(" "), &Name, &Rest))
				{
					continue;
				}
				if (const IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(*Name))
				{
					SweepAutoUndo.Add(Name + TEXT(" ") + CVar->GetString());
				}
			}
		}
		RunCommands(Var.Apply);
		if (SweepSlot < 2 * SweepVariants.Num())
		{
			UE_LOG(LogApex, Display, TEXT("ApexPerfSweep: variant [%s] applies \"%s\", restores \"%s\""), *Var.Label,
				*FString::Join(Var.Apply, TEXT("; ")), *FString::Join(Var.Undo.Num() ? Var.Undo : SweepAutoUndo, TEXT("; ")));
		}
	}
	else
	{
		SweepPendingVariant = VarIndex;
		SweepPendingGpu = Gpu;
		SweepPendingFrame = Frame;
		SweepPendingM = PlayerLapMetres();
		RunCommands(SweepVariants[VarIndex].Undo.Num() ? SweepVariants[VarIndex].Undo : SweepAutoUndo);
	}
	++SweepSlot;
	SweepSlotTime = 0.f;
	SweepGpu.Reset();
	SweepFrame.Reset();
}
