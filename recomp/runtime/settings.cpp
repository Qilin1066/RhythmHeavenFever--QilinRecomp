// The settings file (settings.hpp). Runtime code: no std::format.
#include "settings.hpp"
#include "settings_storage.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <type_traits>
#include <utility>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <optional>
#include <set>
#include <system_error>
#include <thread>
#include <vector>
#if defined(_WIN32)
#include <io.h>
#include <process.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include "input.hpp"
#include "path.hpp"
#include "staged_file.hpp"

namespace qilin::rt {

std::filesystem::path user_data_base() {
#if defined(_WIN32)
    // The wide variable: the narrow one is in the ANSI code page, which may
    // not hold the user's folder name.
    if (const wchar_t* p = _wgetenv(L"LOCALAPPDATA"); p && *p) return p;
#elif defined(QILIN_IOS)
    // The app's Documents (its HOME is its own container): with
    // UIFileSharingEnabled the Files app shows it, so saves and the log can
    // be seen and copied, and backups include it.
    if (const char* p = std::getenv("HOME"); p && *p) return std::filesystem::path(p) / "Documents";
#elif defined(__APPLE__)
    if (const char* p = std::getenv("HOME"); p && *p) return std::filesystem::path(p) / "Library" / "Application Support";
#else
    // (Android: the app sets BEATTHEBEAT_SAVE_DIR to a folder in its own
    // private files before the game starts, GameActivity.java: game_data_dir.)
    // A relative XDG_DATA_HOME is invalid and ignored, as the XDG Base
    // Directory specification says: taken as it was, the saves and settings
    // went into a folder under wherever the game was started from, a
    // different one from each place.
    if (const char* p = std::getenv("XDG_DATA_HOME"); p && *p == '/') return p;
    if (const char* p = std::getenv("HOME"); p && *p) return std::filesystem::path(p) / ".local" / "share";
#endif
    return {};
}

// ---- controls ----
namespace {

constexpr const char* kControlNames[kControlCount] = {"a", "b", "one", "two", "plus", "minus", "home", "up", "down", "left", "right", "mute", "louder", "quieter", "screenshot", "menu", "frame_times"};
constexpr const char* kControlLabels[kControlCount] = {"A", "B (the trigger)", "1", "2", "+", "-", "Home",
                                                       "D-pad up", "D-pad down", "D-pad left", "D-pad right", "Sound off and on", "Louder", "Quieter", "Screenshot", "The settings menu", "Frame times"};
struct PadName {
    const char* name;   // in the file
    const char* label;  // in the menu
    uint32_t bit;
};
constexpr PadName kPadNames[] = {
    {"Up", "Pad Up", kPadUp},       {"Down", "Pad Down", kPadDown},   {"Left", "Pad Left", kPadLeft},
    {"Right", "Pad Right", kPadRight}, {"A", "Pad A", kPadA},         {"B", "Pad B", kPadB},
    {"X", "Pad X", kPadX},          {"Y", "Pad Y", kPadY},            {"Start", "Pad Start", kPadStart},
    {"Back", "Pad Back", kPadBack}, {"Guide", "Pad Guide", kPadGuide}, {"LB", "Pad LB", kPadLB},
    {"RB", "Pad RB", kPadRB},       {"LT", "Pad LT", kPadLT},         {"RT", "Pad RT", kPadRT},
    {"L3", "Pad L3", kPadL3},       {"R3", "Pad R3", kPadR3},
    {"Misc", "Pad Share", kPadMisc}, {"P1", "Pad paddle P1", kPadP1}, {"P2", "Pad paddle P2", kPadP2},
    {"P3", "Pad paddle P3", kPadP3}, {"P4", "Pad paddle P4", kPadP4}, {"Touchpad", "Pad touchpad", kPadTouchpad},
};

std::string lower(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}
struct MouseName {
    const char* name;   // in the file, after "mouse:"
    const char* label;  // in the menu
    uint32_t bit;
};
constexpr MouseName kMouseNames[] = {{"right", "Mouse, right button", kMouseRight}, {"middle", "Mouse, middle button", kMouseMiddle},
                                     {"4", "Mouse, button 4", kMouseFour}, {"5", "Mouse, button 5", kMouseFive}};
Binding pad(uint32_t bit) { return {Binding::kPad, bit, {}}; }
Binding key(const char* name) { return {Binding::kKey, 0, name}; }

}  // namespace

const char* control_name(Control c) { return kControlNames[c]; }
const char* control_label(Control c) { return kControlLabels[c]; }
uint16_t control_button(Control c) {
    static constexpr uint16_t kButtons[kControlCount] = {kButtonA,    kButtonB,     kButton1,  kButton2,
                                                         kButtonPlus, kButtonMinus, kButtonHome, kButtonUp,
                                                         kButtonDown, kButtonLeft,  kButtonRight};  // (the rest: 0)
    return kButtons[c];
}

const char* pad_button_name(uint32_t bit) {
    for (const PadName& p : kPadNames)
        if (p.bit == bit) return p.name;
    return nullptr;
}

bool confirm_on_east(const std::array<FaceLabel, 4>& labels) {
    const std::array<uint32_t, 4> by = face_buttons(labels);
    return by[0] == kPadB && by[1] == kPadA;
}

std::array<uint32_t, 4> face_buttons(const std::array<FaceLabel, 4>& labels) {
    constexpr std::array<uint32_t, 4> by_position = {kPadA, kPadB, kPadX, kPadY};
    std::array<uint32_t, 4> by_label{};
    uint32_t seen = 0;
    for (size_t i = 0; i < labels.size(); ++i) {
        switch (labels[i]) {
        case FaceLabel::a: by_label[i] = kPadA; break;
        case FaceLabel::b: by_label[i] = kPadB; break;
        case FaceLabel::x: by_label[i] = kPadX; break;
        case FaceLabel::y: by_label[i] = kPadY; break;
        default: return by_position;  // shapes, or not known
        }
        seen |= by_label[i];
    }
    // each letter once (a mapping that names one twice is by position)
    return seen == (kPadA | kPadB | kPadX | kPadY) ? by_label : by_position;
}

bool key_reserved(const std::string& name) {
    const std::string l = lower(name);
    return l == "escape" || l == "f1" || l == "f3" || l == "f9" || l == "f11";
}

std::string binding_text(const Binding& b) {
    switch (b.kind) {
    case Binding::kMouse:
        for (const MouseName& m : kMouseNames)
            if (m.bit == b.pad) return std::string("mouse:") + m.name;
        return "mouse";
    case Binding::kKey: return "key:" + b.key;
    case Binding::kPad:
        if (const char* n = pad_button_name(b.pad)) return std::string("pad:") + n;
        break;
    }
    return "?";
}

std::string binding_label(const Binding& b) {
    if (b.kind == Binding::kMouse)
        for (const MouseName& m : kMouseNames)
            if (m.bit == b.pad) return m.label;
    switch (b.kind) {
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
    case Binding::kMouse: return "Tap";  // a touch is SDL's mouse there
#else
    case Binding::kMouse: return "Mouse";
#endif
    case Binding::kKey: return b.key;
    case Binding::kPad:
        for (const PadName& p : kPadNames)
            if (p.bit == b.pad) return p.label;
        break;
    }
    return "?";
}

// The owner's layout (2026-11-20): A and B on their letters and in pairs for
// two hands, right A and left B as on the controller's shoulders.
Controls default_controls() {
    Controls c;
    c[kCtlA] = {pad(kPadA), pad(kPadRB), key("A"), key("Right Shift"), key("Right"), key("Space")};
    c[kCtlB] = {pad(kPadB), pad(kPadLB), pad(kPadRT), key("B"), key("Left Shift"), key("Left")};
    c[kCtlOne] = {pad(kPadX), key("1")};
    c[kCtlTwo] = {pad(kPadY), key("2")};
    c[kCtlPlus] = {pad(kPadStart), key("Return")};
    c[kCtlMinus] = {pad(kPadBack), key("Backspace"), key("Tab")};
    c[kCtlHome] = {pad(kPadGuide), key("H")};
    c[kCtlUp] = {pad(kPadUp), key("Up"), key("I")};
    c[kCtlDown] = {pad(kPadDown), key("Down"), key("K")};
    c[kCtlLeft] = {pad(kPadLeft), key("J")};
    c[kCtlRight] = {pad(kPadRight), key("L")};
#if defined(QILIN_IOS)
    // A tap on the screen (SDL's mouse) presses A too. A controller (or a
    // keyboard) plays the game: there is no B and no d-pad on the screen.
    // The Controls page takes the tap off A like any other input.
    c[kCtlA].push_back({Binding::kMouse, 0, {}});
#endif
    return c;
}

namespace {
// "pad:RB", "key:Space" or "mouse"; false with the reason.
bool parse_binding(const std::string& text, Binding& b, std::string& why) {
    const std::string l = lower(text);
    if (l == "mouse") {
        b = {Binding::kMouse, 0, {}};
        return true;
    }
    const size_t colon = text.find(':');
    if (colon == std::string::npos) {
        why = "'" + text + "' isn't an input: write pad:<button>, key:<key> or mouse";
        return false;
    }
    // "key: Space" as "key:Space": SDL knows no key called " Space", so a space after the colon
    // made an input that pressed nothing.
    const auto strip = [](const std::string& t) {
        const size_t first = t.find_first_not_of(" \t"), last = t.find_last_not_of(" \t");
        return first == std::string::npos ? std::string() : t.substr(first, last - first + 1);
    };
    const std::string kind = lower(strip(text.substr(0, colon))), name = strip(text.substr(colon + 1));
    if (kind == "mouse") {
        if (lower(name) == "left") {
            b = {Binding::kMouse, 0, {}};
            return true;
        }
        for (const MouseName& m : kMouseNames)
            if (lower(name) == m.name) {
                b = {Binding::kMouse, m.bit, {}};
                return true;
            }
        why = "'" + name + "' isn't a button of the mouse (left right middle 4 5)";
        return false;
    }
    if (kind == "pad") {
        for (const PadName& p : kPadNames)
            if (lower(name) == lower(p.name)) {
                b = pad(p.bit);
                return true;
            }
        why = "'" + name + "' isn't a pad button (Up Down Left Right A B X Y Start Back Guide LB RB LT RT L3 R3)";
        return false;
    }
    if (kind == "key") {
        if (name.empty()) {
            why = "key: needs a key's name";
            return false;
        }
        if (key_reserved(name)) {
            why = "key:" + name + " is kept for the program (Escape and F1: the menu, F3: frame times, F9: a capture for a report, F11: full screen)";
            return false;
        }
        b = {Binding::kKey, 0, name};
        return true;
    }
    why = "'" + kind + "' isn't a kind of input (pad, key, mouse)";
    return false;
}
}  // namespace

static void set_own_colours(Settings& s, const Settings& from) {
    s.brightness = from.brightness, s.contrast = from.contrast, s.gamma = from.gamma, s.saturation = from.saturation;
    s.colour_aid = from.colour_aid, s.colour_aid_strength = from.colour_aid_strength;
}

void set_original_display(Settings& s, bool original) {
    if (original == bool(s.enhanced_display)) return;
    if (original) {
        s.enhanced_display = std::make_shared<Settings>(s);
        if (s.scaling == Scaling::stretch) s.scaling = Scaling::fit;
        s.anisotropy = 1;
        s.smaa = false;
        s.fsr = false;
        s.smooth = false;
        s.internal_scale = 1;
        s.texture_packs = false;
        s.copy_filter = true;  // (the console's picture has it)
        // (Not the aid for colour-blind eyes: who needs it can't compare the pictures without.)
        const auto aid = s.colour_aid;
        const auto strength = s.colour_aid_strength;
        set_own_colours(s, Settings{});
        s.colour_aid = aid, s.colour_aid_strength = strength;
        s.look = Settings{}.look;
        return;
    }
    const auto enhanced = std::move(s.enhanced_display);
    s.scaling = enhanced->scaling;
    s.anisotropy = enhanced->anisotropy;
    s.smaa = enhanced->smaa;
    s.fsr = enhanced->fsr;
    s.smooth = enhanced->smooth;
    s.internal_scale = enhanced->internal_scale;
    s.texture_packs = enhanced->texture_packs;
    s.copy_filter = enhanced->copy_filter;
    s.look = enhanced->look;
    const auto aid = s.colour_aid;  // (it stayed on, and may have been changed)
    const auto strength = s.colour_aid_strength;
    set_own_colours(s, *enhanced);
    s.colour_aid = aid, s.colour_aid_strength = strength;
}

// Expand preset keys from older settings files.
static bool read_legacy_preset(Settings& s, const std::string& name) {
    if (name == "original") {  // the console's picture: 1x, its filtering, vsync
        s.internal_scale = 1, s.anisotropy = 1, s.vsync = true, s.smaa = false, s.fsr = false;
    } else if (name == "low-end") {  // a Raspberry Pi 4-class board: the console's work, nothing more
        // (no SMAA: three full-screen passes; no FSR: two more, compute)
        s.internal_scale = 1, s.anisotropy = 1, s.vsync = true, s.smaa = false, s.fsr = false;
    } else if (name == "desktop") {  // a desktop GPU: 3x (1920x1584 frame buffer), 16x anisotropic
        s.internal_scale = 3, s.anisotropy = 16, s.vsync = true;
    } else {
        return false;
    }
    return true;
}

// The file, with its comments, for the values in `s` (the first run's
// default file, and what the menu saves).
std::string settings_text(const Settings& s) {
    if (s.enhanced_display) {
        Settings saved = s;
        set_original_display(saved, false);
        return settings_text(saved);
    }
    auto b = [](bool v) { return v ? "true" : "false"; };
    // A name as the file holds it (Mario Kart's): in quotes where it has a #
    // (else a comment), opens with a quote, or begins or ends with white
    // space, which reading would trim. A line break can't be kept in a line:
    // a name with one (from a driver) is written with spaces.
    auto q = [](std::string v) {
        std::replace_if(v.begin(), v.end(), [](char ch) { return ch == '\n' || ch == '\r'; }, ' ');
        const auto space = [](char ch) { return std::isspace(static_cast<unsigned char>(ch)) != 0; };
        if (v.find('#') == std::string::npos && (v.empty() || (v.front() != '"' && !space(v.front()) && !space(v.back())))) return v;
        std::string out = "\"";
        for (char ch : v) out += ch == '"' ? std::string("\"\"") : std::string(1, ch);
        return out + "\"";
    };
    std::string t;
    auto line = [&](const std::string& l) { t += l + "\n"; };
    line("# Beat the Beat: Rhythm Paradise - settings");
    line("#");
    line("# The settings menu (F1 or Esc in the game) changes these and saves them here.");
    line("# A preset sets the enhancements; any key below it overrides one.");
    line("# Delete this file to get the defaults back.");
    line("");
    line("[display]");
    line("# Borderless fullscreen at the desktop's resolution (F11 or Alt+Enter switch it).");
    line(std::string("fullscreen = ") + b(s.fullscreen));
    line("# The display, by name (empty: the main one).");
    line("monitor = " + q(s.monitor));
    line("# The picture's size: integer (whole multiples, the sharpest), fit (keeping its shape), stretch (the whole window).");
    line(std::string("scaling = ") + scaling_name(s.scaling));
    line("# Smooth (filtered) at sizes that aren't whole multiples; false: sharp.");
    line(std::string("smooth = ") + b(s.smooth));
    line("# smaa: SMAA anti-aliasing (smooths jagged edges). fsr: AMD FSR 1 upscaling where the picture is shown");
    line("# larger than it's drawn (not at whole multiples), with its sharpening, 0 to 100.");
    line(std::string("smaa = ") + b(s.smaa));
    line("# ease_off: on a phone or tablet, SMAA and FSR rest while it is hot or saves its battery");
    line(std::string("ease_off = ") + b(s.ease_off));
    line(std::string("fsr = ") + b(s.fsr));
    line("sharpness = " + std::to_string(s.sharpness));
    line("# plain, or crt: a CRT television's raster lines and phosphor stripes (best at whole multiples or a large window).");
    line(std::string("look = ") + (s.look == Look::crt ? "crt" : "plain"));
    line("# CRT: how dark the gaps between the raster lines are, and the phosphor stripes' strength (0-100).");
    line("scanlines = " + std::to_string(s.scanlines));
    line("mask = " + std::to_string(s.mask));
    line("# The picture's colours, in percent (100: the game's own): brightness and contrast 50-150, gamma 50-200 (higher:");
    line("# lighter shadows), saturation 0-200. colour_aid: none, protan (weak red), deutan (weak green) or tritan (weak");
    line("# blue): what such eyes don't tell apart is moved into colours they do, as strongly as said (0-100).");
    line("brightness = " + std::to_string(s.brightness));
    line("contrast = " + std::to_string(s.contrast));
    line("gamma = " + std::to_string(s.gamma));
    line("saturation = " + std::to_string(s.saturation));
    line(std::string("colour_aid = ") + kColourAids[size_t(s.colour_aid)]);
    line("colour_aid_strength = " + std::to_string(s.colour_aid_strength));
    line("# The frame rate, its 1% and 0.1% lows and the frame times in a corner (F3 switches it).");
    line(std::string("performance_overlay = ") + b(s.performance_overlay));
    line("# Only the frame rate of them, and the corner: top_left, top_right, bottom_left or bottom_right.");
    line(std::string("overlay_rate_only = ") + b(s.overlay_rate_only));
    line(std::string("overlay_corner = ") + kOverlayCorners[std::min<size_t>(s.overlay_corner, std::size(kOverlayCorners) - 1)]);
    line("# The size of the settings menu and the frame times, percent of the usual (75-200).");
    line("menu_scale = " + std::to_string(s.menu_scale));
    line("# The menu's own language: system, english, german, french, spanish or italian.");
    line(std::string("menu_language = ") + (s.menu_language >= 1 && s.menu_language <= std::size(kMenuLanguages) ? kMenuLanguages[s.menu_language - 1] : "system"));
    line("# The frame buffer at 1-8x the console's 640x528 (more is sharper, and more work for the GPU);");
    line("# 0: from the screen's height (3x on a 1440-line screen).");
    line("internal_scale = " + std::to_string(s.internal_scale));
    line("# Texture filtering: 1 (the console's), 2, 4, 8 or 16.");
    line("anisotropy = " + std::to_string(s.anisotropy));
    line("# Texture packs: PNG files named <hash>_<format>_<width>x<height>.png (indexed formats: _<TLUT hash> before");
    line("# .png) in textures/load in the data folder, or in folders in it, are drawn in their textures' place, at any");
    line("# size. dump_textures: every texture drawn is saved there, so named, to textures/dump, once.");
    line(std::string("texture_packs = ") + b(s.texture_packs));
    line(std::string("dump_textures = ") + b(s.dump_textures));
    line("# EFB copies through the game's copy filter, as the console's (its deflicker: a little softer, one");
    line("# line up and down). false: sharper.");
    line(std::string("copy_filter = ") + b(s.copy_filter));
    line("# Present at the display's refresh (no tearing). false: the lowest latency.");
    line(std::string("vsync = ") + b(s.vsync));
    line("# With vsync: when the display's refresh is within 0.5% of the game's 59.94 Hz (or 50 Hz),");
    line("# or a whole multiple of it, run the game at the display's rate, so no frame is shown twice");
    line("# (a hitch every 17 s at 60 Hz otherwise). The game and its sound run up to 0.5% faster.");
    line(std::string("lock_to_display = ") + b(s.lock_to_display));
    line("# With vsync: if the desktop's refresh can't show the game's frames evenly (75 Hz, 144 Hz),");
    line("# fullscreen switches the display to the same resolution at 60 or 120 Hz. false: the desktop's mode.");
    line(std::string("match_refresh = ") + b(s.match_refresh));
    line("# A variable-refresh display (G-Sync, FreeSync, VRR) with it turned on in the graphics driver:");
    line("# the display refreshes when each frame arrives, so any refresh rate shows the game evenly");
    line("# (a 144 Hz desktop as it is, with no mode switch). Overrides the two above. Only turn it on");
    line("# if the display and driver have it on: on a fixed-refresh display it shows frames unevenly.");
    line(std::string("variable_refresh = ") + b(s.variable_refresh));
    line("# The graphics device, by name (empty: the best one).");
    line("gpu = " + q(s.gpu));
    const auto place = [](int v) { return v == Settings::kCentred ? std::string("center") : std::to_string(v); };
    line("# The window as it was last left (not in full screen): its size (0: the largest whole multiple of the");
    line("# picture that fits), its place (center, or its top left corner on the desktop) and whether it's maximized.");
    line("window_width = " + std::to_string(s.window_width));
    line("window_height = " + std::to_string(s.window_height));
    line("window_x = " + place(s.window_x));
    line("window_y = " + place(s.window_y));
    line(std::string("window_maximized = ") + b(s.window_maximized));
    line("# Pause the game while another window has the focus (it goes on when this one has it again).");
    line(std::string("pause_unfocused = ") + b(s.pause_unfocused));
    line("# Open the settings menu, the game paused, when the computer has slept.");
    line(std::string("pause_asleep = ") + b(s.pause_asleep));
    line("# Seconds counted down before the game goes on as the settings menu closes (0-5; 0: at once).");
    line("count_down = " + std::to_string(s.count_down));
    line("");
    line("[audio]");
    line("# The game's volume, 0 to 100.");
    line("volume = " + std::to_string(s.audio_volume));
    line("# The sound off, with the volume kept (a key or button of your choice switches it: mute, below).");
    line(std::string("muted = ") + b(s.muted));
    line("# One channel for both ears; the sides' balance, -100 (left only) to 100 (right only); and a night mode:");
    line("# loud moments quieter, quiet ones louder, to play at a low volume.");
    line(std::string("mono_output = ") + b(s.audio_shape.mono));
    line("balance = " + std::to_string(s.audio_shape.balance));
    line(std::string("night_mode = ") + b(s.audio_shape.night));
    line("# Milliseconds of sound queued ahead of the speakers, held there by resampling a little.");
    line("# Lower is less lag between a press and its sound (5-200); a value below what the sound device can keep up is raised to it (said at start). Raise it if the sound crackles.");
    line("latency_ms = " + std::to_string(s.audio_latency_ms));
    line("# Windows: take the sound device for the game alone (exclusive mode), for its shortest periods");
    line("# (3 ms on a USB interface, where sharing gives 10): about 10 ms less lag. Other programs' sound");
    line("# waits while the game runs. Windows' volume and mute still apply. false: share the device.");
    line(std::string("exclusive = ") + b(s.exclusive_audio));
    line("# Windows: true leaves out the sound driver's own effects (a laptop's \"enhancements\"), which can crackle and add delay.");
    line(std::string("raw = ") + b(s.raw_sound));
    line("# Silent while another window has the focus.");
    line(std::string("mute_unfocused = ") + b(s.mute_unfocused));
    line("# The playback device, by name (empty: the system's default, followed when it changes). Read at start;");
    line("# a device that isn't there or won't open gives the default. Exclusive mode is the default device's.");
    line("device = " + q(s.sound_device));
    line("# (Kept by the game: which version's defaults the sound settings began from.)");
    line("sound_defaults = " + std::to_string(s.sound_defaults));
    line("");
    line("[controls]");
    line("# The Wii Remote's rumble on the controller.");
    line(std::string("rumble = ") + b(s.rumble));
    line("# How strongly, 0 to 100.");
    line("rumble_strength = " + std::to_string(s.rumble_strength));
    line("# How far a controller's trigger is pulled before it counts as pressed, percent (10-90).");
    line("trigger_point = " + std::to_string(s.trigger_point));
    line("# Android: the phone's own motor plays the rumble while no controller does.");
    line(std::string("phone_rumble = ") + b(s.phone_rumble));
    line("# Open the settings menu, the game paused, when a controller that plays is disconnected.");
    line(std::string("pause_on_disconnect = ") + b(s.pause_on_disconnect));
    line("# The Wii Remote the keyboard and mouse play: 1 (shared with the first controller pressed), or 2");
    line("# (Dual Play with one controller: the controllers take Wii Remote 1, then 3 and 4).");
    line("keyboard_remote = " + std::to_string(s.keyboard_remote));
    line("# The number pad plays the other Wii Remote (1 or 2): two players on one keyboard.");
    line(std::string("second_keyboard = ") + b(s.second_keyboard));
    line("# The Wii Remote's buttons on a touch screen, while no controller is connected (the Android app has its own).");
    line(std::string("touch_controls = ") + b(s.touch_controls));
    line("# What presses each of the Wii Remote's buttons, held upright: any of the inputs listed.");
    line("# pad:<button> (Up Down Left Right A B X Y Start Back Guide LB RB LT RT L3 R3, by an Xbox pad's");
    line("# names; A B X Y are the buttons so labelled on a Nintendo pad, a PlayStation pad's by position,");
    line("# and, where the controller has them, Misc (Share, Capture), the paddles P1 P2 P3 P4 and Touchpad),");
    line("# key:<key> (as SDL names keys: Space, Right Shift, Return, A) or mouse (its left button; mouse:right, mouse:middle,");
    line("# mouse:4 and mouse:5 are its others).");
    line("# Escape, F1, F3, F9 and F11 are kept for the program (F12 is a screenshot unless it's bound here).");
    line("# The settings menu sets these by pressing them.");
    line("# mute is no button of the remote's: it turns the sound off and on; louder and quieter change the volume, screenshot takes one,");
    line("# menu opens the settings menu and frame_times shows or hides them (nothing presses these at first).");
    for (unsigned c = 0; c < kControlCount; ++c) {
        std::string list;
        for (size_t i = 0; i < s.controls[c].size(); ++i) list += (i ? ", " : "") + binding_text(s.controls[c][i]);
        // In quotes where a key's name has a # (SDL's "Keypad #"): else
        // the rest of the line is a comment, and reads back as "Keypad".
        line(std::string(control_name(Control(c))) + " =" + (list.empty() ? "" : " " + q(list)));
    }
    line("");
    line("[console]");
    line("# What the game reads as the Wii's own settings (read when the game starts).");
    line("# 1 English, 2 German, 3 French, 4 Spanish, 5 Italian, 6 Dutch (the game's text in English).");
    line("language = " + std::to_string(s.language));
    line("# 60 Hz (EuRGB60); false: PAL 50 Hz.");
    line(std::string("sixty_hz = ") + b(s.sixty_hz));
    line("# 16:9; false: 4:3.");
    line(std::string("widescreen = ") + b(s.widescreen));
    line(std::string("progressive = ") + b(s.progressive));
    line("# 0 mono, 1 stereo, 2 surround (the game encodes Dolby Pro Logic II, for a receiver that decodes it).");
    line("sound_mode = " + std::to_string(s.sound_mode));
    line(std::string("sensor_bar_above = ") + b(s.sensor_bar_above));
    line("# Pointer sensitivity, 1-5.");
    line("dpd_sensitivity = " + std::to_string(s.dpd_sensitivity));
    line("# The Wii Remote speaker's volume, 0-127 (the HOME Menu's Wii Remote settings change it).");
    line("speaker_volume = " + std::to_string(s.speaker_volume));
    return t;
}

namespace {

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// The section a key is written under (empty if no section has it), from the file's own text: a
// line pasted under another section ("volume" under [display]) was said to be no setting at all,
// though it is one, so the player looked for a mistake in its name.
std::string section_of(const std::string& key) {
    static const std::vector<std::pair<std::string, std::string>> keys = [] {
        std::vector<std::pair<std::string, std::string>> out{{"preset", "display"}};
        std::istringstream in(settings_text(Settings{}));
        std::string section;
        for (std::string l; std::getline(in, l);) {
            if (l.empty() || l.front() == '#') continue;
            if (l.front() == '[') {
                section = l.substr(1, l.size() - 2);
                continue;
            }
            if (const size_t eq = l.find('='); eq != std::string::npos) out.emplace_back(trim(l.substr(0, eq)), section);
        }
        return out;
    }();
    for (const auto& [name, section] : keys)
        if (name == key) return section;
    return {};
}

// A control by the file's name; kControlCount if it isn't one.
unsigned control_of(const std::string& name) {
    for (unsigned c = 0; c < kControlCount; ++c)
        if (name == kControlNames[c]) return c;
    return kControlCount;
}

// Every line of `in` over `s`. A bad line ends it (false, with the reason and
// its line); or, with `problems`, is noted there and left out, and the rest
// still reads (Mario Kart's keep_going).
bool parse_lines(std::istream& in, Settings& s, std::string& error, unsigned& line_number, std::vector<std::string>* problems) {
    // Each key once a section: a second (a block pasted in, an old line left) silently won before.
    std::set<std::string> seen;
    std::string line, section;
    // The settings under a section that doesn't read ([dispaly]): skipped, and counted, so its
    // problem says how many went back to their defaults, not only that the name is wrong.
    size_t section_problem = static_cast<size_t>(-1), skipped = 0;
    const auto count_skipped = [&] {
        if (problems && section_problem < problems->size() && skipped)
            (*problems)[section_problem] += " (" + std::to_string(skipped) + (skipped == 1 ? " setting" : " settings") +
                                            " under it went back to the default)";
        section_problem = static_cast<size_t>(-1), skipped = 0;
    };
    for (unsigned n = 1; std::getline(in, line); ++n) {
        line_number = n;
        if (section == "?" && !trim(line).starts_with('[')) {
            if (const std::string t = trim(line); !t.empty() && t.front() != '#' && t.find('=') != std::string::npos) ++skipped;
            continue;
        }
        if (section == "?") count_skipped();
        const auto one = [&]() -> bool {
        auto bad = [&](const std::string& what) {
            error = what;
            return false;
        };
        if (line.find('\0') != std::string::npos) return bad("a setting contains a NUL character");
        // A file saved by an editor that begins it with a byte-order mark.
        if (n == 1 && line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
        // A # starts a comment, except inside a value written in double
        // quotes (a display or a graphics device can be called "Screen #2");
        // there, "" is a quote.
        std::string value;
        if (const size_t hash = line.find('#'), eq = line.find('='); eq != std::string::npos && (hash == std::string::npos || eq < hash)) {
            const std::string rest = trim(line.substr(eq + 1));
            if (!rest.empty() && rest.front() == '"') {
                size_t at = 1;
                for (;; ++at) {
                    if (at >= rest.size()) return bad("a value that opens with a quote needs its closing quote");
                    if (rest[at] != '"') value += rest[at];
                    else if (at + 1 < rest.size() && rest[at + 1] == '"') value += '"', ++at;
                    else break;
                }
                const std::string after = trim(rest.substr(at + 1));
                if (!after.empty() && after.front() != '#') return bad("unexpected text after the closing quote");
            } else {
                value = trim(rest.substr(0, rest.find('#')));
            }
            line.erase(eq + 1);
        } else if (hash != std::string::npos) {
            line.erase(hash);
        }
        line = trim(line);
        if (line.empty()) return true;
        if (line.front() == '[') {
            if (line.back() != ']') return bad("a section is written [name]");
            section = lower(trim(line.substr(1, line.size() - 2)));  // [Display] as [display]
            if (section != "display" && section != "audio" && section != "controls" && section != "console") {
                const std::string name = std::exchange(section, "?");  // its keys are nobody's: said once, here
                return bad("no section [" + name + "]");
            }
            return true;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) return bad("a setting is written key = value");
        // Names and the words a setting takes in any case (VSync = True, as editors and people
        // write them); free text (a display's, a device's name) and key names stay as written.
        const std::string key = lower(trim(line.substr(0, eq)));
        // Counted once it has read: a first line refused (left at the default) let no later
        // line of the same key set it, and the message said "the first is kept" of a value
        // that never was.
        const std::string id = section + "\n" + key;
        if (section != "?" && seen.contains(id)) return bad(key + " is set again: the first is kept");
        const auto read = [&]() -> bool {
        const std::string word = lower(value);
        bool ok = true;
        auto boolean = [&](bool& out) {
            if (word == "true") out = true;
            else if (word == "false") out = false;
            else ok = bad(key + " is true or false");
        };
        // Stored only when it reads: a refused value leaves the setting as it was.
        auto number = [&](auto& out, uint32_t lo, uint32_t hi) {
            char* end = nullptr;
            const unsigned long v = std::strtoul(value.c_str(), &end, 10);
            if (value.empty() || *end || value.front() == '-' || v < lo || v > hi) {
                ok = bad(key + " is a whole number from " + std::to_string(lo) + " to " + std::to_string(hi));
                return;
            }
            out = static_cast<std::remove_reference_t<decltype(out)>>(v);
        };
        if (section == "display" && key == "preset") {
            if (!read_legacy_preset(s, word)) return bad("the presets are original, low-end and desktop");
        } else if (section == "display" && key == "fullscreen") {
            boolean(s.fullscreen);
        } else if (section == "display" && (key == "window_width" || key == "window_height")) {
            uint32_t size = 0;
            if (value != "0") number(size, 160, 32767);
            if (ok) (key == "window_width" ? s.window_width : s.window_height) = size;
        } else if (section == "display" && (key == "window_x" || key == "window_y")) {
            int& to = key == "window_x" ? s.window_x : s.window_y;
            // A whole number, negative on a display left of or above the main one.
            char* end = nullptr;
            const long v = std::strtol(value.c_str(), &end, 10);
            if (word == "center") to = Settings::kCentred;
            else if (value.empty() || *end || v < -32767 || v > 32767) return bad(key + " is center or a whole number from -32767 to 32767");
            else to = int(v);
        } else if (section == "display" && key == "window_maximized") {
            boolean(s.window_maximized);
        } else if (section == "display" && key == "pause_unfocused") {
            boolean(s.pause_unfocused);
        } else if (section == "display" && key == "pause_asleep") {
            boolean(s.pause_asleep);
        } else if (section == "display" && key == "count_down") {
            number(s.count_down, 0, 5);
        } else if (section == "controls" && key == "pause_on_disconnect") {
            boolean(s.pause_on_disconnect);
        } else if (section == "display" && key == "internal_scale") {
            number(s.internal_scale, 0, 8);
        } else if (section == "display" && key == "look") {
            if (word == "plain") s.look = Look::plain;
            else if (word == "crt") s.look = Look::crt;
            else return bad("look is plain or crt");
        } else if (section == "display" && key == "scanlines") {
            number(s.scanlines, 0, 100);
        } else if (section == "display" && key == "mask") {
            number(s.mask, 0, 100);
        } else if (section == "display" && key == "brightness") {
            number(s.brightness, 50, 150);
        } else if (section == "display" && key == "contrast") {
            number(s.contrast, 50, 150);
        } else if (section == "display" && key == "gamma") {
            number(s.gamma, 50, 200);
        } else if (section == "display" && key == "saturation") {
            number(s.saturation, 0, 200);
        } else if (section == "display" && key == "colour_aid_strength") {
            number(s.colour_aid_strength, 0, 100);
        } else if (section == "display" && key == "colour_aid") {
            size_t aid = 0;
            while (aid < std::size(kColourAids) && word != kColourAids[aid]) ++aid;
            if (aid == std::size(kColourAids)) return bad("colour_aid is none, protan, deutan or tritan");
            s.colour_aid = ColourAid(aid);
        } else if (section == "display" && key == "performance_overlay") {
            boolean(s.performance_overlay);
        } else if (section == "display" && key == "overlay_rate_only") {
            boolean(s.overlay_rate_only);
        } else if (section == "display" && key == "overlay_corner") {
            const auto at = std::find(std::begin(kOverlayCorners), std::end(kOverlayCorners), word);
            if (at == std::end(kOverlayCorners)) return bad("overlay_corner is top_left, top_right, bottom_left or bottom_right");
            s.overlay_corner = unsigned(at - std::begin(kOverlayCorners));
        } else if (section == "display" && key == "menu_scale") {
            number(s.menu_scale, Settings::kMenuScaleLeast, Settings::kMenuScaleMost);
        } else if (section == "display" && key == "menu_language") {
            bool known = word == "system";
            if (known) s.menu_language = 0;
            for (unsigned i = 0; i < std::size(kMenuLanguages); ++i)
                if (word == kMenuLanguages[i]) s.menu_language = i + 1, known = true;
            if (!known) return bad("menu_language is system, english, german, french, spanish or italian");
        } else if (section == "display" && key == "texture_packs") {
            boolean(s.texture_packs);
        } else if (section == "display" && key == "dump_textures") {
            boolean(s.dump_textures);
        } else if (section == "display" && key == "copy_filter") {
            boolean(s.copy_filter);
        } else if (section == "display" && key == "anisotropy") {
            uint32_t a = 0;
            number(a, 1, 16);
            if (ok && (a & (a - 1))) return bad("anisotropy is 1, 2, 4, 8 or 16");
            if (ok) s.anisotropy = a;
        } else if (section == "display" && key == "monitor") {
            s.monitor = value;
        } else if (section == "display" && key == "gpu") {
            s.gpu = value;
        } else if (section == "display" && key == "scaling") {
            if (word == "integer") s.scaling = Scaling::integer;
            else if (word == "fit") s.scaling = Scaling::fit;
            else if (word == "stretch") s.scaling = Scaling::stretch;
            else return bad("scaling is integer, fit or stretch");
        } else if (section == "display" && key == "smooth") {
            boolean(s.smooth);
        } else if (section == "display" && key == "smaa") {
            boolean(s.smaa);
        } else if (section == "display" && key == "ease_off") {
            boolean(s.ease_off);
        } else if (section == "display" && key == "fsr") {
            boolean(s.fsr);
        } else if (section == "display" && key == "sharpness") {
            number(s.sharpness, 0, 100);
        } else if (section == "controls" && key == "rumble") {
            boolean(s.rumble);
        } else if (section == "controls" && key == "rumble_strength") {
            number(s.rumble_strength, 0, 100);
        } else if (section == "controls" && key == "trigger_point") {
            number(s.trigger_point, 10, 90);
        } else if (section == "controls" && key == "phone_rumble") {
            boolean(s.phone_rumble);
        } else if (section == "controls" && key == "keyboard_remote") {
            number(s.keyboard_remote, 1, 2);
        } else if (section == "controls" && key == "touch_controls") {
            boolean(s.touch_controls);
        } else if (section == "controls" && key == "second_keyboard") {
            boolean(s.second_keyboard);
        } else if (section == "controls" && control_of(key) < kControlCount) {
            // A comma-separated list; empty: nothing presses it. Built
            // aside: a list with a mistake in it leaves the control as it was.
            std::vector<Binding> list;
            for (size_t at = 0; at <= value.size();) {
                size_t comma = std::min(value.find(',', at), value.size());
                std::string item = trim(value.substr(at, comma - at));
                // The comma key is written key:, (the menu binds a key by
                // SDL's name, ","): a "key:" that a comma ends, with only
                // spaces before the next comma or the end, takes that comma.
                // So does "key:Keypad" (the keypad's comma is "Keypad ,").
                if (comma < value.size() && (lower(item) == "key:" || lower(item) == "key:keypad")) {
                    const size_t next = std::min(value.find(',', comma + 1), value.size());
                    if (trim(value.substr(comma + 1, next - comma - 1)).empty()) item = trim(value.substr(at, comma + 1 - at)), comma = next;
                }
                at = comma + 1;
                if (item.empty()) {
                    if (comma == value.size()) break;
                    return bad("an empty input in " + key + "'s list");
                }
                Binding bd;
                std::string why;
                if (!parse_binding(item, bd, why)) return bad(why);
                if (std::find(list.begin(), list.end(), bd) == list.end()) list.push_back(bd);
            }
            s.controls[control_of(key)] = std::move(list);
        } else if (section == "display" && key == "vsync") {
            boolean(s.vsync);
        } else if (section == "display" && key == "lock_to_display") {
            boolean(s.lock_to_display);
        } else if (section == "display" && key == "match_refresh") {
            boolean(s.match_refresh);
        } else if (section == "display" && key == "variable_refresh") {
            boolean(s.variable_refresh);
        } else if (section == "audio" && key == "exclusive") {
            boolean(s.exclusive_audio);
        } else if (section == "audio" && key == "raw") {
            boolean(s.raw_sound);
        } else if (section == "audio" && key == "mute_unfocused") {
            boolean(s.mute_unfocused);
        } else if (section == "audio" && key == "device") {
            s.sound_device = value;
        } else if (section == "audio" && key == "sound_defaults") {
            number(s.sound_defaults, 0, 1'000'000);
        } else if (section == "audio" && key == "volume") {
            number(s.audio_volume, 0, 100);
        } else if (section == "audio" && key == "muted") {
            boolean(s.muted);
        } else if (section == "audio" && key == "mono_output") {
            boolean(s.audio_shape.mono);
        } else if (section == "audio" && key == "night_mode") {
            boolean(s.audio_shape.night);
        } else if (section == "audio" && key == "balance") {
            char* end = nullptr;
            const long v = std::strtol(value.c_str(), &end, 10);
            if (value.empty() || *end || v < -100 || v > 100) return bad("balance is a whole number from -100 to 100");
            s.audio_shape.balance = int(v);
        } else if (section == "audio" && key == "latency_ms") {
            number(s.audio_latency_ms, 5, 200);  // raised to what the device can keep up (host.cpp)
        } else if (section == "console" && key == "language") {
            number(s.language, Settings::kLanguageLeast, Settings::kLanguageMost);
        } else if (section == "console" && key == "sixty_hz") {
            boolean(s.sixty_hz);
        } else if (section == "console" && key == "widescreen") {
            boolean(s.widescreen);
        } else if (section == "console" && key == "progressive") {
            boolean(s.progressive);
        } else if (section == "console" && key == "sound_mode") {
            number(s.sound_mode, 0, 2);
        } else if (section == "console" && key == "sensor_bar_above") {
            boolean(s.sensor_bar_above);
        } else if (section == "console" && key == "dpd_sensitivity") {
            number(s.dpd_sensitivity, 1, 5);
        } else if (section == "console" && key == "speaker_volume") {
            number(s.speaker_volume, 0, 127);
        } else {
            const std::string home = section_of(key);
            return bad("no setting " + (section.empty() ? key : "[" + section + "] " + key) +
                       (home.empty() || home == section ? std::string() : " (" + key + " is under [" + home + "])"));
        }
        return ok;
        };
        if (!read()) return false;
        if (section != "?") seen.insert(id);
        return true;
        };
        if (one()) continue;
        if (!problems) return false;
        if (trim(line).starts_with('[')) section = "?";
        problems->push_back("line " + std::to_string(n) + ": " + error);
        if (section == "?") section_problem = problems->size() - 1;
    }
    count_skipped();
    return true;
}

// Flushed to the disc before it replaces the file before it: a rename of a
// file whose bytes are still in the system's cache can leave an empty file
// after a power cut.
std::vector<std::string> g_problems;  // what load said about the file, for the window
bool g_first_start = false;           // load wrote the file for the first time
bool g_unreadable = false;            // the file is there and couldn't be read: it is never written over

Settings load() {
    const std::filesystem::path path = settings_path();
    if (path.empty()) {
        // No per-user folder (no LOCALAPPDATA or HOME) and none named: nothing the menu changes is
        // kept, which nothing said (the menu's failure named an empty file).
        std::fprintf(stderr, "qilin_run: settings: there is no data folder: playing with the defaults, and changes aren't kept\n");
        g_problems.push_back("There is no data folder (the system gives no per-user folder): the settings are the defaults, and "
                             "changes in the menu aren't kept. BEATTHEBEAT_SAVE_DIR names a folder.");
        return Settings{};
    }
    std::error_code ec;
    const bool there = std::filesystem::exists(std::filesystem::symlink_status(path, ec));
    Settings s = load_settings_file(path, &g_problems, &g_unreadable);
    g_first_start = !there && std::filesystem::exists(path, ec);
    return s;
}
}  // namespace

bool parse_settings(std::istream& in, Settings& s, std::string& error, unsigned& line_number) {
    return parse_lines(in, s, error, line_number, nullptr);
}

void parse_settings_keeping_going(std::istream& in, Settings& s, std::vector<std::string>& problems) {
    std::string error;
    unsigned line = 0;
    parse_lines(in, s, error, line, &problems);
}

bool write_data_file_atomically(const std::filesystem::path& path, std::string_view bytes,
                                std::error_code* error) {
    const auto finish = [error](std::error_code ec) {
        if (error) *error = ec;
        return !ec;
    };
    if (!valid_data_path(path)) return finish(std::make_error_code(std::errc::invalid_argument));
    std::error_code ec;
    auto destination = std::filesystem::absolute(path, ec);
    if (ec) return finish(ec);
    // A link (a settings file kept with the player's other dotfiles) is written through: the
    // staged file replaced the link itself, and the file it points at never changed again.
    if (std::filesystem::is_symlink(std::filesystem::symlink_status(destination, ec)) && !ec) {
        const auto target = std::filesystem::weakly_canonical(destination, ec);
        if (ec) return finish(ec);
        destination = target;
    }
    ec.clear();
    std::filesystem::create_directories(destination.parent_path(), ec);
    if (ec) return finish(ec);
    remove_stale_staged_outputs(destination.parent_path());
    std::filesystem::path tmp;
    std::FILE* out = open_staged_output(destination, tmp);
    // Written, flushed and closed before it replaces the file: any failure
    // (a full disc, say) leaves the old file as it was.
    if (!out) return finish(std::error_code(errno ? errno : EIO, std::generic_category()));
    errno = 0;
    if ((!bytes.empty() && std::fwrite(bytes.data(), 1, bytes.size(), out) != bytes.size()) || !sync_output(out))
        ec = std::error_code(errno ? errno : EIO, std::generic_category());
    errno = 0;
    if (std::fclose(out) != 0 && !ec) ec = std::error_code(errno ? errno : EIO, std::generic_category());
    if (!ec) (void)move_data_file(tmp, destination, true, &ec);
    if (ec) {
        std::error_code ignored;
        std::filesystem::remove(tmp, ignored);
    }
    return finish(ec);
}

#if !defined(_WIN32)
bool sync_descriptor(int fd) {
    return sync_output_descriptor(fd);
}
#endif

bool move_data_file(const std::filesystem::path& from, const std::filesystem::path& to, bool replace, std::error_code* error) {
    if (!valid_data_path(from) || !valid_data_path(to)) {
        if (error) *error = std::make_error_code(std::errc::invalid_argument);
        return false;
    }
    // The rename itself on the disk too, or a power cut can bring the old
    // file back after the new one was reported saved (the sister projects'
    // cache_file): written through on Windows, the folders synced elsewhere.
#if defined(_WIN32)
    // A move fails for a moment with ACCESS_DENIED or SHARING_VIOLATION while the file moved, or the
    // file it replaces, is held: by a virus scanner or the search indexer reading the save just
    // written, a sync client, or another program's rename to the same name. Tried again for up to a
    // second, not for a folder in its place, which no wait undoes. (One such moment failed the save,
    // or the settings; a move that mustn't replace still fails at once on a file of that name,
    // ALREADY_EXISTS.)
    // A read-only file in the way (a save or settings file copied from a disc, an archive or another
    // PC keeps the attribute) is replaced as elsewhere, where a rename doesn't ask the file it
    // replaces: here it was refused for good, and so was every later save. Its attribute is put back
    // if the replacement still fails.
    DWORD cleared = 0;
    for (int tries = 0;; ++tries) {
        if (MoveFileExW(from.c_str(), to.c_str(), (replace ? MOVEFILE_REPLACE_EXISTING : 0) | MOVEFILE_WRITE_THROUGH)) return true;
        const DWORD failure = GetLastError();
        const DWORD attributes = GetFileAttributesW(to.c_str());
        if (replace && !cleared && failure == ERROR_ACCESS_DENIED && attributes != INVALID_FILE_ATTRIBUTES &&
            (attributes & FILE_ATTRIBUTE_READONLY) && !(attributes & FILE_ATTRIBUTE_DIRECTORY) &&
            SetFileAttributesW(to.c_str(), attributes & ~DWORD{FILE_ATTRIBUTE_READONLY})) {
            cleared = attributes;
            continue;
        }
        if (tries == 100 ||
            (failure != ERROR_ACCESS_DENIED && failure != ERROR_SHARING_VIOLATION && failure != ERROR_LOCK_VIOLATION) ||
            (attributes != INVALID_FILE_ATTRIBUTES && (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY)))) {
            if (cleared) (void)SetFileAttributesW(to.c_str(), cleared);
            if (error) *error = std::error_code(static_cast<int>(failure), std::system_category());
            return false;
        }
        Sleep(10);
    }
#else
    std::error_code ec;
    if (!replace && std::filesystem::exists(to, ec)) {
        if (error) *error = std::make_error_code(std::errc::file_exists);
        return false;
    }
    std::filesystem::rename(from, to, ec);
    if (ec) {
        if (error) *error = ec;
        return false;
    }
    for (const std::filesystem::path& file : {to, from}) {
        const std::filesystem::path parent = file.has_parent_path() ? file.parent_path() : std::filesystem::path(".");
        if (const int dir = open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); dir >= 0) {
            (void)sync_descriptor(dir);
            close(dir);
        }
    }
    return true;
#endif
}

