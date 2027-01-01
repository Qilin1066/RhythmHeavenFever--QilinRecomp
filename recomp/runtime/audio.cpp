// Audio: revolution/ai (the audio DMA) and revolution/dsp (the DSP), native
// (docs/runtime.md). AX, the SDK's voice library above them, is lifted whole:
// it is CPU code that keeps the voices, syncs their parameter blocks (PBs)
// and builds each frame's command list for the DSP. Here the DSP carries out
// that command list instead of the DSP's microcode, and AI's DMA interrupt is
// the audio clock: every 96 stereo samples at 32 kHz (3 ms), as on the Wii.
//
// The protocol is AX's own (its __AXOutInitDSP, __AXOutNewFrame and DSP
// callbacks): AX registers a DSP task whose init callback it waits for; each
// frame it mails 0xBABE0080 then the command list's address; the DSP's
// frame-done ("resume") callback lets AX start the next one.
//
// The mixer (run_frame) carries out the command list as AX builds it
// (__AXNextFrame) and as AX and NW4R use the voices' parameter blocks (PBs).
// What game logic depends on is exact: play positions (16.16 resampling
// steps), loops and ends, DSP-ADPCM decoding with its history and loop
// context, the volume envelope and mix ramps (per sample, 96 a frame, as
// NW4R computes them), and the write-back AX reads. Where the DSP's own
// arithmetic has no source, the output is an approximation, each marked
// APPROX: the polyphase resampling filter (a 4-tap cubic here), rounding,
// the compressor (saturation here), and Dolby Pro Logic II's encoding (the
// published matrix with a FIR phase shift: Dpl2Encoder). The channel layout
// in each mode is exact, from AX's and NW4R's code: stereo has no main S
// channel, so sound sent there isn't heard; Pro Logic II carries L, R, Ls and
// Rs, with Rs in aux C's mix slots (run_frame, mix_voice). Features with no
// source yet are left out, and said once (biquad, interaural delay, AX's Pro Logic I mode).
// docs/runtime.md has the layouts. Runtime code: no std::format.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <utility>

#include "bot.hpp"
#include "dpl2.hpp"
#include "host.hpp"
#include "interrupts.hpp"
#include "native.hpp"
#include "path.hpp"
#include "profile.hpp"
#include "remote_speaker.hpp"
#include "settings.hpp"

namespace {

using namespace qilin::rt;

constexpr uint32_t kSampleRate = 32000, kFrameSamples = 96;
constexpr uint32_t kFrameBytes = kFrameSamples * 4;  // stereo, 16-bit
// The runtime's start, as input.cpp's press times count it (both initialised
// before main).
const uint64_t g_process_start = time_base();

// ---- AI ----
struct Ai {
    bool initialised = false, running = false;
    uint32_t callback = 0;          // AIRegisterDMACallback
    uint32_t start = 0, length = 0;  // AIInitDMA: the buffer the next DMA plays
    uint64_t started = 0, frames = 0;  // AIStartDMA's time (the game's clock), frames played since
} ai;

// QILIN_AUDIO_DUMP=<file.wav>: what AI plays, as a WAV file (16-bit stereo,
// 32 kHz), to check the mixer by ear until there is host audio output.
struct Dump {
    std::FILE* f = nullptr;
    uint32_t bytes = 0;
    bool checked = false;
} g_dump;

void put32le(uint8_t* p, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (i * 8));
}
bool seek_wav(int whence) {
#if defined(_WIN32)
    return _fseeki64(g_dump.f, 0, whence) == 0;
#else
    return fseeko(g_dump.f, 0, whence) == 0;
#endif
}
bool write_wav_header() {
    uint8_t header[] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ',
                        16,  0,   0,   0,   1, 0, 2, 0, 0, 0x7D, 0, 0, 0, 0xF4, 1, 0,
                        4,   0,   16,  0,   'd', 'a', 't', 'a', 0, 0, 0, 0};
    put32le(header + 4, 36 + g_dump.bytes);
    put32le(header + 40, g_dump.bytes);
    return seek_wav(SEEK_SET) && std::fwrite(header, 1, sizeof header, g_dump.f) == sizeof header &&
        std::fflush(g_dump.f) == 0 && seek_wav(SEEK_END);
}
void stop_wav(const char* reason) {
    std::fprintf(stderr, "qilin_run: QILIN_AUDIO_DUMP: %s: the dump ends here (%u bytes of sound)\n", reason, g_dump.bytes);
    std::fclose(g_dump.f);
    g_dump.f = nullptr;
}
void dump_frame(uint32_t start) {
    if (!g_dump.checked) {
        g_dump.checked = true;
        // (Wide on Windows: a file name outside the ANSI code page is kept.)
        const std::filesystem::path path = env_path("QILIN_AUDIO_DUMP");
        if (path.empty()) return;
#if defined(_WIN32)
        g_dump.f = _wfopen(path.c_str(), L"wb");
#else
        g_dump.f = std::fopen(path.c_str(), "wb");
#endif
        if (!g_dump.f) {
            std::fprintf(stderr, "qilin_run: QILIN_AUDIO_DUMP: can't write %s\n", qilin::utf8_path(path).c_str());
            std::_Exit(2);
        }
        if (!write_wav_header()) stop_wav("can't write the header");
    }
    if (!g_dump.f) return;
    unsigned char le[kFrameBytes];
    for (uint32_t i = 0; i < kFrameBytes; i += 2) {
        const uint16_t s = peek16(start + i);
        le[i] = uint8_t(s), le[i + 1] = uint8_t(s >> 8);
    }
    // A WAV's sizes are 32-bit: the dump ends before they would wrap (about
    // 9 hours), and at a write that fails (a full disk), said, rather than
    // leaving a file whose header no longer matches its data.
    const size_t room = std::min<size_t>(kFrameSamples, (UINT32_MAX - 36u - g_dump.bytes) / 4);
    const size_t written = std::fwrite(le, 4, room, g_dump.f);
    g_dump.bytes += static_cast<uint32_t>(written * 4);
    if (written != room) std::clearerr(g_dump.f);
    if (!write_wav_header()) stop_wav("can't update the WAV header");
    else if (written != kFrameSamples) stop_wav(written != room ? "can't write more" : "a WAV holds no more");
}

