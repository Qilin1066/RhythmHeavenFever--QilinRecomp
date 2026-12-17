// The console's settings, as the game reads them through SC (the system
// configuration) and VI. On a Wii they are the owner's system settings; here
// they come from the settings file's [console] section (settings.hpp). Compare with Dolphin only with the same settings
// on both sides: they decide 50 or 60 Hz and the video mode.
// Runtime code: no std::format.
#pragma once

#include <cstdint>

#include "settings.hpp"

namespace qilin::rt {

// The console the running build is for (builds.hpp's video, default_language
// and languages), which qilin_run sets from main.dol's description before the
// game starts. Until then (the tests), a PAL Wii's.
struct ConsoleRegion {
    bool ntsc = false;              // an NTSC console (60 Hz, VI's NTSC format); else PAL (50 Hz or EuRGB60)
    uint8_t default_language = 1;   // SC's code: for a settings language the region's consoles don't offer
    uint8_t languages = 0x7E;       // SC's codes the region's consoles offer, one bit each (PAL: 1-6)
};
inline ConsoleRegion g_console_region;

struct ConsoleSettings {
    bool progressive = true;  // 480p, if the "cable" allows it (VIGetDTVStatus)
    bool component = true;    // a cable that can carry 480p
    bool ntsc = false;        // an NTSC console: always 60 Hz, never EuRGB60
    bool eurgb60 = true;      // a PAL console at 60 Hz (otherwise 50 Hz)
    bool widescreen = true;   // 16:9 (otherwise 4:3)
    // SC's language codes: 1 English, 2 German, 3 French, 4 Spanish,
    // 5 Italian, 6 Dutch (settings.hpp). The PAL disc has English, French,
    // German, Italian and Spanish.
    uint8_t language = 1;
    uint8_t sound_mode = 1;  // 0 mono, 1 stereo, 2 surround
    // The Wii Remote pointer: the sensor bar's place and its sensitivity (1-5).
    bool sensor_bar_above = false;
    uint8_t dpd_sensitivity = 3;

    // The field rate is 60 Hz (NTSC timing), not PAL's 50.
    bool sixty_hz() const { return ntsc || eurgb60; }
};

// From the settings file's [console] section (settings.hpp).
inline const ConsoleSettings& console() {
    static const ConsoleSettings s = [] {
        const Settings& f = settings();
        ConsoleSettings c;
        const ConsoleRegion& r = g_console_region;
        c.ntsc = r.ntsc;
        c.progressive = f.progressive, c.eurgb60 = !r.ntsc && f.sixty_hz, c.widescreen = f.widescreen;
        // A language the region's consoles can't be set to (German on an
        // American Wii) reads as the region's default: the settings file is
        // shared by every region.
        c.language = f.language < 8 && (r.languages >> f.language & 1u) ? f.language : r.default_language;
        c.sound_mode = f.sound_mode;
        c.sensor_bar_above = f.sensor_bar_above, c.dpd_sensitivity = f.dpd_sensitivity;
        return c;
    }();
    return s;
}

}  // namespace qilin::rt
