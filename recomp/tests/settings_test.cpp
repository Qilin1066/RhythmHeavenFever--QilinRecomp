// The host side's own parsing and conversions, without a window: file names between UTF-8 and
// the system's (path.hpp, which never throws), Windows' quoted arguments (command_line.hpp), the
// menu's scripted toggle times (env_flag.hpp), which pads choose with the east button in the
// settings menu and a setting written under the wrong section (settings.hpp), and the profile's
// counters noted from two threads at once.
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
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
    profile_counters();
    std::puts(g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
