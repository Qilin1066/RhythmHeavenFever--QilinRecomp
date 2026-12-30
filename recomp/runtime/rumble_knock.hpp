// A rumble the game switched on and off again before the main loop looked: played for a short knock.
#pragma once

#include <atomic>
#include <cstdint>

namespace qilin::rt {

struct RumbleKnock {
    static constexpr uint64_t kMs = 40;
    std::atomic<bool> begun{false};  // switched on since next() last looked (the game's thread sets it)
    uint64_t until = 0;              // the main thread's, in its milliseconds: a missed knock plays until then

    // The main thread, at each look, whether or not a controller is there to play it: one kept for later buzzed in the
    // hands of whoever connected a controller minutes after. (One seen while on isn't played again.)
    void next(bool held, uint64_t now) {
        if (begun.exchange(false) && !held) until = now + kMs;
    }
    bool playing(bool held, uint64_t now) const { return !held && now < until; }
};

}  // namespace qilin::rt
