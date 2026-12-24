// Guest threads on host threads (docs/runtime.md). The SDK's thread, mutex
// and message code is lifted; this is the switch beneath it.
//
// SelectThread is native, following the supported build's own code step by
// step: the same run queues, priorities, reschedule flag and switch
// callback. Only its context save and load are different: each guest thread
// runs on its own host thread, which keeps the guest registers in its own
// rt::Context, and a switch hands a run token from one host thread to the
// next. One guest thread runs at a time, as on the Wii's single core.
//
// SelectThread's globals (the run queues, the bitmask of non-empty queues,
// the reschedule flag, the switch callback, the idle context) are read out
// of its own instructions at start-up, and the runtime refuses to start if
// they aren't where the supported build has them. Runtime code: no
// std::format.
#include <bit>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "blocking.hpp"
#include "file_worker.hpp"
#include "host.hpp"
#include "interrupts.hpp"
#include "machine.hpp"
#include "nand.hpp"
#include "native.hpp"
#include "restart.hpp"
#include "settings.hpp"
#include "threads.hpp"

namespace qilin::rt {

namespace {

// OSThread, as the supported build's thread code uses it: the saved context
// first, then the scheduler's fields.
constexpr uint32_t kCtxCr = 128, kCtxLr = 132, kCtxCtr = 136, kCtxXer = 140, kCtxFpr = 144, kCtxSrr0 = 408,
                   kCtxSrr1 = 412, kCtxMode = 416, kCtxState = 418, kCtxGqr = 420, kCtxPs1 = 456;
constexpr uint32_t kState = 712, kPriority = 720, kQueue = 732, kNext = 736, kPrev = 740;
constexpr uint16_t kReady = 1, kRunning = 2, kMoribund = 8;
constexpr uint16_t kCtxStateExc = 2;  // context state bit SelectThread tests before saving
constexpr uint32_t kSrr1Fp = 0x2000;  // MSR[FP] in a saved SRR1
constexpr uint32_t kMsrEe = 0x8000;   // MSR[EE]: interrupts enabled
// Low memory, as the OS keeps it.
constexpr uint32_t kCurrentContextPhys = 0x800000C0u, kCurrentContext = 0x800000D4u, kFpuContext = 0x800000D8u,
                   kCurrentThread = 0x800000E4u;

struct Globals {
    uint32_t select = 0;      // SelectThread itself
    uint32_t reschedule = 0;  // > 0: switching is off (OSDisableScheduler)
    uint32_t hint = 0;        // a thread became ready: reschedule when allowed
    uint32_t bits = 0;        // bit 31 - p: run queue p isn't empty
    uint32_t callback = 0;    // the switch callback (old, new)
    uint32_t run_queue = 0;   // 32 x {head, tail}, by priority
    uint32_t idle = 0;        // the context the idle loop runs on
} g;

uint32_t ld(uint32_t a) { return peek32(a); }

// ---- the run token ----
struct Host {
    uint32_t gen = 0;              // the context generation this host thread runs
    const Context* ctx = nullptr;  // its registers, for report_threads
};
std::mutex g_lock;
// Each guest thread's host thread waits on its own condition variable, so a
// switch wakes only the thread that runs next (one shared one woke every
// waiting thread on every switch, only for all but one to sleep again).
// std::map keeps each variable where it is.
std::map<uint32_t, std::condition_variable> g_turn;
uint32_t g_running = 0;                // the guest thread whose host thread may run
std::map<uint32_t, uint32_t> g_gen;    // guest thread -> context generation (OSInitContext bumps it)
std::map<uint32_t, Host> g_hosts;      // guest thread -> its host thread
Context g_template;                    // special registers new threads start with
thread_local uint32_t t_self = 0, t_gen = 0;

// Waits until this host thread's guest thread is chosen again. A host
// thread whose context was re-initialised for a new thread ends instead.
void wait_turn() {
    std::unique_lock l(g_lock);
    g_turn[t_self].wait(l, [] { return g_gen[t_self] != t_gen || g_running == t_self; });
    if (g_gen[t_self] != t_gen) throw ThreadEnd{};
}

[[noreturn]] void end_process(int code) {
    // As run.cpp's end(): a settings save asked for just before (F3, F11, the
    // remote's speaker volume from WPADSaveConfig) is written first; a controller left rumbling
    // stops; OSRestart's status starts the game again (restart.hpp).
    host::stop_rumble();
    host::save_pipelines();  // (the pipelines made since the renderer's last save)
    finish_settings_saves(2000);
    (void)finish_nand_commits(5000);  // (a save the game just closed, still going to the disk)
    (void)qilin::host::file_writes().wait(std::chrono::seconds(10));  // (an F9 capture being written)
    std::fflush(stdout);
    std::fflush(stderr);
    flush_log();
    if (code == kExitRestart) {
        restart_process();  // (comes back only if it couldn't: the run ends as a quit)
        code = 0;
    }
    std::_Exit(code);
}

// A new guest thread: its registers from the context OSCreateThread filled
// in, then its entry point; when that returns, OSExitThread, as the link
// register OSCreateThread set sends it there.
void host_main(uint32_t t, uint32_t gen) {
    t_self = t, t_gen = gen;
    game_thread_started();
    try {
        wait_turn();
        Context c = g_template;
        set_thread_context(&c);
        {
            std::lock_guard l(g_lock);
            if (auto it = g_hosts.find(t); it != g_hosts.end()) it->second.ctx = &c;
        }
        for (unsigned i = 0; i < 32; ++i) {
            c.r[i] = ld(t + 4 * i);
            c.f[i] = dbl(uint64_t(ld(t + kCtxFpr + 8 * i)) << 32 | ld(t + kCtxFpr + 8 * i + 4));
            c.ps1[i] = dbl(uint64_t(ld(t + kCtxPs1 + 8 * i)) << 32 | ld(t + kCtxPs1 + 8 * i + 4));
        }
        for (unsigned i = 0; i < 8; ++i) c.spr[912 + i] = ld(t + kCtxGqr + 4 * i);
        c.cr = ld(t + kCtxCr), c.lr = ld(t + kCtxLr), c.ctr = ld(t + kCtxCtr), c.xer = ld(t + kCtxXer);
        // The thread starts with the interrupt enable its saved MSR gives it.
        set_interrupts_enabled((ld(t + kCtxSrr1) & kMsrEe) != 0);
        const uint32_t entry = ld(t + kCtxSrr0), exit_to = c.lr;
        call(c, entry, 0);
        if (c.ret != exit_to) bad_return(entry, c.ret);
        call(c, exit_to, 0);  // OSExitThread, with the entry's result in r3
        throw Stop{Stop::Unsupported, exit_to, t};  // OSExitThread came back
    } catch (const ThreadEnd&) {
        // Its context (a local here) is gone: reports mustn't read it.
        std::lock_guard l(g_lock);
        if (auto it = g_hosts.find(t); it != g_hosts.end() && it->second.gen == gen) it->second.ctx = nullptr;
        return;
    } catch (const Stop& s) {
        report_stop(s);
        end_process(1);
    } catch (const Exit& e) {
        end_process(e.code);
    }
}

bool dead(uint32_t t) {
    const uint16_t state = peek16(t + kState);
    return state == 0 || state == kMoribund;
}

// The stack OSCreateThread gave a thread: its base (the top) and its end (the lowest word), where
// it writes OS_THREAD_STACK_MAGIC, which the SDK's OSCheckActiveThreads looks for.
constexpr uint32_t kStackBase = 772, kStackEnd = 776, kStackMagic = 0xDEADBABEu;

// Whether a thread's end marker, seen in place before at this same stack end, is gone. A stack the
// game set up itself (the default thread's, or one made without OSCreateThread) may never have had
// the marker: a missing marker only means an overflow once it has been seen there.
std::mutex g_marker_lock;
std::map<uint32_t, uint32_t> g_marker_seen;  // thread -> the stack end its marker was seen at

bool marker_lost(uint32_t t, uint32_t end) {
    std::lock_guard l(g_marker_lock);
    if (ld(end) == kStackMagic) {
        g_marker_seen[t] = end;
        return false;
    }
    const auto it = g_marker_seen.find(t);
    return it != g_marker_seen.end() && it->second == end;
}

// A thread that has run past the end of its stack has overwritten whatever lies below it (often
// another thread's stack or a heap block), and the game goes wrong somewhere else, later: said
// once per thread and stack, at the switch away from it, where it is seen first.
void check_stack(uint32_t t, uint32_t sp) {
    static std::map<uint32_t, uint32_t> told;  // thread -> the stack end it was told for (one guest thread runs at a time)
    const uint32_t base = ld(t + kStackBase), end = ld(t + kStackEnd);
    if (!end || end % 4 || !guest_range_ok(end, 4) || base <= end) return;
    const bool marker = marker_lost(t, end), below = sp && sp < end;
    if (!marker && !below) return;
    if (const auto it = told.find(t); it != told.end() && it->second == end) return;
    told[t] = end;
    std::fprintf(stderr,
                 "qilin_run: guest thread %08X has run past the end of its stack (%08X-%08X%s): what lies below it is "
                 "overwritten\n",
                 t, end, base, below ? ", its stack pointer below it" : ", its end marker overwritten");
}

// OSLoadContext's part: run `next`, and come back when this thread is chosen
// again (as OSSaveContext returning 1 in the original).
void switch_to(uint32_t next) {
    if (next == t_self) return;
    ++stats().switches;
    bool self_dead;
    {
        std::lock_guard l(g_lock);
        // Whether this thread is ending is read before the run token goes:
        // after, the next thread may already be rewriting its OSThread.
        self_dead = dead(t_self);
        if (self_dead) g_hosts.erase(t_self);
        // Any other thread that has ended meanwhile (cancelled or exited by another thread:
        // OSCancelThread) will never run again, but its host thread waited for its turn for the
        // rest of the run, with its stack, until the OSThread was used for a new thread: told to
        // end now, as OSInitContext tells one.
        for (auto it = g_hosts.begin(); it != g_hosts.end();) {
            const uint32_t t = it->first;
            if (t != t_self && t != next && guest_range_ok(t, kState + 2) && dead(t)) {
                ++g_gen[t];
                g_turn[t].notify_all();
                it = g_hosts.erase(it);
            } else {
                ++it;
            }
        }
        const uint32_t gen = g_gen[next];
        auto it = g_hosts.find(next);
        if (it == g_hosts.end() || it->second.gen != gen) {
            g_hosts[next] = Host{gen};
            ++stats().threads_started;
            start_guest_thread([next, gen] { host_main(next, gen); });
        }
        g_running = next;
        // Under the lock: the variable's map node is stable, and the next
        // thread can't miss it (it tests g_running under this lock first).
        g_turn[next].notify_one();
    }
    if (self_dead) throw ThreadEnd{};
    wait_turn();
}

// Calls a lifted function from native code, keeping the caller's link
// register (lifted functions return to it through c.ret).
void guest_call(Context& c, uint32_t fn, uint32_t r3, uint32_t r4) {
    c.r[3] = r3, c.r[4] = r4;
    call_guest(c, fn);
}

void set_current_context(uint32_t ctx) {
    poke32(kCurrentContext, ctx);
    poke32(kCurrentContextPhys, ctx & 0x3FFFFFFFu);
    const uint32_t srr1 = ld(ctx + kCtxSrr1);
    poke32(ctx + kCtxSrr1, ld(kFpuContext) == ctx ? srr1 | kSrr1Fp : srr1 & ~kSrr1Fp);
}

void enqueue_tail(uint32_t t) {
    const uint32_t queue = g.run_queue + 8 * ld(t + kPriority);
    poke32(t + kQueue, queue);
    const uint32_t tail = ld(queue + 4);
    if (tail) poke32(tail + kNext, t);
    else poke32(queue, t);
    poke32(t + kPrev, tail);
    poke32(t + kNext, 0);
    poke32(queue + 4, t);
    poke32(g.bits, ld(g.bits) | 1u << (31 - ld(t + kPriority)));
    poke32(g.hint, 1);
}

uint32_t select_thread(Context& c, bool yield) {
    if (static_cast<int32_t>(ld(g.reschedule)) > 0) return 0;
    const uint32_t cur = ld(kCurrentThread);
    if (ld(kCurrentContext) != cur) return 0;  // in an interrupt handler's context
    if (cur) {
        if (peek16(cur + kState) == kRunning) {
            if (!yield) {
                const auto best = static_cast<int32_t>(std::countl_zero(ld(g.bits)));
                if (static_cast<int32_t>(ld(cur + kPriority)) <= best) return 0;
            }
            poke16(cur + kState, kReady);
            enqueue_tail(cur);
        }
        // The original saves the context unless the thread is inside an
        // exception, in which case it never comes back here. Interrupts
        // aren't delivered that way by this runtime.
        if (peek16(cur + kCtxState) & kCtxStateExc) throw Stop{Stop::Unsupported, g.select, cur};
        check_stack(cur, c.r[1]);
    }
    if (ld(g.bits) == 0) {
        // Idle, as the original: no current thread, the idle context, and
        // interrupts on until one makes a thread ready. If nothing could
        // ever do that, the game is stuck: stop and say so, with what each
        // thread waits for (the stop's own report has only this one's).
        guest_call(c, ld(g.callback), cur, 0);
        poke32(kCurrentThread, 0);
        set_current_context(g.idle);
        set_interrupts_enabled(true);
        while (ld(g.bits) == 0)
            if (!wait_and_deliver(c)) {
                std::fprintf(stderr, "qilin_run: no guest thread can run, and nothing is due that could make one ready:\n");
                report_threads();
                throw Stop{Stop::Idle, g.select, cur};
            }
        set_interrupts_enabled(false);
        static uint32_t clear = 0;
        if (!clear) clear = require_function("OSClearContext");
        guest_call(c, clear, g.idle, 0);
    }
    poke32(g.hint, 0);
    const auto p = static_cast<uint32_t>(std::countl_zero(ld(g.bits)));
    const uint32_t queue = g.run_queue + 8 * p, next = ld(queue), after = ld(next + kNext);
    if (after) poke32(after + kPrev, 0);
    else poke32(queue + 4, 0);
    poke32(queue, after);
    if (!after) poke32(g.bits, ld(g.bits) & ~(1u << (31 - p)));
    poke32(next + kQueue, 0);
    poke16(next + kState, kRunning);
    guest_call(c, ld(g.callback), ld(kCurrentThread), next);
    poke32(kCurrentThread, next);
    set_current_context(next);
    switch_to(next);
    return 0;
}

// ---- blocking natives (blocking.hpp) ----
// The calling guest thread sleeps through the SDK's own OSSleepThread on a thread queue it keeps
// on its stack (a frame of its own below the native's caller, its back chain kept, so a report
// walks past it), and an interrupt wakes it through OSWakeupThread: its state, its queue and its
// priority are the scheduler's own, as for any thread the SDK puts to sleep.
constexpr uint32_t kQueueFrame = 16;  // back chain, a pad word, then the OSThreadQueue (head, tail)
class GuestSleeper final : public Sleeper {
public:
    uint32_t sleep_fn = 0, wake_fn = 0;

