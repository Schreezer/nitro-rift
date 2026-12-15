#include "ApexMenuGameMode.h"
#include "ApexDirector.h"
#include "ApexMenuWidgets.h"
#include "ApexVehicle.h"
#include "ApexCatalog.h"
#include "ApexGameInstance.h"

#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMesh.h"
#include "Engine/CollisionProfile.h"
#include "Engine/ExponentialHeightFog.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/PointLightComponent.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/HUD.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Framework/Application/SlateApplication.h"

namespace
{
	/** A framing of the turntable per menu screen. LookShift moves the aim point to camera-left (cm),
	 *  which pushes the car to the right of frame, clear of the menu panel. */
	struct FApexShowroomShot
	{
		FVector Location;
		float LookZ;
		float LookShift;
		float Fov;
	};

	FApexShowroomShot GetShot(EApexMenuScreen Screen)
	{
		switch (Screen)
		{
		case EApexMenuScreen::Title:       return { FVector(900.f, -760.f, 105.f), 150.f, 0.f, 38.f };
		case EApexMenuScreen::Main:        return { FVector(880.f, -760.f, 230.f), 60.f, 125.f, 36.f };
		case EApexMenuScreen::Garage:      return { FVector(800.f, -690.f, 150.f), 55.f, 135.f, 34.f };
		case EApexMenuScreen::TrackSelect: return { FVector(1150.f, -320.f, 700.f), 0.f, -140.f, 40.f };
		case EApexMenuScreen::Settings:    return { FVector(-880.f, -760.f, 220.f), 60.f, 125.f, 36.f };
		default:                           return { FVector(900.f, -760.f, 105.f), 150.f, 0.f, 38.f };
		}
	}
}

AApexMenuGameMode::AApexMenuGameMode()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	PrimaryActorTick.bTickEvenWhenPaused = true;

	// The menu has no pawn: the player controller just looks through the showroom camera.
	DefaultPawnClass = nullptr;
	PlayerControllerClass = APlayerController::StaticClass();
	HUDClass = AHUD::StaticClass();
	bStartPlayersAsSpectators = false;
}

void AApexMenuGameMode::BeginPlay()
{
	Super::BeginPlay();
	AApexDirector::MaybeSpawn(GetWorld(), false);

	BuildShowroom();

	FString ScreenArg;
	if (FParse::Value(FCommandLine::Get(), TEXT("ApexMenuScreen="), ScreenArg))
	{
		TestScreen = ScreenArg.Equals(TEXT("main"), ESearchCase::IgnoreCase) ? EApexMenuScreen::Main
			: ScreenArg.Equals(TEXT("garage"), ESearchCase::IgnoreCase) ? EApexMenuScreen::Garage
			: ScreenArg.StartsWith(TEXT("track"), ESearchCase::IgnoreCase) ? EApexMenuScreen::TrackSelect
			: ScreenArg.Equals(TEXT("settings"), ESearchCase::IgnoreCase) ? EApexMenuScreen::Settings
			: EApexMenuScreen::Count;
	}
	FParse::Value(FCommandLine::Get(), TEXT("ApexGarageCycle="), GarageCycleSeconds);

	UApexGameInstance* GI = UApexGameInstance::Get(this);
	const int32 CarIndex = GI ? GI->GetSelectedCarIndex() : 0;
	const FLinearColor Paint = GI ? GI->GetSelectedPaint() : ApexCatalog::GetCar(CarIndex).DefaultPaint;
	SpawnPreviewCar(CarIndex, Paint);

	CameraScreen = (GI && GI->LastResult.bValid) ? EApexMenuScreen::Main : EApexMenuScreen::Title;
	UpdateCamera(0.f, true);

	APlayerController* PC = PendingPlayer ? PendingPlayer.Get() : (GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr);
	PendingPlayer = nullptr;
	if (PC)
	{
		SetupPlayer(PC);
	}
}

void AApexMenuGameMode::HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer)
{
	// Deliberately no Super: there is no pawn to spawn on the menu map.
	if (!NewPlayer)
	{
		return;
	}
	if (bShowroomBuilt)
	{
		SetupPlayer(NewPlayer);
	}
	else
	{
		PendingPlayer = NewPlayer;  // the initial login happens before BeginPlay
	}
}

