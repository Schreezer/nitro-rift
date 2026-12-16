#include "ApexPlayerController.h"

#include "ApexInputConfig.h"
#include "ApexVehicle.h"
#include "ApexHUD.h"
#include "ApexRaceGameMode.h"
#include "ApexRaceGameState.h"

#include "Engine/LocalPlayer.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "EnhancedPlayerInput.h"
#include "InputAction.h"
#include "InputActionValue.h"
#include "InputMappingContext.h"

AApexPlayerController::AApexPlayerController()
{
	bShowMouseCursor = false;
	bEnableClickEvents = false;
	bEnableMouseOverEvents = false;
	// The vehicle owns its camera; don't let control rotation drive anything.
	bAutoManageActiveCameraTarget = true;
}

void AApexPlayerController::EnsureInputConfig()
{
	if (!InputConfig)
	{
		InputConfig = UApexInputConfig::Create(this);
	}
}

void AApexPlayerController::BeginPlay()
{
	Super::BeginPlay();
	EnsureInputConfig();
	AddMappingContext();
	if (IsLocalController() && Vehicle)
	{
		SetRaceInputMode(true);
	}
}

void AApexPlayerController::AddMappingContext()
{
	if (bMappingAdded || !InputConfig || !InputConfig->MappingContext)
	{
		return;
	}
	ULocalPlayer* LP = GetLocalPlayer();
	if (!LP)
	{
		return;
	}
	if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(LP))
	{
		Subsystem->AddMappingContext(InputConfig->MappingContext, 0);
		bMappingAdded = true;
	}
}

void AApexPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();
	EnsureInputConfig();

	// Requires DefaultInputComponentClass=EnhancedInputComponent (set in DefaultInput.ini).
	if (UEnhancedInputComponent* EIC = Cast<UEnhancedInputComponent>(InputComponent))
	{
		EIC->BindAction(InputConfig->Respawn, ETriggerEvent::Started, this, &AApexPlayerController::OnRespawnPressed);
		EIC->BindAction(InputConfig->CameraCycle, ETriggerEvent::Started, this, &AApexPlayerController::OnCameraPressed);
		EIC->BindAction(InputConfig->Pause, ETriggerEvent::Started, this, &AApexPlayerController::OnPausePressed);
		// Continuous inputs are polled in PlayerTick (no missed "Completed" edges, works with any trigger setup).
		EIC->BindActionValue(InputConfig->Throttle);
		EIC->BindActionValue(InputConfig->Brake);
		EIC->BindActionValue(InputConfig->Steer);
		EIC->BindActionValue(InputConfig->Handbrake);
		EIC->BindActionValue(InputConfig->Nitro);
		EIC->BindActionValue(InputConfig->AirRoll);
	}
	else
	{
		UE_LOG(LogApex, Warning, TEXT("AApexPlayerController: InputComponent is not a UEnhancedInputComponent; check DefaultInput.ini"));
	}
	AddMappingContext();
}

void AApexPlayerController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	Vehicle = Cast<AApexVehicle>(InPawn);
	if (Vehicle && Vehicle->IsSpecApplied() && !Vehicle->IsPlayerCar())
	{
		// Car was set up as an AI/default car (e.g. hand-placed in a test map): switch on the player camera, FX and audio.
		Vehicle->SetupFromSpec(Vehicle->GetSpec(), Vehicle->GetPaint(), true);
	}
	EnsureInputConfig();
	AddMappingContext();
	if (Vehicle && IsLocalController())
	{
		SetRaceInputMode(true);
	}
}

void AApexPlayerController::OnUnPossess()
{
	if (Vehicle)
	{
		// leave the car in a neutral state
		Vehicle->SetThrottle(0.f);
		Vehicle->SetBrake(0.f);
		Vehicle->SetSteering(0.f);
		Vehicle->SetHandbrake(false);
		Vehicle->SetNitroHeld(false);
		Vehicle->SetAirRoll(0.f);
	}
	Vehicle = nullptr;
	Super::OnUnPossess();
}

