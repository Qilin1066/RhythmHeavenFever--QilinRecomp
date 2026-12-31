// Interrupts, delivered at safe points (docs/runtime.md). Runtime code: no
// std::format.
//
// The Wii raises an interrupt between any two instructions; lifted code
// can't be entered there, so this runtime delivers them where the game lets
// them in: when it enables interrupts (OSEnableInterrupts, or
// OSRestoreInterrupts with interrupts on), and while the scheduler is idle.
// A handler runs on the running guest thread, with interrupts off, and
// leaves every register as it found it, as the console's exception entry
// and exit do.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

#include "guest.hpp"

namespace qilin::rt {

// The interrupt enable the game sees (MSR[EE]).
bool interrupts_enabled();
void set_interrupts_enabled(bool on);

// Queues a handler from any host thread; it runs at the first safe point
// `delay` time-base ticks or more from now, as the SDK's dispatcher runs
// one: scheduler disabled, then enabled again and a reschedule (which may
// switch threads). I/O completions take kIoLatency: on a console a request
// takes milliseconds, and games set their "waiting" flags after issuing
// one, so a completion must not overtake the caller's next instructions.
inline constexpr uint64_t kIoLatency = kTimeBaseHz / 1000;  // 1 ms
void post_interrupt(std::function<void(Context&)> handler, uint64_t delay = 0);
// Host work that will post an interrupt when it ends (+1 as it starts, -1 once it has posted):
// while any is under way the idle loop waits for it, rather than stopping because nothing queued
// could ever make a thread ready (a thread asleep in a blocking read: blocking.hpp).
void expect_host_interrupt(int delta);

// The decrementer (PPCMtdec): an interrupt `ticks` + 1 time-base ticks from
// now. Writing it again replaces the deadline, as on the hardware.
void set_decrementer(uint32_t ticks);

// A periodic interrupt (VI's retrace, AI's DMA): `handler` runs every
// `period` ticks of the time base, as a queued handler runs. When delivery
// comes late, each period that has passed runs in turn, as the console takes
// every one, in the order they fell due across sources; only a stall of more
// than 32 periods drops a source's oldest (counted), and the next stays on the beat.
// Returns the source's number, for set_periodic_rate.
size_t add_periodic(uint64_t period, std::function<void(Context&)> handler);
// The same with a period of `ticks` / `per` ticks, kept exactly (the 59.94 Hz
// field is 1013512.5 ticks): no drift from rounding it.
size_t add_periodic(uint64_t ticks, uint64_t per, std::function<void(Context&)> handler);
// The source's late periods come one at a time, the game's threads having a turn between two of them as
// they have a period's time on the console (the audio DMA: AX's frames and the game's sound thread keep
// step, however long the host stood still). It comes back to the beat in a few milliseconds.
void pace_periodic(size_t id);
// A new period for a source (VI configured for another field rate): the next
// comes one new period after the last.
void set_periodic_rate(size_t id, uint64_t ticks, uint64_t per);

// The exception handlers the OS installed (__OSSetExceptionHandler), by
// exception number.
uint32_t exception_handler(unsigned exception);
uint32_t set_exception_handler(unsigned exception, uint32_t handler);  // returns the old one

// A safe point: delivers whatever is due. `c` comes back unchanged.
void deliver_due(Context& c);
// The idle loop: waits for the next interrupt and delivers it. False if
// nothing could ever arrive (no decrementer set, nothing queued, nothing
// that could queue one).
bool wait_and_deliver(Context& c);

// OSLoadContext of the context an interrupt interrupted: thrown, to unwind
// the handler back to the delivery (the call never returns on the console).
struct Resume {};
bool delivering();
// Whether this host thread is inside a delivery (an interrupt or alarm handler runs).
bool in_interrupt();

}  // namespace qilin::rt
