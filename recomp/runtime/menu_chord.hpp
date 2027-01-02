// A controller's Back and Start, pressed together, open the settings menu; each alone is a button of the Wii Remote's
// (- and +, unless the player set others). Fingers never land at once: the first of the two went to the game before the
// second said what was meant, and + is the game's own pause, in the middle of a song.
//
// So the first waits: for its partner (then neither is the game's), for its own release (then it was a tap, and the game
// gets it) or for kWaitMs (then it is held). Only where nothing else than +, - and Home hangs on it: a button the game
// judges by the moment of its press never waits, whatever the player has put there (`waits`, the caller's).
//
// No SDL here (qilin_host_rules_test). Runtime code: no std::format.
#pragma once

#include <cstdint>

namespace qilin::rt {

class MenuChord {
public:
    static constexpr uint64_t kWaitMs = 250;

    // Of Back and Start (one bit each), `bit` went down. Whether it is held back: its tap comes later, or never.
    bool down(uint32_t bit, uint32_t waits, uint64_t now) {
        if (held_ & bit) return ((waiting_ | chord_) & bit) != 0;  // (its state was seen before its event)
        if (held_ & ~bit) chord_ |= (bit | waiting_) & waits, waiting_ = 0;  // the partner is down: the menu's
        held_ |= bit;
        if (chord_ & bit) return true;
        if (!(waits & bit)) return false;
        waiting_ = bit, since_ = now;
        return true;
    }
    // `held`: which of the two are down now. What the game sees of them; a tap that waited goes to take_taps().
    uint32_t held(uint32_t held, uint32_t waits, uint64_t now) {
        for (uint32_t fresh = held & ~held_; fresh; fresh &= fresh - 1) down(fresh & (~fresh + 1), waits, now);
        if (waiting_ && !(held & waiting_)) taps_ |= waiting_, waiting_ = 0;
        if (waiting_ && now - since_ >= kWaitMs) taps_ |= waiting_, waiting_ = 0;
        chord_ &= held, held_ = held;
        return held & ~(waiting_ | chord_);
    }
    uint32_t take_taps() {
        const uint32_t taps = taps_;
        taps_ = 0;
        return taps;
    }
    bool waiting() const { return waiting_ != 0; }
    // The menu opened or closed: what is down is no press of the game's until it is let go (the caller's rule).
    void clear() { held_ = waiting_ = chord_ = taps_ = 0; }

private:
    uint32_t held_ = 0, waiting_ = 0, chord_ = 0, taps_ = 0;
    uint64_t since_ = 0;
};

}  // namespace qilin::rt
