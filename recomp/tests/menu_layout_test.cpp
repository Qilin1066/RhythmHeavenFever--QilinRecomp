// The settings menu's pages drawn (nowhere: no window, no graphics card) in its five languages at a
// phone's, a tablet's and a computer's size: no row wider than the window, no window past the screen's
// edge or under a phone's cutout. A failure names the size, the language and the page. Built twice:
// qilin_menu_layout_phone_test has QILIN_MENU_HANDHELD, a phone's or tablet's pages. The rest of the
// program (what the menu asks the host and the renderer) is the runtime's own, never started.
#include "../runtime/menu.cpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <functional>

#include <imgui_internal.h>

#include "../runtime/native.hpp"
#include "../runtime/screen_touch.hpp"

namespace qilin::rt {

// (No game code is linked: its tables, empty.)
extern const FnEntry g_functions[] = {{0, nullptr}};
extern const size_t g_function_count = 0;
extern const NativeEntry g_natives[] = {{0, nullptr, nullptr}};
extern const size_t g_native_count = 0;
extern const Symbol g_symbols[] = {{0, nullptr}};
extern const size_t g_symbol_count = 0;

struct Screen {
    const char* name;
    float w, h;  // what the system leaves free (a phone's cutout taken off)
    float dpi;
};

struct MenuLayoutTest {
    int failures = 0, drawn = 0;

