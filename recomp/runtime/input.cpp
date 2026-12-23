// Input sources for the Wii Remote (input.hpp): the keyboard when there is a
// window (host.cpp), and QILIN_INPUT, a script of button presses for
// headless and repeatable runs, and the lockstep bot (bot.hpp); all add up. E.g.
//
//   QILIN_INPUT=A@5,A@8.5,B+A@12:0.3
//
// presses A 5 s and 8.5 s after the runtime starts, then B and A together
// at 12 s for 0.3 s. A press lasts 0.1 s unless given. Buttons: A B 1 2
// PLUS MINUS HOME UP DOWN LEFT RIGHT. Presses are Wii Remote 1's unless the
// buttons start with the remote's number and a colon: 2:A@20 is player
// two's A at 20 s, that remote joining with its first press (Dual Play's
// second player coming in late), which only wakes it as on a console:
// 2:A@20,2:A@21 is player two joining, then pressing A. A malformed script stops the runtime at
// start. Runtime code: no std::format.
#include "input.hpp"
#include "script_timing.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include "bot.hpp"
#include "guest.hpp"
#include "host.hpp"
#include "settings.hpp"

namespace qilin::rt {

namespace {

uint16_t button(std::string_view name) {
    struct Name {
        std::string_view name;
        uint16_t bit;
    };
    static constexpr Name names[] = {{"A", kButtonA},       {"B", kButtonB},       {"1", kButton1},
                                     {"2", kButton2},       {"PLUS", kButtonPlus}, {"MINUS", kButtonMinus},
                                     {"HOME", kButtonHome}, {"UP", kButtonUp},     {"DOWN", kButtonDown},
                                     {"LEFT", kButtonLeft}, {"RIGHT", kButtonRight}};
    // In either case (a@5 is A at 5 s: it stopped the runtime as a malformed script).
    const auto same = [](std::string_view a, std::string_view b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i)
            if ((a[i] >= 'a' && a[i] <= 'z' ? char(a[i] - 32) : a[i]) != b[i]) return false;
        return true;
    };
    for (const Name& n : names)
        if (same(name, n.name)) return n.bit;
    return 0;
}

// Without the spaces and tabs around it: "A@5, B@8", as a list is often written, stopped the
// runtime at " B@8".
std::string_view trim(std::string_view s) {
    const size_t first = s.find_first_not_of(" \t");
    if (first == std::string_view::npos) return {};
    return s.substr(first, s.find_last_not_of(" \t") - first + 1);
}

// The parts of `s` between commas (or pluses), empty ones included.
template <class F>
void split(std::string_view s, char sep, F&& part) {
    for (size_t i = 0;;) {
        const size_t j = s.find(sep, i);
        part(s.substr(i, j == std::string_view::npos ? std::string_view::npos : j - i));
        if (j == std::string_view::npos) return;
        i = j + 1;
    }
}

constexpr unsigned kChannels = host::kRemoteChannels;
// Presses that were over this long before the first report (a report's time) are dropped there.
constexpr double kReportSeconds = 1.0 / 200;

struct Script {
    bool parsed = false, present = false;
    std::vector<ScriptedPress> presses;
    std::vector<bool> reported;  // by press: a remote report has seen it begin (input_taps)
    bool taken[kChannels] = {};   // a report has taken this remote's taps before
    bool joined[kChannels] = {};  // a press on this remote has begun
} g_script;

// Press times count from the runtime's start: this initialiser runs before main.
const uint64_t g_start = time_base();

void load() {
    if (g_script.parsed) return;
    g_script.parsed = true;
    const char* v = std::getenv("QILIN_INPUT");
    if (!v || !*v) return;
    std::string bad;
    if (!parse_input_script(v, g_script.presses, bad)) {
        std::fprintf(stderr, "qilin_run: QILIN_INPUT: can't read \"%s\" (BUTTON[+BUTTON]@SECONDS[:DURATION])\n", bad.c_str());
        std::fflush(stderr);
        std::_Exit(2);
    }
    g_script.present = true;
    g_script.reported.assign(g_script.presses.size(), false);
}

double seconds_since_start() { return double(time_base() - g_start) / double(kTimeBaseHz); }

}  // namespace

