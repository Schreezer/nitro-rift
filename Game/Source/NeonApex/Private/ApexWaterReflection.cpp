// NITRO RIFT — see ApexWaterReflection.h.
#include "ApexWaterReflection.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SceneCaptureComponentCube.h"
#include "Components/SceneComponent.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/TextureRenderTargetCube.h"
#include "Camera/CameraTypes.h"
#include "CollisionQueryParams.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "UObject/UObjectIterator.h"

#include "ApexTypes.h"
#include "ApexVideo.h"

namespace ApexWaterLocal
{
	TAutoConsoleVariable<int32> CVarMode(TEXT("apex.World.WaterReflections"), -1,
		TEXT("Harbor water. -1: by quality preset (Epic 2; High 1 at the wheel and 2 in the flyby and stills; Medium and iOS 1; Low 0), 0: painted lights, 1: one captured cube map, 2: planar, every frame."));
	TAutoConsoleVariable<float> CVarScale(TEXT("apex.World.WaterReflectionScale"), 0.f,
		TEXT("Planar water: lines of the mirror picture as a share of the lines the 3D view is shaded at. 0: by quality preset (High 0.5, Ultra 0.75)."));
	TAutoConsoleVariable<float> CVarDistance(TEXT("apex.World.WaterReflectionDistance"), 0.f,
		TEXT("Planar water: metres beyond which nothing is mirrored. 0: no limit beyond each mesh's own draw distance."));

	TAutoConsoleVariable<int32> CVarHold(TEXT("apex.World.WaterReflectionHold"), 0,
		TEXT("Diagnostic. 1: planar water keeps the picture it has and draws no new one (the honest way to measure it with -ApexPerfAB)."));

	TAutoConsoleVariable<int32> CVarEvery(TEXT("apex.World.WaterReflectionEvery"), 1,
		TEXT("Planar water: draw the mirror picture every so many frames (a second view of the city costs about 4.5 ms on an M1 Max). Each picture is looked up from where it was taken, so an older one still lines up."));

	/** Is there water on the screen? A grid of sight lines, a few each frame; the whole grid takes GridX * GridY / RaysPerFrame frames. */
	constexpr int32 GridX = 12;
	constexpr int32 GridY = 6;
	constexpr int32 RaysPerFrame = 9;
	/** Seconds the mirror goes on after the last sight line that reached the water. */
	constexpr float SeenFor = 0.4f;
	constexpr double MaxSight = 160000.0;

	/** The mirror picture sees a little more than the screen: ripples at the edge look past it. */
	constexpr float Widen = 1.10f;

	const FName ParamMode(TEXT("MirrorMode"));
	const FName ParamMirror(TEXT("MirrorTex"));
	const FName ParamCube(TEXT("MirrorCube"));
	const FName ParamPos(TEXT("MirrorPos"));
	const FName ParamForward(TEXT("MirrorForward"));
	const FName ParamRight(TEXT("MirrorRight"));
	const FName ParamUp(TEXT("MirrorUp"));
	const FName ParamCubePos(TEXT("CubePos"));
	const FName ParamCubeMin(TEXT("CubeMin"));
	const FName ParamCubeMax(TEXT("CubeMax"));

	/** Only what a reflection can show. No shadows, no screen effects: they are half the cost of a view and lost in the ripples. */
	void StripFlags(FEngineShowFlags& F)
	{
		F.SetTemporalAA(false);
		F.SetAntiAliasing(false);
		F.SetMotionBlur(false);
		F.SetBloom(false);
		F.SetEyeAdaptation(false);
		F.SetAmbientOcclusion(false);
		F.SetDistanceFieldAO(false);
		F.SetScreenSpaceReflections(false);
		F.SetLumenGlobalIllumination(false);
		F.SetLumenReflections(false);
		F.SetDynamicShadows(false);
		F.SetContactShadows(false);
		F.SetVolumetricFog(false);
		F.SetLightShafts(false);
		F.SetDecals(false);
		F.SetDepthOfField(false);
		F.SetLensFlares(false);
		F.SetAtmosphere(false);   // the night sky is a dome mesh; its tables alone were a fifth of the mirror's time
	}

	void StripPost(FPostProcessSettings& PP)
	{
		PP.bOverride_DynamicGlobalIlluminationMethod = true;
		PP.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::None;
		PP.bOverride_ReflectionMethod = true;
		PP.ReflectionMethod = EReflectionMethod::None;
	}
}
using namespace ApexWaterLocal;