    void run(const Screen& screen, unsigned language) {
        Settings& s = settings();
        s = Settings{};
        s.menu_language = language;
        Menu menu(nullptr);
        text::choose_language(language);  // (without a window the menu doesn't)
        IMGUI_CHECKVERSION();
        ::ImGui::CreateContext();
        ImGuiIO& io = ::ImGui::GetIO();
        io.IniFilename = nullptr, io.LogFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(screen.w, screen.h);
        menu.dpi_ = screen.dpi;
        scale_style(screen.dpi);
        menu.open_ = menu.history_loaded_ = true;
        menu.save_history_ = {{{}, "Game save: 2026-12-24 18:03:22 (1 of 2)"}, {{}, "Wii data: 2026-12-24 17:55:01"}};
        menu.note_ = "Pad paddle P1 moved here from A.";

        // A few frames (a window's size settles over two), then every window's.
        const auto page = [&](const char* name, const std::function<void()>& before, bool hint = false) {
            for (int frame = 0; frame < 6; ++frame) {
                io.DeltaTime = 1.0f / 60;
                ::ImGui::NewFrame();
                if (frame == 1 && before) before();
                if (hint) menu.build_hint();
                else menu.draw_menu();
                ::ImGui::Render();
                if (auto* textures = ::ImGui::GetDrawData()->Textures)
                    for (ImTextureData* t : *textures)
                        if (t->Status != ImTextureStatus_OK) t->SetTexID(ImTextureID(1)), t->SetStatus(t->Status == ImTextureStatus_WantDestroy ? ImTextureStatus_Destroyed : ImTextureStatus_OK);
            }
            ++drawn;
            const auto fail = [&](const ImGuiWindow& w, const char* what, float is, float room) {
                std::printf("FAIL %s, %s, %s: %s %s (%.0f of %.0f)\n", screen.name, text::kLanguages[language - 1].name, name, w.Name, what, double(is), double(room));
                ++failures;
            };
            for (const ImGuiWindow* w : ::ImGui::GetCurrentContext()->Windows) {
                if (!w->Active || w->Hidden) continue;
                if (w->ContentSize.x > w->WorkRect.GetWidth() + 1) fail(*w, "has a row wider than it", w->ContentSize.x, w->WorkRect.GetWidth());
                if (w->Flags & ImGuiWindowFlags_ChildWindow || w->Size.x < 60) continue;
                if (w->Pos.x < -0.5f || w->Pos.x + w->Size.x > screen.w + 0.5f) fail(*w, "is past the screen's side", w->Pos.x + w->Size.x, screen.w);
                if (w->Pos.y < -0.5f || w->Pos.y + w->Size.y > screen.h + 0.5f) fail(*w, "is past the screen's top or foot", w->Pos.y + w->Size.y, screen.h);
            }
        };
        const auto tab = [](int index) {
            return [index] {
                auto& bars = ::ImGui::GetCurrentContext()->TabBars;
                for (int b = 0; b < bars.GetMapSize(); ++b)
                    if (auto* bar = bars.TryGetMapData(b); bar && index < bar->Tabs.Size) ::ImGui::TabBarQueueFocus(bar, &bar->Tabs[index]);
            };
        };
        // Pressed as by a click: `label` on the menu, or on page `index`.
        const auto press = [](const char* label) {
            return [label] { ::ImGui::ActivateItemByID(::ImGui::FindWindowByName("Settings")->GetID(widgets::named(label).c_str())); };
        };
        const auto press_on = [](int index, const char* label) {
            return [index, label] {
                auto& bars = ::ImGui::GetCurrentContext()->TabBars;
                for (int b = 0; b < bars.GetMapSize(); ++b)
                    if (auto* bar = bars.TryGetMapData(b); bar && index < bar->Tabs.Size)
                        ::ImGui::ActivateItemByID(ImHashStr(widgets::named(label).c_str(), 0, bar->Tabs[index].ID));
            };
        };
        const auto asked = [&](const char* what) {
            const auto& open = ::ImGui::GetCurrentContext()->OpenPopupStack;  // (without a window: asked for, and never drawn)
            if (open.Size != 1 || !open[0].Window) std::printf("FAIL the question didn't open: %s\n", what), ++failures;
            ::ImGui::ClosePopupToLevel(0, false);
        };
        page("the hint", {}, true);
        menu.show_banner("The settings couldn't be saved to C:/Users/Player/Saved Games/Beat the Beat/beatthebeat.ini: they last until the game closes.");
        page("a notice", {}, true);
        page("Controls", {});
        page("Controls, back to the defaults", press_on(0, "Back to the defaults"));
        asked("the controls");
        page("Display", tab(1));
        page("Display, back to the defaults", press_on(1, "Picture back to the defaults"));
        asked("the picture");
        s.colour_aid = ColourAid::deutan;
        page("Display, the colours", press_on(1, "Colours"));
        s.look = Look::crt, s.fsr = true, s.internal_scale = 3, s.performance_overlay = true;
        page("Display, a television", {});
        page("Sound", tab(2));
        page("Sound, test your timing", press_on(2, "Test your timing"));
        page("Game", tab(3));
        page("Game, previous saves", press_on(3, "Previous saves"));
#if !defined(QILIN_IOS)
        page("Game, start again", press_on(3, "Start the game again"));
        asked("start the game again");
#endif
        // The first save's "Restore and quit": in the tree, under the save's number.
        page("Game, restore a save", [] {
            auto& bars = ::ImGui::GetCurrentContext()->TabBars;
            const int first = 0;
            for (int b = 0; b < bars.GetMapSize(); ++b)
                if (auto* bar = bars.TryGetMapData(b); bar && bar->Tabs.Size > 3)
                    ::ImGui::ActivateItemByID(ImHashStr(widgets::named("Restore and quit").c_str(), 0,
                                                        ImHashData(&first, sizeof first, ImHashStr(widgets::named("Previous saves").c_str(), 0, bar->Tabs[3].ID))));
        });
        asked("restore a save");
        page("Quit?", press("Quit the game"));
        asked("quit");
        ::ImGui::DestroyContext();
    }

