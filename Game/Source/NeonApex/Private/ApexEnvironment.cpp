// NEON APEX — lighting, sky, fog and post for a track (system 3: track & world).
#include "ApexEnvironment.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexTypes.h"
#include "Components/SceneComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/SkyLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/Scene.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"
#include "UObject/SoftObjectPath.h"
// ASkyAtmosphere is declared in Components/SkyAtmosphereComponent.h (included above). UE-API-CHECK

namespace ApexEnvLocal
{
	/** Engine sample cloud material (ships with the engine content). Guarded: clouds are skipped if missing. */
	const TCHAR* CloudMaterialPath = TEXT("/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst.m_SimpleVolumetricCloud_Inst"); // UE-API-CHECK: engine content path

	// Physical camera used for the locked exposure: ISO 100, 1 s, f/4  ->  EV100 = log2(4^2 / 1) = 4.
	constexpr float CameraISO = 100.f;
	constexpr float CameraShutter = 1.f;
	constexpr float CameraFStop = 4.f;
	constexpr float CameraEV100 = 4.f;
}
using namespace ApexEnvLocal;   // named (not anonymous) so unity builds cannot clash with other files' helpers

AApexEnvironment::AApexEnvironment()
{
	PrimaryActorTick.bCanEverTick = false;

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Movable);
	RootComponent = Root;

	// Moon / sun. Movable so the theme can re-aim it at runtime; it is the atmosphere's sun so the sky colours
	// itself from its angle (dark navy at night, orange band at sunset).
	Sun = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("Sun"));
	Sun->SetupAttachment(Root);
	Sun->SetMobility(EComponentMobility::Movable);
	Sun->bAtmosphereSunLight = true;               // UE-API-CHECK: public UPROPERTY bitfield on UDirectionalLightComponent
	Sun->AtmosphereSunLightIndex = 0;
	Sun->bUseTemperature = false;
	Sun->Intensity = 4.f;                           // lux
	Sun->DynamicShadowDistanceMovableLight = 30000.f;
	Sun->CascadeDistributionExponent = 2.4f;
	Sun->VolumetricScatteringIntensity = 1.f;
	Sun->CastShadows = true;

	SkyAtmosphere = CreateDefaultSubobject<USkyAtmosphereComponent>(TEXT("SkyAtmosphere"));
	SkyAtmosphere->SetupAttachment(Root);

	// Real-time captured sky light: it follows the theme's sky instantly, with no baked cubemap.
	SkyLight = CreateDefaultSubobject<USkyLightComponent>(TEXT("SkyLight"));
	SkyLight->SetupAttachment(Root);
	SkyLight->SetMobility(EComponentMobility::Movable);
	SkyLight->bRealTimeCapture = true;             // UE-API-CHECK: public UPROPERTY in 5.x (no setter before register)
	SkyLight->SourceType = ESkyLightSourceType::SLS_CapturedScene;
	SkyLight->bLowerHemisphereIsBlack = false;
	SkyLight->Intensity = 1.f;

	// Volumetric height fog: gives the neon and the low sun visible beams.
	HeightFog = CreateDefaultSubobject<UExponentialHeightFogComponent>(TEXT("HeightFog"));
	HeightFog->SetupAttachment(Root);
	HeightFog->bEnableVolumetricFog = true;        // UE-API-CHECK: public property in 5.x

	static ConstructorHelpers::FObjectFinder<UMaterialInterface> CloudFinder(CloudMaterialPath);
	if (CloudFinder.Succeeded())
	{
		CloudMaterial = CloudFinder.Object;
	}
}

AApexEnvironment* AApexEnvironment::Find(const UObject* WorldContext)
{
	UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	if (!World)
	{
		return nullptr;
	}
	for (TActorIterator<AApexEnvironment> It(World); It; ++It)
	{
		if (IsValid(*It))
		{
			return *It;
		}
	}
	return nullptr;
}

