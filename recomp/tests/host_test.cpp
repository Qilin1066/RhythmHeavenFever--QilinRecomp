// The host side (host.cpp) with controllers SDL makes up itself: who plays which Wii Remote, what presses reach the
// game, and the controls that are no buttons of the remote's. No window, no sound, no game; the player's own
// controllers and folders aren't touched.
#include "../runtime/host.cpp"

#include <cstdlib>
#include <filesystem>

#include "../runtime/native.hpp"

namespace qilin::rt {

// (No game code is linked: its tables, empty.)
extern const FnEntry g_functions[] = {{0, nullptr}};
extern const size_t g_function_count = 0;
extern const NativeEntry g_natives[] = {{0, nullptr, nullptr}};
extern const size_t g_native_count = 0;
extern const Symbol g_symbols[] = {{0, nullptr}};
extern const size_t g_symbol_count = 0;

namespace host {
namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

struct Pad {
    SDL_JoystickID id = 0;
    SDL_Joystick* stick = nullptr;
    int rumbles = 0, player = -2;

    explicit Pad(const char* name) {
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT, desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.name = name, desc.userdata = this;
        desc.Rumble = [](void* self, Uint16 low, Uint16) { return static_cast<Pad*>(self)->rumbles += low != 0, true; };
        desc.SetPlayerIndex = [](void* self, int index) { static_cast<Pad*>(self)->player = index; };
        id = SDL_AttachVirtualJoystick(&desc);
        stick = SDL_OpenJoystick(id);
        trigger(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0), trigger(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0);
        SDL_UpdateJoysticks();
    }
    ~Pad() { leave(); }
    Pad(const Pad&) = delete;
    Pad& operator=(const Pad&) = delete;
    void leave() {
        if (stick) SDL_CloseJoystick(stick);
        if (id) SDL_DetachVirtualJoystick(id);
        stick = nullptr, id = 0;
    }
    // (0 to 1)
    void trigger(SDL_GamepadAxis axis, double pulled) { SDL_SetJoystickVirtualAxis(stick, axis, Sint16(-32768 + int(65535 * pulled))); }
    void button(SDL_GamepadButton b, bool down) { SDL_SetJoystickVirtualButton(stick, b, down); }
};

// The main loop's share: the controllers' events as run() hands them on.
void pump() {
    SDL_UpdateGamepads();
    for (SDL_Event e; SDL_PollEvent(&e);)
        if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP || e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION) pad_event(e);
    if (chord_waiting()) update_pad();
}
void press(Pad& p, SDL_GamepadButton b) { p.button(b, true), pump(); }
void let_go(Pad& p, SDL_GamepadButton b) { p.button(b, false), pump(); }
void tap(Pad& p, SDL_GamepadButton b) { press(p, b), let_go(p, b); }
void forget_taps() {
    for (unsigned ch = 0; ch < kRemoteChannels; ++ch) (void)take_pad_taps(ch);
    (void)take_key_taps(), g_own_pressed = {}, g_pad_news.clear();
}

void mouse_and_own_controls() {
    Settings& s = settings();
    s.controls[kCtlA].push_back({Binding::kMouse, 0, {}});
    s.controls[kCtlB] = {{Binding::kPad, kMouseRight, {}}};
    s.controls[kCtlOne] = {{Binding::kPad, kMouseFour, {}}};
    s.controls[kCtlTwo] = {{Binding::kPad, kMouseMiddle, {}}, {Binding::kPad, kMouseFive, {}}};
    rebuild_controls();
    check(remote_buttons(mouse_bit(SDL_BUTTON_RIGHT)) == kButtonB && remote_buttons(mouse_bit(SDL_BUTTON_X1)) == kButton1 && remote_buttons(mouse_bit(SDL_BUTTON_MIDDLE)) == kButton2 &&
              remote_buttons(mouse_bit(SDL_BUTTON_X2)) == kButton2 && (remote_buttons(mouse_bit(SDL_BUTTON_LEFT)) & kButtonA),
          "the mouse's other buttons press the controls set to them");
    check(mouse_bit(9) == 0, "and a button SDL has no name for none");
    s.controls[kCtlLouder] = {{Binding::kPad, kPadP1, {}}}, s.controls[kCtlQuieter] = {{Binding::kPad, kPadP2, {}}}, s.controls[kCtlScreenshot] = {{Binding::kPad, kPadP3, {}}};
    s.controls[kCtlMenu] = {{Binding::kPad, kPadP4, {}}}, s.controls[kCtlFrameTimes] = {{Binding::kPad, kPadL3, {}}}, s.controls[kCtlMute] = {{Binding::kPad, kPadR3, {}}};
    rebuild_controls();
    Pad pad("Own controls");
    attach_pad(pad.id);
    forget_taps();
    s.audio_volume = 50, s.muted = true, s.performance_overlay = false;
    tap(pad, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1), tap(pad, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1);
    OwnPressed own = take_own_pressed();
    check(s.audio_volume == 60 && !s.muted && own.say == "Volume: 60%" && own.save, "a button makes the sound louder");
    tap(pad, SDL_GAMEPAD_BUTTON_LEFT_PADDLE1);
    own = take_own_pressed();
    check(s.audio_volume == 55 && own.say == "Volume: 55%", "and one quieter");
    tap(pad, SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    check(take_own_pressed().say == "Sound off" && s.muted, "one turns it off");
    tap(pad, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2);
    own = take_own_pressed();
    check(own.screenshot && !own.menu && !own.save, "one takes a screenshot");
    tap(pad, SDL_GAMEPAD_BUTTON_LEFT_PADDLE2);
    own = take_own_pressed();
    check(own.menu && !own.screenshot, "one opens the menu");
    tap(pad, SDL_GAMEPAD_BUTTON_LEFT_STICK);
    own = take_own_pressed();
    check(own.save && s.performance_overlay && !take_own_pressed().any, "and one shows the frame times");
    check(take_pad_taps(0) == 0, "none of them presses anything of the remote's");
    detach_pad(pad.id);
    s = Settings{};
    rebuild_controls();
}

void triggers() {
    Settings& s = settings();
    s.controls[kCtlB] = {{Binding::kPad, kPadRT, {}}};
    rebuild_controls();
    Pad pad("Triggers");
    attach_pad(pad.id);
    tap(pad, SDL_GAMEPAD_BUTTON_SOUTH);
    const auto pulled = [&](unsigned point, double travel) {
        s.trigger_point = point;
        pad.trigger(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0), pump();
        forget_taps();
        pad.trigger(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, travel), pump();
        return (controller_buttons(0) & kButtonB) != 0 && (take_pad_taps(0) & kButtonB) != 0;
    };
    check(pulled(50, 0.6) && !pulled(50, 0.4), "a trigger counts from half way");
    check(pulled(20, 0.3) && !pulled(20, 0.1), "earlier where the player sets it so");
    check(!pulled(90, 0.8) && pulled(90, 0.95), "or later");
    detach_pad(pad.id);
    s = Settings{};
    rebuild_controls();
}

void who_plays() {
    Settings& s = settings();
    g_lost_seats.clear();
    forget_taps();
    Pad one("First pad"), two("Second pad");
    attach_pad(one.id), attach_pad(two.id);
    check(controller_channel(one.id) < 0 && controller_channel(two.id) < 0, "a controller plays nothing until its first press");
    forget_taps();
    tap(one, SDL_GAMEPAD_BUTTON_SOUTH);
    check(controller_channel(one.id) == 0 && one.player == 0 && (take_pad_taps(0) & kButtonA), "the first to press plays Wii Remote 1, and that press counts");
    check(g_pad_news == "First pad: Wii Remote 1", "it is said, with two there");
    tap(two, SDL_GAMEPAD_BUTTON_SOUTH);
    check(controller_channel(two.id) == 1 && two.player == 1 && g_pad_news == "Second pad: Wii Remote 2", "the next plays Wii Remote 2, its lights too");
    const int others = two.rumbles;
    rumble_one(one.id);
    check(one.rumbles == 1 && two.rumbles == others, "\"Which one is it?\" rumbles that one alone");

    // The first goes and comes back: its first press is the game's, on the Wii Remote it had.
    detach_pad(one.id), one.leave();
    Pad again("First pad");
    attach_pad(again.id);
    check(controller_channel(again.id) == 0 && again.player == 0, "one that comes back plays the Wii Remote it had");
    forget_taps();
    press(again, SDL_GAMEPAD_BUTTON_SOUTH);
    check((take_pad_taps(0) & kButtonA) && (controller_buttons(0) & kButtonA), "from its first press");
    let_go(again, SDL_GAMEPAD_BUTTON_SOUTH);

    choose_controllers_again();
    check(controller_channel(again.id) < 0 && controller_channel(two.id) < 0 && two.player == -1, "\"Choose again who plays which\" lets both go");
    forget_taps();
    tap(two, SDL_GAMEPAD_BUTTON_SOUTH), tap(again, SDL_GAMEPAD_BUTTON_SOUTH);
    check(controller_channel(two.id) == 0 && controller_channel(again.id) == 1, "and the next presses choose");

    // The number pad is player two's: controllers leave that Wii Remote alone.
    s.second_keyboard = true;
    choose_controllers_again();
    tap(two, SDL_GAMEPAD_BUTTON_SOUTH), tap(again, SDL_GAMEPAD_BUTTON_SOUTH);
    check(controller_channel(two.id) == 0 && controller_channel(again.id) == 2, "with a second player on the number pad, a second controller is the third");
    s = Settings{};
    detach_pad(two.id), detach_pad(again.id);
}

void back_and_start() {
    Settings& s = settings();
    g_lost_seats.clear();
    Pad pad("Back and Start");
    attach_pad(pad.id);
    tap(pad, SDL_GAMEPAD_BUTTON_SOUTH);
    forget_taps();
    const uint16_t start = remote_buttons(kPadStart), back = remote_buttons(kPadBack);
    check(start && back, "Back and Start are buttons of the remote's");
    press(pad, SDL_GAMEPAD_BUTTON_BACK), SDL_Delay(30), pump();
    press(pad, SDL_GAMEPAD_BUTTON_START);
    const uint16_t held = controller_buttons(0);
    SDL_Delay(300), pump();
    const uint16_t later = controller_buttons(0);
    let_go(pad, SDL_GAMEPAD_BUTTON_BACK), let_go(pad, SDL_GAMEPAD_BUTTON_START);
    check(!held && !later && !controller_buttons(0) && take_pad_taps(0) == 0, "pressed together they open the menu, and press nothing in the game");
    tap(pad, SDL_GAMEPAD_BUTTON_START);
    check(take_pad_taps(0) == start, "Start alone is the game's");
    press(pad, SDL_GAMEPAD_BUTTON_START), SDL_Delay(300), pump();
    check(controller_buttons(0) == start, "held too");
    let_go(pad, SDL_GAMEPAD_BUTTON_START);
    // Set to a button the game judges by its moment: at once.
    s.controls[kCtlA].push_back({Binding::kPad, kPadStart, {}});
    std::erase(s.controls[kCtlPlus], Binding{Binding::kPad, kPadStart, {}});
    rebuild_controls();
    forget_taps();
    press(pad, SDL_GAMEPAD_BUTTON_START);
    check((controller_buttons(0) & kButtonA) && (take_pad_taps(0) & kButtonA), "a Start that plays A isn't held back a moment");
    let_go(pad, SDL_GAMEPAD_BUTTON_START);
    s = Settings{};
    rebuild_controls();

    // What closes the menu is no press of the game's.
    menu_turned(true);
    pad.button(SDL_GAMEPAD_BUTTON_SOUTH, true), SDL_UpdateGamepads(), SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    menu_turned(false), pump();
    check(!controller_buttons(0) && take_pad_taps(0) == 0, "the A that chose Close isn't the game's");
    let_go(pad, SDL_GAMEPAD_BUTTON_SOUTH), press(pad, SDL_GAMEPAD_BUTTON_SOUTH);
    check((controller_buttons(0) & kButtonA) && (take_pad_taps(0) & kButtonA), "the next one is");
    detach_pad(pad.id);
}

void touch() {
    Settings& s = settings();
    s.touch_controls = true;
    s.controls[kCtlA].push_back({Binding::kMouse, 0, {}});
    rebuild_controls();
    check(touch_plays(), "the touch screen plays while no controller is connected");
    g_touch.place(0, 0, 1000, 600, 1.0f);
    const auto finger = [](uint32_t type, SDL_FingerID id, float x, float y) {
        SDL_Event e{};
        e.type = type, e.tfinger.fingerID = id, e.tfinger.x = x / 1000, e.tfinger.y = y / 600;
        return finger_event(e, 1000, 600);
    };
    forget_taps();
    const auto a = g_touch.buttons()[0], menu = g_touch.buttons().back();
    finger(SDL_EVENT_FINGER_DOWN, 7, a.x, a.y);
    check(keyboard_buttons() == kButtonA && take_key_taps() == kButtonA, "a finger on A presses it");
    finger(SDL_EVENT_FINGER_UP, 7, a.x, a.y);
    check(keyboard_buttons() == 0, "until it is lifted");
    finger(SDL_EVENT_FINGER_DOWN, 8, 500, 300), finger(SDL_EVENT_FINGER_UP, 8, 500, 300);
    check(take_key_taps() == kButtonA, "a tap beside the buttons is the mouse's click");
    check(finger(SDL_EVENT_FINGER_DOWN, 9, menu.x, menu.y), "one on Menu asks for it");
    let_go_touch();
    Pad pad("Instead of fingers");
    attach_pad(pad.id);
    check(!touch_plays(), "and not with a controller there");
    detach_pad(pad.id);
    s = Settings{};
    rebuild_controls();
}

void displays() {
    int k = 0;
    const int most = console().sixty_hz() ? 1 : 0;
    if (!most) return check(lock_speed(50, k) > 0 && k == 1, "a 50 Hz display holds a 50 Hz game");
    check(lock_speed(540, k) > 0 && k == 9 && lock_speed(600, k) > 0 && k == 10, "displays of 540 and 600 Hz show each frame for a whole number of refreshes");
    check(lock_speed(60, k) > 0 && k == 1 && lock_speed(144, k) == 0, "as 60 Hz does, and 144 can't");
}

}  // namespace
}  // namespace host
}  // namespace qilin::rt

int main() {
    // (No player's folder is read or written.)
    const std::string folder = (std::filesystem::temp_directory_path() / "qilin_host_test").string();
#if defined(_WIN32)
    _putenv_s("BEATTHEBEAT_SAVE_DIR", folder.c_str()), _putenv_s("QILIN_SETTINGS", ""), _putenv_s("QILIN_HIDDEN", "1");
#else
    setenv("BEATTHEBEAT_SAVE_DIR", folder.c_str(), 1), unsetenv("QILIN_SETTINGS"), setenv("QILIN_HIDDEN", "1", 1);
#endif
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        std::printf("FAIL SDL: %s\n", SDL_GetError());
        return 1;
    }
    namespace host = qilin::rt::host;
    qilin::rt::settings() = qilin::rt::Settings{};
    host::rebuild_controls();
    host::mouse_and_own_controls();
    host::triggers();
    host::who_plays();
    host::back_and_start();
    host::touch();
    host::displays();
    std::printf("%s\n", host::failures ? "FAILED" : "all passed");
    std::fflush(stdout);
    SDL_Quit();
    return host::failures ? 1 : 0;
}
