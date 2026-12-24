// NITRO RIFT — how a track is shown outside the race: pictures rendered by the game itself, a route map drawn from the
// real road, and the loading cover that carries the picture from the menu into the race (system 5: UI).
//
// Pictures: /Game/NeonApex/Menu/T_Track_<Name>_<n> and _Thumb, made by scripts/bake_track_pictures.sh. They are held by
// the widgets that show them, so nothing of this stays in memory during a race.
#pragma once

#include "CoreMinimal.h"
#include "Styling/SlateBrush.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/DeclarativeSyntaxSupport.h"

class UTexture2D;

/** One imported picture, kept alive by whoever shows it. */
struct FApexPicture
{
	TStrongObjectPtr<UTexture2D> Texture;
	FSlateBrush Brush;
	FVector2f Size = FVector2f(1.f, 1.f);
};

/** The road of a track seen from above, in the unit square (x east, y south, the long side fills 0..1). */
struct FApexTrackPlan
{
	TArray<FVector2f> Main;                  // evenly spaced along the lap, the first point repeated at the end
	TArray<TArray<FVector2f>> Shortcuts;
	TArray<FVector2f> Jumps;                 // ramps, gaps and barrel rolls
	FVector2f Extent = FVector2f(1.f, 1.f);  // part of the unit square that is used
	float LengthM = 0.f;
	float ClimbM = 0.f;                      // highest minus lowest point of the lap
	int32 NumJumps = 0;
	int32 NumShortcuts = 0;
};

namespace ApexTrackShow
{
	/** Null when the picture was not imported (every caller has a look without it). */
	NEONAPEX_API TSharedPtr<FApexPicture> LoadPicture(const FString& AssetName);
	/** Built once per track from ApexTrackLayouts with the same spline AApexTrack drives on. */
	NEONAPEX_API const FApexTrackPlan& GetPlan(FName TrackId);
	/** A line of driving advice for the loading cover. The same number gives the same line. */
	NEONAPEX_API FText GetTip(int32 Index);
}

/** The track's pictures, filling the widget (cropped, never stretched), drifting slowly and cross-fading. */
class NEONAPEX_API SApexTrackPicture : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SApexTrackPicture)
		: _Track(NAME_None)
		, _Slideshow(true)
		, _Thumb(false)
		, _Tint(FLinearColor::White)
	{}
		SLATE_ARGUMENT(FName, Track)
		/** False: the first picture only. */
		SLATE_ARGUMENT(bool, Slideshow)
		/** The small version, held still. */
		SLATE_ARGUMENT(bool, Thumb)
		SLATE_ATTRIBUTE(FLinearColor, Tint)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void SetTrack(FName Id, bool bInstant = false);
	bool HasPictures() const { return Pictures.Num() > 0; }
	/** True when a picture covers the widget completely: nothing behind it can be seen. */
	bool IsCovering() const { return Pictures.Num() > 0 && Fade >= 1.f; }

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& G, const FSlateRect& MyCullingRect, FSlateWindowElementList& Out, int32 LayerId,
		const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(64.f, 40.f); }

private:
	void PaintPicture(FSlateWindowElementList& Out, int32 Layer, const FGeometry& G, const FApexPicture& Picture, float Seconds, int32 Index, const FLinearColor& Color) const;

	TArray<TSharedPtr<FApexPicture>> Pictures;
	TSharedPtr<FApexPicture> Previous;
	TAttribute<FLinearColor> Tint;
	FName Track;
	int32 Current = 0;
	int32 PreviousIndex = 0;
	float Shown = 0.f;            // seconds the current picture has been up
	float PreviousShown = 0.f;
	float Fade = 0.f;             // 0..1 of the current picture over the previous one
	float FadeSeconds = 0.35f;
	bool bSlideshow = true;
	bool bThumb = false;
};

/** Route map: the road with its start line, jumps and shortcuts, drawn in when the track changes, and a marker that laps it. */
class NEONAPEX_API SApexRouteMap : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SApexRouteMap)
		: _MapSize(FVector2D(300.f, 230.f))
	{}
		SLATE_ARGUMENT(FVector2D, MapSize)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void SetTrack(FName Id);

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& G, const FSlateRect& MyCullingRect, FSlateWindowElementList& Out, int32 LayerId,
		const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;
	virtual FVector2D ComputeDesiredSize(float) const override { return MapSize; }

private:
	FVector2D MapSize = FVector2D(300.f, 230.f);
	FName Track;
	FLinearColor Color = FLinearColor::White;
	float Time = 0.f;
};

/** Full-screen cover for loads: the track's picture, its name and a tip. The menu ends on it and the race starts under the
 *  same one, so the seconds a map needs never show a half-built world. */
class NEONAPEX_API SApexLoadingCover : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SApexLoadingCover)
		: _Track(NAME_None)
		, _TipIndex(0)
		, _bAnimateIn(true)
	{}
		/** None: a plain dark cover (back to the garage). */
		SLATE_ARGUMENT(FName, Track)
		SLATE_ARGUMENT(FText, Kicker)
		SLATE_ARGUMENT(FText, Title)
		SLATE_ARGUMENT(int32, TipIndex)
		/** False: up at once (the race map's first frame). */
		SLATE_ARGUMENT(bool, bAnimateIn)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	/** Starts the way out; IsGone() once it is over. */
	void Leave();
	bool IsGone() const { return LeaveT >= 1.f; }
	/** Nothing behind the cover can be seen. */
	bool IsOpaque() const { return In >= 1.f && LeaveT < 0.f; }

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;

private:
	float Alpha() const;

	FLinearColor Color = FLinearColor::White;
	float In = 0.f;
	float LeaveT = -1.f;
	float Time = 0.f;
};
