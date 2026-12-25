#include "ApexTrackShow.h"
#if WITH_EDITOR
#include "TextureCompiler.h"
#endif

#include "ApexAssetRegistry.h"
#include "ApexCatalog.h"
#include "ApexTrackLayouts.h"
#include "ApexTypes.h"
#include "ApexUIStyle.h"

#include "Components/SplineComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Layout/Geometry.h"
#include "Rendering/DrawElements.h"
#include "UObject/Package.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "ApexTrackShow"

namespace
{
	constexpr float PictureSeconds = 7.f;      // a picture stays up
	constexpr float SlideFadeSeconds = 1.1f;   // slideshow cross-fade
	constexpr float TrackFadeSeconds = 0.3f;   // another track was picked

	void Box(FSlateWindowElementList& Out, int32 Layer, const FGeometry& G, float X, float Y, float W, float H, const FSlateBrush* Brush, const FLinearColor& Color)
	{
		FSlateDrawElement::MakeBox(Out, Layer, G.ToPaintGeometry(FVector2D(W, H), FSlateLayoutTransform(FVector2D(X, Y))), Brush, ESlateDrawEffect::None, Color);
	}

	void Lines(FSlateWindowElementList& Out, int32 Layer, const FGeometry& G, TArray<FVector2f> Points, const FLinearColor& Color, float Thickness)
	{
		if (Points.Num() > 1 && Color.A > 0.004f)
		{
			FSlateDrawElement::MakeLines(Out, Layer, G.ToPaintGeometry(), MoveTemp(Points), ESlateDrawEffect::None, Color, true, FMath::Max(1.f, Thickness * 0.6f * G.Scale));   // Slate takes pixels
		}
	}

	/** Same points, same type and same closing as AApexTrack::BuildMainRoad. */
	void SampleRoad(const TArray<FVector>& Points, bool bClosed, float StepCm, TArray<FVector>& Out)
	{
		USplineComponent* Spline = NewObject<USplineComponent>(GetTransientPackage(), NAME_None, RF_Transient);
		Spline->ClearSplinePoints(false);
		for (const FVector& P : Points)
		{
			Spline->AddSplinePoint(P, ESplineCoordinateSpace::Local, false);
		}
		for (int32 i = 0; i < Points.Num(); ++i)
		{
			Spline->SetSplinePointType(i, ESplinePointType::CurveClamped, false);
		}
		Spline->SetClosedLoop(bClosed, false);
		Spline->ReparamStepsPerSegment = 32;
		Spline->UpdateSpline();
		const float Length = Spline->GetSplineLength();
		const int32 Num = FMath::Clamp(FMath::RoundToInt(Length / StepCm), 8, 400);
		Out.Reset(Num + 1);
		for (int32 i = 0; i <= Num; ++i)
		{
			Out.Add(Spline->GetLocationAtDistanceAlongSpline(Length * float(i) / float(Num), ESplineCoordinateSpace::Local));
		}
		Spline->MarkAsGarbage();
	}

