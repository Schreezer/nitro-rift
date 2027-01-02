#include "ApexMenuWidgets.h"
#include "ApexInputConfig.h"
#include "ApexUIStyle.h"
#include "ApexVideo.h"
#include "ApexCatalog.h"
#include "ApexGameInstance.h"
#include "ApexOnline.h"
#include "ApexOnlineGrid.h"
#include "ApexSfx.h"
#include "ApexTrackShow.h"
#include "ApexRaceGameMode.h"

#include "Widgets/SOverlay.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/Layout/SSafeZone.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Images/SImage.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/SlateRenderer.h"
#include "Fonts/FontMeasure.h"
#include "Rendering/DrawElements.h"
#include "Layout/Geometry.h"
#include "Styling/SlateColor.h"
#include "InputCoreTypes.h"
#include "GameFramework/GameUserSettings.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Widgets/SViewport.h"
#include "Widgets/SWindow.h"
#include "Internationalization/Text.h"
#include "Misc/ConfigCacheIni.h"

#define LOCTEXT_NAMESPACE "ApexMenu"

// =================================================================================================
// Input mapping
// =================================================================================================

EApexNav ApexMenu::NavFromKey(const FKey& Key)
{
	if (Key == EKeys::Up || Key == EKeys::W || Key == EKeys::Gamepad_DPad_Up)
	{
		return EApexNav::Up;
	}
	if (Key == EKeys::Down || Key == EKeys::S || Key == EKeys::Gamepad_DPad_Down)
	{
		return EApexNav::Down;
	}
	if (Key == EKeys::Left || Key == EKeys::A || Key == EKeys::Gamepad_DPad_Left || Key == EKeys::Gamepad_LeftShoulder)
	{
		return EApexNav::Left;
	}
	if (Key == EKeys::Right || Key == EKeys::D || Key == EKeys::Gamepad_DPad_Right || Key == EKeys::Gamepad_RightShoulder)
	{
		return EApexNav::Right;
	}
	if (Key == EKeys::Enter || Key == EKeys::SpaceBar || Key == EKeys::Gamepad_FaceButton_Bottom)
	{
		return EApexNav::Confirm;
	}
	if (Key == EKeys::Escape || Key == EKeys::BackSpace || Key == EKeys::Gamepad_FaceButton_Right)
	{
		return EApexNav::Back;
	}
	if (Key == EKeys::Gamepad_Special_Right || Key == EKeys::P)
	{
		return EApexNav::Start;
	}
	return EApexNav::None;
}

EApexNav ApexMenu::NavFromNavigationEvent(const FNavigationEvent& Event)
{
	switch (Event.GetNavigationType())
	{
	case EUINavigation::Up:    return EApexNav::Up;
	case EUINavigation::Down:  return EApexNav::Down;
	case EUINavigation::Left:  return EApexNav::Left;
	case EUINavigation::Right: return EApexNav::Right;
	default:                   return EApexNav::None;
	}
}

void ApexMenu::InjectKey(const FKey& Key, bool bDown)
{
	if (!FSlateApplication::IsInitialized() || !Key.IsValid())
	{
		return;
	}
	const FKeyEvent Event(Key, FSlateApplication::Get().GetModifierKeys(), /*UserIndex*/ 0u, /*bIsRepeat*/ false, 0u, 0u);
	if (bDown)
	{
		FSlateApplication::Get().ProcessKeyDownEvent(Event);
	}
	else
	{
		FSlateApplication::Get().ProcessKeyUpEvent(Event);
	}
}

static EApexMenuScreen GActiveScreen = EApexMenuScreen::Count;

// A pointer left lying on the window must not take the selection from the keyboard when a screen changes under it.
// Nor a knock against the desk: it takes the hand of somebody who means it to wake it up.
static FVector2f GPointerSeen = FVector2f::ZeroVector;
static bool GPointerKnown = false;     // where it lies has been noted
static bool GPointerCounts = false;    // test scripts: the next hover is meant
static constexpr float PointerWake = 14.f;   // desktop points

void ApexMenu::PointerRests(bool bRests)
{
	GPointerCounts = !bRests;
	GPointerKnown = bRests && FSlateApplication::IsInitialized();
	GPointerSeen = GPointerKnown ? FVector2f(FSlateApplication::Get().GetCursorPos()) : FVector2f::ZeroVector;
}

bool ApexMenu::PointerMoved()
{
	const FVector2f At(FSlateApplication::Get().GetCursorPos());
	if (!GPointerCounts && (!GPointerKnown || FVector2f::Distance(At, GPointerSeen) < PointerWake))
	{
		GPointerSeen = GPointerKnown ? GPointerSeen : At;
		GPointerKnown = true;
		return false;
	}
	GPointerSeen = At;
	GPointerKnown = true;
	GPointerCounts = false;
	return true;
}

EApexMenuScreen ApexMenu::ActiveScreen()
{
	return GActiveScreen;
}

const TCHAR* ApexMenu::ScreenName(EApexMenuScreen Screen)
{
	switch (Screen)
	{
	case EApexMenuScreen::Title:       return TEXT("title");
	case EApexMenuScreen::Main:        return TEXT("main");
	case EApexMenuScreen::Garage:      return TEXT("garage");
	case EApexMenuScreen::TrackSelect: return TEXT("track");
	case EApexMenuScreen::Settings:    return TEXT("settings");
	case EApexMenuScreen::Online:      return TEXT("online");
	case EApexMenuScreen::Campaign:    return TEXT("campaign");
	default:                           return TEXT("?");
	}
}

// =================================================================================================
// Local helpers + small custom-painted widgets
// =================================================================================================

namespace
{
	void PaintRect(FSlateWindowElementList& Out, int32 Layer, const FGeometry& Geo, float X, float Y, float W, float H, const FLinearColor& Color)
	{
		if (W <= 0.f || H <= 0.f || Color.A <= 0.002f)
		{
			return;
		}
		// UE-API-CHECK: FGeometry::ToPaintGeometry(LocalSize, FSlateLayoutTransform) overload in 5.8
		FSlateDrawElement::MakeBox(Out, Layer,
			Geo.ToPaintGeometry(FVector2D(W, H), FSlateLayoutTransform(FVector2D(X, Y))),
			ApexUI::WhiteBrush(), ESlateDrawEffect::None, Color);
	}

	void PlayUi(UObject* WorldContext, EApexSfx Type)
	{
		if (WorldContext)
		{
			ApexSfx::Play(WorldContext, Type);
		}
	}

	/** Reclaims keyboard focus if a click on the bare viewport stole it (UI-only screens). */
	void KeepFocus(const TSharedRef<SWidget>& Widget, float& Timer, float DeltaTime)
	{
		Timer -= DeltaTime;
		if (Timer > 0.f)
		{
			return;
		}
		Timer = 0.25f;
		if (!FSlateApplication::IsInitialized() || Widget->HasAnyUserFocusOrFocusedDescendants())
		{
			return;
		}
		// Only take focus back from the game viewport (or from nothing), never from another window
		// such as the editor while playing in PIE.
		const TSharedPtr<SWidget> Focused = FSlateApplication::Get().GetUserFocusedWidget(0);
		TSharedPtr<SWidget> GameViewportWidget;
		if (GEngine && GEngine->GameViewport)
		{
			GameViewportWidget = GEngine->GameViewport->GetGameViewportWidget();
		}
		if (!Focused.IsValid() || Focused == GameViewportWidget)
		{
			FSlateApplication::Get().SetAllUserFocus(Widget, EFocusCause::SetDirectly);
		}
	}

	FSlateColor SC(const FLinearColor& C) { return FSlateColor(C); }

	// Fixed-size desktop menus must fit inside the landscape safe frame on a phone/tablet.
	// Keep desktop composition untouched. Physical touch-target and crop checks remain mandatory.
	TSharedRef<SWidget> MobileSafeMenu(const TSharedRef<SWidget>& Content)
	{
#if PLATFORM_IOS
		return SNew(SSafeZone).IsTitleSafe(true)
		[
			SNew(SScaleBox).Stretch(EStretch::ScaleToFit).StretchDirection(EStretchDirection::DownOnly)
			[
				SNew(SBox).WidthOverride(1920.f).HeightOverride(1080.f)
				[ Content ]
			]
		];
#else
		return Content;
#endif
	}

	TSharedRef<SWidget> MakeKicker(const FText& Text, const FLinearColor& Color)
	{
		return SNew(STextBlock)
			.Text(Text)
			.Font(ApexUI::FontEx(EApexFont::Bold, 14, 420))
			.ColorAndOpacity(Color);
	}

	TSharedRef<SWidget> MakeNeonLine(float Width, float Height, const FLinearColor& Color)
	{
		return SNew(SBox)
			.WidthOverride(Width)
			.HeightOverride(Height)
			[
				SNew(SImage)
				.Image(ApexUI::WhiteBrush())
				.ColorAndOpacity(Color)
			];
	}
}

/** Animated segmented stat / volume bar with an optional ghost marker (e.g. your current car's value). */
class SApexStatBar : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SApexStatBar)
		: _Value(0.f)
		, _Marker(-1.f)
		, _Color(ApexUI::Cyan)
		, _Segments(12)
		, _BarSize(FVector2D(300.f, 12.f))
		, _InterpSpeed(7.f)
	{}
		SLATE_ATTRIBUTE(float, Value)
		SLATE_ATTRIBUTE(float, Marker)
		SLATE_ATTRIBUTE(FLinearColor, Color)
		SLATE_ARGUMENT(int32, Segments)
		SLATE_ARGUMENT(FVector2D, BarSize)
		SLATE_ARGUMENT(float, InterpSpeed)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		ValueAttr = InArgs._Value;
		MarkerAttr = InArgs._Marker;
		ColorAttr = InArgs._Color;
		Segments = FMath::Max(1, InArgs._Segments);
		BarSize = InArgs._BarSize;
		InterpSpeed = InArgs._InterpSpeed;
		Shown = 0.f;  // grows in the first time it is seen
	}

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override
	{
		const float Target = FMath::Clamp(ValueAttr.Get(), 0.f, 1.f);
		Shown = InterpSpeed > 0.f ? FMath::FInterpTo(Shown, Target, InDeltaTime, InterpSpeed) : Target;
		if (FMath::Abs(Shown - Target) < 0.0005f)
		{
			Shown = Target;
		}
		Time += InDeltaTime;
	}

	// UE-API-CHECK: SWidget::ComputeDesiredSize still returns FVector2D in 5.8
	virtual FVector2D ComputeDesiredSize(float) const override { return BarSize; }

	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect,
		FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override
	{
		const FVector2D Size(AllottedGeometry.GetLocalSize());
		const float W = float(Size.X);
		const float H = float(Size.Y);
		const FLinearColor C = ColorAttr.Get();
		const float Opacity = InWidgetStyle.GetColorAndOpacityTint().A;

		// Track.
		PaintRect(OutDrawElements, LayerId, AllottedGeometry, 0.f, 0.f, W, H, FLinearColor(0.02f, 0.035f, 0.09f, 0.92f * Opacity));

		// Fill + glossy top third.
		const float FillW = W * Shown;
		PaintRect(OutDrawElements, LayerId + 1, AllottedGeometry, 0.f, 0.f, FillW, H, ApexUI::WithAlpha(C, 0.92f * Opacity));
		PaintRect(OutDrawElements, LayerId + 1, AllottedGeometry, 0.f, 0.f, FillW, H * 0.34f,
			ApexUI::WithAlpha(FLinearColor::LerpUsingHSV(C, FLinearColor::White, 0.45f), 0.55f * Opacity));

		// Segment notches over everything.
		const float SegW = W / float(Segments);
		for (int32 i = 1; i < Segments; ++i)
		{
			PaintRect(OutDrawElements, LayerId + 2, AllottedGeometry, SegW * float(i) - 1.f, 0.f, 2.f, H, FLinearColor(0.f, 0.f, 0.02f, 0.85f * Opacity));
		}

		// Ghost marker (comparison value).
		const float Marker = MarkerAttr.Get();
		if (Marker >= 0.f)
		{
			const float MX = FMath::Clamp(Marker, 0.f, 1.f) * W;
			PaintRect(OutDrawElements, LayerId + 3, AllottedGeometry, MX - 1.5f, -3.f, 3.f, H + 6.f, FLinearColor(1.f, 1.f, 1.f, 0.7f * Opacity));
		}

		// Hot head.
		if (FillW > 4.f)
		{
			const float Glow = ApexUI::Pulse(Time, 1.6f, 0.25f, 0.5f);
			PaintRect(OutDrawElements, LayerId + 3, AllottedGeometry, FillW - 10.f, -2.f, 12.f, H + 4.f, ApexUI::WithAlpha(C, Glow * Opacity));
			PaintRect(OutDrawElements, LayerId + 4, AllottedGeometry, FillW - 3.f, 0.f, 3.f, H, FLinearColor(1.f, 1.f, 1.f, 0.95f * Opacity));
		}
		return LayerId + 5;
	}

private:
	TAttribute<float> ValueAttr;
	TAttribute<float> MarkerAttr;
	TAttribute<FLinearColor> ColorAttr;
	int32 Segments = 12;
	FVector2D BarSize = FVector2D(300.f, 12.f);
	float InterpSpeed = 7.f;
	float Shown = 0.f;
	double Time = 0.0;
};

/** Full-screen painted backdrop behind the front-end: readable glass panel, neon rule, title shade. */
class SApexMenuBackdrop : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SApexMenuBackdrop)
		: _Root(nullptr)
	{}
		SLATE_ARGUMENT(SApexMenuRoot*, Root)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		Root = InArgs._Root;
	}

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override
	{
		const EApexMenuScreen S = Root ? Root->GetScreen() : EApexMenuScreen::Title;
		const float PanelTarget = (S == EApexMenuScreen::Title) ? 0.f : 1.f;
		const float WideTarget = (S == EApexMenuScreen::TrackSelect) ? 1.f : 0.f;
		const float TitleTarget = (S == EApexMenuScreen::Title) ? 1.f : 0.f;
		PanelAmt = FMath::FInterpTo(PanelAmt, PanelTarget, InDeltaTime, 6.f);
		WideAmt = FMath::FInterpTo(WideAmt, WideTarget, InDeltaTime, 6.f);
		TitleAmt = FMath::FInterpTo(TitleAmt, TitleTarget, InDeltaTime, 4.f);
	}

	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(64.f, 64.f); }

	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& G, const FSlateRect& MyCullingRect,
		FSlateWindowElementList& Out, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override
	{
		const FVector2D Size(G.GetLocalSize());
		const float W = float(Size.X);
		const float H = float(Size.Y);
		const FLinearColor Navy(0.004f, 0.008f, 0.035f, 1.f);

		// --- Title: one smooth shade, dark behind the logo and clear over the car ---
		if (TitleAmt > 0.01f && W > 1.f && H > 1.f)
		{
			static const float Shade[][2] = { { 0.f, 0.86f }, { 0.12f, 0.74f }, { 0.3f, 0.56f }, { 0.45f, 0.42f }, { 0.56f, 0.22f }, { 0.66f, 0.05f }, { 0.74f, 0.f }, { 0.84f, 0.f }, { 1.f, 0.6f } };
			TArray<FSlateGradientStop> Stops;
			for (const float (&S)[2] : Shade)
			{
				Stops.Add(FSlateGradientStop(FVector2f(0.f, S[0] * H), ApexUI::WithAlpha(Navy, S[1] * TitleAmt)));
			}
			// Orient_Horizontal: the colour changes along Y.
			FSlateDrawElement::MakeGradient(Out, LayerId, G.ToPaintGeometry(), MoveTemp(Stops), Orient_Horizontal, ESlateDrawEffect::None);
		}

		// --- Menu glass: left-weighted gradient, wider on the track screen ---
		if (PanelAmt > 0.01f)
		{
			// One smooth gradient (overlapping slices left dark seams every 25 px that read as vertical stripes).
			const float PanelW = W * FMath::Lerp(0.46f, 0.74f, WideAmt);
			const int32 NumStops = 24;
			TArray<FSlateGradientStop> Stops;
			Stops.Reserve(NumStops + 1);
			for (int32 i = 0; i <= NumStops; ++i)
			{
				const float X01 = float(i) / float(NumStops);
				const float Falloff = 1.f - ApexUI::EaseInOut((X01 - FMath::Lerp(0.6f, 0.36f, WideAmt)) / FMath::Lerp(0.4f, 0.64f, WideAmt));
				const float Alpha = FMath::Lerp(0.95f, 0.9f, WideAmt) * FMath::Clamp(Falloff, 0.f, 1.f) * PanelAmt;
				Stops.Add(FSlateGradientStop(FVector2f(X01 * PanelW, 0.f), ApexUI::WithAlpha(Navy, Alpha)));
			}
			if (PanelW > 1.f && H > 1.f)
			{
				// Orient_Vertical: the colour changes along X (vertical iso-lines).
				FSlateDrawElement::MakeGradient(Out, LayerId,
					G.ToPaintGeometry(FVector2D(PanelW, H), FSlateLayoutTransform(FVector2D(0.f, 0.f))),
					MoveTemp(Stops), Orient_Vertical, ESlateDrawEffect::None);
			}

			// Top rule: cyan with a magenta lead.
			const float RuleY = 92.f;
			PaintRect(Out, LayerId + 1, G, 96.f, RuleY, 640.f, 1.f, ApexUI::WithAlpha(ApexUI::Cyan, 0.45f * PanelAmt));
			PaintRect(Out, LayerId + 1, G, 96.f, RuleY - 1.f, 120.f, 3.f, ApexUI::WithAlpha(ApexUI::Magenta, 0.95f * PanelAmt));
		}

		// --- Bottom hint strip (all screens but title) ---
		const float StripA = PanelAmt;
		if (StripA > 0.01f)
		{
			PaintRect(Out, LayerId + 1, G, 0.f, H - 58.f, W, 58.f, FLinearColor(0.f, 0.f, 0.02f, 0.72f * StripA));
			PaintRect(Out, LayerId + 1, G, 0.f, H - 58.f, W, 1.f, ApexUI::WithAlpha(ApexUI::Cyan, 0.3f * StripA));
		}
		return LayerId + 3;
	}

private:
	SApexMenuRoot* Root = nullptr;
	float PanelAmt = 0.f;
	float WideAmt = 0.f;
	float TitleAmt = 1.f;
};

// =================================================================================================
// Control hints
// =================================================================================================

namespace
{
	/** What the player last used: the hints name its buttons. */
	bool GLastInputWasPad = false;

	void NoteInput(const FKey& Key)
	{
		ApexMenu::PointerRests();     // the keys have it: the pointer has to be moved again to take over
		GLastInputWasPad = Key.IsGamepadKey();
	}
	void NoteInput(const FNavigationEvent& Event)
	{
		if (Event.GetNavigationGenesis() == ENavigationGenesis::Controller)
		{
			GLastInputWasPad = true;
			ApexMenu::PointerRests();
		}
	}

	struct FApexHint
	{
		FText Key;
		FText Pad;
		FText Action;
	};
}

void ApexMenu::NotePad(bool bPad)
{
	GLastInputWasPad = bPad;
}

/** A row of key caps with what they do. */
class SApexHintBar : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SApexHintBar) {}
		SLATE_ARGUMENT(TArray<FApexHint>, Hints)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
#if PLATFORM_IOS
		SetVisibility(TAttribute<EVisibility>::CreateLambda([]() { return GLastInputWasPad ? EVisibility::HitTestInvisible : EVisibility::Collapsed; }));
#endif
		SetHints(InArgs._Hints);
	}

	void SetHints(const TArray<FApexHint>& Hints)
	{
		TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox).Visibility(EVisibility::HitTestInvisible);
		for (const FApexHint& H : Hints)
		{
			Row->AddSlot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SBox).MinDesiredWidth(30.f).HeightOverride(26.f)
				[
					SNew(SBorder)
					.BorderImage(ApexUI::SmallRoundedBrush())
					.BorderBackgroundColor(SC(FLinearColor(0.10f, 0.14f, 0.26f, 0.95f)))
					.HAlign(HAlign_Center)
					.VAlign(VAlign_Center)
					.Padding(FMargin(9.f, 0.f))
					[
						SNew(STextBlock)
						.Text_Lambda([H]() { return GLastInputWasPad ? ApexPad::Label(H.Pad) : H.Key; })
						.Font(ApexUI::FontEx(EApexFont::Bold, 12, 60))
						.ColorAndOpacity(SC(ApexUI::White))
					]
				]
			];
			Row->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(10.f, 0.f, 30.f, 0.f))
			[
				SNew(STextBlock).Text(H.Action).Font(ApexUI::FontEx(EApexFont::Bold, 13, 160)).ColorAndOpacity(SC(ApexUI::TextDim))
			];
		}
		ChildSlot [ Row ];
	}
};

// =================================================================================================
// Screen base
// =================================================================================================

class SApexMenuScreen : public SCompoundWidget
{
public:
	virtual bool HandleNav(EApexNav Nav) { return false; }
	virtual bool HandleKey(const FKeyEvent& Event) { return false; }
	virtual void OnShown() {}
	const TArray<FApexHint>& GetHints() const { return Hints; }

protected:
	virtual int32 GetNumRows() const { return 1; }
	virtual void OnSelectionChanged() {}
	virtual void OnRowClicked(int32 Index) { HandleNav(EApexNav::Confirm); }

	void SetSelected(int32 Index, bool bSound = true)
	{
		Index = FMath::Clamp(Index, 0, FMath::Max(0, GetNumRows() - 1));
		if (Index != Selected)
		{
			Selected = Index;
			SelectedAt = Now();
			if (bSound && Root)
			{
				Root->PlayMoveSound();
			}
			OnSelectionChanged();
		}
	}

	/** 1 right after the selection moved, fading to 0 over a quarter second (the row flashes as it lights up). */
	float SelectFlash() const
	{
		return 1.f - FMath::Clamp(float(Now() - SelectedAt) / 0.25f, 0.f, 1.f);
	}

	bool MoveSelection(int32 Dir)
	{
		const int32 N = GetNumRows();
		if (N <= 0)
		{
			return false;
		}
		SetSelected((Selected + Dir + N) % N);
		return true;
	}

	double Now() const { return Root ? Root->GetTime() : 0.0; }

	FSlateColor RowFill(int32 Index) const
	{
		if (Index == Selected)
		{
			const float Flash = SelectFlash();
			return SC(ApexUI::WithAlpha(FLinearColor::LerpUsingHSV(ApexUI::Cyan, ApexUI::White, 0.35f * Flash),
				ApexUI::Pulse(Now(), 1.2f, 0.11f, 0.19f) + 0.22f * Flash));
		}
		return SC(FLinearColor(0.f, 0.005f, 0.025f, 0.38f));
	}

	FSlateColor RowAccent(int32 Index) const
	{
		return SC(Index == Selected ? ApexUI::Magenta : FLinearColor::Transparent);
	}

	FSlateColor RowText(int32 Index) const
	{
		return SC(Index == Selected ? ApexUI::White : ApexUI::TextDim);
	}

