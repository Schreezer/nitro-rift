#pragma once

// Deliberately independent of UE: every input is an ordinary existing vehicle input. Keeping the state
// here makes held-button chords, cancellation and one-shot commands testable without Unreal or an iPhone.
namespace ApexMobile
{
	enum class Control : unsigned
	{
		Left, Right, Gas, Brake, Drift, Nitro, Pause, Camera, Reset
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
		constexpr void Clear() { Held = Armed = Commands = NitroPulse = 0; }

		constexpr Inputs Read()
		{
			Inputs Result;
			Result.Steer = float(IsHeld(Control::Right)) - float(IsHeld(Control::Left));
			Result.Brake = IsHeld(Control::Brake) ? 1.f : 0.f;
			Result.Drift = IsHeld(Control::Drift);
			// Preserve a rapid nitro tap between ticks (perfect-window timing); clear after this sample.
			Result.Nitro = IsHeld(Control::Nitro) || NitroPulse != 0;
			NitroPulse = 0;
			// Drift or nitro can replace the gas button on a two-thumb screen. Brake always wins.
			Result.Throttle = !Result.Brake && (IsHeld(Control::Gas) || Result.Drift || Result.Nitro) ? 1.f : 0.f;
			return Result;
		}
	};
}