namespace {
// Each settings file's text as this run last read or wrote it: another text in it since is someone
// else's, a player editing it while the game runs.
std::mutex g_seen_lock;
std::map<std::filesystem::path, std::string>& seen_texts() {
    static std::map<std::filesystem::path, std::string> texts;
    return texts;
}
void note_seen(const std::filesystem::path& path, const std::string& text) {
    std::lock_guard lock(g_seen_lock);
    seen_texts()[path] = text;
}
}  // namespace

// ---- the last good copy ----
// <file>.good: the settings file as it last read without a mistake. A power cut or a full disk can leave the file
// empty, filled with zeros or cut short: every setting then read as its default, and the next save made that last.
namespace {
// Up to v0.22.6 the defaults were 10 ms of sound queued in Windows' exclusive mode, written into the
// file at the first start: v0.22.7's (55 ms, shared) reached new players only, and who had the game
// kept the crackling they were for (#13). Exactly that pair, in a file from before `sound_defaults`,
// is taken for the old default: it becomes today's, once. Any other value is the player's. (Who chose that
// very pair looks the same in the file: so the player is told, and choosing it again holds. A file made
// read-only is as its owner wants it: left alone.)
bool renew_sound_defaults(const std::filesystem::path& path, Settings& s) {
    if (s.sound_defaults >= Settings::kSoundDefaults) return false;
    s.sound_defaults = Settings::kSoundDefaults;
    std::error_code ec;
    const auto mode = std::filesystem::status(path, ec).permissions();
    if (!ec && mode != std::filesystem::perms::unknown && (mode & std::filesystem::perms::owner_write) == std::filesystem::perms::none) return false;
    const Settings usual;
    if (!s.exclusive_audio || s.audio_latency_ms != 10) return false;
    s.exclusive_audio = usual.exclusive_audio, s.audio_latency_ms = usual.audio_latency_ms;
    return true;
}
std::filesystem::path good_copy(const std::filesystem::path& path) {
    std::filesystem::path copy = path;
    copy += ".good";
    return copy;
}
bool emptied(const std::string& text) { return text.find_first_not_of(std::string_view("\0 \t\r\n", 5)) == std::string::npos; }
// A part lost: zeros in it (text has none, but for UTF-16, which begins with its mark), or the start of the good copy
// ending within a line. (Lines that merely don't read are the player's, and are told of one by one.)
bool torn(const std::string& text, const std::string& good) {
    const bool wide = text.starts_with("\xFF\xFE") || text.starts_with("\xFE\xFF");
    if (!wide && text.find('\0') != std::string::npos) return true;
    return good.size() > text.size() + 1 && !text.ends_with('\n') && good.starts_with(text);
}
// The settings of the good copy, if the file `text` is damaged and there is one that reads.
std::optional<Settings> from_good_copy(const std::filesystem::path& path, const std::string& text) {
    if (!emptied(text) && text.find('\0') == std::string::npos && text.ends_with('\n')) return std::nullopt;
    std::string good;
    bool missing = false;
    if (!qilin::settings_io::read_text(good_copy(path), good, missing) || emptied(good) || (!emptied(text) && !torn(text, good))) return std::nullopt;
    Settings s;
    std::string error;
    unsigned line = 0;
    std::istringstream in(qilin::settings_io::plain_text(good));
    s.sound_defaults = 0;
    if (!parse_settings(in, s, error, line)) return std::nullopt;
    (void)renew_sound_defaults(path, s);
    return s;
}
// (Written only when it differs: once after each change of the settings.)
void keep_good_copy(const std::filesystem::path& path, const std::string& text) {
    if (emptied(text)) return;
    std::string there;
    bool missing = false;
    if (qilin::settings_io::read_text(good_copy(path), there, missing) && there == text) return;
    (void)write_data_file_atomically(good_copy(path), text);
}
}  // namespace

