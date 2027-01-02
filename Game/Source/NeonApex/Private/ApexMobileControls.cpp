#include "ApexMobileControls.h"
#include "ApexUIStyle.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/DrawElements.h"
#include "Rendering/SlateRenderer.h"
#include "Fonts/FontMeasure.h"

using ETouchPad = ApexMobile::Control;

ApexMobile::Inputs SApexMobileControls::Read(ApexMobile::Inputs Physical, bool Auto, bool Countdown, bool Tilt, float Axis, float Fuel, bool Airborne, bool Perfect, bool StartWindow)
{
	bStartWindow = StartWindow;
	bTilt = Tilt;
	bStartButton = Countdown || StartWindow;
	bAirborne = Airborne;
	bPerfect = Perfect;
	Nitro = FMath::Clamp(Fuel, 0.f, 1.f);
	const ApexMobile::Inputs Result = Input.Drive(Physical, Auto, Countdown, Axis, bManualLaunch, StartWindow);
	bBraking = Result.Brake > 0.f;
	Steering = Result.Steer;
	return Result;
}

ETouchPad SApexMobileControls::Hit(const FGeometry& G, const FPointerEvent& E) const
{
	const FVector2D P = G.AbsoluteToLocal(E.GetScreenSpacePosition());
	const FVector2D Size = G.GetLocalSize();
	return ApexMobile::Layout{float(Size.X), float(Size.Y), bTilt}.Hit(float(P.X), float(P.Y));
}

FReply SApexMobileControls::OnTouchStarted(const FGeometry& G, const FPointerEvent& E)
{
	ETouchPad Pad = Hit(G, E);
	if (Pad == ETouchPad::Nitro && bStartButton) { Pad = ETouchPad::Start; }
	if (!Input.Begin(E.GetPointerIndex(), Pad)) { return FReply::Unhandled(); }
	return FReply::Handled().CaptureMouse(SharedThis(this));
}

FReply SApexMobileControls::OnTouchMoved(const FGeometry& G, const FPointerEvent& E)
{
	const FVector2D Size = G.GetLocalSize();
	const ApexMobile::Layout Layout{float(Size.X), float(Size.Y), bTilt};
	Input.Move(E.GetPointerIndex(), Layout.SteeringAt(float(G.AbsoluteToLocal(E.GetScreenSpacePosition()).X)));
	return FReply::Handled();
}

FReply SApexMobileControls::OnTouchEnded(const FGeometry& G, const FPointerEvent& E)
{
	Input.End(E.GetPointerIndex(), Hit(G, E));
	return FReply::Handled().ReleaseMouseCapture();
}

void SApexMobileControls::OnMouseCaptureLost(const FCaptureLostEvent& E)
{
	Input.End(E.PointerIndex, ApexMobile::Layout::None, true);
	SLeafWidget::OnMouseCaptureLost(E);
}

