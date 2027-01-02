// The settings menu (menu.hpp). Runtime code: no std::format.
#include "menu.hpp"
#include "game_mode.hpp"

#include <utility>
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

#include "capture.hpp"
#include "console.hpp"
#include "file_worker.hpp"
#include "folder_url.hpp"
#include "frame_holder.hpp"
#include "gx_vulkan.hpp"
#include "held_save.hpp"
#include "host.hpp"
#include "machine.hpp"
#include "menu_language.hpp"
#include "menu_widgets.hpp"
#include "pad_words.hpp"
#include "nand.hpp"
#include "native.hpp"
#include "path.hpp"
#include "pause.hpp"
#include "report.hpp"
#include "save_history.hpp"
#include "screen_touch.hpp"
#include "settings.hpp"
#include "threads.hpp"

#ifndef QILIN_VERSION
#define QILIN_VERSION "?"
#endif

namespace qilin::rt {
namespace ImGui = qilin::widgets;  // (each text shown is said in the menu's language)

namespace {

constexpr uint64_t kHintMs = 8000;     // how long the hint shows at the start
constexpr uint64_t kCaptureMs = 6000;  // how long a control waits to be pressed
#if defined(QILIN_IOS)
constexpr const char* kHint = "Controller: Back + Start (a keyboard: Esc): settings";
#elif defined(QILIN_MENU_HANDHELD)
constexpr const char* kHint = "Settings: at the top right (controller: Back + Start)";
#else
constexpr const char* kHint = "F1 or Esc (controller: Back + Start): settings";
#endif
#if defined(QILIN_MENU_HANDHELD)
constexpr const char* kCloseLabel = "Close";
#else
constexpr const char* kCloseLabel = "Close (Esc)";
#endif
constexpr uint64_t kProblemsMs = 20000;  // the hint with the settings file's problems under it
constexpr int kStickInUse = 7000;           // of 32767: a stick this far over is held (ImGui's own dead zone ends just past it)
constexpr uint64_t kBannerMs = 6000;      // how long a capture's file name shows
constexpr unsigned kCaptureFrames = 4;    // F9: this many pictures in a row
constexpr uint64_t kCaptureIdleMs = 1000, kCaptureDeadlineMs = 3000;
constexpr uint64_t kOpeningNoteMs = 700;  // the menu asked for, the game not paused yet: said after this
constexpr const char* kOpeningNote = "Opening the settings once the game reaches the end of a frame (F1 or Esc again: never mind)...";

// ImGui's frame is built on the main thread and drawn by whichever thread
// records the window's frames (the renderer's thread, or the main thread's
// while the game is parked): the lock keeps the two apart.
std::mutex g_draw_lock;
bool g_has_draw = false;  // under g_draw_lock: ImGui's draw data is a whole frame

// ImGui's Vulkan backend loads its functions through the renderer's loader.
PFN_vkGetInstanceProcAddr g_gipa = nullptr;
VkInstance g_instance = VK_NULL_HANDLE;
PFN_vkVoidFunction load(const char* name, void*) { return g_gipa(g_instance, name); }

void check(VkResult r) {
    if (r < 0) std::fprintf(stderr, "qilin_run: settings menu: Vulkan error %d\n", int(r));
}

constexpr const char* kLanguages[] = {"Japanese", "English", "German", "French", "Spanish", "Italian", "Dutch (the game's text in English)"};
static_assert(std::size(kLanguages) == Settings::kLanguageMost + 1);

// Every display with its name as the settings keep it: SDL's, and where
// displays share one (two monitors of the same model), " (2)", " (3)" ...
// after the second's and later ones', so that each can be chosen (by its
// name alone, the first was always the one taken at the next start).
std::vector<std::pair<SDL_DisplayID, std::string>> named_displays() {
    std::vector<std::pair<SDL_DisplayID, std::string>> out;
    std::vector<std::string> plain;  // SDL's names of those so far
    int n = 0;
    if (SDL_DisplayID* ids = SDL_GetDisplays(&n)) {
        for (int i = 0; i < n; ++i) {
            const char* name = SDL_GetDisplayName(ids[i]);
            const std::string own = name ? name : "";
            const auto same = std::count(plain.begin(), plain.end(), own);
            plain.push_back(own);
            out.emplace_back(ids[i], same ? own + " (" + std::to_string(same + 1) + ")" : own);
        }
        SDL_free(ids);
    }
    return out;
}

// Whether a control of the player's is on this key.
bool key_bound(const char* name) {
    const Binding key{Binding::kKey, 0, name};
    const Controls& all = settings().controls;
    return std::any_of(all.begin(), all.end(), [&](const auto& list) { return std::find(list.begin(), list.end(), key) != list.end(); });
}

uint32_t lowest_bit(uint32_t v) { return v & (~v + 1); }

// Escape, or a controller's B (its "back"), in a question the menu asks: ImGui closes an ordinary
// popup on either itself, but never a modal one, so a player with a controller could only answer.
// B is the south button on a Nintendo-layout pad (follow_pad_layout).
bool cancel_pressed() {
    const ImGuiKey back = ImGui::GetIO().ConfigNavSwapGamepadButtons ? ImGuiKey_GamepadFaceDown : ImGuiKey_GamepadFaceRight;
    return ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(back, false);
}

// The menu's choose and back buttons as the pad last pressed has them: ImGui's are by position
// (south chooses, east goes back), so on a Switch Pro Controller or Joy-Cons, whose A is on the
// east, the button labelled A answered "Keep playing" and closed every question, and B chose.
// Their labels decide, as they do for the game (face_buttons).
void follow_pad_layout(SDL_JoystickID id) {
    SDL_Gamepad* pad = SDL_GetGamepadFromID(id);
    if (!pad) return;
    const auto label = [pad](SDL_GamepadButton b) {
        switch (SDL_GetGamepadButtonLabel(pad, b)) {
        case SDL_GAMEPAD_BUTTON_LABEL_A: return FaceLabel::a;
        case SDL_GAMEPAD_BUTTON_LABEL_B: return FaceLabel::b;
        case SDL_GAMEPAD_BUTTON_LABEL_X: return FaceLabel::x;
        case SDL_GAMEPAD_BUTTON_LABEL_Y: return FaceLabel::y;
        case SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN: return FaceLabel::unknown;
        default: return FaceLabel::other;
        }
    };
    ImGui::GetIO().ConfigNavSwapGamepadButtons = confirm_on_east({label(SDL_GAMEPAD_BUTTON_SOUTH), label(SDL_GAMEPAD_BUTTON_EAST),
                                                                  label(SDL_GAMEPAD_BUTTON_WEST), label(SDL_GAMEPAD_BUTTON_NORTH)});
}

// iPadOS and Android: the menu, the hint and the frame times keep to the
// screen's safe area (the rounded corners, the home indicator's strip, a
// camera's cut-out); the picture uses the whole screen. After each NewFrame,
// which sets the viewport's work area.
void keep_to_safe_area([[maybe_unused]] SDL_Window* w) {
#if defined(QILIN_MENU_HANDHELD)
    SDL_Rect r{};
    if (!SDL_GetWindowSafeArea(w, &r) || r.w <= 0 || r.h <= 0) return;
    ImGuiViewport* vp = ImGui::GetMainViewport();
    vp->WorkPos = ImVec2(vp->Pos.x + float(r.x), vp->Pos.y + float(r.y));
    vp->WorkSize = ImVec2(float(r.w), float(r.h));
#endif
}

// A question over the menu, its words no wider than what is free (after it, end_question).
bool begin_question(const char* name) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    return ImGui::begin_question(name, vp->WorkPos, vp->WorkSize);
}

// The mouse and the pad's navigation are the control's while one is being set.
void menu_navigation(bool on) {
    ImGuiIO& io = ImGui::GetIO();
    if (on) io.ConfigFlags = (io.ConfigFlags | ImGuiConfigFlags_NavEnableGamepad) & ~ImGuiConfigFlags_NoMouse;
    else io.ConfigFlags = (io.ConfigFlags & ~ImGuiConfigFlags_NavEnableGamepad) | ImGuiConfigFlags_NoMouse;
}

// The menu's scale: 1.25x, as the other recomps have it, times the display's own.
float menu_scale(SDL_Window* window) {
    float dpi = SDL_GetWindowDisplayScale(window);
    // ImGui's framebuffer scale already accounts for physical pixels per window coordinate.
    const float density = SDL_GetWindowPixelDensity(window);
    if (std::isfinite(density) && density > 0.0f) dpi /= density;
    if (!std::isfinite(dpi) || dpi <= 0.0f) dpi = 1.0f;
#if defined(QILIN_IOS)
    dpi = std::max(1.0f, dpi);
#endif
    // The player's own size on top (a TV across the room, a small high-density screen).
    return dpi * float(std::clamp(settings().menu_scale, Settings::kMenuScaleLeast, Settings::kMenuScaleMost)) / 100.0f;
}
// The style at that scale, made again from the start (ScaleAllSizes multiplies what is there).
void scale_style(float dpi) {
    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    style.ScaleAllSizes(1.25f * dpi);
    style.FontScaleMain = 1.25f;
    style.FontScaleDpi = dpi;
    ImGui::GetStyle() = style;
}
// Again when the window has moved to a display with another scale (the menu's own Display
// choice, a drag), or its display's scale was changed: the menu was left at the first one's.
void follow_scale(SDL_Window* window, float& dpi) {
    if (const float now = menu_scale(window); now != dpi) dpi = now, scale_style(now);
}

// A binding as the menu shows it, a key as the keyboard's layout labels it: the settings keep SDL's
// name for the key's place, a US keyboard's label for it (the same place on any layout), so the
// key labelled A on a French keyboard is "Q" and Z on a German one "Y". The layout's label is
// shown where the menu's font has it (Latin-1), else SDL's name.
std::string input_label(const Binding& b) {
    if (b.kind != Binding::kKey) return binding_label(b);
    const SDL_Scancode place = SDL_GetScancodeFromName(b.key.c_str());
    const char* label = place == SDL_SCANCODE_UNKNOWN ? nullptr : SDL_GetKeyName(SDL_GetKeyFromScancode(place, SDL_KMOD_NONE, false));
    // A key the settings file names that SDL doesn't know (a typing slip, another program's
    // name for it) presses nothing (host.cpp's rebuild_controls): said on it, where it showed
    // as if it worked.
    if (place == SDL_SCANCODE_UNKNOWN) return binding_label(b) + " (no such key: does nothing)";
    if (!label || !*label) return binding_label(b);
    for (const char* at = label; *at;)
        if (SDL_StepUTF8(&at, nullptr) > 0xFF) return binding_label(b);
    return label;
}

// A key the system takes for itself as it is let go: the Windows key (Super on Linux) opens the
// Start menu or the desktop's overview, and the game's window loses the focus in the middle of
// a song at every press. Not taken for a control. (A Mac's Command key does nothing alone.)
bool system_key(SDL_Scancode code) {
#if defined(__APPLE__)
    (void)code;
    return false;
#else
    return code == SDL_SCANCODE_LGUI || code == SDL_SCANCODE_RGUI;
#endif
}

#if !defined(QILIN_IOS)  // (iPadOS: the system's own output, chosen in Control Centre)
// Whether a playback device of this name is connected now.
bool sound_device_connected(const std::string& want) {
    const auto devices = host::sound_devices();
    return std::any_of(devices.begin(), devices.end(), [&](const auto& d) { return d.second == want; });
}
#endif

}  // namespace

uint32_t chosen_display() {
    const std::string& want = settings().monitor;
    if (!want.empty()) {
        for (const auto& [id, name] : named_displays())
            if (name == want) return id;
        std::fprintf(stderr, "qilin_run: the settings' display \"%s\" isn't connected; using the main one\n", want.c_str());
    }
    return SDL_GetPrimaryDisplay();
}

Menu::Menu(SDL_Window* window) : window_(window) {
    restore_pending_ = save_restore_pending(nand_root().parent_path());
    gx::OverlayTarget t{};
    if (!gx::overlay_target(t)) {
        std::fprintf(stderr, "qilin_run: the window's images can't be drawn into: no settings menu\n");
        return;
    }
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // the settings file is the only file
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    dpi_ = menu_scale(window);
    text::choose_language(settings().menu_language);
    scale_style(dpi_);

    sdl_backend_ = ImGui_ImplSDL3_InitForVulkan(window);
    // Every controller works the menu, not only the first one SDL lists
    // (which can be a virtual pad, or a wheel's base).
    if (sdl_backend_) ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);
    if (!start_drawing(t)) return;
    ok_ = true;
    // At the first start (this one wrote the settings file), and where that file had problems: at
    // every start it lay over the picture's corner for a player who has long known it.
    hint_ = first_start() || !settings_problems().empty();
    // What reading the settings file had to say stays up longer (20 s, as
    // Mario Kart's note): it is the only place a player sees it.
    hint_until_ = SDL_GetTicks() + (settings_problems().empty() ? kHintMs : kProblemsMs);
    std::fprintf(stderr, "qilin_run: %s\n", kHint);
}