void AApexPlayerController::SetRaceInputMode(bool bRace)
{
	if (bRace)
	{
		bShowMouseCursor = false;
		FInputModeGameOnly Mode;
		SetInputMode(Mode);
	}
	else
	{
		bShowMouseCursor = true;
		FInputModeGameAndUI Mode;
		Mode.SetHideCursorDuringCapture(false);
		SetInputMode(Mode);
	}
}

float AApexPlayerController::GetAxis(const UInputAction* Action) const
{
	if (!Action)
	{
		return 0.f;
	}
	if (const UEnhancedInputComponent* EIC = Cast<UEnhancedInputComponent>(InputComponent))
	{
		return EIC->GetBoundActionValue(Action).Get<float>(); // UE-API-CHECK: UEnhancedInputComponent::GetBoundActionValue
	}
	if (const UEnhancedPlayerInput* EPI = Cast<UEnhancedPlayerInput>(PlayerInput))
	{
		return EPI->GetActionValue(Action).Get<float>();
	}
	return 0.f;
}

bool AApexPlayerController::GetButton(const UInputAction* Action) const
{
	if (!Action)
	{
		return false;
	}
	if (const UEnhancedInputComponent* EIC = Cast<UEnhancedInputComponent>(InputComponent))
	{
		return EIC->GetBoundActionValue(Action).Get<bool>();
	}
	if (const UEnhancedPlayerInput* EPI = Cast<UEnhancedPlayerInput>(PlayerInput))
	{
		return EPI->GetActionValue(Action).Get<bool>();
	}
	return false;
}

void AApexPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime); // processes input

	if (!Vehicle || !InputConfig || IsPaused())
	{
		return;
	}

	const float Throttle = FMath::Clamp(GetAxis(InputConfig->Throttle), 0.f, 1.f);
	const float Brake = FMath::Clamp(GetAxis(InputConfig->Brake), 0.f, 1.f);
	float Steer = FMath::Clamp(GetAxis(InputConfig->Steer), -1.f, 1.f);
	const bool bHandbrake = GetButton(InputConfig->Handbrake);
	const bool bNitro = GetButton(InputConfig->Nitro);
	float Roll = FMath::Clamp(GetAxis(InputConfig->AirRoll), -1.f, 1.f);

	// In the air, handbrake + steer becomes a roll (keyboard players have A/D under their fingers already).
	if (bHandbrake && Vehicle->IsAirborne())
	{
		Roll = FMath::Clamp(Roll + Steer, -1.f, 1.f);
		Steer = 0.f;
	}

	Vehicle->SetThrottle(Throttle);
	Vehicle->SetBrake(Brake);
	Vehicle->SetSteering(Steer);
	Vehicle->SetHandbrake(bHandbrake);
	Vehicle->SetNitroHeld(bNitro);
	Vehicle->SetAirRoll(Roll);
}

void AApexPlayerController::OnRespawnPressed(const FInputActionValue& Value)
{
	if (!Vehicle || IsPaused())
	{
		return;
	}
	// Respawn is a racing tool: not on the grid, and not during the post-finish autopilot lap.
	if (const AApexRaceGameMode* GM = AApexRaceGameMode::Get(this))
	{
		if (GM->GetPhase() != EApexRacePhase::Racing)
		{
			return;
		}
		if (const AApexRaceGameState* GS = GM->GetRaceGameState())
		{
			const FApexRacerStanding* Me = GS->FindStanding(Vehicle);
			if (Me && Me->bFinished)
			{
				return;
			}
		}
	}
	Vehicle->RequestRespawn();
}

void AApexPlayerController::OnCameraPressed(const FInputActionValue& Value)
{
	if (Vehicle && !IsPaused())
	{
		Vehicle->CycleCamera();
	}
}

void AApexPlayerController::OnPausePressed(const FInputActionValue& Value)
{
	if (AApexHUD* ApexHUD = GetHUD<AApexHUD>())
	{
		ApexHUD->TogglePause();
	}
	else if (Vehicle)
	{
		// No race HUD (e.g. a test map): plain pause toggle.
		SetPause(!IsPaused());
	}
}