void AApexMenuGameMode::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (MenuWidget.IsValid())
	{
		UWorld* World = GetWorld();
		UGameViewportClient* Viewport = World ? World->GetGameViewport() : nullptr;
		if (!Viewport && GEngine)
		{
			Viewport = GEngine->GameViewport;
		}
		if (Viewport)
		{
			Viewport->RemoveViewportWidgetContent(MenuWidget.ToSharedRef());
		}
		MenuWidget.Reset();
	}
	if (FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().SetAllUserFocusToGameViewport();
	}
	Super::EndPlay(EndPlayReason);
}

// -------------------------------------------------------------------------------------------------
// Showroom
// -------------------------------------------------------------------------------------------------

UStaticMeshComponent* AApexMenuGameMode::AddMesh(UStaticMesh* Mesh, const FVector& Location, const FRotator& Rotation, const FVector& Scale, UMaterialInterface* Material, bool bCollide)
{
	if (!Mesh || !Showroom)
	{
		return nullptr;
	}
	UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(Showroom);
	C->SetMobility(EComponentMobility::Movable);
	C->SetStaticMesh(Mesh);
	C->SetupAttachment(Showroom->GetRootComponent());
	C->SetRelativeTransform(FTransform(Rotation, Location, Scale));
	if (Material)
	{
		C->SetMaterial(0, Material);
	}
	C->SetCollisionProfileName(bCollide ? UCollisionProfile::BlockAll_ProfileName : UCollisionProfile::NoCollision_ProfileName);
	C->RegisterComponent();
	Showroom->AddInstanceComponent(C);
	return C;
}

void AApexMenuGameMode::AddSpotLight(const FVector& Location, const FVector& Target, const FLinearColor& Color, float IntensityCd, float OuterConeDeg, bool bShadows)
{
	if (!Showroom)
	{
		return;
	}
	USpotLightComponent* L = NewObject<USpotLightComponent>(Showroom);
	L->SetMobility(EComponentMobility::Movable);
	L->SetupAttachment(Showroom->GetRootComponent());
	L->SetRelativeLocation(Location);
	L->SetRelativeRotation((Target - Location).Rotation());
	L->SetIntensityUnits(ELightUnits::Candelas); // UE-API-CHECK: ULocalLightComponent::SetIntensityUnits
	L->SetIntensity(IntensityCd);
	L->SetLightColor(Color);
	L->SetAttenuationRadius(3500.f);
	L->SetInnerConeAngle(OuterConeDeg * 0.55f);
	L->SetOuterConeAngle(OuterConeDeg);
	L->SetCastShadows(bShadows);
	L->SetVolumetricScatteringIntensity(1.6f);
	L->RegisterComponent();
	Showroom->AddInstanceComponent(L);
}

void AApexMenuGameMode::AddPointLight(const FVector& Location, const FLinearColor& Color, float IntensityCd, float Radius)
{
	if (!Showroom)
	{
		return;
	}
	UPointLightComponent* L = NewObject<UPointLightComponent>(Showroom);
	L->SetMobility(EComponentMobility::Movable);
	L->SetupAttachment(Showroom->GetRootComponent());
	L->SetRelativeLocation(Location);
	L->SetIntensityUnits(ELightUnits::Candelas);
	L->SetIntensity(IntensityCd);
	L->SetLightColor(Color);
	L->SetAttenuationRadius(Radius);
	L->SetCastShadows(false);
	L->RegisterComponent();
	Showroom->AddInstanceComponent(L);
}

