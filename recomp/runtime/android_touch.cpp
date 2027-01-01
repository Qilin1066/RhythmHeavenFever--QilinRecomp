// The Android touch controls' bridge (android_touch.hpp). The state is a few
// atomics, written by Android's UI thread and the main thread and read by
// the game's; the JNI functions are the app's GameActivity's natives
// (QILIN_ANDROID builds only: the desktop's test checks the rest).
// Runtime code: no std::format.
#include "android_touch.hpp"

#include <atomic>

#include "phone.hpp"
#include "touch.hpp"

#if defined(QILIN_ANDROID)
#include <jni.h>

#include "gx_vulkan.hpp"
#endif

namespace qilin::rt::android_touch {

namespace {

std::atomic<uint32_t> g_held{0};
// The buttons a finger pressed since the last remote report (take_taps): Android hands the app
// its touches in batches, once a display frame, so a quick tap's landing and lifting can come
// together, microseconds apart, and between two 5 ms reports; the report never saw it.
std::atomic<uint32_t> g_taps{0};
// Off until the activity says otherwise (nativeConfigure, at its start).
std::atomic<bool> g_enabled{false}, g_resumed{false};
// The menu is open or opening (the main thread's), or asked for by the
// Settings button and not yet seen by the main thread.
std::atomic<bool> g_menu{false}, g_request{false};

}  // namespace

uint16_t buttons() {
    const bool menu = g_menu.load(std::memory_order_acquire) || g_request.load(std::memory_order_acquire);
    return touch_buttons(g_held.load(std::memory_order_acquire), g_enabled.load(std::memory_order_acquire),
                         g_resumed.load(std::memory_order_acquire), menu);
}

uint16_t take_taps() {
    const uint32_t taps = g_taps.exchange(0, std::memory_order_acq_rel);
    const bool menu = g_menu.load(std::memory_order_acquire) || g_request.load(std::memory_order_acquire);
    return touch_buttons(taps, g_enabled.load(std::memory_order_acquire), g_resumed.load(std::memory_order_acquire), menu);
}

bool take_menu_request() { return g_request.exchange(false, std::memory_order_acq_rel); }

void set_menu(bool active) {
    // The menu took the fingers: what they held before goes, so nothing is
    // held when it closes (the overlay sends again as fingers land).
    if (active) g_held.store(0, std::memory_order_release);
    // Only as the menu is up or closes: the main loop says so at every pass, and with the menu
    // closed each pass dropped a quick tap the game's next report hadn't taken yet.
    if (active || g_menu.load(std::memory_order_acquire)) g_taps.store(0, std::memory_order_release);
    g_menu.store(active, std::memory_order_release);
}

void set_buttons(uint32_t held) {
    // The press goes into the taps before the buttons are held: the report reads what is held,
    // then takes the taps, so a press it sees held has its tap in the same report. The other way
    // round, a report in between saw the finger held with no tap, and the tap came a report later.
    // (Only this thread writes fingers; the others only let go of everything.)
    const uint32_t before = g_held.load(std::memory_order_acquire);
    // (Not while the menu has the fingers: a tap there would reach the game as it closed.)
    if (const uint32_t pressed = held & ~before; pressed && !menu_active()) g_taps.fetch_or(pressed, std::memory_order_acq_rel);
    g_held.store(held, std::memory_order_release);
}

void configure(bool touch) {
    g_held.store(0, std::memory_order_release);
    g_taps.store(0, std::memory_order_release);
    g_enabled.store(touch, std::memory_order_release);
}

void set_resumed(bool resumed) {
    g_held.store(0, std::memory_order_release);
    g_taps.store(0, std::memory_order_release);
    g_resumed.store(resumed, std::memory_order_release);
}

void request_menu() {
    g_held.store(0, std::memory_order_release);
    g_taps.store(0, std::memory_order_release);
    g_request.store(true, std::memory_order_release);
}

bool menu_active() { return g_menu.load(std::memory_order_acquire) || g_request.load(std::memory_order_acquire); }

}  // namespace qilin::rt::android_touch

#if defined(QILIN_ANDROID)
// GameActivity's natives (io.github.qilin1066.beatthebeat), on Android's UI thread.
extern "C" {
JNIEXPORT void JNICALL Java_io_github_qilin1066_beatthebeat_GameActivity_nativeTouch(JNIEnv*, jclass, jint buttons) {
    qilin::rt::android_touch::set_buttons(static_cast<uint32_t>(buttons));
}
JNIEXPORT void JNICALL Java_io_github_qilin1066_beatthebeat_GameActivity_nativeConfigure(JNIEnv*, jclass, jboolean touch) {
    qilin::rt::android_touch::configure(touch != JNI_FALSE);
}
JNIEXPORT void JNICALL Java_io_github_qilin1066_beatthebeat_GameActivity_nativeResumed(JNIEnv*, jclass, jboolean resumed) {
    qilin::rt::android_touch::set_resumed(resumed != JNI_FALSE);
}
// Bit 0: the settings menu is open or asked for (the overlay hides, the Settings button says Close).
JNIEXPORT jint JNICALL Java_io_github_qilin1066_beatthebeat_GameActivity_nativeUiState(JNIEnv*, jclass) {
    return qilin::rt::android_touch::menu_active() ? 1 : 0;
}
JNIEXPORT void JNICALL Java_io_github_qilin1066_beatthebeat_GameActivity_nativeSettings(JNIEnv*, jclass) {
    qilin::rt::android_touch::request_menu();
}
JNIEXPORT void JNICALL Java_io_github_qilin1066_beatthebeat_GameActivity_nativeSaving(JNIEnv*, jclass, jboolean saving) {
    qilin::rt::phone::set_saving(saving != JNI_FALSE);
}
JNIEXPORT void JNICALL Java_io_github_qilin1066_beatthebeat_GameActivity_nativeSurfaceCreated(JNIEnv*, jclass) {
    qilin::rt::gx::window_replaced();
}
}
#endif
