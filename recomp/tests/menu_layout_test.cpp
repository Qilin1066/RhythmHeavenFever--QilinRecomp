// The settings menu's pages drawn (nowhere: no window, no graphics card) in its five languages at a
// phone's, a tablet's and a computer's size: no row wider than the window, no window past the screen's
// edge or under a phone's cutout. A failure names the size, the language and the page. Built twice:
// qilin_menu_layout_phone_test has QILIN_MENU_HANDHELD, a phone's or tablet's pages. The rest of the
// program (what the menu asks the host and the renderer) is the runtime's own, never started.
#include "../runtime/menu.cpp"

#include <cstdlib>
#include <filesystem>
#include <functional>

#include <imgui_internal.h>

#include "../runtime/native.hpp"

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
            if (::ImGui::GetCurrentContext()->OpenPopupStack.Size != 1) std::printf("FAIL the question didn't open: %s\n", what), ++failures;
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
        page("Game", tab(2));
        page("Game, previous saves", press_on(2, "Previous saves"));
        page("Quit?", press("Quit the game"));
        asked("quit");
        ::ImGui::DestroyContext();
    }
};

}  // namespace qilin::rt

int main() {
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
    std::printf("%s: %d pages drawn\n", test.failures ? "FAILED" : "ok", test.drawn);
    return test.failures ? 1 : 0;
}
