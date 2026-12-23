// NITRO RIFT — MetalFX temporal upscaling for the 3D view (macOS 14+, Apple GPUs).
//
// Unreal's own TSR costs about 1.2 ms per output megapixel on an M1 Max, which rules out reconstructing to a Retina
// panel. This hands the same inputs (jittered scene colour, depth, velocity) to Apple's MetalFX temporal scaler through
// the renderer's public ITemporalUpscaler hook. TSR stays the fallback: the hook is only installed when the device
// supports it, apex.Video.MetalFX is 1 and the view is a game view with temporal upscaling.
#pragma once

#include "CoreMinimal.h"

namespace ApexUpscaler
{
	/** Registers the view extension once (no-op without MetalFX support). */
	NEONAPEX_API void Startup();
	NEONAPEX_API bool IsSupported();
	/** Installed on the current frames (supported, wanted, and not failed). */
	NEONAPEX_API bool IsActive();
	/** GPU milliseconds of the last MetalFX command buffer (it is not part of RHIGetGPUFrameCycles). */
	NEONAPEX_API float LastGpuMs();
}
