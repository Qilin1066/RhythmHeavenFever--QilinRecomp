// The phone's heat, battery saver and motor (phone.hpp). Runtime code: no std::format.
#include "phone.hpp"

#if defined(QILIN_ANDROID)
#include <android/thermal.h>

#include <SDL3/SDL.h>
#elif defined(QILIN_IOS)
#include <objc/message.h>
#include <objc/runtime.h>
#endif
#include <atomic>
#include <cstdint>

#if defined(QILIN_ANDROID) || defined(QILIN_IOS)
namespace qilin::rt::phone {

#if defined(QILIN_IOS)
namespace {
id process_info() {
    static const id info = [] {
        const auto type = objc_getClass("NSProcessInfo");
        return type ? reinterpret_cast<id (*)(Class, SEL)>(objc_msgSend)(type, sel_registerName("processInfo")) : id{};
    }();
    return info;
}

bool low_power_mode() {
    const id info = process_info();
    return info && reinterpret_cast<BOOL (*)(id, SEL)>(objc_msgSend)(info, sel_registerName("isLowPowerModeEnabled"));
}
}  // namespace
#endif

namespace {
std::atomic<bool> g_hot{false}, g_saving{false};

// Android's thermal status, 0 none to 6 shutdown; an iPad's in the same scale.
int thermal_status() {
#if defined(QILIN_ANDROID)
    static AThermalManager* const manager = AThermal_acquireManager();  // (for as long as the program runs)
    const int status = manager ? static_cast<int>(AThermal_getCurrentThermalStatus(manager)) : 0;
    return status > 0 ? status : 0;
#else
    // [NSProcessInfo.processInfo thermalState]: 0 nominal, 1 fair, 2 serious, 3 critical.
    const id info = process_info();
    if (!info) return 0;
    const long state = reinterpret_cast<long (*)(id, SEL)>(objc_msgSend)(info, sel_registerName("thermalState"));
    return state <= 0 ? 0 : state == 1 ? 1 : static_cast<int>(state) + 1;  // (serious: Android's severe)
#endif
}
}  // namespace

bool look() {
    const bool was = g_hot.load(std::memory_order_relaxed), now = hot_after(was, thermal_status());
    g_hot.store(now, std::memory_order_relaxed);
#if defined(QILIN_IOS)
    const bool saving_now = low_power_mode();
    const bool saving_was = g_saving.exchange(saving_now, std::memory_order_relaxed);
#endif
#if defined(QILIN_IOS)
    return (now || saving_now) != (was || saving_was);
#else
    return now != was;
#endif
}
void set_saving(bool on) { g_saving.store(on, std::memory_order_relaxed); }
bool sparing() { return g_hot.load(std::memory_order_relaxed) || g_saving.load(std::memory_order_relaxed); }

#if defined(QILIN_ANDROID)
void rumble(bool on, unsigned strength) {
    static SDL_Haptic* motor = nullptr;  // (for as long as the program runs)
    static bool asked = false, playing = false;
    static uint64_t again = 0;
    if (!on && !playing) return;
    if (!asked) {
        asked = true;
        int count = 0;
        SDL_HapticID* ids = SDL_InitSubSystem(SDL_INIT_HAPTIC) ? SDL_GetHaptics(&count) : nullptr;
        for (int i = 0; ids && i < count && !motor; ++i) {
            motor = SDL_OpenHaptic(ids[i]);
            if (motor && !SDL_InitHapticRumble(motor)) SDL_CloseHaptic(motor), motor = nullptr;
        }
        SDL_free(ids);
    }
    if (!motor) return;
    const uint64_t now = SDL_GetTicks();
    if (!on || strength == 0) {
        if (playing) SDL_StopHapticRumble(motor);
        playing = false;
    } else if (!playing || now >= again) {  // (each call goes to the system's vibrator service: five a second at most)
        SDL_PlayHapticRumble(motor, float(strength) / 100.0f, 300);
        playing = true, again = now + 200;
    }
}
#endif

}  // namespace qilin::rt::phone
#endif
