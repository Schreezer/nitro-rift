// NITRO RIFT — video modes: how many pixels the 3D view gets, independent of the window.
//
// The window always covers its real pixels (high-DPI game windows, DefaultEngine.ini), so the HUD and menus are drawn at
// native size. The 3D view is described by two line counts, not by percentages of whatever the window happens to be:
//   OutputLines    what TSR reconstructs (then resampled once to the window; r.SecondaryScreenPercentage.GameViewport)
//   RenderLines    what is shaded (r.ScreenPercentage relative to the output)
// Stored in GameUserSettings.ini [ApexVideo]. Version is bumped when the defaults change for the better; older files
// get the new picture defaults once (volume, saves and the player's window mode are not touched).
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "ApexVideo.generated.h"

enum class EApexVideoMode : uint8
{
	Performance,
	Balanced,
	Sharp,
	Ultra,
	Num,
};

namespace ApexVideo
{
	struct FModeSpec
	{
		int32 OutputLines;   // 0 = the window's own height
		int32 RenderLines;
		int32 FloorLines;    // dynamic resolution never goes under this
	};
	NEONAPEX_API const FModeSpec& Spec(EApexVideoMode Mode);

	/** Player motion blur setting, 0 (off, default) .. 1. */
	NEONAPEX_API float MotionBlur();
	NEONAPEX_API void SetMotionBlur(float Amount);

	NEONAPEX_API EApexVideoMode GetMode();
	NEONAPEX_API void SetMode(EApexVideoMode Mode);

	/** Quality preset (Low / Medium / High / Epic) without touching the 3D resolution. */
	NEONAPEX_API int32 GetQuality();
	NEONAPEX_API void SetQuality(int32 Level);

	/** Borderless full screen at the display's real pixels, or a window that fits the desktop. */
	NEONAPEX_API void SetFullscreen(bool bOn);

	/** Real pixels of the game viewport (0,0 before there is one). */
	NEONAPEX_API FIntPoint ViewportSize();
	/** What the 3D view is shaded at and reconstructed to right now. */
	NEONAPEX_API void CurrentSizes(FIntPoint& OutRender, FIntPoint& OutOutput);
}

/** Loads, migrates and applies the video mode; follows window size changes; steps the 3D resolution when the GPU is late. */
UCLASS()
class NEONAPEX_API UApexVideoSubsystem : public UGameInstanceSubsystem, public FTickableGameObject
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual bool IsTickable() const override { return bReady; }
	virtual bool IsTickableWhenPaused() const override { return true; }
	virtual ETickableTickType GetTickableTickType() const override;
	virtual TStatId GetStatId() const override;

	/** Pushes the mode's percentages for the current window. */
	void Apply();

private:
	void Migrate();
	void MatchDisplay();
	void SetPercentages(const FIntPoint& Size);
	void TickDynamicResolution(float RealDt);

	bool bReady = false;
	FIntPoint LastSize = FIntPoint(0, 0);
	float GpuMs = 0.f;       // smoothed
	float SmoothFrameMs = 0.f;
	float SinceStepUp = 1000.f;
	float RetryDelay = 5.f;  // seconds at 60 fps before trying the next step up
	float OverTime = 0.f;
	float UnderTime = 0.f;
	float LinesScale = 1.f;  // dynamic part, 1 = the mode's RenderLines
};
