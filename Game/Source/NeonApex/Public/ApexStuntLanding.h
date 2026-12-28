#pragma once

namespace ApexAir
{
	constexpr float LandingGrace = 0.45f;
	constexpr float LandingStable = 0.18f;
	constexpr float MaxStableCredit = 0.050f;
	constexpr float SlowFrameLimit = 0.060f;
	constexpr float GrazeLimit = 0.10f;
	// Three float steps at 30 Hz can sum to 0.100000009 s. Allow 100 ns
	// of rounding only on the accumulated graze and gap clocks.
	constexpr float GrazeTimeTolerance = 1.e-7f;
	constexpr float MaxReboundCms = 200.f;

	// The drive step is capped for handling. Track hang time separately,
	// only across measured unsupported intervals. Never credit a long stall.
	inline float FlightInterval(float Elapsed, float DriveStep)
	{
		return Elapsed > 0.f && Elapsed <= 0.10f ? Elapsed : DriveStep;
	}

	enum class ELandingResult { Waiting, Rejected, Reward };

	// Snapshot turns at first wheel contact, independently of the driving debounce.
	// Terminal results stay latched until a fresh flight. An uphill road is not a bounce.
	struct FLanding
	{
		int Turns = 0;
		bool Started = false, Finished = false, Separated = false, Returned = false;
		bool TwoWheelsSeen = false, WasStable = false, PreviousSlowSample = false;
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
			// Count from the first missing contact through the returning sample.
			// Otherwise a long frame on touchdown can hide an extended gap.
			if (Separated && !Returned) { Gap += Dt; }
			if (Wheels == 0)
			{
				if (!Clean || TwoWheelsSeen || Returned || (!Separated && Age + Dt > GrazeLimit + GrazeTimeTolerance))
				{
					return Reject();
				}
				Separated = true;
			}
			else if (Separated) { Returned = true; }
			if (Separated && (Gap > GrazeLimit + GrazeTimeTolerance || !Clean)) { return Reject(); }
			if (Wheels == 1 && !Clean && !TwoWheelsSeen) { return Reject(); }
			TwoWheelsSeen |= Wheels >= 2;
			Age += Dt;
			if (Age > LandingGrace) { return Reject(); }

			const bool Safe = Wheels >= 2 && Clean;
			// Two adjacent safe samples at a slow cadence distinguish sustained
			// 18–19 fps from a lone 55 ms hitch. The first sample can establish
			// cadence only. Credit at most 50 ms and never backfill a missed step.
			const bool SlowSample = Elapsed > MaxStableCredit && Elapsed <= SlowFrameLimit;
			if (!Safe || !WasStable || Dt > GrazeLimit) { Stable = 0.f; }
			else if (Dt <= MaxStableCredit) { Stable += Dt; }
			else if (SlowSample && PreviousSlowSample) { Stable += MaxStableCredit; }
			PreviousSlowSample = Safe && SlowSample;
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