// The menu's part on the graphics device: at the start, and on a new one after a loss (graphics_back).
bool Menu::start_drawing(const gx::OverlayTarget& t) {
    g_gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(t.get_instance_proc_addr);
    g_instance = static_cast<VkInstance>(t.instance);
    if (!sdl_backend_ || !ImGui_ImplVulkan_LoadFunctions(VK_API_VERSION_1_3, load)) {
        std::fprintf(stderr, "qilin_run: the settings menu can't start (its SDL or Vulkan side)\n");
        return false;
    }
    ImGui_ImplVulkan_InitInfo ii{};
    ii.ApiVersion = VK_API_VERSION_1_3;
    ii.Instance = g_instance;
    ii.PhysicalDevice = static_cast<VkPhysicalDevice>(t.physical_device);
    ii.Device = static_cast<VkDevice>(t.device);
    ii.QueueFamily = t.queue_family;
    ii.Queue = static_cast<VkQueue>(t.queue);
    ii.PipelineCache = static_cast<VkPipelineCache>(t.pipeline_cache);  // (kept for the next start with the renderer's own)
    ii.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE;
    ii.MinImageCount = std::max(2u, t.images);
    ii.ImageCount = ii.MinImageCount;
    ii.UseDynamicRendering = true;
    VkFormat format = static_cast<VkFormat>(t.format);
    if (format != VK_FORMAT_UNDEFINED) {
        auto& rendering = ii.PipelineInfoMain.PipelineRenderingCreateInfo;
        rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachmentFormats = &format;
    }
    ii.CheckVkResultFn = check;
    vulkan_backend_ = ImGui_ImplVulkan_Init(&ii);
    if (!vulkan_backend_) {
        std::fprintf(stderr, "qilin_run: the settings menu can't start (its Vulkan side)\n");
        return false;
    }
    if (format != VK_FORMAT_UNDEFINED) gx::overlay_pipeline_made();
    gx::set_overlay([device = ii.Device, format](void* cb) mutable {
        std::lock_guard l(g_draw_lock);
        if (!g_has_draw) return;
        // Its pipeline for the window's format as it is now: a window minimised at the start had
        // none yet (no swapchain), and one made again (on another display) can have another.
        const auto now = static_cast<VkFormat>(gx::overlay_format());
        if (now == VK_FORMAT_UNDEFINED) return;
        if (now != format) {
            format = now;
            reinterpret_cast<PFN_vkDeviceWaitIdle>(load("vkDeviceWaitIdle", nullptr))(device);  // (the old pipeline out of use)
            ImGui_ImplVulkan_PipelineInfo pi{};
            pi.PipelineRenderingCreateInfo = {};
            pi.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
            pi.PipelineRenderingCreateInfo.colorAttachmentCount = 1, pi.PipelineRenderingCreateInfo.pColorAttachmentFormats = &format;
            ImGui_ImplVulkan_CreateMainPipeline(&pi);
            gx::overlay_pipeline_made();
        }
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), static_cast<VkCommandBuffer>(cb));
    });
    return true;
}

// The device lost, nothing drawing any more: what the menu had on it goes. An open menu stays open.
void Menu::graphics_gone() {
    gx::set_overlay(nullptr);
    std::lock_guard l(g_draw_lock);
    g_has_draw = false;
    if (std::exchange(vulkan_backend_, false)) ImGui_ImplVulkan_Shutdown();
}

// Everything made again: the menu too, and the player told.
void Menu::graphics_back() {
    if (!ok_) return;
    gx::OverlayTarget t{};
    if (gx::overlay_target(t) && start_drawing(t)) {
        show_banner("The graphics driver stopped and was started again. The game goes on where it was.");
        return;
    }
    std::fprintf(stderr, "qilin_run: the settings menu isn't there with the graphics device made again\n");
    ok_ = open_ = opening_ = false;
    request_pause(false);
}

Menu::~Menu() {
    gx::set_overlay(nullptr);
    if (vulkan_backend_) ImGui_ImplVulkan_Shutdown();
    if (sdl_backend_) ImGui_ImplSDL3_Shutdown();
    if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
}

void Menu::save() {
    // As the window is, where it is shown: a hidden one (QILIN_HIDDEN's scripted runs, which the
    // menu's toggles open and close) never goes full screen, and saved the player's full screen
    // setting as off.
    if (const SDL_WindowFlags flags = SDL_GetWindowFlags(window_); !(flags & SDL_WINDOW_HIDDEN) && !qilin::host::steam_game_mode())
        settings().fullscreen = (flags & SDL_WINDOW_FULLSCREEN) != 0;
    // On the settings' writer thread, as F3 and F11 are (a failure there is said by tick()): closing
    // the menu waited here for the write's flush before the game went on.
    if (!save_settings_later()) {
        // Said in the window too: a player in a read-only or full folder otherwise changes the
        // settings every time and never learns they weren't kept. (No data folder at all: the
        // banner named an empty file.)
        banner_.say(settings_path().empty()
                      ? std::string("The settings can't be kept: there is no data folder (BEATTHEBEAT_SAVE_DIR names one). They last until the game closes.")
                      : "The settings couldn't be saved to " + qilin::utf8_path(settings_path()) + ": they last until the game closes.", SDL_GetTicks(), kBannerMs);
        std::fprintf(stderr, "qilin_run: %s\n", banner_.last().c_str());
    }
}

bool Menu::handle(const SDL_Event& e) {
    if (!ok_) return false;
    if (e.type == SDL_EVENT_LOCALE_CHANGED && settings().menu_language == 0) text::choose_language(0);
    idle_cursor_.event(e);
    if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) for_controller_ = false;
    // (A resting stick's drift, a pad's gyroscope and the like are nothing done in the menu.)
    switch (e.type) {
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (std::abs(int(e.gaxis.value)) > kStickInUse) rest_.stir(SDL_GetTicks());
        break;
    case SDL_EVENT_JOYSTICK_AXIS_MOTION:
    case SDL_EVENT_JOYSTICK_UPDATE_COMPLETE:
    case SDL_EVENT_GAMEPAD_UPDATE_COMPLETE:
    case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
    case SDL_EVENT_SENSOR_UPDATE:
    case SDL_EVENT_JOYSTICK_BATTERY_UPDATED: break;
    default: rest_.stir(SDL_GetTicks()); break;
    }
    const bool lost_focus = e.type == SDL_EVENT_WINDOW_FOCUS_LOST;  // (the way to the background too: SDL queues only this of it)
    if (lost_focus) {
        menu_shortcut_.clear();
        preview_input_.clear();
    }
    const bool sync_backend = e.type == SDL_EVENT_MOUSE_BUTTON_UP || e.type == SDL_EVENT_WINDOW_MOUSE_ENTER ||
                              e.type == SDL_EVENT_WINDOW_MOUSE_LEAVE || e.type == SDL_EVENT_WINDOW_FOCUS_GAINED ||
                              e.type == SDL_EVENT_WINDOW_FOCUS_LOST;
    if (sync_backend) ImGui_ImplSDL3_ProcessEvent(&e);
    if (e.type == SDL_EVENT_GAMEPAD_REMOVED || e.type == SDL_EVENT_GAMEPAD_REMAPPED)
        menu_shortcut_.remove(e.gdevice.which);
    if (e.type == SDL_EVENT_GAMEPAD_REMOVED && settings().pause_on_disconnect && std::exchange(going_on_at_, 0)) focus_next_ = true;  // (no count into a song without it)

    if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) follow_pad_layout(e.gbutton.which);
    bool pad_shortcut = false;
    if ((e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP) &&
        (e.gbutton.button == SDL_GAMEPAD_BUTTON_BACK || e.gbutton.button == SDL_GAMEPAD_BUTTON_START)) {
        pad_shortcut = menu_shortcut_.button(e.gbutton.which, e.gbutton.button == SDL_GAMEPAD_BUTTON_START,
                                             e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN, open_,
                                             !peek_ && !preview_input_.waiting() && capture_ < 0 && !wait_release_ && !pads_tested_);
    }
    if (capture_ >= 0 && lost_focus) {
        capture_ = -1;
        wait_release_ = true;
        note_ = "Binding cancelled: the window lost focus.";
    }
    const auto preview_event = preview_input_.update(e, peek_);
    if (preview_event.reveal) {
        peek_ = false;
        auto& io = ImGui::GetIO();
        io.ClearEventsQueue();
        io.ClearInputKeys();
        io.ClearInputMouse();
    }
    if (preview_event.consume) return true;
    // Setting a control: the key pressed (controller buttons and clicks are read in tick).
    if (capture_ >= 0 && e.type == SDL_EVENT_KEY_DOWN) {
        if (!capture_ready()) return true;
        if (!e.key.repeat) {
            const char* name = SDL_GetScancodeName(e.key.scancode);
            if (e.key.scancode == SDL_SCANCODE_ESCAPE) {
                capture_ = -1, wait_release_ = true, note_ = "Cancelled: unchanged.";
            } else if (name && *name && system_key(e.key.scancode)) {
                note_ = std::string(name) + " is the system's (letting it go opens its menu, and the game loses the window): press another.";
            } else if (name && *name && !key_reserved(name)) {
                bind(capture_, Binding::kKey, 0, name);
            } else if (name && *name) {
                // Said while still waiting, so the countdown doesn't end with "Nothing was pressed".
                note_ = std::string(name) + " is kept for the program (the menu, frame times, a capture, full screen): press another.";
            } else {
                note_ = "That key has no name the settings can keep: press another.";
            }
        }
        return true;
    }
    // The timing test's presses, at the moment the system has them: not at the next picture.
    if (timing_ && open_) {
        const bool key = (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) && e.key.scancode != SDL_SCANCODE_ESCAPE &&
                         !(e.key.scancode >= SDL_SCANCODE_F1 && e.key.scancode <= SDL_SCANCODE_F12) && !(e.key.mod & SDL_KMOD_ALT);
        if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || (key && e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat)) beat_.judge().press(int64_t(e.common.timestamp));
        if (key) return true;
    }
    const bool shown = open_ || opening_;
    switch (e.type) {
    case SDL_EVENT_KEY_DOWN:
        if (e.key.key == SDLK_F11 || ((e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) && (e.key.mod & SDL_KMOD_ALT)))
            return false;  // full screen: the host's
        // Give an active editor or popup the first chance to handle Escape.
        if (e.key.key == SDLK_ESCAPE && open_ &&
            (ImGui::GetIO().WantTextInput || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))) break;
        if (!e.key.repeat && (e.key.key == SDLK_F1 || e.key.key == SDLK_ESCAPE)) {
            toggle();
            return true;
        }
        if (!e.key.repeat && e.key.key == SDLK_F3) {  // the frame times, kept in the settings
            settings().performance_overlay = !settings().performance_overlay;
            // Written on a thread of its own: the file's flush held up the main thread's input in
            // the middle of a song (a failure is said at the next tick, settings_save_failed).
            if (!open_) save_settings_later();
            return true;
        }
        // A screenshot, unless the player has F12 as a control.
        if (!e.key.repeat && e.key.key == SDLK_F12 && !key_bound("F12")) {
            request_screenshot();
            return true;
        }
        if (!e.key.repeat && e.key.key == SDLK_F9) {  // a capture of the next frames, for a report
            request_capture();
            return true;
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
        if (capture_ >= 0) break;
        // Back and Start together (alone they're the remote's - and +);
        // with the menu open, Start alone closes it too.
        if (pad_shortcut) {
            toggle();
            return true;
        }
        break;
    }
    default: break;
    }
    // ImGui's SDL side opens the controllers it reads at a controller's coming or going only: one
    // plugged in (or in again) while the menu was closed couldn't work it.
    // (A key held since before the menu or a question came up only repeats: ImGui would take that for a new press, and
    // answer. It makes its own repeats of the keys it has seen pressed.)
    const bool repeated = e.type == SDL_EVENT_KEY_DOWN && e.key.repeat;
    if (!repeated && !sync_backend && (open_ || e.type == SDL_EVENT_GAMEPAD_ADDED || e.type == SDL_EVENT_GAMEPAD_REMOVED))
        ImGui_ImplSDL3_ProcessEvent(&e);
    if (!shown) return false;
    switch (e.type) {  // the game doesn't see input while the menu is up
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
    case SDL_EVENT_TEXT_INPUT:
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: return true;
    default: return false;
    }
}

void Menu::toggle() {
    if (std::exchange(going_on_at_, 0)) {  // in the count down: back to the menu
        focus_next_ = true;
        return;
    }
    if (open_ || opening_) {
        close();
        return;
    }
    opening_ = true;
    opening_since_ = SDL_GetTicks();
    request_pause(true);  // the game parks at the end of its frame; tick() opens then
}

void Menu::close() {
    if (open_) {
        save();
        gx::apply_display_settings();  // the game is still parked: the renderer is ours
        host::audio_settings_changed();  // and the sound: its device, buffer or exclusive mode, now
    }
    if (open_) ImGui::SetWindowFocus(nullptr);
    beat_.stop();  // (before the game goes on: from here the sound is its thread's again)
    if (!counts_down()) closed();
}

