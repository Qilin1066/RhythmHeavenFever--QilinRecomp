// Blocking natives (blocking.hpp): the caller gives up the run token while the host works, and is
// woken by an interrupt on another guest thread. A scheduler of two guest threads on two host
// threads, one run token between them, stands in for threads.cpp's.
#include "blocking.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

using qilin::rt::Context;
using qilin::rt::HostOp;
using qilin::rt::sleep_for_host;

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) ++failures;
}

thread_local int t_who = 1;  // which guest thread this host thread runs: 1 the caller, 2 the other

// Guest thread 1 (the caller) and 2: the run token is `token`. Thread 1 sleeping hands it to 2,
// which runs its part, then takes what is posted at its safe points and gives the token back once
// thread 1 is woken (a higher priority than its own).
class TwoThreads final : public qilin::rt::Sleeper {
public:
    std::mutex m;
    std::condition_variable cv;
    int token = 1;
    std::deque<std::function<void(Context&)>> posted;
    uint32_t asleep_on = 0;
    bool woken1 = false, enabled = true, allow = true, throw_in_sleep = false;
    // Thread 1 cancelled by thread 2 while asleep (taken off its queue), its host thread told to end
    // only after the work's interrupt has run (threads.cpp's sweep at the next switch).
    bool cancelled = false, gone = false;
    int sleeps = 0, wakes = 0, expected = 0, handled = 0;

    struct Gone {};  // the caller's host thread told to end while asleep (threads.cpp's ThreadEnd)

    bool can_sleep(const Context&) override { return allow; }
    uint32_t open_queue(Context& c) override {
        c.r[1] -= 16;
        return c.r[1] + 8;
    }
    void close_queue(Context& c, uint32_t queue) override { c.r[1] = queue + 8; }
    void sleep(Context&, uint32_t queue) override {
        std::unique_lock l(m);
        ++sleeps;
        if (throw_in_sleep) throw Gone{};
        asleep_on = queue, woken1 = false;
        token = 2;
        cv.notify_all();
        cv.wait(l, [this] { return token == 1 || gone; });
        if (gone) throw Gone{};
    }
    bool still_asleep(Context&, uint32_t queue) override {
        const std::lock_guard l(m);
        return asleep_on == queue;
    }
    void cancel1() {
        const std::lock_guard l(m);
        asleep_on = 0, cancelled = true;
        cv.notify_all();
    }
    void wake(Context&, uint32_t queue) override {
        const std::lock_guard l(m);
        ++wakes;
        if (asleep_on == queue) asleep_on = 0, woken1 = true;
        cv.notify_all();
    }
    void post(std::function<void(Context&)> handler) override {
        const std::lock_guard l(m);
        posted.push_back(std::move(handler));
        cv.notify_all();
    }
    bool disable() override {
        const bool was = enabled;
        enabled = false;
        return was;
    }
    void restore(Context&, bool on) override { enabled = on; }
    void expect(int delta) override {
        const std::lock_guard l(m);
        expected += delta;
    }

    // Guest thread 2: waits for the token, runs `part`, then its safe points until thread 1 is woken.
    void other(const std::function<void()>& part) {
        t_who = 2;
        Context c2;
        {
            std::unique_lock l(m);
            cv.wait(l, [this] { return token == 2; });
        }
        part();
        for (;;) {
            std::function<void(Context&)> handler;
            {
                std::unique_lock l(m);
                cv.wait(l, [this] { return !posted.empty() || woken1 || (cancelled && handled > 0); });
                if (posted.empty()) {
                    if (woken1) token = 1;
                    else gone = true;  // (cancelled: its host thread ends now)
                    cv.notify_all();
                    return;
                }
                handler = std::move(posted.front());
                posted.pop_front();
            }
            handler(c2);
            const std::lock_guard l(m);
            ++handled;
        }
    }
};

}  // namespace