AApexWaterReflection::AApexWaterReflection()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;   // the player's camera is final by then
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));

	Mirror = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("Mirror"));
	Mirror->SetupAttachment(RootComponent);
	Mirror->bCaptureEveryFrame = false;
	Mirror->bCaptureOnMovement = false;
	Mirror->bAlwaysPersistRenderingState = false;
	Mirror->CaptureSource = ESceneCaptureSource::SCS_SceneColorHDRNoAlpha;
	Mirror->LODDistanceFactor = 2.5f;
	StripFlags(Mirror->ShowFlags);
	StripPost(Mirror->PostProcessSettings);

	Cube = CreateDefaultSubobject<USceneCaptureComponentCube>(TEXT("Cube"));
	Cube->SetupAttachment(RootComponent);
	Cube->bCaptureEveryFrame = false;
	Cube->bCaptureOnMovement = false;
	Cube->CaptureSource = ESceneCaptureSource::SCS_SceneColorHDRNoAlpha;
	StripFlags(Cube->ShowFlags);
	StripPost(Cube->PostProcessSettings);
}

EApexWaterMode AApexWaterReflection::WantedMode() const
{
	if (!FApp::CanEverRender())
	{
		return EApexWaterMode::Painted;
	}
	int32 M = CVarMode.GetValueOnGameThread();
	if (M < 0)
	{
		const int32 Quality = ApexVideo::GetQuality();
		if (PLATFORM_IOS)
		{
			M = Quality >= 1 ? 1 : 0;   // a second view of the city every frame is out of the question on a phone until it is timed on one
		}
		else if (Quality == 2)
		{
			// A second view of the city takes 4.5 ms of an M1 Max frame: at the wheel that is the difference between 60 fps and not.
			// Nobody is at the wheel while the picture comes from another camera than the car's.
			const APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
			M = PC && PC->GetPawn() && PC->GetViewTarget() != PC->GetPawn() ? 2 : 1;
		}
		else
		{
			M = Quality >= 3 ? 2 : Quality;
		}
	}
	return EApexWaterMode(FMath::Clamp(M, 0, 2));
}

void AApexWaterReflection::Init(const TArray<UPrimitiveComponent*>& WaterTiles, const TArray<UPrimitiveComponent*>& Submerged, UMaterialInterface* Material,
	float InWaterZ, const FVector& InCubeSpot, const TArray<FBox2D>& InShores)
{
	if (!Material || WaterTiles.Num() == 0)
	{
		return;
	}
	WaterZ = InWaterZ;
	CubeSpot = InCubeSpot;
	Shores = InShores;
	FBox2D Shore(ForceInit);
	for (const FBox2D& R : Shores) { Shore += R; }
	Water = UMaterialInstanceDynamic::Create(Material, this);
	Water->SetVectorParameterValue(ParamCubeMin, FLinearColor((float)Shore.Min.X, (float)Shore.Min.Y, 0.f));
	Water->SetVectorParameterValue(ParamCubeMax, FLinearColor((float)Shore.Max.X, (float)Shore.Max.Y, 0.f));
	for (UPrimitiveComponent* T : WaterTiles)
	{
		T->SetMaterial(0, Water);
		Tiles.Add(T);
		Mirror->HideComponent(T);
		Cube->HideComponent(T);
	}
	for (UPrimitiveComponent* S : Submerged)
	{
		Mirror->HideComponent(S);
	}
	// Whatever else lies wholly under the surface (the bay tunnel) would stand between the mirrored camera and the sky.
	int32 Under = 0;
	for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
	{
		if (It->GetWorld() == GetWorld() && It->IsRegistered() && It->Bounds.Origin.Z + It->Bounds.BoxExtent.Z < WaterZ + 5.f && !Tiles.Contains(*It))
		{
			Mirror->HideComponent(*It);
			++Under;
		}
	}
	bReady = true;
	SetMode(WantedMode());
	UE_LOG(LogApex, Log, TEXT("ApexWater: %d tiles, %d submerged pieces and %d more under the surface left out of the mirror."), Tiles.Num(), Submerged.Num(), Under);
}

void AApexWaterReflection::SetMode(EApexWaterMode NewMode)
{
	Mode = NewMode;
	if (Mode != EApexWaterMode::Planar && MirrorTarget)
	{
		Mirror->TextureTarget = nullptr;
		MirrorTarget->ReleaseResource();
		MirrorTarget = nullptr;
	}
	// The cube map stays once it is there: High goes back to it from every still and flyby.
	if (Mode != EApexWaterMode::Painted && !CubeTarget)
	{
		// Behind the loading cover: once when the world stands, once more when its textures have streamed in.
		FramesUntilCube = 3;
		CubesLeft = 2;
	}
	bMirrorShown = false;
	if (Water)
	{
		Water->SetScalarParameterValue(ParamMode, Mode != EApexWaterMode::Painted && CubeTarget ? 1.f : 0.f);   // planar: until its first picture
	}
	UE_LOG(LogApex, Log, TEXT("ApexWater: %s reflections"), Mode == EApexWaterMode::Planar ? TEXT("planar") : (Mode == EApexWaterMode::Captured ? TEXT("captured") : TEXT("painted")));
}

