#include "ApexPadMac.h"

#include "ApexTypes.h"

#if PLATFORM_MAC

#include "HAL/PlatformTime.h"
#include "Mac/MacSystemIncludes.h"

THIRD_PARTY_INCLUDES_START
#include <GameController/GameController.h>
THIRD_PARTY_INCLUDES_END

namespace
{
	constexpr double GMinGap = 1.0 / 30.0;   // s between two messages of the same kind: the pad hangs on Bluetooth

	struct FSent
	{
		ApexPadMac::FTrigger Left, Right;
		FLinearColor Light = FLinearColor(-1.f, -1.f, -1.f);
		double TriggerTime = 0.0, LightTime = 0.0;
		const void* Pad = nullptr;           // compared, never used: another pad starts from nothing
	};
	FSent GSent;                             // game thread only
	bool GActive = false;

	GCController* FindDualSense()
	{
		GCController* Current = [GCController current];
		if (Current && [Current.extendedGamepad isKindOfClass:[GCDualSenseGamepad class]])
		{
			return Current;
		}
		for (GCController* C in [GCController controllers])
		{
			if ([C.extendedGamepad isKindOfClass:[GCDualSenseGamepad class]])
			{
				return C;
			}
		}
		return nil;
	}

	bool Differs(const ApexPadMac::FTrigger& X, const ApexPadMac::FTrigger& Y)
	{
		return X.Mode != Y.Mode || (X.Mode != ApexPadMac::ETrigger::Slack && (FMath::Abs(X.A - Y.A) > 0.04f || FMath::Abs(X.B - Y.B) > 0.04f));
	}

	void Apply(GCDualSenseAdaptiveTrigger* Trigger, const ApexPadMac::FTrigger& T)
	{
		const float A = FMath::Clamp(T.A, 0.f, 1.f), B = FMath::Clamp(T.B, 0.f, 1.f);
		switch (T.Mode)
		{
		case ApexPadMac::ETrigger::Slope:
			[Trigger setModeSlopeFeedbackWithStartPosition:0.05f endPosition:1.f startStrength:A endStrength:B];
			break;
		case ApexPadMac::ETrigger::Shake:
			[Trigger setModeVibrationWithStartPosition:0.05f amplitude:A frequency:B];
			break;
		default:
			[Trigger setModeOff];
			break;
		}
	}
}

void ApexPadMac::Set(const FTrigger& Left, const FTrigger& Right, const FLinearColor& Light)
{
	const double Now = FPlatformTime::Seconds();
	const bool bKind = Left.Mode != GSent.Left.Mode || Right.Mode != GSent.Right.Mode;   // a gear change may not wait
	const bool bTriggers = (Differs(Left, GSent.Left) || Differs(Right, GSent.Right)) && (bKind || Now - GSent.TriggerTime >= GMinGap);
	const bool bLight = !Light.Equals(GSent.Light, 0.03f) && Now - GSent.LightTime >= GMinGap;
	const bool bLook = Now - FMath::Max(GSent.TriggerTime, GSent.LightTime) > 1.0;       // a pad that was switched on meanwhile
	if (!bTriggers && !bLight && !bLook)
	{
		return;
	}
	@autoreleasepool
	{
		GCController* Pad = FindDualSense();
		if (!Pad)
		{
			GSent = FSent();
			GSent.TriggerTime = Now;   // look again in a second
			GActive = false;
			return;
		}
		const bool bNew = GSent.Pad != (const void*)Pad;
		if (bNew)
		{
			UE_LOG(LogApex, Display, TEXT("ApexPad: DualSense found, trigger motors and light bar on"));
		}
		GCDualSenseGamepad* Sense = (GCDualSenseGamepad*)Pad.extendedGamepad;
		if (bTriggers || bNew)
		{
			if (bNew || Differs(Left, GSent.Left)) { Apply(Sense.leftTrigger, Left); GSent.Left = Left; }
			if (bNew || Differs(Right, GSent.Right)) { Apply(Sense.rightTrigger, Right); GSent.Right = Right; }
		}
		if ((bLight || bNew) && Pad.light)
		{
			GCColor* Color = [[[GCColor alloc] initWithRed:FMath::Clamp(Light.R, 0.f, 1.f) green:FMath::Clamp(Light.G, 0.f, 1.f) blue:FMath::Clamp(Light.B, 0.f, 1.f)] autorelease];
			Pad.light.color = Color;
			GSent.Light = Light;
			GSent.LightTime = Now;
		}
		GSent.TriggerTime = Now;
		GSent.Pad = (const void*)Pad;
		GActive = true;
	}
}

void ApexPadMac::Release()
{
	if (!GActive)
	{
		return;
	}
	GActive = false;
	@autoreleasepool
	{
		if (GCController* Pad = FindDualSense())
		{
			GCDualSenseGamepad* Sense = (GCDualSenseGamepad*)Pad.extendedGamepad;
			[Sense.leftTrigger setModeOff];
			[Sense.rightTrigger setModeOff];
		}
	}
	GSent = FSent();
}

#else

void ApexPadMac::Set(const FTrigger&, const FTrigger&, const FLinearColor&) {}
void ApexPadMac::Release() {}

#endif
