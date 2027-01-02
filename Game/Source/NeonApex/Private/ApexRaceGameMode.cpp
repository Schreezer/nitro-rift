#include "ApexRaceGameMode.h"
#include "ApexLens.h"
#include "Engine/Engine.h"
#include "ApexDirector.h"
#include "ApexRaceGameState.h"
#include "ApexAIDriverComponent.h"
#include "ApexTrafficManager.h"
#include "ApexVehicle.h"
#include "ApexTrack.h"
#include "ApexEnvironment.h"
#include "ApexPlayerController.h"
#include "ApexHUD.h"
#include "ApexSfx.h"
#include "ApexGameInstance.h"
#include "ApexOnline.h"
#include "ApexOnlineGrid.h"
#include "ApexEngineAudioComponent.h"
#include "ApexCatalog.h"
#include "ApexMenuWidgets.h"

#include "AssetCompilingManager.h"
#include "Camera/CameraActor.h"
#include "Camera/PlayerCameraManager.h"
#include "ContentStreaming.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Camera/CameraComponent.h"
#include "Components/DecalComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SplineComponent.h"
#include "Components/StaticMeshComponent.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "PipelineStateCache.h"
#include "RHIStats.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "Kismet/GameplayStatics.h"
#include "UnrealClient.h"
#include "HAL/PlatformTime.h"
#include "UObject/UObjectIterator.h"

#define LOCTEXT_NAMESPACE "ApexRaceGameMode"

namespace
{
	constexpr float OrbitBlendSeconds = 1.4f;   // orbit cam -> chase cam blend at countdown start
	constexpr float OvertakeHoldSeconds = 0.35f; // a position change must hold this long to count
	constexpr float WrongWayDelay = 1.2f;
	constexpr float ShortcutConfirmSeconds = 1.0f;

	TAutoConsoleVariable<int32> CVarWarmUp(TEXT("apex.Race.WarmUp"), 1,
		TEXT("1: draw every car effect once, too small to see, during the flyby, and hold the countdown (3 s at most) until its pipelines are ready. Read at race start."));

	TAutoConsoleVariable<int32> CVarCurtain(TEXT("apex.Race.Curtain"), 1,
		TEXT("1: the race opens behind black (with the title card) until its textures are streamed in, 6 s at most. Read at race start."));

	// The engine writes its own notes over the picture ("Preparing Textures (22)", lighting warnings, ...): never in this game.
	struct FQuietEngine
	{
		FQuietEngine()
		{
			FCoreDelegates::GetOnPostEngineInit().AddLambda([]
			{
				if (!GIsEditor)
				{
					GAreScreenMessagesEnabled = false;
				}
			});
		}
	} GQuietEngine;

	template <typename T>
	void ShuffleArray(TArray<T>& A)
	{
		for (int32 i = A.Num() - 1; i > 0; --i)
		{
			A.Swap(i, FMath::RandRange(0, i));
		}
	}
}

AApexRaceGameMode::AApexRaceGameMode()
{
	DefaultPawnClass = nullptr;
	PlayerControllerClass = AApexPlayerController::StaticClass();
	HUDClass = AApexHUD::StaticClass();
	GameStateClass = AApexRaceGameState::StaticClass();

	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics; // read settled vehicle positions
}

AApexRaceGameMode* AApexRaceGameMode::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetAuthGameMode<AApexRaceGameMode>() : nullptr;
}

AApexRaceGameState* AApexRaceGameMode::GetRaceGameState() const
{
	return GetGameState<AApexRaceGameState>();
}

// =============================================================================================
// Setup
// =============================================================================================

void AApexRaceGameMode::BeginPlay()
{
	Super::BeginPlay();
	const UApexGameInstance* SessionOwner = UApexGameInstance::Get(this);
	const bool bNetworkSession = SessionOwner && SessionOwner->Online().IsOnlineRace();
	if (!bNetworkSession) { AApexDirector::ApplySelectionFlags(this); }
	if (!bNetworkSession || FApexOnline::StagingQA()) { AApexDirector::MaybeSpawn(GetWorld(), true); }
	SetupRace();
	if (!bOnlineRace && UApexGameInstance::IsFlowTest())
	{
		FlowTickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &AApexRaceGameMode::TickFlowTest));
		UE_LOG(LogApex, Display, TEXT("ApexFlow: race map up (track=%s laps=%d opponents=%d traffic=%d)"), *TrackId.ToString(), TotalLaps, NumOpponents, bTrafficEnabled ? 1 : 0);
	}
}

void AApexRaceGameMode::SetupRace()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	UApexGameInstance* GI = UApexGameInstance::Get(this);
	TrackId = GI ? GI->GetSelectedTrack() : ApexCatalog::GetTracks()[0].Id;
	TotalLaps = FMath::Max(1, GI ? GI->GetLapCount() : ApexCatalog::GetTrack(TrackId).DefaultLaps);
	NumOpponents = FMath::Clamp(GI ? GI->NumOpponents : 7, 0, 7);
	bTrafficEnabled = GI ? GI->bTrafficEnabled : true;
	bOnlineRace = GI && GI->Online().IsOnlineRace();
	if (!bOnlineRace && GI) { GI->BeginOfflineRace(); }
	if (!bOnlineRace && GI && ApexCareer::Valid(GI->ActiveEvent()))
	{
		const auto& Event = ApexCareer::Tour[GI->ActiveEvent()];
		NumOpponents = Event.Rivals;
		bTrafficEnabled = Event.Traffic;
	}
	if (bOnlineRace)
	{
		TrackId = TEXT("neon_harbor");
		TotalLaps = 1;
		const int32 Count = GI->Online().Count();
		if (Count < 2 || Count > ApexOnlineGrid::MaxDrivers || GI->Online().Slot() < 0 || GI->Online().Slot() >= Count)
		{
			QuitToMenu();
			return;
		}
		NumOpponents = Count - 1;
		bTrafficEnabled = false;
	}

	// --- Track first: everything else is placed on it.
	Track = AApexTrack::Get(this);
	if (!Track)
	{
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Track = World->SpawnActor<AApexTrack>(AApexTrack::StaticClass(), FTransform::Identity, P);
	}
	if (!Track)
	{
		UE_LOG(LogApex, Error, TEXT("RaceGameMode: could not spawn AApexTrack; race cannot start."));
		return;
	}
	Track->BuildTrack(TrackId);
	LapLength = FMath::Max(Track->GetLapLength(), 1000.f);

	// --- Environment (sky, lights, fog, post) if the map has none.
	const bool bHasEnvironment = static_cast<bool>(TActorIterator<AApexEnvironment>(World));
	if (!bHasEnvironment)
	{
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		World->SpawnActor<AApexEnvironment>(AApexEnvironment::StaticClass(), FTransform::Identity, P);
	}

	BuildCheckpoints();
	SpawnRacers();
	if (bOnlineRace && (!PlayerCar || Vehicles.Num() != NumOpponents + 1))
	{
		// A partial grid breaks the server-slot to vehicle mapping. Never signal ready.
		QuitToMenu();
		return;
	}
	InitRacerTracking();
	SpawnOrbitCamera();
	PossessPlayerCar(World->GetFirstPlayerController());

	if (bTrafficEnabled)
	{
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		TrafficManager = World->SpawnActor<AApexTrafficManager>(AApexTrafficManager::StaticClass(), FTransform::Identity, P);
	}

	if (AApexRaceGameState* GS = GetRaceGameState())
	{
		GS->TotalLaps = TotalLaps;
		GS->LapLength = LapLength;
		GS->RaceTime = 0.f;
		GS->Standings.SetNum(Racers.Num());
	}

	EnterPhase(EApexRacePhase::PreRace);
	UpdatePositions();
}

void AApexRaceGameMode::BuildCheckpoints()
{
	// Where is the start/finish line? The contract places the grid behind the line, and the line at
	// spline distance 0. If the grid is instead just after distance 0, assume the line sits right in
	// front of pole position so lap counting stays consistent with what the player sees.
	StartLineDistance = 0.f;
	{
		const float PoleDist = Track->GetDistanceAlongTrack(Track->GetGridTransform(0).GetLocation());
		if (PoleDist > 0.f && PoleDist < LapLength * 0.1f)
		{
			StartLineDistance = PoleDist + 1200.f;
		}
	}

	Checkpoints.Reset();
	Checkpoints.Add(0.f); // start/finish line

	TArray<float> Raw;
	const int32 NumTrackCP = Track->GetNumCheckpoints();
	Raw.Reserve(NumTrackCP);
	for (int32 i = 0; i < NumTrackCP; ++i)
	{
		Raw.Add(ToRaceDist(Track->GetCheckpointDistance(i)));
	}
	Raw.Sort();
	const float MinGap = LapLength * 0.01f;
	for (const float D : Raw)
	{
		if (D > MinGap && D < LapLength - MinGap && D - Checkpoints.Last() > MinGap)
		{
			Checkpoints.Add(D);
		}
	}

	// Too few gates from the track (or none): use our own evenly spaced sequence.
	if (Checkpoints.Num() < 8)
	{
		Checkpoints.Reset();
		constexpr int32 NumGenerated = 24;
		for (int32 i = 0; i < NumGenerated; ++i)
		{
			Checkpoints.Add(LapLength * (float)i / (float)NumGenerated);
		}
	}
}

AApexVehicle* AApexRaceGameMode::SpawnRacer(int32 GridSlot, const FApexCarSpec& Spec, const FLinearColor& Paint, const FText& Name, bool bIsPlayer)
{
	UWorld* World = GetWorld();
	FTransform T = Track->GetGridTransform(bOnlineRace ? 0 : GridSlot);
	if (bOnlineRace)
	{
		// Use pole's distance for every lane, including the road crown under each car.
		const float Distance = Track->GetDistanceAlongTrack(T.GetLocation());
		const float Lateral = ApexOnlineGrid::Lateral(GridSlot, NumOpponents + 1, Track->GetWidthAtDistance(Distance));
		T = Track->GetTransformAtDistance(Distance, Lateral);
		T.AddToTranslation(T.GetRotation().GetUpVector() * 70.f); // same as GetGridTransform
	}
	// Small drop onto the suspension so no wheel starts inside the road.
	T.AddToTranslation(T.GetRotation().GetUpVector() * 50.f);

	AApexVehicle* V = World->SpawnActorDeferred<AApexVehicle>(AApexVehicle::StaticClass(), T, nullptr, nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!V)
	{
		return nullptr;
	}
	V->AutoPossessAI = EAutoPossessAI::Disabled;          // AI cars are driven by UApexAIDriverComponent, no controller
	V->AutoPossessPlayer = EAutoReceiveInput::Disabled;    // we possess the player car explicitly
	V->RacerName = Name;
	V->FinishSpawning(T);

	V->SetupFromSpec(Spec, Paint, bIsPlayer);
	V->SetInputEnabled(false);
	V->RacerName = Name; // in case SetupFromSpec reset it

	Vehicles.Add(V);
	return V;
}

