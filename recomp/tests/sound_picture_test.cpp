// The sound's shape (audio_shape.hpp: mono, balance, night mode), the picture's colours (picture_colours.hpp), how
// often a menu at rest is drawn (menu_rest.hpp), what holds the frame rate back (frame_holder.hpp) and when a phone is
// hot (phone.hpp): the rules, without a window or a sound device.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>

#include "audio_shape.hpp"
#include "frame_holder.hpp"
#include "menu_rest.hpp"
#include "phone.hpp"
#include "picture_colours.hpp"

namespace {
int g_failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

void sound() {
    using qilin::rt::AudioShaper;
    // Mono, balance and night mode.
    {
        AudioShaper s;
        s.set_rate(48000);
        std::vector<int16_t> data(2 * 4800);
        for (size_t i = 0; i < data.size() / 2; ++i) data[2 * i] = 20000, data[2 * i + 1] = -4000;
        auto copy = data;
        s.process(copy.data(), 4800);
        check(copy == data && s.idle(), "without a shape the samples pass as they are");
        s.set({.mono = true});
        s.process(copy.data(), 4800);
        bool smooth = true;
        for (size_t i = 1; i < 4800; ++i) smooth &= std::abs(copy[2 * i] - copy[2 * (i - 1)]) <= 20000 / 480 * 32;
        check(smooth && copy[2 * 4799] == 8000 && copy[2 * 4799 + 1] == 8000, "mono: both sides reach their middle in small steps");
        s.jump({.balance = 50});
        copy = data;
        s.process(copy.data(), 4800);
        check(copy[0] == 10000 && copy[1] == -4000, "balance to the right takes from the left only");
        s.jump({.balance = -100});
        copy = data;
        s.process(copy.data(), 4800);
        check(copy[0] == 20000 && copy[1] == 0, "all the way left: the right is silent");
        s.jump({.night = true});
        std::vector<int16_t> loud(2 * 48000), quiet(2 * 48000);
        for (size_t i = 0; i < 48000; ++i) {
            loud[2 * i] = loud[2 * i + 1] = i % 100 < 50 ? 32767 : -32768;
            quiet[2 * i] = quiet[2 * i + 1] = i % 100 < 50 ? 1000 : -1000;
        }
        s.process(loud.data(), 48000);
        check(std::abs(loud[2 * 47000]) > 10000 && std::abs(loud[2 * 47000]) < 16000, "night mode brings loud sound down");
        s.jump({.night = true});
        s.process(quiet.data(), 48000);
        check(std::abs(quiet[2 * 47000]) == 2000, "and quiet sound up");
        // A loud sound after a quiet moment: raised with it, it went past full scale for the first milliseconds.
        for (const size_t callback : {size_t(4800), size_t(480), size_t(441)}) {
            s.jump({.night = true});
            std::vector<float> onset(2 * 9600);
            for (size_t i = 0; i < 9600; ++i)
                onset[2 * i] = onset[2 * i + 1] = (i < 4810 ? 300.0f : 30000.0f) * std::sin(float(i) * 0.05f);
            const auto game = onset;
            for (size_t at = 0; at < 9600; at += callback) s.process(onset.data() + 2 * at, std::min(callback, 9600 - at));
            size_t flat = 0;
            for (size_t i = 0; i < onset.size(); ++i) flat += std::fabs(onset[i]) >= 32767.0f;
            check(flat == 0, "night mode doesn't cut a sudden loud sound off");
            check(onset[2 * 4700] == game[2 * 4700] * 2, "the quiet before it is raised");
        }
        std::vector<int16_t> six = {100, 200, 300, 400, 500, 700};
        s.jump({.mono = true});
        s.process(six.data(), 1, 6);
        check(six == std::vector<int16_t>({150, 150, 300, 400, 600, 600}), "5.1: the front and rear pairs, the centre left alone");
        s.jump({.mono = true});
        s.process(six.data(), 6, 1);
        check(six[0] == 150, "one channel has no sides");
    }
    {
        // A steady sound while the balance, mono and night mode are moved about: no step to be heard in it.
        AudioShaper shaper;
        std::vector<float> part;
        unsigned seed = 7;
        const auto next = [&](unsigned n) { return (seed = seed * 1103515245u + 12345u) / 65536u % n; };
        float last[2] = {8000, -2000}, step = 0;
        for (int k = 0; k < 4000; ++k) {
            if (next(6) == 0) shaper.set({next(2) != 0, next(2) != 0, int(next(201)) - 100});
            const size_t frames = 1 + next(700);
            part.resize(frames * 2);
            for (size_t i = 0; i < frames; ++i) part[i * 2] = 8000, part[i * 2 + 1] = -2000;
            shaper.process(part.data(), frames);
            for (size_t i = 0; i < part.size(); ++i) step = std::max(step, std::fabs(part[i] - std::exchange(last[i & 1], part[i])));
        }
        std::printf("the largest step while the sound's settings change: %.1f of 8000\n", double(step));
        check(step < 120, "changing the balance, mono and night mode makes no steps");
    }
}

// A colour through colours_of's rows, as shaders/grade.glsl does it.
std::array<float, 3> graded(const qilin::rt::Colours& c, std::array<float, 3> v) {
    std::array<float, 3> out{};
    for (size_t i = 0; i < 3; ++i) {
        float sum = c.rows[i][3];
        for (size_t j = 0; j < 3; ++j) sum += c.rows[i][j] * v[j];
        out[i] = std::pow(std::clamp(sum, 0.0f, 1.0f), c.power);
    }
    return out;
}
void colours() {
    using qilin::rt::ColourAid;
    using qilin::rt::colours_of;
    const auto near = [](float a, float b) { return std::fabs(a - b) < 1e-4f; };
    check(!colours_of(100, 100, 100, 100, ColourAid::none, 100).any, "as the settings begin there is nothing to do: the pass without colours is used");
    check(!colours_of(100, 100, 100, 100, ColourAid::deutan, 0).any, "nor with an aid of no strength");
    bool greys = true, whole = true;
    for (const ColourAid aid : {ColourAid::protan, ColourAid::deutan, ColourAid::tritan})
        for (const float v : {0.0f, 0.25f, 0.5f, 1.0f}) {
            const auto out = graded(colours_of(100, 100, 100, 100, aid, 100), {v, v, v});
            for (const float o : out) greys = greys && std::fabs(o - v) < 1e-3f;
        }
    check(greys, "an aid leaves greys grey");
    const auto grey = graded(colours_of(100, 100, 100, 0, ColourAid::none, 100), {0.8f, 0.2f, 0.4f});
    check(near(grey[0], grey[1]) && near(grey[1], grey[2]), "no saturation: grey");
    const auto dark = graded(colours_of(50, 100, 100, 100, ColourAid::none, 100), {0.8f, 0.2f, 0.4f});
    const auto light = graded(colours_of(100, 100, 200, 100, ColourAid::none, 100), {0.25f, 0.25f, 0.25f});
    check(dark[0] < 0.8f && dark[1] < 0.2f && light[0] > 0.25f, "less brightness darkens, more gamma lightens the shadows");
    for (const uint32_t v : {0u, 7u, 999u, UINT32_MAX}) {
        const auto out = graded(colours_of(v, v, v, v, ColourAid::tritan, v), {0.3f, 0.6f, 0.9f});
        for (const float o : out) whole = whole && std::isfinite(o) && o >= 0 && o <= 1;
    }
    check(whole, "a value out of range is held to it");
}

void rest() {
    qilin::rt::MenuRest rest;
    rest.stir(1000);
    unsigned drawn = 0;
    for (uint64_t t = 1000; t < 1800; t += 10) drawn += rest.draw(t, false);
    check(drawn == 80, "just touched: every pass draws");
    drawn = 0;
    for (uint64_t t = 1800; t < 5800; t += 10) drawn += rest.draw(t, false);
    check(drawn >= 15 && drawn <= 17 && rest.resting(5800), "left alone: four times a second");
    rest.stir(5801);
    check(rest.draw(5801, false) && rest.draw(5802, false), "an input draws at once");
    check(rest.draw(9000, true) && rest.draw(9001, false) && !rest.resting(9001), "what is held down keeps it awake");
}

void holder() {
    using qilin::rt::FrameHolder;
    using qilin::rt::frame_holder;
    static_assert(frame_holder(59.9, 60, 60, 3) == FrameHolder::none);
    static_assert(frame_holder(30, 60, 144, 25) == FrameHolder::graphics);
    static_assert(frame_holder(30, 60, 144, 4) == FrameHolder::processor);
    static_assert(frame_holder(50, 60, 50, 4) == FrameHolder::display);
    static_assert(frame_holder(30, 60, 50, 4) == FrameHolder::processor);
    static_assert(frame_holder(30, 60, 0, 0) == FrameHolder::none);  // (not known: nothing said)
    static_assert(frame_holder(0, 60, 60, 4) == FrameHolder::none);
    using qilin::rt::phone::hot_after;
    static_assert(!hot_after(false, 2) && hot_after(false, 3) && hot_after(true, 2) && !hot_after(true, 1));
}
}  // namespace

int main() {
    sound();
    colours();
    rest();
    holder();
    std::puts(g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