	FApexTrackPlan BuildPlan(FName TrackId)
	{
		FApexTrackPlan Plan;
		const FApexTrackLayout* L = ApexTrackLayouts::Find(TrackId);
		if (!L || L->Points.Num() < 3)
		{
			return Plan;
		}
		TArray<FVector> Control;
		for (const FApexTrackPoint& P : L->Points)
		{
			Control.Add(P.Location);
		}
		TArray<FVector> Road;
		SampleRoad(Control, true, 2500.f, Road);

		FBox Bounds(Road);
		const double Side = FMath::Max3(Bounds.GetSize().X, Bounds.GetSize().Y, 1.0);
		auto ToPlan = [&Bounds, Side](const FVector& P) { return FVector2f(float((P.X - Bounds.Min.X) / Side), float((P.Y - Bounds.Min.Y) / Side)); };
		Plan.Extent = FVector2f(float(Bounds.GetSize().X / Side), float(Bounds.GetSize().Y / Side));
		Plan.ClimbM = float(Bounds.GetSize().Z / 100.0);
		double Length = 0.0;
		for (int32 i = 0; i < Road.Num(); ++i)
		{
			Plan.Main.Add(ToPlan(Road[i]));
			Length += i > 0 ? FVector::Dist(Road[i - 1], Road[i]) : 0.0;
		}
		Plan.LengthM = float(Length / 100.0);
		// At map size the clamped spline shows small corners the road does not have: round them off.
		const int32 Ring = Plan.Main.Num() - 1;   // the last point repeats the first
		for (int32 Pass = 0; Pass < 4 && Ring > 8; ++Pass)
		{
			const TArray<FVector2f> In = Plan.Main;
			for (int32 i = 0; i < Ring; ++i)
			{
				Plan.Main[i] = 0.25f * In[(i + Ring - 1) % Ring] + 0.5f * In[i] + 0.25f * In[(i + 1) % Ring];
			}
			Plan.Main[Ring] = Plan.Main[0];
		}

		constexpr uint8 JumpFlags = EApexTrackFlag::Ramp | EApexTrackFlag::BigJump | EApexTrackFlag::BarrelRoll;
		for (const FApexTrackPoint& P : L->Points)
		{
			if (P.Flags & JumpFlags)
			{
				Plan.Jumps.Add(ToPlan(P.Location));
				++Plan.NumJumps;
			}
		}
		for (const FApexShortcutLayout& S : L->Shortcuts)
		{
			if (!L->Points.IsValidIndex(S.BranchPoint) || !L->Points.IsValidIndex(S.RejoinPoint))
			{
				continue;
			}
			TArray<FVector> Pts;
			Pts.Add(L->Points[S.BranchPoint].Location);
			for (const FApexTrackPoint& P : S.Points)
			{
				Pts.Add(P.Location);
			}
			Pts.Add(L->Points[S.RejoinPoint].Location);
			TArray<FVector> Way;
			SampleRoad(Pts, false, 1500.f, Way);
			TArray<FVector2f>& Out = Plan.Shortcuts.AddDefaulted_GetRef();
			for (const FVector& P : Way)
			{
				Out.Add(ToPlan(P));
			}
			++Plan.NumShortcuts;
		}
		UE_LOG(LogApex, Log, TEXT("ApexTrackShow: %s is %.0f m long, climbs %.0f m, %d jumps, %d shortcuts"), *TrackId.ToString(), Plan.LengthM, Plan.ClimbM, Plan.NumJumps, Plan.NumShortcuts);
		return Plan;
	}
}

TSharedPtr<FApexPicture> ApexTrackShow::LoadPicture(const FString& AssetName)
{
	static TMap<FString, TWeakPtr<FApexPicture>> Cache;   // the big picture and its loading cover share one texture
	if (TSharedPtr<FApexPicture> Found = Cache.FindRef(AssetName).Pin())
	{
		return Found;
	}
	const FString Path = FString::Printf(TEXT("/Game/NeonApex/Menu/%s.%s"), *AssetName, *AssetName);
	UTexture2D* Texture = LoadObject<UTexture2D>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Texture)
	{
		return nullptr;
	}
#if WITH_EDITOR
	// Uncooked, a texture reports a small square stand-in until its data is in: the picture came out stretched.
	FTextureCompilingManager::Get().FinishCompilation({ Texture });
#endif
	TSharedPtr<FApexPicture> Picture = MakeShared<FApexPicture>();
	Picture->Texture.Reset(Texture);
	Picture->Size = FVector2f(FMath::Max(1, Texture->GetSizeX()), FMath::Max(1, Texture->GetSizeY()));
	Picture->Brush.SetResourceObject(Texture);
	Picture->Brush.DrawAs = ESlateBrushDrawType::Image;
	Picture->Brush.SetImageSize(Picture->Size);
	Cache.Add(AssetName, Picture);
	return Picture;
}

const FApexTrackPlan& ApexTrackShow::GetPlan(FName TrackId)
{
	static TMap<FName, TUniquePtr<FApexTrackPlan>> Plans;
	TUniquePtr<FApexTrackPlan>& Plan = Plans.FindOrAdd(TrackId);
	if (!Plan)
	{
		Plan = MakeUnique<FApexTrackPlan>(BuildPlan(TrackId));
	}
	return *Plan;
}