// What AI plays goes to the host's audio output (host byte order), with the
// Wii Remotes' speakers mixed in (remote_speaker.hpp: the console has them in
// the players' hands; here they come out of the same output).
void play_frame(uint32_t start) {
    if (!host::windowed()) return;
    int16_t lr[kFrameSamples * 2];
    for (uint32_t i = 0; i < kFrameSamples * 2; ++i) lr[i] = static_cast<int16_t>(peek16(start + 2 * i));
    speaker::speakers().mix(lr, kFrameSamples, kSampleRate);
    host::play_audio(lr, kFrameSamples);
}

// The lockstep bot hears what AI plays, each frame with the game's clock
// when it started: by the DMA's schedule (its start, then a frame every
// period), not by when the interrupt was delivered.
void bot_frame(uint32_t start) {
    if (!bot::active()) return;
    int16_t lr[kFrameSamples * 2];
    for (uint32_t i = 0; i < kFrameSamples * 2; ++i) lr[i] = static_cast<int16_t>(peek16(start + 2 * i));
    bot::audio(lr, kFrameSamples, ai.started + ai.frames * (kTimeBaseHz * kFrameSamples / kSampleRate));
}

void dma_interrupt(Context& c) {
    if (!ai.running) return;
    ++stats().audio_frames;
    dump_frame(ai.start);
    play_frame(ai.start);
    bot_frame(ai.start);
    ++ai.frames;
    if (ai.callback) call_guest(c, ai.callback);
}

QILIN_NATIVE(AIInit) { ai.initialised = true; }
QILIN_NATIVE(AICheckInit) { c.r[3] = ai.initialised ? 1 : 0; }
QILIN_NATIVE(AIRegisterDMACallback) {
    const uint32_t old = ai.callback;
    ai.callback = c.r[3];
    c.r[3] = old;
}
// The DMA's registers hold a physical address in 32-byte blocks (the low five
// bits and the top three are dropped), whatever form the caller gives it in;
// the buffer is played from cached memory here. One outside MEM1 and MEM2
// stops here, rather than as a fault at the next DMA interrupt.
QILIN_NATIVE(AIInitDMA) {
    const uint32_t phys = c.r[3] & 0x1FFFFFE0u;
    ai.start = phys | 0x80000000u, ai.length = c.r[4];
    if (ai.length != kFrameBytes) {
        std::fprintf(stderr, "qilin_run: AI: a DMA of %u bytes (AX's frames are %u)\n", ai.length, kFrameBytes);
        throw Stop{Stop::Unsupported, c.lr - 4, ai.length};
    }
    if (!(phys < 0x01800000u || (phys >= 0x10000000u && phys < 0x14000000u)) || !guest_range_ok(ai.start, ai.length)) {
        std::fprintf(stderr, "qilin_run: AI: a DMA from %08X, outside MEM1 and MEM2\n", c.r[3]);
        throw Stop{Stop::Unsupported, c.lr - 4, c.r[3]};
    }
}
QILIN_NATIVE(AIStartDMA) {
    if (ai.running) return;
    ai.running = true;
    ai.started = time_base() + kTimeBaseHz * kFrameSamples / kSampleRate;  // the first interrupt's due time
    // (The sound thread's turn between two frames, also after a stall: interrupts.cpp, held_until.)
    pace_periodic(add_periodic(kTimeBaseHz * kFrameSamples / kSampleRate, dma_interrupt));
    // The dump's time 0 is this first DMA, not the runtime's start that
    // QILIN_INPUT counts from: said, so the two can be lined up (a press's
    // sound otherwise looks late by this much).
    if (!env_path("QILIN_AUDIO_DUMP").empty())
        std::fprintf(stderr, "qilin_run: QILIN_AUDIO_DUMP: the WAV's 0 is %.4f s after the start (QILIN_INPUT's 0)\n",
                     double(ai.started - g_process_start) / double(kTimeBaseHz));
}
// The bytes of the buffer the DMA has still to play, in its 32-byte blocks, as the register counts
// them down: the DMA starts the buffer again as it plays out, which is when its interrupt comes,
// so the count is the whole buffer then, and falls through the frame (each frame playing from its
// interrupt's due time: ai.started is the first one's). It answered 0 at every moment, a DMA
// that had always just ended. 0 while no DMA runs.
uint32_t dma_bytes_left(uint64_t now) {
    if (!ai.running || ai.length == 0) return 0;
    constexpr uint64_t kPeriod = kTimeBaseHz * kFrameSamples / kSampleRate;
    // The frame now playing began at the last interrupt's due time (one period before the first's,
    // before any came).
    const uint64_t begun = ai.frames ? ai.started + (ai.frames - 1) * kPeriod : ai.started - kPeriod;
    const uint64_t into = now > begun ? std::min<uint64_t>(now - begun, kPeriod) : 0;
    const uint64_t played = into * ai.length / kPeriod;
    return static_cast<uint32_t>((ai.length - played + 31) & ~uint64_t(31));
}
QILIN_NATIVE(AIGetDMABytesLeft) { c.r[3] = std::min(dma_bytes_left(time_base()), ai.length); }
// The registers' address, as the SDK reads it back: physical (their 32-byte
// form, MEM2 from 0x10000000), not the cached address the buffer is played
// from here. Before, the cached form came back: 0x80000000 more than the
// registers hold, which a caller converting it (OSPhysicalToCached adds
// 0x80000000) wrapped to a physical address, or compared with its buffer's
// physical address and found unequal.
QILIN_NATIVE(AIGetDMAStartAddr) { c.r[3] = ai.start & 0x1FFFFFE0u; }
QILIN_NATIVE(AIGetDMALength) { c.r[3] = ai.length; }