void AApexEnvironment::BeginPlay()
{
	Super::BeginPlay();
	bBeganPlay = true;

	// One environment per world: if another is already active, this one bows out.
	UWorld* World = GetWorld();
	if (World)
	{
		for (TActorIterator<AApexEnvironment> It(World); It; ++It)
		{
			if (*It != this && IsValid(*It) && It->HasActorBegunPlay())
			{
				UE_LOG(LogApex, Warning, TEXT("ApexEnvironment: a second environment was spawned; destroying the duplicate."));
				Destroy();
				return;
			}
		}
	}

	if (bRespectMapLighting)
	{
		DisableComponentsTheMapProvides();
	}

	if (!bHasTheme)
	{
		const AApexTrack* Track = AApexTrack::Get(this);
		if (Track && Track->IsBuilt())
		{
			ApplyTheme(Track->GetTheme());
		}
		else
		{
			ApplyTheme(ApexTrackLayouts::Get(FallbackTrackId).Theme);
		}
	}
	else
	{
		// A theme arrived before BeginPlay (spawned and themed in the same frame): re-apply now that the
		// world is fully up so the post volume exists and the sky light recaptures.
		ApplyTheme(Applied);
	}
}

void AApexEnvironment::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (IsValid(PostVolume))
	{
		PostVolume->Destroy();
	}
	PostVolume = nullptr;
	bBeganPlay = false;
	Super::EndPlay(EndPlayReason);
}

void AApexEnvironment::DisableComponentsTheMapProvides()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* A = *It;
		if (!IsValid(A) || A == this)
		{
			continue;
		}
		bMapHasSun |= A->IsA<ADirectionalLight>();
		bMapHasAtmosphere |= A->IsA<ASkyAtmosphere>();
		bMapHasSkyLight |= A->IsA<ASkyLight>();
		bMapHasFog |= A->IsA<AExponentialHeightFog>();
	}
	auto Off = [](USceneComponent* C)
	{
		if (C)
		{
			C->SetVisibility(false);
			C->Deactivate();
		}
	};
	if (bMapHasSun)
	{
		Off(Sun);
	}
	if (bMapHasAtmosphere)
	{
		Off(SkyAtmosphere);
	}
	if (bMapHasSkyLight)
	{
		Off(SkyLight);
	}
	if (bMapHasFog)
	{
		Off(HeightFog);
	}
	if (bMapHasSun || bMapHasAtmosphere || bMapHasSkyLight || bMapHasFog)
	{
		UE_LOG(LogApex, Log, TEXT("ApexEnvironment: map provides sun=%d atmosphere=%d skylight=%d fog=%d; those are left to the map."),
			bMapHasSun, bMapHasAtmosphere, bMapHasSkyLight, bMapHasFog);
	}
}

void AApexEnvironment::ApplyTheme(const FApexTrackTheme& Theme)
{
	Applied = Theme;
	bHasTheme = true;

	if (!bMapHasSun)
	{
		ApplyLight(Theme);
	}
	if (!bMapHasAtmosphere)
	{
		ApplySky(Theme);
	}
	if (!bMapHasFog)
	{
		ApplyFog(Theme);
	}
	ApplyClouds(Theme);

	if (GetWorld() && bBeganPlay)
	{
		EnsurePostVolume();
		ApplyPost(Theme);
	}

	if (SkyLight && !bMapHasSkyLight)
	{
		SkyLight->SetIntensity(Theme.SkyLightIntensity);
		SkyLight->SetLowerHemisphereColor(Theme.SkyLowerHemisphere);
		SkyLight->SetVolumetricScatteringIntensity(Theme.bNight ? 0.5f : 1.f);
		if (SkyLight->IsRegistered())
		{
			SkyLight->RecaptureSky();               // real-time capture updates anyway; this forces the first frame
		}
	}
}

