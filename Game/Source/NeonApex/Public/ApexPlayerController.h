// NEON APEX — player controller (system 1: vehicle). Builds Enhanced Input at runtime (UApexInputConfig), feeds the
// possessed AApexVehicle every frame, and handles respawn / camera cycle / pause.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "ApexPlayerController.generated.h"

class AApexVehicle;
class UApexInputConfig;
class UInputAction;
class SApexMobileControls;
struct FInputActionValue;

UCLASS()
class NEONAPEX_API AApexPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AApexPlayerController();

	/** The possessed race car (null in menus or while spectating). */
	AApexVehicle* GetVehicle() const { return Vehicle; }
	UApexInputConfig* GetInputConfig() const { return InputConfig; }

	/** Race: hidden cursor, game-only input. Off: cursor visible, game + UI input (results / pause screens). */
	void SetRaceInputMode(bool bRace);

	/** UI-only input, backgrounding and possession changes must cancel touch holds. */
	void ResetMobileInput();
	void ResetCar();
	bool CanUseMobileControls() const;
#if PLATFORM_IOS
	bool UsingTilt() const;
	bool UsingTouchDrive() const;
	bool MobileLaunchPressed() const;
#endif

protected:
	virtual void BeginPlay() override;
	virtual void SetupInputComponent() override;
	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnUnPossess() override;
	virtual void PlayerTick(float DeltaTime) override;
	virtual bool InputKey(const FInputKeyEventArgs& Params) override;
	virtual void UpdateForceFeedback(IInputInterface* InputInterface, const int32 ControllerId) override;

private:
	void EnsureInputConfig();
	void EnsureMobileControls();
	void RemoveMobileControls();
	TSharedPtr<SApexMobileControls> MobileControls;
#if PLATFORM_IOS
	TSharedPtr<SWidget> MobileRoot;
#endif
	void AddMappingContext();
	void OnRespawnPressed(const FInputActionValue& Value);
	void OnCameraPressed(const FInputActionValue& Value);
	void OnPausePressed(const FInputActionValue& Value);
	float GetAxis(const UInputAction* Action) const;
	bool GetButton(const UInputAction* Action) const;

	UPROPERTY(Transient) TObjectPtr<UApexInputConfig> InputConfig;
	UPROPERTY(Transient) TObjectPtr<AApexVehicle> Vehicle;
	bool bMappingAdded = false;

	/** Works out this frame's vibration from what the car is doing. Left and right are the two grips. */
	void UpdateRumble();
	/** The resistance of L2 and R2 and the light bar of a DualSense. */
	void UpdateTriggers(float Dt);
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	int32 TriggerGear = -1;
	float TriggerShift = 0.f;           // s left of the knock of a gear change
	bool bPadInHand = false;            // the last input came from a gamepad: a pad lying on the desk stays quiet
	bool bRumbleWasWrecked = false;
	float RumbleKickL = 0.f, RumbleKickR = 0.f;   // knocks, dying away
	float RumbleNitroKick = 0.f;
	float RumbleClock = 0.f, RumbleLogTime = 0.f;
	uint8 RumbleTier = 0;
	FVector RumbleVelocity = FVector::ZeroVector;
	FVector RumbleLocation = FVector::ZeroVector;
	float RumbleLeftLow = 0.f, RumbleRightLow = 0.f, RumbleLeftHigh = 0.f, RumbleRightHigh = 0.f;
};
