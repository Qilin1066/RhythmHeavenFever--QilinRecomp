// The Wii Remote's speaker, played through the host's output: wpad.cpp gives
// it what the game sends the remote (WPADControlSpeaker's commands and
// WPADSendStreamData's packets), audio.cpp mixes it into each AI frame. Header
// only, so the unit tests check the decoder and the packet path.
//
// The remote's side, as WiiBrew's "Wiimote" page describes it: a speaker is
// powered on, then configured (a format byte, 0x00 for 4-bit Yamaha ADPCM or
// 0x40 for 8-bit signed PCM, and a sample-rate divisor: 6 MHz over it for
// ADPCM, 12 MHz for PCM), then played; each data report carries up to 20
// bytes (40 ADPCM samples, high nibble first, or 20 PCM ones). Configuring it
// starts the ADPCM decoder again (its predictor and step), which otherwise
// runs on from one packet to the next. Mute keeps the stream going but
// silent.
//
// Here each remote's samples queue at their own rate and are taken at the
// output's, a few packets behind (the game sends 40 samples every 6.7 ms in
// bursts, AX frames take them every 3 ms), interpolated, at the remote's
// volume (the console's, 0-127, WPADGetSpeakerVolume) and lower than the
// TV's sound: the remote's is a small speaker in the player's hand.
// QILIN_REMOTE_SPEAKER=0 leaves it out. Runtime code: no std::format.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>

#include "env_flag.hpp"

namespace qilin::rt::speaker {

inline constexpr unsigned kRemotes = 4;
// The largest packet a data report carries.
inline constexpr uint32_t kPacketBytes = 20;

// The configuration's format byte.
enum class Format : uint8_t { adpcm4 = 0x00, pcm8 = 0x40 };
struct Config {
    Format format = Format::adpcm4;
    uint16_t rate_divisor = 1000;  // 6 MHz / 1000: 6 kHz ADPCM
};
// Samples a second the speaker plays (WiiBrew's rates; 0 for a divisor of 0, which plays nothing).
inline uint32_t sample_rate(const Config& c) {
    if (c.rate_divisor == 0) return 0;
    return (c.format == Format::pcm8 ? 12'000'000u : 6'000'000u) / c.rate_divisor;
}

// Yamaha's 4-bit ADPCM (the ADPCM-B form): each nibble is a sign bit and three
// bits of magnitude, which move the predictor by (2m + 1) / 8 of the step and
// scale the step by its own factor, the step kept in 127-24576.
class YamahaAdpcm {
public:
    void reset() { predictor_ = 0, step_ = kStepMin; }
    int16_t decode(uint8_t nibble) {
        static constexpr int32_t kScale[8] = {230, 230, 230, 230, 307, 409, 512, 614};
        const uint32_t m = nibble & 7u;
        const int32_t diff = step_ * int32_t(2 * m + 1) / 8;
        predictor_ = std::clamp(predictor_ + ((nibble & 8u) ? -diff : diff), -32768, 32767);
        step_ = std::clamp((step_ * kScale[m]) >> 8, kStepMin, kStepMax);
        return int16_t(predictor_);
    }
    int32_t predictor() const { return predictor_; }
    int32_t step() const { return step_; }

private:
    static constexpr int32_t kStepMin = 127, kStepMax = 24576;
    int32_t predictor_ = 0, step_ = kStepMin;
};

// One remote's speaker.
class Speaker {
public:
    static constexpr uint32_t kCapacity = 2048;  // samples queued at most (a third of a second at 6 kHz)

    // Powered on (configured: the decoder and the queue start again) or off.
    void power(bool on, const Config& config = {}) {
        on_ = on, muted_ = false, config_ = config;
        restart();
    }
    // WPAD_SPEAKER_PLAY: a new stream starts (the game's encoder starts from its first state).
    void restart() {
        decoder_.reset();
        head_ = count_ = 0;
        primed_ = dying_ = false;
        phase_ = 0, prev_ = cur_ = 0;
    }
    void mute(bool muted) { muted_ = muted; }
    bool on() const { return on_; }
    bool muted() const { return muted_; }
    uint32_t queued() const { return count_; }
    const YamahaAdpcm& decoder() const { return decoder_; }

    // A data report's bytes: decoded into the queue (the oldest let go of when it is full).
    void feed(const uint8_t* data, uint32_t bytes) {
        if (!on_) return;
        for (uint32_t i = 0; i < bytes; ++i) {
            if (config_.format == Format::pcm8) {
                push(int16_t(int8_t(data[i]) * 256));
            } else {
                push(decoder_.decode(uint8_t(data[i] >> 4)));
                push(decoder_.decode(uint8_t(data[i] & 15)));
            }
        }
    }

