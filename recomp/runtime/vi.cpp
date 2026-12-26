// revolution/vi (video interface) and revolution/sc (system configuration),
// native: what lifted code calls of them, added as bring-up reaches each.
// Presentation itself comes with GX on Vulkan. Runtime code: no std::format.
#include <cstdio>
#include <utility>

#include "console.hpp"
#include "gx.hpp"
#include "interrupts.hpp"
#include "machine.hpp"
#include "native.hpp"
#include "threads.hpp"
#include "qilin/host/thread_priority.hpp"

namespace {

using namespace qilin::rt;

// VI's TV formats (VIGetTvFormat).
constexpr uint32_t kTvNtsc = 0, kTvPal = 1, kTvEuRgb60 = 5;

struct Vi {
    bool initialised = false;
    // VIConfigure's render mode (GXRenderModeObj): TV mode +0, frame buffer
    // width +4, EFB height +6, XFB height +8, origin and size +10..+16, XFB
    // mode +20, field rendering +24.
    uint32_t tv_mode = 0, xfb_mode = 0;
    bool configured = false;  // VIConfigure has set tv_mode
    uint16_t fb_width = 0, efb_height = 0, xfb_height = 0, vi_y_origin = 0, vi_width = 0, vi_height = 0;
    uint32_t next_fb = 0, pending_fb = 0, shown_fb = 0;
    // VISetBlack's: the screen blanked from the next VIFlush. The SDK's VIInit starts blanked and
    // the game unblanks it once its first picture is ready; here the screen starts unblanked (a
    // game that never unblanks would show nothing), and only the game's own VISetBlack(TRUE)
    // blanks it (it was ignored: the last picture stayed while the game had the screen black).
    bool black = false, pending_black = false, flushed = false;
    uint32_t pre_cb = 0, post_cb = 0;
    uint32_t retraces = 0;
    uint32_t queue = 0;  // an OSThreadQueue in guest memory: VIWaitForRetrace sleeps on it
    uint32_t time_to_dim = 0, dim_after = 18000;  // VISetTimeToDimming's setting and its retraces
} vi;

// The field rate: NTSC timing at 60 Hz (59.94: an NTSC console, or EuRGB60),
// PAL at 50 Hz. As a fraction of ticks (add_periodic's), exactly: 1013512.5
// ticks a field at 59.94 Hz.
int64_t g_field_ns = 0;
void set_field_rate(bool sixty, uint64_t& ticks, uint64_t& per) {
    if (sixty) ticks = kTimeBaseHz * 1001, per = 60000;
    else ticks = kTimeBaseHz, per = 50;
    g_field_ns = int64_t(ticks * 1000 / per * 1000000 / (kTimeBaseHz / 1000));
}
size_t g_retrace_source = 0;

// The retrace, as the SDK's VI interrupt runs it: the pre-retrace callback,
// the frame buffer VIFlush asked for goes on screen, the post-retrace
// callback, and the threads in VIWaitForRetrace wake.
void retrace(Context& c) {
    ++vi.retraces;
    ++stats().retraces;
    qilin::host::report_game_work(g_field_ns);  // (Android: what the field's work took)
    static uint32_t wakeup = 0;
    if (!wakeup) wakeup = require_function("OSWakeupThread");
    if (vi.pre_cb) {
        c.r[3] = vi.retraces;
        call_guest(c, vi.pre_cb);
    }
    if (vi.flushed) vi.shown_fb = vi.pending_fb, vi.flushed = false;
    if (vi.post_cb) {
        c.r[3] = vi.retraces;
        call_guest(c, vi.post_cb);
    }
    c.r[3] = vi.queue;
    call_guest(c, wakeup);
}

// ---- SC: the console's settings. Each returns a byte: 1 on, 0 off. ----
QILIN_NATIVE(SCGetProgressiveMode) { c.r[3] = console().progressive ? 1 : 0; }
QILIN_NATIVE(SCGetEuRgb60Mode) { c.r[3] = console().eurgb60 ? 1 : 0; }
QILIN_NATIVE(SCGetAspectRatio) { c.r[3] = console().widescreen ? 1 : 0; }  // 0 is 4:3
QILIN_NATIVE(SCGetLanguage) { c.r[3] = console().language; }
QILIN_NATIVE(SCGetSoundMode) { c.r[3] = console().sound_mode; }
// The settings are the runtime's, so there is nothing to load: ready at once
// (SCCheckStatus: 0 ready, 1 busy, as OSInit's wait loop reads it).
QILIN_NATIVE(SCInit) {}
QILIN_NATIVE(SCCheckStatus) { c.r[3] = 0; }

// ---- VI ----
QILIN_NATIVE(VIInit) {
    if (vi.initialised) return;
    vi.initialised = true;
    vi.queue = guest_alloc(8, 4);  // an empty OSThreadQueue: head and tail 0
    uint64_t ticks = 0, per = 1;
    set_field_rate(console().sixty_hz(), ticks, per);
    g_retrace_source = add_periodic(ticks, per, retrace);
}
// VI's TV formats with 50 Hz timing: PAL and the debugger's PAL.
constexpr uint32_t kTvDebugPal = 4;
QILIN_NATIVE(VIConfigure) {
    const uint32_t m = c.r[3];
    require_guest_range(m, 26, c.lr - 4, "VIConfigure's render mode");
    vi.configured = true;
    vi.tv_mode = peek32(m), vi.fb_width = peek16(m + 4), vi.efb_height = peek16(m + 6), vi.xfb_height = peek16(m + 8);
    vi.vi_y_origin = peek16(m + 12);
    vi.vi_width = peek16(m + 14), vi.vi_height = peek16(m + 16), vi.xfb_mode = peek32(m + 20);
    // The fields come at the rate of the timing VI is set to, as on the console: the format is the
    // mode's high bits (VI_TVMODE(format, scan): format * 4 + scan). A game that sets a 50 Hz
    // mode on a console set to 60 Hz (or the other way) gets that mode's fields; said once, as
    // the window's pacing follows the setting.
    const uint32_t format = vi.tv_mode >> 2;
    const bool sixty = format != kTvPal && format != kTvDebugPal;
    if (vi.initialised) {
        uint64_t ticks = 0, per = 1;
        set_field_rate(sixty, ticks, per);
        set_periodic_rate(g_retrace_source, ticks, per);
    }
    static bool told = false;
    if (sixty != console().sixty_hz() && !std::exchange(told, true))
        std::fprintf(stderr, "qilin_run: VI: the game set a %s Hz mode (TV mode %u) with the console at %s Hz: fields at %s Hz\n",
                     sixty ? "60" : "50", vi.tv_mode, console().sixty_hz() ? "60" : "50", sixty ? "59.94" : "50");
}
QILIN_NATIVE(VISetNextFrameBuffer) { vi.next_fb = c.r[3]; }
// The frame goes to the window here, not at GXCopyDisp: a game may copy to
// the XFB it is filling several times in a frame (Shrimp Shuffle does, to
// clear the EFB around a texture it draws), and the console shows none of
// those copies until VI is told to scan that XFB (#9).
// The frame buffer shown is the one VI is told to scan (VISetNextFrameBuffer), with the last
// display copy made to it: not whichever copy came last (gx.hpp's XfbSlots).
QILIN_NATIVE(VIFlush) {
    vi.pending_fb = vi.next_fb;
    vi.black = vi.pending_black;
    vi.flushed = true;
    gx::sink().show_display(vi.next_fb, vi.black);
}
// (black): from the next VIFlush, as the SDK's (it sets the change, VIFlush commits it).
QILIN_NATIVE(VISetBlack) { vi.pending_black = c.r[3] & 0xFF; }
QILIN_NATIVE(VISetPreRetraceCallback) {
    const uint32_t old = vi.pre_cb;
    vi.pre_cb = c.r[3];
    c.r[3] = old;
}
QILIN_NATIVE(VISetPostRetraceCallback) {
    const uint32_t old = vi.post_cb;
    vi.post_cb = c.r[3];
    c.r[3] = old;
}
// Sleeps until the next retrace, as the SDK's: interrupts off, then the
// thread sleeps on VI's queue until the retrace count moves (other threads
// run meanwhile).
QILIN_NATIVE(VIWaitForRetrace) {
    // Before VIInit there are no retraces to wait for (and no queue to sleep on): the console
    // would wait for ever; a stop names it.
    if (!vi.initialised) {
        std::fprintf(stderr, "qilin_run: VIWaitForRetrace before VIInit: no retrace would ever come\n");
        throw Stop{Stop::Unsupported, c.lr - 4, 0};
    }
    static uint32_t sleep = 0;
    if (!sleep) sleep = require_function("OSSleepThread");
    const bool level = interrupts_enabled();
    set_interrupts_enabled(false);
    for (const uint32_t count = vi.retraces; count == vi.retraces;) {
        c.r[3] = vi.queue;
        call_guest(c, sleep);
    }
    // OSRestoreInterrupts turning them back on is a safe point: what came
    // due meanwhile runs now, not at the next one.
    set_interrupts_enabled(level);
    if (level) deliver_due(c);
}
// The format the console is showing: NTSC on an NTSC console (the build's
// region, builds.hpp); a PAL console set to 60 Hz shows EuRGB60. The game
// only asks whether it is NTSC (0) here.
// Once VIConfigure has set a mode, it is that mode's format, as the SDK's (its current TV mode):
// the debugger's formats read as NTSC and PAL, MPAL and EuRGB60 as themselves. (It answered the
// console's setting whatever mode the game had set: EuRGB60 for a 50 Hz PAL mode.)
uint32_t tv_format() {
    if (!vi.configured) return console().ntsc ? kTvNtsc : console().eurgb60 ? kTvEuRgb60 : kTvPal;
    const uint32_t format = vi.tv_mode >> 2;
    return format == 3 || format == 6 ? kTvNtsc : format == kTvDebugPal ? kTvPal : format;
}
QILIN_NATIVE(VIGetTvFormat) { c.r[3] = tv_format(); }
// The retraces so far (the count the callbacks are given). Optional: a
// two-instruction getter the symbol port may not name in every build.
QILIN_NATIVE_OPTIONAL(VIGetRetraceCount) { c.r[3] = vi.retraces; }
// The field VI scans after the present one (0 the upper, VI_FIELD_ABOVE; 1
// the lower, VI_FIELD_BELOW): an interlaced mode's fields take turns, one a
// retrace, and a picture placed on an odd line swaps which comes first. A
// mode that isn't interlaced (scan 1, double-strike; 2, progressive) scans
// the same field every time, the upper. APPROX: which field the first
// retrace starts is the console's power-on state (the even one is taken).
constexpr uint32_t kScanInterlaced = 0;
QILIN_NATIVE(VIGetNextField) {
    const bool interlaced = (vi.tv_mode & 3u) == kScanInterlaced;
    const uint32_t next = interlaced ? (vi.retraces + 1) & 1u : 0u;
    c.r[3] = next ^ (vi.vi_y_origin & 1u);
}
// 1: the cable can carry progressive scan.
QILIN_NATIVE(VIGetDTVStatus) { c.r[3] = console().component ? 1 : 0; }
// VISetTimeToDimming(time): how long the screen may go without input before VI dims it (the
// console's burn-in guard): VI_DM_DEFAULT (0) 5 minutes, VI_DM_10M (1) 10, VI_DM_15M (2) 15. It
// returns the setting before; the SDK turns it into a count of retraces at the format's field
// rate (PAL's 50 a second, every other format's 60), kept here as `dim_after`. The game calls it
// and nothing in the SDK does, so it stopped the game, as a function with no native code. The
// screen itself never dims here: a PC's display has its own saver. Optional, as VIResetDimmingCount:
// small, and the port may not name them in every build.
QILIN_NATIVE_OPTIONAL(VISetTimeToDimming) {
    const uint32_t old = std::exchange(vi.time_to_dim, c.r[3]);
    const uint32_t minutes = c.r[3] == 1 ? 10 : c.r[3] == 2 ? 15 : 5;
    vi.dim_after = minutes * 60 * (tv_format() == kTvPal ? 50 : 60);
    c.r[3] = old;
}
// VIResetDimmingCount(): input from a device VI doesn't watch restarts the count; TRUE, as the SDK.
QILIN_NATIVE_OPTIONAL(VIResetDimmingCount) { c.r[3] = 1; }

}  // namespace

uint32_t qilin::rt::retrace_queue() { return vi.queue; }
