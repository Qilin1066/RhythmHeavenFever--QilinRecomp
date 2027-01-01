// The queue between the game's sound and the output (audio_clock.hpp), against a simulated device
// with no SDL and no game: the queue held at its target while the game's clock changes speed (the
// display's refresh changing under it, as a laptop's panel does on its charger, and the vblank
// lock's steering), with the device's clock off the computer's, and with the game's blocks
// coming in bursts (the game's thread held up between frames). #13.
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <random>
#include <thread>

#include "audio_clock.hpp"
#include "audio_gap.hpp"
#include "beat_test.hpp"
#include "audio_health.hpp"
#include "host_wait.hpp"

namespace {
int g_failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

using qilin::rt::host::AudioQueueClock;
using qilin::rt::host::AudioQueueRecovery;
constexpr int kBytesPerMs = AudioQueueClock::kQueueBytesPerMs;
constexpr double kBlockMs = 3.0;  // the audio DMA's 96 frames at 32 kHz
constexpr int kBlockBytes = 96 * 4;

// What one run saw.
struct Seen {
    unsigned underruns = 0;  // device periods that found too little
    unsigned dropped = 0;    // the game's blocks dropped (past the cap)
    unsigned padded = 0;     // silences queued (after running dry, a higher target)
    double low_ms = 1e9, high_ms = 0;  // the queue's least and most, once settled (ms)
    double depth_ms = 0;     // the smoothed depth at the end (ms)
    double produced = 0, consumed = 0;  // the game's sound made and played, bytes
};

// One run of `seconds` of the host's clock in 0.1 ms steps. `speed(t)`: the game's clock against
// the host's at t (s). `held(t)`: whether the game's thread can't take interrupts at t (its blocks
// then come together when it can). The device reads `period_ms` at a time by its own clock,
// `ppm` off the host's.
template <class Speed, class Held>
Seen run(double seconds, int target_ms, double period_ms, double ppm, Speed speed, Held held, double settle_s = 5.0) {
    Seen seen;
    AudioQueueClock clock;
    const int target = target_ms * kBytesPerMs;
    double queued = 0, ratio = 1.0, game_ms = 0, next_block_ms = kBlockMs, next_read_ms = 0;
    bool playing = false;
    constexpr double dt_ms = 0.1;
    for (double t_ms = 0; t_ms < seconds * 1000.0; t_ms += dt_ms) {
        const double t = t_ms / 1000.0;
        game_ms += dt_ms * speed(t);
        // The game's blocks that have come due, each as play_audio takes it.
        if (!held(t))
            for (; game_ms >= next_block_ms; next_block_ms += kBlockMs) {
                int q = int(queued);
                const int padding = clock.before_block(target, q, kBlockBytes);
                if (padding < 0) {
                    ++seen.dropped;
                    continue;
                }
                if (padding > 0) {
                    const int fill = std::min(padding, 200 * kBytesPerMs) & ~3;
                    queued += fill, q += fill;
                    clock.padded(q, kBlockBytes);
                    ++seen.padded;
                }
                queued += kBlockBytes, q += kBlockBytes;
                seen.produced += kBlockBytes;
                const AudioQueueClock::After a = clock.after_block(q, target, speed(t));
                if (a.start) playing = true, next_read_ms = t_ms;  // (the device starts reading now)
                if (a.set_ratio) ratio = a.ratio;
            }
        // The device's reads: a period of its rate, which the resampler takes from the queue at the ratio.
        if (playing && t_ms >= next_read_ms) {
            next_read_ms += period_ms * (1.0 + ppm * 1e-6);
            const double want = period_ms * kBytesPerMs * ratio;
            if (queued + 0.5 < want) {
                ++seen.underruns;
                seen.consumed += queued;
                queued = 0;
            } else {
                queued -= want;
                seen.consumed += want;
            }
            if (t >= settle_s) {
                seen.low_ms = std::min(seen.low_ms, queued / kBytesPerMs);
                seen.high_ms = std::max(seen.high_ms, (queued + want) / kBytesPerMs);
            }
        }
    }
    seen.depth_ms = clock.depth() / kBytesPerMs;
    if (std::getenv("QILIN_TEST_VERBOSE"))
        std::printf("     (%u gaps, %u dropped, %u silences; %.1f-%.1f ms, %.1f ms at the end)\n", seen.underruns, seen.dropped, seen.padded,
                    seen.low_ms, seen.high_ms, seen.depth_ms);
    return seen;
}

bool never(double) { return false; }
}  // namespace