bool Menu::counts_down() {
    // In the middle of a song the music came back with the press that closed the menu, and the next beats were lost.
    // The menu stays open for the count, without its window: what is pressed meanwhile isn't the game's.
    if (!open_ || !settings().count_down) return false;
    going_on_at_ = SDL_GetTicks() + 1000 * uint64_t(settings().count_down);
    peek_ = timing_ = testing_ = pads_tested_ = end_test_ = false;
    return true;
}

void Menu::closed() {
    going_on_at_ = 0;
    open_ = opening_ = peek_ = timing_ = testing_ = pads_tested_ = end_test_ = false;
    preview_input_.clear();
    capture_ = -1;
    wait_release_ = false;
    menu_navigation(true);
    {
        std::lock_guard l(g_draw_lock);
        g_has_draw = false;
    }
    request_pause(false);
}

// An input pressed while setting `control`: it presses that control now,
// and is taken from any other it pressed.
bool Menu::capture_ready() {
    if (SDL_GetTicks() < capture_until_) return true;
    capture_ = -1;
    wait_release_ = true;
    note_ = "Nothing was pressed: unchanged.";
    return false;
}

void Menu::bind(int control, unsigned kind, uint32_t pad, const std::string& key) {
    Binding b;
    b.kind = Binding::Kind(kind), b.pad = pad, b.key = key;
    Controls& all = settings().controls;
    note_.clear();
    for (unsigned c = 0; c < kControlCount; ++c) {
        if (!std::erase(all[c], b)) continue;
        if (int(c) != control) note_ = input_label(b) + " moved here from " + control_label(Control(c)) + ".";
    }
    all[control].push_back(b);
    // A controller's Back and Start together open this menu, whatever they're bound to: bound to
    // two buttons a song presses together (A and B), that press paused the song.
    if (b.kind == Binding::kPad && (b.pad == kPadBack || b.pad == kPadStart))
        note_ += std::string(note_.empty() ? "" : " ") + "Back and Start pressed together open this menu, mid-song too.";
    host::controls_changed();
    capture_ = -1;
    wait_release_ = true;
}

// Something in the open menu goes on without an event to say so: it is drawn at the screen's rate (menu_rest.hpp).
bool Menu::in_use() const {
    if (going_on_at_ || testing_ || pads_tested_ || capture_ >= 0 || wait_release_ || peek_ || preview_input_.waiting() || frames_wanted_ || shot_since_ || shot_asked_ ||
        close_asked_ || quit_ || focus_next_ || host::pad_bits_held() != 0 || ImGui::IsAnyItemActive() || ImGui::IsAnyMouseDown())
        return true;
    // (A stick held over moves on through the page, and sends no more events.)
    bool over = false;
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    for (int i = 0; i < n && !over; ++i)
        if (SDL_Gamepad* pad = SDL_GetGamepadFromID(ids[i]))
            for (const SDL_GamepadAxis axis : {SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY})
                over |= std::abs(int(SDL_GetGamepadAxis(pad, axis))) > kStickInUse;
    SDL_free(ids);
    return over;
}

void Menu::tick() {
    if (!ok_) return;
    gx::time_gpu(true);  // (two time stamps a frame: for the frame times, and to see when the card can't keep up)
    idle_cursor_.update(window_);
    // SDL's ImGui backend shows the cursor again at every NewFrame: not while it is hidden for resting.
    if (idle_cursor_.hidden()) ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    else ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    if (settings_save_failed()) {  // an F3 or F11 written in the background (save_settings_later)
        banner_.say("The settings couldn't be saved to " + qilin::utf8_path(settings_path()) + ": they last until the game closes.", SDL_GetTicks(), kBannerMs);
    }
    if (std::string note = qilin::saves::unread_saves().take_note(); !note.empty()) show_banner(std::move(note));  // a save another program holds
    for (std::string& note : qilin::host::file_writes().take_notes()) {  // an F9 capture written (or not) on the file thread
        banner_.say(std::move(note), SDL_GetTicks(), kBannerMs);
    }
    // The game parks at the end of a frame: in a long load that can take a while, and nothing
    // showed that F1 or Esc was taken (a second press, to try again, cancelled it). Said after a
    // moment, on the picture the game still shows.
    if (opening_ && !game_parked() && SDL_GetTicks() - opening_since_ >= kOpeningNoteMs) {
        banner_.say(kOpeningNote, SDL_GetTicks(), 250);
    }
    if (opening_ && game_parked()) {
        banner_.unsay(kOpeningNote);  // (the note above, done with)
        opening_ = false, open_ = was_in_use_ = true, hint_ = false;
        rest_.stir(SDL_GetTicks());
        focus_next_ = true;  // (see draw: the window is focused at each visit's first frame)
        ImGui::GetIO().ClearEventsQueue();
        ImGui::GetIO().ClearInputKeys();
        ImGui::GetIO().ClearInputMouse();
    }
    if (open_ && capture_ >= 0 && capture_ready()) {
        // A controller's button or a click pressed since it began sets the control.
        const uint32_t held = host::pad_bits_held();
        const uint32_t fresh = held & ~capture_held_;
        capture_held_ &= held;  // let go, a button counts again
        if (fresh) {
            const uint32_t bit = lowest_bit(fresh);
            if (bit & kMouseBits) bind(capture_, Binding::kMouse, bit == kPadClick ? 0 : bit, {});
            else bind(capture_, Binding::kPad, bit, {});
        }
    }
    // The mouse and the pad's navigation come back once the press that set a control is let go:
    // what was held before it began (a wheel's pedal at rest, a stick drifting past half way)
    // isn't waited for. Waiting for nothing at all to be held, such an input kept the mouse and
    // the controller out of the menu until it closed.
    if (wait_release_) {
        const uint32_t held = host::pad_bits_held();
        capture_held_ &= held;
        if ((held & ~capture_held_) == 0) {
            menu_navigation(true);
            wait_release_ = false;
        }
    }
    if (frames_wanted_) capture_tick();
    if (shot_since_) screenshot_tick();
    if (open_ && going_on_at_ && SDL_GetTicks() >= going_on_at_) return closed();
    if (open_ && !rest_.draw(SDL_GetTicks(), in_use())) return;  // (nothing changes: the picture on the screen stays)
    if (open_) {
        // The test over: the controllers work the menu again once its buttons are let go (one stuck: after a second).
        if (testing_) pads_tested_ = true, test_over_ = 0;
        else if (pads_tested_ && test_over_ == 0) test_over_ = SDL_GetTicks();
        if (pads_tested_ && test_over_ && (host::pad_bits_held() == 0 || SDL_GetTicks() - test_over_ >= 1000)) pads_tested_ = false, test_over_ = 0;
        testing_ = timing_ = false;  // (its page says so again)
        {
            std::lock_guard l(g_draw_lock);
            follow_scale(window_, dpi_);
            qilin::text::name_buttons();
            ImGui_ImplVulkan_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            if (!((SDL_GetWindowFlags(window_) & SDL_WINDOW_INPUT_FOCUS)) || peek_ || preview_input_.waiting() || pads_tested_)
                ImGui::GetIO().BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
            ImGui::NewFrame();
            keep_to_safe_area(window_);
            if (going_on_at_) build_count();
            else if (!peek_) draw_menu();
            if (peek_ && settings().performance_overlay) build_frame_times();
            ImGui::Render();
            g_has_draw = true;
        }
        if (!timing_) beat_.stop();  // (its page left, or the test closed)
        if (std::exchange(shot_asked_, false)) request_screenshot();
        if (close_asked_ || quit_) {
            close_asked_ = false;
            if (quit_) save();
            else close();
            return;
        }
        gx::present_paused();
        return;
    }
    if (hint_ && SDL_GetTicks() >= hint_until_) hint_ = false;
    const bool banner = banner_.any(SDL_GetTicks());
    const ScreenTouch* const touch = host::screen_touch();
    std::lock_guard l(g_draw_lock);
    if (!hint_ && !banner && !touch && !settings().performance_overlay) {
        g_has_draw = false;
        return;
    }
    follow_scale(window_, dpi_);
    qilin::text::name_buttons();
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    if (!((SDL_GetWindowFlags(window_) & SDL_WINDOW_INPUT_FOCUS)) || peek_ || preview_input_.waiting())
        ImGui::GetIO().BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
    ImGui::NewFrame();
    keep_to_safe_area(window_);
    if (touch) build_touch(*touch);
    if (hint_ || banner) build_hint();
    if (settings().performance_overlay) build_frame_times();
    ImGui::Render();
    g_has_draw = true;
}

bool Menu::busy() const {
    return (open_ && !rest_.resting(SDL_GetTicks())) || opening_ || (!open_ && (hint_ || settings().performance_overlay || banner_.any(SDL_GetTicks()))) || frames_wanted_ || shot_since_;
}

// F9's pictures kept as read back: the PNG is made on the file thread with the archive (capture.hpp's
// CaptureFrames); encoding it here held up this thread's input and menu for each picture.
static void keep_capture_picture(qilin::host::CaptureFrames& frames, gx::Picture& picture) {
    if (frames.add(std::move(picture.rgba), picture.width, picture.height) == qilin::host::CaptureFrames::Kept::first_encoded)
        std::fprintf(stderr, "qilin_run: F9: the pictures are large: the rest are made into PNGs as they are taken (%zu MB kept raw)\n",
                     frames.raw_bytes() >> 20);
}

// F9: the next frames the game shows (read back with them by the renderer);
// with the menu open, the paused picture.
void Menu::request_capture() {
    if (frames_wanted_ || shot_since_) return;  // (an F12 on its way uses the same readback)
    frames_wanted_ = kCaptureFrames, frames_.clear();
    capture_seen_frames_ = gx::frames_shown();
    capture_seen_ms_ = capture_started_ms_ = SDL_GetTicks();
    if (!open_) gx::capture_frames(kCaptureFrames);
}

void Menu::show_banner(std::string text) {
    std::fprintf(stderr, "qilin_run: %s\n", text.c_str());
    const uint64_t ms = std::max<uint64_t>(kBannerMs, text.size() * 60);  // (a long one: the time to read it)
    banner_.say(std::move(text), SDL_GetTicks(), ms);
}

// F12: the next picture the game shows (with the menu open, the one it is paused on), at the size it
// is drawn, as a PNG in screenshots/ in the data folder.
void Menu::request_screenshot() {
    if (frames_wanted_ || shot_since_) return;
    if (game_data_dir().empty()) return show_banner("The screenshot can't be saved: this game has no data folder (BEATTHEBEAT_SAVE_DIR names one).");
    if (gx::Picture p; open_) {
        if (gx::read_shown_picture(p)) save_screenshot(std::move(p.rgba), p.width, p.height);
        else show_banner("No picture to take a screenshot of yet.");
        return;
    }
    shot_since_ = std::max<uint64_t>(SDL_GetTicks(), 1);
    gx::capture_frames(1);
}

void Menu::screenshot_tick() {
    const bool late = SDL_GetTicks() - shot_since_ >= kCaptureIdleMs;  // (the game shows nothing new: the picture as it is)
    std::vector<gx::Picture> ready = gx::take_captured(late);
    if (gx::Picture p; ready.empty() && late && gx::read_shown_picture(p)) ready.push_back(std::move(p));
    if (ready.empty() && !late) return;
    shot_since_ = 0;
    if (ready.empty()) show_banner("No picture to take a screenshot of yet.");
    else save_screenshot(std::move(ready.front().rgba), ready.front().width, ready.front().height);
}

// Named for the moment ("Beat the Beat 2026-12-24 18-04-05.png", with " (2)" and on for more in one
// second), made and written on the file thread, which says where it is (tick takes its notes).
void Menu::save_screenshot(std::vector<uint8_t> rgba, uint32_t width, uint32_t height) {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    const bool known = localtime_s(&local, &now) == 0;
#else
    const bool known = localtime_r(&now, &local) != nullptr;
#endif
    char stamp[32] = "unknown time";
    if (known) std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H-%M-%S", &local);
    qilin::host::file_writes().post([dir = game_data_dir() / "screenshots", name = std::string("Beat the Beat ") + stamp, rgba = std::move(rgba), width,
                                     height]() -> std::string {
        const std::vector<uint8_t> png = qilin::host::png_rgb(rgba, width, height);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        std::string said = "The screenshot couldn't be written to " + qilin::utf8_path(dir) + (ec ? ": " + ec.message() : std::string(" (is the drive full?)"));
        for (unsigned n = 1; n <= 99 && !png.empty(); ++n) {
            const std::filesystem::path file = dir / (name + (n > 1 ? " (" + std::to_string(n) + ")" : std::string()) + ".png");
            if (std::filesystem::exists(file, ec)) continue;
            if (qilin::host::write_new_capture(file, [&](std::FILE* out) { return std::fwrite(png.data(), 1, png.size(), out) == png.size(); }))
                said = "Screenshot: " + qilin::utf8_path(file);
            break;
        }
        std::fprintf(stderr, "qilin_run: %s\n", said.c_str());
        return said;
    });
}

