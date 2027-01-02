// The host side on SDL3 (host.hpp): the window and its events, audio out,
// and the keyboard and controllers as the Wii Remote. It follows the other
// Qilin recomps: the window is named after the game and opens at the largest
// whole multiple of the picture that fits the display; F11 or Alt+Enter
// switch borderless fullscreen; any controller SDL knows is read through its
// standard layout; the keyboard drives player 1 too, so no controller is
// needed. Runtime code: no std::format.
#include "host.hpp"
#include "qilin/host/thread_priority.hpp"
#include "audio_band_limit.hpp"
#include "game_mode.hpp"
#include "playing_device.hpp"
#include "audio_clock.hpp"
#include "audio_gap.hpp"
#include "seats.hpp"
#include "screen_touch.hpp"
#include "audio_health.hpp"
#include "audio_queue_recovery.hpp"
#include "audio_shape.hpp"
#include "env_flag.hpp"
#include "file_worker.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#if defined(__linux__) && !defined(__ANDROID__)
#include <unistd.h>
#endif

#include "bot.hpp"
#include "console.hpp"
#if defined(_WIN32)
#include "wasapi.hpp"
#endif
#if defined(QILIN_IOS)
#include "ios.hpp"
#include "pause.hpp"
#endif
#if defined(QILIN_ANDROID)
#include "android_touch.hpp"
#endif
#include "guest.hpp"
#include "gx_vulkan.hpp"
#include "host_end.hpp"
#include "host_says.hpp"
#include "input.hpp"
#include "linux_pads.hpp"
#include "machine.hpp"
#include "menu.hpp"
#include "menu_chord.hpp"
#include "native.hpp"
#include "path.hpp"
#include "phone.hpp"
#include "picture_rate.hpp"
#include "report.hpp"
#include "restart.hpp"
#include "rumble_knock.hpp"
#include "start_steps.hpp"
#include "screen_rest.hpp"
#include "pause.hpp"
#include "nand.hpp"
#include "settings.hpp"
#include "short_memory.hpp"
#include "window_place.hpp"
#include "power_source.hpp"  // (last: Windows' macros reach none of the others)

namespace qilin::rt::host {

namespace {

constexpr const char* kGameName = "Beat the Beat: Rhythm Paradise";

SDL_Window* g_window = nullptr;
// Opened by the main thread (open_audio, again later if the device couldn't
// be opened at start), used by the game's (play_audio).
std::atomic<SDL_AudioStream*> g_audio{nullptr};
// Each output opened gets the next number: play_audio's clock starts again for a new one even if
// it was given the address a destroyed one had.
std::atomic<uint32_t> g_audio_serial{0};
// Outputs let go of (their device lost or stalled), destroyed by the main thread once the game's
// thread can't be in play_audio with one (reap_audio). Before, each was left for good: a stream,
// its buffers and SDL's device for every unplug, Bluetooth drop or default-output change.
std::atomic<int> g_in_play_audio{0};
std::mutex g_retired_lock;
std::vector<SDL_AudioStream*> g_retired;
void retire_audio(SDL_AudioStream* stream) {
    if (!stream) return;
    std::lock_guard lock(g_retired_lock);
    g_retired.push_back(stream);
}
// The main thread, each pass. g_audio no longer names a retired stream (it was swapped out
// first), and play_audio counts itself in before it reads g_audio (both sequentially
// consistent): with none counted in now, any later call reads the new pointer.
void reap_audio() {
    std::vector<SDL_AudioStream*> done;
    {
        std::lock_guard lock(g_retired_lock);
        if (g_retired.empty() || g_in_play_audio.load() != 0) return;
        done.swap(g_retired);
    }
    for (SDL_AudioStream* stream : done) SDL_DestroyAudioStream(stream);
}
// How late the game's sound and the device's reads come, and the reads that found too little: said
// in the log by the main thread (report_sound).
SoundWatch g_watch;
std::atomic<int> g_held_ms{0};    // the sound queued ahead as play_audio holds it now (the setting, the floor, the cushion)
std::atomic<int> g_cushion_ms{0};  // of it, what crackling added (AudioCushion)
std::atomic<PowerSource> g_power{PowerSource::unknown};  // read by run()'s watching thread
GapTail g_gap_tail;  // the sound's last frame, for the device's thread to let die away where the next comes too late
qilin::PlayingDevice g_playing_on;  // the shared output's device as its reads last had it (playing_device.hpp)
// The device's thread, before each read of the output's stream (SDL's, or wasapi.cpp's): `missing`,
// the bytes it wants beyond what is queued.
void SDLCALL on_device_read(void*, SDL_AudioStream* stream, int missing, int) {
    SDL_AudioSpec on{};
    int frames = 0;
    if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &on, &frames)) g_playing_on.set({on.freq, frames, on.channels});
    if (pause_requested()) g_watch.restart();  // (parked, the game makes none)
    else g_watch.device_read(SDL_GetTicksNS(), missing > 0);
    // The queue ends within this read (the game late, or parked): the last sample dies away over 4 ms. Cut off in
    // the middle of a wave, every gap cracked, as did opening the menu. What the device wants and no more, so the
    // queue is as empty after it.
    if (missing > 0) {
        int16_t tail[2 * GapTail::kFrames];
        if (const unsigned n = g_gap_tail.fill(tail, unsigned(missing + 3) / 4)) SDL_PutAudioStreamData(stream, tail, int(n * 4));
    }
}
std::atomic<int> g_floor_ms{0};  // the least latency the open device can be held at (open_audio)
// The output is on the settings' sound device by name (main thread; open_audio): false while it
// is on the default because that device wasn't there, so its return can be followed.
bool g_on_chosen_device = false;
// What the open output was asked for (main thread; open_audio): the settings' device by name, the
// short device buffer, exclusive mode. The menu's changes to them are compared with these as it
// closes (audio_settings_changed), and the output opened again if one differs.
std::string g_opened_device;
bool g_opened_short = false, g_opened_exclusive = false, g_opened_raw = false;
bool g_settings_reopen = false;  // the output is being opened again for the settings (its log says so)
#if !defined(QILIN_IOS)
bool g_device_came = false;  // a device was plugged in with no output open (follow_chosen_device, open_audio_aside)
#endif
#if !defined(QILIN_IOS)  // (iOS follows its audio session's routes instead: g_ios_device_ms)
double g_device_period_ms = 0;   // the shared output's period, as last read (main thread; follow_audio_period)
int g_device_hz = 0;             // its rate and name, read with it
std::string g_device_name;
#endif
std::atomic<double> g_audio_ms{0};    // the sound queued, smoothed (the F3 readout)
std::atomic<double> g_display_hz{0};  // the window's display's refresh now (the F3 readout)
#if defined(_WIN32)
std::atomic<bool> g_exclusive{false};  // g_audio feeds wasapi.cpp's exclusive output, not an SDL device
#endif
// Every gamepad SDL knows is opened (main thread). A pad plays a Wii Remote
// from its first press, on the lowest free channel, and keeps that channel
// until it is unplugged: taking pads in the order SDL lists them went wrong
// on computers with other game devices (a virtual pad or a wheel listed first
// took player one's place and the real controller was never read). What a
// pad holds as it opens (a wheel's pedal or a drifting stick at rest) is no
// press until it has been let go.
struct OpenPad {
    SDL_Gamepad* pad;
    uint32_t idle;  // pad_bits held since it opened, not yet released
    std::array<uint32_t, 4> faces;  // the PadButton bits of its south, east, west and north buttons (face_layout)
    uint32_t axes = 0;  // the triggers' and the stick's bits as last read (pad_bits: their hysteresis)
    uint32_t axis_taps = 0;  // the axes' press bits as their last events left them: a press is a crossing
    MenuChord chord{};  // Back and Start, which together open the menu and then are no buttons of the game's
};
std::vector<OpenPad> g_open;
LostSeats g_lost_seats;   // the main thread
std::string g_pad_news;   // the main thread: who a controller that took a Wii Remote plays, to be said
// The number pad as the other player's Wii Remote (settings: second_keyboard). There from its first press, as a controller is.
std::atomic<uint16_t> g_second_keys{0}, g_second_taps{0};
std::atomic<bool> g_second_there{false};
static_assert(SDL_SCANCODE_KP_MINUS == 86 && SDL_SCANCODE_KP_ENTER == 88 && SDL_SCANCODE_KP_1 == 89 && SDL_SCANCODE_KP_0 == 98 &&
              SDL_SCANCODE_KP_PERIOD == 99);  // (number_pad_button's)
unsigned second_keyboard_channel() { return keyboard_channel() == 0 ? 1u : 0u; }
// Whether a Wii Remote is a keyboard's alone. (The first is shared with a controller: one player has both at hand.)
bool keyboards_own(unsigned ch) { return ch == 1 && (keyboard_channel() == 1 || settings().second_keyboard); }
// A pad's own name for LostSeats: its serial number where it has one, and its model.
std::string pad_identity(SDL_Gamepad* pad) {
    const char* const serial = SDL_GetGamepadSerial(pad);
    const char* const name = SDL_GetGamepadName(pad);
    return std::to_string(SDL_GetGamepadVendor(pad)) + ":" + std::to_string(SDL_GetGamepadProduct(pad)) + ":" + (serial ? serial : "") + ":" +
           (name ? name : "");
}
std::array<SDL_Gamepad*, kRemoteChannels> g_pads{};  // by channel: keep a player's slot when another pad leaves
constexpr uint32_t kPadConnected = 1u << 16;
std::array<std::atomic<uint32_t>, kRemoteChannels> g_pad_state{};
// A controller's presses not yet seen by a remote report, by channel (take_pad_taps), as the
// keyboard's (g_key_taps): SDL's state is read after every event pumped, so a button pressed and
// let go within one pump, or between two 5 ms reports, was never seen by the game.
std::array<std::atomic<uint16_t>, kRemoteChannels> g_pad_taps{};
// The battery of each channel's controller in percent, -1 if unknown (controller_battery).
std::array<std::atomic<int>, kRemoteChannels> g_battery{-1, -1, -1, -1};
std::array<std::atomic<bool>, kRemoteChannels> g_rumble{};
// Switched on since the main thread last looked: a knock shorter than its pass (on and off again before it came round)
// was never felt.
std::array<RumbleKnock, kRemoteChannels> g_rumble_knock{};
std::atomic<bool> g_muted{false};  // the settings' muted, for the game's thread (the main thread's, each pass)
// The main thread: the controls that are no buttons of the remote's (kCtlMute and after), how often each was pressed in this pass.
std::array<unsigned, kControlCount - kCtlMute> g_own_pressed{};
std::string g_battery_low;  // the main thread: a controller's battery that runs low, to be said (update_battery)
BatteryLow<kRemoteChannels> g_battery_says;
std::atomic<uint16_t> g_keys{0}, g_mouse_buttons{0};
// The keyboard's presses not yet seen by a remote report (key_taps): a key pressed and let go
// between two reports, or both pumped before the main loop read the keyboard (its state is
// after every event pumped), still presses its button for one report. Before, such a quick
// tap was lost.
std::atomic<uint16_t> g_key_taps{0};
std::atomic<bool> g_unfocused{false};  // another window has the focus (settings: mute_unfocused)
uint32_t g_wake_event = 0;  // an SDL user event: something for the main thread to do

constexpr uint32_t kSampleRate = 32000;
constexpr int kBytesPerMs = kSampleRate * 4 / 1000;  // 16-bit stereo
static_assert(kBytesPerMs == AudioQueueClock::kQueueBytesPerMs);
// The audio clock. The game's DMA makes 32 kHz by its own clock (the time
// base); the sound card plays by its crystal. Left alone, the queue between
// them wanders (any lag from 0 to the cap, a different one each session) and
// then clicks as frames are dropped or run out. Instead it is held at the
// target (settings: audio latency_ms): the queue is filled to the target
// before playing starts, then SDL resamples by a ratio that follows the
// queue's average depth (at most 0.5% from the game's speed: inaudible).
// Running dry fills it back to the target with silence at once. Touched only
// from the DMA interrupt (one guest thread at a time) and open_audio.
struct AudioClock {
    SDL_AudioStream* stream = nullptr;  // the output this is for (a new one starts again)
    uint32_t serial = 0;  // and its number (g_audio_serial)
    AudioQueueClock queue;  // its depth, the ratio, the refill and the cap (audio_clock.hpp)
    uint32_t dropped_in_row = 0;  // frames dropped since the queue last took one (a device that stopped: play_audio)
    Joint joint;          // where blocks were dropped: no step in the wave
    float gain = -1;      // the volume the last sample was queued at (-1: a new output, which takes it at once)
} g_clock;
AudioBandLimit g_band_limit;  // the game's thread (play_audio): for a device of a low rate
AudioShaper g_shaper;  // the game's thread (play_audio): mono, the balance, the night mode
std::atomic<int> g_exclusive_hz{0};  // the exclusive output's rate, which SDL doesn't know
AudioCushion g_cushion;  // the game's thread (play_audio), kept from one output to the next

bool hidden();

// The Wii Remote's buttons, from the settings' bindings (settings.hpp's
// Controls): each key, controller button and the mouse's left button presses
// the controls it's bound to. Compiled into tables when the settings change
// (rebuild_controls); the main thread reads and updates them.
struct CompiledControls {
    std::vector<std::pair<SDL_Scancode, uint16_t>> keys;  // key -> Wii buttons
    std::array<uint16_t, 32> pad{};                       // PadButton bit index -> Wii buttons
    uint32_t chord_waits = 0;                             // of Back and Start, those the menu's chord may hold back (menu_chord.hpp)
    std::array<std::vector<SDL_Scancode>, kControlCount - kCtlMute> own_keys;  // those of kCtlMute and after, no buttons of the remote's
    std::array<uint32_t, kControlCount - kCtlMute> own_pad{};                  // and their PadButton bits
} g_controls;
std::atomic<uint32_t> g_pad_bits{0};  // the controllers' buttons held (PadButton bits), the mouse's as kPadClick
uint32_t g_mouse_held = 0;  // of the mouse's buttons, those down (kMouseBits)
uint32_t mouse_bit(uint8_t button) {
    switch (button) {
    case SDL_BUTTON_LEFT: return kPadClick;
    case SDL_BUTTON_RIGHT: return kMouseRight;
    case SDL_BUTTON_MIDDLE: return kMouseMiddle;
    case SDL_BUTTON_X1: return kMouseFour;
    case SDL_BUTTON_X2: return kMouseFive;
    default: return 0;
    }
}
uint32_t mouse_bits_now() {
    const SDL_MouseButtonFlags down = SDL_GetMouseState(nullptr, nullptr);
    uint32_t bits = 0;
    for (const int b : {SDL_BUTTON_LEFT, SDL_BUTTON_RIGHT, SDL_BUTTON_MIDDLE, SDL_BUTTON_X1, SDL_BUTTON_X2})
        if (down & SDL_BUTTON_MASK(b)) bits |= mouse_bit(uint8_t(b));
    return bits;
}

void rebuild_controls() {
    CompiledControls c;
    const Controls& from = settings().controls;
    for (unsigned i = 0; i < kControlCount; ++i) {
        const uint16_t button = control_button(Control(i));
        for (const Binding& b : from[i]) {
            if (b.kind == Binding::kKey) {
                const SDL_Scancode code = SDL_GetScancodeFromName(b.key.c_str());
                if (code == SDL_SCANCODE_UNKNOWN)
                    std::fprintf(stderr, "qilin_run: controls: SDL doesn't know a key named \"%s\" (%s): it does nothing\n",
                                 b.key.c_str(), control_name(Control(i)));
                else if (i >= kCtlMute) c.own_keys[i - kCtlMute].push_back(code);
                else c.keys.emplace_back(code, button);
            } else {
                const uint32_t bit = b.kind == Binding::kMouse && !b.pad ? uint32_t(kPadClick) : b.pad;
                if (i >= kCtlMute) c.own_pad[i - kCtlMute] |= bit;
                else if (bit) c.pad[std::countr_zero(bit)] |= button;
            }
        }
    }
    // (Only what the game doesn't judge by its moment: a player's Back or Start on A, B, 1, 2 or the D-pad goes at once.)
    constexpr uint16_t kUnjudged = kButtonPlus | kButtonMinus | kButtonHome;
    for (const uint32_t bit : {uint32_t(kPadBack), uint32_t(kPadStart)})
        if (!(c.pad[std::countr_zero(bit)] & ~kUnjudged)) c.chord_waits |= bit;
    g_controls = std::move(c);
}

void press_own(uint32_t bits) {
    for (size_t i = 0; i < g_own_pressed.size(); ++i)
        if (bits & g_controls.own_pad[i]) ++g_own_pressed[i];
}

// The key that switched full screen with Alt (Alt+Enter) while it stays down: it is no control
// then. Before, Enter (the remote's + by default) was read as held at the next key event (Alt
// let go first, or the key's own repeats while Alt+Enter was held), and the game paused.
SDL_Scancode g_fullscreen_key = SDL_SCANCODE_UNKNOWN;
// The controls' keys down as the menu closed: no controls until let go.
std::vector<SDL_Scancode> g_menu_keys;

void update_keys() {
    const bool* state = SDL_GetKeyboardState(nullptr);
    if (g_fullscreen_key != SDL_SCANCODE_UNKNOWN && !state[g_fullscreen_key]) g_fullscreen_key = SDL_SCANCODE_UNKNOWN;
    std::erase_if(g_menu_keys, [state](SDL_Scancode code) { return !state[code]; });
    uint16_t held = 0, second = 0;
    const bool two = settings().second_keyboard;
    for (const auto& [code, button] : g_controls.keys)
        if (state[code] && !(two && number_pad_button(code)) && code != g_fullscreen_key && std::ranges::find(g_menu_keys, code) == g_menu_keys.end()) held |= button;
    if (two)
        for (unsigned code = SDL_SCANCODE_KP_MINUS; code <= SDL_SCANCODE_KP_PERIOD; ++code)
            if (state[code] && code != unsigned(g_fullscreen_key) && std::ranges::find(g_menu_keys, SDL_Scancode(code)) == g_menu_keys.end())
                second |= number_pad_button(code);
    g_keys.store(held, std::memory_order_relaxed);
    if (second) g_second_there.store(true, std::memory_order_relaxed);
    if (!two) g_second_there.store(false, std::memory_order_relaxed), g_second_taps.store(0, std::memory_order_relaxed);
    g_second_keys.store(second, std::memory_order_release);
}

