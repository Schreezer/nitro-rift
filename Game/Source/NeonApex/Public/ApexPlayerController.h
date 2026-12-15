// NEON APEX — player controller (system 1: vehicle). Builds Enhanced Input at runtime (UApexInputConfig), feeds the
// possessed AApexVehicle every frame, and handles respawn / camera cycle / pause.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "ApexPlayerController.generated.h"

class AApexVehicle;
class UApexInputConfig;
class UInputAction;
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

protected:
	virtual void BeginPlay() override;
	virtual void SetupInputComponent() override;
	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnUnPossess() override;
	virtual void PlayerTick(float DeltaTime) override;

private:
	void EnsureInputConfig();
	void AddMappingContext();
	void OnRespawnPressed(const FInputActionValue& Value);
	void OnCameraPressed(const FInputActionValue& Value);
	void OnPausePressed(const FInputActionValue& Value);
	float GetAxis(const UInputAction* Action) const;
	bool GetButton(const UInputAction* Action) const;

	UPROPERTY(Transient) TObjectPtr<UApexInputConfig> InputConfig;
	UPROPERTY(Transient) TObjectPtr<AApexVehicle> Vehicle;
	bool bMappingAdded = false;
};