void AApexEnvironment::ApplyLight(const FApexTrackTheme& T)
{
	if (!Sun)
	{
		return;
	}
	// The light travels along its forward vector: pitch below the horizon by the elevation, yaw = azimuth.
	const FRotator Aim(-FMath::Clamp(T.SunElevationDeg, 1.f, 89.f), T.SunAzimuthDeg, 0.f);
	Sun->SetWorldRotation(Aim);
	Sun->SetIntensity(T.SunIntensityLux);
	Sun->SetLightColor(T.SunColor);
	Sun->SetLightSourceAngle(T.SunSourceAngleDeg);  // UE-API-CHECK: UDirectionalLightComponent::SetLightSourceAngle

	// Low sun: long dynamic shadows and soft light shafts through the canyon. Night: the moon only needs
	// shadows near the car; the neon does the rest.
	Sun->SetDynamicShadowDistanceMovableLight(T.bNight ? 15000.f : 40000.f); // UE-API-CHECK: setter exists on UDirectionalLightComponent
	Sun->SetVolumetricScatteringIntensity(T.bNight ? 2.f : 1.2f);
	Sun->SetEnableLightShaftBloom(!T.bNight);       // UE-API-CHECK: light shaft bloom setters
	Sun->SetBloomScale(0.08f);
	Sun->SetBloomThreshold(4.f);
	Sun->SetBloomTint(T.SunColor.ToFColor(true));
}

void AApexEnvironment::ApplySky(const FApexTrackTheme& T)
{
	if (!SkyAtmosphere)
	{
		return;
	}
	// Night: the moon lights a physically-correct daytime sky that would read as dusk; the luminance factor
	// pushes it down to a deep navy so the neon owns the frame. Sunset: factor ~1, the low sun does the colour.
	SkyAtmosphere->SetSkyLuminanceFactor(T.SkyLuminanceFactor);   // UE-API-CHECK: USkyAtmosphereComponent::SetSkyLuminanceFactor
	// Hazier air at sunset makes a wider glow around the sun.
	SkyAtmosphere->SetMieScatteringScale(T.bNight ? 0.003996f : 0.0075f);    // UE-API-CHECK: Mie setters
	SkyAtmosphere->SetMieAnisotropy(T.bNight ? 0.8f : 0.85f);
	SkyAtmosphere->SetHeightFogContribution(T.bNight ? 0.5f : 1.f);
}

void AApexEnvironment::ApplyFog(const FApexTrackTheme& T)
{
	if (!HeightFog)
	{
		return;
	}
	HeightFog->SetFogDensity(T.FogDensity);
	HeightFog->SetFogHeightFalloff(T.FogHeightFalloff);
	HeightFog->SetStartDistance(T.FogStartDistance);
	HeightFog->SetFogMaxOpacity(T.bNight ? 0.92f : 0.85f);
	// UE-API-CHECK: 5.1+ renamed the colours to *Luminance; the Set*Color setters were kept as the public API.
	HeightFog->SetFogInscatteringColor(T.FogColor);
	HeightFog->SetDirectionalInscatteringColor(T.FogDirectionalColor);
	HeightFog->SetDirectionalInscatteringExponent(T.bNight ? 6.f : 4.f);
	HeightFog->SetDirectionalInscatteringStartDistance(T.FogStartDistance * 2.f);

	// Volumetric fog: neon and the gantry point lights scatter into visible halos; the low sun makes shafts.
	HeightFog->SetVolumetricFog(true);
	HeightFog->SetVolumetricFogScatteringDistribution(T.bNight ? 0.4f : 0.7f);
	HeightFog->SetVolumetricFogAlbedo(T.bNight ? FColor(200, 205, 255) : FColor(255, 225, 200));
	HeightFog->SetVolumetricFogExtinctionScale(T.VolumetricFogExtinction);
	HeightFog->SetVolumetricFogDistance(T.bNight ? 9000.f : 14000.f);
	HeightFog->SetVolumetricFogStartDistance(0.f);    // UE-API-CHECK: setter added in 5.x
}

