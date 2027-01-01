// "Test your timing" on the menu's Sound page: a steady beat, made and handed on in blocks as the game's sound is
// (96 frames at 32 kHz every 3 ms, through host::play_audio), and the presses the player makes to it. What it tells
// is how long after the game's beat a press arrives: the sound's whole way to the ear (the queue, the device, a
// wireless link nothing reports), the controller's way back, and the player. The same sum the game judges.
// Header only, without SDL: the unit tests run the sums. Runtime code: no std::format.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace qilin::rt {

// The presses against the beat. Any thread.
class BeatJudge {
public:
    static constexpr int64_t kBeatNs = 600'000'000;  // 100 a minute
    static constexpr size_t kMost = 32;              // the presses kept, the last ones

    struct Result {
        unsigned presses = 0;
        double last_ms = 0;    // after the beat (before: negative)
        double middle_ms = 0;  // the median
        double spread_ms = 0;  // half of the presses lie within this of it
    };

    void restart() {
        std::lock_guard l(lock_);
        beat_ = 0, offsets_.clear();
    }
    // A beat handed to the sound output at `ns`.
    void beat(int64_t ns) {
        std::lock_guard l(lock_);
        beat_ = ns;
    }
    // A press at `ns`: taken to the nearest beat. A very late sound (wireless headphones) is still told from an early
    // press: a quarter of the beat early at most, three quarters late. False before the first beat.
    bool press(int64_t ns) {
        std::lock_guard l(lock_);
        if (!beat_) return false;
        int64_t off = (ns - beat_) % kBeatNs;
        if (off < 0) off += kBeatNs;
        if (off >= kBeatNs * 3 / 4) off -= kBeatNs;
        if (offsets_.size() == kMost) offsets_.erase(offsets_.begin());
        offsets_.push_back(double(off) / 1e6);
        return true;
    }
    Result result() const {
        std::lock_guard l(lock_);
        Result r;
        r.presses = unsigned(offsets_.size());
        if (offsets_.empty()) return r;
        r.last_ms = offsets_.back();
        r.middle_ms = median(offsets_);
        std::vector<double> away;
        for (const double o : offsets_) away.push_back(std::abs(o - r.middle_ms));
        r.spread_ms = median(std::move(away));
        return r;
    }

private:
    static double median(std::vector<double> v) {
        std::sort(v.begin(), v.end());
        const size_t n = v.size();
        return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
    }
    mutable std::mutex lock_;
    int64_t beat_ = 0;
    std::vector<double> offsets_;
};

// The beat's sound on a thread of its own, while the game is parked (it makes no sound then).
class BeatTest {
public:
    static constexpr uint32_t kRate = 32000, kFrames = 96;
    using Play = void (*)(const int16_t*, uint32_t);
    using Now = uint64_t (*)();

    ~BeatTest() { stop(); }
    bool on() const { return thread_.joinable(); }
    void start(Play play, Now now) {
        if (on()) return;
        judge_.restart();
        end_.store(false);
        try {
            thread_ = std::thread([this, play, now] { run(play, now); });
        } catch (const std::exception&) {  // (no thread to be had: no test)
        }
    }
    void stop() {
        if (!on()) return;
        end_.store(true);
        thread_.join();
    }
    BeatJudge& judge() { return judge_; }

    // The click's sample `at` frames after its start: a short woodblock, 0 once it is over.
    static int16_t click(uint32_t at) {
        if (at >= kRate / 20) return 0;
        const double t = double(at) / kRate;
        return int16_t(std::lround(12000.0 * std::min(1.0, t * 2000.0) * std::exp(-t * 120.0) * std::sin(2 * 3.14159265358979 * 1200.0 * t)));
    }

private:
    void run(Play play, Now now) {
        constexpr uint32_t kBeatFrames = uint32_t(uint64_t(kRate) * uint64_t(BeatJudge::kBeatNs) / 1'000'000'000u);
        auto next = std::chrono::steady_clock::now();
        uint32_t at = kBeatFrames / 2;  // (the first half a beat after the start)
        while (!end_.load(std::memory_order_relaxed)) {
            std::array<int16_t, 2 * kFrames> block;
            for (uint32_t i = 0; i < kFrames; ++i, at = (at + 1) % kBeatFrames) {
                if (at == 0) judge_.beat(int64_t(now()) + int64_t(i) * 1'000'000'000 / kRate);
                block[2 * i] = block[2 * i + 1] = click(at);
            }
            play(block.data(), kFrames);
            next += std::chrono::milliseconds(3);
            // (Held up for long, the blocks missed aren't made up for.)
            if (const auto t = std::chrono::steady_clock::now(); t > next + std::chrono::milliseconds(60)) next = t;
            std::this_thread::sleep_until(next);
        }
    }
    BeatJudge judge_;
    std::atomic<bool> end_{false};
    std::thread thread_;
};

}  // namespace qilin::rt
