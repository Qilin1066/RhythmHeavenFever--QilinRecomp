// Natives that wait for the host without holding up the other guest threads. Runtime code: no
// std::format.
//
// One guest thread runs at a time (threads.cpp's run token). A synchronous disc read or flash call
// did its host I/O with the token held: every other guest thread waited for the disk, and the
// interrupts with them (the audio DMA, the retrace). On the console only the calling thread waits:
// the SDK's DVDReadPrio and the NAND calls sleep on a thread queue (OSSleepThread) until the
// drive's or IOS's interrupt wakes them. A blocking native here does the same:
//
// - the host work runs on a host thread of its own, touching host state only;
// - the caller sleeps through the SDK's own OSSleepThread on a queue on its stack, with
//   interrupts off between the check and the sleep, as VIWaitForRetrace does (vi.cpp);
// - when the work is done, an interrupt on whichever guest thread runs `finish`es it (the
//   guest memory it writes, as a DMA would) and wakes the queue (OSWakeupThread): the caller is
//   then ready and runs by its priority, as the SDK schedules it.
//
// A caller that can't sleep (an interrupt or alarm handler, the scheduler off, before the OS's
// threads are set up, the deterministic build) does the work at once, as before.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>

#include "guest.hpp"
#include "native.hpp"

namespace qilin::rt {

// The guest scheduler as a blocking native sees it: threads.cpp's (the SDK's own OSSleepThread
// and OSWakeupThread), set once the OS's threads are known; the tests have their own.
class Sleeper {
public:
    virtual ~Sleeper() = default;
    // Whether the guest thread running this native may sleep here.
    virtual bool can_sleep(const Context& c) = 0;
    // A thread queue (OSThreadQueue) for the caller to sleep on, and its end.
    virtual uint32_t open_queue(Context& c) = 0;
    virtual void close_queue(Context& c, uint32_t queue) = 0;
    // OSSleepThread(queue): back once woken and chosen to run again.
    virtual void sleep(Context& c, uint32_t queue) = 0;
    // OSWakeupThread(queue), from an interrupt handler (`c` the thread it runs on).
    virtual void wake(Context& c, uint32_t queue) = 0;
    // From that handler, before the wake: whether the thread that opened `queue` still sleeps on
    // it. A thread cancelled while asleep (OSCancelThread takes it off the queue) may have its
    // stack, and the queue on it, freed and used again before its host thread hears it has
    // ended; waking that queue would walk whatever lies there now.
    virtual bool still_asleep(Context&, uint32_t) { return true; }
    // From any host thread: `handler` at the next safe point, on whichever guest thread runs.
    virtual void post(std::function<void(Context&)> handler) = 0;
    // The interrupt enable (MSR[EE]): off, returning what it was; back as it was.
    virtual bool disable() = 0;
    virtual void restore(Context& c, bool enabled) = 0;
    // An interrupt the host will post (delta +1), or has posted (-1): the idle loop waits for it
    // instead of finding that nothing could ever wake a thread.
    virtual void expect(int delta) = 0;
};
inline Sleeper* g_sleeper = nullptr;

// OSThread's fields that say what a thread sleeps on (threads.cpp has the rest of the layout).
inline constexpr uint32_t kOsThreadState = 712, kOsThreadQueue = 732;
inline constexpr uint16_t kOsThreadWaiting = 4;
// Whether guest thread `thread` is waiting on `queue` (its state WAITING, its queue that one).
inline bool thread_sleeps_on(uint32_t thread, uint32_t queue) {
    return thread % 4 == 0 && guest_range_ok(thread, kOsThreadQueue + 4) && peek16(thread + kOsThreadState) == kOsThreadWaiting &&
           peek32(thread + kOsThreadQueue) == queue;
}

// One piece of host work a guest thread waits for.
class HostOp {
public:
    // On a guest thread with the run token, once, after the work: the guest memory it writes and
    // whatever guest state it changes. May be empty.
    std::function<void()> finish;

    // The host side: the work is done (any host thread).
    void worked() {
        {
            const std::lock_guard hold(lock_);
            worked_ = true;
        }
        done_.notify_all();
    }
    bool is_worked() {
        const std::lock_guard hold(lock_);
        return worked_;
    }
    // A guest thread that needs the work's effects (the caller, its interrupt, or another thread
    // about to touch what the work does): waits for the host, then finishes it, once. The wait
    // holds the run token, which can't deadlock: the host side never needs it.
    void settle() {
        {
            std::unique_lock hold(lock_);
            done_.wait(hold, [this] { return worked_; });
        }
        if (finished_) return;
        finished_ = true;
        if (finish) finish();
    }
    bool finished() const { return finished_; }

    // The run token's (the caller and its interrupt).
    bool woken = false;
    // The caller's host thread ended while it slept (its OSThread reused: ThreadEnd): its queue
    // is gone, and nobody is woken. Set from that host thread, which has no run token.
    std::atomic<bool> abandoned{false};

private:
    std::mutex lock_;
    std::condition_variable done_;
    bool worked_ = false;
    bool finished_ = false;  // the run token's
};

// Runs a blocking native's host work. `start(done)` begins it, on a host thread of its own;
// `done()` is to be called from any host thread once the work is over. With a sleeper that lets the
// caller sleep, the caller sleeps meanwhile and comes back with `op` finished; true. Otherwise
// false and nothing is started: the caller does the work itself, as before. A `start` that throws
// must have handed nothing on unless `done` has already begun. Then the caller sleeps for the
// work's interrupt as usual; otherwise false, with the stack, the interrupt enable and the idle
// loop's count as they were. (The exception went on with interrupts off for every thread, the
// stack 16 bytes down, and the idle loop waiting for good for an interrupt nothing would post.)
template <class Start>
bool sleep_for_host(Context& c, const std::shared_ptr<HostOp>& op, Start&& start, Sleeper* s = g_sleeper) {
    if (!s || !s->can_sleep(c)) return false;
    const uint32_t queue = s->open_queue(c);
    // Off before the work can end: its interrupt can't run between the check and the sleep below
    // (handlers run where interrupts are on, or in the idle loop, which only a sleep reaches).
    const bool enabled = s->disable();
    s->expect(1);
    try {
        std::forward<Start>(start)([op, queue, s] {
            op->worked();
            s->post([op, queue, s](Context& on) {
                op->settle();
                op->woken = true;
                if (!op->abandoned.load() && s->still_asleep(on, queue)) s->wake(on, queue);
            });
            s->expect(-1);
        });
    } catch (...) {
        // (Begun, the work's interrupt is posted or will be: slept for as usual.)
        if (!op->is_worked()) {
            s->expect(-1);
            s->close_queue(c, queue);
            s->restore(c, enabled);
            return false;
        }
    }
    try {
        while (!op->woken) s->sleep(c, queue);
    } catch (...) {
        op->abandoned.store(true);
        throw;
    }
    s->close_queue(c, queue);
    s->restore(c, enabled);
    op->settle();  // (finished by its interrupt already)
    return true;
}

}  // namespace qilin::rt
