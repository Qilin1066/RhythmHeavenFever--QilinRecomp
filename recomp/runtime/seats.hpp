// Who sits where: the number pad as a second player's Wii Remote, for Dual Play on one keyboard, and the Wii Remote a
// controller had when it went away. No SDL here (qilin_host_rules_test). Runtime code: no std::format.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "input.hpp"

namespace qilin::rt {

// The Wii Remote's button under a key of the number pad, by SDL's scancode (the USB keyboard page's numbers); 0 for
// every other key. 5 is the middle of the cross and Enter under the little finger: both are A, which the game asks for most.
constexpr uint16_t number_pad_button(unsigned scancode) {
    switch (scancode) {
    case 86: return kButtonMinus;
    case 87: return kButtonPlus;
    case 88: case 93: return kButtonA;  // Enter, 5
    case 98: return kButtonB;           // 0
    case 96: return kButtonUp;
    case 90: return kButtonDown;
    case 92: return kButtonLeft;
    case 94: return kButtonRight;
    case 89: return kButton1;
    case 91: return kButton2;     // 3
    case 99: return kButtonHome;  // the point
    default: return 0;
    }
}

// Controllers that went away with a Wii Remote: one that comes back (its batteries changed, its cable put in again)
// has the same one again at once. It took the lowest free one at its next press, so two players who both lost theirs
// could come back swapped, and the press that took it was lost.
class LostSeats {
public:
    void left(std::string who, unsigned channel) {
        taken(channel);
        seats_.emplace_back(std::move(who), channel);
    }
    // The Wii Remote `who` had, or -1. Of two alike (the same model, without serial numbers) the first to leave goes first.
    int back(const std::string& who) {
        for (auto it = seats_.begin(); it != seats_.end(); ++it)
            if (it->first == who) {
                const int channel = int(it->second);
                seats_.erase(it);
                return channel;
            }
        return -1;
    }
    void taken(unsigned channel) {  // (by another one)
        std::erase_if(seats_, [channel](const auto& seat) { return seat.second == channel; });
    }
    void clear() { seats_.clear(); }

private:
    std::vector<std::pair<std::string, unsigned>> seats_;
};

}  // namespace qilin::rt
