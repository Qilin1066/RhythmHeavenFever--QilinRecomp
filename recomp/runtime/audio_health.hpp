#pragma once

// What the sound output does about, and says of, a queue that runs dry (host.cpp): the crackling a
// player hears when the game's sound comes late, the device's reads come late, or neither does and
// the noise isn't the program's at all (a charger's hum, a driver). No SDL here: qilin_tests checks it.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

namespace qilin::rt::host {

// More sound queued ahead while the set latency proves too short. A queue held at 10 ms (or 55) that
// keeps running dry, because the system wakes the threads later than it did (a power plan's change, a
// laptop put on its charger), crackled for as long as that lasted; the player had to find the
// latency setting. Three dry moments within ten seconds add 10 ms, at most 40, and one within three
// seconds of that 10 ms more at once (the step wasn't enough: each was three more cracks heard); a minute without one
// takes 10 ms off again, and longer each time that proves too soon. The queue follows by its
// resampling, or at the dry moment by the silence that is put there anyway.
class AudioCushion {
public:
    static constexpr int kStepMs = 10, kMostMs = 40;
    static constexpr uint64_t kWindowMs = 10'000, kCalmMs = 60'000, kLongestCalmMs = 16 * kCalmMs, kTooLittleMs = 3'000;
    // The game's sound this late is a stall (a load, a window being moved): no cushion covers it.
    static constexpr double kStallMs = 150;

    // The queue ran dry at `now`, the game's sound having come `waited_ms` after the block before.
    // True: the cushion grew.
    bool dry(uint64_t now, double waited_ms) {
        if (waited_ms > kStallMs) return false;
        calm_since_ = now;
        const uint64_t third = at_[1];  // (the dry moment two before this one; +1 as kept)
        at_ = {now + 1, at_[0]};
        const bool too_little = grew_at_ != 0 && now + 1 - grew_at_ <= kTooLittleMs;
        if (ms_ >= kMostMs || (!too_little && (third == 0 || now + 1 - third > kWindowMs))) return false;
        ms_ += kStepMs;
        grew_at_ = now + 1;
        at_ = {};
        if (shrunk_) calm_ = std::min(2 * calm_, kLongestCalmMs), shrunk_ = false;
        return true;
    }
    int ms(uint64_t now) {
        if (ms_ > 0 && now - calm_since_ >= calm_) ms_ -= kStepMs, calm_since_ = now, shrunk_ = true;
        return ms_;
    }

private:
    int ms_ = 0;
    bool shrunk_ = false;
    uint64_t calm_ = kCalmMs, calm_since_ = 0;
    uint64_t grew_at_ = 0;  // plus 1 (0: never)
    std::array<uint64_t, 2> at_{};  // the last two dry moments, plus 1 (0: none)
};

// How the sound is going, for the log: how late the game's blocks and the device's reads come, and
// how often a read found too little. The game's thread, the device's and the main one share it.
class SoundWatch {
public:
    struct Seen {
        uint32_t reads = 0, short_reads = 0;       // the device's reads; those that found too little
        double game_wait_ms = 0, device_wait_ms = 0;  // the longest between two blocks, two reads
        void add(const Seen& s) {
            reads += s.reads, short_reads += s.short_reads;
            game_wait_ms = std::max(game_wait_ms, s.game_wait_ms), device_wait_ms = std::max(device_wait_ms, s.device_wait_ms);
        }
    };

    // The game made a block: the ms since the one before, or -1 if there is none to measure from (a
    // new output, the game paused).
    double game_block(uint64_t now_ns) { return since(last_block_, now_ns, game_wait_); }
    void device_read(uint64_t now_ns, bool too_little) {
        since(last_read_, now_ns, device_wait_);
        // (Nothing made since the pause or the opening: the queue is empty by right.)
        const bool short_read = too_little && last_block_.load(std::memory_order_relaxed);
        // Keep the read and its short-read flag in the same snapshot, even during a device callback.
        reads_.fetch_add((uint64_t{1} << 32) | uint64_t(short_read), std::memory_order_relaxed);
    }
    // A new output, or the game stands still: the waits are measured afresh.
    void restart() {
        last_block_.store(0, std::memory_order_relaxed);
        last_read_.store(0, std::memory_order_relaxed);
    }
    // What was seen since the last call.
    Seen take() {
        Seen s;
        const uint64_t reads = reads_.exchange(0, std::memory_order_relaxed);
        s.reads = uint32_t(reads >> 32);
        s.short_reads = uint32_t(reads);
        s.game_wait_ms = double(game_wait_.exchange(0, std::memory_order_relaxed)) / 1e6;
        s.device_wait_ms = double(device_wait_.exchange(0, std::memory_order_relaxed)) / 1e6;
        return s;
    }

private:
    static double since(std::atomic<uint64_t>& last, uint64_t now, std::atomic<uint64_t>& longest) {
        const uint64_t before = last.exchange(now, std::memory_order_relaxed);
        if (before == 0 || now < before) return -1;
        const uint64_t wait = now - before;
        uint64_t most = longest.load(std::memory_order_relaxed);
        while (wait > most && !longest.compare_exchange_weak(most, wait, std::memory_order_relaxed)) {
        }
        return double(wait) / 1e6;
    }
    std::atomic<uint64_t> last_block_{0}, last_read_{0}, game_wait_{0}, device_wait_{0};
    std::atomic<uint64_t> reads_{0};
};

class SoundFollowup {
public:
    explicit SoundFollowup(const char* change) : change_(change) {}

    void start(uint64_t now) {
        deadline_ = now + 30'000;
        seen_ = {};
    }
    void add(const SoundWatch::Seen& seen) {
        if (deadline_) seen_.add(seen);
    }
    bool due(uint64_t now) const { return deadline_ && now >= deadline_; }
    SoundWatch::Seen finish() {
        deadline_ = 0;
        return seen_;
    }
    const char* change() const { return change_; }

private:
    const char* change_;
    uint64_t deadline_ = 0;
    SoundWatch::Seen seen_;
};

}  // namespace qilin::rt::host
