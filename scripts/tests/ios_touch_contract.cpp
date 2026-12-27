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
	if (S.Read().Steer != 0.f || S.Read().Throttle != 0.f || S.Read().Brake != 1.f) return false;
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