	/** A selectable, clickable row: rounded glass fill, magenta accent bar when selected. */
	TSharedRef<SWidget> MakeRow(int32 Index, const TSharedRef<SWidget>& Content, float Height = 0.f, float Width = 0.f)
	{
		return SNew(SButton)
			.ButtonStyle(&ApexUI::InvisibleButtonStyle())
			.ContentPadding(FMargin(0.f))
			.IsFocusable(false)
			.OnHovered_Lambda([this, Index]() { if (ApexMenu::PointerMoved()) { SetSelected(Index); } })
			.OnClicked_Lambda([this, Index]() { SetSelected(Index, false); OnRowClicked(Index); return FReply::Handled(); })
			[
				SNew(SBox)
				.HeightOverride(Height > 0.f ? FOptionalSize(Height) : FOptionalSize())
				.WidthOverride(Width > 0.f ? FOptionalSize(Width) : FOptionalSize())
				[
					SNew(SOverlay)
					+ SOverlay::Slot()
					[
						SNew(SBorder)
						.BorderImage(ApexUI::RoundedBrush())
						.BorderBackgroundColor_Lambda([this, Index]() { return RowFill(Index); })
					]
					+ SOverlay::Slot()
					.HAlign(HAlign_Left)
					.VAlign(VAlign_Fill)
					.Padding(FMargin(0.f, 8.f))
					[
						SNew(SBox)
						.WidthOverride(5.f)
						[
							SNew(SImage)
							.Image(ApexUI::WhiteBrush())
							.ColorAndOpacity_Lambda([this, Index]() { return RowAccent(Index); })
						]
					]
					+ SOverlay::Slot()
					.VAlign(VAlign_Center)
					.Padding(FMargin(24.f, 8.f, 18.f, 8.f))
					[
						Content
					]
				]
			];
	}

	TSharedRef<SWidget> MakeArrow(bool bLeft, TFunction<void()> OnClick, float Inset = 10.f)
	{
		return SNew(SButton)
			.ButtonStyle(&ApexUI::InvisibleButtonStyle())
			.ContentPadding(FMargin(Inset, 0.f))
			.IsFocusable(false)
			.OnClicked_Lambda([OnClick]() { if (OnClick) { OnClick(); } return FReply::Handled(); })
			[
				SNew(STextBlock)
				.Margin(FMargin(0.f, 0.f, 0.f, 18.f))   // the sign sits low in its line
				.Text(bLeft ? LOCTEXT("ArrowL", "<") : LOCTEXT("ArrowR", ">"))
				.Font(ApexUI::Font(EApexFont::Display, 32))
				.ColorAndOpacity(SC(ApexUI::Cyan))
			];
	}

	/** Kicker (small magenta caps) + big leaning headline. */
	TSharedRef<SWidget> MakeHeader(const FText& Kicker, const FText& Title)
	{
		return SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				MakeKicker(Kicker, ApexUI::Magenta)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 10.f))
			[
				SNew(STextBlock)
				.Text(Title)
				.Font(ApexUI::FontEx(EApexFont::Display, 62, 20))
				.ColorAndOpacity(SC(ApexUI::White))
				.ShadowOffset(FVector2D(0.f, 4.f))
				.ShadowColorAndOpacity(ApexUI::Shadow)
				.RenderTransform(ApexUI::Skew(10.f))
				.RenderTransformPivot(FVector2D(0.f, 1.f))
			];
	}

	/** Row content: label on the left, "<  value  >" on the right. */
	TSharedRef<SWidget> MakeSelectorContent(int32 RowIndex, const FText& Label, TAttribute<FText> Value, TFunction<void(int32)> OnStep, float ValueWidth = 120.f, float Inset = 10.f)
	{
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Text(Label)
				.Font(ApexUI::FontEx(EApexFont::Bold, 18, 120))
				.ColorAndOpacity_Lambda([this, RowIndex]() { return RowText(RowIndex); })
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				MakeArrow(true, [this, RowIndex, OnStep]() { SetSelected(RowIndex, false); OnStep(-1); }, Inset)
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SBox)
				.WidthOverride(ValueWidth)
				.HAlign(HAlign_Center)
				[
					SNew(STextBlock)
					.Text(Value)
					.Font(ApexUI::Font(EApexFont::Display, 28))
					.ColorAndOpacity(SC(ApexUI::White))
					.Justification(ETextJustify::Center)
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				MakeArrow(false, [this, RowIndex, OnStep]() { SetSelected(RowIndex, false); OnStep(+1); }, Inset)
			];
	}

	SApexMenuRoot* Root = nullptr;
	int32 Selected = 0;
	double SelectedAt = -10.0;
	TArray<FApexHint> Hints;
};

// =================================================================================================
// Title
// =================================================================================================

/** "v" and the version from DefaultGame.ini: players compare it before racing online. */
static FText ProjectVersion()
{
	FString Version;
	GConfig->GetString(TEXT("/Script/EngineSettings.GeneralProjectSettings"), TEXT("ProjectVersion"), Version, GGameIni);
	return Version.IsEmpty() ? FText::GetEmpty() : FText::FromString(TEXT("v") + Version);
}

class SApexTitleScreen : public SApexMenuScreen
{
public:
	SLATE_BEGIN_ARGS(SApexTitleScreen)
		: _Root(nullptr)
	{}
		SLATE_ARGUMENT(SApexMenuRoot*, Root)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		Root = InArgs._Root;
		const FText TitleText = LOCTEXT("GameTitle", "NITRO RIFT");
		const FSlateFontInfo TitleFont = ApexUI::FontEx(EApexFont::Display, 168, 60);

		ChildSlot
		[
			SNew(SOverlay)
			+ SOverlay::Slot()
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			.Padding(FMargin(0.f, 0.f, 0.f, 150.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
				[
					SAssignNew(TitleBlock, SOverlay)
					// Chromatic ghosts that drift apart on the beat.
					+ SOverlay::Slot()
					[
						SAssignNew(GhostMagenta, STextBlock)
						.Text(TitleText)
						.Font(TitleFont)
						.ColorAndOpacity_Lambda([this]() { return SC(ApexUI::WithAlpha(ApexUI::Magenta, 0.55f + 0.35f * Beat())); })
					]
					+ SOverlay::Slot()
					[
						SAssignNew(GhostCyan, STextBlock)
						.Text(TitleText)
						.Font(TitleFont)
						.ColorAndOpacity_Lambda([this]() { return SC(ApexUI::WithAlpha(ApexUI::Cyan, 0.55f + 0.35f * Beat())); })
					]
					+ SOverlay::Slot()
					[
						SNew(STextBlock)
						.Text(TitleText)
						.Font(TitleFont)
						.ColorAndOpacity(SC(ApexUI::White))
						.ShadowOffset(FVector2D(0.f, 8.f))
						.ShadowColorAndOpacity(FLinearColor(0.f, 0.f, 0.03f, 0.9f))
					]
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(FMargin(0.f, 2.f, 0.f, 0.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SBox).WidthOverride(380.f).HeightOverride(4.f)
						[
							SNew(SImage).Image(ApexUI::WhiteBrush())
							.ColorAndOpacity_Lambda([this]() { return SC(ApexUI::WithAlpha(ApexUI::Magenta, 0.6f + 0.4f * Beat())); })
						]
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SBox).WidthOverride(380.f).HeightOverride(4.f)
						[
							SNew(SImage).Image(ApexUI::WhiteBrush())
							.ColorAndOpacity_Lambda([this]() { return SC(ApexUI::WithAlpha(ApexUI::Cyan, 0.6f + 0.4f * Beat())); })
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(FMargin(0.f, 18.f, 0.f, 0.f))
				[
					SNew(STextBlock)
					.Text(LOCTEXT("TitleSub", "ARCADE  NITRO  RACING"))
					.Font(ApexUI::FontEx(EApexFont::Italic, 24, 700))
					.ColorAndOpacity(SC(ApexUI::TextDim))
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(FMargin(0.f, 110.f, 0.f, 0.f))
				[
					SNew(STextBlock)
					.Text_Lambda([]() { return GLastInputWasPad ? LOCTEXT("PressStartPad", "PRESS A") : (PLATFORM_IOS ? LOCTEXT("TouchStart", "TAP TO START") : LOCTEXT("PressStart", "PRESS ENTER")); })
					.Font(ApexUI::FontEx(EApexFont::Bold, 28, 380))
					.ColorAndOpacity_Lambda([this]()
					{
						// Hard-edged blink softened by a pulse: reads as a neon sign flickering on.
						const float Blink = ApexUI::Pulse(Now(), 0.9f, 0.25f, 1.f);
						return SC(ApexUI::WithAlpha(ApexUI::White, Blink * FMath::Clamp((Intro - 0.6f) * 3.f, 0.f, 1.f)));
					})
					.ShadowOffset(FVector2D(0.f, 2.f))
					.ShadowColorAndOpacity_Lambda([this]() { return ApexUI::WithAlpha(ApexUI::Cyan, 0.6f * Beat()); })
				]
			]
			+ SOverlay::Slot()
			.HAlign(HAlign_Right)
			.VAlign(VAlign_Bottom)
			.Padding(FMargin(0.f, 0.f, 48.f, 32.f))
			[
				SNew(STextBlock)
				.Text(ProjectVersion())
				.Font(ApexUI::Font(EApexFont::Bold, 12))
				.ColorAndOpacity(SC(ApexUI::TextFaint))
			]
		];
	}

	virtual void OnShown() override
	{
		Intro = 0.f;
	}

	virtual bool HandleNav(EApexNav Nav) override
	{
		if (Nav == EApexNav::Back)
		{
			return true;  // nowhere to go back to
		}
		Root->PlayConfirmSound();
		Root->GoTo(EApexMenuScreen::Main);
		return true;
	}

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override
	{
		Intro = FMath::Min(Intro + InDeltaTime / 1.2f, 2.f);
		const float In = ApexUI::EaseOutBack(FMath::Clamp(Intro, 0.f, 1.f), 1.2f);
		const float Scale = FMath::Lerp(1.35f, 1.f, In);
		const float Spread = 3.f + 7.f * Beat();
		if (TitleBlock.IsValid())
		{
			TitleBlock->SetRenderTransformPivot(FVector2D(0.5f, 0.5f));
			TitleBlock->SetRenderTransform(ApexUI::MakeTransform(Scale, 12.f, FVector2D::ZeroVector));
			TitleBlock->SetRenderOpacity(FMath::Clamp(Intro * 2.f, 0.f, 1.f));
		}
		if (GhostMagenta.IsValid())
		{
			GhostMagenta->SetRenderTransform(ApexUI::MakeTransform(1.f, 0.f, FVector2D(Spread, 1.5f)));
		}
		if (GhostCyan.IsValid())
		{
			GhostCyan->SetRenderTransform(ApexUI::MakeTransform(1.f, 0.f, FVector2D(-Spread, -1.5f)));
		}
	}

private:
	/** 0..1 heartbeat (fast attack, slow decay) at ~110 BPM. */
	float Beat() const
	{
		const float Phase = float(FMath::Fmod(Now() * (110.0 / 60.0), 1.0));
		return FMath::Exp(-Phase * 5.f);
	}

	TSharedPtr<SOverlay> TitleBlock;
	TSharedPtr<STextBlock> GhostMagenta;
	TSharedPtr<STextBlock> GhostCyan;
	float Intro = 0.f;
};

// =================================================================================================
// Main
// =================================================================================================

class SApexMainScreen : public SApexMenuScreen
{
public:
	SLATE_BEGIN_ARGS(SApexMainScreen)
		: _Root(nullptr)
	{}
		SLATE_ARGUMENT(SApexMenuRoot*, Root)
	SLATE_END_ARGS()

	static constexpr int32 NumItems = 6;
	static constexpr int32 ItemOnline = 3;
	static constexpr int32 ItemQuit = 5;

	void Construct(const FArguments& InArgs)
	{
		Root = InArgs._Root;
		Hints = { { LOCTEXT("KeyUD", "↑ ↓"), LOCTEXT("PadUD", "↑ ↓"), LOCTEXT("ActSelect2", "SELECT") },
			{ LOCTEXT("KeyOk", "ENTER"), LOCTEXT("PadOk", "A"), LOCTEXT("ActConfirm", "CONFIRM") },
			{ LOCTEXT("KeyBack", "ESC"), LOCTEXT("PadBack", "B"), LOCTEXT("ActBack", "BACK") } };

		const FText Labels[NumItems] = {
			LOCTEXT("MainTour", "CAMPAIGN"), LOCTEXT("MainRace", "RACE"), LOCTEXT("MainGarage", "GARAGE"),
			LOCTEXT("MainOnline", "ONLINE"), LOCTEXT("MainSettings", "SETTINGS"), PLATFORM_IOS ? LOCTEXT("ReturnToTitle", "TITLE") : LOCTEXT("MainQuit", "QUIT") };
		const FText Subs[NumItems] = {
			LOCTEXT("MainTourSub", "LEARN + UPGRADE"), LOCTEXT("MainRaceSub", "PICK A TRACK"), LOCTEXT("MainGarageSub", "CARS + PAINT"),
			FApexOnline::UsesGrid() ? LOCTEXT("MainOnlineGrid", "2-8 DRIVERS") : LOCTEXT("MainOnlinePair", "1V1"),
			PLATFORM_IOS ? LOCTEXT("MainSettingsMobile", "CONTROLS + AUDIO") : LOCTEXT("MainSettingsSub", "AUDIO + VIDEO"),
			PLATFORM_IOS ? LOCTEXT("MainTitleSub", "BACK TO START") : LOCTEXT("MainQuitSub", "EXIT TO DESKTOP") };

		TSharedRef<SVerticalBox> Items = SNew(SVerticalBox);
		for (int32 i = 0; i < NumItems; ++i)
		{
			if (!IsRowShown(i)) { continue; }
			Items->AddSlot().AutoHeight().Padding(FMargin(0.f, 5.f))
			[
				MakeRow(i,
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
					[
						SAssignNew(LabelBlocks[i], STextBlock)
						.Margin(FMargin(0.f, 0.f, 0.f, 14.f))   // capitals sit low in their line
						.Text(Labels[i])
						.Font(ApexUI::FontEx(EApexFont::Display, 42, 20))
						.ColorAndOpacity_Lambda([this, i]() { return RowText(i); })
						.ShadowOffset(FVector2D(0.f, 3.f))
						.ShadowColorAndOpacity(ApexUI::Shadow)
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Text_Lambda([this, i, Sub = Subs[i]]() { return (i == ItemQuit && IsQuitArmed()) ? LOCTEXT("MainQuitConfirm", "PRESS AGAIN TO EXIT") : Sub; })
						.Font(ApexUI::FontEx(EApexFont::Bold, PLATFORM_IOS ? 19 : 13, PLATFORM_IOS ? 100 : 260))
						.ColorAndOpacity_Lambda([this, i]()
						{
							if (i == ItemQuit && IsQuitArmed())
							{
								return SC(ApexUI::WithAlpha(ApexUI::Danger, ApexUI::Pulse(Now(), 3.f, 0.6f, 1.f)));
							}
							return SC(i == Selected ? ApexUI::Cyan : ApexUI::TextFaint);
						})
					],
					PLATFORM_IOS ? 106.f : 66.f, PLATFORM_IOS ? 696.f : 540.f)
			];
		}

		ChildSlot
		[
			SNew(SOverlay)
			+ SOverlay::Slot()
			.HAlign(HAlign_Left)
			.VAlign(VAlign_Top)
			.Padding(FMargin(96.f, 106.f, 0.f, 0.f))
			[
				SNew(SBox)
				.WidthOverride(PLATFORM_IOS ? 696.f : 560.f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						MakeHeader(LOCTEXT("MainKicker", "NITRO RIFT"), LOCTEXT("MainTitle", "MAIN MENU"))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 10.f, 0.f, 0.f))
					[
						Items
					]
#if PLATFORM_IOS
				]
			]
			+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, 96.f, 48.f))
			[
				SNew(SBox).WidthOverride(696.f)
				[
					SNew(SVerticalBox)
#endif
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 22.f, 0.f, 0.f))
					[
						SNew(SBorder)
						.BorderImage(ApexUI::PanelBrush())
						.Padding(FMargin(22.f, 14.f))
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight()
							[
								MakeKicker(LOCTEXT("CurrentRide", "CURRENT RIDE"), ApexUI::Cyan)
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(SHorizontalBox)
								// Car icon (T_UI_CarIcon_<Name>, 552x360 @2x art box).
								+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 12.f, 0.f))
								[
									SNew(SBox)
									.WidthOverride(138.f)
									.HeightOverride(90.f)
									.Visibility_Lambda([this]() { return CarIcon ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
									[
										SNew(SImage).Image_Lambda([this]() { return CarIcon ? CarIcon : ApexUI::NoBrush(); })
									]
								]
								+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
								[
									SNew(STextBlock)
									.Text_Lambda([this]() { return CarText; })
									.Font(ApexUI::Font(EApexFont::Display, 34))
									.ColorAndOpacity(SC(ApexUI::White))
								]
								+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
								[
									SNew(SBox)
									.WidthOverride(48.f)
									.HeightOverride(48.f)
									.Visibility_Lambda([this]() { return CarBadge ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
									[
										SNew(SImage).Image_Lambda([this]() { return CarBadge ? CarBadge : ApexUI::NoBrush(); })
									]
								]
								+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
								[
									SNew(SBorder)
									.BorderImage(ApexUI::SmallRoundedBrush())
									.BorderBackgroundColor_Lambda([this]() { return SC(CarClassColor); })
									.Padding(FMargin(10.f, 2.f))
									.Visibility_Lambda([this]() { return CarBadge ? EVisibility::Collapsed : EVisibility::HitTestInvisible; })
									[
										SNew(STextBlock)
										.Text_Lambda([this]() { return CarClassText; })
										.Font(ApexUI::Font(EApexFont::Display, 18))
										.ColorAndOpacity(SC(FLinearColor(0.01f, 0.01f, 0.04f)))
									]
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f, 0.f, 0.f))
							[
								SNew(STextBlock)
								.Text_Lambda([this]() { return LastRaceText; })
								.Visibility_Lambda([this]() { return LastRaceText.IsEmpty() ? EVisibility::Collapsed : EVisibility::HitTestInvisible; })
								.Font(ApexUI::FontEx(EApexFont::Bold, 15, 120))
								.ColorAndOpacity(SC(ApexUI::Gold))
							]
						]
					]
					// Driver level: level, XP bar to the next one, career line.
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 12.f, 0.f, 0.f))
					[
						SNew(SBorder)
						.BorderImage(ApexUI::PanelBrush())
						.Padding(FMargin(22.f, 12.f))
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
								[
									MakeKicker(LOCTEXT("DriverLevel", "DRIVER LEVEL"), ApexUI::Cyan)
								]
								+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(12.f, 0.f, 0.f, 0.f))
								[
									SNew(STextBlock)
									.Text_Lambda([this]() { return LevelText; })
									.Font(ApexUI::Font(EApexFont::Display, 30))
									.ColorAndOpacity(SC(ApexUI::White))
								]
								+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).HAlign(HAlign_Right)
								[
									SNew(STextBlock)
									.Text_Lambda([this]() { return XPLabel; })
									.Font(ApexUI::FontEx(EApexFont::Bold, 13, 160))
									.ColorAndOpacity(SC(ApexUI::TextDim))
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f, 0.f, 0.f))
							[
								SNew(SApexStatBar)
								.BarSize(FVector2D(472.f, 8.f))
								.Segments(20)
								.Value_Lambda([this]() { return XPProgress; })
								.Color(ApexUI::Cyan)
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
							[
								SNew(STextBlock)
								.Text_Lambda([this]() { return CareerText; })
								.Font(ApexUI::FontEx(EApexFont::Bold, 13, 200))
								.ColorAndOpacity(SC(ApexUI::TextFaint))
							]
						]
					]
				]
			]
		];
	}

	virtual void OnShown() override
	{
		UApexGameInstance* GI = Root->GetGameInstance();
		const FApexCarSpec& Car = GI ? GI->GetSelectedCar() : ApexCatalog::GetCar(0);
		CarText = Car.DisplayName;
		CarClassText = ApexUI::ClassLabel(Car.Class);
		CarClassColor = ApexUI::ClassColor(Car.Class);
		CarIcon = ApexUI::CarArtBrush(Car, EApexCarArt::Icon);
		CarBadge = ApexUI::ClassBadgeBrush(Car.Class);
		const int32 XP = GI ? GI->GetTotalXP() : 0;
		const int32 Level = UApexGameInstance::LevelForXP(XP);
		LevelText = FText::AsNumber(Level);
		XPProgress = UApexGameInstance::LevelProgress01(XP);
		XPLabel = Level >= UApexGameInstance::MaxDriverLevel
			? LOCTEXT("XPMax", "MAX LEVEL")
			: FText::Format(LOCTEXT("XPToNext", "{0} XP TO LEVEL {1}"),
				ApexUI::FormatNumber(UApexGameInstance::XPForLevel(Level + 1) - XP), FText::AsNumber(Level + 1));
		CareerText = FText::Format(LOCTEXT("CareerFmt", "RACES {0}  ·  WINS {1}  ·  PODIUMS {2}  ·  CARS {3}/{4}"),
			FText::AsNumber(GI ? GI->GetRacesPlayed() : 0), FText::AsNumber(GI ? GI->GetRacesWon() : 0),
			FText::AsNumber(GI ? GI->GetPodiums() : 0), FText::AsNumber(GI ? GI->GetNumOwnedCars() : 0),
			FText::AsNumber(ApexCatalog::GetCars().Num()));
		LastRaceText = FText::GetEmpty();
		if (GI && !GI->SaveNotice().IsEmpty()) { LastRaceText = FText::FromString(GI->SaveNotice()); }
		else if (GI && GI->LastResult.bValid && GI->LastResult.Position > 0)
		{
			LastRaceText = FText::Format(LOCTEXT("LastRaceFmt", "LAST RACE  {0} OF {1}   +{2}"),
				ApexUI::Ordinal(GI->LastResult.Position), FText::AsNumber(GI->LastResult.NumRacers),
				ApexUI::FormatCredits(GI->LastResult.CreditsEarned));
		}
	}

	virtual bool HandleNav(EApexNav Nav) override
	{
		switch (Nav)
		{
		case EApexNav::Up:   return StepRow(-1);
		case EApexNav::Down: return StepRow(+1);
		case EApexNav::Confirm:
		case EApexNav::Start:
			Activate(Selected);
			return true;
		case EApexNav::Back:
			Root->PlayBackSound();
			Root->GoTo(EApexMenuScreen::Title);
			return true;
		default:
			return false;
		}
	}

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override
	{
		for (int32 i = 0; i < NumItems; ++i)
		{
			const float Target = (i == Selected) ? 18.f : 0.f;
			const float Prev = Offset[i];
			Offset[i] = FMath::FInterpTo(Offset[i], Target, InDeltaTime, 14.f);
			if (LabelBlocks[i].IsValid() && (FMath::Abs(Prev - Offset[i]) > 0.01f || !bInit))
			{
				LabelBlocks[i]->SetRenderTransformPivot(FVector2D(0.f, 1.f));
				LabelBlocks[i]->SetRenderTransform(ApexUI::MakeTransform(1.f, 10.f, FVector2D(Offset[i], PLATFORM_IOS ? 0.f : -10.f)));
			}
		}
		bInit = true;
	}

protected:
	virtual int32 GetNumRows() const override { return NumItems; }

