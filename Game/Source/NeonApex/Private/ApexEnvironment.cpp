// NEON APEX — lighting, sky, fog and post for a track (system 3: track & world).
#include "ApexEnvironment.h"
#include "ApexTrack.h"
#include "ApexTrackLayouts.h"
#include "ApexTypes.h"
#include "ApexScenery.h"
#include "ApexAssetRegistry.h"
#include "ApexGroveLight.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "UObject/UObjectIterator.h"
#include "ApexVideo.h"
#include "HAL/IConsoleManager.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/SkyLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/Scene.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "EngineUtils.h"
#include "Materials/MaterialInterface.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureCube.h"
#include "HAL/IConsoleManager.h"
#include "UObject/ConstructorHelpers.h"
#include "UObject/SoftObjectPath.h"
#include "Math/SHMath.h"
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

	// World pass (docs/world-pass-plan.md §4 Agent A task 4).
	constexpr float NightLumenDistance = 30000.f;     // Lumen scene view + max trace distance at night (city depth)
	constexpr float DayLumenDistance = 20000.f;       // canyon
	constexpr float NightVolumetricFogDistance = 12000.f;
	// Mist in the canyon's groves (SetGroveMist): thick enough that a beam 30 m long shows, thin enough to read the road 150 m on.
	constexpr float GroveExtinction = 5.f;
	constexpr float GroveFogDistance = 16000.f;
	constexpr float GroveSunScatter = 2.8f;
	/** How bounced light is made. Lumen's bounce and reflections were a third of the frame (harbor shops 13.7 ms of GPU
	 *  with, 9.9 without, same spot, 2992x1870), and side by side the picture hardly changes: the neon, the lamps and the
	 *  emissive walls light the scene directly. The fast path is a stronger sky fill plus temporally filtered
	 *  screen-space reflections for the wet road. (Unfiltered ones sprinkle coloured dots over it: keep r.SSR.Temporal.) */
	TAutoConsoleVariable<int32> CVarFullGI(TEXT("apex.World.FullGI"), -1,
		TEXT("1: Lumen bounce and reflections. 0: fast lighting. -1: by quality preset (Lumen on Epic only)."));
	TAutoConsoleVariable<float> CVarSkyScale(TEXT("apex.World.SkyScale"), 1.f, TEXT("Multiplies the sky light (lighting trials, 1 = as authored)."));
	constexpr float FastSkyFill = 1.6f;

	bool WantsLumen()
	{
#if PLATFORM_IOS
		return false;
#else
		const int32 Mode = CVarFullGI.GetValueOnGameThread();
		return Mode < 0 ? ApexVideo::GetQuality() >= 3 : Mode > 0;
#endif
	}
	void OnLightingPathChanged(IConsoleVariable*)
	{
		for (TObjectIterator<AApexEnvironment> It; It; ++It)
		{
			if (It->GetWorld() && It->GetWorld()->IsGameWorld())
			{
				It->ApplyLightingPath();
			}
		}
	}
	struct FLightingHooks
	{
		FLightingHooks()
		{
			CVarFullGI->SetOnChangedCallback(FConsoleVariableDelegate::CreateStatic(&OnLightingPathChanged));
			CVarSkyScale->SetOnChangedCallback(FConsoleVariableDelegate::CreateStatic(&OnLightingPathChanged));
		}
	} GLightingHooks;

	constexpr float CubemapSkyLightIntensity = 3.5f;
	constexpr int32 NumWarmSkyCaptures = 1;           // day dome: one more capture under the loading cover, once the sky has streamed in (each is a 90 ms frame)

	TAutoConsoleVariable<int32> CVarMoonShadows(
		TEXT("apex.World.MoonShadows"), 0,
		TEXT("Night themes: 1 = the moon casts (virtual) shadows, 0 = off (default; the neon does the lighting and VSM time goes to the city)."),
		ECVF_Default);

	TAutoConsoleVariable<int32> CVarNightVolumetricFog(
		TEXT("apex.World.NightVolumetricFog"), 1,
		TEXT("Night themes: 1 = volumetric fog on (default), 0 = off."),
		ECVF_Default);

	// Day sunset dome (assets-src/environment/canyon/sky, sky.json). The painted sun sits at azimuth -38 deg (from +X
	// toward +Y), elevation 5 deg in the dome's own frame; the dome is yawed so that sun lands on the directional light.
	const FName DayDomeMeshName(TEXT("SM_Canyon_SkyDome"));
	const FName DayDomeSlot(TEXT("M_Canyon_Sky"));
	const FName DayDomeGroup(TEXT("environment_canyon_sky"));
	constexpr float DayDomeSunAzimuthDeg = -38.f;
	// The mesh is a 10 km hemisphere; x5 puts it beyond the 40 km ground ring, so the ring meets its painted horizon
	// and the camera's offset from the dome centre (<= 2 km on the canyon) moves the sun by under 2.5 deg.
	constexpr float DayDomeScale = 5.f;
	// Height fog stops before the dome (an IsSky material still receives height fog, which would bury the baked
	// clouds in haze); everything up to the 40 km ground ring is fogged as before.
	constexpr float DayDomeFogCutoff = 4500000.f;
	// Day fog colours in the themes are luminances matched to the dome's horizon (~x20 the old SkyAtmosphere-era values).
	// Without the dome (apex.World.DaySkyDome 0, or the sky group not imported) they are scaled back to that range,
	// or the fog would be a glowing orange wall in front of the much darker atmosphere sky.
	constexpr float DayAtmosphereFogScale = 0.05f;

	TAutoConsoleVariable<int32> CVarDaySkyDome(
		TEXT("apex.World.DaySkyDome"), 1,
		TEXT("Day themes: 1 = the imported sunset sky dome replaces the SkyAtmosphere and volumetric clouds (default, every preset), ")
		TEXT("0 = SkyAtmosphere (+ volumetric clouds where r.VolumetricCloud allows). Applied on the next theme."),
		ECVF_Default);

	TAutoConsoleVariable<int32> CVarStaticSkyCapture(
		TEXT("apex.World.StaticSkyCapture"), 1,
		TEXT("Day themes: 1 = capture the sky light once after the world spawns (default), 0 = real-time capture every frame."),
		ECVF_Default);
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
	Sun->bCastVolumetricShadow = true;              // the beams of the canyon groves are its shadows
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
	if (IsValid(GroveLight))
	{
		GroveLight->Destroy();
	}
	GroveLight = nullptr;
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(SkyFreezeTimer);
		World->GetTimerManager().ClearTimer(SkyVerifyTimer);
	}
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
	{
		UStaticMesh* DomeMesh = nullptr;
		UMaterialInterface* DomeMat = nullptr;
		bDayDome = ResolveDayDome(Theme, DomeMesh, DomeMat);
	}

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
		SkyLight->SetLightColor(Theme.SkyLightTint);
		// The day dome ends at the horizon: below it the sky light uses the theme's dusk-ground colour (sky.json
		// lower_hemisphere) instead of whatever the capture found there (black under a dome).
		if (SkyLight->bLowerHemisphereIsBlack != bDayDome)
		{
			SkyLight->bLowerHemisphereIsBlack = bDayDome;   // UE-API-CHECK: public UPROPERTY, no setter
			SkyLight->MarkRenderStateDirty();
		}
		SkyLight->SetLowerHemisphereColor(Theme.SkyLowerHemisphere);
		SkyLight->SetVolumetricScatteringIntensity(Theme.bNight ? 0.5f : 1.f);
		if (SkyLight->IsRegistered())
		{
			SkyLight->RecaptureSky();               // real-time capture updates anyway; this forces the first frame
		}
	}
	ApplyWorldSky(Theme);
	AuthoredSkyIntensity = SkyLight ? SkyLight->Intensity : 0.f;
	ApplyLightingPath();
	ScheduleStaticSkyCapture(Theme);
	SpawnGroveLight(Theme);
}

