// NITRO RIFT - the parts of a DualSense the engine has no game-side switch for on the Mac: the motors that push back in
// L2 and R2, and the light bar. Everything goes straight to Apple's GameController framework; without a DualSense (or on
// another platform) every call does nothing.
#pragma once

#include "CoreMinimal.h"

namespace ApexPadMac
{
	enum class ETrigger : uint8
	{
		Slack,      // no resistance at all
		Slope,      // a spring: strength grows from A (at rest) to B (floored)
		Shake,      // knocks against the finger: A = strength, B = rate (0..1)
	};

	struct FTrigger
	{
		ETrigger Mode = ETrigger::Slack;
		float A = 0.f;
		float B = 0.f;
	};

	/** What the pad should feel and look like now. Cheap to call every frame: the pad only hears about changes. */
	void Set(const FTrigger& Left, const FTrigger& Right, const FLinearColor& Light);
#if PLATFORM_MAC
	/** Request direct input on the active DualSense's driving controls only during foreground play. */
	void SetDriving(bool bDriving);
#endif
	/** Slack triggers: menus, pause, the end of a race. */
	void Release();
}