FText ApexTrackShow::GetTip(int32 Index)
{
	const FText Tips[] = {
		LOCTEXT("Tip1", "Let go of nitro, then tap it again while the bar pulses: that is a PERFECT boost."),
		LOCTEXT("Tip2", "Fire nitro with a full bar and the shockwave throws nearby cars aside."),
		LOCTEXT("Tip3", "Drifts, jumps, near misses and takedowns all refill nitro. Tidy driving does not."),
		LOCTEXT("Tip4", "Link one drift into the next: each one raises the multiplier, up to x3."),
		LOCTEXT("Tip5", "Press the throttle just before GO for a perfect start."),
		LOCTEXT("Tip6", "Hold the drift button and steer in the air to roll the car."),
		LOCTEXT("Tip7", "Sit right behind a rival to fill nitro in the slipstream, then pull out and use it."),
		LOCTEXT("Tip8", "Each track has a shortcut. It is narrow, and it is worth it."),
	};
	const int32 Num = UE_ARRAY_COUNT(Tips);
	return Tips[((Index % Num) + Num) % Num];
}

// =================================================================================================
// SApexTrackPicture
// =================================================================================================

void SApexTrackPicture::Construct(const FArguments& InArgs)
{
	Tint = InArgs._Tint;
	bSlideshow = InArgs._Slideshow;
	bThumb = InArgs._Thumb;
	SetVisibility(EVisibility::HitTestInvisible);
	if (!InArgs._Track.IsNone())
	{
		SetTrack(InArgs._Track, true);
	}
}

void SApexTrackPicture::SetTrack(FName Id, bool bInstant)
{
	if (Id == Track)
	{
		return;
	}
	Track = Id;
	if (!bThumb && bSlideshow)
	{
		// The big picture is the track the player is about to race: its city or canyon comes in while they look at it.
		if (UWorld* World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr)
		{
			UApexAssetRegistry::Get(World)->Preload(Id);
		}
	}
	Previous = (!bInstant && Pictures.IsValidIndex(Current)) ? Pictures[Current] : nullptr;
	PreviousIndex = Current;
	PreviousShown = Shown;
	Pictures.Reset();
	const TArray<FString>& Names = ApexCatalog::GetTrackCard(Id).Pictures;
	for (int32 i = 0; i < Names.Num(); ++i)
	{
		if (TSharedPtr<FApexPicture> P = ApexTrackShow::LoadPicture(bThumb ? Names[i].LeftChop(1) + TEXT("Thumb") : Names[i]))
		{
			Pictures.Add(P);
		}
		if (bThumb || !bSlideshow)
		{
			break;
		}
	}
	Current = 0;
	Shown = 0.f;
	Fade = bInstant ? 1.f : 0.f;
	FadeSeconds = TrackFadeSeconds;
}

void SApexTrackPicture::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	const float Dt = FMath::Min(InDeltaTime, 0.1f);
	Shown += Dt;
	PreviousShown += Dt;
	if (Fade < 1.f)
	{
		Fade = FMath::Min(1.f, Fade + Dt / FadeSeconds);
		if (Fade >= 1.f)
		{
			Previous.Reset();
		}
	}
	else if (bSlideshow && Pictures.Num() > 1 && Shown > PictureSeconds)
	{
		Previous = Pictures[Current];
		PreviousIndex = Current;
		PreviousShown = Shown;
		Current = (Current + 1) % Pictures.Num();
		Shown = 0.f;
		Fade = 0.f;
		FadeSeconds = SlideFadeSeconds;
	}
}