// Where a controller's A, B, X and Y are (settings.hpp's face_buttons): SDL3's
// buttons are by position, so a Switch Pro Controller's A (east) was pad:B,
// pressing the Wii Remote's B. By the letters SDL reads off the pad instead;
// a PlayStation pad's shapes stay by position. Again when SDL remaps it.
std::array<uint32_t, 4> face_layout(SDL_Gamepad* pad) {
    auto label = [pad](SDL_GamepadButton b) {
        switch (SDL_GetGamepadButtonLabel(pad, b)) {
        case SDL_GAMEPAD_BUTTON_LABEL_A: return FaceLabel::a;
        case SDL_GAMEPAD_BUTTON_LABEL_B: return FaceLabel::b;
        case SDL_GAMEPAD_BUTTON_LABEL_X: return FaceLabel::x;
        case SDL_GAMEPAD_BUTTON_LABEL_Y: return FaceLabel::y;
        case SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN: return FaceLabel::unknown;
        default: return FaceLabel::other;
        }
    };
    return face_buttons({label(SDL_GAMEPAD_BUTTON_SOUTH), label(SDL_GAMEPAD_BUTTON_EAST), label(SDL_GAMEPAD_BUTTON_WEST),
                         label(SDL_GAMEPAD_BUTTON_NORTH)});
}

// An axis as a button: pressed past half way, let go only below about a
// third, so a trigger or stick resting near half travel doesn't chatter (in a
// rhythm game every chatter was a press: RT is B by default). Where a trigger counts is the
// player's (settings: trigger_point), its release in the same proportion below.
constexpr int kAxisPress = 16000, kAxisRelease = 11500;
int trigger_press() { return kAxisPress * int(std::clamp(settings().trigger_point, 10u, 90u)) / 50; }
int release_of(int press) { return press * kAxisRelease / kAxisPress; }
bool axis_held(int travel, bool was_held, int press = kAxisPress) { return travel > (was_held ? release_of(press) : press); }

// A controller's buttons, by an Xbox pad's names (the face buttons as
// face_layout has them); the left stick counts as the d-pad past half way,
// as do the triggers as buttons. `axes`: those axes' bits last read, kept
// for their hysteresis.
uint32_t pad_bits(SDL_Gamepad* pad, const std::array<uint32_t, 4>& faces, uint32_t& axes) {
    uint32_t held = 0;
    auto button = [pad](SDL_GamepadButton b) { return SDL_GetGamepadButton(pad, b); };
    auto axis = [pad](SDL_GamepadAxis a) { return int(SDL_GetGamepadAxis(pad, a)); };
    const int x = axis(SDL_GAMEPAD_AXIS_LEFTX), y = axis(SDL_GAMEPAD_AXIS_LEFTY);
    uint32_t now = 0;
    const auto axis_bit = [&](int travel, uint32_t bit, int press = kAxisPress) {
        if (axis_held(travel, (axes & bit) != 0, press)) now |= bit;
    };
    const int trigger = trigger_press();
    axis_bit(-y, kPadUp);
    axis_bit(y, kPadDown);
    axis_bit(-x, kPadLeft);
    axis_bit(x, kPadRight);
    axis_bit(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER), kPadLT, trigger);
    axis_bit(axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER), kPadRT, trigger);
    axes = now;
    held |= now;
    if (button(SDL_GAMEPAD_BUTTON_DPAD_UP)) held |= kPadUp;
    if (button(SDL_GAMEPAD_BUTTON_DPAD_DOWN)) held |= kPadDown;
    if (button(SDL_GAMEPAD_BUTTON_DPAD_LEFT)) held |= kPadLeft;
    if (button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) held |= kPadRight;
    if (button(SDL_GAMEPAD_BUTTON_SOUTH)) held |= faces[0];
    if (button(SDL_GAMEPAD_BUTTON_EAST)) held |= faces[1];
    if (button(SDL_GAMEPAD_BUTTON_WEST)) held |= faces[2];
    if (button(SDL_GAMEPAD_BUTTON_NORTH)) held |= faces[3];
    if (button(SDL_GAMEPAD_BUTTON_START)) held |= kPadStart;
    if (button(SDL_GAMEPAD_BUTTON_BACK)) held |= kPadBack;
    if (button(SDL_GAMEPAD_BUTTON_GUIDE)) held |= kPadGuide;
    if (button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)) held |= kPadLB;
    if (button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) held |= kPadRB;
    if (button(SDL_GAMEPAD_BUTTON_LEFT_STICK)) held |= kPadL3;
    if (button(SDL_GAMEPAD_BUTTON_RIGHT_STICK)) held |= kPadR3;
    if (button(SDL_GAMEPAD_BUTTON_MISC1)) held |= kPadMisc;
    if (button(SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1)) held |= kPadP1;
    if (button(SDL_GAMEPAD_BUTTON_LEFT_PADDLE1)) held |= kPadP2;
    if (button(SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2)) held |= kPadP3;
    if (button(SDL_GAMEPAD_BUTTON_LEFT_PADDLE2)) held |= kPadP4;
    if (button(SDL_GAMEPAD_BUTTON_TOUCHPAD)) held |= kPadTouchpad;
    return held;
}

// The PadButton bit a button event is about (pad_bits' names), and the bit an
// axis event's value presses (from rest: the press threshold).
uint32_t button_bit(uint8_t b, const std::array<uint32_t, 4>& faces) {
    switch (b) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return kPadUp;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return kPadDown;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return kPadLeft;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return kPadRight;
    case SDL_GAMEPAD_BUTTON_SOUTH: return faces[0];
    case SDL_GAMEPAD_BUTTON_EAST: return faces[1];
    case SDL_GAMEPAD_BUTTON_WEST: return faces[2];
    case SDL_GAMEPAD_BUTTON_NORTH: return faces[3];
    case SDL_GAMEPAD_BUTTON_START: return kPadStart;
    case SDL_GAMEPAD_BUTTON_BACK: return kPadBack;
    case SDL_GAMEPAD_BUTTON_GUIDE: return kPadGuide;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return kPadLB;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return kPadRB;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return kPadL3;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return kPadR3;
    case SDL_GAMEPAD_BUTTON_MISC1: return kPadMisc;
    case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1: return kPadP1;
    case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1: return kPadP2;
    case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2: return kPadP3;
    case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2: return kPadP4;
    case SDL_GAMEPAD_BUTTON_TOUCHPAD: return kPadTouchpad;
    default: return 0;
    }
}
uint32_t axis_press_bit(uint8_t a, int value) {
    switch (a) {
    case SDL_GAMEPAD_AXIS_LEFTX: return value < -kAxisPress ? kPadLeft : value > kAxisPress ? kPadRight : 0;
    case SDL_GAMEPAD_AXIS_LEFTY: return value < -kAxisPress ? kPadUp : value > kAxisPress ? kPadDown : 0;
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: return value > trigger_press() ? kPadLT : 0;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: return value > trigger_press() ? kPadRT : 0;
    default: return 0;
    }
}

uint16_t remote_buttons(uint32_t bits) {
    uint16_t held = 0;
    for (uint32_t rest = bits; rest; rest &= rest - 1) held |= g_controls.pad[std::countr_zero(rest)];
    return held;
}

void apply_rumble();  // (below)
void update_battery();
constexpr uint32_t kMenuPair = kPadBack | kPadStart;
// A first Back or Start waits for its partner: the main loop comes round for it.
bool chord_waiting() {
    return std::ranges::any_of(g_open, [](const OpenPad& open) { return open.chord.waiting(); });
}

// Each channel's controller's battery (controller_battery): on joining, leaving, and SDL's
// battery events. Only while it runs on its battery: wired or charging reads unknown (full).
// 0% is unknown too: a controller that is playing isn't flat, and SDL says 0 for a battery whose
// capacity the system doesn't report (Windows.Gaming.Input's report without one, as a pad may
// give for a while after it connects). Taken for empty, it put up the low-battery warnings (the
// HOME Menu's, and the game's own when a second player joins Dual Play), which wait for player
// one's A, over a pad that was charged.
void update_battery() {
    for (unsigned ch = 0; ch < g_pads.size(); ++ch) {
        int percent = -1;
        if (g_pads[ch] && SDL_GetGamepadPowerInfo(g_pads[ch], &percent) != SDL_POWERSTATE_ON_BATTERY) percent = -1;
        if (percent <= 0) percent = -1;
        if (std::string low = g_battery_says.look(ch, g_pads[ch] != nullptr, percent); !low.empty()) g_battery_low = std::move(low);
        g_battery[ch].store(g_pads[ch] ? std::min(percent, 100) : -1, std::memory_order_relaxed);
    }
}

void update_pad() {
    bool joined = false;
    const uint32_t mouse = g_mouse_held;
    g_mouse_buttons.store(remote_buttons(mouse), std::memory_order_relaxed);
    uint32_t all_bits = mouse;
    // The keyboard moved to Wii Remote 2 (the menu's Dual Play, chosen while
    // a controller plays it): that controller lets it go and its next press
    // takes another, as one connected afterwards would. Kept, both played
    // Wii Remote 2 together and nothing played the other player's.
    if (constexpr unsigned keyboard = 1; keyboards_own(keyboard) && g_pads[keyboard]) {
        std::fprintf(stderr, "qilin_run: controller: %s gives Wii Remote %u to the keyboard: its next press takes another\n",
                     SDL_GetGamepadName(g_pads[keyboard]), keyboard + 1);
        g_pads[keyboard] = nullptr;
    }
    std::array<uint32_t, kRemoteChannels> by_channel{};
    for (auto& [pad, idle, faces, axes, axis_taps, chord] : g_open) {
        (void)axis_taps;  // (the events' crossings: pad_event)
        const uint32_t bits = pad_bits(pad, faces, axes);
        all_bits |= bits;
        idle &= bits;
        auto slot = std::find(g_pads.begin(), g_pads.end(), pad);
        if (slot == g_pads.end() && (bits & ~idle)) {  // its first press: the lowest free channel, if any is
            // (Wii Remote 1 is shared with the keyboard; Wii Remote 2, when the keyboard plays it, isn't.)
            slot = g_pads.begin();
            while (slot != g_pads.end() && (*slot || keyboards_own(unsigned(slot - g_pads.begin())))) ++slot;
            if (slot != g_pads.end()) {
                *slot = pad;
                joined = true;
                g_lost_seats.taken(unsigned(slot - g_pads.begin()));
                // (With two controllers, or a second player's, nothing in the picture said whose it was.)
                if (const char* const name = SDL_GetGamepadName(pad); g_open.size() > 1 || slot != g_pads.begin())
                    g_pad_news = std::string(name ? name : "?") + ": Wii Remote " + std::to_string(slot - g_pads.begin() + 1);
                SDL_SetGamepadPlayerIndex(pad, int(slot - g_pads.begin()));  // (its lights show whose it is)
                std::fprintf(stderr, "qilin_run: controller: %s plays Wii Remote %u\n", SDL_GetGamepadName(pad),
                             unsigned(slot - g_pads.begin()) + 1);
            }
        }
        // (What it held as it opened stays no press after it takes a channel too, until let go: a
        // trigger or a stick resting past half held B or a direction down for good.)
        const uint32_t game = (bits & ~uint32_t(kMenuPair)) | chord.held(bits & ~idle & kMenuPair, g_controls.chord_waits, SDL_GetTicks());  // (Back and Start: not while they may be the menu's)
        const uint32_t tapped = chord.take_taps();
        press_own(tapped);
        if (slot == g_pads.end()) continue;
        if (tapped) g_pad_taps[size_t(slot - g_pads.begin())].fetch_or(remote_buttons(tapped), std::memory_order_release);
        by_channel[size_t(slot - g_pads.begin())] = game & ~idle;
    }
    for (unsigned ch = 0; ch < g_pads.size(); ++ch)
        g_pad_state[ch].store(g_pads[ch] ? kPadConnected | remote_buttons(by_channel[ch]) : 0, std::memory_order_release);
    g_pad_bits.store(all_bits, std::memory_order_relaxed);
    // A pad taking a channel whose motor the game has on already: it rumbles now, not from the
    // game's next change of it.
    if (joined) {
        apply_rumble();
        update_battery();
    }
}
// A controller's button or axis event, for the game (the menu closed): the press it makes is
// kept for its channel's next remote report (take_pad_taps), so a press SDL delivers together
// with its release, or one shorter than a report, still reaches the game. Then the state as
// SDL has it now.
void pad_event(const SDL_Event& e) {
    const bool button = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    const SDL_JoystickID id = button ? e.gbutton.which : e.gaxis.which;
    SDL_Gamepad* pressed_on = nullptr;
    uint32_t bits = 0;
    if (button || e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION)
        for (OpenPad& open : g_open) {
            if (SDL_GetGamepadID(open.pad) != id) continue;
            if (button) {
                bits = button_bit(e.gbutton.button, open.faces);
                open.idle &= ~bits;  // pressed again: whatever it held as it opened was let go first
                if ((bits & kMenuPair) && open.chord.down(bits, g_controls.chord_waits, SDL_GetTicks())) bits = 0;  // (its tap comes from update_pad)
            } else {
                // A press when the axis crosses into it, not at every motion event past it (a
                // trigger's jitter held down made a tap each time: one press read as many).
                const uint32_t axis = axis_press_bit(e.gaxis.axis, -32768) | axis_press_bit(e.gaxis.axis, 32767);
                // With the held state's hysteresis: a bit already pressed stays so down to the
                // release travel (a trigger hovering near half was many presses).
                const int loose_value = int(std::clamp<int64_t>(int64_t(e.gaxis.value) * kAxisPress / kAxisRelease, -32768, 32767));
                const uint32_t now = axis_press_bit(e.gaxis.axis, e.gaxis.value) |
                                     (axis_press_bit(e.gaxis.axis, loose_value) & open.axis_taps);
                bits = now & ~open.axis_taps & ~open.idle;  // (a trigger resting past half stays no press)
                open.axis_taps = (open.axis_taps & ~axis) | now;
            }
            pressed_on = open.pad;
            break;
        }
    // The tap before the held state, as the keyboard's: a remote report between the two saw the
    // press held without its tap, and the tap arriving at the next report read as a second press.
    // A pad's first press takes its channel in update_pad, so its tap comes after that.
    const auto tap = [&] {
        if (!bits || !pressed_on) return false;
        const auto slot = std::find(g_pads.begin(), g_pads.end(), pressed_on);
        if (slot == g_pads.end()) return false;
        g_pad_taps[size_t(slot - g_pads.begin())].fetch_or(remote_buttons(bits), std::memory_order_release);
        return true;
    };
    press_own(bits);
    const bool tapped = tap();
    update_pad();  // (a first press takes a channel here)
    if (!tapped) tap();
}
// While the menu is up it takes the controllers' and the mouse's events (the
// game is paused and doesn't see them), but what is held is still followed
// here: setting a control in the menu reads the press from pad_bits_held, as
// does letting go after one was set. Before, nothing updated it while the
// menu was up, so a controller's button (or a click) never set a control.
// The game's own state (g_pad_state) and the channels are left alone: they
// are read again as the menu closes.
void update_held() {
    uint32_t all_bits = g_mouse_held;
    for (OpenPad& open : g_open) all_bits |= pad_bits(open.pad, open.faces, open.axes);
    g_pad_bits.store(all_bits, std::memory_order_relaxed);
}
void follow_held(const SDL_Event& e) {
    switch (e.type) {
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: update_held(); break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (const uint32_t bit = mouse_bit(e.button.button)) {
            g_mouse_held = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? g_mouse_held | bit : g_mouse_held & ~bit;
            update_held();
        }
        break;
    default: break;
    }
}
#if !defined(QILIN_ANDROID)
// The buttons on the screen (screen_touch.hpp; settings: touch_controls), while no controller is there to play.
ScreenTouch g_touch;                            // the main thread's
std::atomic<uint16_t> g_touch_buttons{0};       // what the fingers hold, for the game's thread
bool touch_plays() { return settings().touch_controls && g_open.empty(); }
void place_touch(SDL_Window* window) {
    SDL_Rect free{};
    if (!SDL_GetWindowSafeArea(window, &free) || free.w <= 0 || free.h <= 0) return;
    const float density = SDL_GetWindowPixelDensity(window), scale = SDL_GetWindowDisplayScale(window);
    g_touch.place(float(free.x), float(free.y), float(free.w), float(free.h), density > 0 && scale > 0 ? scale / density : 1.0f);
}
void let_go_touch() {
    g_touch.clear();
    g_touch_buttons.store(0, std::memory_order_relaxed);
}
// A finger's event over the game, in a window of `w` by `h` points. True: the settings menu is asked for.
bool finger_event(const SDL_Event& e, float w, float h) {
    const auto id = int64_t(e.tfinger.fingerID);
    const float x = e.tfinger.x * w, y = e.tfinger.y * h;
    bool menu = false;
    switch (e.type) {
    case SDL_EVENT_FINGER_DOWN: {
        const ScreenTouch::Press press = g_touch.down(id, x, y);
        // (The tap before the held state, as the keyboard's: pad_event.)
        if (const uint16_t taps = press.picture ? remote_buttons(kPadClick) : press.taps) g_key_taps.fetch_or(taps, std::memory_order_relaxed);
        menu = press.menu;
        break;
    }
    case SDL_EVENT_FINGER_MOTION:
        if (const uint16_t taps = g_touch.move(id, x, y)) g_key_taps.fetch_or(taps, std::memory_order_relaxed);
        break;
    default: g_touch.up(id); break;  // (lifted, or taken by the system)
    }
    g_touch_buttons.store(uint16_t(g_touch.held() | (g_touch.on_picture() ? remote_buttons(kPadClick) : 0)), std::memory_order_relaxed);
    return menu;
}
#endif
void remap_pad(SDL_JoystickID id) {
    for (OpenPad& open : g_open)
        if (SDL_GetGamepadID(open.pad) == id) open.faces = face_layout(open.pad);
}
const char* pad_type(SDL_Gamepad* pad) {
    const char* s = SDL_GetGamepadStringForType(SDL_GetGamepadType(pad));
    return s ? s : "unknown";
}

