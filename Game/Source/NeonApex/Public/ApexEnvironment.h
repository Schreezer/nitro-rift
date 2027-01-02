// NEON APEX — lighting, sky, fog and post for a track (system 3: track & world).
//
// Spawned by the race game mode after the track is built (or placed in a map). Owns:
//  - a directional light (moon for neon_harbor, low sunset sun for solar_canyon) used as the atmosphere sun,
//  - a SkyAtmosphere, a real-time-capture SkyLight, a volumetric ExponentialHeightFog,
//  - a VolumetricCloud layer when the theme asks for it (canyon),
//  - an unbound APostProcessVolume: exposure locked (manual, EV100 from the theme), bloom, lens flares,
//    no film grain, light vignette, white balance / saturation, Lumen GI + reflections.
// Any of the first four that the map already provides (an ADirectionalLight, ASkyAtmosphere, ASkyLight or
// AExponentialHeightFog actor) is left to the map: ours is switched off so nothing is lit twice.
//
// World pass (night themes, only when the imported assets exist): an unlit sky dome (SM_Env_SkyDome + MI_W_SkyDome)
// turned so its city glow sits behind the landmark, the SkyAtmosphere off while the dome shows, and a cubemap sky
// light (T_Env_Sky_Neon_HDR, when it is imported as a cube). Moon shadows follow apex.World.MoonShadows (default off).
//
// Day themes (solar_canyon), when environment/canyon/sky is imported: the sunset dome SM_Canyon_SkyDome (+ its unlit IsSky
// MI_W_environment_canyon_sky__Canyon_Sky) at every scalability preset, yawed so its painted sun sits on the directional
// light. It replaces the SkyAtmosphere (no second sun disc) and the volumetric clouds (its clouds are baked in), the
// height fog stops short of it, the sky light's lower hemisphere is the dusk-ground colour, and the static sky capture
// takes it once (falling back to real-time capture if that capture comes back empty). apex.World.DaySkyDome 0 restores
// the atmosphere (+ clouds at Epic).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Engine/EngineTypes.h"
#include "ApexTrackLayouts.h"
#include "ApexEnvironment.generated.h"

class USceneComponent;
class UDirectionalLightComponent;
class USkyAtmosphereComponent;
class USkyLightComponent;
class UExponentialHeightFogComponent;
class UVolumetricCloudComponent;
class UStaticMeshComponent;
class UMaterialInterface;
class UStaticMesh;
class APostProcessVolume;

UCLASS()
class NEONAPEX_API AApexEnvironment : public AActor
{
	GENERATED_BODY()

public:
	AApexEnvironment();

	/** Re-light the world for a track theme. Safe to call at any time after spawn (the track calls it after a build). */
	void ApplyTheme(const FApexTrackTheme& Theme);

	/** Lumen or fast lighting (apex.World.FullGI); also after a change of the quality preset. */
	void ApplyLightingPath();

	/** 0..1: how much of the grove mist hangs in the air (day tracks; AApexGroveLight). 0 switches the volumetric fog off. */
	void SetGroveMist(float Amount);

	/** Theme currently applied. */
	const FApexTrackTheme& GetAppliedTheme() const { return Applied; }

	/** First environment in the world, or null. */
	static AApexEnvironment* Find(const UObject* WorldContext);

	/** When true, lights / sky / fog the map already has win over ours. */
	UPROPERTY(EditAnywhere, Category = "Apex|Environment")
	bool bRespectMapLighting = true;

	/** Track whose theme to use if no AApexTrack is built yet. */
	UPROPERTY(EditAnywhere, Category = "Apex|Environment")
	FName FallbackTrackId = FName(TEXT("neon_harbor"));

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	UPROPERTY(VisibleAnywhere, Category = "Apex|Environment") TObjectPtr<USceneComponent> Root;
	UPROPERTY(VisibleAnywhere, Category = "Apex|Environment") TObjectPtr<UDirectionalLightComponent> Sun;
	UPROPERTY(VisibleAnywhere, Category = "Apex|Environment") TObjectPtr<USkyAtmosphereComponent> SkyAtmosphere;
	UPROPERTY(VisibleAnywhere, Category = "Apex|Environment") TObjectPtr<USkyLightComponent> SkyLight;
	UPROPERTY(VisibleAnywhere, Category = "Apex|Environment") TObjectPtr<UExponentialHeightFogComponent> HeightFog;

	/** Cloud layer material. A hard reference set in the constructor, so the cooker packages the engine asset
	 *  (engine content that is only loaded by string path is not cooked, and packaged builds would lose the clouds). */
	UPROPERTY(EditAnywhere, Category = "Apex|Environment") TObjectPtr<UMaterialInterface> CloudMaterial;

	/** Created only when a theme wants clouds. */
	UPROPERTY(Transient) TObjectPtr<UVolumetricCloudComponent> Clouds;

	/** Spawned on first ApplyTheme. */
	UPROPERTY(Transient) TObjectPtr<APostProcessVolume> PostVolume;

	/** Beams of the canyon groves; only on tracks that have one. */
	UPROPERTY(Transient) TObjectPtr<AActor> GroveLight;

	/** World-pass night sky dome; created on demand, hidden for day themes. */
	UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> SkyDome;

private:
	void DisableComponentsTheMapProvides();
	void EnsurePostVolume();
	void ApplyLight(const FApexTrackTheme& T);
	void ApplySky(const FApexTrackTheme& T);
	void ApplyFog(const FApexTrackTheme& T);
	void ApplyClouds(const FApexTrackTheme& T);
	void ApplyPost(const FApexTrackTheme& T);
	/** Sky dome, atmosphere toggle and cubemap sky light (after the base sky light settings). */
	void ApplyWorldSky(const FApexTrackTheme& T);
	/** Day sunset dome mesh + material, or false (night, apex.World.DaySkyDome 0, or the sky group not imported). */
	bool ResolveDayDome(const FApexTrackTheme& T, UStaticMesh*& OutMesh, UMaterialInterface*& OutMaterial) const;
	/** After the static capture: if the classic capture saw nothing (no dome in it), go back to real-time capture. */
	void VerifyStaticSkyCapture();

	FApexTrackTheme Applied;
	bool bHasTheme = false;
	bool bBeganPlay = false;
	bool bMapHasSun = false;
	bool bMapHasAtmosphere = false;
	bool bMapHasSkyLight = false;
	bool bMapHasFog = false;
	bool bSkyLightFromCubemap = false;
	float AuthoredSkyIntensity = 0.f;   // the theme's sky light before the lighting path scales it
	bool bDayDome = false;          // the day sunset dome replaces the atmosphere and clouds (set by ApplyTheme)
	FTimerHandle SkyFreezeTimer;
	FTimerHandle SkyVerifyTimer;
	int32 SkyCaptureTries = 0;

	/** Take the one static sky capture after a delay, then check it (VerifyStaticSkyCapture). */
	void FreezeSkyIn(float Seconds);

	void ScheduleStaticSkyCapture(const FApexTrackTheme& T);
	void SpawnGroveLight(const FApexTrackTheme& T);
};
