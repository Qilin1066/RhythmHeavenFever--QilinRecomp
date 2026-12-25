// revolution/wpad (the Wii Remote), native at its API. KPAD, the remote
// processing above it, is lifted.
//
// The remote: WPAD drives KPAD through two callbacks, as KPAD's code shows:
// the connect callback (chan, 0 connected / else disconnected) and, once
// connected, the sampling callback for every report, in which KPAD reads
// the latest status with WPADRead. Each report is one sample of the remote's
// buttons, taken as it is made: every read until the next gives the same.
// Every channel follows its own host gamepad and scripted or bot input; the
// keyboard and touch play channel 0, or channel 1 (keyboard_channel: Dual
// Play with one controller).
//
// Nothing is made up for motion or the pointer: the pointer sees no IR
// objects (the remote isn't aimed at the sensor bar), acceleration and its
// calibration read zero (KPAD then uses its own default). The game is
// played with buttons. Functions are added as bring-up reaches them, each
// checked against how its callers use the result. Runtime code: no
// std::format.
#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "console.hpp"
#include "host.hpp"
#include "input.hpp"
#include "interrupts.hpp"
#include "native.hpp"
#include "remote_speaker.hpp"
#include "settings.hpp"

namespace {

using namespace qilin::rt;

constexpr unsigned kChannels = host::kRemoteChannels;
constexpr int32_t kErrNoController = -1, kErrNotReady = -2;
constexpr uint32_t kStateSetup = 3;  // WPADGetStatus: ready (KPADInitEx tests for it)
// How often a remote reports. TO CONFIRM against the console: the game
// timestamps samples, so this matters for rhythm timing.
constexpr uint64_t kReportPeriod = kTimeBaseHz / 200;
// A remote takes a moment to connect after WPAD starts.
constexpr uint64_t kConnectDelay = kTimeBaseHz / 10;
// WPADStatus, as KPAD reads it: buttons +0, acceleration +2/+4/+6, four IR
// objects from +8 (8 bytes each), device type +40, error +41.
constexpr uint32_t kStatusBytes = 42, kStatusDev = 40, kStatusErr = 41;
// Device types (WPADProbe, the status's +40): a core remote, and none there.
constexpr uint8_t kDevCore = 0, kDevNotFound = 253;
// WPAD_FMT_CORE: buttons only, the report a remote sends from the moment it connects until the
// game asks for another (WPADSetDataFormat).
constexpr uint32_t kFormatCore = 0;

struct Wpad {
    uint32_t alloc = 0, free = 0;  // WPADRegisterAllocator: WPAD's memory, which the native WPAD doesn't need
    bool initialised = false, by_kpad = false, motor_enabled = true;
    uint32_t connect_cb[kChannels] = {}, sampling_cb[kChannels] = {}, extension_cb[kChannels] = {};
    bool connected[kChannels] = {}, present[kChannels] = {}, wait_for_release[kChannels] = {};
    // WPADDisconnect's connection still dropping: its callback (chan, no controller) is yet to
    // come, and the remote can't connect again before it has (it did, and the late callback then
    // told KPAD a connected remote had gone).
    bool disconnecting[kChannels] = {};
    bool speaker_on[kChannels] = {}, motor[kChannels] = {};
    uint8_t led[kChannels] = {};  // the player LEDs lit (WPADControlLed; WPADGetInfoAsync's +21)
    bool rumble_setting = true;  // the settings' rumble as last taken: the menu's change is seen (motor_on)
    uint32_t format[kChannels] = {};
    bool dpd[kChannels] = {};
    // What the host held on each channel as the report was made, read before its taps are taken
    // (WPADRead used to read the host again at each read, so two reads in one report could
    // differ, and a press landing between taking the taps and reading was shown at once and its
    // tap counted again at the next report, as a second press).
    uint16_t held[kChannels] = {};
    // Bits the last report showed from held alone, before their own tap had come: the host
    // makes a press held a moment before it adds its tap, and a report in between saw the press
    // with no tap. That tap, in the next report, is the same press, not another.
    uint16_t untapped[kChannels] = {};
    // Each channel's taps since the last report, shown by every read until the next one: a
    // button pressed and let go within a report's 5 ms is still a press. Its controller's
    // (host::take_pad_taps), the keyboard's on the keyboard's channel (host::take_key_taps), and
    // on channel 0 the script's and the bot's (input_taps).
    uint16_t taps[kChannels] = {};
    // A press of a button another input already holds (A on Space, held, and A on Right
    // Shift, tapped): ORed into a held bit it was no new press, and KPAD saw none. Such a
    // button reads released for one report (`release`), then pressed again in the next
    // (`repress`), as two presses on one remote would. `shown`: what the last report gives.
    uint16_t shown[kChannels] = {}, release[kChannels] = {}, repress[kChannels] = {};
    // The press that woke a remote: a console's remote connects on a press of any button, and
    // that press is never input (the remote sends its first report a moment later, once the
    // connection is up). Here the press was given to the game in the report that connected the
    // remote, before KPAD had the remote's type, on a remote the game was still setting up. (Not
    // what stopped Dual Play's game card, #4: WPADGetInfoAsync says.) Each bit stays masked
    // until it is let go of; its late tap is the same press. Remotes connected at the first
    // report were already there when the game started, as a console's are, and keep what is held.
    uint16_t wake[kChannels] = {};
    bool reported = false;  // the first report has been made
} wpad;

void call_back(Context& c, uint32_t fn, uint32_t r3, uint32_t r4) {
    c.r[3] = r3, c.r[4] = r4;
    call_guest(c, fn);
}

const char* name_of(uint32_t fn) {
    const Symbol* s = fn ? symbol_at(fn) : nullptr;
    return s ? s->name : "none";
}

void connect(Context& c, unsigned ch) {
    wpad.connected[ch] = true;
    // WPAD lights the player's LED as the remote connects (WPADGetInfoAsync shows it).
    wpad.led[ch] = uint8_t(1u << ch);
    // A remote connects sending its core report: a format the game set for an earlier
    // connection is gone with it (KPAD compares what WPADGetDataFormat says with what it wants,
    // and asks again only when they differ).
    wpad.format[ch] = kFormatCore;
    ++stats().remotes_connected;
    const uint32_t cb = wpad.connect_cb[ch];
    if (cb) call_back(c, cb, ch, 0);
    // Then WPAD reads the remote's status and tells the extension callback what is attached: a
    // core remote, nothing in its port. KPAD keeps the device type from it; it was never told, so
    // a remote that joined after start (Dual Play's second player, #4) kept an unknown type.
    if (wpad.extension_cb[ch])
        post_interrupt([ch](Context& ctx) {
            if (wpad.connected[ch] && wpad.extension_cb[ch]) call_back(ctx, wpad.extension_cb[ch], ch, kDevCore);
        }, kIoLatency);
    std::fprintf(stderr, "qilin_run: Wii Remote %u connected (connect callback %s, sampling callback %s)\n", ch + 1,
                 name_of(cb), name_of(wpad.sampling_cb[ch]));
}

void drop_connection(unsigned ch) {
    wpad.connected[ch] = false;
    wpad.dpd[ch] = false;
    wpad.speaker_on[ch] = false;
    // (The speaker goes with the connection: its queued sound and decoder too.)
    speaker::speakers().with(ch, [](speaker::Speaker& s) { s.power(false); });
    wpad.motor[ch] = false;
    // A re-press under way goes with the connection: left, its press came at the next report,
    // which connected the remote again at once after WPADDisconnect.
    wpad.release[ch] = wpad.repress[ch] = 0;
    wpad.wake[ch] = 0;
    host::rumble(ch, false);
}

bool motor_on();  // (below)

// Deliver hotplug and sampling to KPAD independently for each remote. A guest
// disconnect leaves the source present, so only a fresh press reconnects it.
void report(Context& c) {
    // The rumble switch turned off in the settings menu stops a motor already running (it ran
    // on until the game next set it), as WPADEnableMotor(FALSE) does.
    if (!motor_on())
        for (unsigned ch = 0; ch < kChannels; ++ch)
            if (wpad.motor[ch]) wpad.motor[ch] = false, host::rumble(ch, false);
    // What is held first, then the taps: a press that lands in between is then in the taps,
    // never in held alone with its tap left for the next report.
    for (unsigned ch = 0; ch < kChannels; ++ch) wpad.held[ch] = uint16_t(input_buttons(ch) & kCoreButtons);
    const uint16_t key_taps = host::windowed() ? host::take_key_taps() : 0;
    uint16_t untapped[kChannels] = {};
    for (unsigned ch = 0; ch < kChannels; ++ch)
    {
        // (A scripted or bot press shorter than a report fell between two of them and was never
        // read: a QILIN_INPUT press of 3 ms, or a bot's, timed to the game's clock, inside a frame.)
        uint16_t taps = uint16_t(((host::windowed() ? host::take_pad_taps(ch) : 0) | (ch == keyboard_channel() ? key_taps : 0) |
                                  input_taps(ch)) &
                                 kCoreButtons);
        // (A waking press's tap, late or not, is that press; a bit let go of is input again.)
        taps = uint16_t(taps & ~wpad.wake[ch]);
        wpad.wake[ch] = uint16_t(wpad.wake[ch] & wpad.held[ch]);
        const uint16_t late = uint16_t(taps & wpad.untapped[ch]);  // the last report showed this press already
        taps = uint16_t(taps & ~late);
        const uint16_t again = wpad.connected[ch] ? uint16_t(taps & wpad.shown[ch]) : uint16_t(0);
        taps = uint16_t((taps & ~again) | wpad.repress[ch]);
        // (A re-press is a tap of its own: the bit let go of for one report comes back with it.)
        untapped[ch] = uint16_t(wpad.held[ch] & ~wpad.shown[ch] & ~taps & ~wpad.wake[ch]);
        wpad.release[ch] = again, wpad.repress[ch] = again;
        wpad.taps[ch] = taps;
        wpad.shown[ch] = uint16_t((wpad.held[ch] | taps) & ~again & ~wpad.wake[ch]);
    }
    for (unsigned ch = 0; ch < kChannels; ++ch) {
        const bool present = input_present(ch);
        const bool joined = present && !wpad.present[ch];
        const bool was_connected = wpad.connected[ch];
        const uint16_t taps = wpad.taps[ch];
        wpad.present[ch] = present;
        if (!present) {
            wpad.wait_for_release[ch] = false;
            if (wpad.connected[ch]) {
                drop_connection(ch);
                if (const uint32_t cb = wpad.connect_cb[ch]) call_back(c, cb, ch, static_cast<uint32_t>(kErrNoController));
            }
        } else if (!wpad.connected[ch] && !wpad.disconnecting[ch]) {
            const bool pressed = (wpad.held[ch] | taps) != 0;
            if (joined || (pressed && !wpad.wait_for_release[ch])) {
                connect(c, ch);
                // The press that woke it isn't input (see `wake`); one connected at the first
                // report was there from the start.
                if (wpad.reported) {
                    wpad.wake[ch] = uint16_t(wpad.held[ch] | taps);
                    wpad.shown[ch] = 0;
                }
            }
            if (!pressed) wpad.wait_for_release[ch] = false;
        }
        // A remote's first sample comes at the report after it connected, as KPAD has its
        // connect callback first (the wake press isn't one of its buttons).
        const bool sampled = wpad.connected[ch] && was_connected && wpad.sampling_cb[ch];
        wpad.untapped[ch] = sampled ? untapped[ch] : 0;
        if (sampled) {
            ++stats().remote_reports;
            call_back(c, wpad.sampling_cb[ch], ch, 0);
        }
    }
    wpad.reported = true;
}

uint32_t channel(const Context& c) {
    if (c.r[3] >= kChannels) throw Stop{Stop::Unsupported, c.lr - 4, c.r[3]};
    return c.r[3];
}
// Sets a per-channel callback and returns the old one, as the SDK's setters do.
void swap_callback(Context& c, uint32_t (&slot)[kChannels]) {
    const uint32_t ch = channel(c), old = slot[ch];
    slot[ch] = c.r[4];
    c.r[3] = old;
}

QILIN_NATIVE(WPADRegisterAllocator) { wpad.alloc = c.r[3], wpad.free = c.r[4]; }
QILIN_NATIVE(WPADInit) {
    if (wpad.initialised) return;
    wpad.initialised = true;
    // The console's rumble setting (SC's BT.MOT): the settings' rumble, which the HOME Menu's switch
    // saves (WPADSaveConfig). It started on whatever the settings said.
    wpad.motor_enabled = settings().rumble;
    wpad.rumble_setting = settings().rumble;
    if (input_source()) post_interrupt([](Context& ctx) {
        report(ctx);
        add_periodic(kReportPeriod, report);
    }, kConnectDelay);
}
QILIN_NATIVE(WPADGetStatus) { c.r[3] = wpad.initialised ? kStateSetup : 0; }
// The console's settings for the pointer: sensitivity (1-5) and whether the
// sensor bar is above the TV.
QILIN_NATIVE(WPADGetDpdSensitivity) { c.r[3] = console().dpd_sensitivity; }
QILIN_NATIVE(WPADGetSensorBarPosition) { c.r[3] = console().sensor_bar_above ? 1 : 0; }
QILIN_NATIVE(WPADSetConnectCallback) { swap_callback(c, wpad.connect_cb); }
QILIN_NATIVE(WPADSetSamplingCallback) { swap_callback(c, wpad.sampling_cb); }
QILIN_NATIVE(WPADSetExtensionCallback) { swap_callback(c, wpad.extension_cb); }
QILIN_NATIVE(WPADSetCallbackByKPAD) { wpad.by_kpad = c.r[3] & 0xFF; }
QILIN_NATIVE(WPADIsUsedCallbackByKPAD) { c.r[3] = wpad.by_kpad ? 1 : 0; }
// MotionPlus: none, with no remote.
QILIN_NATIVE(WPADiGetMplsStatus) {
    channel(c);
    c.r[3] = 0;
}
// The Balance Board and MotionPlus, for what the game may ask of them all the same (KPAD's own paths
// do): neither is there, and the calls say so, where each stopped the game when first reached.
// WBC: the discs of this game hold the library's version for no board, whose calls do nothing but
// return these.
QILIN_NATIVE_OPTIONAL(WBCSetupCalibration) { c.r[3] = 0; }
QILIN_NATIVE_OPTIONAL(WBCGetCalibrationStatus) { c.r[3] = 0; }
QILIN_NATIVE_OPTIONAL(WBCGetBatteryLevel) { c.r[3] = 0; }
QILIN_NATIVE_OPTIONAL(WBCRead) { c.r[3] = static_cast<uint32_t>(-1); }
QILIN_NATIVE_OPTIONAL(WBCSetZEROPoint) { c.r[3] = static_cast<uint32_t>(-1); }
QILIN_NATIVE_OPTIONAL(WBCGetTGCWeight) { c.r[3] = static_cast<uint32_t>(-1); }
// WPADControlBLC and WPADiControlMpls(chan, command, callback): the remote has no such extension
// (not ready), or there is no remote. The callback is called at once with the error, then it is returned.
void control_no_extension(Context& c) {
    const uint32_t ch = channel(c), cb = c.r[5];
    const uint32_t result = static_cast<uint32_t>(wpad.connected[ch] ? kErrNotReady : kErrNoController);
    if (cb) call_back(c, cb, ch, result);
    c.r[3] = result;
}
QILIN_NATIVE_OPTIONAL(WPADControlBLC) { control_no_extension(c); }
QILIN_NATIVE_OPTIONAL(WPADiControlMpls) { control_no_extension(c); }
// WPADiGetMplsCalibration(chan, gyro, accelerometer): two records of 28 bytes, zero on a channel never
// calibrated; written only where both are asked for.
QILIN_NATIVE_OPTIONAL(WPADiGetMplsCalibration) {
    channel(c);
    const uint32_t gyro = c.r[4], accelerometer = c.r[5];
    if (!gyro || !accelerometer) return;
    constexpr uint32_t kBytes = 28;
    require_guest_range(gyro, kBytes, c.lr - 4, "WPADiGetMplsCalibration's gyro record");
    require_guest_range(accelerometer, kBytes, c.lr - 4, "WPADiGetMplsCalibration's accelerometer record");
    for (uint32_t at = 0; at < kBytes; at += 4) poke32(gyro + at, 0), poke32(accelerometer + at, 0);
}
// WPADProbe(chan, u32* type): whether a remote is there and what kind (a
// core remote, no extension); WPAD_ERR_NO_CONTROLLER if none is. The type is
// written either way, as WPAD's own code does (WPAD_DEV_NOT_FOUND with no
// remote): the game's controller keeps it (CController's probe at +0x0C) and
// the HOME Menu's reads it, where a stale value was left before.
QILIN_NATIVE(WPADProbe) {
    const uint32_t ch = channel(c);
    if (c.r[4]) require_guest_range(c.r[4], 4, c.lr - 4, "WPADProbe's type");
    if (c.r[4]) poke32(c.r[4], wpad.connected[ch] ? kDevCore : kDevNotFound);
    c.r[3] = wpad.connected[ch] ? 0 : static_cast<uint32_t>(kErrNoController);
}

// WPADRead(chan, status): the latest report. Buttons from the input source;
// no motion and no IR objects (see the top of this file).
QILIN_NATIVE(WPADRead) {
    const uint32_t ch = channel(c), st = c.r[4];
    // (The game's buffers are checked before they are written: a bad one wrote host memory.)
    require_guest_range(st, kStatusBytes, c.lr - 4, "WPADRead's status");
    for (uint32_t i = 0; i < kStatusBytes; ++i) poke8(st + i, 0);
    if (!wpad.connected[ch]) {
        poke8(st + kStatusErr, static_cast<uint8_t>(kErrNoController));
        return;
    }
    poke16(st, wpad.shown[ch]);
    poke8(st + kStatusDev, kDevCore);
}

QILIN_NATIVE(WPADGetDataFormat) { c.r[3] = wpad.format[channel(c)]; }
// WPADSetDataFormat(chan, format): which report the remote sends. The
// virtual remote's report is the same for every format.
QILIN_NATIVE(WPADSetDataFormat) {
    const uint32_t ch = channel(c);
    if (!wpad.connected[ch]) {
        c.r[3] = static_cast<uint32_t>(kErrNoController);
        return;
    }
    wpad.format[ch] = c.r[4];
    c.r[3] = 0;
}
// WPADGetAccGravityUnit(chan, type, s16 acc[3]): the accelerometer's 1 g per
// axis, from the remote's calibration. None here: zero, and KPAD uses its
// own default.
QILIN_NATIVE(WPADGetAccGravityUnit) {
    channel(c);
    require_guest_range(c.r[5], 6, c.lr - 4, "WPADGetAccGravityUnit's values");
    for (uint32_t i = 0; i < 3; ++i) poke16(c.r[5] + 2 * i, 0);
}
// ---- the remote's speaker ----
// The control protocol as the SDK's callers drive it (NW4R's RemoteSpeaker, the HOME Menu's): a
// command succeeds, its callback getting (chan, 0) when the remote has done it. On powers the
// speaker and writes its configuration, which starts the remote's decoder again; play starts a
// stream (the game's encoder starts from its first state with it); mute and unmute silence it and
// give it back; off powers it down. The stream data the game sends while it is on is played
// through the host's output (remote_speaker.hpp): it was accepted and dropped, so every sound the
// game gives the remote's speaker was missing.
constexpr uint32_t kSpeakerOff = 0, kSpeakerOn = 1, kSpeakerMute = 2, kSpeakerUnmute = 3, kSpeakerPlay = 4;
// The configuration written at "on": 4-bit Yamaha ADPCM, at the rate the stream comes in. The
// game's sound for the remote is AX's remote output, 18 samples every 3 ms frame (6 kHz), which
// WENC encodes 40 samples (20 bytes) to a packet: a divisor of 1000 (6 MHz / 1000).
constexpr speaker::Config kSpeakerConfig{speaker::Format::adpcm4, 1000};
// The speaker's volume, one for every remote as the console keeps it (SC's BT.SPKV, 0-127): from the
// settings, set by the HOME Menu and saved by WPADSaveConfig. It read 0 (the HOME Menu showed the
// speaker silenced) and its changes were lost at the next start.
// A change in the settings menu (its slider) is taken as soon as it is seen, as the
// HOME Menu's is; the HOME Menu's goes into the settings at WPADSaveConfig. Before, the
// value was taken once, the slider was ignored and the next save wrote the old value over it.
// It is the volume the remote's sound is played at (it changed nothing heard before).
int g_speaker_volume = -1, g_speaker_setting = -1;
uint8_t speaker_volume() {
    const int setting = std::min<int>(settings().speaker_volume, 127);
    if (g_speaker_volume < 0 || setting != g_speaker_setting) g_speaker_volume = g_speaker_setting = setting;
    speaker::speakers().set_volume(static_cast<uint8_t>(g_speaker_volume));
    return static_cast<uint8_t>(g_speaker_volume);
}

QILIN_NATIVE(WPADControlSpeaker) {
    const uint32_t ch = channel(c), cmd = c.r[4], cb = c.r[5];
    if (!wpad.connected[ch]) {
        // The request completes at once with the error, through its callback too (as
        // WPADGetInfoAsync's): KPAD's speaker steps wait for it.
        if (cb) post_interrupt([ch, cb](Context& ctx) { call_back(ctx, cb, ch, static_cast<uint32_t>(kErrNoController)); }, kIoLatency);
        c.r[3] = static_cast<uint32_t>(kErrNoController);
        return;
    }
    if (cmd == kSpeakerOn) wpad.speaker_on[ch] = true;
    if (cmd == kSpeakerOff) wpad.speaker_on[ch] = false;
    (void)speaker_volume();
    speaker::speakers().with(ch, [cmd](speaker::Speaker& s) {
        switch (cmd) {
        case kSpeakerOn: s.power(true, kSpeakerConfig); break;
        case kSpeakerOff: s.power(false); break;
        case kSpeakerMute: s.mute(true); break;
        case kSpeakerUnmute: s.mute(false); break;
        case kSpeakerPlay: s.restart(); break;
        default: break;  // (the SDK's other command changes nothing heard)
        }
    });
    if (cb) post_interrupt([ch, cb](Context& ctx) { call_back(ctx, cb, ch, 0); }, kIoLatency);
    c.r[3] = 0;
}
QILIN_NATIVE(WPADIsSpeakerEnabled) { c.r[3] = wpad.speaker_on[channel(c)] ? 1 : 0; }
QILIN_NATIVE(WPADCanSendStreamData) { c.r[3] = wpad.speaker_on[channel(c)] ? 1 : 0; }
// WPADSendStreamData(chan, data, length): a packet for the speaker, at most a data report's 20
// bytes (a longer one is cut there, as the report carries no more), played at the speaker's
// volume unless QILIN_REMOTE_SPEAKER turns it off.
QILIN_NATIVE(WPADSendStreamData) {
    const uint32_t ch = channel(c), data = c.r[4], length = std::min<uint32_t>(c.r[5] & 0xFFFF, speaker::kPacketBytes);
    if (!wpad.speaker_on[ch]) {
        c.r[3] = static_cast<uint32_t>(kErrNoController);
        return;
    }
    require_guest_range(data, length, c.lr - 4, "WPADSendStreamData's data");
    uint8_t packet[speaker::kPacketBytes];
    for (uint32_t i = 0; i < length; ++i) packet[i] = peek8(data + i);
    (void)speaker_volume();  // (a menu change taken)
    if (speaker::enabled()) speaker::speakers().with(ch, [&](speaker::Speaker& s) { s.feed(packet, length); });
    c.r[3] = 0;
}
QILIN_NATIVE(WPADGetSpeakerVolume) { c.r[3] = speaker_volume(); }
QILIN_NATIVE(WPADSetSpeakerVolume) {
    (void)speaker_volume();  // a menu change first, so it isn't taken over this one later
    g_speaker_volume = std::min<int>(c.r[3] & 0xFF, 127);
    speaker::speakers().set_volume(static_cast<uint8_t>(g_speaker_volume));
}

// WPADGetInfoAsync(chan, WPADInfo*, callback): the remote's state, as the
// Home Button menu reads it (24-byte records, the battery at +20): five
// 4-byte flags (pointer on, speaker on, attachment, low battery, nearly
// empty), then the battery level (0-4), LEDs, protocol and firmware bytes.
// The battery is the controller's playing the remote, as SDL reads it, while
// it runs on one (the HOME Menu's bars, the low-battery warning); else, and
// for the keyboard, full. Its player's LED. The callback gets (chan,
// result) when the remote has answered.
QILIN_NATIVE(WPADGetInfoAsync) {
    const uint32_t ch = channel(c), info = c.r[4], cb = c.r[5];
    if (!wpad.connected[ch]) {
        // The SDK completes a rejected request immediately. Extra Games and Dual Play's game
        // card query both channels and wait for both callbacks, even with only one remote
        // connected. Without this one the card opened on its title alone and never went on, not
        // even back with B, and player two joining then changed nothing (#4, up to v0.22.0).
        if (cb) call_back(c, cb, ch, static_cast<uint32_t>(kErrNoController));
        c.r[3] = static_cast<uint32_t>(kErrNoController);
        return;
    }
    require_guest_range(info, 24, c.lr - 4, "WPADGetInfoAsync's info");
    poke32(info + 0, wpad.dpd[ch] ? 1 : 0);
    poke32(info + 4, wpad.speaker_on[ch] ? 1 : 0);
    // (It was always full, so a wireless controller's batteries ran out unwarned.)
    const int percent = host::windowed() ? host::controller_battery(ch) : -1;
    const uint8_t level = percent < 0 || percent >= 75 ? 4 : percent >= 50 ? 3 : percent >= 25 ? 2 : percent >= 10 ? 1 : 0;
    poke32(info + 8, 0);
    poke32(info + 12, level <= 1 ? 1 : 0);  // low
    poke32(info + 16, level == 0 ? 1 : 0);  // nearly empty
    poke8(info + 20, level);
    poke8(info + 21, wpad.led[ch]);
    poke8(info + 22, 0), poke8(info + 23, 0);
    if (cb) post_interrupt([ch, cb](Context& ctx) { call_back(ctx, cb, ch, 0); }, kIoLatency);
    c.r[3] = 0;
}

// WPADControlLed(chan, pattern, callback): which of the remote's player LEDs are lit, as
// WPADGetInfoAsync then reports them; the callback gets (chan, result) when the remote has done
// it, the error with none there (the request is turned down at once, as the others').
QILIN_NATIVE(WPADControlLed) {
    const uint32_t ch = channel(c), cb = c.r[5];
    const uint32_t result = wpad.connected[ch] ? 0 : static_cast<uint32_t>(kErrNoController);
    if (wpad.connected[ch]) wpad.led[ch] = static_cast<uint8_t>(c.r[4]);
    if (cb) post_interrupt([ch, cb, result](Context& ctx) { call_back(ctx, cb, ch, result); }, kIoLatency);
    c.r[3] = result;
}

QILIN_NATIVE(WPADIsDpdEnabled) { c.r[3] = wpad.dpd[channel(c)] ? 1 : 0; }
// WPADControlDpd(chan, command, callback): the pointer camera on (non-zero)
// or off; the callback gets (chan, result) when the remote has done it.
QILIN_NATIVE(WPADControlDpd) {
    const uint32_t ch = channel(c), cb = c.r[5];
    if (!wpad.connected[ch]) {
        if (cb) post_interrupt([ch, cb](Context& ctx) { call_back(ctx, cb, ch, static_cast<uint32_t>(kErrNoController)); }, kIoLatency);
        c.r[3] = static_cast<uint32_t>(kErrNoController);
        return;
    }
    wpad.dpd[ch] = c.r[4] != 0;
    if (cb)
        post_interrupt([ch, cb](Context& ctx) { call_back(ctx, cb, ch, 0); }, kIoLatency);
    c.r[3] = 0;
}

// WPADDisconnect(chan): the remote drops its connection; the connect
// callback gets (chan, WPAD_ERR_NO_CONTROLLER) once it has, and reports
// stop. A button press connects it again (report()).
QILIN_NATIVE(WPADDisconnect) {
    const uint32_t ch = channel(c);
    if (!wpad.connected[ch]) return;
    drop_connection(ch);
    wpad.wait_for_release[ch] = input_buttons(ch) != 0;
    wpad.disconnecting[ch] = true;
    // (The callback set when it has gone, as WPAD calls the one it has then.)
    post_interrupt([ch](Context& ctx) {
        wpad.disconnecting[ch] = false;
        if (const uint32_t cb = wpad.connect_cb[ch]) call_back(ctx, cb, ch, static_cast<uint32_t>(kErrNoController));
    }, kIoLatency);
}
// WPADControlMotor(chan, command): rumble on (1) or off (0), on the
// controller playing the remote (host.cpp), while rumble is enabled and the
// remote connected (WPAD ignores a channel with none). Disabling rumble stops
// a running motor, as WPADEnableMotor(FALSE) does.
// The rumble switch: the settings menu's change is taken when it is seen (it did nothing
// until the next start once the HOME Menu had turned rumble off); the HOME Menu's goes
// into the settings at WPADSaveConfig.
bool motor_on() {
    if (settings().rumble != wpad.rumble_setting) wpad.motor_enabled = wpad.rumble_setting = settings().rumble;
    return wpad.motor_enabled;
}
QILIN_NATIVE(WPADControlMotor) {
    const uint32_t ch = channel(c);
    wpad.motor[ch] = c.r[4] == 1 && motor_on() && wpad.connected[ch];
    host::rumble(ch, wpad.motor[ch]);
}
QILIN_NATIVE(WPADEnableMotor) {
    (void)motor_on();
    wpad.motor_enabled = c.r[3] & 0xFF;
    if (!wpad.motor_enabled)
        for (unsigned ch = 0; ch < kChannels; ++ch) wpad.motor[ch] = false, host::rumble(ch, false);
}
QILIN_NATIVE(WPADIsMotorEnabled) { c.r[3] = motor_on() ? 1 : 0; }

// ---- pairing ("simple sync": the console's SYNC button, the game's screen
// for adding a remote, the HOME menu) ----
// WPAD's four calls are tail calls into WUD, the Bluetooth device manager
// (WUDStartSyncSimple, WUDStartFastSyncSimple, WUDStopSyncSimple,
// WUDSetSyncSimpleCallback), and these follow WUD's own code for a manager
// that is ready with no new remote in range: a start succeeds unless a
// search is already running (__wudStartSyncDevice: 1, or 0 when busy), the
// search finds nothing and so reports nothing to the callback, and a stop
// returns 1 if it ended a search, else 0. The host's controllers are
// connected by the runtime (host.cpp), not by pairing.
bool g_syncing = false;
uint32_t g_sync_callback = 0;

void start_sync(Context& c) {
    c.r[3] = g_syncing ? 0 : 1;
    g_syncing = true;
}
QILIN_NATIVE(WPADStartSimpleSync) { start_sync(c); }
QILIN_NATIVE(WPADStartFastSimpleSync) { start_sync(c); }
QILIN_NATIVE(WPADStopSimpleSync) {
    c.r[3] = g_syncing ? 1 : 0;
    g_syncing = false;
}
QILIN_NATIVE(WPADSetSimpleSyncCallback) {
    const uint32_t old = g_sync_callback;
    g_sync_callback = c.r[3];
    c.r[3] = old;
}

// WPADSaveConfig(callback): as WPAD's code does it, the remote's speaker
// volume and rumble setting go into the console's settings (SC), which are
// written out asynchronously; the callback gets SC's result (0: done) when
// they are. Here the settings live in the runtime (the HOME menu's rumble
// switch is WPADEnableMotor's), written to the settings file (they weren't kept: the HOME Menu's
// rumble switch and speaker volume were back as they were at the next start); it returns 1,
// as WPAD does when both settings were taken. SC busy (SCCheckStatus not 0)
// can't happen: the runtime's SC is always ready.
QILIN_NATIVE(WPADSaveConfig) {
    Settings& s = settings();
    const bool rumble = motor_on();
    const uint8_t volume = speaker_volume();
    if (s.rumble != rumble || s.speaker_volume != volume) {
        s.rumble = rumble, s.speaker_volume = volume;
        wpad.rumble_setting = rumble, g_speaker_setting = volume;
        save_settings_later();
    }
    if (const uint32_t cb = c.r[3]) post_interrupt([cb](Context& ctx) { call_back(ctx, cb, 0, 0); }, kIoLatency);
    c.r[3] = 1;
}

// ---- revolution/pad: GameCube controllers. None are plugged in. ----
QILIN_NATIVE(PADInit) { c.r[3] = 1; }
// PADRead(PADStatus status[4]): 12 bytes each, the error byte at +10. Every
// port reports PAD_ERR_NO_CONTROLLER (-1), with no buttons or sticks; the
// game then calls PADReset for those ports, as games probe empty ports.
QILIN_NATIVE(PADRead) {
    // Four 12-byte statuses: a pointer outside guest memory stops, naming it, as WPADRead's does
    // (they were written through it into the host's memory).
    require_guest_range(c.r[3], 48, c.lr - 4, "PADRead's statuses");
    for (uint32_t p = 0; p < 4; ++p) {
        const uint32_t st = c.r[3] + 12 * p;
        for (uint32_t i = 0; i < 12; ++i) poke8(st + i, 0);
        poke8(st + 10, 0xFF);  // -1
    }
    c.r[3] = 0;
}
QILIN_NATIVE(PADReset) { c.r[3] = 1; }  // nothing plugged in: nothing to reset

}  // namespace