void attach_pad(SDL_JoystickID id) {
    for (const OpenPad& known : g_open)
        if (SDL_GetGamepadID(known.pad) == id) return;  // already open
    SDL_Gamepad* pad = SDL_OpenGamepad(id);
    if (!pad) {
        std::fprintf(stderr, "qilin_run: controller: a gamepad can't be opened (%s)\n", SDL_GetError());
        return;
    }
    const std::array<uint32_t, 4> faces = face_layout(pad);
    OpenPad open{pad, 0, faces};
    open.idle = pad_bits(pad, faces, open.axes);
    g_open.push_back(open);
    std::fprintf(stderr, "qilin_run: controller: %s (%s, %04X:%04X, face buttons %s) connected: its first press takes a Wii Remote\n",
                 SDL_GetGamepadName(pad), pad_type(pad), SDL_GetGamepadVendor(pad), SDL_GetGamepadProduct(pad),
                 faces == std::array<uint32_t, 4>{kPadA, kPadB, kPadX, kPadY} ? "by position" : "by label");
    if (const int had = g_lost_seats.back(pad_identity(pad)); had >= 0 && !g_pads[size_t(had)] && !keyboards_own(unsigned(had))) {
        g_pads[size_t(had)] = pad;
        SDL_SetGamepadPlayerIndex(pad, had);
        std::fprintf(stderr, "qilin_run: controller: it is back, and plays Wii Remote %d again\n", had + 1);
        update_pad();
        apply_rumble();
        update_battery();
        return;
    }
    update_pad();
}
void detach_pad(SDL_JoystickID id) {
    for (auto it = g_open.begin(); it != g_open.end(); ++it)
        if (SDL_GetGamepadID(it->pad) == id) {
            std::fprintf(stderr, "qilin_run: controller: %s disconnected\n", SDL_GetGamepadName(it->pad));
            // The channel's motor stays as the game set it: the keyboard's Wii Remote stays
            // connected without the pad, and a pad taking it over while the game holds the rumble
            // on rumbles at once (clearing it here left that pad still until the game's next
            // change). A remote that does disconnect has its motor stopped by WPAD itself.
            if (const auto slot = std::find(g_pads.begin(), g_pads.end(), it->pad); slot != g_pads.end()) {
                *slot = nullptr;
                g_lost_seats.left(pad_identity(it->pad), unsigned(slot - g_pads.begin()));
                g_pad_taps[static_cast<size_t>(slot - g_pads.begin())].store(0, std::memory_order_relaxed);
            }
            SDL_CloseGamepad(it->pad);
            g_open.erase(it);
            break;
        }
    update_pad();
    update_battery();
}
// A game device SDL sees but has no gamepad layout for (a wheel, a flight
// stick): said once, so it's known why it does nothing.
void note_joystick(SDL_JoystickID id) {
    if (SDL_IsGamepad(id)) return;
    const char* name = SDL_GetJoystickNameForID(id);
    std::fprintf(stderr,
                 "qilin_run: controller: %s isn't a gamepad SDL knows the layout of: not used (its line in a gamecontrollerdb.txt "
                 "next to the program gives it one)\n",
                 name ? name : "a game device");
}

// Before SDL starts: a gamecontrollerdb.txt in the program's folder is read as
// SDL starts. Its lines (SDL_GameControllerDB's, or a mapping tool's) give
// controllers SDL has no layout for one, so they can play.
// SDL_GAMECONTROLLERCONFIG_FILE in the environment, if set, wins.
void use_controller_db() {
    const char* folder = SDL_GetBasePath();
    if (!folder) return;
    const std::string path = std::string(folder) + "gamecontrollerdb.txt";
    if (!SDL_GetPathInfo(path.c_str(), nullptr) || SDL_getenv("SDL_GAMECONTROLLERCONFIG_FILE")) return;
    SDL_SetHint(SDL_HINT_GAMECONTROLLERCONFIG_FILE, path.c_str());
    std::fprintf(stderr, "qilin_run: controllers: layouts from %s too\n", path.c_str());
}

// The gamepads already connected, from SDL's list (not only its "added"
// events, which the Ghoulies recomp found it couldn't rely on at start-up).
// attach_pad skips one that is open already.
void attach_connected() {
    int n = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&n)) {
        for (int i = 0; i < n; ++i) attach_pad(ids[i]);
        SDL_free(ids);
    }
    if (SDL_JoystickID* ids = SDL_GetJoysticks(&n)) {
        for (int i = 0; i < n; ++i) note_joystick(ids[i]);
        SDL_free(ids);
    }
    for (const std::string& name : refused_pads())
        std::fprintf(stderr, "qilin_run: controller: %s is connected, but this account may not read it, so it isn't used: the steam-devices "
                             "package has the udev rules that allow it\n", name.c_str());
}

// The rumble is asked for a short while at a time and renewed by the main
// loop while the game holds it on (Punch-Out's and Ghoulies' lease): one
// request for 60 s, as before, left the controller buzzing for up to a
// minute if the game stalled or the main loop stopped, and went quiet after
// a minute of rumble the game still held. Off while the menu is open (the
// game is paused, and would hold it on for as long as the menu stays).
constexpr uint32_t kRumbleMs = 300;       // each request
constexpr uint64_t kRumbleRenewMs = 100;  // renewed this often (the main loop passes at least that often)
bool g_rumbling = false, g_menu_open = false;  // the main thread's
uint64_t g_rumble_tried_until = 0;             // SDL ticks: try_rumble's own request runs until then
uint64_t g_rumble_asked = 0;                   // SDL ticks of the last request
// The app in the background (Android, iPadOS), the game parked: set below (enter_background).
std::atomic<bool> g_background{false};

void apply_rumble() {
    // Off in the background too: the main loop goes on there (Android), and renewed the request
    // the game left on, so a pad buzzed until the player came back.
    const bool enabled = settings().rumble && !g_menu_open && !g_background.load(std::memory_order_relaxed);
    // The motor's speed: 0xA000 at full strength (settings: rumble_strength).
    const auto strength = uint16_t(0xA000u * std::min<uint32_t>(settings().rumble_strength, 100) / 100);
    const uint64_t now = SDL_GetTicks();
    g_rumbling = false;
    for (unsigned ch = 0; ch < g_pads.size(); ++ch) {
        const bool held = g_rumble[ch];
        g_rumble_knock[ch].next(held, now);
        if (SDL_Gamepad* pad = g_pads[ch]) {
            const bool on = enabled && (held || g_rumble_knock[ch].playing(held, now));
            const uint16_t level = on ? strength : 0;
            SDL_RumbleGamepad(pad, level, level, !on ? 0 : held ? kRumbleMs : uint32_t(g_rumble_knock[ch].until - now));
            g_rumbling |= on;
        }
    }
    g_rumble_asked = SDL_GetTicks();
}
// The motors stopped as the program ends (no teardown runs: _Exit). SDL ends a request's
// duration itself, from its own update, which a process that has gone never runs: a controller
// that was rumbling as the window closed (HIDAPI's: PlayStation, Switch) went on buzzing.
void stop_rumble_now() {
    if (SDL_GetTicks() < g_rumble_tried_until) stop_rumble();  // (every pad's, slot or not)
    if (!g_rumbling) return;
    for (SDL_Gamepad* pad : g_pads)
        if (pad) SDL_RumbleGamepad(pad, 0, 0, 0);
    g_rumbling = false;
}
void renew_rumble() {
    // Into the background or back (the app's event watch, which may run on another thread, only
    // sets the flag): the motors off, or on again as the game holds them.
    static bool was_background = false;
    if (const bool now = g_background.load(std::memory_order_relaxed); now != was_background) {
        was_background = now;
        apply_rumble();
        return;
    }
    if (g_rumbling && SDL_GetTicks() - g_rumble_asked >= kRumbleRenewMs) apply_rumble();
#if defined(QILIN_ANDROID)
    // Touch play: the phone's own motor, if asked for, while no controller plays the first remote.
    phone::rumble(settings().phone_rumble && settings().rumble && !g_menu_open && !was_background && !g_pads[0] &&
                      (g_rumble[0].load() || g_rumble_knock[0].playing(false, SDL_GetTicks())),
                  std::min<uint32_t>(settings().rumble_strength, 100));
#endif
}
// Opens the default output. `retry`: a later attempt after the device
// couldn't be opened (said only when it works). When Windows can't open the
// device at all (a USB interface's driver stuck: WASAPI's "can't initialize
// audio client", 0x8889000F, found 2026-11-20), every program is silent;
// the main loop tries again every 2 s, so sound comes when the device does.
// The least the queue can be held at for a device: the device takes a whole
// period at each read, so just before one the queue must hold a period, and
// the game's frames come 3 ms at a time with a little jitter; the queue's
// average is about half a period above its low point. So a period plus 4 ms
// (14 ms with a 10 ms period, 7 with a 3 ms one). A lower setting is raised
// to it, and said.
void set_audio_floor(double period_ms) {
    const int floor_ms = int(std::ceil(period_ms)) + 4;
    g_floor_ms.store(floor_ms, std::memory_order_relaxed);
    if (int(settings().audio_latency_ms) < floor_ms)
        std::fprintf(stderr, "qilin_run: audio: %u ms is below what this device can keep up (%d ms); holding at %d ms\n",
                     settings().audio_latency_ms, floor_ms, floor_ms);
}

#if defined(QILIN_IOS)
// iPadOS: the sound's path after the queue. SDL plays through an AudioQueue
// on the audio session, and three things lie between the queue held here and
// the speaker:
// - SDL's AudioQueue buffers. SDL keeps at least 15 ms of them, twice over,
//   whatever their size (SDL 3.4's SDL_coreaudio.m: with buffers shorter
//   than 15 ms, ceil(15 / a buffer's ms) * 2 of them; else 3), and each is
//   played after the ones queued before it: 32 ms with the 128-sample
//   buffers asked for, at 32 kHz or at 48. Nothing here can shorten it; an
//   output of the runtime's own (an audio unit, as wasapi.cpp is for
//   Windows) would, and is not written.
// - the session's hardware I/O buffer, the system's default (often about
//   20 ms) unless asked: 5 ms is asked for, as short as most iPads go.
// - the output's own latency, which the session reports (the speaker: a few
//   ms; wireless headphones: a tenth of a second and more).
// The log says all three, and the menu's Sound section their sum, since this
// is a rhythm game. The queue's floor follows the I/O buffer: the AudioQueue
// is read in its bursts, so that is the device's period here.
constexpr double kIosIoBufferSeconds = 0.005;
double g_ios_device_ms = 0;        // SDL's device buffer (one AudioQueue buffer); 0: no device open (main thread)
std::atomic<int> g_ios_path_ms{0};  // the three above, added up, for the menu
int g_ios_routes_seen = 0, g_ios_resets_seen = 0;  // main thread
bool g_ios_interrupted = false;                    // main thread

double ios_audio_queue_ms(double buffer_ms) {
    if (!(buffer_ms > 0)) return 0;
    return buffer_ms * (buffer_ms < 15.0 ? std::ceil(15.0 / buffer_ms) * 2 : 3);
}

// The output as it is now (at opening, and when it changes): the short I/O
// buffer asked for again (SDL has set the session's category and made it
// active since the first time, and a new output starts from its own
// default), what the session gives said, and the queue's floor set from it.
void ios_audio_output(const char* when) {
    qilin_ios_prefer_io_buffer(kIosIoBufferSeconds);
    char output[160] = "";
    qilin_ios_audio_describe(output, sizeof output);
    const double io_ms = qilin_ios_io_buffer() * 1000.0, out_ms = qilin_ios_output_latency() * 1000.0;
    const double queue_ms = ios_audio_queue_ms(g_ios_device_ms);
    g_ios_path_ms.store(int(std::lround(queue_ms + io_ms + out_ms)), std::memory_order_relaxed);
    std::fprintf(stderr,
                 "qilin_run: audio%s: %s; after the queue: about %.0f ms in SDL's AudioQueue buffers, a %.1f ms I/O buffer "
                 "(%.0f asked for) and %.1f ms the output's own, %.0f ms in all\n",
                 when, output, queue_ms, io_ms, kIosIoBufferSeconds * 1000.0, out_ms, queue_ms + io_ms + out_ms);
    if (g_ios_device_ms > 0) set_audio_floor(std::max(g_ios_device_ms, io_ms));
}

// Once a pass of the main loop: an interruption of the sound (a call, an
// alarm, Siri) parks the game until it ends, as SDL pauses its queue (the
// game would run on in silence, which a rhythm game can't have); a changed
// output is measured again.
void ios_audio_tick() {
    if (const bool interrupted = qilin_ios_audio_interrupted() != 0; interrupted != g_ios_interrupted) {
        g_ios_interrupted = interrupted;
        request_interruption_pause(interrupted);
        std::fputs(interrupted ? "qilin_run: audio: the system interrupted the sound: the game is paused\n"
                               : "qilin_run: audio: the interruption is over: the game goes on\n",
                   stderr);
    }
    if (const int n = qilin_ios_audio_route_changes(); n != g_ios_routes_seen) {
        g_ios_routes_seen = n;
        if (g_audio.load(std::memory_order_relaxed)) ios_audio_output(" (the output changed)");
    }
    if (const int n = qilin_ios_audio_resets(); n != g_ios_resets_seen) {
        g_ios_resets_seen = n;
        std::fprintf(stderr, "qilin_run: audio: the system's sound service started again; if the game stays silent, close it and open it again\n");
    }
}
#endif

double seconds_in() { return double(SDL_GetTicks()) / 1000.0; }
// The next line of the log after a change that can bring crackling (the charger, the refresh, the
// device): how the sound went for the 30 s from here (report_sound), clean or not.
SoundFollowup g_after_power("the power source's change");
SoundFollowup g_after_audio("the sound device's change");
SoundFollowup g_after_display("the display's change");
constexpr std::array g_sound_followups{&g_after_power, &g_after_audio, &g_after_display};
SoundWatch::Seen g_seen_run;
SoundVerdict g_verdict;  // the main thread: what made the gaps, by the power source
static_assert(int(PowerSource::unknown) == 0 && int(PowerSource::battery) == 1 && int(PowerSource::charger) == 2);
void follow_sound(SoundFollowup& followup) {
    const SoundWatch::Seen before = g_watch.take();  // (what came before isn't the change's)
    g_seen_run.add(before);
    for (auto* window : g_sound_followups) window->add(before);
    followup.start(SDL_GetTicks());
    if (before.short_reads)
        std::fprintf(stderr, "qilin_run: audio: just before that, the device found too little sound %u times\n", before.short_reads);
}

// What an output is opened with, read from the settings on the main thread, and what came of it.
// Opening touches nothing else of this file's, so that a retry can be made on another thread
// (open_audio_aside): the main thread takes the output over once it is there (take_audio).
struct SoundAsk {
    std::string device;                  // by name; "": the system's default
    unsigned latency_ms = 0;
    bool exclusive = false, quiet = false, raw = false;
    const char* again = "";              // why it is opened again, for the log
};
struct SoundGot {
    SDL_AudioStream* stream = nullptr;   // null: nothing would open
    bool exclusive = false, on_chosen = false, known = false;
    int hz = 0, frames = 0;
    double period_ms = 0;
    std::string name;
};

SoundAsk ask_audio(bool retry) {
    // An output opened again because the menu changed its settings says what it does as the
    // first one did (a device not there, exclusive mode refused): a retry after a loss is quiet.
    const bool reopening = std::exchange(g_settings_reopen, false);
    const Settings& s = settings();
    return {s.sound_device, s.audio_latency_ms, s.exclusive_audio, retry && !reopening, s.raw_sound,
            reopening ? " (the sound settings changed)" : retry ? " (the device is back)" : ""};
}

SoundGot open_sound(const SoundAsk& ask) {
    SoundGot got;
#if defined(_WIN32)
    // Exclusive mode first (settings: [audio] exclusive): the device's
    // shortest period (3 ms on a USB interface, against 10 shared).
    // It is the default device's: a device chosen by name is shared.
    if (ask.exclusive && ask.device.empty()) {
        wasapi::Opened o;
        const char* why = "";
        if (wasapi::open(o, why)) {
            std::fprintf(stderr, "qilin_run: audio%s: exclusive, %d Hz, %d channels, %s, a %.2f ms period\n",
                         ask.again, o.rate, o.channels, o.sample, o.period_ms);
            got.stream = o.stream, got.exclusive = true, got.period_ms = o.period_ms, got.hz = o.rate;
            return got;
        }
        if (!ask.quiet) std::fprintf(stderr, "qilin_run: audio: no exclusive mode (%s); sharing the device\n", why);
    }
#endif
    // A small device buffer: the latency is the queue (held at the target)
    // plus this. SDL asks WASAPI for its low-latency shared mode with it
    // (IAudioClient3), which a driver grants down to its own minimum (a
    // Scarlett Solo: 7 ms; Windows' own HD Audio driver: about 3 ms).
#if defined(QILIN_IOS)
    // iPadOS: the session's short I/O buffer is asked for before SDL makes
    // the session active, and again after (ios_audio_output, above).
    qilin_ios_audio_watch();
    qilin_ios_prefer_io_buffer(kIosIoBufferSeconds);
#endif
    // Only for a short queue: with 30 ms and more queued (Windows' 55 ms default) a 128-sample
    // device buffer, about 2.7 ms, saves nothing a player hears and asks the system to wake the
    // device that often, where a late wake-up (a power plan's change, a busy laptop on its
    // charger) is a glitch; the device's own buffer then.
    if (ask.latency_ms < 30) SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "128");
    else SDL_ResetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES);
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_RAW_STREAM, ask.raw ? "1" : "0");  // (settings: [audio] raw)
    const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, kSampleRate};
    // The settings' device by its name (Billy Hatcher's sound_device), else
    // the system's default, which SDL follows when it changes. One that isn't
    // there, or won't open, gives the default.
    SDL_AudioDeviceID device = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    if (!ask.device.empty()) {
        for (const auto& [id, name] : sound_devices())
            if (name == ask.device) device = id;
        if (device == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK && !ask.quiet)
            std::fprintf(stderr, "qilin_run: audio: the settings' device \"%s\" isn't connected: the system's default\n", ask.device.c_str());
    }
    SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(device, &spec, nullptr, nullptr);
    if (!stream) {
        // A driver may refuse a buffer that small: its own, then.
        SDL_ResetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES);
        stream = SDL_OpenAudioDeviceStream(device, &spec, nullptr, nullptr);
    }
    if (!stream && ask.raw) {  // (nor every one the raw sound)
        SDL_SetHint(SDL_HINT_AUDIO_DEVICE_RAW_STREAM, "0");
        stream = SDL_OpenAudioDeviceStream(device, &spec, nullptr, nullptr);
    }
    got.on_chosen = stream && device != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    if (!stream && device != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
        std::fprintf(stderr, "qilin_run: audio: the settings' device \"%s\" won't open (%s): the system's default\n",
                     ask.device.c_str(), SDL_GetError());
        stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    }
    if (!stream) {
        if (!ask.quiet)
            std::fprintf(stderr, "qilin_run: no audio output (%s): the system or the driver can't open the default device; "
                                 "trying again every 2 s\n", SDL_GetError());
        return got;
    }
    // The device starts paused: it plays once the queue has reached the
    // target (play_audio).
    got.stream = stream;
    SDL_AudioSpec out{};
    got.known = SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &out, &got.frames) && out.freq > 0;
    got.hz = got.known ? out.freq : 0;
    got.period_ms = got.known && got.frames > 0 ? 1000.0 * got.frames / out.freq : 0;
    const char* const name = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(stream));
    got.name = name ? name : "";
    return got;
}

