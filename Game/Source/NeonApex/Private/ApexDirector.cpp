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
#include "Camera/CameraComponent.h"
#include "GameFramework/HUD.h"
#include "EngineUtils.h"
#include "RenderTimer.h"
#include "DynamicRHI.h"
#include "HAL/PlatformTime.h"

namespace
{
	/** A beauty camera defined from track data only, so it frames the same spot before and after a world pass. */
	struct FBeautyCam
	{
		const TCHAR* Name;
		int32 Road;        // 0 main, 1 shortcut; -1 aerial over the track centre
		int32 Point;       // control point index (shortcut interior j -> j + 2)
		float OffsetM;     // along the road from the point
		float LatM;        // camera lateral offset (+ right)
		float HeightM;     // camera height above the road surface
		float LookAheadM;  // look target distance ahead of the camera
		float LookLatM;
		float LookHeightM;
	};

	const FBeautyCam HarborCams[] = {
		{ TEXT("grid"),        0,  0,  -40.f,  -6.f,  1.6f, 60.f,   0.f,  2.f },
		{ TEXT("boulevard"),   0, 63,    0.f,   0.f,  4.f,  80.f,   0.f,  3.f },
		{ TEXT("expressway"),  0,  5,    0.f,   0.f,  4.f, 100.f,   0.f,  5.f },
		{ TEXT("jump_appr"),   0, 10, -120.f,   0.f,  3.f, 100.f,   0.f,  4.f },
		{ TEXT("midair"),      0, 10,   30.f,   0.f,  9.f,  80.f,   0.f,  0.f },
		{ TEXT("fork"),        0, 17,  -60.f,   0.f,  3.f,  80.f,  -6.f,  2.f },
		{ TEXT("yard"),        1,  4,  -50.f,   0.f,  3.f,  70.f,   0.f,  3.f },
		{ TEXT("roll"),        0, 24,  -60.f,   0.f,  3.f,  70.f,   3.f,  4.f },
		{ TEXT("tunnel"),      0, 38,  -50.f,   0.f,  3.f,  80.f,   0.f,  3.f },
		{ TEXT("hairpin"),     0, 47,    0.f,   0.f,  6.f,  80.f,   0.f,  0.f },
		{ TEXT("sidewalk"),    0, 64,    0.f,  18.f,  1.5f, 40.f, -40.f, 10.f },
		{ TEXT("aerial"),     -1,  0,    0.f,   0.f,  0.f,   0.f,   0.f,  0.f },
	};
	const FBeautyCam CanyonCams[] = {
		{ TEXT("grid"),        0,  0,  -40.f,  -6.f,  1.6f, 60.f,   0.f,  2.f },
		{ TEXT("sweeper"),     0,  5,    0.f,   0.f,  4.f,  90.f,   0.f,  3.f },
		{ TEXT("jump_appr"),   0,  9, -120.f,   0.f,  3.f, 100.f,   0.f,  4.f },
		{ TEXT("midair"),      0,  9,   35.f,   0.f, 10.f,  80.f,   0.f,  0.f },
		{ TEXT("fork"),        0, 16,  -60.f,   0.f,  3.f,  80.f,   6.f,  2.f },
		{ TEXT("quarry"),      1,  6,    0.f,   0.f,  3.f,  70.f,   0.f,  3.f },
		{ TEXT("roll"),        0, 29,  -60.f,   0.f,  3.f,  70.f,   3.f,  4.f },
		{ TEXT("jump2_appr"),  0, 39, -100.f,   0.f,  3.f, 100.f,   0.f,  4.f },
		{ TEXT("rim_roll"),    0, 48,  -60.f,   0.f,  3.f,  70.f,  -3.f,  4.f },
		{ TEXT("rim_sweeper"), 0, 54,    0.f,   0.f,  4.f,  90.f,   0.f,  3.f },
		{ TEXT("downhill"),    0, 58,    0.f,   0.f,  4.f,  90.f,   0.f,  0.f },
		{ TEXT("aerial"),     -1,  0,    0.f,   0.f,  0.f,   0.f,   0.f,  0.f },
	};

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
		BeautyIndex = -1;
		BeautyTimer = 0.f;
	}

	BeautyTimer -= RealDt;
	if (BeautyIndex < 0 || (bBeautyShotTaken && BeautyTimer <= 0.f))
	{
		++BeautyIndex;
		bBeautyShotTaken = false;
		if (BeautyIndex >= NumCams)
		{
			bBeautyDone = true;
			UE_LOG(LogApex, Display, TEXT("ApexDirector: beauty shots done"));
			PC->ConsoleCommand(TEXT("quit"));
			return;
		}
		const FBeautyCam& C = Cams[BeautyIndex];
		FVector Loc, Look;
		if (C.Road < 0)
		{
			const FBox2D B = Track->GetRoad(0).Bounds;
			const FVector2D Ctr = B.GetCenter();
			const float Span = FMath::Max(B.GetSize().X, B.GetSize().Y);
			const float Z = Track->GetTransformAtDistance(0.f).GetLocation().Z;
			Look = FVector(Ctr.X, Ctr.Y, Z);
			Loc = Look + FVector(0.f, -Span * 0.55f, 35000.f);
		}
		else
		{
			const int32 Road = FMath::Min(C.Road, Track->GetNumRoads() - 1);
			const TArray<float>& CD = Track->GetRoad(Road).ControlDistances;
			const float Base = CD.IsValidIndex(C.Point) ? CD[C.Point] : 0.f;
			const float D = Base + C.OffsetM * 100.f;
			const FTransform T = Track->GetRoadTransform(Road, D, C.LatM * 100.f);
			Loc = T.GetLocation() + T.GetRotation().GetUpVector() * (C.HeightM * 100.f);
			const FTransform TL = Track->GetRoadTransform(Road, D + C.LookAheadM * 100.f, C.LookLatM * 100.f);
			Look = TL.GetLocation() + TL.GetRotation().GetUpVector() * (C.LookHeightM * 100.f);
		}
		BeautyCam->SetActorLocationAndRotation(Loc, (Look - Loc).Rotation());
		BeautyTimer = 2.0f; // settle: TSR history, Lumen surface cache, VSM pages
	}

	// Re-assert every tick: the pre-race orbit and the vehicle camera both try to take the view.
	if (PC->GetViewTarget() != BeautyCam)
	{
		PC->SetViewTarget(BeautyCam);
	}

	if (!bBeautyShotTaken && BeautyTimer <= 0.f)
	{
		const bool bCanyonId = bCanyon;
		const FString Name = FString::Printf(TEXT("%s_%s_%02d_%s.png"), *ShotPrefix, bCanyonId ? TEXT("solar_canyon") : TEXT("neon_harbor"),
			BeautyIndex + 1, Cams[BeautyIndex].Name);
		FScreenshotRequest::RequestScreenshot(Name, /*bShowUI=*/false, /*bAddFilenameSuffix=*/false);
		UE_LOG(LogApex, Display, TEXT("ApexDirector: beauty %s"), *Name);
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
	// One GPU pass breakdown into the log at 30 s and 60 s (ProfileGPU dumps per-pass timings).
	if ((Elapsed >= 30.f && Elapsed - RealDt < 30.f) || (Elapsed >= 60.f && Elapsed - RealDt < 60.f))
	{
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
