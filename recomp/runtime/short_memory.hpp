// The computer's memory running short: an allocation the system refuses is tried again for a moment
// before it fails. Windows' page file grows only as memory is asked for, and another program's peak
// (a compiler beside the game) passes; nearly nothing in the game can go on without.
// Runtime code: no std::format.
#pragma once

#include <system_error>
#include <thread>

namespace qilin::rt {

// From here on operator new asks wait_for_memory before it throws, on every thread.
void watch_memory();
// Memory or a thread was refused: true to try again (a moment waited), false to give up. Two seconds
// at the most, and none for the ten seconds after a wait in vain (whoever can go on without, a
// texture pack's picture or a capture, shouldn't stop the game each time).
bool wait_for_memory();

// A thread the game can't do without. `body` is copied: it is given again if the system refuses.
template <class F>
std::thread needed_thread(const F& body) {
    for (;;) {
        try {
            return std::thread(body);
        } catch (const std::system_error&) {
            if (!wait_for_memory()) throw;
        }
    }
}

// A thread the game goes on without, let run on its own: false, and said, if the system refuses it.
bool started_aside(const char* what, void (*body)());

}  // namespace qilin::rt