    // The menu, just opened, and its question answer the first press of a key or of a controller's button, the question
    // with its first answer, whatever opened it and whatever the mouse did before; what was held as the menu came up
    // presses nothing.
    void first_press() {
        Settings& s = settings();
        s = Settings{};
        s.menu_language = 1;
        Menu menu(nullptr);
        text::choose_language(1);  // (without a window the menu doesn't)
        IMGUI_CHECKVERSION();
        ::ImGui::CreateContext();
        ImGuiIO& io = ::ImGui::GetIO();
        io.IniFilename = nullptr, io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_HasGamepad;
        io.DisplaySize = ImVec2(1280, 800);
        menu.dpi_ = 1.0f;
        scale_style(1.0f);
        menu.open_ = menu.history_loaded_ = true;
        menu.save_history_ = {{{}, "Game save: 2026-12-24 18:03:22 (1 of 2)"}, {{}, "Wii data: 2026-12-24 17:55:01"}};
        menu.note_ = "Pad paddle P1 moved here from A.";

        const ImGuiContext& g = *::ImGui::GetCurrentContext();
        const auto frames = [&](int count) {
            for (; count; --count) {
                io.DeltaTime = 1.0f / 60;
                ::ImGui::NewFrame();
                menu.draw_menu();
                ::ImGui::Render();
                if (auto* textures = ::ImGui::GetDrawData()->Textures)
                    for (ImTextureData* t : *textures)
                        if (t->Status != ImTextureStatus_OK) t->SetTexID(ImTextureID(1)), t->SetStatus(t->Status == ImTextureStatus_WantDestroy ? ImTextureStatus_Destroyed : ImTextureStatus_OK);
            }
        };
        const auto tap = [&](ImGuiKey key) {
            io.AddKeyEvent(key, true), frames(2);
            io.AddKeyEvent(key, false), frames(2);
        };
        const auto click = [&](float x, float y) {
            io.AddMousePosEvent(x, y), frames(2);
            io.AddMouseButtonEvent(0, true), frames(2);
            io.AddMouseButtonEvent(0, false), frames(2);
        };
        const auto visit = [&] {  // as tick() and close() begin and end one
            menu.close_asked_ = menu.quit_ = false;
            ::ImGui::SetWindowFocus(nullptr);
            io.ClearInputKeys(), io.ClearInputMouse();
            menu.focus_next_ = true;
        };
        const char* const kWays[] = {"the mouse", "the mouse, then moved", "the mouse, then clicked beside", "a key"};
        for (const ImGuiKey press : {ImGuiKey_Enter, ImGuiKey_GamepadFaceDown}) {
            const auto fail = [&](const char* where, const char* what) { std::printf("FAIL %s, %s: %s\n", where, ::ImGui::GetKeyName(press), what), ++failures; };
            for (int way = 0; way < 4; ++way) {
                visit(), frames(4);
                const ImGuiID quit = ::ImGui::FindWindowByName("Settings")->GetID(widgets::named("Quit the game").c_str());
                if (way == 3) {
                    for (int k = 0; k < 6 && g.NavId != quit; ++k) tap(k % 3 == 2 ? ImGuiKey_UpArrow : ImGuiKey_RightArrow);
                    if (g.NavId == quit) tap(ImGuiKey_Enter);
                } else {
                    bool found = false;  // (its place on the page's first lines, from the right)
                    for (float y = 14; y < 120 && !found; y += 14)
                        for (float x = 1270; x > 300 && !found; x -= 24) io.AddMousePosEvent(x, y), frames(1), found = g.HoveredId == quit;
                    click(io.MousePos.x, io.MousePos.y);
                }
                frames(3);
                if (g.OpenPopupStack.Size != 1) {
                    fail(kWays[way], "the question isn't there");
                    continue;
                }
                if (way == 1) io.AddMousePosEvent(300, 500), frames(2), io.AddMousePosEvent(320, 510), frames(2);
                if (way == 2) {
                    const ImGuiWindow& w = *g.OpenPopupStack[0].Window;
                    click(w.Pos.x + w.Size.x / 2, w.Pos.y + 4), click(5, 795);
                }
                if (!g.NavCursorVisible) fail(kWays[way], "no answer is highlighted");
                tap(press);
                if (menu.quit_) fail(kWays[way], "the first press quits");
                if (g.OpenPopupStack.Size) fail(kWays[way], "the first press does nothing"), ::ImGui::ClosePopupToLevel(0, false);
            }
            click(640, 790);  // (no highlight, as a mouse leaves it)
            visit(), io.AddKeyEvent(press, true), frames(30);
            if (menu.close_asked_ || menu.quit_ || g.OpenPopupStack.Size) fail("held as the menu opens", "it presses something");
            io.AddKeyEvent(press, false), frames(2);
            if (!g.NavCursorVisible || !g.NavId) fail("the menu opened", "nothing is highlighted");
        }
        ++drawn;
    }