bool save_settings_file(const std::filesystem::path& path, const Settings& s) {
    if (!s.save_allowed) return false;
    const auto text = settings_text(s);
    if (text.size() > qilin::settings_io::max_settings_bytes) return false;
    std::string there;
    bool missing = false;
    if (valid_data_path(path) && qilin::settings_io::read_text(path, there, missing) && !missing) {
        // Nothing changed: not written again each time the menu closes (a synced folder sent it anew,
        // and a read-only file was said to be unsaved with nothing to save).
        if (there == text) {
            note_seen(path, text);
            return true;
        }
        // Changed by someone else since: the edit went, without a word, at the next F3 or visit to
        // the menu. It is kept beside the file.
        bool edited = false;
        {
            std::lock_guard lock(g_seen_lock);
            const auto at = seen_texts().find(path);
            edited = at != seen_texts().end() && at->second != there;
        }
        if (edited) {
            std::filesystem::path aside = path;
            aside += ".edited";
            if (write_data_file_atomically(aside, there))
                std::fprintf(stderr, "qilin_run: settings: %s was changed while the game ran: that copy is kept as %s\n",
                             qilin::utf8_path(path.filename()).c_str(), qilin::utf8_path(aside.filename()).c_str());
        }
    }
    if (!write_data_file_atomically(path, text)) return false;
    note_seen(path, text);
    keep_good_copy(path, text);
    return true;
}