void AApexRaceGameMode::SpawnRacers()
{
	UApexGameInstance* GI = UApexGameInstance::Get(this);
	if (bOnlineRace && GI)
	{
		const int32 LocalSlot = GI->Online().Slot();
		const FApexCarSpec Spec = GI->RaceCar();
		static const FLinearColor Paints[ApexOnlineGrid::MaxDrivers] = {
			FLinearColor(0.02f, 0.62f, 1.f), FLinearColor(1.f, 0.18f, 0.035f),
			FLinearColor(0.27f, 1.f, 0.07f), FLinearColor(0.6f, 0.08f, 1.f),
			FLinearColor(1.f, 0.72f, 0.02f), FLinearColor(1.f, 0.04f, 0.48f),
			FLinearColor(0.02f, 1.f, 0.68f), FLinearColor(0.92f, 0.95f, 1.f)
		};
		for (int32 Slot = 0; Slot <= NumOpponents; ++Slot)
		{
			const bool bLocal = Slot == LocalSlot;
			const FText Name = bLocal ? LOCTEXT("DuelYou", "YOU") :
				FText::Format(LOCTEXT("OnlineRival", "RIVAL {0}"), FText::AsNumber(Slot + 1));
			AApexVehicle* Car = SpawnRacer(Slot, Spec, Paints[Slot], Name, bLocal);
			if (!Car) { return; }
			if (bLocal)
			{
				PlayerCar = Car;
				Car->OnScoreEvent.AddDynamic(this, &AApexRaceGameMode::HandlePlayerScoreEvent);
				Car->OnVictim.AddUObject(this, &AApexRaceGameMode::HandlePlayerVictim);
			}
			else
			{
				Car->SetPreviewMode(true);  // visuals only: no simulation, AI, or local collisions
				Car->SetGhosted(true);      // exclude from proximity scoring and slipstream
				Car->SetActorEnableCollision(false);
				if (Car->GetEngineAudio()) { Car->GetEngineAudio()->Deactivate(); }
			}
		}
		UE_LOG(LogApex, Display, TEXT("ApexDuel: slot=%d track=%s lap_cm=%.1f player=%d ghost=%d"),
			LocalSlot, *TrackId.ToString(), LapLength, PlayerCar != nullptr, Vehicles.Num() - 1);
		return;
	}
	const TArray<FApexCarSpec>& Cars = ApexCatalog::GetCars();
	const int32 PlayerCarIndex = GI ? GI->GetSelectedCarIndex() : 0;
	const FApexCarSpec PlayerSpec = GI ? GI->RaceCar() : ApexCatalog::GetCar(PlayerCarIndex);
	UE_LOG(LogApex, Display, TEXT("ApexTour: offline event=%d track=%s laps=%d rivals=%d traffic=%d ride=%s speed=%.1f accel=%.3f grip=%.2f boost=%.2f"),
		GI ? GI->ActiveEvent() : INDEX_NONE, *TrackId.ToString(), TotalLaps, NumOpponents, bTrafficEnabled,
		*PlayerSpec.Id.ToString(), PlayerSpec.TopSpeedKmh, PlayerSpec.Accel0To100, PlayerSpec.Handling, PlayerSpec.Nitro);
	const FLinearColor PlayerPaint = GI ? GI->GetSelectedPaint() : PlayerSpec.DefaultPaint;

	// Opponent pool: cars near the player's class (widen until there is some variety).
	TArray<int32> Pool;
	const int32 PlayerClass = (int32)PlayerSpec.Class;
	for (int32 Spread = 1; Spread <= 4; ++Spread)
	{
		Pool.Reset();
		for (int32 i = 0; i < Cars.Num(); ++i)
		{
			if (i != PlayerCarIndex && FMath::Abs((int32)Cars[i].Class - PlayerClass) <= Spread)
			{
				Pool.Add(i);
			}
		}
		if (Pool.Num() >= 3)
		{
			break;
		}
	}
	if (Pool.Num() == 0)
	{
		Pool.Add(PlayerCarIndex);
	}
	ShuffleArray(Pool);

	// The first races are gentler, and the field gets better with the driver: a few per cent of corner speed each way.
	const int32 Raced = GI ? GI->GetRacesPlayed() : 4;
	const float Ramp = -0.055f * FMath::Clamp(1.f - (float)Raced / 4.f, 0.f, 1.f) + 0.02f * FMath::Clamp(((GI ? (float)GI->GetDriverLevel() : 1.f) - 4.f) / 10.f, 0.f, 1.f);

	TArray<FText> Names = ApexCatalog::GetRivalNames();
	ShuffleArray(Names);
	const TArray<FLinearColor>& Swatches = ApexCatalog::GetPaintSwatches();

	Vehicles.Reset();
	for (int32 Slot = 0; Slot < NumOpponents; ++Slot)
	{
		const FApexCarSpec& Spec = ApexCatalog::GetCar(Pool[Slot % Pool.Num()]);
		FLinearColor Paint = Spec.DefaultPaint;
		if (Swatches.Num() > 0 && FMath::FRand() < 0.55f)
		{
			Paint = Swatches[FMath::RandRange(0, Swatches.Num() - 1)];
		}
		const FText Name = Names.Num() > 0 ? Names[Slot % Names.Num()] : FText::Format(LOCTEXT("RivalN", "RIVAL {0}"), Slot + 1);

		AApexVehicle* V = SpawnRacer(Slot, Spec, Paint, Name, false);
		if (!V)
		{
			continue;
		}

		// Pole sitter is the toughest; the back of the grid is gentler (the player starts last).
		const float GridAlpha = NumOpponents > 1 ? (float)Slot / (float)(NumOpponents - 1) : 0.f;
		const float Skill = FMath::Clamp(FMath::Lerp(1.05f, 0.86f, GridAlpha) + FMath::FRandRange(-0.03f, 0.03f) + Ramp, 0.83f, 1.06f);
		const float Aggression = FMath::FRandRange(0.25f, 0.95f);
		const float Offset = FMath::FRandRange(-350.f, 350.f);

		UApexAIDriverComponent* AI = NewObject<UApexAIDriverComponent>(V, UApexAIDriverComponent::StaticClass(), TEXT("AIDriver"));
		AI->SetPersonality(Skill, Aggression, Offset);
		// Faster-class rivals are reined in to just above the player's top speed so every class stays a race.
		const float SkillNorm = FMath::Clamp((Skill - 0.85f) / 0.2f, 0.f, 1.f);
		// Purchased engine performance belongs to the driver. Opponents pace the stock model.
		AI->SetSpeedCapKmh(ApexCatalog::GetCar(PlayerCarIndex).TopSpeedKmh * FMath::Lerp(0.98f, 1.06f, SkillNorm));
		V->AddInstanceComponent(AI);
		AI->RegisterComponent();
	}

	PlayerCar = SpawnRacer(NumOpponents, PlayerSpec, PlayerPaint, LOCTEXT("PlayerName", "YOU"), true);
	if (PlayerCar)
	{
		PlayerCar->OnScoreEvent.AddDynamic(this, &AApexRaceGameMode::HandlePlayerScoreEvent);
		PlayerCar->OnVictim.AddUObject(this, &AApexRaceGameMode::HandlePlayerVictim);
	}
}

void AApexRaceGameMode::InitRacerTracking()
{
	const int32 N = Checkpoints.Num();
	Racers.Reset();
	Racers.SetNum(Vehicles.Num());
	PositionOrder.SetNum(Vehicles.Num());

	for (int32 i = 0; i < Vehicles.Num(); ++i)
	{
		AApexVehicle* V = Vehicles[i];
		FApexRacerTrackState& R = Racers[i];
		PositionOrder[i] = i;
		if (!V)
		{
			continue;
		}
		R.Standing.Vehicle = V;
		R.Standing.DisplayName = V->RacerName;
		R.Standing.bIsPlayer = (V == PlayerCar);
		R.Standing.Position = i + 1;
		if (bOnlineRace) { R.GridHeightDelta = float(V->GetActorLocation().Z - PlayerCar->GetActorLocation().Z); }

		R.SplineDist = Track->GetDistanceAlongTrack(V->GetActorLocation());
		const float D = ToRaceDist(R.SplineDist);
		R.LastRaceDist = D;
		// Behind the line (normal grid) -> lap 1 starts when crossing it. Ahead of it -> already started.
		R.bStarted = D < LapLength * 0.5f;
		R.LastCP = 0;
		for (int32 c = N - 1; c >= 0; --c)
		{
			if (Checkpoints[c] <= D)
			{
				R.LastCP = c;
				break;
			}
		}
		R.Standing.NextCheckpoint = (R.LastCP + 1) % N;
	}
}

void AApexRaceGameMode::SpawnOrbitCamera()
{
	if (Vehicles.Num() == 0)
	{
		return;
	}
	FVector Sum = FVector::ZeroVector;
	int32 Count = 0;
	for (AApexVehicle* V : Vehicles)
	{
		if (V)
		{
			Sum += V->GetActorLocation();
			++Count;
		}
	}
	GridCenter = Count > 0 ? Sum / Count : FVector::ZeroVector;
	GridRadius = 2200.f;
	for (AApexVehicle* V : Vehicles)
	{
		if (V)
		{
			GridRadius = FMath::Max(GridRadius, FVector::Dist2D(V->GetActorLocation(), GridCenter) + 1500.f);
		}
	}

	const FTransform Pole = Track->GetGridTransform(0);
	GridForward = Pole.GetRotation().GetForwardVector().GetSafeNormal2D();
	if (GridForward.IsNearlyZero())
	{
		GridForward = FVector::ForwardVector;
	}
	GridRight = FVector::CrossProduct(FVector::UpVector, GridForward).GetSafeNormal();

	FActorSpawnParameters P;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	OrbitCamera = GetWorld()->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform(GridCenter), P);
	if (OrbitCamera && OrbitCamera->GetCameraComponent())
	{
		OrbitCamera->GetCameraComponent()->SetFieldOfView(62.f);
		OrbitCamera->GetCameraComponent()->bConstrainAspectRatio = false;
	}
	UpdateOrbitCamera(0.f);
}

void AApexRaceGameMode::PossessPlayerCar(APlayerController* PC)
{
	if (!PC || !PlayerCar)
	{
		return;
	}
	if (PlayerCar->GetController() != PC)
	{
		PC->Possess(PlayerCar);
	}
	// Possession auto-targets the pawn; during the flyby we look through the orbit camera instead.
	if (Phase == EApexRacePhase::PreRace && OrbitCamera)
	{
		PC->SetViewTarget(OrbitCamera);
	}
}

void AApexRaceGameMode::HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer)
{
	// Deliberately no Super: the default would try to spawn a DefaultPawn (we have none) and fall back
	// to spectating. If the grid already exists, hand the player their car; otherwise BeginPlay does it.
	if (PlayerCar)
	{
		PossessPlayerCar(NewPlayer);
	}
}

void AApexRaceGameMode::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (FlowTickHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(FlowTickHandle);
		FlowTickHandle.Reset();
	}
	UGameplayStatics::SetGlobalTimeDilation(this, 1.f);
	Super::EndPlay(EndPlayReason);
}

// =============================================================================================
// Flow
// =============================================================================================

int32 AApexRaceGameMode::GetCountdownNumber() const
{
	if (Phase == EApexRacePhase::Countdown)
	{
		const float Step = FMath::Max(CountdownDuration / 3.f, 0.01f);
		return FMath::Clamp(3 - FMath::FloorToInt(PhaseTime / Step), 1, 3);
	}
	if (Phase == EApexRacePhase::Racing && RaceTime < 1.f)
	{
		return 0;
	}
	return -1;
}

void AApexRaceGameMode::EnterPhase(EApexRacePhase NewPhase)
{
	Phase = NewPhase;
	PhaseTime = 0.f;
	APlayerController* PC = GetPlayerController();

	switch (NewPhase)
	{
	case EApexRacePhase::PreRace:
		if (PC && OrbitCamera)
		{
			PC->SetViewTarget(OrbitCamera);
		}
		bCurtain = CVarCurtain.GetValueOnGameThread() != 0 && FApp::CanEverRender();
		CurtainTime = 0.f;
		ReadyFrames = 0;
		if (!bCurtain)
		{
			ApexSfx::Play(this, EApexSfx::Whoosh, GridCenter, 0.6f);
		}
		StartWarmUp();
		break;

	case EApexRacePhase::Countdown:
		StopWarmUp();
		if (GEngine)
		{
			// The engine's own 61 s timer froze the game thread for 100-150 ms in the middle of the race. Loading the map
			// has just collected, and race-time garbage is small (particles, voices and traffic are pooled), so the next
			// one waits for the results screen.
			GEngine->SetTimeUntilNextGarbageCollection(900.f);
		}
		if (PC && PlayerCar)
		{
			// UE-API-CHECK: SetViewTargetWithBlend(AActor*, float BlendTime, EViewTargetBlendFunction, float BlendExp, bool bLockOutgoing)
			PC->SetViewTargetWithBlend(PlayerCar, OrbitBlendSeconds, EViewTargetBlendFunction::VTBlend_EaseInOut, 2.f, false);
		}
		LastCountdownNumber = 3;
		ApexSfx::Play(this, EApexSfx::CountBeep);
		ThrottlePressTime = -1.f;
		bThrottleWasHeld = false;
		bPerfectStartResolved = false;
		bThrottleHeldTooEarly = false;
		break;

	case EApexRacePhase::Racing:
		break;

	case EApexRacePhase::Finished:
		ResultsTimer = 0.f;
		break;
	}

	if (AApexRaceGameState* GS = GetRaceGameState())
	{
		GS->Phase = Phase;
	}
	OnPhaseChanged.Broadcast(Phase);
}

