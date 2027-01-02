// The Wii Remote on a touch screen where no app draws it over the game (iPad, Windows tablets, handheld computers): the
// buttons' places and what the fingers hold. The Android app has its own (TouchLayout.java). host.cpp hands it the
// fingers and plays it as the keyboard's Wii Remote, menu.cpp draws it. A finger on the picture beside them all is the
// mouse's click, as it was (A, unless the player set another). No SDL here (qilin_host_rules_test).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "input.hpp"

namespace qilin::rt {

class ScreenTouch {
public:
    enum class Kind : uint8_t { button, cross, menu };
    struct Button {
        const char* label;
        Kind kind;
        uint16_t code;  // input.hpp's bit
        float x = 0, y = 0, r = 0;
    };
    struct Press {
        bool menu = false;     // the settings menu is asked for
        bool picture = false;  // beside every button
        uint16_t taps = 0;     // the buttons this finger just pressed
    };

    // The free part of the window, and the size of a point of it (what Android calls a dp).
    void place(float left, float top, float width, float height, float dp) {
        const float s = std::min({width / 800, height / 420, dp * 1.1f});
        const float end = left + width, foot = top + height, row = top + 30 * s, middle = left + width / 2;
        std::size_t i = 0;
        const auto put = [&](float x, float y, float r) { all_[i].x = x, all_[i].y = y, all_[i].r = r * s, ++i; };
        put(end - 76 * s, foot - 92 * s, 62);                                               // A
        put(end - 212 * s, foot - 66 * s, 52);                                              // B
        put(left + 92 * s, foot - 96 * s, 76);                                              // the cross
        put(end - 60 * s, foot - 210 * s, 26), put(end - 124 * s, foot - 190 * s, 26);       // 1, 2
        put(middle - 62 * s, row, 24), put(middle, row, 24), put(middle + 62 * s, row, 24);  // - Home +
        put(end - 36 * s, row, 26);                                                         // the menu
    }
    std::span<const Button> buttons() const { return all_; }
    bool pressed(const Button& b) const {
        return std::any_of(fingers_.begin(), fingers_.end(), [&](const Finger& f) { return f.on >= 0 && &all_[std::size_t(f.on)] == &b; });
    }
    // The way the cross is held, for its picture (0: none).
    uint16_t cross() const {
        uint16_t held = 0;
        for (const Finger& f : fingers_)
            if (f.on >= 0 && all_[std::size_t(f.on)].kind == Kind::cross) held |= f.code;
        return held;
    }

    Press down(int64_t id, float x, float y) {
        up(id);
        Finger f{id, -1, 0};
        float nearest = 10;  // (a thumb that lands just beside a button still means it)
        for (std::size_t i = 0; i < all_.size(); ++i)
            if (const float away = std::hypot(x - all_[i].x, y - all_[i].y) - all_[i].r; all_[i].r > 0 && away < nearest) f.on = int(i), nearest = away;
        Press out;
        if (f.on < 0) {
            out.picture = true;
        } else if (const Button& b = all_[std::size_t(f.on)]; b.kind == Kind::menu) {
            out.menu = true;
        } else {
            f.code = b.kind == Kind::cross ? way(b, x, y, 0) : b.code;
            out.taps = f.code;
        }
        fingers_.push_back(f);
        return out;
    }
    // A finger that moves keeps its button however far it rolls; on the cross it turns to the way it points now. What it newly presses.
    uint16_t move(int64_t id, float x, float y) {
        for (Finger& f : fingers_) {
            if (f.id != id || f.on < 0 || all_[std::size_t(f.on)].kind != Kind::cross) continue;
            const uint16_t before = f.code;
            f.code = way(all_[std::size_t(f.on)], x, y, before);
            return uint16_t(f.code & ~before);
        }
        return 0;
    }
    void up(int64_t id) {
        std::erase_if(fingers_, [&](const Finger& f) { return f.id == id; });
    }
    void clear() { fingers_.clear(); }
    uint16_t held() const {
        uint16_t out = 0;
        for (const Finger& f : fingers_) out |= f.code;
        return out;
    }
    bool on_picture() const {
        return std::any_of(fingers_.begin(), fingers_.end(), [](const Finger& f) { return f.on < 0; });
    }

private:
    struct Finger {
        int64_t id;
        int on;         // which of all_, -1: the picture
        uint16_t code;  // what it holds
    };
    // One of the four ways, `before` kept near the lines between them: a thumb trembling there pressed again and again.
    static uint16_t way(const Button& cross, float x, float y, uint16_t before) {
        const float dx = x - cross.x, dy = y - cross.y, across = std::fabs(dx), along = std::fabs(dy);
        if (std::hypot(dx, dy) < (before ? 0.12f : 0.2f) * cross.r) return 0;
        const bool was_across = (before & (kButtonLeft | kButtonRight)) != 0, was_along = (before & (kButtonUp | kButtonDown)) != 0;
        const bool sideways = was_across ? across * 1.35f >= along : was_along ? across > along * 1.35f : across >= along;
        if (sideways) return dx < 0 ? kButtonLeft : kButtonRight;
        return dy < 0 ? kButtonUp : kButtonDown;
    }

    std::array<Button, 9> all_{{{"A", Kind::button, kButtonA},
                                {"B", Kind::button, kButtonB},
                                {"", Kind::cross, 0},
                                {"1", Kind::button, kButton1},
                                {"2", Kind::button, kButton2},
                                {"-", Kind::button, kButtonMinus},
                                {"Home", Kind::button, kButtonHome},
                                {"+", Kind::button, kButtonPlus},
                                {"Menu", Kind::menu, 0}}};
    std::vector<Finger> fingers_;
};

}  // namespace qilin::rt
