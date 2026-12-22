// On/off environment variables (QILIN_BOT, QILIN_HIDDEN, QILIN_HEADLESS, ...).
// Before, any value but one starting with 0 turned one on, so QILIN_BOT=false
// (left in a shell profile) started the bot, which then waited on standard
// input and hung the game.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>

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

// The variable, said once on standard error (and taken as off) when it is neither.
inline bool env_flag(const char* name) {
    const char* v = std::getenv(name);
    const std::optional<bool> on = flag_value(v);
    if (!on) std::fprintf(stderr, "qilin_run: %s=%s is neither on (1, true, yes, on) nor off (0, false, no, off): taken as off\n", name, v);
    return on.value_or(false);
}

}  // namespace qilin::rt