Settings load_settings_file(const std::filesystem::path& path, std::vector<std::string>* problems, bool* unreadable) {
    if (!valid_data_path(path)) {
        if (unreadable) *unreadable = true;
        if (problems) problems->push_back("The settings path is invalid. Defaults are used.");
        Settings defaults;
        defaults.save_allowed = false;
        return defaults;
    }
    const std::string name = qilin::utf8_path(path), leaf = qilin::utf8_path(path.filename());
    if (unreadable) *unreadable = false;
    std::string text;
    bool missing = false;
    std::string why;
    if (!qilin::settings_io::read_text(path, text, missing, &why)) {
        if (!missing) {
            // There, and it can't be read (locked by another program, no
            // permission): the defaults for this run, and the file is left
            // alone. Before, the defaults were written over it without a word.
            // Why is said: a file too large or a broken link needs the player to remove it.
            if (why.empty()) why = "reading it failed";
            std::fprintf(stderr, "qilin_run: settings: %s can't be read (%s): playing with the defaults, and the file is left as it is\n",
                         name.c_str(), why.c_str());
            if (unreadable) *unreadable = true;
            if (problems) problems->push_back(leaf + " can't be read (" + why + "): the defaults are used, and changes aren't saved.");
            Settings defaults;
            defaults.save_allowed = false;
            return defaults;
        }
        // The first start: the default file. A folder that can't be written
        // (read-only, full) doesn't stop the game: the defaults, said so.
        if (!save_settings_file(path, Settings{})) {
            std::fprintf(stderr, "qilin_run: settings: %s can't be written: playing with the defaults\n", name.c_str());
            if (problems) problems->push_back(leaf + " can't be written (a read-only or full folder?): changes in the menu won't be kept.");
        }
        return Settings{};
    }
    note_seen(path, text);
    if (std::optional<Settings> good = from_good_copy(path, text)) {
        const bool kept = save_settings_file(path, *good);
        std::fprintf(stderr, "qilin_run: settings: %s was empty or cut short: its last good copy is used%s\n", name.c_str(),
                     kept ? ", and written back" : "");
        if (problems) problems->push_back(leaf + " was damaged (a power cut or a full disk): the settings are those of its last good copy.");
        return *std::move(good);
    }
    Settings s;
    s.sound_defaults = 0;  // (a file from before the line says nothing)
    std::vector<std::string> errors;
    std::istringstream in(qilin::settings_io::plain_text(text));
    parse_settings_keeping_going(in, s, errors);
    const bool renewed = renew_sound_defaults(path, s);
    if (renewed) {
#if defined(_WIN32)  // (elsewhere there is no exclusive mode, and 10 ms is today's too: nothing to hear)
        if (problems) problems->push_back("The sound is now shared, 55 ms: it crackles far less than exclusive, 10 ms, the usual until now. The Sound page has both.");
#endif
        std::fprintf(stderr, "qilin_run: settings: the sound was at the defaults of v0.22.6 and before (exclusive, 10 ms): it is at today's (%s, %u ms)\n",
                     s.exclusive_audio ? "exclusive" : "shared", s.audio_latency_ms);
    }
    if (errors.empty()) {
        if (renewed) (void)save_settings_file(path, s);
        else keep_good_copy(path, text);  // (written only after an edit by hand: a save keeps its own)
        return s;
    }
    // A mistake in the file (an edit, a setting from another version) doesn't
    // stop the game (Mario Kart's): the lines that read are kept, the others
    // stay at their defaults, the file as it was is kept beside it as
    // <name>.bad, and a clean file is written in its place.
    const auto bad = qilin::settings_io::keep_bad_copy(path, text);
    const bool backed_up = !bad.empty();
    if (!backed_up && unreadable) *unreadable = true;
    for (const std::string& e : errors) std::fprintf(stderr, "qilin_run: settings: %s, %s: left at its default\n", name.c_str(), e.c_str());
    s.save_allowed = backed_up;
    const bool kept = save_settings_file(path, s);
    if (!kept) {
        std::fprintf(stderr, "qilin_run: settings: could not repair %s on disk\n", name.c_str());
        // The file is still as it was (a read-only file, one held by an editor): the copy made of
        // it goes again, or every start added another .bad.N of the same file, up to thousands.
        if (backed_up) {
            std::error_code ec;
            std::filesystem::remove(bad, ec);
        }
        // With no copy left of the file, a later save (the menu's, F3's, F11's) would write over
        // the lines that didn't read (a newer version's settings) for good: none is made.
        s.save_allowed = false;
    }
    std::fprintf(stderr, "qilin_run: settings: %zu line%s of %s didn't read%s\n", errors.size(), errors.size() == 1 ? "" : "s", name.c_str(),
                 kept ? " (the file as it was is kept beside it, the rest is kept)" : "");
    if (problems) {
        problems->push_back(leaf + ": " + std::to_string(errors.size()) + (errors.size() == 1 ? " line" : " lines") +
                            " didn't read and went back to the default" +
                            (backed_up && kept ? " (the old file is " + qilin::utf8_path(bad.filename()) + "):" : ":"));
        if (!kept) problems->push_back("  The settings file could not be repaired on disk.");
        for (size_t i = 0; i < errors.size() && i < 3; ++i) problems->push_back("  " + errors[i]);
        if (errors.size() > 3) problems->push_back("  ... (the log has the rest)");
    }
    return s;
}