// The main thread: the output is the game's from here. False if there is none.
bool take_audio(const SoundAsk& ask, const SoundGot& got) {
    g_opened_device = ask.device;
    g_opened_short = ask.latency_ms < 30;
    g_opened_exclusive = ask.exclusive;
    g_opened_raw = ask.raw;
#if defined(_WIN32)
    g_exclusive.store(got.exclusive, std::memory_order_relaxed);
    g_exclusive_hz.store(got.exclusive ? got.hz : 0, std::memory_order_relaxed);
#endif
    if (!got.stream) return false;
    g_watch.restart();
    g_playing_on.set({got.hz, got.frames, 2});
    SDL_SetAudioStreamGetCallback(got.stream, on_device_read, nullptr);
#if defined(QILIN_IOS)
    g_ios_device_ms = got.period_ms;
    g_ios_routes_seen = qilin_ios_audio_route_changes();
    ios_audio_output("");
#else
    g_device_period_ms = got.period_ms;  // (the F3 readout's too: the device's buffer after the queue)
    if (!got.exclusive) g_device_hz = got.hz, g_device_name = got.name;
    if (got.period_ms > 0) set_audio_floor(got.period_ms);
#endif
    // What is queued ahead as play_audio holds it: the setting, or the device's floor where that
    // is higher (the log said the setting, a lag the device couldn't be held at).
    if (got.known)
        std::fprintf(stderr, "qilin_run: audio%s: %d Hz, a %d-sample device buffer (%.1f ms), %d ms queued ahead\n", ask.again, got.hz,
                     got.frames, 1000.0 * got.frames / got.hz,
                     std::max(int(settings().audio_latency_ms), g_floor_ms.load(std::memory_order_relaxed)));
    g_on_chosen_device = got.on_chosen;
    g_audio_serial.fetch_add(1);
    g_audio.store(got.stream);
    return true;
}

bool open_audio(bool retry = false) {
    const SoundAsk ask = ask_audio(retry);
    return take_audio(ask, open_sound(ask));
}

// A playback device plugged in (SDL_EVENT_AUDIO_DEVICE_ADDED): the settings' sound device, which
// wasn't there when the output opened (a USB headset plugged in after the game started), takes
// the sound over from the system's default, as it would have at start; before, the default kept
// it until the next run. The output is let go of (left as it is: the game's thread may be in
// it) and opened again by the main loop.
void follow_chosen_device(SDL_AudioDeviceID added) {
    const std::string& want = settings().sound_device;
    if (want.empty() || g_on_chosen_device) return;
#if defined(_WIN32)
    if (g_exclusive.load(std::memory_order_relaxed)) return;  // (exclusive is the default's only)
#endif
    const auto devices = sound_devices();
    if (std::none_of(devices.begin(), devices.end(), [&](const auto& d) { return d.first == added && d.second == want; })) return;
    SDL_AudioStream* stream = g_audio.load(std::memory_order_relaxed);
    if (!stream) {  // (none open: the main loop's next try finds it, one under way may not have)
#if !defined(QILIN_IOS)
        g_device_came = true;
#endif
        return;
    }
    std::fprintf(stderr, "qilin_run: audio: the settings' device \"%s\" is connected: the sound moves to it\n", want.c_str());
    if (g_audio.compare_exchange_strong(stream, nullptr)) retire_audio(stream);
}

#if defined(QILIN_IOS)
// No device could be opened: the next tries are made on a thread of their own, each output opened
// and closed again, and open_audio follows once one worked. A driver that is stuck takes seconds to
// refuse, every 2 s, and the main loop (input, the menu, closing the window) stood still for it.
std::atomic<int> g_audio_try{0};  // 0 none, 1 under way, 2 it worked, 3 it didn't
bool audio_tried() {
    switch (g_audio_try.load()) {
    case 1: return false;
    case 2: g_audio_try.store(0); return true;
    case 3: g_audio_try.store(0); return false;
    default: break;
    }
    g_audio_try.store(1);
    try {
        std::thread([] {
            const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, kSampleRate};
            SDL_AudioStream* const stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
            if (stream) SDL_DestroyAudioStream(stream);
            g_audio_try.store(stream ? 2 : 3);
        }).detach();
    } catch (const std::system_error&) {
        g_audio_try.store(0);
        return true;  // (no thread to be had: opened here, as before)
    }
    return false;
}
#else
// The output opened again while the game plays (its device lost, or back, or the settings changed):
// on a thread of its own, taken over by the main loop once it is there. A Bluetooth headset waking
// up, or a driver that is stuck, takes seconds to answer, and the main loop (input, the menu,
// closing the window) stood still for it. One at a time; never waited for.
struct AudioAside {
    SoundAsk ask;
    SoundGot got;
};
AudioAside g_aside;                 // the thread's while g_aside_state is 1, else the main thread's
std::atomic<int> g_aside_state{0};  // 0 none, 1 under way, 2 done
// Each pass with no output, from `next_try` (SDL ticks) on.
void open_audio_aside(uint64_t& next_try) {
    const uint64_t now = SDL_GetTicks();
    switch (g_aside_state.load()) {
    case 1: return;
    case 2:
        g_aside_state.store(0);
        if (!take_audio(g_aside.ask, g_aside.got)) next_try = now + 2000;
        else audio_settings_changed();  // (the menu's, while it opened with the ones before)
        if (std::exchange(g_device_came, false)) {
            const auto devices = sound_devices();
            for (const auto& [id, name] : devices)
                if (name == settings().sound_device) return follow_chosen_device(id);
        }
        return;
    default: break;
    }
    if (now < next_try) return;
    g_device_came = false;
    g_aside = {ask_audio(true), {}};
    g_aside_state.store(1);
    try {
        std::thread([] {
            g_aside.got = open_sound(g_aside.ask);
            g_aside_state.store(2);
        }).detach();
    } catch (const std::system_error&) {  // (no thread to be had: opened here, as before)
        g_aside_state.store(0);
        if (!take_audio(g_aside.ask, open_sound(g_aside.ask))) next_try = now + 2000;
    }
}
#endif

#if !defined(QILIN_IOS)
// On a playback format change, or twice a second from the main loop: SDL moves
// a stream on the system's default output to the new default, and that
// device takes its sound in pieces of its own size: the short buffer asked
// for at opening (128 samples) isn't asked of it. The queue's floor follows
// the period read again, so a longer one doesn't run the queue dry until a
// restart. (It was read only at opening. iPadOS measures its output again
// itself: ios_audio_tick.)
void follow_audio_period(bool format_changed = false) {
    static uint64_t next = 0;
    const uint64_t now = SDL_GetTicks();
    if (!format_changed && now < next) return;
    next = now + 500;
#if defined(_WIN32)
    if (g_exclusive.load(std::memory_order_relaxed)) return;  // (its own device, never moved)
#endif
    SDL_AudioStream* const audio = g_audio.load(std::memory_order_acquire);
    // (As its own reads last had it: asked here, SDL waited for the device, held for as long as a new default one is
    // opened, and the window and the controls with it.)
    const qilin::PlayingDevice::Format out = g_playing_on.get();
    if (!audio || !out.known()) return;
    const double period = 1000.0 * out.frames / out.rate;
    // (Its rate and name too, for the log: a dock or a screen that came with the charger, a driver
    // that changes its format with the power source.)
    const char* const name = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(audio));
    const bool longer = std::ceil(period) != std::ceil(g_device_period_ms);
    if (!longer && out.rate == g_device_hz && (!name || g_device_name == name)) return;
    std::fprintf(stderr, "qilin_run: audio: %.0f s in: the device is now \"%s\", %d Hz, a %d-sample buffer (%.1f ms; was \"%s\", %d Hz, %.1f ms)\n",
                 seconds_in(), name ? name : "", out.rate, out.frames, period, g_device_name.c_str(), g_device_hz, g_device_period_ms);
    g_device_period_ms = period, g_device_hz = out.rate;
    if (name) g_device_name = name;
    if (longer) set_audio_floor(period);
    follow_sound(g_after_audio);
}
#endif

// With vsync, the game's clock follows the display when they nearly agree:
// a 60 Hz display shows the game's 59.94 Hz frames with one shown twice
// every 16.7 s (a hitch in anything that scrolls), a 120 Hz one likewise
// every 8.3 s. Running the game at the display's rate (or a whole fraction
// of it) within 0.5% removes that; its sound follows the same clock (the
// audio clock resamples by the same speed). Set once at start: the window's
// display then. Not for runs that must replay alike (hidden, the bot).
double mode_hz(const SDL_DisplayMode& m) {
    return m.refresh_rate_numerator > 0 && m.refresh_rate_denominator > 0
               ? double(m.refresh_rate_numerator) / double(m.refresh_rate_denominator)
               : double(m.refresh_rate);
}
double field_hz() { return console().sixty_hz() ? 60000.0 / 1001.0 : 50.0; }
// The game's speed that shows each frame for a whole number of refreshes
// (k) at `hz`, within 0.5%; 0 if there is none.
double lock_speed(double hz, int& k) {
    if (!(hz > 0)) return 0;
    // 60 Hz (EuRGB60): up to 1000 Hz (monitors of 540 and 600 Hz weren't locked), each frame shown k times. PAL 50 Hz:
    // only a 50 Hz display (the owner's choice, 2026-11-20: no 100 or 150).
    const int most = console().sixty_hz() ? 17 : 1;
    for (k = 1; k <= most; ++k)
        if (const double speed = hz / k / field_hz(); std::abs(speed - 1.0) <= 0.005) return speed;
    return 0;
}

// The display mode fullscreen switches to (settings: match_refresh), when
// the desktop's refresh can't carry the game's frames evenly (75 Hz, 144 Hz:
// at 75 Hz every fourth frame stays up for an extra refresh, a constant
// judder). The same resolution at a refresh that can (60 or 120 Hz), the
// highest such. F11 and Alt+Enter use it too; windowed play keeps the desktop.
SDL_DisplayMode g_fullscreen_mode{};
bool g_have_fullscreen_mode = false;
std::string g_mode_note;  // what the display does now, for the menu (main thread)

// Sets the window's fullscreen mode only if it differs: setting it while full
// screen switches the display, which comes back as a mode-change event.
void set_fullscreen_mode(const SDL_DisplayMode* want) {
    const SDL_DisplayMode* now = SDL_GetWindowFullscreenMode(g_window);
    const bool same = (!now && !want) || (now && want && now->w == want->w && now->h == want->h &&
                                          now->refresh_rate_numerator == want->refresh_rate_numerator &&
                                          now->refresh_rate_denominator == want->refresh_rate_denominator &&
                                          now->refresh_rate == want->refresh_rate);
    if (!same) SDL_SetWindowFullscreenMode(g_window, want);
}

void choose_fullscreen_mode() {
    g_have_fullscreen_mode = false;
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
    return;  // iPadOS and Android: the whole screen at the display's own refresh, no modes to choose
#endif
    const bool wanted = !hidden() && settings().vsync && settings().match_refresh && !settings().variable_refresh &&
                        !qilin::host::steam_game_mode();  // (that has the screen itself, and only pretends to change its mode)
    if (!wanted) {
        set_fullscreen_mode(nullptr);  // the desktop's mode
        return;
    }
    const SDL_DisplayID display = SDL_GetDisplayForWindow(g_window);
    const SDL_DisplayMode* desktop = SDL_GetDesktopDisplayMode(display);
    int k = 0;
    if (!desktop || lock_speed(mode_hz(*desktop), k) != 0) {  // the desktop's own refresh suits
        set_fullscreen_mode(nullptr);
        return;
    }
    int n = 0;
    SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(display, &n);
    if (!modes) {
        // (Returning with the window's mode as it was kept a mode chosen for another display, or
        // before the settings changed, which full screen then switched to.)
        set_fullscreen_mode(nullptr);
        return;
    }
    const SDL_DisplayMode* best = nullptr;
    for (int i = 0; i < n; ++i) {
        const SDL_DisplayMode* m = modes[i];
        if (m->w != desktop->w || m->h != desktop->h || m->pixel_density != desktop->pixel_density) continue;
        if (lock_speed(mode_hz(*m), k) != 0 && (!best || mode_hz(*m) > mode_hz(*best))) best = m;
    }
    if (best) g_fullscreen_mode = *best, g_have_fullscreen_mode = true;
    SDL_free(modes);
    set_fullscreen_mode(g_have_fullscreen_mode ? &g_fullscreen_mode : nullptr);
}

// The game's clock and the display, made to agree for the display as it is
// now: at start, and again whenever full screen is switched, the display's
// mode changes or the menu's refresh settings do. With vsync, a refresh
// within 0.5% of the game's 59.94 Hz (or 50 Hz) times 1-17 locks the clock to
// it (each frame shown that many times) and the vblank lock steers the
// presents; otherwise the clock runs at its own rate. A variable-refresh
// display follows the frames: nothing is locked or switched. Not for runs
// that must replay alike (hidden, the bot).
void apply_display_mode() {
    if (hidden() || bot::active()) return;
    qilin::host::ask_picture_rate(int(std::lround(field_hz())));
    choose_fullscreen_mode();
    const bool full = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) != 0;
    double hz = 0;
    if (full && g_have_fullscreen_mode) hz = mode_hz(g_fullscreen_mode);
    else if (const SDL_DisplayMode* m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(g_window))) hz = mode_hz(*m);
    g_display_hz.store(hz, std::memory_order_relaxed);
    char note[256];
    int k = 0;
    const double speed = settings().vsync && settings().lock_to_display && !settings().variable_refresh ? lock_speed(hz, k) : 0;
    if (speed != 0) {
        gx::lock_frames_to_vblank(speed);  // (first: the steering for the display before stops, then the speed)
        set_time_base_speed(speed);
        std::snprintf(note, sizeof note, "%.3f Hz: the game runs at %.3f Hz (%+.2f%%), refreshes for each frame: %d. Locked to the vblanks.",
                      hz, hz / k, (speed - 1.0) * 100.0, k);
    } else {
        gx::lock_frames_to_vblank(0);  // off
        set_time_base_speed(1.0);
        if (settings().variable_refresh)
            std::snprintf(note, sizeof note, "Variable refresh: the display (up to %.0f Hz) follows the game's %.2f Hz frames "
                                             "(it must be on in the graphics driver).", hz, field_hz());
        else if (!settings().vsync)
            std::snprintf(note, sizeof note, "No vsync: frames are shown as soon as they're drawn (tearing).");
        else if (!(hz > 0))
            // (Some drivers and Wayland compositors give no refresh rate: "0.000 Hz: not a whole
            // multiple" blamed the display for frames it may well show evenly.)
            std::snprintf(note, sizeof note, "The display doesn't say its refresh rate: the game runs at its own %.2f Hz, not locked.",
                          field_hz());
        else
            std::snprintf(note, sizeof note, "%.3f Hz: not a whole multiple of the game's %.2f Hz, so frames are shown unevenly.%s", hz,
                          field_hz(), full ? "" : g_have_fullscreen_mode ? " Full screen switches to a mode that suits." : "");
    }
    if (g_mode_note != note) {
        if (g_mode_note.empty()) std::fprintf(stderr, "qilin_run: display %s\n", note);
        else std::fprintf(stderr, "qilin_run: display, %.0f s in: %s\n", seconds_in(), note), follow_sound(g_after_display);
    }
    g_mode_note = note;
}
// QILIN_HIDDEN=1: the renderer runs as with a window, but the window isn't
// shown and nothing is played (scripted runs on a computer someone is
// using, with QILIN_FRAME_DUMP to see the frames).
bool hidden() {
    static const bool h = env_flag("QILIN_HIDDEN");
    return h;
}

// The window: the largest whole multiple of the picture (640x480 at 4:3,
// 854x480 at 16:9) that fits nine tenths of the settings' display's usable
// area, centred on it.
// On a display whose usable area is smaller than the picture itself (a small panel, a large
// scale setting: 854 points wide doesn't fit 800), the largest size in the picture's shape that
// fits: the window opened at 1x reached past the screen's edges, its title bar or its bottom
// out of reach.
void window_size_for(SDL_DisplayID display, int& w, int& h) {
    const uint32_t width = console().widescreen ? 854 : 640, height = 480;
    w = int(width), h = int(height);
    SDL_Rect usable{};
    if (!SDL_GetDisplayUsableBounds(display, &usable) || usable.w <= 0 || usable.h <= 0) return;
    const uint32_t room_w = uint32_t(usable.w) * 9 / 10, room_h = uint32_t(usable.h) * 9 / 10;
    if (width > room_w || height > room_h) {
        const double f = std::min(double(room_w) / width, double(room_h) / height);
        w = std::max(160, int(width * f)), h = std::max(120, int(height * f));
        return;
    }
    uint32_t scale = 1;
    while (width * (scale + 1) <= room_w && height * (scale + 1) <= room_h) ++scale;
    w = int(width * scale), h = int(height * scale);
}

