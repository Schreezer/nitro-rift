#include "ApexPlayerController.h"

#include "ApexInputConfig.h"
#include "ApexEngineAudioComponent.h"
#include "ApexGameInstance.h"
#include "ApexPadMac.h"
#if PLATFORM_MAC
#include "ApexPadMacPolicy.h"
#include "Framework/Application/SlateApplication.h"
#endif
#include "ApexVehicle.h"
#include "ApexHUD.h"
#include "ApexRaceGameMode.h"
#include "ApexRaceGameState.h"
#if PLATFORM_IOS
#include "ApexMobileControls.h"
#include "Widgets/Layout/SSafeZone.h"
#include "Engine/GameViewportClient.h"
#include "Misc/CoreDelegates.h"
#endif

#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "InputKeyEventArgs.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "EnhancedPlayerInput.h"
#include "InputAction.h"
#include "InputActionValue.h"
#include "InputMappingContext.h"

namespace
{
	TAutoConsoleVariable<int32> CVarRumble(TEXT("apex.Pad.Rumble"), 1,
		TEXT("Gamepad vibration and trigger resistance. 0: off. 1: while a gamepad is in use (and the setting is on). 2: always, and logged (tests)."));
}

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
#if PLATFORM_MAC
	if (IsLocalController() && FSlateApplication::IsInitialized())
	{
		// The game may stop ticking on focus loss. Restore the pad immediately.
		FSlateApplication::Get().OnApplicationActivationStateChanged().AddWeakLambda(this, [](bool bActive)
		{
			if (!bActive)
			{
				ApexPadMac::SetDriving(false);
				ApexPadMac::Release();
			}
		});
	}
#endif
#if PLATFORM_IOS
	FCoreDelegates::ApplicationWillDeactivateDelegate.AddUObject(this, &AApexPlayerController::ResetMobileInput);
	FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(this, &AApexPlayerController::ResetMobileInput);
#endif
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
#if PLATFORM_MAC
	if (IsLocalController())
	{
		ApexPadMac::SetDriving(false);
		ApexPadMac::Release();
	}
#endif
	RemoveMobileControls();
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
		EnsureMobileControls();
	}
	else
	{
		ResetMobileInput();
		bShowMouseCursor = true;
		FInputModeGameAndUI Mode;
		Mode.SetHideCursorDuringCapture(false);
		SetInputMode(Mode);
	}
}

void AApexPlayerController::EnsureMobileControls()
{
#if PLATFORM_IOS
	if (!MobileControls.IsValid() && IsLocalController() && Vehicle)
	{
		if (UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr)
		{
			TWeakObjectPtr<AApexPlayerController> WeakThis(this);
			SAssignNew(MobileControls, SApexMobileControls)
				.Visibility_Lambda([WeakThis]() {
					const AApexPlayerController* PC = WeakThis.Get();
					return PC && PC->CanUseMobileControls() ? EVisibility::Visible : EVisibility::Collapsed;
				});
			MobileRoot = SNew(SSafeZone).IsTitleSafe(true).Visibility(EVisibility::SelfHitTestInvisible)
				[ MobileControls.ToSharedRef() ];
			Viewport->AddViewportWidgetContent(MobileRoot.ToSharedRef(), 20);
		}
	}
#endif
}

bool AApexPlayerController::CanUseMobileControls() const
{
#if PLATFORM_IOS
	if (!IsLocalController() || !Vehicle || Vehicle->IsPreviewMode() || IsPaused())
	{
		return false;
	}
	if (const AApexHUD* HUD = GetHUD<AApexHUD>())
	{
		if (HUD->IsPauseMenuOpen() || HUD->IsResultsOpen()) { return false; }
	}
	if (const AApexRaceGameMode* GM = AApexRaceGameMode::Get(this))
	{
		if (GM->GetPhase() != EApexRacePhase::Countdown && GM->GetPhase() != EApexRacePhase::Racing) { return false; }
		if (const AApexRaceGameState* GS = GM->GetRaceGameState())
		{
			if (const FApexRacerStanding* Me = GS->GetPlayerStanding(); Me && Me->bFinished) { return false; }
		}
	}
	return true;
#else
	return false;
#endif
}

#if PLATFORM_IOS
bool AApexPlayerController::UsingTouchDrive() const
{
	return MobileControls.IsValid() && !bPadInHand && CanUseMobileControls();
}