void AApexRaceGameMode::StartWarmUp()
{
	WarmUpFrames = 0;
	CalmFrames = 0;
	WarmUpHold = 0.f;
	if (CVarWarmUp.GetValueOnGameThread() == 0 || !OrbitCamera || !OrbitCamera->GetCameraComponent() || !FApp::CanEverRender())
	{
		return;
	}
	// What the cars keep hidden until it is needed: flames, jets, smoke, sparks, trails, shockwave, wreck parts. A pipeline
	// depends on the mesh, the material and the kind of component, so one tiny copy of each combination is enough.
	TSet<uint32> Seen;
	USceneComponent* Anchor = OrbitCamera->GetCameraComponent();
	auto AddTwin = [&](UStaticMeshComponent* Src)
	{
		UStaticMesh* Mesh = Src->GetStaticMesh();
		const UInstancedStaticMeshComponent* SrcISM = Cast<UInstancedStaticMeshComponent>(Src);
		if (!Mesh || (Src->IsVisible() && !Src->bHiddenInGame && (!SrcISM || SrcISM->GetInstanceCount() > 0)))
		{
			return;   // drawn already
		}
		uint32 Key = HashCombine(GetTypeHash(Mesh), SrcISM ? 1u : 0u);
		for (int32 m = 0; m < Src->GetNumMaterials(); ++m)
		{
			// Instances of one master share its pipelines: compare the masters.
			UMaterialInterface* Mat = Src->GetMaterial(m);
			Key = HashCombine(Key, GetTypeHash(Mat ? static_cast<const void*>(Mat->GetMaterial()) : nullptr));
		}
		bool bKnown = false;
		Seen.Add(Key, &bKnown);
		if (bKnown || WarmUpParts.Num() >= 96)
		{
			return;
		}
		UStaticMeshComponent* Twin = SrcISM ? NewObject<UInstancedStaticMeshComponent>(OrbitCamera) : NewObject<UStaticMeshComponent>(OrbitCamera);
		Twin->SetMobility(EComponentMobility::Movable);
		Twin->SetStaticMesh(Mesh);
		for (int32 m = 0; m < Src->GetNumMaterials(); ++m)
		{
			Twin->SetMaterial(m, Src->GetMaterial(m));
		}
		Twin->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Twin->SetGenerateOverlapEvents(false);
		Twin->SetCanEverAffectNavigation(false);
		Twin->SetCastShadow(Src->CastShadow);
		Twin->bReceivesDecals = Src->bReceivesDecals;
		Twin->SetRenderCustomDepth(Src->bRenderCustomDepth);
		Twin->SetupAttachment(Anchor);
		// 4 m in front of the lens, a third of a millimetre across: inside the view, never a visible pixel.
		const float Radius = FMath::Max(1.f, float(Mesh->GetBounds().SphereRadius));
		const FTransform Local(FQuat::Identity, FVector(400.f, 0.f, 0.f), FVector(0.03f / Radius));
		if (UInstancedStaticMeshComponent* ISM = Cast<UInstancedStaticMeshComponent>(Twin))
		{
			ISM->SetNumCustomDataFloats(SrcISM->NumCustomDataFloats);
			ISM->AddInstance(Local);
		}
		else
		{
			Twin->SetRelativeTransform(Local);
		}
		Twin->RegisterComponent();
		WarmUpParts.Add(Twin);
	};
	for (AApexVehicle* V : Vehicles)
	{
		if (V)
		{
			TInlineComponentArray<UStaticMeshComponent*> Meshes(V);
			for (UStaticMeshComponent* M : Meshes)
			{
				AddTwin(M);
			}
		}
	}
	UE_LOG(LogApex, Display, TEXT("ApexRace: warm-up draws %d hidden effects"), WarmUpParts.Num());
}

void AApexRaceGameMode::StopWarmUp()
{
	for (UPrimitiveComponent* P : WarmUpParts)
	{
		if (IsValid(P))
		{
			P->DestroyComponent();
		}
	}
	if (WarmUpParts.Num() > 0)
	{
		UE_LOG(LogApex, Display, TEXT("ApexRace: warm-up over after %d frames, countdown held %.1f s, %d pipelines still compiling"), WarmUpFrames, WarmUpHold,
			int32(PipelineStateCache::NumActivePrecacheRequests()));
	}
	WarmUpParts.Reset();
}

bool AApexRaceGameMode::IsWarm(float RealDt)
{
	++WarmUpFrames;
	CalmFrames = RealDt < 0.034f ? CalmFrames + 1 : 0;
	if (CVarWarmUp.GetValueOnGameThread() == 0 || FApp::UseFixedTimeStep() || PhaseTime < PreRaceDuration)
	{
		return true;   // off, a scripted run that has to be repeatable, or not time yet
	}
	const bool bReady = WarmUpFrames > 8 && CalmFrames >= 6 && PipelineStateCache::NumActivePrecacheRequests() == 0;
	WarmUpHold += bReady ? 0.f : FMath::Min(RealDt, 0.25f);
	return bReady || WarmUpHold >= WarmUpMaxHold;
}

bool AApexRaceGameMode::IsSceneReady() const
{
	if (FAssetCompilingManager::Get().GetNumRemainingAssets() > 0)   // editor runs only: textures and meshes still being built
	{
		return false;
	}
	return !IStreamingManager::Get().IsRenderAssetStreamingEnabled(EStreamableRenderAssetType::Texture)
		|| IStreamingManager::Get().GetRenderAssetStreamingManager().GetNumWantingResources() == 0;
}

void AApexRaceGameMode::UpdateCurtain(float RealDt)
{
	APlayerController* PC = GetPlayerController();
	if (!PC || !PC->PlayerCameraManager)
	{
		return;
	}
	CurtainTime += FMath::Min(RealDt, 0.5f);   // (loading hitches do not count: nothing streams during them)
	ReadyFrames = IsSceneReady() ? ReadyFrames + 1 : 0;
	if ((ReadyFrames >= 12 && CurtainTime > 0.6f) || CurtainTime >= CurtainMax)   // (the streamer needs a moment to find out what it wants)
	{
		bCurtain = false;
		PC->PlayerCameraManager->StartCameraFade(1.f, 0.f, 0.45f, FLinearColor::Black, false, false);
		ApexSfx::Play(this, EApexSfx::Whoosh, GridCenter, 0.6f);
		UE_LOG(LogApex, Display, TEXT("ApexRace: curtain up after %.1f s (%s)"), CurtainTime, ReadyFrames >= 12 ? TEXT("everything streamed in") : TEXT("time limit"));
		return;
	}
	PC->PlayerCameraManager->SetManualCameraFade(1.f, FLinearColor::Black, false);
}

void AApexRaceGameMode::TickRestartTest()
{
	static const bool bOn = FParse::Param(FCommandLine::Get(), TEXT("ApexRestartTest"));
	static int32 Case = -1;
	static double Since = 0.0;
	static TWeakObjectPtr<AApexRaceGameMode> Seen;
	if (!bOn)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (Seen.Get() != this)
	{
		Seen = this;
		Since = Now;
		++Case;
		UE_LOG(LogApex, Display, TEXT("ApexRestart: race %d is up: dilation %.2f, paused %d, phase %d, cars %d, slow-mo owner %d, position %d"), Case, UGameplayStatics::GetGlobalTimeDilation(this),
			UGameplayStatics::IsGamePaused(this) ? 1 : 0, int32(Phase), Vehicles.Num(), PlayerCar ? 1 : 0, GetRacerPosition(PlayerCar));
	}
	auto Go = [&](const TCHAR* What)
	{
		UE_LOG(LogApex, Display, TEXT("ApexRestart: race %d restarts %s (race time %.1f, dilation %.2f)"), Case, What, RaceTime, UGameplayStatics::GetGlobalTimeDilation(this));
		RestartRace();
	};
	const bool bRacing = Phase == EApexRacePhase::Racing;
	switch (Case)
	{
	case 0: if (Phase == EApexRacePhase::PreRace && PhaseTime > 0.5f) { Go(TEXT("in the flyby")); } break;
	case 1: if (Phase == EApexRacePhase::Countdown && PhaseTime > 1.f) { Go(TEXT("in the countdown")); } break;
	case 2: if (bRacing && RaceTime > 2.f && PlayerCar) { PlayerCar->Wreck(nullptr); if (PlayerCar->IsWrecked()) { Go(TEXT("in a wreck's slow motion")); } } break;
	case 3: if (bRacing && RaceTime > 2.f) { UGameplayStatics::SetGamePaused(this, true); Go(TEXT("while paused")); } break;
	case 4: if (bRacing && RaceTime > 2.f && PlayerCar)
		{
			PlayerCar->TeleportTo(FTransform(PlayerCar->GetActorRotation(), PlayerCar->GetActorLocation() + FVector(0.f, 0.f, 3000.f)), true);
			Go(TEXT("in the air"));
		} break;
	case 5: if (bRacing && RaceTime > 2.f)
		{
			if (FApexRacerTrackState* P = PlayerRacer()) { P->Standing.Lap = TotalLaps - 1; P->bStarted = true; PassStartLine(*P); P->FinishOrder = 1; OnPlayerFinished(); }
		}
		else if (Phase == EApexRacePhase::Finished && ResultsTimer > 1.f) { Go(TEXT("on the victory lap")); } break;
	case 7: if (PhaseTime > 0.5f) { UE_LOG(LogApex, Display, TEXT("ApexRestart: done")); FPlatformMisc::RequestExit(false); ++Case; } break;
	case 6: if (bRacing && RaceTime > 2.f)
		{
			UE_LOG(LogApex, Display, TEXT("ApexRestart: race %d quits to the menu after %.0f s in all"), Case, Now - Since);
			QuitToMenu();
		} break;
	}
}

void AApexRaceGameMode::UpdateCompany(float DeltaSeconds)
{
	const FApexRacerTrackState* P = PlayerRacer();
	if (!P || RaceTime < 12.f || Racers.Num() < 2)
	{
		return;     // (the pack off the grid says nothing)
	}
	float Nearest = 1.e6f, Lead = 0.f;
	for (const FApexRacerTrackState& R : Racers)
	{
		if (&R != P)
		{
			const float Gap = (R.Standing.TotalProgress - P->Standing.TotalProgress) / 100.f;
			Nearest = FMath::Min(Nearest, FMath::Abs(Gap));
			Lead = FMath::Max(Lead, Gap);
		}
	}
	FCompany& C = Company;
	C.T += DeltaSeconds;
	C.Close += Nearest < 60.f ? DeltaSeconds : 0.f;
	C.Alone += Nearest > 150.f ? DeltaSeconds : 0.f;
	C.AloneRun = Nearest > 150.f ? C.AloneRun + DeltaSeconds : 0.f;
	C.WorstAlone = FMath::Max(C.WorstAlone, C.AloneRun);
	C.LeadSum += Lead * DeltaSeconds;
	C.LeadMax = FMath::Max(C.LeadMax, Lead);
	C.LeadFar += Lead > 300.f ? DeltaSeconds : 0.f;
}

void AApexRaceGameMode::LogResults() const
{
	const float T = FMath::Max(Company.T, 1.f);
	UE_LOG(LogApex, Display, TEXT("ApexRace: COMPANY a rival within 60 m %.0f %% of the race, nobody within 150 m %.0f %% (longest %.1f s), leader ahead by %.0f m on average, %.0f m at most, beyond 300 m %.0f %%"),
		100.f * Company.Close / T, 100.f * Company.Alone / T, Company.WorstAlone, Company.LeadSum / T, Company.LeadMax, 100.f * Company.LeadFar / T);
	UE_LOG(LogApex, Display, TEXT("ApexRace: SCORE %d: takedowns %d, smashes %d, near misses %d, overtakes %d, stunts %d, drift points %d -> credits %d"), PlayerScore, PlayerTakedowns, PlayerSmashes, PlayerNearMisses,
		PlayerOvertakes, PlayerStunts, PlayerDriftPoints, PendingResult.CreditsEarned);
	for (const int32 i : PositionOrder)
	{
		const FApexRacerStanding& S = Racers[i].Standing;
		const AApexVehicle* V = S.Vehicle.Get();
		if (!V) { continue; }
		const UApexAIDriverComponent* AI = V->FindComponentByClass<UApexAIDriverComponent>();
		const FApexDriveStats& D = V->Stats;
		int32 At = 0, St = 0, De = 0, Dr = 0, Ni = 0, Sh = 0, Mi = 0;
		if (AI && !S.bIsPlayer) { AI->GetCounts(At, St, De, Dr, Ni, Sh, Mi); }
		UE_LOG(LogApex, Display, TEXT("ApexRace: RESULT %d %s%s (%s, skill %.2f) %s, best lap %.1f s | wrecks %d resets %d flips %d takedowns %d | hunts %d strikes %d defends %d tows %d nitros %d shortcuts %d mistakes %d"),
			S.Position, *S.DisplayName.ToString(), S.bIsPlayer ? TEXT(" [P]") : TEXT(""), *V->GetSpec().Id.ToString(), AI ? AI->Skill : 0.f,
			S.bFinished ? *FString::Printf(TEXT("%.2f s"), S.FinishTime) : *FString::Printf(TEXT("%.0f m to go"), (TotalLaps * LapLength - S.TotalProgress) / 100.f),
			S.BestLap, D.Wrecks, D.Resets, D.Rightings, D.Takedowns, At, St, De, Dr, Ni, Sh, Mi);
	}
}

