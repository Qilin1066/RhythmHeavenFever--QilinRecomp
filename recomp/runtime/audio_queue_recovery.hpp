#pragma once

#include <algorithm>
#include <utility>

namespace qilin::rt::host {

// All depths are in bytes of input audio, including the block about to be queued.
class AudioQueueRecovery {
public:
    // What a resampling SDL audio stream holds when its device has drained it: SDL keeps the
    // last few input frames back as its resampler's right-hand padding (at most 7 in SDL 3.4,
    // RESAMPLER_MAX_PADDING_FRAMES) until more input comes, so its queue never reads 0 once
    // the device's rate or the frequency ratio differs from the input's, which is always here
    // (32 kHz in, a ratio steered every 48 ms). 16 frames of 16-bit stereo: nothing the device
    // can take. Before, a dry queue was only one that read exactly 0, which never happened, so
    // the refill below never ran after an underrun: the queue was left near empty, every
    // device period short of samples (crackling), until the 0.5% ratio rebuilt it, 11 s for a
    // 55 ms target.
    static constexpr int kDryBytes = 16 * 4;
    static constexpr bool dry(int queued) { return queued <= kDryBytes; }

    int silence_needed(int target, int queued, int incoming, bool playing) {
        const bool target_grew = target > std::exchange(previous_target_, target);
        if (!playing) {
            refilling_ = false;
            return 0;
        }
        if (target_grew || dry(queued)) refilling_ = true;
        queued_block(target, queued);
        return refilling_ ? std::max(0, target - queued - incoming) : 0;
    }

    // An attempted refill can fail or be split into several writes. Keep trying until the queue reaches its target.
    void queued_block(int target, int queued) {
        if (queued >= target) refilling_ = false;
    }

private:
    int previous_target_ = 0;
    bool refilling_ = false;
};

}  // namespace qilin::rt::host