bool first_start() {
    settings();  // read first
    return g_first_start;
}

std::string changed_settings(const Settings& s) {
    const auto read = [](const std::string& text) {
        std::vector<std::pair<std::string, std::string>> out;
        std::istringstream in(text);
        std::string section;
        for (std::string l; std::getline(in, l);) {
            if (l.empty() || l.front() == '#') continue;
            if (l.front() == '[') section = l.substr(1, l.size() - 2);
            else if (const size_t eq = l.find('='); eq != std::string::npos) out.emplace_back(section + "." + trim(l.substr(0, eq)), trim(l.substr(eq + 1)));
        }
        return out;
    };
    // (Both are settings_text's, so line for line the same settings.)
    const auto now = read(settings_text(s)), usual = read(settings_text(Settings{}));
    std::string out;
    for (size_t i = 0; i < now.size() && i < usual.size(); ++i) {
        const auto& [name, value] = now[i];
        if (value == usual[i].second) continue;
        const bool own = name == "display.monitor" || name == "audio.device";
        out += (out.empty() ? "" : ", ") + name + " = " + (own ? "(set)" : value);
    }
    return out.empty() ? "none" : out;
}

const std::vector<std::string>& settings_problems() {
    settings();  // read first
    return g_problems;
}

std::filesystem::path env_path(const char* name) {
#if defined(_WIN32)
    // The wide variable, as LOCALAPPDATA's: the narrow one is in the ANSI
    // code page, which may not hold the folder's name.
    const std::wstring wide(name, name + std::strlen(name));
    const wchar_t* p = _wgetenv(wide.c_str());
#else
    const char* p = std::getenv(name);
#endif
    return p && *p ? std::filesystem::path(p) : std::filesystem::path();
}