SDL_Window* open_window() {
    const SDL_DisplayID display = chosen_display();
    int size_w = 0, size_h = 0;
    window_size_for(display, size_w, size_h);
#if defined(QILIN_IOS)
    // The whole screen, always (the status bar hidden with it), its surface
    // from a Metal layer (gx_vulkan.cpp's init_vulkan).
    return SDL_CreateWindow(kGameName, size_w, size_h, SDL_WINDOW_METAL | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_FULLSCREEN);
#elif defined(QILIN_ANDROID)
    // The whole screen, always (the activity's, landscape: run.cpp's hints),
    // its surface from SDL's Vulkan support as on the desktops.
    return SDL_CreateWindow(kGameName, size_w, size_h, SDL_WINDOW_VULKAN | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_FULLSCREEN);
#endif
    // Made on its display, then full screen: a full-screen window moved afterwards stays on the
    // display it was made full screen on (the main one), and the chosen monitor was ignored.
    SDL_WindowFlags flags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (hidden()) flags |= SDL_WINDOW_HIDDEN;
    const SDL_PropertiesID props = SDL_CreateProperties();
    int at_x = int(SDL_WINDOWPOS_CENTERED_DISPLAY(display)), at_y = at_x;
    // As it was left, where it still fits: the size on the display it opens on, the place if a
    // display still shows it there (and it is the settings' display, when one is chosen).
    if (const Settings& s = settings(); !hidden() && s.window_width && s.window_height) {
        const Area kept{s.window_x, s.window_y, int(s.window_width), int(s.window_height)};
        std::vector<Area> areas;
        int n = 0;
        if (SDL_DisplayID* ids = SDL_GetDisplays(&n)) {
            for (int i = 0; i < n; ++i)
                if (SDL_Rect r{}; (s.monitor.empty() || ids[i] == display) && SDL_GetDisplayBounds(ids[i], &r)) areas.push_back({r.x, r.y, r.w, r.h});
            SDL_free(ids);
        }
        const bool placed = s.window_x != Settings::kCentred && s.window_y != Settings::kCentred && place_on_screen(kept, areas);
        SDL_Rect usable{};
        if (placed || (SDL_GetDisplayUsableBounds(display, &usable) && kept.w <= usable.w && kept.h <= usable.h)) size_w = kept.w, size_h = kept.h;
        if (placed) at_x = kept.x, at_y = kept.y;
        if (s.window_maximized) flags |= SDL_WINDOW_MAXIMIZED;
    }
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, kGameName);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER, at_x);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, at_y);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, size_w);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, size_h);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, Sint64(flags));
    SDL_Window* w = props ? SDL_CreateWindowWithProperties(props) : nullptr;
    if (props) SDL_DestroyProperties(props);
    if (!w) w = SDL_CreateWindow(kGameName, size_w, size_h, flags);
    if (w) {
        SDL_SetWindowMinimumSize(w, 160, 120);
        bool full = settings().fullscreen;
#if defined(__linux__) && !defined(__ANDROID__)
        // Steam's game mode (gamescope) shows every window over the whole screen: a smaller one was drawn
        // small and enlarged, blurred.
        full = full || qilin::host::steam_game_mode();
#endif
        if (!hidden() && full && !SDL_SetWindowFullscreen(w, true))  // borderless, at the desktop's mode
            std::fprintf(stderr, "qilin_run: can't start full screen: %s\n", SDL_GetError());
    }
    return w;
}

#if !defined(QILIN_IOS) && !defined(QILIN_ANDROID)
// The window as the player leaves it (its size, its place, whether maximized), into the settings for
// the next start: looked at once a second, written with them or as the game is closed. True when it
// differs from the settings. One never moved or sized keeps opening as before, at the largest whole
// multiple that fits, in the middle of its display. Not from full screen or minimized: the sizes
// then aren't the window's own; maximized, only that is kept.
bool follow_window() {
    static bool looked = false;
    static Area opened;
    const SDL_WindowFlags flags = SDL_GetWindowFlags(g_window);
    if (hidden() || (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MINIMIZED))) return false;
    Settings& s = settings();
    const bool maximized = (flags & SDL_WINDOW_MAXIMIZED) != 0;
    bool changed = std::exchange(s.window_maximized, maximized) != maximized;
    Area now;
    if (maximized || !SDL_GetWindowPosition(g_window, &now.x, &now.y) || !SDL_GetWindowSize(g_window, &now.w, &now.h) || now.w < 160 || now.h < 120)
        return changed;
    const auto same = [](const Area& a, const Area& b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; };
    if (!std::exchange(looked, true)) opened = now;
    if (s.window_width == 0 && same(now, opened)) return changed;
    // (Wayland tells no program where its window is.)
    const char* const driver = SDL_GetCurrentVideoDriver();
    if (driver && std::strcmp(driver, "wayland") == 0) now.x = now.y = Settings::kCentred;
    if (same(now, {s.window_x, s.window_y, int(s.window_width), int(s.window_height)})) return changed;
    s.window_x = now.x, s.window_y = now.y, s.window_width = uint32_t(now.w), s.window_height = uint32_t(now.h);
    return true;
}

// The file a start leaves in the data folder until the game's first picture. The start after one
// that never got there leaves other programs' Vulkan layers out of the game: an overlay, a recorder
// or a shader cache that misbehaves can keep a window black, or end the game, with nothing said.
std::filesystem::path starting_file() {
    const std::filesystem::path folder = game_data_dir();
    return folder.empty() || hidden() || bot::active() ? std::filesystem::path() : folder / "beatthebeat.starting";
}
void note_starting() {
    const std::filesystem::path file = starting_file();
    if (file.empty()) return;
    std::error_code ec;
    if (std::filesystem::exists(file, ec) && !std::getenv("QILIN_VULKAN_LAYERS")) {
        std::fprintf(stderr, "qilin_run: the last start didn't get as far as the game's first picture: other programs' Vulkan overlays are left "
                             "out of this one (QILIN_VULKAN_LAYERS=on keeps them)\n");
        gx::leave_out_overlays();
    }
    write_data_file_atomically(file, "The game started and hasn't shown its first picture yet (or it never did: then the next start leaves other\n"
                                     "programs' Vulkan overlays out of the game). The game deletes this file at its first picture.\n");
}
bool g_starting = false;  // the file is there (main thread)
void started() {
    if (!std::exchange(g_starting, false)) return;
    std::error_code ec;
    std::filesystem::remove(starting_file(), ec);
}
#else
void started() {}
#endif

#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
// iPadOS: the app's lifecycle. From "will enter background" (the app no
// longer in front: the home screen, Control Centre, a call) the game parks
// as for the menu, at the end of its frame (its time stopped: pause.hpp),
// the GPU finishes what it was given (iOS allows no GPU work in the
// background), and the sound device is paused. On "did enter foreground" it
// goes on, and the swapchain is made again at the next frame. While the
// settings menu is open the menu keeps its own pause. SDL calls this on the
// main thread, inside UIKit's notification (an event watch, not the queue:
// the app may be suspended before the main loop would see the event).
// Android the same (Mario Kart's port): SDL calls it from the main loop's
// event pump, where it handles the activity's pause and resume (run.cpp
// asks it not to block there), and the window's surface, which Android
// takes away in the background, is made again at the next frame
// (gx_vulkan.cpp's recreate_surface).
bool g_audio_paused_here = false;  // main thread

void enter_background() {
    if (g_background.exchange(true)) return;
    request_background_pause(true);
    for (int i = 0; i < 50 && !game_parked(); ++i) SDL_Delay(10);
    if (game_parked()) gx::wait_gpu_idle();
    else std::fprintf(stderr, "qilin_run: the game didn't reach the end of a frame within 0.5 s; it parks at the next\n");
    if (SDL_AudioStream* a = g_audio.load(std::memory_order_acquire); a && !SDL_AudioStreamDevicePaused(a)) {
        SDL_PauseAudioStreamDevice(a);
        g_audio_paused_here = true;
    }
    std::fprintf(stderr, "qilin_run: the app is in the background: the game is paused\n");
}

void leave_background() {
#if defined(QILIN_IOS)
    // The app is active again: an interruption of the sound is over whether
    // or not the system said so (SDL starts its queue again here too).
    qilin_ios_audio_interruption_over();
#endif
    if (!g_background.exchange(false)) return;
    gx::window_resized();  // the window's images again: they may be out of date
#if defined(QILIN_ANDROID)
    gx::window_replaced();  // (GameActivity says it too, also where SDL tells of no time away)
#endif
    if (g_audio_paused_here)
        if (SDL_AudioStream* a = g_audio.load(std::memory_order_acquire)) SDL_ResumeAudioStreamDevice(a);
    g_audio_paused_here = false;
    request_background_pause(false);
    std::fprintf(stderr, "qilin_run: the app is in front again: the game goes on\n");
}

// SDL tells only watchers of these, from inside its event pump: they never come out of SDL_PollEvent.
std::atomic<bool> g_memory_low{false};  // acted on in the main loop
bool SDLCALL on_app_event(void*, SDL_Event* e) {
    if (e->type == SDL_EVENT_LOW_MEMORY) g_memory_low.store(true, std::memory_order_relaxed);
#if defined(QILIN_IOS)
    // The system ends the app as soon as this returns: what is still on its way to the disk goes now.
    // (Android's end comes as a quit too, which the main loop sees.)
    if (e->type == SDL_EVENT_TERMINATING) {
        enter_background();
        if (g_menu_open) save_settings();
        (void)finish_nand_commits(2500);
        finish_settings_saves(500);
    }
#endif
    if (e->type == SDL_EVENT_WILL_ENTER_BACKGROUND || e->type == SDL_EVENT_DID_ENTER_BACKGROUND) enter_background();
    else if (e->type == SDL_EVENT_DID_ENTER_FOREGROUND) leave_background();
    return true;
}
#endif

}  // namespace

std::vector<std::pair<uint32_t, std::string>> sound_devices() {
    std::vector<uint32_t> numbers;
    std::vector<std::string> names;
    int n = 0;
    if (SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&n)) {
        for (int i = 0; i < n; ++i)
            if (const char* name = SDL_GetAudioDeviceName(ids[i])) numbers.push_back(ids[i]), names.emplace_back(name);
        SDL_free(ids);
    }
    names = numbered_names(names);
    std::vector<std::pair<uint32_t, std::string>> out;
    for (size_t i = 0; i < names.size(); ++i) out.emplace_back(numbers[i], std::move(names[i]));
    return out;
}

std::vector<std::string> refused_pads() {
    std::vector<std::string> out;
#if defined(__linux__) && !defined(__ANDROID__)
    // (One SDL reads another way, through its hidraw device, is there all the same.)
    int n = 0;
    SDL_JoystickID* const known = SDL_GetJoysticks(&n);
    SDL_free(known);
    if (n > 0) return out;
    std::string list;
    if (std::FILE* const f = std::fopen("/proc/bus/input/devices", "r")) {  // (no size to read it by)
        char part[4096];
        for (size_t got; (got = std::fread(part, 1, sizeof part, f)) > 0;) list.append(part, got);
        std::fclose(f);
    }
    for (const ListedPad& pad : listed_pads(list))
        if (access(("/dev/input/" + pad.event).c_str(), R_OK) != 0 && errno == EACCES && std::find(out.begin(), out.end(), pad.name) == out.end())
            out.push_back(pad.name);
#endif
    return out;
}

bool windowed() {
    static const bool w = !env_flag("QILIN_HEADLESS");
    return w;
}

bool controller_connected(unsigned channel) {
    if (channel == second_keyboard_channel() && g_second_there.load(std::memory_order_relaxed)) return true;
    return (g_pad_state[channel].load(std::memory_order_relaxed) & kPadConnected) != 0;
}

uint16_t controller_buttons(unsigned channel) {
    const uint16_t keys = channel == second_keyboard_channel() ? g_second_keys.load(std::memory_order_acquire) : uint16_t(0);
    return static_cast<uint16_t>(g_pad_state[channel].load(std::memory_order_acquire) | keys);
}

uint16_t take_key_taps() {
    const uint16_t taps = g_key_taps.exchange(0, std::memory_order_relaxed);
#if defined(QILIN_ANDROID)
    return taps | android_touch::take_taps();  // (the touch controls play the keyboard's remote)
#else
    return taps;
#endif
}
uint16_t take_pad_taps(unsigned channel) {
    if (channel >= kRemoteChannels) return 0;
    const uint16_t keys = channel == second_keyboard_channel() ? g_second_taps.exchange(0, std::memory_order_relaxed) : uint16_t(0);
    return static_cast<uint16_t>(g_pad_taps[channel].exchange(0, std::memory_order_relaxed) | keys);
}
int controller_battery(unsigned channel) {
    return channel < kRemoteChannels ? g_battery[channel].load(std::memory_order_relaxed) : -1;
}

uint16_t keyboard_buttons() {
    const uint16_t held = g_keys.load(std::memory_order_relaxed) | g_mouse_buttons.load(std::memory_order_relaxed);
#if defined(QILIN_ANDROID)
    return held | android_touch::buttons();
#else
    return held | g_touch_buttons.load(std::memory_order_relaxed);
#endif
}

void play_audio(const int16_t* lr, uint32_t frames) {
    // Counted in before g_audio is read: the main thread destroys an output let go of only while
    // no call is in here (reap_audio).
    g_in_play_audio.fetch_add(1);
    struct Leave {
        ~Leave() { g_in_play_audio.fetch_sub(1); }
    } leave;
    SDL_AudioStream* const audio = g_audio.load();
    if (!audio) return;
    // In the background (Android, iPadOS) the device is paused until the app is in front, and the
    // game plays on until it parks at its frame's end, which a long load puts off. Queued there,
    // its sound piled up against the paused device until two seconds of it were dropped, the
    // output was taken for stalled and opened again, and the new one, not paused, played in the
    // background. Not queued, it's as if the device had taken it.
    if (g_background.load(std::memory_order_relaxed)) {
        g_watch.restart();
        return;
    }
    const uint32_t serial = g_audio_serial.load();
    if (g_clock.stream != audio || g_clock.serial != serial) {  // a new output (opened again): fill it first
        g_clock = {};
        g_clock.stream = audio;
        g_clock.serial = serial;
        g_band_limit.restart();
        g_gap_tail.restart();
        g_shaper.set_rate(kSampleRate);
        g_shaper.jump(settings().audio_shape);
    }
    Stats& st = stats();
    const double waited_ms = g_watch.game_block(SDL_GetTicksNS());  // (-1: the first since a pause or the opening)
    int queued = SDL_GetAudioStreamQueued(audio);
    if (queued < 0) return;  // the device is gone
    // (SDL keeps a few input frames back for its resampler, so a drained queue never reads 0:
    // counted as SDL's dry, as the refill below takes it.)
    const bool ran_dry = g_clock.queue.primed() && AudioQueueRecovery::dry(queued);
    const uint64_t now_ms = SDL_GetTicks();
    if (ran_dry && waited_ms >= 0) {
        ++st.audio_underruns;
        g_cushion.dry(now_ms, waited_ms);  // often: more is held ahead from here (said by report_sound)
    }
    const int cushion_ms = g_cushion.ms(now_ms);
    const int target_ms = std::max(int(settings().audio_latency_ms), g_floor_ms.load(std::memory_order_relaxed)) + cushion_ms;
    g_held_ms.store(target_ms, std::memory_order_relaxed);
    g_cushion_ms.store(cushion_ms, std::memory_order_relaxed);
    const int target = target_ms * kBytesPerMs, bytes = int(frames * 4);
    // (Past the cap, a burst after a stall, frames are dropped until the queue is back at the target.)
    const int padding = g_clock.queue.before_block(target, queued, bytes);
    if (padding < 0) {
        ++st.audio_frames_dropped;
        g_clock.joint.left_out();
        // Two seconds of the game's sound dropped in a row: the device has
        // stopped taking it (a driver that hung, an output gone quiet without
        // being removed, which SDL doesn't report). Let go of it (left as it
        // is, as for a removed one) and the main loop opens the output again;
        // before, every frame was dropped for the rest of the run. (The
        // exclusive output watches its device itself: wasapi.cpp.)
        g_clock.dropped_in_row += frames;
        if (g_clock.dropped_in_row >= 2 * kSampleRate && g_clock.dropped_in_row - frames < 2 * kSampleRate
#if defined(_WIN32)
            && !g_exclusive.load(std::memory_order_relaxed)
#endif
        ) {
            SDL_AudioStream* expected = audio;
            if (g_audio.compare_exchange_strong(expected, nullptr)) {
                retire_audio(audio);
                std::fprintf(stderr, "qilin_run: audio: the device stopped taking sound for 2 s; opening the output again\n");
            }
        }
        return;
    }
    g_clock.dropped_in_row = 0;
    // After a gap the sound comes back over 10 ms (the volume's ramp, below): begun in the middle
    // of a waveform it clicked, once more after the gap's own.
    if (ran_dry) g_clock.gain = 0, g_band_limit.restart();
    bool padded = false;
    if (padding > 0) {
        // Refill immediately after an underrun or a higher target. The usual
        // drift correction is too slow to fill a larger device buffer.
        static std::array<int16_t, 200 * kBytesPerMs / 2> silence{};  // (the game's thread's)
        const int fill = std::min(padding, int(silence.size() * 2)) & ~3;
        std::fill_n(silence.begin(), std::min<size_t>(silence.size(), 2 * GapTail::kFrames), int16_t(0));
        if (!ran_dry) die_away(g_clock.joint.last(), silence.data(), unsigned(fill) / 4);  // (run dry, the device's thread has done it)
        if (fill && SDL_PutAudioStreamData(audio, silence.data(), fill)) {
            queued += fill;
            padded = true;
            g_clock.gain = 0;  // (silence went in, after a gap or for a higher target: the sound comes back over 10 ms)
        }
    }
    // The game's volume (settings: [audio] volume), on the samples as they
    // are queued, so it is the same for a shared device and an exclusive one
    // (whose stream's gain is Windows' own volume, wasapi.cpp). At 100 they
    // go as they are.
    // Silent (the clock kept) while another window has the focus, if asked.
    // A change of either reaches the samples over 10 ms: in one step, in the
    // middle of a waveform, it clicked.
    const bool muted = g_muted.load(std::memory_order_relaxed) || (settings().mute_unfocused && g_unfocused.load(std::memory_order_relaxed));
    const float gain = muted ? 0.0f : float(std::min<uint32_t>(settings().audio_volume, 100)) / 100.0f;
    if (g_clock.gain < 0) g_clock.gain = gain;
    // A device of a low rate (a headset whose microphone is in use): what it can't play is taken out.
    if (const int hz = g_exclusive_hz.load(std::memory_order_relaxed)) g_band_limit.set(kSampleRate, unsigned(hz));
    else g_band_limit.follow(audio, kSampleRate);
    g_shaper.set(settings().audio_shape);
    int added = 0;
    const auto put = [&](const int16_t* from, uint32_t n) {
        if (!SDL_PutAudioStreamData(audio, from, int(n * 4))) return false;
        added += int(n * 4);
        g_clock.joint.played(from, n);
        g_gap_tail.queued(from[2 * n - 2], from[2 * n - 1]);
        return true;
    };
    if (gain == 1.0f && g_clock.gain == 1.0f && g_band_limit.idle() && g_shaper.idle() && !g_clock.joint.due()) {
        put(lr, frames);
    } else {
        constexpr float kStep = 1.0f / float(kSampleRate / 100);
        int16_t part[2 * 256];
        for (uint32_t done = 0; done < frames;) {
            const uint32_t n = std::min<uint32_t>(frames - done, 256);
            std::copy_n(lr + size_t{2} * done, size_t{2} * n, part);
            g_shaper.process(part, n, 2);
            for (uint32_t i = 0; i < n; ++i) {
                if (g_clock.gain != gain) g_clock.gain = g_clock.gain < gain ? std::min(gain, g_clock.gain + kStep) : std::max(gain, g_clock.gain - kStep);
                for (uint32_t c = 0; c < 2; ++c) part[2 * i + c] = static_cast<int16_t>(std::lrint(float(part[2 * i + c]) * g_clock.gain));  // (cut off towards 0, quiet sound was distorted)
            }
            g_band_limit.process(part, n, 2);
            g_clock.joint.mend(part, n);
            if (!put(part, n)) break;
            done += n;
        }
    }
    if (padded) g_clock.queue.padded(queued, added);
    queued += added;
    const AudioQueueClock::After after = g_clock.queue.after_block(queued, target, time_base_speed());
    if (after.start) {
#if defined(_WIN32)
        if (g_exclusive.load(std::memory_order_relaxed)) {
            wasapi::start();
            return;
        }
#endif
        SDL_ResumeAudioStreamDevice(audio);
        return;
    }
    if (!after.playing) return;
    st.audio_queue_sum += uint64_t(queued), ++st.audio_queue_count;
    st.audio_queue_min = std::min<uint64_t>(st.audio_queue_min, uint64_t(queued));
    st.audio_queue_max = std::max<uint64_t>(st.audio_queue_max, uint64_t(queued));
    g_audio_ms.store(g_clock.queue.depth() / kBytesPerMs, std::memory_order_relaxed);  // for the F3 readout
    if (!after.set_ratio) return;
    st.audio_ratio = after.ratio;
    SDL_SetAudioStreamFrequencyRatio(audio, float(after.ratio));
}

