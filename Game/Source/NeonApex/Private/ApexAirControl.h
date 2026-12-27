// NITRO RIFT — frame-independent air rotation policy. This file deliberately
// has no Unreal dependency so the exact rate and axis math can be tested on a
// machine without the editor. Units are degrees and seconds.
#pragma once

#include <algorithm>
#include <cmath>

namespace ApexAir
{
	constexpr float DeadZone = 0.10f;
	constexpr float RollRate = 420.f;
	constexpr float YawRate = 190.f;
	constexpr float AirControlGain = 4.f;
	constexpr float BodyAngularDamping = 0.3f;
	constexpr float MaxRollAcceleration = 2100.f;
	constexpr float MaxYawAcceleration = 900.f;
	constexpr float MaxPitchAcceleration = 500.f;

	struct FAxis
	{
		double X = 0., Y = 0., Z = 0.;
	};
	inline double Dot(FAxis A, FAxis B) { return A.X * B.X + A.Y * B.Y + A.Z * B.Z; }
	inline FAxis Cross(FAxis A, FAxis B)
	{
		return { A.Y * B.Z - A.Z * B.Y, A.Z * B.X - A.X * B.Z, A.X * B.Y - A.Y * B.X };
	}
	struct FAxisFrame
	{
		FAxis Pitch, Yaw;
		bool bValid = false;
	};

	// X is the car's long axis. The lateral and vertical axes of a rolled
	// shell must NOT define pitch/yaw control: they rotate by 180 deg while
	// inverted. Reconstruct a gravity-relative frame around its nose instead.
	inline FAxisFrame MakeAxisFrame(FAxis Forward)
	{
		const FAxis Lateral = Cross({0., 0., 1.}, Forward);
		const double LengthSq = Dot(Lateral, Lateral);
		if (LengthSq < 0.01) { return {}; } // heading is ill-defined near vertical
		const double InvLength = 1. / std::sqrt(LengthSq);
		const FAxis Pitch{Lateral.X * InvLength, Lateral.Y * InvLength, Lateral.Z * InvLength};
		return {Pitch, Cross(Forward, Pitch), true};
	}

	inline bool HasInput(float Value) { return std::abs(Value) > DeadZone; }
	inline float Limit(float Value, float LimitAbs) { return std::clamp(Value, -LimitAbs, LimitAbs); }

	struct FRollResult
	{
		float Acceleration = 0.f; // about -Forward (positive rolls right)
		bool bRampMomentum = false;
		bool bRollManeuver = false;
	};

	// Manual input always owns roll, including in the opposite direction to
	// a ramp. Released manual roll brakes rather than chasing a full-turn target.
	// A real ramp retains the launch impulse, then catches the car only when
	// its existing momentum brings it near upright. Never hurry up a stunt.
	inline FRollResult Roll(float Command, float Rate, float Tilt, float Turned,
		bool bRampMomentum, bool bWasRollManeuver)
	{
		const bool bManual = HasInput(Command);
		FRollResult Out;
		Out.bRampMomentum = bRampMomentum && !bManual;
		const float AbsTilt = std::abs(Tilt);
		const float AbsRate = std::abs(Rate);
		if (bManual)
		{
			Out.Acceleration = Limit((Limit(Command, 1.f) * RollRate - Rate) * AirControlGain, MaxRollAcceleration);
		}
		else if (Out.bRampMomentum)
		{
			// The launch impulse already provides the momentum. Near the next
			// upright pass, brake only (no minimum spin or time-to-land rate).
			if (std::abs(Turned) > 210.f && AbsTilt < 80.f)
			{
				const float Wanted = Tilt * Rate > 0.f ? std::min(AbsRate, AbsTilt * 5.f) : 0.f;
				Out.Acceleration = Limit((std::copysign(Wanted, Rate) - Rate) * 7.f, MaxRollAcceleration);
				if ((AbsTilt < 18.f && AbsRate < 65.f) || (Tilt * Rate <= 0.f && AbsTilt < 35.f))
				{
					Out.bRampMomentum = false;
				}
			}
		}
		else
		{
			// Small incidental banking can settle even early in flight. A
			// released trick, however, has no automatic full turn or reversal.
			const float Wanted = !bWasRollManeuver && AbsTilt < 25.f && AbsRate < 75.f
				? Limit(Tilt * 2.f, 55.f) : 0.f;
			Out.Acceleration = Limit((Wanted - Rate) * 4.f, MaxRollAcceleration);
		}

		// Hysteresis: don't switch steering into yaw mid-inversion or when the
		// stick was just released. A new flat spin needs a stable car and a new
		// steering gesture (the caller maintains the neutral-to-rearm latch).
		Out.bRollManeuver = bManual || Out.bRampMomentum
			|| AbsTilt > (bWasRollManeuver ? 18.f : 45.f)
			|| AbsRate > (bWasRollManeuver ? 45.f : 100.f);
		return Out;
	}