void AApexEnvironment::ApplyClouds(const FApexTrackTheme& T)
{
	if (!T.bVolumetricClouds)
	{
		if (Clouds)
		{
			Clouds->DestroyComponent();
			Clouds = nullptr;
		}
		return;
	}
	if (!Clouds)
	{
		UMaterialInterface* CloudMat = CloudMaterial ? CloudMaterial.Get() : LoadObject<UMaterialInterface>(nullptr, CloudMaterialPath);
		if (!CloudMat)
		{
			UE_LOG(LogApex, Log, TEXT("ApexEnvironment: cloud material missing; sky without volumetric clouds."));
			return;
		}
		Clouds = NewObject<UVolumetricCloudComponent>(this, TEXT("VolumetricClouds"));
		if (!Clouds)
		{
			return;
		}
		Clouds->SetupAttachment(Root);
		Clouds->SetMaterial(CloudMat);               // UE-API-CHECK: UVolumetricCloudComponent::SetMaterial
		Clouds->RegisterComponent();
		AddInstanceComponent(Clouds);
	}
	// A high, thin layer: catches the sunset from below without hiding the sun disc near the horizon.
	Clouds->SetLayerBottomAltitude(6.f);              // km    UE-API-CHECK: cloud layer setters (km units)
	Clouds->SetLayerHeight(4.f);                       // km
	Clouds->SetTracingMaxDistance(50.f);              // km
	Clouds->SetViewSampleCountScale(0.75f);           // cheaper; the layer is far away
	Clouds->SetShadowViewSampleCountScale(0.5f);
}

void AApexEnvironment::EnsurePostVolume()
{
	if (IsValid(PostVolume))
	{
		return;
	}
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	FActorSpawnParameters P;
	P.Owner = this;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	PostVolume = World->SpawnActor<APostProcessVolume>(APostProcessVolume::StaticClass(), FTransform::Identity, P);
	if (PostVolume)
	{
		PostVolume->bUnbound = true;
		PostVolume->Priority = 10.f;                  // above map volumes; the FX system's speed PP blends on top
		PostVolume->BlendWeight = 1.f;
		PostVolume->bEnabled = true;
	}
}