namespace {
// The main thread, each pass: what the log says of the sound. Reads that found too little are said
// 5 s after they begin, then less and less often (every minute at most) while they go on; the
// cushion's changes; the power source's, with how the sound went for the 30 s after it, so a log
// tells crackling made here (the game late: a busy or sleepy processor; the device's reads far
// apart: its driver) from noise that isn't (none of either, while the player hears it).
void report_sound() {
    static uint64_t next = 0, wait = 5000;
    static int cushion = 0;
    static PowerSource power = PowerSource::unknown;
    const uint64_t now = SDL_GetTicks();
    if (const PowerSource p = g_power.load(std::memory_order_relaxed); p != power) {
        const char* const name = p == PowerSource::charger ? "on the charger" : p == PowerSource::battery ? "on the battery" : "not known any more";
        std::fprintf(stderr, "qilin_run: power: %.0f s in: %s\n", seconds_in(), name);
        if (std::exchange(power, p) != PowerSource::unknown) follow_sound(g_after_power);
    }
    if (const int c = g_cushion_ms.load(std::memory_order_relaxed); c != cushion) {
        std::fprintf(stderr, "qilin_run: audio: %.0f s in: %s: %d ms queued ahead now\n", seconds_in(),
                     c > cushion ? "the queue keeps running dry, so more is held" : "no gap for a while, so less is held again",
                     g_held_ms.load(std::memory_order_relaxed));
        cushion = c;
    }
    const bool after_due = std::ranges::any_of(g_sound_followups, [now](const auto* window) { return window->due(now); });
    if (now < next && !after_due) return;
    static SoundWatch::Seen seen;  // since the last line
    const SoundWatch::Seen s = g_watch.take();
    seen.add(s), g_seen_run.add(s);
    g_verdict.add(s, int(power), g_held_ms.load(std::memory_order_relaxed), audio_device_ms());
    for (auto* window : g_sound_followups) {
        window->add(s);
        if (!window->due(now)) continue;
        const auto after = window->finish();
        if (after.reads)
            std::fprintf(stderr, "qilin_run: audio: the 30 s after %s: the device found too little sound at %u of %u reads (the game's sound came "
                                 "up to %.0f ms apart, the reads up to %.0f ms)%s\n",
                         window->change(), after.short_reads, after.reads, after.game_wait_ms, after.device_wait_ms,
                         after.short_reads ? "" : ": no short reads were detected");
    }
    if (now < next) return;
    if (seen.short_reads) {
        std::fprintf(stderr, "qilin_run: audio: %.0f s in: the device found too little sound at %u of %u reads (a gap or crackle each): the game's sound "
                             "came up to %.0f ms apart, the reads up to %.0f ms, %d ms queued ahead%s\n",
                     seconds_in(), seen.short_reads, seen.reads, seen.game_wait_ms, seen.device_wait_ms, g_held_ms.load(std::memory_order_relaxed),
                     power == PowerSource::charger ? ", on the charger" : power == PowerSource::battery ? ", on the battery" : "");
        next = now + wait, wait = std::min<uint64_t>(2 * wait, 60'000);
    } else {
        next = now + 5000, wait = 5000;
    }
    seen = {};
}
// As the game is closed.
void report_sound_whole() {
    g_seen_run.add(g_watch.take());
    if (!g_seen_run.reads) return;
    std::fprintf(stderr, "qilin_run: audio: in all, the device found too little sound at %u of %u reads (the game's sound came up to %.0f ms apart, "
                         "the reads up to %.0f ms)\n",
                 g_seen_run.short_reads, g_seen_run.reads, g_seen_run.game_wait_ms, g_seen_run.device_wait_ms);
    for (int power = 0; power < 3; ++power)
        if (const std::string line = g_verdict.text(power); !line.empty()) std::fprintf(stderr, "qilin_run: audio: %s\n", line.c_str());
}
// The controls that are no buttons of the remote's (kCtlMute and after), pressed over the game since the last pass.
struct OwnPressed {
    bool any = false, save = false, screenshot = false, menu = false;
    std::string say;  // over the picture
};
OwnPressed take_own_pressed() {
    OwnPressed out;
    const auto pressed = std::exchange(g_own_pressed, {});
    if (pressed == decltype(g_own_pressed){}) return out;
    out.any = true;
    const auto times = [&](Control c) { return pressed[size_t(c) - kCtlMute]; };
    const int steps = int(times(kCtlLouder)) - int(times(kCtlQuieter));
    if (steps) {
        settings().audio_volume = uint32_t(std::clamp(int(settings().audio_volume) + 5 * steps, 0, 100)), settings().muted = false;
        out.say = "Volume: " + std::to_string(settings().audio_volume) + "%";
    }
    if (times(kCtlMute) & 1) {
        settings().muted = !settings().muted;
        out.say = settings().muted ? "Sound off" : "Sound on";
    }
    if (times(kCtlFrameTimes) & 1) settings().performance_overlay = !settings().performance_overlay;
    out.save = steps || times(kCtlMute) || times(kCtlFrameTimes);
    out.screenshot = times(kCtlScreenshot) != 0;
    out.menu = (times(kCtlMenu) & 1) != 0;
    return out;
}

// Over the picture, once each: what the player can't know of the sound, and a graphics card that slows the game down.
SoundPlace g_sound_place;
BreakingOff g_breaking_off;
SlowPicture g_slow_picture;
void say_of_sound(Menu& menu) {
    const uint64_t now = SDL_GetTicks();
#if defined(_WIN32)
    const bool exclusive = g_exclusive.load(std::memory_order_relaxed);
#else
    constexpr bool exclusive = false;
#endif
#if defined(QILIN_IOS)
    const std::string chosen;  // (the system's own output)
#else
    const std::string& chosen = settings().sound_device;
#endif
    const bool open = g_audio.load(std::memory_order_relaxed) != nullptr;
    // (An output opened for the setting before it was changed in the open menu says nothing of the new one.)
    if (!open || chosen == g_opened_device)
        if (std::string word = g_sound_place.look(chosen, open, g_on_chosen_device || exclusive, now); !word.empty()) menu.say(std::move(word));
    static bool looked = false;
    if (!looked && gx::frames_shown() > 0) {
        looked = true;
        if (settings().muted) menu.say("The sound is off: the settings menu's Sound page turns it on.");
    }
    if (g_breaking_off.look(stats().audio_underruns, g_cushion_ms.load(std::memory_order_relaxed), now))
        menu.say("The sound keeps breaking off: raise the sound latency (the settings menu's Sound page).");
    static uint64_t next = 0, frames = 0;
    if (now < next) return;
    const uint64_t shown = gx::frames_shown();
    const double since = double(now - (next ? next - 1000 : now)) / 1000.0;
    if (next && !menu.is_active() && !pause_requested() && since > 0 && since < 2 &&
        g_slow_picture.second(double(shown - frames) / since, console().sixty_hz() ? 60.0 : 50.0, gx::gpu_frame_ms(), gx::internal_scale()))
        menu.say("The graphics card can't keep up, and the game and its sound slow down: a lower internal resolution helps (the settings menu's Display page).");
    frames = shown, next = now + 1000;
}

// The menu opened or closed: what is pressed from now on is the game's again.
void menu_turned(bool open_now) {
    // (Not what is down as it closes: "Close" chosen with A gave the game an A, a press in the middle of a song.
    // It counts again once let go, as what a controller holds when it is connected.)
    if (!open_now) {
        for (OpenPad& open : g_open) open.idle |= pad_bits(open.pad, open.faces, open.axes);
        const bool* const state = SDL_GetKeyboardState(nullptr);
        g_menu_keys.clear();
        for (const auto& [code, button] : g_controls.keys)
            if (state[code]) g_menu_keys.push_back(code);
        for (int code = SDL_SCANCODE_KP_MINUS; code <= SDL_SCANCODE_KP_PERIOD; ++code)
            if (state[code]) g_menu_keys.push_back(SDL_Scancode(code));
    }
    for (OpenPad& open : g_open) open.chord.clear();
#if !defined(QILIN_ANDROID)
    let_go_touch();
#endif
    g_key_taps.store(0, std::memory_order_relaxed);  // (a press for the menu isn't the game's)
    g_second_taps.store(0, std::memory_order_relaxed);
    // The mouse's button is followed by its events, which the menu
    // takes while it's up: one let go there (held into the menu,
    // released in it) kept A held after it closed, until the next
    // click. Read as it is now instead.
    g_mouse_held = mouse_bits_now();
    update_keys();
    update_pad();
    for (auto& taps : g_pad_taps) taps.store(0, std::memory_order_relaxed);
    // The axes' press crossings start from where they are now: the menu takes their
    // events, so a trigger or stick held as it opened stayed "pressed" in them, and the
    // first press after it closed was no press (RT is the Wii Remote's B by default).
    for (OpenPad& open : g_open) open.axis_taps = open.axes;
    g_menu_open = open_now;
    apply_rumble();
}
}  // namespace

uint32_t pad_bits_of(uint32_t joystick) {
    for (const OpenPad& open : g_open)
        if (SDL_GetGamepadID(open.pad) == joystick) {
            uint32_t axes = open.axes;
            return pad_bits(open.pad, open.faces, axes);
        }
    return 0;
}
uint32_t pad_bits_held() { return g_pad_bits.load(std::memory_order_relaxed); }
// Every controller connected, one that plays no Wii Remote yet too: the menu is open, so the game's own
// rumble is off, and SDL ends this request by itself.
void try_rumble() {
    constexpr uint32_t kTryMs = 400;
    const auto strength = uint16_t(0xA000u * std::min<uint32_t>(settings().rumble_strength, 100) / 100);
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    for (int i = 0; ids && i < n; ++i)
        if (SDL_Gamepad* pad = SDL_GetGamepadFromID(ids[i])) SDL_RumbleGamepad(pad, strength, strength, kTryMs);
    SDL_free(ids);
    g_rumble_tried_until = SDL_GetTicks() + kTryMs;
}

const ScreenTouch* screen_touch() {
#if !defined(QILIN_ANDROID)
    if (!touch_plays() || !g_window) return nullptr;
    place_touch(g_window);
    return &g_touch;
#else
    return nullptr;
#endif
}

void rumble_one(uint32_t id) {
    constexpr uint32_t kWhichMs = 400;
    SDL_Gamepad* const pad = SDL_GetGamepadFromID(SDL_JoystickID(id));
    // (Whatever the strength set, and with the rumble off too: it is how the player asks which one this is.)
    if (pad) SDL_RumbleGamepad(pad, 0xA000, 0xA000, kWhichMs), g_rumble_tried_until = SDL_GetTicks() + kWhichMs;
}

void choose_controllers_again() {
    for (OpenPad& open : g_open) open.idle |= pad_bits(open.pad, open.faces, open.axes);  // (the press that asked for it)
    for (size_t ch = 0; ch < g_pads.size(); ++ch) {
        if (g_pads[ch]) SDL_RumbleGamepad(g_pads[ch], 0, 0, 0), SDL_SetGamepadPlayerIndex(g_pads[ch], -1);
        g_pads[ch] = nullptr;
        g_lost_seats.clear();
        g_pad_taps[ch].store(0, std::memory_order_relaxed);
    }
    std::fprintf(stderr, "qilin_run: controllers: each takes a Wii Remote again at its next press\n");
    update_battery();
}

void controls_changed() {
    rebuild_controls();
    update_keys();
    update_pad();
}
double audio_queued_ms() { return g_audio_ms.load(std::memory_order_relaxed); }
#if defined(QILIN_IOS)
double audio_device_ms() { return g_ios_device_ms; }
#else
double audio_device_ms() { return g_audio.load(std::memory_order_relaxed) ? g_device_period_ms : 0; }
#endif
double display_hz() { return g_display_hz.load(std::memory_order_relaxed); }
#if defined(QILIN_IOS)
int sound_path_ms() { return g_ios_path_ms.load(std::memory_order_relaxed); }
#endif
const std::string& mode_note() { return g_mode_note; }
void display_settings_changed() { apply_display_mode(); }

int controller_channel(uint32_t id) {
    if (SDL_Gamepad* pad = SDL_GetGamepadFromID(SDL_JoystickID(id)))
        for (unsigned ch = 0; ch < g_pads.size(); ++ch)
            if (g_pads[ch] == pad) return int(ch);
    return -1;
}

AudioOutput audio_output() {
    AudioOutput o;
    o.open = g_audio.load(std::memory_order_relaxed) != nullptr;
#if defined(_WIN32)
    o.exclusive = g_exclusive.load(std::memory_order_relaxed);
#endif
    o.short_buffer = g_opened_short;
    o.on_chosen_device = g_on_chosen_device;
    o.device = g_opened_device;
    o.floor_ms = g_floor_ms.load(std::memory_order_relaxed);
    o.cushion_ms = g_cushion_ms.load(std::memory_order_relaxed);
    o.gaps = stats().audio_underruns;
    return o;
}

std::string sound_report() {
    const AudioOutput o = audio_output();
    if (!o.open) return "no output";
    const qilin::PlayingDevice::Format on = g_playing_on.get();
    char text[200];
    std::snprintf(text, sizeof text, "%s, %d Hz, %.1f ms device buffer, %d ms held ahead (%d of them added), %llu gaps, ratio %.5f",
                  o.exclusive ? "exclusive" : "shared", o.exclusive ? g_exclusive_hz.load(std::memory_order_relaxed) : on.rate, audio_device_ms(),
                  g_held_ms.load(std::memory_order_relaxed), o.cushion_ms, static_cast<unsigned long long>(o.gaps), stats().audio_ratio);
    std::string out = text;
    out += g_opened_raw ? ", without the driver's effects" : ", with the driver's effects if it has any";
    for (int power = 0; power < 3; ++power)
        if (const std::string line = g_verdict.text(power); !line.empty()) out += "\n  " + line;
    return out;
}

void audio_settings_changed() {
    if (hidden()) return;
    const Settings& s = settings();
    const bool changed = s.sound_device != g_opened_device || (s.audio_latency_ms < 30) != g_opened_short ||
                         s.exclusive_audio != g_opened_exclusive || s.raw_sound != g_opened_raw;
    if (!changed) return;
#if defined(_WIN32)
    // The exclusive output's thread is stopped first (it lets go of the device and no longer reads
    // its stream); one that doesn't answer keeps its stream, and the change waits for the next start.
    if (g_exclusive.load(std::memory_order_relaxed)) {
        if (!wasapi::close()) return;
        g_exclusive.store(false, std::memory_order_relaxed);
    }
#endif
    // The menu's choice of device, the short device buffer for a latency under 30 ms, or
    // exclusive mode took effect only at the next start (SDL takes them only as the output
    // opens). Let go of now, while the game is parked, and the main loop opens it again as
    // the settings say.
    SDL_AudioStream* stream = g_audio.load(std::memory_order_relaxed);
    if (!stream) return;  // (none open: the main loop's next try opens it so)
    if (!g_audio.compare_exchange_strong(stream, nullptr)) return;
    std::fprintf(stderr, "qilin_run: audio: the sound settings changed: opening the output again\n");
    retire_audio(stream);
    reap_audio();  // gone before the new one opens (exclusive mode is refused while it's open)
    g_settings_reopen = true;
}

void place_window(uint32_t display) {
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
    (void)display;  // (the whole screen, always)
#else
    if (!g_window || qilin::host::steam_game_mode()) return;  // (one screen, all of it the game's)
    const bool full = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) != 0;
    // SDL changes a window's state as the system gets to it: left full screen without waiting,
    // the move below was dropped by some systems, and the window went back to full screen on
    // the display it had (the menu's choice of display then did nothing to a full-screen one).
    if (full) {
        SDL_SetWindowFullscreen(g_window, false);
        SDL_SyncWindow(g_window);
    }
    if (SDL_GetWindowFlags(g_window) & SDL_WINDOW_MAXIMIZED) {
        SDL_RestoreWindow(g_window);
        SDL_SyncWindow(g_window);
    }
    // Its size kept where it fits the new display; otherwise (a 4x window from a 4K display on a
    // 1080p one, past its edges) the size the game would open at there.
    int w = 0, h = 0, fit_w = 0, fit_h = 0;
    SDL_GetWindowSize(g_window, &w, &h);
    window_size_for(SDL_DisplayID(display), fit_w, fit_h);
    SDL_Rect usable{};
    if (SDL_GetDisplayUsableBounds(SDL_DisplayID(display), &usable) && (w > usable.w || h > usable.h))
        SDL_SetWindowSize(g_window, fit_w, fit_h);
    const int at = int(SDL_WINDOWPOS_CENTERED_DISPLAY(SDL_DisplayID(display)));
    SDL_SetWindowPosition(g_window, at, at);
    SDL_SyncWindow(g_window);
    if (full && !SDL_SetWindowFullscreen(g_window, true))
        std::fprintf(stderr, "qilin_run: can't go full screen on the display chosen: %s\n", SDL_GetError());
#endif
}

