#include "ApexMenuGameMode.h"
#include "ApexLens.h"
#include "ApexTypes.h"
#include "ApexDirector.h"
#include "ApexMenuWidgets.h"
#include "ApexCarGround.h"
#include "ApexVehicle.h"
#include "ApexVehicleFXComponent.h"
#include "ApexCatalog.h"
#include "ApexGameInstance.h"
#include "ApexOnline.h"

#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMesh.h"
#include "Engine/CollisionProfile.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/SkyLightComponent.h"
#include "ProceduralMeshComponent.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/HUD.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/PlatformTime.h"
#include "UnrealClient.h"

namespace
{
	/** A framing of the turntable per menu screen. The camera orbits the car's centre at Azimuth/Elevation and backs
	 *  off until the volume the car sweeps on the turntable fits inside a screen box: ScreenPos is where the car's
	 *  centre lands and FitHalf the half-size of the box it must stay inside, both in NDC (-1..1, +Y up). MinDist
	 *  keeps small cars from crowding the lens on screens that are not about the car. */
	struct FApexShowroomShot
	{
		float AzimuthDeg;
		float ElevationDeg;
		float Fov;
		FVector2D ScreenPos;
		FVector2D FitHalf;
		float MinDist;
	};

	FApexShowroomShot GetShot(EApexMenuScreen Screen)
	{
		switch (Screen)
		{
		// Garage: the car sits in the free area right of the 640 px panel (x 760..1890, y 110..930 at 1080p).
		case EApexMenuScreen::Garage:      return { -40.8f, 6.f, 30.f, FVector2D(0.38f, 0.04f), FVector2D(0.58f, 0.74f), 900.f };
		case EApexMenuScreen::Campaign:
		case EApexMenuScreen::Online:
		case EApexMenuScreen::Main:        return { -40.8f, 8.f, 36.f, FVector2D(0.33f, 0.f), FVector2D(0.56f, 0.62f), 1170.f };
		case EApexMenuScreen::TrackSelect: return { -15.5f, 30.f, 40.f, FVector2D(-0.28f, 0.1f), FVector2D(0.5f, 0.5f), 1380.f };
		case EApexMenuScreen::Settings:    return { -40.8f, 7.f, 32.f, FVector2D(0.46f, 0.f), FVector2D(0.5f, 0.62f), 1000.f };
		// Title: the car sits low, under the logo and the "PRESS ENTER" line (y ~610 px at 1080p).
		case EApexMenuScreen::Title:
		default:                           return { -40.2f, 2.f, 38.f, FVector2D(0.f, -0.5f), FVector2D(0.56f, 0.3f), 1170.f };
		}
	}

