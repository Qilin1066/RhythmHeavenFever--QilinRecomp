// Pausing the game for the settings menu (pause.cpp). The game's thread parks
// at the end of a frame, the one point where the renderer has nothing in
// hand, so the main thread can draw the menu with it. Only one guest thread
// runs at a time and the parked one holds the run token, so the whole game
// stands still; the time base stops too, so no time passes for it (its
// clock, alarms and the audio clock go on from where they were).
// Runtime code: no std::format.
#pragma once

#include <cstdint>

namespace qilin::rt {

// The main thread: ask for the pause, or end it.
void request_pause(bool on);
// The main thread: another window has the focus and the settings ask to pause then (pause_unfocused).
// Apart from the menu's: the game parks while either asks.
void request_focus_pause(bool on);
// Any thread: the graphics device is lost (gx_vulkan.hpp), until everything is made again.
void request_lost_pause(bool on);
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
// The main thread, on iPadOS and Android: the app went to the background
// (true) or came back (false). Apart from the menu's: the game parks while
// either asks.
void request_background_pause(bool on);
#endif
#if defined(QILIN_IOS)
// iPadOS: the same for the system interrupting the sound (a call, an alarm, Siri):
// a rhythm game mustn't run on in silence.
void request_interruption_pause(bool on);
#endif
// The main thread: whether the game has parked (the renderer is the main
// thread's until the pause ends).
bool game_parked();
// The game's thread, at the end of each frame: parks while a pause is asked for.
void park_if_requested();
// Whether a pause is asked for (the renderer drains its queue before parking).
bool pause_requested();
// How many frames the game has ended (park_if_requested's calls), from any
// thread: the watchdog's sign that the game is going on (host.cpp).
uint64_t frames_ended();

}  // namespace qilin::rt
