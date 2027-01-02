// GX on Vulkan 1.3 (gx_vulkan.cpp): the renderer behind GX's Sink.
// Runtime code: no std::format.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct SDL_Window;

namespace qilin::rt::gx {

// Creates the renderer on the window (on the main thread) and makes it GX's
// sink. False, with the reason on stderr, if Vulkan 1.3 or a feature the
// renderer needs is missing: there is no fallback.
// Why init_vulkan failed, for the player.
std::string init_problem();
bool init_vulkan(SDL_Window* window);

// ---- the graphics device lost while the game runs ----
// The driver stopped or reset the GPU (its fault or update, a card overheating, the PC woken from
// sleep). What is drawn from then on is dropped, and the game parks at its frame's end (pause.hpp's
// request_lost_pause). Then the main loop (host.cpp) lets go of the device, looks for a card, and has
// everything made again. All on the main thread, the game parked.
bool device_lost();
// Everything of the lost device's goes. `first`: run once nothing draws any more (the menu's part).
void let_go_device(const std::function<void()>& first);
// Whether a graphics card can be drawn with just now.
bool card_there();
// The renderer on a new device, as init_vulkan made it, with the EFB copies the game made once and
// draws from then on. False (everything let go of again): not yet, or lost again.
bool start_again();
// Tests: the next frame's end is taken for a lost device. How many EFB copies would come back with
// their pictures.
void lose_device();
size_t copies_kept();
bool has_logic_ops();  // the GPU in use has them (else they are blended)
size_t copies_held();                  // copies to textures there are
size_t images_held();                  // images of the renderer's own there are, retired ones among them
void composites_fail(bool on);         // no memory for textures put together with copies
void hold_render_thread(bool on);      // it does nothing more until let go: a slow GPU, or a window that is hidden
// The window's drawable size changed: the swapchain is remade at the next frame.
void window_resized();
// Android's window has another surface (each time it comes back), whatever the driver says of the old. From any thread.
void window_replaced();
// The system is short of memory: textures not in use go. `parked`: the game is (pause.hpp), so at once; else at its
// next frame. The main thread.
void low_memory(bool parked);
// The pipelines made since the last periodic save (every 5 s) written to pipelines.keys and
// pipelines.bin now, as the program ends (any thread; nothing if the renderer never started).
void save_pipelines_at_exit();
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
// The app is going to the background (iPadOS allows no GPU work there, and
// Android takes the window's surface away), with the game parked: what was
// handed to the render thread is submitted, and the GPU has finished it.
void wait_gpu_idle();
#endif
// The display lock is on at `speed` (host.cpp, whenever the display changes;
// 0: off): each frame's present is steered to land just before a vblank
// (Windows: the compositor's vblank times), by nudging the game's clock
// within 0.2% of that speed.
void lock_frames_to_vblank(double speed);
// The vblank lock's numbers for the run report (empty if it isn't on), and
// for the F3 readout: how long before its vblank a frame is presented (ms; 0
// without the lock).
std::string vblank_report();
double vblank_slack_ms();

// ---- the F3 readout: the time between frames shown ----
// A "low" is the frame rate of the average of the slowest 1% (or 0.1%) of
// frame times in the last 20 s: one bad frame in a thousand shows.
struct FrameTimeSummary {
    size_t frames = 0;  // in the window
    double average_ms = 0, fps = 0, low1_fps = 0, low01_fps = 0, worst_ms = 0;
};
FrameTimeSummary frame_time_summary();
std::vector<float> recent_frame_times(size_t n);  // the last n, oldest first (ms)
// The graphics card's time for a frame, about the last 16's (ms): 0 until known, or where it can't be. Measured only
// while asked for (the main thread, each pass).
void time_gpu(bool on);
double gpu_frame_ms();
// The internal resolution the frame buffer has now (settings: 0 is from the
// screen's height, worked out at start).
uint32_t internal_scale();

// ---- for the settings menu (menu.cpp) ----
// What ImGui's Vulkan backend needs to draw into the window's images
// (Vulkan handles, as void*: this header doesn't include Vulkan's). False
// if the window's images can't be drawn into: no menu then. Their format is
// VK_FORMAT_UNDEFINED (0) while there are none (a window minimised from the
// start); overlay_format says what it is at each overlay.
struct OverlayTarget {
    void *instance, *physical_device, *device, *queue;
    void* pipeline_cache;  // the renderer's: a pipeline made with it is kept for the next start (say so: overlay_pipeline_made)
    uint32_t queue_family, images, format;
    void (*get_instance_proc_addr)();  // PFN_vkGetInstanceProcAddr, as the renderer loaded it
};
bool overlay_target(OverlayTarget& t);
// Something to draw over the picture in each frame (a VkCommandBuffer
// inside a rendering pass on the window's image); empty: nothing.
void set_overlay(std::function<void(void* command_buffer)> draw);
// Inside the overlay: the format (a VkFormat) of the window's image it draws
// into. A swapchain made again (on another display) can have another.
uint32_t overlay_format();
void overlay_pipeline_made();
// While the game is parked (pause.hpp), on the main thread: a frame of the
// picture last shown with the overlay over it.
void present_paused();
// While the game is parked: the settings' internal resolution, anisotropic
// filtering and vsync take effect.
void apply_display_settings();
// What the graphics card had no memory for (an internal resolution, SMAA, FSR), for the menu;
// empty: nothing.
std::string graphics_memory_note();
// Other programs' overlays and recorders kept out of the game, before init_vulkan (the start file
// of a game that didn't start last time: run.cpp; QILIN_VULKAN_LAYERS=off asks for it itself).
void leave_out_overlays();
// The graphics driver loaded on a thread of its own from here on, while the window is made (driver_ahead.hpp): after
// the decision about other programs' layers. The renderer waits for it.
void load_driver_ahead();
// ---- F9's capture for a report (menu.cpp) ----
// A picture as RGBA8 rows, top first: the EFB's display copy, at the
// internal resolution (as QILIN_FRAME_DUMP writes them).
struct Picture {
    std::vector<uint8_t> rgba;
    uint32_t width = 0, height = 0;
};
// The next `frames` pictures the game shows are read back with their frames
// (as QILIN_FRAME_DUMP's are: looked at when the renderer next waits on that
// frame, never a stall) and kept for take_captured. 0: none more, and those
// still on their way are dropped.
void capture_frames(unsigned frames);
// With stop=true, collect completed pictures and invalidate in-flight readbacks atomically.
std::vector<Picture> take_captured(bool stop = false);
// The pictures the game has finished (its display copies), from any thread:
// a count that stops moving is a game that shows nothing new.
uint64_t frames_shown();
// The passes into the EFB so far, and the bytes of it they read and wrote back (for the render test).
struct EfbTraffic {
    uint64_t passes = 0, read = 0, written = 0;
};
EfbTraffic efb_traffic();
// The picture last shown, read back now. Main thread, with the render
// thread between commands (the game parked under the menu, or stuck) and
// the picture's image not changed by work not yet submitted: false
// otherwise, or with no picture yet.
bool read_shown_picture(Picture& out);
// The GPUs that can draw to the window, and the one in use (two alike: "X" and "X (2)").
const std::vector<std::string>& gpu_names();
std::string gpu_in_use();
// Why the settings' GPU isn't the one in use, for the menu ("": it is, or none is named).
std::string gpu_note();
// The GPU's anisotropic filtering limit (1: it has none).
float anisotropy_limit();
// FSR 1's passes can run (they're compute shaders: not on a queue without them).
bool fsr_available();
// The texture packs' load folder read again (any thread; the game's next
// frame takes it up): a pack changed while the game runs.
void reload_texture_packs();
// The pictures found there, and how many of them the game has drawn so far (any thread).
std::pair<size_t, size_t> texture_pack_count();

// A fragment shader's SPIR-V (`words`) with the depth test, and its write, before the shader runs
// (the EarlyFragmentTests execution mode, put after the module's first OpExecutionMode): GX with
// GXSetZCompLoc(GX_TRUE) tests and updates depth before texturing, so a pixel the alpha compare
// then drops has still written its depth. Empty if the module has no execution mode to follow.
inline std::vector<uint32_t> spirv_with_early_fragment_tests(const uint32_t* words, size_t count) {
    constexpr uint32_t kOpExecutionMode = 16, kEarlyFragmentTests = 9;
    std::vector<uint32_t> out(words, words + count);
    for (size_t i = 5; i < out.size();) {  // (after the five-word header)
        const uint32_t op = out[i] & 0xFFFFu, n = out[i] >> 16;
        if (n == 0 || n > out.size() - i) break;
        if (op == kOpExecutionMode && n >= 3) {
            const uint32_t mode[3] = {3u << 16 | kOpExecutionMode, out[i + 1], kEarlyFragmentTests};
            out.insert(out.begin() + std::ptrdiff_t(i + n), mode, mode + 3);
            return out;
        }
        i += n;
    }
    return {};
}

}  // namespace qilin::rt::gx
