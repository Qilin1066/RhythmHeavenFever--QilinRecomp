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
void save_settings_later() { ++settings_saves; }
uint64_t time_base() { return 0; }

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
    constexpr uint32_t status = 4, connect_cb = 1, sample_cb = 2;
    constexpr uint32_t absent = static_cast<uint32_t>(kErrNoController);
    std::array<uint8_t, status + kStatusBytes> memory{};
    g_mem = memory.data();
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
    check(read(1) == kButtonB, "a fresh press reconnects a guest-disconnected remote");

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
    check(events == std::vector<Event>{{sample_cb, 0, 0}, {connect_cb, 1, 0}, {sample_cb, 1, 0}} && read(1) == kButtonA,
          "a tap that joins player two connects the remote and delivers the tap in the same report");
    periodic(c);
    check(read(1) == 0, "the joining tap is not replayed");

    c.r[3] = 1;
    qilin_native_WPADDisconnect(c);
    deliver(c);
    periodic(c);
    events.clear();
    host::pad_taps[1] = kButtonB;
    periodic(c);
    check(events == std::vector<Event>{{sample_cb, 0, 0}, {connect_cb, 1, 0}, {sample_cb, 1, 0}} && read(1) == kButtonB,
          "a fresh tap also reconnects a guest-disconnected remote");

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
    check(events == std::vector<Event>{{sample_cb, 0, 0}, {connect_cb, 1, absent}, {sample_cb, 0, 0}, {connect_cb, 1, 0}, {sample_cb, 1, 0}},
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
    check(events == std::vector<Event>{{sample_cb, 0, 0}, {sample_cb, 1, 0}, {connect_cb, 2, 0}, {sample_cb, 2, 0}} && read(2) == kButtonA,
          "the bot's first press on Wii Remote 3 connects it with that press");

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
    return failures != 0;
}
