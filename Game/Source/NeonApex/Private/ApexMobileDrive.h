#pragma once

#include "ApexMobileInput.h"
#include <cmath>

namespace ApexMobile
{
	// Canvas already clips and translates the safe frame on some devices. Only
	// reserve insets that are still inside its clip. Slate paints in viewport pixels.
	struct HudAxis
	{
		float Origin, Clip, Viewport;
		constexpr float Leading(float Inset) const { return std::max(0.f, Inset - Origin); }
		constexpr float Trailing(float Inset) const { return std::max(0.f, Inset - std::max(0.f, Viewport - Clip - Origin)); }
	};

	// All measurements are relative to the usable landscape surface, after safe-area insets.
	struct Layout
	{
		float W, H;
		bool Tilt;
		constexpr float Unit() const { return std::min(H, W / 1.82f); }
		struct Pad { float X, Y, Radius; };
		constexpr Pad Place(Control C) const
		{
			const float U = Unit();
			switch (C)
			{
			case Control::Left:   return { .163f*U, H-.184f*U, .121f*U };
			case Control::Right:  return { .440f*U, H-.184f*U, .121f*U };
			case Control::Drift:  return { Tilt ? .172f*U : W-.470f*U, H-.185f*U, (Tilt ? .135f : .116f)*U };
			case Control::Brake:  return { Tilt ? .448f*U : W-.347f*U, H-(Tilt ? .228f : .405f)*U, .095f*U };
			case Control::Nitro:  return { W-.177f*U, H-.190f*U, .138f*U };
			case Control::Camera: return { .278f*W, .088f*U, .062f*U };
			case Control::Pause:  return { .722f*W, .088f*U, .062f*U };
			default:              return {};
			}
		}
		static constexpr Control None = Control::None;
		// A captured steering finger may travel past the safe frame without dropping a turn.
		constexpr Control SteeringAt(float X) const
		{
			return X < .289f*Unit() ? Control::Left : (X > .314f*Unit() ? Control::Right : Control::Neutral);
		}
		constexpr Control Hit(float X, float Y) const
		{
			const float U = Unit();
			if (U <= 0 || X < 0 || X > W || Y < 0 || Y > H) { return None; }
			if (!Tilt && X < .59f*U && Y > H-.36f*U) { return SteeringAt(X); }
			// Broad thumb zones in Tilt. Leave a gutter between the two left actions.
			if (Tilt && Y > H-.39f*U)
			{
				if (X < .316f*U) { return Control::Drift; }
				if (X > .334f*U && X < .57f*U) { return Control::Brake; }
				if (X > W-.42f*U) { return Control::Nitro; }
			}
			for (Control C : {Control::Pause, Control::Camera, Control::Nitro, Control::Drift, Control::Brake})
			{
				const Pad P = Place(C);
				const float R = P.Radius + (IsCommand(C) ? .017f : .014f)*U;
				if ((X-P.X)*(X-P.X) + (Y-P.Y)*(Y-P.Y) <= R*R) { return C; }
			}
			return None;
		}
	};

	struct MotionLayout
	{
		bool Tilt = false;
		float Missing = 0.f;
		bool Update(bool PreferTilt, bool Valid, float Dt, bool TouchDown)
		{
			Missing = Valid ? 0.f : std::min(.5f, Missing + Dt);
			// Never swap the meaning of a pad under a thumb. A missing sample
			// neutralizes steering immediately, but need not rearrange the deck.
			if (!TouchDown) { Tilt = PreferTilt && (Valid || (Tilt && Missing < .5f)); }
			return Tilt;
		}
	};

	inline float TiltAxis(float Side, float Down, float Depth, int Sensitivity)
	{
		// Screen-relative gravity is independent of compass heading and of pitch about the long edge.
		const float Degrees = std::atan2(Side, std::hypot(Down, Depth)) * 57.29578f;
		if (!std::isfinite(Degrees)) { return 0.f; }
		const float Limit = Sensitivity <= 0 ? 30.f : (Sensitivity >= 2 ? 16.f : 22.f);
		const float Amount = std::clamp((std::abs(Degrees) - 2.5f) / (Limit - 2.5f), 0.f, 1.f);
		return Degrees < 0.f ? -Amount : Amount;
	}

