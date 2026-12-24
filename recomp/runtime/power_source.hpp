#pragma once

// Whether a laptop runs on its battery or its charger, for the log (host.cpp): Windows and Linux.
// Quick, and safe on any thread, as SDL_GetPowerInfo isn't. Runtime code: no std::format.
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#endif

namespace qilin::rt::host {

enum class PowerSource { unknown, battery, charger };  // unknown: a desktop, or the system doesn't say

inline PowerSource power_source() {
#if defined(_WIN32)
    SYSTEM_POWER_STATUS s{};
    constexpr BYTE kNoBattery = 128;
    if (!GetSystemPowerStatus(&s) || (s.BatteryFlag & kNoBattery)) return PowerSource::unknown;
    return s.ACLineStatus == 0 ? PowerSource::battery : s.ACLineStatus == 1 ? PowerSource::charger : PowerSource::unknown;
#elif defined(__linux__) && !defined(__ANDROID__)
    // The kernel's supplies: a system battery (a controller's or a mouse's has the scope Device),
    // and the mains or USB supplies that are online.
    std::error_code ec;
    bool battery = false, online = false;
    const auto word = [](const std::filesystem::path& file) {
        std::ifstream in(file);
        std::string w;
        in >> w;
        return w;
    };
    std::filesystem::directory_iterator it("/sys/class/power_supply", ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        const std::filesystem::path& p = it->path();
        if (word(p / "scope") == "Device") continue;
        if (word(p / "type") == "Battery") battery = true;
        else if (word(p / "online") == "1") online = true;
    }
    return !battery ? PowerSource::unknown : online ? PowerSource::charger : PowerSource::battery;
#else
    return PowerSource::unknown;
#endif
}

}  // namespace qilin::rt::host