// ---- the DSP ----
// DSPTaskInfo, as AX fills it: the callbacks at +40 (init), +44 (resume),
// +48 (done), +52 (request); each gets the task.
constexpr uint32_t kTaskInit = 40, kTaskResume = 44;
constexpr uint32_t kMailCommandList = 0xBABE0080u;
struct Dsp {
    bool initialised = false;
    uint32_t task = 0;
    bool expect_list = false;  // the command list's address comes after kMailCommandList
} dsp;

uint32_t half_pair(uint32_t a) { return uint32_t(peek16(a)) << 16 | peek16(a + 2); }
void put_half_pair(uint32_t a, uint32_t v) {
    poke16(a, uint16_t(v >> 16));
    poke16(a + 2, uint16_t(v));
}
int16_t clamp16(int64_t v) { return int16_t(std::clamp<int64_t>(v, -32768, 32767)); }
int32_t clamp32(int64_t v) { return int32_t(std::clamp<int64_t>(v, INT32_MIN, INT32_MAX)); }
// The DSP reaches main memory by DMA, at physical addresses: an address in
// any of the CPU's forms (physical, cached, uncached) is the same memory,
// taken here in its cached form (MEM1 at 0x80000000, MEM2 at 0x90000000).
uint32_t dsp_cached(uint32_t addr) { return (addr & 0x1FFFFFFFu) | 0x80000000u; }

[[noreturn]] void unsupported(const char* what, uint32_t where) {
    std::fprintf(stderr, "qilin_run: DSP: %s (at %08X): not supported yet\n", what, where);
    throw Stop{Stop::Unsupported, 0, where};
}

// Something the DSP would do that has no source here: left out, and said once each. It ended the game in the
// middle of a song, for an effect on one voice.
void left_out(bool& said, const char* what, uint32_t where) {
    if (!std::exchange(said, true)) std::fprintf(stderr, "qilin_run: DSP: %s (at %08X): played without it (said once)\n", what, where);
}

// The DSP's copy of a voice (AXPB, 320 bytes), as AX's __AXServiceVPB and
// NW4R's setters lay it out.
namespace pb {
constexpr uint32_t kNext = 0, kSrcSelect = 8, kMixerCtrl = 12, kState = 16, kType = 18, kMix = 20, kItd = 68, kVeVolume = 106,
                   kVeDelta = 108, kLoopFlag = 110, kFormat = 112, kLoopAddr = 114, kEndAddr = 118, kCurAddr = 122,
                   kAdpcmCoefs = 126, kGain = 158, kPredScale = 160, kYn1 = 162, kYn2 = 164, kRatio = 166, kFrac = 170,
                   kHistory = 172, kLoopPredScale = 180, kLoopYn1 = 182, kLoopYn2 = 184, kLpf = 186, kLpfYn1 = 188,
                   kLpfB0 = 190, kLpfA1 = 192, kBiquad = 194;
// The remote speakers' part (AX's AXPB after the biquad): whether the voice is
// heard on the remotes, their mixer control, four (main volume, its change
// per sample, aux volume, its change) sets, depop, the remote resampler, and
// the remote filter (a low-pass as the main one's: on, yn1, b0, a1).
constexpr uint32_t kRemote = 214, kRmtMix = 218, kRmtIir = 276;
constexpr uint32_t kSize = 320;
constexpr uint16_t kRunning = 1, kStopped = 0;
constexpr uint16_t kTypeStream = 1;  // the PB's type: 0 a sound, 1 a stream (a ring buffer refilled as it plays)
// Sample formats (the DSP's codes) and resampler types.
constexpr uint16_t kAdpcm = 0x00, kPcm16 = 0x0A, kPcm8 = 0x19;
constexpr uint16_t kSrcLinear = 1, kSrcNone = 2;  // 0: polyphase
}  // namespace pb

