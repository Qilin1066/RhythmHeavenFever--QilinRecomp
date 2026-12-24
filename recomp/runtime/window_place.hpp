// Where the window goes at the start, as the settings kept it, and the names of devices that share
// one (host.cpp, menu.cpp). Header only, without SDL: tested without a window.
#pragma once

#include <algorithm>
#include <string>
#include <vector>

namespace qilin::rt {

struct Area {
    int x = 0, y = 0, w = 0, h = 0;
    bool has(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

// Whether a window kept at that place can be opened there: a display still shows its top left corner
// (the title bar a player drags it by) and its middle. Not on a display unplugged since.
inline bool place_on_screen(const Area& window, const std::vector<Area>& displays) {
    const auto shown = [&](int x, int y) { return std::any_of(displays.begin(), displays.end(), [&](const Area& d) { return d.has(x, y); }); };
    return shown(window.x, window.y) && shown(window.x + window.w / 2, window.y + window.h / 2);
}

// Two devices of one name (two of the same headset) are listed apart as "Name", "Name (2)", ...:
// each name as the settings keep it, in the system's order. The first keeps its plain name, so
// settings written before still name it.
inline std::vector<std::string> numbered_names(const std::vector<std::string>& names) {
    std::vector<std::string> out;
    for (size_t i = 0; i < names.size(); ++i) {
        const auto before = std::count(names.begin(), names.begin() + std::ptrdiff_t(i), names[i]);
        out.push_back(before ? names[i] + " (" + std::to_string(before + 1) + ")" : names[i]);
    }
    return out;
}

}  // namespace qilin::rt
