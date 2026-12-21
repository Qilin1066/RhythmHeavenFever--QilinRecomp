#pragma once

#include <algorithm>
#include <utility>

namespace qilin::rt::host {

// All depths are in bytes of input audio, including the block about to be queued.
class AudioQueueRecovery {
public:
    int silence_needed(int target, int queued, int incoming, bool playing) {
        const bool target_grew = target > std::exchange(previous_target_, target);
        return playing && (target_grew || queued == 0) ? std::max(0, target - queued - incoming) : 0;
    }

private:
    int previous_target_ = 0;
};

}  // namespace qilin::rt::host