void AApexEnvironment::SpawnGroveLight(const FApexTrackTheme& T)
{
	if (IsValid(GroveLight))
	{
		GroveLight->Destroy();
	}
	GroveLight = nullptr;
	const AApexTrack* Track = AApexTrack::Get(this);
	const AApexScenery* Scenery = Track && Track->IsBuilt() ? Track->GetScenery() : nullptr;
	UWorld* World = GetWorld();
	if (!World || !bBeganPlay || T.bNight || bMapHasFog || !Sun || !Scenery || Scenery->GetAnchors().GroveSpots.Num() == 0)
	{
		return;
	}
	FActorSpawnParameters P;
	P.Owner = this;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	if (AApexGroveLight* Light = World->SpawnActor<AApexGroveLight>(AApexGroveLight::StaticClass(), FTransform::Identity, P))
	{
		GroveLight = Light;
		Light->Init(this, Scenery->GetAnchors().GroveSpots, Scenery->GetAnchors().GroveGaps, Sun->GetForwardVector(), T.SunColor);
	}
}

void AApexEnvironment::SetGroveMist(float Amount)
{
	if (!HeightFog || Applied.bNight || Applied.VolumetricFogExtinction > 0.f)
	{
		return;
	}
	const bool bOn = Amount > 0.005f;
	if (bOn)
	{
		HeightFog->SetVolumetricFogExtinctionScale(FMath::Lerp(0.05f, GroveExtinction, Amount * Amount));
		HeightFog->SetVolumetricFogDistance(GroveFogDistance);
		HeightFog->SetVolumetricFogScatteringDistribution(0.55f);
		HeightFog->SetVolumetricFogAlbedo(FColor(236, 240, 248));
		if (SkyLight)
		{
			SkyLight->SetVolumetricScatteringIntensity(0.12f);   // the shade between two beams stays shade
		}
		if (Sun)
		{
			Sun->SetVolumetricScatteringIntensity(GroveSunScatter);
		}
	}
	HeightFog->SetVolumetricFog(bOn);
}

