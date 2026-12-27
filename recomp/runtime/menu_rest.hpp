// How often the open settings menu is drawn: at the screen's rate while the player does something in it, and a few times
// a second while nothing changes (the game is paused under it: drawing the same picture 60 to 240 times a second kept
// the graphics card and a laptop's fan busy for nothing). Every input wakes it at once. Tested in
// recomp/tests/sound_picture_test.cpp. Runtime code: no std::format.
#pragma once

#include <cstdint>

namespace qilin::rt {

class MenuRest {
public:
    static constexpr uint64_t kAwakeMs = 800;  // (past the wait before a held key repeats)
    static constexpr uint64_t kRestMs = 250;   // between two pictures at rest
    void stir(uint64_t now) { awake_until_ = now + kAwakeMs; }
    bool resting(uint64_t now) const { return now >= awake_until_; }
    // Whether to draw now. `held`: something is in use without an event for it (a stick held over, a slider, a
    // countdown on show).
    bool draw(uint64_t now, bool held) {
        if (held) stir(now);
        if (resting(now) && now - drawn_ < kRestMs) return false;
        drawn_ = now;
        return true;
    }

private:
    uint64_t awake_until_ = 0, drawn_ = 0;
};

}  // namespace qilin::rt