bool AApexWaterReflection::WaterInView(const FMinimalViewInfo& View)
{
	bool bDrawn = false;
	for (const TWeakObjectPtr<UPrimitiveComponent>& T : Tiles)
	{
		if (T.IsValid() && T->WasRecentlyRendered(0.12f))
		{
			bDrawn = true;
			break;
		}
	}
	const UWorld* World = GetWorld();
	if (!bDrawn || !World)
	{
		return false;
	}
	// A tile is 400 m wide, so its bounds stick out over the roofs of the boulevard for half a lap in which no water is on the
	// screen, and a second view of the city is the dearest thing in the frame. Look for the water itself.
	const double Now = World->GetRealTimeSeconds();
	const FRotationMatrix Axes(View.Rotation);
	const FVector Fwd = Axes.GetScaledAxis(EAxis::X), Rgt = Axes.GetScaledAxis(EAxis::Y), Up = Axes.GetScaledAxis(EAxis::Z);
	const double TanX = FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(View.FOV, 10.f, 150.f) * 0.5f));
	FIntPoint Render, Output;
	ApexVideo::CurrentSizes(Render, Output);
	const double TanY = TanX * Output.Y / FMath::Max(Output.X, 1);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(ApexWaterSight), /*bTraceComplex=*/false);
	for (const TWeakObjectPtr<UPrimitiveComponent>& T : Tiles)
	{
		if (T.IsValid()) { Q.AddIgnoredComponent(T.Get()); }
	}
	if (const APawn* Pawn = UGameplayStatics::GetPlayerPawn(this, 0)) { Q.AddIgnoredActor(Pawn); }
	for (int32 I = 0; I < RaysPerFrame; ++I)
	{
		// 31 is prime to the 72 cells: neighbouring frames look at far apart parts of the screen.
		SightCell = (SightCell + 31) % (GridX * GridY);
		const double X = ((SightCell % GridX) + 0.5) / GridX * 2.0 - 1.0;
		const double Y = ((SightCell / GridX) + 0.5) / GridY * 2.0 - 1.0;
		const FVector Dir = (Fwd + Rgt * (X * TanX) + Up * (Y * TanY)).GetSafeNormal();
		if (Dir.Z > -0.002)
		{
			continue;
		}
		const double Dist = (WaterZ - View.Location.Z) / Dir.Z;
		const FVector P = View.Location + Dir * Dist;
		if (Dist <= 0.0 || Dist > MaxSight || !Shores.ContainsByPredicate([&P](const FBox2D& R) { return R.IsInside(FVector2D(P)); }))
		{
			continue;
		}
		FHitResult Hit;
		if (!World->LineTraceSingleByChannel(Hit, View.Location, P - Dir * 50.0, ECC_Visibility, Q))
		{
			LastSeen = Now;
			break;
		}
	}
	return Now - LastSeen < SeenFor;
}

void AApexWaterReflection::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bReady || !Water)
	{
		return;
	}
	const EApexWaterMode Want = WantedMode();
	if (Want != Mode)
	{
		SetMode(Want);
	}
	if (Mode != EApexWaterMode::Painted && CubesLeft > 0 && --FramesUntilCube <= 0)
	{
		CaptureCube();
		FramesUntilCube = 90;
		--CubesLeft;
	}
	if (Mode == EApexWaterMode::Planar && (CVarHold.GetValueOnGameThread() == 0 || !bMirrorShown))
	{
		const APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
		if (PC && PC->PlayerCameraManager)
		{
			FMinimalViewInfo View = PC->PlayerCameraManager->GetCameraCacheView();
			// Off the race track (flyby, photo, replay) the camera jumps: draw first, look afterwards.
			const bool bCut = FVector::DistSquared(View.Location, LastEye) > FMath::Square(3000.0);
			LastEye = View.Location;
			if (bCut) { LastSeen = GetWorld()->GetRealTimeSeconds(); }
			const bool bDue = bCut || !bMirrorShown || GFrameCounter % (uint64)FMath::Max(CVarEvery.GetValueOnGameThread(), 1) == 0;
			++Asked;
			if (WaterInView(View) && bDue)
			{
				++Drawn;
				CapturePlanar(View);
			}
		}
	}
}

void AApexWaterReflection::CaptureCube()
{
	if (!CubeTarget)
	{
		CubeTarget = NewObject<UTextureRenderTargetCube>(this);
		CubeTarget->ClearColor = FLinearColor::Black;
		CubeTarget->Init(PLATFORM_IOS ? 128 : (ApexVideo::GetQuality() >= 2 ? 512 : 256), PF_FloatRGBA);
		CubeTarget->UpdateResourceImmediate(true);
	}
	Cube->TextureTarget = CubeTarget;
	Cube->SetWorldLocation(CubeSpot);
	Cube->CaptureScene();
	Water->SetTextureParameterValue(ParamCube, CubeTarget);
	Water->SetVectorParameterValue(ParamCubePos, FLinearColor((float)CubeSpot.X, (float)CubeSpot.Y, (float)CubeSpot.Z));
	if (!bMirrorShown)
	{
		Water->SetScalarParameterValue(ParamMode, 1.f);
	}
}

