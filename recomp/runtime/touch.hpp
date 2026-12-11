// The Android touch controls' Wii Remote buttons (android_touch.cpp), worked
// out without Android or the game, so the desktop's tests check them
// (recomp/tests/touch_test.cpp). Runtime code: no std::format.
#pragma once

#include <cstdint>

#include "input.hpp"

namespace qilin::rt {

// What the overlay can press (the app's TouchLayout.java sends these bits):
// A and B, the d-pad for the game's menus, and -, HOME and +. Not 1 and 2,
// which the game doesn't use. A+B is one button there, both bits at once.
inline constexpr uint16_t kTouchButtons = kButtonA | kButtonB | kButtonUp | kButtonDown | kButtonLeft | kButtonRight |
                                          kButtonMinus | kButtonHome | kButtonPlus;

// The buttons the game sees from the overlay: none while the touch controls
// are off (a controller plays), the app is in the background, or the
// settings menu is open or asked for (the fingers are the menu's then);
// else what the fingers hold, past any bit the overlay can't press.
inline uint16_t touch_buttons(uint32_t held, bool enabled, bool resumed, bool menu) {
    if (!enabled || !resumed || menu) return 0;
    return static_cast<uint16_t>(held & kTouchButtons);
}

}  // namespace qilin::rt
