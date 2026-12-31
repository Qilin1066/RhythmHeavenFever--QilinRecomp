// The sound for a playback device of a low rate (audio_band_limit.hpp), through SDL's own change of
// rate, no device needed: what lies above half the device's rate doesn't come back mirrored, what
// lies below stays, and a device that can play all of the game's sound gets its samples unchanged.
#include <SDL3/SDL.h>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <vector>

#include "audio_band_limit.hpp"

namespace {
int g_failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

constexpr int kRate = 32000;  // the game's

// A second of a tone, 16-bit stereo, as the game makes it.
std::vector<int16_t> tone(double hz) {
    std::vector<int16_t> out(2 * kRate);
    for (size_t i = 0; i < size_t(kRate); ++i) out[2 * i] = out[2 * i + 1] = int16_t(16384 * std::sin(2 * std::numbers::pi * hz * double(i) / kRate));
    return out;
}

// What a device of `device` Hz plays of it, against what went in (1: as loud).
double played(double hz, int device) {
    const SDL_AudioSpec from{SDL_AUDIO_S16, 2, kRate}, to{SDL_AUDIO_S16, 2, device};
    SDL_AudioStream* const stream = SDL_CreateAudioStream(&from, &to);
    if (!stream) return -1;
    qilin::AudioBandLimit limit;
    limit.set(kRate, unsigned(device));
    std::vector<int16_t> sound = tone(hz);
    for (size_t at = 0; at < size_t(kRate); at += 100) limit.process(sound.data() + 2 * at, 100, 2);  // in blocks, as play_audio does
    SDL_PutAudioStreamData(stream, sound.data(), int(sound.size() * sizeof(int16_t)));
    SDL_FlushAudioStream(stream);
    std::vector<int16_t> out(size_t(2 * device));
    const int got = SDL_GetAudioStreamData(stream, out.data(), int(out.size() * sizeof(int16_t)));
    SDL_DestroyAudioStream(stream);
    const size_t samples = got > 0 ? size_t(got) / sizeof(int16_t) : 0;
    if (samples < size_t(device)) return -1;
    double sum = 0;
    for (size_t i = samples / 2; i < samples; ++i) sum += double(out[i]) * double(out[i]);
    return std::sqrt(sum / double(samples - samples / 2)) / (16384 / std::numbers::sqrt2);
}
}  // namespace

int main() {
    const double mirrored16 = played(12000, 16000), mirrored24 = played(15000, 24000);
    std::printf("     12 kHz on a 16 kHz device: %.4f; 15 kHz on a 24 kHz one: %.4f\n", mirrored16, mirrored24);
    check(mirrored16 >= 0 && mirrored16 < 0.01, "a 16 kHz device: a tone it can't play doesn't come back mirrored");
    check(mirrored24 >= 0 && mirrored24 < 0.03, "a 24 kHz device: the same");
    check(std::fabs(played(1000, 16000) - 1) < 0.02 && std::fabs(played(1000, 24000) - 1) < 0.02, "what it can play stays as loud");
    const std::vector<int16_t> before = tone(15000);
    bool same = true;
    for (const unsigned device : {0u, 32000u, 44100u, 48000u, 96000u, 192000u}) {
        qilin::AudioBandLimit limit;
        limit.set(kRate, device);
        std::vector<int16_t> sound = before;
        limit.process(sound.data(), size_t(kRate), 2);
        same &= limit.idle() && sound == before;
    }
    check(same, "a device that can play it all gets the samples unchanged");
    // SDL opens a new default device with the old one held, for as long as that takes (a Bluetooth headset): the thread that
    // makes the sound mustn't wait for it to learn the device's rate. (Here the mix takes 1.8 s: SDL holds the device.)
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    const SDL_AudioSpec made{SDL_AUDIO_S16, 2, kRate}, device{SDL_AUDIO_S16, 2, 16000};
    static std::atomic<bool> held{false};
    SDL_AudioStream* const stream = SDL_Init(SDL_INIT_AUDIO) ? SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &made, nullptr, nullptr) : nullptr;
    check(stream && SDL_SetAudioPostmixCallback(SDL_GetAudioStreamDevice(stream), [](void*, const SDL_AudioSpec*, float*, int) {
        if (!held.exchange(true)) SDL_Delay(1800);
    }, nullptr) && SDL_ResumeAudioStreamDevice(stream), "a device to play on");
    for (int i = 0; stream && !held && i < 500; ++i) SDL_Delay(10);
    qilin::AudioBandLimit limit;
    const Uint64 from = SDL_GetTicks();
    if (stream) limit.follow(stream, kRate);
    const Uint64 took = SDL_GetTicks() - from;
    std::printf("     a device held for 1.8 s: its rate known after %d ms\n", static_cast<int>(took));
    check(held && took <= 700, "the rate of a device that SDL holds is known without waiting for it");
    if (stream) SDL_DestroyAudioStream(stream);
    // The rate itself: a stream turned into 16 kHz is limited for it.
    SDL_AudioStream* const low = SDL_CreateAudioStream(&made, &device);
    limit.follow(low, kRate);
    check(low && !limit.idle(), "the rate a stream is turned into is the device's");
    SDL_DestroyAudioStream(low);
    SDL_Quit();
    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
