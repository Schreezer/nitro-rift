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

namespace
{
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
