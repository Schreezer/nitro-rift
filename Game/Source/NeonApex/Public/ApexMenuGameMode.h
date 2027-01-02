// NEON APEX — front-end game mode for /Game/Maps/MainMenu (system 5: UI).
// Builds a showroom from code (turntable, slat wall, soft boxes captured by a sky light, camera), parks the selected car on the
// turntable, and shows the Slate menu stack (SApexMenuRoot). The garage drives the turntable through
// FOnApexGaragePreview. The camera is fitted to each car's turntable footprint (MeasureCar), so every car stays
// fully in frame, clear of the menu panel, at any turntable angle.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "ApexMenuWidgets.h"
#include "InputCoreTypes.h"
#include "ApexMenuGameMode.generated.h"

class AApexVehicle;
class ACameraActor;
class APlayerController;
class UStaticMesh;
class UStaticMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class SApexMenuRoot;
class USkyLightComponent;
class USpotLightComponent;

UCLASS()
class NEONAPEX_API AApexMenuGameMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	AApexMenuGameMode();
#if !UE_BUILD_SHIPPING
	void ScriptKey(const FKey& Key);
#endif

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer) override;

	/** Show this car + paint on the turntable (no-op if it is already showing). */
	void PreviewCar(int32 CarIndex, const FLinearColor& Paint);

	/** Turntable spin, deg/s. Kept slow: fast turns smear wheels and the floor reflection (TSR / Lumen history). */
	UPROPERTY(EditDefaultsOnly, Category = "Showroom") float TurntableSpeed = 8.f;
	/** Yaw a newly shown car starts at: nose to the left of frame in a front three-quarter view. */
	UPROPERTY(EditDefaultsOnly, Category = "Showroom") float HeroYaw = -6.f;

private:
	void BuildShowroom();
	void SetupPlayer(APlayerController* PC);
	void ShowMenu(APlayerController* PC);
	void SpawnPreviewCar(int32 CarIndex, const FLinearColor& Paint);
	void GroundCar(AApexVehicle* Car) const;
	void PoseImportedCar(AApexVehicle* Car) const;
	/** Showroom-only tuning of the car's own lights (dimmer underglow and headlights than on the track). */
	void StyleShowroomCar(AApexVehicle* Car) const;
	/** Measures the volume the car sweeps on the turntable (radius around its pivot, height) for camera fitting. */
	void MeasureCar(AApexVehicle* Car);
	void UpdateCamera(float DeltaSeconds, bool bSnap);
	void HandleScreenChanged(EApexMenuScreen Screen);
	void QuitGame();

	UStaticMeshComponent* AddMesh(UStaticMesh* Mesh, const FVector& Location, const FRotator& Rotation, const FVector& Scale, UMaterialInterface* Material, bool bCollide);
	USpotLightComponent* AddSpotLight(const FVector& Location, const FVector& Target, const FLinearColor& Color, float IntensityCd, float OuterConeDeg, bool bShadows);
	/** Turns a profile (radius, height; from the outside bottom to the centre top) round the vertical axis. */
	void AddLathe(const TArray<FVector2D>& Profile, UMaterialInterface* Material, bool bCollide);
	float GetViewAspect() const;

	UPROPERTY(Transient) TObjectPtr<AActor> Showroom;
	UPROPERTY(Transient) TObjectPtr<ACameraActor> ShowroomCamera;
	UPROPERTY(Transient) TObjectPtr<AApexVehicle> PreviewVehicle;
	UPROPERTY(Transient) TObjectPtr<APlayerController> PendingPlayer;
	/** The light line under the turntable: takes the shown car's accent colour. */
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> RingMaterial;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> SoftBoxes;
	/** Captures the soft boxes once: they are what the paint reflects. */
	UPROPERTY(Transient) TObjectPtr<USkyLightComponent> SkyLight;
	bool bRecaptureSky = false;
	int32 ShowroomFrames = 0;

	TSharedPtr<SApexMenuRoot> MenuWidget;

	bool bShowroomBuilt = false;
	int32 ShownCarIndex = INDEX_NONE;
	FLinearColor ShownPaint = FLinearColor::Transparent;
	float CurrentYawSpeed = 0.f;
	float CarYaw = -6.f;

	// Turntable footprint of the shown car (MeasureCar): radius it sweeps around the pivot, its height and the
	// world Z of its vertical centre. Eased so the camera glides between cars of different sizes.
	float CarFitRadius = 260.f;
	float CarFitHeight = 130.f;
	float CarFitCenterZ = 80.f;
	float ShownFitRadius = 260.f;
	float ShownFitHeight = 130.f;
	float ShownFitCenterZ = 80.f;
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

	/** Screen the menu opens on: the title on boot, the garage when coming back from a race. */
	EApexMenuScreen EntryScreen = EApexMenuScreen::Title;

	// -ApexFlowTest: a scripted player session. Visit 0 clicks title -> main -> garage (browse, buy, paint) -> main ->
	// track setup (-ApexFlowTrack=<id>, 1 lap, 5 rivals) -> start; later visits check the garage after the race, the
	// main menu and settings, then quit. Keys go through Slate (keyboard and gamepad mixed); shots are flow_<nn>_*.png.
	void TickFlowTest();
	int32 FlowVisit = 0;
	double FlowClock = -1.0;
	int32 FlowStepIndex = 0;
	double FlowKeyUpAt = -1.0;
	FKey FlowHeldKey;
	FName FlowTrack;

	static constexpr float DiscTopZ = 12.f;
};