// Buses: main, aux A, B, C. Channels: L, R, S in stereo (where S isn't
// heard); L, R, Ls, Rs in Dolby Pro Logic II, where aux C doesn't exist.
constexpr unsigned kBuses = 4, kChannelsPerBus = 4;
constexpr unsigned kL = 0, kR = 1, kS = 2, kLs = 2, kRs = 3;
using Bus = int32_t[kChannelsPerBus][kFrameSamples];
// AX's output mode, from the command list's set-up command (1, 2, 3).
enum class Mode : uint8_t { stereo, surround, dpl2 };
// The mix: 12 (volume, change per sample) pairs, and which bits of the
// mixer control enable each and its ramp (read from NW4R's SetVoiceMix).
struct MixSlot {
    unsigned bus, channel;
    uint32_t on, ramp;
};
constexpr MixSlot kMixSlots[12] = {
    {0, 0, 0x00000001, 0x00000004}, {0, 1, 0x00000002, 0x00000004}, {1, 0, 0x00010000, 0x00040000},
    {1, 1, 0x00020000, 0x00040000}, {2, 0, 0x00200000, 0x00800000}, {2, 1, 0x00400000, 0x00800000},
    {3, 0, 0x04000000, 0x10000000}, {3, 1, 0x08000000, 0x10000000}, {0, 2, 0x00000008, 0x00000010},
    {1, 2, 0x00080000, 0x00100000}, {2, 2, 0x01000000, 0x02000000}, {3, 2, 0x20000000, 0x40000000},
};
// Where a slot goes in Dolby Pro Logic II (NW4R's CalcMixParam): main, A and
// B keep L and R and send Ls in their S slot; aux C doesn't exist, and its
// three slots carry the Rs of main, A and B.
constexpr unsigned kMixBusDpl2[12] = {0, 0, 1, 1, 2, 2, 0, 1, 0, 1, 2, 2};
constexpr unsigned kMixChannelDpl2[12] = {kL, kR, kL, kR, kL, kR, kRs, kRs, kLs, kLs, kLs, kRs};

// Sample data: DSP addresses are physical (MEM1 from 0, MEM2 from
// 0x10000000), in nibbles for ADPCM, bytes for PCM8 and samples for PCM16.
uint32_t sample_memory(uint32_t phys, uint32_t pb_addr) {
    if (phys < 0x01800000u || (phys >= 0x10000000u && phys < 0x14000000u)) return phys | 0x80000000u;
    unsupported("sample data outside MEM1 and MEM2", pb_addr);
}

// A voice's samples, one at a time, from its parameter block at p. Addresses count the format's units:
// nibbles, bytes or 16-bit words; one outside MEM1 and MEM2 stops the game (sample_memory).
// ADPCM is Nintendo's DSP-ADPCM: frames of 16 nibbles, two for a predictor and a scale and 14 samples,
// each predicted from the two samples before. PCM goes through the block's gain and coefficients, and
// wraps where ADPCM saturates; with the library's gains (0x0800 for 16 bits, 0x0100 for 8) and no
// coefficients it comes out as it is.
// The sample at the end address is played, and then the end is handled at once: the voice stops, or
// starts again at its loop address. An end address on a frame's header counts when the header is
// reached, without reading it: it may lie past the sound. No header is ever played. At a loop the predictor and the history are the block's loop words; a
// stream's history goes on, since what follows in its buffer is the same sound's next part.
struct Source {
    bool ended = false;  // the voice came to its end without a loop

    explicit Source(uint32_t p)
        : pb_(p), format_(peek16(p + pb::kFormat)), start_(half_pair(p + pb::kLoopAddr)),
          end_(half_pair(p + pb::kEndAddr)), at_(half_pair(p + pb::kCurAddr)),
          gain_(peek16(p + pb::kGain)), predictor_(peek16(p + pb::kPredScale)),
          y1_(int16_t(peek16(p + pb::kYn1))), y2_(int16_t(peek16(p + pb::kYn2))) {
        if (format_ != pb::kAdpcm && format_ != pb::kPcm16 && format_ != pb::kPcm8) unsupported("a sample format", p);
        for (unsigned i = 0; i < 16; ++i) coefs_[i] = int16_t(peek16(p + pb::kAdpcmCoefs + 2 * i));
    }

    // The next sample; silence once the voice has ended.
    int16_t next() {
        // A voice may start on a header, and if it ends on that one, its loop may too. If the loop also
        // ends where it starts, there is nothing in it to play.
        for (int i = 0; i < 2 && !ended && at_header(); ++i) skip_header();
        if (at_header()) ended = true;
        if (ended) return 0;
        const int16_t y = decode();
        y2_ = y1_, y1_ = y;
        const bool last = at_ == end_;
        ++at_;
        if (last) finish();
        else if (at_header()) skip_header();
        return y;
    }

    // The place, the predictor and the history, into the block.
    void write_back() const {
        put_half_pair(pb_ + pb::kCurAddr, at_);
        poke16(pb_ + pb::kPredScale, predictor_);
        poke16(pb_ + pb::kYn1, uint16_t(y1_));
        poke16(pb_ + pb::kYn2, uint16_t(y2_));
    }

private:
    uint8_t byte_at(uint32_t address) const { return peek8(sample_memory(address, pb_)); }
    uint16_t word_at(uint32_t address) const {  // (one past 32 bits as a byte address is no memory either)
        return peek16(sample_memory(address < 0x80000000u ? address * 2 : UINT32_MAX, pb_));
    }

    int16_t decode() const {
        const unsigned pair = ((predictor_ >> 4) & 7u) * 2;
        const int64_t from_y1 = int64_t(coefs_[pair]) * y1_, from_y2 = int64_t(coefs_[pair + 1]) * y2_;
        if (format_ == pb::kAdpcm) {
            const uint8_t two = byte_at(at_ / 2);
            const int nibble = (at_ & 1u) != 0 ? two & 15 : two >> 4;
            const int n = nibble < 8 ? nibble : nibble - 16;
            return clamp16((int64_t(n) << (predictor_ & 15u)) + ((1024 + from_y1 + from_y2) >> 11));
        }
        const bool wide = format_ == pb::kPcm16;
        const int16_t x = wide ? int16_t(word_at(at_)) : int16_t(int8_t(byte_at(at_)));
        const unsigned shift = wide ? 11 : 0;
        // (Each term is rounded down by itself.)
        return int16_t(uint16_t(((int64_t(gain_) * x) >> shift) + (from_y1 >> shift) + (from_y2 >> shift)));
    }

