// The host's steady clock without the stretches no thread of the game saw (timebase.cpp): the
// computer asleep (Windows' steady clock counts on through sleep), the process stopped in a
// debugger. The game's idle loop, its retraces and its sound read the clock many times a second,
// so when one read follows the last by more than kGap nothing ran in between, and the clock goes
// on from the last read. Without that the game's own clock leapt by hours when the computer woke:
// alarms and retraces came due by the thousand, and whatever timed itself by it saw one enormous
// frame. Shorter stalls stay in the clock, as they would on the console.
//
// Most reads take no lock: only one a millisecond after the last published reading does, and it
// reads the offset again under the lock, so a reader that was held up while another found a gap
// can't publish the time from before it. Header only: its test needs no game.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>

namespace qilin::rt {

class HostGap {
public:
    static constexpr uint64_t kNote = 1'000'000;     // 1 ms: how stale seen_ may be
    static constexpr uint64_t kGap = 2'000'000'000;  // 2 s without a read

    // The clock at `now()` (ns), its gaps left out. `gap`: what this read left out (0: nothing).
    template <class Now>
    uint64_t read(Now now, uint64_t& gap) {
        gap = 0;
        const uint64_t offset = offset_.load(std::memory_order_acquire);
        const uint64_t host = now(), t = host - offset, seen = seen_.load(std::memory_order_acquire);
        if (t < seen + kNote) return std::max(t, seen);
        const std::lock_guard hold(lock_);
        const uint64_t last = seen_.load(std::memory_order_relaxed);
        uint64_t at = std::max(host - offset_.load(std::memory_order_relaxed), last);
        if (last && at - last >= kGap) {  // (the first reading follows none)
            gap = at - (last + kNote);
            at = last + kNote;
            offset_.store(host - at, std::memory_order_release);
        }
        seen_.store(at, std::memory_order_release);
        return at;
    }

private:
    std::atomic<uint64_t> offset_{0};  // what has been left out so far
    std::atomic<uint64_t> seen_{0};    // the newest reading, to within kNote
    std::mutex lock_;
};

}  // namespace qilin::rt