void SApexTrackPicture::PaintPicture(FSlateWindowElementList& Out, int32 Layer, const FGeometry& G, const FApexPicture& Picture, float Seconds, int32 Index,
	const FLinearColor& Color) const
{
	const float W = float(G.GetLocalSize().X);
	const float H = float(G.GetLocalSize().Y);
	float Zoom = 1.f;
	FVector2f Pan = FVector2f::ZeroVector;
	if (!bThumb)
	{
		// A slow push in with a sideways drift, turning the other way for every second picture.
		const float T = FMath::Clamp(Seconds / (PictureSeconds + SlideFadeSeconds), 0.f, 1.6f);
		Zoom = 1.035f + 0.045f * T;
		Pan.X = (Index & 1 ? -1.f : 1.f) * (T - 0.5f) * 0.014f * W;
	}
	const float Scale = FMath::Max(W / Picture.Size.X, H / Picture.Size.Y) * Zoom;
	const FVector2f Size = Picture.Size * Scale;
	Box(Out, Layer, G, 0.5f * (W - Size.X) + Pan.X, 0.5f * (H - Size.Y) + Pan.Y, Size.X, Size.Y, &Picture.Brush, Color);
}

int32 SApexTrackPicture::OnPaint(const FPaintArgs& Args, const FGeometry& G, const FSlateRect& MyCullingRect, FSlateWindowElementList& Out, int32 LayerId,
	const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	const FLinearColor Base = Tint.Get() * InWidgetStyle.GetColorAndOpacityTint();
	if (Previous.IsValid())
	{
		PaintPicture(Out, LayerId, G, *Previous, PreviousShown, PreviousIndex, Base);
	}
	if (Pictures.IsValidIndex(Current))
	{
		PaintPicture(Out, LayerId + 1, G, *Pictures[Current], Shown, Current, FLinearColor(Base.R, Base.G, Base.B, Base.A * ApexUI::EaseInOut(Fade)));
	}
	return LayerId + 1;
}

// =================================================================================================
// SApexRouteMap
// =================================================================================================

void SApexRouteMap::Construct(const FArguments& InArgs)
{
	MapSize = InArgs._MapSize;
	SetVisibility(EVisibility::HitTestInvisible);
}

void SApexRouteMap::SetTrack(FName Id)
{
	Track = Id;
	Color = ApexCatalog::GetTrack(Id).ThemeColor;
	Time = 0.f;
}

void SApexRouteMap::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	Time += FMath::Min(InDeltaTime, 0.1f);
}

