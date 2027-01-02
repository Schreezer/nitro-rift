#include "ApexHudText.h"
#include "Rendering/DrawElements.h"

void SApexHudText::Construct(const FArguments& InArgs, TSharedRef<FApexHudTextList> InList)
{
	List = InList;
	SetVisibility(EVisibility::HitTestInvisible);
	ForceVolatile(true);
	SetCanTick(false);
}

int32 SApexHudText::OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
	int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	if (!List.IsValid() || List->Num == 0 || GFrameCounter > List->Frame + 1)
	{
		return LayerId;
	}
	// The viewport overlay carries the UMG DPI scale; the runs are in real pixels. Undo it so a glyph is rasterised at
	// exactly the size it covers.
	const float ToLocal = 1.f / FMath::Max(AllottedGeometry.GetAccumulatedLayoutTransform().GetScale(), 0.01f);
	auto Draw = [&](const FApexHudTextRun& R, const FSlateFontInfo& Font, const FVector2f& Offset, const FLinearColor& Color, int32 Layer)
	{
		const bool bAnimated = !FMath::IsNearlyEqual(R.Scale, 1.f, 0.004f);
		FVector2f P = R.Pos + Offset;
#if PLATFORM_IOS
		// Both the foreground and its shadow must follow the Canvas artwork.
		P += List->CanvasOrigin;
#endif
		if (!bAnimated)
		{
			P = FVector2f(FMath::RoundToFloat(P.X), FMath::RoundToFloat(P.Y));
		}
		const FSlateLayoutTransform Layout(ToLocal, P * ToLocal);
		const FPaintGeometry Geo = bAnimated
			? AllottedGeometry.ToPaintGeometry(R.Size, Layout, FSlateRenderTransform(FScale2f(R.Scale)), FVector2f::ZeroVector)
			: AllottedGeometry.ToPaintGeometry(R.Size, Layout);
		FSlateDrawElement::MakeText(OutDrawElements, Layer, Geo, R.Text, Font, ESlateDrawEffect::None, Color);
	};
	for (int32 i = 0; i < List->Num; ++i)
	{
		const FApexHudTextRun& R = List->Runs[i];
		if (R.bShadow && R.ShadowFont)
		{
			FLinearColor Shade(0.f, 0.f, 0.012f, 0.55f * R.Color.A);
			Draw(R, *R.ShadowFont, FVector2f(0.f, List->ShadowDrop), Shade, LayerId);
		}
	}
	for (int32 i = 0; i < List->Num; ++i)
	{
		const FApexHudTextRun& R = List->Runs[i];
		if (R.Font)
		{
			Draw(R, *R.Font, FVector2f::ZeroVector, R.Color, LayerId + 1);
		}
	}
	return LayerId + 1;
}
