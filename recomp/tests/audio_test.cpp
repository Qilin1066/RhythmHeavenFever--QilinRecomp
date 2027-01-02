// The DSP mixer and AI (audio.cpp) on synthetic guest memory: DSP-ADPCM frames, loops and
// stream wraps, PCM, resampling positions, saturation, the command list's checks. No game data
// and no host audio.
#include "../runtime/audio.cpp"

#include <climits>
#include <cstdio>
#include <vector>

// What `qilin lift --runtime` and the rest of qilin_run would supply: nothing is called here.
namespace qilin::rt {
extern const NativeEntry g_natives[] = {{0, "", ""}};
extern const size_t g_native_count = 0;
extern const Symbol g_symbols[] = {{0, ""}};
extern const size_t g_symbol_count = 0;
void call(Context&, uint32_t target, uint32_t from) { bad_jump(from, target); }
void report_profile() {}
bool profiling() { return false; }
namespace bot {
bool active() { return false; }
void audio(const int16_t*, uint32_t, uint64_t) {}
}  // namespace bot
#ifndef QILIN_HEADLESS_ONLY
namespace host {
bool windowed() { return false; }
void play_audio(const int16_t*, uint32_t) {}
}  // namespace host
#endif
}  // namespace qilin::rt

namespace {
namespace rt = qilin::rt;

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

// The layout used: a PB, the sample data, a command list and its buffers, all in MEM1.
constexpr uint32_t kPb = 0x80100000u, kPb2 = 0x80100200u, kData = 0x80200000u, kList = 0x80300000u,
                   kOut = 0x80310000u, kAuxIn = 0x80320000u, kAuxOut = 0x80330000u;
constexpr uint32_t phys(uint32_t a) { return a & 0x1FFFFFFFu; }

void put_pair(uint32_t a, uint32_t v) { put_half_pair(a, v); }

// A running voice: no loop, unit volumes on main L and R, no resampling (ratio 1.0).
void make_pb(uint32_t p, uint16_t format, uint32_t cur, uint32_t end) {
    for (uint32_t i = 0; i < pb::kSize; i += 2) poke16(p + i, 0);
    poke16(p + pb::kState, pb::kRunning);
    poke16(p + pb::kFormat, format);
    put_pair(p + pb::kCurAddr, cur), put_pair(p + pb::kEndAddr, end), put_pair(p + pb::kLoopAddr, cur);
    put_pair(p + pb::kMixerCtrl, 0x3);
    poke16(p + pb::kMix + 0, 0x8000), poke16(p + pb::kMix + 4, 0x8000);
    poke16(p + pb::kVeVolume, 0x8000);
    poke16(p + pb::kSrcSelect, pb::kSrcNone);
    put_pair(p + pb::kRatio, 0x10000);
    poke16(p + pb::kGain, format == pb::kPcm16 ? 0x0800 : format == pb::kPcm8 ? 0x0100 : 0);
}

// A list: stereo set-up, the PB chain, the output at master volume 1.0, the end.
uint32_t list_stereo(uint32_t list, uint32_t first_pb) {
    uint32_t a = list;
    const auto w = [&](uint16_t v) { poke16(a, v), a += 2; };
    const auto addr = [&](uint32_t v) { w(uint16_t(phys(v) >> 16)), w(uint16_t(phys(v))); };
    w(1), addr(0x80340000u);
    w(4), addr(first_pb);
    w(11), w(0x8000), addr(0x80350000u), addr(kOut);
    w(14);
    return list;
}

bool stops(uint32_t list) {
    try {
        run_frame(list);
    } catch (const rt::Stop&) {
        return true;
    }
    return false;
}
int16_t out_l(uint32_t i) { return int16_t(peek16(kOut + 4 * i)); }
int16_t out_r(uint32_t i) { return int16_t(peek16(kOut + 4 * i + 2)); }
}  // namespace

