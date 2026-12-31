// Interrupts at safe points (interrupts.hpp). Runtime code: no std::format.
#include "interrupts.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <vector>

#include "native.hpp"

#if defined(_WIN32)  // after the runtime's headers: its macros can't reach them
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace qilin::rt {

namespace {

constexpr unsigned kDecrementer = 8;  // the decrementer's exception number
constexpr uint32_t kCurrentContext = 0x800000D4u;

// CPU state: touched only by the running guest thread.
bool g_enabled = false;
bool g_dec_armed = false;
uint64_t g_dec_deadline = 0;
std::array<uint32_t, 32> g_handlers{};
// Per host thread: a thread switch during a delivery's reschedule leaves
// this thread mid-delivery, not the one that runs next.
thread_local bool t_delivering = false;      // inside a delivery: no nested one
thread_local bool t_in_decrementer = false;  // inside the decrementer's handler: OSLoadContext unwinds

constexpr unsigned kMaxCatchUp = 32;  // periods of a source caught up with at most (about 100 ms of audio)
constexpr unsigned kPacedLate = 8;    // of a paced source, the last ones wait their turn by the clock (held_until)

// A period of `period` + `rem` / `den` ticks: the field at 59.94 Hz is
// 1013512.5 ticks, and a whole number of them drifted from the console's
// field rate by half a tick a field (30 ticks a second, without end).
struct Periodic {
    uint64_t due, period;
    std::function<void(Context&)> handler;
    uint64_t rem = 0, den = 1, acc = 0;  // the fraction, and its part carried so far (acc < den)
    bool paced = false;                  // pace_periodic: late periods leave the game's threads a turn between them
    // The due time `n` periods on.
    void advance(uint64_t n) {
        const uint64_t frac = acc + n * rem;
        due += n * period + frac / den;
        acc = frac % den;
    }
};
std::vector<Periodic> g_periodic;  // the running guest thread only

bool periodic_due(uint64_t now) {
    for (const Periodic& p : g_periodic)
        if (now >= p.due) return true;
    return false;
}

// Late periods of a paced source (the audio DMA), one by one. On the console 3 ms of the game's own
// code lie between two of them: the thread an interrupt woke has done its work by the next. After a
// stall of the host (a file, a pipeline being made, another program) they are all due at once, and run
// at once they left no thread its turn: AX went through ten frames while the game's sound thread, which
// starts and moves the voices, had seen none, and the game, which stops its music when a frame finds
// the play position where the last one did (calcTickPassWave: "Invalid Loop"), stopped it (#13).
// So a late one waits for a turn since the last: a third of its period, less the further behind, or until
// every thread sleeps, when the next comes at once. More than kPacedLate behind, it waits only until the
// threads the last one woke have run and sleep again: the game's beat follows these frames, and a game
// that takes interrupts seldom would fall behind for good. The last ones keep to the clock: music the
// game starts just after a stall has frames to move it before the game looks. What is due after a late
// one waits with it: the game sees everything in the console's order, and the thread a late retrace woke
// has the sound frames of its field after it, not before.
uint64_t g_ran = 0;         // when the last interrupt's handler was done
uint64_t g_paced_ran = 0;   // and the last period's of a paced source
uint64_t g_held_until = 0;  // a late period waits until then (0: none does)
uint64_t g_held_due = 0, g_held_end = 0;  // the period last held, by its due time, and its wait's end: it waits once
uint64_t held_until(const Periodic& p, uint64_t now) {
    if (!p.paced || now < p.due) return 0;
    const uint64_t behind = (now - p.due) / p.period + 1;  // the periods due
    const uint64_t turn = behind <= 6 ? p.period / 3 : p.period * 2 / behind;
    // One on time waits for no other interrupt: only for the one of its own before it.
    const uint64_t since = behind > 1 ? std::max(g_ran, g_paced_ran) : g_paced_ran;
    uint64_t until = since && now < since + turn ? since + turn : 0;
    // Interrupts that are answered during the wait (drain_immediate) don't make it longer.
    if (until && g_held_due == p.due) until = now < g_held_end ? g_held_end : 0;
    return until;
}

// The queue: any host thread may post. Each handler has the time it may run
// from; g_next_due is the earliest (kNever when the queue is empty), so safe
// points check it without the lock.
constexpr uint64_t kNever = ~uint64_t(0);
struct Queued {
    uint64_t due;
    std::function<void(Context&)> handler;
    bool immediate = false;  // posted with no latency: an answer "at once" (the DSP's frame done)
};
std::mutex g_mutex;
std::condition_variable g_wake;
std::deque<Queued> g_queue;
std::atomic<uint64_t> g_next_due{kNever};
std::atomic<unsigned> g_immediate{0};  // immediate ones in the queue
std::atomic<int> g_host_expected{0};  // host work that will post an interrupt (expect_host_interrupt)

#if defined(_WIN32)
// Windows: the idle wait sleeps on a high-resolution waitable timer (Windows
// 10 1803 on; to the half-millisecond, whatever the system's timer period)
// and an event posting sets. A condition variable's timed wait rounds to the
// timer period: 1 ms with timeBeginPeriod(1), which Windows 11 ignores for a
// window that isn't visible, and 15.6 ms then. The retrace and the audio
// DMA (every 3 ms) are woken for on time.
HANDLE g_posted = CreateEventW(nullptr, FALSE, FALSE, nullptr);  // auto-reset
HANDLE make_timer() {
    HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    return t ? t : CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);  // before 1803: the coarse one
}
#endif

// Sleeps for up to `ns` or until something is posted (g_mutex held by `l`
// on entry and exit).
void idle_wait(std::unique_lock<std::mutex>& l, uint64_t ns) {
#if defined(_WIN32)
    // One per host thread (a timer has one deadline), closed as the thread ends: kept, each guest
    // thread that ended left its timer's handle behind for the rest of the run.
    struct Timer {
        HANDLE h = make_timer();
        ~Timer() {
            if (h) CloseHandle(h);
        }
    };
    thread_local const Timer own;
    const HANDLE timer = own.h;
    LARGE_INTEGER due;
    due.QuadPart = -static_cast<LONGLONG>(ns / 100);  // relative, in 100 ns units
    if (due.QuadPart == 0) return;
    if (!timer || !g_posted || !SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
        g_wake.wait_for(l, std::chrono::nanoseconds(ns));
        return;
    }
    // A post between the unlock and the wait leaves the event set: no lost
    // wake-up.
    l.unlock();
    const HANDLE both[2] = {timer, g_posted};
    WaitForMultipleObjects(2, both, FALSE, INFINITE);
    l.lock();
#else
    g_wake.wait_for(l, std::chrono::nanoseconds(ns));
#endif
}

// Lifted loops test g_irq_pending on every backward branch: it says
// something is due now. What comes due later (an I/O completion 1 ms
// ahead) is found by the loops' every-1024th-time check and at every native
// call, so a loop doesn't take the slow path while a completion waits.
void update_next_due() {  // under g_mutex
    uint64_t next = kNever;
    for (const Queued& q : g_queue) next = q.due < next ? q.due : next;
    g_next_due.store(next, std::memory_order_release);
    g_irq_pending.store(next != kNever && next <= time_base(), std::memory_order_relaxed);
}

uint32_t function(const char* name, uint32_t& cache) {
    if (!cache) cache = require_function(name);
    return cache;
}

// One queued handler, as __OSDispatchInterrupt runs one.
void run_posted(Context& c, const std::function<void(Context&)>& handler) {
    static uint32_t disable = 0, enable = 0, reschedule = 0;
    call_guest(c, function("OSDisableScheduler", disable));
    handler(c);
    g_ran = time_base();
    call_guest(c, function("OSEnableScheduler", enable));
    call_guest(c, function("__OSReschedule", reschedule));
}

// The decrementer: the handler the OS installed, with the interrupted
// context. The SDK's ends in OSLoadContext, which unwinds back here.
void run_decrementer(Context& c) {
    const uint32_t handler = g_handlers[kDecrementer];
    if (!handler) throw Stop{Stop::Unsupported, 0, kDecrementer};  // a decrementer interrupt nothing handles
    c.r[3] = kDecrementer;
    c.r[4] = peek32(kCurrentContext);
    // Only here may OSLoadContext unwind (delivering()): from any other
    // handler it stops, naming itself, rather than escape uncaught.
    t_in_decrementer = true;
    try {
        call(c, handler, 0);
    } catch (const Resume&) {
    } catch (...) {
        t_in_decrementer = false;
        throw;
    }
    t_in_decrementer = false;
    g_ran = time_base();
}

// The queued handlers posted with no latency, in posted order. They run
// right after the interrupt that caused them, before the next period: on
// the console such an answer (the DSP's "frame done" after AX's mail) comes
// within the period. Run later, behind a catch-up of several periods, AX
// would find its DSP still busy at each further audio DMA and skip that
// frame: the mix fell to about half the DMA rate and the game's beat clock,
// which follows it, wavered by up to 100 ms (found 2026-11-19).
void drain_immediate(Context& c) {
    for (;;) {
        std::function<void(Context&)> handler;
        {
            std::lock_guard l(g_mutex);
            const auto it = std::find_if(g_queue.begin(), g_queue.end(), [](const Queued& q) { return q.immediate; });
            if (it == g_queue.end()) return;
            handler = std::move(it->handler);
            g_queue.erase(it);
            g_immediate.fetch_sub(1, std::memory_order_relaxed);
            update_next_due();
        }
        ++stats().interrupts;
        run_posted(c, handler);
    }
}

// Takes the queued handler that fell due first, if one has by `t`, and before `before` (what else
// is due next; kNever: nothing): earliest due first, in the order they were posted among equals.
bool take_queued(uint64_t t, uint64_t before, std::function<void(Context&)>& handler) {
    std::lock_guard l(g_mutex);
    auto first = g_queue.end();
    for (auto it = g_queue.begin(); it != g_queue.end(); ++it)
        if (it->due <= t && (first == g_queue.end() || it->due < first->due)) first = it;
    if (first == g_queue.end() || (before != kNever && first->due >= before)) {
        update_next_due();
        return false;
    }
    handler = std::move(first->handler);
    if (first->immediate) g_immediate.fetch_sub(1, std::memory_order_relaxed);
    g_queue.erase(first);
    update_next_due();
    return true;
}

// `idle`: every thread sleeps, so whatever the last interrupt woke has had its turn (held_until).
void deliver(Context& c, bool idle) {
    const Context saved = c;
    const bool level = g_enabled;
    g_enabled = false;
    t_delivering = true;
    try {
        // Everything that has come due runs, in the order it fell due, whichever source it is
        // from, as the console took each interrupt as it came: the decrementer (the alarms), each
        // period of the periodic sources (the audio DMA, the retrace), and the queued handlers
        // (I/O completions). A late wake-up catches up rather than losing any. Before, a stall's
        // alarm always ran first, ahead of retraces and audio frames that fell due before it, and
        // its disc completions last, after every period, later ones included: a game timing a load
        // against the retrace count saw it finish frames late. Only a stall longer than
        // kMaxCatchUp periods of one source drops that source's oldest, and counts them; the
        // others stay on their beat. The late periods of the sound come with a turn
        // for the game's threads between them (held_until). The periods and the decrementer are
        // taken up to the time the delivery began (a handler slower than its period can't keep it
        // going); queued handlers up to the moment each is looked for, as they were.
        const uint64_t now = time_base();
        g_held_until = 0;
        bool had_turn = false;  // the threads the last paced period woke have run, and this one goes on
        unsigned decrementers = 0;  // the alarm code re-arms at once for an alarm already late
        for (;;) {
            size_t next = g_periodic.size();
            for (size_t i = 0; i < g_periodic.size(); ++i)
                if (now >= g_periodic[i].due && (next == g_periodic.size() || g_periodic[i].due < g_periodic[next].due)) next = i;
            const bool dec = g_dec_armed && g_dec_deadline <= now && decrementers < kMaxCatchUp;
            // The earliest of the decrementer and the periods (the decrementer first at a tie).
            const bool dec_first = dec && (next == g_periodic.size() || g_dec_deadline <= g_periodic[next].due);
            if (!dec_first && next != g_periodic.size()) {
                Periodic& p = g_periodic[next];
                if (const uint64_t behind = (now - p.due) / p.period + 1; behind > kMaxCatchUp) {
                    stats().periods_dropped += behind - kMaxCatchUp;
                    p.advance(behind - kMaxCatchUp);
                    // The sound's time that is lost is lost to the picture too: a retrace from before the
                    // first sound frame kept would show the game a frame in which its music stood still
                    // (it stops it then: above), and run the picture ahead of the music.
                    if (p.paced)
                        for (Periodic& other : g_periodic)
                            for (; !other.paced && other.due < p.due; other.advance(1)) ++stats().periods_dropped;
                    continue;  // (another source's may be the earliest now)
                }
            }
            const uint64_t first_due = dec_first ? g_dec_deadline : next != g_periodic.size() ? g_periodic[next].due : kNever;
            // A queued handler due before that runs first.
            if (std::function<void(Context&)> handler; take_queued(time_base(), first_due, handler)) {
                ++stats().interrupts;
                run_posted(c, handler);
                idle = false;
                continue;
            }
            if (dec_first) {
                ++decrementers;
                g_dec_armed = false;
                ++stats().interrupts, ++stats().decrementer;
                run_decrementer(c);
                drain_immediate(c);
                idle = false;
                continue;
            }
            if (next == g_periodic.size()) break;
            Periodic& p = g_periodic[next];
            const bool goes_on = idle || (had_turn && now - p.due >= kPacedLate * p.period);
            if (const uint64_t until = held_until(p, time_base()); until && !goes_on) {
                drain_immediate(c);  // (the DSP's answer to the frame before is part of that frame)
                g_held_until = g_held_end = until, g_held_due = p.due;
                break;
            }
            idle = false;
            p.advance(1);
            ++stats().interrupts;
            // Copies: the handler may add a source (p may move).
            const auto handler = p.handler;
            const bool paced = p.paced;
            const uint64_t switches = stats().switches;
            if (paced) {
                g_paced_ran = time_base();  // (a handler that switches threads: the next one's safe points go by it)
                run_posted(c, [&handler](Context& ctx) {
                    handler(ctx);
                    g_paced_ran = time_base();
                });
            } else {
                run_posted(c, handler);
            }
            drain_immediate(c);
            // (Back here after a switch: every thread above this one sleeps again.)
            if (paced) had_turn = stats().switches != switches;
        }
    } catch (...) {
        t_delivering = false;
        throw;
    }
    t_delivering = false;
    g_enabled = level;
    c = saved;
    // An exception clears the processor's reservation (the handlers' own lwarx/stwcx. pairs did,
    // and the interrupted pair must not succeed over what they stored): the interrupted code's
    // stwcx. fails and its loop tries again, as on the console. Restoring the context brought the
    // reservation back, a lost update for a word both sides change.
    c.reserve = 0;
}

}  // namespace

