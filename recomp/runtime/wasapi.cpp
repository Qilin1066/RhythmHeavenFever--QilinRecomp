// WASAPI's exclusive mode (wasapi.hpp). Runtime code: no std::format.
#include "wasapi.hpp"

#include <SDL3/SDL.h>

#include "settings.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <mmreg.h>

namespace qilin::rt::host::wasapi {

namespace {

// The interfaces' and formats' identifiers, written out (the SDK's own
// definitions need __uuidof or INITGUID, which differ between compilers).
constexpr GUID kClsidEnumerator = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
constexpr GUID kIidEnumerator = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
constexpr GUID kIidClient = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
constexpr GUID kIidRender = {0xF294ACFC, 0x3146, 0x4483, {0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2}};
constexpr GUID kIidVolume = {0x5CDF2C82, 0x841E, 0x4546, {0x97, 0x22, 0x0C, 0xF7, 0x40, 0x78, 0x22, 0x9A}};
constexpr GUID kSubPcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
constexpr GUID kSubFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
#ifndef AUDCLNT_E_BUFFER_ERROR
#define AUDCLNT_E_BUFFER_ERROR AUDCLNT_ERR(0x018)
#endif

std::atomic<bool> g_playing{false}, g_lost{false};
// An open the main thread stopped waiting for (a driver hung in Activate or Initialize): its
// thread, if it gets there late, mustn't start the device and hold it (exclusively, so that
// even the shared fallback found it in use). Under g_open_lock: each open's number, the last
// one given up on, the last one that started the device.
std::mutex g_open_lock;
uint64_t g_open_number = 0, g_open_abandoned = 0, g_open_committed = 0;
// close(): the open whose thread is asked to let go of the device, and the last one whose thread
// has left its stream (it no longer reads it, so the host may destroy it).
std::atomic<uint64_t> g_close_number{0}, g_left_number{0};

// A COM pointer, released when it goes.
template <class T>
struct Com {
    T* p = nullptr;
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { reset(); }
    void reset() {
        if (p) p->Release();
        p = nullptr;
    }
    T* operator->() const { return p; }
    void** out() {
        reset();
        return reinterpret_cast<void**>(&p);
    }
};

struct Format {
    WAVEFORMATEXTENSIBLE wf{};
    SDL_AudioFormat sdl = SDL_AUDIO_UNKNOWN;
    const char* name = "";
};

Format make_format(DWORD rate, WORD channels, DWORD mask, WORD bits, WORD valid, bool is_float) {
    Format f;
    WAVEFORMATEX& w = f.wf.Format;
    w.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    w.nChannels = channels, w.nSamplesPerSec = rate, w.wBitsPerSample = bits;
    w.nBlockAlign = WORD(channels * bits / 8), w.nAvgBytesPerSec = rate * w.nBlockAlign;
    w.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    f.wf.Samples.wValidBitsPerSample = valid;
    f.wf.dwChannelMask = mask;
    f.wf.SubFormat = is_float ? kSubFloat : kSubPcm;
    f.sdl = is_float ? SDL_AUDIO_F32LE : bits == 32 ? SDL_AUDIO_S32LE : SDL_AUDIO_S16LE;
    f.name = is_float ? "32-bit float" : bits == 32 ? (valid == 24 ? "24-bit in 32" : "32-bit") : "16-bit";
    return f;
}

struct Result {
    bool ok = false;
    const char* why = "";
    Opened opened;
};

// The device's thread: opens it (answering through `ready`), then fills each
// period from the stream until the device goes away.
void run(std::promise<Result> ready, uint64_t number) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        Result r;
        auto fail = [&](const char* why) {
            r.why = why;
            ready.set_value(r);
        };
        Com<IMMDeviceEnumerator> enumerator;
        Com<IMMDevice> device;
        Com<IAudioClient> client;
        if (FAILED(CoCreateInstance(kClsidEnumerator, nullptr, CLSCTX_ALL, kIidEnumerator, enumerator.out())) ||
            FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, reinterpret_cast<IMMDevice**>(device.out()))) ||
            FAILED(device->Activate(kIidClient, CLSCTX_ALL, nullptr, client.out()))) {
            fail("no default output device");
            goto done;
        }
        {
            // The device's own channels and layout, from its shared format.
            WAVEFORMATEX* mix = nullptr;
            if (FAILED(client->GetMixFormat(&mix)) || !mix) {
                fail("the device has no format");
                goto done;
            }
            const WORD channels = mix->nChannels;
            const DWORD mix_rate = mix->nSamplesPerSec;
            DWORD mask = channels == 2 ? (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT) : 0;
            if (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE) mask = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mix)->dwChannelMask;
            CoTaskMemFree(mix);
            // The first format the device takes exclusively: 48 kHz first
            // (the game's 32 kHz resamples cleanly to any), then its own rate,
            // then the others; float, 24 in 32, 32 and 16-bit samples.
            const DWORD rates[] = {48000, mix_rate, 44100, 96000, 88200, 192000};
            Format chosen;
            bool found = false;
            for (DWORD rate : rates) {
                const Format kinds[] = {make_format(rate, channels, mask, 32, 32, true), make_format(rate, channels, mask, 32, 24, false),
                                        make_format(rate, channels, mask, 32, 32, false), make_format(rate, channels, mask, 16, 16, false)};
                for (const Format& f : kinds)
                    if (client->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, &f.wf.Format, nullptr) == S_OK) {
                        chosen = f, found = true;
                        break;
                    }
                if (found) break;
            }
            if (!found) {
                fail("no exclusive format the device takes");
                goto done;
            }
            REFERENCE_TIME default_period = 0, min_period = 0;
            client->GetDevicePeriod(&default_period, &min_period);
            // The device's shortest period where the queue is held short (the latency asked for
            // is under three of its default periods plus 4 ms: 34 ms for the usual 10 ms one),
            // else its default one. Behind a long queue (55 ms, Windows' default now) a 3 ms
            // period saves a few ms of the lag but wakes this thread three times as often, with
            // 3 ms to answer each time: a busy laptop's thread that missed one (its power plan, a
            // driver's DPC) was a click, where a 10 ms period has the slack. (Before, always the
            // shortest.)
            const double latency_ms = double(settings().audio_latency_ms);
            const bool short_queue = latency_ms < 3.0 * double(default_period) / 10'000.0 + 4.0;
            REFERENCE_TIME period = (short_queue && min_period) || !default_period ? min_period : default_period;
            HRESULT hr = client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period, period,
                                            &chosen.wf.Format, nullptr);
            if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
                // The period in whole frames the device can align to, then a
                // fresh client (a refused Initialize leaves it unusable).
                UINT32 frames = 0;
                client->GetBufferSize(&frames);
                period = REFERENCE_TIME(10'000'000.0 * frames / chosen.wf.Format.nSamplesPerSec + 0.5);
                if (FAILED(device->Activate(kIidClient, CLSCTX_ALL, nullptr, client.out()))) {
                    fail("the device went away");
                    goto done;
                }
                hr = client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period, period,
                                        &chosen.wf.Format, nullptr);
            }
            if (hr == AUDCLNT_E_DEVICE_IN_USE) {
                fail("another program has the device to itself");
                goto done;
            }
            if (FAILED(hr)) {
                fail("the device refused exclusive mode");
                goto done;
            }
            const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            UINT32 frames = 0;
            Com<IAudioRenderClient> render;
            if (!event || FAILED(client->SetEventHandle(event)) || FAILED(client->GetBufferSize(&frames)) || frames == 0 ||
                FAILED(client->GetService(kIidRender, render.out()))) {
                if (event) CloseHandle(event);
                fail("the device's buffer can't be set up");
                goto done;
            }
            // Exclusive mode bypasses Windows' volume and mute unless the
            // device does them itself: then they're applied here, as the
            // shared mode would.
            Com<IAudioEndpointVolume> volume;
            bool soft_volume = false;
            if (SUCCEEDED(device->Activate(kIidVolume, CLSCTX_ALL, nullptr, volume.out()))) {
                DWORD hw = 0;
                volume->QueryHardwareSupport(&hw);
                soft_volume = !(hw & ENDPOINT_HARDWARE_SUPPORT_VOLUME);
            } else {
                volume.reset();
            }
            const SDL_AudioSpec src{SDL_AUDIO_S16, 2, 32000};
            const SDL_AudioSpec dst{chosen.sdl, int(channels), int(chosen.wf.Format.nSamplesPerSec)};
            SDL_AudioStream* stream = SDL_CreateAudioStream(&src, &dst);
            if (!stream) {
                CloseHandle(event);
                fail("SDL can't convert to the device's format");
                goto done;
            }
            const UINT32 block = chosen.wf.Format.nBlockAlign;
            BYTE* data = nullptr;
            if (SUCCEEDED(render->GetBuffer(frames, &data))) render->ReleaseBuffer(frames, AUDCLNT_BUFFERFLAGS_SILENT);
            DWORD task = 0;
            const HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
            bool given_up = false;
            {
                const std::lock_guard l(g_open_lock);
                if (g_open_abandoned == number) given_up = true;
                else g_open_committed = number;
            }
            if (given_up || FAILED(client->Start())) {
                // (Opened again after every loss of the device: nothing of a refusal may stay.)
                g_left_number.store(number, std::memory_order_release);  // (never took the stream)
                SDL_DestroyAudioStream(stream);
                if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
                CloseHandle(event);
                fail("the device won't start");
                goto done;
            }
            r.ok = true;
            r.opened.stream = stream, r.opened.rate = int(chosen.wf.Format.nSamplesPerSec), r.opened.channels = channels;
            r.opened.period_ms = 1000.0 * frames / chosen.wf.Format.nSamplesPerSec, r.opened.sample = chosen.name;
            ready.set_value(r);

            const int bytes = int(frames * block);
            // Passes of the device a second, for the checks below to keep their pace whatever
            // the period (they counted passes of a 3 ms one: a 10 ms period made Windows' volume
            // take 1.3 s to apply and the change of default output 5 s to be followed).
            const unsigned per_second = std::max(1u, unsigned(chosen.wf.Format.nSamplesPerSec / frames));
            const unsigned volume_every = std::max(1u, per_second / 3), default_every = per_second;
            // The device's ID, to notice when Windows' default output becomes another (a headset
            // plugged in): shared mode follows it, and so does this, as a loss (host.cpp opens the
            // new default). Before, the sound stayed on the old device.
            const auto device_id = [](IMMDevice* d) {
                std::wstring id;
                LPWSTR text = nullptr;
                if (d && SUCCEEDED(d->GetId(&text)) && text) id = text;
                if (text) CoTaskMemFree(text);
                return id;
            };
            const std::wstring own_id = device_id(device.p);
            // A device asks every period while it runs. One that hasn't asked
            // for 2 s (a driver that hung, a Bluetooth or USB output that went
            // quiet without being removed) is taken as lost, as one whose
            // buffer can't be had: the output is opened again (host.cpp).
            // Before, the wait went on for ever, the queue filled, and every
            // frame of the game's sound was dropped from then on.
            unsigned stalls = 0, refused = 0;
            bool hung = false, closing = false;
            for (unsigned n = 0;; ++n) {
                const bool signalled = WaitForSingleObject(event, 200) == WAIT_OBJECT_0;
                if (g_close_number.load(std::memory_order_acquire) == number) {
                    closing = true;
                    break;
                }
                if (!signalled) {
                    if (++stalls < 10) continue;  // a stall: wait on
                    hung = true;
                    break;
                }
                stalls = 0;
                // In exclusive mode Windows may answer a pass with no buffer (AUDCLNT_E_BUFFER_ERROR:
                // the packet isn't free yet), and says to wait for the next pass, and only after
                // many in a row to start the device again. Before, the first one was taken for a
                // lost device: the sound stopped for the 2 s until the output was opened again,
                // and the next opening could fall back to the shared mode.
                const HRESULT got_buffer = render->GetBuffer(frames, &data);
                if (got_buffer == AUDCLNT_E_BUFFER_ERROR) {
                    if (++refused < 100) continue;  // 100 passes of them in a row: lost
                    break;
                }
                refused = 0;
                if (FAILED(got_buffer)) break;  // the device went away
                int got = 0;
                if (g_playing.load(std::memory_order_acquire)) got = std::max(SDL_GetAudioStreamData(stream, data, bytes), 0);
                if (got < bytes) std::memset(data + got, 0, size_t(bytes - got));
                render->ReleaseBuffer(frames, 0);
                if (volume.p && n % volume_every == 0) {  // three times a second
                    BOOL mute = FALSE;
                    float db = 0;
                    volume->GetMute(&mute);
                    volume->GetMasterVolumeLevel(&db);
                    const float gain = mute ? 0.0f : soft_volume ? std::pow(10.0f, db / 20.0f) : 1.0f;
                    SDL_SetAudioStreamGain(stream, gain);
                }
                if (n % default_every == default_every / 2 && !own_id.empty()) {  // every second
                    Com<IMMDevice> now;
                    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, reinterpret_cast<IMMDevice**>(now.out()))) &&
                        device_id(now.p) != own_id && !device_id(now.p).empty())
                        break;  // the default output changed
                }
            }
            // A device that stopped asking (a driver that hung) is said lost before it is stopped:
            // Stop() on it may never return, and the output must be opened again meanwhile.
            // Otherwise the device is let go of first (the client, its services), so the next
            // opening, on the same device when its format changed under it (some laptops' drivers
            // do as the power source changes), doesn't find it still held by this one.
            g_left_number.store(number, std::memory_order_release);
            if (hung && !closing) g_lost.store(true, std::memory_order_release);
            client->Stop();
            render.reset();
            volume.reset();
            client.reset();
            if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
            CloseHandle(event);
            // (Not again for a hung one: by now the next output may have been opened, and this
            // would say it lost.)
            // (Nor for one the host closed: it isn't lost, and the host is opening another.)
            if (!hung && !closing) g_lost.store(true, std::memory_order_release);
        }
    done:;
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

}  // namespace

