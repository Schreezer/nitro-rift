#pragma once

namespace ApexPadMac
{
	// Mouse motion (including synthetic cursor deltas) and key-up events are not a handoff.
	constexpr bool UsingPad(bool bWasPad, bool bGamepad, bool bMouseButton, bool bAnalog, bool bPressed, float Amount)
	{
		if (bAnalog)
		{
			return bWasPad || (bGamepad && (Amount > 0.3f || Amount < -0.3f));
		}
		return bPressed && !bMouseButton ? bGamepad : bWasPad;
	}

	// Mirror just the decaying ignition knock on the high channels, as we do for impacts.
	constexpr float NitroAccent(float Buzz, float Kick)
	{
		return Kick * 0.6f > Buzz ? Kick * 0.6f : Buzz;
	}
}