void AApexMenuGameMode::BuildShowroom()
{
	UWorld* World = GetWorld();
	if (!World || bShowroomBuilt)
	{
		return;
	}

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Showroom = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
	if (!Showroom)
	{
		return;
	}
	USceneComponent* Root = NewObject<USceneComponent>(Showroom, TEXT("ShowroomRoot"));
	Root->SetMobility(EComponentMobility::Movable);
	Showroom->SetRootComponent(Root);
	Root->RegisterComponent();
	Showroom->AddInstanceComponent(Root);

	UStaticMesh* Plane = ApexAssets::LoadMesh(ApexConst::PlaneMesh);
	UStaticMesh* Cylinder = ApexAssets::LoadMesh(ApexConst::CylinderMesh);
	UStaticMesh* Cube = ApexAssets::LoadMesh(ApexConst::CubeMesh);

	// Glossy black floor: Lumen reflections of the car and the neon do the heavy lifting.
	UMaterialInstanceDynamic* FloorMat = ApexAssets::MakePaint(Showroom, FLinearColor(0.006f, 0.008f, 0.016f), 0.0f, 0.12f);
	AddMesh(Plane, FVector(0.f, 0.f, 0.f), FRotator::ZeroRotator, FVector(90.f, 90.f, 1.f), FloorMat, true);

	// Turntable: dark brushed-metal disc (Cylinder is 100 cm wide/tall with a centred pivot).
	UMaterialInstanceDynamic* DiscMat = ApexAssets::MakePaint(Showroom, FLinearColor(0.025f, 0.028f, 0.04f), 0.85f, 0.28f);
	AddMesh(Cylinder, FVector(0.f, 0.f, DiscTopZ * 0.5f), FRotator::ZeroRotator, FVector(8.6f, 8.6f, DiscTopZ / 100.f), DiscMat, true);

	// Cyan rim peeking out from under the disc.
	UMaterialInstanceDynamic* CyanGlow = ApexAssets::MakeGlow(Showroom, FLinearColor(0.f, 0.85f, 1.f), 60.f);
	AddMesh(Cylinder, FVector(0.f, 0.f, 3.5f), FRotator::ZeroRotator, FVector(8.95f, 8.95f, 0.07f), CyanGlow, false);

	// Thin magenta halo on the floor: a magenta disc masked by a slightly smaller floor-coloured disc.
	UMaterialInstanceDynamic* MagentaGlow = ApexAssets::MakeGlow(Showroom, FLinearColor(1.f, 0.05f, 0.6f), 40.f);
	AddMesh(Cylinder, FVector(0.f, 0.f, 1.0f), FRotator::ZeroRotator, FVector(10.f, 10.f, 0.02f), MagentaGlow, false);
	AddMesh(Cylinder, FVector(0.f, 0.f, 1.25f), FRotator::ZeroRotator, FVector(9.7f, 9.7f, 0.025f), FloorMat, false);

	GlowMaterials.Reset();
	GlowBaseStrength.Reset();
	if (CyanGlow) { GlowMaterials.Add(CyanGlow); GlowBaseStrength.Add(60.f); }
	if (MagentaGlow) { GlowMaterials.Add(MagentaGlow); GlowBaseStrength.Add(40.f); }

	// Neon light bars on an arc behind the car (behind = away from the default camera side).
	const FVector2D BackDir = FVector2D(-0.76f, 0.65f).GetSafeNormal();
	const float BackYaw = FMath::RadiansToDegrees(FMath::Atan2(BackDir.Y, BackDir.X));
	const int32 NumBars = 9;
	for (int32 i = 0; i < NumBars; ++i)
	{
		const float A = FMath::DegreesToRadians(BackYaw + FMath::Lerp(-62.f, 62.f, float(i) / float(NumBars - 1)));
		const float Radius = 1550.f;
		const float Height = (i % 2 == 0) ? 620.f : 480.f;
		const FVector Loc(FMath::Cos(A) * Radius, FMath::Sin(A) * Radius, Height * 0.5f);
		const bool bCyan = (i % 2 == 0);
		UMaterialInstanceDynamic* BarMat = ApexAssets::MakeGlow(Showroom, bCyan ? FLinearColor(0.f, 0.85f, 1.f) : FLinearColor(1.f, 0.05f, 0.6f), 30.f);
		AddMesh(Cube, Loc, FRotator(0.f, FMath::RadiansToDegrees(A), 0.f), FVector(0.12f, 0.12f, Height / 100.f), BarMat, false);
		if (BarMat && (i % 3 == 1))
		{
			GlowMaterials.Add(BarMat);
			GlowBaseStrength.Add(30.f);
		}
	}
	// A low horizontal strip tying the bars together.
	UMaterialInstanceDynamic* StripMat = ApexAssets::MakeGlow(Showroom, FLinearColor(0.35f, 0.1f, 1.f), 18.f);
	AddMesh(Cube, FVector(BackDir.X * 1500.f, BackDir.Y * 1500.f, 40.f), FRotator(0.f, BackYaw + 90.f, 0.f), FVector(24.f, 0.06f, 0.06f), StripMat, false);

	// Lighting: warm key with shadows, cool fill, hard top light (volumetric beam), coloured rims.
	const FVector Target(0.f, 0.f, 40.f);
	AddSpotLight(FVector(420.f, -380.f, 520.f), Target, FLinearColor(1.f, 0.94f, 0.88f), 9000.f, 38.f, true);
	AddSpotLight(FVector(-320.f, 520.f, 380.f), Target, FLinearColor(0.55f, 0.8f, 1.f), 3500.f, 45.f, false);
	AddSpotLight(FVector(0.f, 0.f, 720.f), FVector(0.f, 0.f, 0.f), FLinearColor(1.f, 1.f, 1.f), 7000.f, 30.f, false);
	AddPointLight(FVector(-460.f, -260.f, 90.f), FLinearColor(1.f, 0.08f, 0.6f), 3000.f, 1300.f);
	AddPointLight(FVector(-260.f, 460.f, 90.f), FLinearColor(0.f, 0.8f, 1.f), 3000.f, 1300.f);
	AddPointLight(FVector(520.f, 420.f, 60.f), FLinearColor(0.4f, 0.2f, 1.f), 1200.f, 1000.f);

	// Low volumetric haze so the spotlights draw beams.
	if (AExponentialHeightFog* Fog = World->SpawnActor<AExponentialHeightFog>(AExponentialHeightFog::StaticClass(), FTransform::Identity, Params))
	{
		if (UExponentialHeightFogComponent* FogComp = Fog->GetComponent())
		{
			FogComp->SetFogDensity(0.03f);
			FogComp->SetFogHeightFalloff(0.35f);
			FogComp->SetFogInscatteringColor(FLinearColor(0.004f, 0.008f, 0.03f)); // UE-API-CHECK: setter name after the 5.3 "inscattering luminance" rename
			FogComp->SetVolumetricFog(true);
			FogComp->SetVolumetricFogScatteringDistribution(0.35f);
		}
	}

	// Camera.
	ShowroomCamera = World->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform::Identity, Params);
	if (ShowroomCamera)
	{
		if (UCameraComponent* Cam = ShowroomCamera->GetCameraComponent())
		{
			Cam->SetConstraintAspectRatio(false);
			Cam->SetFieldOfView(CamFov);
			Cam->PostProcessBlendWeight = 1.f;
			FPostProcessSettings& PP = Cam->PostProcessSettings;
			PP.bOverride_BloomIntensity = true;
			PP.BloomIntensity = 1.6f;
			PP.bOverride_VignetteIntensity = true;
			PP.VignetteIntensity = 0.65f;
			PP.bOverride_SceneFringeIntensity = true;
			PP.SceneFringeIntensity = 0.8f;
			PP.bOverride_MotionBlurAmount = true;
			PP.MotionBlurAmount = 0.f;
			// The showroom is mostly black: clamp eye adaptation so it cannot blow out the lit car.
			// UE-API-CHECK: Min/MaxBrightness are EV100 with "extend default luminance range" (UE5 default).
			PP.bOverride_AutoExposureMethod = true;
			PP.AutoExposureMethod = EAutoExposureMethod::AEM_Histogram;
			PP.bOverride_AutoExposureMinBrightness = true;
			PP.AutoExposureMinBrightness = 6.5f;
			PP.bOverride_AutoExposureMaxBrightness = true;
			PP.AutoExposureMaxBrightness = 8.5f;
			PP.bOverride_AutoExposureBias = true;
			PP.AutoExposureBias = 0.3f;
		}
	}

	bShowroomBuilt = true;
}

