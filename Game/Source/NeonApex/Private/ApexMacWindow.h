// NITRO RIFT - two things the engine leaves out on the Mac (lane: stability).
//
//  - InstallFullScreenGuard: going full screen is a request macOS may refuse (another space is still animating, the app is
//    not in front yet). The engine then waits forever for a mode change that never comes (FMacWindow::UpdateFullScreenState),
//    before the first frame if it happens at launch. The guard asks again and, after a few tries, lets the game run in the
//    window it has.
//  - PresentLog (-ApexPresentLog): when each picture really reached the screen, to count display intervals.
#pragma once

#include "CoreMinimal.h"

namespace ApexMacWindow
{
	/** Before the game window exists. Main-thread work only; no cost afterwards. */
	void InstallFullScreenGuard();
	/** One log line per game window: class, mode, native full screen or not. */
	void LogWindows();
	/**
	 * Seconds every picture has to stay on screen, 0 = no minimum. The engine presents a frame the moment it is done; on a
	 * 120 Hz panel a 60 fps frame that is done a hair early or late is then shown for one refresh or three instead of two,
	 * which reads as stutter at a perfect 60. With the minimum the screen keeps a frame in hand and the pace evens out.
	 * Call from the game thread; takes effect with the next frame.
	 */
	void SetMinimumPictureTime(double Seconds);
	/** Records the presented time of every drawable from now on. Diagnostics. */
	void InstallPresentLog();
	/** Presented times (seconds) since the last call, in order. */
	void DrainPresentTimes(TArray<double>& Out);
}