void AApexWaterReflection::CapturePlanar(const FMinimalViewInfo& View)
{
	if (View.Location.Z <= WaterZ + 10.f)
	{
		return;
	}
	FIntPoint Render, Output;
	ApexVideo::CurrentSizes(Render, Output);
	if (Render.X < 16 || Render.Y < 16)
	{
		return;
	}
	const float Wanted = CVarScale.GetValueOnGameThread();
	const float Scale = FMath::Clamp(Wanted > 0.f ? Wanted : (ApexVideo::GetQuality() >= 3 ? 0.75f : 0.5f), 0.1f, 1.f);
	// Sized for the preset, not for this frame's dynamic resolution: a target that follows it would be made again every few frames.
	const int32 Lines = FMath::Clamp(FMath::RoundToInt(ApexVideo::Spec(ApexVideo::GetMode()).RenderLines * Scale / 32.f) * 32, 128, 1440);
	const int32 Columns = FMath::Clamp(FMath::RoundToInt((float)Lines * Output.X / FMath::Max(Output.Y, 1) / 32.f) * 32, 128, 3840);
	if (!MirrorTarget || MirrorTarget->SizeX != Columns || MirrorTarget->SizeY != Lines)
	{
		if (!MirrorTarget)
		{
			MirrorTarget = NewObject<UTextureRenderTarget2D>(this);
			MirrorTarget->ClearColor = FLinearColor::Black;
			MirrorTarget->AddressX = TA_Clamp;
			MirrorTarget->AddressY = TA_Clamp;
			MirrorTarget->bAutoGenerateMips = true;
			MirrorTarget->InitCustomFormat(Columns, Lines, PF_FloatRGBA, /*bInForceLinearGamma=*/true);
		}
		else
		{
			MirrorTarget->ResizeTarget(Columns, Lines);
		}
		MirrorTarget->UpdateResourceImmediate(true);
		Mirror->TextureTarget = MirrorTarget;
		Water->SetTextureParameterValue(ParamMirror, MirrorTarget);
		UE_LOG(LogApex, Log, TEXT("ApexWater: mirror picture %d x %d"), Columns, Lines);
	}

	// The mirror image of a camera is a camera again when its up axis is turned round: forward and right are reflected, up is reflected
	// and negated. That picture is the reflection upside down, which the material undoes by projecting world points into it.
	const FQuat Q = View.Rotation.Quaternion();
	auto Reflect = [](const FVector& V) { return FVector(V.X, V.Y, -V.Z); };
	const FVector Forward = Reflect(Q.GetForwardVector());
	const FVector Right = Reflect(Q.GetRightVector());
	const FVector Up = -Reflect(Q.GetUpVector());
	const FVector Location(View.Location.X, View.Location.Y, 2.0 * WaterZ - View.Location.Z);

	const float TanX = FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(View.FOV, 10.f, 150.f) * 0.5f)) * Widen;
	const float TanY = TanX * (float)Lines / (float)Columns;
	Mirror->FOVAngle = FMath::RadiansToDegrees(2.f * FMath::Atan(TanX));
	Mirror->MaxViewDistanceOverride = CVarDistance.GetValueOnGameThread() > 0.f ? CVarDistance.GetValueOnGameThread() * 100.f : -1.f;
	Mirror->SetWorldLocationAndRotation(Location, FRotationMatrix::MakeFromXZ(Forward, Up).ToQuat());
	Mirror->CaptureSceneDeferred();

	auto V4 = [](const FVector& V, float W) { return FLinearColor((float)V.X, (float)V.Y, (float)V.Z, W); };
	Water->SetVectorParameterValue(ParamPos, V4(Location, FMath::Log2((float)Lines)));
	Water->SetVectorParameterValue(ParamForward, V4(Forward, 0.f));
	Water->SetVectorParameterValue(ParamRight, V4(Right / TanX, 0.f));
	Water->SetVectorParameterValue(ParamUp, V4(Up / TanY, 0.f));
	if (!bMirrorShown)
	{
		Water->SetScalarParameterValue(ParamMode, 2.f);
		bMirrorShown = true;
	}
}

void AApexWaterReflection::EndPlay(const EEndPlayReason::Type Reason)
{
	if (Asked > 0)
	{
		UE_LOG(LogApex, Log, TEXT("ApexWater: mirror drawn in %d of %d frames (%.0f%%)"), Drawn, Asked, 100.f * Drawn / Asked);
	}
	Super::EndPlay(Reason);
}