int32 SApexRouteMap::OnPaint(const FPaintArgs& Args, const FGeometry& G, const FSlateRect& MyCullingRect, FSlateWindowElementList& Out, int32 LayerId,
	const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	const FApexTrackPlan& Plan = ApexTrackShow::GetPlan(Track);
	const int32 N = Plan.Main.Num();
	if (N < 3)
	{
		return LayerId;
	}
	const float Opacity = InWidgetStyle.GetColorAndOpacityTint().A;
	constexpr float Edge = 16.f;
	const float W = float(G.GetLocalSize().X) - 2.f * Edge;
	const float H = float(G.GetLocalSize().Y) - 2.f * Edge;
	const float Scale = FMath::Min(W / Plan.Extent.X, H / Plan.Extent.Y);
	const FVector2f Corner(Edge + 0.5f * (W - Plan.Extent.X * Scale), Edge + 0.5f * (H - Plan.Extent.Y * Scale));
	auto At = [&](const FVector2f& P) { return Corner + P * Scale; };

	// The road is drawn in over the first second, from the start line round.
	const float Reveal = ApexUI::EaseInOut(Time / 0.9f);
	const int32 Last = FMath::Clamp(FMath::CeilToInt(Reveal * float(N - 1)), 1, N - 1);
	TArray<FVector2f> Road;
	Road.Reserve(Last + 1);
	for (int32 i = 0; i <= Last; ++i)
	{
		Road.Add(At(Plan.Main[i]));
	}
	const FLinearColor Line = FMath::Lerp(Color, FLinearColor::White, 0.75f);
	Lines(Out, LayerId, G, Road, FLinearColor(0.f, 0.f, 0.01f, 0.6f * Opacity), 14.f);

	// Shortcuts: dashed, under the main road.
	const float Later = FMath::Clamp((Time - 0.8f) / 0.3f, 0.f, 1.f) * Opacity;
	for (const TArray<FVector2f>& Way : Plan.Shortcuts)
	{
		for (int32 i = 0; i + 1 < Way.Num(); i += 4)
		{
			TArray<FVector2f> Dash;
			for (int32 k = i; k <= FMath::Min(i + 2, Way.Num() - 1); ++k)
			{
				Dash.Add(At(Way[k]));
			}
			Lines(Out, LayerId + 1, G, MoveTemp(Dash), ApexUI::WithAlpha(Color, 0.95f * Later), 4.f);
		}
	}
	Lines(Out, LayerId + 2, G, MoveTemp(Road), ApexUI::WithAlpha(Line, 0.96f * Opacity), 7.f);

	// Jumps: small diamonds in amber.
	for (const FVector2f& J : Plan.Jumps)
	{
		const FVector2f P = At(J);
		auto Diamond = [&P](float R) { return TArray<FVector2f>{ P + FVector2f(0.f, -R), P + FVector2f(R, 0.f), P + FVector2f(0.f, R), P + FVector2f(-R, 0.f), P + FVector2f(0.f, -R) }; };
		Lines(Out, LayerId + 3, G, Diamond(5.f), FLinearColor(0.f, 0.f, 0.01f, Later), 13.f);
		Lines(Out, LayerId + 4, G, Diamond(4.f), ApexUI::WithAlpha(ApexUI::Gold, Later), 8.f);
	}

	// Start line: a white bar across the road.
	{
		const FVector2f P = At(Plan.Main[0]);
		const FVector2f Dir = (At(Plan.Main[1]) - At(Plan.Main[N - 2])).GetSafeNormal();
		const FVector2f Across(-Dir.Y, Dir.X);
		Lines(Out, LayerId + 3, G, { P - Across * 14.f, P + Across * 14.f }, FLinearColor(0.f, 0.f, 0.01f, 0.9f * Opacity), 11.f);
		Lines(Out, LayerId + 4, G, { P - Across * 13.f, P + Across * 13.f }, FLinearColor(1.f, 1.f, 1.f, Opacity), 6.f);
	}

	// The marker: one lap every nine seconds with a short tail, so the driving direction is clear.
	if (Time > 1.f)
	{
		const float Lap = FMath::Frac((Time - 1.f) / 9.f) * float(N - 1);
		TArray<FVector2f> Tail;
		for (int32 k = 0; k <= 10; ++k)
		{
			float F = Lap - float(10 - k) * 0.9f;
			if (F < 0.f && Time < 10.f)
			{
				continue;   // the first lap starts at the line
			}
			F = FMath::Fmod(F + float(N - 1), float(N - 1));
			const int32 i = FMath::Clamp(FMath::FloorToInt(F), 0, N - 2);
			Tail.Add(At(FMath::Lerp(Plan.Main[i], Plan.Main[i + 1], F - float(i))));
		}
		if (Tail.Num() > 0)
		{
			const FVector2f Head = Tail.Last();
			Lines(Out, LayerId + 5, G, MoveTemp(Tail), ApexUI::WithAlpha(Color, Opacity), 9.f);
			Box(Out, LayerId + 6, G, Head.X - 8.f, Head.Y - 8.f, 16.f, 16.f, ApexUI::DotBrush(), FLinearColor(1.f, 1.f, 1.f, Opacity));
		}
	}
	return LayerId + 7;
}

// =================================================================================================
// SApexLoadingCover
// =================================================================================================

namespace
{
	/** Dark towards the bottom, where the words are. */
	class SApexCoverShade : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SApexCoverShade) {}
		SLATE_END_ARGS()
		void Construct(const FArguments&) { SetVisibility(EVisibility::HitTestInvisible); }
		virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(64.f, 64.f); }
		virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& G, const FSlateRect& MyCullingRect, FSlateWindowElementList& Out, int32 LayerId,
			const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override
		{
			const FVector2D Size(G.GetLocalSize());
			const float A = InWidgetStyle.GetColorAndOpacityTint().A;
			TArray<FSlateGradientStop> Stops;
			for (int32 i = 0; i <= 12; ++i)
			{
				const float T = float(i) / 12.f;
				Stops.Add(FSlateGradientStop(FVector2f(0.f, T * float(Size.Y)), FLinearColor(0.002f, 0.004f, 0.018f, A * (0.04f + 0.82f * ApexUI::EaseInOut((T - 0.38f) / 0.55f)))));
			}
			FSlateDrawElement::MakeGradient(Out, LayerId, G.ToPaintGeometry(), MoveTemp(Stops), Orient_Horizontal, ESlateDrawEffect::None);
			return LayerId;
		}
	};
}

