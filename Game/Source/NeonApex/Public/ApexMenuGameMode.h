// NEON APEX — front-end game mode for /Game/Maps/MainMenu (system 5: UI).
// Builds a showroom from code (turntable, neon rings, spotlights, camera), parks the selected car on the
// turntable, and shows the Slate menu stack (SApexMenuRoot). The garage drives the turntable through
// FOnApexGaragePreview.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "ApexMenuWidgets.h"
#include "ApexMenuGameMode.generated.h"

class AApexVehicle;
class ACameraActor;
class APlayerController;
class UStaticMesh;
class UStaticMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class SApexMenuRoot;

UCLASS()
class NEONAPEX_API AApexMenuGameMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	AApexMenuGameMode();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer) override;

	/** Show this car + paint on the turntable (no-op if it is already showing). */
	void PreviewCar(int32 CarIndex, const FLinearColor& Paint);

	/** Turntable spin, deg/s. */
	UPROPERTY(EditDefaultsOnly, Category = "Showroom") float TurntableSpeed = 14.f;
	/** Spin kick when a new car drops in, deg/s (decays back to TurntableSpeed). */
	UPROPERTY(EditDefaultsOnly, Category = "Showroom") float SwapSpinSpeed = 260.f;

private:
	void BuildShowroom();
	void SetupPlayer(APlayerController* PC);
	void ShowMenu(APlayerController* PC);
	void SpawnPreviewCar(int32 CarIndex, const FLinearColor& Paint);
	void GroundCar(AApexVehicle* Car) const;
	void PoseImportedCar(AApexVehicle* Car) const;
	void UpdateCamera(float DeltaSeconds, bool bSnap);
	void HandleScreenChanged(EApexMenuScreen Screen);
	void QuitGame();

	UStaticMeshComponent* AddMesh(UStaticMesh* Mesh, const FVector& Location, const FRotator& Rotation, const FVector& Scale, UMaterialInterface* Material, bool bCollide);
	void AddSpotLight(const FVector& Location, const FVector& Target, const FLinearColor& Color, float IntensityCd, float OuterConeDeg, bool bShadows);
	void AddPointLight(const FVector& Location, const FLinearColor& Color, float IntensityCd, float Radius);

	UPROPERTY(Transient) TObjectPtr<AActor> Showroom;
	UPROPERTY(Transient) TObjectPtr<ACameraActor> ShowroomCamera;
	UPROPERTY(Transient) TObjectPtr<AApexVehicle> PreviewVehicle;
	UPROPERTY(Transient) TObjectPtr<APlayerController> PendingPlayer;
	/** Neon ring / light-bar materials, pulsed in Tick. Base strength in GlowBaseStrength (same index). */
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInstanceDynamic>> GlowMaterials;
	TArray<float> GlowBaseStrength;

	TSharedPtr<SApexMenuRoot> MenuWidget;

	bool bShowroomBuilt = false;
	int32 ShownCarIndex = INDEX_NONE;
	FLinearColor ShownPaint = FLinearColor::Transparent;
	float CurrentYawSpeed = 0.f;
	float CarYaw = 30.f;
	double ShowroomTime = 0.0;

	// Camera rig (eased toward a per-screen preset).
	EApexMenuScreen CameraScreen = EApexMenuScreen::Title;
	FVector CamLocation = FVector::ZeroVector;
	FVector CamLookAt = FVector::ZeroVector;
	float CamFov = 38.f;

	// Test hooks (screenshots without input): -ApexMenuScreen=<main|garage|track|settings> opens that screen once the
	// menu is up; -ApexGarageCycle=<s> then steps the garage to the next car every s seconds.
	EApexMenuScreen TestScreen = EApexMenuScreen::Count;
	float GarageCycleSeconds = 0.f;
	float NextGarageStep = 0.f;
	bool bTestScreenShown = false;

	static constexpr float DiscTopZ = 12.f;
};