// -------------------------------------------------------------------------------------------------
// Turntable car
// -------------------------------------------------------------------------------------------------

void AApexMenuGameMode::PreviewCar(int32 CarIndex, const FLinearColor& Paint)
{
	if (CarIndex == ShownCarIndex && Paint.Equals(ShownPaint, 0.001f) && PreviewVehicle)
	{
		return;
	}
	SpawnPreviewCar(CarIndex, Paint);
}

void AApexMenuGameMode::SpawnPreviewCar(int32 CarIndex, const FLinearColor& Paint)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	const bool bSameCar = (CarIndex == ShownCarIndex) && PreviewVehicle;
	const FApexCarSpec& Spec = ApexCatalog::GetCar(CarIndex);

	if (bSameCar)
	{
		// Repaint in place: SetupFromSpec is documented as safe to call again.
		PreviewVehicle->SetupFromSpec(Spec, Paint, false);
		PreviewVehicle->SetPreviewMode(true);
		PoseImportedCar(PreviewVehicle);
		GroundCar(PreviewVehicle);
		ShownPaint = Paint;
		CurrentYawSpeed = FMath::Max(CurrentYawSpeed, TurntableSpeed + 60.f);  // a little flourish
		return;
	}

	if (PreviewVehicle)
	{
		PreviewVehicle->Destroy();
		PreviewVehicle = nullptr;
	}

	const FTransform SpawnTM(FRotator(0.f, CarYaw, 0.f), FVector(0.f, 0.f, DiscTopZ + 80.f));
	AApexVehicle* Car = World->SpawnActorDeferred<AApexVehicle>(AApexVehicle::StaticClass(), SpawnTM, nullptr, nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Car)
	{
		return;
	}
	Car->FinishSpawning(SpawnTM);
	Car->SetPreviewMode(true);
	Car->SetupFromSpec(Spec, Paint, false);
	Car->SetPreviewMode(true);  // SetupFromSpec may rebuild physics; make sure the turntable owns it
	Car->RacerName = Spec.DisplayName;
	PoseImportedCar(Car);
	GroundCar(Car);

	PreviewVehicle = Car;
	ShownCarIndex = CarIndex;
	ShownPaint = Paint;
	CurrentYawSpeed = SwapSpinSpeed;
}