void AApexEnvironment::ApplyLightingPath()
{
	if (!bHasTheme)
	{
		return;
	}
	const bool bLumen = WantsLumen();
	if (PostVolume)
	{
		FPostProcessSettings& S = PostVolume->Settings;
		S.bOverride_DynamicGlobalIlluminationMethod = true;
		S.DynamicGlobalIlluminationMethod = bLumen ? EDynamicGlobalIlluminationMethod::Lumen : EDynamicGlobalIlluminationMethod::None;
		S.bOverride_ReflectionMethod = true;
		// By day nothing stands in water and the paint reads the sky from the captured dome: side by side the ray march changed no pixel
		// worth its 0.3 ms. The low sun on the asphalt is the sun's own highlight and stays.
		S.ReflectionMethod = PLATFORM_IOS ? EReflectionMethod::None : (bLumen ? EReflectionMethod::Lumen : (Applied.bNight ? EReflectionMethod::ScreenSpace : EReflectionMethod::None));
		S.bOverride_ScreenSpaceReflectionIntensity = true;
		S.ScreenSpaceReflectionIntensity = 100.f;
		S.bOverride_ScreenSpaceReflectionQuality = true;
		// Medium = one mirror ray of 16 steps. High spends 4 glossy rays of 8 steps, which only add grain on surfaces this
		// smooth, and costs 0.7 ms more GPU at 2992x1870 (interleaved A/B, harbor).
		S.ScreenSpaceReflectionQuality = 50.f;
		S.bOverride_ScreenSpaceReflectionMaxRoughness = true;
		// Puddles, water, glass and paint only. At 1 the dry canyon asphalt mirrored the car as a brown smudge behind it that
		// read as a second shadow, and the wet film's rays came back as grain. The film's streaks are analytic now
		// (ROAD_STREET_HLSL), so the rough half of the screen skips the ray march.
		S.ScreenSpaceReflectionMaxRoughness = Applied.bNight ? 0.32f : 0.22f;
	}
	if (SkyLight && !bMapHasSkyLight)
	{
		SkyLight->SetIntensity(AuthoredSkyIntensity * FMath::Max(0.f, CVarSkyScale.GetValueOnGameThread()) * (bLumen ? 1.f : FastSkyFill));
	}
	if (AApexTrack* Track = AApexTrack::Get(this))
	{
		Track->SetStreetReflectionGain(bLumen ? 0.4f : 1.f);
	}
	UE_LOG(LogApex, Log, TEXT("ApexEnvironment: %s lighting"), bLumen ? TEXT("full (Lumen)") : TEXT("fast"));
}