bool open(Opened& out, const char*& why) {
    g_playing = false, g_lost = false;
    std::promise<Result> ready;
    std::future<Result> answer = ready.get_future();
    uint64_t number = 0;
    {
        const std::lock_guard l(g_open_lock);
        number = ++g_open_number;
    }
    // (A thread that can't be started, the process short of resources, is a refusal like any
    // other, and the shared mode is used: before, the exception ended the game.)
    try {
        std::thread(run, std::move(ready), number).detach();
    } catch (const std::system_error&) {
        why = "the device's thread can't be started";
        return false;
    }
    // At most 3 s: a driver that hangs opening the device froze the main loop (input, the
    // menu, quitting) for good, as the output was opened again after a loss.
    if (answer.wait_for(std::chrono::seconds(3)) != std::future_status::ready) {
        const std::lock_guard l(g_open_lock);
        if (g_open_committed != number) {
            g_open_abandoned = number;
            why = "the device isn't answering";
            return false;
        }
    }
    const Result r = answer.get();
    if (!r.ok) {
        why = r.why;
        return false;
    }
    out = r.opened;
    return true;
}

void start() { g_playing.store(true, std::memory_order_release); }

bool close() {
    uint64_t number = 0;
    {
        const std::lock_guard l(g_open_lock);
        number = g_open_committed;
    }
    g_playing.store(false, std::memory_order_release);
    if (number == 0) return true;
    g_close_number.store(number, std::memory_order_release);
    // A pass comes every period (3-10 ms), a stalled device's wait ends within 200 ms.
    for (int i = 0; i < 1000; ++i) {
        if (g_left_number.load(std::memory_order_acquire) == number) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}
bool lost() { return g_lost.load(std::memory_order_acquire); }

}  // namespace qilin::rt::host::wasapi
