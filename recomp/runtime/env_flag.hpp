// On/off environment variables (QILIN_BOT, QILIN_HIDDEN, QILIN_HEADLESS, ...).
// Before, any value but one starting with 0 turned one on, so QILIN_BOT=false
// (left in a shell profile) started the bot, which then waited on standard
// input and hung the game.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace qilin::rt {

// What a value says: on (1, true, yes, on, or any other whole number but 0),
// off (unset, empty, 0, false, no, off), or nothing for anything else.
inline std::optional<bool> flag_value(const char* v) {
    if (!v || !*v) return false;
    std::string w;
    for (const char* p = v; *p; ++p) w += static_cast<char>(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
    while (!w.empty() && (w.back() == ' ' || w.back() == '\t' || w.back() == '\r' || w.back() == '\n')) w.pop_back();
    // Spaces before the word too (QILIN_HEADLESS=" true", as a quoted shell line leaves it): it was
    // said to be neither and taken as off.
    const size_t first = w.find_first_not_of(" \t\r\n");
    w.erase(0, first == std::string::npos ? w.size() : first);
    if (w.empty() || w == "false" || w == "no" || w == "off") return false;
    if (w == "true" || w == "yes" || w == "on") return true;
    char* end = nullptr;
    const long n = std::strtol(w.c_str(), &end, 10);
    if (end != w.c_str() && *end == '\0') return n != 0;
    return std::nullopt;
}

// A list of times in seconds, comma-separated ("2.5, 10,30"), as milliseconds in order of time
// (QILIN_MENU_TOGGLE's): false, and `ms` empty, for anything else (a word, a negative, infinite
// or NaN time, nothing between two commas). Listed out of order, a time waited for the one
// before it in the list: they are taken in order of time.
inline bool seconds_list(const char* v, std::vector<uint64_t>& ms) {
    ms.clear();
    if (!v) return true;
    for (const char* p = v; *p;) {
        char* end = nullptr;
        const double s = std::strtod(p, &end);
        while (end != p && (*end == ' ' || *end == '\t')) ++end;
        if (end == p || !(s >= 0 && s < 1e7) || (*end && *end != ',')) {
            ms.clear();
            return false;
        }
        ms.push_back(static_cast<uint64_t>(s * 1000));
        p = *end == ',' ? end + 1 : end;
    }
    std::sort(ms.begin(), ms.end());
    return true;
}

// The variable, said once on standard error (and taken as off) when it is neither. Once a run,
// not once a read: QILIN_HIDDEN is read in three places (the window, the data folder's lock, a
// stop's box), and a value it doesn't take was said three times.
inline bool env_flag(const char* name) {
    const char* v = std::getenv(name);
    const std::optional<bool> on = flag_value(v);
    if (!on) {
        static std::mutex lock;
        static std::set<std::string> said;
        std::lock_guard held(lock);
        if (said.insert(name).second)
            std::fprintf(stderr, "qilin_run: %s=%s is neither on (1, true, yes, on) nor off (0, false, no, off): taken as off\n", name, v);
    }
    return on.value_or(false);
}

}  // namespace qilin::rt