    bool can_sleep(const Context& c) override {
#ifdef QILIN_DETERMINISTIC_TIME
        (void)c;
        return false;  // (the deterministic build keeps every read on the caller's thread, as before)
#else
        if (!sleep_fn || !wake_fn || !t_self || in_interrupt() || delivering()) return false;
        if (static_cast<int32_t>(ld(g.reschedule)) > 0) return false;  // the scheduler off (a posted handler among them)
        const uint32_t cur = ld(kCurrentThread);
        if (cur != t_self || ld(kCurrentContext) != cur || peek16(cur + kState) != kRunning) return false;
        return c.r[1] % 8 == 0 && c.r[1] > kQueueFrame && guest_range_ok(c.r[1] - kQueueFrame, kQueueFrame);
#endif
    }
    uint32_t open_queue(Context& c) override {
        const uint32_t sp = c.r[1] - kQueueFrame;
        poke32(sp, c.r[1]);
        poke32(sp + 4, 0);
        poke32(sp + 8, 0), poke32(sp + 12, 0);  // OSInitThreadQueue
        c.r[1] = sp;
        owners_[sp + 8] = Owner{t_self, t_gen};
        return sp + 8;
    }
    void close_queue(Context& c, uint32_t queue) override {
        owners_.erase(queue);
        c.r[1] = queue - 8 + kQueueFrame;  // (not the back chain read back: as it was, whatever the stack holds)
    }
    // The thread that opened the queue, not ended or made anew since (its generation), and still
    // waiting on it: a cancelled one's queue may be freed memory by now.
    bool still_asleep(Context&, uint32_t queue) override {
        const auto it = owners_.find(queue);
        if (it == owners_.end()) return false;
        const Owner o = it->second;  // (kept until its close: a later sleeper may have the same address)
        {
            std::lock_guard l(g_lock);
            if (g_gen[o.thread] != o.gen) return false;
        }
        return thread_sleeps_on(o.thread, queue);
    }
    void sleep(Context& c, uint32_t queue) override { guest_call(c, sleep_fn, queue, 0); }
    void wake(Context& c, uint32_t queue) override { guest_call(c, wake_fn, queue, 0); }
    void post(std::function<void(Context&)> handler) override {
        post_interrupt(std::move(handler), 1);  // (not 0: that is an "at once" answer, interrupts.hpp)
    }
    bool disable() override {
        const bool was = interrupts_enabled();
        set_interrupts_enabled(false);
        return was;
    }
    void restore(Context& c, bool enabled) override {
        set_interrupts_enabled(enabled);
        if (enabled) deliver_due(c);  // (as OSRestoreInterrupts turning them on: a safe point)
    }
    void expect(int delta) override { expect_host_interrupt(delta); }

private:
    struct Owner {
        uint32_t thread = 0, gen = 0;
    };
    std::map<uint32_t, Owner> owners_;  // queue -> the thread asleep on it (the run token's)
};
GuestSleeper& guest_sleeper() {
    static GuestSleeper* const s = new GuestSleeper;  // never destroyed: host threads may post through it at the end
    return *s;
}

// ---- SelectThread's globals, from its instructions ----
// D-form: opcode, rD/rS, rA, signed 16-bit displacement.
bool dform(uint32_t w, unsigned op, unsigned rd, unsigned ra, int32_t& d) {
    if (w >> 26 != op || ((w >> 21) & 31) != rd || ((w >> 16) & 31) != ra) return false;
    d = static_cast<int16_t>(w & 0xFFFF);
    return true;
}
constexpr unsigned kLwz = 32, kStw = 36, kAddi = 14, kAddis = 15;

}  // namespace

bool init_threads(const Context& boot) {
    g_template = boot;
    g.select = symbol_address("SelectThread");
    if (!g.select) {
        std::fprintf(stderr, "qilin_run: no function named SelectThread\n");
        return false;
    }
    const uint32_t r13 = boot.r[13];
    auto word = [](uint32_t off) { return ld(g.select + off); };
    int32_t d[8];
    const bool ok = dform(word(0x18), kLwz, 0, 13, d[0])          // lwz r0, Reschedule(r13)
                    && dform(word(0x64), kLwz, 3, 13, d[1])       // lwz r3, RunQueueBits(r13)
                    && dform(word(0x88), kAddis, 3, 0, d[2])      // lis r3, RunQueue@ha
                    && dform(word(0x90), kAddi, 3, 3, d[3])       // addi r3, r3, RunQueue@l
                    && dform(word(0xE8), kStw, 3, 13, d[4])       // stw r3, RunQueueHint(r13)
                    && dform(word(0x11C), kLwz, 12, 13, d[5])     // lwz r12, SwitchThreadCallback(r13)
                    && dform(word(0x138), kAddis, 3, 0, d[6])     // lis r3, IdleContext@ha
                    && dform(word(0x140), kAddi, 3, 3, d[7]);     // addi r3, r3, IdleContext@l
    if (!ok) {
        std::fprintf(stderr, "qilin_run: SelectThread (%08X) isn't the supported build's\n", g.select);
        return false;
    }
    g.reschedule = r13 + static_cast<uint32_t>(d[0]);
    g.bits = r13 + static_cast<uint32_t>(d[1]);
    g.run_queue = static_cast<uint32_t>(d[2]) * 0x10000u + static_cast<uint32_t>(d[3]);
    g.hint = r13 + static_cast<uint32_t>(d[4]);
    g.callback = r13 + static_cast<uint32_t>(d[5]);
    g.idle = static_cast<uint32_t>(d[6]) * 0x10000u + static_cast<uint32_t>(d[7]);
    g_report_threads = report_threads;
    // Blocking natives sleep through the SDK's own calls (both lifted in the supported build).
    GuestSleeper& s = guest_sleeper();
    s.sleep_fn = symbol_address("OSSleepThread");
    s.wake_fn = symbol_address("OSWakeupThread");
    if (s.sleep_fn && s.wake_fn) g_sleeper = &s;
    return true;
}

void adopt_boot_thread(const Context* c) {
    std::lock_guard l(g_lock);
    t_self = ld(kCurrentThread);
    t_gen = g_gen[t_self];
    g_hosts[t_self] = Host{t_gen, c};
    g_running = t_self;
}

namespace {
// More of OSThread, for the report: the suspend count, the base priority,
// the mutex it waits for, and the active list's link (every thread the OS
// knows, from OSCreateThread to its exit; its head in low memory).
constexpr uint32_t kSuspend = 716, kBasePriority = 724, kMutexWaited = 752, kActiveNext = 764;
constexpr uint32_t kActiveHead = 0x800000DCu;
constexpr uint16_t kWaiting = 4;

const char* state_name(uint16_t state) {
    switch (state) {
    case 0: return "not started or ended";
    case kReady: return "ready";
    case kRunning: return "running";
    case kWaiting: return "waiting";
    case kMoribund: return "ended, not yet joined";
    default: return "?";
    }
}

bool guest_word_ok(uint32_t a) { return a % 4 == 0 && guest_range_ok(a, 4); }

// What a waiting thread waits for, from what it sleeps on: VI's retrace queue, another thread's
// join queue (OSJoinThread), or a message queue's send or receive queue (OSMessageQueue: the
// send queue, the receive queue, the array, its size, the first and the count used). A queue in
// a structure of the game's own is only named.
constexpr uint32_t kJoinQueue = 744;
bool message_queue(uint32_t mq, uint32_t& count, uint32_t& used) {
    if (mq % 4 || !guest_range_ok(mq, 32)) return false;
    count = ld(mq + 20), used = ld(mq + 28);
    const uint32_t array = ld(mq + 16), first = ld(mq + 24);
    return count >= 1 && count <= 65536 && used <= count && first < count && guest_range_ok(array, 4 * count);
}

void say_wait(uint32_t t, uint32_t queue, const std::map<uint32_t, bool>& threads) {
    uint32_t count = 0, used = 0;
    if (queue == retrace_queue()) {
        std::fprintf(stderr, ", waiting for the next retrace (VIWaitForRetrace)");
    } else if (queue >= kJoinQueue && threads.contains(queue - kJoinQueue) && queue - kJoinQueue != t) {
        std::fprintf(stderr, ", waiting for thread %08X to end (OSJoinThread)", queue - kJoinQueue);
    } else if (message_queue(queue - 8, count, used) && used == 0) {
        std::fprintf(stderr, ", waiting to receive from message queue %08X (empty, room for %u)", queue - 8, count);
    } else if (message_queue(queue, count, used) && used == count) {
        std::fprintf(stderr, ", waiting to send to message queue %08X (full, %u messages)", queue, count);
    } else {
        std::fprintf(stderr, ", sleeping on queue %08X", queue);
    }
}

// The mutex a thread waits for (OSMutex: its queue, the thread holding it, how many times it is
// locked), and whether the threads holding it wait in turn for one the first holds: a deadlock,
// which on the console as here leaves them waiting for good.
void say_mutex(uint32_t t, uint32_t mutex) {
    if (mutex % 4 || !guest_range_ok(mutex, 16)) {
        std::fprintf(stderr, ", waiting for mutex %08X", mutex);
        return;
    }
    std::fprintf(stderr, ", waiting for mutex %08X (held by thread %08X, locked %d time(s))", mutex, ld(mutex + 8),
                 static_cast<int32_t>(ld(mutex + 12)));
    std::string cycle;
    uint32_t m = mutex;
    for (unsigned n = 0; n < 64; ++n) {
        const uint32_t owner = ld(m + 8);
        if (!owner || owner % 4 || !guest_range_ok(owner, kMutexWaited + 4)) return;
        char step[40];
        std::snprintf(step, sizeof step, " -> %08X -> %08X", m, owner);
        cycle += step;
        if (owner == t) {
            std::fprintf(stderr, ", in a deadlock: %08X%s", t, cycle.c_str());
            return;
        }
        m = ld(owner + kMutexWaited);
        if (!m || m % 4 || !guest_range_ok(m, 16)) return;
    }
}

void report_thread(uint32_t t, const Host* h, const std::map<uint32_t, bool>& threads) {
    if (!guest_range_ok(t, kStackEnd + 4)) {
        std::fprintf(stderr, "qilin_run: guest thread %08X: outside guest memory\n", t);
        return;
    }
    const uint16_t state = peek16(t + kState);
    const uint32_t mutex = ld(t + kMutexWaited), queue = ld(t + kQueue);
    // A ready thread with a suspend count isn't in any run queue (OSSuspendThread takes it out, and
    // OSCreateThread makes a thread so): it never runs until OSResumeThread. It read as "ready",
    // where a stuck game is often waiting on just such a thread.
    const int32_t suspended = static_cast<int32_t>(ld(t + kSuspend));
    const char* name = state == kReady && suspended > 0 ? "suspended (ready once resumed: OSResumeThread)" : state_name(state);
    std::fprintf(stderr, "qilin_run: guest thread %08X: %s (state %u), priority %u (base %u), suspended %d time(s)", t, name, state,
                 ld(t + kPriority), ld(t + kBasePriority), suspended);
    if (state == kWaiting && queue && queue != mutex) say_wait(t, queue, threads);  // (a mutex's queue: said below)
    else if (queue) std::fprintf(stderr, ", in queue %08X", queue);
    if (mutex) say_mutex(t, mutex);
    // Its stack, and whether it has run past the end (the end marker OSCreateThread wrote is gone,
    // or the stack pointer, as last synced, is outside it).
    const uint32_t base = ld(t + kStackBase), end = ld(t + kStackEnd);
    if (end && end % 4 == 0 && base > end && guest_range_ok(end, 4)) {
        std::fprintf(stderr, ", stack %08X-%08X", end, base);
        if (marker_lost(t, end)) std::fprintf(stderr, " (its end marker is overwritten: it has overflowed)");
        else if (h && h->ctx && (h->ctx->r[1] < end || h->ctx->r[1] > base))
            std::fprintf(stderr, " (its stack pointer %08X is outside it)", h->ctx->r[1]);
    }
    // (A host thread goes when its guest thread ends: one without, not ended, hasn't run yet.)
    const bool ended = state == 0 || state == kMoribund;
    std::fprintf(stderr, "%s\n", !h && !ended      ? " (it hasn't run yet)"
                                 : t == g_running ? " (its host thread has the run token; stack as last synced)"
                                                  : "");
    if (h && h->ctx) report_stack(*h->ctx);
}
}  // namespace

void report_threads() {
    std::lock_guard l(g_lock);
    std::fprintf(stderr, "qilin_run: scheduler: current thread %08X, run queue bits %08X, reschedule %d, hint %u\n",
                 ld(kCurrentThread), ld(g.bits), static_cast<int32_t>(ld(g.reschedule)), ld(g.hint));
    // Every thread on the OS's active list, the ones that never ran (created and still suspended,
    // often what a stuck game waits on) included, then any host thread's that isn't on it.
    std::map<uint32_t, bool> told;
    std::vector<uint32_t> order;
    uint32_t t = guest_word_ok(kActiveHead) ? ld(kActiveHead) : 0;
    for (unsigned n = 0; t && n < 256 && !told.contains(t); ++n) {
        told[t] = true;
        order.push_back(t);
        t = guest_range_ok(t + kActiveNext, 4) ? ld(t + kActiveNext) : 0;
    }
    for (const auto& entry : g_hosts)
        if (!told.contains(entry.first)) told[entry.first] = true, order.push_back(entry.first);
    for (const uint32_t each : order) {
        const auto it = g_hosts.find(each);
        report_thread(each, it == g_hosts.end() ? nullptr : &it->second, told);
    }
}

void wait_forever() {
    static std::condition_variable never;  // nothing notifies it
    std::unique_lock l(g_lock);
    for (;;) never.wait(l);
}

QILIN_NATIVE(SelectThread) { c.r[3] = select_thread(c, c.r[3] != 0); }

QILIN_NATIVE(OSSetCurrentContext) { set_current_context(c.r[3]); }

// On the console it loads a context and never returns. Lifted code calls it
// only to end an interrupt handler (the decrementer callback): that unwinds
// to the delivery, which puts the interrupted registers back. Anywhere else
// it would be a context switch this runtime doesn't make: stop.
QILIN_NATIVE(OSLoadContext) {
    if (!delivering()) throw Stop{Stop::Unsupported, c.lr - 4, c.r[3]};
    throw Resume{};
}

// OSInitContext(context, entry, stack), as the supported build's: the entry
// in SRR0, the stack, the small-data bases, everything else cleared, then
// OSClearContext. It also starts a new generation of the context, so a host
// thread still waiting on the old one ends instead of resuming.
QILIN_NATIVE(OSInitContext) {
    const uint32_t ctx = c.r[3];
    poke32(ctx + kCtxSrr0, c.r[4]);
    poke32(ctx + 4, c.r[5]);
    poke32(ctx + kCtxSrr1, 0x9032u);
    poke32(ctx + kCtxCr, 0);
    poke32(ctx + kCtxXer, 0);
    poke32(ctx + 8, c.r[2]);
    poke32(ctx + 52, c.r[13]);
    for (unsigned r = 3; r < 32; ++r)
        if (r != 13) poke32(ctx + 4 * r, 0);
    for (unsigned i = 0; i < 8; ++i) poke32(ctx + kCtxGqr + 4 * i, 0);
    poke16(ctx + kCtxMode, 0);
    poke16(ctx + kCtxState, 0);
    if (ld(kFpuContext) == ctx) poke32(kFpuContext, 0);
    {
        // A host thread still waiting on the old generation wakes and ends.
        std::lock_guard l(g_lock);
        ++g_gen[ctx];
        g_turn[ctx].notify_all();
    }
}

}  // namespace qilin::rt