    // Questions answered, one control put right, B out of the menu, the count down and a controller that comes back.
    void answers() {
        Settings& s = settings();
        s = Settings{};
        s.menu_language = 1;
        Menu menu(nullptr);
        text::choose_language(1);
        IMGUI_CHECKVERSION();
        ::ImGui::CreateContext();
        ImGuiIO& io = ::ImGui::GetIO();
        io.IniFilename = nullptr, io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_HasGamepad;
        io.DisplaySize = ImVec2(1280, 800);
        menu.dpi_ = 1.0f;
        scale_style(1.0f);
        menu.open_ = menu.history_loaded_ = true;
        const auto check = [&](bool ok, const char* what) {
            std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
            if (!ok) ++failures;
        };
        const auto frames = [&](int count, bool counting = false) {
            for (; count; --count) {
                io.DeltaTime = 1.0f / 60;
                ::ImGui::NewFrame();
                if (counting) menu.build_count();
                else menu.draw_menu();
                ::ImGui::Render();
                if (auto* textures = ::ImGui::GetDrawData()->Textures)
                    for (ImTextureData* t : *textures)
                        if (t->Status != ImTextureStatus_OK) t->SetTexID(ImTextureID(1)), t->SetStatus(t->Status == ImTextureStatus_WantDestroy ? ImTextureStatus_Destroyed : ImTextureStatus_OK);
            }
        };
        const auto tab_bar = []() -> ImGuiTabBar* {
            auto& bars = ::ImGui::GetCurrentContext()->TabBars;
            for (int b = 0; b < bars.GetMapSize(); ++b)
                if (auto* bar = bars.TryGetMapData(b)) return bar;
            return nullptr;
        };
        const auto show = [&](int index) { frames(2), ::ImGui::TabBarQueueFocus(tab_bar(), &tab_bar()->Tabs[index]), frames(4); };
        const auto press = [&](ImGuiID id) { ::ImGui::ActivateItemByID(id), frames(4); };
        const auto answer = [&](const char* label) {
            if (const auto& open = ::ImGui::GetCurrentContext()->OpenPopupStack; open.Size == 1 && open[0].Window) press(::ImGui::GetCurrentContext()->OpenPopupStack[0].Window->GetID(widgets::named(label).c_str()));
        };
        const auto named = [](const char* label, ImGuiID in) { return ImHashStr(widgets::named(label).c_str(), 0, in); };
        frames(4);
#if !defined(QILIN_IOS)
        show(3);
        press(named("Start the game again", tab_bar()->Tabs[3].ID));
        answer("Keep playing");
        check(!menu.quit_ && !menu.again_, "\"Start the game again\" and \"Keep playing\" goes on");
        press(named("Start the game again", tab_bar()->Tabs[3].ID));
        answer("Start again");
        check(menu.quit_ && menu.again_, "\"Start the game again\" ends the game and starts it");
        menu.quit_ = menu.again_ = false;
        // A previous copy of a save, put back by its button.
        {
            namespace fs = std::filesystem;
            const fs::path save = save_home() / "Riq.dat";
            fs::create_directories(save.parent_path());
            std::string error;
            std::ofstream(save, std::ios::binary) << "before";
            const bool kept = keep_before_change(nand_root(), save, error);
            std::ofstream(save, std::ios::binary) << "after";
            menu.save_history_ = save_backups(nand_root());
            check(kept && !menu.save_history_.empty(), "a previous copy is listed");
            const int first = 0;
            const ImGuiID tree = named("Previous saves", tab_bar()->Tabs[3].ID);
            press(tree);
            press(named("Restore and quit", ImHashData(&first, sizeof first, tree)));
            answer("Restore and start again");
            check(menu.quit_ && menu.again_ && save_restore_pending(nand_root().parent_path()), "a save is restored, and the game starts again, in one step");
            menu.quit_ = menu.again_ = false;
            const bool applied = apply_save_restore(nand_root(), error);
            std::ifstream in(save, std::ios::binary);
            check(applied && std::string(std::istreambuf_iterator<char>(in), {}) == "before", "and the next start has it");
        }
#endif
        // One control back to its default, its input taken from the control it was moved to.
        show(0);
        const Controls usual = default_controls();
        s.controls[kCtlB] = usual[kCtlA], s.controls[kCtlA] = {};
        s.controls[kCtlHome] = {{Binding::kKey, 0, "F7"}};
        frames(4);
        {
            bool found = false;
            auto& tables = ::ImGui::GetCurrentContext()->Tables;
            const int control = kCtlA;
            for (int t = 0; t < tables.GetMapSize() && !found; ++t)
                if (const ImGuiTable* table = tables.TryGetMapData(t)) {
                    press(named("Default", ImHashData(&control, sizeof control, table->ID)));
                    found = s.controls[kCtlA] == usual[kCtlA];
                }
            check(found && s.controls[kCtlB].empty() && s.controls[kCtlHome].size() == 1 && s.controls[kCtlHome][0].key == "F7",
                  "one control goes back to its default, and the others set by hand stay");
        }
        // B on a page closes the menu; in a list or a question it closes that alone.
        const auto tap = [&](ImGuiKey key) { io.AddKeyEvent(key, true), frames(2), io.AddKeyEvent(key, false), frames(2); };
        frames(4), menu.close_asked_ = false;
        press(::ImGui::FindWindowByName("Settings")->GetID(widgets::named("Quit the game").c_str()));
        const bool was_asked = ::ImGui::GetCurrentContext()->OpenPopupStack.Size == 1;
        tap(ImGuiKey_GamepadFaceRight);
        check(was_asked && !menu.close_asked_ && ::ImGui::GetCurrentContext()->OpenPopupStack.Size == 0, "B on a question closes the question");
        tap(ImGuiKey_GamepadFaceRight);
        check(menu.close_asked_, "B on a page closes the menu");
        menu.close_asked_ = false;
        // The count down.
        s.count_down = 3;
        check(menu.counts_down() && menu.open_ && menu.going_on_at_ > SDL_GetTicks() + 2000 && menu.going_on_at_ <= SDL_GetTicks() + 3000, "the menu closed counts three seconds down");
        frames(3, true);
        const ImGuiWindow* const count = ::ImGui::FindWindowByName("##count");
        check(count && count->Active && count->ContentSize.y > 30, "with its number over the picture");
        menu.toggle();
        check(menu.open_ && menu.going_on_at_ == 0, "and the menu's key goes back to it");
        s.count_down = 0;
        check(!menu.counts_down() && menu.going_on_at_ == 0, "without it the game goes on at once");
        menu.open_ = false;
        // Opened for a controller that went.
        menu.opening_ = true, menu.controller_lost(), menu.controller_back();
        check(!menu.is_active(), "the game goes on as the lost controller comes back");
        menu.ok_ = menu.opening_ = true, menu.controller_lost();
        SDL_Event key{};
        key.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        menu.for_controller_ = true;
        (void)menu.handle(key);
        menu.controller_back();
        check(menu.is_active(), "but not under a menu in use");
        menu.opening_ = false, menu.ok_ = false;
        // The frame times' corner.
        s.performance_overlay = s.overlay_rate_only = true;
        ImVec2 small;
        for (unsigned corner = 0; corner < 4; ++corner) {
            s.overlay_corner = corner;
            for (int k = 0; k < 4; ++k) io.DeltaTime = 1.0f / 60, ::ImGui::NewFrame(), menu.build_frame_times(), ::ImGui::Render();
            for (const ImGuiWindow* w : ::ImGui::GetCurrentContext()->Windows)
                if (w->Active && !w->Hidden && !(w->Flags & ImGuiWindowFlags_ChildWindow) && w->Size.x < 400 && w->Size.y < 200 && std::string_view(w->Name) != "Debug##Default") {
                    small = w->Size;
                    const bool right = w->Pos.x > 640, foot = w->Pos.y > 400;
                    check(right == ((corner & 1) != 0) && foot == ((corner & 2) != 0), "the frame rate in the corner chosen");
                }
        }
        check(small.x > 0 && small.x < 200 && small.y < 60, "and it alone, small");
        // The touch screen's buttons: drawn on the screen, each with something in its circle, the held one brighter.
        {
            ScreenTouch touch;
            touch.place(0, 0, 1280, 800, 1.0f);
            const auto draw = [&] {
                io.DeltaTime = 1.0f / 60, ::ImGui::NewFrame(), menu.build_touch(touch), ::ImGui::Render();
                std::pair<int, bool> out{0, true};
                const ImDrawList& list = *::ImGui::GetBackgroundDrawList();
                for (const ImDrawVert& v : list.VtxBuffer) out.second &= v.pos.x >= 0 && v.pos.y >= 0 && v.pos.x <= 1280 && v.pos.y <= 800;
                out.first = list.VtxBuffer.Size;
                return out;
            };
            const auto light = [&] {
                unsigned most = 0;
                const auto b = touch.buttons()[0];
                for (const ImDrawVert& v : ::ImGui::GetBackgroundDrawList()->VtxBuffer)
                    if (std::hypot(v.pos.x - b.x, v.pos.y - b.y) <= b.r + 4 && (v.col & 0xFFFFFF) == 0xFFFFFF) most = std::max(most, unsigned(v.col >> 24));
                return most;
            };
            draw();
            const auto rest = draw();
            const unsigned before = light();
            check(rest.first > 9 * 48 && rest.second, "the touch screen's buttons are drawn on the screen");
            touch.down(1, touch.buttons()[0].x, touch.buttons()[0].y);
            draw();
            check(light() > before, "and a held one shows");
        }
        ++drawn;
    }
};

}  // namespace qilin::rt

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // (what it had found is there, should it end early)
    // (No player's folder is read or written: the settings and saves of this test have their own.)
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "qilin_menu_layout_test";
    const std::string named = folder.string(), saves = (folder / "nand").string();
