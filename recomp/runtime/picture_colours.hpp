// The player's own colours (settings: brightness, contrast, gamma, saturation, colour_aid), worked out without the
// renderer, so a test checks them (recomp/tests/sound_picture_test.cpp). As Mario Kart: Double Dash!! QilinRecomp has
// them. Runtime code: no std::format.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace qilin::rt {

// For players who see some colours alike: what red-weak (protan), green-weak (deutan) or blue-weak (tritan) eyes lose
// of the picture is moved into the colours they tell apart.
enum class ColourAid : uint8_t { none, protan, deutan, tritan };
inline constexpr const char* kColourAids[] = {"none", "protan", "deutan", "tritan"};  // as the settings file has them

// The picture's colours as one step (shaders/grade.glsl): each result a mix of the three and an amount added, held
// to 0..1, then to a power.
struct Colours {
    std::array<std::array<float, 4>, 3> rows{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
    float power = 1.0f;
    bool any = false;  // false: nothing to do
    bool operator==(const Colours&) const = default;
};
inline Colours colours_of(uint32_t of_brightness, uint32_t of_contrast, uint32_t of_gamma, uint32_t of_saturation, ColourAid which,
                          uint32_t strength) {
    using Mat = std::array<std::array<float, 3>, 3>;
    Colours out;
    const auto percent = [](uint32_t v, uint32_t least, uint32_t most) { return float(std::clamp(v, least, most)) / 100.0f; };
    const float bright = percent(of_brightness, 50, 150), contrast = percent(of_contrast, 50, 150), gamma = percent(of_gamma, 50, 200);
    const float colour = percent(of_saturation, 0, 200), aid = which == ColourAid::none ? 0.0f : percent(strength, 0, 100);
    if (bright == 1 && contrast == 1 && gamma == 1 && colour == 1 && aid == 0) return out;
    const auto times = [](const Mat& a, const Mat& b) {
        Mat m{};
        for (size_t i = 0; i < 3; ++i)
            for (size_t j = 0; j < 3; ++j) m[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
        return m;
    };
    Mat m{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    if (aid > 0) {
        // How such eyes see it (Machado, Oliveira and Fernandes 2009, in full), and where what is lost goes
        // (Fidaner, Lin and Ozguven 2005). Each row of the first adds up to 1: greys stay grey.
        constexpr Mat kSeen[3] = {
            {{{0.152286f, 1.052583f, -0.204868f}, {0.114503f, 0.786281f, 0.099216f}, {-0.003882f, -0.048116f, 1.051998f}}},
            {{{0.367322f, 0.860646f, -0.227968f}, {0.280085f, 0.672501f, 0.047413f}, {-0.011820f, 0.042940f, 0.968881f}}},
            {{{1.255528f, -0.076749f, -0.178779f}, {-0.078411f, 0.930809f, 0.147602f}, {0.004733f, 0.691367f, 0.303900f}}}};
        constexpr Mat kFromRedGreen{{{0, 0, 0}, {0.7f, 1, 0}, {0.7f, 0, 1}}}, kFromBlue{{{1, 0, 0.7f}, {0, 1, 0.7f}, {0, 0, 0}}};
        const Mat& seen = kSeen[which == ColourAid::protan ? 0 : which == ColourAid::deutan ? 1 : 2];
        Mat lost{};
        for (size_t i = 0; i < 3; ++i)
            for (size_t j = 0; j < 3; ++j) lost[i][j] = (i == j ? 1.0f : 0.0f) - seen[i][j];
        const Mat moved = times(which == ColourAid::tritan ? kFromBlue : kFromRedGreen, lost);
        for (size_t i = 0; i < 3; ++i)
            for (size_t j = 0; j < 3; ++j) m[i][j] += aid * moved[i][j];
    }
    constexpr std::array<float, 3> kLuma{0.2126f, 0.7152f, 0.0722f};
    Mat s{};
    for (size_t i = 0; i < 3; ++i)
        for (size_t j = 0; j < 3; ++j) s[i][j] = (i == j ? colour : 0.0f) + (1.0f - colour) * kLuma[j];
    m = times(s, m);
    for (size_t i = 0; i < 3; ++i) {  // contrast about the middle grey, then brightness
        for (size_t j = 0; j < 3; ++j) out.rows[i][j] = m[i][j] * contrast * bright;
        out.rows[i][3] = 0.5f * (1.0f - contrast) * bright;
    }
    out.power = 1.0f / gamma;
    out.any = true;
    return out;
}

}  // namespace qilin::rt
