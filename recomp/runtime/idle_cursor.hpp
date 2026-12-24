#pragma once

// The system's mouse cursor hides after three seconds without the mouse over
// the focused window. Any use of the mouse, another window with the focus or
// the pointer leaving the window shows it again; a button held keeps it.
#include <SDL3/SDL.h>
#include <cstdint>

namespace qilin {

class IdleCursor {
public:
    static constexpr uint64_t kRestMs = 3000;

    // Every event of the window's, before anything takes it.
    void event(const SDL_Event& e) {
        if ((e.type == SDL_EVENT_MOUSE_MOTION && (e.motion.xrel != 0 || e.motion.yrel != 0)) ||
            e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP ||
            e.type == SDL_EVENT_MOUSE_WHEEL || e.type == SDL_EVENT_WINDOW_MOUSE_ENTER ||
            e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
            active_at_ = SDL_GetTicks();
            show(true);
        }
    }
    // After each pass of the events.
    void update(SDL_Window* window) {
        const uint64_t now = SDL_GetTicks();
        const bool rests = window && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) && SDL_GetMouseFocus() == window &&
                           SDL_GetMouseState(nullptr, nullptr) == 0 && !SDL_GetWindowRelativeMouseMode(window);
        if (!rests) active_at_ = now;
        show(now - active_at_ < kRestMs);
    }
    bool hidden() const { return hidden_; }

private:
    void show(bool shown) {
        if (shown != hidden_) return;
        if (shown ? SDL_ShowCursor() : SDL_HideCursor()) hidden_ = !shown;
    }
    uint64_t active_at_ = SDL_GetTicks();
    bool hidden_ = false;
};

}  // namespace qilin
