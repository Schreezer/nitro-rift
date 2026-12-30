// NITRO RIFT — the HUD's text layer.
//
// Canvas text could not be crisp here: the runtime font cache draws nothing through FCanvas on Metal, and the pre-baked
// distance-field font it fell back to is one small Roboto page, alpha-tested, scaled up to 200 px digits. So AApexHUD
// records its text every frame and this Slate layer draws it over the HUD art: real glyphs of the menu's own faces,
// rasterised at the exact pixel size of the window, placed on whole pixels. Punches and pulses go through the render
// transform, so an animation never re-rasterises a font size per frame.
//
// It draws nothing when the HUD did not draw this frame (hidden HUD, beauty shots). HighResShot captures do not contain
// Slate, so HUD text is missing from -ApexShotRes shots whose size differs from the window.
#pragma once

#include "CoreMinimal.h"
#include "Fonts/SlateFontInfo.h"
#include "Widgets/SLeafWidget.h"

/** One recorded piece of text, in viewport pixels. */
struct FApexHudTextRun
{
	FString Text;
	const FSlateFontInfo* Font = nullptr;         // owned by the HUD; rebuilt only between frames
	const FSlateFontInfo* ShadowFont = nullptr;   // same face with a soft outline
	FVector2f Pos = FVector2f::ZeroVector;        // top-left at Scale
	FVector2f Size = FVector2f::ZeroVector;       // unscaled size
	float Scale = 1.f;
	FLinearColor Color = FLinearColor::White;
	bool bShadow = true;
};

struct FApexHudTextList
{
	TArray<FApexHudTextRun> Runs;
	int32 Num = 0;             // runs used this frame (the array keeps its strings, so steady HUDs do not allocate)
	uint64 Frame = 0;          // GFrameCounter of the last DrawHUD
	float ShadowDrop = 1.5f;   // pixels
#if PLATFORM_IOS
	FVector2f CanvasOrigin = FVector2f::ZeroVector;
#endif

	void Begin(uint64 InFrame) { Num = 0; Frame = InFrame; }
	FApexHudTextRun& Add()
	{
		if (Num >= Runs.Num())
		{
			Runs.AddDefaulted();
		}
		return Runs[Num++];
	}
};

class SApexHudText : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SApexHudText) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs, TSharedRef<FApexHudTextList> InList);
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
		int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D::ZeroVector; }

private:
	TSharedPtr<FApexHudTextList> List;
};