private:
	/** Rows keep their numbers when online play is off; its row is just left out and stepped over. */
	static bool IsRowShown(int32 Index) { return Index != ItemOnline || FApexOnline::IsAvailable(); }

	bool StepRow(int32 Dir)
	{
		int32 Next = Selected;
		do { Next = (Next + Dir + NumItems) % NumItems; } while (!IsRowShown(Next));
		SetSelected(Next);
		return true;
	}

	void Activate(int32 Index)
	{
		switch (Index)
		{
		case 0: Root->PlayConfirmSound(); Root->GoTo(EApexMenuScreen::Campaign); break;
		case 1: Root->PlayConfirmSound(); Root->GoTo(EApexMenuScreen::TrackSelect); break;
		case 2: Root->PlayConfirmSound(); Root->GoTo(EApexMenuScreen::Garage); break;
		case ItemOnline: Root->PlayConfirmSound(); Root->GoTo(EApexMenuScreen::Online); break;
		case 4: Root->PlayConfirmSound(); Root->GoTo(EApexMenuScreen::Settings); break;
		case ItemQuit:
#if PLATFORM_IOS
			Root->PlayBackSound();
			Root->GoTo(EApexMenuScreen::Title);
#else
			// Quitting asks twice, so a stray Enter on QUIT does not drop you to the desktop.
			if (IsQuitArmed())
			{
				Root->PlayBackSound();
				Root->RequestQuit();
			}
			else
			{
				Root->PlayErrorSound();
				QuitArmedUntil = Now() + 2.5;
			}
#endif
			break;
		default: break;
		}
	}

	bool IsQuitArmed() const { return Selected == ItemQuit && Now() < QuitArmedUntil; }

	TSharedPtr<STextBlock> LabelBlocks[NumItems];
	double QuitArmedUntil = 0.0;
	float Offset[NumItems] = { 0.f, 0.f, 0.f, 0.f };
	bool bInit = false;
	FText CarText;
	FText CarClassText;
	FLinearColor CarClassColor = ApexUI::Cyan;
	const FSlateBrush* CarIcon = nullptr;
	const FSlateBrush* CarBadge = nullptr;
	FText LastRaceText;
	FText LevelText;
	FText XPLabel;
	FText CareerText;
	float XPProgress = 0.f;
};

#include "ApexOnlineMenu.inl"
#include "ApexCareerMenu.inl"

// =================================================================================================
// Garage
// =================================================================================================

class SApexGarageScreen : public SApexMenuScreen
{
public:
	SLATE_BEGIN_ARGS(SApexGarageScreen)
		: _Root(nullptr)
	{}
		SLATE_ARGUMENT(SApexMenuRoot*, Root)
	SLATE_END_ARGS()

	enum ERow { RowCar = 0, RowPaint = 1, RowAction = 2, NumRows = 3 };

	void Construct(const FArguments& InArgs)
	{
		Root = InArgs._Root;
		Hints = { { LOCTEXT("KeyLR", "← →"), LOCTEXT("PadLR", "← →"), LOCTEXT("ActChange", "CHANGE") },
			{ LOCTEXT("KeyUD", "↑ ↓"), LOCTEXT("PadUD", "↑ ↓"), LOCTEXT("ActSelect2", "SELECT") },
			{ LOCTEXT("KeyOk", "ENTER"), LOCTEXT("PadOk", "A"), LOCTEXT("ActConfirm", "CONFIRM") },
			{ LOCTEXT("KeyBack", "ESC"), LOCTEXT("PadBack", "B"), LOCTEXT("ActBack", "BACK") } };

		const FText StatLabels[4] = {
			LOCTEXT("StatTop", "TOP SPEED"), LOCTEXT("StatAccel", "ACCELERATION"),
			LOCTEXT("StatHandling", "HANDLING"), LOCTEXT("StatNitro", "NITRO") };
		const FLinearColor StatColors[4] = { ApexUI::Cyan, ApexUI::Cyan, ApexUI::Violet, ApexUI::Magenta };

		TSharedRef<SVerticalBox> Stats = SNew(SVerticalBox);
		for (int32 i = 0; i < 4; ++i)
		{
			const FLinearColor StatColor = StatColors[i];
			Stats->AddSlot().AutoHeight().Padding(FMargin(24.f, 5.f, 18.f, 5.f))
			[
				SNew(SHorizontalBox)
				// Label column sized for the longest label ("ACCELERATION") plus a clear gap before the bar.
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBox).WidthOverride(170.f)
					[
						SNew(STextBlock)
						.Text(StatLabels[i])
						.Font(ApexUI::FontEx(EApexFont::Bold, 14, 120))
						.ColorAndOpacity(SC(ApexUI::TextDim))
						.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
					]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(14.f, 0.f, 0.f, 0.f))
				[
					SNew(SApexStatBar)
					.BarSize(FVector2D(226.f, 10.f))
					.Segments(14)
					.Value_Lambda([this, i]() { return StatTarget[i]; })
					.Marker_Lambda([this, i]() { return bShowMarker ? StatMarker[i] : -1.f; })
					.Color(StatColor)
				]
				// Better or worse than the car you race now.
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).HAlign(HAlign_Right).Padding(FMargin(0.f, 0.f, 12.f, 0.f))
				[
					SNew(STextBlock)
					.Text_Lambda([this, i]() { return StatDeltaText[i]; })
					.Font(ApexUI::FontEx(EApexFont::Bold, 13, 20))
					.ColorAndOpacity_Lambda([this, i]() { return SC(StatDelta[i] > 0.f ? ApexUI::Success : FLinearColor(1.f, 0.32f, 0.3f)); })
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).HAlign(HAlign_Right)
				[
					SNew(STextBlock)
					.Text_Lambda([this, i]() { return StatValue[i]; })
					.Font(ApexUI::FontEx(EApexFont::Display, 21, 30))
					.ColorAndOpacity(SC(ApexUI::White))
					.Justification(ETextJustify::Right)
				]
			];
		}

		// Height of the full-size (70 pt) headline line; long names use a smaller font inside the same box.
		if (FSlateApplication::IsInitialized())
		{
			if (FSlateRenderer* Renderer = FSlateApplication::Get().GetRenderer())
			{
				NameLineHeight = float(Renderer->GetFontMeasureService()->GetMaxCharacterHeight(ApexUI::FontEx(EApexFont::Display, 70, 10)));
			}
		}

		// Car strip: one thumbnail per garage car (T_UI_CarThumb_<Name>); click to view, locked cars dimmed.
		const TArray<FApexCarSpec>& StripCars = ApexCatalog::GetCars();
		TSharedRef<SHorizontalBox> Strip = SNew(SHorizontalBox);
		for (int32 i = 0; i < StripCars.Num(); ++i)
		{
			const FSlateBrush* Thumb = ApexUI::CarArtBrush(StripCars[i], EApexCarArt::Thumb);
			const FSlateBrush* Badge = ApexUI::ClassBadgeBrush(StripCars[i].Class);
			if (!Thumb)
			{
				continue;
			}
			bHasStrip = true;
			Strip->AddSlot().AutoWidth().Padding(FMargin(0.f, 0.f, 6.f, 0.f))
			[
				SNew(SButton)
				.ButtonStyle(&ApexUI::InvisibleButtonStyle())
				.ContentPadding(FMargin(0.f))
				.IsFocusable(false)
				.OnClicked_Lambda([this, i]()
				{
					SetSelected(RowCar, false);
					if (i != ViewIndex)
					{
						ChangeCar(i - ViewIndex);
					}
					return FReply::Handled();
				})
				[
					SNew(SBox).WidthOverride(112.f).HeightOverride(64.f)
					[
						SNew(SBorder)
						.BorderImage(ApexUI::SmallRoundedBrush())
						.Padding(FMargin(2.f))
						.BorderBackgroundColor_Lambda([this, i]()
						{
							if (i == ViewIndex)
							{
								return SC(ApexUI::WithAlpha(ApexUI::Cyan, Selected == RowCar ? ApexUI::Pulse(Now(), 2.f, 0.7f, 1.f) : 0.8f));
							}
							return SC(FLinearColor(0.02f, 0.035f, 0.09f, 0.85f));
						})
						[
							SNew(SOverlay)
							+ SOverlay::Slot()
							[
								SNew(SBorder)
								.BorderImage(ApexUI::SmallRoundedBrush())
								.BorderBackgroundColor(SC(FLinearColor(0.005f, 0.01f, 0.035f, 0.92f)))
							]
							+ SOverlay::Slot()
							[
								SNew(SImage)
								.Image(Thumb)
								.ColorAndOpacity_Lambda([this, i]() { return SC(IsStripCarOwned(i) || i == ViewIndex ? FLinearColor::White : FLinearColor(0.42f, 0.45f, 0.55f, 0.75f)); })
							]
							+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(FMargin(3.f))
							[
								SNew(SBox).WidthOverride(20.f).HeightOverride(20.f)
								.Visibility(Badge ? EVisibility::HitTestInvisible : EVisibility::Collapsed)
								[
									SNew(SImage).Image(Badge ? Badge : ApexUI::NoBrush())
								]
							]
						]
					]
				]
			];
		}

		ChildSlot
		[
			SNew(SOverlay)
			+ SOverlay::Slot()
			.HAlign(HAlign_Right)
			.VAlign(VAlign_Bottom)
			.Padding(FMargin(0.f, 0.f, 56.f, 58.f))
			[
				SNew(SBox)
				.Visibility_Lambda([this]() { return bHasStrip ? EVisibility::Visible : EVisibility::Collapsed; })
				[
					Strip
				]
			]
			+ SOverlay::Slot()
			.HAlign(HAlign_Left)
			.VAlign(VAlign_Top)
			.Padding(FMargin(96.f, 106.f, 0.f, 0.f))
			[
				SNew(SBox)
				.WidthOverride(640.f)
				[
					SNew(SVerticalBox)
					// Header line: kicker + "3 / 8"
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.f)
						[
							MakeKicker(LOCTEXT("GarageKicker", "GARAGE"), ApexUI::Magenta)
						]
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(STextBlock)
							.Text_Lambda([this]() { return IndexText; })
							.Font(ApexUI::FontEx(EApexFont::Bold, 14, 300))
							.ColorAndOpacity(SC(ApexUI::TextDim))
						]
					]
					// Row 0: car name + tagline with arrows
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 10.f, 0.f, 8.f))
					[
						MakeRow(RowCar, CarSelector(
								SNew(SVerticalBox)
								+ SVerticalBox::Slot().AutoHeight()
								[
									// Fixed line height (the 70 pt headline's), so stepping the font down for a long
									// name does not shrink the panel and make it jump while cycling cars.
									SNew(SBox)
									.MinDesiredHeight(NameLineHeight)
									.VAlign(VAlign_Center)
									[
										SAssignNew(NameBlock, STextBlock)
										.Text_Lambda([this]() { return NameText; })
										.Font_Lambda([this]() { return NameFont; })
										.ColorAndOpacity(SC(ApexUI::White))
										.ShadowOffset(FVector2D(0.f, 4.f))
										.ShadowColorAndOpacity(ApexUI::Shadow)
									]
								]
								+ SVerticalBox::Slot().AutoHeight()
								[
									SNew(STextBlock)
									.Text_Lambda([this]() { return TagText; })
									.Font(ApexUI::Font(EApexFont::Italic, 20))
									.ColorAndOpacity(SC(ApexUI::TextDim))
								]
							),
							0.f, 640.f)
					]
					// Badges
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(24.f, 14.f, 0.f, 18.f))
					[
						SNew(SHorizontalBox)
						// Class badge art (T_UI_ClassBadge_<X>, D included); the text pill is the fallback.
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, -10.f, 4.f, -10.f))
						[
							SNew(SBox)
							.WidthOverride(58.f)
							.HeightOverride(58.f)
							.Visibility_Lambda([this]() { return ClassBadge ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
							[
								SNew(SImage).Image_Lambda([this]() { return ClassBadge ? ClassBadge : ApexUI::NoBrush(); })
							]
						]
						// Text pill only when there is no badge art: the class shows once.
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
						[
							SNew(SBorder)
							.Visibility_Lambda([this]() { return ClassBadge ? EVisibility::Collapsed : EVisibility::HitTestInvisible; })
							.BorderImage(ApexUI::SmallRoundedBrush())
							.BorderBackgroundColor_Lambda([this]() { return SC(ClassColor); })
							.Padding(FMargin(12.f, 3.f))
							[
								SNew(STextBlock)
								.Text_Lambda([this]() { return ClassText; })
								.Font(ApexUI::FontEx(EApexFont::Display, 20, 80))
								.ColorAndOpacity(SC(FLinearColor(0.01f, 0.01f, 0.04f)))
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(10.f, 0.f, 0.f, 0.f))
						[
							SNew(SBorder)
							.BorderImage(ApexUI::SmallRoundedBrush())
							.BorderBackgroundColor_Lambda([this]() { return SC(bOwned ? ApexUI::WithAlpha(ApexUI::Success, 0.22f) : ApexUI::WithAlpha(ApexUI::Danger, 0.25f)); })
							.Padding(FMargin(12.f, 3.f))
							[
								SNew(STextBlock)
								.Text_Lambda([this]() { return OwnedText; })
								.Font(ApexUI::FontEx(EApexFont::Display, 20, 80))
								.ColorAndOpacity_Lambda([this]() { return SC(bOwned ? ApexUI::Success : ApexUI::Danger); })
							]
						]
					]
					// Stat bars
					+ SVerticalBox::Slot().AutoHeight()
					[
						Stats
					]
					// Row 1: paint swatches
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 24.f, 0.f, 8.f))
					[
						MakeRow(RowPaint,
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 6.f))
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(1.f)
								[
									SNew(STextBlock)
									.Text(LOCTEXT("PaintLabel", "PAINT"))
									.Font(ApexUI::FontEx(EApexFont::Bold, 14, 300))
									.ColorAndOpacity_Lambda([this]() { return RowText(RowPaint); })
								]
								+ SHorizontalBox::Slot().AutoWidth()
								[
									SNew(STextBlock)
									.Text_Lambda([this]() { return PaintNote; })
									.Font(ApexUI::FontEx(EApexFont::Bold, 13, 160))
									.ColorAndOpacity(SC(ApexUI::White))
								]
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SAssignNew(SwatchRow, SHorizontalBox)
							],
							0.f, 640.f)
					]
					// Row 2: action
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.f))
					[
						MakeRow(RowAction,
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
							[
								SAssignNew(ActionBlock, STextBlock)
								.Text_Lambda([this]() { return ActionText; })
								// A price ("LOCKED  8,000 CR") runs longer than SELECT: a smaller size keeps it clear of the note.
								.Font_Lambda([this]() { return bOwned ? ApexUI::FontEx(EApexFont::Display, 42, 40) : ApexUI::FontEx(EApexFont::Display, PLATFORM_IOS ? 29 : 32, 30); })
								.ColorAndOpacity_Lambda([this]() { return SC(ActionColor); })
								.ShadowOffset(FVector2D(0.f, 3.f))
								.ShadowColorAndOpacity(ApexUI::Shadow)
								.RenderTransform(ApexUI::Skew(10.f))
								.RenderTransformPivot(FVector2D(0.f, 1.f))
							]
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(16.f, 0.f, 0.f, 0.f))
							[
								SNew(STextBlock)
								.Text_Lambda([this]() { return ActionSub; })
								.Font(ApexUI::FontEx(EApexFont::Bold, 14, 200))
								.ColorAndOpacity_Lambda([this]() { return SC(ActionSubColor); })
							],
							PLATFORM_IOS ? 160.f : 80.f, 640.f)
					]
					// Status flash ("UNLOCKED!", "NOT ENOUGH CREDITS")
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(24.f, 10.f, 0.f, 0.f))
					[
						SAssignNew(StatusBlock, STextBlock)
						.Text_Lambda([this]() { return StatusText; })
						.Font(PLATFORM_IOS ? ApexUI::FontEx(EApexFont::Display, 22, 10) : ApexUI::FontEx(EApexFont::Display, 24, 120))
						.ColorAndOpacity_Lambda([this]() { return SC(ApexUI::WithAlpha(StatusColor, FMath::Clamp(StatusTime / 0.4f, 0.f, 1.f))); })
					]
				]
			]
		];
	}

	virtual void OnShown() override
	{
		UApexGameInstance* GI = Root->GetGameInstance();
		ViewIndex = GI ? GI->GetSelectedCarIndex() : 0;
		ViewPaint = GI ? GI->GetSelectedPaint() : ApexCatalog::GetCar(ViewIndex).DefaultPaint;
		SwatchIndex = FindSwatch(ViewPaint);
		Selected = RowCar;
		BuyArmedUntil = 0.0;
		StatusTime = 0.f;
		NameAnim = 1.f;
		Refresh();
		Root->PreviewCar(ViewIndex, ViewPaint);
	}

	virtual bool HandleNav(EApexNav Nav) override
	{
		switch (Nav)
		{
		case EApexNav::Up:   return MoveSelection(-1);
		case EApexNav::Down: return MoveSelection(+1);
		case EApexNav::Left:
		case EApexNav::Right:
		{
			const int32 Dir = (Nav == EApexNav::Left) ? -1 : 1;
			if (Selected == RowPaint)
			{
				ChangeSwatch(Dir);
			}
			else
			{
				ChangeCar(Dir);
			}
			return true;
		}
		case EApexNav::Confirm:
		case EApexNav::Start:
			if (Selected == RowPaint)
			{
				Root->PlayConfirmSound();
				SetSelected(RowAction, false);
			}
			else
			{
				DoAction();
			}
			return true;
		case EApexNav::Back:
			Root->PlayBackSound();
			Root->GoTo(Root->GetPreviousScreen() == EApexMenuScreen::Campaign ? EApexMenuScreen::Campaign : EApexMenuScreen::Main);
			return true;
		default:
			return false;
		}
	}

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override
	{
		StatusTime = FMath::Max(0.f, StatusTime - InDeltaTime);
		if (bBuyShownArmed != (!bOwned && IsBuyArmed()))
		{
			bBuyShownArmed = false;
			Refresh();
		}
		if (NameAnim < 1.f)
		{
			NameAnim = FMath::Min(1.f, NameAnim + InDeltaTime / 0.28f);
			const float E = ApexUI::EaseOutCubic(NameAnim);
			if (NameBlock.IsValid())
			{
				NameBlock->SetRenderTransformPivot(FVector2D(0.f, 1.f));
				NameBlock->SetRenderTransform(ApexUI::MakeTransform(1.f, 10.f, FVector2D((1.f - E) * (PLATFORM_IOS ? 16.f : 60.f) * NameDir, 0.f)));
				NameBlock->SetRenderOpacity(FMath::Lerp(0.f, 1.f, E));
			}
		}
		else if (NameBlock.IsValid() && !bNameSettled)
		{
			NameBlock->SetRenderTransformPivot(FVector2D(0.f, 1.f));
			NameBlock->SetRenderTransform(ApexUI::Skew(10.f));
			NameBlock->SetRenderOpacity(1.f);
			bNameSettled = true;
		}
		if (StatusBlock.IsValid() && StatusTime > 0.f)
		{
			// Short horizontal shake on errors.
			const float Shake = (bStatusError && StatusTime > 1.2f) ? FMath::Sin(float(Now()) * 70.f) * 6.f * (StatusTime - 1.2f) / 0.4f : 0.f;
			StatusBlock->SetRenderTransform(ApexUI::MakeTransform(1.f, 8.f, FVector2D(Shake, 0.f)));
		}
	}

protected:
	virtual int32 GetNumRows() const override { return NumRows; }

	virtual void OnRowClicked(int32 Index) override
	{
		if (Index == RowAction)
		{
			DoAction();
		}
	}