bool interrupts_enabled() { return g_enabled; }
void set_interrupts_enabled(bool on) { g_enabled = on; }
bool delivering() { return t_in_decrementer; }
bool in_interrupt() { return t_delivering; }

void expect_host_interrupt(int delta) { g_host_expected.fetch_add(delta, std::memory_order_acq_rel); }

void post_interrupt(std::function<void(Context&)> handler, uint64_t delay) {
    {
        std::lock_guard l(g_mutex);
        g_queue.push_back(Queued{time_base() + delay, std::move(handler), delay == 0});
        if (delay == 0) g_immediate.fetch_add(1, std::memory_order_relaxed);
        update_next_due();  // lifted loops start looking
    }
    g_wake.notify_all();
#if defined(_WIN32)
    if (g_posted) SetEvent(g_posted);
#endif
}

void poll(Context& c) { deliver_due(c); }

void set_decrementer(uint32_t ticks) {
    g_dec_armed = true;
    g_dec_deadline = time_base() + ticks + 1;
}

uint32_t exception_handler(unsigned exception) { return g_handlers[exception & 31]; }
uint32_t set_exception_handler(unsigned exception, uint32_t handler) {
    const uint32_t old = g_handlers[exception & 31];
    g_handlers[exception & 31] = handler;
    return old;
}