    bool at_header() const { return format_ == pb::kAdpcm && at_ % 16 == 0; }
    void skip_header() {
        if (end_ - at_ < 2) return finish();  // the end address is one of the header's two
        predictor_ = byte_at(at_ / 2) & 0x7F;
        at_ += 2;
    }

    // Past the end: again from the loop's start, or no more.
    void finish() {
        at_ = start_;
        if (peek16(pb_ + pb::kLoopFlag) == 0) {
            ended = true;
            return;
        }
        predictor_ = peek16(pb_ + pb::kLoopPredScale);
        if (peek16(pb_ + pb::kType) == pb::kTypeStream) return;
        y1_ = int16_t(peek16(pb_ + pb::kLoopYn1));
        y2_ = int16_t(peek16(pb_ + pb::kLoopYn2));
    }

    uint32_t pb_;
    uint16_t format_;
    uint32_t start_, end_, at_;
    uint16_t gain_;
    uint16_t predictor_;  // the scale in bits 0-3, the pair of coefficients in 4-6
    int16_t y1_, y2_;     // the last sample and the one before
    int16_t coefs_[16];
};

// APPROX: the DSP's polyphase filter (its coefficient tables are in the DSP's
// ROM) is a Catmull-Rom cubic here, between h[1] and h[2].
int16_t cubic(const int16_t h[4], uint32_t frac) {
    const float t = float(frac) / 65536.0f;
    const float a = -0.5f * h[0] + 1.5f * h[1] - 1.5f * h[2] + 0.5f * h[3];
    const float b = float(h[0]) - 2.5f * h[1] + 2.0f * h[2] - 0.5f * h[3];
    const float cc = -0.5f * h[0] + 0.5f * h[2];
    return clamp16(int64_t(((a * t + b) * t + cc) * t + float(h[1])));
}

// The remote speakers' output: 18 samples a frame (6 kHz) for each of four.
constexpr uint32_t kRemoteSamples = 18;
using RemoteBus = int32_t[4][kRemoteSamples];

// A voice's sound for the remotes (its remote flag on): the frame's 96
// samples after the envelope taken down to 18 at 6 kHz, through the remote
// filter, then into each remote's mix at its volume, ramping per 6 kHz
// sample; the filter's state and the volumes go back into the PB. Before,
// the remotes' buffers were always silence: nothing the game plays on a
// remote's speaker was heard. APPROX: the DSP's own decimating filter has no
// source; each 6 kHz sample is the mean of the 5 or 6 it stands for (a
// low-pass of its own, so the 32 kHz sound doesn't alias down). The remotes'
// aux mixes have no output in the command list and aren't kept.
void mix_remote(uint32_t p, const int32_t (&voice)[kFrameSamples], RemoteBus& remote) {
    int32_t down[kRemoteSamples];
    for (uint32_t k = 0; k < kRemoteSamples; ++k) {
        const uint32_t from = k * kFrameSamples / kRemoteSamples, to = (k + 1) * kFrameSamples / kRemoteSamples;
        int64_t sum = 0;
        for (uint32_t i = from; i < to; ++i) sum += voice[i];
        down[k] = int32_t(sum / int64_t(to - from));
    }
    if (peek16(p + pb::kRmtIir) == 1) {
        const int32_t b0 = peek16(p + pb::kRmtIir + 4), a1 = peek16(p + pb::kRmtIir + 6);
        int32_t y = int16_t(peek16(p + pb::kRmtIir + 2));
        for (int32_t& s : down) s = y = clamp16((int64_t(b0) * s + int64_t(a1) * y) >> 15);
        poke16(p + pb::kRmtIir + 2, uint16_t(y));
    }
    for (unsigned r = 0; r < 4; ++r) {
        const uint32_t at = p + pb::kRmtMix + 8 * r;
        int32_t vol = peek16(at);
        const int32_t delta = int16_t(peek16(at + 2));
        if (vol == 0 && delta == 0) continue;  // not heard on this remote
        for (uint32_t k = 0; k < kRemoteSamples; ++k) {
            remote[r][k] += int32_t((int64_t(down[k]) * vol) >> 15);
            vol = std::clamp(vol + delta, 0, 0xFFFF);
        }
        poke16(at, uint16_t(vol));
    }
}

