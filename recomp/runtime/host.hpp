// The host side (host.cpp, SDL3): a window, audio output and the keyboard.
// Windowing has to live on the process's main thread on some platforms, so
// with a window the game runs on a thread of its own. QILIN_HEADLESS=1 (or a
// QILIN_HEADLESS_ONLY build) runs without any of it, as before.
// Runtime code: no std::format.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace qilin::rt::host {

inline constexpr unsigned kRemoteChannels = 4;

#ifdef QILIN_HEADLESS_ONLY
inline bool windowed() { return false; }
inline uint16_t keyboard_buttons() { return 0; }
inline uint16_t take_key_taps() { return 0; }
inline uint16_t take_pad_taps(unsigned) { return 0; }
inline int controller_battery(unsigned) { return -1; }
inline void play_audio(const int16_t*, uint32_t) {}
inline bool controller_connected(unsigned) { return false; }
inline uint16_t controller_buttons(unsigned) { return 0; }
inline void rumble(unsigned, bool) {}
#else
// The Wii Remote's rumble, on the controller playing it (if it can).
void rumble(unsigned channel, bool on);
// Whether this run has a window, audio and the keyboard.
bool windowed();
// Opens the window, the renderer and audio on the main thread, runs `game`
// on its own host thread, and handles the window's events here until the
// window closes, which ends the process. Returns false (with the reason on
// stderr) if the window or the renderer can't start.
bool run(const std::function<void()>& game);
#if defined(QILIN_IOS)
// QILIN_IOS_SELFTEST=1 with no game data (CI's Simulator): the window, the
// renderer (MoltenVK's device), the sound and the settings menu made as
// run() makes them, and frames presented as the menu presents them with the
// game parked; logs QILIN_IOS_SELFTEST lines and ends the program (exit 0)
// if it gets through, else returns false.
bool self_test_display();
#endif
#if defined(QILIN_ANDROID)
// Android: nobody sees the app's log, so what stopped the game is shown
// before the app ends (with how to save the log); once, from any thread.
void show_fatal(const char* message);
#endif
// qilin_run --controllers: lists the game devices SDL sees and shows the
// Wii Remote buttons the controllers make as they're pressed, for `seconds`.
bool test_controllers(unsigned seconds);
// Physical gamepads by Wii Remote channel, using the button bits in input.hpp.
bool controller_connected(unsigned channel);
uint16_t controller_buttons(unsigned channel);
// Player one's keyboard, mouse and touch input.
uint16_t keyboard_buttons();
// The game's thread, at each remote report (wpad.cpp): the keyboard's buttons pressed since the
// last call, held or not now (a tap shorter than the reports' 5 ms, or than the main loop's pass).
uint16_t take_key_taps();
// The same for the controller playing a channel: its buttons pressed since the last call (a
// press and release SDL delivered together, or both between two reports).
uint16_t take_pad_taps(unsigned channel);
// The battery of the controller playing a channel, in percent, while it runs on its battery;
// -1 when unknown, wired, charging or no controller (the Wii Remote's then reads full).
int controller_battery(unsigned channel);
// Plays stereo 16-bit frames (host byte order, left then right).
void play_audio(const int16_t* lr, uint32_t frames);
// For the settings menu (the main thread): the controllers' buttons held now
// (settings.hpp's PadButton bits, the mouse's left button as kPadClick), and
// the bindings changed (the tables are made again).
uint32_t pad_bits_held();
void controls_changed();
// The menu's frame-time readout: the live sound lag (ms queued) and the
// display's refresh (Hz, 0 if unknown).
double audio_queued_ms();
// The output device's own buffer after the queue, in ms (one period; 0 if unknown): the F3
// readout's sound lag is the two together.
double audio_device_ms();
double display_hz();
#if defined(QILIN_IOS)
// iPadOS: what the system's sound path adds after the queue, in ms (SDL's
// AudioQueue buffers, the audio session's I/O buffer and the output's own
// latency, as the session reports them now); 0 with no sound device.
int sound_path_ms();
#endif
// What the display does now, in a sentence (the refresh, the lock), and the
// menu's refresh settings changed: the mode and the lock are worked out again.
const std::string& mode_note();
void display_settings_changed();
#endif

}  // namespace qilin::rt::host
