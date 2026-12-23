// Where the Wii Remote's buttons come from (input.cpp). Runtime code: no
// std::format.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace qilin::rt {

// WPAD's core button bits, the remote's own report layout.
inline constexpr uint16_t kButtonLeft = 0x0001, kButtonRight = 0x0002, kButtonDown = 0x0004, kButtonUp = 0x0008,
                          kButtonPlus = 0x0010, kButton2 = 0x0100, kButton1 = 0x0200, kButtonB = 0x0400,
                          kButtonA = 0x0800, kButtonMinus = 0x1000, kButtonHome = 0x8000;
// Every bit a core remote reports. The others (0x0020, 0x0040, 0x2000 and 0x4000: a Nunchuk's Z
// and C, which WPAD puts in the same word) are never set by a remote with nothing in its port.
inline constexpr uint16_t kCoreButtons = kButtonLeft | kButtonRight | kButtonDown | kButtonUp | kButtonPlus | kButton2 |
                                         kButton1 | kButtonB | kButtonA | kButtonMinus | kButtonHome;

// A QILIN_INPUT script (input.cpp's comment has the syntax): presses held
// from `from` until `to`, in seconds after the runtime starts, on Wii Remote
// `channel` + 1. False, with the part it can't read in `bad`, for a
// malformed script.
struct ScriptedPress {
    double from, to;
    uint16_t buttons;
    unsigned channel = 0;
};
bool parse_input_script(std::string_view script, std::vector<ScriptedPress>& out, std::string& bad);

// Whether there is an input source, so a remote should connect.
bool input_source();
// Whether something plays a channel now, so its remote is there: Wii Remote 1 whenever there is
// an input source; another one while a controller or the keyboard plays it, or from the first
// scripted or bot press on it (a second player joining late, as Dual Play's does).
bool input_present(unsigned channel);
// The buttons held now on a channel.
uint16_t input_buttons(unsigned channel);
// A channel's scripted and bot presses that began since the last call, held now or not: once a
// remote report (wpad.cpp), so a press shorter than the reports' 5 ms still reaches the game.
uint16_t input_taps(unsigned channel);
// The channel the keyboard, mouse and touch play when there is a window: 0, or 1 for Dual Play
// with one controller ([controls] keyboard_remote = 2). Scripted and bot input stay on 0.
unsigned keyboard_channel();

}  // namespace qilin::rt