	/** Distance at which a cylinder (radius R, height H) seen from Elevation fits the shot's screen box. */
	float FitDistance(const FApexShowroomShot& Shot, float R, float H, float Aspect)
	{
		const float T = FMath::Tan(FMath::DegreesToRadians(Shot.Fov * 0.5f));  // horizontal FOV is kept (MaintainXFOV)
		const float TV = T / FMath::Max(Aspect, 0.5f);
		const float El = FMath::DegreesToRadians(Shot.ElevationDeg);
		// Horizontal: the silhouette of a circle of radius R seen from D spans R / sqrt(D^2 - R^2) in tangent units.
		const float Kx = FMath::Max(Shot.FitHalf.X * T, 0.01f);
		const float Dh = R * FMath::Sqrt(1.f + 1.f / (Kx * Kx));
		// Vertical: the car's height plus the foreshortened disc it sweeps; its near half is closer to the lens.
		const float HalfV = 0.5f * (H * FMath::Cos(El) + 2.f * R * FMath::Sin(El));
		const float Ky = FMath::Max(Shot.FitHalf.Y * TV, 0.01f);
		const float Dv = HalfV / Ky + 0.5f * R;
		return FMath::Max3(Dh, Dv, Shot.MinDist) * 1.04f;  // 4% for the handheld drift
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
			: ScreenArg.Equals(TEXT("campaign"), ESearchCase::IgnoreCase) ? EApexMenuScreen::Campaign
			: ScreenArg.Equals(TEXT("online"), ESearchCase::IgnoreCase) ? EApexMenuScreen::Online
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

	EntryScreen = GI ? GI->ConsumeMenuEntryScreen() : EApexMenuScreen::Title;
	CameraScreen = EntryScreen;
	UpdateCamera(0.f, true);

	if (GI && UApexGameInstance::IsFlowTest())
	{
		FlowVisit = GI->FlowMenuVisits++;
		FString TrackArg;
		FlowTrack = FParse::Value(FCommandLine::Get(), TEXT("ApexFlowTrack="), TrackArg) ? ApexCatalog::GetTrack(FName(*TrackArg)).Id : GI->GetSelectedTrack();
		UE_LOG(LogApex, Display, TEXT("ApexFlow: menu visit %d (entry screen %s); %s"), FlowVisit, ApexMenu::ScreenName(EntryScreen), *GI->DescribeSave());
	}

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

USpotLightComponent* AApexMenuGameMode::AddSpotLight(const FVector& Location, const FVector& Target, const FLinearColor& Color, float IntensityCd, float OuterConeDeg, bool bShadows)
{
	if (!Showroom)
	{
		return nullptr;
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
	if (bShadows)
	{
		L->SetSourceRadius(35.f);  // soft contact shadow under the car
	}
	L->RegisterComponent();
	Showroom->AddInstanceComponent(L);
	return L;
}

void AApexMenuGameMode::AddLathe(const TArray<FVector2D>& Profile, UMaterialInterface* Material, bool bCollide)
{
	if (!Showroom || Profile.Num() < 2)
	{
		return;
	}
	constexpr int32 Sides = 180;
	TArray<FVector> Verts;
	TArray<int32> Tris;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<FProcMeshTangent> Tangents;
	for (int32 p = 0; p + 1 < Profile.Num(); ++p)
	{
		// Own vertices per band: the edge of the disc stays an edge.
		const FVector2D A = Profile[p], B = Profile[p + 1];
		const FVector2D N2 = FVector2D(B.Y - A.Y, A.X - B.X).GetSafeNormal();
		const int32 First = Verts.Num();
		for (int32 i = 0; i <= Sides; ++i)
		{
			const double Ang = UE_DOUBLE_TWO_PI * double(i) / double(Sides);
			const FVector Out(FMath::Cos(Ang), FMath::Sin(Ang), 0.0);
			for (const FVector2D& Q : { A, B })
			{
				Verts.Add(Out * Q.X + FVector(0.0, 0.0, Q.Y));
				Normals.Add((Out * N2.X + FVector(0.0, 0.0, N2.Y)).GetSafeNormal());
				UVs.Add(FVector2D(Out.X * Q.X, Out.Y * Q.X) / 100.0);
				Tangents.Add(FProcMeshTangent(float(-Out.Y), float(Out.X), 0.f));
			}
		}
		for (int32 i = 0; i < Sides; ++i)
		{
			const int32 V = First + i * 2;
			Tris.Append({ V, V + 1, V + 2, V + 1, V + 3, V + 2 });
		}
	}
	UProceduralMeshComponent* Mesh = NewObject<UProceduralMeshComponent>(Showroom);
	Mesh->SetMobility(EComponentMobility::Movable);
	Mesh->SetupAttachment(Showroom->GetRootComponent());
	Mesh->CreateMeshSection(0, Verts, Tris, Normals, UVs, TArray<FColor>(), Tangents, bCollide);
	Mesh->SetMaterial(0, Material);
	Mesh->SetCollisionProfileName(bCollide ? UCollisionProfile::BlockAll_ProfileName : UCollisionProfile::NoCollision_ProfileName);
	Mesh->SetCastShadow(false);
	Mesh->RegisterComponent();
	Showroom->AddInstanceComponent(Mesh);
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
	UStaticMesh* Cube = ApexAssets::LoadMesh(ApexConst::CubeMesh);

	auto Around = [](float AzimuthDeg, float Dist, float Z)
	{
		const float A = FMath::DegreesToRadians(AzimuthDeg);
		return FVector(FMath::Cos(A) * Dist, FMath::Sin(A) * Dist, Z);
	};
	const float CamAz = GetShot(EApexMenuScreen::Garage).AzimuthDeg;
	const float BackAz = CamAz + 180.f;   // straight behind the car; larger angles are further right on the garage screen

	// Polished dark floor: a satin clear coat gives a soft, slightly blurred reflection of the car.
	UMaterialInstanceDynamic* FloorMat = ApexAssets::MakePaint(Showroom, FLinearColor(0.006f, 0.0065f, 0.009f), 0.0f, 0.3f);
	if (FloorMat)
	{
		FloorMat->SetScalarParameterValue(TEXT("ClearCoat"), 0.8f);
		FloorMat->SetScalarParameterValue(TEXT("ClearCoatRoughness"), 0.14f);
	}
	AddMesh(Plane, FVector(0.f, 0.f, 0.f), FRotator::ZeroRotator, FVector(90.f, 90.f, 1.f), FloorMat, true);

	// Turntable: a low black-lacquer disc with a rounded edge, and one thin light line in the groove under it. Both are
	// built here with enough sides to be round at any size (the engine's cylinder showed its corners).
	UMaterialInstanceDynamic* DiscMat = ApexAssets::MakePaint(Showroom, FLinearColor(0.006f, 0.0062f, 0.008f), 0.0f, 0.42f);
	if (DiscMat)
	{
		DiscMat->SetScalarParameterValue(TEXT("ClearCoat"), 1.f);
		DiscMat->SetScalarParameterValue(TEXT("ClearCoatRoughness"), 0.13f);   // blurs the car's reflection with depth
	}
	const float R = 430.f;
	AddLathe({ FVector2D(R - 6.f, 4.f), FVector2D(R, 5.f), FVector2D(R, DiscTopZ - 2.5f), FVector2D(R - 0.8f, DiscTopZ - 0.8f), FVector2D(R - 2.5f, DiscTopZ), FVector2D(0.f, DiscTopZ) }, DiscMat, true);
	RingMaterial = ApexAssets::MakeGlow(Showroom, FLinearColor(0.75f, 0.9f, 1.f), 5.f);
	AddLathe({ FVector2D(R - 5.f, 1.f), FVector2D(R - 5.f, 4.f) }, RingMaterial, false);

	// Back wall: a curve of tall matt slats over a darker backing. It is only lit from below its own foot, behind and to
	// the right of the car, so it is brightest at the floor, dies away upwards and is black where the menu panel sits.
	if (Cube)
	{
		const float WallR = 1650.f;
		const float StepDeg = 2.6f;
		for (int32 Layer = 0; Layer < 2; ++Layer)
		{
			const bool bBacking = Layer == 0;
			UInstancedStaticMeshComponent* Slats = NewObject<UInstancedStaticMeshComponent>(Showroom);
			Slats->SetMobility(EComponentMobility::Movable);
			Slats->SetStaticMesh(Cube);
			Slats->SetMaterial(0, ApexAssets::MakePaint(Showroom, bBacking ? FLinearColor(0.004f, 0.0045f, 0.006f) : FLinearColor(0.045f, 0.048f, 0.06f), 0.0f, 0.62f));
			Slats->SetupAttachment(Showroom->GetRootComponent());
			Slats->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Slats->SetCastShadow(false);
			for (float A = -78.f; A <= 78.f; A += StepDeg)
			{
				const bool bFront = (FMath::RoundToInt(A / StepDeg) & 1) != 0;
				const float Dist = WallR + (bBacking ? 34.f : (bFront ? -16.f : 0.f));
				Slats->AddInstance(FTransform(FRotator(0.f, BackAz + A, 0.f), Around(BackAz + A, Dist, 900.f), FVector(0.14f, bBacking ? 0.84f : 0.66f, 18.f)));
			}
			Slats->RegisterComponent();
			Showroom->AddInstanceComponent(Slats);
		}
	}

	// Light. The shape of the paint comes from what it reflects, as in a photo studio: three long soft boxes over the car.
	// They are real glowing panels, out of the camera's view; a sky light captures them once, so they show in the coat of
	// every car, the glass and the floor for the price of a texture lookup. One shadowed key grounds the car.
	const FLinearColor PanelColor(1.f, 0.985f, 0.96f);
	const float LongYaw = HeroYaw;
	for (int32 i = -1; i <= 1; ++i)
	{
		UMaterialInstanceDynamic* PanelMat = ApexAssets::MakeGlow(Showroom, PanelColor, i == 0 ? 60.f : 34.f);
		const FVector Side = FRotator(0.f, LongYaw + 90.f, 0.f).Vector();
		UStaticMeshComponent* Panel = AddMesh(Cube, Side * (float(i) * 430.f) + FVector(0.f, 0.f, i == 0 ? 720.f : 600.f), FRotator(0.f, LongYaw, float(i) * -28.f),
			FVector(11.f, i == 0 ? 1.7f : 1.1f, 0.05f), PanelMat, false);
		if (Panel)
		{
			Panel->SetCastShadow(false);
			SoftBoxes.Add(Panel);
		}
	}
	SkyLight = NewObject<USkyLightComponent>(Showroom);
	SkyLight->SetMobility(EComponentMobility::Movable);
	SkyLight->SetupAttachment(Showroom->GetRootComponent());
	SkyLight->SetRelativeLocation(FVector(0.f, 0.f, 90.f));
	SkyLight->SourceType = ESkyLightSourceType::SLS_CapturedScene;
	SkyLight->SkyDistanceThreshold = 330.f;   // everything further than this counts as sky: the panels and the wall, not the car
	SkyLight->bRealTimeCapture = false;
	SkyLight->bLowerHemisphereIsBlack = true;
	SkyLight->LowerHemisphereColor = FLinearColor(0.02f, 0.021f, 0.026f);
	SkyLight->SetCastShadows(false);
	SkyLight->SetIntensity(1.35f);
	SkyLight->RegisterComponent();
	Showroom->AddInstanceComponent(SkyLight);
	bRecaptureSky = true;   // once the panels have been drawn

	const FVector Target(0.f, 0.f, 50.f);
	AddSpotLight(Around(CamAz + 34.f, 640.f, 560.f), Target, FLinearColor(1.f, 0.96f, 0.91f), 3000.f, 34.f, true);
	AddSpotLight(Around(CamAz - 78.f, 700.f, 380.f), Target, FLinearColor(0.72f, 0.84f, 1.f), 1300.f, 48.f, false);
	AddSpotLight(Around(BackAz + 58.f, 620.f, 300.f), Target, FLinearColor(0.7f, 0.85f, 1.f), 2400.f, 46.f, false);
	AddSpotLight(Around(BackAz - 58.f, 620.f, 300.f), Target, FLinearColor(1.f, 0.55f, 0.78f), 1500.f, 46.f, false);
	// The wall wash. The lights are under the floor plane and cast no shadow, so they reach the wall but never the floor.
	const float WashAz[4] = { 0.f, 12.f, 24.f, 37.f };
	const float WashCd[4] = { 700.f, 1250.f, 1250.f, 900.f };
	for (int32 i = 0; i < 4; ++i)
	{
		const FLinearColor Tint = FMath::Lerp(FLinearColor(0.22f, 0.42f, 1.f), FLinearColor(0.55f, 0.3f, 1.f), float(i) / 3.f);
		AddSpotLight(Around(BackAz + WashAz[i], 1370.f, -70.f), Around(BackAz + WashAz[i], 1650.f, 90.f), Tint, WashCd[i], 74.f, false);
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
			// Product-shot grade: gentle bloom (light paints and the underglow blew out at 1.6), no chromatic
			// fringe (it smeared colour along every wheel edge), a soft vignette.
			PP.bOverride_BloomIntensity = true;
			PP.BloomIntensity = 0.5f;
			PP.bOverride_VignetteIntensity = true;
			PP.VignetteIntensity = 0.45f;
			PP.bOverride_SceneFringeIntensity = true;
			PP.SceneFringeIntensity = 0.f;
			// The project default is Lumen, which hangs the GPU of this Mac sooner or later (ApexVideo.cpp) and was the
			// slowest thing in the garage. The panels in the sky light do its work here; the floor mirrors in screen space.
			PP.bOverride_DynamicGlobalIlluminationMethod = true;
			PP.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::None;
			PP.bOverride_ReflectionMethod = true;
			PP.ReflectionMethod = EReflectionMethod::ScreenSpace;
			PP.bOverride_ScreenSpaceReflectionIntensity = true;
			PP.ScreenSpaceReflectionIntensity = 100.f;
			PP.bOverride_ScreenSpaceReflectionQuality = true;
			PP.ScreenSpaceReflectionQuality = 50.f;
			PP.bOverride_ScreenSpaceReflectionMaxRoughness = true;
			PP.ScreenSpaceReflectionMaxRoughness = 0.5f;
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
		StyleShowroomCar(PreviewVehicle);
		MeasureCar(PreviewVehicle);
		ShownPaint = Paint;
		return;
	}

	if (PreviewVehicle)
	{
		PreviewVehicle->Destroy();
		PreviewVehicle = nullptr;
	}

	// Every new car starts at the hero angle and turns slowly from there (no spin kick: a fast turn smears the
	// wheels and the floor reflection for a second after each swap).
	CarYaw = HeroYaw;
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
	StyleShowroomCar(Car);
	MeasureCar(Car);

	if (RingMaterial)
	{
		// The light line takes a hint of the car's own glow colour.
		RingMaterial->SetVectorParameterValue(ApexConst::ParamColor, FMath::Lerp(Spec.AccentGlow, FLinearColor(0.8f, 0.92f, 1.f), 0.45f));
	}

	PreviewVehicle = Car;
	ShownCarIndex = CarIndex;
	ShownPaint = Paint;
	CurrentYawSpeed = TurntableSpeed;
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

void AApexMenuGameMode::StyleShowroomCar(AApexVehicle* Car) const
{
	// The track values light up road and fog around a car at speed; on a glossy showroom floor they read as a hot
	// cyan pool under the car that blooms over light paints. Dim them here (FX reads both every frame).
	if (UApexVehicleFXComponent* FX = Car ? Car->GetFX() : nullptr)
	{
		FX->UnderglowCandela = 14.f;
		FX->HeadlightCandela = 450.f;
	}
	// One car, close up and standing still: the full wheels and body. The screen-size rule showed a tyre with 28 sides here.
	if (Car)
	{
		TInlineComponentArray<UStaticMeshComponent*> Meshes(Car);
		for (UStaticMeshComponent* M : Meshes)
		{
			if (M) { M->SetForcedLodModel(1); }
		}
	}
}

void AApexMenuGameMode::MeasureCar(AApexVehicle* Car)
{
	if (!Car)
	{
		return;
	}
	// Bounds of every visible mesh in the car's own frame. The turntable spins the actor around its pivot, so the
	// footprint is the farthest XY corner from the pivot, whatever the yaw.
	const FTransform ActorTM = Car->GetActorTransform();
	float MaxR2 = 0.f;
	float MinZ = TNumericLimits<float>::Max();
	float MaxZ = -TNumericLimits<float>::Max();
	TInlineComponentArray<UStaticMeshComponent*> Meshes(Car);
	for (UStaticMeshComponent* M : Meshes)
	{
		if (!M || !M->GetStaticMesh() || !M->IsVisible() || M->bHiddenInGame || M->IsA<UInstancedStaticMeshComponent>() || M->GetName().StartsWith(TEXT("FX_")))
		{
			continue;
		}
		const FBox Local = M->CalcBounds(M->GetComponentTransform().GetRelativeTransform(ActorTM)).GetBox();
		if (!Local.IsValid || Local.GetSize().GetMax() > 2000.f)
		{
			continue;  // not part of the car body (a stray FX volume would wreck the framing)
		}
		for (int32 Corner = 0; Corner < 8; ++Corner)
		{
			const float X = (Corner & 1) ? float(Local.Max.X) : float(Local.Min.X);
			const float Y = (Corner & 2) ? float(Local.Max.Y) : float(Local.Min.Y);
			MaxR2 = FMath::Max(MaxR2, X * X + Y * Y);
		}
		MinZ = FMath::Min(MinZ, float(Local.Min.Z));
		MaxZ = FMath::Max(MaxZ, float(Local.Max.Z));
	}
	if (MaxR2 <= 1.f || MaxZ <= MinZ)
	{
		return;
	}
	CarFitRadius = FMath::Clamp(FMath::Sqrt(MaxR2), 150.f, 500.f);
	CarFitHeight = FMath::Clamp(MaxZ - MinZ, 60.f, 320.f);
	CarFitCenterZ = float(ActorTM.GetLocation().Z) + 0.5f * (MinZ + MaxZ);
	UE_LOG(LogApex, Log, TEXT("ApexShowroom: %s turntable radius %.0f cm, height %.0f cm, centre z %.0f"),
		*Car->RacerName.ToString(), CarFitRadius, CarFitHeight, CarFitCenterZ);
}

void AApexMenuGameMode::GroundCar(AApexVehicle* Car) const
{
	if (!Car)
	{
		return;
	}
	// The tyres press a few millimetres into the disc: a contact patch, not a point.
	const float Below = ApexCarStance::TyreBottom(Car, -Car->GetGroundLocalZ());
	FVector P = Car->GetActorLocation();
	UE_LOG(LogApex, Log, TEXT("ApexShowroom: %s stands %.2f cm lower"), *Car->RacerName.ToString(), P.Z - (DiscTopZ - 0.35f + Below));
	P.Z = DiscTopZ - 0.35f + Below;
	Car->SetActorLocation(P, false, nullptr, ETeleportType::TeleportPhysics);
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
		SAssignNew(MenuWidget, SApexMenuRoot)
			.GameInstance(GI)
			.WorldContext(this)
			.InitialScreen(EntryScreen)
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

#if !UE_BUILD_SHIPPING
void AApexMenuGameMode::ScriptKey(const FKey& Key)
{
	if (!MenuWidget.IsValid()) { return; }
	MenuWidget->Tick(MenuWidget->GetCachedGeometry(), FPlatformTime::Seconds(), .35f);
	MenuWidget->OnKeyDown(MenuWidget->GetCachedGeometry(), FKeyEvent(Key, FModifierKeysState(), 0u, false, 0u, 0u));
	if (MenuWidget->IsLaunching()) { MenuWidget->Tick(MenuWidget->GetCachedGeometry(), FPlatformTime::Seconds(), .5f); }
}
#endif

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
// Tick: turntable, camera rig
// -------------------------------------------------------------------------------------------------

float AApexMenuGameMode::GetViewAspect() const
{
	const UWorld* World = GetWorld();
	const UGameViewportClient* Viewport = World ? World->GetGameViewport() : nullptr;
	if (!Viewport && GEngine)
	{
		Viewport = GEngine->GameViewport;
	}
	if (Viewport)
	{
		FVector2D Size(0.f, 0.f);
		Viewport->GetViewportSize(Size);
		if (Size.X > 1.f && Size.Y > 1.f)
		{
			return float(Size.X / Size.Y);
		}
	}
	return 16.f / 9.f;
}

void AApexMenuGameMode::UpdateCamera(float DeltaSeconds, bool bSnap)
{
	if (!ShowroomCamera)
	{
		return;
	}
	const FApexShowroomShot Shot = GetShot(CameraScreen);

	// Ease the car footprint so a size change between cars is a glide, not a jump.
	if (bSnap)
	{
		ShownFitRadius = CarFitRadius;
		ShownFitHeight = CarFitHeight;
		ShownFitCenterZ = CarFitCenterZ;
	}
	else
	{
		ShownFitRadius = FMath::FInterpTo(ShownFitRadius, CarFitRadius, DeltaSeconds, 3.f);
		ShownFitHeight = FMath::FInterpTo(ShownFitHeight, CarFitHeight, DeltaSeconds, 3.f);
		ShownFitCenterZ = FMath::FInterpTo(ShownFitCenterZ, CarFitCenterZ, DeltaSeconds, 3.f);
	}

	const float Aspect = GetViewAspect();
	const float Dist = FitDistance(Shot, ShownFitRadius, ShownFitHeight, Aspect);
	const FVector Pivot(0.f, 0.f, ShownFitCenterZ);
	const float Az = FMath::DegreesToRadians(Shot.AzimuthDeg);
	const float El = FMath::DegreesToRadians(Shot.ElevationDeg);
	const FVector Orbit(FMath::Cos(El) * FMath::Cos(Az), FMath::Cos(El) * FMath::Sin(Az), FMath::Sin(El));

	// Slow handheld drift keeps the shot alive; scaled with the distance so it reads the same for every car. The
	// aim is re-solved after the drift, so the car itself stays put on screen.
	const float T = float(ShowroomTime);
	const FVector Drift(FMath::Sin(T * 0.21f) * 0.024f * Dist, FMath::Sin(T * 0.17f + 1.3f) * 0.024f * Dist, FMath::Sin(T * 0.29f + 0.4f) * 0.008f * Dist);
	const FVector TargetLoc = Pivot + Orbit * Dist + Drift;

	// Aim at the pivot, then turn the lens so the pivot lands on Shot.ScreenPos instead of the frame centre.
	const float TanH = FMath::Tan(FMath::DegreesToRadians(Shot.Fov * 0.5f));
	FRotator Aim = (Pivot - TargetLoc).Rotation();
	Aim.Yaw -= FMath::RadiansToDegrees(FMath::Atan(Shot.ScreenPos.X * TanH));
	Aim.Pitch -= FMath::RadiansToDegrees(FMath::Atan(Shot.ScreenPos.Y * TanH / FMath::Max(Aspect, 0.5f)));
	const FVector TargetLook = TargetLoc + Aim.Vector() * Dist;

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
		// Portrait lens on the near side of the car: all of it sharp, the wall of slats behind it soft.
		ApexLens::Focus(Cam, (float)FVector::Dist(CamLocation, Pivot) - 0.35f * ShownFitRadius, 2.2f);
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
		// No teleport: the body does not simulate in preview, and a plain move keeps motion vectors continuous.
		PreviewVehicle->SetActorRotation(Rot, ETeleportType::None);
	}

	if (MenuWidget.IsValid() && ShowroomTime > 1.0)
	{
		if (!bTestScreenShown && TestScreen != EApexMenuScreen::Count)
		{
			bTestScreenShown = true;
			MenuWidget->GoTo(TestScreen);
#if !UE_BUILD_SHIPPING
			// NullRHI has no focused Slate window. Exercise the same online menu
			// selection handler after advancing the otherwise unticked transition.
			if (TestScreen == EApexMenuScreen::Online && FParse::Param(FCommandLine::Get(), TEXT("nullrhi"))
				&& FApexOnline::IsAvailable() && FApexOnline::UsesGrid()
				&& FParse::Param(FCommandLine::Get(), TEXT("ApexTestQuickMatch")))
			{
				MenuWidget->Tick(MenuWidget->GetCachedGeometry(), FPlatformTime::Seconds(), .35f);
				const bool bHandled = MenuWidget->SimulateNav(EApexNav::Confirm);
				UE_LOG(LogApex, Display, TEXT("ApexDuel: headless Quick Match selected=%d"), int32(bHandled));
			}
#endif
			NextGarageStep = float(ShowroomTime) + GarageCycleSeconds;
		}
		if (GarageCycleSeconds > 0.f && MenuWidget->GetScreen() == EApexMenuScreen::Garage && ShowroomTime >= NextGarageStep)
		{
			NextGarageStep = float(ShowroomTime) + GarageCycleSeconds;
			MenuWidget->SimulateNav(EApexNav::Right);
		}
	}

	if (UApexGameInstance::IsFlowTest())
	{
		TickFlowTest();
	}

	UpdateCamera(Dt, false);

	if (bRecaptureSky && SkyLight)
	{
		++ShowroomFrames;
		if (ShowroomFrames == 3)
		{
			SkyLight->RecaptureSky();
		}
		else if (ShowroomFrames > 8)
		{
			// The soft boxes only exist for the sky light: once captured they would just hang in the picture.
			bRecaptureSky = false;
			for (UStaticMeshComponent* Panel : SoftBoxes)
			{
				Panel->SetVisibility(false);
			}
		}
	}
}

// -------------------------------------------------------------------------------------------------
// -ApexFlowTest
// -------------------------------------------------------------------------------------------------

namespace
{
	enum class EApexFlowAct : uint8 { Shot, Key, TrackKey, LogSave, Quit };

	struct FApexFlowStep
	{
		double At;
		EApexFlowAct Act;
		FKey Key;
		const TCHAR* Name;
	};

	FApexFlowStep FlowShot(double At, const TCHAR* Name) { return { At, EApexFlowAct::Shot, FKey(), Name }; }
	FApexFlowStep FlowKey(double At, const FKey& Key) { return { At, EApexFlowAct::Key, Key, TEXT("") }; }

	/** Boot visit: title -> main -> garage (browse, buy, paint) -> main -> track setup -> start. */
	const TArray<FApexFlowStep>& FlowBootSteps()
	{
		static const TArray<FApexFlowStep> Steps = {
			FlowShot(1.5, TEXT("flow_01_title")),
			FlowKey(2.0, EKeys::Enter),                       // title: any key
			FlowShot(3.2, TEXT("flow_02_main")),
			FlowKey(3.4, EKeys::Down),                        // CAMPAIGN -> RACE
			FlowKey(3.6, EKeys::S),                           // RACE -> GARAGE
			FlowKey(4.0, EKeys::Gamepad_FaceButton_Bottom),   // open garage (gamepad A)
			FlowShot(5.4, TEXT("flow_03_garage")),
			FlowKey(5.8, EKeys::Gamepad_DPad_Right),          // next car (the second starter car, owned)
			FlowShot(6.8, TEXT("flow_04_garage_owned")),
			FlowKey(7.2, EKeys::Down),                        // paint row
			FlowKey(7.6, EKeys::Right),                       // paint it: saved for this car
			FlowKey(8.0, EKeys::Right),
			FlowShot(8.6, TEXT("flow_05_garage_paint")),
			FlowKey(9.0, EKeys::Down),                        // action row
			FlowKey(9.4, EKeys::Enter),                       // SELECT: this is now the ride
			FlowShot(9.9, TEXT("flow_06_garage_select")),
			{ 10.0, EApexFlowAct::LogSave, FKey(), TEXT("after paint + select") },
			FlowKey(10.4, EKeys::Up),
			FlowKey(10.7, EKeys::Up),                         // car row
			FlowKey(11.0, EKeys::Gamepad_DPad_Left),          // previous car shows its own paint
			FlowShot(12.0, TEXT("flow_07_garage_prev")),
			FlowKey(12.4, EKeys::Gamepad_DPad_Right),         // back: the new paint is still there
			FlowShot(13.4, TEXT("flow_07b_garage_paint_kept")),
			FlowKey(13.8, EKeys::Gamepad_DPad_Right),         // a locked car
			FlowKey(14.2, EKeys::Gamepad_DPad_Down),
			FlowKey(14.5, EKeys::Gamepad_DPad_Down),          // action row
			FlowShot(15.0, TEXT("flow_08_garage_locked")),
			FlowKey(15.4, EKeys::Gamepad_FaceButton_Bottom),  // buy (or "not enough credits")
			FlowKey(15.7, EKeys::Gamepad_FaceButton_Bottom),  // spending asks twice
			FlowShot(16.0, TEXT("flow_08b_garage_buy")),
			{ 16.1, EApexFlowAct::LogSave, FKey(), TEXT("after buy") },
			FlowKey(16.4, EKeys::Escape),                     // back to main
			FlowShot(17.6, TEXT("flow_08c_main_ride")),
			FlowKey(18.0, EKeys::W),                          // GARAGE -> RACE
			FlowKey(18.4, EKeys::Enter),                      // track select
			FlowShot(19.6, TEXT("flow_09_track")),
			{ 20.0, EApexFlowAct::TrackKey, FKey(), TEXT("") }, // switch track if -ApexFlowTrack asks for the other one
			FlowKey(20.4, EKeys::Gamepad_DPad_Down),          // laps
			FlowKey(20.7, EKeys::Gamepad_DPad_Left),
			FlowKey(21.0, EKeys::Gamepad_DPad_Left),
			FlowKey(21.3, EKeys::Gamepad_DPad_Left),
			FlowKey(21.6, EKeys::Gamepad_DPad_Left),
			FlowKey(21.9, EKeys::Gamepad_DPad_Left),          // 1 lap
			FlowKey(22.3, EKeys::Gamepad_DPad_Down),          // opponents
			FlowKey(22.6, EKeys::Gamepad_DPad_Left),          // 7 -> 5
			FlowShot(23.6, TEXT("flow_09b_track_setup")),
			{ 23.8, EApexFlowAct::LogSave, FKey(), TEXT("track setup") },
			FlowKey(24.1, EKeys::Gamepad_Special_Right),      // START (gamepad Start)
			FlowShot(24.45, TEXT("flow_09c_loading")),
		};
		return Steps;
	}

	/** Back from the race with NEXT RACE: the track screen, the main menu, settings, quit. */
	const TArray<FApexFlowStep>& FlowReturnSteps()
	{
		static const TArray<FApexFlowStep> Steps = {
			FlowShot(1.8, TEXT("flow_17_return")),
			{ 1.9, EApexFlowAct::LogSave, FKey(), TEXT("back from race") },
			FlowKey(2.4, EKeys::Gamepad_FaceButton_Right),    // B: back to main
			FlowShot(3.6, TEXT("flow_18_main_after")),
			FlowKey(4.0, EKeys::Up),                          // wraps round from CAMPAIGN to QUIT
			FlowKey(4.4, EKeys::Up),                          // SETTINGS, whether or not ONLINE is listed
			FlowKey(4.7, EKeys::SpaceBar),
			FlowShot(5.9, TEXT("flow_19_settings")),
			FlowKey(6.3, EKeys::Escape),
			FlowShot(7.4, TEXT("flow_20_main_final")),
			{ 8.2, EApexFlowAct::LogSave, FKey(), TEXT("final") },
			FlowKey(8.4, EKeys::Down),                        // QUIT
			FlowKey(8.8, EKeys::Enter),                       // first press only arms it
			FlowShot(9.4, TEXT("flow_21_quit_armed")),
			FlowKey(9.8, EKeys::Enter),                       // second press exits through the real quit path
			{ 12.0, EApexFlowAct::Quit, FKey(), TEXT("") },   // fallback if the confirm did not quit
		};
		return Steps;
	}
}

void AApexMenuGameMode::TickFlowTest()
{
	if (!MenuWidget.IsValid())
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (FlowClock < 0.0)
	{
		FlowClock = Now;
	}
	if (FlowKeyUpAt > 0.0 && Now >= FlowKeyUpAt)
	{
		ApexMenu::InjectKey(FlowHeldKey, false);
		FlowKeyUpAt = -1.0;
	}

	const TArray<FApexFlowStep>& Steps = FlowVisit == 0 ? FlowBootSteps() : FlowReturnSteps();
	UApexGameInstance* GI = UApexGameInstance::Get(this);
	while (Steps.IsValidIndex(FlowStepIndex) && Now - FlowClock >= Steps[FlowStepIndex].At)
	{
		const FApexFlowStep& Step = Steps[FlowStepIndex++];
		FKey Key = Step.Key;
		switch (Step.Act)
		{
		case EApexFlowAct::Shot:
		{
			const FString File = FString::Printf(TEXT("%s.png"), Step.Name);
			FScreenshotRequest::RequestScreenshot(File, /*bShowUI=*/true, /*bAddFilenameSuffix=*/false);
			UE_LOG(LogApex, Display, TEXT("ApexFlow: shot %s (screen %s, credits %d)"), *File, ApexMenu::ScreenName(MenuWidget->GetScreen()), GI ? GI->GetCredits() : -1);
			break;
		}
		case EApexFlowAct::TrackKey:
			Key = (GI && GI->GetSelectedTrack() != FlowTrack) ? EKeys::D : FKey();
			break;
		case EApexFlowAct::LogSave:
			UE_LOG(LogApex, Display, TEXT("ApexFlow: save (%s): %s"), Step.Name, GI ? *GI->DescribeSave() : TEXT("-"));
			break;
		case EApexFlowAct::Quit:
			UE_LOG(LogApex, Display, TEXT("ApexFlow: done"));
			QuitGame();
			return;
		default:
			break;
		}
		if (Key.IsValid())
		{
			if (FlowKeyUpAt > 0.0)
			{
				ApexMenu::InjectKey(FlowHeldKey, false);
			}
			ApexMenu::InjectKey(Key, true);
			FlowHeldKey = Key;
			FlowKeyUpAt = Now + 0.08;
			UE_LOG(LogApex, Display, TEXT("ApexFlow: press %s (screen %s)"), *Key.ToString(), ApexMenu::ScreenName(MenuWidget->GetScreen()));
		}
	}
}
