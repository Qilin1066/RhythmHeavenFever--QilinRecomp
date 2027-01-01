// The Android touch controls' bridge (android_touch.cpp, its JNI side left
// out), run as the app and the runtime call it, with no Android or game:
// what the overlay holds reaches the Wii Remote's report at once, and never
// while the settings menu, the background or a controller has the input.
#include <cstdio>

#include "android_touch.hpp"
#include "input.hpp"
#include "touch.hpp"

namespace {
int g_failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    using namespace qilin::rt;
    namespace touch = qilin::rt::android_touch;

    check(touch::buttons() == 0, "nothing is held before the activity configures the touch controls");
    touch::configure(true);
    touch::set_buttons(kButtonA);
    check(touch::buttons() == 0, "nothing is held while the activity isn't in front");
    touch::set_resumed(true);
    touch::set_buttons(kButtonA);
    check(touch::buttons() == kButtonA, "a tap on A reaches the remote's next report, with no frame in between");
    touch::set_buttons(kButtonA | kButtonB);
    check(touch::buttons() == (kButtonA | kButtonB), "A+B (one button, or two fingers) holds both at once");
    touch::set_buttons(kButtonB);
    check(touch::buttons() == kButtonB, "letting go of A keeps B held by another finger");
    touch::set_buttons(0);
    check(touch::buttons() == 0, "letting go of everything releases at once");
    touch::set_buttons(kButtonUp | kButtonRight | kButtonPlus | kButtonMinus | kButtonHome);
    check(touch::buttons() == (kButtonUp | kButtonRight | kButtonPlus | kButtonMinus | kButtonHome),
          "the d-pad, -, HOME and + reach the game for its menus");
    touch::set_buttons(kButton1 | kButton2 | 0x60000u | kButtonA);
    check(touch::buttons() == kButtonA, "bits the overlay can't press (1, 2, past 16) are dropped");

    // The Settings button: the fingers let go at once, and nothing reaches
    // the game until the main thread has toggled the menu and it has closed.
    touch::set_buttons(kButtonA);
    touch::request_menu();
    check(touch::buttons() == 0 && touch::menu_active(), "Settings lets go of A at once, before the main thread sees it");
    touch::set_buttons(kButtonB);
    check(touch::buttons() == 0, "a finger landing before the main thread opens the menu doesn't reach the game");
    check(touch::take_menu_request() && !touch::take_menu_request(), "one tap on Settings toggles the menu once");
    touch::set_menu(true);
    check(touch::buttons() == 0 && touch::menu_active(), "the open menu has the fingers, not the game");
    touch::set_menu(false);
    check(touch::buttons() == 0 && !touch::menu_active(), "what was held when the menu opened isn't held after it closes");
    touch::set_buttons(kButtonA);
    check(touch::buttons() == kButtonA, "after the menu, the overlay plays again");

    // The background: nothing held there, or after it.
    touch::set_resumed(false);
    check(touch::buttons() == 0, "the background lets go of everything");
    touch::set_resumed(true);
    check(touch::buttons() == 0, "coming back holds nothing until a finger lands");

    // A controller instead (the launcher's "Use touch controls" off).
    touch::configure(false);
    touch::set_buttons(kButtonA);
    check(touch::buttons() == 0, "with the touch controls off, the overlay presses nothing");
    touch::request_menu();
    check(touch::take_menu_request(), "Settings still opens the menu with the touch controls off");
    touch::configure(true);
    check(touch::buttons() == 0, "turning the touch controls on holds nothing");

    // A quick tap whose landing and lifting Android hands over together, between two reports:
    // the next report has it (take_taps, once), and not while the menu has the fingers.
    touch::set_buttons(0);
    (void)touch::take_taps();
    touch::set_buttons(kButtonA);
    touch::set_buttons(0);
    check(touch::buttons() == 0 && touch::take_taps() == kButtonA, "a tap between two reports is pressed for the next");
    check(touch::take_taps() == 0, "and only for that report");
    touch::set_buttons(kButtonB);
    check(touch::take_taps() == kButtonB && touch::take_taps() == 0 && touch::buttons() == kButtonB,
          "a finger still down is held, its landing a tap once");
    touch::set_buttons(0);
    touch::request_menu();
    touch::set_buttons(kButtonA);
    touch::set_buttons(0);
    (void)touch::take_menu_request();
    touch::set_menu(true);
    touch::set_menu(false);
    check(touch::take_taps() == 0, "a tap while the menu has the fingers doesn't reach the game after it");
    touch::set_buttons(kButtonA);
    touch::set_buttons(0);
    touch::set_menu(false);  // (the main loop, at every pass)
    check(touch::take_taps() == kButtonA, "the main loop's word that the menu is closed drops no tap");

    check(touch_buttons(kButtonA, true, true, false) == kButtonA && touch_buttons(kButtonA, false, true, false) == 0 &&
              touch_buttons(kButtonA, true, false, false) == 0 && touch_buttons(kButtonA, true, true, true) == 0,
          "touch_buttons: only enabled, in front and with no menu");
    std::printf("%s\n", g_failures ? "touch test: FAILED" : "touch test: passed");
    return g_failures ? 1 : 0;
}
