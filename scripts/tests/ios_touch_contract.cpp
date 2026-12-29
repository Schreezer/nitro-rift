// Portable compile-time contract tests against the exact engine-independent touch input state.
#include "../../Game/Source/NeonApex/Private/ApexMobileInput.h"

using namespace ApexMobile;
constexpr bool test_two_thumb_chords()
{
	State S;
	S.Press(Control::Right); S.Press(Control::Gas);
	if (S.Read().Steer != 1.f || S.Read().Throttle != 1.f) return false;
	S.Release(Control::Gas); S.Press(Control::Nitro);
	if (!S.Read().Nitro || S.Read().Throttle != 1.f || S.Read().Steer != 1.f) return false;
	S.Release(Control::Nitro); S.Press(Control::Drift);
	if (!S.Read().Drift || S.Read().Throttle != 1.f || S.Read().Steer != 1.f) return false;
	S.Release(Control::Right);
	return S.Read().Steer == 0.f && S.Read().Drift;
}
constexpr bool test_brake_and_opposing_steer()
{
	State S;
	S.Press(Control::Left); S.Press(Control::Right);
	S.Press(Control::Gas); S.Press(Control::Nitro); S.Press(Control::Brake);
	if (S.Read().Steer != 0.f || S.Read().Throttle != 0.f || S.Read().Brake != 1.f || S.Read().Nitro) return false;
	S.Release(Control::Right); S.Release(Control::Brake);
	return S.Read().Steer == -1.f && S.Read().Throttle == 1.f && S.Read().Brake == 0.f;
}
constexpr bool test_command_single_use()
{
	State S;
	S.Press(Control::Pause); S.Release(Control::Pause);
	if (S.Consume(Control::Pause)) return false;
	S.Click(Control::Pause);
	if (!S.Consume(Control::Pause) || S.Consume(Control::Pause)) return false;
	S.Click(Control::Pause);
	return !S.Consume(Control::Pause);
}
constexpr bool test_background_cancellation()
{
	State S;
	S.Press(Control::Reset); S.Press(Control::Gas); S.Press(Control::Left); S.Press(Control::Drift); S.Press(Control::Nitro);
	S.Clear();
	S.Release(Control::Reset); S.Click(Control::Reset);
	const Inputs I = S.Read();
	return !S.Consume(Control::Reset) && !I.Drift && !I.Nitro && I.Throttle == 0.f && I.Brake == 0.f && I.Steer == 0.f;
}
static_assert(test_two_thumb_chords(), "two-thumb gas/boost/drift");
static_assert(test_brake_and_opposing_steer(), "brake wins and opposite directions cancel");
static_assert(test_command_single_use(), "one-shot action only after an armed click");
static_assert(test_background_cancellation(), "no stale commands and holds after overlay lifecycle reset");

constexpr bool test_nitro_tap_survives_tick()
{
	State S;
	S.Press(Control::Nitro); S.Release(Control::Nitro);
	if (!S.Read().Nitro) return false;
	return !S.Read().Nitro;
}
static_assert(test_nitro_tap_survives_tick(), "fast nitro tap must survive until the next input sample");

constexpr bool test_mixed_input_priority()
{
	State S;
	S.Press(Control::Brake);
	const Inputs PadBoost{1.f, 0.f, -.5f, false, true};
	const Inputs Blocked = S.Read(PadBoost);
	if (Blocked.Nitro || Blocked.Throttle || !Blocked.Brake || Blocked.Steer != -.5f) return false;
	S.Release(Control::Brake);
	if (S.Read(PadBoost).Nitro) return false;
	S.Read();
	if (!S.Read(PadBoost).Nitro) return false;

	S.Clear();
	S.Press(Control::Nitro);
	const Inputs PadBrake{.5f, .3f, .5f, false, false};
	const Inputs Stop = S.Read(PadBrake);
	if (Stop.Nitro || Stop.Throttle || Stop.Brake != .3f) return false;
	const Inputs Held = S.Read();
	if (Held.Nitro || Held.Throttle) return false;
	S.Release(Control::Nitro);
	S.Read();
	S.Press(Control::Nitro);
	return S.Read().Nitro;
}

constexpr bool test_discard_braked_pulse()
{
	State S;
	S.Press(Control::Nitro);
	S.Release(Control::Nitro);
	if (S.Read({0, 1, 0, false, false}).Nitro || S.Read().Nitro) return false;
	S.Press(Control::Nitro);
	S.Release(Control::Nitro);
	return S.Read().Nitro && !S.Read().Nitro;
}

static_assert(test_mixed_input_priority(), "mixed input brake prevents ignition until a fresh press");
static_assert(test_discard_braked_pulse(), "no queued shockwave after braking");