void AApexEnvironment::ScheduleStaticSkyCapture(const FApexTrackTheme& T)
{
	UWorld* World = GetWorld();
	if (!World || !SkyLight || bMapHasSkyLight)
	{
		return;
	}
	World->GetTimerManager().ClearTimer(SkyFreezeTimer);
	World->GetTimerManager().ClearTimer(SkyVerifyTimer);
	SkyCaptureTries = 0;
	// Day tracks have a fixed sun, so a real-time capture every frame (~3 ms of sky + cloud rendering on the M1 Max)
	// buys nothing. Keep it on while the world finishes spawning, then capture once and stop. Night tracks keep
	// real-time capture (or the cubemap): their dome mesh sits inside the classic capture's sky distance.
	if (T.bNight || bSkyLightFromCubemap || CVarStaticSkyCapture.GetValueOnGameThread() == 0)
	{
		return;
	}
	// The dome is an ordinary mesh, which the real-time capture does not draw: until the static capture the canyon had no
	// sky at all, and the whole pre-race shot was a black grid under orange lamps. Capture at once, and again when the
	// 4k sky has streamed in.
	FreezeSkyIn(bDayDome ? 0.05f : 2.5f);
}

void AApexEnvironment::FreezeSkyIn(float Seconds)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	World->GetTimerManager().SetTimer(SkyFreezeTimer, FTimerDelegate::CreateWeakLambda(this, [this]()
	{
		if (SkyLight && !bSkyLightFromCubemap)
		{
			SkyLight->SetRealTimeCapture(false);
			SkyLight->RecaptureSky();
			UE_LOG(LogApex, Log, TEXT("ApexEnvironment: day sky light captured once (real-time capture off%s)."),
				bDayDome ? TEXT(", sunset dome") : TEXT(""));
			if (UWorld* W = GetWorld())
			{
				if (bDayDome && SkyCaptureTries < NumWarmSkyCaptures)
				{
					++SkyCaptureTries;
					FreezeSkyIn(0.15f * (float)SkyCaptureTries);
				}
				else
				{
					W->GetTimerManager().SetTimer(SkyVerifyTimer, FTimerDelegate::CreateWeakLambda(this, [this]() { VerifyStaticSkyCapture(); }),
						1.5f, false);
				}
			}
		}
	}), Seconds, false);
}