// -ApexTrackSwitch=<s>: after that long in a race, start one on the next track, and log what the game holds in memory each
// time. Do not give -ApexTrack with it (every race map would select that track again).
static void TickTrackSwitch(UWorld* World, FName TrackId)
{
	static float Every = -1.f;
	if (Every < 0.f)
	{
		Every = 0.f;
		FParse::Value(FCommandLine::Get(), TEXT("ApexTrackSwitch="), Every);
	}
	if (Every <= 0.f || World->GetTimeSeconds() < Every)
	{
		return;
	}
	UApexGameInstance* GI = World->GetGameInstance<UApexGameInstance>();
	const TArray<FApexTrackInfo>& Tracks = ApexCatalog::GetTracks();
	const int32 Now = Tracks.IndexOfByPredicate([TrackId](const FApexTrackInfo& T) { return T.Id == TrackId; });
	static double LastSwitch = 0.0;
	if (!GI || Tracks.Num() < 2 || FPlatformTime::Seconds() - LastSwitch < 5.0)
	{
		return;
	}
	LastSwitch = FPlatformTime::Seconds();
	int32 Meshes = 0, Textures = 0;
	uint64 Bytes = 0;
	for (TObjectIterator<UStaticMesh> It; It; ++It) { ++Meshes; Bytes += It->GetResourceSizeBytes(EResourceSizeMode::Exclusive); }
	for (TObjectIterator<UTexture2D> It; It; ++It) { ++Textures; Bytes += It->GetResourceSizeBytes(EResourceSizeMode::Exclusive); }
	UE_LOG(LogApex, Display, TEXT("ApexRace: track switch test, leaving %s: %d meshes and %d textures loaded, %.0f MB; process %.0f MB"), *TrackId.ToString(), Meshes, Textures,
		Bytes / 1048576.0, FPlatformMemory::GetStats().UsedPhysical / 1048576.0);
	GI->SelectTrack(Tracks[(Now + 1) % Tracks.Num()].Id);
	GI->StartRace();
}

void AApexRaceGameMode::UpdateOnlineRivals(const FApexOnline& Online, float DeltaSeconds)
{
	// Network input controls collisionless models only. Never pass a remote
	// transform into the checkpoint tracker (reconnects can jump several gates).
	for (int32 Slot = 0; Slot < Racers.Num(); ++Slot)
	{
		FApexRacerTrackState& R = Racers[Slot];
		R.OnlinePlace = Online.Place(Slot);
		FApexRacerStanding& S = R.Standing;
		if (S.bIsPlayer) { continue; }

		AApexVehicle* Car = Vehicles[Slot];
		const double Time = Online.TimeFor(Slot);
		if (Time > 0.)
		{
			// The room can keep racing after a finish. Keep the result even
			// after the driver stops sending poses or leaves the session.
			S.bOnlineStale = false;
			S.bFinished = true;
			S.FinishTime = S.BestLap = float(Time);
			S.Lap = TotalLaps;
			S.LapDistance = 0.f;
			S.TotalProgress = LapLength;
			if (!Car->IsHidden()) { Car->SetActorHiddenInGame(true); }
			continue;
		}

		FTransform Target = FTransform::Identity;
		float Fraction = 0.f;
		FVector Travel = FVector::ZeroVector;
		bool bStamped = false;
		const bool bConnected = Time == 0. && Online.OpponentConnected(Slot);
		if (!bConnected || !Online.GetOpponent(Slot, Target, Fraction, Travel, bStamped) || Target.ContainsNaN() || !FMath::IsFinite(Fraction))
		{
			// Before GO no poses are expected. Preview bodies have no suspension.
			S.bOnlineStale = !bConnected || Phase == EApexRacePhase::Racing;
			if (!S.bOnlineStale)
			{
				FVector At = Car->GetActorLocation();
				At.Z = PlayerCar->GetActorLocation().Z + R.GridHeightDelta;
				Car->SetActorLocation(At);
			}
			const bool bHideStale = S.bOnlineStale && !Online.ShowStartingCar(Slot);
			if (Car->IsHidden() != bHideStale) { Car->SetActorHiddenInGame(bHideStale); }
			R.bRivalPoseReceived = false;
			continue;
		}

		S.bOnlineStale = false;
		S.LapDistance = S.TotalProgress = FMath::Clamp(Fraction, 0.f, 1.f) * LapLength;
		Target.SetScale3D(FVector::OneVector);
		FTransform From = Car->GetActorTransform();
		// Move with the rival first. The filter then removes only prediction error.
		if (R.bRivalPoseReceived) { From.AddToTranslation(Travel * DeltaSeconds); }
		const bool bJump = !R.bRivalPoseReceived || FVector::DistSquared(From.GetLocation(), Target.GetLocation()) > FMath::Square(4000.f);
		FTransform Pose;
		const double ErrorCm = FVector::Distance(From.GetLocation(), Target.GetLocation());
		Pose.Blend(From, Target, bJump ? 1.f : float(bStamped ? ApexNetTiming::SettleAlpha(ErrorCm, DeltaSeconds) : ApexNetTiming::BlendAlpha(ErrorCm, DeltaSeconds)));
#if UE_BUILD_DEVELOPMENT && WITH_EDITOR
		// Shadow the prior filter on the very same target stream, without moving
		// the actual rival twice. Distances measure filter error, not wire delay.
		if (Slot == 1 && Online.LocalQA())
		{
			const FVector Goal = Target.GetLocation();
			const bool bReset = !R.bRivalPoseReceived || FVector::DistSquared(R.LabReference, Goal) > FMath::Square(4000.f);
			R.LabReference = bReset ? Goal : FMath::Lerp(R.LabReference, Goal, 1.f - FMath::Exp(-14.f * DeltaSeconds));
			UE_LOG(LogApex, Log, TEXT("ApexLink: t=%.3f dt=%.4f old_cm=%.1f new_cm=%.1f reset=%d"),
				RaceTime, DeltaSeconds, FVector::Distance(Goal, R.LabReference), FVector::Distance(Goal, Pose.GetLocation()), int32(bJump || bReset));
		}
#endif
		Car->SetActorTransform(Pose, false, nullptr, ETeleportType::TeleportPhysics);
#if UE_BUILD_DEVELOPMENT && WITH_EDITOR
		// Staging QA compares where each rival is drawn with where its driver was.
		if (FApexOnline::StagingQA() && GFrameCounter % 10 == 0)
		{
			UE_LOG(LogApex, Log, TEXT("ApexDrawn: slot=%d room_ms=%.0f x=%.0f y=%.0f stamped=%d"),
				Slot, Online.RoomTime() * 1000., Pose.GetLocation().X, Pose.GetLocation().Y, int32(bStamped));
		}
#endif

		// Always show the local car. If ghosts coincide, keep the first visible
		// slot to avoid flicker, while still tracking every driver's progress.
		auto Overlaps = [&](const AApexVehicle* Other)
		{
			const FVector D = Other->GetActorTransform().InverseTransformPositionNoScale(Pose.GetLocation());
			return ApexOnlineGrid::Overlaps(D.X, D.Y, D.Z, Car->IsHidden());
		};
		bool bHide = Overlaps(PlayerCar);
		for (int32 Earlier = 0; !bHide && Earlier < Slot; ++Earlier)
		{
			const AApexVehicle* Other = Vehicles[Earlier];
			bHide = Other != PlayerCar.Get() && !Other->IsHidden() && Overlaps(Other);
		}
		if (Car->IsHidden() != bHide) { Car->SetActorHiddenInGame(bHide); }
		if (!R.bRivalPoseReceived)
		{
			UE_LOG(LogApex, Display, TEXT("ApexDuel: received rival transform at %.4f of lap slot=%d"), Fraction, Slot);
			R.bRivalPoseReceived = true;
		}
	}
}

void AApexRaceGameMode::SettleOnlineRace(const FApexOnline& Online)
{
	// A forfeit can arrive even while loading. Do not manufacture a local lap or
	// career result, and never decide a close finish using smoothed remote poses.
	PlayerCar->SetInputEnabled(false);
	if (Phase == EApexRacePhase::PreRace) { StopWarmUp(); }
	for (int32 Slot = 0; Slot < Racers.Num(); ++Slot)
	{
		FApexRacerStanding& S = Racers[Slot].Standing;
		S.Position = Online.Place(Slot);
		S.FinishTime = S.BestLap = FMath::Max(0.f, float(Online.TimeFor(Slot)));
		S.bFinished = S.FinishTime > 0.f; // a forfeit winner may have no lap
		S.Lap = S.bFinished ? TotalLaps : 0;
		S.bOnlineStale = false;
		if (S.bFinished) { S.TotalProgress = LapLength; S.LapDistance = 0.f; }
		PositionOrder[Slot] = Slot;
	}
	PositionOrder.Sort([this](int32 A, int32 B)
	{
		return ApexOnlineGrid::Before(Racers[A].Standing.Position, A, Racers[B].Standing.Position, B);
	});
	if (AApexRaceGameState* GS = GetRaceGameState())
	{
		GS->Standings.SetNum(Racers.Num());
		for (int32 Row = 0; Row < PositionOrder.Num(); ++Row)
		{
			GS->Standings[Row] = Racers[PositionOrder[Row]].Standing;
		}
	}
	EnterPhase(EApexRacePhase::Finished);
	UE_LOG(LogApex, Display, TEXT("ApexDuel: authoritative result slot=%d winner=%d"), Online.Slot(), Online.Winner());
	ApexSfx::Play(this, EApexSfx::Finish);
	ShowResults();
	if (FApexOnline::StagingQA() && FParse::Param(FCommandLine::Get(), TEXT("ApexQuitAtFinish"))) { FPlatformMisc::RequestExit(false); }
}

void AApexRaceGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!Track || Racers.Num() == 0)
	{
		return;
	}
	FApexOnline* Online = nullptr;
	if (bOnlineRace)
	{
		UApexGameInstance* GI = UApexGameInstance::Get(this);
		if (!GI || !GI->Online().IsOnlineRace()) { return; } // teardown or returning to the lobby
		Online = &GI->Online();
		if (!PlayerCar || Online->Count() != Vehicles.Num() || !Vehicles.IsValidIndex(Online->Slot()) || Vehicles[Online->Slot()] != PlayerCar)
		{
			QuitToMenu();
			return;
		}
		if (Online->IsComplete())
		{
			if (!bResultsShown) { SettleOnlineRace(*Online); }
			return;
		}
		if (Online->IsFailed() || Online->TimeFor(Online->Slot()) < 0.)
		{
			// A slow loader or unverified lap can be ruled out while others continue.
			PlayerCar->SetInputEnabled(false);
			if (Phase == EApexRacePhase::PreRace && WarmUpParts.Num() > 0) { StopWarmUp(); }
			return; // HUD supplies the network error or DNF and exit.
		}
		UpdateOnlineRivals(*Online, DeltaSeconds);
	}
	else
	{
		TickTrackSwitch(GetWorld(), TrackId);
		TickRestartTest();
	}

	// The first frames of a race can take seconds (the city's proxies, shaders). The flyby starts when the player can see it.
	if (Phase == EApexRacePhase::PreRace && bCurtain)
	{
		UpdateCurtain(FApp::GetDeltaTime());   // the flyby starts when it goes up
	}
	else
	{
		PhaseTime += Phase == EApexRacePhase::PreRace ? FMath::Min(DeltaSeconds, 0.1f) : DeltaSeconds;
	}

	switch (Phase)
	{
	case EApexRacePhase::PreRace:
		if (!bViewTargetAsserted)
		{
			// The player controller may have re-targeted its pawn while possessing; take the view back once.
			bViewTargetAsserted = true;
			if (APlayerController* PC = GetPlayerController())
			{
				if (OrbitCamera && PC->GetViewTarget() != OrbitCamera)
				{
					PC->SetViewTarget(OrbitCamera);
				}
			}
		}
		UpdateOrbitCamera(DeltaSeconds);
		UpdateProgress(DeltaSeconds);
		if (!bCurtain && IsWarm(FApp::GetDeltaTime()) && PhaseTime >= PreRaceDuration)
		{
			if (Online)
			{
				if (!bGridReady)
				{
					bGridReady = true;
					Online->Ready();
					UE_LOG(LogApex, Display, TEXT("ApexDuel: grid ready"));
				}
				if (Online->SecondsToStart() > CountdownDuration) { break; }
			}
			EnterPhase(EApexRacePhase::Countdown);
			if (Online) { PhaseTime = FMath::Clamp(CountdownDuration - float(Online->SecondsToStart()), 0.f, CountdownDuration); }
		}
		break;

	case EApexRacePhase::Countdown:
		if (Online)
		{
			// Use the room clock, including a hitch or a foreground transition during countdown.
			PhaseTime = FMath::Clamp(CountdownDuration - float(Online->SecondsToStart()), 0.f, CountdownDuration);
		}
		UpdateOrbitCamera(DeltaSeconds);
		UpdateCountdown(DeltaSeconds);
		UpdateProgress(DeltaSeconds);
		break;

	case EApexRacePhase::Racing:
		if (Online)
		{
			RaceTime = FMath::Max(RaceTime, -float(Online->SecondsToStart()));
		}
		else
		{
			RaceTime += DeltaSeconds;
		}
		UpdatePerfectStart(DeltaSeconds);
		UpdateProgress(DeltaSeconds);
		if (Online)
		{
			const FApexRacerStanding& Me = PlayerRacer()->Standing;
			// Only the local checkpoint tracker can report a completed lap. Hold the exact
			// crossing pose until acknowledged, even if the car rolls on past the line.
			if (Online->TimeFor(Online->Slot()) == 0.)
			{
				Online->Sample(Me.bFinished ? FinishPose : PlayerCar->GetActorTransform(),
					Me.bFinished ? FVector::ZeroVector : PlayerCar->GetVelocity(),
					Me.bFinished ? 1.f : FMath::Clamp(Me.TotalProgress / LapLength, 0.f, 0.99999f), Me.bFinished);
			}
		}
		else
		{
			UpdateCompany(DeltaSeconds);
		}
		break;

	case EApexRacePhase::Finished:
	{
		RaceTime += DeltaSeconds;
		UpdateProgress(DeltaSeconds);
		UpdateFinishLens();
		if (ResultLogAt < 0.f) { ResultLogAt = RaceTime + 20.f; }
		int32 Home = 0;
		for (const FApexRacerTrackState& R : Racers) { Home += R.Standing.bFinished ? 1 : 0; }
		if (ResultLogAt < 1.e6f && (RaceTime >= ResultLogAt || Home == Racers.Num()))
		{
			ResultLogAt = 1.e7f;
			LogResults();
			if (FParse::Param(FCommandLine::Get(), TEXT("ApexQuitAtFinish"))) { FPlatformMisc::RequestExit(false); }
		}
		// Results timer runs on (roughly) real time so a takedown slow-mo does not stretch it.
		const float Dilation = FMath::Max(UGameplayStatics::GetGlobalTimeDilation(this), 0.1f);
		ResultsTimer += DeltaSeconds / Dilation;
		if (!bResultsShown && (ResultsTimer >= ResultsDelay || (ResultsTimer >= ResultsSkipAfter && WasSkipPressed())))
		{
			ShowResults();
		}
		break;
	}
	}

	if (AApexRaceGameState* GS = GetRaceGameState())
	{
		GS->RaceTime = RaceTime;
		GS->Phase = Phase;
	}
}

