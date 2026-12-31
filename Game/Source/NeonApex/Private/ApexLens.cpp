// NITRO RIFT — see ApexLens.h.
#include "ApexLens.h"

#include "Camera/CameraComponent.h"
#include "Engine/Scene.h"
#include "HAL/IConsoleManager.h"

#include "ApexVideo.h"

namespace
{
	TAutoConsoleVariable<int32> CVarDepthOfField(TEXT("apex.Lens.DepthOfField"), -1,
		TEXT("Depth of field in the flyby, the garage and stills (never while driving). -1: by quality (off on Low and iOS), 0: off, 1: on."));

	constexpr float FullFrameMm = 36.f;
	/** The aperture the races' exposure is metered at (ApexEnvLocal::CameraFStop). */
	constexpr float MeteredFStop = 4.f;
}

bool ApexLens::IsEnabled()
{
	const int32 Mode = CVarDepthOfField.GetValueOnGameThread();
	if (Mode >= 0)
	{
		return Mode > 0;
	}
	return !PLATFORM_IOS && ApexVideo::GetQuality() >= 1;
}

void ApexLens::Focus(UCameraComponent* Camera, float FocusCm, float FStop, float Amount)
{
	if (!Camera)
	{
		return;
	}
	if (!IsEnabled() || Amount <= 0.01f || FocusCm < 10.f)
	{
		Clear(Camera);
		return;
	}
	FPostProcessSettings& PP = Camera->PostProcessSettings;
	Camera->PostProcessBlendWeight = 1.f;
	PP.bOverride_DepthOfFieldFocalDistance = true;
	PP.DepthOfFieldFocalDistance = FocusCm;
	PP.bOverride_DepthOfFieldFstop = true;
	PP.DepthOfFieldFstop = MeteredFStop;
	// Circle of confusion as a share of the picture ~ sensor width / f-stop at a fixed field of view.
	PP.bOverride_DepthOfFieldSensorWidth = true;
	PP.DepthOfFieldSensorWidth = FullFrameMm * MeteredFStop / FMath::Max(FStop, 0.3f) * FMath::Clamp(Amount, 0.f, 1.f);
	// Seven blades: out-of-focus lamps are round with the faintest corners.
	PP.bOverride_DepthOfFieldBladeCount = true;
	PP.DepthOfFieldBladeCount = 7;
	PP.bOverride_DepthOfFieldMinFstop = true;
	PP.DepthOfFieldMinFstop = 1.2f;
}

void ApexLens::Clear(UCameraComponent* Camera)
{
	if (!Camera)
	{
		return;
	}
	FPostProcessSettings& PP = Camera->PostProcessSettings;
	PP.bOverride_DepthOfFieldFocalDistance = false;
	PP.bOverride_DepthOfFieldFstop = false;
	PP.bOverride_DepthOfFieldSensorWidth = false;
	PP.bOverride_DepthOfFieldBladeCount = false;
	PP.bOverride_DepthOfFieldMinFstop = false;
}
