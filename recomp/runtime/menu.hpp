// The recomp's settings menu, over the game, as the other Qilin recomps have
// it (Punch-Out's is the model): F1 or Escape (a controller: Back and Start
// together, which on their own are the Wii Remote's - and +) open and close
// it; Close and Quit sit at the top right of every page; it has the
// controls, the display and the game's pages; while it's open the game is
// paused, and closing it saves the settings. Alt+Enter or F11 switch full
// screen whether it's open or not. F3 shows the frame times in a corner. A
// hint shows how to open it for the first seconds of a run.
//
// F9 captures the next frames shown for a report: the pictures as PNG, the
// log and the settings, in one tar in the data folder's captures/ (from
// Mario Kart: Double Dash!!'s and Ridge Racer 7's).
//
// Controls are set by pressing them: Add on a Wii Remote button's row, then
// the key, the controller's button or a click (an input taken from another
// button moves, and says so); clicking one removes it. "Look at the picture"
// hides the menu until any key or button.
//
// Dear ImGui (MIT) with its SDL3 backend for input and its Vulkan backend
// drawing into the window's images after the picture (gx_vulkan.hpp's
// overlay). Everything here runs on the main thread, except replaying the
// draw data, which the renderer's thread does. Runtime code: no std::format.
#pragma once

#include "idle_cursor.hpp"
#include "menu_rest.hpp"
#include "menu_shortcut.hpp"
#include "menu_preview_input.hpp"

#include <cstdint>
#include <string>
#include <vector>

#include "banner.hpp"
#include "beat_test.hpp"
#include "capture.hpp"
#include "save_history.hpp"

// A phone or tablet: the menu without what only a computer has (a window, screens to choose, F keys).
// Defined by hand too, to draw that menu in a test (menu_layout_test.cpp).
#if (defined(QILIN_IOS) || defined(QILIN_ANDROID)) && !defined(QILIN_MENU_HANDHELD)
#define QILIN_MENU_HANDHELD 1
#endif

union SDL_Event;
struct SDL_Window;

namespace qilin::rt::gx {
struct OverlayTarget;
}

namespace qilin::rt {
class ScreenTouch;
// The settings' display (SDL_DisplayID), or the main one if it isn't connected.
uint32_t chosen_display();

class Menu {
public:
    // After the renderer is up. Without a drawable window there is no menu
    // (said once); the game runs as before.
    explicit Menu(SDL_Window* window);
    ~Menu();
    Menu(const Menu&) = delete;
    Menu& operator=(const Menu&) = delete;

    bool ok() const { return ok_; }
    bool is_open() const { return open_; }
    // Open, or opening (asked for, waiting for the game to park).
    bool is_active() const { return open_ || opening_; }
    // Every SDL event, before the runtime's own handling; true if the menu
    // took it (the game mustn't see it).
    bool handle(const SDL_Event& e);
    // Once per pass of the main loop: opens once the game has parked, draws
    // the open menu, the hint and the frame times.
    void tick();
    bool quit_requested() const { return quit_; }
    bool again_requested() const { return again_; }  // (with it: the game starts again)
    // Opening, open, or showing the hint or the frame times: the main loop
    // should tick often.
    bool busy() const;
    // Opens it (once the game parks) or closes it, as F1 does.
    void toggle();
    // The graphics device lost (gx::let_go_device's `first`), and made again.
    void graphics_gone();
    void graphics_back();