void AApexRaceGameMode::UpdateOrbitCamera(float DeltaSeconds)
{
	if (!OrbitCamera)
	{
		return;
	}
	const float Total = PreRaceDuration + OrbitBlendSeconds;
	const float T = (Phase == EApexRacePhase::PreRace) ? PhaseTime : PreRaceDuration + PhaseTime;
	if (Phase != EApexRacePhase::PreRace && Phase != EApexRacePhase::Countdown)
	{
		return;
	}
	if (Phase == EApexRacePhase::Countdown && PhaseTime > OrbitBlendSeconds + 0.1f)
	{
		return; // fully blended to the chase cam
	}

	const float A = FMath::Clamp(T / FMath::Max(Total, 0.01f), 0.f, 1.f);
	const float Ease = A * A * (3.f - 2.f * A);
	// Start in front of the pack looking back at it (clear of the gantry's tower), sweep round the side and settle behind the player.
	const float Theta = FMath::DegreesToRadians(FMath::Lerp(48.f, 172.f, Ease));
	const float Radius = FMath::Lerp(GridRadius, GridRadius * 0.7f, Ease);
	// Down the edge of the road at head height, past the cars: a full circle went through the lamp posts, the fence and the towers
	// beside the start, and the START board hangs over anything higher than a van.
	const float Height = FMath::Lerp(230.f, 360.f, Ease) + 90.f * FMath::Sin(PI * Ease);
	const float Edge = Track ? FMath::Max(Track->GetWidthAtDistance(Track->GetDistanceAlongTrack(GridCenter)) * 0.5f - 170.f, 400.f) : 700.f;
	const FVector Pos = GridCenter + GridForward * (FMath::Cos(Theta) * Radius) + GridRight * FMath::Min(FMath::Sin(Theta) * Radius, Edge) + FVector::UpVector * Height;
	FVector LookAt = GridCenter + GridForward * FMath::Lerp(500.f, -600.f, Ease) + FVector::UpVector * 80.f;
	if (PlayerCar && ApexLens::IsEnabled())
	{
		// Held on the player's car at first, the others passing out of focus in front of it.
		LookAt = FMath::Lerp(LookAt, PlayerCar->GetActorLocation() + FVector::UpVector * 40.f, 0.8f * (1.f - FMath::SmoothStep(0.45f, 0.95f, A)));
	}
	OrbitCamera->SetActorLocationAndRotation(Pos, (LookAt - Pos).Rotation());

	// The flyby is filmed: a longer lens held on the player's car, the rest of the grid and the street falling out of focus. The
	// aperture closes before the view blends to the chase camera, which has no depth of field.
	if (UCameraComponent* Lens = OrbitCamera->GetCameraComponent())
	{
		Lens->SetFieldOfView(ApexLens::IsEnabled() ? FMath::Lerp(38.f, 62.f, FMath::SmoothStep(0.3f, 1.f, A)) : 62.f);
		const float Open = Phase == EApexRacePhase::PreRace ? 1.f - FMath::SmoothStep(0.55f, 0.95f, PhaseTime / FMath::Max(PreRaceDuration, 0.01f)) : 0.f;
		ApexLens::Focus(Lens, PlayerCar ? (float)FVector::Dist(Pos, PlayerCar->GetActorLocation()) : GridRadius, 0.5f, Open);
	}
}

void AApexRaceGameMode::UpdateFinishLens()
{
	// Past the flag the autopilot drives: the lens opens up on the car while the results come in.
	UCameraComponent* Lens = PlayerCar ? PlayerCar->FindComponentByClass<UCameraComponent>() : nullptr;
	if (Lens)
	{
		ApexLens::Focus(Lens, (float)FVector::Dist(Lens->GetComponentLocation(), PlayerCar->GetActorLocation()), 0.7f, FMath::SmoothStep(0.4f, 2.2f, PhaseTime));
	}
}

void AApexRaceGameMode::UpdateCountdown(float DeltaSeconds)
{
	const int32 Num = GetCountdownNumber();
	if (Num != LastCountdownNumber && Num > 0)
	{
		ApexSfx::Play(this, EApexSfx::CountBeep);
	}
	LastCountdownNumber = Num;

	// Track the throttle press for the perfect start.
	const bool bHeld = IsPlayerThrottleHeld();
	if (bHeld && !bThrottleWasHeld)
	{
		ThrottlePressTime = PhaseTime;
	}
	else if (!bHeld)
	{
		ThrottlePressTime = -1.f;
	}
	bThrottleWasHeld = bHeld;

	if (PhaseTime >= CountdownDuration)
	{
		StartRacing();
	}
}

void AApexRaceGameMode::StartRacing()
{
	// Resolve the "pressed slightly before GO" half of the perfect start window.
	const bool bHeld = IsPlayerThrottleHeld();
	if (bHeld && ThrottlePressTime >= 0.f && ThrottlePressTime >= CountdownDuration - PerfectStartWindow)
	{
		bPerfectStartResolved = true;
		GrantPerfectStart();
	}
	else if (bHeld)
	{
		// Held through the countdown: an ordinary launch.
		bThrottleHeldTooEarly = true;
		bPerfectStartResolved = true;
	}
	bThrottleWasHeld = bHeld;

	RaceTime = 0.f;
	EnterPhase(EApexRacePhase::Racing);
	if (bOnlineRace)
	{
		UE_LOG(LogApex, Display, TEXT("ApexDuel: GO offset_ms=%.1f"), -1000.0 * UApexGameInstance::Get(this)->Online().SecondsToStart());
	}
	ApexSfx::Play(this, EApexSfx::CountGo);

	for (FApexRacerTrackState& R : Racers)
	{
		R.Standing.CurrentLapStart = 0.f;
	}
	for (AApexVehicle* V : Vehicles)
	{
		if (!V)
		{
			continue;
		}
		if (bOnlineRace && V != PlayerCar) { continue; }
		V->SetInputEnabled(true);
		if (V != PlayerCar)
		{
			// Good rivals nail the launch sometimes too.
			const UApexAIDriverComponent* AI = V->FindComponentByClass<UApexAIDriverComponent>();
			const float SkillNorm = AI ? FMath::Clamp((AI->Skill - 0.85f) / 0.2f, 0.f, 1.f) : 0.5f;
			if (FMath::FRand() < FMath::Lerp(0.1f, 0.6f, SkillNorm))
			{
				V->ApplyBoostPad(FMath::FRandRange(40.f, 60.f), 1.2f);
			}
		}
	}

	if (OrbitCamera)
	{
		OrbitCamera->Destroy();
		OrbitCamera = nullptr;
	}
}

void AApexRaceGameMode::UpdatePerfectStart(float DeltaSeconds)
{
	if (bPerfectStartResolved)
	{
		return;
	}
	const bool bHeld = IsPlayerThrottleHeld();
	if (bHeld && !bThrottleWasHeld && RaceTime <= PerfectStartWindow)
	{
		bPerfectStartResolved = true;
		GrantPerfectStart();
	}
	else if (RaceTime > PerfectStartWindow)
	{
		bPerfectStartResolved = true;
	}
	bThrottleWasHeld = bHeld;
}

bool AApexRaceGameMode::IsPlayerThrottleHeld() const
{
	if (const APlayerController* PC = GetPlayerController())
	{
		// UE-API-CHECK: IsInputKeyDown/GetInputAnalogKeyState still reflect raw key state with Enhanced Input (UEnhancedPlayerInput : UPlayerInput).
		if (PC->IsInputKeyDown(EKeys::W) || PC->IsInputKeyDown(EKeys::Up) ||
			PC->GetInputAnalogKeyState(EKeys::Gamepad_RightTriggerAxis) > 0.35f)
		{
			return true;
		}
	}
	#if PLATFORM_IOS
	// Auto acceleration is never a timed start. Only a real press can earn the bonus.
	if (const AApexPlayerController* PC = Cast<AApexPlayerController>(GetPlayerController()); PC && PC->UsingTouchDrive())
	{
		return PC->MobileLaunchPressed();
	}
#endif
	// CONTRACT-REQUEST: AApexVehicle::GetThrottle() should report the raw throttle input even while SetInputEnabled(false),
	// so a rebinding in AApexPlayerController still counts for the perfect start.
	return PlayerCar && PlayerCar->GetThrottle() > 0.5f;
}

void AApexRaceGameMode::GrantPerfectStart()
{
	if (!PlayerCar)
	{
		return;
	}
	PlayerCar->ApplyBoostPad(70.f, 1.5f);
	PlayerCar->AddNitro(0.25f);
	ApexSfx::Play(this, EApexSfx::PerfectNitro);
	if (AApexHUD* HUD = GetApexHUD())
	{
		HUD->PushPopup(LOCTEXT("PerfectStart", "PERFECT START!"), FLinearColor(0.f, 0.95f, 1.f), 1.3f);
	}
}

void AApexRaceGameMode::OnPlayerFinished()
{
	if (bOnlineRace)
	{
		FinishPose = PlayerCar->GetActorTransform();
		PlayerCar->SetInputEnabled(false);
		UE_LOG(LogApex, Display, TEXT("ApexDuel: checkpoint lap completed in %.3f s; awaiting room"), RaceTime);
		return;
	}
	if (PlayerCar) { PlayerCar->BankFinishDrift(); }
	EnterPhase(EApexRacePhase::Finished);
	ApexSfx::Play(this, EApexSfx::Finish);
	BuildAndSubmitResult();

	// Victory lap: an autopilot takes the wheel while the rest of the pack comes home. It ticks after the
	// player controller, so its inputs win each frame, and the player keeps the chase cam and HUD.
	if (PlayerCar && !PlayerCar->FindComponentByClass<UApexAIDriverComponent>())
	{
		UApexAIDriverComponent* AI = NewObject<UApexAIDriverComponent>(PlayerCar, UApexAIDriverComponent::StaticClass(), TEXT("FinishAutopilot"));
		AI->SetAutopilot(true);
		AI->SetPersonality(0.95f, 0.f, 0.f);
		if (APlayerController* PC = GetPlayerController())
		{
			AI->AddTickPrerequisiteActor(PC);
		}
		PlayerCar->AddInstanceComponent(AI);
		// UE-API-CHECK: RegisterComponent on an actor that has begun play also calls the component's BeginPlay.
		AI->RegisterComponent();
	}
}

