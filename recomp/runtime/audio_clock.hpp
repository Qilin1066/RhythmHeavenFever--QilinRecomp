#pragma once

// The queue between the game's sound and the output (host.cpp's play_audio), as numbers: held at
// its target by the resampling ratio, filled after running dry, cut back after a burst. Here with
// no SDL so that qilin_audio_clock_test can run it against a simulated device: a change of the
// display's refresh (the game's clock locked to it, or let go), the game's blocks coming late and
// in bursts, and the device's clock off the computer's. Runtime code: no std::format.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "audio_queue_recovery.hpp"

namespace qilin::rt::host {

class AudioQueueClock {
public:
    static constexpr int kQueueBytesPerMs = 32000 * 4 / 1000;  // 32 kHz, 16-bit stereo
    // Audio more than this beyond the target (a burst after a stall: the periodic interrupts
    // catching up, a display mode switch) is dropped, counted, so the lag between the game and its
    // sound snaps back at once: a skip once is better than seconds of extra lag in a rhythm game
    // (the resampling takes about 6 s to drain 30 ms). The target or 10 ms, whichever is more (40
    // ms before: a burst of 48 ms took the average from 7 to 11).
    static constexpr int max_extra_bytes(int target) { return std::max(target, 10 * kQueueBytesPerMs); }

    // A block of `bytes` from the game, with `queued` bytes in the queue and the queue to be held
    // at `target`: the silence to queue first (0: none; after running dry or a higher target), or
    // -1 when the block is dropped. Past the cap (a burst after a stall) blocks are dropped until
    // the queue is back at the target, not just under the cap: stopping there kept up to twice
    // the target's lag, which the resampling took tens of seconds to take back.
    int before_block(int target, int queued, int bytes) {
        const int padding = recovery_.silence_needed(target, queued, bytes, primed_);
        if (queued > target + max_extra_bytes(target)) draining_ = true;
        else if (queued <= target) draining_ = false;
        return draining_ ? -1 : padding;
    }
    // The silence was queued: `queued` now holds it.
    void padded(int queued, int bytes) { depth_ = queued + bytes; }

    struct After {
        bool start = false;      // the queue reached the target for the first time: the device may play
        bool playing = false;    // the device plays: the block counts for the queue's statistics
        bool set_ratio = false;  // a new resampling ratio is due (ratio)
        double ratio = 1.0;
    };
    // The block was queued: `queued` holds it. `speed`: the game's clock against the host's
    // (timebase.cpp), which the game makes its sound by.
    After after_block(int queued, int target, double speed) {
        After a;
        recovery_.queued_block(target, queued);
        if (!primed_) {
            if (queued < target) return a;
            primed_ = true, depth_ = queued, frames_ = 0;
            a.start = true;
            return a;
        }
        a.playing = true;
        // The depth over about 200 ms (64 frames of 3 ms): the device takes the queue in its own
        // bursts, so one reading says little.
        depth_ += (queued - depth_) / 64.0;
        if (++frames_ < 16) return a;  // the ratio every 48 ms
        frames_ = 0;
        // Proportional: 10 ms too deep plays 1/3% faster at a 30 ms target, which takes it back in
        // about 3 s. The game's own speed is the base: its sound comes that much faster
        // or slower than the host's clock, by the display lock and its steering.
        const double error = (depth_ - target) / target;
        // And the device's own clock, learnt from what the error leaves: a few in ten thousand on most,
        // a few in a thousand on some (a Bluetooth headset, a USB dock, a laptop's sound on its charger).
        // By the error alone such a device held the queue a third short, or long, for good: at a short
        // latency it ran dry again and again. Learnt slowly (about six of the queue's own time
        // constants), and not while the whole correction is at its limit.
        const double by_error = error * 0.01, whole = by_error + device_;
        if (std::abs(whole) < kMost) device_ = std::clamp(device_ + error * kLearn * kQueueBytesPerMs / target, -kMostDevice, kMostDevice);
        a.set_ratio = true;
        a.ratio = speed * (1.0 + std::clamp(by_error + device_, -kMost, kMost));
        return a;
    }

    bool primed() const { return primed_; }
    double depth() const { return depth_; }
    double device_clock() const { return device_; }  // how much faster than the host's it plays, as learnt (0.001: 0.1%)

private:
    static constexpr double kMost = 0.005, kMostDevice = 0.004;
    static constexpr double kLearn = 48.0 * 0.01 * 0.01 / 5.0;  // each 48 ms, over the target in ms: near critical damping
    double device_ = 0;
    bool primed_ = false;    // the device is playing (the queue reached the target once)
    bool draining_ = false;  // went past the cap: frames dropped until the queue is back at the target
    double depth_ = 0;       // the queue's depth, smoothed (bytes)
    unsigned frames_ = 0;    // since the ratio was last set
    AudioQueueRecovery recovery_;
};

}  // namespace qilin::rt::host