size_t add_periodic(uint64_t period, std::function<void(Context&)> handler) {
    return add_periodic(period, 1, std::move(handler));
}

size_t add_periodic(uint64_t ticks, uint64_t per, std::function<void(Context&)> handler) {
    if (per == 0 || ticks / per == 0) throw Stop{Stop::Unsupported, 0, static_cast<uint32_t>(ticks)};  // no period at all
    Periodic p{time_base(), ticks / per, std::move(handler), ticks % per, per, 0};
    p.advance(1);
    g_periodic.push_back(std::move(p));
    return g_periodic.size() - 1;
}

void pace_periodic(size_t id) {
    if (id >= g_periodic.size()) throw Stop{Stop::Unsupported, 0, static_cast<uint32_t>(id)};
    g_periodic[id].paced = true;
}

void set_periodic_rate(size_t id, uint64_t ticks, uint64_t per) {
    if (id >= g_periodic.size() || per == 0 || ticks / per == 0) throw Stop{Stop::Unsupported, 0, static_cast<uint32_t>(id)};
    Periodic& p = g_periodic[id];
    if (p.period == ticks / per && p.rem == ticks % per && p.den == per) return;
    // The next comes one new period after the last that came (or now, if that is sooner).
    const uint64_t old_period = p.period;
    const uint64_t last = p.due > old_period ? p.due - old_period : 0;
    p.period = ticks / per, p.rem = ticks % per, p.den = per, p.acc = 0;
    p.due = last;
    p.advance(1);
}