void show_fatal(const char* message) {
    static std::atomic<bool> shown{false};  // a stop while showing one: the first is enough
    if (shown.exchange(true)) return;
#if defined(QILIN_IOS)
    ios::show_fatal(message);
#elif defined(QILIN_ANDROID)
    const std::string text = std::string(message) +
                             "\n\nOn the start screen, Save troubleshooting log keeps the log (qilin_run.log) where you choose.";
    if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Beat the Beat stopped", text.c_str(), nullptr))
        std::fprintf(stderr, "qilin_run: can't show the message: %s\n", SDL_GetError());
#else
    // A desktop started from a shortcut or by double-clicking the program: the window went away
    // with no word of why. The player kit's launcher shows the stop and the log itself, and a
    // scripted run has nobody to click the box.
    if (!windowed() || bot::active() || hidden() || started_by_launcher()) return;
    std::string text = message;
    // The log in use: with QILIN_LOG=console, or no data folder, there is no file, and the box
    // named one that had nothing of this run in it (the run before's, or none at all).
    if (const std::string log = log_to_file(); !log.empty())
        text += "\n\nWhat happened is in the log: " + log + "\nIt is kept until the next start.";
    else
        text += "\n\nThis run's log went to the console only (QILIN_LOG=console, or no data folder).";
    if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Beat the Beat stopped", text.c_str(), g_window))
        std::fprintf(stderr, "qilin_run: can't show the message: %s\n", SDL_GetError());
#endif
}

void save_pipelines() { gx::save_pipelines_at_exit(); }

void stop_rumble() {
    // Through SDL's own list of opened pads (it locks them): any thread, while the main
    // thread may be attaching or dropping one.
    int n = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&n)) {
        for (int i = 0; i < n; ++i)
            if (SDL_Gamepad* pad = SDL_GetGamepadFromID(ids[i])) SDL_RumbleGamepad(pad, 0, 0, 0);
        SDL_free(ids);
    }
}

void rumble(unsigned channel, bool on) {
    if (g_rumble[channel].exchange(on) == on || !g_wake_event) return;
    if (on) g_rumble_knock[channel].begun = true;
    SDL_Event e{};
    e.type = g_wake_event;  // the main thread applies it (SDL_PushEvent is thread-safe)
    SDL_PushEvent(&e);
}

// qilin_run --controllers: every game device SDL sees, then each change of
// the Wii Remote's buttons the controllers make, for `seconds`. The same
// code paths as the game's (attach_pad, update_pad), with no game.
bool test_controllers(unsigned seconds) {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    use_controller_db();
    if (!SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_EVENTS)) {
        std::fprintf(stderr, "qilin_run: SDL can't start: %s\n", SDL_GetError());
        return false;
    }
    std::fprintf(stderr, "qilin_run: SDL %d.%d.%d; looking for controllers for %u s (press buttons)\n", SDL_MAJOR_VERSION,
                 SDL_MINOR_VERSION, SDL_MICRO_VERSION, seconds);
    attach_connected();
    static constexpr struct {
        uint16_t bit;
        const char* name;
    } kNames[] = {{kButtonA, "A"},       {kButtonB, "B"},         {kButton1, "1"},       {kButton2, "2"},
                  {kButtonPlus, "+"},    {kButtonMinus, "-"},     {kButtonHome, "Home"}, {kButtonUp, "Up"},
                  {kButtonDown, "Down"}, {kButtonLeft, "Left"},   {kButtonRight, "Right"}};
    rebuild_controls();  // the settings' bindings, as in the game
    const uint64_t end = SDL_GetTicks() + 1000ull * seconds;
    uint16_t last = 0;
    unsigned changes = 0;
    while (SDL_GetTicks() < end) {
        SDL_Event e;
        if (!SDL_WaitEventTimeout(&e, 50)) continue;
        // Ctrl+C in the console (SDL turns it into a quit) or the system ending the program:
        // it went on looking for the rest of its 20 s.
        if (e.type == SDL_EVENT_QUIT) {
            std::fprintf(stderr, "qilin_run: stopped looking (asked to quit)\n");
            break;
        }
        switch (e.type) {
        case SDL_EVENT_GAMEPAD_ADDED: attach_pad(e.gdevice.which); break;
        case SDL_EVENT_GAMEPAD_REMOVED: detach_pad(e.gdevice.which); break;
        case SDL_EVENT_GAMEPAD_REMAPPED: remap_pad(e.gdevice.which); break;
        case SDL_EVENT_JOYSTICK_ADDED: note_joystick(e.jdevice.which); break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
        case SDL_EVENT_GAMEPAD_AXIS_MOTION: update_pad(); break;
        default: break;
        }
        const uint16_t now = remote_buttons(pad_bits_held());
        if (now != last) {
            ++changes;
            std::fprintf(stderr, "qilin_run: the Wii Remote's buttons held:");
            for (const auto& n : kNames)
                if (now & n.bit) std::fprintf(stderr, " %s", n.name);
            std::fprintf(stderr, "%s\n", now ? "" : " (none)");
            last = now;
        }
    }
    std::fprintf(stderr, "qilin_run: %zu gamepad(s) open, %u button change(s) seen\n",
                 g_open.size(), changes);
    SDL_Quit();
    return true;
}

// What a player can do when the graphics can't be started.
constexpr const char* kVulkanAdvice = ".\n\nThe game needs a graphics card with Vulkan 1.3. Install the newest driver from the card's maker (NVIDIA, "
                                      "AMD or Intel; on Linux the distribution's Mesa or NVIDIA packages), then start the game again.";

bool run(const std::function<void()>& game) {
    // QILIN_MENU_TOGGLE=<seconds>,...: the menu opened or closed at those times after start
    // (scripted runs: the pause, the overlay). Read before anything starts: a list that didn't
    // read returned from here with the game's thread and the menu already running, and the
    // program ended under them (saying QILIN_HEADLESS would run it without a window). Said and
    // left out instead, as QILIN_RUN_SECONDS is.
    std::vector<uint64_t> toggles;
    if (const char* v = std::getenv("QILIN_MENU_TOGGLE"); !seconds_list(v, toggles))
        std::fprintf(stderr, "qilin_run: QILIN_MENU_TOGGLE=%s isn't seconds, comma-separated: the menu isn't opened by it\n", v);
    SDL_SetHint(SDL_HINT_APP_NAME, kGameName);
    // Controllers are read whether or not the window has the focus (SDL drops
    // their input in the background otherwise: a click elsewhere, an overlay,
    // and the controller seemed dead).
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    use_controller_db();
    // (The system's volume mixer shows the sound under the game's name, and knows it for a game's.)
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_NAME_STRING, kGameName);
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_TYPE_STRING, "game");
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_STREAM_NAME, kGameName);
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_STREAM_ROLE, "Game");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "qilin_run: SDL can't start: %s\n", SDL_GetError());
        return false;
    }
    g_wake_event = SDL_RegisterEvents(1);
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
    SDL_AddEventWatch(on_app_event, nullptr);
#endif
    {
        int percent = -1;
        const bool battery = SDL_GetPowerInfo(nullptr, &percent) == SDL_POWERSTATE_ON_BATTERY;
        std::fprintf(stderr, "qilin_run: the computer: %s, %d processor threads, %d MB of memory%s\n", SDL_GetPlatform(), SDL_GetNumLogicalCPUCores(),
                     SDL_GetSystemRAM(), battery ? ", on its battery" : "");
        std::fprintf(stderr, "qilin_run: settings changed from the defaults: %s\n", changed_settings(settings()).c_str());
    }
#if !defined(QILIN_IOS) && !defined(QILIN_ANDROID)
    note_starting();
    g_starting = true;
    if (!hidden()) gx::load_driver_ahead();  // (while the window is made)
#endif
    g_window = open_window();
    if (!g_window) {
        const std::string why = SDL_GetError();
        started();  // (not the graphics' fault: no mark for the next start)
        std::fprintf(stderr, "qilin_run: no window: %s\n", why.c_str());
        show_fatal(("The game's window can't be opened: " + why + kVulkanAdvice).c_str());
        return false;
    }
    g_show_stop = show_fatal;  // a stop is said in a box from here (show_fatal says when not)
    if (!bot::active() && !hidden()) {
        catch_host_quits();
        watch_session_end();
        if (!started_by_launcher()) show_crashes(log_to_file());
    }
    // The focus as the window opens: its events only say a change, so a window that opened behind
    // another (started from the launcher, or the player went elsewhere while it loaded) played
    // its sound with "mute when not in front" on until it had been in front once.
    g_unfocused.store((SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS) == 0 && !hidden(), std::memory_order_relaxed);
    start_step("the window");
    if (!gx::init_vulkan(g_window)) {
        show_fatal(("The game's picture can't be started: " + gx::init_problem() + kVulkanAdvice).c_str());
        return false;
    }
    start_step("the graphics card");
    if (!hidden()) open_audio();
    start_step("the sound device");
    rebuild_controls();
    g_muted.store(settings().muted, std::memory_order_relaxed);
    attach_connected();
    std::fprintf(stderr,
                 "qilin_run: settings: %s (%ux internal resolution, %ux anisotropic filtering)\n"
                 "qilin_run: controls as the settings file has them (the menu's Controls page sets them); "
                 "F1 or Esc: settings, F3: frame times, F11 or Alt+Enter: full screen\n",
                 qilin::utf8_path(settings_path()).c_str(), gx::internal_scale(), settings().anisotropy);

    apply_display_mode();  // before the game's threads: the clock's speed is set here first
    g_report_extra = gx::vblank_report;
#if !defined(_WIN32)
    qilin::host::raise_through_desktop();                          // (Linux: where the player has no right to one)
    qilin::host::raise_this_thread(qilin::host::ThreadRole::game);  // (this loop: input, and the picture where it is shown from here)
