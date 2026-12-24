// Memory and threads the system refuses for a moment (short_memory.hpp). Runtime code: no std::format.
#include "short_memory.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <new>

namespace qilin::rt {
namespace {
constexpr int kTries = 40;
constexpr auto kPause = std::chrono::milliseconds(50);
constexpr int64_t kGivenUpMs = 10'000;
std::atomic<int64_t> g_given_up{0};  // when the last wait ended in vain (0: never)

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() + 1;
}
void refused() {
    if (!wait_for_memory()) throw std::bad_alloc();  // (operator new calls this again and again until it throws)
}
}  // namespace

void watch_memory() { std::set_new_handler(refused); }

bool wait_for_memory() {
    // Nothing is logged here: the log needs memory of its own, and a lock its caller may hold.
    thread_local int tries = 0;
    thread_local int64_t last = 0;
    const int64_t now = now_ms(), given_up = g_given_up.load(std::memory_order_relaxed);
    if (given_up && now - given_up < kGivenUpMs) return false;
    if (now - last > 1000) tries = 0;  // (another request: one's calls are 50 ms apart)
    if (++tries > kTries) {
        tries = 0;
        g_given_up.store(now, std::memory_order_relaxed);
        return false;
    }
    std::this_thread::sleep_for(kPause);
    last = now_ms();
    return true;
}

bool started_aside(const char* what, void (*body)()) {
    try {
        std::thread(body).detach();
        return true;
    } catch (const std::system_error&) {
        std::fprintf(stderr, "qilin_run: the system gives no thread for %s: the game goes on without\n", what);
        return false;
    }
}

}  // namespace qilin::rt