int main() {
    using namespace std::chrono_literals;
    constexpr uint32_t kStack = 0x80001000u;

    // The host work holds until the other guest thread has run: it can only run if the caller gave
    // up the token. The bytes reach the "guest buffer" at the interrupt, on the other thread, before
    // the caller is back; not while the host works.
    {
        TwoThreads s;
        Context c;
        c.r[1] = kStack;
        std::vector<int> guest(4, 0);
        std::mutex latch_m;
        std::condition_variable latch;
        bool release = false, saw_busy = false, saw_untouched = false;
        int finishes = 0, finished_on = 0;
        auto op = std::make_shared<HostOp>();
        op->finish = [&] {
            ++finishes, finished_on = t_who;
            guest = {1, 2, 3, 4};
        };
        std::thread other([&] {
            s.other([&] {
                saw_busy = !op->is_worked();
                saw_untouched = guest == std::vector<int>(4, 0);
                const std::lock_guard l(latch_m);
                release = true;
                latch.notify_all();
            });
        });
        std::thread worker;
        const bool slept = sleep_for_host(c, op, [&](std::function<void()> done) {
            worker = std::thread([&latch_m, &latch, &release, done] {
                std::unique_lock l(latch_m);
                latch.wait(l, [&release] { return release; });
                l.unlock();
                done();
            });
        }, &s);
        other.join();
        worker.join();
        check(slept && saw_busy, "the caller sleeps: another guest thread runs while the host works");
        check(saw_untouched && finishes == 1 && finished_on == 2 && guest == std::vector<int>({1, 2, 3, 4}),
              "the work's guest writes are made once, at its interrupt on the running thread, not while it works");
        check(s.wakes == 1 && s.expected == 0 && s.enabled && c.r[1] == kStack && op->woken,
              "the caller is woken once, comes back with its stack and interrupt enable as they were, nothing left expected");
    }

    // Work that ends before the caller has gone to sleep (its interrupt posted at once): the
    // wake-up isn't lost, as the check and the sleep are made with interrupts off.
    {
        TwoThreads s;
        Context c;
        c.r[1] = kStack;
        int finishes = 0;
        auto op = std::make_shared<HostOp>();
        op->finish = [&] { ++finishes; };
        std::thread other([&] { s.other([] {}); });
        bool posted_before_sleep = false;
        const bool slept = sleep_for_host(c, op, [&](std::function<void()> done) {
            done();
            posted_before_sleep = s.posted.size() == 1 && !s.enabled;
        }, &s);
        other.join();
        check(slept && posted_before_sleep && finishes == 1 && s.sleeps == 1 && s.wakes == 1,
              "work done before the sleep: its interrupt still wakes the caller, which sleeps once");
    }

    // Another guest thread needing what the work changes (a NAND call on the same files) settles it
    // first: it waits for the host and finishes it; the interrupt later finds it finished.
    {
        TwoThreads s;
        Context c;
        c.r[1] = kStack;
        int finishes = 0, finished_on = 0;
        bool settled_first = false;
        auto op = std::make_shared<HostOp>();
        op->finish = [&] { ++finishes, finished_on = t_who; };
        std::thread other([&] {
            s.other([&] {
                op->settle();
                settled_first = finishes == 1 && op->finished();
            });
        });
        std::thread worker;
        const bool slept = sleep_for_host(c, op, [&](std::function<void()> done) {
            worker = std::thread([done] {
                std::this_thread::sleep_for(20ms);
                done();
            });
        }, &s);
        other.join();
        worker.join();
        check(slept && settled_first && finishes == 1 && finished_on == 2 && s.wakes == 1,
              "another thread settles the work first: finished once, by it; the caller still woken");
    }

    // Where the caller can't sleep (an interrupt handler, the scheduler off): nothing is started;
    // the native does the work itself, as before.
    {
        TwoThreads s;
        s.allow = false;
        Context c;
        c.r[1] = kStack;
        bool started = false;
        auto op = std::make_shared<HostOp>();
        const bool slept = sleep_for_host(c, op, [&](std::function<void()>) { started = true; }, &s);
        check(!slept && !started && s.sleeps == 0 && s.expected == 0 && s.enabled && c.r[1] == kStack,
              "a caller that can't sleep: nothing started, nothing changed");
        check(!sleep_for_host(c, op, [&](std::function<void()>) { started = true; }, nullptr) && !started,
              "no scheduler yet (before the OS's threads): nothing started");
    }

    // The caller's host thread ended while it slept (its thread cancelled, its OSThread reused):
    // the interrupt still finishes the work (the DMA's bytes land), but wakes nothing (its queue,
    // on that thread's stack, is gone).
    {
        TwoThreads s;
        s.throw_in_sleep = true;
        Context c;
        c.r[1] = kStack;
        int finishes = 0;
        auto op = std::make_shared<HostOp>();
        op->finish = [&] { ++finishes; };
        std::thread worker;
        bool ended = false;
        try {
            (void)sleep_for_host(c, op, [&](std::function<void()> done) { worker = std::thread([done] { done(); }); }, &s);
        } catch (const TwoThreads::Gone&) {
            ended = true;
        }
        worker.join();
        for (auto& handler : s.posted) handler(c);
        check(ended && op->abandoned.load() && finishes == 1 && s.wakes == 0 && s.expected == 0,
              "a caller ended while asleep: its work finished, nobody woken");
    }

    // The caller cancelled while asleep (OSCancelThread takes it off its queue; its stack may be
    // freed and used again), its host thread told to end only later: the work's interrupt still
    // finishes the work but doesn't wake the queue, which isn't the caller's any more.
    {
        TwoThreads s;
        Context c;
        c.r[1] = kStack;
        int finishes = 0;
        auto op = std::make_shared<HostOp>();
        op->finish = [&] { ++finishes; };
        std::thread worker;
        std::thread other([&] { s.other([&] { s.cancel1(); }); });
        bool ended = false;
        try {
            (void)sleep_for_host(c, op, [&](std::function<void()> done) {
                worker = std::thread([&s, done] {
                    {
                        std::unique_lock l(s.m);
                        s.cv.wait(l, [&s] { return s.cancelled; });
                    }
                    done();
                });
            }, &s);
        } catch (const TwoThreads::Gone&) {
            ended = true;
        }
        other.join();
        worker.join();
        check(ended && finishes == 1 && s.wakes == 0 && s.expected == 0,
              "a caller cancelled while asleep: its work finished, its old queue not woken");
    }

    // A start that fails before handing the work on (no thread for it): nothing was started, so
    // false, the native does the work itself, and the stack, the interrupt enable and the idle
    // loop's count are as they were.
    {
        TwoThreads s;
        Context c;
        c.r[1] = kStack;
        auto op = std::make_shared<HostOp>();
        bool slept = true, escaped = false;
        try {
            slept = sleep_for_host(c, op, [](std::function<void()>) { throw std::runtime_error("no thread"); }, &s);
        } catch (...) {
            escaped = true;
        }
        check(!escaped && !slept && s.sleeps == 0 && s.expected == 0 && s.enabled && c.r[1] == kStack && s.posted.empty(),
              "a start that fails: false, nothing left changed (interrupts on, the stack and the idle count as they were)");
    }
    // One that fails after its work has begun (done already called): the caller still sleeps for
    // the interrupt that is coming, and is woken.
    {
        TwoThreads s;
        Context c;
        c.r[1] = kStack;
        int finishes = 0;
        auto op = std::make_shared<HostOp>();
        op->finish = [&] { ++finishes; };
        std::thread other([&] { s.other([] {}); });
        bool slept = false, escaped = false;
        try {
            slept = sleep_for_host(c, op, [](std::function<void()> done) {
                done();
                throw std::runtime_error("after the hand-off");
            }, &s);
        } catch (...) {
            escaped = true;
        }
        if (escaped) {  // (unfixed: the caller never slept; let thread 2 go)
            const std::lock_guard l(s.m);
            s.token = 2, s.woken1 = true;
            s.cv.notify_all();
        }
        other.join();
        check(!escaped && slept && finishes == 1 && s.wakes == 1 && s.expected == 0 && s.enabled && c.r[1] == kStack,
              "a start that fails after the hand-off: the caller sleeps and is woken as usual");
    }

    // What the scheduler's check reads: a thread waiting (OSThread state 4) on that queue.
    {
        std::vector<uint8_t> memory(0x1000, 0);
        qilin::rt::g_mem = memory.data() - 0x80000000u;
        constexpr uint32_t thread = 0x80000100u, queue = 0x80000F08u;
        auto state = [&](uint16_t v) { qilin::rt::poke16(thread + qilin::rt::kOsThreadState, v); };
        qilin::rt::poke32(thread + qilin::rt::kOsThreadQueue, queue);
        state(qilin::rt::kOsThreadWaiting);
        const bool waiting = qilin::rt::thread_sleeps_on(thread, queue);
        const bool other_queue = qilin::rt::thread_sleeps_on(thread, queue + 8);
        state(1);  // ready: woken, or cancelled and made anew
        const bool ready = qilin::rt::thread_sleeps_on(thread, queue);
        state(qilin::rt::kOsThreadWaiting);
        qilin::rt::poke32(thread + qilin::rt::kOsThreadQueue, 0);  // cancelled: off its queue
        const bool off = qilin::rt::thread_sleeps_on(thread, queue);
        const bool outside = qilin::rt::thread_sleeps_on(0x10u, queue);
        qilin::rt::g_mem = nullptr;
        check(waiting && !other_queue && !ready && !off && !outside,
              "a thread counts as asleep on a queue only while waiting on that very queue");
    }

    return failures ? 1 : 0;
}