void AApexMenuGameMode::PoseImportedCar(AApexVehicle* Car) const
{
	// Imported cars (real wheels, calipers and discs) get the classic showroom pose: front wheels turned so the
	// rim faces swing toward the camera. Placeholder cars stay exactly as before.
	if (Car && Car->GetCarImport())
	{
		Car->SetPreviewWheelSteer(12.f);
	}
}

void AApexMenuGameMode::GroundCar(AApexVehicle* Car) const
{
	if (!Car)
	{
		return;
	}
	// Sit the lowest visible mesh (usually the tyres) exactly on the disc, whatever the pivot.
	TInlineComponentArray<UStaticMeshComponent*> Meshes(Car);
	float MinZ = TNumericLimits<float>::Max();
	bool bAny = false;
	for (UStaticMeshComponent* M : Meshes)
	{
		if (!M || !M->GetStaticMesh() || !M->IsVisible() || M->IsA<UInstancedStaticMeshComponent>())
		{
			continue;
		}
		M->UpdateBounds();
		const FBox Box = M->Bounds.GetBox();
		if (Box.IsValid)
		{
			MinZ = FMath::Min(MinZ, float(Box.Min.Z));
			bAny = true;
		}
	}
	if (bAny)
	{
		Car->AddActorWorldOffset(FVector(0.f, 0.f, DiscTopZ + 0.5f - MinZ), false, nullptr, ETeleportType::TeleportPhysics);
	}
}

// -------------------------------------------------------------------------------------------------
// Player + menu
// -------------------------------------------------------------------------------------------------

void AApexMenuGameMode::SetupPlayer(APlayerController* PC)
{
	if (!PC)
	{
		return;
	}
	PC->bAutoManageActiveCameraTarget = false;
	if (ShowroomCamera)
	{
		PC->SetViewTarget(ShowroomCamera);
	}
	ShowMenu(PC);
}

void AApexMenuGameMode::ShowMenu(APlayerController* PC)
{
	UWorld* World = GetWorld();
	UGameViewportClient* Viewport = World ? World->GetGameViewport() : nullptr;
	if (!Viewport && GEngine)
	{
		Viewport = GEngine->GameViewport;
	}
	if (!Viewport)
	{
		return;
	}

	if (!MenuWidget.IsValid())
	{
		UApexGameInstance* GI = UApexGameInstance::Get(this);
		const bool bReturningFromRace = GI && GI->LastResult.bValid;
		SAssignNew(MenuWidget, SApexMenuRoot)
			.GameInstance(GI)
			.WorldContext(this)
			.InitialScreen(bReturningFromRace ? EApexMenuScreen::Main : EApexMenuScreen::Title)
			.OnGaragePreview(FOnApexGaragePreview::CreateUObject(this, &AApexMenuGameMode::PreviewCar))
			.OnScreenChanged(FOnApexMenuScreenChanged::CreateUObject(this, &AApexMenuGameMode::HandleScreenChanged))
			.OnQuitGame(FSimpleDelegate::CreateUObject(this, &AApexMenuGameMode::QuitGame));
		Viewport->AddViewportWidgetContent(MenuWidget.ToSharedRef(), 10);
		CameraScreen = MenuWidget->GetScreen();
	}

	if (PC)
	{
		FInputModeUIOnly Mode;
		Mode.SetWidgetToFocus(MenuWidget);
		Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		PC->SetInputMode(Mode);
		PC->bShowMouseCursor = true;
	}
	if (FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().SetAllUserFocus(MenuWidget, EFocusCause::SetDirectly);
	}
}