void AApexEnvironment::ApplyPost(const FApexTrackTheme& T)
{
	if (!PostVolume)
	{
		return;
	}
	FPostProcessSettings& S = PostVolume->Settings;

	// Locked exposure. Manual metering with the physical camera ISO 100 / 1 s / f4 equals EV100 4; the bias moves it
	// to the theme's EV100 (bias = 4 - EV). Night EV100 1 keeps the sky near black and neon blazing; sunset EV100
	// 2.5 keeps the bright sky band from blowing out. Nothing pumps when the camera turns.
	S.bOverride_AutoExposureMethod = true;
	S.AutoExposureMethod = EAutoExposureMethod::AEM_Manual;
	S.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	S.AutoExposureApplyPhysicalCameraExposure = 1;     // UE-API-CHECK: uint32 bitfield in FPostProcessSettings
	S.bOverride_CameraISO = true;
	S.CameraISO = CameraISO;
	S.bOverride_CameraShutterSpeed = true;
	S.CameraShutterSpeed = CameraShutter;
	S.bOverride_DepthOfFieldFstop = true;
	S.DepthOfFieldFstop = CameraFStop;
	S.bOverride_DepthOfFieldFocalDistance = true;
	S.DepthOfFieldFocalDistance = 0.f;                 // 0 disables the cinematic DoF the f-stop would imply
	S.bOverride_AutoExposureBias = true;
	S.AutoExposureBias = CameraEV100 - T.ExposureEV100;
	S.bOverride_LocalExposureHighlightContrastScale = true;  // UE-API-CHECK: local exposure fields (5.1+)
	S.LocalExposureHighlightContrastScale = 0.8f;
	S.bOverride_LocalExposureShadowContrastScale = true;
	S.LocalExposureShadowContrastScale = 0.85f;

	// Neon wants bloom; the convolution kernel is too expensive at speed, so standard Gaussian bloom.
	S.bOverride_BloomMethod = true;
	S.BloomMethod = EBloomMethod::BM_SOG;
	S.bOverride_BloomIntensity = true;
	S.BloomIntensity = T.BloomIntensity;
	S.bOverride_BloomThreshold = true;
	S.BloomThreshold = -1.f;                            // physically based (no hard threshold)

	S.bOverride_LensFlareIntensity = true;
	S.LensFlareIntensity = T.LensFlareIntensity;
	S.bOverride_LensFlareThreshold = true;
	S.LensFlareThreshold = 6.f;
	S.bOverride_LensFlareBokehSize = true;
	S.LensFlareBokehSize = 2.5f;
	S.bOverride_LensFlareTint = true;
	S.LensFlareTint = FLinearColor::LerpUsingHSV(T.GlowPrimary, FLinearColor::White, 0.6f);

	S.bOverride_FilmGrainIntensity = true;
	S.FilmGrainIntensity = 0.f;
	S.bOverride_VignetteIntensity = true;
	S.VignetteIntensity = 0.35f;
	S.bOverride_SceneFringeIntensity = true;
	S.SceneFringeIntensity = 0.f;                       // the FX system adds chromatic aberration during nitro

	// Speed reads from motion blur, but too much smears the neon into mush.
	S.bOverride_MotionBlurAmount = true;
	S.MotionBlurAmount = 0.35f;
	S.bOverride_MotionBlurMax = true;
	S.MotionBlurMax = 3.f;

	// Grade.
	S.bOverride_WhiteTemp = true;
	S.WhiteTemp = T.WhiteTemp;
	S.bOverride_ColorSaturation = true;
	S.ColorSaturation = FVector4(T.Saturation, T.Saturation, T.Saturation, 1.f);
	S.bOverride_ColorContrast = true;
	S.ColorContrast = FVector4(1.05f, 1.05f, 1.05f, 1.f);

	// Lumen bounces the neon onto the road and walls.
	S.bOverride_DynamicGlobalIlluminationMethod = true;
	S.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::Lumen;
	S.bOverride_ReflectionMethod = true;
	S.ReflectionMethod = EReflectionMethod::Lumen;
	S.bOverride_LumenSceneLightingQuality = true;
	S.LumenSceneLightingQuality = 1.f;
	S.bOverride_LumenFinalGatherQuality = true;
	S.LumenFinalGatherQuality = 1.f;
	S.bOverride_LumenMaxTraceDistance = true;
	S.LumenMaxTraceDistance = 20000.f;                  // UE-API-CHECK: Lumen PP field names
	S.bOverride_LumenSceneViewDistance = true;
	S.LumenSceneViewDistance = 20000.f;

	// Software Lumen (mesh SDF tracing, no hardware RT). The track's road, walls and neon strips are procedural
	// meshes, which have no distance field, so Lumen's scene only sees them through screen traces plus the hidden
	// static-mesh proxies AApexScenery builds along every road (BuildLumenProxies). Make the most of both:
	//  - screen traces on for GI and reflections (on-screen neon lights the road and shows in the wet asphalt);
	//  - a higher scene detail so the thin neon proxy bars are not culled from the Lumen scene, and a full-res
	//    surface cache so their emissive is captured sharply;
	//  - a diffuse colour boost and faster lighting updates so bounced neon reads at speed;
	//  - a little neon-tinted skylight leaking so the road never drops to black where nothing is in the Lumen scene
	//    (night ambient is only the moon at 4 lux);
	//  - dedicated reflection rays up to roughness 0.5 for the wet road.
	S.bOverride_LumenFinalGatherScreenTraces = true;
	S.LumenFinalGatherScreenTraces = 1;
	S.bOverride_LumenReflectionsScreenTraces = true;
	S.LumenReflectionsScreenTraces = 1;
	S.bOverride_LumenSceneDetail = true;
	S.LumenSceneDetail = 2.f;
	S.bOverride_LumenSurfaceCacheResolution = true;
	S.LumenSurfaceCacheResolution = 1.f;
	S.bOverride_LumenDiffuseColorBoost = true;
	S.LumenDiffuseColorBoost = T.bNight ? 1.5f : 1.15f;
	S.bOverride_LumenSceneLightingUpdateSpeed = true;
	S.LumenSceneLightingUpdateSpeed = 1.5f;
	S.bOverride_LumenFinalGatherLightingUpdateSpeed = true;
	S.LumenFinalGatherLightingUpdateSpeed = 1.5f;
	S.bOverride_LumenSkylightLeaking = true;
	S.LumenSkylightLeaking = T.bNight ? 0.06f : 0.02f;
	S.bOverride_LumenSkylightLeakingTint = true;
	S.LumenSkylightLeakingTint = T.bNight ? FLinearColor::LerpUsingHSV(FLinearColor::White, T.GlowPrimary, 0.35f) : FLinearColor::White;
	S.bOverride_LumenMaxRoughnessToTraceReflections = true;
	S.LumenMaxRoughnessToTraceReflections = 0.5f;
}