void Menu::capture_tick() {
    const auto append_picture = [this](gx::Picture& p) { keep_capture_picture(frames_, p); };
    const auto append_ready = [&](std::vector<gx::Picture> ready) {
        for (gx::Picture& p : ready) {
            if (frames_.size() >= frames_wanted_) break;
            append_picture(p);
        }
    };
    append_ready(gx::take_captured());
    if (frames_.size() >= frames_wanted_) {
        finish_capture();
        return;
    }
    const uint64_t now = SDL_GetTicks(), shown = gx::frames_shown();
    if (shown != capture_seen_frames_) capture_seen_frames_ = shown, capture_seen_ms_ = now;
    // Finish even when the renderer keeps presenting but some readbacks were dropped.
    const bool stalled = now - capture_seen_ms_ >= kCaptureIdleMs;
    const bool expired = now - capture_started_ms_ >= kCaptureDeadlineMs;
    if (!open_ && !stalled && !expired) return;
    gx::Picture p;
    const bool got = frames_.empty() && gx::read_shown_picture(p);
    if (frames_.empty() && !got && !open_ && !expired) return;
    capture_stuck_ = !open_ && stalled;
    if (capture_stuck_)
        std::fprintf(stderr, "qilin_run: F9: no new frame for a second: finishing the capture\n");
    // Stop and collect pictures completed since the first drain under the same lock.
    append_ready(gx::take_captured(true));
    if (got && frames_.empty()) append_picture(p);
    finish_capture();
    capture_stuck_ = false;
}

// captures/capture-<date>-<time>.tar in the data folder: the pictures, the
// log so far, the settings, and what the program knows of the machine (from
// Mario Kart: Double Dash!!'s and Ridge Racer 7's).
void Menu::finish_pending_capture() {
    if (!frames_wanted_) return;
    for (auto& picture : gx::take_captured(true)) {
        if (frames_.size() >= frames_wanted_) break;
        keep_capture_picture(frames_, picture);
    }
    finish_capture(true);
}

void Menu::finish_capture(bool exiting) {
    frames_wanted_ = 0;
    std::fflush(nullptr);  // the log, as far as it has got
    if (game_data_dir().empty()) {
        // No data folder (no LOCALAPPDATA or HOME): not "captures" in whatever folder the game
        // was started from, which may not be writable or the player's.
        frames_.clear();
        banner_.say("The capture can't be written: this game has no data folder (BEATTHEBEAT_SAVE_DIR names one).", SDL_GetTicks(), kBannerMs);
        std::fprintf(stderr, "qilin_run: %s\n", banner_.last().c_str());
        return;
    }
    // What only this thread knows is gathered here; the archive (megabytes, flushed to the disc) is
    // written on the file thread (file_worker.hpp) as the game goes on: this thread's input and menu
    // waited for it. Its banner comes back through the worker's notes (tick).
    std::string info = std::string(g_build ? g_build : "Beat the Beat: Rhythm Paradise QilinRecomp " QILIN_VERSION) + "\n";  // (run.cpp's)
    info += "graphics device: " + gx::gpu_in_use() + "\n";
    info += "internal resolution: " + std::to_string(gx::internal_scale()) + "x\n";
    const gx::FrameTimeSummary ft = gx::frame_time_summary();
    char line[192];
    std::snprintf(line, sizeof line, "frame times: %.1f fps (%.2f ms), 1%% low %.1f, 0.1%% low %.1f, worst %.1f ms over %u frames\n", ft.fps,
                  ft.average_ms, ft.low1_fps, ft.low01_fps, ft.worst_ms, unsigned(ft.frames));
    info += line;
    info += "frames captured: " + std::to_string(frames_.size()) +
            (exiting ? " (capture ended when the game closed)\n"
             : open_ ?  " (capture ended while settings paused the game)\n"
             : capture_stuck_ ? " (the game stopped drawing before capture completed)\n"
                              : "\n");
    info += "frames shown so far: " + std::to_string(gx::frames_shown()) + "\n";
    qilin::host::file_writes().post([dir = game_data_dir() / "captures", frames = std::exchange(frames_, {}), ini = settings_text(settings()),
                                     log_path = log_to_file(), text = std::move(info)]() mutable -> std::string {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const std::string folder_problem = ec ? ec.message() : std::string();
        const std::string name = qilin::host::capture_archive_name();
        const std::filesystem::path file = dir / (name + ".tar");
        const std::vector<std::vector<uint8_t>> pngs = frames.take_pngs();
        qilin::host::TarWriter tar(file);
        for (size_t i = 0; i < pngs.size(); ++i)
            tar.add(name + "/frame_" + std::to_string(i + 1) + ".png", pngs[i].data(), pngs[i].size());
        tar.add_text(name + "/beatthebeat.ini", ini);
        // This run's log (machine.cpp), if it has one (not with QILIN_LOG=console).
        if (!log_path.empty()) tar.add_text_file(name + "/qilin_run.log", qilin::native_path(log_path));
        tar.add_text(name + "/info.txt", text);
        const bool ok = tar.close();
        // (Why, where it is known: the folder that couldn't be made says its reason.)
        std::string banner = ok ? "Captured for a report: " + qilin::utf8_path(file)
                                : "The capture couldn't be written to " + qilin::utf8_path(file) +
                                      (folder_problem.empty() ? std::string(" (is the drive full?)") : ": " + folder_problem);
        std::fprintf(stderr, "qilin_run: %s\n", banner.c_str());
        return banner;
    });
}

// The seconds left before the game goes on, large, in the middle.
void Menu::build_count() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetWorkCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.6f);
    ImGui::Begin("##count", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoSavedSettings);
    const uint64_t now = SDL_GetTicks();
    ::ImGui::PushFont(nullptr, ::ImGui::GetStyle().FontSizeBase * 4);
    ::ImGui::Text("%u", unsigned(going_on_at_ > now ? (going_on_at_ - now + 999) / 1000 : 0));
    ::ImGui::PopFont();
    ImGui::End();
}

void Menu::build_hint() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float pad = 12.0f;
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + pad, vp->WorkPos.y + vp->WorkSize.y - pad), ImGuiCond_Always, ImVec2(0, 1));
    ImGui::SetNextWindowBgAlpha(0.6f);
    ImGui::Begin("##hint", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PushTextWrapPos(std::max(ImGui::GetFontSize() * 8, vp->WorkSize.x - 48));  // (a long banner, in a small window)
    const char* const note = banner_.note(SDL_GetTicks());
    if (*note) ImGui::TextUnformatted(note);
    if (*banner_.paused()) ImGui::TextUnformatted(banner_.paused());
    else if (!*note) ImGui::TextUnformatted(kHint);
    // The settings file's problems for the hint's time only: under every later banner (an F9
    // capture's name, a failed save) they came back, the whole list again each time.
    if (hint_)
        for (const std::string& line : settings_problems()) ImGui::TextUnformatted(line.c_str());
    ImGui::PopTextWrapPos();
    ImGui::End();
}

// The Wii Remote's buttons on a touch screen (screen_touch.hpp), under everything else here.
void Menu::build_touch(const ScreenTouch& touch) {
    ImDrawList* const draw = ::ImGui::GetBackgroundDrawList();
    const auto white = [](int alpha) { return IM_COL32(255, 255, 255, alpha); };
    for (const ScreenTouch::Button& b : touch.buttons()) {
        const bool held = touch.pressed(b);
        const ImVec2 middle(b.x, b.y);
        draw->AddCircleFilled(middle, b.r, IM_COL32(20, 20, 24, held ? 170 : 90), 48);
        draw->AddCircle(middle, b.r, white(held ? 230 : 130), 48, std::max(1.5f, b.r * 0.04f));
        if (b.kind == ScreenTouch::Kind::cross) {
            const uint16_t way = touch.cross();
            const struct { uint16_t code; float x, y; } kWays[] = {{kButtonUp, 0, -1}, {kButtonDown, 0, 1}, {kButtonLeft, -1, 0}, {kButtonRight, 1, 0}};
            for (const auto& w : kWays) {
                const ImVec2 tip(b.x + w.x * b.r * 0.82f, b.y + w.y * b.r * 0.82f), foot(b.x + w.x * b.r * 0.48f, b.y + w.y * b.r * 0.48f);
                const float side = b.r * 0.2f;
                draw->AddTriangleFilled(tip, ImVec2(foot.x - w.y * side, foot.y + w.x * side), ImVec2(foot.x + w.y * side, foot.y - w.x * side), white((way & w.code) ? 240 : 140));
            }
            continue;
        }
        const std::string word = qilin::text::say(b.label);
        float size = b.r * 0.9f;
        if (const float wide = ::ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, word.c_str()).x; wide > 1.6f * b.r) size *= 1.6f * b.r / wide;
        const ImVec2 box = ::ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, word.c_str());
        draw->AddText(::ImGui::GetFont(), size, ImVec2(b.x - box.x / 2, b.y - box.y / 2), white(held ? 255 : 190), word.c_str());
    }
}

// F3: how evenly frames reach the screen, in the corner chosen. The lows are the frame
// rates of the slowest 1% and 0.1% of frames over the last 20 s.
void Menu::build_frame_times() {
    const gx::FrameTimeSummary s = gx::frame_time_summary();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const bool right = (settings().overlay_corner & 1) != 0, foot = (settings().overlay_corner & 2) != 0;
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + (right ? vp->WorkSize.x - 8.0f : 8.0f), vp->WorkPos.y + (foot ? vp->WorkSize.y - 8.0f : 8.0f)),
                            ImGuiCond_Always, ImVec2(right ? 1.0f : 0.0f, foot ? 1.0f : 0.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::Begin("##frame times", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
    if (settings().overlay_rate_only) {
        ::ImGui::Text("%.0f fps", s.fps);
        ImGui::End();
        return;
    }
    if (s.frames == 0) {
        ImGui::TextUnformatted("frame times: waiting for frames");
    } else {
        ::ImGui::Text("%.1f fps  %.2f ms", s.fps, s.average_ms);
        ImGui::Text("1%% low %.1f  0.1%% low %.1f", s.low1_fps, s.low01_fps);
        ImGui::Text("worst %.1f ms", s.worst_ms);
        // The game draws a frame a field, as on the Wii: 60 a second, or 50
        // with the console at PAL 50 Hz; a faster display shows each one more
        // than once, with less wait before it's seen.
        const double hz = host::display_hz();
        const double game_hz = console().sixty_hz() ? 60.0 : 50.0;
        if (hz > 0) {
            const double k = hz / game_hz;
            if (settings().variable_refresh) ImGui::Text("display up to %.0f Hz: variable refresh", hz);
            else if (std::fabs(k - std::round(k)) * game_hz > 0.3)
                ImGui::Text("display %.1f Hz: not a multiple of %.0f (uneven)", hz, game_hz);
            else if (std::round(k) >= 2) ImGui::Text("display %.0f Hz: each frame shown %d times", hz, int(std::round(k)));
            else ImGui::Text("display %.0f Hz", hz);
        }
        const std::vector<float> recent = gx::recent_frame_times(240);
        // What to do about a low rate: the card's time for a frame, and which of the three it waits for (the last 4 s or so).
        const double gpu = gx::gpu_frame_ms();
        if (gpu > 0) ImGui::Text("graphics card: %.1f ms a frame", gpu);
        double lately = 0;
        for (const float ms : recent) lately += double(ms);
        const double rate = recent.size() >= 60 && lately > 0 ? 1000.0 * double(recent.size()) / lately : 0;
        switch (frame_holder(rate, game_hz, settings().vsync && !settings().variable_refresh ? hz : 0, gpu)) {
        case FrameHolder::display: ImGui::TextUnformatted("held back by the display's refresh rate"); break;
        case FrameHolder::graphics: ImGui::TextUnformatted("held back by the graphics card: lower the internal resolution"); break;
        case FrameHolder::processor: ImGui::TextUnformatted("held back by the processor, not the graphics card"); break;
        case FrameHolder::none: break;
        }
        ImGui::PlotLines("##ft", recent.data(), int(recent.size()), 0, nullptr, 0.0f, 50.0f, ImVec2(240.0f, 48.0f));
    }
    if (const double slack = gx::vblank_slack_ms(); slack > 0) ImGui::Text("presented %.1f ms before the vblank", slack);
    // The queue and the device's buffer after it: what a beat is heard late by, before the
    // system's own mixer (the queue alone read as the whole lag).
    if (const double device = host::audio_device_ms(); device > 0)
        ImGui::Text("sound: %.1f ms (%.1f queued + %.1f device buffer)", host::audio_queued_ms() + device,
                    host::audio_queued_ms(), device);
    else
        ImGui::Text("sound: %.1f ms queued", host::audio_queued_ms());
    if (const auto gaps = stats().audio_underruns; gaps > 0) ImGui::Text("gaps in the sound: %u", unsigned(gaps));
    ImGui::End();
}

void Menu::draw_menu() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::SetNextWindowBgAlpha(0.88f);
    // close() clears ImGui's focus, and ImGui focuses a window by itself only when it is new or missed a frame:
    // with no frames between visits the window would open unfocused, and a controller or the keyboard can't move in it
    // (ToyCommander issue 11). So it is focused at the first frame of every visit.
    if (std::exchange(focus_next_, false)) {
        ImGui::SetNextWindowFocus();
        ImGui::SetNavCursorVisible(true);  // (the first press of a controller's A or Enter counts: a hidden highlight takes none)
    }
    ImGui::Begin("Settings", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::TextUnformatted("Beat the Beat: Rhythm Paradise - settings (the game is paused)");
    // Close and Quit, top right on every page.
    const ImGuiStyle& st = ImGui::GetStyle();
    const float buttons = ImGui::CalcTextSize(kCloseLabel).x + ImGui::CalcTextSize("Quit the game").x +
                          4 * st.FramePadding.x + st.ItemSpacing.x;
    const float available = ImGui::GetContentRegionAvail().x;
    const float offset = available - buttons;
    if (offset >= ImGui::GetItemRectMax().x - ImGui::GetCursorScreenPos().x + st.ItemSpacing.x)
        ImGui::SameLine(ImGui::GetCursorPosX() + offset);
    if (ImGui::Button(kCloseLabel)) close_asked_ = true;  // tick() closes it, outside the draw lock
    if (available >= buttons) ImGui::SameLine();
    // Asked first: the button is one step of the d-pad from Close, and the game, a song half
    // played and anything not yet saved went at once on a slip.
    if (ImGui::Button("Quit the game")) ImGui::OpenPopup("Quit the game?");
    if (begin_question("Quit the game?")) {
        ImGui::TextUnformatted("Quit Beat the Beat? Progress the game hasn't saved yet is lost.");
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();  // Keep playing is the one chosen
        // (A modal popup takes no "cancel" by itself: Escape, and a controller's B, are said here.)
        if (ImGui::Button("Keep playing") || cancel_pressed()) ImGui::CloseCurrentPopup();
        ImGui::SameLine();
        if (ImGui::Button("Quit")) {
            quit_ = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::end_question();
    }
    ImGui::Separator();
    // A controller's shoulder buttons (LB, RB), or Ctrl+Page Up and Page Down, turn the page: the
    // tabs were reached only by moving up past everything on a long page (the Display page is
    // several screens on a small one), then across. Not while a question is asked, a control is
    // being set or an item is in use (a held shoulder button tunes a slider's speed).
    constexpr int kPages = 4;
    int turn = -1;
    if (!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) && !ImGui::IsAnyItemActive() && capture_ < 0) {
        const bool ctrl = ImGui::GetIO().KeyCtrl;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || (ctrl && ImGui::IsKeyPressed(ImGuiKey_PageUp, false)))
            turn = (page_ + kPages - 1) % kPages;
        else if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || (ctrl && ImGui::IsKeyPressed(ImGuiKey_PageDown, false)))
            turn = (page_ + 1) % kPages;
    }
    if (ImGui::BeginTabBar("pages")) {
        const auto flags = [turn](int page) { return turn == page ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None; };
        if (ImGui::BeginTabItem("Controls", nullptr, flags(0))) {
            page_ = 0;
            controls_page();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Display", nullptr, flags(1))) {
            page_ = 1;
            display_page();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Sound", nullptr, flags(2))) {
            page_ = 2;
            sound_page();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Game", nullptr, flags(3))) {
            page_ = 3;
            game_page();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    if (const char* const note = banner_.note(SDL_GetTicks()); *note) ImGui::TextWrapped("%s", note);
    // A controller's B goes back: out of the menu, from a page with nothing open (it did nothing there). ImGui has
    // closed a list or let go of a slider on the same press by now, so what the last picture had counts.
    const bool in_use = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) || ImGui::IsAnyItemActive() || capture_ >= 0 || wait_release_ ||
                        testing_ || pads_tested_ || timing_;
    if (!std::exchange(was_in_use_, in_use) && !in_use && (ImGui::GetIO().BackendFlags & ImGuiBackendFlags_HasGamepad) && cancel_pressed())
        close_asked_ = true;
    ImGui::End();
}