private:
	// Keep the two controls independent of the name's measured width. On a phone
	// the outer edges of the caption are usable for turning the carousel too.
	TSharedRef<SWidget> CarSelector(const TSharedRef<SWidget>& Caption)
	{
		auto Step = [this](int32 Dir) { SetSelected(RowCar, false); ChangeCar(Dir); };
#if PLATFORM_IOS
		auto Edge = [Step](int32 Dir) -> TSharedRef<SWidget>
		{
			return SNew(SBox).WidthOverride(160.f).MinDesiredHeight(160.f)
			[
				SNew(SButton)
				.ButtonStyle(&ApexUI::InvisibleButtonStyle())
				.IsFocusable(false)
				.ContentPadding(FMargin(10.f, 0.f))
				.HAlign(Dir < 0 ? HAlign_Left : HAlign_Right)
				.VAlign(VAlign_Center)
				.OnClicked_Lambda([Step, Dir]() { Step(Dir); return FReply::Handled(); })
				[
					SNew(STextBlock)
					.Margin(FMargin(0.f, 0.f, 0.f, 18.f))
					.Text(Dir < 0 ? LOCTEXT("ArrowL", "<") : LOCTEXT("ArrowR", ">"))
					.Font(ApexUI::Font(EApexFont::Display, 32))
					.ColorAndOpacity(SC(ApexUI::Cyan))
				]
			];
		};
		return SNew(SOverlay)
			+ SOverlay::Slot().VAlign(VAlign_Center).Padding(FMargin(48.f, 0.f)) [ Caption ]
			+ SOverlay::Slot().HAlign(HAlign_Left) [ Edge(-1) ]
			+ SOverlay::Slot().HAlign(HAlign_Right) [ Edge(+1) ];
#else
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center) [ MakeArrow(true, [Step]() { Step(-1); }) ]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(FMargin(8.f, 0.f)) [ Caption ]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center) [ MakeArrow(false, [Step]() { Step(+1); }) ];
#endif
	}

	bool IsStripCarOwned(int32 Index) const
	{
		const UApexGameInstance* GI = Root->GetGameInstance();
		return GI && GI->IsCarOwned(Index);
	}

	int32 FindSwatch(const FLinearColor& Paint) const
	{
		return ApexCatalog::GetCarPaints(ViewIndex).IndexOfByPredicate([&Paint](const ApexCatalog::FPaintChoice& C) { return C.Base.Equals(Paint, 0.01f); });
	}

	/** The paints of the car on the turntable: its own first, then the shared colours after a small gap. */
	void RebuildSwatches()
	{
		if (!SwatchRow.IsValid() || SwatchCar == ViewIndex)
		{
			return;
		}
		SwatchCar = ViewIndex;
		SwatchRow->ClearChildren();
		const TArray<ApexCatalog::FPaintChoice>& Paints = ApexCatalog::GetCarPaints(ViewIndex);
		const FApexCarImport* Imp = ApexCatalog::FindCarImport(ApexCatalog::GetCar(ViewIndex).ImportId);
		const int32 NumOwn = Imp ? Imp->Paints.Num() : 0;
		const float Side = FMath::Min(36.f, (590.f - 14.f) / float(FMath::Max(1, Paints.Num())) - 5.f);
		for (int32 i = 0; i < Paints.Num(); ++i)
		{
			const FLinearColor Paint = Paints[i].Base;
			SwatchRow->AddSlot().AutoWidth().Padding(FMargin(i == NumOwn && i > 0 ? 14.f : 0.f, 0.f, 5.f, 0.f))
			[
				SNew(SButton)
				.ButtonStyle(&ApexUI::InvisibleButtonStyle())
				.ContentPadding(FMargin(0.f))
				.IsFocusable(false)
				.OnClicked_Lambda([this, i]()
				{
					SetSelected(RowPaint, false);
					SwatchIndex = i;
					Root->PlayMoveSound();
					ApplySwatch();
					return FReply::Handled();
				})
				[
					SNew(SBox).WidthOverride(Side).HeightOverride(36.f)
					[
						SNew(SBorder)
						.BorderImage(ApexUI::SmallRoundedBrush())
						.Padding(FMargin(3.f))
						.BorderBackgroundColor_Lambda([this, i]()
						{
							if (i == SwatchIndex)
							{
								return SC(Selected == RowPaint ? ApexUI::WithAlpha(ApexUI::White, ApexUI::Pulse(Now(), 2.f, 0.7f, 1.f)) : ApexUI::White);
							}
							return SC(FLinearColor(0.06f, 0.08f, 0.16f, 1.f));
						})
						[
							SNew(SBorder)
							.BorderImage(ApexUI::SmallRoundedBrush())
							.BorderBackgroundColor(SC(Paint))
						]
					]
				]
			];
		}
	}

	void ChangeCar(int32 Dir)
	{
		const int32 Num = ApexCatalog::GetCars().Num();
		ViewIndex = (ViewIndex + Dir + Num) % Num;
		BuyArmedUntil = 0.0;
		// Each owned car keeps its own paint; locked cars show their factory colour.
		UApexGameInstance* GI = Root->GetGameInstance();
		ViewPaint = (GI && GI->IsCarOwned(ViewIndex)) ? GI->GetCarPaint(ViewIndex) : ApexCatalog::GetCar(ViewIndex).DefaultPaint;
		SwatchIndex = FindSwatch(ViewPaint);
		NameAnim = 0.f;
		NameDir = float(FMath::Sign(Dir));
		bNameSettled = false;
		StatusTime = 0.f;
		Root->PlayMoveSound();
		Refresh();
		Root->PreviewCar(ViewIndex, ViewPaint);
	}

	void ChangeSwatch(int32 Dir)
	{
		const int32 Num = ApexCatalog::GetCarPaints(ViewIndex).Num();
		if (Num <= 0)
		{
			return;
		}
		SwatchIndex = (SwatchIndex == INDEX_NONE) ? (Dir > 0 ? 0 : Num - 1) : (SwatchIndex + Dir + Num) % Num;
		Root->PlayMoveSound();
		ApplySwatch();
	}

	void ApplySwatch()
	{
		const TArray<ApexCatalog::FPaintChoice>& Paints = ApexCatalog::GetCarPaints(ViewIndex);
		if (!Paints.IsValidIndex(SwatchIndex))
		{
			return;
		}
		ViewPaint = Paints[SwatchIndex].Base;
		// Paint is saved per car for cars you own (without changing your ride); locked cars only preview it, and
		// keep it if you buy them from here.
		UApexGameInstance* GI = Root->GetGameInstance();
		if (GI && GI->IsCarOwned(ViewIndex))
		{
			GI->SetCarPaint(ViewIndex, ViewPaint);
		}
		Refresh();
		Root->PreviewCar(ViewIndex, ViewPaint);
	}

	void ShowStatus(const FText& Text, const FLinearColor& Color, bool bError)
	{
		StatusText = Text;
		StatusColor = Color;
		StatusTime = 1.6f;
		bStatusError = bError;
	}

	bool IsBuyArmed() const { return Now() < BuyArmedUntil; }

	void DoAction()
	{
		UApexGameInstance* GI = Root->GetGameInstance();
		if (!GI)
		{
			return;
		}
		const FApexCarSpec& Car = ApexCatalog::GetCar(ViewIndex);
		const bool bCustomPaint = !ViewPaint.Equals(Car.DefaultPaint, 0.01f);
		if (GI->IsCarOwned(ViewIndex))
		{
			if (GI->GetSelectedCarIndex() == ViewIndex)
			{
				// Already your ride: straight on to the track.
				Root->PlayConfirmSound();
				Root->GoTo(Root->GetPreviousScreen() == EApexMenuScreen::Campaign ? EApexMenuScreen::Campaign : EApexMenuScreen::TrackSelect);
				return;
			}
			GI->SelectCar(ViewIndex);
			Root->PlayConfirmSound();
			ShowStatus(FText::Format(LOCTEXT("SelectedFmt", "{0} READY"), Car.DisplayName), ApexUI::Cyan, false);
		}
		else if (GI->GetCredits() >= Car.Price)
		{
			// Spending asks twice, like quitting.
			if (!IsBuyArmed())
			{
				BuyArmedUntil = Now() + 3.0;
				Root->PlayMoveSound();
			}
			else if (GI->BuyCar(ViewIndex))
			{
				if (bCustomPaint)
				{
					GI->SetCarPaint(ViewIndex, ViewPaint);
				}
				Root->PlayConfirmSound();
				ShowStatus(FText::Format(LOCTEXT("UnlockedFmt", "{0} UNLOCKED!"), Car.DisplayName), ApexUI::Success, false);
			}
			else
			{
				BuyArmedUntil = 0;
				ShowStatus(FText::FromString(GI->SaveNotice()), ApexUI::Danger, true);
			}
		}
		else
		{
			Root->PlayErrorSound();
			ShowStatus(LOCTEXT("NoCredits", "NOT ENOUGH CREDITS. GO WIN SOME."), ApexUI::Danger, true);
		}
		Refresh();
	}

	void Refresh()
	{
		UApexGameInstance* GI = Root->GetGameInstance();
		const TArray<FApexCarSpec>& Cars = ApexCatalog::GetCars();
		const FApexCarSpec Car = GI ? GI->TunedCar(ViewIndex) : ApexCatalog::GetCar(ViewIndex);
		bOwned = GI && GI->IsCarOwned(ViewIndex);
		const int32 SelectedIndex = GI ? GI->GetSelectedCarIndex() : 0;
		const bool bIsSelected = bOwned && SelectedIndex == ViewIndex;
		const int32 Credits = GI ? GI->GetCredits() : 0;

		NameText = Car.DisplayName;
		// Long names ("IRONCLAD BASTION", "KESTREL SPYDER") step the headline down so they fit between the arrows.
		const int32 NameLen = NameText.ToString().Len();
		NameFont = ApexUI::FontEx(EApexFont::Display, FMath::Clamp(660 / FMath::Max(NameLen, 1), 40, 70), 10);
		TagText = Car.Tagline;
		IndexText = FText::Format(LOCTEXT("IndexFmt", "{0} / {1}   ·   {2} OWNED"), FText::AsNumber(ViewIndex + 1), FText::AsNumber(Cars.Num()),
			FText::AsNumber(GI ? GI->GetNumOwnedCars() : 0));
		ClassText = ApexUI::ClassLabel(Car.Class);
		ClassColor = ApexUI::ClassColor(Car.Class);
		ClassBadge = ApexUI::ClassBadgeBrush(Car.Class);
		OwnedText = bOwned ? LOCTEXT("Owned", "OWNED") : LOCTEXT("Locked", "LOCKED");
		RebuildSwatches();
		const TArray<ApexCatalog::FPaintChoice>& Paints = ApexCatalog::GetCarPaints(ViewIndex);
		const FText PaintName = Paints.IsValidIndex(SwatchIndex) ? Paints[SwatchIndex].Name : FText::GetEmpty();
		PaintNote = bOwned ? PaintName : FText::Format(LOCTEXT("PaintPreview", "{0}  ·  COMES WITH THE CAR"), PaintName);

		const FApexCarSpec Mine = GI ? GI->TunedCar(SelectedIndex) : ApexCatalog::GetCar(SelectedIndex);
		const float Values[4] = { ApexUI::StatTopSpeed01(Car), ApexUI::StatAccel01(Car), ApexUI::StatHandling01(Car), ApexUI::StatNitro01(Car) };
		const float MineValues[4] = { ApexUI::StatTopSpeed01(Mine), ApexUI::StatAccel01(Mine), ApexUI::StatHandling01(Mine), ApexUI::StatNitro01(Mine) };
		bShowMarker = SelectedIndex != ViewIndex;
		for (int32 i = 0; i < 4; ++i)
		{
			StatTarget[i] = Values[i];
			StatMarker[i] = MineValues[i];
			StatDelta[i] = bShowMarker ? Values[i] - MineValues[i] : 0.f;
		}

		FNumberFormattingOptions OneDecimal;
		OneDecimal.MinimumFractionalDigits = 1;
		OneDecimal.MaximumFractionalDigits = 1;
		StatValue[0] = FText::Format(LOCTEXT("TopFmt", "{0} KM/H"), FText::AsNumber(FMath::RoundToInt(Car.TopSpeedKmh)));
		StatValue[1] = FText::Format(LOCTEXT("AccelFmt", "{0} S"), FText::AsNumber(Car.Accel0To100, &OneDecimal));
		StatValue[2] = FText::AsNumber(FMath::RoundToInt(Car.Handling * 100.f));
		StatValue[3] = FText::AsNumber(FMath::RoundToInt(Car.Nitro * 100.f));

		FNumberFormattingOptions Signed = OneDecimal;
		Signed.AlwaysSign = true;
		FNumberFormattingOptions SignedInt;
		SignedInt.AlwaysSign = true;
		const int32 WholeDelta[4] = { FMath::RoundToInt(Car.TopSpeedKmh) - FMath::RoundToInt(Mine.TopSpeedKmh), 0,
			FMath::RoundToInt(Car.Handling * 100.f) - FMath::RoundToInt(Mine.Handling * 100.f), FMath::RoundToInt(Car.Nitro * 100.f) - FMath::RoundToInt(Mine.Nitro * 100.f) };
		for (int32 i = 0; i < 4; ++i)
		{
			const float Seconds = Car.Accel0To100 - Mine.Accel0To100;
			const bool bSame = !bShowMarker || (i == 1 ? FMath::Abs(Seconds) < 0.05f : WholeDelta[i] == 0);
			StatDeltaText[i] = bSame ? FText::GetEmpty() : (i == 1 ? FText::AsNumber(Seconds, &Signed) : FText::AsNumber(WholeDelta[i], &SignedInt));
		}

		if (bOwned)
		{
			if (bIsSelected)
			{
				ActionText = LOCTEXT("ActSelected", "SELECTED");
				ActionSub = Root->GetPreviousScreen() == EApexMenuScreen::Campaign ?
					LOCTEXT("ActTourSub", "BACK TO CAMPAIGN") : LOCTEXT("ActSelectedSub", "CHOOSE A TRACK");
				ActionColor = ApexUI::Success;
				ActionSubColor = ApexUI::TextDim;
			}
			else
			{
				ActionText = LOCTEXT("ActSelect", "SELECT");
				ActionSub = LOCTEXT("ActSelectSub", "MAKE THIS YOUR RIDE");
				ActionColor = ApexUI::Cyan;
				ActionSubColor = ApexUI::TextDim;
			}
		}
		else if (Credits >= Car.Price)
		{
			bBuyShownArmed = IsBuyArmed();
			ActionText = FText::Format(LOCTEXT("ActBuy", "BUY  {0}"), ApexUI::FormatCredits(Car.Price));
			ActionSub = bBuyShownArmed ? LOCTEXT("ActBuyArmed", "PRESS AGAIN TO BUY") : FText::Format(LOCTEXT("ActBuySub", "LEAVES {0}"), ApexUI::FormatCredits(Credits - Car.Price));
			ActionColor = bBuyShownArmed ? ApexUI::White : ApexUI::Magenta;
			ActionSubColor = ApexUI::Gold;
		}
		else
		{
			ActionText = FText::Format(LOCTEXT("ActLocked", "LOCKED  {0}"), ApexUI::FormatCredits(Car.Price));
			ActionSub = FText::Format(LOCTEXT("ActNeed", "NEED {0} MORE"), ApexUI::FormatNumber(Car.Price - Credits));
			ActionColor = ApexUI::TextFaint;
			ActionSubColor = ApexUI::Danger;
		}
	}

	int32 ViewIndex = 0;
	int32 SwatchIndex = INDEX_NONE;
	FLinearColor ViewPaint = FLinearColor::White;
	bool bOwned = false;

	float StatTarget[4] = { 0.f, 0.f, 0.f, 0.f };
	float StatMarker[4] = { 0.f, 0.f, 0.f, 0.f };
	float StatDelta[4] = { 0.f, 0.f, 0.f, 0.f };
	bool bShowMarker = false;
	FText StatValue[4];
	FText StatDeltaText[4];

	FText NameText;
	FText TagText;
	FText IndexText;
	FText ClassText;
	FLinearColor ClassColor = ApexUI::Cyan;
	const FSlateBrush* ClassBadge = nullptr;
	bool bHasStrip = false;
	FSlateFontInfo NameFont = ApexUI::FontEx(EApexFont::Display, 70, 10);
	float NameLineHeight = 0.f;
	FText OwnedText;
	FText PaintNote;
	FText ActionText;
	FText ActionSub;
	FLinearColor ActionColor = ApexUI::White;
	FLinearColor ActionSubColor = ApexUI::TextDim;

	FText StatusText;
	FLinearColor StatusColor = ApexUI::White;
	float StatusTime = 0.f;
	bool bStatusError = false;

	TSharedPtr<STextBlock> NameBlock;
	TSharedPtr<STextBlock> StatusBlock;
	TSharedPtr<STextBlock> ActionBlock;
	TSharedPtr<SHorizontalBox> SwatchRow;
	int32 SwatchCar = INDEX_NONE;
	double BuyArmedUntil = 0.0;
	bool bBuyShownArmed = false;
	float NameAnim = 1.f;
	float NameDir = 1.f;
	bool bNameSettled = false;
};

// =================================================================================================
// Track select
// =================================================================================================

class SApexTrackScreen : public SApexMenuScreen
{
public:
	SLATE_BEGIN_ARGS(SApexTrackScreen)
		: _Root(nullptr)
	{}
		SLATE_ARGUMENT(SApexMenuRoot*, Root)
	SLATE_END_ARGS()

	enum ERow { RowTrack = 0, RowLaps = 1, RowOpponents = 2, RowTraffic = 3, RowStart = 4, NumRows = 5 };
	static constexpr int32 MaxCards = 8;
	static constexpr int32 MinLaps = 1;
	static constexpr int32 MaxLaps = 6;
	static constexpr float ColumnWidth = 640.f;

	void Construct(const FArguments& InArgs)
	{
		Root = InArgs._Root;
		Hints = {
			{ LOCTEXT("KeyLR", "← →"), LOCTEXT("PadLR", "← →"), LOCTEXT("ActTrack", "TRACK") },
			{ LOCTEXT("KeyUD", "↑ ↓"), LOCTEXT("PadUD", "↑ ↓"), LOCTEXT("ActSetup", "RACE SETUP") },
			{ LOCTEXT("KeyOk", "ENTER"), LOCTEXT("PadOk", "A"), LOCTEXT("ActStart", "START RACE") },
			{ LOCTEXT("KeyBack", "ESC"), LOCTEXT("PadBack", "B"), LOCTEXT("ActBack", "BACK") } };

		const TArray<FApexTrackInfo>& Tracks = ApexCatalog::GetTracks();
		NumCards = FMath::Min(Tracks.Num(), MaxCards);

		// Track strip, bottom right, like the car strip in the garage.
		TSharedRef<SHorizontalBox> Cards = SNew(SHorizontalBox);
		for (int32 i = 0; i < NumCards; ++i)
		{
			const FApexTrackInfo& Info = Tracks[i];
			const FLinearColor Theme = Info.ThemeColor;
			TSharedPtr<SApexTrackPicture> Thumb;
			SAssignNew(Thumb, SApexTrackPicture).Track(Info.Id).Thumb(true).Slideshow(false).Clipping(EWidgetClipping::ClipToBounds)
				.Tint_Lambda([this, i]() { return i == TrackIndex ? FLinearColor::White : FLinearColor(0.42f, 0.44f, 0.5f); });
			Cards->AddSlot().AutoWidth().Padding(FMargin(12.f, 0.f, 0.f, 0.f))
			[
				SNew(SButton)
				.ButtonStyle(&ApexUI::InvisibleButtonStyle())
				.ContentPadding(FMargin(0.f))
				.IsFocusable(false)
				.OnClicked_Lambda([this, i]()
				{
					SetSelected(RowTrack, false);
					if (TrackIndex != i)
					{
						TrackIndex = i;
						ApplyTrack(true);
					}
					return FReply::Handled();
				})
				[
					SNew(SBox)
					.WidthOverride(232.f)
					.HeightOverride(131.f)
					[
						SNew(SBorder)
						.BorderImage(ApexUI::SmallRoundedBrush())
						.Padding(FMargin(3.f))
						.BorderBackgroundColor_Lambda([this, i, Theme]()
						{
							if (i == TrackIndex)
							{
								return SC(ApexUI::WithAlpha(Theme, Selected == RowTrack ? ApexUI::Pulse(Now(), 1.4f, 0.75f, 1.f) : 0.8f));
							}
							return SC(FLinearColor(0.02f, 0.035f, 0.09f, 0.9f));
						})
						[
							SNew(SOverlay)
							+ SOverlay::Slot() [ SNew(SImage).Image(ApexUI::WhiteBrush()).ColorAndOpacity(SC(FLinearColor(0.004f, 0.008f, 0.03f, 1.f))) ]
							+ SOverlay::Slot() [ Thumb.ToSharedRef() ]
							+ SOverlay::Slot().VAlign(VAlign_Bottom)
							[
								SNew(SBorder)
								.BorderImage(ApexUI::WhiteBrush())
								.BorderBackgroundColor(SC(FLinearColor(0.002f, 0.004f, 0.02f, 0.78f)))
								.Padding(FMargin(12.f, 5.f))
								[
									SNew(STextBlock)
									.Text(Info.DisplayName)
									.Font(ApexUI::FontEx(EApexFont::Display, 18, 60))
									.ColorAndOpacity_Lambda([this, i]() { return SC(i == TrackIndex ? ApexUI::White : ApexUI::TextDim); })
								]
							]
						]
					]
				]
			];
		}

		TSharedRef<SHorizontalBox> Pips = SNew(SHorizontalBox);
		for (int32 p = 0; p < 5; ++p)
		{
			Pips->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 5.f, 0.f))
			[
				SNew(SBox).WidthOverride(16.f).HeightOverride(16.f)
				[
					SNew(SImage)
					.Image(ApexUI::SmallRoundedBrush())
					.ColorAndOpacity_Lambda([this, p]() { return SC(p < Difficulty ? ThemeColor : FLinearColor(0.09f, 0.12f, 0.2f, 0.9f)); })
				]
			];
		}

		auto Fact = [this](const FText& Label, TAttribute<FText> Value, TAttribute<FSlateColor> Color) -> TSharedRef<SWidget>
		{
			return SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock).Text(Label).Font(ApexUI::FontEx(EApexFont::Bold, 12, 200)).ColorAndOpacity(SC(ApexUI::TextDim))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock).Text(Value).Font(ApexUI::FontEx(EApexFont::Display, 30, 10)).ColorAndOpacity(Color)
				];
		};
		const TAttribute<FSlateColor> PlainWhite(SC(ApexUI::White));

		TSharedRef<SWidget> Facts = SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f) [ Fact(LOCTEXT("FactLength", "LAP LENGTH"), TAttribute<FText>::CreateLambda([this]() { return LengthText; }), PlainWhite) ]
				+ SHorizontalBox::Slot().FillWidth(1.f) [ Fact(LOCTEXT("FactClimb", "CLIMB"), TAttribute<FText>::CreateLambda([this]() { return ClimbText; }), PlainWhite) ]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f) [ Fact(LOCTEXT("FactJumps", "JUMPS"), TAttribute<FText>::CreateLambda([this]() { return JumpsText; }), PlainWhite) ]
				+ SHorizontalBox::Slot().FillWidth(1.f) [ Fact(LOCTEXT("FactShortcuts", "SHORTCUTS"), TAttribute<FText>::CreateLambda([this]() { return ShortcutsText; }), PlainWhite) ]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock).Text(LOCTEXT("FactDifficulty", "DIFFICULTY")).Font(ApexUI::FontEx(EApexFont::Bold, 12, 200)).ColorAndOpacity(SC(ApexUI::TextDim))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center) [ Pips ]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(8.f, 0.f, 0.f, 0.f))
					[
						SNew(STextBlock).Text_Lambda([this]() { return DifficultyText; }).Font(ApexUI::FontEx(EApexFont::Display, 24, 30)).ColorAndOpacity(SC(ApexUI::White))
					]
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
			[
				Fact(LOCTEXT("BestLap", "BEST LAP"), TAttribute<FText>::CreateLambda([this]() { return BestLapText; }),
					TAttribute<FSlateColor>::CreateLambda([this]() { return SC(bHasBest ? ApexUI::Gold : ApexUI::TextDim); }))
			];

		ChildSlot
		[
			SNew(SOverlay)
			+ SOverlay::Slot()
			.HAlign(HAlign_Right)
			.VAlign(VAlign_Top)
			.Padding(FMargin(0.f, 120.f, 56.f, 0.f))   // over the sky: the car and the road of the picture stay free
			[
				Cards
			]
			+ SOverlay::Slot()
			.HAlign(HAlign_Left)
			.VAlign(VAlign_Top)
			.Padding(FMargin(96.f, 106.f, 0.f, 0.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth() [ MakeKicker(LOCTEXT("TrackKicker", "SELECT TRACK"), ApexUI::Magenta) ]
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(34.f, 0.f, 0.f, 0.f))
					[
						SNew(STextBlock)
						.Text_Lambda([this]() { return SettingText; })
						.Font(ApexUI::FontEx(EApexFont::Bold, 14, 220))
						.ColorAndOpacity_Lambda([this]() { return SC(ThemeColor); })
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 2.f))
				[
					SAssignNew(NameBlock, STextBlock)
					.Text_Lambda([this]() { return NameText; })
					.Font(ApexUI::FontEx(EApexFont::Display, 84, 10))
					.ColorAndOpacity(SC(ApexUI::White))
					.ShadowOffset(FVector2D(0.f, 4.f))
					.ShadowColorAndOpacity(ApexUI::Shadow)
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left)
				[
					SNew(SBox).WidthOverride(ColumnWidth).MinDesiredHeight(48.f)
					[
						SNew(STextBlock)
						.Text_Lambda([this]() { return DescText; })
						.Font(ApexUI::Font(EApexFont::Regular, 16))
						.ColorAndOpacity(SC(FLinearColor(0.72f, 0.78f, 0.9f)))
						.AutoWrapText(true)
					]
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left).Padding(FMargin(0.f, 18.f, 0.f, 20.f))
				[
					SNew(SBox).WidthOverride(ColumnWidth)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
						[
							SAssignNew(RouteMap, SApexRouteMap).MapSize(FVector2D(330.f, 252.f))
						]
						+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(FMargin(34.f, 0.f, 0.f, 0.f))
						[
							Facts
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left).Padding(FMargin(0.f, 3.f))
				[
					MakeRow(RowLaps, MakeSelectorContent(RowLaps, LOCTEXT("Laps", "LAPS"),
						TAttribute<FText>::CreateLambda([this]() { return LapsText; }),
						[this](int32 Dir) { StepLaps(Dir); }), 52.f, ColumnWidth)
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left).Padding(FMargin(0.f, 3.f))
				[
					MakeRow(RowOpponents, MakeSelectorContent(RowOpponents, LOCTEXT("Opponents", "OPPONENTS"),
						TAttribute<FText>::CreateLambda([this]() { return OpponentsText; }),
						[this](int32 Dir) { StepOpponents(Dir); }), 52.f, ColumnWidth)
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left).Padding(FMargin(0.f, 3.f))
				[
					MakeRow(RowTraffic, MakeSelectorContent(RowTraffic, LOCTEXT("Traffic", "TRAFFIC"),
						TAttribute<FText>::CreateLambda([this]() { return TrafficText; }),
						[this](int32 Dir) { ToggleTraffic(); }), 52.f, ColumnWidth)
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left).Padding(FMargin(0.f, 10.f, 0.f, 0.f))
				[
					SNew(SOverlay)
					+ SOverlay::Slot()
					[
						// The one loud thing on the screen.
						SNew(SBorder)
						.BorderImage(ApexUI::RoundedBrush())
						.BorderBackgroundColor_Lambda([this]()
						{
							const float A = Selected == RowStart ? ApexUI::Pulse(Now(), 1.4f, 0.85f, 1.f) : 0.72f;
							return SC(FLinearColor(0.78f * A, 0.03f * A, 0.42f * A, 0.96f));
						})
					]
					+ SOverlay::Slot()
					[
						MakeRow(RowStart,
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
							[
								SNew(STextBlock)
								.Text_Lambda([this]() { return StartText; })
								.Font(ApexUI::FontEx(EApexFont::Display, 52, 40))
								.ColorAndOpacity(SC(ApexUI::White))
								.RenderTransform(ApexUI::Skew(10.f))
								.RenderTransformPivot(FVector2D(0.f, 1.f))
							]
							+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).HAlign(HAlign_Right)
							[
								SNew(SVerticalBox)
								+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
								[
									SNew(STextBlock)
									.Text_Lambda([this]() { return RideText; })
									.Font(ApexUI::FontEx(EApexFont::Display, 24, 30))
									.ColorAndOpacity(SC(ApexUI::White))
								]
								+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
								[
									SNew(STextBlock)
									.Text_Lambda([this]() { return SummaryText; })
									.Font(ApexUI::FontEx(EApexFont::Bold, 12, 140))
									.ColorAndOpacity(SC(FLinearColor(1.f, 0.8f, 0.92f)))
								]
							]
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(14.f, 0.f, 0.f, 0.f))
							[
								SNew(SBox)
								.WidthOverride(116.f)
								.HeightOverride(76.f)
								.Visibility_Lambda([this]() { return CarIcon ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
								[
									SNew(SImage).Image_Lambda([this]() { return CarIcon ? CarIcon : ApexUI::NoBrush(); })
								]
							],
							92.f, ColumnWidth)
					]
				]
			]
		];
	}

	virtual void OnShown() override
	{
		UApexGameInstance* GI = Root->GetGameInstance();
		const TArray<FApexTrackInfo>& Tracks = ApexCatalog::GetTracks();
		TrackIndex = 0;
		if (GI)
		{
			const FName Sel = GI->GetSelectedTrack();
			for (int32 i = 0; i < NumCards; ++i)
			{
				if (Tracks[i].Id == Sel)
				{
					TrackIndex = i;
					break;
				}
			}
		}
		Selected = RowTrack;
		bStarting = false;
		const FApexCarSpec& Ride = GI ? GI->GetSelectedCar() : ApexCatalog::GetCar(0);
		CarIcon = ApexUI::CarArtBrush(Ride, EApexCarArt::Icon);
		RideText = Ride.DisplayName;
		ApplyTrack(false);
	}

	virtual bool HandleNav(EApexNav Nav) override
	{
		switch (Nav)
		{
		case EApexNav::Up:   return MoveSelection(-1);
		case EApexNav::Down: return MoveSelection(+1);
		case EApexNav::Left:
		case EApexNav::Right:
		{
			const int32 Dir = (Nav == EApexNav::Left) ? -1 : 1;
			switch (Selected)
			{
			case RowLaps:      StepLaps(Dir); break;
			case RowOpponents: StepOpponents(Dir); break;
			case RowTraffic:   ToggleTraffic(); break;
			default:
				// On the track itself and on START: the next track.
				if (NumCards > 1)
				{
					TrackIndex = (TrackIndex + Dir + NumCards) % NumCards;
					ApplyTrack(true);
				}
				break;
			}
			return true;
		}
		case EApexNav::Confirm:
		case EApexNav::Start:
			StartRace();   // from every row: what you see is what you race
			return true;
		case EApexNav::Back:
			Root->PlayBackSound();
			Root->GoBack();
			return true;
		default:
			return false;
		}
	}

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override
	{
		if (NameAnim < 1.f || !bNameSettled)
		{
			NameAnim = FMath::Min(1.f, NameAnim + InDeltaTime / 0.3f);
			bNameSettled = NameAnim >= 1.f;
			const float E = ApexUI::EaseOutCubic(NameAnim);
			if (NameBlock.IsValid())
			{
				NameBlock->SetRenderTransformPivot(FVector2D(0.f, 1.f));
				NameBlock->SetRenderTransform(ApexUI::MakeTransform(1.f, 10.f, FVector2D((1.f - E) * 60.f, 0.f)));
				NameBlock->SetRenderOpacity(E);
			}
		}
	}

