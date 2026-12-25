// NITRO RIFT — the lens side of speed: how much blur, colour split and vignette the player camera
// gets for a given speed and nitro state. One formula, used by UApexVehicleFXComponent::UpdatePostProcess and by the
// image lab (ApexImageLab), so what the lab measures is what the game shows.
//
// Rule: the player's car, the rivals, the signs and the road ahead stay sharp at any speed. Blur lives in the two lower
// corners only, on the road rushing under the lens (M_Apex_SpeedPP); velocity motion blur is off unless the player asks for it
// (apex.Video.MotionBlur). Nothing splits the whole picture into colours any more. Speed reads from FOV, the road
// texture, a few motes passing at the edge and the corner blur. No drawn speed lines.
#pragma once

#include "CoreMinimal.h"

struct FApexSpeedLook
{
	float MotionBlurAmount = 0.f;
	float MotionBlurMax = 0.f;      // percent of the screen width
	float SceneFringe = 0.f;
	float Vignette = 0.3f;
	float SpeedPP = 0.f;            // M_Apex_SpeedPP SpeedAmount (corner blur), 0..1
	float NitroPP = 0.f;            // M_Apex_SpeedPP NitroAmount (corner tint), 0..1
	float LineIntensity = 0.f;      // only the image lab's old look sets it; the material draws no lines any more
};

struct FApexSpeedLookInput
{
	float SpeedFrac = 0.f;          // speed / top speed, may pass 1 on nitro
	float Nitro = 0.f;              // blended nitro 0..1
	float ShockFlash = 0.f;         // decaying 0..1
	float PerfectFlash = 0.f;       // decaying 0..1
	float WreckDesat = 0.f;         // 0..1
	float CamJolt = 0.f;            // 0 = steady camera
	float MotionBlur = 0.f;         // player setting 0..1
};

namespace ApexSpeedLook
{
	inline float Smooth(float A, float B, float X)
	{
		const float T = FMath::Clamp((X - A) / FMath::Max(B - A, 1e-4f), 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}

	inline FApexSpeedLook Compute(const FApexSpeedLookInput& In)
	{
		FApexSpeedLook L;
		const float S = FMath::Clamp(In.SpeedFrac, 0.f, 1.f);
		const float N = FMath::Clamp(In.Nitro, 0.f, 1.f);
		// Optional: a short shutter with a low cap (1% of the width), so even at "on" the signs stay readable.
		L.MotionBlurAmount = In.MotionBlur * 0.15f * FMath::Pow(S, 1.5f) / (1.f + In.CamJolt);
		L.MotionBlurMax = 1.f;
		L.SceneFringe = 0.f;
		L.Vignette = 0.28f + 0.14f * N + 0.3f * In.WreckDesat + 0.08f * In.ShockFlash;
		L.SpeedPP = FMath::Clamp(Smooth(0.5f, 1.f, In.SpeedFrac) * 0.5f + 0.4f * N + 0.3f * In.ShockFlash, 0.f, 1.f);
		L.NitroPP = FMath::Clamp(N * 0.6f + 0.5f * In.ShockFlash + 0.3f * In.PerfectFlash, 0.f, 1.f);
		return L;
	}
}
