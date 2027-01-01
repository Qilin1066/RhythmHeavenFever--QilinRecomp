// The host side's own parsing and conversions, without a window: file names between UTF-8 and
// the system's (path.hpp, which never throws), Windows' quoted arguments (command_line.hpp), the
// menu's scripted toggle times (env_flag.hpp), which pads choose with the east button in the
// settings menu and a setting written under the wrong section (settings.hpp), and the profile's
// counters noted from two threads at once.
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "command_line.hpp"
#include "env_flag.hpp"
#include "path.hpp"
#include "profile.hpp"
#include "settings.hpp"

namespace {
int g_failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

void paths() {
    using qilin::utf16_to_utf8;
    using qilin::utf8_to_utf16;
    // Whole text both ways: ASCII, accented, Japanese, a character past the BMP (a pair).
    const std::string text = "save-\xC3\xA9-\xE3\x83\x87\xE3\x83\xBC\xE3\x82\xBF-\xF0\x9F\x8E\xB5";
    const std::u16string units = utf8_to_utf16<char16_t>(text);
    check(units == u"save-\u00e9-\u30c7\u30fc\u30bf-\U0001F3B5", "UTF-8 to UTF-16, a pair for a character past U+FFFF");
    check(utf16_to_utf8<char16_t>(units) == text, "and back to the same UTF-8");
    // A surrogate without its pair (NTFS holds one) is U+FFFD, not an exception.
    const char16_t lone_high[] = {u'a', char16_t(0xD800), u'b', 0};
    const char16_t lone_low[] = {char16_t(0xDC00), u'c', 0};
    check(utf16_to_utf8<char16_t>(lone_high) == "a\xEF\xBF\xBD" "b", "a high surrogate alone is U+FFFD");
    check(utf16_to_utf8<char16_t>(lone_low) == "\xEF\xBF\xBD" "c", "a low surrogate alone is U+FFFD");
    const char16_t at_end[] = {u'x', char16_t(0xD83C), 0};
    check(utf16_to_utf8<char16_t>(at_end) == "x\xEF\xBF\xBD", "a high surrogate at the end is U+FFFD");
    // Bytes that aren't UTF-8: each is U+FFFD, the rest kept.
    check(qilin::valid_utf8("a\xFF" "b") == "a\xEF\xBF\xBD" "b", "a byte that never begins UTF-8 is U+FFFD");
    check(qilin::valid_utf8("\xC0\xAF") == "\xEF\xBF\xBD\xEF\xBF\xBD", "an overlong form is no character");
    check(qilin::valid_utf8("\xED\xA0\x80") == "\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD", "a surrogate's encoding is no character");
    check(qilin::valid_utf8("\xF4\x90\x80\x80").find("\xEF\xBF\xBD") == 0, "past U+10FFFF is no character");
    check(qilin::valid_utf8("ok\xE3\x83") == "ok\xEF\xBF\xBD\xEF\xBF\xBD", "a sequence cut short is no character");
    check(qilin::valid_utf8(text) == text, "well-formed text is kept as it is");
    check(utf8_to_utf16<char16_t>("\x80z") == u"\ufffdz", "a stray continuation byte is U+FFFD in UTF-16 too");
    // The two the runtime uses, on this system's paths.
    bool threw = false;
    std::filesystem::path p;
    try {
        p = qilin::native_path("disc-\xFF\xFE");
        (void)qilin::utf8_path(p);
    } catch (...) {
        threw = true;
    }
    check(!threw, "native_path and utf8_path take text that isn't UTF-8 without throwing");
    check(qilin::utf8_path(qilin::native_path(text)) == text, "a UTF-8 name round-trips through the system's path");
#if defined(_WIN32)
    threw = false;
    std::string named;
    try {
        named = qilin::utf8_path(std::filesystem::path(std::wstring{L'n', wchar_t(0xDC01), L'.', L'd'}));
    } catch (...) {
        threw = true;
    }
    check(!threw && named == "n\xEF\xBF\xBD.d", "Windows: a name with a lone surrogate gives U+FFFD, not an exception");
#endif
}

void arguments() {
    using qilin::repaired_windows_argument;
    check(repaired_windows_argument("D:\\Games\\disc\"") == "D:\\Games\\disc\\", "a quote left by \"D:\\disc\\\" is its backslash again");
    check(repaired_windows_argument("C:\"") == "C:\\", "\"C:\\\" is C:\\");
    check(repaired_windows_argument("D:\\Games\\disc") == "D:\\Games\\disc", "a path without one is as it was");
    check(repaired_windows_argument("") == "", "an empty argument stays empty");
    check(repaired_windows_argument("--controllers") == "--controllers", "an option stays as it is");
}

void toggles() {
    std::vector<uint64_t> ms;
    check(qilin::rt::seconds_list(nullptr, ms) && ms.empty(), "unset: no times");
    check(qilin::rt::seconds_list("", ms) && ms.empty(), "empty: no times");
    check(qilin::rt::seconds_list("2.5,10", ms) && ms == std::vector<uint64_t>{2500, 10000}, "seconds, comma-separated");
    check(qilin::rt::seconds_list("10, 5 ,1", ms) && ms == std::vector<uint64_t>{1000, 5000, 10000},
          "out of order and with spaces: in order of time");
    check(qilin::rt::seconds_list("4,", ms) && ms == std::vector<uint64_t>{4000}, "a comma at the end is nothing more");
    for (const char* bad : {"soon", "-1", "inf", "nan", "1,,2", "5s", "1e9"})
        check(!qilin::rt::seconds_list(bad, ms) && ms.empty(), bad);
}

void pad_layouts() {
    using L = qilin::rt::FaceLabel;
    // In SDL's order: south, east, west, north.
    check(qilin::rt::confirm_on_east({L::b, L::a, L::y, L::x}), "Switch Pro, Joy-Cons: A on the east chooses");
    check(!qilin::rt::confirm_on_east({L::a, L::b, L::x, L::y}), "Xbox: A on the south chooses");
    check(!qilin::rt::confirm_on_east({L::a, L::x, L::b, L::y}), "GameCube: A on the south chooses");
    check(!qilin::rt::confirm_on_east({L::other, L::other, L::other, L::other}), "PlayStation: by position");
    check(!qilin::rt::confirm_on_east({L::unknown, L::unknown, L::unknown, L::unknown}), "labels not known: by position");
    check(!qilin::rt::confirm_on_east({L::b, L::a, L::a, L::x}), "a letter twice: by position");
}

void wrong_section() {
    // A setting under another section is said to be there, not "no setting" alone.
    const auto problems_of = [](const char* text) {
        std::istringstream in(text);
        qilin::rt::Settings s;
        std::vector<std::string> problems;
        qilin::rt::parse_settings_keeping_going(in, s, problems);
        return problems;
    };
    auto p = problems_of("[display]\nvolume = 50\n");
    check(p.size() == 1 && p[0].find("(volume is under [audio])") != std::string::npos, "volume under [display] names [audio]");
    p = problems_of("[audio]\na = key:Space\n");
    check(p.size() == 1 && p[0].find("(a is under [controls])") != std::string::npos, "a control's line under [audio] names [controls]");
    p = problems_of("[console]\npreset = desktop\n");
    check(p.size() == 1 && p[0].find("(preset is under [display])") != std::string::npos, "the old preset key names [display]");
    p = problems_of("[audio]\nnot_a_key = 1\n");
    check(p.size() == 1 && p[0].find(" is under ") == std::string::npos, "a key no section has is no setting, nothing more");
    p = problems_of("[audio]\nvolume = 50\n");
    check(p.empty(), "in its own section it reads");
}

void new_settings() {
    using qilin::rt::Settings;
    const auto read = [](const std::string& text, std::vector<std::string>& problems) {
        std::istringstream in(text);
        Settings s;
        problems.clear();
        qilin::rt::parse_settings_keeping_going(in, s, problems);
        return s;
    };
    std::vector<std::string> problems;
    const Settings usual;
    check(!usual.pause_unfocused && usual.pause_asleep && !usual.pause_on_disconnect && usual.window_width == 0 && usual.window_x == Settings::kCentred,
          "an existing player's file without the new settings plays as before");
    Settings s;
    s.window_width = 1281, s.window_height = 721, s.window_x = -1500, s.window_y = 40;
    s.window_maximized = s.pause_unfocused = s.pause_on_disconnect = true, s.pause_asleep = false;
    const Settings back = read(qilin::rt::settings_text(s), problems);
    check(problems.empty() && back.window_width == 1281 && back.window_height == 721 && back.window_x == -1500 && back.window_y == 40 &&
              back.window_maximized && back.pause_unfocused && !back.pause_asleep && back.pause_on_disconnect,
          "the window's place and the pauses come back from the file");
    const Settings centred = read(qilin::rt::settings_text(usual), problems);
    check(problems.empty() && centred.window_x == Settings::kCentred && centred.window_y == Settings::kCentred, "center comes back as center");
    for (const char* bad : {"[display]\nwindow_x = left\n", "[display]\nwindow_x = 99999\n", "[display]\nwindow_width = 5\n"}) {
        const Settings t = read(bad, problems);
        check(problems.size() == 1 && t.window_x == Settings::kCentred && t.window_width == 0, bad);
    }
    (void)read("[controls]\na = pad:P1, pad:P4, pad:Misc, pad:Touchpad\n", problems);
    check(problems.empty(), "the paddles, Share and the touchpad are buttons");

    check(qilin::rt::changed_settings(usual) == "none", "nothing changed: none");
    Settings c;
    c.audio_volume = 50;
    c.sound_device = "Somebody's headset";
    const std::string changed = qilin::rt::changed_settings(c);
    check(changed.find("audio.volume = 50") != std::string::npos && changed.find("audio.device = (set)") != std::string::npos &&
              changed.find("Somebody") == std::string::npos,
          "the changed ones are listed, a device's name left out");
}

void saved_file() {
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / ("qilin-settings-" + std::to_string(std::random_device{}()));
    fs::create_directories(folder);
    const fs::path file = folder / "beatthebeat.ini", edited = folder / "beatthebeat.ini.edited";
    const auto text = [](const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    qilin::rt::Settings s;
    check(qilin::rt::save_settings_file(file, s), "the settings are written");
    const auto old = fs::last_write_time(file) - std::chrono::hours(1);
    fs::last_write_time(file, old);
    check(qilin::rt::save_settings_file(file, s) && fs::last_write_time(file) == old, "unchanged: the file isn't written again");
    std::ofstream(file, std::ios::binary | std::ios::app) << "# my own note\n";
    const std::string mine = text(file);
    s.audio_volume = 40;
    check(qilin::rt::save_settings_file(file, s) && text(file) == qilin::rt::settings_text(s), "a changed setting is written");
    check(text(edited) == mine, "and the file as somebody edited it meanwhile is kept as .edited");
    std::error_code ec;
    fs::remove_all(folder, ec);
}

// A file a power cut or a full disk left empty, full of zeros or cut short: the settings are the last good copy's.
void damaged_file() {
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / ("qilin_settings_damaged-" + std::to_string(std::random_device{}()));
    const fs::path file = folder / "game.ini";
    fs::create_directories(folder);
    const auto write = [&](const std::string& text) { std::ofstream(file, std::ios::binary | std::ios::trunc) << text; };
    qilin::rt::Settings s;
    s.internal_scale = 5, s.audio_volume = 30, s.muted = true, s.audio_shape = {true, true, -40}, s.phone_rumble = true;
    s.brightness = 120, s.contrast = 90, s.gamma = 140, s.saturation = 0, s.colour_aid = qilin::rt::ColourAid::tritan, s.colour_aid_strength = 60;
    s.controls[qilin::rt::kCtlMute].push_back({qilin::rt::Binding::kKey, 0, "M"});
    s.controls[qilin::rt::kCtlLouder].push_back({qilin::rt::Binding::kKey, 0, "PageUp"});
    s.controls[qilin::rt::kCtlQuieter].push_back({qilin::rt::Binding::kMouse, qilin::rt::kMouseFour, {}});
    const std::string whole = qilin::rt::settings_text(s);
    check(qilin::rt::save_settings_file(file, s), "the settings are saved");
    const auto reads_whole = [&](bool told) {
        std::vector<std::string> problems;
        const bool same = qilin::rt::settings_text(qilin::rt::load_settings_file(file, &problems)) == whole;
        std::string now;
        std::getline(std::ifstream(file, std::ios::binary), now, '\0');
        return same && now == whole && problems.empty() != told;
    };
    check(reads_whole(false), "and read back, the new ones too");
    for (const std::string& damaged : {std::string(), std::string(whole.size(), '\0'), std::string("\r\n \n"), whole.substr(0, whole.size() / 2 + 3),
                                       whole.substr(0, 200) + std::string(300, '\0')}) {
        write(damaged);
        check(reads_whole(true), "a damaged file: the last good copy's settings, written back, and the player told");
    }
    // An edit by hand is no damage, though its last line has no end and it is shorter.
    write("[audio]\nvolume = 77");
    const qilin::rt::Settings edited = qilin::rt::load_settings_file(file);
    check(edited.audio_volume == 77 && edited.internal_scale == qilin::rt::Settings{}.internal_scale, "a short file somebody wrote is theirs");
    write("[audio]\nvolume = 77\nbalance = -101\n[display]\ncolour_aid = red\nbrightness = 10\n");
    std::vector<std::string> problems;
    const qilin::rt::Settings wrong = qilin::rt::load_settings_file(file, &problems);
    check(wrong.audio_shape.balance == 0 && wrong.brightness == 100 && wrong.colour_aid == qilin::rt::ColourAid::none && problems.size() >= 4,
          "values out of range are told of, and the defaults used");
    std::error_code ec;
    fs::remove_all(folder, ec);
}

// v0.22.6's sound defaults, written into every player's file at the first start, give way to today's once (#13).
void old_sound_defaults() {
    namespace fs = std::filesystem;
    using qilin::rt::Settings;
    const fs::path folder = fs::temp_directory_path() / ("qilin_settings_sound-" + std::to_string(std::random_device{}()));
    const fs::path file = folder / "game.ini";
    fs::create_directories(folder);
    const auto load = [&](const std::string& text) {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
        return qilin::rt::load_settings_file(file);
    };
    const Settings usual;
    Settings s = load("[audio]\nvolume = 70\nlatency_ms = 10\nexclusive = true\n");
    check(s.audio_latency_ms == usual.audio_latency_ms && s.exclusive_audio == usual.exclusive_audio && s.audio_volume == 70,
          "the sound defaults of v0.22.6 and before become today's, the rest stays");
    s.exclusive_audio = true, s.audio_latency_ms = 10;
    check(qilin::rt::save_settings_file(file, s), "the player chooses them again");
    s = qilin::rt::load_settings_file(file);
    check(s.audio_latency_ms == 10 && s.exclusive_audio, "chosen since, they stay");
    // Who had chosen that pair is told, once.
    std::vector<std::string> told;
    std::ofstream(file, std::ios::binary | std::ios::trunc) << "[audio]\nlatency_ms = 10\nexclusive = true\n";
    (void)qilin::rt::load_settings_file(file, &told);
#if defined(_WIN32)
    check(told.size() == 1, "the player is told of the new sound");
#endif
    told.clear();
    (void)qilin::rt::load_settings_file(file, &told);
    check(told.empty(), "and only once");
    // A file made read-only is its owner's word.
    const std::string locked = "[audio]\nlatency_ms = 10\nexclusive = true\n";
    std::ofstream(file, std::ios::binary | std::ios::trunc) << locked;
    fs::permissions(file, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove);
    s = qilin::rt::load_settings_file(file);
    check(s.audio_latency_ms == 10 && s.exclusive_audio, "a read-only file's sound stays");
    {
        std::ifstream in(file, std::ios::binary);
        check(std::string(std::istreambuf_iterator<char>(in), {}) == locked, "and the file as it was");
    }
    fs::permissions(file, fs::perms::owner_write, fs::perm_options::add);
    s = load("[audio]\nlatency_ms = 25\nexclusive = true\n");
    check(s.audio_latency_ms == 25 && s.exclusive_audio, "a latency the player set stays");
    s = load("[audio]\nlatency_ms = 10\nexclusive = false\n");
    check(s.audio_latency_ms == 10 && !s.exclusive_audio, "shared sound at a latency the player set stays");
    std::error_code ec;
    fs::remove_all(folder, ec);
}

void profile_counters() {
    // The render thread notes while another reads; the peaks are the largest, the sums whole.
    constexpr uint64_t kEach = 20000;
    std::thread a([] {
        for (uint64_t i = 1; i <= kEach; ++i) qilin::rt::note_gpu_frame(i), qilin::rt::note_ring_peaks(i, 0, 0, i);
    });
    std::thread b([] {
        for (uint64_t i = 1; i <= kEach; ++i) qilin::rt::note_gpu_frame(1), qilin::rt::note_ring_peaks(0, i * 2, 0, 1);
    });
    a.join();
    b.join();
    check(qilin::rt::g_gpu_frames.load() == 2 * kEach, "every GPU frame counted");
    check(qilin::rt::g_gpu_ns.load() == kEach * (kEach + 1) / 2 + kEach, "every GPU frame's time added");
    check(qilin::rt::g_gpu_max_ns.load() == kEach && qilin::rt::g_peak_vertex_bytes.load() == kEach &&
              qilin::rt::g_peak_uniform_bytes.load() == 2 * kEach && qilin::rt::g_peak_sets.load() == kEach,
          "the peaks are the largest noted by either thread");
}
}  // namespace

int main() {
    paths();
    arguments();
    toggles();
    pad_layouts();
    wrong_section();
    new_settings();
    saved_file();
    damaged_file();
    old_sound_defaults();
    profile_counters();
    std::puts(g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