// One voice for one frame: decode, resample, envelope, filter, mix into the
// buses (and the remotes', given `remote`); then the DSP's state goes back
// into the PB for AX to read.
void mix_voice(uint32_t p, Bus* buses, Mode mode, RemoteBus* remote = nullptr) {
    static bool itd_said = false, biquad_said = false, resampler_said = false;
    if (peek16(p + pb::kItd) != 0) left_out(itd_said, "interaural time delay", p);
    if (peek16(p + pb::kBiquad) != 0) left_out(biquad_said, "the biquad filter", p);
    Source src(p);
    const uint16_t src_select = peek16(p + pb::kSrcSelect);
    if (src_select > pb::kSrcNone) left_out(resampler_said, "a resampler type not known", p);  // (cubic, as type 0)
    const uint32_t ratio = half_pair(p + pb::kRatio);
    // (64 bits: a ratio near 2^32 wrapped the 32-bit sum, and the position went backwards.)
    uint64_t frac = peek16(p + pb::kFrac);
    int16_t h[4];
    for (unsigned i = 0; i < 4; ++i) h[i] = int16_t(peek16(p + pb::kHistory + 2 * i));
    const bool lpf = peek16(p + pb::kLpf) != 0;
    const int32_t lpf_b0 = peek16(p + pb::kLpfB0), lpf_a1 = peek16(p + pb::kLpfA1);
    int32_t lpf_y = int16_t(peek16(p + pb::kLpfYn1));
    int32_t ve = peek16(p + pb::kVeVolume);
    const int32_t ve_delta = int16_t(peek16(p + pb::kVeDelta));
    const uint32_t ctrl = half_pair(p + pb::kMixerCtrl);
    const bool to_remotes = remote && peek16(p + pb::kRemote) != 0;
    int32_t for_remotes[kFrameSamples] = {};
    int32_t vol[12], delta[12];
    int32_t* target[12];
    for (unsigned m = 0; m < 12; ++m) {
        target[m] = mode == Mode::dpl2 ? buses[kMixBusDpl2[m]][kMixChannelDpl2[m]] : buses[kMixSlots[m].bus][kMixSlots[m].channel];
        vol[m] = peek16(p + pb::kMix + 4 * m);
        delta[m] = (ctrl & kMixSlots[m].ramp) ? int16_t(peek16(p + pb::kMix + 4 * m + 2)) : 0;
    }
    for (uint32_t i = 0; i < kFrameSamples; ++i) {
        // The 16.16 step: each whole step takes the next source sample.
        frac += ratio;
        for (; frac >= 0x10000u; frac -= 0x10000u) {
            h[0] = h[1], h[1] = h[2], h[2] = h[3];
            h[3] = src.next();
        }
        int32_t s = src_select == pb::kSrcNone     ? h[3]
                    : src_select == pb::kSrcLinear ? h[1] + int32_t((int64_t(h[2] - h[1]) * int64_t(frac)) >> 16)
                                                   : cubic(h, uint32_t(frac));
        // The envelope, then the low-pass filter, as the DSP runs them (the
        // filter after the envelope: it was before, so an envelope's ramp
        // reached the filter's state a sample later and unfiltered), each
        // saturating to 16 bits.
        s = clamp16((int64_t(s) * ve) >> 15);
        ve = std::clamp(ve + ve_delta, 0, 0xFFFF);
        for_remotes[i] = s;  // (the remotes have their own filter)
        if (lpf) s = lpf_y = clamp16((int64_t(lpf_b0) * s + int64_t(lpf_a1) * lpf_y) >> 15);
        for (unsigned m = 0; m < 12; ++m) {
            if (!(ctrl & kMixSlots[m].on)) continue;
            target[m][i] += int32_t((int64_t(s) * vol[m]) >> 15);
            vol[m] = std::clamp(vol[m] + delta[m], 0, 0xFFFF);
        }
    }
    if (to_remotes) mix_remote(p, for_remotes, *remote);
    src.write_back();
    if (src.ended) poke16(p + pb::kState, pb::kStopped);
    poke16(p + pb::kFrac, uint16_t(frac));
    for (unsigned i = 0; i < 4; ++i) poke16(p + pb::kHistory + 2 * i, uint16_t(h[i]));
    poke16(p + pb::kLpfYn1, uint16_t(lpf_y));
    poke16(p + pb::kVeVolume, uint16_t(ve));
    for (unsigned m = 0; m < 12; ++m) poke16(p + pb::kMix + 4 * m, uint16_t(vol[m]));
    ++stats().voice_frames;
}

// An aux bus's round trip: the DSP writes the bus to AX's input buffer for
// the aux callback and mixes the output, which the callback processed in an
// earlier frame, back into the main bus at the return volume. Buffers are
// 32-bit samples, 96 a channel (__AXGetAux*: three of 1536 bytes a bus).
// Stereo (commands 5, 6, 7): L, R, S one after the other, in and out.
// Pro Logic II (8, 9; __AXGetAux*Dpl2): L, R, Ls in, Rs in from its own
// pointer (the input's fourth channel); out, each channel from its own
// pointer (L at the output, then R, Ls, Rs).
struct Aux {
    uint16_t volume = 0;
    uint32_t in[kChannelsPerBus] = {}, out[kChannelsPerBus] = {};
};
void aux_round_trip(const Bus& bus, const Aux& aux, unsigned channels, Bus& main) {
    for (unsigned ch = 0; ch < channels; ++ch)
        for (uint32_t i = 0; i < kFrameSamples; ++i) {
            poke32(aux.in[ch] + 4 * i, uint32_t(bus[ch][i]));
            // (Saturating: what an aux callback returns is the game's, and a
            // loud or broken effect could carry the sum past 32 bits, which
            // wrapped, a full-scale click of the other sign, and is undefined.)
            main[ch][i] = clamp32(int64_t(main[ch][i]) + ((int64_t(int32_t(peek32(aux.out[ch] + 4 * i))) * aux.volume) >> 15));
        }
}

Dpl2Encoder<kFrameSamples> g_dpl2;  // dpl2.hpp
Mode g_last_mode = Mode::stereo;