void SApexLoadingCover::Construct(const FArguments& InArgs)
{
	const bool bTrack = !InArgs._Track.IsNone();
	Color = bTrack ? ApexCatalog::GetTrack(InArgs._Track).ThemeColor : ApexUI::Cyan;
	In = InArgs._bAnimateIn ? 0.f : 1.f;
	const float From = InArgs._bAnimateIn ? 0.f : 10.f;   // the line under the name is already drawn
	Time = From;
	SetVisibility(EVisibility::HitTestInvisible);

	TSharedRef<SWidget> Picture = bTrack ? StaticCastSharedRef<SWidget>(SNew(SApexTrackPicture).Track(InArgs._Track).Slideshow(false)) : SNullWidget::NullWidget;
	ChildSlot
	[
		SNew(SOverlay)
		+ SOverlay::Slot()
		[
			SNew(SImage).Image(ApexUI::WhiteBrush()).ColorAndOpacity(FLinearColor(0.002f, 0.004f, 0.018f, 1.f))
		]
		+ SOverlay::Slot() [ Picture ]
		+ SOverlay::Slot() [ SNew(SApexCoverShade) ]
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Bottom)
		.Padding(FMargin(96.f, 0.f, 96.f, 96.f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock)
				.Text(InArgs._Kicker)
				.Font(ApexUI::FontEx(EApexFont::Bold, 15, 500))
				.ColorAndOpacity(Color)
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock)
				.Text(InArgs._Title)
				.Font(ApexUI::FontEx(EApexFont::Display, 104, 20))
				.ColorAndOpacity(FLinearColor::White)
				.ShadowOffset(FVector2D(0.f, 4.f))
				.ShadowColorAndOpacity(ApexUI::Shadow)
				.RenderTransform(ApexUI::Skew(10.f))
				.RenderTransformPivot(FVector2D(0.f, 1.f))
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f, 0.f, 18.f)).HAlign(HAlign_Left)
			[
				SNew(SBox)
				.WidthOverride_Lambda([this]() { return FOptionalSize(560.f * ApexUI::EaseOutCubic(Time / 0.6f)); })
				.HeightOverride(4.f)
				[
					SNew(SImage).Image(ApexUI::WhiteBrush()).ColorAndOpacity(Color)
				]
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock)
				.Text(bTrack ? ApexTrackShow::GetTip(InArgs._TipIndex) : FText::GetEmpty())
				.Font(ApexUI::Font(EApexFont::Regular, 20))
				.ColorAndOpacity(FLinearColor(0.78f, 0.84f, 0.95f))
				.ShadowOffset(FVector2D(0.f, 1.f))
				.ShadowColorAndOpacity(ApexUI::Shadow)
			]
		]
	];
	SetRenderOpacity(Alpha());
}

float SApexLoadingCover::Alpha() const
{
	return LeaveT >= 0.f ? 1.f - ApexUI::EaseInOut(LeaveT) : ApexUI::EaseOutCubic(In);
}

void SApexLoadingCover::Leave()
{
	if (LeaveT < 0.f)
	{
		LeaveT = 0.f;
	}
}

void SApexLoadingCover::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
	const float Dt = FMath::Min(InDeltaTime, 0.05f);
	Time += Dt;
	In = FMath::Min(1.f, In + Dt / 0.28f);
	if (LeaveT >= 0.f)
	{
		LeaveT = FMath::Min(1.f, LeaveT + Dt / 0.4f);
	}
	SetRenderOpacity(Alpha());
}

#undef LOCTEXT_NAMESPACE