int main() {
    std::vector<uint8_t> memory(0x01800000u, 0);  // MEM1
    rt::g_mem = memory.data() - 0x80000000u;
    const uint32_t nibbles = phys(kData) * 2;  // the data's nibble address

    // ---- DSP-ADPCM: a header byte (predictor, scale), 14 nibbles, 11-bit fixed point ----
    {
        // Frame 1: predictor 0 (coefficients 0, 0), scale 2: each sample is its nibble times 4,
        // the rounding taking -1 to -4 (an arithmetic shift of -3.5). Frame 2: predictor 1
        // (1.0 times yn1), scale 3.
        const uint8_t frames[16] = {0x02, 0x12, 0x3F, 0x70, 0x00, 0x00, 0x00, 0x01,
                                    0x13, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
        for (unsigned i = 0; i < 16; ++i) poke8(kData + i, frames[i]);
        make_pb(kPb, pb::kAdpcm, nibbles + 2, nibbles + 31);
        poke16(kPb + pb::kAdpcmCoefs + 4, 0x0800);  // pair 1: (1.0, 0)
        poke16(kPb + pb::kPredScale, 0x02);
        Source s(kPb);
        const int16_t want1[14] = {4, 8, 12, -4, 28, 0, 0, 0, 0, 0, 0, 0, 0, 4};
        bool ok = true;
        for (int16_t w : want1) ok = ok && s.next() == w;
        check(ok, "ADPCM: a frame's 14 nibbles decode, scaled, with the DSP's rounding");
        const int16_t first = s.next(), second = s.next();
        s.write_back();
        check(first == 4 + 8 && second == 12 + 0 && peek16(kPb + pb::kPredScale) == 0x13,
              "ADPCM: the next frame's header is read at its boundary, its predictor taking yn1");
    }
    {
        // Saturation: scale 12, nibble 7, predictor 1.0 times yn1: 28672, then 57344 -> 32767.
        poke8(kData, 0x1C), poke8(kData + 1, 0x77), poke8(kData + 2, 0x80);
        make_pb(kPb, pb::kAdpcm, nibbles + 2, nibbles + 15);
        poke16(kPb + pb::kAdpcmCoefs + 4, 0x0800);
        poke16(kPb + pb::kPredScale, 0x1C);
        Source s(kPb);
        const int16_t a = s.next(), b = s.next();
        // Nibble 8 (-8) times 4096 on top of 32767: -32768 + 32767 = -1.
        const int16_t c = s.next();
        check(a == 28672 && b == 32767 && c == -1, "ADPCM: a sum past 16 bits saturates, and the history is the saturated sample");
    }
    // ---- loops: a sound takes the loop's history, a stream keeps its own ----
    for (const bool stream : {false, true}) {
        // Three samples of nibble 1 at scale 2 (4 each with predictor 1: 4, 8, 12), then the loop.
        poke8(kData, 0x12), poke8(kData + 1, 0x11), poke8(kData + 2, 0x10);
        make_pb(kPb, pb::kAdpcm, nibbles + 2, nibbles + 4);
        poke16(kPb + pb::kAdpcmCoefs + 4, 0x0800);
        poke16(kPb + pb::kPredScale, 0x12);
        poke16(kPb + pb::kLoopFlag, 1);
        poke16(kPb + pb::kType, stream ? pb::kTypeStream : 0);
        poke16(kPb + pb::kLoopPredScale, 0x12), poke16(kPb + pb::kLoopYn1, 100), poke16(kPb + pb::kLoopYn2, 50);
        Source s(kPb);
        const int16_t a = s.next(), b = s.next(), c = s.next();
        s.write_back();
        const bool wrapped = half_pair(kPb + pb::kCurAddr) == nibbles + 2;
        const int16_t d = s.next();
        check(a == 4 && b == 8 && c == 12 && wrapped && d == (stream ? 16 : 104),
              stream ? "loop: a stream's wrap keeps the history it decoded (no click at each turn)"
                     : "loop: a sound's wrap takes the loop's predictor, scale and history");
    }
    {
        // The end without a loop: the voice stops (the PB's state), silence after its last sample.
        for (uint32_t i = 0; i < 4; ++i) poke16(kData + 2 * i, uint16_t(1000 * (i + 1)));
        make_pb(kPb, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 3);
        run_frame(list_stereo(kList, kPb));
        check(out_l(0) == 1000 && out_l(3) == 4000 && out_r(3) == 4000 && out_l(4) == 0 && out_l(95) == 0 &&
                  peek16(kPb + pb::kState) == pb::kStopped,
              "PCM16: a sound plays as stored with AX's gain, then ends: silence and the voice stopped");
    }
    {
        // PCM8 with AX's gain 0x0100: the byte is the sample's high byte.
        poke8(kData, 0x40), poke8(kData + 1, 0xC0);
        make_pb(kPb, pb::kPcm8, phys(kData), phys(kData) + 1);
        run_frame(list_stereo(kList, kPb));
        check(out_l(0) == 0x4000 && out_l(1) == -0x4000, "PCM8: signed bytes as the high byte of the sample");
    }
    {
        // PCM8 with another gain: the byte is signed (0xFF is -1, not 255).
        poke8(kData, 0xFF), poke8(kData + 1, 0x01);
        make_pb(kPb, pb::kPcm8, phys(kData), phys(kData) + 1);
        poke16(kPb + pb::kGain, 0x80);
        run_frame(list_stereo(kList, kPb));
        check(out_l(0) == -128 && out_l(1) == 128, "PCM8: a gain other than AX's scales the signed byte");
    }
    {
        // An end address on a frame's header nibbles: the sound ends at that header (it played
        // on through memory). Frame 1's 14 samples (nibble 1, scale 0: 1 each), then the end at
        // frame 2's header.
        poke8(kData, 0x00);
        for (unsigned i = 1; i < 8; ++i) poke8(kData + i, 0x11);
        make_pb(kPb, pb::kAdpcm, nibbles + 2, nibbles + 16);
        Source s(kPb);
        int16_t sum = 0;
        for (unsigned i = 0; i < 14; ++i) sum = int16_t(sum + s.next());
        const int16_t after = s.next();
        check(sum == 14 && after == 0 && s.ended, "ADPCM: an end address on a header ends there");
        // Looping from there goes back to the loop's start.
        make_pb(kPb, pb::kAdpcm, nibbles + 2, nibbles + 17);
        poke16(kPb + pb::kLoopFlag, 1);
        Source l(kPb);
        for (unsigned i = 0; i < 14; ++i) l.next();
        const int16_t again = l.next();
        l.write_back();
        check(!l.ended && again == 1 && half_pair(kPb + pb::kCurAddr) == nibbles + 3, "ADPCM: a loop with its end on a header goes back to the start");
    }
    {
        // A ratio near 2^32: the 16.16 position goes forward (the sum wrapped in 32 bits).
        make_pb(kPb, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 0x01000000u);
        put_pair(kPb + pb::kRatio, 0xFFFFFFFFu);
        poke16(kPb + pb::kFrac, 0x8000);
        run_frame(list_stereo(kList, kPb));
        const uint64_t total = 0x8000ull + 96ull * 0xFFFFFFFFull;
        check(half_pair(kPb + pb::kCurAddr) == phys(kData) / 2 + (total >> 16) && peek16(kPb + pb::kFrac) == (total & 0xFFFF),
              "SRC: a ratio near 2^32 steps forward, its fraction kept");
    }
    // ---- resampling positions (16.16) ----
    for (const uint32_t ratio : {0x8000u, 0x18000u, 0x10000u}) {
        make_pb(kPb, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 100000);
        put_pair(kPb + pb::kRatio, ratio);
        poke16(kPb + pb::kSrcSelect, 1);  // linear
        poke16(kPb + pb::kFrac, 0x4000);
        run_frame(list_stereo(kList, kPb));
        const uint64_t steps = (0x4000ull + 96ull * ratio) >> 16, frac = (0x4000ull + 96ull * ratio) & 0xFFFF;
        check(half_pair(kPb + pb::kCurAddr) == phys(kData) / 2 + steps && peek16(kPb + pb::kFrac) == frac &&
                  peek16(kPb + pb::kState) == pb::kRunning,
              ratio == 0x8000u ? "SRC: half speed takes 48 samples a frame, the fraction kept"
                               : ratio == 0x18000u ? "SRC: 1.5 times takes 144 samples a frame"
                                                   : "SRC: 1.0 takes 96 samples a frame");
    }
    {
        // Two loud voices sum past 16 bits on the main bus: the output saturates, not wraps.
        for (uint32_t i = 0; i < 200; ++i) poke16(kData + 2 * i, uint16_t(30000));
        make_pb(kPb, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 199);
        make_pb(kPb2, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 199);
        put_pair(kPb + pb::kNext, phys(kPb2));
        run_frame(list_stereo(kList, kPb));
        check(out_l(10) == 32767 && out_r(10) == 32767, "mix: two voices past full scale saturate at the output");
        // The envelope: 0x4000 is a half.
        put_pair(kPb + pb::kNext, 0);
        make_pb(kPb, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 199);
        poke16(kPb + pb::kVeVolume, 0x4000);
        run_frame(list_stereo(kList, kPb));
        check(out_l(10) == 15000 && peek16(kPb + pb::kVeVolume) == 0x4000, "mix: the envelope scales the voice (0x8000 is 1.0)");
        // A ramp: volume 0 rising 0x100 a sample, written back after the frame.
        make_pb(kPb, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 199);
        put_pair(kPb + pb::kMixerCtrl, 0x3 | 0x4);
        poke16(kPb + pb::kMix + 0, 0), poke16(kPb + pb::kMix + 2, 0x100);
        run_frame(list_stereo(kList, kPb));
        check(out_l(0) == 0 && out_l(1) == int16_t((30000 * 0x100) >> 15) && peek16(kPb + pb::kMix) == 96 * 0x100,
              "mix: a volume ramp steps each sample and is written back");
    }
    // ---- the command list's addresses and checks ----
    {
        make_pb(kPb, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 199);
        for (uint32_t i = 0; i < 4 * kFrameSamples; i += 2) poke16(kOut + i, 0);
        check(!stops(list_stereo(kList, kPb) | 0x40000000u) && out_l(5) == 30000,
              "list: mailed in its uncached form, it is read from the same memory");
        check(!stops(phys(kList)) && out_l(5) == 30000, "list: mailed in its physical form, the same");

        make_pb(kPb, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 199);
        put_pair(kPb + pb::kNext, 0x01FFF000u);  // past the end of MEM1
        check(stops(list_stereo(kList, kPb)), "list: a PB linked outside guest memory stops, naming it");
        put_pair(kPb + pb::kNext, 0);

        // An aux A whose input ends past MEM1's end: stopped, not written past guest memory.
        const auto with_aux = [&](uint32_t in, uint32_t out, uint16_t setup, uint16_t aux_cmd) {
            uint32_t a = kList;
            const auto w = [&](uint16_t v) { poke16(a, v), a += 2; };
            const auto addr = [&](uint32_t v) { w(uint16_t(phys(v) >> 16)), w(uint16_t(phys(v))); };
            w(setup), addr(0x80340000u);
            w(4), addr(kPb);
            w(aux_cmd), w(0x8000), addr(in), addr(out);
            w(setup == 3 ? 12 : 11), w(0x8000), addr(0x80350000u), addr(kOut);
            w(14);
            return kList;
        };
        check(stops(with_aux(0x817FFE00u, kAuxOut, 1, 5)), "list: an aux buffer running past MEM1 stops (all 1152 bytes checked)");
        check(stops(with_aux(kAuxIn, kAuxOut, 3, 5)),
              "list: a stereo aux command in Pro Logic II stops (its Rs would be written at address 0)");
        // An aux return near the 32-bit limit: the main bus saturates, the output too.
        for (uint32_t i = 0; i < 3 * kChannelBytes; i += 4) poke32(kAuxOut + i, uint32_t(INT32_MAX));
        make_pb(kPb, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 199);
        put_pair(kPb + pb::kMixerCtrl, 0x3 | 0x10000), poke16(kPb + pb::kMix + 8, 0x8000);  // and aux A's L
        check(!stops(with_aux(kAuxIn, kAuxOut, 1, 5)) && out_l(3) == 32767 && out_r(3) == 32767,
              "aux: a return past 32 bits on the main bus saturates instead of wrapping to full negative");
        check(int32_t(peek32(kAuxIn + 4 * 3)) == 30000, "aux: the bus is handed to the callback's input");
    }
    // ---- the remote speakers (command 13) ----
    {
        constexpr uint32_t kRmt = 0x80360000u;  // four 36-byte buffers
        const auto list_remotes = [&](uint32_t first_pb) {
            uint32_t a = kList;
            const auto w = [&](uint16_t v) { poke16(a, v), a += 2; };
            const auto addr = [&](uint32_t v) { w(uint16_t(phys(v) >> 16)), w(uint16_t(phys(v))); };
            w(1), addr(0x80340000u);
            w(4), addr(first_pb);
            w(11), w(0x8000), addr(0x80350000u), addr(kOut);
            w(13);
            for (uint32_t r = 0; r < 4; ++r) addr(kRmt + 64 * r);
            w(14);
            return kList;
        };
        const auto rmt = [&](uint32_t r, uint32_t i) { return int16_t(peek16(kRmt + 64 * r + 2 * i)); };
        for (uint32_t i = 0; i < 200; ++i) poke16(kData + 2 * i, uint16_t(1000));
        make_pb(kPb, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 199);
        for (uint32_t i = 0; i < 4 * 64; i += 2) poke16(kRmt + i, 0x5555);
        run_frame(list_remotes(kPb));
        bool silent = true;
        for (uint32_t r = 0; r < 4; ++r)
            for (uint32_t i = 0; i < kRemoteSamples; ++i) silent = silent && rmt(r, i) == 0;
        check(silent && out_l(5) == 1000, "remotes: a voice not on the remotes leaves their buffers silent");

        make_pb(kPb, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 199);
        poke16(kPb + pb::kRemote, 1);
        poke16(kPb + pb::kRmtMix + 0, 0x8000);                                 // remote 1 at 1.0
        poke16(kPb + pb::kRmtMix + 8, 0x4000);                                 // remote 2 at a half
        poke16(kPb + pb::kRmtMix + 24, 0), poke16(kPb + pb::kRmtMix + 26, 0x100);  // remote 4 ramping up
        run_frame(list_remotes(kPb));
        check(rmt(0, 0) == 1000 && rmt(0, 17) == 1000 && rmt(1, 9) == 500 && rmt(2, 9) == 0 && out_l(5) == 1000,
              "remotes: a voice on the remotes is mixed into each at its volume, 18 samples a frame");
        check(rmt(3, 0) == 0 && rmt(3, 8) == int16_t((1000 * 8 * 0x100) >> 15) && peek16(kPb + pb::kRmtMix + 24) == 18 * 0x100,
              "remotes: a remote's volume ramps per 6 kHz sample and is written back");

        // A step in the sound: each 6 kHz sample is the mean of the 5 or 6 it stands for.
        for (uint32_t i = 0; i < 200; ++i) poke16(kData + 2 * i, uint16_t(i < 8 ? 0 : 600));
        make_pb(kPb, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 199);
        poke16(kPb + pb::kRemote, 1), poke16(kPb + pb::kRmtMix, 0x8000);
        run_frame(list_remotes(kPb));
        // The second 6 kHz sample stands for 32 kHz samples 5-9: three of 0, two of 600.
        check(rmt(0, 0) == 0 && rmt(0, 1) == 240 && rmt(0, 2) == 600, "remotes: 32 kHz is taken down to 6 kHz by averaging");

        // The remote filter (a low-pass as the main one's), its state written back.
        for (uint32_t i = 0; i < 200; ++i) poke16(kData + 2 * i, uint16_t(1000));
        make_pb(kPb, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 199);
        poke16(kPb + pb::kRemote, 1), poke16(kPb + pb::kRmtMix, 0x8000);
        poke16(kPb + pb::kRmtIir, 1), poke16(kPb + pb::kRmtIir + 4, 0x4000), poke16(kPb + pb::kRmtIir + 6, 0x4000);
        run_frame(list_remotes(kPb));
        check(rmt(0, 0) == 500 && rmt(0, 1) == 750 && int16_t(peek16(kPb + pb::kRmtIir + 2)) == rmt(0, 17),
              "remotes: the remote filter runs at 6 kHz and keeps its state");
    }
    // ---- AI ----
    {
        rt::Context c;
        c.r[3] = 0x80123460u, c.r[4] = kFrameBytes, c.lr = 0x80004000u;
        qilin_native_AIInitDMA(c);
        c.r[3] = 0;
        qilin_native_AIGetDMAStartAddr(c);
        const uint32_t cached = c.r[3];
        c.r[3] = 0x00123460u;  // the same buffer, physical
        qilin_native_AIInitDMA(c);
        qilin_native_AIGetDMAStartAddr(c);
        check(cached == 0x00123460u && c.r[3] == 0x00123460u, "AI: the DMA's start address reads back physical, as its registers hold it");
        c.r[3] = 0x80123460u, c.r[4] = 100;
        bool stopped = false;
        try {
            qilin_native_AIInitDMA(c);
        } catch (const rt::Stop&) {
            stopped = true;
        }
        check(stopped, "AI: a DMA of another length than AX's frame stops");
    }

    // Effects with no source here are left out, and the voice plays on as it is without them (each ended the game).
    {
        for (uint32_t i = 0; i < 200; ++i) poke16(kData + 2 * i, uint16_t(int(i) * 50 - 3000));
        const auto played = [&](uint32_t field, uint16_t value, bool surround, bool& stopped) {
            make_pb(kPb, pb::kPcm16, phys(kData) / 2, phys(kData) / 2 + 199);
            if (field) poke16(kPb + field, value);
            const uint32_t list = list_stereo(kList, kPb);
            if (surround) {  // (the command and its one address, before the stereo set-up's list)
                uint32_t a = kList;
                const auto w = [&](uint16_t v) { poke16(a, v), a += 2; };
                const auto addr = [&](uint32_t v) { w(uint16_t(phys(v) >> 16)), w(uint16_t(phys(v))); };
                w(2), addr(0x80340000u), w(4), addr(kPb), w(11), w(0x8000), addr(0x80350000u), addr(kOut), w(14);
            }
            for (uint32_t i = 0; i < 4 * kFrameSamples; i += 2) poke16(kOut + i, 0);
            stopped = stops(list);
            std::vector<int16_t> out;
            for (uint32_t i = 0; i < kFrameSamples; ++i) out.push_back(out_l(i)), out.push_back(out_r(i));
            return out;
        };
        bool stopped = false, sounds = false;
        const std::vector<int16_t> plain = played(0, 0, false, stopped);
        for (const int16_t s : plain) sounds |= s != 0;
        check(!stopped && sounds, "a plain voice sounds");
        const struct { uint32_t field; uint16_t value; bool surround; const char* what; } kEffects[] = {
            {pb::kItd, 1, false, "a voice with one ear's delay plays without it"}, {pb::kBiquad, 2, false, "a voice with the biquad filter plays without it"},
            {0, 0, true, "AX's surround mode plays as stereo"}};
        for (const auto& e : kEffects) check(played(e.field, e.value, e.surround, stopped) == plain && !stopped, e.what);
        (void)played(pb::kSrcSelect, 7, false, stopped);
        check(!stopped, "an unknown resampler doesn't end the game");
    }

    // AIGetDMABytesLeft: the buffer's 32-byte blocks still to play, full at a frame's interrupt
    // (the DMA starts the buffer again there) and counting down through the frame.
    {
        constexpr uint64_t kPeriod = kTimeBaseHz * kFrameSamples / kSampleRate;
        const Ai kept = ai;
        ai.running = false;
        check(dma_bytes_left(1000) == 0, "AI: no bytes left while no DMA runs");
        ai.running = true, ai.length = kFrameBytes, ai.started = 10 * kPeriod, ai.frames = 3;
        const uint64_t begun = ai.started + 2 * kPeriod;  // the third interrupt's due time
        check(dma_bytes_left(begun) == kFrameBytes, "AI: the whole buffer is left at its interrupt");
        check(dma_bytes_left(begun + kPeriod / 2) == kFrameBytes / 2, "AI: half the buffer half a frame on");
        check(dma_bytes_left(begun + kPeriod / 2 + 1) % 32 == 0, "AI: counted in the register's 32-byte blocks");
        check(dma_bytes_left(begun + 2 * kPeriod) == 0, "AI: nothing left once the frame is due and its interrupt not taken yet");
        ai.frames = 0;
        check(dma_bytes_left(ai.started - kPeriod) == kFrameBytes, "AI: the first frame plays from a period before its interrupt");
        ai = kept;
    }

    std::printf("%s\n", failures ? "audio_test: FAILED" : "audio_test: all passed");
    return failures ? 1 : 0;
}
