// c++ -std=c++17 -Wall -Wextra -Werror -pedantic -fsyntax-only scripts/tests/mac_pad.cpp
#include "../../Game/Source/NeonApex/Private/ApexPadMacPolicy.h"

using ApexPadMac::UsingPad;
using ApexPadMac::NitroAccent;

constexpr bool Nitro = UsingPad(false, true, false, false, true, 1.f);
static_assert(Nitro);
static_assert(UsingPad(Nitro, false, false, true, false, 2.f));    // MouseX after Square
static_assert(UsingPad(Nitro, false, true, false, true, 1.f));      // mouse click
static_assert(UsingPad(Nitro, false, false, false, false, 0.f));    // keyboard release
static_assert(UsingPad(Nitro, true, false, true, false, 0.f));      // stick centered
constexpr bool Keyboard = UsingPad(Nitro, false, false, false, true, 1.f);
static_assert(!Keyboard);
static_assert(!UsingPad(Keyboard, true, false, false, false, 0.f)); // late pad release
static_assert(!UsingPad(Keyboard, true, false, true, false, .3f));   // stick drift
static_assert(UsingPad(Keyboard, true, false, true, false, -.31f));  // steering left
static_assert(UsingPad(Keyboard, true, false, true, false, .8f));    // throttle
static_assert(NitroAccent(0.f, 0.f) == 0.f);
static_assert(NitroAccent(0.f, .5f) == .3f);
static_assert(NitroAccent(0.f, .75f) > NitroAccent(0.f, .5f));
static_assert(NitroAccent(0.f, 1.f) == .6f);
static_assert(NitroAccent(.8f, 1.f) == .8f);                       // preserve stronger tyre buzz