bool parse_input_script(std::string_view script, std::vector<ScriptedPress>& out, std::string& bad) {
    std::vector<ScriptedPress> parsed;
    bool ok = true;
    split(script, ',', [&](std::string_view whole) {
        const std::string_view part = trim(whole);
        if (!ok || part.empty()) return;
        const size_t at = part.find('@');
        uint16_t buttons = 0;
        std::string_view names = at == std::string_view::npos ? std::string_view{} : part.substr(0, at);
        unsigned channel = 0;
        if (const size_t colon = names.find(':'); colon != std::string_view::npos) {
            // The remote's number, 1-4, and then the buttons.
            const bool remote = colon == 1 && names[0] >= '1' && names[0] <= char('0' + kChannels);
            channel = remote ? unsigned(names[0] - '1') : 0;
            names = remote ? names.substr(2) : std::string_view{};
        }
        if (at != std::string_view::npos)
            split(names, '+', [&](std::string_view name) {
                const uint16_t b = button(trim(name));
                buttons = b && buttons != 0xFFFF ? uint16_t(buttons | b) : 0xFFFF;  // 0xFFFF: a name that isn't a button
            });
        const std::string when(at == std::string_view::npos ? std::string_view{} : part.substr(at + 1));
        // Each number must be there (strtod consuming something) and finite.
        bool numbers = !when.empty();
        char* end = nullptr;
        const double seconds = numbers ? std::strtod(when.c_str(), &end) : -1;
        numbers = numbers && end != when.c_str();
        double duration = 0.1;
        if (numbers && *end == ':') {
            const char* d = end + 1;
            duration = std::strtod(d, &end);
            numbers = end != d;
        }
        if (at == std::string_view::npos || buttons == 0 || buttons == 0xFFFF || !numbers ||
            end != when.data() + when.size() || !qilin::input::valid_press_interval(seconds, duration)) {
            ok = false;
            bad = part;
            return;
        }
        parsed.push_back({seconds, seconds + duration, buttons, channel});
    });
    if (!ok) return false;
    out = std::move(parsed);
    bad.clear();
    return true;
}

bool input_source() {
    load();
    return g_script.present || host::windowed() || bot::active();
}

unsigned keyboard_channel() { return settings().keyboard_remote == 2 ? 1u : 0u; }

bool input_present(unsigned channel) {
    if (channel == 0) return input_source();
    if (channel >= kChannels) return false;
    if (host::controller_connected(channel) || (host::windowed() && channel == keyboard_channel())) return true;
    load();
    return g_script.joined[channel] || bot::joined(channel);
}

uint16_t input_buttons(unsigned channel) {
    if (channel >= kChannels) return 0;
    uint16_t held = host::windowed() ? host::controller_buttons(channel) : 0;
    if (host::windowed() && channel == keyboard_channel()) held |= host::keyboard_buttons();
    load();
    held |= bot::buttons(channel);
    if (g_script.presses.empty()) return held;
    const double now = seconds_since_start();
    for (const ScriptedPress& p : g_script.presses)
        if (p.channel == channel && now >= p.from && now < p.to) held |= p.buttons;
    return held;
}

uint16_t input_taps(unsigned channel) {
    if (channel >= kChannels) return 0;
    load();
    uint16_t taps = bot::take_taps(channel);
    // The first report comes a moment after WPADInit, which the game may reach seconds into the
    // run: the presses that were over by then had no remote to see them, and all came at once in
    // that report (A@1,B@2 with the remote up at 3 s was A and B together at 3 s).
    const bool first = !g_script.taken[channel];
    g_script.taken[channel] = true;
    if (g_script.presses.empty()) return taps;
    const double now = seconds_since_start();
    for (size_t i = 0; i < g_script.presses.size(); ++i) {
        const ScriptedPress& p = g_script.presses[i];
        if (p.channel != channel || g_script.reported[i] || now < p.from) continue;
        g_script.reported[i] = true;
        g_script.joined[channel] = true;
        if (first && now - p.to >= kReportSeconds) continue;
        taps |= p.buttons;
    }
    return taps;
}

}  // namespace qilin::rt