protected:
	virtual int32 GetNumRows() const override { return NumRows; }

	virtual void OnRowClicked(int32 Index) override
	{
		if (Index == RowStart)
		{
			StartRace();
		}
		else if (Index == RowTraffic)
		{
			ToggleTraffic();
		}
	}

private:
	void ApplyTrack(bool bUserChange)
	{
		UApexGameInstance* GI = Root->GetGameInstance();
		const TArray<FApexTrackInfo>& Tracks = ApexCatalog::GetTracks();
		if (!Tracks.IsValidIndex(TrackIndex))
		{
			return;
		}
		const FApexTrackInfo& Info = Tracks[TrackIndex];
		if (GI && bUserChange)
		{
			GI->SelectTrack(Info.Id);
			GI->LapOverride = GI->GetSavedLapOverride(Info.Id);  // laps you last raced there, else its default
			Root->PlayMoveSound();
		}
		Root->ShowTrackPicture(Info.Id);

		const ApexCatalog::FTrackCard& Card = ApexCatalog::GetTrackCard(Info.Id);
		const FApexTrackPlan& Plan = ApexTrackShow::GetPlan(Info.Id);
		NameText = Info.DisplayName;
		DescText = Info.Description;
		SettingText = Card.Setting;
		ThemeColor = Info.ThemeColor;
		Difficulty = Card.Difficulty;
		DifficultyText = Card.DifficultyText;
		FNumberFormattingOptions OneDecimal;
		OneDecimal.MinimumFractionalDigits = 1;
		OneDecimal.MaximumFractionalDigits = 1;
		LengthText = FText::Format(LOCTEXT("LengthFmt", "{0} KM"), FText::AsNumber(Plan.LengthM / 1000.f, &OneDecimal));
		ClimbText = FText::Format(LOCTEXT("ClimbFmt", "{0} M"), FText::AsNumber(FMath::RoundToInt(Plan.ClimbM)));
		JumpsText = FText::AsNumber(Plan.NumJumps);
		ShortcutsText = FText::AsNumber(Plan.NumShortcuts);
		const float Best = GI ? GI->GetBestLap(Info.Id) : 0.f;
		bHasBest = Best > 0.f;
		BestLapText = bHasBest ? ApexUI::FormatRaceTime(Best) : LOCTEXT("NoBest", "NO TIME YET");
		if (RouteMap.IsValid())
		{
			RouteMap->SetTrack(Info.Id);
		}
		NameAnim = 0.f;
		bNameSettled = false;
		RefreshOptions();
	}

	void StepLaps(int32 Dir)
	{
		UApexGameInstance* GI = Root->GetGameInstance();
		if (!GI)
		{
			return;
		}
		const int32 Laps = FMath::Clamp(GI->GetLapCount() + Dir, MinLaps, MaxLaps);
		if (Laps != GI->GetLapCount())
		{
			GI->LapOverride = Laps;
			Root->PlayMoveSound();
		}
		RefreshOptions();
	}

	void StepOpponents(int32 Dir)
	{
		UApexGameInstance* GI = Root->GetGameInstance();
		if (!GI)
		{
			return;
		}
		static const int32 Options[] = { 3, 5, 7 };
		int32 Current = 2;
		for (int32 i = 0; i < 3; ++i)
		{
			if (Options[i] == GI->NumOpponents)
			{
				Current = i;
			}
		}
		Current = (Current + Dir + 3) % 3;
		GI->NumOpponents = Options[Current];
		Root->PlayMoveSound();
		RefreshOptions();
	}

	void ToggleTraffic()
	{
		UApexGameInstance* GI = Root->GetGameInstance();
		if (!GI)
		{
			return;
		}
		GI->bTrafficEnabled = !GI->bTrafficEnabled;
		Root->PlayMoveSound();
		RefreshOptions();
	}

	void RefreshOptions()
	{
		UApexGameInstance* GI = Root->GetGameInstance();
		const int32 Laps = GI ? GI->GetLapCount() : 3;
		const int32 Opp = GI ? GI->NumOpponents : 7;
		const bool bTraffic = GI ? GI->bTrafficEnabled : true;
		LapsText = FText::AsNumber(Laps);
		OpponentsText = FText::AsNumber(Opp);
		TrafficText = bTraffic ? LOCTEXT("On", "ON") : LOCTEXT("Off", "OFF");
		StartText = bStarting ? LOCTEXT("Loading", "LOADING") : LOCTEXT("Start", "START");
		SummaryText = FText::Format(LOCTEXT("SummaryFmt", "{0}  ·  {1} RACERS"), ApexUI::Laps(Laps), FText::AsNumber(Opp + 1));
	}

	void StartRace()
	{
		if (bStarting)
		{
			return;
		}
		UApexGameInstance* GI = Root->GetGameInstance();
		if (!GI)
		{
			Root->PlayErrorSound();
			return;
		}
		const TArray<FApexTrackInfo>& Tracks = ApexCatalog::GetTracks();
		if (Tracks.IsValidIndex(TrackIndex))
		{
			GI->SelectTrack(Tracks[TrackIndex].Id);
		}
		bStarting = true;
		RefreshOptions();
		Root->PlayConfirmSound();
		Root->BeginRaceLaunch();
	}

	int32 NumCards = 0;
	int32 TrackIndex = 0;
	bool bStarting = false;
	bool bHasBest = false;
	int32 Difficulty = 1;
	FLinearColor ThemeColor = ApexUI::Cyan;
	FText NameText, DescText, SettingText, DifficultyText;
	FText LengthText, ClimbText, JumpsText, ShortcutsText, BestLapText;
	FText LapsText, OpponentsText, TrafficText, StartText, SummaryText, RideText;
	TSharedPtr<SApexRouteMap> RouteMap;
	TSharedPtr<STextBlock> NameBlock;
	float NameAnim = 1.f;
	bool bNameSettled = false;
	const FSlateBrush* CarIcon = nullptr;
};

// =================================================================================================
// Settings
// =================================================================================================

class SApexSettingsScreen : public SApexMenuScreen
{
public:
	SLATE_BEGIN_ARGS(SApexSettingsScreen)
		: _Root(nullptr)
	{}
		SLATE_ARGUMENT(SApexMenuRoot*, Root)
	SLATE_END_ARGS()

#if PLATFORM_IOS
	enum ERow { RowVolume, RowMusic, RowQuality, RowBlur, RowRumble, RowSteer, RowSensitivity, NumRows };
#else
	enum ERow { RowVolume = 0, RowMusic = 1, RowQuality = 2, RowDetail = 3, RowBlur = 4, RowRate = 5, RowFullscreen = 6, RowRumble = 7, RowBack = 8, NumRows = 9 };
#endif

	void Construct(const FArguments& InArgs)
	{
		Root = InArgs._Root;
		Hints = { { LOCTEXT("KeyUD", "↑ ↓"), LOCTEXT("PadUD", "↑ ↓"), LOCTEXT("ActSetting", "SETTING") },
			{ LOCTEXT("KeyLR", "← →"), LOCTEXT("PadLR", "← →"), LOCTEXT("ActChange", "CHANGE") },
			{ LOCTEXT("KeyBack", "ESC"), LOCTEXT("PadBack", "B"), LOCTEXT("ActBack", "BACK") } };

#if PLATFORM_IOS
		auto Choice = [this](int32 Row, const FText& Name, TArray<FText> Names, TFunction<int32()> Active, TFunction<void(int32)> Change)
		{
			TSharedRef<SHorizontalBox> Chips = SNew(SHorizontalBox);
			for (int32 I = 0; I < Names.Num(); ++I)
			{
				Chips->AddSlot().FillWidth(1.f).Padding(4.f, 0.f)
				[
					MakeChip(Names[I], [Active,I]() { return Active()==I; }, [this,Row,I,Change]()
					{
						SetSelected(Row, false);
						Change(I);
					})
				];
			}
			return MakeRow(Row, SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(.35f).VAlign(VAlign_Center)
				[
					SNew(STextBlock).Text(Name).Font(ApexUI::Font(EApexFont::Bold, 26))
					.ColorAndOpacity_Lambda([this,Row]() { return RowText(Row); })
				]
				+ SHorizontalBox::Slot().FillWidth(.65f)[ SNew(SBox).HeightOverride(116.f)[ Chips ] ], 132.f, 820.f);
		};
		const TArray<FText> Toggle = { LOCTEXT("Off", "OFF"), LOCTEXT("On", "ON") };
		ChildSlot
		[
			SNew(SOverlay)
			+ SOverlay::Slot().Padding(FMargin(0,80,0,0))
			[
				SNew(SBorder).BorderImage(ApexUI::WhiteBrush()).BorderBackgroundColor(ApexUI::PanelNavy)
				.Padding(FMargin(92.f, 58.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().Padding(0,0,0,22)
						[ MakeHeader(LOCTEXT("DriveKicker","NITRO RIFT"), LOCTEXT("DriveSettings","CONTROLS")) ]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,6)
						[
							Choice(RowSteer, LOCTEXT("Steering","STEERING"), {LOCTEXT("Tap","TAP"), LOCTEXT("Tilt","TILT")},
								[this]() { return int32(bTilt); }, [this](int32 V) { SetSteering(V!=0, Sensitivity); })
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,6)
						[
							Choice(RowSensitivity, LOCTEXT("TiltResponse","TILT RESPONSE"), {LOCTEXT("QLow","LOW"), LOCTEXT("QMed","MED"), LOCTEXT("QHigh","HIGH")},
								[this]() { return Sensitivity; }, [this](int32 V) { SetSteering(bTilt, V); })
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,32,0,16)
						[
							SNew(STextBlock).Text(LOCTEXT("AutoGas","AUTO ACCELERATION")).ColorAndOpacity(ApexUI::Cyan)
							.Font(ApexUI::FontEx(EApexFont::Bold,24,140))
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(STextBlock).WrapTextAt(800.f).LineHeightPercentage(1.15f)
							.Font(ApexUI::Font(EApexFont::Regular,28)).ColorAndOpacity(ApexUI::White)
							.Text_Lambda([this]()
							{
								return bTilt
									? LOCTEXT("TiltGuide","Tilt left or right to steer. Hold DRIFT as you turn, or ROLL in the air. Hold NITRO with your right thumb.")
									: LOCTEXT("TapGuide","Hold an arrow to steer. Slide across to switch sides. Turn and hold DRIFT to slide, or ROLL in the air.");
							})
						]
					]
					+ SHorizontalBox::Slot().FillWidth(1.f)[ SNew(SSpacer) ]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().Padding(0,0,0,22)
						[ MakeHeader(LOCTEXT("TuningKicker","PREFERENCES"), LOCTEXT("TuningTitle","SETTINGS")) ]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,6)
						[ MakeVolumeRow(RowVolume, LOCTEXT("Sound","SOUND")) ]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,6)
						[ MakeVolumeRow(RowMusic, LOCTEXT("Music","MUSIC")) ]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,6)
						[
							Choice(RowQuality, LOCTEXT("Graphics","GRAPHICS"), {LOCTEXT("QLow","LOW"),LOCTEXT("QMed","MED"),LOCTEXT("QHigh","HIGH"),LOCTEXT("QEpic","EPIC")},
								[this]() { return Quality; }, [this](int32 V) { SetQuality(V); })
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,6)
						[
							Choice(RowBlur, LOCTEXT("BlurLabel","MOTION BLUR"), Toggle, [this]() { return int32(bMotionBlur); },
								[this](int32 V) { SetMotionBlur(V!=0); })
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,6)
						[
							Choice(RowRumble, LOCTEXT("PadHaptics","PAD RUMBLE"), Toggle, [this]() { return int32(bRumble); },
								[this](int32 V) { SetRumble(V!=0); })
						]
					]
				]
			]
		];
#else
		const FText QualityNames[4] = { LOCTEXT("QLow", "LOW"), LOCTEXT("QMed", "MED"), LOCTEXT("QHigh", "HIGH"), LOCTEXT("QEpic", "EPIC") };
		TSharedRef<SHorizontalBox> QualityChips = SNew(SHorizontalBox);
		for (int32 q = 0; q < 4; ++q)
		{
			QualityChips->AddSlot().AutoWidth().Padding(FMargin(4.f, 0.f))
			[
				MakeChip(QualityNames[q],
					[this, q]() { return Quality == q; },
					[this, q]() { SetSelected(RowQuality, false); SetQuality(q); })
			];
		}

		// 3D resolution: how many pixels the world is drawn with. HUD and menus are always at the display's own pixels.
		const FText DetailNames[4] = { LOCTEXT("DFast", "FAST"), LOCTEXT("DBal", "MEDIUM"), LOCTEXT("DSharp", "SHARP"), LOCTEXT("DUltra", "ULTRA") };
		TSharedRef<SHorizontalBox> DetailChips = SNew(SHorizontalBox);
		if (PLATFORM_IOS) { DetailChips->SetVisibility(EVisibility::Collapsed); }
		for (int32 q = 0; q < 4; ++q)
		{
			DetailChips->AddSlot().AutoWidth().Padding(FMargin(4.f, 0.f))
			[
				MakeChip(DetailNames[q],
					[this, q]() { return Detail == q; },
					[this, q]() { SetSelected(RowDetail, false); SetDetail(q); })
			];
		}
		TSharedRef<SHorizontalBox> BlurChips = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(4.f, 0.f))
			[
				MakeChip(LOCTEXT("On", "ON"), [this]() { return bMotionBlur; }, [this]() { SetSelected(RowBlur, false); SetMotionBlur(true); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(4.f, 0.f))
			[
				MakeChip(LOCTEXT("Off", "OFF"), [this]() { return !bMotionBlur; }, [this]() { SetSelected(RowBlur, false); SetMotionBlur(false); })
			];

		TSharedRef<SHorizontalBox> RumbleChips = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(4.f, 0.f))
			[
				MakeChip(LOCTEXT("On", "ON"), [this]() { return bRumble; }, [this]() { SetSelected(RowRumble, false); SetRumble(true); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(4.f, 0.f))
			[
				MakeChip(LOCTEXT("Off", "OFF"), [this]() { return !bRumble; }, [this]() { SetSelected(RowRumble, false); SetRumble(false); })
			];

		TSharedRef<SHorizontalBox> RateChips = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(4.f, 0.f))
			[
				MakeChip(LOCTEXT("Rate60", "60 FPS"), [this]() { return bCapped; }, [this]() { SetSelected(RowRate, false); SetCapped(true); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(4.f, 0.f))
			[
				MakeChip(LOCTEXT("RateFree", "UNCAPPED"), [this]() { return !bCapped; }, [this]() { SetSelected(RowRate, false); SetCapped(false); })
			];

		TSharedRef<SHorizontalBox> FullscreenChips = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(4.f, 0.f))
			[
				MakeChip(LOCTEXT("On", "ON"), [this]() { return bFullscreen; }, [this]() { SetSelected(RowFullscreen, false); SetFullscreen(true); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(4.f, 0.f))
			[
				MakeChip(LOCTEXT("Off", "OFF"), [this]() { return !bFullscreen; }, [this]() { SetSelected(RowFullscreen, false); SetFullscreen(false); })
			];

		ChildSlot
		[
			SNew(SOverlay)
			+ SOverlay::Slot()
			.HAlign(HAlign_Left)
			.VAlign(VAlign_Top)
			.Padding(FMargin(96.f, 106.f, 0.f, 0.f))
			[
				SNew(SBox)
				.WidthOverride(700.f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						MakeHeader(LOCTEXT("SettingsKicker", "SYSTEM"), LOCTEXT("SettingsTitle", "SETTINGS"))
					]
					// Volumes
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
					[
						MakeVolumeRow(RowVolume, LOCTEXT("MasterVolume", "MASTER VOLUME"))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
					[
						MakeVolumeRow(RowMusic, LOCTEXT("MusicVolume", "MUSIC VOLUME"))
					]
					// Quality
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
					[
						MakeRow(RowQuality,
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
							[
								SNew(STextBlock)
								.Text(LOCTEXT("Quality", "GRAPHICS QUALITY"))
								.Font(ApexUI::FontEx(EApexFont::Bold, 18, 120))
								.ColorAndOpacity_Lambda([this]() { return RowText(RowQuality); })
							]
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
							[
								QualityChips
							],
							64.f, 700.f)
					]
					// 3D resolution
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
					[
						MakeRow(RowDetail,
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
							[
								SNew(SVerticalBox)
								+ SVerticalBox::Slot().AutoHeight()
								[
									SNew(STextBlock)
									.Text(LOCTEXT("Detail", "RESOLUTION"))
									.Font(ApexUI::FontEx(EApexFont::Bold, 18, 120))
									.ColorAndOpacity_Lambda([this]() { return RowText(RowDetail); })
								]
								+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 2.f, 0.f, 0.f))
								[
									SNew(STextBlock)
									.Text_Lambda([this]() { RefreshDetailText(); return DetailText; })
									.Font(ApexUI::FontEx(EApexFont::Regular, 12, 40))
									.ColorAndOpacity(SC(ApexUI::TextDim))
								]
							]
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
							[
								DetailChips
							],
							64.f, 700.f)
					]
					// Motion blur
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
					[
						MakeRow(RowBlur,
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
							[
								SNew(STextBlock)
								.Text(LOCTEXT("MotionBlur", "MOTION BLUR"))
								.Font(ApexUI::FontEx(EApexFont::Bold, 18, 120))
								.ColorAndOpacity_Lambda([this]() { return RowText(RowBlur); })
							]
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
							[
								BlurChips
							],
							64.f, 700.f)
					]
					// Frame rate
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
					[
						MakeRow(RowRate,
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
							[
								SNew(STextBlock)
								.Text(LOCTEXT("FrameRate", "FRAME RATE"))
								.Font(ApexUI::FontEx(EApexFont::Bold, 18, 120))
								.ColorAndOpacity_Lambda([this]() { return RowText(RowRate); })
							]
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
							[
								SNew(SBox).IsEnabled(!PLATFORM_IOS) [ RateChips ]
							],
							64.f, 700.f)
					]
					// Fullscreen
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
					[
						MakeRow(RowFullscreen,
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
							[
								SNew(STextBlock)
								.Text(LOCTEXT("Fullscreen", "FULLSCREEN"))
								.Font(ApexUI::FontEx(EApexFont::Bold, 18, 120))
								.ColorAndOpacity_Lambda([this]() { return RowText(RowFullscreen); })
							]
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
							[
								SNew(SBox).IsEnabled(!PLATFORM_IOS) [ FullscreenChips ]
							],
							64.f, 700.f)
					]
					// Gamepad vibration
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))
					[
						MakeRow(RowRumble,
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
							[
								SNew(STextBlock)
								.Text(LOCTEXT("Rumble", "CONTROLLER RUMBLE"))
								.Font(ApexUI::FontEx(EApexFont::Bold, 18, 120))
								.ColorAndOpacity_Lambda([this]() { return RowText(RowRumble); })
							]
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
							[
								RumbleChips
							],
							64.f, 700.f)
					]
					// Back
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
					[
						MakeRow(RowBack,
							SNew(STextBlock)
							.Text(LOCTEXT("Back", "BACK"))
							.Font(ApexUI::FontEx(EApexFont::Display, 36, 40))
							.ColorAndOpacity_Lambda([this]() { return RowText(RowBack); }),
							64.f, 320.f)
					]
				]
			]
		];
#endif
	}

	virtual void OnShown() override
	{
		UApexGameInstance* GI = Root->GetGameInstance();
		Volumes[RowVolume] = GI ? GI->GetMasterVolume() : 1.f;
		Volumes[RowMusic] = GI ? GI->GetMusicVolume() : 1.f;
		UGameUserSettings* Settings = GEngine ? GEngine->GetGameUserSettings() : nullptr;
		Quality = ApexVideo::GetQuality();
		Detail = int32(ApexVideo::GetMode());
		bMotionBlur = ApexVideo::MotionBlur() > 0.01f;
		bRumble = !GI || GI->IsRumbleOn();
		bCapped = ApexVideo::IsFrameRateCapped();
		// The window's real mode: a -windowed launch (or a mode the saved settings did not get to apply) can differ
		// from the saved setting, and the chips should show what is on screen.
		bFullscreen = PLATFORM_IOS || !Settings || Settings->GetFullscreenMode() != EWindowMode::Windowed;
		if (GEngine && GEngine->GameViewport && GEngine->GameViewport->GetWindow().IsValid())
		{
			bFullscreen = PLATFORM_IOS || GEngine->GameViewport->GetWindow()->GetWindowMode() != EWindowMode::Windowed;
		}
#if PLATFORM_IOS
		bTilt = GI && GI->IsTiltSteering();
		Sensitivity = GI ? GI->GetTiltSensitivity() : 1;
		Selected = RowSteer;
#else
		Selected = RowVolume;
#endif
		RefreshTexts();
	}

	virtual bool HandleNav(EApexNav Nav) override
	{
		switch (Nav)
		{
		case EApexNav::Up:   return MoveSelection(-1);
		case EApexNav::Down: return MoveSelection(+1);
		case EApexNav::Left:
		case EApexNav::Right:
		{
			const int32 Dir = (Nav == EApexNav::Left) ? -1 : 1;
			switch (Selected)
			{
			case RowVolume:
			case RowMusic:      StepVolume(Selected, Dir); break;
			case RowQuality:    SetQuality(FMath::Clamp(Quality + Dir, 0, 3)); break;
			case RowBlur:       SetMotionBlur(!bMotionBlur); break;
#if PLATFORM_IOS
			case RowSteer:       SetSteering(Dir>0, Sensitivity); break;
			case RowSensitivity: SetSteering(bTilt, Sensitivity+Dir); break;
#else
			case RowDetail:     SetDetail(FMath::Clamp(Detail + Dir, 0, 3)); break;
			case RowRate:       SetCapped(!bCapped); break;
			case RowFullscreen: SetFullscreen(!bFullscreen); break;
#endif
			case RowRumble:     SetRumble(!bRumble); break;
			default: break;
			}
			return true;
		}
		case EApexNav::Confirm:
#if PLATFORM_IOS
			if (Selected == RowSteer) { SetSteering(!bTilt, Sensitivity); }
			else if (Selected == RowSensitivity) { SetSteering(bTilt, (Sensitivity+1)%3); }
			else if (Selected == RowQuality) { SetQuality((Quality+1)%4); }
#else
			if (Selected == RowBack)
			{
				Root->PlayBackSound();
				Root->GoTo(EApexMenuScreen::Main);
			}
			else if (Selected == RowFullscreen)
			{
				SetFullscreen(!bFullscreen);
			}
			else if (Selected == RowQuality)
			{
				SetQuality((Quality + 1) % 4);
			}
			else if (Selected == RowDetail)
			{
				SetDetail((Detail + 1) % 4);
			}
			else if (Selected == RowRate)
			{
				SetCapped(!bCapped);
			}
#endif
			else if (Selected == RowBlur)
			{
				SetMotionBlur(!bMotionBlur);
			}
			else if (Selected == RowRumble)
			{
				SetRumble(!bRumble);
			}
			else
			{
				Root->PlayMoveSound();
				SetSelected(Selected + 1, false);
			}
			return true;
		case EApexNav::Back:
		case EApexNav::Start:
			Root->PlayBackSound();
			Root->GoTo(EApexMenuScreen::Main);
			return true;
		default:
			return false;
		}
	}

