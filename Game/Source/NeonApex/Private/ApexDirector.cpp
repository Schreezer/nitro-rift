#include "ApexDirector.h"
#include "ApexTypes.h"
#include "ApexCatalog.h"
#include "ApexGameInstance.h"
#include "ApexRaceGameMode.h"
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
#include "Camera/CameraActor.h"
#include "ContentStreaming.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/HUD.h"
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
#include "ShaderCompiler.h"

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

	const FBeautyCam HarborCams[] = {
		// Low behind-left of the car on the grid, START gantry over it.
		{ TEXT("grid"),       0,  0, 62.f, { -30.f,  -5.f,   0.55f }, {  25.f,  -1.f,  4.f }, { true, -21.f, -2.5f, 0.f,   0.f,  0.f,   0.f } },
		// Long lens down the neon boulevard toward the start gantry, car in the foreground.
		{ TEXT("boulevard"),  0, 62, 32.f, {   0.f,   3.f,   0.9f }, { 570.f,   0.f,  6.f }, { true,  24.f, -1.5f, 0.f,   0.f,  0.f,   0.f } },
		{ TEXT("expressway"), 0,  5, 70.f, {  -6.f,  -5.f,   0.8f }, { 100.f,   0.f,  8.f }, { true,   4.f, -2.5f, 0.f,   0.f,  0.f,   0.f } },
		// Low on the bridge deck behind the car, pylons framing the jump.
		{ TEXT("jump_appr"),  0, 10, 65.f, { -80.f,  -6.f,   0.6f }, {  20.f,   0.f,  7.f }, { true, -64.f, -2.f,  0.f,   0.f,  0.f,   0.f } },
		// From over the bay, level with the deck: the car mid-gap against the downtown towers.
		{ TEXT("midair"),     0, 10, 40.f, {  62.f, -28.f,   3.f  }, {  30.f,   0.f,  8.f }, { true,  32.f,  0.f,  8.f,   0.f, -3.f,   0.f } },
		{ TEXT("fork"),       0, 17, 60.f, { -52.f,  -1.f,   0.6f }, {  40.f,  -4.f,  3.f }, { true, -41.f, -3.f,  0.f,  -4.f,  0.f,   0.f } },
		// Past the kicker, looking down the container yard with the car ahead. (A scenery building box sits over the
		// shortcut road just before the kicker, so the old approach angle stared into it.)
		{ TEXT("yard"),       1,  4, 55.f, {  38.f,   3.f,   5.f  }, { 140.f,   0.f,  4.f }, { true,  56.f, -1.f,  0.f,   0.f,  0.f,   0.f } },
		// Low across the road: the car mid-roll off the twisted ramp.
		{ TEXT("roll"),       0, 24, 60.f, { -10.f,  -7.f,   0.8f }, {  12.f,   3.f,  4.f }, { true,  11.f,  5.f,  4.2f,  0.f,  4.f, 115.f } },
		{ TEXT("tunnel"),     0, 38, 60.f, { -40.f,   6.f,   0.7f }, {  60.f,   0.f,  1.f }, { true, -22.f,  2.5f, 0.f,   0.f,  0.f,   0.f } },
		// From outside the hairpin apex, raised: the car drifting past the neon market.
		{ TEXT("hairpin"),    0, 52, 60.f, {   5.f, -15.f,   4.5f }, {  -8.f,   6.f,  3.f }, { true,  -8.f, -2.f,  0.f,  30.f,  0.f,  -2.f } },
		// Street level at the right kerb: storefronts and blade signs down the boulevard, the car passing.
		{ TEXT("sidewalk"),   0, 63, 58.f, {   0.f,   9.5f,  1.1f }, {  60.f,  16.f,  4.5f}, { true,  17.f,  4.f,  0.f,   0.f,  0.f,   0.f } },
		// Over the east bay: the jump bridge in front, the layered downtown across the water.
		{ TEXT("aerial"),    -2,  0, 60.f, { 1100.f, 600.f, 200.f }, { 150.f, 150.f,  0.f }, NoCar },
	};
	const FBeautyCam CanyonCams[] = {
		// Ahead of the grid looking back into the low sun: the car backlit under the start gantry.
		{ TEXT("grid"),        0,  0, 65.f, {   28.f,   1.5f, 0.8f }, {  -20.f,  0.f, 3.f }, { true,  16.f, -1.5f, 0.f,  0.f,  0.f,    0.f } },
		{ TEXT("sweeper"),     0,  5, 70.f, {   -2.f,   5.f,  1.f  }, {   90.f,  0.f, 3.f }, { true,  20.f, -3.f,  0.f,  0.f,  0.f,    0.f } },
		{ TEXT("jump_appr"),   0,  9, 65.f, { -112.f,  -3.f,  0.6f }, {   20.f,  0.f, 6.f }, { true, -99.f,  0.5f,  0.f,  0.f,  0.f,    0.f } },
		// Beside the ravine with the sun behind: the car mid-gap against the sky.
		{ TEXT("midair"),      0,  9, 60.f, {   28.f,  40.f,  2.f  }, {   35.f,  0.f, 7.f }, { true,  35.f,  0.f,  7.f,  0.f, -2.f,    0.f } },
		{ TEXT("fork"),        0, 16, 60.f, {  -55.f,  -4.f,  0.8f }, {   40.f,  5.f, 3.f }, { true, -38.f,  4.5f, 0.f,  3.f,  0.f,    0.f } },
		{ TEXT("quarry"),      1,  6, 65.f, {  -30.f,  -3.5f, 5.f  }, {   40.f,  1.f, 2.f }, { true, -14.f,  1.f,  0.f,  0.f,  0.f,    0.f } },
		// Into the sun: the car silhouetted mid-roll.
		{ TEXT("roll"),        0, 29, 55.f, {  -28.f,  -7.f,  0.6f }, {   12.f,  4.f, 4.f }, { true,  11.f,  6.f,  4.2f, 0.f,  4.f,  115.f } },
		// Reverse angle from the landing run: the car flying at the camera, lit by the sun behind it.
		{ TEXT("jump2_appr"),  0, 39, 40.f, {   72.f,  10.f,  7.f  }, {   30.f,  0.f, 7.5f}, { true,  28.f,  0.f,  7.f,  0.f,  3.f,    0.f } },
		{ TEXT("rim_roll"),    0, 48, 55.f, {  -22.f,   7.f,  0.7f }, {   14.f, -4.f, 4.f }, { true,  12.f, -6.f,  4.2f, 0.f,  4.f, -115.f } },
		{ TEXT("rim_sweeper"), 0, 54, 65.f, {    0.f,  -5.f,  1.f  }, {   90.f,  0.f, 3.f }, { true,  22.f,  2.f,  0.f,  0.f,  0.f,    0.f } },
		// Long lens down the neon strip to the start.
		{ TEXT("downhill"),    0, 58, 34.f, {    0.f,   2.f,  0.9f }, {  290.f,  0.f, 6.f }, { true,  26.f, -2.f,  0.f,  0.f,  0.f,    0.f } },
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
	Director->bBeauty = bIsRaceMap && FParse::Param(Cmd, TEXT("ApexBeautyShots"));
	Director->bPerfLog = bIsRaceMap && FParse::Param(Cmd, TEXT("ApexPerfLog"));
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

	if (ShotEvery > 0.f && Elapsed >= NextShot)
	{
		NextShot += ShotEvery;
		const FString Name = FString::Printf(TEXT("%s_%s_%03d.png"), *ShotPrefix, bRaceMap ? TEXT("race") : TEXT("menu"), ShotIndex++);
		FScreenshotRequest::RequestScreenshot(Name, /*bShowUI=*/true, /*bAddFilenameSuffix=*/false);
		UE_LOG(LogApex, Display, TEXT("ApexDirector: screenshot %s"), *Name);
	}

	if (QuitAfter > 0.f && Elapsed >= QuitAfter)
	{
		UE_LOG(LogApex, Display, TEXT("ApexDirector: quitting after %.1f s"), Elapsed);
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
			float MinZ = TNumericLimits<float>::Max();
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
						MinZ = FMath::Min(MinZ, (float)MB.Min.Z);
					}
				}
			}
			if (MinZ < TNumericLimits<float>::Max())
			{
				GBeautyCar.RideOffsetCm = FMath::Clamp((float)Car->GetActorLocation().Z - MinZ, 0.f, 150.f);
			}
			Car->SetActorTransform(Saved, false, nullptr, ETeleportType::TeleportPhysics);
			GBeautyCar.Car = Car;
			UE_LOG(LogApex, Display, TEXT("ApexDirector: beauty car %s, ride offset %.0f cm"), *Car->GetName(), GBeautyCar.RideOffsetCm);
		}
	}

	BeautyTimer -= RealDt;
	if (BeautyIndex < 0 || (bBeautyShotTaken && BeautyTimer <= 0.f))
	{
		++BeautyIndex;
		while (BeautyIndex < NumCams && !BeautyCamWanted(Cams[BeautyIndex].Name))
		{
			++BeautyIndex;
		}
		bBeautyShotTaken = false;
		if (BeautyIndex >= NumCams)
		{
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
		FScreenshotRequest::RequestScreenshot(Name, /*bShowUI=*/false, /*bAddFilenameSuffix=*/false);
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

void AApexDirector::TickPerf(float RealDt)
{
	// Skip the first seconds of a map (shader/PSO warm-up, world build hitch).
	if (Elapsed < 6.f)
	{
		return;
	}
	// One GPU pass breakdown into the log at 30 s, and up to three more on slow frames (ProfileGPU dumps
	// per-pass timings), spaced 8 s apart so each catches a different stretch of the lap.
	const bool bSlowFrame = RealDt > 0.033f && PerfSpikeProfiles < 3 && Elapsed - LastSpikeProfileTime > 8.f && Elapsed > 10.f;
	if ((Elapsed >= 30.f && Elapsed - RealDt < 30.f) || bSlowFrame)
	{
		if (bSlowFrame)
		{
			++PerfSpikeProfiles;
			LastSpikeProfileTime = Elapsed;
			UE_LOG(LogApex, Log, TEXT("ApexPerf: slow frame %.1f ms at %.1f s, dumping ProfileGPU"), RealDt * 1000.f, Elapsed);
		}
		if (APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0))
		{
			PC->ConsoleCommand(TEXT("r.ProfileGPU.ShowUI 0"));
			PC->ConsoleCommand(TEXT("ProfileGPU"));
		}
	}
	PerfFrameMs.Add(RealDt * 1000.f);
	PerfGameMs.Add(float(FPlatformTime::ToMilliseconds(GGameThreadTime)));
	PerfRenderMs.Add(float(FPlatformTime::ToMilliseconds(GRenderThreadTime)));
	PerfGpuMs.Add(float(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles())));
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
	Stats(PerfFrameMs, FA, FP);
	Stats(PerfGameMs, GA, GP);
	Stats(PerfRenderMs, RA, RP);
	Stats(PerfGpuMs, UA, UP);
	UE_LOG(LogApex, Display, TEXT("ApexPerf: %d frames | frame %.1f ms avg (%.0f fps) p95 %.1f | game %.1f/%.1f | render %.1f/%.1f | gpu %.1f/%.1f"),
		PerfFrameMs.Num(), FA, 1000.f / FMath::Max(FA, 0.01f), FP, GA, GP, RA, RP, UA, UP);
	PerfFrameMs.Reset();
	PerfGameMs.Reset();
	PerfRenderMs.Reset();
	PerfGpuMs.Reset();
	PerfWindow = 0.f;
}