void AApexMenuGameMode::HandleScreenChanged(EApexMenuScreen Screen)
{
	CameraScreen = Screen;
}

void AApexMenuGameMode::QuitGame()
{
	UWorld* World = GetWorld();
	UKismetSystemLibrary::QuitGame(this, World ? World->GetFirstPlayerController() : nullptr, EQuitPreference::Quit, false);
}

// -------------------------------------------------------------------------------------------------
// Tick: turntable, camera rig, neon pulse
// -------------------------------------------------------------------------------------------------

void AApexMenuGameMode::UpdateCamera(float DeltaSeconds, bool bSnap)
{
	if (!ShowroomCamera)
	{
		return;
	}
	const FApexShowroomShot Shot = GetShot(CameraScreen);

	// Slow handheld drift keeps the shot alive.
	const float T = float(ShowroomTime);
	const FVector Drift(FMath::Sin(T * 0.21f) * 45.f, FMath::Sin(T * 0.17f + 1.3f) * 45.f, FMath::Sin(T * 0.29f + 0.4f) * 14.f);
	const FVector TargetLoc = Shot.Location + Drift;

	const FVector BaseLook(0.f, 0.f, Shot.LookZ);
	const FVector2D Fwd = FVector2D(BaseLook.X - TargetLoc.X, BaseLook.Y - TargetLoc.Y).GetSafeNormal();
	const FVector Right(-Fwd.Y, Fwd.X, 0.f);
	const FVector TargetLook = BaseLook - Right * Shot.LookShift;

	if (bSnap)
	{
		CamLocation = TargetLoc;
		CamLookAt = TargetLook;
		CamFov = Shot.Fov;
	}
	else
	{
		CamLocation = FMath::VInterpTo(CamLocation, TargetLoc, DeltaSeconds, 2.2f);
		CamLookAt = FMath::VInterpTo(CamLookAt, TargetLook, DeltaSeconds, 2.6f);
		CamFov = FMath::FInterpTo(CamFov, Shot.Fov, DeltaSeconds, 2.2f);
	}

	ShowroomCamera->SetActorLocationAndRotation(CamLocation, (CamLookAt - CamLocation).Rotation());
	if (UCameraComponent* Cam = ShowroomCamera->GetCameraComponent())
	{
		Cam->SetFieldOfView(CamFov);
	}
}

void AApexMenuGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const float Dt = FMath::Min(DeltaSeconds, 0.1f);
	ShowroomTime += Dt;

	if (PreviewVehicle)
	{
		CurrentYawSpeed = FMath::FInterpTo(CurrentYawSpeed, TurntableSpeed, Dt, 2.4f);
		CarYaw = FMath::Fmod(CarYaw + CurrentYawSpeed * Dt, 360.f);
		FRotator Rot = PreviewVehicle->GetActorRotation();
		Rot.Pitch = 0.f;
		Rot.Roll = 0.f;
		Rot.Yaw = CarYaw;
		PreviewVehicle->SetActorRotation(Rot, ETeleportType::TeleportPhysics);
	}

	if (MenuWidget.IsValid() && ShowroomTime > 1.0)
	{
		if (!bTestScreenShown && TestScreen != EApexMenuScreen::Count)
		{
			bTestScreenShown = true;
			MenuWidget->GoTo(TestScreen);
			NextGarageStep = float(ShowroomTime) + GarageCycleSeconds;
		}
		if (GarageCycleSeconds > 0.f && MenuWidget->GetScreen() == EApexMenuScreen::Garage && ShowroomTime >= NextGarageStep)
		{
			NextGarageStep = float(ShowroomTime) + GarageCycleSeconds;
			MenuWidget->SimulateNav(EApexNav::Right);
		}
	}

	UpdateCamera(Dt, false);

	// Neon breathes on a slow two-beat rhythm.
	const float T = float(ShowroomTime);
	for (int32 i = 0; i < GlowMaterials.Num(); ++i)
	{
		if (UMaterialInstanceDynamic* MID = GlowMaterials[i])
		{
			const float Phase = T * 1.7f + float(i) * 0.9f;
			const float Pulse = 0.7f + 0.3f * FMath::Square(FMath::Sin(Phase));
			MID->SetScalarParameterValue(ApexConst::ParamEmissive, GlowBaseStrength.IsValidIndex(i) ? GlowBaseStrength[i] * Pulse : 20.f * Pulse);
		}
	}
}