protected:
	virtual int32 GetNumRows() const override { return NumRows; }

	virtual void OnRowClicked(int32 Index) override
	{
#if PLATFORM_IOS
		if (Index == RowSteer) { SetSteering(!bTilt, Sensitivity); }
		else if (Index == RowSensitivity) { SetSteering(bTilt, (Sensitivity+1)%3); }
		else if (Index == RowBlur) { SetMotionBlur(!bMotionBlur); }
		else if (Index == RowRumble) { SetRumble(!bRumble); }
#else
		if (Index == RowBack)
		{
			Root->PlayBackSound();
			Root->GoTo(EApexMenuScreen::Main);
		}
#endif
	}

private:
#if PLATFORM_IOS
	bool bTilt = false;
	int32 Sensitivity = 1;
	void SetSteering(bool bNewTilt, int32 Level)
	{
		bTilt = bNewTilt;
		Sensitivity = FMath::Clamp(Level, 0, 2);
		if (UApexGameInstance* GI = Root->GetGameInstance()) { GI->SetMobileSteering(bTilt, Sensitivity); }
		Root->PlayConfirmSound();
	}
#endif
	TSharedRef<SWidget> MakeChip(const FText& Label, TFunction<bool()> IsActive, TFunction<void()> OnClick)
	{
		return SNew(SButton)
			.ButtonStyle(&ApexUI::InvisibleButtonStyle())
			.ContentPadding(FMargin(0.f))
			.IsFocusable(false)
			.OnClicked_Lambda([OnClick]() { OnClick(); return FReply::Handled(); })
			[
				SNew(SBorder)
				.BorderImage(ApexUI::SmallRoundedBrush())
				.Padding(PLATFORM_IOS ? FMargin(4.f) : FMargin(14.f, 5.f))
#if PLATFORM_IOS
				.HAlign(HAlign_Center).VAlign(VAlign_Center)
#endif
				.BorderBackgroundColor_Lambda([IsActive]() { return SC(IsActive() ? ApexUI::Cyan : FLinearColor(0.06f, 0.09f, 0.2f, 0.95f)); })
				[
					SNew(STextBlock)
					.Text(Label)
					.Font(ApexUI::FontEx(EApexFont::Display, PLATFORM_IOS ? 26 : 20, PLATFORM_IOS ? 10 : 80))
					.ColorAndOpacity_Lambda([IsActive]() { return SC(IsActive() ? FLinearColor(0.01f, 0.01f, 0.04f) : ApexUI::TextDim); })
				]
			];
	}

	TSharedRef<SWidget> VolumeStep(int32 Row, int32 Dir)
	{
		auto Step = [this,Row,Dir]() { SetSelected(Row, false); StepVolume(Row, Dir); };
#if PLATFORM_IOS
		return SNew(SBox).WidthOverride(116.f).HeightOverride(116.f)
			[ MakeChip(Dir < 0 ? LOCTEXT("LessVolume","−") : LOCTEXT("MoreVolume","+"), [](){ return false; }, Step) ];
#else
		return MakeArrow(Dir < 0, Step);
#endif
	}

	/** One volume: label, minus, bar, percent, plus. */
	TSharedRef<SWidget> MakeVolumeRow(int32 Row, const FText& Label)
	{
		return MakeRow(Row,
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Text(Label)
				.Font(ApexUI::FontEx(EApexFont::Bold, PLATFORM_IOS ? 26 : 18, 120))
				.ColorAndOpacity_Lambda([this, Row]() { return RowText(Row); })
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				VolumeStep(Row, -1)
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SApexStatBar)
				.BarSize(FVector2D(220.f, 14.f))
				.Segments(10)
				.InterpSpeed(18.f)
				.Value_Lambda([this, Row]() { return Volumes[Row]; })
				.Color(ApexUI::Cyan)
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SBox).WidthOverride(90.f).HAlign(HAlign_Right)
				[
					SNew(STextBlock)
					.Text_Lambda([this, Row]() { return VolumeTexts[Row]; })
					.Font(ApexUI::Font(EApexFont::Display, 26))
					.ColorAndOpacity(SC(ApexUI::White))
				]
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				VolumeStep(Row, 1)
			],
			PLATFORM_IOS ? 132.f : 64.f, PLATFORM_IOS ? 820.f : 700.f);
	}

	void StepVolume(int32 Row, int32 Dir)
	{
		float& Volume = Volumes[Row];
		Volume = FMath::Clamp(FMath::RoundToFloat((Volume + 0.1f * float(Dir)) * 10.f) / 10.f, 0.f, 1.f);
		if (UApexGameInstance* GI = Root->GetGameInstance())
		{
			// Stored in the save; the audio system reads these every frame and scales its output.
			switch (Row)
			{
			case RowMusic:   GI->SetMusicVolume(Volume); break;
			default:         GI->SetMasterVolume(Volume); break;
			}
		}
		Root->PlayMoveSound();  // plays at the new volume, so you hear the change
		RefreshTexts();
	}

	void SetQuality(int32 Level)
	{
		Level = FMath::Clamp(Level, 0, 3);
		if (Level == Quality)
		{
			return;
		}
		Quality = Level;
		ApexVideo::SetQuality(Level);
		RefreshTexts();
		Root->PlayConfirmSound();
	}

	void SetDetail(int32 Level)
	{
#if PLATFORM_IOS
		return;
#else
		Level = FMath::Clamp(Level, 0, 3);
		if (Level == Detail)
		{
			return;
		}
		Detail = Level;
		ApexVideo::SetMode(EApexVideoMode(Level));
		RefreshTexts();
		Root->PlayConfirmSound();
#endif
	}

	void SetMotionBlur(bool bOn)
	{
		if (bOn == bMotionBlur)
		{
			return;
		}
		bMotionBlur = bOn;
		ApexVideo::SetMotionBlur(bOn ? 1.f : 0.f);
		Root->PlayConfirmSound();
	}

	void SetRumble(bool bOn)
	{
		if (bOn == bRumble)
		{
			return;
		}
		bRumble = bOn;
		if (UApexGameInstance* GI = Root->GetGameInstance())
		{
			GI->SetRumbleOn(bOn);
		}
		Root->PlayConfirmSound();
	}

	void SetCapped(bool bOn)
	{
#if PLATFORM_IOS
		return;
#else
		if (bOn == bCapped)
		{
			return;
		}
		bCapped = bOn;
		ApexVideo::SetFrameRateCapped(bOn);
		Root->PlayConfirmSound();
#endif
	}

	void SetFullscreen(bool bOn)
	{
#if PLATFORM_IOS
		// UIKit owns its surface: there is no windowed display mode on iOS.
		return;
#else
		if (bOn == bFullscreen)
		{
			return;
		}
		bFullscreen = bOn;
		ApexVideo::SetFullscreen(bOn);
		Root->PlayConfirmSound();
#endif
	}

	void RefreshTexts()
	{
		for (int32 i = 0; i < NumVolumes; ++i)
		{
			VolumeTexts[i] = FText::Format(LOCTEXT("VolumeFmt", "{0}%"), FText::AsNumber(FMath::RoundToInt(Volumes[i] * 100.f)));
		}
		RefreshDetailText();
	}

	/** "1664x1040  >  2992x1870": what the choice means on this display. Follows window changes and dynamic resolution. */
	void RefreshDetailText()
	{
#if PLATFORM_IOS
		DetailText = LOCTEXT("MobileDetail", "AUTO (DEVICE PROFILE)");
		return;
#else
		FIntPoint Render, Output;
		ApexVideo::CurrentSizes(Render, Output);
		if (Render == ShownRender && Output == ShownOutput)
		{
			return;
		}
		ShownRender = Render;
		ShownOutput = Output;
		FNumberFormattingOptions Plain;
		Plain.UseGrouping = false;
		DetailText = FText::Format(LOCTEXT("DetailFmt", "{0}x{1}  >  {2}x{3}"), FText::AsNumber(Render.X, &Plain), FText::AsNumber(Render.Y, &Plain),
			FText::AsNumber(Output.X, &Plain), FText::AsNumber(Output.Y, &Plain));
#endif
	}

	FIntPoint ShownRender = FIntPoint(-1, -1);
	FIntPoint ShownOutput = FIntPoint(-1, -1);
	static constexpr int32 NumVolumes = 2;       // the first rows: master, music
	float Volumes[NumVolumes] = { 1.f, 1.f };
	int32 Quality = 2;
	int32 Detail = 2;
	bool bMotionBlur = false;
	bool bRumble = true;
	bool bCapped = true;
	bool bFullscreen = true;
	FText VolumeTexts[NumVolumes];
	FText DetailText;
};

// =================================================================================================
// SApexMenuRoot
// =================================================================================================

void SApexMenuRoot::Construct(const FArguments& InArgs)
{
	GameInstance = InArgs._GameInstance;
	WorldContext = InArgs._WorldContext;
	OnGaragePreview = InArgs._OnGaragePreview;
	OnScreenChanged = InArgs._OnScreenChanged;
	OnQuitGame = InArgs._OnQuitGame;
	OnClose = InArgs._OnClose;
	bOverlay = OnClose.IsBound();

	TSharedPtr<SApexTitleScreen> Title;
	TSharedPtr<SApexMainScreen> Main;
	TSharedPtr<SApexOnlineScreen> Online;
	TSharedPtr<SApexCareerScreen> Career;
	TSharedPtr<SApexGarageScreen> Garage;
	TSharedPtr<SApexTrackScreen> Track;
	TSharedPtr<SApexSettingsScreen> Settings;

	ChildSlot
	[
		MobileSafeMenu(SNew(SOverlay)
		// Track select: the track's own pictures fill the window (and the showroom behind them is not drawn).
		+ SOverlay::Slot()
		[
			SAssignNew(TrackPicture, SApexTrackPicture)
		]
		+ SOverlay::Slot()
		[
			SNew(SImage)
			.Image(ApexUI::WhiteBrush())
			.ColorAndOpacity(SC(FLinearColor(0.002f, 0.004f, 0.018f, 0.72f)))
			.Visibility(bOverlay ? EVisibility::HitTestInvisible : EVisibility::Collapsed)
		]
		+ SOverlay::Slot()
		[
			SNew(SApexMenuBackdrop).Root(this).Visibility(EVisibility::HitTestInvisible)
		]
		+ SOverlay::Slot()
		[
			SAssignNew(Switcher, SWidgetSwitcher)
			+ SWidgetSwitcher::Slot() [ SAssignNew(Title, SApexTitleScreen).Root(this) ]
			+ SWidgetSwitcher::Slot() [ SAssignNew(Main, SApexMainScreen).Root(this) ]
			+ SWidgetSwitcher::Slot() [ SAssignNew(Garage, SApexGarageScreen).Root(this) ]
			+ SWidgetSwitcher::Slot() [ SAssignNew(Track, SApexTrackScreen).Root(this) ]
			+ SWidgetSwitcher::Slot() [ SAssignNew(Settings, SApexSettingsScreen).Root(this) ]
			+ SWidgetSwitcher::Slot() [ SAssignNew(Online, SApexOnlineScreen).Root(this) ]
			+ SWidgetSwitcher::Slot()
			[
				SNew(SScaleBox).Stretch(EStretch::ScaleToFit).StretchDirection(EStretchDirection::DownOnly)
				[
					SNew(SBox).WidthOverride(1920.f).HeightOverride(1080.f)
					[ SAssignNew(Career, SApexCareerScreen).Root(this) ]
				]
			]
		]
		// Credits chip, top right.
		+ SOverlay::Slot()
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Top)
		.Padding(FMargin(0.f, 34.f, 56.f, 0.f))
		[
			SNew(SBorder)
			.BorderImage(ApexUI::PanelBrush())
			.Padding(FMargin(20.f, 8.f))
			.Visibility_Lambda([this]() { return Current == EApexMenuScreen::Title || bOverlay ? EVisibility::Collapsed : EVisibility::HitTestInvisible; })
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 14.f, 0.f))
				[
					SNew(STextBlock)
					.Text(LOCTEXT("CreditsLabel", "CREDITS"))
					.Font(ApexUI::FontEx(EApexFont::Bold, 13, 300))
					.ColorAndOpacity(SC(ApexUI::TextDim))
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBox)
					.MinDesiredWidth(118.f)
					.HAlign(HAlign_Right)
					[
						SNew(STextBlock)
						.Text_Lambda([this]() { return CreditsText; })
						.Font(ApexUI::Font(EApexFont::Display, 30))
						.ColorAndOpacity_Lambda([this]()
						{
							// Flashes white as the balance rolls to a new value.
							return SC(FLinearColor::LerpUsingHSV(ApexUI::Gold, ApexUI::White, 0.8f * FMath::Clamp(CreditFlashT, 0.f, 1.f)));
						})
					]
				]
			]
		]
		// What the balance just changed by ("-25,000"), under the chip; drifts down and fades.
		+ SOverlay::Slot()
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Top)
		.Padding(FMargin(0.f, 100.f, 76.f, 0.f))
		[
			SNew(STextBlock)
			.Text_Lambda([this]() { return CreditDeltaText; })
			.Font(ApexUI::Font(EApexFont::Display, 24))
			.ColorAndOpacity_Lambda([this]()
			{
				const float A = FMath::Clamp(CreditFlashT, 0.f, 1.f);
				return SC(ApexUI::WithAlpha(CreditDelta >= 0 ? ApexUI::Success : ApexUI::Danger, A));
			})
			.RenderTransform_Lambda([this]()
			{
				return TOptional<FSlateRenderTransform>(ApexUI::MakeTransform(1.f, 0.f, FVector2D(0.f, (1.f - FMath::Clamp(CreditFlashT, 0.f, 1.f)) * 14.f)));
			})
			.Visibility_Lambda([this]() { return CreditFlashT > 0.f && Current != EApexMenuScreen::Title ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
		]
		// Control hints, bottom strip.
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Bottom)
		.Padding(FMargin(96.f, 0.f, 0.f, 16.f))
		[
			SAssignNew(HintBar, SApexHintBar)
		]
		// Keep the online lobby navigable with a mouse as well as a phone.
		+ SOverlay::Slot().HAlign(PLATFORM_IOS ? HAlign_Left : HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(96.f, 0.f, 96.f, 12.f))
		[
			SNew(SButton)
			.ButtonStyle(&ApexUI::InvisibleButtonStyle())
			.ContentPadding(FMargin(0.f)).IsFocusable(false)
			.Visibility_Lambda([this]() { return (!PLATFORM_IOS && Current != EApexMenuScreen::Online && Current != EApexMenuScreen::Campaign) || Current == EApexMenuScreen::Title || Current == EApexMenuScreen::Main || LaunchT >= 0.f ? EVisibility::Collapsed : EVisibility::Visible; })
			.OnClicked_Lambda([this]() { RouteNav(EApexNav::Back); return FReply::Handled(); })
			[
				SNew(SBox).WidthOverride(PLATFORM_IOS ? 240.f : 170.f).HeightOverride(PLATFORM_IOS ? 120.f : 64.f)
				[
					SNew(SBorder).BorderImage(ApexUI::SmallRoundedBrush())
					.HAlign(HAlign_Center).VAlign(VAlign_Center)
					.BorderBackgroundColor(SC(FLinearColor(0.02f, 0.06f, 0.13f, 0.94f)))
					[ SNew(STextBlock).Text(LOCTEXT("TouchBack", "BACK")).Font(ApexUI::Font(EApexFont::Bold, 28)).ColorAndOpacity(SC(ApexUI::White)) ]
				]
			]
		]
		// Race launch: the loading cover (BeginRaceLaunch puts it here).
		+ SOverlay::Slot()
		[
			SAssignNew(CoverSlot, SBox).Visibility(EVisibility::HitTestInvisible)
		]
		)
	];

	Screens.SetNum(int32(EApexMenuScreen::Count));
	Screens[int32(EApexMenuScreen::Title)] = Title;
	Screens[int32(EApexMenuScreen::Main)] = Main;
	Screens[int32(EApexMenuScreen::Garage)] = Garage;
	Screens[int32(EApexMenuScreen::TrackSelect)] = Track;
	Screens[int32(EApexMenuScreen::Settings)] = Settings;
	Screens[int32(EApexMenuScreen::Online)] = Online;
	Screens[int32(EApexMenuScreen::Campaign)] = Career;

	Current = InArgs._InitialScreen;
	if (Current == EApexMenuScreen::Count)
	{
		Current = EApexMenuScreen::Title;
	}
	if (Current == EApexMenuScreen::Online && !FApexOnline::IsAvailable()) { Current = EApexMenuScreen::Main; }
	Previous = Current;
	GActiveScreen = Current;
	Switcher->SetActiveWidgetIndex(int32(Current));
	if (Screens[int32(Current)].IsValid())
	{
		ApexMenu::PointerRests();
		Screens[int32(Current)]->OnShown();
	}
	RefreshHints();
	TransitionT = 0.f;
	if (Current == EApexMenuScreen::TrackSelect)
	{
		TrackPictureT = 1.f;   // straight from a race: the picture is there at once
	}
	if (!bOverlay && CoverSlot.IsValid())
	{
		// The map has just opened: its first frames (textures, shaders, the first lighting) stay under a dark cover.
		// It is the one the race ended on.
		const UApexGameInstance* GI = GameInstance.Get();
		const FApexTrackInfo& Info = ApexCatalog::GetTrack(GI ? GI->GetSelectedTrack() : NAME_None);
		const bool bTracks = Current == EApexMenuScreen::TrackSelect;
		const bool bGarage = Current == EApexMenuScreen::Garage;
		const bool bTour = Current == EApexMenuScreen::Campaign;
		CoverSlot->SetContent(SAssignNew(Cover, SApexLoadingCover).bAnimateIn(false).Track(bTracks ? Info.Id : NAME_None)
			.Kicker(bTracks ? LOCTEXT("CoverNext", "NEXT RACE") : (bGarage || bTour ? LOCTEXT("LaunchKicker", "LOADING") : FText::GetEmpty()))
			.Title(bTracks ? Info.DisplayName : (bTour ? LOCTEXT("ResTour", "CAMPAIGN") : bGarage ? LOCTEXT("CoverGarage", "GARAGE") : FText::GetEmpty()))
			.TipIndex(GI ? GI->GetLoadingTip() : 0));
	}
}

SApexMenuRoot::~SApexMenuRoot()
{
	GActiveScreen = EApexMenuScreen::Count;
	SetWorldHidden(false);
}

void SApexMenuRoot::SetWorldHidden(bool bHidden)
{
	if (bHidden != bWorldHidden && !bOverlay && GEngine && GEngine->GameViewport)
	{
		bWorldHidden = bHidden;
		GEngine->GameViewport->bDisableWorldRendering = bHidden;
	}
}

void SApexMenuRoot::ShowTrackPicture(FName TrackId)
{
	if (TrackPicture.IsValid())
	{
		TrackPicture->SetTrack(TrackId, TrackPictureT <= 0.f);
	}
}

void SApexMenuRoot::RefreshHints()
{
	const int32 Index = int32(Current);
	if (HintBar.IsValid() && Screens.IsValidIndex(Index) && Screens[Index].IsValid())
	{
		HintBar->SetHints(Screens[Index]->GetHints());
	}
}

UApexGameInstance* SApexMenuRoot::GetGameInstance() const
{
	return GameInstance.Get();
}

float SApexMenuRoot::GetTransition01() const
{
	return ApexUI::EaseOutCubic(TransitionT);
}

