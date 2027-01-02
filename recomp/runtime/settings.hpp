// The settings file (settings.cpp): enhancements and the console's own
// settings, as in the other Qilin recomps.
//
//   <the game's data folder>/beatthebeat.ini   (QILIN_SETTINGS=<file> instead)
//
// Written with every key, commented, on the first run. A key that isn't
// known or a value that doesn't fit is said (in the log and in the window,
// with its line) and left at its default: the rest of the file is kept, and
// the file as it was is kept beside it as beatthebeat.ini.bad (nothing is
// guessed, and nothing stops the game). Runtime code: no std::format.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <filesystem>
#include <istream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "audio_shape.hpp"
#include "picture_colours.hpp"

namespace qilin::rt {

// How the picture fills the window.
enum class Scaling : uint8_t { integer, fit, stretch };  // whole multiples; the largest that keeps its shape; the whole window
// What it's drawn through: as it is, or a CRT television's raster lines and
// phosphor stripes (shaders/crt.frag).
enum class Look : uint8_t { plain, crt };

// The Wii Remote's buttons, held upright, as the settings and the menu name
// them; each is pressed by any of its bindings.
enum Control : unsigned {
    kCtlA, kCtlB, kCtlOne, kCtlTwo, kCtlPlus, kCtlMinus, kCtlHome, kCtlUp, kCtlDown, kCtlLeft, kCtlRight,
    // No buttons of the remote's: the sound off and on, the volume up and down, a screenshot, the settings menu, the frame times.
    kCtlMute, kCtlLouder, kCtlQuieter, kCtlScreenshot, kCtlMenu, kCtlFrameTimes,
    kControlCount
};
const char* control_name(Control c);   // as the file names it: "a"
const char* control_label(Control c);  // as the menu shows it: "A"
uint16_t control_button(Control c);    // the Wii Remote's button bit (input.hpp); 0 for kCtlMute and after

// A controller's buttons, by an Xbox pad's names (any SDL gamepad maps onto
// them; the face buttons by label where they have letters: face_buttons).
// The left stick counts as the d-pad past half way, the triggers past half
// way. The mouse's left button rides along for binding.
enum PadButton : uint32_t {
    kPadUp = 1u << 0, kPadDown = 1u << 1, kPadLeft = 1u << 2, kPadRight = 1u << 3,
    kPadA = 1u << 4, kPadB = 1u << 5, kPadX = 1u << 6, kPadY = 1u << 7,
    kPadStart = 1u << 8, kPadBack = 1u << 9, kPadGuide = 1u << 10,
    kPadClick = 1u << 11,                // the mouse's left button
    kPadLB = 1u << 12, kPadRB = 1u << 13,  // the shoulder buttons
    kPadLT = 1u << 14, kPadRT = 1u << 15,  // the triggers
    kPadL3 = 1u << 16, kPadR3 = 1u << 17,  // the sticks, pressed in
    // Where the controller has them: Share (a Switch pad's Capture), the paddles at the back (P1 and
    // P3 on the right, P2 and P4 on the left) and a PlayStation pad's touchpad, pressed.
    kPadMisc = 1u << 18, kPadP1 = 1u << 19, kPadP2 = 1u << 20, kPadP3 = 1u << 21, kPadP4 = 1u << 22, kPadTouchpad = 1u << 23,
    // The mouse's other buttons, as its left one.
    kMouseRight = 1u << 24, kMouseMiddle = 1u << 25, kMouseFour = 1u << 26, kMouseFive = 1u << 27,
    kMouseBits = kPadClick | kMouseRight | kMouseMiddle | kMouseFour | kMouseFive,
};

// The letter printed on a face button, as SDL reads it off the controller
// (SDL_GetGamepadButtonLabel); `other` is a PlayStation pad's shapes.
enum class FaceLabel : uint8_t { unknown, a, b, x, y, other };
// The PadButton bits the four face buttons press, given their labels, both
// in SDL's order: south, east, west, north. A pad with A, B, X and Y printed
// on it presses pad:A with the button labelled A wherever it sits: the
// Switch Pro Controller and Joy-Cons have A on the east (SDL3's buttons are
// by position, so their A pressed pad:B and the Wii Remote's B), the
// GameCube controller X on the east. Any other pad (PlayStation's shapes, or
// labels SDL doesn't know) presses by position, as an Xbox pad's: south A,
// east B, west X, north Y. An Xbox pad is the same either way.
std::array<uint32_t, 4> face_buttons(const std::array<FaceLabel, 4>& labels);
// A pad that confirms with the button on the east (Nintendo's layout: A east, B south, by their
// labels): the settings menu then takes that one for choosing and the south one for going back,
// as the pad's own system does. By position (Xbox, PlayStation, unknown labels) and the GameCube
// controller's layout (A south): false.
bool confirm_on_east(const std::array<FaceLabel, 4>& labels);

// One input that presses a control: a controller's button, a key (by SDL's
// scancode name, so the same place on any layout: "Space", "Right Shift"),
// or a button of the mouse's.
struct Binding {
    enum Kind : uint8_t { kPad, kKey, kMouse } kind = kPad;
    uint32_t pad = 0;  // kPad: a PadButton bit; kMouse: the button's, 0 for the left one
    std::string key;   // kKey: the key's name
    // Key names in any case ("space" is SDL's "Space": it looks them up so), so a key bound
    // again by the menu leaves its old control however the file wrote it.
    bool operator==(const Binding& o) const {
        if (kind != o.kind || pad != o.pad || key.size() != o.key.size()) return false;
        for (size_t i = 0; i < key.size(); ++i) {
            const auto a = static_cast<unsigned char>(key[i]), b = static_cast<unsigned char>(o.key[i]);
            if ((a >= 'A' && a <= 'Z' ? a + 32 : a) != (b >= 'A' && b <= 'Z' ? b + 32 : b)) return false;
        }
        return true;
    }
};
// As the file writes it ("pad:RB", "key:Space", "mouse", "mouse:right") and as the menu
// shows it ("Pad RB", "Space", "Mouse").
std::string binding_text(const Binding& b);
std::string binding_label(const Binding& b);
const char* pad_button_name(uint32_t bit);  // null if it isn't one
// Keys kept for the program: Escape and F1 (the menu), F3 (frame times), F9
// (a capture for a report), F11 (full screen).
bool key_reserved(const std::string& name);

using Controls = std::array<std::vector<Binding>, kControlCount>;
// The default layout: the keyboard and a controller (README's table).
Controls default_controls();

// [display] menu_language's names (menu_text.hpp's languages).
inline constexpr const char* kMenuLanguages[] = {"english", "german", "french", "spanish", "italian"};

// [display] overlay_corner's names.
inline constexpr const char* kOverlayCorners[] = {"top_left", "top_right", "bottom_left", "bottom_right"};

struct Settings {
    // [display]
    std::shared_ptr<const Settings> enhanced_display;  // set only during Original comparison
    bool fullscreen = false;          // borderless, at the desktop's mode (F11 or Alt+Enter switch it)
    std::string monitor;              // the display's name (empty: the main one)
    Scaling scaling = Scaling::fit;   // the picture's size in the window
    bool smooth = true;               // filtered at sizes that aren't whole multiples
    bool smaa = false;                // SMAA 1x anti-aliasing, at the picture's own size
    bool ease_off = false;            // Android, iPad: SMAA and FSR rest while the device is hot or saves its battery
    bool fsr = false;                 // AMD FSR 1 where the picture is shown larger than it's drawn (not at whole multiples)
    uint32_t sharpness = 80;          // FSR's sharpening, 0-100
    Look look = Look::plain;          // plain, or a CRT television
    uint32_t scanlines = 60;          // CRT: how dark the gaps between raster lines are, 0-100
    uint32_t mask = 30;               // CRT: the phosphor stripes' strength, 0-100
    // The player's own colours, percent (picture_colours.hpp; 100, and no aid: the game's, bit for bit).
    uint32_t brightness = 100, contrast = 100, gamma = 100, saturation = 100;
    ColourAid colour_aid = ColourAid::none;  // for eyes that see some colours alike
    uint32_t colour_aid_strength = 100;      // 0-100
    bool performance_overlay = false; // frame rate, lows and frame times in a corner (F3 switches it)
    bool overlay_rate_only = false;   // of them, only the frame rate
    unsigned overlay_corner = 0;      // 0 top left, 1 top right, 2 bottom left, 3 bottom right (kOverlayCorners)
    uint32_t menu_scale = 100;        // this menu's and the frame times' size, percent of the usual (kMenuScaleLeast-kMenuScaleMost)
    static constexpr uint32_t kMenuScaleLeast = 75, kMenuScaleMost = 200;
    unsigned menu_language = 0;       // the settings menu's own words: 0 the system's language, else 1 + its place in kMenuLanguages
    uint32_t internal_scale = 1;      // the frame buffer at 1-8x the console's 640x528; 0: from the screen's height
    uint32_t anisotropy = 1;          // texture filtering: 1 (the console's), 2, 4, 8 or 16
    bool texture_packs = true;        // PNG files in textures/load in the data folder drawn in their textures' place (texture_packs.hpp)
    bool dump_textures = false;       // every texture drawn saved to textures/dump, once
    bool copy_filter = true;          // EFB copies through the game's copy filter (the console's deflicker); false: sharper
    bool vsync = true;                // present at the display's refresh (no tearing); off: lowest latency
    bool lock_to_display = true;      // with vsync: the game's clock at the display's refresh when within 0.5% (read at start)
    bool match_refresh = true;        // with vsync: fullscreen switches to a refresh that suits the game (60/120 Hz) if the desktop's doesn't
    bool variable_refresh = false;    // G-Sync/FreeSync/VRR on: the display follows the game's frames (no lock, no mode switch; read at start)
    std::string gpu;                  // the graphics device's name (empty: the best one)
    // The window as it was left, not in full screen: its size (0: the largest whole multiple of the
    // picture that fits), its place (kCentred: in the middle of its display) and whether maximized.
    static constexpr int kCentred = -100'000;
    uint32_t window_width = 0, window_height = 0;
    int window_x = kCentred, window_y = kCentred;
    bool window_maximized = false;
#if defined(__ANDROID__)
    bool pause_unfocused = true;      // the game stands still while another app has the focus (split screen, the notifications, a call's screen)
#else
    bool pause_unfocused = false;     // the game stands still while another window has the focus
#endif
    uint32_t count_down = 0;          // seconds counted before the game goes on as the menu closes (0-5)
    bool pause_asleep = true;         // the settings menu opens when the computer has slept
    // [audio]
    uint32_t audio_volume = 100;      // the game's sound, 0-100 (percent of full)
    bool muted = false;               // the sound off, the volume kept (kCtlMute turns it off and on)
    AudioShape audio_shape;           // one channel for both ears, the sides' balance, the night mode (audio_shape.hpp)
    // Windows defaults to shared output with extra queue headroom for scheduling stalls.
#if defined(_WIN32)
    uint32_t audio_latency_ms = 55;
#else
    uint32_t audio_latency_ms = 10;
#endif
    bool exclusive_audio = false;     // Windows: opt in to WASAPI exclusive mode for the shortest periods
    bool raw_sound = false;           // Windows: without the sound driver's own effects (its "enhancements")
    bool mute_unfocused = false;      // silent while another window has the focus
    std::string sound_device;         // the playback device by its name; empty: the system's default (read at start)
    // Which version's defaults the file's sound settings began from (load_settings_file): every setting
    // is written into the file, so a new default alone never reached who already had one.
    static constexpr uint32_t kSoundDefaults = 2;
    uint32_t sound_defaults = kSoundDefaults;
    // [controls]
    bool rumble = true;  // the Wii Remote's rumble on the controller
    uint32_t rumble_strength = 100;  // 0-100
    uint32_t trigger_point = 50;     // how far a trigger is pulled before it counts as pressed, percent (10-90)
    bool phone_rumble = false;       // Android: the phone's own motor plays it while no controller does
    bool pause_on_disconnect = false;  // the settings menu opens when a controller that plays is disconnected
    // The Wii Remote the keyboard and mouse play: 1 (with the first controller pressed, merged), or 2
    // (Dual Play with one controller: the controllers then take Wii Remote 1, 3 and 4).
    uint32_t keyboard_remote = 1;
    bool second_keyboard = false;  // the number pad plays the other of Wii Remotes 1 and 2 (seats.hpp)
#if defined(QILIN_IOS)
    bool touch_controls = true;    // the Wii Remote's buttons on the screen while no controller is connected (screen_touch.hpp)
#else
    bool touch_controls = false;
#endif
    Controls controls = default_controls();  // each control's inputs
    // [console]: what the game reads as the Wii's own settings
    // SC's codes: 1 English, 2 German, 3 French, 4 Spanish, 5 Italian, 6 Dutch: a PAL Wii's choices (the
    // game's text is English for Dutch; it and the Home Button Menu read 6). 0, Japanese, isn't one.
    uint8_t language = 1;
    static constexpr uint8_t kLanguageLeast = 1, kLanguageMost = 6;
    bool sixty_hz = true;          // EuRGB60 (60 Hz) rather than PAL 50 Hz
    bool widescreen = true;        // 16:9 rather than 4:3
    bool progressive = true;       // 480p
    uint8_t sound_mode = 1;        // 0 mono, 1 stereo, 2 surround
    bool sensor_bar_above = false; // the Wii Remote's sensor bar above the TV
    uint8_t dpd_sensitivity = 3;   // pointer sensitivity, 1-5
    uint8_t speaker_volume = 0x58; // the Wii Remote speaker's volume, 0-127 (the HOME Menu sets it; the Wii's default)