int32 SApexMobileControls::OnPaint(const FPaintArgs&, const FGeometry& G, const FSlateRect&, FSlateWindowElementList& Out,
	int32 Layer, const FWidgetStyle&, bool) const
{
	using C = ETouchPad;
	const FVector2D Size = G.GetLocalSize();
	const ApexMobile::Layout L{float(Size.X), float(Size.Y), bTilt};
	const float U = L.Unit();
	if (U < 1.f) { return Layer; }
	const auto Measure = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
	auto Box = [&](int Z, float X, float Y, float W, float H, FLinearColor Color, const FSlateBrush* Brush)
	{
		FSlateDrawElement::MakeBox(Out, Layer+Z, G.ToPaintGeometry(FVector2f(W,H), FSlateLayoutTransform(FVector2f(X-W*.5f,Y-H*.5f))),
			Brush, ESlateDrawEffect::None, Color);
	};
	auto Label = [&](const TCHAR* Text, float X, float Y, float Height, FLinearColor Color)
	{
		const auto Font = ApexUI::Font(EApexFont::Display, FMath::Max(1,FMath::RoundToInt(Height)));
		const FString Str(Text);
		const FVector2D D = Measure->Measure(Str,Font);
		FSlateDrawElement::MakeText(Out, Layer+4, G.ToPaintGeometry(FVector2f(D), FSlateLayoutTransform(FVector2f(X-D.X*.5,Y-D.Y*.5))),
			Str, Font, ESlateDrawEffect::None, Color);
	};
	auto Line = [&](TArray<FVector2f> Points, float Width, FLinearColor Color)
	{
		FSlateDrawElement::MakeLines(Out,Layer+3,G.ToPaintGeometry(),MoveTemp(Points),ESlateDrawEffect::None,Color,true,Width);
	};
	for (C Button : {C::Left,C::Right,C::Brake,C::Drift,C::Nitro,C::Pause,C::Camera})
	{
		const bool Arrow = Button==C::Left || Button==C::Right;
		if (Arrow && bTilt) { continue; }
		const auto P = L.Place(Button);
		const bool Boost = Button == C::Nitro;
		const bool Unavailable = Boost && !bStartButton && (Nitro <= .02f || bBraking || Input.Buttons.NitroBlocked);
		const bool Held = Input.Lit(Button, bStartButton, Unavailable);
		const bool Small = ApexMobile::IsCommand(Button);
		const float X=P.X, Y=P.Y, R=P.Radius*(Held ? .94f : 1.f);
		const FLinearColor Accent = Unavailable ? ApexUI::WithAlpha(ApexUI::White,.36f) :
			Boost ? (bStartWindow || (!bStartButton && bPerfect) ? ApexUI::HudAmber : ApexUI::HudCyan) :
			Button==C::Drift ? ApexUI::HudMagenta : Button==C::Brake ? ApexUI::HudAmber : Arrow ? ApexUI::Cyan : ApexUI::White;
		const FLinearColor Ink = Held ? ApexUI::HudNight : Unavailable ? ApexUI::WithAlpha(ApexUI::White,.6f) : ApexUI::White;
		const FLinearColor Glyph = Held ? Ink : Accent;
		const float D=2.f*R;
		Box(0,X,Y,D,D,ApexUI::WithAlpha(ApexUI::HudNight,Small ? .76f : .70f),ApexUI::DotBrush());
		if (Held) { Box(1,X,Y,D,D,Accent,ApexUI::DotBrush()); }
		auto Arc = [&](float From, float Amount, FLinearColor Color, float Width)
		{
			TArray<FVector2f> Path;
			const int N=FMath::Max(3,FMath::CeilToInt(56.f*Amount));
			Path.Reserve(N+1);
			for (int i=0;i<=N;++i)
			{
				const float T=2.f*PI*(From+Amount*float(i)/N)-.5f*PI;
				Path.Emplace(X+.953f*R*FMath::Cos(T),Y+.953f*R*FMath::Sin(T));
			}
			Line(MoveTemp(Path),Width,Color);
		};
		Arc(0.f,1.f,ApexUI::WithAlpha(Accent,Small ? .45f : Unavailable ? .22f : .62f),U*.003f);
		if (Button==C::Nitro && !bStartButton)
		{
			if (!Unavailable && bPerfect) { Arc(0.f,1.f,ApexUI::White,.016f*U); }
			for (int i=0;i<3;++i)
			{
				const float Fill=FMath::Clamp(Nitro*3.f-i,0.f,1.f);
				if (Fill>0.f) { Arc(i/3.f+.009f,.315f*Fill,Held ? ApexUI::White : !Unavailable && Nitro>=.995f ? ApexUI::HudMagenta : Accent,U*.011f); }
			}
		}
		if (!Small && !Held && !Unavailable && (!Boost || bStartWindow))
		{
			Arc(.89f,.22f,Accent,.009f*U);
		}
		if (Arrow)
		{
			const float Dir = Button==C::Left ? -1.f : 1.f;
			for (float Offset : {-.20f,.20f})
			{
				const float A=X+Dir*R*(Offset-.16f);
				Line({{A,Y-.36f*R},{A+Dir*.35f*R,Y},{A,Y+.36f*R}},R*.104f,Ink);
			}
		}
		else if (Button==C::Pause)
		{
			for (float Sign : {-1.f,1.f}) { Box(3,X+Sign*.22f*R,Y,.20f*R,.74f*R,Ink,ApexUI::RoundedBrush()); }
		}
		else if (Button==C::Camera)
		{
			Line({{X-.52f*R,Y-.28f*R},{X-.22f*R,Y-.28f*R},{X-.12f*R,Y-.43f*R},
				{X+.14f*R,Y-.43f*R},{X+.24f*R,Y-.28f*R},{X+.52f*R,Y-.28f*R},
				{X+.52f*R,Y+.37f*R},{X-.52f*R,Y+.37f*R},{X-.52f*R,Y-.28f*R}},R*.085f,Ink);
			Box(3,X,Y+.035f*R,.38f*R,.38f*R,Ink,ApexUI::DotBrush());
		}
		else
		{
			const float CY = Y-.20f*R;
			const float Stroke = .075f*R;
			if (Button==C::Brake)
			{
				// Vented brake pedal.
				Line({{X-.37f*R,CY+.23f*R},{X-.27f*R,CY-.23f*R},{X+.27f*R,CY-.23f*R},
					{X+.37f*R,CY+.23f*R},{X-.37f*R,CY+.23f*R}},Stroke,Glyph);
				for (int i=-1; i<=1; ++i) { Box(3,X+i*R*.148f,CY,.056f*R,.23f*R,Glyph,ApexUI::DotBrush()); }
			}
			else if (Button==C::Drift && bAirborne)
			{
				// A banked car following a roll arc.
				Line({{X-.35f*R,CY+.17f*R},{X-.35f*R,CY-.09f*R},{X-.16f*R,CY-.28f*R},
					{X+.12f*R,CY-.28f*R},{X+.32f*R,CY-.10f*R},{X+.32f*R,CY+.14f*R}},Stroke,Glyph);
				Line({{X+.13f*R,CY+.02f*R},{X+.32f*R,CY+.20f*R},{X+.48f*R,CY-.02f*R}},Stroke,Glyph);
				Line({{X-.18f*R,CY+.16f*R},{X+.09f*R,CY+.02f*R}},Stroke*1.55f,Ink);
			}
			else if (Button==C::Drift)
			{
				Line({{X-.32f*R,CY-.02f*R},{X-.22f*R,CY-.26f*R},{X+.16f*R,CY-.30f*R},
					{X+.34f*R,CY-.09f*R},{X-.32f*R,CY-.02f*R}},Stroke,Ink);
				for (float Side : {-.14f,.14f})
				{
					const float A=X+Side*R;
					Line({{A+.07f*R,CY+.04f*R},{A+.13f*R,CY+.15f*R},{A-.06f*R,CY+.23f*R},{A-.12f*R,CY+.31f*R}},Stroke,Glyph);
				}
			}
			else if (bStartButton)
			{
				for (int i=0; i<4; ++i)
				for (int j=0; j<3; ++j)
				{
					if ((i+j)%2==0) { Box(3,X+(i-1.5f)*R*.17f,CY+(j-1)*R*.17f,.17f*R,.17f*R,Glyph,ApexUI::WhiteBrush()); }
				}
			}
			else
			{
				Line({{X+.14f*R,CY-.36f*R},{X-.21f*R,CY+.015f*R},{X+.17f*R,CY-.015f*R},
					{X-.14f*R,CY+.34f*R}},.115f*R,Glyph);
			}
			const TCHAR* Text=Button==C::Brake ? TEXT("BRAKE") : Button==C::Drift ? (bAirborne ? TEXT("ROLL") : TEXT("DRIFT")) :
				(bStartButton ? TEXT("START") : !Unavailable && bPerfect ? TEXT("TAP!") : TEXT("NITRO"));
			Label(Text,X,Y+.36f*R,.325f*R,Ink);
		}
	}
	if (bTilt)
	{
		const float Mid=L.W*.5f;
		Box(1,Mid,L.H-.075f*U,.33f*U,.009f*U,ApexUI::WithAlpha(ApexUI::White,.5f),ApexUI::DotBrush());
		Box(2,Mid+.165f*U*Steering,L.H-.075f*U,.042f*U,.017f*U,ApexUI::Cyan,ApexUI::DotBrush());
	}
	return Layer+4;
}
