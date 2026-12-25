// NITRO RIFT — keeps the game's own threads ahead of whatever else the Mac is doing (macOS).
//
// A frame passes through about six threads one after the other. The engine starts them as ordinary time-shared threads:
// after a second of work macOS has lowered the busiest of them (the workers that record the draw calls) below a compiler or
// a renderer in the background, and one worker that is put aside for 30 ms in the middle of a pass is a 30 ms frame.
#pragma once

#include "CoreMinimal.h"

namespace ApexThreads
{
	/** Once, at startup: tells macOS that this program is sensitive to delays (no timer coalescing, no App Nap). */
	NEONAPEX_API void Startup();

	/** Call every frame; does its work every two seconds, and at once when the game gains or loses the keyboard focus. */
	NEONAPEX_API void Tick();
}