    // `frames` output samples at `out_rate` added to `out` (one channel, 32-bit), times `gain`.
    // The queue is taken while muted too, so the stream stays in time.
    void mix(int32_t* out, uint32_t frames, uint32_t out_rate, float gain) {
        const uint32_t rate = sample_rate(config_);
        if (!on_ || rate == 0 || out_rate == 0) return;
        // Played from a few packets in: the packets come in bursts, and the queue must not run
        // dry between them (each underrun a click).
        const uint32_t start = std::max<uint32_t>(rate / 50, 1);  // 20 ms
        if (!primed_) {
            if (count_ < start) return;
            primed_ = true, dying_ = false, phase_ = 0, prev_ = 0, cur_ = pop();  // (from silence)
        }
        const uint64_t step = (uint64_t(rate) << 32) / out_rate;
        for (uint32_t i = 0; i < frames; ++i) {
            phase_ += step;
            while (phase_ >= (uint64_t(1) << 32)) {
                phase_ -= uint64_t(1) << 32;
                if (count_ == 0) dying_ = true;
                if (dying_) {  // dry: the last sample dies away (cut to 0 it clicked), then silent until the queue has built up again
                    prev_ = cur_, cur_ = int16_t(cur_ / 2);
                    if (prev_ != 0) continue;
                    primed_ = false;
                    return;
                }
                prev_ = cur_, cur_ = pop();
            }
            if (muted_) continue;
            const float t = float(double(phase_) / 4294967296.0);
            out[i] += int32_t((float(prev_) + (float(cur_) - float(prev_)) * t) * gain);
        }
    }

private:
    void push(int16_t s) {
        if (count_ == kCapacity) head_ = (head_ + 1) % kCapacity, --count_;
        ring_[(head_ + count_) % kCapacity] = s;
        ++count_;
    }
    int16_t pop() {
        const int16_t s = ring_[head_];
        head_ = (head_ + 1) % kCapacity, --count_;
        return s;
    }

    bool on_ = false, muted_ = false, primed_ = false, dying_ = false;
    Config config_;
    YamahaAdpcm decoder_;
    std::array<int16_t, kCapacity> ring_{};
    uint32_t head_ = 0, count_ = 0;
    uint64_t phase_ = 0;  // 32.32, between prev_ and cur_
    int16_t prev_ = 0, cur_ = 0;
};

// The remotes' speakers, shared by the game's threads (WPAD's calls, AI's interrupt).
class Speakers {
public:
    // A remote's speaker, changed under the lock.
    template <class F>
    auto with(unsigned remote, F&& f) {
        std::lock_guard l(lock_);
        return f(remotes_[remote % kRemotes]);
    }
    // The console's speaker volume (0-127).
    void set_volume(uint8_t volume) {
        std::lock_guard l(lock_);
        volume_ = std::min<uint8_t>(volume, 127);
    }
    // Every remote's sound added to a frame of 16-bit stereo at `out_rate`, saturating.
    void mix(int16_t* lr, uint32_t frames, uint32_t out_rate) {
        constexpr uint32_t kMax = 1024;
        int32_t sum[kMax] = {};
        frames = std::min(frames, kMax);
        bool any = false;
        {
            std::lock_guard l(lock_);
            const float gain = kLevel * float(volume_) / 127.0f;
            for (Speaker& s : remotes_)
                if (s.on()) any = true, s.mix(sum, frames, out_rate, gain);
        }
        if (!any) return;
        for (uint32_t i = 0; i < frames; ++i)
            for (unsigned ch = 0; ch < 2; ++ch)
                lr[2 * i + ch] = int16_t(std::clamp<int32_t>(int32_t(lr[2 * i + ch]) + sum[i], -32768, 32767));
    }

    static constexpr float kLevel = 0.5f;  // the remote's full volume against the TV's full scale

private:
    std::mutex lock_;
    Speaker remotes_[kRemotes];
    uint8_t volume_ = 0x58;
};

inline Speakers& speakers() {
    static Speakers s;
    return s;
}

// QILIN_REMOTE_SPEAKER: on unless set to an off value (0, false, no, off).
inline bool enabled() {
    static const bool on = [] {
        const char* v = std::getenv("QILIN_REMOTE_SPEAKER");
        if (!v || !*v) return true;
        const std::optional<bool> f = flag_value(v);
        if (!f) std::fprintf(stderr, "qilin_run: QILIN_REMOTE_SPEAKER=%s is neither on nor off: the remote's speaker stays on\n", v);
        return f.value_or(true);
    }();
    return on;
}

}  // namespace qilin::rt::speaker
