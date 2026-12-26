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
		int32 MostLines;     // ... and never over this, when the GPU has time to spare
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

	/** Frame rate: a steady 60 (default), or as fast as it goes. Vsync stays on either way: no tearing. Saved. */
	NEONAPEX_API bool IsFrameRateCapped();
	NEONAPEX_API void SetFrameRateCapped(bool bCapped);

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
	void SetPercentages(const FIntPoint& Size);
	void TickDynamicResolution(float RealDt);
	void TickLog(float RealDt, float RawGpuMs);
	void TickToggle();
	float FullRenderLines(const FIntPoint& Size, float& OutFloor) const;
	float MostRenderLines(const FIntPoint& Size) const;
	/** The sizes dynamic resolution may use, smallest first. */
	void Levels(const FIntPoint& Size, TArray<float, TInlineAllocator<8>>& Out) const;

	bool bReady = false;
	bool bEnterFullscreen = false; // the player plays full screen; asked for once the game is drawing
	int32 FramesDrawn = 0;
	FIntPoint LastSize = FIntPoint(0, 0);

	// Dynamic resolution (see TickDynamicResolution). Lines are what is shaded now; Scale = Lines / the mode's RenderLines.
	float LinesScale = 1.f;
	float FastMs = 0.f;            // about 4 frames
	float SlowMs = 0.f;            // about half a second
	uint32 LateBits = 0;           // the last 32 frames, 1 = missed its slot
	int32 OverFrames = 0;          // frames in a row over budget
	float SinceStep = 1000.f;
	float SinceUp = 1000.f;
	float SinceHitch = 0.f;
	int32 SlowFrames = 0;        // in a row, too slow to be a hitch (weak graphics cards; not on the Mac)
	float RoomTime = 0.f;          // how long the next size up would have fitted
	float SteadyTime = 0.f;        // how long every frame made its slot
	float RetryDelay = 4.f;        // seconds before a size that did not hold is tried again
	int32 NumDown = 0, NumUp = 0;
	// Headroom above the mode's own size.
	float UpscaleMs = 0.f, BestUpscaleMs = 0.f;   // MetalFX: the same work every frame, so a yardstick for the GPU's clock
	int32 UpscaleFrames = 0;
	float RichTime = 0.f;          // how long a bigger size would have fitted with room to spare
	float RichDelay = 3.f;
	TWeakObjectPtr<const UWorld> PrimedWorld;
	int32 PrimeFrames = 0;

	// -ApexVideoToggle=<cvar>[:<a>/<b>]: a and b (0 and 1) in turn, 6 s each, marked in the CSV (for hitches, which -ApexPerfAB does not see)
	FString ToggleName;
	double ToggleNext = 0.0;
	int32 ToggleValue = -1;

	// -ApexVideoCsv=<file>, -ApexPresentLog
	TArray<FString> CsvRows;
	FString CsvPath;
	bool bPresentLog = false;
	bool bPresentAB = false;       // -ApexPresentAB: even frames on and off, 10 s each
	double MinimumPictureTime = 0.0;
	double LastPresent = 0.0;
	int32 PresentBuckets[6] = {};  // refreshes each picture stayed up: 1, 2, 3, 4, 5+; [0] unused
	float PresentLogTime = 0.f;
};