void deliver_due(Context& c) {
    if (t_delivering || !g_enabled) return;
    const uint64_t now = time_base();
    if (now < g_held_until && g_immediate.load(std::memory_order_relaxed) == 0) return;  // (a turn for the threads: held_until)
    const bool dec = g_dec_armed && now >= g_dec_deadline;
    if (dec || now >= g_next_due.load(std::memory_order_acquire) || (!g_periodic.empty() && periodic_due(now))) {
        ++stats().running_deliveries;
        deliver(c, false);
    }
}

bool wait_and_deliver(Context& c) {
    {
        std::unique_lock l(g_mutex);
        for (;;) {
            // The next event: a queued handler, the decrementer or a
            // periodic interrupt.
            bool any = !g_queue.empty();
            uint64_t next = g_next_due.load(std::memory_order_relaxed);
            if (g_dec_armed && (!any || g_dec_deadline < next)) next = g_dec_deadline, any = true;
            for (const Periodic& p : g_periodic)
                if (!any || p.due < next) next = p.due, any = true;
            if (!any) {
                // Nothing queued and no timer: stuck, unless host work will post one (blocking.hpp),
                // which is waited for (its post wakes this wait).
                if (g_host_expected.load(std::memory_order_acquire) <= 0) return false;
                idle_wait(l, 50'000'000);
                continue;
            }
            const uint64_t now = time_base();
            if (now >= next) break;
            idle_wait(l, host_ns_for_ticks(next - now));
        }
    }
    ++stats().idle_deliveries;
    deliver(c, true);
    return true;
}

}  // namespace qilin::rt