// What each controller sends, as it is read: for a stick that drifts, a button that doesn't work, a low battery.
void Menu::test_controllers(const uint32_t* ids, int count) {
    testing_ = true;
    bool ending = false;
    ImGui::TextDisabled("Hold B (or Circle) for a second to end the test.");
    for (int i = 0; i < count; ++i) {
        SDL_Gamepad* const pad = SDL_GetGamepadFromID(ids[i]);
        if (!pad) continue;
        const char* const name = SDL_GetGamepadName(pad);
        ImGui::PushID(int(ids[i]));
        ::ImGui::TextWrapped("%s", name ? name : "?");
        int percent = -1;
        switch (SDL_GetGamepadPowerInfo(pad, &percent)) {
        case SDL_POWERSTATE_ON_BATTERY:
            if (percent >= 0) ImGui::Text("Battery: %d%%", percent);
            break;
        case SDL_POWERSTATE_CHARGING:
            if (percent >= 0) ImGui::Text("Battery: %d%%, charging", percent);
            break;
        case SDL_POWERSTATE_CHARGED: ImGui::TextUnformatted("Battery: full"); break;
        default: break;  // (a cable's pad, or one that doesn't say)
        }
        const auto axis = [pad](SDL_GamepadAxis a) { return std::clamp(float(SDL_GetGamepadAxis(pad, a)) / 32767.0f, -1.0f, 1.0f); };
        ImGui::Text("Left stick: %.2f, %.2f", axis(SDL_GAMEPAD_AXIS_LEFTX), axis(SDL_GAMEPAD_AXIS_LEFTY));
        ImGui::Text("Right stick: %.2f, %.2f", axis(SDL_GAMEPAD_AXIS_RIGHTX), axis(SDL_GAMEPAD_AXIS_RIGHTY));
        ImGui::Text("Triggers: %.2f, %.2f", axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER), axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
        std::string held;
        const uint32_t pressed = host::pad_bits_of(ids[i]);
        for (uint32_t bits = pressed; bits; bits &= bits - 1)
            held += (held.empty() ? "" : ", ") + qilin::text::say(binding_label({Binding::kPad, lowest_bit(bits), {}}));
        ending |= (pressed & kPadB) != 0;
        ImGui::Text("Buttons held: %s", held.empty() ? "-" : held.c_str());
        ImGui::PopID();
    }
    if (!ending) test_end_since_ = 0;
    else if (test_end_since_ == 0) test_end_since_ = SDL_GetTicks();
    else if (SDL_GetTicks() - test_end_since_ >= 1000) end_test_ = true, test_end_since_ = 0;
}

