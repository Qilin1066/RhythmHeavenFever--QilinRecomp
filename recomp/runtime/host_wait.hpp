#pragma once

// A guest thread's wait for the host that keeps the interrupts coming (gx_vulkan.cpp's frame slots).
// One guest thread runs at a time, and its interrupts are taken only where it reaches a safe point:
// a native that blocks on the host (the renderer still busy with the frame before, behind the
// display's vblank with vsync) held them all for as long, the audio DMA's among them, and the
// game's sound came in bursts as long as each wait (#13: a display, a graphics card or a power
// source that makes that wait longer starved the sound queue). Header only: qilin_audio_clock_test
// runs it. Runtime code: no std::format.

namespace qilin::rt {

// Waits until `done()`, taking what has come due (`take()`) between waits of at most a step
// (`step()`: returns when done or after about a millisecond). Nothing is taken when nothing needs
// waiting for, so a wait that isn't one is as it was. After `most_steps` it gives up (false) and
// leaves the caller's own wait, with its reports of a GPU that hung, to go on.
template <class Done, class Take, class Step>
bool wait_taking_interrupts(Done&& done, Take&& take, Step&& step, unsigned most_steps) {
    for (unsigned i = 0; !done(); ++i) {
        if (i == most_steps) return false;
        take();
        if (done()) break;  // (an interrupt's handler may have done it: a frame begun)
        step();
    }
    return true;
}

}  // namespace qilin::rt
