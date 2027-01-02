#pragma once

#include "ApexMobileDrive.h"
#include "Widgets/SLeafWidget.h"

class SApexMobileControls final : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SApexMobileControls) {}
	SLATE_END_ARGS()
	void Construct(const FArguments&) { ForceVolatile(true); }
	void Clear() { Input.Clear(); bManualLaunch = false; }
	bool Consume(ApexMobile::Control C) { return Input.Buttons.Consume(C); }
	bool HasTouch() const { return Input.SteeringFinger >= 0 || Input.Buttons.Held != 0 || Input.Buttons.NitroPulse != 0 || Input.StartPending; }
	bool SelectTilt(bool PreferTilt, bool Valid, float Dt) { return Motion.Update(PreferTilt, Valid, Dt, HasTouch()); }
	bool IsTilt() const { return bTilt; }
	bool ManualLaunch() const { return bManualLaunch; }
	ApexMobile::Inputs Read(ApexMobile::Inputs Physical, bool Auto, bool Countdown, bool Tilt, float Axis, float Fuel, bool Airborne, bool Perfect, bool StartWindow);
	virtual FReply OnTouchStarted(const FGeometry&, const FPointerEvent&) override;
	virtual FReply OnTouchMoved(const FGeometry&, const FPointerEvent&) override;
	virtual FReply OnTouchEnded(const FGeometry&, const FPointerEvent&) override;
	virtual void OnMouseCaptureLost(const FCaptureLostEvent&) override;
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D::ZeroVector; }
	virtual int32 OnPaint(const FPaintArgs&, const FGeometry&, const FSlateRect&, FSlateWindowElementList&, int32, const FWidgetStyle&, bool) const override;
private:
	ApexMobile::Control Hit(const FGeometry&, const FPointerEvent&) const;
	ApexMobile::Deck Input;
	ApexMobile::MotionLayout Motion;
	bool bStartWindow = false, bBraking = false;
	bool bTilt = false, bStartButton = false, bAirborne = false, bManualLaunch = false, bPerfect = false;
	float Steering = 0.f, Nitro = 0.f;
};