void AApexEnvironment::VerifyStaticSkyCapture()
{
	if (!SkyLight || bSkyLightFromCubemap || SkyLight->bRealTimeCapture)
	{
		return;
	}
	// The classic capture writes its diffuse SH back to the component. A sky that came back black (the capture did
	// not draw the IsSky dome) would leave the canyon lit by the sun alone: capture in real time instead (no clouds
	// with the dome, so it is far cheaper than the atmosphere + cloud capture this freeze was written for).
	const FSHVectorRGB3 SH = SkyLight->GetIrradianceEnvironmentMap();
	const FLinearColor Ambient(SH.R.V[0], SH.G.V[0], SH.B.V[0]);
	const float Level = FMath::Max3(Ambient.R, Ambient.G, Ambient.B);   // not GetMax(): it includes alpha (1)
	// A solid-colour lower hemisphere is baked into the capture before the SH projection, so it alone gives an SH0 of
	// about 2*pi*Y00 (1.77) x its colour even when the sky drew nothing: compare against 1.5x that floor.
	const FLinearColor& Lower = SkyLight->LowerHemisphereColor;
	const float Floor = SkyLight->bLowerHemisphereIsBlack ? 1.5f * 1.77f * FMath::Max3(Lower.R, Lower.G, Lower.B) : 0.f;
	UE_LOG(LogApex, Log, TEXT("ApexEnvironment: static sky capture ambient SH0 = (%.4f, %.4f, %.4f), empty below %.4f%s."),
		Ambient.R, Ambient.G, Ambient.B, Floor + 1e-4f, bDayDome ? TEXT(" [sunset dome]") : TEXT(""));
	if (Level < Floor + 1e-4f)
	{
		SkyLight->SetRealTimeCapture(true);
		SkyLight->RecaptureSky();
		// The dome's shaders or its 4k sky texture may simply not be ready yet (first run after a material change, slow
		// disk): try again a few times before paying for the real-time capture the whole race.
		if (++SkyCaptureTries <= NumWarmSkyCaptures + 4)
		{
			UE_LOG(LogApex, Log, TEXT("ApexEnvironment: the static sky capture is empty; try %d in 6 s."), SkyCaptureTries + 1);
			FreezeSkyIn(6.f);
		}
		else
		{
			UE_LOG(LogApex, Warning, TEXT("ApexEnvironment: the static sky capture is empty; the sky light goes back to real-time capture."));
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
	// World pass: the canyon sun keeps its VSM shadows; the moon's are off unless apex.World.MoonShadows asks.
	Sun->SetCastShadows(!T.bNight || CVarMoonShadows.GetValueOnGameThread() != 0);
	// A moon mirrored in wet asphalt laid a field of white sparks over the left half of the boulevard.
	Sun->SetSpecularScale(T.bNight ? 0.12f : 1.f);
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
	const float FogScale = (T.bNight || bDayDome) ? 1.f : DayAtmosphereFogScale;
	HeightFog->SetFogInscatteringColor(T.FogColor * FogScale);
	HeightFog->SetDirectionalInscatteringColor(T.FogDirectionalColor * FogScale);
	// sky.json: exponent 6 keeps the sun-side glow tight around the dome's sun.
	HeightFog->SetDirectionalInscatteringExponent((T.bNight || bDayDome) ? 6.f : 4.f);
	HeightFog->SetFogCutoffDistance(bDayDome ? DayDomeFogCutoff : 0.f);   // UE-API-CHECK: setter in 5.x
	HeightFog->SetDirectionalInscatteringStartDistance(T.FogStartDistance * 2.f);

	// Volumetric fog: neon and the gantry point lights scatter into visible halos; the low sun makes shafts.
	// apex.World.NightVolumetricFog 0 turns the froxel fog off at night (an A/B switch for the beauty-shot artifact hunt).
	// A theme with extinction 0 has no froxel fog at all (Solar Canyon: clear golden-hour air, and its GPU pass is saved).
	HeightFog->SetVolumetricFog(T.VolumetricFogExtinction > 0.f && (!T.bNight || CVarNightVolumetricFog.GetValueOnGameThread() != 0));
	HeightFog->SetVolumetricFogScatteringDistribution(T.bNight ? 0.4f : 0.7f);
	HeightFog->SetVolumetricFogAlbedo(T.VolumetricFogAlbedo);
	HeightFog->SetVolumetricFogExtinctionScale(T.VolumetricFogExtinction);
	HeightFog->SetVolumetricFogDistance(T.bNight ? NightVolumetricFogDistance : 14000.f);
	HeightFog->SetVolumetricFogStartDistance(0.f);    // UE-API-CHECK: setter added in 5.x
}

void AApexEnvironment::ApplyClouds(const FApexTrackTheme& T)
{
	// The day dome has its clouds baked in (three decks): volumetric clouds over it would double them and cost 3-5 ms.
	if (!T.bVolumetricClouds || bDayDome)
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
	Clouds->SetViewSampleCountScale(0.5f);            // cheaper; the layer is far away and thin (was 4 ms at 0.75)
	Clouds->SetReflectionViewSampleCountScale(0.25f); // sky light / reflection captures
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
	// A glow on the lights themselves. Thresholdless bloom at the theme's full strength laid a grey-violet veil over the
	// whole frame: every lit wall bled into the shadows and the picture lost its contrast.
	S.BloomIntensity = T.BloomIntensity * 0.5f;
	S.bOverride_BloomThreshold = true;
	S.BloomThreshold = 1.f;

	S.bOverride_LensFlareIntensity = true;
	S.LensFlareIntensity = 0.f;                         // ghost discs over the road ahead, and 0.4 ms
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

	// No velocity motion blur by default (ApexSpeedLook.h); the player camera overrides this when the setting is on.
	S.bOverride_MotionBlurAmount = true;
	S.MotionBlurAmount = 0.f;
	S.bOverride_MotionBlurMax = true;
	S.MotionBlurMax = 1.5f;

	// Grade.
	S.bOverride_WhiteTemp = true;
	S.WhiteTemp = T.WhiteTemp;
	S.bOverride_ColorSaturation = true;
	S.ColorSaturation = FVector4(T.Saturation, T.Saturation, T.Saturation, 1.f);
	S.bOverride_ColorContrast = true;
	S.ColorContrast = T.bNight ? FVector4(1.12f, 1.12f, 1.12f, 1.f) : FVector4(1.1f, 1.1f, 1.1f, 1.f);

	// Day golden hour, per range: shadows lean purple-blue (the dome's sky fill) and get a small lift so the dark road
	// stays readable; highlights lean warm and keep their saturation (sun-side haze, specular on the asphalt).
	// Night leaves every range at the engine default (harbor's look is graded by its theme values above).
	const bool bDayGrade = !T.bNight;
	S.bOverride_ColorSaturationShadows = bDayGrade;
	S.ColorSaturationShadows = FVector4(1.f, 1.f, 1.f, 1.1f);
	S.bOverride_ColorGainShadows = bDayGrade;
	S.ColorGainShadows = FVector4(0.97f, 0.99f, 1.04f, 1.f);
	S.bOverride_ColorOffsetShadows = bDayGrade;
	S.ColorOffsetShadows = FVector4(0.002f, 0.0025f, 0.004f, 0.f);
	S.bOverride_ColorGainHighlights = bDayGrade;
	S.ColorGainHighlights = FVector4(1.04f, 1.f, 0.94f, 1.f);
	S.bOverride_ColorSaturationHighlights = bDayGrade;
	S.ColorSaturationHighlights = FVector4(1.f, 1.f, 1.f, 1.05f);

	// Lumen bounces the neon onto the road and walls.
	S.bOverride_DynamicGlobalIlluminationMethod = true;
	S.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::Lumen;
	S.bOverride_ReflectionMethod = true;
	S.ReflectionMethod = EReflectionMethod::Lumen;
	S.bOverride_LumenSceneLightingQuality = true;
	S.LumenSceneLightingQuality = 1.f;
	S.bOverride_LumenFinalGatherQuality = true;
	S.LumenFinalGatherQuality = 1.f;
	// The night city reads deeper (towers 1-2 km out bounce and reflect); the canyon keeps the cheaper range.
	S.bOverride_LumenMaxTraceDistance = true;
	S.LumenMaxTraceDistance = T.bNight ? NightLumenDistance : DayLumenDistance;   // UE-API-CHECK: Lumen PP field names
	S.bOverride_LumenSceneViewDistance = true;
	S.LumenSceneViewDistance = T.bNight ? NightLumenDistance : DayLumenDistance;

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

void AApexEnvironment::ApplyWorldSky(const FApexTrackTheme& T)
{
	UApexAssetRegistry* Registry = UApexAssetRegistry::Get(this);
	const AApexTrack* Track = AApexTrack::Get(this);

	// Where the dome and the city glow go: the track centre, turned toward the landmark when the city built one.
	FVector Center(0.f, 0.f, 0.f);
	float DomeYaw = 0.f;
	if (Track && Track->IsBuilt() && Track->GetNumRoads() > 0)
	{
		const FVector2D C2 = Track->GetRoad(0).Bounds.GetCenter();
		Center = FVector(C2.X, C2.Y, Track->GetLayout() ? Track->GetLayout()->GroundZ : 0.f);
		const AApexScenery* Scenery = Track->GetScenery();
		if (Scenery && !Scenery->GetAnchors().LandmarkLocation.IsNearlyZero())
		{
			const FVector ToLandmark = Scenery->GetAnchors().LandmarkLocation - Center;
			if (!FVector2D(ToLandmark.X, ToLandmark.Y).IsNearlyZero())
			{
				// The dome's city glow is painted at its local -X: yaw = landmark yaw - 180.
				DomeYaw = FMath::RadiansToDegrees(FMath::Atan2((float)ToLandmark.Y, (float)ToLandmark.X)) - 180.f;
			}
		}
	}

	// 1. Sky dome: the night city dome, or the day sunset dome (only with both the mesh and its unlit IsSky material).
	UStaticMesh* DomeMesh = (T.bNight && Registry) ? Registry->GetPiece(EApexPiece::SkyDome) : nullptr;
	UMaterialInterface* DomeMat = DomeMesh ? Registry->GetSlotMaterial(FName(TEXT("SkyDome")), NAME_None) : nullptr;
	float DomeScale = 1.f;
	if (!T.bNight && bDayDome && ResolveDayDome(T, DomeMesh, DomeMat))
	{
		// The painted sun (dome azimuth -38 deg) goes where the light comes from: the light travels toward the theme
		// azimuth, so the sun sits at azimuth + 180. Elevation: the theme matches the painted 5 deg.
		DomeYaw = FMath::Fmod(T.SunAzimuthDeg + 180.f - DayDomeSunAzimuthDeg + 720.f, 360.f);
		DomeScale = DayDomeScale;
	}
	const bool bDome = DomeMesh && DomeMat;
	if (bDome)
	{
		if (!SkyDome)
		{
			SkyDome = NewObject<UStaticMeshComponent>(this, TEXT("WorldSkyDome"));
			if (SkyDome)
			{
				SkyDome->SetupAttachment(Root);
				SkyDome->SetMobility(EComponentMobility::Movable);
				SkyDome->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				SkyDome->SetGenerateOverlapEvents(false);
				SkyDome->SetCanEverAffectNavigation(false);
				SkyDome->SetCastShadow(false);
				SkyDome->bAffectDistanceFieldLighting = false;
				SkyDome->bAffectDynamicIndirectLighting = false;
				SkyDome->bReceivesDecals = false;
				SkyDome->bNeverDistanceCull = true;
				SkyDome->RegisterComponent();
				AddInstanceComponent(SkyDome);
			}
		}
		if (SkyDome)
		{
			SkyDome->SetStaticMesh(DomeMesh);
			SkyDome->SetMaterial(0, DomeMat);
			SkyDome->SetWorldLocationAndRotation(Center, FRotator(0.f, DomeYaw, 0.f));
			SkyDome->SetWorldScale3D(FVector(DomeScale));
			SkyDome->SetVisibility(true);
		}
	}
	else if (SkyDome)
	{
		SkyDome->SetVisibility(false);
	}
	const bool bDomeShown = bDome && SkyDome;

	// 2. The SkyAtmosphere is off while a dome replaces it: its own sun disc would be a second sun (night: its moon-lit
	//    sky would sit behind the city glow).
	if (SkyAtmosphere && !bMapHasAtmosphere)
	{
		if (bDomeShown)
		{
			SkyAtmosphere->SetVisibility(false);
			SkyAtmosphere->Deactivate();
		}
		else if (!SkyAtmosphere->IsVisible())
		{
			SkyAtmosphere->SetVisibility(true);
			SkyAtmosphere->Activate();
		}
	}

	// 3. Sky light from the neon HDR cubemap at night. The importer brings the HDR in as an equirect 2D texture
	//    unless it is converted to a cube, so this is guarded: otherwise the real-time capture (which sees the dome)
	//    stays on.
	if (SkyLight && !bMapHasSkyLight)
	{
		UTextureCube* Cube = (T.bNight && Registry) ? Cast<UTextureCube>(Registry->GetTexture(FName(TEXT("T_Env_Sky_Neon_HDR")))) : nullptr;
		if (Cube)
		{
			SkyLight->SourceType = ESkyLightSourceType::SLS_SpecifiedCubemap;
			SkyLight->SetRealTimeCapture(false);
			SkyLight->SetCubemap(Cube);
			SkyLight->SetSourceCubemapAngle(FMath::Fmod(DomeYaw + 360.f, 360.f));
			SkyLight->SetIntensity(CubemapSkyLightIntensity);
			bSkyLightFromCubemap = true;
		}
		else if (bSkyLightFromCubemap)
		{
			SkyLight->SourceType = ESkyLightSourceType::SLS_CapturedScene;
			SkyLight->SetRealTimeCapture(true);
			SkyLight->SetIntensity(T.SkyLightIntensity);
			bSkyLightFromCubemap = false;
		}
		if (SkyLight->IsRegistered() && (bDomeShown || Cube))
		{
			SkyLight->RecaptureSky();
		}
	}

	static bool bLoggedDay = false;
	if (!bLoggedDay && !T.bNight)
	{
		bLoggedDay = true;
		UE_LOG(LogApex, Log, TEXT("ApexEnvironment: day sky %s (yaw %.1f, scale %.0f, sun az %.1f el %.1f), volumetric clouds %s."),
			bDomeShown ? TEXT("sunset dome") : (bDayDome ? TEXT("dome failed, SkyAtmosphere") : TEXT("SkyAtmosphere (dome off or not imported)")),
			DomeYaw, DomeScale, T.SunAzimuthDeg, T.SunElevationDeg, Clouds ? TEXT("on") : TEXT("off"));
	}
	static bool bLogged = false;
	if (!bLogged && T.bNight)
	{
		bLogged = true;
		UE_LOG(LogApex, Log, TEXT("ApexEnvironment: world sky dome %s, cubemap sky light %s, moon shadows %d."),
			bDomeShown ? TEXT("on") : TEXT("off (mesh or MI_W_SkyDome missing)"), bSkyLightFromCubemap ? TEXT("on") : TEXT("off"),
			CVarMoonShadows.GetValueOnGameThread());
	}
}

bool AApexEnvironment::ResolveDayDome(const FApexTrackTheme& T, UStaticMesh*& OutMesh, UMaterialInterface*& OutMaterial) const
{
	OutMesh = nullptr;
	OutMaterial = nullptr;
	if (T.bNight || CVarDaySkyDome.GetValueOnGameThread() == 0 || bMapHasAtmosphere)
	{
		return false;
	}
	UApexAssetRegistry* Registry = UApexAssetRegistry::Get(this);
	if (!Registry || !Registry->HasGroup(DayDomeGroup))
	{
		return false;
	}
	OutMesh = Registry->GetMesh(DayDomeMeshName);
	OutMaterial = OutMesh ? Registry->GetSlotMaterial(DayDomeSlot, DayDomeGroup) : nullptr;
	if (!OutMesh || !OutMaterial)
	{
		OutMesh = nullptr;
		OutMaterial = nullptr;
		return false;
	}
	return true;
}
