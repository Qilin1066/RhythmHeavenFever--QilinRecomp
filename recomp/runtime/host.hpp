// The host side (host.cpp, SDL3): a window, audio output and the keyboard.
// Windowing has to live on the process's main thread on some platforms, so
// with a window the game runs on a thread of its own. QILIN_HEADLESS=1 (or a
// QILIN_HEADLESS_ONLY build) runs without any of it, as before.
// Runtime code: no std::format.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace qilin::rt {
class ScreenTouch;
}

namespace qilin::rt::host {

inline constexpr unsigned kRemoteChannels = 4;

// Set by run() once the window is up: how report_stop shows what stopped the
// game (show_fatal, below). Unset in the tests and windowless runs.
inline void (*g_show_stop)(const char* message) = nullptr;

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
inline void stop_rumble() {}
inline void save_pipelines() {}
inline void show_fatal(const char*) {}
#else
// Every controller's motors off now, from any thread: as the program ends
// (no teardown runs), so none goes on buzzing after the game has gone.
void stop_rumble();
// The renderer's pipelines made since its last save written now, as the program ends (any thread):
// without it those of the last seconds were compiled again, with a stutter, at the next start.
void save_pipelines();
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
// What stopped the game, shown before the program ends; once, from any
// thread. Android: nobody sees the app's log (said with how to save it). The
// desktops: in a message box naming the log, unless the player kit's
// launcher started the game (it shows the stop itself) or the run is
// scripted (no window, a hidden one, the bot).
void show_fatal(const char* message);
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
// The same of one controller (0: not open), by the names the settings give its buttons.
uint32_t pad_bits_of(uint32_t joystick);
void controls_changed();
// Every controller lets its Wii Remote go, and takes the lowest free one at its next press in the game (the main thread).
void choose_controllers_again();
// The controllers' motors for a moment at the strength set (the menu's "Try the rumble"; the main thread).
void try_rumble();
// One controller's motor for a moment (an SDL_JoystickID; the menu's "Which one is it?"; the main thread).
void rumble_one(uint32_t id);
// The buttons on the screen where they are now, for the menu to draw (null: none are shown; the main thread).
const ScreenTouch* screen_touch();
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
// The Wii Remote channel a controller (an SDL_JoystickID) plays, for the menu; -1 while it has
// none (no press yet, or every one taken).
int controller_channel(uint32_t id);
// The sound output as it is now, for the menu (main thread): open, Windows' exclusive mode, the
// short device buffer asked for, on the settings' device by name, the device name it was opened
// for (empty: the system's default), and the least latency it can be held at (ms).
struct AudioOutput {
    bool open = false, exclusive = false, short_buffer = false, on_chosen_device = false;
    std::string device;
    int floor_ms = 0;
    int cushion_ms = 0;  // held ahead besides, after the sound ran short (audio_health.hpp)
    uint64_t gaps = 0;   // how often it ran short since the game started
};
AudioOutput audio_output();
// The same in a line for a report (English): the output's kind, rate and delay, and its gaps.
std::string sound_report();
// The playback devices connected now, by SDL's number, each named as the settings keep it (two of
// one name listed apart: window_place.hpp).
std::vector<std::pair<uint32_t, std::string>> sound_devices();
// Linux: the controllers connected that this account may not read, so SDL doesn't mention them (the
// menu says what to do). Empty elsewhere.
std::vector<std::string> refused_pads();
// The menu closing (the game still parked): the output is opened again if its device, the short
// device buffer (a latency under 30 ms) or exclusive mode changed. An exclusive output open now
// is kept until the next start.
void audio_settings_changed();
// The window moved to a display (an SDL_DisplayID), centred there, full screen again there if it
// was, and made smaller where it wouldn't fit it.
void place_window(uint32_t display);
#endif

}  // namespace qilin::rt::host
