// What holds the frame rate back, for the frame times' corner (F3): from the last frames' rate and the graphics card's
// time for one. Tested in recomp/tests/sound_picture_test.cpp. Runtime code: no std::format.
#pragma once

namespace qilin::rt {

enum class FrameHolder { none, display, graphics, processor };
// `fps`: as shown; `game_hz`: as the console draws; `display_hz`: 0 where it isn't known or doesn't hold the game
// (no vsync); `gpu_ms`: the graphics card's time a frame, 0 where it isn't known.
constexpr FrameHolder frame_holder(double fps, double game_hz, double display_hz, double gpu_ms) {
    if (fps <= 0 || fps >= 0.97 * game_hz) return FrameHolder::none;
    if (display_hz > 0 && display_hz < 0.97 * game_hz && fps >= 0.97 * display_hz) return FrameHolder::display;
    if (gpu_ms >= 0.9 * 1000.0 / game_hz) return FrameHolder::graphics;
    // (Without the card's time there is no telling.)
    return gpu_ms > 0 ? FrameHolder::processor : FrameHolder::none;
}

}  // namespace qilin::rt
