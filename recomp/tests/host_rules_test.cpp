// The host side's small rules, without a window, a graphics card or a game: the steady clock's gaps
// (host_gap.hpp), a sealed cache file (sealed_file.hpp), the renderer's choices (gpu_rules.hpp),
// threads and memory asked for again (short_memory.hpp), where the window goes and devices of one
// name (window_place.hpp), Linux's list of controllers (linux_pads.hpp) and a folder's address
// (folder_url.hpp).
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "banner.hpp"
#include "folder_url.hpp"
#include "gpu_rules.hpp"
#include "host_gap.hpp"
#include "host_says.hpp"
#include "linux_pads.hpp"
#include "menu_chord.hpp"
#include "pause_rest.hpp"
#include "remote_speaker.hpp"
#include "rumble_knock.hpp"
#include "screen_touch.hpp"
#include "sealed_file.hpp"
#include "seats.hpp"
#include "short_memory.hpp"
#include "window_place.hpp"

namespace {
constexpr int AudioCushionMost() { return qilin::rt::host::AudioCushion::kMostMs; }
int g_failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

void clock_gaps() {
    constexpr uint64_t kMs = 1'000'000, kSecond = 1'000'000'000;
    qilin::rt::HostGap clock;
    uint64_t host = 50 * kSecond, gap = 1;
    const auto read = [&] { return clock.read([&] { return host; }, gap); };
    check(read() == 50 * kSecond && gap == 0, "the first reading is the host's, and no gap");
    host += 1900 * kMs;
    check(read() == 50 * kSecond + 1900 * kMs && gap == 0, "a stall under two seconds stays in the clock");
    host += 3600 * kSecond;
    const uint64_t woke = read();
    check(woke == 50 * kSecond + 1901 * kMs && gap == 3600 * kSecond - kMs, "an hour asleep is a millisecond");
    host += 5 * kMs;
    check(read() == woke + 5 * kMs && gap == 0, "and the clock goes on from there");
    qilin::rt::BootAhead boot;
    check(boot.grown(700 * kSecond) == 0, "slept before the game started: nothing");
    check(boot.grown(700 * kSecond + kMs) == 0, "the two clocks read a moment apart");
    check(boot.grown(760 * kSecond) == 60 * kSecond - kMs && boot.grown(760 * kSecond) == 0, "a minute asleep, told once");
    host -= 2 * kMs;
    check(read() >= woke, "a host clock a little behind never takes it back past a published reading");
}

void seals() {
    using qilin::rt::sealed;
    using qilin::rt::unsealed;
    const std::string bytes = "a pipeline cache, not a multiple of eight";
    std::string file = sealed(bytes);
    check(file.size() == bytes.size() + qilin::rt::kSealBytes && unsealed(file) == bytes, "a sealed file gives its bytes back");
    check(unsealed(sealed("")) == "", "an empty one too");
    check(!unsealed(std::string_view(file).substr(0, file.size() - 1)), "cut short: refused");
    check(!unsealed(std::string_view(file).substr(0, 12)), "cut within the seal: refused");
    check(!unsealed(file + "x"), "longer: refused");
    bool all = true;
    for (size_t i = qilin::rt::kSeal.size(); i < file.size(); ++i) {
        if (i >= 24 && i < 32) continue;  // the spare zeros
        file[i] = char(file[i] ^ 0x10);
        all &= !unsealed(file);
        file[i] = char(file[i] ^ 0x10);
    }
    check(all, "any changed byte of the length, the hash or the contents: refused");
    check(unsealed(bytes) == bytes, "a file an earlier version wrote is taken as it is");
}

void renderer_rules() {
    namespace gx = qilin::rt::gx;
    check(gx::gpu_rank(true, 4) > gx::gpu_rank(false, 2), "the card named in the settings is first");
    check(gx::gpu_rank(false, 2) > gx::gpu_rank(false, 1) && gx::gpu_rank(false, 1) > gx::gpu_rank(false, 3) &&
              gx::gpu_rank(false, 3) > gx::gpu_rank(false, 4),
          "then a card of its own, the processor's, a virtual one, and a software renderer last");
    check(gx::overlay_layer("VK_LAYER_VALVE_steam_overlay_64") && gx::overlay_layer("vk_layer_obs_hook"), "overlays by name, any case");
    check(!gx::overlay_layer("VK_LAYER_KHRONOS_validation") && !gx::overlay_layer("VK_LAYER_NV_optimus") && !gx::overlay_layer(""),
          "other layers stay");

    using Next = gx::SurfaceWait::Next;
    gx::SurfaceWait wait;
    check(wait.lost(1000) == Next::Try && wait.lost(1100) == Next::Wait && wait.lost(1250) == Next::Try,
          "a lost surface is asked for at once, then every quarter second");
    check(wait.lost(9'000'000) == Next::Try, "hours asleep meanwhile count as a second");
    Next next = Next::Try;
    uint64_t now = 9'000'000, tries = 0;
    for (; next != Next::GiveUp && now < 9'100'000; now += 50) {
        next = wait.lost(now + 50);
        tries += next == Next::Try;
    }
    check(next == Next::GiveUp && now > 9'027'000 && now < 9'031'000 && tries > 50, "given up after half a minute of tries");
    wait.shown();
    check(wait.lost(9'200'000) == Next::Try, "a picture shown: the next loss starts afresh");

    qilin::rt::Banner banner;
    check(!banner.any(0), "nothing said, nothing shown");
    banner.say("the save wasn't written", 1000, 20'000), banner.pause("paused");
    check(std::string(banner.note(5000)) == "the save wasn't written" && std::string(banner.paused()) == "paused",
          "why the game stands still is said beside another word");
    banner.pause("");
    check(*banner.note(5000) && !*banner.paused() && !banner.any(21'000), "the game goes on: the other word stays for its time");
    banner.pause("paused"), banner.say("sound off", 30'000, 1000), banner.unsay("another");
    check(*banner.note(30'500) && banner.any(uint64_t{1} << 50), "a pause is said for as long as it lasts, whatever is said meanwhile");
    banner.unsay("sound off");
    check(!*banner.note(30'500), "a word done with goes");

    gx::SurfaceLost lost;
    int made = 0;
    lost.renew([&] { return ++made > 0; });
    check(made == 0, "a surface that is there isn't made again");
    lost.set();
    lost.renew([&] { return ++made > 5; });
    check(made == 1 && lost.is(), "one that couldn't be made is still lost");
    lost.renew([&] { lost.set(); return true; });
    check(lost.is(), "another one said while the last is made is made too");
    lost.renew([] { return true; });
    check(!lost.is(), "and then it is there");

    gx::FailingFor refused;
    check(refused.failed(1000) == 0 && refused.failed(1250) == 250 && refused.failed(3000) == 2000, "refusals in a row add up");
    check(refused.failed(60'000) == 0, "a break starts them anew");
    refused.worked();
    check(refused.failed(60'100) == 0, "and so does a success");

    gx::ShowWatch watch;
    check(watch.missed(1000, "why").empty() && watch.remake(1000) == 0 && watch.remake(2999) == 0, "one missed picture is nothing");
    check(watch.remake(3000) == 1 && watch.remake(3001) == 0, "after 2 s the swapchain is made again, once");
    check(watch.missed(4000, "why") == "no picture has reached the window for 3 s: why" && watch.missed(5000, "why").empty(), "said once, after 3 s");
    check(watch.remake(6999) == 0 && watch.remake(7000) == 2 && watch.remake(14'999) == 0 && watch.remake(15'000) == 3, "then after twice as long");
    check(watch.shown(16'000) == "pictures reach the window again, after 15.0 s" && watch.shown(16'016).empty(), "and that they do again");
    check(watch.remake(100'000) == 0, "nothing missing: nothing made again");
    (void)watch.missed(100'000, "why");
    watch.idle();
    check(watch.remake(200'000) == 0 && watch.shown(200'000).empty(), "a minimised window misses nothing");
    unsigned said = 0;
    for (uint64_t at = 300'000; at < 400'000; at += 10'000) {
        (void)watch.missed(at, "why");
        said += !watch.missed(at + 3000, "why").empty();
        (void)watch.shown(at + 4000);
    }
    check(said == 4, "five times a run at most");

    using Labels = std::vector<std::string>;
    check(gx::card_labels({{"X", {1}}, {"Y", {2}}, {"X", {3}}, {"X", {1}}, {"X", {4}}, {"X", {3}}}) == Labels{"X", "Y", "X (2)", "X", "X (3)", "X (2)"},
          "two cards alike are told apart, one listed twice is one");

    gx::BlockSpace block(1024);
    const auto a = block.take(100, 1), b = block.take(200, 256), c = block.take(300, 64);
    check(a == 0u && b == 256u && c == 512u, "images at their alignment, first fit");
    check(block.take(100, 4) == 100u, "a gap before an aligned one is used");
    check(!block.take(300, 1), "none where the ranges are too small");
    block.give(256, 200), block.give(100, 100), block.give(0, 100), block.give(512, 300);
    check(block.empty() && block.ranges() == 1 && block.take(1024, 256) == 0u, "given back in any order: one range again");
    check(!gx::BlockSpace(0).take(1, 1) && !block.take(1, 1), "a full block and an empty one have no room");
}

std::atomic<bool> g_ran{false};
void threads() {
    int value = 0;
    std::thread t = qilin::rt::needed_thread([&value] { value = 7; });
    t.join();
    check(value == 7, "a needed thread runs its body");
    check(qilin::rt::started_aside("test", [] { g_ran = true; }), "one the game can go without starts");
    for (int i = 0; i < 500 && !g_ran; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    check(g_ran, "and runs");
}

void windows_and_names() {
    using qilin::rt::Area;
    using qilin::rt::place_on_screen;
    const std::vector<Area> displays{{0, 0, 1920, 1080}, {-1280, 0, 1280, 1024}};
    check(place_on_screen({100, 100, 854, 480}, displays) && place_on_screen({-1200, 50, 854, 480}, displays), "on either display");
    check(!place_on_screen({2000, 100, 854, 480}, displays), "not on a display unplugged since");
    check(!place_on_screen({1800, 100, 854, 480}, displays), "not with only its corner showing");
    check(!place_on_screen({100, -40, 854, 480}, displays), "not with its title bar above the display");
    check(!place_on_screen({0, 0, 854, 480}, {}), "not without a display");
    using V = std::vector<std::string>;
    check(qilin::rt::numbered_names({"Headset", "Speakers", "Headset", "Headset"}) == V{"Headset", "Speakers", "Headset (2)", "Headset (3)"},
          "devices of one name are told apart, the first by its plain name");
}

void pads_and_addresses() {
    const auto pads = qilin::rt::listed_pads(
        "I: Bus=0003 Vendor=045e Product=028e Version=0114\nN: Name=\"Microsoft X-Box 360 pad\"\nH: Handlers=event7 js0 \n"
        "B: EV=20000b\nB: KEY=7cdb000000000000 0 0 0 0\n\n"
        "I: Bus=0003 Vendor=1b1c Product=1b13 Version=0111\nN: Name=\"A \"gaming\" keyboard\"\nH: Handlers=sysrq kbd event3 js1 \n"
        "B: KEY=1000000000007 ff9f207ac14057ff febeffdfffefffff fffffffffffffffe\n\n"
        "I: Bus=0003 Vendor=046d Product=c52b Version=0111\nN: Name=\"A mouse\"\nH: Handlers=mouse0 event5 \nB: KEY=ffff0000 0 0 0 0\n");
    check(pads.size() == 1 && pads[0].name == "Microsoft X-Box 360 pad" && pads[0].event == "event7",
          "Linux's list: the gamepad, not a keyboard that says it is a joystick, nor a mouse");
    check(qilin::rt::listed_pads("").empty() && qilin::rt::listed_pads("N: Name=\"\nH: Handlers=js0").empty(), "an empty or broken list: none");
    using qilin::rt::folder_url;
    check(folder_url("/home/a b/qilin") == "file:///home/a%20b/qilin", "a folder with a space");
    check(folder_url("C:\\Users\\Zo\xC3\xAB\\qilin") == "file:///C:/Users/Zo%C3%AB/qilin", "Windows' drive, a name beyond ASCII");
    check(folder_url("\\\\server\\share") == "file://server/share", "a network share");
}
void screen_rests() {
    using qilin::host::PauseRest;
    constexpr uint64_t kSecond = 1'000'000'000;
    PauseRest rest;
    check(!rest.may(500 * kSecond, 0, false), "never while the game runs");
    check(!rest.may(600 * kSecond, 0, true) && !rest.may(659 * kSecond, 0, true) && rest.may(660 * kSecond, 0, true), "a minute after the pause began");
    check(!rest.may(661 * kSecond, 661 * kSecond, true) && !rest.may(720 * kSecond, 661 * kSecond, true) && rest.may(721 * kSecond, 661 * kSecond, true),
          "touched: a minute after that");
    check(!rest.may(722 * kSecond, 661 * kSecond, false) && !rest.may(723 * kSecond, 661 * kSecond, true), "a new pause begins a new minute");
}

void rumble_knocks() {
    qilin::rt::RumbleKnock knock;
    knock.begun = true;
    knock.next(false, 1000);
    check(knock.playing(false, 1000) && knock.playing(false, 1039) && !knock.playing(false, 1040), "a knock over before it was seen: 40 ms");
    knock.next(false, 1050);
    check(!knock.playing(false, 1050), "once");
    knock.begun = true;
    knock.next(true, 2000);
    knock.next(false, 2010);
    check(!knock.playing(true, 2000) && !knock.playing(false, 2010), "one seen while on isn't played again");
    knock.begun = true;
    knock.next(false, 3000);  // (looked at with no controller there)
    check(!knock.playing(false, 60'000), "nor kept for a controller that comes later");
}

void seats() {
    using namespace qilin::rt;
    LostSeats lost;
    check(lost.back("a") == -1, "a controller never seen has no Wii Remote of before");
    lost.left("a", 0), lost.left("b", 1);
    check(lost.back("b") == 1 && lost.back("a") == 0, "two that went come back to their own, in whatever order");
    check(lost.back("a") == -1, "and once");
    lost.left("a", 0), lost.left("a", 2);
    check(lost.back("a") == 0 && lost.back("a") == 2, "of two alike the first to leave is the first back");
    lost.left("a", 1), lost.taken(1);
    check(lost.back("a") == -1, "a Wii Remote another one took is no longer kept");
    uint16_t all = 0;
    bool twice = false;
    for (unsigned code = 0; code < 512; ++code) {
        const uint16_t b = number_pad_button(code);
        if (b && b != kButtonA) twice |= (all & b) != 0;
        all |= b;
    }
    check(!twice && number_pad_button(98) == kButtonB && number_pad_button(40) == 0, "the number pad's keys, and no others");
    check(all == (kButtonA | kButtonB | kButton1 | kButton2 | kButtonPlus | kButtonMinus | kButtonHome | kButtonUp | kButtonDown | kButtonLeft |
                  kButtonRight), "reach every button of a Wii Remote");
}

// A controller's Back (1) and Start (2): together the menu's, alone the game's.
void chord() {
    constexpr uint32_t kBack = 1, kStart = 2, kBoth = 3;
    qilin::rt::MenuChord c;
    check(c.down(kBack, kBoth, 1000) && c.held(kBack, kBoth, 1000) == 0 && c.waiting(), "a first Back waits");
    check(c.down(kStart, kBoth, 1060) && c.held(kBoth, kBoth, 1060) == 0 && !c.waiting(), "with Start 60 ms later neither is the game's");
    check(c.held(kStart, kBoth, 1500) == 0 && c.held(0, kBoth, 1600) == 0 && c.take_taps() == 0, "nor as they are let go one after the other");
    c.down(kStart, kBoth, 2000);
    check(c.held(0, kBoth, 2080) == 0 && c.take_taps() == kStart && c.take_taps() == 0, "a tap of Start alone reaches the game, once");
    c.down(kStart, kBoth, 3000);
    check(c.held(kStart, kBoth, 3000 + c.kWaitMs) == kStart && c.take_taps() == kStart, "Start held is held after the wait");
    check(c.held(kBoth, kBoth, 4000) == kStart && c.take_taps() == 0, "a Back long after it is hidden, the Start stays");
    c.clear();
    check(!c.down(kStart, kBack, 5000) && c.held(kStart, kBack, 5000) == kStart, "a Start the game judges by its moment doesn't wait");
    c.clear();
    check(c.held(kBack, kBoth, 6000) == 0 && c.down(kBack, kBoth, 6001) && c.held(0, kBoth, 6050) == 0 && c.take_taps() == kBack, "seen held before its event, it is one tap");
}

void says() {
    using namespace qilin::rt;
    host::BatteryLow<4> battery;
    check(battery.look(1, true, 30).empty() && battery.look(1, true, 10).find("Wii Remote 2") == 0 && battery.look(1, true, 8).empty() && battery.look(0, true, 5).size(),
          "a battery that runs low is said once, for each Wii Remote");
    check(battery.look(1, true, 15).empty() && battery.look(1, true, 9).empty() && battery.look(1, true, 60).empty() && !battery.look(1, true, 9).empty(), "and again once charged");
    check(battery.look(2, true, -1).empty() && battery.look(2, false, 5).empty(), "nothing of one on its cable, or of none");

    host::SoundPlace place;
    check(place.look("", true, true, 0).empty() && place.look("Headset", true, true, 10).empty(), "on the device chosen nothing is said");
    check(place.look("Headset", true, false, 20).find("\"Headset\" isn't connected") != std::string::npos && place.look("Headset", true, false, 30).empty(), "away from it, once");
    check(place.look("Headset", true, true, 40).find("again") != std::string::npos && place.look("Headset", true, true, 50).empty(), "and back on it");
    check(place.look("", false, false, 1000).empty() && place.look("", true, true, 2000).empty(), "a device that changes hands says nothing");
    check(place.look("", false, false, 10000).empty() && !place.look("", false, false, 15000).empty() && place.look("", false, false, 16000).empty() &&
              place.look("", true, true, 17000) == "The sound is back.", "no sound for five seconds is said, and its return");

    host::BreakingOff gaps;
    bool early = false;
    for (uint64_t k = 0; k < 30; ++k) early |= gaps.look(k, 20, k * 1000);
    check(!early && !gaps.look(30, AudioCushionMost(), 30000) && !gaps.look(39, AudioCushionMost(), 50000) && gaps.look(40, AudioCushionMost(), 51000) && !gaps.look(90, AudioCushionMost(), 52000),
          "a sound that keeps breaking off is said once, only when holding more ahead didn't help");

    host::SlowPicture slow;
    int said = 0;
    for (int k = 0; k < 7; ++k) said += slow.second(40, 60, 24, 4);
    check(said == 0 && slow.second(40, 60, 24, 4), "a graphics card behind for eight seconds is said");
    for (int k = 0; k < 30; ++k) said += slow.second(40, 60, 24, 4);
    check(said == 0, "once");
    for (int k = 0; k < 30; ++k) said += slow.second(40, 60, 24, 3);
    check(said == 1, "and again at a lower resolution that is too much still");
    host::SlowPicture other;
    said = 0;
    for (int k = 0; k < 30; ++k) said += other.second(60, 60, 16, 4) + other.second(40, 60, 5, 4);
    host::SlowPicture least;
    for (int k = 0; k < 30; ++k) said += least.second(40, 60, 24, 1);
    check(said == 0, "not when the game keeps up, the processor is behind, or no resolution is lower");

    using Verdict = host::SoundVerdict;
    Verdict v;
    host::SoundWatch::Seen good{1000, 0, 12, 11}, late{1000, 6, 90, 11}, stuck{1000, 6, 12, 60};
    v.add(good, 1, 55, 10), v.add(late, 2, 55, 10);
    check(v.from(1) == Verdict::From::nothing && v.from(2) == Verdict::From::game && v.text(0).empty(), "what made the gaps, by the power source");
    check(v.text(1).find("on the battery") != std::string::npos && v.text(1).find("none was made here") != std::string::npos && v.text(2).find("on the charger") != std::string::npos &&
              v.text(2).find("the game or the processor was late") != std::string::npos, "and the log says it in words");
    Verdict device;
    device.add(stuck, 2, 55, 10);
    check(device.from(2) == Verdict::From::device, "a device that reads late is told apart");
    device.add(late, 2, 55, 10);
    check(device.from(2) == Verdict::From::both, "and no cause is named where there are two");
}

// The remote's speaker, at the end of a sound and its start: no step as large as the sound.
void speaker_ends() {
    using namespace qilin::rt::speaker;
    Speaker s;
    s.power(true, {Format::pcm8, 2000});  // 6 kHz
    std::vector<uint8_t> loud(400, 80);   // (a level held: 20480)
    s.feed(loud.data(), uint32_t(loud.size()));
    std::vector<int32_t> out(9600, 0);
    for (size_t at = 0; at < out.size(); at += 96) s.mix(out.data() + at, 96, 48000, 1.0f);
    int32_t step = 0, top = 0;
    int32_t before = 0;
    for (const int32_t v : out) step = std::max(step, std::abs(v - before)), top = std::max(top, v), before = v;
    check(top == 20480 && out.back() == 0, "the remote's speaker plays a sound to its end");
    check(step <= top / 4, "which begins and ends without a crack");
}

void touch_screen() {
    using namespace qilin::rt;
    ScreenTouch t;
    t.place(0, 0, 1280, 800, 1.0f);
    const auto buttons = t.buttons();
    bool inside = true, apart = true;
    for (const auto& a : buttons) {
        inside &= a.x - a.r >= 0 && a.y - a.r >= 0 && a.x + a.r <= 1280 && a.y + a.r <= 800;
        for (const auto& b : buttons) apart &= &a == &b || std::hypot(a.x - b.x, a.y - b.y) >= a.r + b.r;
    }
    check(inside && apart, "the buttons on a touch screen are on it, and none on another");
    for (const auto& [w, h, dp] : {std::array<float, 3>{1024, 768, 1}, std::array<float, 3>{2560, 1600, 2}, std::array<float, 3>{844, 390, 1}, std::array<float, 3>{640, 480, 1}}) {
        t.place(0, 0, w, h, dp);
        for (const auto& a : buttons) {
            inside &= a.x - a.r >= 0 && a.y - a.r >= 0 && a.x + a.r <= w && a.y + a.r <= h;
            for (const auto& b : buttons) apart &= &a == &b || std::hypot(a.x - b.x, a.y - b.y) >= a.r + b.r;
        }
    }
    check(inside && apart, "at other sizes too");
    t.place(0, 0, 1280, 800, 1.0f);
    const auto find = [&](uint16_t code) { return *std::find_if(buttons.begin(), buttons.end(), [&](const auto& b) { return b.code == code && b.kind == ScreenTouch::Kind::button; }); };
    const auto a = find(kButtonA), b = find(kButtonB);
    check(t.down(1, a.x, a.y).taps == kButtonA && t.down(2, b.x, b.y).taps == kButtonB && t.held() == (kButtonA | kButtonB), "A and B together, by two thumbs");
    t.move(1, a.x - 300, a.y - 300);
    check(t.held() == (kButtonA | kButtonB), "a thumb that rolls off keeps its button");
    t.up(1);
    check(t.held() == kButtonB, "until it is lifted");
    t.up(2);
    check(t.down(3, a.x + a.r + 6, a.y).taps == kButtonA, "a thumb just beside a button counts for it");
    t.up(3);
    const auto cross = *std::find_if(buttons.begin(), buttons.end(), [](const auto& each) { return each.kind == ScreenTouch::Kind::cross; });
    check(t.down(4, cross.x - 50, cross.y).taps == kButtonLeft && t.move(4, cross.x, cross.y - 50) == kButtonUp && t.held() == kButtonUp, "a thumb on the cross turns with its way");
    t.move(4, cross.x + 30, cross.y - 32);
    unsigned presses = 0;
    for (int k = 0; k < 10; ++k) presses += t.move(4, cross.x + (k % 2 ? 31.0f : 33.0f), cross.y - 32) != 0;
    check(presses == 0 && t.held() == kButtonUp, "and doesn't tremble between two");
    t.up(4);
    const auto free = t.down(5, 640, 400);
    check(free.picture && !free.taps && t.on_picture() && !t.held(), "a tap beside them all is the picture's");
    t.up(5);
    const auto menu = *std::find_if(buttons.begin(), buttons.end(), [](const auto& each) { return each.kind == ScreenTouch::Kind::menu; });
    check(t.down(6, menu.x, menu.y).menu && !t.held(), "and one opens the menu");
}

}  // namespace

int main() {
    clock_gaps();
    seals();
    renderer_rules();
    threads();
    windows_and_names();
    pads_and_addresses();
    screen_rests();
    rumble_knocks();
    seats();
    chord();
    says();
    speaker_ends();
    touch_screen();
    std::puts(g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