int main() {
    // Nothing wrong: the game's clock at the host's, a device 100 ppm fast.
    {
        const Seen s = run(60, 55, 10, 100, [](double) { return 1.0; }, never);
        check(s.underruns == 0 && s.dropped == 0 && s.padded == 0, "steady: no gap, no block dropped, no silence put in");
        check(std::abs(s.depth_ms - 55) < 2, "steady: the queue is held at its 55 ms");
    }
    // The display's refresh changes under the game twice (the charger plugged in, then out): the game's
    // clock locked to a 120 Hz panel (59.94 to 60 Hz, +0.1%) and steered to its vblanks by up to 0.2%
    // every four frames, then let go to its own rate. Its sound comes that much faster or slower,
    // and the queue follows the game's clock: nothing runs dry, nothing is dropped.
    {
        std::mt19937 rng(13);
        std::uniform_real_distribution<double> nudge(-0.002, 0.002);
        double steer = 0, steered_at = -1;
        const auto speed = [&](double t) {
            if (t < 20 || t >= 80) return 1.0;
            if (t - steered_at >= 4 / 60.0) steered_at = t, steer = nudge(rng);
            return 1.001 * (1.0 + steer);
        };
        const Seen s = run(100, 55, 10, -150, speed, never);
        check(s.underruns == 0 && s.dropped == 0 && s.padded == 0, "a refresh change and the vblank lock's steering: no gap, no drop");
        check(s.low_ms > 40 && s.high_ms < 70, "a refresh change: the queue stays within 15 ms of its target");
        check(std::abs(s.produced - s.consumed) / kBytesPerMs < 80, "a refresh change: the sound played is the sound the game made, to the queue");
    }
    // The same at the shortest queue (10 ms asked; the floor for a 3 ms period is 7 ms).
    {
        std::mt19937 rng(7);
        std::uniform_real_distribution<double> nudge(-0.002, 0.002);
        double steer = 0, steered_at = -1;
        const auto speed = [&](double t) {
            if (t < 10) return 1.0;
            if (t - steered_at >= 4 / 120.0) steered_at = t, steer = nudge(rng);
            return 1.001 * (1.0 + steer);
        };
        const Seen s = run(40, 10, 3, 200, speed, never);
        check(s.underruns == 0 && s.dropped == 0, "a refresh change at a 10 ms queue: no gap, no drop");
    }
    // A device whose clock is far off the computer's (a Bluetooth headset, a dock): learnt, and the queue held at its
    // target all the same. By the error alone a 0.35% faster one kept a 14 ms queue at two thirds, and ran it dry.
    for (const double ppm : {-3500.0, 3500.0}) {
        const Seen s = run(120, 14, 10, ppm, [](double) { return 1.0; }, never, 60);
        check(std::abs(s.depth_ms - 14) < 0.7, "a device clock 0.35% off: the queue is at its 14 ms");
        check(s.low_ms > 1, "a device clock 0.35% off: nothing runs dry once it is learnt");
        check(s.dropped == 0, "a device clock 0.35% off: no block dropped");
    }
    // "Test your timing": presses 90 ms after the beat, one missed beat and one stray press among them, and early ones.
    {
        qilin::rt::BeatJudge j;
        check(!j.press(5), "no press counts before the first beat");
        constexpr int64_t kBeat = qilin::rt::BeatJudge::kBeatNs;
        for (int i = 1; i <= 12; ++i) {
            j.beat(i * kBeat);
            if (i != 5) j.press(i * kBeat + 90'000'000 + (i % 3 - 1) * 6'000'000);
        }
        j.press(12 * kBeat + 300'000'000);
        const auto r = j.result();
        check(r.presses == 12 && std::abs(r.middle_ms - 90) < 4 && r.spread_ms <= 6 && std::abs(r.last_ms - 300) < 0.01, "the middle of the presses, a stray one left aside");
        j.restart(), j.beat(kBeat);
        j.press(kBeat - 30'000'000), j.press(2 * kBeat - 30'000'000);
        check(std::abs(j.result().middle_ms + 30) < 0.01, "presses before the beat are early, not most of a beat late");
        int most = 0, step = 0;
        for (uint32_t i = 0; i < 4000; ++i) most = std::max(most, std::abs(int(qilin::rt::BeatTest::click(i))));
        for (uint32_t i = 1500; i < 1700; ++i) step = std::max(step, std::abs(int(qilin::rt::BeatTest::click(i)) - int(qilin::rt::BeatTest::click(i - 1))));
        check(most > 6000 && step < 100, "the beat's sound is heard, and ends without a step");
    }
    // A gap's edges (audio_gap.hpp): no step larger than the sound's own.
    {
        qilin::rt::host::GapTail tail;
        int16_t out[2 * 400];
        check(tail.fill(out, 400) == 0, "before any sound there is nothing to die away");
        tail.queued(20'000, -20'000);
        const unsigned first = tail.fill(out, 50), rest = tail.fill(out + 2 * first, 350);
        int step = 20'000 - out[0];
        for (unsigned i = 1; i < first + rest; ++i) step = std::max(step, std::abs(out[2 * i] - out[2 * i - 2]));
        check(first == 50 && first + rest == qilin::rt::host::GapTail::kFrames && out[2 * (first + rest) - 2] == 0 && step < 400,
              "the last sample dies away over two reads, in small steps, to silence");
        check(tail.fill(out, 10) == 0, "silence after it");
        tail.queued(20'000, -20'000);
        check(tail.fill(out, 10) == 10 && out[1] < -19'000, "the next gap has its own, though its last sample is the same");
        qilin::rt::host::Joint joint;
        int16_t block[2 * 96];
        std::fill_n(block, std::size(block), int16_t(10'000));
        joint.played(block, 96);
        joint.left_out();
        std::fill_n(block, std::size(block), int16_t(-10'000));
        joint.mend(block, 96);
        step = 10'000 - block[0];
        for (unsigned i = 1; i < 96; ++i) step = std::max(step, std::abs(block[2 * i] - block[2 * i - 2]));
        check(step < 400 && block[2 * 95] < -9'900 && !joint.due(), "where blocks were left out the wave goes on without a step");
        int16_t silence[2 * 200] = {};
        const int16_t last[2] = {8'000, -8'000};
        qilin::rt::host::die_away(last, silence, 200);
        check(silence[0] > 7'900 && silence[2 * 127] == 0 && silence[2 * 199] == 0, "silence put in begins where the sound was");
    }
    // The game's thread held up for 12 ms of each 16.7 ms frame (the wait for the display before
    // the renderer could take the next frame, when nothing took the interrupts meanwhile): its blocks
    // come four at a time. The default queue covers it; a short one doesn't, which is why the wait
    // now takes them (gx_vulkan.cpp's frame-slot wait).
    {
        const auto frame_held = [](double t) { return std::fmod(t, 1001.0 / 60000.0) < 0.012; };
        const Seen held55 = run(30, 55, 10, 0, [](double) { return 1.0; }, frame_held);
        check(held55.underruns == 0 && held55.dropped == 0, "held up between frames: the default 55 ms queue covers it");
        const Seen held14 = run(30, 14, 10, 0, [](double) { return 1.0; }, frame_held);
        const Seen free14 = run(30, 14, 10, 0, [](double) { return 1.0; }, never);
        check(held14.underruns > 0, "held up between frames: a 14 ms queue runs dry (the exposure)");
        check(free14.underruns == 0 && free14.dropped == 0, "the same queue with the blocks on time: no gap");
    }
    // A stall (a load: 300 ms with no interrupt taken): one gap, filled back to the target, then the
    // burst after it cut back, and the queue held again.
    {
        const auto stall = [](double t) { return t >= 10 && t < 10.3; };
        const Seen s = run(30, 55, 10, 0, [](double) { return 1.0; }, stall, 12.0);
        check(s.underruns > 0 && s.dropped > 0, "a stall: a gap, then the burst after it cut back");
        check(s.low_ms > 40 && std::abs(s.depth_ms - 55) < 3, "after a stall: the queue is back at its target");
    }
    {
        AudioQueueClock clock;
        constexpr int target = 55 * kBytesPerMs;
        check(clock.after_block(target, target, 1.0).start, "prime the queue before testing a refill");
        check(clock.before_block(target, 0, kBlockBytes) == target - kBlockBytes, "an underrun requests a refill");
        // The silence write failed, but the game's block made it into the queue.
        clock.after_block(kBlockBytes, target, 1.0);
        check(clock.before_block(target, kBlockBytes, kBlockBytes) == target - 2 * kBlockBytes,
              "retry the refill even after a block takes the queue above the dry threshold");
        const int partial = 20 * kBytesPerMs + 2 * kBlockBytes;
        clock.after_block(partial, target, 1.0);
        check(clock.before_block(target, partial, kBlockBytes) == target - partial - kBlockBytes,
              "a partial refill still needs the remaining silence");
        clock.after_block(target, target, 1.0);
        check(clock.before_block(target, target - 2 * kBlockBytes, kBlockBytes) == 0,
              "normal queue variation after a successful refill adds no silence");
    }
    // The renderer's frame-slot wait (host_wait.hpp): the interrupts are taken a step at a time while
    // it waits, none when there is nothing to wait for, and it gives up to the plain wait at its end.
    {
        using qilin::rt::wait_taking_interrupts;
        unsigned taken = 0, steps = 0;
        check(wait_taking_interrupts([] { return true; }, [&] { ++taken; }, [&] { ++steps; }, 1000) && taken == 0 && steps == 0,
              "a frame slot already free: no interrupt taken, no wait");
        unsigned ms = 0;
        check(wait_taking_interrupts([&] { return ms >= 12; }, [&] { ++taken; }, [&] { ++ms; }, 1000) && taken == 12,
              "a 12 ms wait for the slot: the interrupts taken every millisecond of it");
        bool begun = false;
        taken = 0;
        check(wait_taking_interrupts([&] { return begun; }, [&] { begun = true, ++taken; }, [&] { ++steps; }, 1000) && taken == 1,
              "an interrupt's handler that begins the frame ends the wait");
        taken = 0;
        check(!wait_taking_interrupts([] { return false; }, [&] { ++taken; }, [] {}, 1000) && taken == 1000,
              "a GPU that never finishes: given up after the last step, to the plain wait's reports");
    }
    {
        using qilin::rt::host::SoundFollowup;
        SoundFollowup charger("charger"), display("display");
        charger.start(100);
        charger.add({100, 4, 21, 12});
        display.start(200);
        charger.add({50, 1, 11, 13});
        display.add({50, 1, 11, 13});
        check(!charger.due(30'099) && charger.due(30'100) && !display.due(30'100),
              "a refresh change keeps the earlier charger report's deadline");
        const auto charge = charger.finish();
        check(charge.reads == 150 && charge.short_reads == 5 && charge.game_wait_ms == 21 && charge.device_wait_ms == 13,
              "the charger report preserves the short reads before and after the refresh change");
        check(!charger.due(30'200) && display.due(30'200) && display.finish().reads == 50,
              "each report finishes once and counts only reads since its own change");
    }
    {
        using qilin::rt::host::SoundWatch;
        SoundWatch watch;
        constexpr unsigned count = 150'000;
        watch.game_block(1);
        std::atomic<bool> done{false};
        std::thread device([&] {
            for (unsigned n = 0; n < count; ++n) watch.device_read(n + 2, true);
            done.store(true, std::memory_order_release);
        });
        SoundWatch::Seen total;
        bool paired = true;
        do {
            const auto batch = watch.take();
            paired &= batch.reads == batch.short_reads;
            total.add(batch);
        } while (!done.load(std::memory_order_acquire));
        device.join();
        const auto last = watch.take();
        total.add(last);
        check(paired && last.reads == last.short_reads && total.reads == count && total.short_reads == count,
              "a short read stays in the same report as its device read during concurrent snapshots");
    }
    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
