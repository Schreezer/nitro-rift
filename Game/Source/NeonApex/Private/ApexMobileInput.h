#pragma once

#include <algorithm>

// Deliberately independent of UE: every input is an ordinary existing vehicle input. Keeping the state
// here makes held-button chords, cancellation and one-shot commands testable without Unreal or an iPhone.
namespace ApexMobile
{
	enum class Control : unsigned
	{
		Left, Right, Gas, Brake, Drift, Nitro, Pause, Camera, Reset, Start, Neutral, None
	};

	constexpr unsigned Bit(Control C) { return 1u << static_cast<unsigned>(C); }
	constexpr bool IsCommand(Control C) { return C == Control::Pause || C == Control::Camera || C == Control::Reset; }

	struct Inputs
	{
		float Throttle = 0.f;
		float Brake = 0.f;
		float Steer = 0.f;
		bool Drift = false;
		bool Nitro = false;
	};

	struct State
	{
		unsigned Held = 0, Armed = 0, Commands = 0, NitroPulse = 0;
		bool NitroBlocked = false;

		constexpr void Press(Control C)
		{
			Held |= Bit(C);
			if (C == Control::Nitro) { NitroPulse = 1; }
			if (IsCommand(C)) { Armed |= Bit(C); }
		}
		constexpr void Release(Control C) { Held &= ~Bit(C); }
		constexpr void Click(Control C)
		{
			// SButton reports Release before Click. A cancelled/lifecycle-reset press is not armed.
			if (IsCommand(C) && (Armed & Bit(C))) { Commands |= Bit(C); }
			Armed &= ~Bit(C);
		}
		constexpr bool IsHeld(Control C) const { return (Held & Bit(C)) != 0; }
		constexpr bool Consume(Control C)
		{
			const bool bWasSet = (Commands & Bit(C)) != 0;
			Commands &= ~Bit(C);
			return bWasSet;
		}
		constexpr void Clear() { Held = Armed = Commands = NitroPulse = 0; NitroBlocked = false; }

		constexpr Inputs Read(Inputs Result = {})
		{
			const float TouchSteer = float(IsHeld(Control::Right)) - float(IsHeld(Control::Left));
			Result.Steer = std::clamp(Result.Steer + TouchSteer, -1.f, 1.f);
			if (IsHeld(Control::Brake)) { Result.Brake = 1.f; }
			const bool TouchDrift = IsHeld(Control::Drift);
			Result.Drift |= TouchDrift;
			const bool TouchNitro = IsHeld(Control::Nitro) || NitroPulse != 0;
			NitroPulse = 0;

			// Resolve every source together. Never replay a suppressed pulse or turn
			// a held boost into a fresh shockwave when the brake is released.
			const bool Requested = Result.Nitro || TouchNitro;
			const bool Braking = Result.Brake > 0.f;
			NitroBlocked = Requested && (Braking || NitroBlocked);
			Result.Nitro = Requested && !NitroBlocked;
			if (Braking) { Result.Throttle = 0.f; }
			else if (IsHeld(Control::Gas) || TouchDrift || (TouchNitro && Result.Nitro))
			{
				Result.Throttle = 1.f;
			}
			return Result;
		}
	};
}