int32 AApexRaceGameMode::CampaignProgress(int32 EventIndex) const
{
	if (bOnlineRace || !ApexCareer::Valid(EventIndex)) { return 0; }
	switch (ApexCareer::Tour[EventIndex].Target)
	{
	case ApexCareer::Skill::Score: return PlayerScore;
	case ApexCareer::Skill::Drift: return PlayerDriftPoints;
	case ApexCareer::Skill::Nitro: return PlayerNitroCombos;
	case ApexCareer::Skill::Pass: return PlayerOvertakes;
	case ApexCareer::Skill::Roll: return PlayerBarrelRolls;
	case ApexCareer::Skill::Spin: return PlayerSpins;
	case ApexCareer::Skill::NearMiss: return PlayerNearMisses;
	case ApexCareer::Skill::Takedown: return PlayerTakedowns;
	case ApexCareer::Skill::Air: return PlayerBigAir;
	}
	return 0;
}

void AApexRaceGameMode::BuildAndSubmitResult()
{
	if (bResultSubmitted)
	{
		return;
	}
	const FApexRacerTrackState* P = PlayerRacer();
	if (!P || !P->Standing.bFinished || P->FinishOrder < 1) { return; }

	FApexRaceResult Res;
	Res.bValid = true;
	Res.TrackId = TrackId;
	// Finished racers rank by finish order, all of them ahead of anyone still racing.
	Res.Position = FMath::Max(1, P->FinishOrder);
	Res.NumRacers = Racers.Num();
	Res.TotalTime = P->Standing.FinishTime;
	Res.BestLap = P->Standing.BestLap;
	Res.Takedowns = PlayerTakedowns;
	Res.NearMisses = PlayerNearMisses;
	Res.Stunts = PlayerStunts;
	Res.Score = PlayerScore;

	PendingResult = Res;
	bResultSubmitted = true;
	if (UApexGameInstance* GI = UApexGameInstance::Get(this))
	{
		GI->SubmitRaceResult(Res, CampaignProgress(GI->ActiveEvent()));
		PendingResult = GI->LastResult;
	}
}

bool AApexRaceGameMode::WasSkipPressed() const
{
	const APlayerController* PC = GetPlayerController();
	if (!PC)
	{
		return false;
	}
	if (PC->WasInputKeyJustPressed(EKeys::Enter) || PC->WasInputKeyJustPressed(EKeys::Escape) || PC->WasInputKeyJustPressed(EKeys::Gamepad_FaceButton_Bottom))
	{
		return true;
	}
	static TArray<FKey> All;
	if (All.Num() == 0)
	{
		EKeys::GetAllKeys(All);
		All.RemoveAll([](const FKey& K) { return K.IsAnalog() || K.IsTouch() || K.IsGesture() || K.IsDeprecated() || !K.IsValid() || K == EKeys::AnyKey; });
	}
	static const FKey Driving[] = { EKeys::W, EKeys::A, EKeys::S, EKeys::D, EKeys::Up, EKeys::Down, EKeys::Left, EKeys::Right, EKeys::SpaceBar, EKeys::LeftShift, EKeys::RightShift,
		EKeys::N, EKeys::Q, EKeys::E, EKeys::Gamepad_RightTrigger, EKeys::Gamepad_LeftTrigger, EKeys::Gamepad_LeftShoulder, EKeys::Gamepad_RightShoulder, EKeys::Gamepad_FaceButton_Left,
		EKeys::Gamepad_LeftStick_Left, EKeys::Gamepad_LeftStick_Right, EKeys::Gamepad_LeftStick_Up, EKeys::Gamepad_LeftStick_Down,
		EKeys::Gamepad_RightStick_Left, EKeys::Gamepad_RightStick_Right, EKeys::Gamepad_RightStick_Up, EKeys::Gamepad_RightStick_Down };
	for (const FKey& K : All)
	{
		if (PC->WasInputKeyJustPressed(K) && (ResultsTimer > ResultsSkipAfter + 1.2f || !MakeArrayView(Driving).Contains(K)))
		{
			return true;
		}
	}
	return false;
}

void AApexRaceGameMode::ShowResults()
{
	bResultsShown = true;
	if (GEngine)
	{
		GEngine->ForceGarbageCollection(false);   // not a full purge: that was one 1.3 s frame
	}
	if (AApexHUD* HUD = GetApexHUD())
	{
		HUD->ShowResults();
	}
}

void AApexRaceGameMode::RestartRace()
{
	if (bOnlineRace)
	{
		QuitToMenu(); // a rematch needs a fresh room, never reset the shared clock locally
		return;
	}
	UGameplayStatics::SetGlobalTimeDilation(this, 1.f);
	UGameplayStatics::SetGamePaused(this, false);
	if (UApexGameInstance* GI = UApexGameInstance::Get(this))
	{
		GI->StartRace(); // reopens /Game/Maps/Race with the same selection
		return;
	}
	UGameplayStatics::OpenLevel(this, FName(*UGameplayStatics::GetCurrentLevelName(this, true)));
}

void AApexRaceGameMode::QuitToMenu()
{
	UGameplayStatics::SetGlobalTimeDilation(this, 1.f);
	UGameplayStatics::SetGamePaused(this, false);
	if (UApexGameInstance* GI = UApexGameInstance::Get(this))
	{
		GI->ReturnToMenu();
		return;
	}
	UGameplayStatics::OpenLevel(this, FName(TEXT("/Game/Maps/MainMenu")));
}

// =============================================================================================
// Progress tracking
// =============================================================================================

float AApexRaceGameMode::Wrap(float D) const
{
	float R = FMath::Fmod(D, LapLength);
	if (R < 0.f)
	{
		R += LapLength;
	}
	return R >= LapLength ? 0.f : R;
}

float AApexRaceGameMode::SignedWrap(float D) const
{
	const float R = Wrap(D);
	return R > LapLength * 0.5f ? R - LapLength : R;
}

float AApexRaceGameMode::ToRaceDist(float SplineDist) const
{
	return Wrap(SplineDist - StartLineDistance);
}

float AApexRaceGameMode::CheckpointOffset(int32 FromIndex, int32 ToIndex) const
{
	if (FromIndex == ToIndex)
	{
		return 0.f;
	}
	const float Off = Wrap(Checkpoints[ToIndex] - Checkpoints[FromIndex]);
	return Off <= 0.f ? LapLength : Off;
}

FApexRacerTrackState* AApexRaceGameMode::FindRacer(const AApexVehicle* Vehicle)
{
	if (!Vehicle)
	{
		return nullptr;
	}
	for (int32 i = 0; i < Vehicles.Num(); ++i)
	{
		if (Vehicles[i] == Vehicle && Racers.IsValidIndex(i))
		{
			return &Racers[i];
		}
	}
	return nullptr;
}

const FApexRacerTrackState* AApexRaceGameMode::FindRacer(const AApexVehicle* Vehicle) const
{
	return const_cast<AApexRaceGameMode*>(this)->FindRacer(Vehicle);
}

FApexRacerTrackState* AApexRaceGameMode::PlayerRacer()
{
	return FindRacer(PlayerCar);
}

float AApexRaceGameMode::GetRacerProgress(const AApexVehicle* Vehicle) const
{
	const FApexRacerTrackState* R = FindRacer(Vehicle);
	return R ? R->Standing.TotalProgress : 0.f;
}

float AApexRaceGameMode::GetProgressGapToPlayer(const AApexVehicle* Vehicle) const
{
	const FApexRacerTrackState* R = FindRacer(Vehicle);
	const FApexRacerTrackState* P = FindRacer(PlayerCar);
	if (!R || !P || R == P)
	{
		return 0.f;
	}
	return R->Standing.TotalProgress - P->Standing.TotalProgress;
}

int32 AApexRaceGameMode::GetRacerPosition(const AApexVehicle* Vehicle) const
{
	const FApexRacerTrackState* R = FindRacer(Vehicle);
	return R ? R->Standing.Position : 0;
}

void AApexRaceGameMode::UpdateProgress(float DeltaSeconds)
{
	const bool bRacing = (Phase == EApexRacePhase::Racing || Phase == EApexRacePhase::Finished);
	const int32 HomeBefore = FinishCounter;
	for (FApexRacerTrackState& R : Racers)
	{
		if (bOnlineRace && !R.Standing.bIsPlayer) { continue; }
		UpdateRacer(R, bRacing ? DeltaSeconds : 0.f);
		if (bOnlineRace) { R.Standing.TotalProgress = FMath::Max(0.f, R.Standing.TotalProgress); }
	}
	if (FinishCounter > HomeBefore)
	{
		// Two over the line in one frame: the time decides, not who stands first in the list.
		TArray<FApexRacerTrackState*, TInlineAllocator<8>> Home;
		for (FApexRacerTrackState& R : Racers) { if (R.FinishOrder > HomeBefore) { Home.Add(&R); } }
		Home.Sort([](const FApexRacerTrackState& A, const FApexRacerTrackState& B) { return A.Standing.FinishTime < B.Standing.FinishTime; });
		bool bPlayerHome = false;
		for (int32 i = 0; i < Home.Num(); ++i)
		{
			Home[i]->FinishOrder = HomeBefore + 1 + i;
			bPlayerHome |= Home[i]->Standing.bIsPlayer;
			AApexVehicle* V = Home[i]->Standing.Vehicle.Get();
			if (V && V != PlayerCar)
			{
				// Race over for this one: a cool-down lap out of everybody's way.
				if (UApexAIDriverComponent* AI = V->FindComponentByClass<UApexAIDriverComponent>()) { AI->SetAutopilot(true); }
			}
		}
		UpdatePositions();
		if (bPlayerHome && Phase == EApexRacePhase::Racing)
		{
			OnPlayerFinished();
		}
	}
	UpdatePositions();

	if (Phase == EApexRacePhase::Racing)
	{
		// A delayed rival can cross the player's position repeatedly during network recovery.
		if (!bOnlineRace) { UpdateOvertakes(DeltaSeconds); }
		UpdatePlayerShortcut(DeltaSeconds);
		UpdateWrongWay(DeltaSeconds);
	}
	else
	{
		bPlayerWrongWay = false;
	}
}

void AApexRaceGameMode::UpdateRacer(FApexRacerTrackState& R, float DeltaSeconds)
{
	AApexVehicle* V = R.Standing.Vehicle.Get();
	const int32 N = Checkpoints.Num();
	if (!V || N == 0)
	{
		return;
	}

	R.StepPart = 1.f;
	const FVector Loc = V->GetActorLocation();
	R.SplineDist = Track->GetDistanceAlongTrack(Loc);
	const float D = ToRaceDist(R.SplineDist);

	if (R.Standing.bFinished)
	{
		R.LastRaceDist = D;
		R.Standing.LapDistance = 0.f;
		R.Standing.TotalProgress = TotalLaps * LapLength;
		return;
	}

	// Before GO nobody can pass anything; just keep the reference fresh.
	if (DeltaSeconds <= 0.f)
	{
		R.LastRaceDist = D;
	}
	else
	{
		// 1) Crossing detection: only forward moves of physically plausible size count. Bigger jumps
		//    (respawn teleports, projection flips) resync silently and are handled by the skip window.
		const float Delta = SignedWrap(D - R.LastRaceDist);
		const float SpeedCms = V->GetVelocity().Size();
		const float MaxStep = FMath::Max(4000.f, SpeedCms * DeltaSeconds * 3.f + 1500.f);
		if (Delta > 0.f && Delta <= MaxStep)
		{
			ProcessForwardMove(R, R.LastRaceDist, Delta);
		}
		R.LastRaceDist = D;
		if (R.Standing.bFinished)
		{
			R.Standing.LapDistance = 0.f;
			R.Standing.TotalProgress = TotalLaps * LapLength;
			return;
		}

		// 2) Missed-checkpoint resync: the racer is driving forward, on track (shortcuts count as track),
		//    but beyond the skip window — e.g. a shortcut whose projection jumped several gates at once.
		//    After a second of that, accept the route and pass every gate behind it.
		const int32 WindowEnd = (R.LastCP + 1 + MaxCheckpointSkip) % N;
		const float WindowOff = CheckpointOffset(R.LastCP, WindowEnd);
		const float AheadOff = Wrap(D - Checkpoints[R.LastCP]);
		if (AheadOff < LapLength * 0.5f && AheadOff > WindowOff + 500.f && AheadOff < WindowOff + LapLength * 0.2f)
		{
			const FVector TrackFwd = Track->GetTransformAtDistance(R.SplineDist).GetRotation().GetForwardVector();
			const bool bMovingForward = FVector::DotProduct(V->GetVelocity(), TrackFwd) > 800.f;
			if (bMovingForward && !V->IsWrecked() && !Track->IsOffTrack(Loc))
			{
				R.MissedTimer += DeltaSeconds;
			}
			else
			{
				R.MissedTimer = FMath::Max(0.f, R.MissedTimer - DeltaSeconds);
			}
			if (R.MissedTimer > 1.f)
			{
				R.MissedTimer = 0.f;
				for (int32 Guard = 0; Guard < N && !R.Standing.bFinished; ++Guard)
				{
					const int32 NextIdx = (R.LastCP + 1) % N;
					if (SignedWrap(Checkpoints[NextIdx] - D) >= 0.f)
					{
						break; // next gate is ahead of us again
					}
					PassCheckpoint(R, NextIdx);
				}
				if (R.Standing.bFinished)
				{
					R.Standing.LapDistance = 0.f;
					R.Standing.TotalProgress = TotalLaps * LapLength;
					return;
				}
			}
		}
		else
		{
			R.MissedTimer = 0.f;
		}
	}

	// 3) Continuous progress for positions, anchored to the last passed gate so reversing over the
	//    line or projection glitches can never inflate it.
	const int32 WindowEnd = (R.LastCP + 1 + MaxCheckpointSkip) % N;
	const float WindowOff = CheckpointOffset(R.LastCP, WindowEnd);
	float Off = Wrap(D - Checkpoints[R.LastCP]);
	if (Off > LapLength * 0.5f)
	{
		Off -= LapLength;
	}
	Off = FMath::Clamp(Off, -LapLength * 0.25f, WindowOff + 2000.f);
	const float Base = Checkpoints[R.LastCP] - (R.bStarted ? 0.f : LapLength);
	R.Standing.LapDistance = Base + Off;
	R.Standing.TotalProgress = R.Standing.Lap * LapLength + R.Standing.LapDistance;
	R.Standing.NextCheckpoint = (R.LastCP + 1) % N;
}

