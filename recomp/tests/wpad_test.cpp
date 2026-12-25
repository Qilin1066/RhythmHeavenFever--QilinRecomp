// Exercise WPAD's guest API and input routing with two simulated host pads.
#include "../runtime/wpad.cpp"

#include <array>
#include <utility>
#include <vector>

namespace {
using namespace qilin::rt;

struct Event {
    uint32_t callback, channel, result;
    bool operator==(const Event&) const = default;
};

std::array<bool, kChannels> plugged{}, motor{};
std::array<uint16_t, kChannels> held{};
std::function<void(Context&)> pending, periodic;
std::vector<Event> events;
int failures = 0;

void check(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

void deliver(Context& c) {
    auto handler = std::exchange(pending, {});
    check(bool(handler), "an interrupt was scheduled");
    if (handler) handler(c);
}
}  // namespace

namespace qilin::rt {
NativeRegistration::NativeRegistration(const char*, Fn, std::initializer_list<uint32_t>) {}
NativeRegistration::NativeRegistration(Optional, const char*, Fn) {}
const Symbol* symbol_at(uint32_t) { return nullptr; }
void call_guest(Context& c, uint32_t fn) { events.push_back({fn, c.r[3], c.r[4]}); }
Stats& stats() {
    static Stats counters;
    return counters;
}
Controls default_controls() { return {}; }
Settings& settings() {
    static Settings defaults{};
    return defaults;
}
unsigned settings_saves = 0;
bool save_settings_later() {
    ++settings_saves;
    return true;
}
uint64_t g_now = 0;  // the time base, for QILIN_INPUT's schedule
uint64_t time_base() { return g_now; }

void post_interrupt(std::function<void(Context&)> handler, uint64_t) { pending = std::move(handler); }
size_t add_periodic(uint64_t, std::function<void(Context&)> handler) {
    periodic = std::move(handler);
    return 0;
}

namespace bot {
bool active() { return false; }
uint16_t buttons(unsigned) { return 0; }
std::array<uint16_t, kChannels> bot_taps{};
std::array<bool, kChannels> bot_joined{};
uint16_t take_taps(unsigned ch) { return std::exchange(bot_taps[ch], uint16_t{0}); }
bool joined(unsigned ch) { return bot_joined[ch]; }
}  // namespace bot
namespace host {
bool windowed() { return true; }
uint16_t keyboard_buttons() { return kButtonPlus; }
uint16_t key_taps = 0;
uint16_t take_key_taps() { return std::exchange(key_taps, uint16_t{0}); }
std::array<uint16_t, kChannels> pad_taps{};
uint16_t take_pad_taps(unsigned ch) { return std::exchange(pad_taps[ch], uint16_t{0}); }
std::array<int, kChannels> battery{-1, -1, -1, -1};
int controller_battery(unsigned ch) { return battery[ch]; }
bool controller_connected(unsigned ch) { return plugged[ch]; }
uint16_t controller_buttons(unsigned ch) { return plugged[ch] ? held[ch] : 0; }
void rumble(unsigned ch, bool on) { motor[ch] = on; }
}  // namespace host
}  // namespace qilin::rt

int main() {
    // A scripted Dual Play late join on Wii Remote 4 (played at the end): the first press wakes the
    // remote, the second is the player's A.
#ifdef _WIN32
    _putenv_s("QILIN_INPUT", "4:A@100,4:A@101");
#else
    setenv("QILIN_INPUT", "4:A@100,4:A@101", 1);
#endif
    // The game's buffers in MEM1 (WPAD checks that they lie in guest memory).
    constexpr uint32_t status = 0x80000100u, connect_cb = 1, sample_cb = 2;
    constexpr uint32_t absent = static_cast<uint32_t>(kErrNoController);
    std::vector<uint8_t> memory(0x01800000u, 0);
    g_mem = memory.data() - 0x80000000u;
    Context c{};
    for (unsigned ch = 0; ch < 2; ++ch) {
        c.r[3] = ch, c.r[4] = connect_cb;
        qilin_native_WPADSetConnectCallback(c);
        c.r[3] = ch, c.r[4] = sample_cb;
        qilin_native_WPADSetSamplingCallback(c);
    }

    // Both pads are connected before the game starts.
    plugged[0] = plugged[1] = true;
    held[0] = kButtonA;
    held[1] = kButtonB;
    qilin_native_WPADInit(c);
    deliver(c);
    check(events == std::vector<Event>{{connect_cb, 0, 0}, {connect_cb, 1, 0}}, "both Wii Remotes connect");
    if (!periodic) return 1;
    events.clear();
    periodic(c);
    check(events == std::vector<Event>{{sample_cb, 0, 0}, {sample_cb, 1, 0}}, "both remotes deliver samples");

    const auto read = [&](unsigned ch) {
        c.r[3] = ch, c.r[4] = status;
        qilin_native_WPADRead(c);
        return peek16(status);
    };
    check(read(0) == (kButtonA | kButtonPlus), "player one's pad and keyboard are combined");
    check(read(1) == kButtonB, "player two reads only their pad");
    c.r[3] = 1, c.r[4] = 1;
    qilin_native_WPADControlMotor(c);
    check(!motor[0] && motor[1], "rumble is sent only to player two");

    events.clear();
    plugged[1] = false;
    periodic(c);
    check(events == std::vector<Event>{{sample_cb, 0, 0}, {connect_cb, 1, absent}}, "unplugging reports player two's disconnect");
    check(read(1) == 0 && peek8(status + kStatusErr) == 0xff && !motor[1], "an unplugged remote has no buttons or rumble");
    plugged[1] = true;
    events.clear();
    periodic(c);
    check(events == std::vector<Event>{{sample_cb, 0, 0}, {connect_cb, 1, 0}}, "hotplug reconnects player two");

    c.r[3] = 1;
    qilin_native_WPADDisconnect(c);
    deliver(c);
    periodic(c);
    check(read(1) == 0 && peek8(status + kStatusErr) == 0xff, "a held button does not undo a guest disconnect");
    held[1] = 0;
    periodic(c);
    held[1] = kButtonB;
    periodic(c);
    check(read(1) == 0 && peek8(status + kStatusErr) == 0, "a fresh press reconnects a guest-disconnected remote, as no input");
    periodic(c);
    check(read(1) == 0, "the waking press stays out while it is held");
    held[1] = 0;
    periodic(c);
    held[1] = kButtonB;
    periodic(c);
    check(read(1) == kButtonB, "once let go of, the button is input again");

    // [controls] keyboard_remote = 2: the keyboard plays Wii Remote 2 (Dual Play with one
    // controller), which stays connected with no pad there.
    settings().keyboard_remote = 2;
    plugged[1] = false;
    held[1] = 0;
    events.clear();
    periodic(c);
    check(events == std::vector<Event>{{sample_cb, 0, 0}, {sample_cb, 1, 0}}, "the keyboard keeps Wii Remote 2 connected");
    check(read(0) == kButtonA && read(1) == kButtonPlus, "the keyboard plays Wii Remote 2 alone, the pad Wii Remote 1");
    settings().keyboard_remote = 1;
    periodic(c);
    check(read(0) == (kButtonA | kButtonPlus) && read(1) == 0, "back on Wii Remote 1");

    // A key pressed and let go between two reports: every read of the next report has it, and
    // the report after doesn't.
    host::key_taps = kButtonB;
    periodic(c);
    check(read(0) == (kButtonA | kButtonPlus | kButtonB) && read(0) == (kButtonA | kButtonPlus | kButtonB),
          "a tap between reports is pressed for the next report");
    check(read(1) == 0, "a tap is the keyboard's player's only");
    periodic(c);
    check(read(0) == (kButtonA | kButtonPlus), "and only for that report");

    // A controller's press and release SDL delivered together (or both between two reports):
    // the next report has it, on that controller's remote only, and the one after doesn't.
    plugged[1] = true;
    periodic(c);
    host::pad_taps[1] = kButtonA;
    periodic(c);
    check(read(1) == kButtonA && read(1) == kButtonA, "a controller's tap between reports is pressed for the next report");
    check(read(0) == (kButtonA | kButtonPlus), "on its own remote only");
    periodic(c);
    check(read(1) == 0, "and only for that report (controller)");

    plugged[1] = false;
    periodic(c);
    events.clear();
    plugged[1] = true;
    host::pad_taps[1] = kButtonA;
    periodic(c);
    check(events == std::vector<Event>{{sample_cb, 0, 0}, {connect_cb, 1, 0}} && read(1) == 0,
          "a tap that joins player two connects the remote, with no sample in that report");
    events.clear();
    periodic(c);
    check(events == std::vector<Event>{{sample_cb, 0, 0}, {sample_cb, 1, 0}} && read(1) == 0,
          "the joining tap is never given to the game (a console's waking press isn't input)");
    host::pad_taps[1] = kButtonA;
    periodic(c);
    check(read(1) == kButtonA, "the next tap is player two's A");

    c.r[3] = 1;
    qilin_native_WPADDisconnect(c);
    deliver(c);
    periodic(c);
    events.clear();
    host::pad_taps[1] = kButtonB;
    periodic(c);
    check(events == std::vector<Event>{{sample_cb, 0, 0}, {connect_cb, 1, 0}} && read(1) == 0,
          "a fresh tap also reconnects a guest-disconnected remote, as no input");
    periodic(c);
    check(read(1) == 0, "nor in the report after");

    // A remote joining on a press still held: masked until let go of, its late tap the same press,
    // while another button pressed meanwhile is input.
    plugged[1] = false;
    periodic(c);
    plugged[1] = true;
    held[1] = kButtonA;
    periodic(c);
    check(read(1) == 0, "a held joining press isn't input");
    host::pad_taps[1] = kButtonA;
    periodic(c);
    check(read(1) == 0, "nor is its late tap");
    held[1] = kButtonA | kButtonB;
    periodic(c);
    check(read(1) == kButtonB, "another button pressed while it is held is");
    held[1] = 0;
    periodic(c);
    held[1] = kButtonA;
    periodic(c);
    check(read(1) == kButtonA, "and a new press of the waking button is");
    held[1] = 0;
    periodic(c);

    // A bot's press shorter than a report (from and to between two of them): the next report
    // has it on Wii Remote 1, and the one after doesn't.
    bot::bot_taps[0] = kButton2;
    periodic(c);
    check((read(0) & kButton2) && !(read(1) & kButton2), "a bot's press between reports is pressed for the next, on remote 1");
    periodic(c);
    check(!(read(0) & kButton2), "and only for that report (bot)");

    // WPADProbe writes the device type whether or not a remote is there (none: 253), as WPAD does.
    const auto probe = [&](unsigned ch) {
        poke32(status, 0x12345678u);
        c.r[3] = ch, c.r[4] = status;
        qilin_native_WPADProbe(c);
        return std::pair<uint32_t, uint32_t>{c.r[3], peek32(status)};
    };
    check(probe(0) == std::pair<uint32_t, uint32_t>{0, kDevCore}, "a connected remote probes as a core remote");
    check(probe(2) == std::pair<uint32_t, uint32_t>{absent, kDevNotFound}, "an empty channel probes as no device, its type written");

    // A data format the game set goes with the connection: the remote comes back on the core report.
    c.r[3] = 1, c.r[4] = 0x31;
    qilin_native_WPADSetDataFormat(c);
    c.r[3] = 1;
    qilin_native_WPADGetDataFormat(c);
    check(c.r[3] == 0x31, "the data format is the one set");
    plugged[1] = false;
    periodic(c);
    plugged[1] = true;
    host::pad_taps[1] = kButtonA;
    periodic(c);
    c.r[3] = 1;
    qilin_native_WPADGetDataFormat(c);
    check(c.r[3] == kFormatCore, "a remote that connects again reports the core format");

    // The battery as the HOME Menu reads it (WPADGetInfoAsync: low +12, nearly empty +16, level +20).
    const auto info = [&](unsigned ch) {
        c.r[3] = ch, c.r[4] = status, c.r[5] = 0;
        qilin_native_WPADGetInfoAsync(c);
        return std::array<uint32_t, 3>{peek32(status + 12), peek32(status + 16), peek8(status + 20)};
    };
    check(info(1) == std::array<uint32_t, 3>{0, 0, 4}, "a controller that tells no battery reads full");
    host::battery[1] = 20;
    check(info(1) == std::array<uint32_t, 3>{1, 0, 1}, "20% is one bar, low");
    host::battery[1] = 5;
    check(info(1) == std::array<uint32_t, 3>{1, 1, 0}, "5% is nearly empty");
    host::battery[1] = 60;
    check(info(1) == std::array<uint32_t, 3>{0, 0, 3}, "60% is three bars");

    // Extra Games asks both channels for remote info and waits for both completions.
    constexpr uint32_t info_cb = 3;
    events.clear();
    poke32(status, 0x12345678u);
    plugged[1] = false;
    periodic(c);
    events.clear();
    c.r[3] = 1, c.r[4] = status, c.r[5] = info_cb;
    qilin_native_WPADGetInfoAsync(c);
    check(c.r[3] == absent && events == std::vector<Event>{{info_cb, 1, absent}},
          "a missing remote reports failure in the callback before returning");
    check(peek32(status) == 0x12345678u && !pending, "a failed request leaves the info buffer and interrupt queue alone");

    // Dual Play's game card (#4), as the game's code goes: it asks both remotes for their info and
    // shows its pictures, and takes any button, only once both have answered. With player two
    // missing it must open; A then waits for player two, B goes back; both waits ask again.
    {
        std::array<bool, 2> asked{};
        const auto ask_both = [&] {
            for (unsigned ch = 0; ch < 2; ++ch) {
                asked[ch] = true;
                events.clear();
                c.r[3] = ch, c.r[4] = status, c.r[5] = info_cb;
                qilin_native_WPADGetInfoAsync(c);
                if (pending) deliver(c);
                if (events.size() == 1 && events[0].callback == info_cb && events[0].channel == ch) asked[ch] = false;
            }
            return !asked[0] && !asked[1];
        };
        check(ask_both(), "Dual Play's card opens with player two missing: both requests are answered");
        // Player two joins while the card waits for them.
        plugged[1] = true;
        host::pad_taps[1] = kButtonA;
        periodic(c);
        if (pending) deliver(c);
        check(wpad.connected[1] && probe(1) == std::pair<uint32_t, uint32_t>{0, kDevCore} && read(1) == 0 && peek8(status + kStatusErr) == 0 &&
                  peek8(status + kStatusDev) == kDevCore,
              "player two joining late is there for the card, their joining press no choice");
        check(ask_both() && events.back().result == 0, "and the card goes on: both requests are answered again");
        // Player two leaves again before the card asks: B's way back asks too.
        plugged[1] = false;
        periodic(c);
        check(ask_both() && events.back().result == absent, "going back without player two is answered as well");
    }

    // A remote joining tells the extension callback it is a core remote, after the connect callback.
    constexpr uint32_t extension_cb = 5;
    c.r[3] = 1, c.r[4] = extension_cb;
    qilin_native_WPADSetExtensionCallback(c);
    events.clear();
    plugged[1] = true;
    host::pad_taps[1] = kButtonA;
    periodic(c);
    deliver(c);
    check(!events.empty() && events.back() == Event{extension_cb, 1, kDevCore}, "a joining remote reports a core remote to the extension callback");

    // The speaker volume and the rumble switch: the console's settings, kept by WPADSaveConfig.
    qilin_native_WPADGetSpeakerVolume(c);
    check(c.r[3] == settings().speaker_volume, "the speaker volume starts at the settings'");
    c.r[3] = 40;
    qilin_native_WPADSetSpeakerVolume(c);
    c.r[3] = 0;
    qilin_native_WPADEnableMotor(c);
    c.r[3] = 0;
    qilin_native_WPADSaveConfig(c);
    check(settings().speaker_volume == 40 && !settings().rumble && settings_saves == 1, "WPADSaveConfig keeps the volume and rumble switch");
    c.r[3] = 0;
    qilin_native_WPADSaveConfig(c);
    check(settings_saves == 1, "an unchanged config isn't written again");

    // Each report is one sample: reads until the next report give the same, whatever the host
    // does in between.
    periodic(c);
    held[1] = kButtonA;
    periodic(c);
    held[1] = 0;
    check(read(1) == kButtonA && read(1) == kButtonA, "a report's reads all give what it sampled");
    periodic(c);
    check(read(1) == 0, "the next report samples the host again");

    // The host makes a press held a moment before it adds its tap: a report in between shows the
    // press from held, and the tap the next report takes is that same press, not a second one.
    held[1] = kButtonA;
    periodic(c);
    check(read(1) == kButtonA, "a press seen held before its tap is pressed");
    host::pad_taps[1] = kButtonA;
    periodic(c);
    check(read(1) == kButtonA, "its late tap doesn't let go of it and press it again");
    // A real second press of a button another input holds still lets go for a report.
    host::pad_taps[1] = kButtonA;
    periodic(c);
    const uint16_t released = read(1);
    periodic(c);
    check(released == 0 && read(1) == kButtonA, "a tap of a held button is still a second press");
    host::pad_taps[1] = kButtonA;
    periodic(c);
    check(read(1) == 0, "and the next tap of it a third");
    periodic(c);

    // A re-press under way when the game disconnects the remote isn't a press after it.
    host::pad_taps[1] = kButtonA;
    periodic(c);
    held[1] = 0;
    c.r[3] = 1;
    qilin_native_WPADDisconnect(c);
    deliver(c);
    events.clear();
    periodic(c);
    periodic(c);
    check(read(1) == 0 && peek8(status + kStatusErr) == 0xff && events == std::vector<Event>{{sample_cb, 0, 0}, {sample_cb, 0, 0}},
          "a pending re-press doesn't reconnect a disconnected remote");

    // WPADDisconnect's callback comes a moment later: a press in between doesn't connect the remote
    // again before it (KPAD was told the remote was gone after it had come back).
    host::pad_taps[1] = kButtonA;
    periodic(c);
    deliver(c);  // (its extension callback)
    events.clear();
    c.r[3] = 1;
    qilin_native_WPADDisconnect(c);
    host::pad_taps[1] = kButtonB;
    periodic(c);
    deliver(c);
    host::pad_taps[1] = kButtonB;
    periodic(c);
    check(events == std::vector<Event>{{sample_cb, 0, 0}, {connect_cb, 1, absent}, {sample_cb, 0, 0}, {connect_cb, 1, 0}},
          "a remote connects again only after its disconnect callback");
    deliver(c);

    // The rumble switch turned off in the settings menu stops a motor that is running.
    settings().rumble = true;
    c.r[3] = 1, c.r[4] = 1;
    qilin_native_WPADControlMotor(c);
    check(motor[1], "the motor runs");
    settings().rumble = false;
    periodic(c);
    check(!motor[1], "switching rumble off in the menu stops it at the next report");
    settings().rumble = true;

    // The player LEDs: Wii Remote 2's once it connects, then what WPADControlLed sets.
    const auto leds = [&](unsigned ch) {
        c.r[3] = ch, c.r[4] = status, c.r[5] = 0;
        qilin_native_WPADGetInfoAsync(c);
        return peek8(status + 21);
    };
    check(leds(1) == 0x2, "a connected remote lights its player's LED");
    c.r[3] = 1, c.r[4] = 0x9, c.r[5] = info_cb;
    qilin_native_WPADControlLed(c);
    check(c.r[3] == 0 && leds(1) == 0x9, "WPADControlLed sets the LEDs");
    events.clear();
    deliver(c);
    check(events == std::vector<Event>{{info_cb, 1, 0}}, "and completes through its callback");
    c.r[3] = 3, c.r[4] = 0x1, c.r[5] = 0;
    qilin_native_WPADControlLed(c);
    check(c.r[3] == absent, "no LEDs to set with no remote");

    // The bot plays another remote: it joins at the bot's first press there.
    c.r[3] = 2, c.r[4] = connect_cb;
    qilin_native_WPADSetConnectCallback(c);
    c.r[3] = 2, c.r[4] = sample_cb;
    qilin_native_WPADSetSamplingCallback(c);
    events.clear();
    periodic(c);
    check(events.size() == 2, "nothing plays Wii Remote 3 yet");
    bot::bot_joined[2] = true;
    bot::bot_taps[2] = kButtonA;
    events.clear();
    periodic(c);
    check(events == std::vector<Event>{{sample_cb, 0, 0}, {sample_cb, 1, 0}, {connect_cb, 2, 0}} && read(2) == 0,
          "the bot's first press on Wii Remote 3 wakes it, as no input");
    periodic(c);
    check(read(2) == 0, "the bot's waking press isn't replayed");
    bot::bot_taps[2] = kButtonA;
    periodic(c);
    check(read(2) == kButtonA, "the bot's next press on Wii Remote 3 is its A");

    // Only a core remote's bits: none a remote with nothing attached can't send.
    bot::bot_taps[0] = uint16_t(0x2000 | 0x0040 | kButton1);
    periodic(c);
    const uint16_t core = read(0);
    check((core & kButton1) && !(core & 0x2040), "bits a core remote doesn't have are dropped");

    // QILIN_INPUT's remote number.
    std::vector<ScriptedPress> script;
    std::string bad;
    check(parse_input_script("2:A+B@20,A@1:0.5,4:HOME@3", script, bad) && script.size() == 3 && script[0].channel == 1 &&
              script[0].buttons == (kButtonA | kButtonB) && script[0].from == 20.0 && script[1].channel == 0 &&
              script[2].channel == 3 && script[2].buttons == kButtonHome,
          "a press can name its remote");
    for (const char* wrong : {"5:A@1", "0:A@1", ":A@1", "12:A@1", "A:1@1", "2:@1", "2:A"})
        check(!parse_input_script(wrong, script, bad) && bad == wrong, "a remote that isn't 1-4 is refused");
    // Spaces around the parts and names, and lower case.
    check(parse_input_script("a@5, b+A@8 , 2: home@9:0.5 ", script, bad) && script.size() == 3 && script[0].buttons == kButtonA &&
              script[1].buttons == (kButtonA | kButtonB) && script[1].from == 8.0 && script[2].channel == 1 &&
              script[2].buttons == kButtonHome && script[2].to == 9.5,
          "a script written with spaces or in lower case is read");
    check(!parse_input_script("A@5 x", script, bad) && bad == "A@5 x", "but not a space inside a time");

    // QILIN_INPUT=4:A@100,4:A@101: Wii Remote 4 joins late at its first press, which only wakes it;
    // the second press is the game's.
    c.r[3] = 3, c.r[4] = connect_cb;
    qilin_native_WPADSetConnectCallback(c);
    c.r[3] = 3, c.r[4] = sample_cb;
    qilin_native_WPADSetSamplingCallback(c);
    const auto at = [&](double seconds) {
        g_now = uint64_t(seconds * double(kTimeBaseHz));
        events.clear();
        periodic(c);
    };
    at(99.0);
    check(!wpad.connected[3], "script: Wii Remote 4 waits for its first press");
    at(100.0);
    check(std::find(events.begin(), events.end(), Event{connect_cb, 3, 0}) != events.end() && read(3) == 0,
          "script: the first press connects Wii Remote 4 and isn't input");
    at(100.05);
    check(std::find(events.begin(), events.end(), Event{sample_cb, 3, 0}) != events.end() && read(3) == 0,
          "script: Wii Remote 4 reports from the next report, its waking press still held out");
    at(100.5);
    check(read(3) == 0, "script: nothing after the press ends");
    at(101.0);
    check(read(3) == kButtonA, "script: the second press is player four's A");
    at(101.5);
    check(read(3) == 0, "script: and it ends");
    if (pending) deliver(c);  // (Wii Remote 4's extension callback)

    // ---- the remote's speaker ----
    {
        // Yamaha ADPCM: the predictor moves by (2m + 1) / 8 of the step, the step scales and is
        // kept in 127-24576.
        speaker::YamahaAdpcm d;
        const int16_t a = d.decode(0x0);  // +1/8 of 127; the step stays at its least
        const int32_t step_a = d.step();
        const int16_t b = d.decode(0x7);  // +15/8 of 127 = 238; step 127 * 614 / 256 = 304
        const int32_t step_b = d.step();
        const int16_t e = d.decode(0xF);  // -15/8 of 304 = -570; step 729
        check(a == 15 && step_a == 127 && b == 253 && step_b == 304 && e == -317 && d.step() == 729,
              "speaker: Yamaha ADPCM nibbles move the predictor and scale the step");
        for (int i = 0; i < 40; ++i) d.decode(0x7);
        check(d.predictor() == 32767 && d.step() == 24576, "speaker: the predictor saturates and the step stops at 24576");
        for (int i = 0; i < 80; ++i) d.decode(0xF);
        check(d.predictor() == -32768, "speaker: and saturates at the bottom too");
        d.reset();
        check(d.predictor() == 0 && d.step() == 127, "speaker: a reset starts the decoder again");
        check(speaker::sample_rate({speaker::Format::adpcm4, 1000}) == 6000 && speaker::sample_rate({speaker::Format::pcm8, 1000}) == 12000 &&
                  speaker::sample_rate({speaker::Format::adpcm4, 0}) == 0,
              "speaker: the rate is 6 MHz (ADPCM) or 12 MHz (PCM) over the divisor");
    }
    {
        // The packet path: a remote that is connected (Wii Remote 1, the keyboard's).
        constexpr uint32_t data = 0x80000200u, spk_cb = 7;
        const auto queued = [] { return speaker::speakers().with(0, [](speaker::Speaker& s) { return s.queued(); }); };
        const auto send = [&](uint32_t bytes) {
            c.r[3] = 0, c.r[4] = data, c.r[5] = bytes;
            qilin_native_WPADSendStreamData(c);
            return c.r[3];
        };
        for (uint32_t i = 0; i < 20; ++i) poke8(data + i, 0x00);  // each nibble +1/8 of the least step: +15
        check(send(20) == absent && queued() == 0, "speaker: stream data before the speaker is on is refused and not played");
        const auto control = [&](uint32_t cmd) {
            c.r[3] = 0, c.r[4] = cmd, c.r[5] = spk_cb;
            qilin_native_WPADControlSpeaker(c);
            events.clear();
            deliver(c);
            return c.r[3] == 0 && events == std::vector<Event>{{spk_cb, 0, 0}};
        };
        check(control(kSpeakerOn) && control(kSpeakerPlay), "speaker: on and play complete through their callbacks");
        check(send(20) == 0 && queued() == 40, "speaker: a 20-byte ADPCM packet is 40 samples");
        const int32_t predictor = speaker::speakers().with(0, [](speaker::Speaker& s) { return s.decoder().predictor(); });
        check(predictor == 40 * 15 && send(20) == 0 && queued() == 80 &&
                  speaker::speakers().with(0, [](speaker::Speaker& s) { return s.decoder().predictor(); }) == 80 * 15,
              "speaker: the decoder's state runs on from one packet to the next");
        check(send(64) == 0 && queued() == 120, "speaker: a packet past a report's 20 bytes is cut there");
        // Mixed into the host's frame once a few packets are queued, at the speaker's volume.
        std::array<int16_t, 2 * 96> lr{};
        speaker::speakers().mix(lr.data(), 96, 32000);
        check(lr[2 * 95] > 0 && lr[2 * 95] == lr[2 * 95 + 1] && queued() < 120, "speaker: its sound is mixed into both channels");
        c.r[3] = 0;
        qilin_native_WPADSetSpeakerVolume(c);
        std::array<int16_t, 2 * 96> quiet{};
        speaker::speakers().mix(quiet.data(), 96, 32000);
        check(quiet[2 * 50] == 0, "speaker: at volume 0 it is silent");
        c.r[3] = 0x58;
        qilin_native_WPADSetSpeakerVolume(c);
        // Mute: the stream is taken but silent.
        check(control(kSpeakerMute), "speaker: mute completes");
        for (int i = 0; i < 3; ++i) send(20);
        const uint32_t before = queued();
        std::array<int16_t, 2 * 96> muted{};
        speaker::speakers().mix(muted.data(), 96, 32000);
        check(muted[2 * 50] == 0 && queued() < before, "speaker: muted, it is silent and its queue still goes on");
        check(control(kSpeakerUnmute), "speaker: unmute completes");
        // Play again starts a new stream: the decoder from its first state, nothing old queued.
        check(control(kSpeakerPlay) && queued() == 0 &&
                  speaker::speakers().with(0, [](speaker::Speaker& s) { return s.decoder().step(); }) == 127,
              "speaker: play starts the decoder and the queue again");
        send(20);
        check(control(kSpeakerOff) && queued() == 0 && send(20) == absent, "speaker: off lets go of its sound and refuses data");
        // Its data must lie in guest memory.
        control(kSpeakerOn);
        bool stopped = false;
        try {
            c.r[3] = 0, c.r[4] = 0x817FFFF0u, c.r[5] = 20;
            qilin_native_WPADSendStreamData(c);
        } catch (const Stop&) {
            stopped = true;
        }
        check(stopped, "speaker: stream data running out of guest memory stops");
        control(kSpeakerOff);
    }
    {
        // The Balance Board and MotionPlus: neither is there, said the way the SDK says it.
        const auto answer = [&](Fn fn) {
            c.r[3] = 0, c.r[4] = 0x80000300u, c.r[5] = 0;
            fn(c);
            return static_cast<int32_t>(c.r[3]);
        };
        check(answer(qilin_native_WBCSetupCalibration) == 0 && answer(qilin_native_WBCGetCalibrationStatus) == 0 &&
                  answer(qilin_native_WBCGetBatteryLevel) == 0 && answer(qilin_native_WBCRead) == -1 && answer(qilin_native_WBCSetZEROPoint) == -1 &&
                  answer(qilin_native_WBCGetTGCWeight) == -1,
              "no Balance Board: its calls answer as the library for none does");
        bot::bot_joined[2] = false;  // (Wii Remote 3, the bot's above, is gone again)
        periodic(c);
        for (const Fn fn : {Fn(qilin_native_WPADControlBLC), Fn(qilin_native_WPADiControlMpls)}) {
            constexpr uint32_t done_cb = 9, not_ready = static_cast<uint32_t>(kErrNotReady);
            events.clear();
            c.r[3] = 0, c.r[4] = 1, c.r[5] = done_cb;
            fn(c);
            check(c.r[3] == not_ready && events == std::vector<Event>{{done_cb, 0, not_ready}}, "a remote without the extension: not ready, by its callback too");
            events.clear();
            c.r[3] = 2, c.r[5] = done_cb;
            fn(c);
            check(c.r[3] == absent && events == std::vector<Event>{{done_cb, 2, absent}}, "no remote: no controller");
        }
        constexpr uint32_t gyro = 0x80000400u, accelerometer = 0x80000420u;
        for (uint32_t i = 0; i < 0x40; ++i) poke8(gyro + i, 0xFF);
        c.r[3] = 0, c.r[4] = gyro, c.r[5] = 0;
        qilin_native_WPADiGetMplsCalibration(c);
        check(peek32(gyro) == 0xFFFFFFFFu, "MotionPlus' calibration: nothing written without both records");
        c.r[3] = 0, c.r[4] = gyro, c.r[5] = accelerometer;
        qilin_native_WPADiGetMplsCalibration(c);
        check(peek32(gyro) == 0 && peek32(gyro + 24) == 0 && peek32(gyro + 28) == 0xFFFFFFFFu && peek32(accelerometer + 24) == 0 &&
                  peek32(accelerometer + 28) == 0xFFFFFFFFu,
              "28 bytes of each are zero");
    }
    {
        // The game's buffers are checked before they are written.
        bool stopped = false;
        try {
            c.r[3] = 0, c.r[4] = 0x00000010u;
            qilin_native_WPADRead(c);
        } catch (const Stop&) {
            stopped = true;
        }
        check(stopped, "WPADRead's status outside guest memory stops instead of writing host memory");
    }
    return failures != 0;
}
