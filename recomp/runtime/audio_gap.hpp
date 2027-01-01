#pragma once

// The edges of a gap in the sound (host.cpp). Where the device finds too little, the sound was cut off in the middle
// of a wave and nothing but zeros followed: the step is the crack heard, louder than the gap itself. GapTail lets the
// last sample die away instead, and Joint takes up the step where sound was left out. No SDL here:
// qilin_audio_clock_test checks both. Runtime code: no std::format.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace qilin::rt::host {

// Written by the game's thread (each block queued), read by the device's.
class GapTail {
public:
    static constexpr unsigned kFrames = 128;  // 4 ms at 32 kHz

    // The last frame of a block put in the queue.
    void queued(int16_t left, int16_t right) {
        last_.store(uint64_t(++blocks_) << 32 | uint32_t(uint16_t(left)) << 16 | uint16_t(right), std::memory_order_release);
    }
    // Another output: nothing has played on it.
    void restart() { last_.store(0, std::memory_order_release); }

    // The device's thread: it wants `frames` more than the queue has. The tail's next ones, at most `frames`, into
    // `out` (stereo); 0 once it has died away.
    unsigned fill(int16_t* out, unsigned frames) {
        const uint64_t last = last_.load(std::memory_order_acquire);
        if (last == 0) return 0;
        if (last != of_) of_ = last, at_ = 0;
        const unsigned n = std::min(frames, kFrames - at_);
        const float left = float(int16_t(uint16_t(last >> 16))), right = float(int16_t(uint16_t(last)));
        for (unsigned i = 0; i < n; ++i) {
            const float x = 1.0f - float(++at_) / float(kFrames), gain = x * x * (3.0f - 2.0f * x);  // (flat at both ends)
            out[2 * i] = int16_t(std::lrint(left * gain)), out[2 * i + 1] = int16_t(std::lrint(right * gain));
        }
        return n;
    }

private:
    std::atomic<uint64_t> last_{0};  // the block's number (never 0) above its last frame; 0: none
    uint32_t blocks_ = 0;            // the game's thread's
    uint64_t of_ = 0;                // the device's thread's: the block the tail is of
    unsigned at_ = 0;
};

// The same where silence is put in by the game's thread: its first frames go from the last ones played down to it.
inline void die_away(const int16_t (&last)[2], int16_t* silence, unsigned frames) {
    const unsigned n = std::min(frames, GapTail::kFrames);
    for (unsigned i = 0; i < n; ++i) {
        const float x = 1.0f - float(i + 1) / float(n), gain = x * x * (3.0f - 2.0f * x);
        for (unsigned c = 0; c < 2; ++c) silence[2 * i + c] = int16_t(std::lrint(float(last[c]) * gain));
    }
}

// Blocks were left out (a burst cut back): the next one goes on from the last sample heard, the difference
// dying away over its own length. The game's thread's.
class Joint {
public:
    void played(const int16_t* lr, unsigned frames) {
        if (frames) last_[0] = lr[2 * frames - 2], last_[1] = lr[2 * frames - 1];
    }
    const int16_t (&last() const)[2] { return last_; }
    void left_out() { due_ = true; }
    bool due() const { return due_; }
    void restart() { *this = {}; }
    void mend(int16_t* lr, unsigned frames) {
        if (!due_ || !frames) return;
        due_ = false;
        const float step[2] = {float(last_[0]) - float(lr[0]), float(last_[1]) - float(lr[1])};
        for (unsigned i = 0; i < frames; ++i) {
            const float x = 1.0f - float(i) / float(frames), part = x * x * (3.0f - 2.0f * x);
            for (unsigned c = 0; c < 2; ++c)
                lr[2 * i + c] = int16_t(std::lrint(std::clamp(float(lr[2 * i + c]) + step[c] * part, -32768.0f, 32767.0f)));
        }
    }

private:
    int16_t last_[2] = {};
    bool due_ = false;
};

}  // namespace qilin::rt::host