void AApexRaceGameMode::ProcessForwardMove(FApexRacerTrackState& R, float From, float Delta)
{
	const int32 N = Checkpoints.Num();
	const int32 MaxSkip = FMath::Clamp(MaxCheckpointSkip, 0, FMath::Max(0, N - 2));
	for (int32 Guard = 0; Guard < N; ++Guard)
	{
		// Farthest gate in the window [next, next + MaxSkip] that the segment From -> From + Delta crosses.
		int32 Best = -1;
		for (int32 K = MaxSkip; K >= 0; --K)
		{
			const int32 Idx = (R.LastCP + 1 + K) % N;
			const float Off = Wrap(Checkpoints[Idx] - From);
			if (Off < Delta)
			{
				Best = K;
				R.StepPart = FMath::Clamp(Off / FMath::Max(Delta, 1.f), 0.f, 1.f);
				break;
			}
		}
		if (Best < 0)
		{
			return;
		}
		// Passing gate next+K implies the (at most MaxSkip) gates before it: a shortcut may bypass them.
		for (int32 K = 0; K <= Best; ++K)
		{
			PassCheckpoint(R, (R.LastCP + 1) % N);
			if (R.Standing.bFinished)
			{
				return;
			}
		}
	}
}

void AApexRaceGameMode::PassCheckpoint(FApexRacerTrackState& R, int32 Index)
{
	R.LastCP = Index;
	if (Index == 0)
	{
		PassStartLine(R);
	}
}

void AApexRaceGameMode::PassStartLine(FApexRacerTrackState& R)
{
	if (!R.bStarted)
	{
		// First crossing from the grid: lap 1 has begun (timed from GO).
		R.bStarted = true;
		return;
	}

	FApexRacerStanding& S = R.Standing;
	const float CrossedAt = RaceTime - (1.f - R.StepPart) * GetWorld()->GetDeltaSeconds();   // on the line, not at the end of the frame
	const float LapTime = CrossedAt - S.CurrentLapStart;
	S.Lap++;
	if (LapTime > 1.f && (S.BestLap <= 0.f || LapTime < S.BestLap))
	{
		S.BestLap = LapTime;
	}
	S.CurrentLapStart = CrossedAt;

	if (S.bIsPlayer)
	{
		OnPlayerLapCompleted.Broadcast(S.Lap, LapTime);
		if (PlayerCar)
		{
			// A lap without touching a wall is the hardest thing to do here.
			if (PlayerCar->Stats.WallHits == LapWallHits && PlayerCar->Stats.Wrecks == LapWrecks)
			{
				PlayerScore += CleanLapPoints;
				if (AApexHUD* HUD = GetApexHUD())
				{
					HUD->PushPopup(FText::Format(LOCTEXT("CleanLap", "CLEAN LAP  +{0}"), FText::AsNumber(CleanLapPoints)), FLinearColor(0.15f, 1.f, 0.5f), 1.f);
				}
			}
			LapWallHits = PlayerCar->Stats.WallHits;
			LapWrecks = PlayerCar->Stats.Wrecks;
		}
		LastShortcutAwardLap = -1; // shortcuts can pay out again on the new lap
	}

	if (S.Lap >= TotalLaps)
	{
		S.bFinished = true;
		S.FinishTime = CrossedAt;
		R.FinishOrder = ++FinishCounter;   // (settled, and the player's finish handled, in UpdateProgress)
	}
}

void AApexRaceGameMode::UpdatePositions()
{
	const int32 Num = Racers.Num();
	if (PositionOrder.Num() != Num)
	{
		PositionOrder.SetNum(Num);
	}
	for (int32 i = 0; i < Num; ++i)
	{
		PositionOrder[i] = i;
	}

	// Player tallies live on the game mode; mirror them into the standing.
	if (FApexRacerTrackState* P = PlayerRacer())
	{
		P->Standing.Score = PlayerScore;
		P->Standing.Takedowns = PlayerTakedowns;
	}

	const TArray<FApexRacerTrackState>& R = Racers;
	auto LiveOrder = [&](int32 Slot)
	{
		const FApexRacerStanding& S = R[Slot].Standing;
		return ApexOnlineGrid::LiveOrder(S.bFinished, R[Slot].OnlinePlace, S.bOnlineStale,
			FMath::RoundToInt(S.TotalProgress), FMath::RoundToInt(LapLength));
	};
	PositionOrder.Sort([&](int32 A, int32 B)
	{
		if (bOnlineRace)
		{
			const int32 First = LiveOrder(A), Second = LiveOrder(B);
			return First == Second ? A < B : First < Second;
		}
		const FApexRacerStanding& SA = R[A].Standing;
		const FApexRacerStanding& SB = R[B].Standing;
		if (SA.bFinished != SB.bFinished)
		{
			return SA.bFinished;
		}
		if (SA.bFinished)
		{
			return R[A].FinishOrder < R[B].FinishOrder;
		}
		if (!FMath::IsNearlyEqual(SA.TotalProgress, SB.TotalProgress, 1.f))
		{
			return SA.TotalProgress > SB.TotalProgress;
		}
		return A < B;
	});

	AApexRaceGameState* GS = GetRaceGameState();
	if (GS && GS->Standings.Num() != Num)
	{
		GS->Standings.SetNum(Num);
	}
	for (int32 p = 0; p < Num; ++p)
	{
		FApexRacerTrackState& Racer = Racers[PositionOrder[p]];
		Racer.Standing.Position = p + 1;
		if (bOnlineRace)
		{
			if (Racer.Standing.bOnlineStale) { Racer.Standing.Position = 0; }
			else if (p > 0 && LiveOrder(PositionOrder[p]) == LiveOrder(PositionOrder[p - 1]))
			{
				Racer.Standing.Position = Racers[PositionOrder[p - 1]].Standing.Position;
			}
		}
		if (GS)
		{
			GS->Standings[p] = Racer.Standing;
		}
	}
}

void AApexRaceGameMode::UpdateOvertakes(float DeltaSeconds)
{
	const FApexRacerTrackState* P = PlayerRacer();
	if (!P || P->Standing.bFinished)
	{
		return;
	}
	const int32 Pos = P->Standing.Position;
	if (OvertakeRefPosition == 0)
	{
		OvertakeRefPosition = Pos;
		PendingPosition = Pos;
		return;
	}
	if (Pos == OvertakeRefPosition)
	{
		PendingPosition = Pos;
		PendingPositionTimer = 0.f;
		return;
	}
	if (Pos != PendingPosition)
	{
		PendingPosition = Pos;
		PendingPositionTimer = 0.f;
	}
	PendingPositionTimer += DeltaSeconds;
	if (PendingPositionTimer >= OvertakeHoldSeconds)
	{
		for (int32 Gained = OvertakeRefPosition - Pos; Gained > 0; --Gained)
		{
			float& Paid = OvertakePaidAt[FMath::Clamp(Pos + Gained - 1, 0, 15)];
			if (Paid <= 0.f || RaceTime - Paid > 12.f)
			{
				++PlayerOvertakes;
				AwardPlayerRaceEvent(EApexScoreEvent::Overtake, (float)PointsFor(EApexScoreEvent::Overtake, 0.f));
			}
			Paid = RaceTime;
		}
		OvertakeRefPosition = Pos;
		PendingPositionTimer = 0.f;
	}
}

void AApexRaceGameMode::UpdatePlayerShortcut(float DeltaSeconds)
{
	const FApexRacerTrackState* P = PlayerRacer();
	if (!P || !PlayerCar || P->Standing.bFinished)
	{
		return;
	}
	const float SplineDist = P->SplineDist;
	int32 AheadIdx = INDEX_NONE;
	const bool bAhead = Track->GetShortcutAhead(SplineDist, 5000.f, AheadIdx) && AheadIdx >= 0;

	if (PendingShortcut == INDEX_NONE)
	{
		if (bAhead)
		{
			PendingShortcut = AheadIdx;
			PendingShortcutExpire = 0.f;
			ShortcutOnTime = 0.f;
		}
		return;
	}

	USplineComponent* Spline = Track->GetShortcutSpline(PendingShortcut);
	if (!Spline)
	{
		PendingShortcut = INDEX_NONE;
		return;
	}

	const FVector Loc = PlayerCar->GetActorLocation();
	const FVector Closest = Spline->FindLocationClosestToWorldLocation(Loc, ESplineCoordinateSpace::World);
	const float HalfWidth = Track->GetWidthAtDistance(SplineDist) * 0.5f;
	const bool bOnShortcut = FVector::DistSquared(Closest, Loc) < FMath::Square(900.f)
		&& FMath::Abs(Track->GetLateralOffset(Loc)) > HalfWidth + 150.f;

	if (bOnShortcut)
	{
		PendingShortcutExpire = 0.f;
		ShortcutOnTime += DeltaSeconds;
		const bool bAlreadyPaid = (LastShortcutAwardLap == P->Standing.Lap && LastShortcutAwardIndex == PendingShortcut);
		if (ShortcutOnTime >= ShortcutConfirmSeconds && !bAlreadyPaid)
		{
			AwardPlayerRaceEvent(EApexScoreEvent::Shortcut, (float)PointsFor(EApexScoreEvent::Shortcut, 0.f));
			LastShortcutAwardLap = P->Standing.Lap;
			LastShortcutAwardIndex = PendingShortcut;
			PendingShortcut = INDEX_NONE;
		}
	}
	else if (!(bAhead && AheadIdx == PendingShortcut))
	{
		// Branch is behind us and we are not on it: took the main road.
		PendingShortcutExpire += DeltaSeconds;
		if (PendingShortcutExpire > 2.f)
		{
			PendingShortcut = INDEX_NONE;
		}
	}
}

void AApexRaceGameMode::UpdateWrongWay(float DeltaSeconds)
{
	const FApexRacerTrackState* P = PlayerRacer();
	if (!P || !PlayerCar || PlayerCar->IsWrecked() || PlayerCar->IsAirborne())
	{
		WrongWayTimer = 0.f;
		bPlayerWrongWay = false;
		return;
	}
	const FVector TrackFwd = Track->GetTransformAtDistance(P->SplineDist).GetRotation().GetForwardVector();
	const float Along = FVector::DotProduct(PlayerCar->GetVelocity(), TrackFwd);
	const float Facing = FVector::DotProduct(PlayerCar->GetActorForwardVector(), TrackFwd);
	const bool bWrong = (Along < -500.f && Facing < 0.f) || (Facing < -0.6f && PlayerCar->GetForwardSpeedKmh() > 5.f);
	WrongWayTimer = bWrong ? WrongWayTimer + DeltaSeconds : 0.f;
	bPlayerWrongWay = WrongWayTimer > WrongWayDelay;
}

// =============================================================================================
// Score
// =============================================================================================