bool AApexPlayerController::UsingTilt() const
{
	return UsingTouchDrive() && MobileControls->IsTilt();
}

bool AApexPlayerController::MobileLaunchPressed() const
{
	return MobileControls.IsValid() && MobileControls->ManualLaunch();
}
#endif

void AApexPlayerController::ResetMobileInput()
{
#if PLATFORM_IOS
	if (MobileControls.IsValid())
	{
		MobileControls->Clear();
		if (Vehicle)
		{
			Vehicle->SetThrottle(0.f);
			Vehicle->SetBrake(0.f);
			Vehicle->SetSteering(0.f);
			Vehicle->SetHandbrake(false);
			Vehicle->SetNitroHeld(false);
			Vehicle->SetAirRoll(0.f);
		}
	}
#endif
}

void AApexPlayerController::RemoveMobileControls()
{
#if PLATFORM_IOS
	ResetMobileInput();
	if (MobileControls.IsValid())
	{
		if (UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr)
		{
			Viewport->RemoveViewportWidgetContent(MobileRoot.ToSharedRef());
		}
		MobileRoot.Reset();
		MobileControls.Reset();
	}
#endif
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
	UpdateRumble();

	if (!Vehicle || !InputConfig || IsPaused())
	{
		ResetMobileInput();
		return;
	}

	float Throttle = FMath::Clamp(GetAxis(InputConfig->Throttle), 0.f, 1.f);
	float Brake = FMath::Clamp(GetAxis(InputConfig->Brake), 0.f, 1.f);
	float Steer = FMath::Clamp(GetAxis(InputConfig->Steer), -1.f, 1.f);
	bool bHandbrake = GetButton(InputConfig->Handbrake);
	bool bNitro = GetButton(InputConfig->Nitro);
	float Roll = FMath::Clamp(GetAxis(InputConfig->AirRoll), -1.f, 1.f);

#if PLATFORM_IOS
	EnsureMobileControls();
	if (MobileControls.IsValid() && CanUseMobileControls())
	{
		using C = ApexMobile::Control;
		if (MobileControls->Consume(C::Pause))
		{
			ResetMobileInput();
			OnPausePressed(FInputActionValue());
			return;
		}
		if (MobileControls->Consume(C::Camera)) { OnCameraPressed(FInputActionValue()); }
		if (MobileControls->HasTouch()) { bPadInHand = false; }
		const UApexGameInstance* GI = UApexGameInstance::Get(this);
		const AApexRaceGameMode* GM = AApexRaceGameMode::Get(this);
		const bool bCountdown = GM && GM->GetPhase() == EApexRacePhase::Countdown;
		const bool bAuto = !bPadInHand && GM && !Vehicle->IsWrecked();
		const bool bPreferTilt = GI && GI->IsTiltSteering();
		bool bValidMotion = false;
		float Axis = 0.f;
		if (bPreferTilt)
		{
			FVector Tilt, Rotation, Gravity = FVector::ZeroVector, Acceleration;
			GetInputMotionState(Tilt, Rotation, Gravity, Acceleration);
			// The iOS input layer reports gravity relative to the current screen orientation.
			bValidMotion = !Gravity.ContainsNaN() && Gravity.SizeSquared() > .25;
			if (bValidMotion && bAuto)
			{
				Axis = ApexMobile::TiltAxis(Gravity.X, Gravity.Y, Gravity.Z, GI->GetTiltSensitivity());
			}
		}
		const bool bTilt = MobileControls->SelectTilt(bPreferTilt, bValidMotion, DeltaTime);
		const ApexMobile::Inputs Combined = MobileControls->Read({Throttle, Brake, Steer, bHandbrake, bNitro},
			bAuto, bCountdown, bTilt, bTilt ? Axis : 0.f, Vehicle->GetNitroAmount(), Vehicle->IsAirborne(), Vehicle->IsPerfectWindowOpen(), GM && GM->IsLaunchWindowOpen());
		Throttle = Combined.Throttle;
		Brake = Combined.Brake;
		Steer = Combined.Steer;
		bHandbrake = Combined.Drift;
		bNitro = Combined.Nitro;
	}
	else
	{
		ResetMobileInput();
	}
#endif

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

bool AApexPlayerController::InputKey(const FInputKeyEventArgs& Params)
{
#if PLATFORM_MAC
	bPadInHand = ApexPadMac::UsingPad(bPadInHand, Params.Key.IsGamepadKey(), Params.Key.IsMouseButton(),
		Params.Key.IsAnalog(), Params.Event == IE_Pressed, Params.AmountDepressed);
#else
	if (!Params.Key.IsGamepadKey())
	{
		bPadInHand = bPadInHand && Params.Key.IsMouseButton();
	}
	else if (!Params.Key.IsAnalog() || FMath::Abs(Params.AmountDepressed) > 0.3f)   // resting sticks drift
	{
		bPadInHand = true;
	}
#endif
	return Super::InputKey(Params);
}

void AApexPlayerController::UpdateForceFeedback(IInputInterface* InputInterface, const int32 ControllerId)
{
	auto Mix = [](float& Out, float V) { Out = FMath::Clamp(FMath::Max(Out, V), 0.f, 1.f); };
	Mix(ForceFeedbackValues.LeftLarge, RumbleLeftLow);
	Mix(ForceFeedbackValues.RightLarge, RumbleRightLow);
	Mix(ForceFeedbackValues.LeftSmall, RumbleLeftHigh);
	Mix(ForceFeedbackValues.RightSmall, RumbleRightHigh);
	Super::UpdateForceFeedback(InputInterface, ControllerId);
}

void AApexPlayerController::UpdateRumble()
{
	RumbleLeftLow = RumbleRightLow = RumbleLeftHigh = RumbleRightHigh = 0.f;
	const UApexGameInstance* GI = UApexGameInstance::Get(this);
	const int32 Mode = CVarRumble.GetValueOnGameThread();
	bool bDriving = Vehicle && !IsPaused() && !Vehicle->IsPreviewMode();
#if PLATFORM_MAC
	const AApexRaceGameMode* Race = AApexRaceGameMode::Get(this);
	bDriving = bDriving && IsLocalController() && !bShowMouseCursor && FSlateApplication::IsInitialized()
		&& FSlateApplication::Get().IsActive() && Race
		&& (Race->GetPhase() == EApexRacePhase::Countdown || Race->GetPhase() == EApexRacePhase::Racing);
	// Driving controls remain direct even if the player turned off vibration.
	ApexPadMac::SetDriving(bDriving && bPadInHand);
#endif
	if (!bDriving || Mode == 0 || (GI && !GI->IsRumbleOn()) || (!bPadInHand && Mode < 2))
	{
#if PLATFORM_MAC
		// Keep sampling releases while muted. Re-arm the next ignition, without replaying a held boost on resume.
		RumbleTier = Vehicle ? (uint8)Vehicle->GetNitroTier() : 0;
#endif
		RumbleKickL = RumbleKickR = RumbleNitroKick = 0.f;
		RumbleVelocity = Vehicle ? Vehicle->GetVelocity() : FVector::ZeroVector;
		RumbleLocation = Vehicle ? Vehicle->GetActorLocation() : FVector::ZeroVector;
		ApexPadMac::Release();
		return;
	}

	// The hands live on the real clock: a crash in slow motion still hits at once.
	const float Dt = FMath::Clamp((float)FApp::GetDeltaTime(), 0.001f, 0.1f);
	const FVector V = Vehicle->GetVelocity();
	const FVector Loc = Vehicle->GetActorLocation();
	const bool bWrecked = Vehicle->IsWrecked();
	const bool bMoved = FVector::DistSquared(Loc, RumbleLocation) > FMath::Square(FMath::Max((float)V.Size(), (float)RumbleVelocity.Size()) * Dt * 2.f + 300.f);   // put back on the road
	const float Speed01 = FMath::Clamp((float)V.Size() / 8000.f, 0.f, 1.f);

	// Knocks: any change of speed that neither engine, brakes nor grip could make. A hit on the left door is felt in the left grip.
	const FVector Dv = V - RumbleVelocity;
	const float Knock = FMath::Clamp(((float)Dv.Size() - 260.f) / 1700.f, 0.f, 1.f);
	if (!bMoved && !bWrecked && !bRumbleWasWrecked && Knock > 0.f)
	{
		const float Side = (float)FVector::DotProduct(Dv.GetSafeNormal(), Vehicle->GetActorRightVector());   // + pushed to the right: hit from the left
		const float Kick = 0.3f + 0.7f * Knock;
		RumbleKickL = FMath::Max(RumbleKickL, Kick * FMath::Clamp(1.f + Side, 0.25f, 1.f));
		RumbleKickR = FMath::Max(RumbleKickR, Kick * FMath::Clamp(1.f - Side, 0.25f, 1.f));
	}
	if (bWrecked && !bRumbleWasWrecked)
	{
		RumbleKickL = RumbleKickR = 1.6f;   // over full: it holds for a moment before it dies away
	}
	bRumbleWasWrecked = bWrecked;
	RumbleVelocity = V;
	RumbleLocation = Loc;

	// Nitro: a kick as it lights, then a steady push that grows with the tier. The shockwave throbs.
	const EApexNitroTier Tier = Vehicle->GetNitroTier();
	if ((uint8)Tier > RumbleTier)
	{
		RumbleNitroKick = Tier == EApexNitroTier::Shockwave ? 1.f : (Tier == EApexNitroTier::Perfect ? 0.75f : 0.5f);
	}
	RumbleTier = (uint8)Tier;
	RumbleClock = FMath::Fmod(RumbleClock + Dt, 100.f);
	float Push = 0.f;
	switch (Tier)
	{
	case EApexNitroTier::Normal:    Push = 0.16f; break;
	case EApexNitroTier::Perfect:   Push = 0.26f; break;
	case EApexNitroTier::Shockwave: Push = 0.38f + 0.12f * FMath::Sin(RumbleClock * UE_TWO_PI * 7.f); break;
	default: break;
	}

	// Tyres and road: a slide buzzes, a wall grinds, the road itself is only just there at speed.
	const bool bGrounded = !bWrecked && Vehicle->GetNumWheelsOnGround() > 0;
	float Buzz = bGrounded ? 0.05f * Speed01 : 0.f;
	if (bGrounded && Vehicle->IsDrifting())
	{
		Buzz = FMath::Max(Buzz, 0.14f + 0.2f * FMath::Clamp(Vehicle->GetDriftAngle() / 40.f, 0.f, 1.f));
	}
	if (!bWrecked && Speed01 > 0.1f && GetWorld()->GetTimeSeconds() - Vehicle->GetLastWallTouchTime() < 0.12f)
	{
		Buzz = FMath::Max(Buzz, 0.35f);
	}

#if PLATFORM_MAC
	Buzz = ApexPadMac::NitroAccent(Buzz, RumbleNitroKick);
#endif
	RumbleLeftLow = FMath::Clamp(FMath::Max3(RumbleKickL, RumbleNitroKick, Push), 0.f, 1.f);
	RumbleRightLow = FMath::Clamp(FMath::Max3(RumbleKickR, RumbleNitroKick, Push), 0.f, 1.f);
	RumbleLeftHigh = FMath::Clamp(FMath::Max(Buzz, RumbleKickL * 0.6f), 0.f, 1.f);
	RumbleRightHigh = FMath::Clamp(FMath::Max(Buzz, RumbleKickR * 0.6f), 0.f, 1.f);
	const float Die = FMath::Exp(-Dt / 0.16f);
	RumbleKickL = RumbleKickL * Die > 0.03f ? RumbleKickL * Die : 0.f;
	RumbleKickR = RumbleKickR * Die > 0.03f ? RumbleKickR * Die : 0.f;
	RumbleNitroKick = RumbleNitroKick * Die > 0.03f ? RumbleNitroKick * Die : 0.f;
	UpdateTriggers(Dt);

	if (Mode >= 2 && ((RumbleLogTime -= Dt) <= 0.f || Knock > 0.f))
	{
		RumbleLogTime = 0.25f;
		UE_LOG(LogApex, Log, TEXT("ApexRumble: left %.2f/%.2f right %.2f/%.2f | dv %.0f cm/s, nitro %d, drift %d, wreck %d, wheels %d, put back %d"),
			RumbleLeftLow, RumbleLeftHigh, RumbleRightLow, RumbleRightHigh, Dv.Size(), (int32)Tier, Vehicle->IsDrifting() ? 1 : 0, bWrecked ? 1 : 0, Vehicle->GetNumWheelsOnGround(), bMoved ? 1 : 0);
	}
}

void AApexPlayerController::UpdateTriggers(float Dt)
{
	using namespace ApexPadMac;
	const float SpeedKmh = FMath::Abs(Vehicle->GetForwardSpeedKmh());
	const float Speed01 = FMath::Clamp(SpeedKmh / 300.f, 0.f, 1.f);
	const EApexNitroTier Tier = Vehicle->GetNitroTier();
	const bool bWrecked = Vehicle->IsWrecked();
	const bool bLoose = bWrecked || Vehicle->GetNumWheelsOnGround() == 0;   // in the air the pedals have nothing to push against

	const UApexEngineAudioComponent* Engine = Vehicle->GetEngineAudio();
	const int32 Gear = Engine ? Engine->GetGear() : 0;
	TriggerShift = FMath::Max(TriggerShift - Dt, 0.f);
	if (Gear > TriggerGear && TriggerGear >= 0 && Vehicle->GetThrottle() > 0.3f)
	{
		TriggerShift = 0.08f;
	}
	TriggerGear = Gear;

	// R2, the throttle: a light spring that firms up with speed, never so stiff that three laps flat out hurt.
	FTrigger Gas, Pedal;
	if (!bLoose)
	{
		Gas = { ETrigger::Slope, 0.10f, 0.18f + 0.24f * Speed01 };
		switch (Tier)
		{
		case EApexNitroTier::Normal:    Gas = { ETrigger::Slope, 0.35f, 0.65f }; break;
		case EApexNitroTier::Perfect:   Gas = { ETrigger::Slope, 0.45f, 0.85f }; break;
		case EApexNitroTier::Shockwave: Gas = { ETrigger::Slope, 0.60f, 1.f }; break;
		default:
			if (TriggerShift > 0.f)
			{
				Gas = { ETrigger::Shake, 0.85f, 0.10f };     // one or two hard knocks: the next gear is in
			}
			else if (Vehicle->IsDrifting())
			{
				Gas = { ETrigger::Shake, 0.18f + 0.2f * FMath::Clamp(Vehicle->GetDriftAngle() / 40.f, 0.f, 1.f), 0.22f };   // the tyres spin
			}
			break;
		}
		// L2, the brake: a firm pedal; stood on at speed, the anti-lock hammers back.
		Pedal = { ETrigger::Slope, 0.30f, 0.80f };
		if (GetAxis(InputConfig ? InputConfig->Brake : nullptr) > 0.7f && Vehicle->GetForwardSpeedKmh() > 70.f)
		{
			Pedal = { ETrigger::Shake, 0.6f, 0.07f };
		}
	}

	// The light bar wears the car's colour. A full nitro bar breathes, burning nitro takes over, a wreck flashes red.
	FLinearColor Light = Vehicle->GetAccentGlow();
	const float Top = FMath::Max(FMath::Max3(Light.R, Light.G, Light.B), 0.001f);
	Light = Light / Top;
	if (bWrecked)
	{
		Light = FMath::Fmod(RumbleClock, 0.24f) < 0.12f ? FLinearColor(1.f, 0.f, 0.f) : FLinearColor(0.05f, 0.f, 0.f);
	}
	else if (Tier != EApexNitroTier::Off)
	{
		const float Flicker = 0.8f + 0.2f * FMath::Sin(RumbleClock * UE_TWO_PI * 6.f);
		Light = (Tier == EApexNitroTier::Shockwave ? FLinearColor(1.f, 0.15f, 0.9f) : (Tier == EApexNitroTier::Perfect ? FLinearColor(0.45f, 0.3f, 1.f) : FLinearColor(0.f, 0.55f, 1.f))) * Flicker;
	}
	else if (Vehicle->GetNitroAmount() >= 0.99f)
	{
		Light = Light * (0.6f + 0.4f * FMath::Sin(RumbleClock * UE_TWO_PI));
	}
	else
	{
		Light = Light * 0.5f;
	}
	Set(Pedal, Gas, Light);
}

void AApexPlayerController::EndPlay(const EEndPlayReason::Type Reason)
{
#if PLATFORM_MAC
	if (FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().OnApplicationActivationStateChanged().RemoveAll(this);
	}
	ApexPadMac::SetDriving(false);
#endif
#if PLATFORM_IOS
	FCoreDelegates::ApplicationWillDeactivateDelegate.RemoveAll(this);
	FCoreDelegates::ApplicationWillEnterBackgroundDelegate.RemoveAll(this);
#endif
	RemoveMobileControls();
	ApexPadMac::Release();   // no stiff triggers in the menus, and none left behind when the game quits
	Super::EndPlay(Reason);
}

void AApexPlayerController::OnRespawnPressed(const FInputActionValue& Value)
{
	ResetCar();
}

void AApexPlayerController::ResetCar()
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