    void finish_pending_capture();
    // A line over the picture for a few seconds (Mute, pressed in the game).
    void say(std::string text) { show_banner(std::move(text)); }
    void request_screenshot();  // F12
    // The menu opened because a playing controller went (pause_on_disconnect); it is back: the game goes on by itself,
    // unless something was pressed here meanwhile.
    void controller_lost() { for_controller_ = true; }
    void controller_back() {
        if (for_controller_ && is_active()) close();
        for_controller_ = false;
    }
    // Why the game stands still, beside that and without the log, until the next call; "": no more.
    void pause_note(const char* why) { banner_.pause(why); }

private:
    friend struct MenuLayoutTest;
    qilin::MenuShortcut menu_shortcut_;
    qilin::MenuPreviewInput preview_input_;
    bool start_drawing(const gx::OverlayTarget& target);
    void close();
    bool counts_down();
    void closed();  // the game goes on
    void draw_menu();
    void controls_page();
    void display_page();
    void sound_page();
    void game_page();
    void test_controllers(const uint32_t* ids, int count);
    void test_timing();
    void colours();
    bool in_use() const;
    void build_count();
    void build_hint();
    void build_frame_times();
    void build_touch(const ScreenTouch& touch);
    void save_carrying();
    bool capture_ready();
    void bind(int control, unsigned kind, uint32_t pad, const std::string& key);
    void save();
    void request_capture();
    void screenshot_tick();
    void save_screenshot(std::vector<uint8_t> rgba, uint32_t width, uint32_t height);
    void show_banner(std::string text);
    void capture_tick();
    void finish_capture(bool exiting = false);

    SDL_Window* window_;
    IdleCursor idle_cursor_;
    MenuRest rest_;
    BeatTest beat_;         // the Sound page's "Test your timing"
    bool for_controller_ = false;  // opened for a lost controller, and not touched since
    bool was_in_use_ = true;       // build: at the last picture a question, a list or an item was in use (B is theirs)
    bool timing_ = false;   // it is on show: a key, a button or a tap is a press to the beat, and works nothing in the menu
    bool testing_ = false;  // the controllers' test is on show: drawn at the screen's rate
    // Then no controller works the menu, or its own buttons couldn't be tested; nor after it until its buttons are let go.
    bool pads_tested_ = false, end_test_ = false;
    uint64_t test_end_since_ = 0, test_over_ = 0;  // SDL ticks: B held since, the test closed at (0: neither)
    bool ok_ = false, opening_ = false, open_ = false, quit_ = false, again_ = false, close_asked_ = false, shot_asked_ = false;
    bool focus_next_ = false;  // focus the settings window at the next draw (each visit's first)
    bool sdl_backend_ = false, vulkan_backend_ = false;
    float dpi_ = 1.0f;  // the display's scale the menu is drawn at
    bool hint_ = false, peek_ = false;
    uint64_t going_on_at_ = 0;  // SDL ticks: closed but for the count down (settings: count_down); 0: no count
    uint64_t hint_until_ = 0;  // SDL ticks (ms)
    uint64_t opening_since_ = 0;  // SDL ticks when the menu was asked for (opening_)
    // Setting a control by pressing it.
    int capture_ = -1;            // the control being set, or -1
    uint64_t capture_until_ = 0;  // SDL ticks
    uint32_t capture_held_ = 0;   // the controller's buttons held when it began (they don't count)
    bool wait_release_ = false;   // after one was taken: the mouse and the pad's navigation back once it's let go
    std::string note_;            // said under the table (what moved where)
    std::string report_note_;     // said under "Write a report"
    std::string details_note_;    // said under "Open the data folder" and "Copy details"
    // Save recovery: the backups as last listed (save_history.hpp), and why a restore wasn't asked for.
    std::vector<SaveBackup> save_history_;
    bool history_loaded_ = false;
    bool restore_pending_ = false;
    size_t restore_choice_ = 0;  // the backup "Restore and quit" asks about
    int page_ = 0;               // the settings page shown (0 Controls, 1 Display, 2 Sound, 3 Game)
    std::string restore_note_;
    std::string carry_note_;  // said under "Copy the save out" and "Bring a save in"
    // F9: the frames still wanted, those taken (PNG), and where the capture
    // went (shown in the hint's place for a while).
    unsigned frames_wanted_ = 0;
    uint64_t shot_since_ = 0;  // F12: when the picture was asked for (SDL ticks; 0: none is)
    qilin::host::CaptureFrames frames_;  // (raw, made into PNGs on the file thread)
    Banner banner_;
    // The game's frames shown at the last look, and when that count last
    // moved: with no new frame for a second (the game stuck), the picture as
    // it is, once.
    uint64_t capture_seen_frames_ = 0, capture_seen_ms_ = 0, capture_started_ms_ = 0;
    bool capture_stuck_ = false;
};

}  // namespace qilin::rt