int32 AApexRaceGameMode::PointsFor(EApexScoreEvent Event, float Value)
{
	switch (Event)
	{
	case EApexScoreEvent::NearMiss:       return 100;
	case EApexScoreEvent::Takedown:       return Value > 1.5f ? 2500 : 1500;   // 2 = the rival who took us out
	case EApexScoreEvent::BarrelRoll:     return 400;
	case EApexScoreEvent::FlatSpin:       return 300;
	case EApexScoreEvent::BigAir:         return FMath::RoundToInt(100.f * FMath::Max(0.f, Value));
	case EApexScoreEvent::Drift:          return FMath::RoundToInt(FMath::Max(0.f, Value));
	case EApexScoreEvent::PerfectNitro:   return 100;
	case EApexScoreEvent::Shockwave:      return 150;
	case EApexScoreEvent::Overtake:       return 250;
	case EApexScoreEvent::Shortcut:       return 300;
	case EApexScoreEvent::KnockdownCombo: return 1000 * FMath::Max(0, FMath::RoundToInt(Value) - 1);
	default:                              return 0;
	}
}

void AApexRaceGameMode::HandlePlayerScoreEvent(EApexScoreEvent Event, float Value)
{
	// Only racing counts: nothing can happen before GO, and the post-finish autopilot lap is free.
	if (Phase != EApexRacePhase::Racing)
	{
		return;
	}
	// The game mode runs its own takedown-combo counter below; ignore the vehicle's copy so it isn't scored twice.
	if (Event == EApexScoreEvent::KnockdownCombo)
	{
		return;
	}
	PlayerScore += PointsFor(Event, Value);

	switch (Event)
	{
	case EApexScoreEvent::NearMiss:
		++PlayerNearMisses;
		break;
	case EApexScoreEvent::BarrelRoll:
		++PlayerBarrelRolls;
		++PlayerStunts;
		break;
	case EApexScoreEvent::PerfectNitro:
	case EApexScoreEvent::Shockwave:
		++PlayerNitroCombos;
		break;
	case EApexScoreEvent::FlatSpin:
		++PlayerSpins;
		++PlayerStunts;
		break;
	case EApexScoreEvent::BigAir:
		++PlayerBigAir;
		++PlayerStunts;
		PlayerBestAir = FMath::Max(PlayerBestAir, Value);
		break;
	case EApexScoreEvent::Drift:
	{
		const int32 Points = PointsFor(Event, Value);
		PlayerDriftPoints += Points;
		PlayerBestDrift = FMath::Max(PlayerBestDrift, Points);
		break;
	}
	case EApexScoreEvent::Takedown:
	{
		++PlayerTakedowns;
		TakedownCombo = (RaceTime - LastTakedownTime <= TakedownComboWindow) ? TakedownCombo + 1 : 1;
		LastTakedownTime = RaceTime;
		if (TakedownCombo >= 2)
		{
			AwardPlayerRaceEvent(EApexScoreEvent::KnockdownCombo, (float)TakedownCombo);
		}
		break;
	}
	default:
		break;
	}
}

void AApexRaceGameMode::HandlePlayerVictim(AActor* Victim, bool bRival)
{
	if (!bRival && Phase == EApexRacePhase::Racing)
	{
		++PlayerSmashes;
		PlayerScore += SmashPoints;
	}
}

void AApexRaceGameMode::AwardPlayerRaceEvent(EApexScoreEvent Event, float Value)
{
	if (Phase != EApexRacePhase::Racing)
	{
		return;
	}
	PlayerScore += PointsFor(Event, Value);

	const FVector Loc = PlayerCar ? PlayerCar->GetActorLocation() : FVector::ZeroVector;
	switch (Event)
	{
	case EApexScoreEvent::Overtake:       ApexSfx::Play(this, EApexSfx::Whoosh, Loc, 0.7f); break;
	case EApexScoreEvent::Shortcut:       ApexSfx::Play(this, EApexSfx::UIConfirm, Loc, 0.8f); break;
	case EApexScoreEvent::KnockdownCombo: ApexSfx::Play(this, EApexSfx::Takedown, Loc, 1.f); break;
	default: break;
	}
	OnPlayerRaceEvent.Broadcast(Event, Value);
}

void AApexRaceGameMode::NotifyRacerScoreEvent(AApexVehicle* Vehicle, EApexScoreEvent Event, float Value)
{
	if (!HasRaceStarted() || Vehicle == PlayerCar)
	{
		return; // the player's car is scored by HandlePlayerScoreEvent
	}
	FApexRacerTrackState* R = FindRacer(Vehicle);
	if (!R || R->Standing.bFinished)
	{
		return;
	}
	R->Standing.Score += PointsFor(Event, Value);
	if (Event == EApexScoreEvent::Takedown)
	{
		R->Standing.Takedowns++;
	}
}

APlayerController* AApexRaceGameMode::GetPlayerController() const
{
	if (PlayerCar)
	{
		if (APlayerController* PC = Cast<APlayerController>(PlayerCar->GetController()))
		{
			return PC;
		}
	}
	const UWorld* World = GetWorld();
	return World ? World->GetFirstPlayerController() : nullptr;
}

AApexHUD* AApexRaceGameMode::GetApexHUD() const
{
	const APlayerController* PC = GetPlayerController();
	return PC ? Cast<AApexHUD>(PC->GetHUD()) : nullptr;
}

// =============================================================================================
// -ApexFlowTest (scripted session: see AApexMenuGameMode::TickFlowTest for the menu half)
// =============================================================================================

void AApexRaceGameMode::FlowShot(const TCHAR* Name)
{
	const FString File = FString::Printf(TEXT("%s.png"), Name);
	FScreenshotRequest::RequestScreenshot(File, /*bShowUI=*/true, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogApex, Display, TEXT("ApexFlow: shot %s (phase=%d wrongway=%d paused=%d)"), *File, int32(Phase), bPlayerWrongWay ? 1 : 0,
		UGameplayStatics::IsGamePaused(this) ? 1 : 0);
}

bool AApexRaceGameMode::TickFlowTest(float DeltaTime)
{
	const double Now = FPlatformTime::Seconds();
	AApexHUD* HUD = GetApexHUD();

	// Keys go through Slate like real ones (down now, up a moment later so Enhanced Input sees a press).
	auto Press = [this, Now](const FKey& Key)
	{
		ApexMenu::InjectKey(Key, true);
		FlowHeldKey = Key;
		FlowKeyUpAt = Now + 0.15;
		UE_LOG(LogApex, Display, TEXT("ApexFlow: press %s"), *Key.ToString());
	};
	if (FlowKeyUpAt > 0.0 && Now >= FlowKeyUpAt)
	{
		ApexMenu::InjectKey(FlowHeldKey, false);
		FlowKeyUpAt = -1.0;
	}

	// Each step fires once, in order, when its clock passes its time.
	auto Due = [this, Now](int32 Step, double Clock, double At)
	{
		if (FlowStep == Step && Clock > 0.0 && Now - Clock >= At)
		{
			++FlowStep;
			return true;
		}
		return false;
	};

	if (Phase == EApexRacePhase::Countdown && FlowCountdownClock < 0.0)
	{
		FlowCountdownClock = Now;
	}
	if (Phase == EApexRacePhase::Racing && FlowRacingClock < 0.0)
	{
		FlowRacingClock = Now;
	}
	if (Phase == EApexRacePhase::Finished && FlowFinishClock < 0.0)
	{
		FlowFinishClock = Now;
	}
	if (HUD && HUD->IsResultsOpen() && FlowResultsClock < 0.0)
	{
		FlowResultsClock = Now;
		UE_LOG(LogApex, Display, TEXT("ApexFlow: results open %.1f s after the finish"), FlowFinishClock > 0.0 ? Now - FlowFinishClock : -1.0);
	}

	if (Due(0, FlowCountdownClock, 1.2)) { FlowShot(TEXT("flow_10_countdown")); }
	// Pause with gamepad Start, move in the menu with the D-pad, resume with B.
	if (Due(1, FlowRacingClock, 5.0)) { Press(EKeys::Gamepad_Special_Right); }
	if (Due(2, FlowRacingClock, 6.2))
	{
		UE_LOG(LogApex, Display, TEXT("ApexFlow: pause open=%d"), HUD && HUD->IsPauseMenuOpen() ? 1 : 0);
		FlowShot(TEXT("flow_11_pause"));
	}
	if (Due(3, FlowRacingClock, 6.8)) { Press(EKeys::Gamepad_DPad_Down); }
	if (Due(4, FlowRacingClock, 7.3)) { FlowShot(TEXT("flow_11b_pause_restart")); }
	if (Due(5, FlowRacingClock, 7.8)) { Press(EKeys::Gamepad_DPad_Up); }
	if (Due(6, FlowRacingClock, 8.4)) { Press(EKeys::Gamepad_FaceButton_Right); }
	if (Due(7, FlowRacingClock, 9.4))
	{
		UE_LOG(LogApex, Display, TEXT("ApexFlow: after B pause open=%d paused=%d"), HUD && HUD->IsPauseMenuOpen() ? 1 : 0, UGameplayStatics::IsGamePaused(this) ? 1 : 0);
	}
	// Wrong way: the autopilot lets go, the car is spun round and the player holds W (keyboard throttle).
	if (Due(8, FlowRacingClock, 12.0) && PlayerCar)
	{
		TInlineComponentArray<UApexAIDriverComponent*> Drivers(PlayerCar);
		for (UApexAIDriverComponent* Driver : Drivers)
		{
			Driver->SetComponentTickEnabled(false);
		}
		const FRotator Rot = PlayerCar->GetActorRotation() + FRotator(0.f, 180.f, 0.f);
		PlayerCar->TeleportTo(FTransform(Rot, PlayerCar->GetActorLocation() + FVector(0.f, 0.f, 30.f)), false);
		ApexMenu::InjectKey(EKeys::W, true);
		UE_LOG(LogApex, Display, TEXT("ApexFlow: player turned round, autopilot off (%d), holding W"), Drivers.Num());
	}
	if (Due(9, FlowRacingClock, 15.2))
	{
		UE_LOG(LogApex, Display, TEXT("ApexFlow: wrong way=%d speed=%.0f km/h"), bPlayerWrongWay ? 1 : 0, PlayerCar ? PlayerCar->GetForwardSpeedKmh() : 0.f);
		FlowShot(TEXT("flow_12_wrongway"));
	}
	if (Due(10, FlowRacingClock, 15.6) && PlayerCar)
	{
		ApexMenu::InjectKey(EKeys::W, false);
		TInlineComponentArray<UApexAIDriverComponent*> Drivers(PlayerCar);
		for (UApexAIDriverComponent* Driver : Drivers)
		{
			Driver->SetComponentTickEnabled(true);
		}
		UE_LOG(LogApex, Display, TEXT("ApexFlow: W released, autopilot back on"));
	}
	// Wreck and respawn.
	if (Due(11, FlowRacingClock, 22.0) && PlayerCar)
	{
		PlayerCar->Wreck(nullptr);
		UE_LOG(LogApex, Display, TEXT("ApexFlow: player wrecked=%d"), PlayerCar->IsWrecked() ? 1 : 0);
	}
	if (Due(12, FlowRacingClock, 22.6)) { FlowShot(TEXT("flow_13_wreck")); }
	if (Due(13, FlowRacingClock, 26.0))
	{
		UE_LOG(LogApex, Display, TEXT("ApexFlow: after respawn wrecked=%d"), PlayerCar && PlayerCar->IsWrecked() ? 1 : 0);
		FlowShot(TEXT("flow_14_respawned"));
	}
	// Finish banner, then skip the victory lap with Enter.
	if (FlowStep < 14 && FlowFinishClock > 0.0)
	{
		FlowStep = 14;  // a short race can finish before the mid-race checks ran
	}
	if (Due(14, FlowFinishClock, 1.0)) { FlowShot(TEXT("flow_15_finish")); }
	if (Due(15, FlowFinishClock, 3.0)) { Press(EKeys::Enter); }
	// Results: wait for the count-up, look at RESTART, then GARAGE with gamepad A.
	if (Due(16, FlowResultsClock, 2.8)) { FlowShot(TEXT("flow_16_results")); }
	if (Due(17, FlowResultsClock, 3.4)) { Press(EKeys::Gamepad_DPad_Left); }
	if (Due(18, FlowResultsClock, 3.9)) { FlowShot(TEXT("flow_16b_results_restart")); }
	if (Due(19, FlowResultsClock, 4.4)) { Press(EKeys::Gamepad_DPad_Right); }
	if (Due(20, FlowResultsClock, 5.0)) { Press(EKeys::Gamepad_FaceButton_Bottom); }
	return true;
}

#undef LOCTEXT_NAMESPACE
