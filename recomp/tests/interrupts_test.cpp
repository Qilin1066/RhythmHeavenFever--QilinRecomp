// The delivery of interrupts (interrupts.cpp) after the host stood still, on a clock the test moves: the
// audio DMA, the retrace, and a game in small whose sound thread starts a voice and whose frames stop the
// music where the play position hasn't moved since the last (#13). No game data.
#include "../runtime/interrupts.cpp"

#include <algorithm>
#include <cstdio>
#include <string_view>
#include <utility>

namespace {
using namespace qilin::rt;

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

constexpr uint64_t kUs = kTimeBaseHz / 1'000'000 + 1, kMs = kTimeBaseHz / 1000;
constexpr uint64_t kPeriod = kTimeBaseHz * 96 / 32000;  // AX's frame: 3 ms
constexpr uint32_t kDisable = 0x80200000u, kEnable = 0x80200010u, kReschedule = 0x80200020u;

uint64_t g_now = kTimeBaseHz;

// The sound thread, above the game's in priority and asleep on its message queue; its interrupts are its
// own, as threads.cpp has it with a host thread for each: here on one, a thread made for each of its turns
// took minutes on a busy machine.
constexpr unsigned kQueue = 4;
unsigned g_messages = 0, g_most_messages = 0, g_lost_messages = 0, g_sound_frames = 0;
bool g_idle = false, g_sound_runs = false;
// The voice: asked for by the game, started by the sound thread, moved by AX's frames after that.
bool g_asked = false, g_started = false;
unsigned g_position = 0;

void run_sound_thread() {
    g_sound_runs = true;
    ++stats().switches;  // (as threads.cpp's switch_to)
    const bool mid = std::exchange(t_delivering, false);  // (the other host thread's own)
    Context c{};
    while (g_messages) {
        set_interrupts_enabled(true);  // (OSReceiveMessage's end, a safe point)
        deliver_due(c);
        --g_messages;
        if (g_asked) g_started = true;
        ++g_sound_frames;
        g_now += 100 * kUs;
        deliver_due(c);
        set_interrupts_enabled(false);
    }
    t_delivering = mid;
    g_sound_runs = false;
}

unsigned g_dma = 0, g_dsp = 0, g_retraces = 0;
bool g_wakes = true;  // AX's callback wakes the sound thread

void dma(Context&) {
    ++g_dma;
    // The DSP mixes the frame and answers at once; AX's callback wakes the sound thread.
    post_interrupt([](Context&) {
        ++g_dsp;
        if (g_started) ++g_position;
        if (!g_wakes) return;
        if (g_messages == kQueue) ++g_lost_messages;
        else ++g_messages;
        g_most_messages = std::max(g_most_messages, g_messages);
    });
}
void retrace(Context&) { ++g_retraces; }

// The game's thread: work with safe points in it, and the wait for the retrace.
Context g_game{};
void work(uint64_t ticks) {
    for (const uint64_t end = g_now + ticks; g_now < end;) {
        g_now += 50 * kUs;
        deliver_due(g_game);
    }
}
void wait_retrace(uint64_t stall) {  // (the host stands still for `stall` while every thread sleeps)
    g_now += stall;
    const unsigned count = g_retraces;
    while (g_retraces == count) {
        g_idle = true;
        set_interrupts_enabled(true);
        check(wait_and_deliver(g_game), "something is due");
        g_idle = false;
        if (g_messages) set_interrupts_enabled(false), run_sound_thread();
    }
    set_interrupts_enabled(true);
    deliver_due(g_game);
}

enum class Where { asleep, before_play, after_play, playing };
// A music started in a frame with a stall about it: whether the game's own check stops it in the five frames after.
bool music_stops(Where where, uint64_t stall, uint64_t logic) {
    g_asked = g_started = false, g_position = 0;
    work(logic);
    wait_retrace(where == Where::asleep ? stall : 0);
    if (where == Where::before_play) g_now += stall;
    work(logic);
    g_asked = true;
    if (where == Where::after_play) g_now += stall;
    unsigned last = 0;
    bool stopped = false;
    if (where == Where::playing) {  // (on for a while: the frame before the stall has seen it move)
        for (int frame = 0; frame < 3; ++frame) work(logic), wait_retrace(0);
        work(logic);
        last = g_position;  // (it looks at the end of its frame, then sleeps)
        wait_retrace(stall);
        stopped = g_position <= last, last = g_position;
    }
    for (int frame = 0; frame < 5; ++frame) {
        work(logic);
        wait_retrace(0);
        stopped |= g_position <= last;
        last = g_position;
    }
    for (int frame = 0; frame < 3; ++frame) work(logic), wait_retrace(0);  // (back on the beat)
    return stopped;
}
}  // namespace