void SApexMenuRoot::GoTo(EApexMenuScreen Screen)
{
	if (Screen == EApexMenuScreen::Online && !FApexOnline::IsAvailable()) { Screen = EApexMenuScreen::Main; }
	if (IsLaunching() || Screen == Current || Screen == EApexMenuScreen::Count)
	{
		return;
	}
	if (bOverlay)
	{
		OnClose.ExecuteIfBound();   // over a paused race there is only this one screen
		return;
	}
	// Deeper screens (title -> main -> garage -> track) slide in from the right, going back slides from the left.
	TransitionDir = int32(Screen) < int32(Current) ? -1.f : 1.f;
	UE_LOG(LogApex, Display, TEXT("ApexMenu: %s -> %s"), ApexMenu::ScreenName(Current), ApexMenu::ScreenName(Screen));
	Previous = Current;
	Current = Screen;
	GActiveScreen = Screen;
	if (Switcher.IsValid())
	{
		Switcher->SetActiveWidgetIndex(int32(Screen));
	}
	TransitionT = 0.f;
	if (Screen != EApexMenuScreen::Garage)
	{
		// Leaving the garage (or anywhere else): the turntable shows your actual ride.
		PreviewSelectedCar();
	}
	if (Screens[int32(Screen)].IsValid())
	{
		ApexMenu::PointerRests();
		Screens[int32(Screen)]->OnShown();
	}
	RefreshHints();
	OnScreenChanged.ExecuteIfBound(Screen);
}

void SApexMenuRoot::GoBack()
{
	const EApexMenuScreen Target = (Previous == Current || Previous == EApexMenuScreen::Title) ? EApexMenuScreen::Main : Previous;
	GoTo(Target);
}

void SApexMenuRoot::BeginRaceLaunch()
{
	if (LaunchT >= 0.f)
	{
		return;
	}
	const UApexGameInstance* GI = GameInstance.Get();
	const FApexTrackInfo& Info = ApexCatalog::GetTrack(GI ? GI->GetSelectedTrack() : NAME_None);
	if (CoverSlot.IsValid())
	{
		CoverSlot->SetContent(SAssignNew(Cover, SApexLoadingCover).Track(Info.Id).Kicker(LOCTEXT("LaunchKicker", "LOADING")).Title(Info.DisplayName)
			.TipIndex(GI ? GI->GetLoadingTip() : 0));
	}
	LaunchT = 0.f;
	bLaunchFired = false;
	UE_LOG(LogApex, Display, TEXT("ApexMenu: launching race on %s"), *Info.Id.ToString());
}

void SApexMenuRoot::PreviewCar(int32 CarIndex, const FLinearColor& Paint)
{
	OnGaragePreview.ExecuteIfBound(CarIndex, Paint);
}

void SApexMenuRoot::PreviewSelectedCar()
{
	if (UApexGameInstance* GI = GameInstance.Get())
	{
		PreviewCar(GI->GetSelectedCarIndex(), GI->GetSelectedPaint());
	}
}

void SApexMenuRoot::RequestQuit()
{
	if (OnQuitGame.IsBound())
	{
		OnQuitGame.Execute();
	}
	else
	{
		FPlatformMisc::RequestExit(false);
	}
}

void SApexMenuRoot::PlayMoveSound() const { PlayUi(WorldContext.Get(), EApexSfx::UIMove); }
void SApexMenuRoot::PlayConfirmSound() const { PlayUi(WorldContext.Get(), EApexSfx::UIConfirm); }
void SApexMenuRoot::PlayBackSound() const { PlayUi(WorldContext.Get(), EApexSfx::UIBack); }
void SApexMenuRoot::PlayErrorSound() const { PlayUi(WorldContext.Get(), EApexSfx::UIBack); }

bool SApexMenuRoot::RouteNav(EApexNav Nav)
{
	const int32 Index = int32(Current);
	if (Nav == EApexNav::None || !Screens.IsValidIndex(Index) || !Screens[Index].IsValid())
	{
		return false;
	}
	// Ignore input during the first frames of a transition so a held key does not skip screens, and once the race
	// launch has started.
	if (TransitionT < 0.12f || LaunchT >= 0.f)
	{
		return true;
	}
	return Screens[Index]->HandleNav(Nav);
}

FReply SApexMenuRoot::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	NoteInput(InKeyEvent.GetKey());
	if (TransitionT >= 0.12f && LaunchT < 0.f && Screens[int32(Current)]->HandleKey(InKeyEvent))
	{
		return FReply::Handled();
	}
	EApexNav Nav = ApexMenu::NavFromKey(InKeyEvent.GetKey());
	if (Current == EApexMenuScreen::Title && Nav == EApexNav::None && !InKeyEvent.IsRepeat())
	{
		// "Press any key" on the title.
		Nav = EApexNav::Confirm;
	}
	if (Nav != EApexNav::None)
	{
		if (InKeyEvent.IsRepeat() && (Nav == EApexNav::Confirm || Nav == EApexNav::Back || Nav == EApexNav::Start))
		{
			return FReply::Handled();  // never auto-repeat activations
		}
		RouteNav(Nav);
		return FReply::Handled();
	}
	return FReply::Unhandled();
}

FNavigationReply SApexMenuRoot::OnNavigation(const FGeometry& MyGeometry, const FNavigationEvent& InNavigationEvent)
{
	NoteInput(InNavigationEvent);
	RouteNav(ApexMenu::NavFromNavigationEvent(InNavigationEvent));
	return FNavigationReply::Stop();
}

FReply SApexMenuRoot::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	if (Current == EApexMenuScreen::Title)
	{
		RouteNav(EApexNav::Confirm);
	}
	return FReply::Handled().SetUserFocus(SharedThis(this), EFocusCause::Mouse);
}

FReply SApexMenuRoot::OnTouchStarted(const FGeometry& MyGeometry, const FPointerEvent& TouchEvent)
{
	if (Current == EApexMenuScreen::Title)
	{
		RouteNav(EApexNav::Confirm);
		return FReply::Handled();
	}
	return FReply::Unhandled();
}

void SApexMenuRoot::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
	Time += InDeltaTime;

	if (TransitionT < 1.f || !Switcher.IsValid())
	{
		TransitionT = FMath::Min(1.f, TransitionT + InDeltaTime / 0.32f);
		if (Switcher.IsValid())
		{
			const float E = ApexUI::EaseOutCubic(TransitionT);
			Switcher->SetRenderOpacity(E);
			Switcher->SetRenderTransform(ApexUI::MakeTransform(1.f, 0.f, FVector2D((1.f - E) * 70.f * TransitionDir, 0.f)));
		}
	}

	if (UApexGameInstance* GI = GameInstance.Get())
	{
		const int32 Credits = GI->GetCredits();
		if (Credits != CachedCredits)
		{
			if (CachedCredits >= 0)
			{
				CreditDelta = Credits - CachedCredits;
				CreditDeltaText = FText::Format(CreditDelta >= 0 ? LOCTEXT("CreditUp", "+{0}") : LOCTEXT("CreditDown", "{0}"), FText::AsNumber(CreditDelta));
				CreditFlashT = 1.6f;
			}
			else
			{
				ShownCredits = float(Credits);  // first frame: no roll
			}
			CachedCredits = Credits;
		}
		// Roll the shown balance to the real one in about half a second.
		const float Target = float(Credits);
		ShownCredits = FMath::Abs(Target - ShownCredits) < 1.f ? Target : FMath::FInterpTo(ShownCredits, Target, InDeltaTime, 7.f);
		const int32 ShownInt = FMath::RoundToInt(ShownCredits);
		if (ShownInt != ShownCreditsInt)
		{
			ShownCreditsInt = ShownInt;
			CreditsText = ApexUI::FormatNumber(ShownInt);
		}
	}
	CreditFlashT = FMath::Max(0.f, CreditFlashT - InDeltaTime);

	// The track pictures come up with their screen; once they cover the window the GPU has no reason to draw the showroom.
	TrackPictureT = FMath::Clamp(TrackPictureT + (Current == EApexMenuScreen::TrackSelect ? 1.f : -1.f) * FMath::Min(InDeltaTime, 0.05f) / 0.35f, 0.f, 1.f);
	if (TrackPicture.IsValid())
	{
		TrackPicture->SetRenderOpacity(ApexUI::EaseInOut(TrackPictureT));
		TrackPicture->SetVisibility(TrackPictureT > 0.f ? EVisibility::HitTestInvisible : EVisibility::Collapsed);
		SetWorldHidden((TrackPictureT >= 1.f && TrackPicture->HasPictures()) || (LaunchT >= 0.f && Cover.IsValid() && Cover->IsOpaque()));
	}
	if (LaunchT < 0.f && Cover.IsValid())
	{
		if (++OpenFrames == 12)
		{
			Cover->Leave();
		}
		if (Cover->IsGone())
		{
			CoverSlot->SetContent(SNullWidget::NullWidget);
			Cover.Reset();
		}
	}

	if (LaunchT >= 0.f)
	{
		LaunchT += InDeltaTime;
#if !UE_BUILD_SHIPPING
		if (FParse::Param(FCommandLine::Get(), TEXT("nullrhi")) && FParse::Param(FCommandLine::Get(), TEXT("ApexHeadlessKeys")))
		{
			for (int32 i = 0; i < 6 && Cover.IsValid(); ++i) { Cover->Tick(Cover->GetCachedGeometry(), InCurrentTime, .05f); }
		}
#endif
		// Load once the cover is up and has been presented: the last frame stays on screen while the map opens.
		if (!bLaunchFired && LaunchT >= 0.4f && (!Cover.IsValid() || Cover->IsOpaque()))
		{
			bLaunchFired = true;
			if (UApexGameInstance* GI = GameInstance.Get())
			{
				GI->CommitRaceSetup();
				GI->StartRace();
			}
		}
	}

	KeepFocus(SharedThis(this), FocusCheckTimer, InDeltaTime);
}

// =================================================================================================
// SApexPauseMenu
// =================================================================================================

void SApexPauseMenu::Construct(const FArguments& InArgs)
{
	WorldContext = InArgs._WorldContext;
	OnResume = InArgs._OnResume;
	OnResetCar = InArgs._OnResetCar;
	OnRestart = InArgs._OnRestart;
	OnQuit = InArgs._OnQuit;
	OnSettings = InArgs._OnSettings;

	ChildSlot
	[
		MobileSafeMenu(SNew(SOverlay)
		+ SOverlay::Slot()
		[
			SNew(SImage)
			.Image(ApexUI::WhiteBrush())
			.ColorAndOpacity_Lambda([this]() { return SC(FLinearColor(0.f, 0.004f, 0.02f, 0.72f * ApexUI::EaseOutCubic(Appear))); })
		]
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		[
			SAssignNew(Panel, SBox)
			.WidthOverride(PLATFORM_IOS ? 780.f : 580.f)
			[
				SNew(SBorder)
				.BorderImage(ApexUI::PanelBrush())
				.Padding(FMargin(44.f, 34.f, 44.f, 30.f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock)
						.Text_Lambda([this]() { return Info; })
						.Font(ApexUI::FontEx(EApexFont::Bold, 14, 220))
						.ColorAndOpacity(SC(ApexUI::Magenta))
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock)
						.Text(LOCTEXT("Paused", "PAUSED"))
						.Font(ApexUI::FontEx(EApexFont::Display, 96, 40))
						.ColorAndOpacity(SC(ApexUI::White))
						.ShadowOffset(FVector2D(0.f, 5.f))
						.ShadowColorAndOpacity(ApexUI::Shadow)
						.RenderTransform(ApexUI::Skew(12.f))
						.RenderTransformPivot(FVector2D(0.f, 1.f))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 2.f, 0.f, 18.f))
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth() [ MakeNeonLine(110.f, 3.f, ApexUI::Magenta) ]
						+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center) [ MakeNeonLine(380.f, 1.f, ApexUI::WithAlpha(ApexUI::Cyan, 0.5f)) ]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.f))
					[
						MakeItem(0, LOCTEXT("Resume", "RESUME"), LOCTEXT("ResumeSub", "BACK TO IT"))
					]
#if PLATFORM_IOS
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.f))
					[
						MakeItem(1, LOCTEXT("ResetCar", "RESET CAR"), LOCTEXT("ResetCarSub", "BACK ON TRACK"))
					]
#endif
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.f))
					[
						MakeItem(ItemRestart, LOCTEXT("Restart", "RESTART"), LOCTEXT("RestartSub", "FROM THE GRID"))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.f))
					[
						MakeItem(ItemSettings, LOCTEXT("PauseSettings", "SETTINGS"), PLATFORM_IOS ? LOCTEXT("PauseMobileSettings", "CONTROLS + AUDIO") : LOCTEXT("PauseSettingsSub", "AUDIO + VIDEO"))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.f))
					[
						MakeItem(ItemQuit, LOCTEXT("QuitRace", "QUIT"), LOCTEXT("QuitRaceSub", "BACK TO GARAGE"))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 18.f, 0.f, 0.f))
					[
						SNew(SApexHintBar).Hints(TArray<FApexHint>{
							{ LOCTEXT("KeyUD", "↑ ↓"), LOCTEXT("PadUD", "↑ ↓"), LOCTEXT("ActSelect2", "SELECT") },
							{ LOCTEXT("KeyOk", "ENTER"), LOCTEXT("PadOk", "A"), LOCTEXT("ActConfirm", "CONFIRM") },
							{ LOCTEXT("KeyBack", "ESC"), LOCTEXT("PadBack", "B"), LOCTEXT("ActResume", "RESUME") } })
					]
				]
			]
		]
		)
	];
	ResetForShow(FText::GetEmpty());
}

TSharedRef<SWidget> SApexPauseMenu::MakeItem(int32 Index, const FText& Label, const FText& Sub)
{
	return SNew(SButton)
		.ButtonStyle(&ApexUI::InvisibleButtonStyle())
		.ContentPadding(FMargin(0.f))
		.IsFocusable(false)
		.OnHovered_Lambda([this, Index]() { if (ApexMenu::PointerMoved()) { SetSelected(Index); } })
		.OnClicked_Lambda([this, Index]() { Selected = Index; Activate(Index); return FReply::Handled(); })
		[
			SNew(SBox)
			.HeightOverride(PLATFORM_IOS ? 132.f : 66.f)
			[
				SNew(SOverlay)
				+ SOverlay::Slot()
				[
					SNew(SBorder)
					.BorderImage(ApexUI::RoundedBrush())
					.BorderBackgroundColor_Lambda([this, Index]()
					{
						return SC(Index == Selected ? ApexUI::WithAlpha(ApexUI::Cyan, ApexUI::Pulse(Time, 1.2f, 0.12f, 0.2f)) : FLinearColor(0.f, 0.005f, 0.025f, 0.4f));
					})
				]
				+ SOverlay::Slot().HAlign(HAlign_Left).Padding(FMargin(0.f, 8.f))
				[
					SNew(SBox).WidthOverride(5.f)
					[
						SNew(SImage).Image(ApexUI::WhiteBrush())
						.ColorAndOpacity_Lambda([this, Index]() { return SC(Index == Selected ? ApexUI::Magenta : FLinearColor::Transparent); })
					]
				]
				+ SOverlay::Slot().VAlign(VAlign_Center).Padding(FMargin(24.f, 0.f, 20.f, 0.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Text(Label)
						.Font(ApexUI::FontEx(EApexFont::Display, 40, 30))
						.ColorAndOpacity_Lambda([this, Index]() { return SC(Index == Selected ? ApexUI::White : ApexUI::TextDim); })
						.RenderTransform_Lambda([this, Index]() { return TOptional<FSlateRenderTransform>(ApexUI::MakeTransform(1.f, 10.f, FVector2D(ItemOffset[Index], 0.f))); })
						.RenderTransformPivot(FVector2D(0.f, 1.f))
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Text(Sub)
						.Font(ApexUI::FontEx(EApexFont::Bold, PLATFORM_IOS ? 20 : 12, PLATFORM_IOS ? 80 : 240))
						.ColorAndOpacity_Lambda([this, Index]() { return SC(Index == Selected ? ApexUI::Cyan : ApexUI::TextFaint); })
					]
				]
			]
		];
}

void SApexPauseMenu::ResetForShow(const FText& InInfo, int32 InSelected)
{
	ApexMenu::PointerRests();
	Info = InInfo;
	Selected = FMath::Clamp(InSelected, 0, NumItems - 1);
	Appear = 0.f;
	for (float& O : ItemOffset)
	{
		O = 0.f;
	}
}

void SApexPauseMenu::SetSelected(int32 Index)
{
	Index = FMath::Clamp(Index, 0, NumItems - 1);
	if (Index != Selected)
	{
		Selected = Index;
		PlayUi(WorldContext.Get(), EApexSfx::UIMove);
	}
}

void SApexPauseMenu::Activate(int32 Index)
{
	switch (Index)
	{
	case 0:
		PlayUi(WorldContext.Get(), EApexSfx::UIBack);
		OnResume.ExecuteIfBound();
		break;
#if PLATFORM_IOS
	case 1:
		PlayUi(WorldContext.Get(), EApexSfx::UIConfirm);
		OnResetCar.ExecuteIfBound();
		break;
#endif
	case ItemRestart:
		PlayUi(WorldContext.Get(), EApexSfx::UIConfirm);
		OnRestart.ExecuteIfBound();
		break;
	case ItemSettings:
		PlayUi(WorldContext.Get(), EApexSfx::UIConfirm);
		OnSettings.ExecuteIfBound();
		break;
	case ItemQuit:
		PlayUi(WorldContext.Get(), EApexSfx::UIConfirm);
		OnQuit.ExecuteIfBound();
		break;
	default:
		break;
	}
}

bool SApexPauseMenu::HandleNav(EApexNav Nav)
{
	switch (Nav)
	{
	case EApexNav::Up:    SetSelected((Selected + NumItems - 1) % NumItems); return true;
	case EApexNav::Down:  SetSelected((Selected + 1) % NumItems); return true;
	case EApexNav::Confirm: Activate(Selected); return true;
	case EApexNav::Back:
	case EApexNav::Start: Activate(0); return true;
	default: return false;
	}
}

FReply SApexPauseMenu::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	NoteInput(InKeyEvent.GetKey());
	const EApexNav Nav = ApexMenu::NavFromKey(InKeyEvent.GetKey());
	if (Nav == EApexNav::None)
	{
		return FReply::Unhandled();
	}
	if (Appear < 0.15f || (InKeyEvent.IsRepeat() && (Nav == EApexNav::Confirm || Nav == EApexNav::Back || Nav == EApexNav::Start)))
	{
		return FReply::Handled();  // swallow the key that opened the menu and auto-repeats
	}
	HandleNav(Nav);
	return FReply::Handled();
}

FNavigationReply SApexPauseMenu::OnNavigation(const FGeometry& MyGeometry, const FNavigationEvent& InNavigationEvent)
{
	NoteInput(InNavigationEvent);
	HandleNav(ApexMenu::NavFromNavigationEvent(InNavigationEvent));
	return FNavigationReply::Stop();
}

FReply SApexPauseMenu::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	return FReply::Handled().SetUserFocus(SharedThis(this), EFocusCause::Mouse);
}

void SApexPauseMenu::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
	Time += InDeltaTime;  // Slate keeps ticking while the game is paused
	Appear = FMath::Min(1.f, Appear + InDeltaTime / 0.25f);
	for (int32 i = 0; i < NumItems; ++i)
	{
		ItemOffset[i] = FMath::FInterpTo(ItemOffset[i], i == Selected ? 16.f : 0.f, InDeltaTime, 14.f);
	}
	if (Panel.IsValid())
	{
		const float E = ApexUI::EaseOutBack(Appear, 1.4f);
		Panel->SetRenderTransformPivot(FVector2D(0.5f, 0.5f));
		Panel->SetRenderTransform(ApexUI::MakeTransform(FMath::Lerp(0.9f, 1.f, E), 0.f, FVector2D::ZeroVector));
		Panel->SetRenderOpacity(FMath::Clamp(Appear * 1.6f, 0.f, 1.f));
	}
	KeepFocus(SharedThis(this), FocusCheckTimer, InDeltaTime);
}

// =================================================================================================
// SApexResultsScreen
// =================================================================================================