void Menu::controls_page() {
    Settings& s = settings();
    ImGui::SeparatorText("Controllers");
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
#if defined(QILIN_IOS)
    if (n == 0) ImGui::TextDisabled("None connected. The game needs a controller (or a keyboard): a tap on the screen only presses A.");
#elif defined(QILIN_MENU_HANDHELD)
    if (n == 0) ImGui::TextDisabled("None connected: the buttons on the screen play the Wii Remote (unless the start screen turned them off).");
#else
    if (n == 0) ImGui::TextDisabled("None connected: the keyboard and mouse play the Wii Remote.");
#endif
    // Which Wii Remote each plays (each takes one at its first press): with two controllers, or a
    // virtual pad beside the real one, nothing said which was player one's.
    for (int i = 0; i < n; ++i) {
        const char* name = SDL_GetGamepadNameForID(ids[i]);
        if (const int channel = host::controller_channel(ids[i]); channel >= 0)
            ImGui::BulletText("%s: Wii Remote %d", name ? name : "A controller", channel + 1);
        else
            ImGui::BulletText("%s: no Wii Remote yet (its first button press takes a free one)", name ? name : "A controller");
        // (Two of one model read the same in this list.)
        ImGui::SameLine();
        ImGui::PushID(int(ids[i]));
        if (ImGui::SmallButton("Which one is it?")) host::rumble_one(ids[i]);
        ImGui::PopID();
    }
    if (std::exchange(end_test_, false)) ImGui::SetNextItemOpen(false);
    if (n > 0 && ImGui::TreeNode("Test the controllers")) {
        test_controllers(ids, n);
        ImGui::TreePop();
    }
    SDL_free(ids);
    // (Two players who sat down the other way round, a pad lying about that took the first one: only unplugging helped.)
    if (n > 0) {
        if (ImGui::Button("Choose again who plays which")) host::choose_controllers_again();
        ImGui::SameLine();
        ImGui::TextDisabled("(back in the game, each controller's next press takes the lowest free Wii Remote)");
        int pull = int(s.trigger_point);
        if (ImGui::SliderInt("Triggers press at", &pull, 10, 90, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s.trigger_point = uint32_t(pull);
        ImGui::TextDisabled("Lower: a trigger counts sooner, after a shorter pull.");
    }
    if (n == 0) {
        static std::vector<std::string> refused;  // (looked for every 3 s, not at each frame)
        static uint64_t next_look = 0;
        if (const uint64_t now = SDL_GetTicks(); now >= next_look) next_look = now + 3000, refused = host::refused_pads();
        for (const std::string& name : refused)
            ImGui::TextWrapped("%s: connected, but this account may not read it. Install the steam-devices package (or its udev rules), then "
                               "connect the controller again.", name.c_str());
    }
    // Dual Play with the keyboard and one controller: the keyboard on Wii Remote 2 (settings.hpp's
    // keyboard_remote; controllers pressed afterwards take Wii Remote 1, 3 and 4).
    int keyboard = int(s.keyboard_remote);
    ImGui::TextUnformatted("The keyboard and mouse play");
    ImGui::SameLine();
    ImGui::RadioButton("Wii Remote 1", &keyboard, 1);
    ImGui::SameLine();
    ImGui::RadioButton("Wii Remote 2 (Dual Play with one controller)", &keyboard, 2);
    s.keyboard_remote = uint32_t(keyboard);
#if !defined(QILIN_MENU_HANDHELD)
    ImGui::Checkbox("The number pad plays the other Wii Remote (two players on one keyboard)", &s.second_keyboard);
    if (s.second_keyboard) ImGui::TextDisabled("5 or Enter: A. 0: B. 8, 4, 6 and 2: the D-pad. + and -: + and -. 1: 1. 3: 2. The point: Home.");
#endif
    ImGui::Checkbox("Rumble", &s.rumble);
    if (s.rumble) {
        int strength = int(s.rumble_strength);
        if (ImGui::SliderInt("Rumble strength", &strength, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s.rumble_strength = uint32_t(strength);
        ImGui::BeginDisabled(n == 0);
        if (ImGui::Button("Try the rumble")) host::try_rumble();
        ImGui::EndDisabled();
    }

#if !defined(QILIN_ANDROID)
    int touch_screens = 0;
    SDL_free(SDL_GetTouchDevices(&touch_screens));
    if (touch_screens > 0 || s.touch_controls) {
        ImGui::Checkbox("The Wii Remote's buttons on the touch screen", &s.touch_controls);
        ImGui::TextDisabled("(while no controller is connected; a tap beside them is the mouse's click)");
    }
#endif
#if defined(QILIN_ANDROID)
    ImGui::Checkbox("The phone itself rumbles while no controller plays", &s.phone_rumble);
#endif
    ImGui::Checkbox("Open this menu when a playing controller is disconnected", &s.pause_on_disconnect);

    ImGui::SeparatorText("The Wii Remote's buttons (held upright)");
    if (ImGui::BeginTable("bindings", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Button", ImGuiTableColumnFlags_WidthStretch, 0.22f);
        ImGui::TableSetupColumn("Pressed by (click one to remove it)", ImGuiTableColumnFlags_WidthStretch, 0.63f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.15f);
        ImGui::TableHeadersRow();
        for (unsigned c = 0; c < kControlCount; ++c) {
            ImGui::PushID(int(c));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(control_label(Control(c)));
            ImGui::TableNextColumn();
            if (capture_ == int(c)) {
                const uint64_t now = SDL_GetTicks();
                const uint64_t left = capture_until_ > now ? (capture_until_ - now + 999) / 1000 : 0;
                ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "Press a key, a controller button or click... (Esc: cancel, %u s)",
                                   unsigned(left));
            } else {
                auto& list = s.controls[c];
                if (list.empty()) ImGui::TextDisabled("unused");
                for (size_t i = 0; i < list.size(); ++i) {
                    ImGui::PushID(int(i));
                    if (i) ImGui::SameLine();
                    if (ImGui::SmallButton(input_label(list[i]).c_str())) {
                        list.erase(list.begin() + std::ptrdiff_t(i));
                        host::controls_changed();
                        note_.clear();
                        ImGui::PopID();
                        break;
                    }
                    ImGui::PopID();
                }
            }
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(capture_ >= 0);
            if (ImGui::SmallButton("Add")) {
                capture_ = int(c);
                capture_until_ = SDL_GetTicks() + kCaptureMs;
                capture_held_ = host::pad_bits_held();
                note_.clear();
                menu_navigation(false);  // the mouse and the pad's navigation are the control's to take until it's set
            }
            // (One control put right again cost all the others, set by hand.)
            if (const Controls usual = default_controls(); s.controls[c] != usual[c] && ImGui::SmallButton("Default")) {
                for (const Binding& input : usual[c])
                    for (unsigned other = 0; other < kControlCount; ++other) std::erase(s.controls[other], input);
                s.controls[c] = usual[c];
                host::controls_changed();
                note_.clear();
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (!note_.empty()) ImGui::TextUnformatted(note_.c_str());
    // Asked first: every binding set by hand goes at once, a step of the d-pad from the table.
    if (ImGui::Button("Back to the defaults")) ImGui::OpenPopup("Back to the default controls?");
    if (begin_question("Back to the default controls?")) {
        ImGui::TextUnformatted("Every control goes back to its default: the inputs you added or removed are lost.");
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();  // Keep mine is the one chosen
        if (ImGui::Button("Keep mine") || cancel_pressed()) ImGui::CloseCurrentPopup();
        ImGui::SameLine();
        if (ImGui::Button("Use the defaults")) {
            s.controls = default_controls();
            host::controls_changed();
            note_ = "The controls are the defaults again.";
            ImGui::CloseCurrentPopup();
        }
        ImGui::end_question();
    }
#if defined(QILIN_IOS)
    ImGui::TextDisabled("An input added to one button moves there from another. A tap on the screen counts as the mouse's click.");
    ImGui::TextDisabled("Controller: Back + Start (a keyboard: F1 or Esc): this menu, LB and RB its pages. A keyboard's F3: frame times.");
#elif defined(QILIN_MENU_HANDHELD)
    ImGui::TextDisabled("An input added to one button moves there from another. The buttons on the screen are the app's own, not set here.");
    ImGui::TextDisabled("Settings at the top right, or a controller's Back + Start (a keyboard: F1 or Esc): this menu, LB and RB its pages.");
#else
    ImGui::TextDisabled("An input added to one button moves there from another. Escape, F1, F3, F9 and F11 are kept for the program.");
    ImGui::TextDisabled("F1 or Esc (controller: Back + Start): this menu. F3: frame times. F9: capture frames for a report. F11 or Alt+Enter: full screen. F12: a screenshot (unless a button above has it).");
    ImGui::TextDisabled("The pages: a controller's LB and RB, or Ctrl+Page Up and Page Down.");
#endif
}

// The player's own colours (picture_colours.hpp), on the picture alone: the menu keeps its own.
void Menu::colours() {
    Settings& s = settings();
    const auto percent = [](const char* label, uint32_t& value, int least, int most) {
        int v = int(value);
        if (ImGui::SliderInt(label, &v, least, most, "%d%%", ImGuiSliderFlags_AlwaysClamp)) value = uint32_t(v);
    };
    percent("Brightness", s.brightness, 50, 150);
    percent("Contrast", s.contrast, 50, 150);
    percent("Gamma", s.gamma, 50, 200);
    percent("Saturation", s.saturation, 0, 200);
    static constexpr const char* kAids[] = {"Off", "Weak red (protan)", "Weak green (deutan)", "Weak blue (tritan)"};
    int aid = std::clamp(int(s.colour_aid), 0, 3);
    if (ImGui::Combo("Colour-blind aid", &aid, kAids, 4)) s.colour_aid = ColourAid(aid);
    if (s.colour_aid != ColourAid::none) percent("Strength of the aid", s.colour_aid_strength, 0, 100);
    if (ImGui::Button("The game's own colours")) {
        s.brightness = s.contrast = s.gamma = s.saturation = s.colour_aid_strength = 100;
        s.colour_aid = ColourAid::none;
    }
}

void Menu::display_page() {
    Settings& s = settings();
    bool original = bool(s.enhanced_display);
    if (ImGui::Checkbox("Original", &original)) set_original_display(s, original);
    // Original sets only the picture's enhancements: those are shown greyed, and the window,
    // refresh, sound and device settings stay at hand (the whole page went).
    if (original) ImGui::TextWrapped("Resume the game to compare. Untick Original to use your display settings.");
#if !defined(QILIN_MENU_HANDHELD)  // iPadOS and Android: the whole screen, always, on the one display
    ImGui::SeparatorText("Window");
    const bool game_mode = qilin::host::steam_game_mode();  // (the box is the desktop's there: a window would be blurred)
    bool full = game_mode ? settings().fullscreen : (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
    if (ImGui::Checkbox("Full screen (F11 or Alt+Enter)", &full)) {
        // As F11's: kept only if it happened, and a refusal said (the box ticked and the setting
        // saved full screen while the window stayed as it was, with no word of why).
        if (game_mode || SDL_SetWindowFullscreen(window_, full)) {
            s.fullscreen = full;
        } else {
            banner_.say(std::string("Full screen couldn't be switched: ") + SDL_GetError(), SDL_GetTicks(), kBannerMs);
            std::fprintf(stderr, "qilin_run: %s\n", banner_.last().c_str());
        }
    }
    {
        const std::string current = s.monitor.empty() ? "The main display" : s.monitor;
        const auto displays = named_displays();
        if (ImGui::BeginCombo("Display", current.c_str())) {
            if (ImGui::Selectable("The main display", s.monitor.empty())) {
                s.monitor.clear();
                host::place_window(SDL_GetPrimaryDisplay());
            }
            int i = 0;
            for (const auto& [id, name] : displays) {
                ImGui::PushID(i++);
                if (::ImGui::Selectable(name.c_str(), name == s.monitor)) {
                    s.monitor = name;
                    host::place_window(id);
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        // The settings' display unplugged (a laptop away from its monitor): named above as if the
        // window were on it.
        if (!s.monitor.empty() &&
            std::none_of(displays.begin(), displays.end(), [&](const auto& d) { return d.second == s.monitor; }))
            ImGui::TextDisabled("Not connected: the game opens on the main display until it is.");
    }
    ImGui::Checkbox("Pause when another window has the focus", &s.pause_unfocused);
    ImGui::Checkbox("Pause when the computer sleeps", &s.pause_asleep);
#elif !defined(QILIN_IOS)  // (iPadOS holds an app out of the front by itself)
    ImGui::Checkbox("Pause when another app is in front", &s.pause_unfocused);  // (split screen, the notifications, a call's screen)
#endif

    int count = int(s.count_down);
    if (ImGui::SliderInt("Count down before the game goes on", &count, 0, 5, "%d s", ImGuiSliderFlags_AlwaysClamp)) s.count_down = uint32_t(count);
    ImGui::TextDisabled("As this menu closes: time to find the beat again. 0: at once.");

    ImGui::SeparatorText("Picture");
    ImGui::BeginDisabled(original);
    int mode = int(s.scaling);
    ImGui::RadioButton("Whole multiples (sharpest)", &mode, int(Scaling::integer));
    ImGui::SameLine();
    ImGui::RadioButton("Fit", &mode, int(Scaling::fit));
    ImGui::SameLine();
    ImGui::RadioButton("Fill the window", &mode, int(Scaling::stretch));
    s.scaling = Scaling(mode);
    ImGui::Checkbox("SMAA anti-aliasing", &s.smaa);
    ImGui::SameLine();
    ImGui::TextDisabled("(smooths jagged edges; with a higher internal resolution, smoother still)");
    ImGui::BeginDisabled(!gx::fsr_available());
    ImGui::Checkbox("AMD FSR 1 upscaling", &s.fsr);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled(!gx::fsr_available()              ? "(this graphics device has no compute shaders)"
                        : s.scaling == Scaling::integer ? "(not at whole multiples)"
                                                        : "(where the picture is shown larger than it's drawn)");
#if defined(QILIN_ANDROID) || defined(QILIN_IOS)
    ImGui::Checkbox("Rest both while the device is hot or saves its battery", &s.ease_off);
#endif
    if (s.fsr) {
        int sharp = int(s.sharpness);
        if (ImGui::SliderInt("FSR sharpness", &sharp, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s.sharpness = uint32_t(sharp);
    }
    int look = int(s.look);
    ImGui::RadioButton("Plain", &look, int(Look::plain));
    ImGui::SameLine();
    ImGui::RadioButton("CRT television", &look, int(Look::crt));
    s.look = Look(look);
    if (s.look == Look::crt) {
        int scan = int(s.scanlines), mask = int(s.mask);
        if (ImGui::SliderInt("Scanlines", &scan, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s.scanlines = uint32_t(scan);
        if (ImGui::SliderInt("Phosphor stripes", &mask, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s.mask = uint32_t(mask);
        ImGui::TextDisabled("The raster is the console's own lines: it shows best at Whole multiples, or a large window.");
    } else {
        ImGui::Checkbox("Smooth", &s.smooth);
    }
    if (ImGui::TreeNode("Colours")) {
        colours();
        ImGui::TreePop();
    }
    ImGui::EndDisabled();
    // The lock to the display and the refresh mode follow vsync at once (the check below took
    // its value after this had changed it, and so never saw a change).
    if (ImGui::Checkbox("Vsync", &s.vsync)) host::display_settings_changed();
#if defined(QILIN_MENU_HANDHELD)
    ImGui::Checkbox("Frame times", &s.performance_overlay);
#else
    ImGui::Checkbox("Frame times (F3)", &s.performance_overlay);
#endif
    if (s.performance_overlay) {
        ImGui::SameLine();
        ImGui::Checkbox("Only the frame rate", &s.overlay_rate_only);
        static constexpr const char* kCorners[] = {"Top left", "Top right", "Bottom left", "Bottom right"};
        int corner = int(std::min<unsigned>(s.overlay_corner, 3));
        if (ImGui::Combo("Their corner", &corner, kCorners, 4)) s.overlay_corner = unsigned(corner);
    }
    // (Steps, not a slider: it would grow and slip away under the pointer that drags it.)
    static constexpr uint32_t kSizes[] = {75, 100, 125, 150, 175, 200};
    static_assert(kSizes[0] == Settings::kMenuScaleLeast && kSizes[std::size(kSizes) - 1] == Settings::kMenuScaleMost);
    char size[16];
    std::snprintf(size, sizeof size, "%u%%", s.menu_scale);
    if (ImGui::BeginCombo("Menu size", size)) {
        for (const uint32_t percent : kSizes) {
            std::snprintf(size, sizeof size, "%u%%", percent);
            if (ImGui::Selectable(size, s.menu_scale == percent)) s.menu_scale = percent;
        }
        ImGui::EndCombo();
    }
    if (ImGui::Button("Look at the picture")) peek_ = true;
    ImGui::SameLine();
    ImGui::TextDisabled("(any key or button comes back)");
    // How the picture is drawn, as a new settings file has it: the window, the refresh rate, the
    // sound and the graphics device are this computer's, and stay. Asked first, as for the controls.
    ImGui::BeginDisabled(original);
    if (ImGui::Button("Picture back to the defaults")) ImGui::OpenPopup("Back to the default picture?");
    ImGui::EndDisabled();
    if (begin_question("Back to the default picture?")) {
#if defined(QILIN_MENU_HANDHELD)
        ImGui::TextUnformatted("The picture and enhancement settings go back to their defaults. The sound and the graphics device stay as they are.");
#else
        ImGui::TextUnformatted("The picture and enhancement settings go back to their defaults. The window, the refresh rate, "
                               "the sound and the graphics device stay as they are.");
#endif
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();  // Keep mine is the one chosen
        if (ImGui::Button("Keep mine") || cancel_pressed()) ImGui::CloseCurrentPopup();
        ImGui::SameLine();
        if (ImGui::Button("Use the defaults")) {
            const Settings d;
            s.scaling = d.scaling, s.smooth = d.smooth, s.smaa = d.smaa, s.fsr = d.fsr, s.sharpness = d.sharpness;
            s.look = d.look, s.scanlines = d.scanlines, s.mask = d.mask;
            s.internal_scale = d.internal_scale, s.anisotropy = d.anisotropy;
            s.brightness = d.brightness, s.contrast = d.contrast, s.gamma = d.gamma, s.saturation = d.saturation;
            s.colour_aid = d.colour_aid, s.colour_aid_strength = d.colour_aid_strength;
            s.texture_packs = d.texture_packs, s.dump_textures = d.dump_textures, s.copy_filter = d.copy_filter;
            ImGui::CloseCurrentPopup();
        }
        ImGui::end_question();
    }

#if !defined(QILIN_MENU_HANDHELD)  // iPadOS and Android: the display's own refresh, no modes to choose
    ImGui::SeparatorText("Refresh rate");
    const bool was_lock = s.lock_to_display, was_match = s.match_refresh, was_vrr = s.variable_refresh;
    ImGui::Checkbox("Variable refresh (G-Sync, FreeSync, VRR: on in the driver too)", &s.variable_refresh);
    ImGui::BeginDisabled(s.variable_refresh || !s.vsync);
    ImGui::Checkbox("Lock the game to the display's refresh", &s.lock_to_display);
    ImGui::Checkbox("Full screen at a multiple of 60 Hz (120 Hz on a 144 Hz monitor)", &s.match_refresh);
    ImGui::EndDisabled();
    if (was_lock != s.lock_to_display || was_match != s.match_refresh || was_vrr != s.variable_refresh)
        host::display_settings_changed();  // the mode and the lock follow at once
    if (!host::mode_note().empty()) ImGui::TextWrapped("%s", host::mode_note().c_str());
#endif

    ImGui::SeparatorText("Enhancements");
    ImGui::BeginDisabled(original);
    // One press for those who don't want to weigh each: what costs the graphics card something, together.
    const auto all_at_once = [&s](uint32_t resolution, uint32_t filtering, bool smaa) {
        s.internal_scale = resolution, s.anisotropy = filtering, s.smaa = smaa, s.fsr = false;
    };
    ImGui::TextUnformatted("Set in one press:");
    ImGui::SameLine();
    if (ImGui::Button("Light")) all_at_once(1, 1, false);
    ImGui::SameLine();
    if (ImGui::Button("Balanced")) all_at_once(2, 4, false);
    ImGui::SameLine();
    if (ImGui::Button("Best")) all_at_once(0, 16, true);
    ImGui::TextDisabled("Light: the console's resolution, for a weak graphics card or a battery. Best: the screen's own, with fine textures and smooth edges. All three turn FSR off.");
    int scale = int(s.internal_scale);
    char label[96];
    if (scale == 0) std::snprintf(label, sizeof label, "Auto (the screen's height: %ux now)", gx::internal_scale());
    else std::snprintf(label, sizeof label, "%dx (%dx%d)", scale, 640 * scale, 528 * scale);
    if (ImGui::SliderInt("Internal resolution", &scale, 0, 8, label, ImGuiSliderFlags_AlwaysClamp)) s.internal_scale = uint32_t(scale);
    ImGui::TextDisabled("The GPU's work grows with the square: 8x is 64 times the pixels of 1x, 4x 16 times.");
    if (const std::string note = gx::graphics_memory_note(); !note.empty()) ImGui::TextWrapped("%s", note.c_str());
    const float limit = gx::anisotropy_limit();
    ImGui::BeginDisabled(limit <= 1.0f);
    static constexpr uint32_t kAniso[] = {1, 2, 4, 8, 16};
    // As it is used: a setting above what this GPU does (from another computer, or the file)
    // filters at the GPU's most, and the label said the setting.
    if (limit > 1.0f && float(s.anisotropy) > limit)
        std::snprintf(label, sizeof label, "%ux (this GPU's most: %.0fx)", s.anisotropy, double(limit));
    else
        std::snprintf(label, sizeof label, "%ux", limit > 1.0f ? s.anisotropy : 1u);
    if (ImGui::BeginCombo("Anisotropic filtering", label)) {
        for (uint32_t a : kAniso) {
            if (float(a) > limit && a > 1) continue;
            std::snprintf(label, sizeof label, a == 1 ? "%ux (the console's)" : "%ux", a);
            if (ImGui::Selectable(label, s.anisotropy == a)) s.anisotropy = a;
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (limit <= 1.0f) ImGui::TextDisabled("This GPU has no anisotropic filtering.");
    ImGui::Checkbox("Texture packs", &s.texture_packs);
    ImGui::SameLine();
    if (ImGui::Button("Reload")) gx::reload_texture_packs();
    ImGui::SameLine();
    ImGui::Checkbox("Save the textures drawn", &s.dump_textures);
    ImGui::TextDisabled("(textures/load and textures/dump in the data folder: <hash>_<format>_<width>x<height>.png)");
    if (s.texture_packs) {
        if (const auto [found, drawn] = gx::texture_pack_count(); found)
            ImGui::TextDisabled("Pictures found there (PNG or DDS): %u, drawn so far: %u", unsigned(found), unsigned(drawn));
        else
            ImGui::TextDisabled("No pictures found there (PNG or DDS).");
    }
    ImGui::Checkbox("Copy filter (the console's deflicker)", &s.copy_filter);
    ImGui::TextDisabled("The game's own filter on the picture shown, as on the console; off: a little sharper. Effect copies keep theirs.");
    ImGui::EndDisabled();

    ImGui::SeparatorText("Graphics device");
    const std::string in_use = gx::gpu_in_use();
    const std::string chosen = s.gpu.empty() ? "The best one" : s.gpu;
    if (ImGui::BeginCombo("Device", chosen.c_str())) {
        if (ImGui::Selectable("The best one", s.gpu.empty())) s.gpu.clear();
        for (const std::string& name : gx::gpu_names())
            if (::ImGui::Selectable(name.c_str(), name == s.gpu)) s.gpu = name;
        ImGui::EndCombo();
    }
    ImGui::TextDisabled("In use: %s. A change takes effect the next time the game starts.", in_use.c_str());
    if (const std::string note = gx::gpu_note(); !note.empty()) ImGui::TextWrapped("%s", note.c_str());
    ImGui::TextDisabled("The internal resolution and filtering take effect when this menu closes.");
}

// How late a press to the beat comes, all told. The queue and the device's buffer are known (the line above it); a
// wireless link, a television's picture and sound processing and the like tell nobody, and were only to be guessed.
void Menu::test_timing() {
    timing_ = testing_ = true;  // (the controllers leave the menu alone)
    beat_.start(host::play_audio, SDL_GetTicksNS);
    ImGui::TextWrapped("Press any key or controller button to the beat you hear, a dozen times or more. Hold B (or Circle) for a second to end the test.");
    const BeatJudge::Result r = beat_.judge().result();
    if (r.presses < 4) {
        ImGui::Text("Presses: %u", r.presses);
    } else {
        ImGui::Text("Presses: %u, the last %+.0f ms from the beat", r.presses, r.last_ms);
        ImGui::Text("You press %+.0f ms from the beat (half of your presses within %.0f ms of that)", r.middle_ms, r.spread_ms);
        const double known = host::audio_queued_ms() + host::audio_device_ms(), rest = r.middle_ms - known;
        ImGui::Text("The sound's delay that is known: %.0f ms", known);
        if (rest > 80)
            ImGui::TextWrapped("The sound takes about %.0f ms more on its way to you than the system says: wireless headphones, a television's or a receiver's sound "
                               "processing. A cable or the computer's own speakers take it away.", rest);
        else if (known > 40)
            ImGui::TextWrapped("Most of it is the sound held ahead: a lower sound latency above brings it down, as long as nothing crackles.");
        else
            ImGui::TextWrapped("That is as it should be: most people press a little before or after the beat.");
    }
    uint32_t held = host::pad_bits_held();
    if (!(held & kPadB)) test_end_since_ = 0;
    else if (test_end_since_ == 0) test_end_since_ = SDL_GetTicks();
    else if (SDL_GetTicks() - test_end_since_ >= 1000) end_test_ = true, test_end_since_ = 0;
}

void Menu::sound_page() {
    Settings& s = settings();
    const host::AudioOutput output = host::audio_output();
    ImGui::SeparatorText("Sound");
    int volume = int(s.audio_volume);
    if (ImGui::SliderInt("Volume", &volume, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp)) s.audio_volume = uint32_t(volume), s.muted = false;
    ImGui::Checkbox("Sound off", &s.muted);
    ImGui::SameLine();
    ImGui::TextDisabled("(the volume is kept; a key or button of your choice does it in the game: Controls)");
    ImGui::Checkbox("One channel for both ears (mono)", &s.audio_shape.mono);
    ImGui::Checkbox("Night mode (loud moments quieter, quiet ones louder)", &s.audio_shape.night);
    ImGui::SliderInt("Balance (left, right)", &s.audio_shape.balance, -100, 100, "%d", ImGuiSliderFlags_AlwaysClamp);
    int latency = int(s.audio_latency_ms);
    if (ImGui::SliderInt("Sound latency", &latency, 5, 200, "%d ms", ImGuiSliderFlags_AlwaysClamp))
        s.audio_latency_ms = uint32_t(latency);
    if (ImGui::Button("Least delay")) {
        s.audio_latency_ms = 5;
#if !defined(QILIN_MENU_HANDHELD)
        if (!s.lock_to_display) s.lock_to_display = true, host::display_settings_changed();
#endif
    }
#if defined(QILIN_MENU_HANDHELD)
    ImGui::TextDisabled("Least delay sets the shortest sound latency.");
#else
    ImGui::TextDisabled("Least delay sets the shortest sound latency and turns the lock to the display on.");
#endif
    ImGui::TextDisabled("Lower: less lag between a press and its sound (held no lower than the device can keep up). Raise it if the sound crackles.");
    // The lag used, where the device can't be held as low as the setting (the slider said 5 ms
    // while the sound was 14 behind).
    if (output.open && output.floor_ms > int(s.audio_latency_ms))
        ImGui::TextDisabled("This sound device can't be held under %d ms: %d ms is used.", output.floor_ms, output.floor_ms);
    // What the crackling a player hears comes from, and what was done about it: only the log said so.
    if (output.cushion_ms > 0)
        ImGui::TextDisabled("The sound ran short: %d ms more are held ahead for now.", output.cushion_ms);
    if (output.gaps > 0) ImGui::TextDisabled("Gaps in the sound since the game started: %u", unsigned(output.gaps));
    if (output.open)
        ImGui::TextDisabled("sound: %.1f ms (%.1f queued + %.1f device buffer)", host::audio_queued_ms() + host::audio_device_ms(), host::audio_queued_ms(),
                            host::audio_device_ms());
    if (std::exchange(end_test_, false)) ImGui::SetNextItemOpen(false);
    if (output.open && ImGui::TreeNode("Test your timing")) {
        test_timing();
        ImGui::TreePop();
    }
#if !defined(QILIN_IOS)
    // (SDL takes the device's buffer size only as it opens the output: the output opens again as
    // the menu closes, with the short buffer under 30 ms and the device's own above.)
    if (output.open && !output.exclusive && (s.audio_latency_ms < 30) != output.short_buffer)
        ImGui::TextDisabled(s.audio_latency_ms < 30 ? "The device's short buffer is asked for as this menu closes."
                                                    : "The device's own buffer is used again as this menu closes.");
#endif
#if defined(_WIN32)
    ImGui::Checkbox("Exclusive sound: the device for the game alone, less lag", &s.exclusive_audio);
    if (output.exclusive && (!s.exclusive_audio || !s.sound_device.empty()))
        ImGui::TextDisabled("The device is let go of as this menu closes.");
    else if (s.exclusive_audio && !s.sound_device.empty())
        ImGui::TextDisabled("Exclusive sound is the system's default device's: the device chosen below is shared.");
    else if (s.exclusive_audio && !output.exclusive)
        ImGui::TextDisabled("Taken as this menu closes, unless another program has the device to itself.");
#endif
#if defined(_WIN32)
    ImGui::Checkbox("Leave out the sound driver's own effects", &s.raw_sound);
    ImGui::TextDisabled("(a laptop's \"enhancements\" can crackle as its charger comes or goes, and add delay; taken as this menu closes)");
#endif
#if !defined(QILIN_MENU_HANDHELD)
    ImGui::Checkbox("Mute when another window has the keyboard", &s.mute_unfocused);
#endif
#if !defined(QILIN_IOS)  // iPadOS: the system's own output, chosen in Control Centre
    {
        const std::string chosen = s.sound_device.empty() ? "The system's default" : s.sound_device;
        if (ImGui::BeginCombo("Sound device", chosen.c_str())) {
            if (ImGui::Selectable("The system's default", s.sound_device.empty())) s.sound_device.clear();
            for (const auto& [id, name] : host::sound_devices()) {
                ImGui::PushID(int(id));
                if (::ImGui::Selectable(name.c_str(), s.sound_device == name)) s.sound_device = name;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        // It took effect only at the next start, as the line here said: the output moves as the
        // menu closes now (host.cpp's audio_settings_changed).
        if (!s.sound_device.empty() && !sound_device_connected(s.sound_device))
            ImGui::TextDisabled("Not connected: the system's default plays, and the sound moves to it when it is plugged in.");
        else if (s.sound_device != output.device && !output.exclusive)
            ImGui::TextDisabled("The sound moves to it as this menu closes.");
        else if (s.sound_device != output.device)
            ImGui::TextDisabled("The sound moves to it as this menu closes (the exclusive device is let go of first).");
        ImGui::TextDisabled("The default follows the system's when it changes; exclusive sound is the default device's.");
    }
#endif
#if defined(QILIN_IOS)
    // Said plainly, since this is a rhythm game (host.cpp, the sound's path after the queue).
    if (const int path = host::sound_path_ms(); path > 0)
        ImGui::TextWrapped("On this device the system adds about %d ms after that (its sound buffers and the output in use). "
                           "Wired headphones or the speaker keep it lowest; wireless headphones add a tenth of a second or more.",
                           path);
#endif
    if (ImGui::Button("Sound back to the defaults")) {
        const Settings d;
        s.audio_volume = d.audio_volume, s.muted = d.muted, s.audio_shape = d.audio_shape, s.audio_latency_ms = d.audio_latency_ms;
        s.exclusive_audio = d.exclusive_audio, s.raw_sound = d.raw_sound, s.mute_unfocused = d.mute_unfocused;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(the sound device stays as it is)");
}

#if !defined(QILIN_MENU_HANDHELD)
namespace {
// The folder chosen in the system's own dialog, which answers from a thread of its own.
struct ChosenFolder {
    std::mutex lock;
    int what = 0;  // 1: to copy the save into, 2: to bring one from; 0: none
    std::filesystem::path folder;
} g_chosen_folder;
template <int What>
void SDLCALL folder_chosen(void*, const char* const* folders, int) {
    if (!folders || !folders[0]) return;  // (the player thought better of it)
    std::lock_guard l(g_chosen_folder.lock);
    g_chosen_folder.what = What, g_chosen_folder.folder = qilin::native_path(folders[0]);
}
}  // namespace

// The save to another computer and from one, without knowing where the game keeps it.
void Menu::save_carrying() {
    ImGui::TextWrapped("Another computer's save: copy this one out to a folder (a USB stick, a cloud folder), and bring it in there.");
    if (ImGui::Button("Copy the save out...")) SDL_ShowOpenFolderDialog(folder_chosen<1>, nullptr, window_, nullptr, false);
    ImGui::SameLine();
    if (ImGui::Button("Bring a save in...")) SDL_ShowOpenFolderDialog(folder_chosen<2>, nullptr, window_, nullptr, false);
    int what = 0;
    std::filesystem::path folder;
    {
        std::lock_guard l(g_chosen_folder.lock);
        what = std::exchange(g_chosen_folder.what, 0), folder = std::move(g_chosen_folder.folder);
    }
    std::string error;
    if (what == 1) {
        std::filesystem::path made;
        carry_note_ = copy_save_out(save_home(), folder, made, error) ? "The save is in " + qilin::utf8_path(made) : "The save couldn't be copied: " + error;
    } else if (what == 2) {
        carry_note_ = request_save_import(nand_root(), save_home(), folder, error) ? std::string() : "The save couldn't be brought in: " + error;
    }
    if (save_import_pending(nand_root())) {
        ImGui::TextWrapped("The save brought in is played from the game's next start. The one it has now is kept, as a previous copy.");
        if (ImGui::Button("Leave it out after all")) cancel_save_import(nand_root());
    }
    if (!carry_note_.empty()) ImGui::TextWrapped("%s", carry_note_.c_str());
}
#endif

void Menu::game_page() {
    Settings& s = settings();
    ImGui::SeparatorText("The Wii's own settings (read the next time the game starts)");
    // The languages a Wii of the game's region offers (console.hpp): a PAL
    // Wii's six (the PAL disc has English, German, French, Spanish and
    // Italian), an American Wii's English, French and Spanish.
    const ConsoleRegion& region = g_console_region;
    // Shown as the console takes it (console.hpp): a language this region's consoles don't offer
    // (German, kept from a PAL disc, with an American one) is played as the region's own, and
    // showed as German while the game spoke English.
    int lang = std::clamp(int(s.language), int(Settings::kLanguageLeast), int(Settings::kLanguageMost));
    if (!(region.languages >> lang & 1u))
        lang = std::clamp(int(region.default_language), int(Settings::kLanguageLeast), int(Settings::kLanguageMost));
    if (ImGui::BeginCombo("Language", kLanguages[lang])) {
        for (int i = Settings::kLanguageLeast; i <= Settings::kLanguageMost; ++i)
            if ((region.languages >> i & 1u) && ImGui::Selectable(kLanguages[i], i == lang)) s.language = uint8_t(i);
        ImGui::EndCombo();
    }
    text::language_list(s.menu_language);
    if (region.ntsc)
        ImGui::TextDisabled("60 Hz: this release is for NTSC consoles.");
    else
        ImGui::Checkbox("60 Hz (EuRGB60; off: PAL 50 Hz)", &s.sixty_hz);
    ImGui::Checkbox("Widescreen (16:9; off: 4:3)", &s.widescreen);
    ImGui::Checkbox("Progressive scan", &s.progressive);
    // The game plays surround as Dolby Pro Logic II (dpl2.hpp), for a
    // receiver or TV that decodes it.
    static constexpr const char* kSound[] = {"Mono", "Stereo", "Surround (Dolby Pro Logic II)"};
    int sound = std::clamp(int(s.sound_mode), 0, 2);
    if (ImGui::Combo("Sound", &sound, kSound, 3)) s.sound_mode = uint8_t(sound);
    ImGui::Checkbox("Sensor bar above the TV", &s.sensor_bar_above);
    int dpd = std::clamp(int(s.dpd_sensitivity), 1, 5);
    if (ImGui::SliderInt("Pointer sensitivity", &dpd, 1, 5, "%d", ImGuiSliderFlags_AlwaysClamp)) s.dpd_sensitivity = uint8_t(dpd);
    // Kept for the game's own screens that show them, but nothing plays or points yet: said,
    // rather than a control that looks as if it does something.
    ImGui::TextDisabled("The pointer isn't supported yet: these two only change what the game's settings read.");
    int speaker = std::clamp(int(s.speaker_volume), 0, 127);
    if (ImGui::SliderInt("Wii Remote speaker volume", &speaker, 0, 127, "%d", ImGuiSliderFlags_AlwaysClamp)) s.speaker_volume = uint8_t(speaker);
    ImGui::TextDisabled("The remote's speaker plays through the game's sound output (QILIN_REMOTE_SPEAKER=0 turns it off).");

#if !defined(QILIN_IOS)  // (iPadOS lets no app start itself again)
    // (These are read as the game starts: closing it and finding it again was the only way to see them.)
    if (ImGui::Button("Start the game again")) ImGui::OpenPopup("Start the game again?");
    ImGui::SameLine();
    ImGui::TextDisabled("(for the settings above and the graphics device)");
    if (begin_question("Start the game again?")) {
        ImGui::TextUnformatted("The game closes and starts from the beginning. Progress it hasn't saved yet is lost.");
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();  // Keep playing is the one chosen
        if (ImGui::Button("Keep playing") || cancel_pressed()) ImGui::CloseCurrentPopup();
        ImGui::SameLine();
        if (ImGui::Button("Start again")) {
            quit_ = again_ = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::end_question();
    }
#endif

    ImGui::SeparatorText("Save recovery");
    // The save as it was before each of the last changes (save_history.hpp).
    ImGui::TextWrapped("The five latest previous copies of each save are kept, and one a day for the week before them. A restore takes effect when the game starts "
                       "again: Restore and quit closes the game, and the save it has now is kept first.");
    if (!last_restore_failure().empty()) ImGui::TextWrapped("The last restore didn't take place: %s", last_restore_failure().c_str());
    if (nand_root().empty()) {
        ImGui::TextDisabled("No folder for the saves (set QILIN_NAND).");
    } else if (ImGui::TreeNode("Previous saves")) {
        if (!history_loaded_ || ImGui::Button("Refresh previous saves")) {
            save_history_ = save_backups(nand_root());
            history_loaded_ = true;
        }
        if (save_history_.empty()) ImGui::TextDisabled("No previous saves yet.");
        bool ask = false;
        for (size_t i = 0; i < save_history_.size(); ++i) {
            ImGui::PushID(int(i));
            ImGui::TextWrapped("%s", save_history_[i].label.c_str());
            ImGui::SameLine();
            // Asked first, as Quit is: it ends the game, and the save it has now stops being the one played.
            if (ImGui::Button("Restore and quit")) {
                restore_choice_ = i;
                ask = true;
            }
            ImGui::PopID();
        }
        // (Not in the list: under a save's number the question had another name than below, and never came. The button did nothing.)
        if (ask) ImGui::OpenPopup("Restore this save?");
        if (begin_question("Restore this save?")) {
            const bool listed = restore_choice_ < save_history_.size();
            ImGui::TextUnformatted("The game closes, and starts next time with this copy of the save:");
            ImGui::TextUnformatted(listed ? save_history_[restore_choice_].label.c_str() : "(no longer listed)");
            ImGui::TextUnformatted("The save it has now is kept first, as a previous copy. Progress not yet saved is lost.");
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();  // Keep playing is the one chosen
            if (ImGui::Button("Keep playing") || cancel_pressed()) ImGui::CloseCurrentPopup();
            ImGui::SameLine();
            ImGui::BeginDisabled(!listed);
            bool restore = ImGui::Button("Restore and quit");
#if !defined(QILIN_IOS)
            ImGui::SameLine();
            if (ImGui::Button("Restore and start again")) restore = again_ = true;
#endif
            if (restore) {
                if (listed && request_save_restore(nand_root(), save_history_[restore_choice_].file, restore_note_)) {
                    restore_pending_ = true;
                    quit_ = true;
                } else {
                    again_ = false;
                }
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            ImGui::end_question();
        }
        ImGui::TreePop();
    }
    if (restore_pending_) {
        ImGui::TextUnformatted("A save restore is queued for the next start.");
        if (ImGui::Button("Cancel queued restore") && cancel_save_restore(nand_root(), restore_note_))
            restore_pending_ = false;
    }
    if (!restore_note_.empty()) ImGui::TextWrapped("%s", restore_note_.c_str());
#if !defined(QILIN_MENU_HANDHELD)  // (there the system's own files app reaches the data folder, or the start screen does it)
    if (!nand_root().empty()) save_carrying();
#endif

    ImGui::SeparatorText("If the game is stuck");
    // The game is parked while the menu is open: every guest thread is still,
    // so their state can be read from here.
    if (ImGui::Button("Write a report to the log")) {
        std::fprintf(stderr, "qilin_run: a report asked for from the settings menu\n");
        report_stats();
        report_threads();
        std::fflush(stderr);
        report_note_ = "Written: what each of the game's threads waits on, and what it has read and played.";
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(for a black screen or a freeze: then quit, and send the log)");
    if (!report_note_.empty()) ImGui::TextDisabled("%s", report_note_.c_str());
    // The log this run writes: with QILIN_LOG=console (or no data folder) there is none, and the
    // file named was the run before's, or nothing.
    if (const std::string log = log_to_file(); !log.empty())
        ImGui::TextWrapped("The log: %s (the run before's: qilin_run.old.log, beside it)", log.c_str());
    else
        ImGui::TextWrapped("The log: on the console only (QILIN_LOG=console, or no data folder): nothing is written to a file.");

    ImGui::SeparatorText("About");
#if defined(QILIN_MENU_HANDHELD)
    ImGui::TextWrapped("Beat the Beat: Rhythm Paradise QilinRecomp %s: a static recompilation, the game's own code compiled for this device.",
                       QILIN_VERSION);
#else
    ImGui::TextWrapped("Beat the Beat: Rhythm Paradise QilinRecomp %s: a static recompilation, the game's own code compiled for this computer.",
                       QILIN_VERSION);
#endif
    ImGui::TextWrapped("Graphics: Vulkan. Window, sound and input: SDL3 (zlib). Menu: Dear ImGui (MIT).");
    ImGui::TextWrapped("Settings file: %s", qilin::utf8_path(settings_path()).c_str());
    ImGui::TextWrapped("Saves and the pipeline cache: %s", qilin::utf8_path(game_data_dir()).c_str());
#if !defined(QILIN_MENU_HANDHELD)
    ImGui::BeginDisabled(game_data_dir().empty());
    if (ImGui::Button("Open the data folder")) {
        const bool opened = SDL_OpenURL(folder_url(qilin::utf8_path(game_data_dir())).c_str());
        details_note_ = opened ? std::string() : std::string("The folder couldn't be opened: ") + SDL_GetError();
    }
    ImGui::SameLine();
    // (F12's, for a keyboard without it or a controller; taken by tick(), outside the draw lock.)
    if (ImGui::Button("Take a screenshot")) shot_asked_ = true;
    ImGui::EndDisabled();
    ImGui::SameLine();
#endif
    if (ImGui::Button("Copy details for a report")) {
        // The program, the computer and the settings that aren't the defaults: no names of folders or
        // of the player's own devices (changed_settings).
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window_, &w, &h);
        const std::string text = std::string(g_build ? g_build : "Beat the Beat: Rhythm Paradise QilinRecomp " QILIN_VERSION) + "\nSystem: " +
                                 SDL_GetPlatform() + ", " + std::to_string(SDL_GetNumLogicalCPUCores()) + " processor threads, " +
                                 std::to_string(SDL_GetSystemRAM()) + " MB of memory\nGraphics: " + gx::gpu_in_use() + "\nWindow: " + std::to_string(w) +
                                 "x" + std::to_string(h) + ((SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) ? ", full screen, " : ", ") +
                                 std::to_string(int(host::display_hz() + 0.5)) + " Hz\nSound: " + host::sound_report() + "\nSettings not at their defaults: " + changed_settings(s) + "\n";
        details_note_ = SDL_SetClipboardText(text.c_str()) ? "Copied: paste it into your report." : "The system refused the copy.";
    }
    if (!details_note_.empty()) ImGui::TextWrapped("%s", details_note_.c_str());
}

}  // namespace qilin::rt