    // Session state, never written to the INI. A failed recovery must not
    // let a later menu save or autosave discard the original file.
    bool save_allowed = true;
};

// The settings, read once (the first call reads the file, or writes the
// default one; load_settings_file below). The menu changes them (on the
// main thread, while the game is paused) and saves.
Settings& settings();
// What reading the file had to say, for the window (a line each; empty when
// it read cleanly): lines that didn't read, a file that couldn't be read.
const std::vector<std::string>& settings_problems();
// Writes the settings out (the file's comments, the current values); false
// if it can't. The file is replaced whole, through a temporary one flushed
// to the disc first. A file that was there and couldn't be read at start is
// never written over.
bool save_settings();
// The same off the calling thread (F3 and F11 while the game plays: the write's flush stalled the
// main thread's input): a copy of the settings now is written on a thread of its own, the latest
// of several in a row only. save_settings, later, takes precedence over a copy still waiting.
// finish_settings_saves waits (at most timeout_ms) for those to be written, before the program
// ends; settings_save_failed says once that one couldn't be. False when nothing can be saved at all
// (no data folder, or a file there that couldn't be read and is kept).
bool save_settings_later();
bool finish_settings_saves(unsigned timeout_ms);
bool settings_save_failed();
// The two above on a named file (settings() and save_settings() use
// settings_path()). Reading: no file writes the default one; a file that is
// there and can't be read gives the defaults and `unreadable`; lines that
// don't read are left at their defaults, with the file as it was copied to
// <file>.bad and a clean one written. `problems` gets what to tell the player.
Settings load_settings_file(const std::filesystem::path& path, std::vector<std::string>* problems = nullptr, bool* unreadable = nullptr);
bool save_settings_file(const std::filesystem::path& path, const Settings& s);
// The file's text, with its comments, for these values (what save writes).
std::string settings_text(const Settings& s);
// The settings that aren't the defaults, "section.key = value, ..." ("none" if none is), for the log
// and for a report. A display's and a sound device's name are the player's own: "(set)".
std::string changed_settings(const Settings& s);
// Whether this start wrote the settings file for the first time: the player hasn't seen the hint.
bool first_start();
const char* scaling_name(Scaling s);
void set_original_display(Settings& s, bool original);
// Where the file is.
std::filesystem::path settings_path();
// The game's data folder: saves, the settings file, the pipeline cache.
// <per-user data>/qilin/beatthebeat, as the other Qilin recomps keep theirs,
// or BEATTHEBEAT_SAVE_DIR if set, else QILIN_SAVE_DIR (the launcher's name
// for it); made if missing.
std::filesystem::path game_data_dir();
// An environment variable's path (wide on Windows: any folder name); empty if unset or empty.
std::filesystem::path env_path(const char* name);
// One copy of the game to a data folder: two would overwrite each other's
// settings, saves, pipeline cache and log. Takes beatthebeat.lock in
// game_data_dir() for this process (the system drops it with the process,
// however it ends); false if another process holds it after waiting up to
// `wait_ms`. A folder that can't be locked at all (a file system without
// locks) is said on stderr and gives true: the lock never stops the game on
// its own account. Always true on iPadOS/iOS. (Punch-Out's, from Mario Kart.)
bool lock_data_folder(unsigned wait_ms);
void unlock_data_folder();
// Replaces settings or a cache only after its bytes are written and flushed.
bool write_data_file_atomically(const std::filesystem::path& path, std::string_view bytes, std::error_code* error = nullptr);
// `from` renamed to `to` (over it if `replace`), the rename on the disk
// before it returns: write-through on Windows, the folders synced elsewhere.
// A failure's reason goes to `error` if given.
bool move_data_file(const std::filesystem::path& from, const std::filesystem::path& to, bool replace, std::error_code* error = nullptr);
#if !defined(_WIN32)
// fsync, but on macOS and iOS F_FULLFSYNC first: their fsync only hands the
// data to the drive, whose own cache can still lose it at a power cut (Apple's
// fsync(2)); F_FULLFSYNC has the drive write it out. A file system that
// doesn't take it (some network or FAT ones) gets the fsync.
bool sync_descriptor(int fd);
#endif
// The platform's per-user application data (%LOCALAPPDATA%, ~/Library/
// Application Support, $XDG_DATA_HOME or ~/.local/share); empty if none.
std::filesystem::path user_data_base();
// Reads settings from `in` over `s` (a preset first sets the
// enhancements). False with the reason and the line for a malformed one.
bool parse_settings(std::istream& in, Settings& s, std::string& error, unsigned& line);
// The same, going on past a malformed line: each is noted in `problems`
// ("line 4: ...") and leaves its setting as it was.
void parse_settings_keeping_going(std::istream& in, Settings& s, std::vector<std::string>& problems);

}  // namespace qilin::rt