namespace qilin::rt {
uint64_t time_base() { return g_now; }
uint64_t host_ns_for_ticks(uint64_t ticks) {  // the idle loop's sleep: over at once, and the clock where it would be
    g_now += ticks;
    return 0;
}
Stats& stats() {
    static Stats counters;
    return counters;
}
uint32_t require_function(const char* name) {
    const std::string_view n = name;
    return n == "OSDisableScheduler" ? kDisable : n == "OSEnableScheduler" ? kEnable : kReschedule;
}
void call(Context&, uint32_t, uint32_t) {}
void call_guest(Context&, uint32_t fn) {
    if (fn == kReschedule && g_messages && !g_idle && !g_sound_runs) run_sound_thread();
}
}  // namespace qilin::rt

int main() {
    set_interrupts_enabled(true);
    const size_t sound = add_periodic(kPeriod, dma);
    pace_periodic(sound);
    add_periodic(kTimeBaseHz * 1001, 60000, retrace);

    // Nothing late: every period on its beat, whatever else comes beside it.
    {
        const uint64_t from = g_now;
        unsigned before = g_dma;
        uint64_t latest = 0;
        while (g_now < from + 500 * kMs) {
            g_now += 50 * kUs;
            deliver_due(g_game);
            if (g_dma != before) latest = std::max(latest, (g_now - from) % kPeriod), before = g_dma;
        }
        check(latest <= 300 * kUs, "a period on time isn't held");
        check(g_dma == 500 / 3 && g_dsp == g_dma && g_sound_frames == g_dma, "each sound frame has the DSP's and the sound thread's after it");
    }

    // A stall of 30 ms under a busy game: the ten frames due come one by one, the sound thread between them.
    {
        const unsigned dma0 = g_dma, sound0 = g_sound_frames, lost0 = g_lost_messages;
        const uint64_t from = g_now;
        g_now += 30 * kMs, g_most_messages = 0;
        work(15 * kMs);
        check(g_most_messages == 1, "the sound thread has its turn after each late frame");
        check(g_lost_messages == lost0 && g_sound_frames - sound0 == g_dma - dma0, "it loses none");
        check(g_dma - dma0 >= (g_now - from) / kPeriod - 1, "the sound is back on its beat within 15 ms");
    }

    // One of 90 ms: soon on its beat too, as the game judges a press by it.
    {
        const unsigned dma0 = g_dma;
        const uint64_t from = g_now;
        g_now += 90 * kMs;
        work(15 * kMs);
        check(g_dma - dma0 >= (g_now - from) / kPeriod - 1, "the sound is back on its beat 15 ms after a stall of 90");
    }

    // The music: a stall of any length to 90 ms, asleep, before and after the game starts it, with light
    // and heavy frames (a slow phone's).
    unsigned stopped[4] = {};
    for (const uint64_t logic : {kMs, 5 * kMs, 11 * kMs})
        for (const Where where : {Where::asleep, Where::before_play, Where::after_play, Where::playing})
            for (uint64_t ms = 1; ms <= 90; ms += 1 + ms / 30) stopped[static_cast<int>(where)] += music_stops(where, ms * kMs, logic);
    check(stopped[0] == 0, "music started just after a stall plays on");
    check(stopped[1] == 0, "music started in a frame that stalled before plays on");
    check(stopped[2] == 0, "music started in a frame that stalls after plays on");
    check(stopped[3] == 0, "music that plays goes on over a stall");
    const auto times = [&stopped] {
        if (stopped[0] + stopped[1] + stopped[2] + stopped[3])
            std::fprintf(stderr, "stopped: %u, %u, %u, %u times\n", stopped[0], stopped[1], stopped[2], stopped[3]);
    };
    times();
    check(stats().periods_dropped == 0, "no sound frame is dropped");

    // A game that lets interrupts in half the time only, never asleep: the sound keeps up.
    {
        const unsigned dma0 = g_dma;
        const uint64_t from = g_now;
        while (g_now < from + 2000 * kMs) g_now += 10 * kMs, work(6 * kMs);
        check(g_dma - dma0 + 8 >= (g_now - from) / kPeriod, "the sound keeps up with a game that blocks");
        check(stats().periods_dropped == 0, "and drops nothing");
        work(30 * kMs);
    }

    // Interrupts taken every 10 ms only (a slow machine, a long piece of native work): still all of them.
    {
        const unsigned dma0 = g_dma;
        const uint64_t from = g_now;
        while (g_now < from + 2000 * kMs) g_now += 10 * kMs, deliver_due(g_game);
        check(g_dma - dma0 + kPacedLate + 4 >= (g_now - from) / kPeriod, "the sound keeps up with interrupts taken every 10 ms");
        check(stats().periods_dropped == 0, "and drops nothing");
    }

    // Interrupts answered at once, one after the other (GXDrawDone's), while a late frame waits its turn: it isn't
    // put off by them. (No thread is woken here: the wait is the time's alone.)
    {
        g_wakes = false;
        const unsigned dma0 = g_dma;
        g_now += 30 * kMs;
        for (const uint64_t end = g_now + 20 * kMs; g_now < end;) {
            g_now += 100 * kUs;
            post_interrupt([](Context&) {});
            deliver_due(g_game);
        }
        check(g_dma - dma0 >= 50 / 3 - 1, "late sound frames aren't put off by other interrupts");
        g_wakes = true;
        work(5 * kMs);
    }

    // Longer stalls, whose oldest periods are dropped: the picture's go with the sound's, so no frame of the game
    // finds its music where it was, and none runs ahead of it.
    for (unsigned& n : stopped) n = 0;
    for (const Where where : {Where::asleep, Where::before_play, Where::after_play, Where::playing})
        for (uint64_t ms = 91; ms <= 1900; ms += 1 + ms / 20) stopped[static_cast<int>(where)] += music_stops(where, ms * kMs, ms % 2 ? kMs : 5 * kMs);
    check(stopped[0] + stopped[1] + stopped[2] + stopped[3] == 0, "music plays on over a stall of up to 2 s");
    times();
    stats().periods_dropped = 0;

    // A stall longer than is caught up with: the oldest are dropped, counted, and the beat is kept.
    {
        const unsigned dma0 = g_dma, retraces0 = g_retraces;
        const uint64_t from = g_now;
        g_now += 300 * kMs;
        work(60 * kMs);
        const unsigned shown = g_retraces - retraces0, late = static_cast<unsigned>((g_now - from) * 60 / kTimeBaseHz);
        check(shown <= 11 && shown + 10 <= late, "the picture's time goes with the sound's");
        // (the periods of both)
        const unsigned due = static_cast<unsigned>((g_now - from) / kPeriod) + late - shown;
        check(stats().periods_dropped >= 60 && g_dma - dma0 + stats().periods_dropped + 2 >= due && g_dma - dma0 + stats().periods_dropped <= due + 2,
              "each frame is run or counted as dropped");
        for (const unsigned n = g_dma; g_dma == n;) g_now += 10 * kUs, deliver_due(g_game);
        const uint64_t off = (g_now - kTimeBaseHz) % kPeriod;
        check(off < 300 * kUs, "the beat is kept over a long stall");
    }
    if (failures == 0) std::puts("interrupts: all passed");
    return failures ? 1 : 0;
}
