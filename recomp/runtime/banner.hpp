// What the menu says over the running game: something to know, for a while, and why the game stands
// still, until it goes on. Apart, so that neither takes the other away (a save that couldn't be
// written, as the player looks at another window). As Mario Kart: Double Dash!! QilinRecomp's.
#pragma once

#include <cstdint>
#include <string>
#include <utility>

namespace qilin::rt {

class Banner {
public:
    void say(std::string text, uint64_t now_ms, uint64_t ms) { note_ = std::move(text), until_ = now_ms + ms; }
    void unsay(const std::string& text) {  // (done with, if it is still what was said last)
        if (note_ == text) until_ = 0;
    }
    void pause(std::string why) { pause_ = std::move(why); }  // "": the game goes on
    const std::string& last() const { return note_; }         // whether or not its time is up
    const char* note(uint64_t now_ms) const { return now_ms < until_ ? note_.c_str() : ""; }  // "": none, now
    const char* paused() const { return pause_.c_str(); }
    bool any(uint64_t now_ms) const { return *note(now_ms) || *paused(); }

private:
    std::string note_, pause_;
    uint64_t until_ = 0;
};

}  // namespace qilin::rt
