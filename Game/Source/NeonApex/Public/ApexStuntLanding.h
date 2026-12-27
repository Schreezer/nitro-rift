#pragma once

namespace ApexAir
{
	constexpr float LandingGrace = 0.45f;
	constexpr float LandingStable = 0.18f;
	constexpr float GrazeLimit = 0.10f;
	constexpr float MaxReboundCms = 200.f;

	enum class ELandingResult { Waiting, Rejected, Reward };

	// Snapshot turns at first wheel contact, independently of the driving debounce.
	// Terminal results stay latched until a fresh flight. An uphill road is not a bounce.
	struct FLanding
	{
		int Turns = 0;
		bool Started = false, Finished = false, Separated = false, Returned = false;
		bool TwoWheelsSeen = false, WasStable = false;
		float Age = 0.f, Gap = 0.f, Stable = 0.f;

		ELandingResult Reject()
		{
			Finished = true;
			return ELandingResult::Rejected;
		}

		ELandingResult Sample(float Elapsed, int Wheels, float Upright, float Alignment,
			float ReboundCms, bool Disabled)
		{
			if (Finished || Turns <= 0 || Disabled || Upright <= 0.5f || Alignment <= 0.f
				|| ReboundCms > MaxReboundCms) { return Reject(); }

			// The interval before first contact cannot prove stability. A hitch consumes
			// the actual grace period but cannot establish continuous observed contact.
			const float Dt = Started ? Elapsed : 0.f;
			Started = true;
			const bool Clean = Upright > 0.75f && Alignment > 0.5f;
			if (Wheels == 0)
			{
				if (!Clean || TwoWheelsSeen || Returned || (!Separated && Age + Dt > GrazeLimit))
				{
					return Reject();
				}
				Separated = true;
				Gap += Dt;
			}
			else if (Separated) { Returned = true; }
			if (Separated && (Gap > GrazeLimit || !Clean)) { return Reject(); }
			if (Wheels == 1 && !Clean && !TwoWheelsSeen) { return Reject(); }
			TwoWheelsSeen |= Wheels >= 2;
			Age += Dt;
			if (Age > LandingGrace) { return Reject(); }

			const bool Safe = Wheels >= 2 && Clean;
			Stable = Safe && WasStable && Dt <= 0.05f ? Stable + Dt : 0.f;
			WasStable = Safe;
			if (Stable >= LandingStable)
			{
				Finished = true;
				return ELandingResult::Reward;
			}
			return ELandingResult::Waiting;
		}
	};
}