#endif
    start_guest_thread(game);  // the guest's stack size (machine.hpp), not the system's default
    Menu menu(g_window);
    for (uint64_t& at : toggles) at += SDL_GetTicks();  // (from now)
    auto quit = [](bool again = false) {
        // (The system ends the process itself within 5 s when the session ends or the console closes.)
        const bool soon = host_quit_soon();
        stop_rumble_now();
        report_sound_whole();
        started();
#if !defined(QILIN_IOS) && !defined(QILIN_ANDROID)
        if (follow_window()) save_settings_later();
#endif
        // The game parked first (at most a second): closing the window in the middle of a save
        // (the game's write, close and move home) ended the program with the save torn. A
        // parked game runs no code, so no save is half done.
        request_pause(true);
        for (int i = 0; i < 200 && !game_parked(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
#if !defined(QILIN_IOS) && !defined(QILIN_ANDROID)
        // Gone from the screen now: what is left to write (a save, the graphics card's prepared work) is written behind
        // it. On a slow disk the window stood there, dead, for as long as that took.
        if (!hidden()) SDL_HideWindow(g_window);
#endif
        save_pipelines();  // those made in the last seconds, not compiled again at the next start
        (void)finish_nand_commits(soon ? 2500 : 5000);  // and a save the game just closed, still going to the disk
        finish_settings_saves(soon ? 500 : 2000);  // an F3 or F11 just before is still kept
        (void)qilin::host::file_writes().wait(std::chrono::milliseconds(soon ? 500 : 10'000));  // and an F9 capture
        std::fflush(stderr);
        flush_log();
        if (again) {
            std::fprintf(stderr, "qilin_run: the game starts again (the settings menu)\n");
            flush_log();
            restart_process();  // (comes back only if it couldn't: a quit then)
        }
        std::_Exit(0);
    };
    // A thread that only watches, as Mario Kart, Billy Hatcher and Punch-Out
    // have (it also reads the power source, for report_sound): it says in the log when the game ends no frame for 10 s while
    // not paused (stuck, or a long load), when this loop (input, the menu)
    // stops for 5 s, and when each goes again. It changes nothing: the log
    // is for working out what happened. Not under the bot, which holds the
    // game between frames for as long as it likes.
    static std::atomic<uint64_t> main_passes{0};
    if (!bot::active()) started_aside("the watchdog's look at the game", [] {
        g_power.store(power_source(), std::memory_order_relaxed);
        uint64_t seen_frames = frames_ended(), seen_passes = main_passes.load();
        unsigned game_still = 0, main_still = 0;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            g_power.store(power_source(), std::memory_order_relaxed);
            if (const uint64_t f = frames_ended(); f != seen_frames || pause_requested()) {
                if (game_still >= 10) std::fprintf(stderr, "qilin_run: watchdog: the game ends frames again, after %u s without one\n", game_still);
                seen_frames = f, game_still = 0;
            } else if (++game_still == 10) {
                std::fprintf(stderr, "qilin_run: watchdog: the game has ended no frame for 10 s (stuck, or a long load), at frame %llu\n",
                             static_cast<unsigned long long>(f));
            }
            if (const uint64_t p = main_passes.load(); p != seen_passes) {
                if (main_still >= 5) std::fprintf(stderr, "qilin_run: watchdog: the main loop runs again, after %u s stopped\n", main_still);
                seen_passes = p, main_still = 0;
            } else if (++main_still == 5) {
                std::fprintf(stderr, "qilin_run: watchdog: the main loop (input, the menu) has been stopped for 5 s (held by the system while the window is moved or sized, or stuck)\n");
            }
        }
    });
    // The graphics device lost while the game runs (gx_vulkan.hpp), and the game parked: everything that
    // draws is made again on a new one, and the game goes on where it was. A driver being updated can be
    // away for a while: the window waits for a card, answers and can be closed. Lost again and again
    // (kLosses in two minutes), the player is told and the program ends.
    constexpr size_t kLosses = 3;
    std::vector<uint64_t> losses;  // SDL ticks
    const auto draw_again = [&] {
        const uint64_t began = SDL_GetTicks();
        std::erase_if(losses, [began](uint64_t t) { return began - t > 120'000; });
        losses.push_back(began);
        std::fprintf(stderr, "qilin_run: the graphics device was lost (%zu in the last two minutes): the game is paused, everything that draws is made again\n",
                     losses.size());
        stop_rumble_now();
        gx::let_go_device([&menu] { menu.graphics_gone(); });
        const auto give_up = [&menu](const std::string& why) {
            std::fprintf(stderr, "qilin_run: %s: the game ends here (saves are kept)\n", why.c_str());
            if (menu.is_open()) save_settings();
            (void)qilin::host::file_writes().wait(std::chrono::seconds(5));
            (void)finish_nand_commits(5000);
            finish_settings_saves(2000);
            std::fflush(stderr);
            show_fatal(("The graphics driver stopped, and the game can't go on drawing. Your saves are safe: start the game again. If it keeps "
                        "happening, update the graphics driver, or lower the internal resolution in the settings.\n\n" + why + ".").c_str());
            flush_log();
            std::_Exit(1);
        };
        if (losses.size() >= kLosses) give_up("The graphics device was lost " + std::to_string(losses.size()) + " times in two minutes");
        unsigned refused = 0;  // a card is there, and doesn't start
        bool told = false;
        for (uint64_t next = 0;; SDL_Delay(10)) {
            main_passes.fetch_add(1, std::memory_order_relaxed);
            SDL_PumpEvents();
            // (The rest of what comes waits for the main loop: controllers that come and go, the window's
            // changes. What only says where something is now would fill the queue.)
            for (const uint32_t moved : {SDL_EVENT_MOUSE_MOTION, SDL_EVENT_FINGER_MOTION, SDL_EVENT_JOYSTICK_AXIS_MOTION, SDL_EVENT_GAMEPAD_AXIS_MOTION,
                                         SDL_EVENT_GAMEPAD_SENSOR_UPDATE})
                SDL_FlushEvent(moved);
            if (SDL_HasEvent(SDL_EVENT_QUIT) || SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED) || host_quits() > 0) {
                std::fprintf(stderr, "qilin_run: closed, or asked to end, while waiting for the graphics driver\n");
                if (menu.is_open()) save_settings();
                quit();
            }
            if (g_background.load(std::memory_order_relaxed)) continue;  // (no window to draw to there)
            const uint64_t now = SDL_GetTicks();
            if (now < next) continue;
            const bool there = gx::card_there();
            if (there && gx::start_again()) break;
            next = SDL_GetTicks() + 1000;
            if (!std::exchange(told, true)) {
                std::fprintf(stderr, "qilin_run: no graphics card can be drawn with just now: the game waits until one can\n");
                SDL_SetWindowTitle(g_window, (std::string(kGameName) + " (waiting for the graphics driver)").c_str());
            }
            if (there && ++refused >= 30) give_up("The graphics card is there, and the game's picture can't be started on it: " + gx::init_problem());
            if (hidden() && now - began >= 90'000) give_up("No graphics card in 90 seconds");  // (nobody to close it)
        }
        if (told) SDL_SetWindowTitle(g_window, kGameName);
        menu.graphics_back();
        apply_display_mode();
        update_keys(), update_pad();
        for (OpenPad& open : g_open) open.axis_taps = open.axes;
        std::fprintf(stderr, "qilin_run: drawing again after the lost device, %.1f s later\n", double(SDL_GetTicks() - began) / 1000.0);
        request_lost_pause(false);  // (lost again meanwhile: asked for again at the next pass)
    };
    for (;;) {
        main_passes.fetch_add(1, std::memory_order_relaxed);
        SDL_Event e;
        // The menu draws a frame each pass while it's up (vsync paces it).
        bool got = SDL_WaitEventTimeout(&e, menu.busy() || chord_waiting() ? 10 : 100);
        const bool was_shown = menu.is_open();
        while (got) {
            bool taken = false;
            try {  // F1 or Esc closing the menu applies the settings
                taken = menu.handle(e);
            } catch (const Stop& s) {
                report_stop(s);
                stop_rumble_now();
                (void)qilin::host::file_writes().wait(std::chrono::seconds(5));  // (an F9 capture being written)
            (void)finish_nand_commits(5000);  // (and a save the game just closed)
                std::fflush(stderr);
                flush_log();
                std::_Exit(1);
            }
            if (taken) {
                if (menu.is_open()) follow_held(e);  // a control being set reads it (update_held)
                got = SDL_PollEvent(&e);
                continue;
            }
            switch (e.type) {
            case SDL_EVENT_QUIT:
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            // (Android ending the app, its activity destroyed, comes as a quit; iPadOS's end: on_app_event.)
                if (menu.is_open()) save_settings();
                menu.finish_pending_capture();
                quit();
                break;
            case SDL_EVENT_KEY_DOWN:
#if !defined(QILIN_IOS) && !defined(QILIN_ANDROID)  // iPadOS and Android: the whole screen, always
                // Alt with either Enter (the keypad's too, as Windows' own Alt+Enter takes it: it
                // pressed whatever the keypad's Enter is bound to instead).
                if (e.key.key == SDLK_F11 ||
                    ((e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) && (e.key.mod & SDL_KMOD_ALT))) {
                    if (e.key.key != SDLK_F11) g_fullscreen_key = e.key.scancode;  // no control until let go
                    update_keys();
                    if (e.key.repeat || qilin::host::steam_game_mode()) break;  // (held: once; there a smaller window would be blurred up to the screen)
                    const bool full = !(SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN);
                    // Kept for the next start only if it happened (a display that refuses it
                    // left the setting saying full screen while the window stayed as it was).
                    // With the game running, only the main thread writes settings, and the game
                    // doesn't read this one; the open menu saves when it closes.
                    if (!SDL_SetWindowFullscreen(g_window, full)) {
                        std::fprintf(stderr, "qilin_run: can't switch %s full screen: %s\n", full ? "to" : "out of", SDL_GetError());
                        break;
                    }
                    settings().fullscreen = full;
                    if (!menu.is_open()) save_settings_later();  // (its flush off the main thread: input goes on)
                    break;  // Alt+Enter isn't the remote's +
                }
#endif
                if (!e.key.repeat) {
                    const uint16_t second = settings().second_keyboard ? number_pad_button(e.key.scancode) : uint16_t(0);
                    if (second && e.key.scancode != g_fullscreen_key) g_second_taps.fetch_or(second, std::memory_order_relaxed);
                    for (const auto& [code, button] : g_controls.keys)
                        if (code == e.key.scancode && !second) g_key_taps.fetch_or(button, std::memory_order_relaxed);
                    for (size_t i = 0; i < g_own_pressed.size(); ++i)
                        if (std::ranges::count(g_controls.own_keys[i], e.key.scancode)) ++g_own_pressed[i];
                }
                update_keys();
                break;
            case SDL_EVENT_KEY_UP: update_keys(); break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                // Let go of everything held: the key or button's release
                // goes to the other window (SDL clears its keyboard state;
                // a click held through Alt+Tab would stay down).
                g_unfocused.store(true, std::memory_order_relaxed);
                g_mouse_held = 0;
#if !defined(QILIN_ANDROID)
                let_go_touch();
#endif
                update_keys();
                update_pad();
                break;
            case SDL_EVENT_WINDOW_FOCUS_GAINED: g_unfocused.store(false, std::memory_order_relaxed); break;
#if !defined(QILIN_IOS)
            case SDL_EVENT_AUDIO_DEVICE_FORMAT_CHANGED:
                if (!e.adevice.recording) follow_audio_period(true);
                break;
#endif
            // The output's device unplugged: a device chosen by name isn't
            // followed by SDL as the default is. Let go of its stream (left
            // as it is: the game's thread may be in it) and open the output
            // again below, which falls back to the default.
            case SDL_EVENT_AUDIO_DEVICE_REMOVED:
                if (SDL_AudioStream* stream = g_audio.load(std::memory_order_relaxed); stream && !e.adevice.recording &&
#if defined(_WIN32)
                                                                                        !g_exclusive.load(std::memory_order_relaxed) &&
#endif
                                                                                        SDL_GetAudioStreamDevice(stream) == e.adevice.which) {
                    std::fprintf(stderr, "qilin_run: audio: the sound device went away; opening the output again\n");
                    if (g_audio.compare_exchange_strong(stream, nullptr)) retire_audio(stream);
                }
                break;
            case SDL_EVENT_AUDIO_DEVICE_ADDED:
                if (!e.adevice.recording && !hidden()) follow_chosen_device(e.adevice.which);
                break;
            case SDL_EVENT_GAMEPAD_ADDED:
                attach_pad(e.gdevice.which);
                if (controller_channel(e.gdevice.which) >= 0) menu.controller_back();  // (the one that was lost)
                break;
            case SDL_EVENT_JOYSTICK_ADDED: note_joystick(e.jdevice.which); break;
            case SDL_EVENT_GAMEPAD_REMOVED: {
                const bool played = controller_channel(e.gdevice.which) >= 0;
                // (Gone flat in the middle of a song, and nothing said why no press counted.)
                if (const char* const name = played ? SDL_GetGamepadName(SDL_GetGamepadFromID(e.gdevice.which)) : nullptr) g_pad_news = std::string(name) + ": disconnected";
                detach_pad(e.gdevice.which);
                if (played && settings().pause_on_disconnect && !menu.is_active()) {
                    std::fprintf(stderr, "qilin_run: a controller that was playing was disconnected: the settings menu opens (pause_on_disconnect)\n");
                    menu.toggle();
                    menu.controller_lost();
                }
                break;
            }
            case SDL_EVENT_GAMEPAD_REMAPPED: remap_pad(e.gdevice.which); break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
            case SDL_EVENT_GAMEPAD_AXIS_MOTION: pad_event(e); break;
            case SDL_EVENT_JOYSTICK_BATTERY_UPDATED: update_battery(); break;
#if !defined(QILIN_ANDROID)
            case SDL_EVENT_FINGER_DOWN:
            case SDL_EVENT_FINGER_MOTION:
            case SDL_EVENT_FINGER_UP:
            case SDL_EVENT_FINGER_CANCELED:
                if (int w = 0, h = 0; touch_plays() && !menu.is_active() && SDL_GetWindowSize(g_window, &w, &h)) {
                    place_touch(g_window);
                    if (finger_event(e, float(w), float(h))) menu.toggle();
                }
                break;
#endif
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
#if !defined(QILIN_ANDROID)
                if (e.button.which == SDL_TOUCH_MOUSEID && touch_plays()) break;  // (the finger itself has played: finger_event)
#endif
                if (const uint32_t bit = mouse_bit(e.button.button)) {
                    const bool down = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
                    g_mouse_held = down ? g_mouse_held | bit : g_mouse_held & ~bit;
                    // A click is kept for the next report as a key is (the mouse plays the
                    // keyboard's remote): its press and release pumped together, or both between
                    // two 5 ms reports, never reached the game.
                    if (down) g_key_taps.fetch_or(remote_buttons(bit), std::memory_order_relaxed);
                    if (down) press_own(bit);
                    update_pad();
                }
                break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WINDOW_RESTORED: gx::window_resized(); break;  // (restored: back from minimised)
            // Full screen switched (F11, the menu) or the display changed:
            // the game's clock and the vblank lock follow the refresh now.
            case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
            case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
                apply_display_mode();
#if !defined(QILIN_IOS) && !defined(QILIN_ANDROID)  // (the whole screen, always)
                // Full screen as the system switched it (macOS's green button or its menu, a
                // window manager's key, a double-click on some title bars): kept for the next
                // start as F11's is. Only F11 and the menu were, so the next start undid it. The
                // open menu saves it as it closes (its own Display choice passes through here).
                if (const bool now = e.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN;
                    !hidden() && !qilin::host::steam_game_mode() && !menu.is_active() && settings().fullscreen != now) {
                    settings().fullscreen = now;
                    save_settings_later();
                }
#endif
                break;
            // Another display, or another mode or scale under the window: a
            // new swapchain too (Mario Kart's), not only on a new size.
            case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
                // Only the window's own display: SDL says it for every display, and another
                // one's change (a second monitor's refresh, a laptop's panel as it goes on or
                // off its charger while the game is on another) rebuilt the swapchain, a hitch
                // with a wait for the GPU, for nothing.
                if (e.display.displayID != SDL_GetDisplayForWindow(g_window)) break;
                [[fallthrough]];
            case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
                gx::window_resized();
                apply_display_mode();
                break;
            default:
                if (e.type == g_wake_event) apply_rumble();
                break;
            }
            got = SDL_PollEvent(&e);
        }
        if (chord_waiting() && !menu.is_active()) update_pad();  // (a first Back or Start, by now held for itself)
        // (Over the game only: the open menu takes the keys, and has the tick for it.)
        if (const OwnPressed own = take_own_pressed(); own.any) {
            if (!own.say.empty()) menu.say(own.say);
            if (own.save) save_settings_later();
            if (own.screenshot) menu.request_screenshot();
            if (own.menu) menu.toggle();
        }
        if (!hidden()) say_of_sound(menu);
        if (!g_pad_news.empty()) menu.say(std::exchange(g_pad_news, {}));
        if (!g_battery_low.empty()) menu.say(std::exchange(g_battery_low, {}));
        g_muted.store(settings().muted, std::memory_order_relaxed);
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
        {
            static uint64_t next_heat = 0;
            if (const uint64_t now = SDL_GetTicks(); now >= next_heat) {
                next_heat = now + 1000;
                if (phone::look() && settings().ease_off) std::fprintf(stderr, "qilin_run: the device is %s\n", phone::sparing() ? "hot (or saves its battery): SMAA and FSR rest" : "cool again");
            }
        }
#endif
        // Asked to end by the system, or from the console the game was started in: as the window's close.
        if (host_quits() > 0) {
            std::fprintf(stderr, "qilin_run: %s: the game closes\n", host_quit_soon() ? "the system or the console is closing" : "asked to end from the console");
            if (menu.is_open()) save_settings();
            if (!host_quit_soon()) menu.finish_pending_capture();
            quit();
        }
        if (gx::frames_shown() > 0) started();
        bool say_why = false;  // the still picture is to be drawn anew, with why it stands
#if !defined(QILIN_IOS)  // (iPadOS: out of the front is the background)
        // The settings' pause while another window (Android: another app) is in front. Only once this one has been: started
        // behind another, the game stood still before its first picture.
        if (!hidden() && !bot::active()) {
            // Nor before a picture: it would stand on a black screen.
            static bool had_focus = false, asked = false;
            static uint64_t note_due = 0;
            const bool away = g_unfocused.load(std::memory_order_relaxed);
            had_focus |= !away;
            if (const bool now = settings().pause_unfocused && had_focus && away && (asked || gx::frames_shown() > 0); now != asked) {
                asked = now;
                request_focus_pause(now);
                if (!now) menu.pause_note("");
                note_due = 0;
                std::fprintf(stderr, "qilin_run: %s\n", now ? "the window lost the focus: the game is paused (pause_unfocused)"
                                                            : "the window has the focus: the game goes on");
            }
            // The picture stands still with nothing to say why, as long as the other window keeps the focus (a handheld's
            // floating panel): said over it. Drawn anew once a second, for a window that changes its size meanwhile.
            if (asked && game_parked() && !menu.is_active() && !gx::device_lost() && SDL_GetTicks() >= note_due
#if defined(QILIN_ANDROID)
                && !g_background.load(std::memory_order_relaxed)
#endif
            ) {
                note_due = SDL_GetTicks() + 1000;
#if defined(QILIN_ANDROID)
                menu.pause_note("Paused: another app is in front. Touch the picture to go on.");
#else
                menu.pause_note("Paused: another window is in front.");
#endif
                say_why = true;
            }
#if !defined(QILIN_ANDROID)
            static uint64_t next_look = 0;
            if (const uint64_t now = SDL_GetTicks(); now >= next_look) next_look = now + 1000, follow_window();
#endif
        }
#endif
#if !defined(QILIN_IOS) && !defined(QILIN_ANDROID)
        // (Ten seconds and more: a shorter stretch without the clock read is a stall, not the lid shut.
        // Not on a phone or a tablet: the system pauses and resumes the app there, and a minute in
        // another one opened the menu on the way back.)
        if (take_sleep() >= 10'000'000'000 && settings().pause_asleep && !menu.is_active() && !hidden() && !bot::active()) {
            std::fprintf(stderr, "qilin_run: the computer slept: the settings menu opens (pause_asleep)\n");
            menu.toggle();
        }
#endif
        try {  // the renderer can stop on this thread too while the menu has it
            if (!toggles.empty() && SDL_GetTicks() >= toggles.front()) {
                toggles.erase(toggles.begin());
                menu.toggle();
            }
#if defined(QILIN_ANDROID)
            // The touch overlay's Settings button: the menu opens or closes,
            // and while it is open or opening the fingers are its own.
            if (android_touch::take_menu_request()) menu.toggle();
#endif
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
            if (!g_background.load(std::memory_order_relaxed))  // no GPU work in the background
#endif
            menu.tick();
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
            if (g_memory_low.exchange(false, std::memory_order_relaxed)) gx::low_memory(game_parked());
#endif
            if (say_why && !menu.is_active()) gx::present_paused();
            if (say_why) menu.pause_note("");
#if defined(QILIN_ANDROID)
            android_touch::set_menu(menu.is_active());
#endif
        } catch (const Stop& s) {
            report_stop(s);
            stop_rumble_now();
            (void)qilin::host::file_writes().wait(std::chrono::seconds(5));  // (an F9 capture being written)
            (void)finish_nand_commits(5000);  // (and a save the game just closed)
            std::fflush(stderr);
            flush_log();
            std::_Exit(1);
        }
        if (gx::device_lost()) {
            request_lost_pause(true);
            if (game_parked() && !g_background.load(std::memory_order_relaxed)) draw_again();
        }
        // (Parked under the menu, or for the focus: the game and its sound wait, and the screen may go off.)
        qilin::host::rest_screen((menu.is_open() || g_unfocused.load(std::memory_order_relaxed)) && game_parked());
        if (menu.quit_requested()) {
            menu.finish_pending_capture();
            quit(menu.again_requested());
        }
#if defined(_WIN32)
        // The exclusive device went away (unplugged, the default changed):
        // let go of it (its stream is left, the game's thread may be in it)
        // and open the output again below.
        if (g_exclusive.load(std::memory_order_relaxed) && wasapi::lost()) {
            std::fprintf(stderr, "qilin_run: audio: the device went away; opening the output again\n");
            g_exclusive.store(false, std::memory_order_relaxed);
            // (The exclusive output's thread let go of its stream before it said the device was lost.)
            retire_audio(g_audio.exchange(nullptr));
        }
#endif
        reap_audio();
        report_sound();
#if defined(QILIN_IOS)
        ios_audio_tick();  // an interruption parks the game; a changed output is measured again
#else
        follow_audio_period();  // a device SDL moved to takes its sound in pieces of another size
#endif
        // No sound device (it couldn't be opened, or the one playing was let go of): open it
        // again now, then every 2 s while that fails. (The first try after a loss waited 2 s:
        // headphones unplugged, or a USB interface's driver restarting, left that much silence
        // before the default device took over.)
        if (!hidden()) {
            static uint64_t next_try = 0;
#if defined(QILIN_IOS)
            if (g_audio.load(std::memory_order_relaxed)) {
                next_try = 0;
            } else if (const uint64_t now = SDL_GetTicks(); now >= next_try) {
                // (The first try is made here at once; after one in vain, a thread's.)
                if (next_try == 0 ? !open_audio(true) : audio_tried() ? !open_audio(true) : g_audio_try.load() != 1) next_try = now + 2000;
            }
#else
            if (g_audio.load(std::memory_order_relaxed)) next_try = 0;
            else open_audio_aside(next_try);
#endif
        }
        if (was_shown != menu.is_open()) menu_turned(menu.is_open());
        renew_rumble();
    }
}
#if defined(QILIN_IOS)
bool self_test_display() {
    SDL_SetHint(SDL_HINT_APP_NAME, kGameName);
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "QILIN_IOS_SELFTEST: SDL can't start: %s\n", SDL_GetError());
        return false;
    }
    g_window = open_window();
    if (!g_window) {
        std::fprintf(stderr, "QILIN_IOS_SELFTEST: no window: %s\n", SDL_GetError());
        return false;
    }
    if (!gx::init_vulkan(g_window)) {
        std::fprintf(stderr, "QILIN_IOS_SELFTEST: no renderer\n");
        return false;
    }
    std::fprintf(stderr, "QILIN_IOS_SELFTEST: drawing with %s\n", gx::gpu_in_use().c_str());
    // The sound as run() opens it; with no output (a CI machine's
    // Simulator) the session is still asked and described.
    const bool sound = open_audio();
    std::fprintf(stderr, "QILIN_IOS_SELFTEST: the sound %s\n", sound ? "is open" : "has no output here");
    if (!sound) ios_audio_output(" (no output)");
    Menu menu(g_window);
    std::fprintf(stderr, "QILIN_IOS_SELFTEST: the settings menu %s\n", menu.ok() ? "can draw" : "can't draw");
    try {
        // The frames the menu presents while the game is parked: the
        // renderer's own path to the screen, with no game.
        for (int frame = 0; frame < 60; ++frame) {
            SDL_Event e;
            while (SDL_PollEvent(&e))
                if (e.type == SDL_EVENT_QUIT) {
                    std::fprintf(stderr, "QILIN_IOS_SELFTEST: quit at frame %d\n", frame);
                    return false;
                }
            if (frame < 3 || frame % 20 == 0) std::fprintf(stderr, "QILIN_IOS_SELFTEST: frame %d\n", frame);
            ios_audio_tick();
            gx::present_paused();
        }
    } catch (const Stop& s) {
        std::fprintf(stderr, "QILIN_IOS_SELFTEST: the renderer stopped\n");
        report_stop(s);
        return false;
    }
    std::fprintf(stderr, "QILIN_IOS_SELFTEST: passed\n");
    std::fflush(nullptr);
    std::_Exit(0);  // what a quit does: no teardown
}
#endif

}  // namespace qilin::rt::host