void SApexResultsScreen::Construct(const FArguments& InArgs)
{
	ApexMenu::PointerRests();
	WorldContext = InArgs._WorldContext;
	OnRestart = InArgs._OnRestart;
	OnGarage = InArgs._OnGarage;
	OnNextRace = InArgs._OnNextRace;
	const UApexGameInstance* TourGI = UApexGameInstance::Get(WorldContext.Get());
	const bool bTour = TourGI && ApexCareer::Valid(TourGI->ActiveEvent());
	TrackName = InArgs._TrackName;

	auto HeaderCell = [](const FText& Text, float Width, ETextJustify::Type Justify) -> TSharedRef<SWidget>
	{
		return SNew(SBox)
			.WidthOverride(Width > 0.f ? FOptionalSize(Width) : FOptionalSize())
			[
				SNew(STextBlock)
				.Text(Text)
				.Font(ApexUI::FontEx(EApexFont::Bold, 12, 260))
				.ColorAndOpacity(SC(ApexUI::TextFaint))
				.Justification(Justify)
			];
	};

	ChildSlot
	[
		MobileSafeMenu(SNew(SOverlay)
		+ SOverlay::Slot()
		[
			SNew(SImage)
			.Image(ApexUI::WhiteBrush())
			.ColorAndOpacity_Lambda([this]() { return SC(FLinearColor(0.f, 0.004f, 0.02f, 0.8f * ApexUI::EaseOutCubic(Appear))); })
		]
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		[
			SNew(SBox)
			.WidthOverride(1320.f)
			.RenderTransform_Lambda([this]() { return TOptional<FSlateRenderTransform>(ApexUI::MakeTransform(1.f, 0.f, FVector2D(0.f, (1.f - ApexUI::EaseOutCubic(Appear)) * 40.f))); })
			[
				SNew(SVerticalBox)
				// Kicker + track
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth()
					[
						MakeKicker(LOCTEXT("RaceComplete", "RACE COMPLETE"), ApexUI::Cyan)
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(34.f, 0.f, 0.f, 0.f))
					[
						MakeKicker(TrackName, ApexUI::TextFaint)
					]
				]
				// Headline
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock)
					.Text_Lambda([this]() { return HeadlineText; })
					.Font(ApexUI::FontEx(EApexFont::Display, 110, 30))
					.ColorAndOpacity_Lambda([this]() { return SC(HeadlineColor); })
					.ShadowOffset(FVector2D(0.f, 6.f))
					.ShadowColorAndOpacity(ApexUI::Shadow)
					.RenderTransform_Lambda([this]()
					{
						const float Punch = 1.f + 0.25f * (1.f - ApexUI::EaseOutBack(FMath::Clamp(Appear * 1.3f, 0.f, 1.f), 2.2f));
						return TOptional<FSlateRenderTransform>(ApexUI::MakeTransform(Punch, 12.f, FVector2D::ZeroVector));
					})
					.RenderTransformPivot(FVector2D(0.f, 1.f))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock)
					.Text_Lambda([this]() { return SubText; })
					.Font(ApexUI::FontEx(EApexFont::Italic, 22, 200))
					.ColorAndOpacity(SC(ApexUI::TextDim))
				]
				// Table + stats
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 22.f, 0.f, 0.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(0.63f)
					[
						SNew(SBorder)
						.BorderImage(ApexUI::PanelBrush())
						.Padding(FMargin(22.f, 16.f))
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(14.f, 0.f, 14.f, 8.f))
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().AutoWidth() [ HeaderCell(LOCTEXT("ColPos", "POS"), 64.f, ETextJustify::Left) ]
								+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(18.f, 0.f, 0.f, 0.f)) [ HeaderCell(LOCTEXT("ColRacer", "RACER"), 0.f, ETextJustify::Left) ]
								+ SHorizontalBox::Slot().AutoWidth() [ HeaderCell(LOCTEXT("ColTime", "TIME"), 140.f, ETextJustify::Right) ]
								+ SHorizontalBox::Slot().AutoWidth() [ HeaderCell(LOCTEXT("ColBest", "BEST LAP"), 130.f, ETextJustify::Right) ]
								+ SHorizontalBox::Slot().AutoWidth() [ HeaderCell(LOCTEXT("ColTd", "TD"), 60.f, ETextJustify::Right) ]
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SAssignNew(RowsBox, SVerticalBox)
							]
							// Driver XP: the bar fills as the race XP rolls in and wraps at each level-up.
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(14.f, 16.f, 14.f, 0.f))
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
								[
									MakeKicker(LOCTEXT("ResDriverLevel", "DRIVER LEVEL"), ApexUI::Cyan)
								]
								+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(12.f, 0.f, 0.f, 0.f))
								[
									SNew(STextBlock)
									.Text_Lambda([this]() { return LevelText; })
									.Font(ApexUI::Font(EApexFont::Display, 32))
									.ColorAndOpacity_Lambda([this]()
									{
										return SC(FLinearColor::LerpUsingHSV(ApexUI::White, ApexUI::Gold, FMath::Clamp(LevelFlashT, 0.f, 1.f)));
									})
									.RenderTransform_Lambda([this]()
									{
										const float Pop = 1.f + 0.35f * FMath::Square(FMath::Clamp(LevelFlashT - 0.4f, 0.f, 1.f));
										return TOptional<FSlateRenderTransform>(ApexUI::MakeTransform(Pop, 0.f, FVector2D::ZeroVector));
									})
									.RenderTransformPivot(FVector2D(0.5f, 0.5f))
								]
								+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).HAlign(HAlign_Right)
								[
									SNew(STextBlock)
									.Text_Lambda([this]() { return XPText; })
									.Font(ApexUI::FontEx(EApexFont::Bold, 15, 160))
									.ColorAndOpacity_Lambda([this]() { return SC(LevelFlashT > 0.f ? ApexUI::Gold : ApexUI::TextDim); })
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(14.f, 6.f, 14.f, 4.f))
							[
								SNew(SApexStatBar)
								.BarSize(FVector2D(740.f, 10.f))
								.Segments(24)
								.InterpSpeed(0.f)
								.Value_Lambda([this]() { return XPShown01; })
								.Color(ApexUI::Cyan)
							]
						]
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SSpacer).Size(FVector2D(22.f, 1.f))
					]
					+ SHorizontalBox::Slot().FillWidth(0.37f)
					[
						SNew(SBorder)
						.BorderImage(ApexUI::PanelBrush())
						.Padding(FMargin(26.f, 18.f))
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight() [ MakeStatLine(LOCTEXT("StTotal", "TOTAL TIME"), TAttribute<FText>::CreateLambda([this]() { return TotalTimeText; }), ApexUI::White) ]
							+ SVerticalBox::Slot().AutoHeight() [ MakeStatLine(TAttribute<FText>::CreateLambda([this]() { return bNewBestLap ? LOCTEXT("StBestNew", "BEST LAP  ·  NEW RECORD") : LOCTEXT("StBest", "BEST LAP"); }),
								TAttribute<FText>::CreateLambda([this]() { return BestLapText; }), ApexUI::Gold) ]
							+ SVerticalBox::Slot().AutoHeight() [ MakeStatLine(LOCTEXT("StScore", "SCORE"), TAttribute<FText>::CreateLambda([this]() { return ScoreText; }), ApexUI::Cyan) ]
							+ SVerticalBox::Slot().AutoHeight() [ MakeStatLine(LOCTEXT("StOvertakes", "OVERTAKES"), TAttribute<FText>::CreateLambda([this]() { return OvertakesText; }), ApexUI::White) ]
							+ SVerticalBox::Slot().AutoHeight() [ MakeStatLine(LOCTEXT("StTakedowns", "TAKEDOWNS"), TAttribute<FText>::CreateLambda([this]() { return TakedownsText; }), ApexUI::Magenta) ]
							+ SVerticalBox::Slot().AutoHeight() [ MakeStatLine(LOCTEXT("StNear", "NEAR MISSES"), TAttribute<FText>::CreateLambda([this]() { return NearMissText; }), ApexUI::White) ]
							+ SVerticalBox::Slot().AutoHeight() [ MakeStatLine(LOCTEXT("StDrift", "DRIFT"), TAttribute<FText>::CreateLambda([this]() { return DriftText; }), ApexUI::Violet) ]
							+ SVerticalBox::Slot().AutoHeight() [ MakeStatLine(LOCTEXT("StAir", "BEST AIR"), TAttribute<FText>::CreateLambda([this]() { return AirText; }), ApexUI::White) ]
							+ SVerticalBox::Slot().AutoHeight() [ MakeStatLine(LOCTEXT("StStunts", "STUNTS"), TAttribute<FText>::CreateLambda([this]() { return StuntsText; }), ApexUI::White) ]
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 12.f))
							[
								MakeNeonLine(400.f, 1.f, ApexUI::WithAlpha(ApexUI::Cyan, 0.4f))
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								MakeKicker(LOCTEXT("Earned", "CREDITS EARNED"), ApexUI::TextDim)
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(STextBlock)
								.Text_Lambda([this]() { return EarnedText; })
								.Font(ApexUI::FontEx(EApexFont::Display, 58, 20))
								.ColorAndOpacity_Lambda([this]()
								{
									const bool bCounting = CountUpT > 0.f && CountUpT < 1.f;
									return SC(bCounting ? FLinearColor::LerpUsingHSV(ApexUI::Gold, ApexUI::White, ApexUI::Pulse(Time, 6.f, 0.f, 0.6f)) : ApexUI::Gold);
								})
								.ShadowOffset(FVector2D(0.f, 4.f))
								.ShadowColorAndOpacity(ApexUI::Shadow)
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(STextBlock)
								.Text_Lambda([this]() { return BreakdownText; })
								.Visibility_Lambda([this]() { return BreakdownText.IsEmpty() ? EVisibility::Collapsed : EVisibility::HitTestInvisible; })
								.Font(ApexUI::FontEx(EApexFont::Bold, 12, 140))
								.ColorAndOpacity(SC(ApexUI::TextFaint))
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.f, 0.f, 0.f))
							[
								SNew(STextBlock)
								.Text_Lambda([this]() { return BankText; })
								.Font(ApexUI::FontEx(EApexFont::Bold, 14, 160))
								.ColorAndOpacity(SC(ApexUI::TextDim))
							]
						]
					]
				]
				// Buttons
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right).Padding(FMargin(0.f, 26.f, 0.f, 0.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth() [ MakeButton(0, LOCTEXT("ResRestart", "RACE AGAIN")) ]
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(16.f, 0.f, 0.f, 0.f)) [ MakeButton(1, LOCTEXT("ResGarage", "GARAGE")) ]
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(16.f, 0.f, 0.f, 0.f)) [ MakeButton(2, bTour ? LOCTEXT("ResTour", "CAMPAIGN") : LOCTEXT("ResNext", "NEXT RACE")) ]
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right).Padding(FMargin(0.f, 10.f, 0.f, 0.f))
				[
					SNew(SApexHintBar).Hints(TArray<FApexHint>{
						{ LOCTEXT("KeyLR", "← →"), LOCTEXT("PadLR", "← →"), LOCTEXT("ActSelect2", "SELECT") },
						{ LOCTEXT("KeyOk", "ENTER"), LOCTEXT("PadOk", "A"), LOCTEXT("ActConfirm", "CONFIRM") },
						{ LOCTEXT("KeyBack", "ESC"), LOCTEXT("PadBack", "B"), LOCTEXT("ActGarage", "GARAGE") } })
				]
			]
		]
		)
	];

	SetResult(InArgs._Result, InArgs._TotalCredits);
	SetRows(InArgs._Rows);
	Selected = 2;  // NEXT RACE first: one press and you are choosing where
}

TSharedRef<SWidget> SApexResultsScreen::MakeStatLine(TAttribute<FText> Label, TAttribute<FText> Value, const FLinearColor& Color)
{
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(FMargin(0.f, 3.f))
		[
			SNew(STextBlock)
			.Text(Label)
			.Font(ApexUI::FontEx(EApexFont::Bold, 14, 160))
			.ColorAndOpacity(SC(ApexUI::TextDim))
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(STextBlock)
			.Text(Value)
			.Font(ApexUI::Font(EApexFont::Display, 26))
			.ColorAndOpacity(SC(Color))
		];
}

TSharedRef<SWidget> SApexResultsScreen::MakeButton(int32 Index, const FText& Label)
{
	return SNew(SButton)
		.ButtonStyle(&ApexUI::InvisibleButtonStyle())
		.ContentPadding(FMargin(0.f))
		.IsFocusable(false)
		.OnHovered_Lambda([this, Index]() { if (ApexMenu::PointerMoved()) { SetSelected(Index); } })
		.OnClicked_Lambda([this, Index]() { Selected = Index; Activate(Index); return FReply::Handled(); })
		[
			SNew(SBox)
			.WidthOverride(280.f)
			.HeightOverride(72.f)
			[
				SNew(SBorder)
				.BorderImage(ApexUI::RoundedBrush())
				.HAlign(HAlign_Center)
				.VAlign(VAlign_Center)
				.BorderBackgroundColor_Lambda([this, Index]()
				{
					return SC(Index == Selected ? ApexUI::WithAlpha(ApexUI::Magenta, ApexUI::Pulse(Time, 1.5f, 0.8f, 1.f)) : ApexUI::PanelNavyLight);
				})
				[
					SNew(STextBlock)
					.Text(Label)
					.Font(ApexUI::FontEx(EApexFont::Display, 34, 40))
					.ColorAndOpacity_Lambda([this, Index]() { return SC(Index == Selected ? ApexUI::White : ApexUI::TextDim); })
					.RenderTransform(ApexUI::Skew(10.f))
					.RenderTransformPivot(FVector2D(0.5f, 0.5f))
				]
			]
		];
}

void SApexResultsScreen::SetRows(const TArray<FApexResultRow>& Rows)
{
	if (!RowsBox.IsValid())
	{
		return;
	}
	RowsBox->ClearChildren();
	for (const FApexResultRow& Row : Rows)
	{
		const FLinearColor NameColor = Row.bPlayer ? ApexUI::Cyan : ApexUI::White;
		const FText TimeText = Row.bFinished ? ApexUI::FormatRaceTime(Row.FinishTime) : LOCTEXT("StillRacing", "RACING");
		RowsBox->AddSlot().AutoHeight().Padding(FMargin(0.f, 2.f))
		[
			SNew(SBorder)
			.BorderImage(ApexUI::RoundedBrush())
			.BorderBackgroundColor(SC(Row.bPlayer ? ApexUI::WithAlpha(ApexUI::Cyan, 0.17f) : FLinearColor(0.f, 0.004f, 0.025f, 0.4f)))
			.Padding(FMargin(14.f, 5.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBox).WidthOverride(64.f)
					[
						SNew(STextBlock)
						.Text(FText::AsNumber(Row.Position))
						.Font(ApexUI::Font(EApexFont::Display, 28))
						.ColorAndOpacity(SC(ApexUI::PositionColor(Row.Position)))
					]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 12.f, 0.f))
				[
					SNew(SBox).WidthOverride(6.f).HeightOverride(24.f)
					[
						SNew(SImage).Image(ApexUI::WhiteBrush()).ColorAndOpacity(SC(Row.Color))
					]
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(Row.Name)
					.Font(ApexUI::FontEx(EApexFont::Bold, 19, 80))
					.ColorAndOpacity(SC(NameColor))
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBox).WidthOverride(140.f)
					[
						SNew(STextBlock)
						.Text(TimeText)
						.Font(ApexUI::Font(EApexFont::Display, 22))
						.ColorAndOpacity(SC(Row.bFinished ? ApexUI::White : ApexUI::TextFaint))
						.Justification(ETextJustify::Right)
					]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBox).WidthOverride(130.f)
					[
						SNew(STextBlock)
						.Text(ApexUI::FormatRaceTime(Row.BestLap))
						.Font(ApexUI::Font(EApexFont::Bold, 17))
						.ColorAndOpacity(SC(ApexUI::TextDim))
						.Justification(ETextJustify::Right)
					]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBox).WidthOverride(60.f)
					[
						SNew(STextBlock)
						.Text(FText::AsNumber(Row.Takedowns))
						.Font(ApexUI::Font(EApexFont::Bold, 17))
						.ColorAndOpacity(SC(Row.Takedowns > 0 ? ApexUI::Magenta : ApexUI::TextFaint))
						.Justification(ETextJustify::Right)
					]
				]
			]
		];
	}
}

void SApexResultsScreen::SetResult(const FApexRaceResult& InResult, int32 InTotalCredits)
{
	const bool bEarnedChanged = InResult.CreditsEarned != Result.CreditsEarned;
	Result = InResult;
	TotalCredits = InTotalCredits;
	if (bEarnedChanged && CountUpT >= 1.f)
	{
		CountUpT = 0.f;  // count up again to the new amount
	}
	RefreshResultTexts();
}

void SApexResultsScreen::RefreshResultTexts()
{
	const int32 Pos = Result.Position;
	if (Pos > 0)
	{
		HeadlineText = FText::Format(LOCTEXT("PlaceFmt", "{0} PLACE"), ApexUI::Ordinal(Pos));
		HeadlineColor = ApexUI::PositionColor(Pos);
		if (Pos == 1)
		{
			SubText = LOCTEXT("Sub1", "UNTOUCHABLE. THE CITY IS YOURS TONIGHT.");
		}
		else if (Pos <= 3)
		{
			SubText = LOCTEXT("Sub3", "PODIUM. THE TOP STEP IS RIGHT THERE.");
		}
		else
		{
			SubText = LOCTEXT("SubRest", "THE STREETS WANT A REMATCH.");
		}
	}
	else
	{
		HeadlineText = LOCTEXT("RaceOver", "RACE OVER");
		HeadlineColor = ApexUI::White;
		SubText = FText::GetEmpty();
	}
	// Extra stats and the reward breakdown come from the race and the game instance (the result struct is shared
	// with the HUD and stays as it is).
	const UObject* Context = WorldContext.Get();
	const AApexRaceGameMode* GM = Context ? AApexRaceGameMode::Get(Context) : nullptr;
	const UApexGameInstance* GI = Context ? UApexGameInstance::Get(Context) : nullptr;
	const FApexRaceRewards* Rewards = (GI && GI->GetLastRewards().bValid) ? &GI->GetLastRewards() : nullptr;

	FNumberFormattingOptions OneDecimal;
	OneDecimal.MinimumFractionalDigits = 1;
	OneDecimal.MaximumFractionalDigits = 1;
	DriftText = GM ? FText::Format(LOCTEXT("DriftFmt", "{0} PTS"), ApexUI::FormatNumber(GM->GetPlayerDriftPoints())) : FText::FromString(TEXT("-"));
	AirText = (GM && GM->GetPlayerBestAir() > 0.f) ? FText::Format(LOCTEXT("AirFmt", "{0} S"), FText::AsNumber(GM->GetPlayerBestAir(), &OneDecimal)) : FText::FromString(TEXT("-"));
	OvertakesText = FText::AsNumber(GM ? GM->GetPlayerOvertakes() : 0);

	bNewBestLap = Rewards && Rewards->bNewBestLap;
	TotalTimeText = ApexUI::FormatRaceTime(Result.TotalTime);
	BestLapText = ApexUI::FormatRaceTime(Result.BestLap);
	ScoreText = ApexUI::FormatNumber(Result.Score);
	TakedownsText = FText::AsNumber(Result.Takedowns);
	NearMissText = FText::AsNumber(Result.NearMisses);
	StuntsText = FText::AsNumber(Result.Stunts);
	BankText = FText::Format(LOCTEXT("BankFmt", "BANK  {0}"), ApexUI::FormatCredits(TotalCredits));
	if (GI)
	{
		// What all this is for: the next car, and how far off it is.
		const FApexCarSpec* Next = nullptr;
		const TArray<FApexCarSpec>& Cars = ApexCatalog::GetCars();
		for (int32 i = 0; i < Cars.Num(); ++i)
		{
			if (!GI->IsCarOwned(i) && (!Next || Cars[i].Price < Next->Price)) { Next = &Cars[i]; }
		}
		if (Next)
		{
			BankText = TotalCredits >= Next->Price
				? FText::Format(LOCTEXT("BankCanBuy", "{0} IS YOURS TO BUY"), Next->DisplayName)
				: FText::Format(LOCTEXT("BankToNext", "{0} TO GO: {1}"), ApexUI::FormatCredits(Next->Price - TotalCredits), Next->DisplayName);
		}
	}
	BreakdownText = FText::GetEmpty();
	if (Rewards)
	{
		if (GI && ApexCareer::Valid(GI->ActiveEvent()))
		{
			const auto& Event = ApexCareer::Tour[GI->ActiveEvent()];
			const int32 Mask = GI->GetEventMask(GI->ActiveEvent());
			SubText = FText::FromString(FString::Printf(TEXT("%d/3 STARS   +%d NEW   /   %s %d/%d"),
				ApexCareer::Stars(Mask), Rewards->NewStars, UTF8_TO_TCHAR(ApexCareer::SkillName(Event.Target)),
				Rewards->GoalProgress, Event.Goal));
			BankText = FText::FromString(Rewards->Prize.IsEmpty() ? FString::Printf(TEXT("TOUR %d/12    BANK %d CR"), GI->GetCampaignClears(), TotalCredits) : Rewards->Prize);
		}
		BreakdownText = FText::FromString(FString::Printf(TEXT("RACE %d   SCORE %d   TOUR %d   LEVEL %d"),
			Rewards->PositionBonus, Rewards->ScoreBonus, Rewards->EventBonus, Rewards->LevelBonus));
		if (Rewards->bNotSaved && GI)
		{
			SubText = FText::FromString(GI->SaveNotice());
			BreakdownText = LOCTEXT("TourFailed", "NOT SAVED   /   NO CREDITS AWARDED");
		}
		XPBefore = Rewards->XPBefore;
		XPEarned = Rewards->XPEarned;
	}
	else
	{
		XPBefore = GI ? GI->GetTotalXP() : 0;
		XPEarned = 0;
	}
	if (ShownLevel == 0)
	{
		ShownLevel = UApexGameInstance::LevelForXP(XPBefore);
		LevelText = FText::AsNumber(ShownLevel);
		XPShown01 = UApexGameInstance::LevelProgress01(XPBefore);
	}
	if (LevelFlashT <= 0.f)
	{
		XPText = FText::Format(LOCTEXT("XPEarnedFmt", "+{0} XP"), ApexUI::FormatNumber(XPEarned));
	}
	ShownCredits = -1;  // force EarnedText refresh in Tick
	if (EarnedText.IsEmpty())
	{
		EarnedText = LOCTEXT("EarnedZero", "+0 CR");
	}
}

void SApexResultsScreen::SetSelected(int32 Index)
{
	Index = FMath::Clamp(Index, 0, 2);
	if (Index != Selected)
	{
		Selected = Index;
		PlayUi(WorldContext.Get(), EApexSfx::UIMove);
	}
}

void SApexResultsScreen::Activate(int32 Index)
{
	if (Appear < 0.5f)
	{
		return;  // results just popped: do not let a held button skip them
	}
	PlayUi(WorldContext.Get(), EApexSfx::UIConfirm);
	if (Index == 0)
	{
		OnRestart.ExecuteIfBound();
	}
	else if (Index == 2)
	{
		OnNextRace.ExecuteIfBound();
	}
	else
	{
		OnGarage.ExecuteIfBound();
	}
}

bool SApexResultsScreen::HandleNav(EApexNav Nav)
{
	switch (Nav)
	{
	case EApexNav::Left:
	case EApexNav::Up:
		SetSelected((Selected + 2) % 3);
		return true;
	case EApexNav::Right:
	case EApexNav::Down:
		SetSelected((Selected + 1) % 3);
		return true;
	case EApexNav::Confirm:
	case EApexNav::Start:
		Activate(Selected);
		return true;
	case EApexNav::Back:
		Selected = 1;
		Activate(1);
		return true;
	default:
		return false;
	}
}

FReply SApexResultsScreen::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	NoteInput(InKeyEvent.GetKey());
	const EApexNav Nav = ApexMenu::NavFromKey(InKeyEvent.GetKey());
	if (Nav == EApexNav::None)
	{
		return FReply::Unhandled();
	}
	// Confirm / back wait until the panel has landed: the victory-lap skip (Enter / Space / A) and the drift button
	// (Space / A) share keys with confirm, so a double tap would otherwise jump straight past the results.
	const bool bCommit = Nav == EApexNav::Confirm || Nav == EApexNav::Start || Nav == EApexNav::Back;
	if (bCommit && (InKeyEvent.IsRepeat() || Time < 0.6))
	{
		return FReply::Handled();
	}
	HandleNav(Nav);
	return FReply::Handled();
}

FNavigationReply SApexResultsScreen::OnNavigation(const FGeometry& MyGeometry, const FNavigationEvent& InNavigationEvent)
{
	NoteInput(InNavigationEvent);
	HandleNav(ApexMenu::NavFromNavigationEvent(InNavigationEvent));
	return FNavigationReply::Stop();
}

FReply SApexResultsScreen::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	return FReply::Handled().SetUserFocus(SharedThis(this), EFocusCause::Mouse);
}

void SApexResultsScreen::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
	Time += InDeltaTime;
	Appear = FMath::Min(1.f, Appear + InDeltaTime / 0.45f);

	// Credits count up after the panel lands.
	if (Appear >= 1.f && CountUpT < 1.f)
	{
		CountUpT = FMath::Min(1.f, CountUpT + InDeltaTime / 1.6f);
	}
	const int32 Shown = FMath::RoundToInt(float(FMath::Max(0, Result.CreditsEarned)) * ApexUI::EaseOutCubic(CountUpT));
	if (Shown != ShownCredits)
	{
		ShownCredits = Shown;
		EarnedText = FText::Format(LOCTEXT("EarnedFmt", "+{0} CR"), FText::AsNumber(Shown));
	}

	// XP rolls in with the credits; the bar wraps and the level pops at each level-up.
	const int32 AnimXP = XPBefore + FMath::RoundToInt(float(XPEarned) * ApexUI::EaseOutCubic(CountUpT));
	XPShown01 = UApexGameInstance::LevelProgress01(AnimXP);
	const int32 AnimLevel = UApexGameInstance::LevelForXP(AnimXP);
	if (AnimLevel != ShownLevel)
	{
		ShownLevel = AnimLevel;
		LevelText = FText::AsNumber(AnimLevel);
		LevelFlashT = 1.4f;
		XPText = FText::Format(LOCTEXT("LevelUpFmt", "LEVEL UP!   +{0} CR"), ApexUI::FormatNumber(UApexGameInstance::LevelUpBonus(AnimLevel)));
		PlayUi(WorldContext.Get(), EApexSfx::UIConfirm);
	}
	LevelFlashT = FMath::Max(0.f, LevelFlashT - InDeltaTime);

	KeepFocus(SharedThis(this), FocusCheckTimer, InDeltaTime);
}

#undef LOCTEXT_NAMESPACE
