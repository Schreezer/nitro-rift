// NITRO RIFT — a real lens for the shots nobody drives through: the flyby before the race, the garage, and stills.
//
// Depth of field is never on while the player has the wheel: the road ahead and the HUD stay sharp at every speed. The blur is that
// of a full-frame camera at a given f-stop, worked out from the shot's own field of view and focus distance.
#pragma once

#include "CoreMinimal.h"

class UCameraComponent;

namespace ApexLens
{
	/** Off on Low, in a race view, and on iOS until it has been timed on a phone (apex.Lens.DepthOfField 1 forces it). */
	NEONAPEX_API bool IsEnabled();

	/**
	 * Focus Camera at FocusCm. FStop is the full-frame aperture (1.4 = shallow, 8 = nearly everything sharp); Amount 0..1 closes it
	 * down smoothly to a sharp picture. The exposure does not change: races meter through the aperture (ApexEnvironment.cpp), so the
	 * blur is set through the size of the sensor, which gives the same circle of confusion.
	 */
	NEONAPEX_API void Focus(UCameraComponent* Camera, float FocusCm, float FStop, float Amount = 1.f);

	/** Hands every setting Focus() touched back to the world. */
	NEONAPEX_API void Clear(UCameraComponent* Camera);
}