// An address in the command list (two halves, physical): a buffer of `bytes`
// in MEM1 or MEM2. Zero, or a buffer that doesn't lie wholly in guest memory,
// stops rather than becoming a write into low memory or past the end of
// MEM1 or MEM2 (before, only its first 4 bytes were checked, and the frame
// wrote up to 1152 bytes from there).
uint32_t list_addr(uint32_t at, uint32_t list, uint32_t bytes) {
    const uint32_t phys = half_pair(at);
    if (phys == 0 || !guest_range_ok(dsp_cached(phys), bytes)) unsupported("an address in the command list", list);
    return dsp_cached(phys);
}
// The buffers' sizes: a channel is 96 32-bit samples; a stereo aux buffer
// holds L, R and S one after the other; the AI buffer 96 stereo 16-bit
// samples; a remote speaker's 18 16-bit samples (6 kHz).
constexpr uint32_t kChannelBytes = kFrameSamples * 4;
// One frame. AX's command list (__AXNextFrame; 16-bit words, addresses as
// two halves):
//   0 studio | 1, 2, 3 mix buffer set-up (stereo, surround, Pro Logic II)
//   4 first PB | 5, 6, 7 aux A, B, C: return volume, input, output
//   8, 9 aux A, B for Pro Logic II: return volume, input, input Rs,
//        output L, R, Ls, Rs | 10 compressor: 0x8000, value, table
//   11 output: master volume, mix buffer, the AI buffer | 12 the same, DPL2
//   13 the four remote speakers' buffers | 14 end
//
// The set-up commands: __AXNextFrame budgets 733, 829 and 925 DSP cycles for
// them, one more 96-sample channel each (L R; L R S; L R Ls Rs), and the
// output and aux commands are the same for stereo and surround. So stereo
// has no main S channel: what reaches S (AXFX's reverb writes L, R and S in
// every mode but Pro Logic II) isn't heard, as on the console.
void run_frame(uint32_t mail) {
    const Timed timed(Section::Mixer);
    // The DSP takes the list by DMA: whatever form of its address AX mails,
    // it is that physical memory. Before, the mail was read as a cached
    // address as it came, so an uncached or physical one read host memory
    // outside the guest's.
    const uint32_t list = dsp_cached(mail);
    Bus buses[kBuses] = {};
    Aux aux[kBuses];
    bool aux_on[kBuses] = {}, aux_dpl2[kBuses] = {}, mode_set = false;
    Mode mode = Mode::stereo;
    uint32_t output = 0, remotes[4] = {};
    uint16_t master = 0, output_cmd = 0;
    uint32_t first_pb = 0;
    uint32_t a = list;
    for (unsigned n = 0;; ++n) {
        if (n > 64) unsupported("a command list with no end", list);
        // Each command is read only where all of it (its word and its
        // arguments) lies in guest memory.
        constexpr uint8_t kArgBytes[15] = {4, 4, 4, 4, 4, 10, 10, 10, 26, 26, 8, 10, 10, 16, 0};
        if (!guest_range_ok(a, 2)) unsupported("a command list running out of guest memory", list);
        const uint16_t cmd = peek16(a);
        if (cmd < 15 && !guest_range_ok(a, 2u + kArgBytes[cmd])) unsupported("a command list running out of guest memory", list);
        a += 2;
        if (cmd == 14) break;
        switch (cmd) {
        case 0: a += 4; break;  // the studio (depop, kept by AX)
        case 1: case 3:
            mode = cmd == 1 ? Mode::stereo : Mode::dpl2, mode_set = true;
            a += 4;
            break;
        // AX's surround mode (Pro Logic I: S matrixed into L and R) has no
        // source for its encoding, and this game never asks for it (it maps
        // the console's surround setting to Pro Logic II).
        // Without it: L and R as in stereo, S not heard.
        case 2: {
            static bool said = false;
            left_out(said, "AX's surround (Pro Logic I) encoding", list);
            mode = Mode::stereo, mode_set = true;
            a += 4;
            break;
        }
        case 4: first_pb = list_addr(a, list, pb::kSize), a += 4; break;
        case 5: case 6: case 7: {
            const unsigned bus = cmd - 4u;
            Aux& x = aux[bus];
            x.volume = peek16(a);
            const uint32_t in = list_addr(a + 2, list, 3 * kChannelBytes), out = list_addr(a + 6, list, 3 * kChannelBytes);
            for (unsigned ch = kL; ch <= kS; ++ch) x.in[ch] = in + kChannelBytes * ch, x.out[ch] = out + kChannelBytes * ch;  // L, R, S
            aux_on[bus] = true, aux_dpl2[bus] = false;
            a += 10;
            break;
        }
        case 8: case 9: {
            const unsigned bus = cmd - 7u;
            Aux& x = aux[bus];
            x.volume = peek16(a);
            const uint32_t in = list_addr(a + 2, list, 3 * kChannelBytes);
            x.in[kL] = in, x.in[kR] = in + kChannelBytes, x.in[kLs] = in + 2 * kChannelBytes;
            x.in[kRs] = list_addr(a + 6, list, kChannelBytes);
            x.out[kL] = list_addr(a + 10, list, kChannelBytes), x.out[kR] = list_addr(a + 14, list, kChannelBytes);
            x.out[kLs] = list_addr(a + 18, list, kChannelBytes), x.out[kRs] = list_addr(a + 22, list, kChannelBytes);
            aux_on[bus] = true, aux_dpl2[bus] = true;
            a += 26;
            break;
        }
        case 10: a += 8; break;  // APPROX: the compressor is saturation at the output
        case 11: case 12:
            output_cmd = cmd;
            master = peek16(a);
            output = list_addr(a + 6, list, kFrameBytes);
            a += 10;
            break;
        case 13:
            for (unsigned r = 0; r < 4; ++r) remotes[r] = list_addr(a + 4 * r, list, 2 * kRemoteSamples);
            a += 16;
            break;
        default:
            std::fprintf(stderr, "qilin_run: DSP: command %u in the list at %08X\n", cmd, list);
            throw Stop{Stop::Unsupported, 0, a - 2};
        }
    }
    if (!first_pb || !output || !mode_set) unsupported("a command list without voices, output or set-up", list);
    const bool dpl2 = mode == Mode::dpl2;
    if ((output_cmd == 12) != dpl2) unsupported("an output command for another mode than the set-up's", list);
    if (dpl2 && aux_on[3]) unsupported("aux C in Pro Logic II", list);
    // An aux bus given in the other mode's form (AX picks the form by the
    // mode): its round trip would take channels the command didn't give, a
    // Pro Logic II one the Rs that a stereo command leaves at address 0, a
    // write through it into host memory below the guest's.
    for (unsigned bus = 1; bus < kBuses; ++bus)
        if (aux_on[bus] && aux_dpl2[bus] != dpl2) unsupported("an aux command for another mode than the set-up's", list);
    if (mode != g_last_mode) {  // no old surround in a new mode
        g_dpl2.reset(), g_last_mode = mode;
        std::fprintf(stderr, "qilin_run: DSP: output %s\n", dpl2 ? "Dolby Pro Logic II" : "stereo");
    }

    // The chain of PBs, each linked by its physical address (0 ends it). A
    // link to a PB not wholly in guest memory (a voice freed and reused
    // under the chain, a stray write) stops, naming it; before, it was read
    // and written wherever it pointed, a crash outside the guest's memory.
    RemoteBus remote_mix = {};
    const bool any_remote = remotes[0] || remotes[1] || remotes[2] || remotes[3];
    uint32_t p = first_pb;
    for (unsigned n = 0; p != 0x80000000u; ++n) {
        if (n > 256) unsupported("a voice chain that doesn't end", first_pb);
        if (!guest_range_ok(p, pb::kSize)) unsupported("a voice outside guest memory", p);
        if (peek16(p + pb::kState) == pb::kRunning) mix_voice(p, buses, mode, any_remote ? &remote_mix : nullptr);
        p = dsp_cached(half_pair(p + pb::kNext));
    }
    ++stats().dsp_frames;
    for (unsigned bus = 1; bus < kBuses; ++bus)
        if (aux_on[bus]) aux_round_trip(buses[bus], aux[bus], dpl2 ? 4 : 3, buses[0]);

    // The output, with the master volume: L and R in stereo (S isn't heard);
    // the Pro Logic II matrix of L, R, Ls and Rs.
    if (dpl2) {
        float lt[kFrameSamples], rt[kFrameSamples];
        g_dpl2.encode(buses[0][kL], buses[0][kR], buses[0][kLs], buses[0][kRs], lt, rt);
        for (uint32_t i = 0; i < kFrameSamples; ++i) {
            poke16(output + 4 * i, uint16_t(clamp16((int64_t(std::llrint(lt[i])) * master) >> 15)));
            poke16(output + 4 * i + 2, uint16_t(clamp16((int64_t(std::llrint(rt[i])) * master) >> 15)));
        }
    } else {
        for (uint32_t i = 0; i < kFrameSamples; ++i) {
            poke16(output + 4 * i, uint16_t(clamp16((int64_t(buses[0][kL][i]) * master) >> 15)));
            poke16(output + 4 * i + 2, uint16_t(clamp16((int64_t(buses[0][kR][i]) * master) >> 15)));
        }
    }
    // The remote speakers' mixes, for AX's remote buffers (AXRmtGetSamples: the game encodes
    // them and sends them to the remotes, wpad.cpp).
    for (unsigned r = 0; r < 4; ++r)
        if (remotes[r])
            for (uint32_t i = 0; i < kRemoteSamples; ++i) poke16(remotes[r] + 2 * i, uint16_t(clamp16(remote_mix[r][i])));
}

