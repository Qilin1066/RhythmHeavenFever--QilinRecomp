// The time base (guest.hpp): mftb reads it, and the runtime's timers run on
// it. Its own file, so the differential test, the runtime and the unit tests
// can all link it. Runtime code: no std::format.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <thread>
#if defined(__linux__) && !defined(__ANDROID__)
#include <time.h>
#endif

#include "guest.hpp"
#include "host_gap.hpp"

namespace qilin::rt {

namespace {
// Time the game was paused for (the settings menu): it doesn't see it pass.
// While a pause lasts the game's clock stands where it stopped (g_frozen:
// the host clock then, plus 1; 0 when it runs), so another host thread that
// reads it meanwhile (a disc read finishing, timing its completion from now)
// sees the time the game will resume at. Read as it ran on, a completion
// posted during a minute in the menu came due a minute after the game
// resumed, and the clock went back when the pause ended. Both words change
// together under a sequence count (odd while they change): a reader takes a
// pair from one moment, without a lock.
std::atomic<uint64_t> g_skipped{0}, g_frozen{0};
std::atomic<uint32_t> g_pause_seq{0};
std::mutex g_pause_lock;  // writers
unsigned g_freezes = 0;   // under g_pause_lock: pauses under way (the menu's, the bot's)

// A change to the pause's words, as one.
template <class F>
void change_pause(F&& f) {
    const uint32_t s = g_pause_seq.load(std::memory_order_relaxed);
    g_pause_seq.store(s + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    f();
    g_pause_seq.store(s + 2, std::memory_order_release);
}

std::atomic<uint64_t> g_slept{0};  // the last gap found, for take_sleep (ns)
uint64_t host_ns() {
    using namespace std::chrono;
    static HostGap clock;  // (the computer asleep isn't the game's time: host_gap.hpp)
    uint64_t gap = 0;
    const uint64_t ns = clock.read([] { return static_cast<uint64_t>(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count()); }, gap);
    if (gap) g_slept.store(gap, std::memory_order_relaxed);
    if (gap)
        std::fprintf(stderr, "qilin_run: the computer slept, or the game was stopped, for %.0f s: the game's clock goes on from where it was\n",
                     double(gap) / 1e9);
    return ns;
}
uint64_t ticks_of(uint64_t ns) {
    return ns / kNsPerSecond * kTimeBaseHz + ns % kNsPerSecond * kTimeBaseHz / kNsPerSecond;  // no overflow for centuries
}

// The game's speed against the host clock (set_time_base_speed), from the
// moment it was set: the display lock sets it at start, and the vblank lock
// steers it by a little while the game runs. Each setting is a new entry in
// a ring and the index moves to it, so a reader on any thread sees one whole
// entry; updates come a few times a second at most, so the ring never comes
// round to an entry still being read.
struct Rate {
    uint64_t anchor_ns = 0, anchor_ticks = 0;  // the clock at the moment it was set
    double speed = 1.0;
};
constexpr unsigned kRates = 256;
std::array<Rate, kRates> g_rates{};  // [0]: anchored at 0, speed 1 (the host clock)
std::atomic<unsigned> g_rate{0};
std::mutex g_rate_lock;               // writers
std::atomic<uint64_t> g_latest{0};   // the clock never goes back (a reader on the old rate)

uint64_t ticks_at(const Rate& r, uint64_t ns) {
    if (ns <= r.anchor_ns) return r.anchor_ticks;
    const uint64_t since = ns - r.anchor_ns;
    // At speed 1 in integers; otherwise the double holds only the time since
    // the anchor (exact to well under a tick for days).
    return r.anchor_ticks + ticks_of(r.speed == 1.0 ? since : static_cast<uint64_t>(double(since) * r.speed));
}
}  // namespace

void set_time_base_speed(double speed) {
    // A speed that isn't a positive number (a lock's sum gone wrong: a display reporting a 0 Hz
    // refresh) would stop the clock, run it backwards, or turn every reading into an undefined
    // conversion of not-a-number: refused, said, and the clock goes on at the speed it has.
    if (!(speed > 0.0) || !std::isfinite(speed)) {
        std::fprintf(stderr, "qilin_run: the game's clock was asked to run at %g times the host's: kept as it is\n", speed);
        return;
    }
    std::lock_guard l(g_rate_lock);
    const unsigned i = g_rate.load(std::memory_order_relaxed);
    if (g_rates[i % kRates].speed == speed) return;
    const uint64_t ns = host_ns();
    Rate next;
    next.anchor_ns = ns;
    next.anchor_ticks = std::max(ticks_at(g_rates[i % kRates], ns), g_latest.load(std::memory_order_relaxed));  // continuous
    next.speed = speed;
    g_rates[(i + 1) % kRates] = next;
    g_rate.store(i + 1, std::memory_order_release);
}
double time_base_speed() { return g_rates[g_rate.load(std::memory_order_acquire) % kRates].speed; }

uint64_t host_ns_for_ticks(uint64_t ticks) {
    const uint64_t ns = ticks / kTimeBaseHz * kNsPerSecond + ticks % kTimeBaseHz * kNsPerSecond / kTimeBaseHz;
    const double speed = time_base_speed();
    return speed == 1.0 ? ns : static_cast<uint64_t>(double(ns) / speed);
}

// The host clock in time-base ticks, pauses included.
uint64_t time_base_unpaused() {
    const uint64_t v = ticks_at(g_rates[g_rate.load(std::memory_order_acquire) % kRates], host_ns());
    uint64_t prev = g_latest.load(std::memory_order_relaxed);
    while (v > prev && !g_latest.compare_exchange_weak(prev, v, std::memory_order_relaxed)) {
    }
    return v > prev ? v : prev;
}
void skip_time_base(uint64_t ticks) {
    std::lock_guard l(g_pause_lock);
    change_pause([ticks] { g_skipped.store(g_skipped.load(std::memory_order_relaxed) + ticks, std::memory_order_relaxed); });
}

uint64_t take_sleep() {
#if defined(__linux__) && !defined(__ANDROID__)
    // (The game's clock needs nothing here: it stood still with the steady one. Android's app is paused
    // and resumed by the system: host.cpp's enter_background.)
    static std::mutex lock;
    static BootAhead boot;
    const auto read = [](clockid_t id) {
        timespec t{};
        clock_gettime(id, &t);
        return static_cast<uint64_t>(t.tv_sec) * kNsPerSecond + static_cast<uint64_t>(t.tv_nsec);
    };
    const uint64_t steady = read(CLOCK_MONOTONIC), since_boot = read(CLOCK_BOOTTIME);
    uint64_t slept = 0;
    {
        const std::lock_guard hold(lock);
        slept = boot.grown(since_boot > steady ? since_boot - steady : 0);
    }
    if (slept) {
        std::fprintf(stderr, "qilin_run: the computer slept for %.0f s\n", double(slept) / 1e9);
        g_slept.store(slept, std::memory_order_relaxed);
    }
#endif
    return g_slept.exchange(0, std::memory_order_relaxed);
}

void freeze_time_base() {
    std::lock_guard l(g_pause_lock);
    if (g_freezes++) return;  // already standing
    const uint64_t now = time_base_unpaused();
    change_pause([now] { g_frozen.store(now + 1, std::memory_order_relaxed); });
}

void thaw_time_base() {
    std::lock_guard l(g_pause_lock);
    if (g_freezes == 0 || --g_freezes) return;
    const uint64_t now = time_base_unpaused(), stopped = g_frozen.load(std::memory_order_relaxed) - 1;
    change_pause([now, stopped] {
        g_skipped.store(g_skipped.load(std::memory_order_relaxed) + (now - stopped), std::memory_order_relaxed);
        g_frozen.store(0, std::memory_order_relaxed);
    });
}

// It runs at a quarter of the bus clock: 243 MHz / 4 on the Wii.
uint64_t time_base() {
#ifdef QILIN_DETERMINISTIC_TIME
    return kTimeStart + g_time_reads++ * kTimeStep;
#else
    for (;;) {
        const uint32_t s = g_pause_seq.load(std::memory_order_acquire);
        if (s & 1) {  // a pause starting or ending this moment
            std::this_thread::yield();
            continue;
        }
        const uint64_t frozen = g_frozen.load(std::memory_order_relaxed), skipped = g_skipped.load(std::memory_order_relaxed);
        const uint64_t host = frozen ? frozen - 1 : time_base_unpaused();
        std::atomic_thread_fence(std::memory_order_acquire);
        if (g_pause_seq.load(std::memory_order_relaxed) == s) return host - skipped;
    }
#endif
}

}  // namespace qilin::rt