#if defined(_WIN32)
    _putenv_s("BEATTHEBEAT_SAVE_DIR", named.c_str()), _putenv_s("QILIN_SETTINGS", ""), _putenv_s("QILIN_NAND", saves.c_str());
#else
    setenv("BEATTHEBEAT_SAVE_DIR", named.c_str(), 1), unsetenv("QILIN_SETTINGS"), setenv("QILIN_NAND", saves.c_str(), 1);
#endif
    qilin::rt::init_nand("SOMP01", "");
    using qilin::rt::Screen;
#if defined(QILIN_MENU_HANDHELD)
    // A 2400x1080 phone with its cutout at the left, a 4:3 tablet with its bar at the top, a small tablet.
    constexpr Screen kScreens[] = {{"phone", 2280, 1080, 2.75f}, {"tablet", 2048, 1488, 2.0f}, {"small tablet", 1280, 800, 1.33f}};
#else
    // A small window, a handheld computer, a large monitor at 150%.
    constexpr Screen kScreens[] = {{"960x720", 960, 720, 1.0f}, {"1280x800", 1280, 800, 1.0f}, {"4K", 3840, 2160, 1.5f}};
#endif
    qilin::rt::MenuLayoutTest test;
    for (const Screen& screen : kScreens)
        for (unsigned language = 1; language <= qilin::text::kLanguages.size(); ++language) test.run(screen, language);
    test.first_press();
    test.answers();
    std::printf("%s: %d pages drawn\n", test.failures ? "FAILED" : "ok", test.drawn);
    return test.failures ? 1 : 0;
}