	inline bool SteeringArmed(bool bPrevious, bool bRollManeuver, float RawSteer)
	{
		return !bRollManeuver && (bPrevious || !HasInput(RawSteer));
	}

	inline float YawAcceleration(float Command, float Rate, float AutoRate, bool bRollManeuver)
	{
		const float Target = bRollManeuver ? 0.f : HasInput(Command) ? Limit(Command, 1.f) * YawRate : AutoRate;
		return Limit((Target - Rate) * (bRollManeuver ? 4.f : 3.f), MaxYawAcceleration);
	}

	inline float PitchAcceleration(float TargetPitch, float Pitch, float Rate, bool bRollManeuver)
	{
		const float TargetRate = Limit((TargetPitch - Pitch) * 2.5f, 90.f);
		return Limit((TargetRate - Rate) * (bRollManeuver ? 2.f : 3.f), MaxPitchAcceleration);
	}

	inline float ImpactBlend(float Seconds, float Upright, bool bDescending, bool bManual, bool bFastRamp)
	{
		if (!bDescending || bManual || bFastRamp || Seconds >= 0.45f || Upright <= 0.65f) { return 0.f; }
		return std::clamp((0.45f - Seconds) / 0.30f, 0.f, 1.f);
	}

	inline int ConsumeFullTurns(float& Remainder)
	{
		int Complete = 0;
		while (std::abs(Remainder) >= 360.f)
		{
			Remainder -= std::copysign(360.f, Remainder);
			++Complete;
		}
		return Complete;
	}

	// The first ramp turn may already have started on its banked lip. Allow a
	// small contact/sampling tolerance, never blanket credit for 270 degrees.
	inline bool NearCompleteRoll(float Remainder, float TakeoffTilt, bool bFirstRampTurn)
	{
		const float Progress = std::abs(Remainder);
		const float Bank = bFirstRampTurn ? std::clamp(-TakeoffTilt * std::copysign(1.f, Remainder), 0.f, 45.f) : 0.f;
		return Progress >= 350.f || (Progress >= 305.f && Progress + Bank >= 350.f);
	}

	constexpr float LandingGrace = 0.45f;
	constexpr float LandingStable = 0.18f;
	enum class ELandingResult { Waiting, Rejected, Reward };
	inline ELandingResult LandingReward(float& Remaining, float& Stable, float Dt,
		bool bContact, bool bTwoWheels, float Upright, float ForwardAlignment, bool bDisabled)
	{
		if (!bContact || bDisabled || Remaining <= 0.f) { return ELandingResult::Rejected; }
		Remaining -= Dt;
		if (bTwoWheels && Upright > 0.75f && ForwardAlignment > 0.5f)
		{
			Stable += Dt;
			if (Stable >= LandingStable) { return ELandingResult::Reward; }
		}
		else { Stable = 0.f; }
		return Remaining > 0.f ? ELandingResult::Waiting : ELandingResult::Rejected;
	}

	// A one-time ramp kick should account for the shell's drag over its
	// intended spin time; this sizes momentum at the lip, not a mid-air autopilot.
	inline float EffectiveSpinTime(float FlightSeconds)
	{
		const float T = std::max(FlightSeconds * 0.85f, 0.4f);
		return (1.f - std::exp(-BodyAngularDamping * T)) / BodyAngularDamping;
	}
}