std::filesystem::path game_data_dir() {
    static const std::filesystem::path dir = [] {
        // BEATTHEBEAT_SAVE_DIR, or QILIN_SAVE_DIR, which the player kit's
        // launcher takes for the same folder (tools/player-kit/launcher/kit.hpp):
        // its disc choice and build cache stay beside the saves (as the
        // sister recomps' <GAME>_SAVE_DIR). Used as it is: no old folder moves.
        std::filesystem::path chosen = env_path("BEATTHEBEAT_SAVE_DIR");
        if (chosen.empty()) chosen = env_path("QILIN_SAVE_DIR");
        if (!chosen.empty()) {
            std::error_code ec;
            // A relative folder is taken from where the game starts now, not wherever it starts next
            // time (another working folder would mean other saves and settings).
            if (chosen.is_relative()) {
                if (std::filesystem::path whole = std::filesystem::absolute(chosen, ec); !ec) chosen = whole;
                ec.clear();
            }
            std::filesystem::create_directories(chosen, ec);
            if (ec) std::fprintf(stderr, "qilin_run: the data folder %s can't be made (%s)\n", qilin::utf8_path(chosen).c_str(), ec.message().c_str());
            return chosen;
        }
        const std::filesystem::path base = user_data_base();
        if (base.empty()) return base;
        const std::filesystem::path now = base / "qilin" / "beatthebeat", before = base / "BeatTheBeat-QilinComp";
        // Up to v0.16.0 the folder was named after the project, which was
        // then called BeatTheBeat-QilinComp (the old name stays here: it's
        // the folder's). What's there (saves above all) moves to the new
        // place once. A move that fails (a file in it held open by another
        // program) leaves this run in the old place, and the next start tries
        // again: before, the run went on in a new, empty folder, whose being
        // there stopped every later move, so the saves stayed behind for good.
        std::error_code ec;
        if (std::filesystem::is_directory(before, ec) && !std::filesystem::exists(now, ec)) {
            std::filesystem::create_directories(now.parent_path(), ec);
            std::filesystem::rename(before, now, ec);
            if (ec) {
                std::fprintf(stderr, "qilin_run: can't move %s to %s (%s): playing from the old place; the move is tried again at the next start\n",
                             qilin::utf8_path(before).c_str(), qilin::utf8_path(now).c_str(), ec.message().c_str());
                return before;
            }
            std::fprintf(stderr, "qilin_run: moved %s to %s\n", qilin::utf8_path(before).c_str(), qilin::utf8_path(now).c_str());
        } else if (std::filesystem::is_directory(before, ec) && std::filesystem::is_directory(now, ec) &&
                   !std::filesystem::exists(now / "nand", ec) && !std::filesystem::exists(now / "beatthebeat.ini", ec)) {
            // The new place exists, but holds none of the game's own (no saves, no settings): the
            // player kit's launcher makes it first, for its disc choice and build. Its being there
            // stopped the move above for good, so a player who took the launcher kept playing from
            // an empty save. What the old folder holds moves in beside the launcher's files, one
            // entry at a time; a name in both stays where it is. If one can't move (held open),
            // those moved go back and this run plays from the old place, to try again next start.
            std::vector<std::filesystem::path> moved;
            bool failed = false;
            std::vector<std::filesystem::path> names;  // (listed first: not renamed while the listing runs)
            // (Stepped with an error code: a range-for's step throws on a read error, out of the
            // data folder's lookup at start.)
            for (std::filesystem::directory_iterator it(before, ec), end; !ec && it != end; it.increment(ec))
                names.push_back(it->path().filename());
            if (ec) {
                std::fprintf(stderr, "qilin_run: can't list %s (%s): playing from the old place; the move is tried again at the next start\n",
                             qilin::utf8_path(before).c_str(), ec.message().c_str());
                names.clear(), failed = true;
            }
            for (const auto& name : names) {
                const std::filesystem::path to = now / name;
                if (std::filesystem::exists(to, ec)) continue;
                std::filesystem::rename(before / name, to, ec);
                if (ec) {
                    std::fprintf(stderr, "qilin_run: can't move %s to %s (%s): playing from the old place; the move is tried again at the next start\n",
                                 qilin::utf8_path(before / name).c_str(), qilin::utf8_path(to).c_str(), ec.message().c_str());
                    failed = true;
                    break;
                }
                moved.push_back(name);
            }
            if (failed) {
                for (const auto& name : moved) {
                    std::error_code back;
                    std::filesystem::rename(now / name, before / name, back);
                }
                return before;
            }
            if (!moved.empty())
                std::fprintf(stderr, "qilin_run: moved what %s held into %s\n", qilin::utf8_path(before).c_str(), qilin::utf8_path(now).c_str());
            std::error_code gone;
            std::filesystem::remove(before, gone);  // (only if nothing is left in it)
        }
        return now;
    }();
    return dir;
}