QILIN_NATIVE(DSPInit) { dsp.initialised = true; }
QILIN_NATIVE(DSPCheckInit) { c.r[3] = dsp.initialised ? 1 : 0; }
// DSPAddTask(task): the DSP boots the task, which calls its init callback.
// AX spins on what that callback sets (a loop with no call in it), so it
// runs before this returns, as the console's DSP does while the CPU waits.
QILIN_NATIVE(DSPAddTask) {
    if (dsp.task) throw Stop{Stop::Unsupported, c.lr - 4, c.r[3]};  // only AX's task is expected
    dsp.task = c.r[3];
    const uint32_t init = peek32(dsp.task + kTaskInit);
    if (init) {
        c.r[3] = dsp.task;
        call_guest(c, init);
    }
    c.r[3] = dsp.task;
}
// The mailbox to the DSP takes mail at once.
QILIN_NATIVE(DSPCheckMailToDSP) { c.r[3] = 0; }
QILIN_NATIVE(DSPSendMailToDSP) {
    const uint32_t mail = c.r[3];
    if (!dsp.expect_list) {
        if (mail != kMailCommandList) {
            std::fprintf(stderr, "qilin_run: DSP: mail %08X (only AX's command lists are handled)\n", mail);
            throw Stop{Stop::Unsupported, c.lr - 4, mail};
        }
        dsp.expect_list = true;
        return;
    }
    dsp.expect_list = false;
    run_frame(mail);
    // The frame is done: the DSP yields, and AX's resume callback runs.
    const uint32_t task = dsp.task, resume = peek32(task + kTaskResume);
    post_interrupt([task, resume](Context& ctx) {
        ctx.r[3] = task;
        call_guest(ctx, resume);
    });
}
// AX asks the DSP to yield when a DMA interrupt finds it busy. Frames finish
// at once here, so there is nothing to hurry.
QILIN_NATIVE(DSPAssertTask) { c.r[3] = dsp.task; }

}  // namespace
