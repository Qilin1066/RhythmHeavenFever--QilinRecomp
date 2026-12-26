// Pausing the game (pause.hpp). Runtime code: no std::format.
#include "pause.hpp"

#include <atomic>
#include <condition_variable>
#include <mutex>

#include "guest.hpp"

namespace qilin::rt {

namespace {

std::mutex g_mutex;
std::condition_variable g_changed;
bool g_requested = false, g_parked = false;
std::atomic<bool> g_requested_fast{false};  // read once a frame without the lock
std::atomic<uint64_t> g_frames{0};          // the frames the game has ended (the watchdog's)
// Who asks (under g_mutex): the menu, on iPadOS and Android the app being
// in the background, and on iPadOS the system having interrupted the sound.
// The game parks while any of them does.
constexpr unsigned kForMenu = 1;
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
constexpr unsigned kForBackground = 2;
#endif
#if defined(QILIN_IOS)
constexpr unsigned kForInterruption = 4;
#endif
constexpr unsigned kForFocus = 8;
constexpr unsigned kForLostDevice = 16;
unsigned g_askers = 0;

void ask(unsigned who, bool on) {
    {
        std::lock_guard l(g_mutex);
        g_askers = on ? g_askers | who : g_askers & ~who;
        g_requested = g_askers != 0;
        g_requested_fast.store(g_requested, std::memory_order_release);
    }
    g_changed.notify_all();
}

}  // namespace

void request_pause(bool on) { ask(kForMenu, on); }
void request_focus_pause(bool on) { ask(kForFocus, on); }
void request_lost_pause(bool on) { ask(kForLostDevice, on); }
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
void request_background_pause(bool on) { ask(kForBackground, on); }
#endif
#if defined(QILIN_IOS)
void request_interruption_pause(bool on) { ask(kForInterruption, on); }
#endif

bool pause_requested() { return g_requested_fast.load(std::memory_order_acquire); }

bool game_parked() {
    std::lock_guard l(g_mutex);
    return g_parked;
}

uint64_t frames_ended() { return g_frames.load(std::memory_order_relaxed); }

void park_if_requested() {
    g_frames.fetch_add(1, std::memory_order_relaxed);
    if (!g_requested_fast.load(std::memory_order_acquire)) return;
    std::unique_lock l(g_mutex);
    if (!g_requested) return;
    // The game's clock stands still for every thread while parked (timebase.cpp), and goes on
    // from here after: the game doesn't see the pause go by, and a disc read finishing meanwhile
    // is due as soon after the pause as it would have been without it.
    freeze_time_base();
    g_parked = true;
    g_changed.notify_all();
    g_changed.wait(l, [] { return !g_requested; });
    g_parked = false;
    thaw_time_base();
}

}  // namespace qilin::rt