	struct Deck
	{
		using C = Control;
		State Buttons;
		int SteeringFinger = -1, PreviousFinger = -1;
		C Direction = Layout::None, PreviousDirection = Layout::None;
		struct Touch { int Finger = -1; C Button = Layout::None; };
		Touch Fingers[6] = {};
		bool StartPending = false;

		constexpr void Clear() { *this = Deck{}; }
		constexpr bool Begin(int Finger, C Button)
		{
			if (Button == Layout::None || Button == C::Gas || Button == C::Reset || Finger < 0 || SteeringFinger == Finger || PreviousFinger == Finger || Buttons.IsHeld(Button)) { return false; }
			for (const auto& F : Fingers) { if (F.Finger == Finger) { return false; } }
			if (Button == C::Left || Button == C::Right || Button == C::Neutral)
			{
				if (PreviousFinger != -1) { return false; }
				PreviousFinger = SteeringFinger;
				PreviousDirection = Direction;
				SteeringFinger = Finger;
				Move(Finger, Button);
				return true;
			}
			for (auto& F : Fingers)
			{
				if (F.Finger != -1) { continue; }
				F = { Finger, Button };
				Buttons.Press(Button);
				if (Button == C::Start) { StartPending = true; }
				return true;
			}
			return false;
		}
		constexpr void Move(int Finger, C Hit)
		{
			if (Finger < 0) { return; }
			if (Finger == PreviousFinger) { PreviousDirection = Hit; return; }
			if (Finger != SteeringFinger) { return; }
			if (Direction != Layout::None) { Buttons.Release(Direction); }
			Direction = Hit == C::Left || Hit == C::Right ? Hit : Layout::None;
			if (Direction != Layout::None) { Buttons.Press(Direction); }
		}
		constexpr void End(int Finger, C Hit, bool Cancel = false)
		{
			if (Finger < 0) { return; }
			if (Finger == PreviousFinger)
			{
				PreviousFinger = -1;
				PreviousDirection = Layout::None;
				return;
			}
			if (Finger == SteeringFinger)
			{
				Move(Finger, PreviousDirection);
				SteeringFinger = PreviousFinger;
				PreviousFinger = -1;
				PreviousDirection = Layout::None;
				return;
			}
			for (auto& F : Fingers)
			{
				if (F.Finger != Finger) { continue; }
				Buttons.Release(F.Button);
				if (Cancel && F.Button == C::Start) { StartPending = false; }
				if (Cancel && F.Button == C::Nitro) { Buttons.NitroPulse = 0; }
				if (!Cancel && F.Button == Hit && IsCommand(Hit))
				{
					Buttons.Click(Hit);
				}
				Buttons.Armed &= ~Bit(F.Button);
				F = {};
				return;
			}
		}

		// A finger that pressed START never makes the next NITRO button look held.
		constexpr bool Lit(C Button, bool Starting, bool Unavailable) const
		{
			return !Unavailable && Buttons.IsHeld(Button == C::Nitro && Starting ? C::Start : Button);
		}

		constexpr Inputs Drive(Inputs Physical, bool Auto, bool Countdown, float Tilt, bool& ManualLaunch, bool StartWindow = false)
		{
			Inputs Out = Buttons.Read(Physical);
			if (Auto && SteeringFinger < 0 && Physical.Steer == 0.f) { Out.Steer = Tilt; }
			// Keep an in-window tap until GO, even if released between two input ticks.
			// Start and nitro have distinct finger ownership across the transition.
			if (!StartWindow || Out.Brake > 0.f || !Auto) { StartPending = false; }
			ManualLaunch = Out.Brake <= 0.f && (Physical.Throttle > .5f || StartPending);
			if (!Countdown) { StartPending = false; }
			if (Auto && !Countdown && Out.Brake <= 0.f) { Out.Throttle = 1.f; }
			return Out;
		}
	};
}
