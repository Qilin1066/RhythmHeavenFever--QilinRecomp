// The Android touch controls (android_touch.cpp; Mario Kart: Double Dash!!
// QilinRecomp's bridge, for a rhythm game): the app's overlay
// (tools/player-kit/android, TouchLayout.java) says through JNI which Wii
// Remote buttons the fingers hold, and the remote's report reads them as it
// is made. Runtime code: no std::format.
//
// Rhythm games are played to the millisecond, so a touch goes straight into
// the remote's state: an atomic word, written on Android's UI thread as the
// finger lands and read by WPADRead (through host::keyboard_buttons) at the
// remote's next report, 5 ms at most. Nothing waits for the main loop or the
// next frame.
#pragma once

#include <cstdint>

namespace qilin::rt::android_touch {

// The game's thread, at each report: the buttons the touch controls hold
// (input.hpp's bits; none while they are off, the app is in the background,
// or the settings menu is open or asked for: touch.hpp's touch_buttons).
uint16_t buttons();
// The game's thread, once a report: the buttons a finger pressed since the last call, held now
// or not (a tap whose landing and lifting Android delivered together), past the same gate.
uint16_t take_taps();

// The main thread, once a pass of its loop: whether the Settings button
// asked for the menu (once), and whether the menu is open or opening now.
bool take_menu_request();
void set_menu(bool active);

// Android's UI thread (GameActivity's JNI calls):
// the buttons the fingers hold (input.hpp's bits);
void set_buttons(uint32_t held);
// the launcher's "Use touch controls" (off: a controller plays);
void configure(bool touch);
// the activity in front (true) or not: nothing stays held across the background;
void set_resumed(bool resumed);
// the Settings button: the menu toggled by the main thread, and the
// fingers' buttons let go of at once;
void request_menu();
// whether the menu is open or asked for (the overlay hides then, so taps reach the menu).
bool menu_active();

}  // namespace qilin::rt::android_touch