namespace {
#if defined(_WIN32)
HANDLE g_lock = INVALID_HANDLE_VALUE;  // the data folder's lock, opened unshared
#elif !defined(QILIN_IOS)
int g_lock = -1;  // the data folder's lock, under flock
#endif
}  // namespace

bool lock_data_folder(unsigned wait_ms) {
#if defined(QILIN_IOS)
    (void)wait_ms;
    return true;  // (an app runs once, in a container of its own)
#else
    const std::filesystem::path dir = game_data_dir();
    if (dir.empty()) return true;  // (no data folder: nothing to share)
    const std::filesystem::path path = dir / "beatthebeat.lock";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
    for (;;) {
#if defined(_WIN32)
        // No sharing: a second open fails with a sharing violation while this handle lives.
        // Deleted when the handle closes (on unlock, or by Windows when the process ends, however it ends), so
        // no .lock is left in the folder after the game for a player to take as a sign it didn't close properly.
        const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
                                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            g_lock = h;
            return true;
        }
        const DWORD error = GetLastError();
        // ACCESS_DENIED too while there is time: the lock of a copy that has just ended (an
        // OSRestart's, or a quick restart) is deleted as its handle closes, and while a virus
        // scanner or the indexer still has it open it is "delete pending", which refuses every
        // open with ACCESS_DENIED for that moment. The second copy then ran with no lock at all.
        // (A folder that refuses it for good is said once the wait is over, as before.)
        if (error == ERROR_ACCESS_DENIED && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        if (error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION) {
            std::fprintf(stderr, "qilin_run: %s can't be opened (error %lu): another copy of the game on this folder won't be noticed\n",
                         qilin::utf8_path(path).c_str(), static_cast<unsigned long>(error));
            return true;
        }
#else
        const int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (fd < 0) {
            std::fprintf(stderr, "qilin_run: %s can't be opened (%s): another copy of the game on this folder won't be noticed\n",
                         path.c_str(), std::strerror(errno));
            return true;
        }
        if (flock(fd, LOCK_EX | LOCK_NB) == 0) {
            g_lock = fd;
            return true;
        }
        const int error = errno;
        close(fd);
        if (error != EWOULDBLOCK) {
            std::fprintf(stderr, "qilin_run: %s can't be locked (%s): another copy of the game on this folder won't be noticed\n",
                         path.c_str(), std::strerror(error));
            return true;
        }
#endif
        if (std::chrono::steady_clock::now() >= until) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
#endif
}

void unlock_data_folder() {
#if defined(_WIN32)
    if (g_lock != INVALID_HANDLE_VALUE) CloseHandle(g_lock), g_lock = INVALID_HANDLE_VALUE;
#elif !defined(QILIN_IOS)
    if (g_lock >= 0) close(g_lock), g_lock = -1;
#endif
}

std::filesystem::path settings_path() {
    if (std::filesystem::path p = env_path("QILIN_SETTINGS"); !p.empty()) {  // (wide on Windows: any file name)
        std::error_code ec;
        if (p.is_relative()) {
            static const std::filesystem::path whole = std::filesystem::absolute(p, ec);  // once, from the starting folder
            if (!whole.empty()) return whole;
        }
        return p;
    }
    const std::filesystem::path dir = game_data_dir();
    return dir.empty() ? dir : dir / "beatthebeat.ini";
}

Settings& settings() {
    static Settings s = load();
    return s;
}

namespace {
// The settings file's writes, one at a time: save_settings on the calling thread, and
// save_settings_later's on a thread of its own. A write flushes the file to the disc (about
// 10 ms on an SSD, far more on a hard disc or a busy one), which F3 and F11 did on the main
// thread in the middle of a song: input waited behind it.
std::mutex g_write_lock;
std::mutex g_later_lock;  // the below
std::condition_variable g_later_changed;
struct PendingSave {
    std::filesystem::path path;
    Settings settings;
};
std::optional<PendingSave> g_later;
bool g_later_writing = false, g_later_stopping = false;
// Each state asked to be saved is numbered (under g_later_lock), and the newest one written is
// kept (under g_write_lock): a copy the writer took just before a save_settings, then waiting for
// that write, isn't written over the newer settings after it.
uint64_t g_save_number = 0, g_written_number = 0;
std::atomic<bool> g_later_failed{false};

void write_later() {
    std::unique_lock lock(g_later_lock);
    for (;;) {
        g_later_changed.wait(lock, [] { return g_later.has_value() || g_later_stopping; });
        if (!g_later) return;
        PendingSave pending = std::move(*g_later);
        g_later.reset();
        const uint64_t number = g_save_number;
        g_later_writing = true;
        lock.unlock();
        bool ok = true;
        {
            std::lock_guard write(g_write_lock);
            if (number > g_written_number) {
                ok = save_settings_file(pending.path, pending.settings);
                g_written_number = number;
            }
        }
        if (!ok) {
            g_later_failed.store(true);
            std::fprintf(stderr, "qilin_run: settings: %s couldn't be saved: the change lasts until the game closes\n",
                         qilin::utf8_path(pending.path).c_str());
        }
        lock.lock();
        g_later_writing = false;
        g_later_changed.notify_all();
    }
}

struct SettingsWriter {
    std::thread thread{write_later};

    ~SettingsWriter() {
        {
            std::lock_guard lock(g_later_lock);
            g_later_stopping = true;
        }
        g_later_changed.notify_all();
        thread.join();
    }
};
}  // namespace

bool save_settings() {
    const std::filesystem::path path = settings_path();
    const Settings& s = settings();
    if (path.empty() || g_unreadable) return false;  // (unreadable: the file there is someone's settings, kept)
    uint64_t number;
    {
        // These settings are newer than any copy still waiting: that one isn't written after them.
        std::lock_guard lock(g_later_lock);
        g_later.reset();
        number = ++g_save_number;
    }
    std::lock_guard write(g_write_lock);  // (after a write already under way)
    g_written_number = std::max(g_written_number, number);
    return save_settings_file(path, s);
}

bool save_settings_later() {
    std::filesystem::path path = settings_path();
    if (path.empty() || g_unreadable) return false;
    if (!settings().save_allowed) {
        g_later_failed.store(true);
        return true;
    }
    // Created after its shared state, and joined before that state is destroyed. A thread the
    // system won't start (std::system_error) ended the program from the main loop: the settings
    // are written here instead, then.
    try {
        static SettingsWriter writer;
    } catch (const std::system_error&) {
        if (!save_settings()) g_later_failed.store(true);
        return true;
    }
    std::lock_guard lock(g_later_lock);
    g_later = PendingSave{std::move(path), settings()};
    ++g_save_number;
    g_later_changed.notify_all();
    return true;
}

bool finish_settings_saves(unsigned timeout_ms) {
    std::unique_lock lock(g_later_lock);
    return g_later_changed.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                                    [] { return !g_later.has_value() && !g_later_writing; });
}

bool settings_save_failed() { return g_later_failed.exchange(false); }

const char* scaling_name(Scaling s) {
    switch (s) {
    case Scaling::integer: return "integer";
    case Scaling::stretch: return "stretch";
    default: return "fit";
    }
}

}  // namespace qilin::rt
