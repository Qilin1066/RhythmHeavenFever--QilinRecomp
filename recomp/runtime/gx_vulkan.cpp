// GX on Vulkan 1.3 (gx_vulkan.hpp): the Sink GX's natives draw through.
//
// GX's transform unit (matrices, projection, lighting, texture coordinate
// generation) runs on the CPU, per vertex, on GX's own state: the game draws
// a few thousand vertices a frame. The GPU gets clip-space vertices with
// their two colours and eight texture coordinates; one fragment shader
// interprets the TEV stages (shaders/gx.frag). The embedded frame buffer
// (EFB) is an offscreen 640x528 image; a display copy is drawn into its XFB
// (one image for each of the game's frame buffers, with the copy's filter and
// gamma), and the one VIFlush names (black after VISetBlack) is blitted to the
// window, keeping the console's aspect, and presented;
// SMAA and AMD FSR 1 (settings: smaa, fsr) on the way, if asked.
//
// Not supported yet, each stopping with a message when a draw needs it:
// logic ops other than copy on a GPU without Vulkan's logic ops,
// Z textures, depth or YUV copies to textures. Values GX doesn't define stop
// too. APPROX
// (marked where they are): the TEV's rounding and konst fractions, CMPR's
// in-between colours, edge LOD and anisotropy, line and point texture
// offsets, fog's fixed-point steps, destination alpha
// with blending, the EFB's pixel format (always RGBA8 underneath: the formats
// without alpha read it as 255, but colour isn't cut to RGB565's or RGBA6's
// bits), and Z compared before texturing: GX
// then writes depth for pixels the alpha test rejects; here they write none.
// Runtime code: no std::format.
#include "gx_vulkan.hpp"
#include "env_flag.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#ifndef VK_NO_PROTOTYPES  // (the menu's ImGui library defines it for everything that links it)
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>
#include "driver_ahead.hpp"
#include "start_steps.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <utility>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <system_error>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "coherence.hpp"
#include "texture_packs.hpp"
#include "file_worker.hpp"
#include "fine_condition.hpp"
#include "sent_messages.hpp"
#include "gpu_rules.hpp"
#include "host_wait.hpp"
#include "pipeline_saves.hpp"
#include "pipeline_seeds.hpp"
#include "sealed_file.hpp"
#include "short_memory.hpp"
#include "console.hpp"
#include "gx.hpp"
#include "machine.hpp"
#include "native.hpp"
#include "path.hpp"
#include "phone.hpp"
#include "picture_colours.hpp"
#include "bot.hpp"
#include "pause.hpp"
#include "profile.hpp"
#include "report.hpp"
#include "settings.hpp"

#include "clear_frag.h"
#include "copy_frag.h"
#include "copy_vert.h"
#include "crt_frag.h"
#include "crt_graded_frag.h"
#include "fsr_constants.hpp"
#include "fsr_easu.h"
#include "fsr_rcas.h"
#include "present_vert.h"
#include "smaa1_frag.h"
#include "smaa1_vert.h"
#include "smaa2_frag.h"
#include "smaa2_vert.h"
#include "smaa3_frag.h"
#include "smaa3_vert.h"
#include "plain_frag.h"
#include "plain_graded_frag.h"
#include "gx_frag.h"
#include "gx_vert.h"
// gx.frag writing the pixel's depth from a Z texture (shaders/gx_ztex.frag): without it (shaders
// built before it), GXSetZTexture's textures stop the game as before.
#if __has_include("gx_ztex_frag.h")
#include "gx_ztex_frag.h"
#define QILIN_HAVE_ZTEX_SHADER 1
#endif

namespace qilin::rt::gx {

#if defined(QILIN_IOS)
PFN_vkGetInstanceProcAddr moltenvk_loader();  // moltenvk.cpp: MoltenVK is linked in
#endif

namespace {

// ---- Vulkan's functions, loaded through SDL (no Vulkan SDK needed) ----
#define QILIN_VK_GLOBAL(X) X(vkCreateInstance) X(vkEnumerateInstanceVersion)
#define QILIN_VK_INSTANCE(X)                                                                                         \
    X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceProperties2) X(vkGetPhysicalDeviceQueueFamilyProperties)       \
    X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) X(vkDestroySurfaceKHR)      \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR) X(vkGetPhysicalDeviceSurfacePresentModesKHR)                             \
    X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceFormatProperties) X(vkGetPhysicalDeviceFeatures2)     \
    X(vkCreateDevice) X(vkGetDeviceProcAddr) X(vkEnumerateDeviceExtensionProperties) X(vkDestroyInstance)
#define QILIN_VK_DEVICE(X)                                                                                           \
    X(vkGetDeviceQueue) X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR) X(vkGetSwapchainImagesKHR)                  \
    X(vkAcquireNextImageKHR) X(vkQueuePresentKHR) X(vkQueueSubmit2) X(vkDeviceWaitIdle) X(vkCreateCommandPool)        \
    X(vkAllocateCommandBuffers) X(vkFreeCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer)             \
    X(vkResetCommandBuffer)                                                                                     \
    X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) X(vkCreateSemaphore) X(vkDestroySemaphore)                 \
    X(vkCreateImage) X(vkDestroyImage) X(vkCreateImageView) X(vkDestroyImageView) X(vkGetImageMemoryRequirements)   \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkBindImageMemory) X(vkCreateBuffer) X(vkGetBufferMemoryRequirements)     \
    X(vkBindBufferMemory) X(vkMapMemory) X(vkCreateSampler) X(vkCreateDescriptorSetLayout)                          \
    X(vkCreatePipelineLayout) X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreateGraphicsPipelines) X(vkCreateDescriptorPool) \
    X(vkResetDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCmdPipelineBarrier2)         \
    X(vkCmdBeginRendering) X(vkCmdEndRendering) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets)                     \
    X(vkCmdBindVertexBuffers) X(vkCmdDraw) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdSetCullMode)               \
    X(vkCmdSetFrontFace) X(vkCmdSetDepthTestEnable) X(vkCmdSetDepthWriteEnable) X(vkCmdSetDepthCompareOp)           \
    X(vkCmdBlitImage) X(vkCmdCopyBufferToImage) X(vkCmdClearAttachments) X(vkCmdClearColorImage) X(vkCmdPushConstants)    \
    X(vkCmdClearDepthStencilImage) X(vkDestroyBuffer) X(vkCmdCopyImage) X(vkDestroySampler) X(vkCreateQueryPool) X(vkCmdResetQueryPool)                    \
    X(vkCmdWriteTimestamp2) X(vkGetQueryPoolResults) X(vkCreatePipelineCache) X(vkGetPipelineCacheData)              \
    X(vkDestroyDevice) X(vkCmdCopyImageToBuffer) X(vkDestroyPipeline) X(vkCreateComputePipelines) X(vkCmdDispatch) \
    X(vkDestroyCommandPool) X(vkDestroyDescriptorPool) X(vkDestroyDescriptorSetLayout) X(vkDestroyPipelineLayout)    \
    X(vkDestroyPipelineCache) X(vkDestroyQueryPool)

PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
PFN_vkGetDeviceFaultInfoEXT vkGetDeviceFaultInfoEXT = nullptr;  // (null: the driver doesn't offer it)
#define QILIN_VK_DECLARE(f) PFN_##f f = nullptr;
QILIN_VK_GLOBAL(QILIN_VK_DECLARE)
QILIN_VK_INSTANCE(QILIN_VK_DECLARE)
QILIN_VK_DEVICE(QILIN_VK_DECLARE)
#undef QILIN_VK_DECLARE

// A Vulkan structure, zeroed, with its type.
template <class T>
T vk_struct(VkStructureType type) {
    T v{};
    v.sType = type;
    return v;
}

// A Vulkan result by its name (Mario Kart's and Punch-Out's result_name):
// "failed (-4)" told a player nothing.
const char* result_name(VkResult r) {
    switch (r) {
    case VK_NOT_READY: return "VK_NOT_READY";
    case VK_TIMEOUT: return "VK_TIMEOUT";
    case VK_INCOMPLETE: return "VK_INCOMPLETE";
    case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
    case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
    case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
    case VK_ERROR_FRAGMENTED_POOL: return "VK_ERROR_FRAGMENTED_POOL";
    case VK_ERROR_OUT_OF_POOL_MEMORY: return "VK_ERROR_OUT_OF_POOL_MEMORY";
    case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR: return "VK_ERROR_NATIVE_WINDOW_IN_USE_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
    case VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT: return "VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT";
    default: return "an unknown result";
    }
}

// The graphics device lost (VK_ERROR_DEVICE_LOST): the driver stopped or reset the GPU. A Stop where
// nothing takes it (the start). While the game runs what draws takes it (on_card and the render
// thread): what is drawn from there on goes undrawn, the game parks at its frame's end, and the main
// loop has everything made again on a new device (let_go_device, start_again).
struct DeviceLost : Stop {
    DeviceLost() : Stop{Stop::Unsupported, 0, static_cast<uint32_t>(VK_ERROR_DEVICE_LOST)} {}
};
std::atomic<bool> g_lost{false};
void note_lost() {
    if (!g_lost.exchange(true)) request_lost_pause(true);
}
// What uses the device while the game runs, called from outside the renderer: a loss is noted here
// and goes no further, and nothing is done while there is no device.
template <class F>
void on_card(F&& use) {
    if (g_lost.load(std::memory_order_acquire)) return;
    try {
        use();
    } catch (const DeviceLost&) {
        note_lost();
    }
}

void say_device_fault();  // (below, with the device)
// A Vulkan failure while the game runs: nothing to fall back to, except for a lost device. Said by
// name, with what a player can do about the commonest.
void vk_check(VkResult r, const char* what) {
    if (r == VK_SUCCESS) return;
    if (r == VK_ERROR_DEVICE_LOST) {
        std::fprintf(stderr, "qilin_run: Vulkan: %s: VK_ERROR_DEVICE_LOST: the graphics driver stopped or reset the GPU (a driver crash, "
                             "timeout or update, the GPU removed, or the PC woken from sleep)\n", what);
        say_device_fault();
        throw DeviceLost();
    }
    const char* hint = r == VK_ERROR_OUT_OF_DEVICE_MEMORY || r == VK_ERROR_OUT_OF_HOST_MEMORY
                           ? ": out of memory (a lower internal resolution in the settings, F1, needs less)"
                           : "";
    std::fprintf(stderr, "qilin_run: Vulkan: %s failed with %s (%d)%s\n", what, result_name(r), static_cast<int>(r), hint);
    throw Stop{Stop::Unsupported, 0, static_cast<uint32_t>(r)};
}
// A frame's fence, waited for in one-second steps, counted (not the clock: a computer asleep part
// way through isn't the GPU's time). It was waited for without end: a driver that hangs without
// saying so left a still picture and no word of why. (Not for a renderer on the processor, llvmpipe
// or WARP: it is only slow, a busy frame at a high resolution can take it that long, and the game
// ended there. It is waited for, and said every half minute.)
bool g_software_gpu = false;  // use_device's: VK_PHYSICAL_DEVICE_TYPE_CPU
void wait_fence(VkDevice device, VkFence fence) {
    constexpr unsigned kSaid = 5, kGiveUp = 30;
    for (unsigned waited = 0;; ++waited) {
        const VkResult r = vkWaitForFences(device, 1, &fence, VK_TRUE, 1'000'000'000);
        if (r == VK_SUCCESS) {
            if (waited >= kSaid) std::fprintf(stderr, "qilin_run: Vulkan: the GPU finished the frame after %u s\n", waited);
            return;
        }
        if (r != VK_TIMEOUT) vk_check(r, "vkWaitForFences");
        if (waited + 1 == kSaid) std::fprintf(stderr, "qilin_run: Vulkan: the GPU hasn't finished a frame in %u s (still waiting)\n", kSaid);
        if (g_software_gpu) {
            if ((waited + 1) % kGiveUp == 0)
                std::fprintf(stderr, "qilin_run: Vulkan: the processor, which draws in place of a graphics card, hasn't finished a frame in %u s (still waiting)\n",
                             waited + 1);
        } else if (waited + 1 == kGiveUp) {
            std::fprintf(stderr,
                         "qilin_run: Vulkan: the GPU hasn't finished a frame in %u s: the graphics driver has hung, or another program's "
                         "Vulkan layer (an overlay or recorder: Steam's, OBS's, RivaTuner's...; the log lists them) holds the GPU. Start "
                         "the game again; if it happens again, close those programs or start the game with QILIN_VULKAN_LAYERS=off, and "
                         "update the graphics driver\n",
                         kGiveUp);
            throw Stop{Stop::Unsupported, 0, static_cast<uint32_t>(VK_TIMEOUT)};
        }
    }
}
// The frame's work given to the GPU. On Windows a submission is where a card another program has
// filled says so: what it draws with doesn't fit all at once. Nothing of it has run then, and it may
// go through once the frames before are done, or in a moment: tried again for three seconds, where
// the first refusal ended the game (Grabbed by the Ghoulies').
void queue_submit(VkDevice device, VkQueue queue, const VkSubmitInfo2& si, VkFence fence) {
    constexpr int kTries = 60, kPauseMs = 50;
    const auto ran_out = [](VkResult r) { return r == VK_ERROR_OUT_OF_DEVICE_MEMORY || r == VK_ERROR_OUT_OF_HOST_MEMORY; };
    VkResult r = vkQueueSubmit2(queue, 1, &si, fence);
    for (int k = 0; ran_out(r) && k < kTries; ++k) {
        if (k == 0) {
            // (It can be so at every frame for as long as the other program holds the card's memory.)
            static std::optional<std::chrono::steady_clock::time_point> s_said;
            if (const auto now = std::chrono::steady_clock::now(); !s_said || now - *s_said >= std::chrono::minutes(1)) {
                s_said = now;
                std::fprintf(stderr, "qilin_run: Vulkan: no memory for a frame's work just now (another program holds the graphics card's?): tried again for %d s (said once a minute)\n",
                             kTries * kPauseMs / 1000);
            }
            if (const VkResult idle = vkDeviceWaitIdle(device); !ran_out(idle)) vk_check(idle, "vkDeviceWaitIdle");
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(kPauseMs));
        }
        r = vkQueueSubmit2(queue, 1, &si, fence);
    }
    vk_check(r, "vkQueueSubmit2");
}
[[noreturn]] void unsupported(const char* what, uint32_t value) {
    std::fprintf(stderr, "qilin_run: GX: %s (%u): not drawn by the renderer yet\n", what, value);
    throw Stop{Stop::Unsupported, 0, value};
}
// State a console draws with all the same, something missing from it (nothing loaded into a map, an address outside
// memory): said once each, with what a report needs to find the draw. The game's thread's.
void goes_on(const char* what, uint32_t value, const State* s = nullptr) {
    static std::vector<const char*> said;
    if (std::find(said.begin(), said.end(), what) != said.end()) return;
    said.push_back(what);
    std::fprintf(stderr, "qilin_run: GX: %s (%u, 0x%X): the draw goes on without it", what, value, value);
    if (s)
        std::fprintf(stderr, "; %u TEV stages, %u coordinates, %u indirect stages, frame %llu", unsigned(s->num_tev_stages), unsigned(s->num_texgens),
                     unsigned(s->num_ind_stages), static_cast<unsigned long long>(frames_shown()));
    std::fprintf(stderr, " (this is said once)\n");
}

constexpr uint32_t kEfbWidth = 640, kEfbHeight = 528;
// The tallest picture a display copy writes to its XFB here: VI's PAL 50 Hz frame (574 lines, made
// from a shorter EFB by GXSetDispCopyYScale), rounded up. The XFB images, the last frame and its
// read-back are this tall.
constexpr uint32_t kXfbHeight = 576;
constexpr size_t kFrameTimeWindow = 1200;  // the F3 readout's frames: 20 s at 60 a second
constexpr VkFormat kEfbColor = VK_FORMAT_R8G8B8A8_UNORM, kEfbDepth = VK_FORMAT_D32_SFLOAT;
constexpr unsigned kFrames = 2;
// Starting sizes, per frame in flight. Measured at the title: 111 KB of
// vertices, 164 KB of uniforms, 4 MB of uploads (start-up's textures), 132
// descriptor sets; heavier scenes grow them (Ring, the pools).
constexpr VkDeviceSize kVertexBytes = 1u << 20, kUniformBytes = 1u << 20, kUploadBytes = 8u << 20;
constexpr uint32_t kSetsPerPool = 1024;

// What the vertex shader gets (shaders/gx.vert).
struct GpuVertex {
    float pos[4];
    float col0[4], col1[4];
    float tex[8][3];
};
// The fragment shader's uniform block (shaders/gx.frag), std140: what
// changes from draw to draw.
struct DrawBlock {
    int32_t regs[4][4];
    int32_t konst[4][4];
    uint32_t misc[4];  // alpha refs, destination alpha, fog colour, the Z texture's bias
    float fog_abc[4];
    float depth_range[4];
    uint32_t tcscale[8][4];  // [n][1], [n][2]: coordinate n's scale (by hand or another map's); [n][0]: its scale, [n][3]: map n's size
    int32_t indmtx[3][4];    // the indirect matrices, packed (pack_draw)
    // Fog range adjustment: the ten GXFogAdjTable factors as fractions (k at 32, 64 ... 320 pixels
    // from the centre), then the centre in EFB texels and one 32-pixel step's inverse (draw()).
    float fog_range[3][4];
};
// The fragment shader's specialisation constants (shaders/gx.frag): the
// TEV configuration, constant ids 0-86.
constexpr unsigned kSpecStages = 0, kSpecStage0 = 1, kSpecSwaps = 65, kSpecAlphaCompare = 66, kSpecFog = 67,
                   kSpecFlags = 68, kSpecIndOrder = 69, kSpecIndScale = 70, kSpecStageInd0 = 71, kSpecCount = 87;
// FLAGS' bits (bit 8 + n: coordinate n scaled by hand or by another map's size; bits 16-17: LogicBlend::help).
constexpr uint32_t kFlagDestAlpha = 1u, kFlagIndirect = 2u, kFlagFogRange = 4u;
constexpr unsigned kLogicHelpShift = 16;
// A TEV stage's indirect word (gx.frag's S0I...): bits pack_draw and indirect_draw read back.
constexpr uint32_t kIndAddPrev = 1u << 19, kIndLookup = 1u << 21, kIndHasCoord = 1u << 25, kIndActive = 1u << 31;
constexpr unsigned kIndAlphaShift = 26;  // GXIndTexAlphaSel, 2 bits: the component bump alpha comes from
struct Spec {
    std::array<uint32_t, kSpecCount> v{};
};
// A pipeline: its blending and write masks, and the TEV configuration.
struct PipelineKey {
    uint32_t blend = 0;
    Spec spec;
    bool operator==(const PipelineKey& o) const { return blend == o.blend && spec.v == o.spec.v; }
};
struct PipelineKeyHash {
    size_t operator()(const PipelineKey& k) const {
        uint64_t h = 0xCBF29CE484222325ull ^ k.blend;
        for (uint32_t w : k.spec.v) h = (h ^ w) * 0x100000001B3ull;
        return static_cast<size_t>(h);
    }
};
// The copy shader's push constants (shaders/copy.*).
// The copy pass's push constants (shaders/copy.vert and copy.frag): the source rectangle; the
// conversion, the 2x2 box, the format's bits (kQuant*) and whether it's a display copy (gamma); the
// copy filter's line weights and the gamma exponent; the rows the filter may read (the copy clamps)
// and one line's distance, at the internal resolution.
struct CopyBlock {
    float src[4];
    uint32_t mode[4];
    float filter[4];
    float rows[4];
};
enum : uint32_t { kQuantNone = 0, kQuantRgb565 = 1, kQuantRgb5A3 = 2, kQuant4 = 3 };

struct Buffer {
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    uint8_t* map = nullptr;
    VkDeviceSize size = 0;
};
// A frame's stream of one kind of data (vertices, uniforms, texture
// uploads): small to start with (memory is shared with the CPU on the
// low-end boards), spilling into extra buffers when a frame needs more, and
// replaced by one buffer of the size that frame needed when the frame slot
// comes round again. It never stops a frame for want of space. Grown for a
// burst (a scene's textures uploaded at once: tens of MB), it goes back down
// once its frames have needed under a quarter of it for a while (reset).
struct Ring {
    Buffer buf;
    std::vector<Buffer> spill;  // this frame's overflow, newest last
    VkDeviceSize used = 0, demand = 0;
    VkBufferUsageFlags usage = 0;
    VkDeviceSize base = 0;   // its starting size: never below it
    VkDeviceSize peak = 0;   // the most a frame needed since it was last sized
    unsigned quiet = 0;      // frames in a row that needed under a quarter of it
};
struct Slice {
    VkBuffer buf;
    VkDeviceSize offset;
    uint8_t* ptr;
};
struct Image {
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    void* block = nullptr;  // the shared block it is in (ImageBlock): `mem` is then null
    VkDeviceSize at = 0, bytes = 0;  // its place there
    uint32_t w = 0, h = 0, levels = 1;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};
struct Frame {
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE;
    std::vector<VkDescriptorPool> pools;  // more are added when a frame needs them
    size_t pool = 0;                      // the one sets come from now
    Ring vtx, ubo, upload;
    Buffer readback;
    uint32_t sets = 0;
    bool stamped = false;  // its command buffer writes the two GPU timestamps (QILIN_PROFILE, or the frame times on show)
    bool timed = false;    // and they were written
    // A picture read back for QILIN_FRAME_STATS/QILIN_FRAME_DUMP, looked at
    // when this frame's fence is next waited on (begin_frame): never a stall.
    bool sampled = false;
    uint32_t sample_w = 0, sample_h = 0;
    uint64_t sample_number = 0;
    // A picture for F9's capture, read back the same way (capture_frames).
    bool captured = false;
    uint32_t capture_w = 0, capture_h = 0;
    uint64_t capture_generation = 0;
};
// A decoded texture: valid while nothing was written over its bytes (or its
// TLUT's) since `validated` (coherence.hpp); then hashed once, and decoded
// again only if the bytes really changed. Evicted when unused for a while.
struct Texture {
    Image image;
    uint64_t uploads = 0;    // times the image was written
    // The image with the EFB copies that lie over its memory drawn over it (compose), and of what it was made.
    Image composite;
    uint64_t composed = 0;
    uint64_t hash = 0, validated = 0, last_used = 0;
    // Texture packs (texture_packs.hpp): the packs' generation it was last
    // decoded at, its name while its replacement is being read, whether a
    // replacement is what the image holds, and its bytes' changes within
    // half a second of the one before, in a row (from three, a movie's or an
    // animation's frames: not dumped until it rests; Billy Hatcher's rule).
    uint64_t pack_generation = 0, pack_changed = 0;
    std::string pack_waiting;
    bool pack_replaced = false;
    uint32_t pack_churn = 0;
};
bool g_composites = false;           // a texture was put together with copies (compose)
bool g_composites_fail = false;      // (a test's: composites_fail)
uint64_t g_no_composites_until = 0;  // the frame until which none is tried again (no memory for the last)
constexpr uint64_t kTextureIdleFrames = 600;  // 10 s at 60 Hz: a texture unused this long is freed

struct Vk {
    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkPhysicalDeviceMemoryProperties memory{};
    VkDeviceSize ubo_align = 256;
    uint32_t scale = 1;          // the internal resolution (settings: internal_scale)
    float max_anisotropy = 1;    // texture filtering (settings: anisotropy), within the GPU's limit
    SDL_Window* window = nullptr;
    // the swapchain
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swap_format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    std::vector<VkImage> swap_images;
    std::vector<VkImageView> swap_views;  // for drawing the menu into them
    bool swap_drawable = false;           // they can be drawn into (colour attachments)
    // The picture last shown (the EFB's display copy), kept so a paused
    // game's frames can show it under the menu; its size in pixels.
    Image last_frame;
    uint32_t last_w = 0, last_h = 0;
    // The external frame buffers (gx.hpp's XfbSlots, the game's side): each XFB's last display
    // copy, at the internal resolution, made through the copy pass (gamma, the copy filter). VIFlush
    // shows the one VI scans (show_display), copied into last_frame. A copy alone shows nothing, as
    // on the console, where the XFB is seen only once VI is told to scan it. Made at the first copy
    // to a slot; freed with the EFB images.
    XfbSlots xfb_book;
    Image xfb[XfbSlots::kSlots];
    // What the menu draws over the picture (gx_vulkan.hpp's set_overlay).
    std::function<void(VkCommandBuffer)> overlay;
    std::mutex overlay_lock;
    bool efb_fresh = false;        // new EFB images, to clear at the next frame
    float anisotropy_limit = 1;    // the GPU's (1 without anisotropic filtering)
    float max_lod_bias = 2;        // the GPU's maxSamplerLodBias (Vulkan's least, until create_device)
    uint32_t max_image_2d = 4096;  // the GPU's maxImageDimension2D (Vulkan's least, until create_device)
    uint32_t max_viewport[2] = {4096, 4096};  // maxViewportDimensions and viewportBoundsRange (Vulkan's least)
    float viewport_bounds[2] = {-8192, 8191};
    bool compute = false;          // its queue runs compute shaders (FSR 1's passes)
    bool logic_ops = false;        // the GPU has Vulkan's logic ops (GX_BM_LOGIC; MoltenVK and many phones don't: kLogicBlend)
    bool depth_sampled = false;    // the EFB's depth can be read by a shader (depth copies to textures)
    std::vector<std::string> gpu_names;  // the GPUs that can draw to the window, for the menu (card_labels)
    std::string gpu_label;               // the one in use, as the menu lists it
    std::string gpu_note;                // the settings' GPU isn't used, and why ("": it is, or none is named)
    std::vector<VkSemaphore> rendered;  // one per swapchain image
    // VK_EXT_swapchain_maintenance1, where the GPU has it: each image's last
    // present's fence, so that its `rendered` semaphore is signalled again,
    // or destroyed with the old swapchain, only once that present is done
    // with it (nothing else says so; vkDeviceWaitIdle doesn't cover the
    // presentation engine). Without them (or once one doesn't come: bounded,
    // then off) the device's idleness stands in, as before. The render
    // thread's. QILIN_NO_PRESENT_FENCES=1 leaves the extension off.
    bool present_fences = false;
    std::vector<VkFence> presented;
    std::atomic<bool> resized{false};
    // Rebuilds for a swapchain the driver calls suboptimal, since the window
    // last changed: a few, then it is used as it is (a surface that stays
    // suboptimal would otherwise cost a rebuild, with a wait for the GPU,
    // every frame). Mario Kart's.
    std::atomic<unsigned> suboptimal_rebuilds{0};
    // The window's surface is gone (VK_ERROR_SURFACE_LOST_KHR): a new one is
    // made before the next frame's picture (recreate_surface).
    SurfaceLost surface_lost;
    SurfaceWait surface_wait;    // how long it has been gone (the render thread's)
    FailingFor refused;          // how long no new swapchain has been had (make_swapchain)
    bool acquire_stuck = false;  // the last acquire got no image in time (finish_frame)
    ShowWatch watch;             // pictures that don't reach the window (finish_frame)
    // rendering
    VkCommandPool cmd_pool = VK_NULL_HANDLE;
    Frame frames[kFrames];
    unsigned frame = 0;
    uint64_t frame_number = 0;
    bool recording = false, rendering = false;
    Image efb_color, efb_depth;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkShaderModule vert = VK_NULL_HANDLE, frag = VK_NULL_HANDLE;
    VkShaderModule frag_early = VK_NULL_HANDLE;  // gx.frag with the depth test first (pipeline_key's bit 15)
    VkShaderModule frag_ztex = VK_NULL_HANDLE;   // gx_ztex.frag: depth from a Z texture (pipeline_key's bit 24)
    std::unordered_map<PipelineKey, VkPipeline, PipelineKeyHash> pipelines;
    VkPipelineCache pipeline_cache = VK_NULL_HANDLE;  // kept on disk (save_pipeline_cache)
    gx::SaveFailures pipeline_saves;  // (given up: neither is written again; under g_pipeline_save_lock)
    std::unordered_map<uint64_t, VkSampler> samplers;
    std::unordered_map<uint64_t, Texture> textures;
    // copies from the EFB to textures (shaders/copy.*)
    VkDescriptorSetLayout copy_set_layout = VK_NULL_HANDLE;
    VkPipelineLayout copy_layout = VK_NULL_HANDLE;
    VkShaderModule copy_vert = VK_NULL_HANDLE, copy_frag = VK_NULL_HANDLE;
    VkPipeline copy_pipeline = VK_NULL_HANDLE;
    VkPipeline clear_rgb = VK_NULL_HANDLE, clear_alpha = VK_NULL_HANDLE;
    VkSampler efb_sampler = VK_NULL_HANDLE;
    // GPU time per frame (QILIN_PROFILE): two timestamps per frame slot.
    VkQueryPool timestamps = VK_NULL_HANDLE;
    double timestamp_ns = 0;  // nanoseconds per timestamp tick
    Image blank;  // what unused texture maps sample
    Image white;  // what a stage reads from a map with no texture to read
    std::vector<std::pair<uint64_t, Image>> garbage;  // images to free once their frame is done
} g;
std::atomic<bool> g_time_gpu{false};       // the frame times are on show: each frame's GPU time is taken (time_gpu)
std::atomic<float> g_gpu_recent_ms{0.0f};  // and that of about the last 16

// ---- memory, buffers and images ----
uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < g.memory.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (g.memory.memoryTypes[i].propertyFlags & want) == want) return i;
    vk_check(VK_ERROR_OUT_OF_DEVICE_MEMORY, "finding a memory type");
    return 0;
}
VkDeviceMemory allocate(VkMemoryRequirements req, VkMemoryPropertyFlags want) {
    VkMemoryAllocateInfo ai = vk_struct<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = memory_type(req.memoryTypeBits, want);
    VkDeviceMemory m;
    vk_check(vkAllocateMemory(g.device, &ai, nullptr, &m), "vkAllocateMemory");
    return m;
}
bool has_memory_type(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < g.memory.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (g.memory.memoryTypes[i].propertyFlags & want) == want) return true;
    return false;
}
// Host-visible buffers. One the CPU reads (`readback`: the frame statistics
// and dumps) is put in cached memory where the GPU has it: the CPU reads
// uncached (write-combined) memory very slowly, and densely sampled runs ran
// at half speed on it.
// `optional`: an empty one when there is no memory for it, instead of the end.
Buffer make_buffer(VkDeviceSize size, VkBufferUsageFlags usage, bool readback = false, bool optional = false) {
    Buffer b;
    b.size = size;
    VkBufferCreateInfo bi = vk_struct<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    bi.size = size, bi.usage = usage, bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    vk_check(vkCreateBuffer(g.device, &bi, nullptr, &b.buf), "vkCreateBuffer");
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(g.device, b.buf, &req);
    constexpr VkMemoryPropertyFlags kShared = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const bool cached = readback && has_memory_type(req.memoryTypeBits, kShared | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    const VkMemoryPropertyFlags want = cached ? kShared | VK_MEMORY_PROPERTY_HOST_CACHED_BIT : kShared;
    if (optional) {
        VkMemoryAllocateInfo ai = vk_struct<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
        ai.allocationSize = req.size, ai.memoryTypeIndex = memory_type(req.memoryTypeBits, want);
        const VkResult r = vkAllocateMemory(g.device, &ai, nullptr, &b.mem);
        if (r == VK_ERROR_OUT_OF_DEVICE_MEMORY || r == VK_ERROR_OUT_OF_HOST_MEMORY || r == VK_ERROR_TOO_MANY_OBJECTS) {
            vkDestroyBuffer(g.device, b.buf, nullptr);
            return {};
        }
        vk_check(r, "vkAllocateMemory");
    } else {
        b.mem = allocate(req, want);
    }
    vk_check(vkBindBufferMemory(g.device, b.buf, b.mem, 0), "vkBindBufferMemory");
    void* p;
    vk_check(vkMapMemory(g.device, b.mem, 0, VK_WHOLE_SIZE, 0, &p), "vkMapMemory");
    b.map = static_cast<uint8_t*>(p);
    return b;
}
// ---- the images' memory ----
// Textures and the copies made of the EFB share blocks of 32 MB: each had an allocation of its own,
// 0.5-1 ms apiece where a scene loads a hundred of them, and some drivers allow 4096 in all, which
// a large texture pack reaches. What is drawn into every frame (the EFB, the XFBs, the passes'
// images) keeps memory of its own, as drivers like it. Any thread: one lock.
struct ImageBlock {
    VkDeviceMemory mem = VK_NULL_HANDLE;
    uint32_t type = 0;
    BlockSpace space;
    ImageBlock(VkDeviceMemory m, uint32_t t, uint64_t size) : mem(m), type(t), space(size) {}
};
constexpr VkDeviceSize kImageBlockBytes = VkDeviceSize{32} << 20;
std::mutex g_image_lock;
std::vector<std::unique_ptr<ImageBlock>> g_image_blocks;

bool out_of_memory(VkResult r) { return r == VK_ERROR_OUT_OF_DEVICE_MEMORY || r == VK_ERROR_OUT_OF_HOST_MEMORY || r == VK_ERROR_TOO_MANY_OBJECTS; }

// Memory for an image, `bytes` of it. QILIN_VULKAN_REFUSE=n (tests): the nth is refused.
VkResult image_memory(VkDeviceSize bytes, uint32_t type, VkDeviceMemory& out) {
    static const unsigned refuse = [] {
        const char* v = std::getenv("QILIN_VULKAN_REFUSE");
        return v ? unsigned(std::strtoul(v, nullptr, 10)) : 0u;
    }();
    static std::atomic<unsigned> asked{0};
    if (refuse && asked.fetch_add(1) + 1 == refuse) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    VkMemoryAllocateInfo ai = vk_struct<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
    ai.allocationSize = bytes, ai.memoryTypeIndex = type;
    return vkAllocateMemory(g.device, &ai, nullptr, &out);
}

// Room for `im` in memory type `type`, in a shared block if it may be.
VkResult place_image(Image& im, const VkMemoryRequirements& req, uint32_t type, bool shared) {
    if (!shared || req.size > kImageBlockBytes / 4) return image_memory(req.size, type, im.mem);
    const std::lock_guard hold(g_image_lock);
    const auto put = [&](ImageBlock& b) {
        const std::optional<uint64_t> at = b.space.take(req.size, req.alignment);
        if (at) im.block = &b, im.at = *at, im.bytes = req.size;
        return at.has_value();
    };
    for (const auto& b : g_image_blocks)
        if (b->type == type && put(*b)) return VK_SUCCESS;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    if (image_memory(kImageBlockBytes, type, mem) != VK_SUCCESS) return image_memory(req.size, type, im.mem);  // (no room for a block: only its own)
    g_image_blocks.push_back(std::make_unique<ImageBlock>(mem, type, kImageBlockBytes));
    put(*g_image_blocks.back());
    return VK_SUCCESS;
}

std::atomic<size_t> g_images{0};  // those there are (images_held)

void free_image(Image& im) {
    if (im.view) vkDestroyImageView(g.device, im.view, nullptr);
    if (im.img) vkDestroyImage(g.device, im.img, nullptr), g_images.fetch_sub(1, std::memory_order_relaxed);
    if (im.mem) vkFreeMemory(g.device, im.mem, nullptr);
    if (im.block) {
        const std::lock_guard hold(g_image_lock);
        auto* block = static_cast<ImageBlock*>(im.block);
        block->space.give(im.at, im.bytes);
        // An empty block goes, unless it is the last one (the next scene's textures come at once).
        if (block->space.empty() && g_image_blocks.size() > 1) {
            vkFreeMemory(g.device, block->mem, nullptr);
            std::erase_if(g_image_blocks, [block](const auto& b) { return b.get() == block; });
        }
    }
    im = Image{};
}

// What an image is for: its memory's place, and what happens when there is none.
enum class ImageUse {
    Own,      // memory of its own: the EFB and what is drawn into
    // A texture or an EFB copy: the computer's own memory if the card's is full. A texture is in a shared
    // block. A copy, drawn into, isn't: with NVIDIA's 581.80 on a GTX 1080 Ti, an image drawn into that was
    // bound into a block already in use, just after buffers were allocated, lost all that was drawn into it
    // for as long as it lived.
    Texture,
};

// An image, or an empty one (img null) when there is no memory for it: for what the game goes on
// without (a higher internal resolution, SMAA and FSR, a texture pack's picture). Anything else
// failing stops, as vk_check does.
Image try_image(uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect, uint32_t levels = 1,
                ImageUse use = ImageUse::Own) {
    Image im;
    im.w = w, im.h = h, im.levels = levels;
    VkImageCreateInfo ii = vk_struct<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
    ii.imageType = VK_IMAGE_TYPE_2D, ii.format = format, ii.extent = {w, h, 1};
    ii.mipLevels = levels, ii.arrayLayers = 1, ii.samples = VK_SAMPLE_COUNT_1_BIT, ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = usage, ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE, ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult r = vkCreateImage(g.device, &ii, nullptr, &im.img);
    if (out_of_memory(r)) return Image{};
    vk_check(r, "vkCreateImage");
    g_images.fetch_add(1, std::memory_order_relaxed);
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(g.device, im.img, &req);
    r = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    // The card's own memory; a texture then goes to the computer's, where the card reads it slowly,
    // instead of ending the game.
    for (const bool local : {true, false}) {
        if (r == VK_SUCCESS || (!local && use != ImageUse::Texture)) break;
        for (uint32_t i = 0; i < g.memory.memoryTypeCount && r != VK_SUCCESS; ++i) {
            const bool is_local = (g.memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0;
            if (!(req.memoryTypeBits & (1u << i)) || is_local != local) continue;
            r = place_image(im, req, i, use == ImageUse::Texture && !(usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT));
            if (!out_of_memory(r)) vk_check(r, "vkAllocateMemory");
            if (r == VK_SUCCESS && !local) {
                static std::atomic<bool> said{false};
                if (!said.exchange(true))
                    std::fprintf(stderr, "qilin_run: Vulkan: the graphics card's memory is full: textures go to the computer's (slower; said once)\n");
            }
        }
    }
    if (r != VK_SUCCESS) {
        free_image(im);
        return Image{};
    }
    vk_check(vkBindImageMemory(g.device, im.img, im.block ? static_cast<ImageBlock*>(im.block)->mem : im.mem, im.at), "vkBindImageMemory");
    VkImageViewCreateInfo vi = vk_struct<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
    vi.image = im.img, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = format;
    vi.subresourceRange = {aspect, 0, levels, 0, 1};
    vk_check(vkCreateImageView(g.device, &vi, nullptr, &im.view), "vkCreateImageView");
    return im;
}
Image make_image(uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect, uint32_t levels = 1,
                 ImageUse use = ImageUse::Own) {
    const Image im = try_image(w, h, format, usage, aspect, levels, use);
    if (!im.img) vk_check(VK_ERROR_OUT_OF_DEVICE_MEMORY, "making an image");
    return im;
}

// A layout change, ordered after everything earlier on the queue (simple and
// safe; the renderer isn't barrier-bound).
void transition(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to, VkImageAspectFlags aspect,
                uint32_t levels = 1) {
    VkImageMemoryBarrier2 b = vk_struct<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
    b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.oldLayout = from, b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img, b.subresourceRange = {aspect, 0, levels, 0, 1};
    VkDependencyInfo d = vk_struct<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    d.imageMemoryBarrierCount = 1, d.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cb, &d);
}
// Waits for `fences` (some of g.presented) to be signalled: false, and the
// fences no longer used, if they aren't within a second (a driver that never
// signals them).
bool wait_presented(const VkFence* fences, uint32_t n) {
    if (!g.present_fences || n == 0) return false;
    const VkResult r = vkWaitForFences(g.device, n, fences, VK_TRUE, 1'000'000'000);
    if (r == VK_SUCCESS) return true;
    if (r != VK_TIMEOUT) vk_check(r, "vkWaitForFences");
    g.present_fences = false;
    std::fprintf(stderr, "qilin_run: Vulkan: a present's fence never came: presents are no longer fenced\n");
    return false;
}
// Every present done with its semaphores (before they or the swapchain go).
void wait_all_presented() { wait_presented(g.presented.data(), uint32_t(g.presented.size())); }
// One signalled fence for each of `n` images.
void make_present_fences(size_t n) {
    if (!g.present_fences) return;
    VkFenceCreateInfo fi = vk_struct<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
    fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    for (; g.presented.size() > n; g.presented.pop_back()) vkDestroyFence(g.device, g.presented.back(), nullptr);
    while (g.presented.size() < n) vk_check(vkCreateFence(g.device, &fi, nullptr, &g.presented.emplace_back()), "vkCreateFence");
}

void transition(VkCommandBuffer cb, Image& im, VkImageLayout to, VkImageAspectFlags aspect) {
    if (im.layout == to) return;
    transition(cb, im.img, im.layout, to, aspect, im.levels);
    im.layout = to;
}
// Everything recorded before done writing before anything after starts:
// for a write followed by another in the same layout (a clear, then a copy
// or blit into the same image), where no transition stands between them
// and the two could otherwise run in either order.
void writes_done(VkCommandBuffer cb) {
    VkMemoryBarrier2 m = vk_struct<VkMemoryBarrier2>(VK_STRUCTURE_TYPE_MEMORY_BARRIER_2);
    m.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    m.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    m.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo d = vk_struct<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    d.memoryBarrierCount = 1, d.pMemoryBarriers = &m;
    vkCmdPipelineBarrier2(cb, &d);
}

// ---- the swapchain ----
uint64_t steady_ms() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
// The swapchain and what was made with it, the device idle.
void drop_swapchain() {
    if (!g.swapchain) return;
    wait_all_presented();  // (its presents, and the semaphores they wait on)
    for (VkImageView v : g.swap_views) vkDestroyImageView(g.device, v, nullptr);
    vkDestroySwapchainKHR(g.device, g.swapchain, nullptr);
    for (VkSemaphore s : g.rendered) vkDestroySemaphore(g.device, s, nullptr);
    g.swap_views.clear(), g.rendered.clear(), g.swap_images.clear();
    g.swapchain = VK_NULL_HANDLE;
}
bool make_swapchain() {
    VkSurfaceCapabilitiesKHR caps;
    const VkResult got = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g.gpu, g.surface, &caps);
    if (got == VK_ERROR_SURFACE_LOST_KHR) {  // made again before the next picture (finish_frame)
        g.surface_lost.set();
        return false;
    }
    vk_check(got, "surface capabilities");
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == 0xFFFFFFFFu) {
        // The surface leaves the size to the swapchain (Wayland): the
        // window's, within the sizes the surface takes (none still none:
        // minimised). Outside them vkCreateSwapchainKHR's VUID-01274.
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(g.window, &w, &h);
        const auto within = [](int v, uint32_t least, uint32_t most) { return v <= 0 ? 0u : std::clamp(uint32_t(v), least, most); };
        extent = {within(w, caps.minImageExtent.width, caps.maxImageExtent.width),
                  within(h, caps.minImageExtent.height, caps.maxImageExtent.height)};
    }
    if (extent.width == 0 || extent.height == 0) return false;  // minimised
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        std::fprintf(stderr, "qilin_run: Vulkan: the window's images can't be copied to\n");
        throw Stop{Stop::Unsupported, 0, 0};
    }
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g.gpu, g.surface, &n, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(n);
    vkGetPhysicalDeviceSurfaceFormatsKHR(g.gpu, g.surface, &n, formats.data());
    // An 8-bit UNORM format: GX's output is already gamma-encoded, so an
    // sRGB format would encode it twice. It must take blits (and the CRT
    // look's drawing). A display offering none (only 10-bit and sRGB
    // formats): a 10- or 16-bit UNORM one.
    VkSurfaceFormatKHR format{VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    int best = 0;
    for (const auto& f : formats) {
        const int rank = f.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR                                ? 0
                         : f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM ? 2
                         : f.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 ||
                                 f.format == VK_FORMAT_R16G16B16A16_UNORM
                             ? 1
                             : 0;
        if (rank == 0 || rank < best) continue;
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(g.gpu, f.format, &fp);
        constexpr VkFormatFeatureFlags kNeeded = VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
        if ((fp.optimalTilingFeatures & kNeeded) == kNeeded) format = f, best = rank;
    }
    if (format.format == VK_FORMAT_UNDEFINED) {
        std::fprintf(stderr, "qilin_run: Vulkan: the window has no UNORM format that blits can write\n");
        throw Stop{Stop::Unsupported, 0, 0};
    }
    vkGetPhysicalDeviceSurfacePresentModesKHR(g.gpu, g.surface, &n, nullptr);
    std::vector<VkPresentModeKHR> modes(n);
    vkGetPhysicalDeviceSurfacePresentModesKHR(g.gpu, g.surface, &n, modes.data());
    // The game's own clock (VI's retrace) paces the frames, so presenting
    // shouldn't wait for the display. With vsync: mailbox (no tearing),
    // else FIFO (always there). Without: immediate (the lowest latency),
    // else mailbox, else FIFO.
    auto has = [&](VkPresentModeKHR m) { return std::find(modes.begin(), modes.end(), m) != modes.end(); };
    // Variable refresh with vsync: FIFO, the mode G-Sync and FreeSync follow
    // (the display refreshes as each frame is presented; mailbox can keep a
    // driver at the fixed rate). Two images: a frame is shown at once, so
    // presenting never waits at 60 frames a second.
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    if (!settings().vsync && has(VK_PRESENT_MODE_IMMEDIATE_KHR)) mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
    else if (!settings().variable_refresh && has(VK_PRESENT_MODE_MAILBOX_KHR)) mode = VK_PRESENT_MODE_MAILBOX_KHR;

    VkSwapchainCreateInfoKHR si = vk_struct<VkSwapchainCreateInfoKHR>(VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR);
    si.surface = g.surface;
    // Mailbox needs three images to never wait. FIFO queues every frame
    // presented, so each image beyond two is a refresh of lag (16.7 ms at
    // 60 Hz) between the game drawing a frame and it being seen: two.
    si.minImageCount = std::max(caps.minImageCount, mode == VK_PRESENT_MODE_FIFO_KHR ? 2u : 3u);
    if (caps.maxImageCount) si.minImageCount = std::min(si.minImageCount, caps.maxImageCount);
    si.imageFormat = format.format, si.imageColorSpace = format.colorSpace, si.imageExtent = extent;
    // Drawn into too where it can be (the settings menu over the picture).
    g.swap_drawable = (caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0;
    si.imageArrayLayers = 1;
    si.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | (g.swap_drawable ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0u);
    si.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    // Android's compositor turns the picture to the screen (an identity
    // pre-transform): the game doesn't draw it rotated, and with the
    // surface's own currentTransform (a phone's 90 degrees in landscape)
    // it was shown sideways and stretched. The desktops' is identity.
    si.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                                                                                       : caps.currentTransform;
    // A pre-transform other than the surface's own makes Android answer every acquire and
    // present with VK_SUBOPTIMAL_KHR: it is what is wanted, so that answer asks for no
    // rebuild (each one waits for the GPU: three hitches after every rotation or resume).
    if (si.preTransform != caps.currentTransform) g.suboptimal_rebuilds = 3;
    // Android gives a turned surface's size as the screen's own (a phone's
    // portrait) way round: drawn unturned, the images are the window's way
    // round (landscape), or the compositor squeezes a portrait picture into
    // the landscape window. Which way the window is decides, so a system that
    // already gives it turned is left as it is.
    constexpr VkSurfaceTransformFlagsKHR kTurned = VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR | VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR |
                                                   VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_90_BIT_KHR |
                                                   VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_270_BIT_KHR;
    if (si.preTransform == VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR && (caps.currentTransform & kTurned)) {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(g.window, &w, &h);
        if (w > 0 && h > 0 && (w > h) != (extent.width > extent.height) && extent.height <= caps.maxImageExtent.width &&
            extent.width <= caps.maxImageExtent.height)
            std::swap(extent.width, extent.height), si.imageExtent = extent;
    }
    si.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, si.presentMode = mode, si.clipped = VK_TRUE;
    // Opaque where the surface offers it (nearly everywhere); else the first
    // mode it does offer, as Ghoulies' renderer picks: asking for one that
    // isn't offered fails vkCreateSwapchainKHR (some Wayland and Android
    // compositors offer only inherit or pre-multiplied).
    if (!(caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR))
        for (const VkCompositeAlphaFlagBitsKHR a : {VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                                                    VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR})
            if (caps.supportedCompositeAlpha & a) {
                si.compositeAlpha = a;
                break;
            }
    si.oldSwapchain = g.swapchain;
    VkSwapchainKHR sc;
    const VkResult made = vkCreateSwapchainKHR(g.device, &si, nullptr, &sc);
    if (made == VK_ERROR_SURFACE_LOST_KHR) {  // as above (the old swapchain is retired: recreate_surface destroys it)
        g.surface_lost.set();
        return false;
    }
    // Refused for the moment: the window still held by another swapchain (an overlay's, or the driver
    // not done with the one before), a display just switched over or its driver starting again
    // (INITIALIZATION_FAILED is what several give then), no memory just now. The frame goes without a
    // picture and it is asked for again at the next (finish_frame, every quarter second); the first
    // refusal ended the game. Given up after ten seconds of nothing else. (The old swapchain is retired
    // by the call even where it fails: it can't show anything more, and may be what holds the window.)
    if (made == VK_ERROR_INITIALIZATION_FAILED || made == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR || made == VK_ERROR_OUT_OF_DEVICE_MEMORY ||
        made == VK_ERROR_OUT_OF_HOST_MEMORY) {
        vk_check(vkDeviceWaitIdle(g.device), "vkDeviceWaitIdle");
        drop_swapchain();
        const uint64_t ms = g.refused.failed(steady_ms());
        if (ms == 0)
            std::fprintf(stderr, "qilin_run: Vulkan: the window has no swapchain just now (%s): asked for again for up to 10 s\n", result_name(made));
#if defined(QILIN_ANDROID)
        // (Some makers' loaders answer so, and not SURFACE_LOST, for a surface whose window the system took
        // away: asked for on the same one it was refused until the ten seconds were over.)
        if (made == VK_ERROR_INITIALIZATION_FAILED || made == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR) g.surface_lost.set();
#endif
        if (ms < 10'000) return false;
    }
    vk_check(made, "vkCreateSwapchainKHR");
    g.refused.worked();
    static VkPresentModeKHR said = VK_PRESENT_MODE_MAX_ENUM_KHR;
    if (mode != said) {  // once per change: which mode, since it decides the lag
        said = mode;
        std::fprintf(stderr, "qilin_run: presenting: %s\n",
                     mode == VK_PRESENT_MODE_MAILBOX_KHR     ? "mailbox (vsync, no waiting)"
                     : mode == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate (no vsync)"
                     : settings().variable_refresh           ? "FIFO for variable refresh (the display follows each frame)"
                                                             : "FIFO (vsync, waits for the display: two images)");
    }
    if (g.swapchain) {
        vk_check(vkDeviceWaitIdle(g.device), "vkDeviceWaitIdle");
        drop_swapchain();
    }
    g.swapchain = sc, g.swap_format = format.format, g.extent = extent;
    vkGetSwapchainImagesKHR(g.device, sc, &n, nullptr);
    g.swap_images.resize(n);
    vkGetSwapchainImagesKHR(g.device, sc, &n, g.swap_images.data());
    g.swap_views.assign(n, VK_NULL_HANDLE);
    if (g.swap_drawable)
        for (uint32_t i = 0; i < n; ++i) {
            VkImageViewCreateInfo vi = vk_struct<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
            vi.image = g.swap_images[i], vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = format.format;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vk_check(vkCreateImageView(g.device, &vi, nullptr, &g.swap_views[i]), "vkCreateImageView");
        }
    g.rendered.resize(n);
    for (auto& s : g.rendered) {
        VkSemaphoreCreateInfo ci = vk_struct<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
        vk_check(vkCreateSemaphore(g.device, &ci, nullptr, &s), "vkCreateSemaphore");
    }
    make_present_fences(n);
    return true;
}

// The window's surface is gone (the display switched off, a remote session, the display driver
// restarted, the window moved to a display another adapter drives): a new one, and a swapchain on
// it at this frame. Asked for again for half a minute (SurfaceWait); meanwhile the frames are drawn
// with nothing to show them, and the game goes on. False: not yet.
bool recreate_surface() {
    auto stop = [](const char* why) {
        std::fprintf(stderr, "qilin_run: Vulkan: %s\n", why);
        throw Stop{Stop::Unsupported, 0, static_cast<uint32_t>(VK_ERROR_SURFACE_LOST_KHR)};
    };
#if defined(__APPLE__)
    // The surface is a view's layer there, made on the main thread only;
    // frames are recorded on the render thread.
    stop("the window's surface was lost");
    return false;
#else
    switch (g.surface_wait.lost(steady_ms())) {
    case SurfaceWait::Next::GiveUp: stop("the window's surface was lost, and half a minute of tries got no other: the display driver may have stopped"); break;
    case SurfaceWait::Next::Wait: return false;
    case SurfaceWait::Next::Try: break;
    }
    vk_check(vkDeviceWaitIdle(g.device), "vkDeviceWaitIdle");
    drop_swapchain();
    if (g.surface) vkDestroySurfaceKHR(g.instance, g.surface, nullptr);
    g.surface = VK_NULL_HANDLE;
    static std::string s_said;  // (each reason once, not four times a second)
    const auto not_yet = [](const std::string& why) {
        if (s_said != why) std::fprintf(stderr, "qilin_run: Vulkan: the window's surface was lost: %s (tried again for up to 30 s)\n", why.c_str());
        s_said = why;
        return false;
    };
    if (!SDL_Vulkan_CreateSurface(g.window, g.instance, nullptr, &g.surface)) {
        g.surface = VK_NULL_HANDLE;
        return not_yet(std::string("no new one: ") + SDL_GetError());
    }
    VkBool32 can = VK_FALSE;
    if (vkGetPhysicalDeviceSurfaceSupportKHR(g.gpu, g.family, g.surface, &can) != VK_SUCCESS || !can)
        return not_yet("the graphics device can't show the window (it is on a display another graphics adapter drives?)");
    s_said.clear();
    std::fprintf(stderr, "qilin_run: Vulkan: the window's surface was lost: made again\n");
    return true;
#endif
}

// ---- pipelines and samplers ----
VkShaderModule shader(const uint32_t* code, size_t bytes) {
    VkShaderModuleCreateInfo ci = vk_struct<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    ci.codeSize = bytes, ci.pCode = code;
    VkShaderModule m;
    vk_check(vkCreateShaderModule(g.device, &ci, nullptr, &m), "vkCreateShaderModule");
    return m;
}

// GXBlendFactor to Vulkan: as a source factor, 2/3 mean the destination's
// colour; as a destination factor, the source's.
VkBlendFactor blend_factor(uint8_t f, bool src) {
    switch (f) {
    case 0: return VK_BLEND_FACTOR_ZERO;
    case 1: return VK_BLEND_FACTOR_ONE;
    case 2: return src ? VK_BLEND_FACTOR_DST_COLOR : VK_BLEND_FACTOR_SRC_COLOR;
    case 3: return src ? VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR : VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 4: return VK_BLEND_FACTOR_SRC_ALPHA;
    case 5: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 6: return VK_BLEND_FACTOR_DST_ALPHA;
    default: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    }
}

// Whether the EFB's pixel format has no alpha: GX_PF_RGB8_Z24 (GXInit's) and GX_PF_RGB565_Z16.
// There the EFB keeps colour only and reads alpha as 255 (blending's destination alpha, copies to
// textures); only GX_PF_RGBA6_Z24 keeps alpha. The renderer's EFB is RGBA8 whatever the format.
bool efb_without_alpha(const State& s) { return s.pixel_fmt == 0 || s.pixel_fmt == 2; }

// The fixed-function state a pipeline holds: blending (or a logic op) and
// write masks. The rest (viewport, scissor, culling, depth) is dynamic state.
// Bits: the blend type (0-1), source and destination factors (2-4, 5-7), the
// colour and alpha writes (8, 9), the logic op (10-13), destination alpha under
// blending (14: DstAlpha::Written), the depth test before the
// shader (15: early_depth), the depth from a Z texture (24: gx_ztex.frag).
// GXSetDstAlpha: the EFB's alpha is written with the constant, whatever the blending makes of the
// colour, and the colour blends with the TEV's alpha. The shader's alpha is both the blend factor
// and what is written, so:
// - Written: the colour's factors don't read it. The shader puts the constant there (kFlagDestAlpha)
//   and the alpha isn't blended (pipeline_key's bit 14).
// - Apart: they do (GX_BL_SRCALPHA, GX_BL_INVSRCALPHA). The draw writes the colour, and the same
//   triangles once more the alpha alone (translate_draw, flush_batch). The constant was a blend factor there,
//   which the TEV's alpha is multiplied by: the EFB's alpha got their product.
enum class DstAlpha { None, Written, Apart };
DstAlpha dst_alpha_way(const State& s) {
    if (!s.dst_alpha_enable || efb_without_alpha(s)) return DstAlpha::None;  // (without alpha there is nothing to set)
    const auto by_alpha = [](uint8_t f) { return (f & 7) == 4 || (f & 7) == 5; };
    if (s.blend_type != 1 || !(by_alpha(s.blend_src) || by_alpha(s.blend_dst))) return DstAlpha::Written;
    return s.alpha_update ? DstAlpha::Apart : DstAlpha::None;
}
// GXSetZCompLoc(GX_TRUE) (GXInit's) with depth updates and an alpha compare that can fail: the
// console tests and writes depth before texturing, so pixels the alpha compare drops still hide
// what is drawn behind them later. The compare dropped them before the depth write (as with
// GX_FALSE). Anything else draws the same either way, with the usual shader.
bool early_depth(const State& s) {
    const bool always = (s.alpha_comp0 & 7) == 7 && (s.alpha_comp1 & 7) == 7 && (s.alpha_op & 3) != 2;  // (ALWAYS XOR ALWAYS: never)
    return s.z_comp_before_tex && s.z_enable && s.z_update && !always && s.ztex_op == 0;  // (a Z texture's depth comes from the shader)
}
// GX's logic ops as blending, for GPUs without logic ops (they stopped the game there). On single bits each op is a
// polynomial in the source s and the destination d (and is s d; xor is s (1 - d) + d (1 - s)), and blending makes s
// times one factor plus d times another. So each op's factors are its polynomial's, for alpha as for colour; where it
// needs another source than s, the shader puts it out (help: 1 zero, 2 one, 3 the inverse of s).
//
// Exact for clear, copy, no-op, invert, copy-inverted and set. The others are exact where a channel is all zeros or all
// ones, and between those in between, but for or-reverse and nand: with d = 0 both are one whatever s is, so that s
// would have to be put out as a one and be lost where d = 1. They are drawn as the copy that is right in three of the
// four cases. (Punch-Out QilinRecomp's.)
struct LogicBlend {
    bool blend;
    VkBlendFactor src, dst;
    uint32_t help;
};
constexpr LogicBlend kLogicBlend[16] = {
    {false, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, 1},                                // clear: 0
    {true, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ZERO, 0},                           // and: s d
    {true, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_ZERO, 0},                 // and reverse: s (1 - d)
    {false, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, 0},                                // copy: s
    {true, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, 0},                 // and inverted: d (1 - s)
    {true, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, 0},                                 // no-op: d
    {true, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, 0},  // xor: s (1 - d) + d (1 - s)
    {true, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, 0},                  // or: s + d (1 - s)
    {true, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_ZERO, 3},                 // nor: s' (1 - d), s' = 1 - s
    {true, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, 3},  // equivalent: s' xor d
    {true, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_ZERO, 2},                 // invert: 1 - d
    {false, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, 0},                                // or reverse: as copy (wrong for s = d = 0)
    {false, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, 3},                                // copy inverted: s'
    {true, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, 3},                  // or inverted: s' + d (1 - s')
    {false, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, 3},                                // nand: as copy inverted (wrong for s = 1, d = 0)
    {false, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, 2},                                // set: 1
};
// What the shader puts out for a draw's logic op where the GPU has none (FLAGS' bits 16-17).
uint32_t logic_help(const State& s) { return s.blend_type == 2 && !g.logic_ops ? kLogicBlend[s.logic_op & 15].help : 0u; }

uint32_t pipeline_key(const State& s) {
    uint32_t type = s.blend_type, logic = 0;
    if (type > 3) goes_on("a blend mode GX has no name for", type, &s), type = 0;  // (it ran into the factors' bits: another pipeline's blending)
    if (type == 2) {
        if (s.logic_op == 3) {
            type = 0;  // GX_LO_COPY: the source as it is
        } else {
            if (s.logic_op > 15) return goes_on("a logic op past the sixteenth", s.logic_op, &s), 0u;
            if (!g.logic_ops) {
                static bool said = false;
                if (!std::exchange(said, true))
                    std::fprintf(stderr, "qilin_run: GX: logic op %u is drawn by blending: this GPU has no logic ops (this is said once)\n", unsigned(s.logic_op));
            }
            logic = s.logic_op;  // GXLogicOp's order is VkLogicOp's (GX_LO_REVAND is AND_REVERSE, GX_LO_INVOR OR_INVERTED ...)
        }
    }
    uint32_t src = s.blend_src & 7, dst = s.blend_dst & 7;
    if (efb_without_alpha(s)) {  // destination alpha reads 255: DSTALPHA is ONE, INVDSTALPHA ZERO
        const auto fixed = [](uint32_t f) { return f == 6 ? 1u : f == 7 ? 0u : f; };
        src = fixed(src), dst = fixed(dst);
    }
    const DstAlpha dst_alpha = dst_alpha_way(s);
    return type | src << 2 | dst << 5 | uint32_t(s.color_update) << 8 | uint32_t(s.alpha_update && dst_alpha != DstAlpha::Apart) << 9 | logic << 10 |
           uint32_t(dst_alpha == DstAlpha::Written && (type == 1 || type == 3)) << 14 |
           uint32_t(early_depth(s)) << 15 | uint32_t(s.ztex_op != 0 && g.frag_ztex) << 24;
}

// The pipeline cache on disk (pipelines.bin in the per-user folder): what
// the driver compiled for each TEV configuration, so a later run doesn't
// compile them again on first use. Used only if its header names this
// GPU and driver (Vulkan's cache header: size, version 1, vendor, device,
// the driver's cache UUID).
// Where another card's is in pipelines.bin, it stays for that one, and this one has a file of its own
// (pipelines-<vendor>-<device>.bin): with two in one computer, a laptop's or one chosen in the menu,
// each change of card threw the other's away, and the stutter of the first start came back. Another
// driver's of the same card is written over.
std::string g_pipeline_cache_name = "pipelines.bin";  // create_pipeline_cache's, before anything is saved
FileHolds g_pipeline_cache_file;  // read at the start, then only with g_pipeline_save_lock held
std::filesystem::path pipeline_cache_path() {
    const std::filesystem::path dir = game_data_dir();
    return dir.empty() ? dir : dir / g_pipeline_cache_name;
}

std::vector<uint8_t> read_pipeline_cache() {
    std::vector<uint8_t> data;
    if (const std::filesystem::path path = pipeline_cache_path(); !path.empty()) {
        std::ifstream f(path, std::ios::binary);
        data.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    // Whole, as it was written (sealed_file.hpp); one from before the seal is taken as it is, once.
    if (const auto whole = unsealed({reinterpret_cast<const char*>(data.data()), data.size()}); !whole) {
        std::fprintf(stderr, "qilin_run: Vulkan: the saved pipelines are damaged (%s): made again\n", g_pipeline_cache_name.c_str());
        data.clear();
    } else if (whole->size() != data.size()) {
        g_pipeline_cache_file.set(*whole);
        data.erase(data.begin(), data.begin() + std::ptrdiff_t(kSealBytes));
    }
    return data;
}

void create_pipeline_cache() {
    g_pipeline_cache_name = "pipelines.bin";  // (a card used before may have had its own)
    std::vector<uint8_t> data = read_pipeline_cache();
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(g.gpu, &props);
    auto u32 = [&](size_t o) {
        uint32_t v;
        std::memcpy(&v, data.data() + o, 4);
        return v;
    };
    if (data.size() >= 32 && u32(4) == VK_PIPELINE_CACHE_HEADER_VERSION_ONE && (u32(8) != props.vendorID || u32(12) != props.deviceID)) {
        char own[48];
        std::snprintf(own, sizeof own, "pipelines-%04x-%04x.bin", props.vendorID, props.deviceID);
        g_pipeline_cache_name = own;
        data = read_pipeline_cache();
    }
    const bool ours = data.size() >= 32 && u32(0) >= 32 && u32(0) <= data.size() &&
                      u32(4) == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
                      u32(8) == props.vendorID && u32(12) == props.deviceID &&
                      std::memcmp(data.data() + 16, props.pipelineCacheUUID, VK_UUID_SIZE) == 0;
    VkPipelineCacheCreateInfo ci = vk_struct<VkPipelineCacheCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO);
    if (ours) ci.initialDataSize = data.size(), ci.pInitialData = data.data();
    if (ours && vkCreatePipelineCache(g.device, &ci, nullptr, &g.pipeline_cache) == VK_SUCCESS) return;
    ci.initialDataSize = 0;
    ci.pInitialData = nullptr;
    vk_check(vkCreatePipelineCache(g.device, &ci, nullptr, &g.pipeline_cache), "vkCreatePipelineCache");
}

// Writes the cache out when it has new pipelines (through a temporary file,
// so a crash mid-write leaves the old one). False: the file couldn't be written.
// Any thread: the driver keeps the cache safe across threads (it isn't made externally synchronised).
bool save_pipeline_cache() {
    const std::filesystem::path path = pipeline_cache_path();
    if (path.empty()) return true;
    size_t size = 0;
    if (vkGetPipelineCacheData(g.device, g.pipeline_cache, &size, nullptr) != VK_SUCCESS || size == 0) return false;
    std::vector<uint8_t> data(size);
    const VkResult result = vkGetPipelineCacheData(g.device, g.pipeline_cache, &size, data.data());
    if ((result != VK_SUCCESS && result != VK_INCOMPLETE) || size == 0 || size > data.size()) return false;
    const std::string_view bytes(reinterpret_cast<const char*>(data.data()), size);
    std::error_code ec;
    if (g_pipeline_cache_file.same(bytes) && std::filesystem::exists(path, ec)) return true;
    if (!write_data_file_atomically(path, sealed(bytes))) return false;
    g_pipeline_cache_file.set(bytes);
    return true;
}

// Makes a pipeline. Thread-safe: it reads only what start-up made (the
// shaders, the layout) and the pipeline cache, which Vulkan synchronises.
VkPipeline build_pipeline(const PipelineKey& pk) {
    const uint32_t key = pk.blend, type = key & 3;
    VkSpecializationMapEntry entries[kSpecCount];
    for (uint32_t i = 0; i < kSpecCount; ++i) entries[i] = {i, 4 * i, 4};
    VkSpecializationInfo spec{kSpecCount, entries, sizeof pk.spec.v, pk.spec.v.data()};
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT, stages[0].module = g.vert, stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT, stages[1].pName = "main";
    if (((key >> 24) & 1) && !g.frag_ztex) unsupported("a Z texture (these shaders have no Z texture variant)", key);
    stages[1].module = ((key >> 24) & 1) ? g.frag_ztex : ((key >> 15) & 1) && g.frag_early ? g.frag_early : g.frag;
    stages[1].pSpecializationInfo = &spec;

    VkVertexInputBindingDescription binding{0, sizeof(GpuVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attrs[11];
    attrs[0] = {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GpuVertex, pos)};
    attrs[1] = {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GpuVertex, col0)};
    attrs[2] = {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GpuVertex, col1)};
    for (uint32_t i = 0; i < 8; ++i)
        attrs[3 + i] = {3 + i, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(GpuVertex, tex) + 12 * i)};
    VkPipelineVertexInputStateCreateInfo vin = vk_struct<VkPipelineVertexInputStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
    vin.vertexBindingDescriptionCount = 1, vin.pVertexBindingDescriptions = &binding;
    vin.vertexAttributeDescriptionCount = 11, vin.pVertexAttributeDescriptions = attrs;
    VkPipelineInputAssemblyStateCreateInfo ia = vk_struct<VkPipelineInputAssemblyStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = vk_struct<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
    vp.viewportCount = 1, vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = vk_struct<VkPipelineRasterizationStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
    rs.polygonMode = VK_POLYGON_MODE_FILL, rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = vk_struct<VkPipelineMultisampleStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds = vk_struct<VkPipelineDepthStencilStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
    VkPipelineColorBlendAttachmentState att{};
    att.colorWriteMask = ((key >> 8) & 1 ? VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT : 0u) |
                         ((key >> 9) & 1 ? VK_COLOR_COMPONENT_A_BIT : 0u);
    if (type == 1 || type == 3) {
        att.blendEnable = VK_TRUE;
        if (type == 1) {
            att.srcColorBlendFactor = att.srcAlphaBlendFactor = blend_factor((key >> 2) & 7, true);
            att.dstColorBlendFactor = att.dstAlphaBlendFactor = blend_factor((key >> 5) & 7, false);
            att.colorBlendOp = att.alphaBlendOp = VK_BLEND_OP_ADD;
        } else {  // GX_BM_SUBTRACT: destination minus source, factors ignored
            att.srcColorBlendFactor = att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            att.dstColorBlendFactor = att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            att.colorBlendOp = att.alphaBlendOp = VK_BLEND_OP_REVERSE_SUBTRACT;
        }
    }
    VkPipelineColorBlendStateCreateInfo cb = vk_struct<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
    cb.attachmentCount = 1, cb.pAttachments = &att;
    if (((key >> 14) & 1) && att.blendEnable) {  // destination alpha: the shader's constant written, not blended
        att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE, att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        att.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    if (type == 2) {  // GX_BM_LOGIC: on the EFB's 8-bit values (blending is off then, as on GX)
        const uint32_t op = (key >> 10) & 15;
        if (g.logic_ops) {
            cb.logicOpEnable = VK_TRUE, cb.logicOp = static_cast<VkLogicOp>(op);
        } else {
            const LogicBlend& l = kLogicBlend[op];
            att.blendEnable = l.blend ? VK_TRUE : VK_FALSE;
            att.srcColorBlendFactor = att.srcAlphaBlendFactor = l.src;
            att.dstColorBlendFactor = att.dstAlphaBlendFactor = l.dst;
            att.colorBlendOp = att.alphaBlendOp = VK_BLEND_OP_ADD;
        }
    }
    const VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT,          VK_DYNAMIC_STATE_SCISSOR,
                                  VK_DYNAMIC_STATE_CULL_MODE,         VK_DYNAMIC_STATE_FRONT_FACE,
                                  VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
                                  VK_DYNAMIC_STATE_DEPTH_COMPARE_OP};
    VkPipelineDynamicStateCreateInfo dy = vk_struct<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
    dy.dynamicStateCount = static_cast<uint32_t>(std::size(dyn)), dy.pDynamicStates = dyn;
    VkPipelineRenderingCreateInfo ri = vk_struct<VkPipelineRenderingCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
    ri.colorAttachmentCount = 1, ri.pColorAttachmentFormats = &kEfbColor, ri.depthAttachmentFormat = kEfbDepth;
    VkGraphicsPipelineCreateInfo pi = vk_struct<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    pi.pNext = &ri, pi.stageCount = 2, pi.pStages = stages, pi.pVertexInputState = &vin, pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vp, pi.pRasterizationState = &rs, pi.pMultisampleState = &ms, pi.pDepthStencilState = &ds;
    pi.pColorBlendState = &cb, pi.pDynamicState = &dy, pi.layout = g.layout;
    VkPipeline p;
    vk_check(vkCreateGraphicsPipelines(g.device, g.pipeline_cache, 1, &pi, nullptr, &p), "vkCreateGraphicsPipelines");
    return p;
}

// The configurations met before (pipelines.keys beside pipelines.bin): the
// pipeline cache makes a compile quick (45 ms to 0.1 ms) but only once it is
// asked for, on first use, in the frame. At start a background thread makes
// every pipeline the list names, so play doesn't stop for them at all. A
// configuration never met before still compiles when first drawn (there is
// no other shader to draw it with meanwhile).
constexpr uint32_t kKeysMagic = 0x314B5051u;  // "QPK1"
constexpr size_t kKeyWords = 1 + kSpecCount;   // the blend word, then the specialisation constants

std::filesystem::path pipeline_keys_path() {
    const std::filesystem::path dir = game_data_dir();
    return dir.empty() ? dir : dir / "pipelines.keys";
}

// The list as read at start, plus what this run made, and what is new since the last save:
// written with the cache (pipeline_saves.hpp).
PipelineSaves<PipelineKey> g_pipeline_keys;
// One save at a time: the file thread's every 5 s, and the one as the program ends
// (save_pipelines_at_exit), on the main thread for a window closed or on whichever game thread
// ended the game. Held while the files are written; the game's thread never takes it.
std::mutex g_pipeline_save_lock;
// The background thread's pipelines, taken into g.pipelines when first used.
std::mutex g_prebuilt_lock;
std::unordered_map<PipelineKey, VkPipeline, PipelineKeyHash> g_prebuilt;

void load_pipeline_keys() {
    const std::filesystem::path path = pipeline_keys_path();
    if (path.empty()) return;
    std::ifstream f(path, std::ios::binary);
    uint32_t head[2] = {};
    if (!f.read(reinterpret_cast<char*>(head), sizeof head) || head[0] != kKeysMagic || head[1] != kKeyWords) return;
    std::array<uint32_t, kKeyWords> w;
    std::vector<PipelineKey> read;
    while (f.read(reinterpret_cast<char*>(w.data()), sizeof w)) {
        PipelineKey k;
        k.blend = w[0];
        std::copy(w.begin() + 1, w.end(), k.spec.v.begin());
        read.push_back(k);
    }
    g_pipeline_keys.load(std::move(read));
}

bool save_pipeline_keys(const std::vector<PipelineKey>& list) {
    const std::filesystem::path path = pipeline_keys_path();
    if (path.empty()) return true;
    const uint32_t head[2] = {kKeysMagic, uint32_t(kKeyWords)};
    std::string bytes(reinterpret_cast<const char*>(head), sizeof head);
    for (const PipelineKey& k : list) {
        std::array<uint32_t, kKeyWords> w;
        w[0] = k.blend;
        std::copy(k.spec.v.begin(), k.spec.v.end(), w.begin() + 1);
        bytes.append(reinterpret_cast<const char*>(w.data()), sizeof w);
    }
    return write_data_file_atomically(path, bytes);
}

// Both, when there's something new; after three failures in a row (a read-only or full folder)
// it's said once and not tried again.
void save_pipelines(bool list_only = false) {
    const std::lock_guard l(g_pipeline_save_lock);
    if (!g.pipeline_cache) return;  // (the device lost, none made since: saved once there is one)
    PipelineSaves<PipelineKey>::Taken taken;
    if (g.pipeline_saves.given_up() || !g_pipeline_keys.take(taken, list_only)) return;
    const bool keys = !taken.keys || save_pipeline_keys(taken.list);
    bool cache = true;
    try {
        if (taken.cache) cache = save_pipeline_cache();
    } catch (const std::bad_alloc&) {  // (tens of megabytes: tried again later, as a failed write is)
        cache = false;
    }
    g_pipeline_keys.written(taken, keys, cache);
    if (g.pipeline_saves.record(keys && cache))
        std::fprintf(stderr, "qilin_run: Vulkan: the pipelines can't be saved in %s (a read-only or full folder?): not tried again this session\n",
                     utf8_path(pipeline_cache_path().parent_path()).c_str());
}

// The precompiling thread, followed so a start-up that fails after it began (the copy pipeline,
// the swapchain: init_vulkan) stops it and waits for it before returning: the program then ended
// with it still making pipelines on the device, its static destructors run under it. Never
// destroyed (the program ends by _Exit with the thread perhaps still going).
struct Precompiling {
    std::mutex lock;
    std::condition_variable ended;
    bool running = false;
    std::atomic<bool> stop{false};
};
Precompiling& precompiling() {
    static Precompiling* const p = new Precompiling;
    return *p;
}
void stop_precompiling() {
    Precompiling& p = precompiling();
    p.stop.store(true);
    std::unique_lock l(p.lock);
    p.ended.wait(l, [&p] { return !p.running; });
}

void start_precompiling() {
    precompiling().stop.store(false);
    // (Once: made again after a lost device, the list has this run's as well.)
    if (static bool read = false; !std::exchange(read, true)) load_pipeline_keys();
    std::vector<PipelineKey> seeds;
    for (const PipelineSeed& seed : kPipelineSeeds) {
        PipelineKey& k = seeds.emplace_back();
        k.blend = kSeedBlend;
        k.spec.v[kSpecStages] = seed.stages;
        for (uint32_t i = 0; i < seed.stages; ++i) std::copy_n(seed.stage[i], 4, k.spec.v.begin() + kSpecStage0 + i * 4);
        k.spec.v[kSpecSwaps] = seed.swaps, k.spec.v[kSpecAlphaCompare] = seed.alpha_compare;
    }
    g_pipeline_keys.seed(seeds);
    std::vector<PipelineKey> known = g_pipeline_keys.known();
    if (known.empty()) return;
    auto precompile = [keys = std::move(known)] {
        struct Ended {
            ~Ended() {
                Precompiling& p = precompiling();
                {
                    const std::lock_guard l(p.lock);
                    p.running = false;
                }
                p.ended.notify_all();
            }
        } ended;
        const auto start = std::chrono::steady_clock::now();
        size_t made = 0;
        try {
            for (const PipelineKey& k : keys) {
                if (precompiling().stop.load(std::memory_order_relaxed)) break;  // (the start-up failed)
                if (((k.blend >> 24) & 1) && !g.frag_ztex) continue;  // (a Z texture met with other shaders)
                {
                    std::lock_guard l(g_prebuilt_lock);
                    if (g_prebuilt.contains(k)) continue;
                }
                const VkPipeline p = build_pipeline(k);
                std::lock_guard l(g_prebuilt_lock);
                if (g_prebuilt.emplace(k, p).second) ++made;
                else vkDestroyPipeline(g.device, p, nullptr);  // the game made it meanwhile (never bound: safe)
            }
        } catch (const DeviceLost&) {
            note_lost();
            return;
        } catch (const Stop&) {
            // A configuration the driver refuses now (a new driver?): the game
            // meets it on first use and stops there with the reason.
            std::fprintf(stderr, "qilin_run: precompiling pipelines stopped after %zu of %zu\n", made, keys.size());
            return;
        }
        if (!precompiling().stop.load(std::memory_order_relaxed)) g_pipeline_keys.made_ahead();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::fprintf(stderr, "qilin_run: %zu pipelines made ahead in %.0f ms\n", made, ms);
    };
    {
        const std::lock_guard l(precompiling().lock);
        precompiling().running = true;
    }
    try {
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
        // MoltenVK translates each pipeline's shaders on the thread that makes
        // it; a thread of our own here, not the system's 512 KB one. Android's
        // drivers compile them there too, and its threads get about 1 MB.
        start_guest_thread(std::move(precompile));
#else
        std::thread(std::move(precompile)).detach();
#endif
    } catch (const std::system_error&) {
        const std::lock_guard l(precompiling().lock);
        precompiling().running = false;  // (never started)
        std::fprintf(stderr, "qilin_run: the system gives no thread to make pipelines ahead: each is made when it is first drawn with\n");
    }
}

VkPipeline pipeline(const PipelineKey& pk) {
    if (auto it = g.pipelines.find(pk); it != g.pipelines.end()) return it->second;
    {
        std::lock_guard l(g_prebuilt_lock);
        if (auto it = g_prebuilt.find(pk); it != g_prebuilt.end()) {
            const VkPipeline p = it->second;
            g.pipelines.emplace(pk, p);
            return p;
        }
    }
    const Timed timed(Section::Pipeline);
    const VkPipeline p = build_pipeline(pk);
    g.pipelines.emplace(pk, p);
    {
        // Made here: the background thread (if still going) skips it.
        std::lock_guard l(g_prebuilt_lock);
        g_prebuilt.emplace(pk, p);
    }
    g_pipeline_keys.made(pk);  // (a moment's lock: a save in progress doesn't hold it)
    return p;
}

// A texture map's sampler, from the texture object's mode words as the
// SDK's GXInitTexObjLOD packs them: mode0 has the wraps (bits 0-3), the
// magnification filter (bit 4), the minification filter's hardware code
// (bits 5-7: bit 2 linear, bits 0-1 mipmapped, bit 1 linear between levels;
// the SDK's table maps GX_NEAR..GX_LIN_MIP_LIN to 0, 4, 1, 5, 2, 6) and the
// LOD bias times 32 (bits 9-16, signed); mode1 the minimum and maximum LOD
// times 16. APPROX: edge LOD, anisotropy and the bias clamp aren't modelled.
// `finer`: how many levels larger than the game's texture the image is (a
// texture pack's replacement 4x as wide: 2), so the maximum LOD reaches as
// far down its chain as the game's reaches down its own, in sixteenths.
VkSampler sampler(uint32_t mode0, uint32_t mode1 = 0, uint32_t levels = 1, uint32_t finer = 0) {
    finer = std::min(finer, 255u);
    const uint64_t key = (mode0 & 0x1FEFFu) | uint64_t(mode1 & 0xFFFFu) << 32 | uint64_t(levels & 0xFF) << 48 | uint64_t(finer) << 56;
    if (auto it = g.samplers.find(key); it != g.samplers.end()) return it->second;
    auto wrap = [](uint32_t w) {  // (3, which the SDK doesn't name, clamps, as in Punch-Out QilinRecomp)
        return w == 0 || w > 2 ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
               : w == 1 ? VK_SAMPLER_ADDRESS_MODE_REPEAT
                        : VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    };
    VkSamplerCreateInfo si = vk_struct<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
    const uint32_t min_code = (mode0 >> 5) & 7;
    si.magFilter = (mode0 >> 4) & 1 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    si.minFilter = min_code & 4 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    si.mipmapMode = min_code & 2 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = wrap(mode0 & 3), si.addressModeV = wrap((mode0 >> 2) & 3);
    si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    // Anisotropic filtering (a setting, beyond the console) where GX filters linearly.
    if (g.max_anisotropy > 1 && (min_code & 4)) si.anisotropyEnable = VK_TRUE, si.maxAnisotropy = g.max_anisotropy;
    if ((min_code & 3) && levels > 1) {
        si.maxLod = std::min(float(((mode1 >> 8) & 0xFF) + finer) / 16.0f, float(levels - 1));
        si.minLod = std::min(float(mode1 & 0xFF) / 16.0f, si.maxLod);  // Vulkan needs minLod <= maxLod
        // GX's -4 to +3.97, within what the GPU takes (VUID-VkSamplerCreateInfo-mipLodBias-01069:
        // Vulkan promises only 2; most GPUs take 15 or more).
        si.mipLodBias = std::clamp(float(static_cast<int8_t>((mode0 >> 9) & 0xFF)) / 32.0f, -g.max_lod_bias, g.max_lod_bias);
    }
    VkSampler s;
    vk_check(vkCreateSampler(g.device, &si, nullptr, &s), "vkCreateSampler");
    g.samplers.emplace(key, s);
    return s;
}
// sampler()'s `finer` for an image drawn in place of a texture map's texture: a mipmapped
// replacement larger than the game's (in sixteenths of a level; 0 for one the same size, smaller,
// or with one level, an EFB copy's).
uint32_t finer_levels(const Image& im, const TexMap& t) {
    if (im.levels <= 1 || !t.width || !t.height || (im.w <= t.width && im.h <= t.height)) return 0;
    const float ratio = std::max(float(im.w) / float(t.width), float(im.h) / float(t.height));
    return static_cast<uint32_t>(std::lround(std::log2(ratio) * 16.0f));
}

// The copy pass: one triangle into an RGBA8 target, the EFB read with
// texelFetch, the rectangle and conversion as push constants.
void create_copy_pipeline() {
    VkDescriptorSetLayoutBinding b{};
    b.binding = 0, b.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, b.descriptorCount = 1;
    b.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo li = vk_struct<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    li.bindingCount = 1, li.pBindings = &b;
    vk_check(vkCreateDescriptorSetLayout(g.device, &li, nullptr, &g.copy_set_layout), "vkCreateDescriptorSetLayout");
    const VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(CopyBlock)};
    VkPipelineLayoutCreateInfo pl = vk_struct<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    pl.setLayoutCount = 1, pl.pSetLayouts = &g.copy_set_layout, pl.pushConstantRangeCount = 1, pl.pPushConstantRanges = &push;
    vk_check(vkCreatePipelineLayout(g.device, &pl, nullptr, &g.copy_layout), "vkCreatePipelineLayout");
    g.copy_vert = shader(k_copy_vert, sizeof k_copy_vert);
    g.copy_frag = shader(k_copy_frag, sizeof k_copy_frag);

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT, stages[0].module = g.copy_vert, stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT, stages[1].module = g.copy_frag, stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vin = vk_struct<VkPipelineVertexInputStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
    VkPipelineInputAssemblyStateCreateInfo ia = vk_struct<VkPipelineInputAssemblyStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = vk_struct<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
    vp.viewportCount = 1, vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = vk_struct<VkPipelineRasterizationStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
    rs.polygonMode = VK_POLYGON_MODE_FILL, rs.cullMode = VK_CULL_MODE_NONE, rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = vk_struct<VkPipelineMultisampleStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState att{};
    att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb = vk_struct<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
    cb.attachmentCount = 1, cb.pAttachments = &att;
    const VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy = vk_struct<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
    dy.dynamicStateCount = 2, dy.pDynamicStates = dyn;
    VkPipelineRenderingCreateInfo ri = vk_struct<VkPipelineRenderingCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
    const VkFormat target = VK_FORMAT_R8G8B8A8_UNORM;
    ri.colorAttachmentCount = 1, ri.pColorAttachmentFormats = &target;
    VkGraphicsPipelineCreateInfo pi = vk_struct<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    pi.pNext = &ri, pi.stageCount = 2, pi.pStages = stages, pi.pVertexInputState = &vin, pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vp, pi.pRasterizationState = &rs, pi.pMultisampleState = &ms, pi.pColorBlendState = &cb;
    pi.pDynamicState = &dy, pi.layout = g.copy_layout;
    vk_check(vkCreateGraphicsPipelines(g.device, VK_NULL_HANDLE, 1, &pi, nullptr, &g.copy_pipeline), "vkCreateGraphicsPipelines");

    const VkShaderModule clear_frag = shader(k_clear_frag, sizeof k_clear_frag);
    stages[1].module = clear_frag;
    const VkPipelineDepthStencilStateCreateInfo ds =
        vk_struct<VkPipelineDepthStencilStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
    ri.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;
    pi.pDepthStencilState = &ds;
    att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
    vk_check(vkCreateGraphicsPipelines(g.device, VK_NULL_HANDLE, 1, &pi, nullptr, &g.clear_rgb), "vkCreateGraphicsPipelines");
    att.colorWriteMask = VK_COLOR_COMPONENT_A_BIT;
    vk_check(vkCreateGraphicsPipelines(g.device, VK_NULL_HANDLE, 1, &pi, nullptr, &g.clear_alpha), "vkCreateGraphicsPipelines");
    vkDestroyShaderModule(g.device, clear_frag, nullptr);
    VkSamplerCreateInfo si = vk_struct<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
    si.magFilter = si.minFilter = VK_FILTER_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    vk_check(vkCreateSampler(g.device, &si, nullptr, &g.efb_sampler), "vkCreateSampler");
}

// GX's copy formats (gx.hpp's copy_format_of): how the copy shader converts, and the texture
// format of the same size in memory (for the guest-bytes hash).
CopyFormat copy_format(uint32_t f) {
    const CopyFormat cf = copy_format_of(f);
    return cf;
}

// ---- frames ----
Frame& cur() { return g.frames[g.frame]; }  // the game side's frame slot (its rings)
void reset(Ring& r);
VkDescriptorSet allocate_set(Frame& f, VkDescriptorSetLayout layout);

// QILIN_FRAME_STATS=N: every Nth frame's picture read back and summed up
// (numbers only), to tell a drawn frame from an empty one without looking at
// it. QILIN_FRAME_DUMP=<folder>: those frames written there too, as
// frame_<n>.bmp (every 60th without QILIN_FRAME_STATS);
// QILIN_FRAME_DUMP_FROM=<frame>: none before that one (a dense dump of one
// stretch). The readback is looked at a frame later, when the renderer waits
// on that frame's fence anyway: sampling never stalls the game (it did, and
// halved the frame rate of densely sampled runs).
const char* dump_dir() {
    static const char* d = [] {
        const char* v = std::getenv("QILIN_FRAME_DUMP");
        return v && *v ? v : nullptr;
    }();
    return d;
}
// A whole number from the environment, or `otherwise` with a message for anything else ("60x",
// "-1", "abc" read as 0 or a huge count before, and a dump or stats run silently did nothing).
uint64_t env_count(const char* name, uint64_t otherwise) {
    const char* v = std::getenv(name);
    if (!v || !*v) return otherwise;
    char* end = nullptr;
    errno = 0;
    const unsigned long long n = std::strtoull(v, &end, 10);
    if (*v == '-' || end == v || *end || errno == ERANGE) {
        std::fprintf(stderr, "qilin_run: %s=%s isn't a whole number: left at %llu\n", name, v, static_cast<unsigned long long>(otherwise));
        return otherwise;
    }
    return n;
}
uint32_t sample_every() {
    static const uint32_t n = [] {
        const uint64_t every = env_count("QILIN_FRAME_STATS", dump_dir() ? 60u : 0u);
        return static_cast<uint32_t>(std::min<uint64_t>(every, UINT32_MAX));
    }();
    return n;
}
void write_bmp(const char* dir, uint64_t number, const uint8_t* rgba, uint32_t w, uint32_t h);
void sample_frame(Frame& f) {  // its fence has signalled
    f.sampled = false;
    const uint32_t rw = f.sample_w, rh = f.sample_h;
    uint64_t lit = 0, sum[3] = {};
    uint8_t seen[4096] = {};
    uint32_t colours = 0;
    for (uint32_t i = 0; i < rw * rh; ++i) {
        const uint8_t* p = f.readback.map + 4 * size_t(i);
        if (p[0] | p[1] | p[2]) ++lit;
        for (unsigned k = 0; k < 3; ++k) sum[k] += p[k];
        const uint32_t bucket = uint32_t(p[0] >> 4) << 8 | uint32_t(p[1] >> 4) << 4 | uint32_t(p[2] >> 4);
        if (!seen[bucket]) seen[bucket] = 1, ++colours;
    }
    const double n = double(rw) * rh;
    std::fprintf(stderr, "qilin_run: frame %llu: %ux%u, %.1f%% not black, mean colour %.0f %.0f %.0f, %u colour buckets\n",
                 static_cast<unsigned long long>(f.sample_number), rw, rh, 100.0 * double(lit) / n, double(sum[0]) / n,
                 double(sum[1]) / n, double(sum[2]) / n, colours);
    static const uint64_t dump_from = env_count("QILIN_FRAME_DUMP_FROM", 0);
    if (dump_dir() && f.sample_number >= dump_from) write_bmp(dump_dir(), f.sample_number, f.readback.map, rw, rh);
}

// F9's capture (gx_vulkan.hpp): the display copies still to read back, and
// the pictures read. A new capture (or none) starts a new generation, and
// a picture of an older one is dropped when it comes. The game's thread
// marks and takes them, the main thread asks and collects.
struct Capture {
    std::mutex m;
    unsigned wanted = 0;
    uint64_t generation = 0;
    std::vector<Picture> taken;
    // read_shown_picture's command buffer and fence, made the first time
    // (with the render thread between commands: the command pool is its).
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool gpu_hung = false;  // a read that never finished: its command buffer may still be pending
} g_capture;
std::atomic<uint64_t> g_frames_shown{0};

// At a present (VIFlush): whether F9 wants this picture (then it's read back with the frame).
bool capture_this_frame(Frame& f, uint32_t rw, uint32_t rh) {
    std::lock_guard l(g_capture.m);
    if (!g_capture.wanted) return false;
    --g_capture.wanted;
    f.captured = true, f.capture_w = rw, f.capture_h = rh, f.capture_generation = g_capture.generation;
    return true;
}
void deliver_capture(Frame& f) {  // its fence has signalled
    f.captured = false;
    std::lock_guard l(g_capture.m);
    if (f.capture_generation != g_capture.generation) return;
    Picture p;
    p.width = f.capture_w, p.height = f.capture_h;
    p.rgba.assign(f.readback.map, f.readback.map + size_t(p.width) * p.height * 4);
    g_capture.taken.push_back(std::move(p));
}

// ---- the render thread ----
// The game's thread (GX's calls) decides everything and fills the frame's
// buffers: vertices transformed, uniform blocks, textures checked against
// guest memory and decoded into the upload ring, images made, pipelines
// chosen, draws batched. Everything that records or submits GPU commands
// runs on the render thread, from a queue of commands in the order the
// game's thread made them: descriptor sets, draws, uploads' copies, clears,
// the EFB's copies, then acquire, submit and present (and the vblank lock).
// So the driver's work, the costliest part of a draw, runs beside the
// game's code rather than in it.
//
// Ownership: the rings, the texture and copy maps, images' creation, the
// garbage list and the samplers are the game side's; command buffers,
// descriptor pools, the rendering state and the swapchain the render
// thread's (`r_` functions). Before reusing a frame slot the game side waits
// until the render thread has submitted that slot's last frame, then its
// fence. Before the menu parks the game, and before the main thread draws
// the paused picture or changes the display, the queue is drained. A
// failure on the render thread (a Vulkan call) is handed to the next call on
// the game side, which stops with it.
using Command = std::function<void()>;
struct RenderQueue {
    std::mutex m;
    std::condition_variable work;
    FineCondition done;              // (begin_frame waits for it a millisecond at a time)
    std::vector<Command> queued;     // published, not yet run
    bool busy = false;               // the render thread is running commands
    uint64_t frames_submitted = 0;   // frames whose end it has run
    std::exception_ptr error;        // what stopped it
} g_rq;
std::vector<Command> g_pending;          // the producing side's, not yet published
std::atomic<uint64_t> g_presented{0};    // frames presented (the render thread's count)
constexpr size_t kPublishEvery = 64;     // commands handed over at a time (and at each frame's end)

void publish() {
    if (g_pending.empty()) return;
    {
        std::lock_guard l(g_rq.m);
        if (g_rq.error) std::rethrow_exception(g_rq.error);
        for (Command& c : g_pending) g_rq.queued.push_back(std::move(c));
    }
    g_pending.clear();
    g_rq.work.notify_one();
}
void record(Command c) {
    g_pending.push_back(std::move(c));
    if (g_pending.size() >= kPublishEvery) publish();
}
// Everything handed over has run.
void drain() {
    publish();
    std::unique_lock l(g_rq.m);
    // (The window's thread too, under the open menu: the driver may ask its window something meanwhile.)
    qilin::wait_answering(g_rq.done, l, [] { return g_rq.error || (g_rq.queued.empty() && !g_rq.busy); });
    if (g_rq.error) std::rethrow_exception(g_rq.error);
}
// The render thread has run the end of `frames` frames.
void wait_submitted(uint64_t frames) {
    publish();
    std::unique_lock l(g_rq.m);
    qilin::wait_answering(g_rq.done, l, [frames] { return g_rq.error || g_rq.frames_submitted >= frames; });
    if (g_rq.error) std::rethrow_exception(g_rq.error);
}
void note_frame_submitted() {
    {
        std::lock_guard l(g_rq.m);
        ++g_rq.frames_submitted;
    }
    g_rq.done.notify_all();
}

std::atomic<bool> g_hold{false};  // (a test's: hold_render_thread)
void render_loop() {
    // The game's threads' scheduling class: it presents, and the vblank
    // lock times its presents (at normal priority their spread went from
    // 0.2 to 2 ms and frames missed their vblanks).
    game_thread_started();
    set_thread_role("the render thread");  // for a crash report
    prepare_crash_stack();
    std::vector<Command> work;
    for (;;) {
        {
            std::unique_lock l(g_rq.m);
            g_rq.busy = false;
            g_rq.done.notify_all();
            g_rq.work.wait(l, [] { return !g_rq.error && !g_rq.queued.empty(); });
            work.swap(g_rq.queued);
            g_rq.busy = true;
        }
        while (g_hold.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        try {
            for (Command& c : work) c();
        } catch (const DeviceLost&) {
            // The game side takes the error at its next call and draws nothing more. This thread waits
            // for the device made again (start_again), with new work.
            {
                std::lock_guard l(g_rq.m);
                g_rq.error = std::current_exception();
            }
            note_lost();
        } catch (...) {
            {
                std::lock_guard l(g_rq.m);
                g_rq.error = std::current_exception();
                g_rq.busy = false;
            }
            g_rq.done.notify_all();
            return;  // nothing more is run; the game side stops with the error
        }
        work.clear();
    }
}

// ---- the render thread's side ----
// The frame's descriptor sets for draws, by what they hold (the uniform
// ring's buffer, the textures and samplers; the block's place in the ring is
// the dynamic offset): a flat open-addressing table, emptied at each frame's
// start (its pool is reset then) by a new generation. Most of a frame's
// draws share a few sets (a layout's panes, a font's glyphs), each written
// once. The render thread's. Every image and sampler a set names lives
// at least until the frame is done (images are retired to the garbage list,
// samplers remade only with the renderer drained, at a frame's end).
struct SetKey {
    VkBuffer ubo;
    VkImageView views[8];
    VkSampler samps[8];
};
static_assert(std::is_trivially_copyable_v<SetKey>);
struct SetCache {
    static constexpr uint32_t kSlots = 1024, kMost = 768;  // past kMost in a frame, sets aren't kept (a fresh one each)
    struct Entry {
        uint64_t generation = 0;
        SetKey key;
        VkDescriptorSet set;
    };
    std::array<Entry, kSlots> table{};
    uint64_t generation = 1;
    uint32_t count = 0;
    void clear() { ++generation, count = 0; }
} g_sets;

unsigned g_rslot = 0;      // the frame slot being recorded
// The picture last shown (last_frame) has been changed by commands not yet
// submitted: its layout as recorded isn't yet the GPU's (read_shown_picture).
bool g_last_frame_unsubmitted = false;
bool g_rendering = false;  // inside a rendering pass on the EFB
// The EFB's passes. Loading and storing the whole of both images each time costs a phone's GPU (which draws in
// its own small memory) more than most draws. So the draws are kept (g_pass) until something else needs the
// EFB, and their pass is recorded when all of it is known (r_end_rendering): it covers what is drawn and cleared
// and no more, and doesn't write back a depth that the copy after it clears unread. What a copy clears is owed, done
// as the next pass begins instead of in one of its own (r_clear; r_settle where a copy reads it before that).
// The picture is the same as with QILIN_EFB_PASSES=whole, where every pass covers the whole EFB, begins with its
// first draw, is written back whole, and clears are done at once.
struct Owed {
    bool is = false;
    VkRect2D rect{};
    VkClearValue value{};
};
Owed g_owed_color, g_owed_depth;
std::atomic<uint64_t> g_efb_passes{0}, g_efb_read{0}, g_efb_written{0};  // (efb_traffic)
bool whole_passes() {
    static const bool on = [] { const char* e = std::getenv("QILIN_EFB_PASSES"); return e && std::strcmp(e, "whole") == 0; }();
    return on;
}
bool covers(const VkRect2D& a, const VkRect2D& b) {  // all of `b` is in `a`
    return !b.extent.width || !b.extent.height ||
           (a.offset.x <= b.offset.x && a.offset.y <= b.offset.y && a.offset.x + int64_t(a.extent.width) >= b.offset.x + int64_t(b.extent.width) &&
            a.offset.y + int64_t(a.extent.height) >= b.offset.y + int64_t(b.extent.height));
}
VkRect2D joined(const VkRect2D& a, const VkRect2D& b) {  // the least rectangle around both
    if (!a.extent.width || !a.extent.height) return b;
    if (!b.extent.width || !b.extent.height) return a;
    const int32_t x = std::min(a.offset.x, b.offset.x), y = std::min(a.offset.y, b.offset.y);
    const int32_t x1 = std::max(a.offset.x + int32_t(a.extent.width), b.offset.x + int32_t(b.extent.width));
    const int32_t y1 = std::max(a.offset.y + int32_t(a.extent.height), b.offset.y + int32_t(b.extent.height));
    return {{x, y}, {uint32_t(x1 - x), uint32_t(y1 - y)}};
}
struct Recorded {          // what this rendering pass has bound and set
    bool valid = false;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    uint32_t ubo_offset = 0;  // the set's dynamic offset
    VkViewport vp{};
    VkRect2D sc{};
    VkCullModeFlags cull = 0;
    VkBool32 ztest = VK_FALSE, zwrite = VK_FALSE;
    VkCompareOp zop = VK_COMPARE_OP_NEVER;
} g_rec;
Frame& rcur() { return g.frames[g_rslot]; }

void r_begin_frame(unsigned slot, bool fresh) {
    g_rslot = slot;
    Frame& f = rcur();
    for (VkDescriptorPool p : f.pools) vk_check(vkResetDescriptorPool(g.device, p, 0), "vkResetDescriptorPool");
    f.pool = 0, f.sets = 0;
    g_sets.clear();  // (the sets came from the pools just reset)
    VkCommandBufferBeginInfo bi = vk_struct<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk_check(vkResetCommandBuffer(f.cb, 0), "vkResetCommandBuffer");
    vk_check(vkBeginCommandBuffer(f.cb, &bi), "vkBeginCommandBuffer");
    g_rendering = false, g_rec.valid = false;
    f.stamped = g.timestamps && (profiling() || g_time_gpu.load(std::memory_order_relaxed));
    if (f.stamped) {
        vkCmdResetQueryPool(f.cb, g.timestamps, slot * 2, 2);
        vkCmdWriteTimestamp2(f.cb, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, g.timestamps, slot * 2);
    }
    if (fresh) {  // new EFB images: black, depth at the far plane (GX's clear Z default)
        g_owed_color = g_owed_depth = Owed{};  // (the old ones')
        const VkClearColorValue black{};
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        transition(f.cb, g.efb_color, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        vkCmdClearColorImage(f.cb, g.efb_color.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
        transition(f.cb, g.last_frame, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        vkCmdClearColorImage(f.cb, g.last_frame.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
        g_last_frame_unsubmitted = true;
        transition(f.cb, g.efb_depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT);
        const VkClearDepthStencilValue far{1.0f, 0};
        const VkImageSubresourceRange depth_range{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        vkCmdClearDepthStencilImage(f.cb, g.efb_depth.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &far, 1, &depth_range);
        writes_done(f.cb);  // (last_frame stays TRANSFER_DST for the frame's copy into it)
    }
}

void r_end_pass() {
    if (!g_rendering) return;
    vkCmdEndRendering(rcur().cb);
    g_rendering = false;
    g_rec.valid = false;
}

// A pass over `area`, which what is owed lies in: a clear of just that area is the pass' load, a smaller one is done in it.
// `keep_depth`: how the depth is left, in memory as the draws make it (STORE), as it was there (NONE: nothing writes it), or
// anyhow (DONT_CARE: it is cleared before anything reads it).
void r_begin_pass(const VkRect2D& area, VkAttachmentStoreOp keep_depth = VK_ATTACHMENT_STORE_OP_STORE) {
    g_rec.valid = false;  // a new pass: everything is set again
    VkCommandBuffer cb = rcur().cb;
    // After a pass that only cleared (clear_efb) nothing has changed the layouts, so no transition stands
    // between its writes and this pass, which loads them.
    if (g.efb_color.layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL || g.efb_depth.layout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL) writes_done(cb);
    transition(cb, g.efb_color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    transition(cb, g.efb_depth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT);
    VkRenderingAttachmentInfo color = vk_struct<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
    color.imageView = g.efb_color.view, color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo depth = color;
    depth.imageView = g.efb_depth.view, depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    VkRenderingInfo ri = vk_struct<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
    ri.renderArea = area, ri.layerCount = 1;
    ri.colorAttachmentCount = 1, ri.pColorAttachments = &color, ri.pDepthAttachment = &depth;
    const uint64_t bytes = uint64_t(area.extent.width) * area.extent.height * 4;
    const auto load = [&](const Owed& owed, VkRenderingAttachmentInfo& a) {
        if (owed.is && covers(owed.rect, area)) a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, a.clearValue = owed.value;
        else g_efb_read.fetch_add(bytes, std::memory_order_relaxed);
    };
    if (g_owed_depth.is && keep_depth == VK_ATTACHMENT_STORE_OP_NONE) keep_depth = VK_ATTACHMENT_STORE_OP_STORE;  // (the clear writes it)
    depth.storeOp = keep_depth;
    load(g_owed_color, color), load(g_owed_depth, depth);
    g_efb_passes.fetch_add(1, std::memory_order_relaxed);
    g_efb_written.fetch_add(keep_depth == VK_ATTACHMENT_STORE_OP_STORE ? 2 * bytes : bytes, std::memory_order_relaxed);
    vkCmdBeginRendering(cb, &ri);
    g_rendering = true;
    const auto clear = [&](Owed& owed, const VkRenderingAttachmentInfo& a, VkImageAspectFlags aspect) {
        if (owed.is && a.loadOp != VK_ATTACHMENT_LOAD_OP_CLEAR) {
            const VkClearAttachment ca{aspect, 0, owed.value};
            const VkClearRect r{owed.rect, 0, 1};
            vkCmdClearAttachments(cb, 1, &ca, 1, &r);
        }
        owed.is = false;
    };
    clear(g_owed_color, color, VK_IMAGE_ASPECT_COLOR_BIT), clear(g_owed_depth, depth, VK_IMAGE_ASPECT_DEPTH_BIT);
}
VkRect2D owed_area() { return joined(g_owed_color.is ? g_owed_color.rect : VkRect2D{}, g_owed_depth.is ? g_owed_depth.rect : VkRect2D{}); }
// QILIN_EFB_PASSES=whole: the pass a draw is made in, begun with the first.
void r_begin_whole() {
    if (!g_rendering) r_begin_pass({{0, 0}, {kEfbWidth * g.scale, kEfbHeight * g.scale}});
}
// The clears owed done now, in a pass of their own. (Outside one: none is owed inside.)
void r_settle() {
    if (!g_owed_color.is && !g_owed_depth.is) return;
    r_begin_pass(owed_area());
    r_end_pass();
}
// A clear of `rect`, owed to the next pass. One owed before that this one doesn't cover is done first.
void r_clear(Owed& owed, const VkRect2D& rect, const VkClearValue& value) {
    if (owed.is && !covers(rect, owed.rect)) r_settle();
    owed = {true, rect, value};
}

// ---- the game's side of a frame ----
void retire_idle_copies();
// The system is short of memory (SDL_EVENT_LOW_MEMORY: a phone's, which ends the app next): the textures the last
// two frames didn't draw with go now, not after ten seconds. They are made again from the game's memory if drawn.
std::atomic<bool> g_low_memory{false};
void give_back_textures() {
    if (!g_low_memory.exchange(false, std::memory_order_relaxed)) return;
    const size_t had = g.textures.size();
    std::erase_if(g.textures, [](auto& e) {
        if (e.second.last_used + kFrames > g.frame_number) return false;
        for (const Image& im : {e.second.image, e.second.composite})
            if (im.img) g.garbage.emplace_back(g.frame_number, im);
        return true;
    });
    std::fprintf(stderr, "qilin_run: the system is short of memory: %zu of %zu textures given back\n", had - g.textures.size(), had);
}
// The wait for the slot the next frame takes, with the interrupts taken where they can be: at GXBegin
// (Renderer::before_draw), and in begin_frame for what begins a frame without one (a display list, a
// copy). A frame is nearly always begun by a draw, and that by its last vertex's store, where none can
// be taken: waited for only there, every wait held the game's sound for as long as it lasted.
void wait_for_frame_slot() {
    if (g.recording || bot::active()) return;
    // The slot is waited for with the game's interrupts still taken, a millisecond at a time:
    // the audio DMA every 3 ms, the retrace, the alarms. Held for the whole wait (the frame before
    // still behind the display's vblank, a slow GPU), they came after it at once, and the game's
    // sound with them, in bursts as long as the wait: a refresh, a graphics card or a power source
    // that lengthened it ran a short sound queue dry (#13). With nothing to wait for nothing is taken
    // here, and the lockstep bot's frames keep their order. A handler that begins the frame (or ends
    // it) is followed: the slot is looked at again.
    publish();
    const auto slot_free = [] {
        if (g.recording || g.frame_number < kFrames) return true;
        {
            std::lock_guard l(g_rq.m);
            if (g_rq.error) return true;  // (said by begin_frame's wait)
            if (g_rq.frames_submitted < g.frame_number - kFrames + 1) return false;
        }
        return vkWaitForFences(g.device, 1, &cur().fence, VK_TRUE, 0) != VK_TIMEOUT;
    };
    const auto step = [] {
        std::unique_lock l(g_rq.m);
        if (g_rq.frames_submitted < g.frame_number - kFrames + 1) {
            const uint64_t frames = g.frame_number - kFrames + 1;
            g_rq.done.wait_for(l, std::chrono::milliseconds(1), [frames] { return g_rq.error || g_rq.frames_submitted >= frames; });
            return;
        }
        l.unlock();
        (void)vkWaitForFences(g.device, 1, &cur().fence, VK_TRUE, 1'000'000);
    };
    (void)wait_taking_interrupts(slot_free, [] { take_due_interrupts(); }, step, 1000);  // (then begin_frame's waits)
}
void begin_frame() {
    if (g.recording) return;
    wait_for_frame_slot();
    if (g.recording) return;
    Frame& f = cur();
    const unsigned slot = g.frame;
    // This slot's last frame (kFrames ago) has been submitted, then done.
    if (g.frame_number >= kFrames) wait_submitted(g.frame_number - kFrames + 1);
    wait_fence(g.device, f.fence);
    vk_check(vkResetFences(g.device, 1, &f.fence), "vkResetFences");
    if (f.sampled) sample_frame(f);
    if (f.captured) deliver_capture(f);
    if (f.timed) {  // that frame's GPU work is done (its fence): read how long it took
        uint64_t ts[2] = {};
        if (vkGetQueryPoolResults(g.device, g.timestamps, slot * 2, 2, sizeof ts, ts, sizeof ts[0], VK_QUERY_RESULT_64_BIT) ==
            VK_SUCCESS) {
            const double ns = double(ts[1] - ts[0]) * g.timestamp_ns;
            note_gpu_frame(static_cast<uint64_t>(ns));
            const float ms = float(ns / 1e6), before = g_gpu_recent_ms.load(std::memory_order_relaxed);
            g_gpu_recent_ms.store(before > 0 ? before + (ms - before) / 16.0f : ms, std::memory_order_relaxed);
        }
        f.timed = false;
    }
    note_ring_peaks(f.vtx.demand, f.ubo.demand, f.upload.demand, f.sets);
    reset(f.vtx), reset(f.ubo), reset(f.upload);
    // Images retired two frames ago are no longer in use (their frame was
    // recorded, submitted and done).
    std::erase_if(g.garbage, [](auto& e) {
        if (e.first + kFrames > g.frame_number) return false;
        free_image(e.second);
        return true;
    });
    // Textures unused for a while go (scenes load into new places; keeping
    // them all would grow without bound): retired like any other image.
    if (g.frame_number % 60 == 0) {
        std::erase_if(g.textures, [](auto& e) {
            if (e.second.last_used + kTextureIdleFrames > g.frame_number) return false;
            for (const Image& im : {e.second.image, e.second.composite})
                if (im.img) g.garbage.emplace_back(g.frame_number, im);
            return true;
        });
        retire_idle_copies();
    }
    if (g_low_memory.load(std::memory_order_relaxed)) give_back_textures();
    // And past a count or a size (gx.hpp's textures_past_bound), the least recently drawn. (Up to
    // 64, even of GX's largest with every level, are within the size.
    // One put together with copies is as large as the picture's resolution makes it: looked at from the first on.)
    if (g.textures.size() > 64 || g_composites) {
        std::vector<CachedTexture> cached;
        std::vector<decltype(g.textures)::iterator> where;
        cached.reserve(g.textures.size()), where.reserve(g.textures.size());
        for (auto it = g.textures.begin(); it != g.textures.end(); ++it) {
            uint64_t bytes = 0;
            for (const Image& im : {it->second.image, it->second.composite})
                for (uint32_t l = 0; im.img && l < im.levels; ++l) bytes += uint64_t(std::max(1u, im.w >> l)) * std::max(1u, im.h >> l) * 4;
            cached.push_back({it->second.last_used, bytes}), where.push_back(it);
        }
        for (const size_t i : textures_past_bound(cached, g.frame_number)) {
            for (const Image& im : {where[i]->second.image, where[i]->second.composite})
                if (im.img) g.garbage.emplace_back(g.frame_number, im);
            g.textures.erase(where[i]);
        }
    }
    g.recording = true;
    const bool fresh = std::exchange(g.efb_fresh, false);
    record([slot, fresh] { r_begin_frame(slot, fresh); });
}

// ---- batching draws ----
// Consecutive draws with the same pipeline, textures, uniform block and
// dynamic state, whose vertices land next to each other in the vertex ring,
// become one vkCmdDraw: text is drawn a glyph at a time and a layout a pane
// at a time, and each draw used to cost a descriptor set, a uniform block
// and a dozen commands. Blending and depth within one draw follow the
// primitives' order, as separate draws do, so the picture is the same. The
// batch waits open until a draw that differs or anything else recorded: it
// is flushed in end_rendering (texture uploads, copies and the frame's end
// all pass through it) and before an EFB clear. Within a rendering pass,
// state the command buffer already has isn't set again (the render
// thread's g_rec).
struct Batch {
    bool open = false;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipeline alpha_pipeline = VK_NULL_HANDLE;  // draws the constant alpha alone (DstAlpha::Apart)
    bool alpha_last = false;                     // after the colour, not before
    VkBuffer ubo = VK_NULL_HANDLE;  // the uniform block, written by the game side
    VkDeviceSize ubo_offset = 0;
    DrawBlock block{};
    VkImageView views[8]{};
    VkSampler samps[8]{};
    VkViewport vp{};
    VkRect2D sc{};
    VkCullModeFlags cull = 0;
    VkBool32 ztest = VK_FALSE, zwrite = VK_FALSE;
    VkCompareOp zop = VK_COMPARE_OP_NEVER;
    VkBuffer vbuf = VK_NULL_HANDLE;
    VkDeviceSize voffset = 0;
    uint32_t count = 0;
} g_batch;
uint64_t g_batch_ubo_frame = 0;  // the frame (number + 1) g_batch.ubo's block was written in; 0: none

// What a batch's draw needs on the render thread (the block is in the ring).
struct BatchDraw {
    VkPipeline pipeline, alpha_pipeline;
    bool alpha_last;
    VkBuffer ubo;
    VkDeviceSize ubo_offset;
    VkImageView views[8];
    VkSampler samps[8];
    VkViewport vp;
    VkRect2D sc;
    VkCullModeFlags cull;
    VkBool32 ztest, zwrite;
    VkCompareOp zop;
    VkBuffer vbuf;
    VkDeviceSize voffset;
    uint32_t count;
};

uint32_t set_hash(const SetKey& k) {
    uint64_t h = 0xCBF29CE484222325ull;
    static_assert(sizeof(SetKey) % 8 == 0);  // handles are 64-bit: the key is whole words
    const auto* p = reinterpret_cast<const unsigned char*>(&k);
    for (size_t i = 0; i < sizeof(SetKey); i += 8) {
        uint64_t w;
        std::memcpy(&w, p + i, 8);
        h = std::rotl((h ^ w) * 0x9E3779B97F4A7C15ull, 29);
    }
    return static_cast<uint32_t>(h ^ (h >> 32));
}

VkDescriptorSet draw_set(Frame& f, const BatchDraw& b) {
    SetKey key;
    std::memset(&key, 0, sizeof key);
    key.ubo = b.ubo;
    std::memcpy(key.views, b.views, sizeof key.views);
    std::memcpy(key.samps, b.samps, sizeof key.samps);
    SetCache::Entry* slot = nullptr;
    for (uint32_t i = set_hash(key) % SetCache::kSlots, n = 0; n < SetCache::kSlots; i = (i + 1) % SetCache::kSlots, ++n) {
        SetCache::Entry& e = g_sets.table[i];
        if (e.generation != g_sets.generation) {
            slot = &e;
            break;
        }
        if (std::memcmp(&e.key, &key, sizeof key) == 0) return e.set;
    }
    const VkDescriptorSet set = allocate_set(f, g.set_layout);
    g_sets_written.fetch_add(1, std::memory_order_relaxed);
    VkDescriptorBufferInfo bi{b.ubo, 0, sizeof(DrawBlock)};
    VkDescriptorImageInfo ii[8];
    for (unsigned m = 0; m < 8; ++m) ii[m] = {b.samps[m], b.views[m], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w[2]{};
    w[0].sType = w[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[0].dstSet = set, w[0].dstBinding = 0, w[0].descriptorCount = 1;
    w[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, w[0].pBufferInfo = &bi;
    w[1].dstSet = set, w[1].dstBinding = 1, w[1].descriptorCount = 8;
    w[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w[1].pImageInfo = ii;
    vkUpdateDescriptorSets(g.device, 2, w, 0, nullptr);
    if (slot && g_sets.count < SetCache::kMost) {
        slot->generation = g_sets.generation, slot->key = key, slot->set = set;
        ++g_sets.count;
    }
    return set;
}

// The pass being put together (the render thread's): its draws in order, and the masked fills between them. Nothing
// else goes into the command buffer meanwhile but what the draws can come after (r_end_rendering says otherwise).
struct Fill {
    size_t before = 0;  // the draw it comes before
    VkPipeline pipeline = VK_NULL_HANDLE;
    std::array<float, 4> colour{};
    VkRect2D rect{};
};
struct Pass {
    std::vector<BatchDraw> draws;
    std::vector<Fill> fills;
    VkRect2D area{};            // what they reach
    bool writes_depth = false;
} g_pass;
void r_masked_fill(VkPipeline pipeline, const std::array<float, 4>& colour, const VkRect2D& r);

void r_put_draw(const BatchDraw& b) {
    Frame& f = rcur();
    const VkDescriptorSet set = draw_set(f, b);
    const auto ubo_offset = static_cast<uint32_t>(b.ubo_offset);  // (a ring is far below 4 GB)
    VkCommandBuffer cb = f.cb;
    const bool all = !g_rec.valid;
    if (all || g_rec.pipeline != b.pipeline) vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, b.pipeline);
    if (all || g_rec.set != set || g_rec.ubo_offset != ubo_offset)
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &set, 1, &ubo_offset);
    vkCmdBindVertexBuffers(cb, 0, 1, &b.vbuf, &b.voffset);
    if (all || std::memcmp(&g_rec.vp, &b.vp, sizeof b.vp) != 0) vkCmdSetViewport(cb, 0, 1, &b.vp);
    if (all || std::memcmp(&g_rec.sc, &b.sc, sizeof b.sc) != 0) vkCmdSetScissor(cb, 0, 1, &b.sc);
    if (all || g_rec.cull != b.cull) vkCmdSetCullMode(cb, b.cull);
    if (all) vkCmdSetFrontFace(cb, VK_FRONT_FACE_CLOCKWISE);  // GX's front faces are clockwise in Vulkan's framebuffer space
    if (all || g_rec.ztest != b.ztest) vkCmdSetDepthTestEnable(cb, b.ztest);
    if (all || g_rec.zwrite != b.zwrite) vkCmdSetDepthWriteEnable(cb, b.zwrite);
    if (all || g_rec.zop != b.zop) vkCmdSetDepthCompareOp(cb, b.zop);
    vkCmdDraw(cb, b.count, 1, 0, 0);
    g_rec.valid = true, g_rec.pipeline = b.pipeline, g_rec.set = set, g_rec.ubo_offset = ubo_offset;
    g_rec.vp = b.vp, g_rec.sc = b.sc, g_rec.cull = b.cull;
    g_rec.ztest = b.ztest, g_rec.zwrite = b.zwrite, g_rec.zop = b.zop;
}
void r_draw(const BatchDraw& b) {
    if (whole_passes()) {
        r_begin_whole();
        r_put_draw(b);
        return;
    }
    g_pass.draws.push_back(b);
    g_pass.area = joined(g_pass.area, b.sc);
    g_pass.writes_depth = g_pass.writes_depth || (b.ztest && b.zwrite);  // (no write without the test)
}
void r_fill(VkPipeline pipeline, const std::array<float, 4>& colour, const VkRect2D& r) {
    if (whole_passes()) {
        r_begin_whole();
        r_masked_fill(pipeline, colour, r);
        return;
    }
    g_pass.fills.push_back({g_pass.draws.size(), pipeline, colour, r});
    g_pass.area = joined(g_pass.area, r);
}
// Everything drawn so far goes into the command buffer, and no pass is open after. `depth_cleared`: what is cleared of the
// depth next, before anything reads it.
void r_end_rendering(const VkRect2D& depth_cleared = {}) {
    if (!g_pass.draws.empty() || !g_pass.fills.empty()) {
        VkRect2D area = joined(g_pass.area, owed_area());
        if (!area.extent.width || !area.extent.height) area = {{0, 0}, {1, 1}};  // (draws of no pixels: a pass takes one at least)
        r_begin_pass(area, covers(depth_cleared, area)  ? VK_ATTACHMENT_STORE_OP_DONT_CARE
                           : g_pass.writes_depth ? VK_ATTACHMENT_STORE_OP_STORE
                                                 : VK_ATTACHMENT_STORE_OP_NONE);
        size_t fill = 0;
        for (size_t i = 0; i <= g_pass.draws.size(); ++i) {
            for (; fill < g_pass.fills.size() && g_pass.fills[fill].before == i; ++fill)
                r_masked_fill(g_pass.fills[fill].pipeline, g_pass.fills[fill].colour, g_pass.fills[fill].rect);
            if (i < g_pass.draws.size()) r_put_draw(g_pass.draws[i]);
        }
        g_pass.draws.clear(), g_pass.fills.clear();
        g_pass.area = {}, g_pass.writes_depth = false;
    }
    r_end_pass();
}
// A texture is about to be written: whether a draw kept reads what it holds now.
bool r_pass_reads(VkImageView view) {
    return std::ranges::any_of(g_pass.draws, [&](const BatchDraw& b) { return std::ranges::find(b.views, view) != std::end(b.views); });
}

void flush_batch() {
    if (!g_batch.open) return;
    g_batch.open = false;
    ++stats().draw_batches;
    const Batch& b = g_batch;
    BatchDraw d{b.pipeline, b.alpha_pipeline, b.alpha_last, b.ubo, b.ubo_offset, {}, {}, b.vp, b.sc, b.cull, b.ztest, b.zwrite, b.zop, b.vbuf, b.voffset, b.count};
    std::memcpy(d.views, b.views, sizeof d.views);
    std::memcpy(d.samps, b.samps, sizeof d.samps);
    if (!d.alpha_pipeline) {
        record([d] { r_draw(d); });
        return;
    }
    // The alpha apart, without depth writes: before the colour, whose depth isn't there yet to hide
    // it; after it where the colour blends with the EFB's alpha. (APPROX: then a draw that writes a
    // depth its own compare refuses, GX_LESS, keeps the EFB's alpha.)
    record([d] {
        BatchDraw alpha = d;
        alpha.pipeline = d.alpha_pipeline, alpha.zwrite = VK_FALSE;
        if (!d.alpha_last) r_draw(alpha);
        r_draw(d);
        if (d.alpha_last) r_draw(alpha);
    });
}

// The game side's end of a rendering pass: the open batch, then the end.
void end_rendering() {
    flush_batch();
    record([] { r_end_rendering(); });
}

// The game side makes sure a frame is open; the pass itself is begun by the
// render thread when a draw or clear needs it.
void begin_rendering() { begin_frame(); }

// Space in one of the frame's rings: in its buffer, or in a spill buffer
// when the frame needs more than it holds.
Slice take(Ring& r, VkDeviceSize bytes, VkDeviceSize align) {
    r.demand += bytes + align;
    Buffer& b = r.spill.empty() ? r.buf : r.spill.back();
    const VkDeviceSize at = (r.used + align - 1) / align * align;
    if (at + bytes <= b.size) {
        r.used = at + bytes;
        return {b.buf, at, b.map + at};
    }
    r.spill.push_back(make_buffer(std::max(bytes, r.buf.size), r.usage));
    r.used = bytes;
    return {r.spill.back().buf, 0, r.spill.back().map};
}

void free_buffer(Buffer& b) {
    if (b.buf) vkDestroyBuffer(g.device, b.buf, nullptr);
    if (b.mem) vkFreeMemory(g.device, b.mem, nullptr);
    b = Buffer{};
}

// A ring at the start of its frame (that frame's GPU work is done): if the
// last frame spilled, one buffer as big as it needed, with a quarter more.
// One grown past its starting size whose frames have all needed under a
// quarter of it for 10 s (600 frames: past a scene's loading) goes down to
// twice the most they needed: before, a single burst (60 MB of a scene's
// textures) kept that much memory, shared with the CPU on the low-end
// boards, for each frame in flight for the rest of the run.
constexpr unsigned kRingShrinkFrames = 600;
void reset(Ring& r) {
    const auto whole_mb = [](VkDeviceSize bytes) { return (bytes + 0xFFFFF) & ~VkDeviceSize(0xFFFFF); };
    if (!r.spill.empty()) {
        const VkDeviceSize size = whole_mb(r.demand + r.demand / 4);
        for (Buffer& b : r.spill) free_buffer(b);
        r.spill.clear();
        free_buffer(r.buf);
        r.buf = make_buffer(size, r.usage);
        r.peak = 0, r.quiet = 0;
    } else if (r.buf.size > r.base && r.demand < r.buf.size / 4) {
        r.peak = std::max(r.peak, r.demand);
        if (++r.quiet >= kRingShrinkFrames) {
            const VkDeviceSize size = std::max(r.base, whole_mb(2 * r.peak));
            if (size < r.buf.size) {
                free_buffer(r.buf);
                r.buf = make_buffer(size, r.usage);
            }
            r.peak = 0, r.quiet = 0;
        }
    } else {
        r.peak = 0, r.quiet = 0;
    }
    r.used = 0, r.demand = 0;
}

Ring make_ring(VkDeviceSize size, VkBufferUsageFlags usage) {
    Ring r;
    r.usage = usage, r.buf = make_buffer(size, usage), r.base = r.buf.size;
    return r;
}

VkDescriptorPool make_pool() {
    const VkDescriptorPoolSize sizes[4] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kSetsPerPool},  // the draws'
                                           {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 16},
                                           {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSetsPerPool * 8},
                                           {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 16}};  // FSR's two passes a frame
    VkDescriptorPoolCreateInfo dp = vk_struct<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
    dp.maxSets = kSetsPerPool, dp.poolSizeCount = 4, dp.pPoolSizes = sizes;
    VkDescriptorPool p;
    vk_check(vkCreateDescriptorPool(g.device, &dp, nullptr, &p), "vkCreateDescriptorPool");
    return p;
}

// A descriptor set for this frame, from its pools: a full pool hands over
// to the next one, made when a frame first needs it.
VkDescriptorSet allocate_set(Frame& f, VkDescriptorSetLayout layout) {
    ++f.sets;
    for (;;) {
        if (f.pool == f.pools.size()) f.pools.push_back(make_pool());
        VkDescriptorSetAllocateInfo ai = vk_struct<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        ai.descriptorPool = f.pools[f.pool], ai.descriptorSetCount = 1, ai.pSetLayouts = &layout;
        VkDescriptorSet set;
        const VkResult r = vkAllocateDescriptorSets(g.device, &ai, &set);
        if (r == VK_SUCCESS) return set;
        if (r != VK_ERROR_OUT_OF_POOL_MEMORY && r != VK_ERROR_FRAGMENTED_POOL) vk_check(r, "vkAllocateDescriptorSets");
        ++f.pool;
    }
}

// ---- textures ----
uint64_t hash_bytes(const uint8_t* p, size_t n, uint64_t h) {
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        std::memcpy(&w, p + i, 8);
        h = std::rotl((h ^ w) * 0x9E3779B97F4A7C15ull, 29);
    }
    for (; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

// How many levels a texture map's object has: one without mipmaps, else up
// to its maximum LOD (mode1 bits 8-15, times 16; a fraction reaches the level
// after, 3.5 blending levels 3 and 4), at most down to 1x1.
uint32_t texture_levels(const TexMap& t) {
    if (!t.mipmap) return 1;
    const uint32_t max_lod = (((t.mode1 >> 8) & 0xFF) + 15) / 16;
    const uint32_t full = std::bit_width(std::max<uint32_t>(t.width, t.height));
    return std::min(max_lod + 1, full);
}

// Guest addresses as one key, whichever mirror the game used.
uint32_t norm_addr(uint32_t a) { return (a & 0x1FFFFFFFu) | 0x80000000u; }

// A copy from the EFB to a texture (GXCopyTex): the image, and the guest memory the console's copy
// would have written. The copy itself lives on the GPU; its memory holds a mark instead of it
// (mark_copy), and once that has changed, something else was written there and is drawn again.
struct EfbCopy {
    Image image;
    uint32_t width = 0, height = 0;  // what was copied, in texels
    uint32_t format = 0;       // the texture format it is in memory (copy_format_of's mem_format)
    uint32_t scale = 1;        // the internal resolution it was made at
    uint32_t row = 0, stride = 0;  // the bytes of a row of its tiles, and from one row's start to the next's
    uint32_t guest_bytes = 0;  // from its first byte in guest memory to past its last
    uint32_t sure = 0;         // of them, those marked (CopyShape)
    uint64_t looked = 0;       // the frame (number + 1) its bytes were last compared in, whatever was noted
    // The write generation its guest bytes were last known unchanged at (made, or checked since),
    // and their hash then. A flush or DMA over its pages after that replaces it only if it changed
    // those bytes: DCFlushRange writes back only lines the CPU wrote, so a flush of clean lines,
    // or of something else in the same 4 KB page (coherence.hpp's grain), leaves the copy on the
    // console. Taken for a write, it made the texture the stale bytes in memory until the next copy.
    uint64_t made = 0, hash = 0;
    uint64_t serial = 0;     // the order copies were made in
    uint64_t last_used = 0;  // the frame it was last made or drawn in (copies unused for 10 s go)
    // Its picture read back, for one made once and drawn from then on (a still picture, a layout drawn
    // ahead): a lost device takes the image with it, and the game wouldn't make it again
    // (keep_still_copy, bring_back_copies).
    uint64_t made_frame = 0, kept_frame = 0;  // the frame (number + 1) it was made in, and that whose picture `kept` is
    std::vector<uint8_t> kept;
};
// By address (norm_addr). Several may lie at one: a smaller copy leaves the rest of the one before, until a copy
// covers all of it.
std::multimap<uint32_t, EfbCopy> g_copies;
uint32_t g_copy_span_most = 0;         // the most guest_bytes of any copy made (to find those over a texture)
uint64_t g_copy_serial = 0;
constexpr VkImageUsageFlags kCopyUse =
    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
constexpr VkImageUsageFlags kTextureUse = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

// The bytes the copy covers (between its rows, where the texture copied into is wider, lie others).
uint64_t copy_bytes_hash(uint32_t address, const EfbCopy& c) {
    if (c.stride == c.row) return hash_bytes(g_mem + address, c.guest_bytes, 0);
    uint64_t h = 0;
    for (uint32_t at = 0; at < c.guest_bytes; at += c.stride) h = hash_bytes(g_mem + address + at, c.row, h);
    return h;
}
// The console's copy overwrites its memory. Here nothing was written, and what had been there stayed: a
// texture loaded again to the place it had before the copy was no change, and the copy was drawn for it.
// So a mark goes there: zeros, but for the first byte of each 32.
// It is written inside the game's own GXCopyTex (or GXCallDisplayList), before that returns: GX is taken at
// its calls here, and no thread decodes a FIFO behind the game. So what the game puts there afterwards stays,
// however late the render thread and the GPU make the copy, and nothing is wiped the console's copy wouldn't
// overwrite. Never from the render thread, nor where a FIFO is decoded on a thread of its own: by then the
// memory may hold something else (render_test's copied_late).
void mark_copy(uint32_t address, EfbCopy& c) {
    c.hash = 0;
    if (guest_range_ok(address, c.guest_bytes)) {
        for (uint32_t at = 0; at < c.sure; at += c.stride)
            for (uint32_t b = 0; b < c.row; b += 32) std::memset(g_mem + address + at + b, 0, 32), g_mem[address + at + b] = 1;
        note_guest_write(address, c.sure);  // (textures of these bytes are looked at again)
        c.hash = copy_bytes_hash(address, c);
    }
    c.made = write_generation();
}

bool copy_backing_changed(uint32_t address, EfbCopy& copy) {
    if (newest_write(address, copy.guest_bytes) <= copy.made) return false;
    const uint64_t checked = write_generation();
    if (!guest_range_ok(address, copy.guest_bytes) || copy_bytes_hash(address, copy) != copy.hash) return true;
    copy.made = checked;
    return false;
}

// EFB copies unused as long as an idle texture (begin_frame, every second): a copy to a place no
// copy or draw has used for 10 s (a heap's render target that moved on) kept its image, at the
// internal resolution, for the rest of the run. Only once something has been written over its
// guest bytes since (the place reused): a copy lives on the GPU alone, so one retired while its
// place still holds it would come back as the stale bytes in memory the next time it is drawn.
void retire_idle_copies() {
    for (auto it = g_copies.begin(); it != g_copies.end();) {
        EfbCopy& copy = it->second;
        if (copy.last_used + kTextureIdleFrames > g.frame_number || !copy_backing_changed(it->first, copy)) {
            ++it;
            continue;
        }
        if (copy.image.img) g.garbage.emplace_back(g.frame_number, copy.image);
        it = g_copies.erase(it);
    }
    // And of those whose place holds them still, the longest unused, once all take more than this.
    constexpr uint64_t kMost = uint64_t{512} << 20;
    const auto size = [](const EfbCopy& c) { return uint64_t{c.image.w} * c.image.h * 4; };
    uint64_t bytes = 0;
    for (const auto& [at, c] : g_copies) bytes += size(c);
    while (bytes > kMost) {
        const auto oldest = std::ranges::min_element(g_copies, {}, [](const auto& e) { return e.second.last_used; });
        if (oldest->second.last_used + kTextureIdleFrames > g.frame_number) break;
        bytes -= size(oldest->second);
        if (oldest->second.image.img) g.garbage.emplace_back(g.frame_number, oldest->second.image);
        g_copies.erase(oldest);
    }
    g_copy_span_most = 0;
    for (const auto& [at, c] : g_copies) g_copy_span_most = std::max(g_copy_span_most, c.guest_bytes);
}

// A copy half a second old and not made since is read back, one at a time, in the background: the card
// copies it with a frame, and once that frame is done its bytes are taken a part at a time, so that no
// frame is late for it. (The render test looks at how many are kept: copies_kept.)
constexpr uint64_t kStillFrames = 30;
constexpr size_t kStillMost = size_t{96} << 20, kStillPart = size_t{2} << 20;  // all of them together; a frame's part
struct StillCopy {
    uint32_t at = 0;                    // its place in g_copies
    uint64_t serial = 0, made_frame = 0, frame = 0;  // which picture, and the frame that reads it back
    Buffer buffer;
    size_t bytes = 0;
    std::vector<uint8_t> taken;
} g_still;
bool g_no_stills = false;  // no memory for one: none are kept from there on
void keep_still_copy() {  // with a frame begun, outside its passes
    if (g_still.buffer.buf) {
        if (g_still.frame + kFrames > g.frame_number) return;  // (not done yet)
        const size_t from = g_still.taken.size(), n = std::min(kStillPart, g_still.bytes - from);
        g_still.taken.insert(g_still.taken.end(), g_still.buffer.map + from, g_still.buffer.map + from + n);
        if (g_still.taken.size() < g_still.bytes) return;
        for (auto [it, end] = g_copies.equal_range(g_still.at); it != end; ++it)
            if (it->second.serial == g_still.serial && it->second.image.img) {
                it->second.kept = std::move(g_still.taken), it->second.kept_frame = g_still.made_frame;
                break;
            }
        free_buffer(g_still.buffer);
        g_still = {};
        return;
    }
    if (g_no_stills || g.frame_number % 8) return;
    size_t held = 0;
    for (const auto& [at, c] : g_copies) held += c.kept.size();
    // (The one drawn last first: what the picture shows now, before those of a scene that is over.)
    const std::pair<const uint32_t, EfbCopy>* next = nullptr;
    for (const auto& e : g_copies) {
        const EfbCopy& c = e.second;
        if (!c.image.img || c.kept_frame == c.made_frame || c.made_frame + kStillFrames > g.frame_number || held + size_t{c.image.w} * c.image.h * 4 > kStillMost) continue;
        if (!next || c.last_used > next->second.last_used) next = &e;
    }
    if (next) {
        const auto& [at, c] = *next;
        const size_t bytes = size_t{c.image.w} * c.image.h * 4;
        g_still.buffer = make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, true);
        if (!g_still.buffer.buf) {
            g_no_stills = true;
            return;
        }
        g_still.at = at, g_still.serial = c.serial, g_still.made_frame = c.made_frame, g_still.frame = g.frame_number, g_still.bytes = bytes;
        g_still.taken.reserve(bytes);
        record([img = c.image.img, w = c.image.w, h = c.image.h, to = g_still.buffer.buf] {
            VkCommandBuffer cb = rcur().cb;
            transition(cb, img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
            VkBufferImageCopy back{};
            back.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            back.imageExtent = {w, h, 1};
            vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, 1, &back);
            transition(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        });
        return;
    }
}
// After a lost device, with the first frame begun: the copies' images again, with the pictures kept.
// The others are transparent black until the game makes them again, as it does every frame with most
// (what is at their place in memory is no picture of theirs).
void bring_back_copies() {
    std::erase_if(g_copies, [](const auto& e) {
        return !e.second.width || !e.second.height || e.second.width * e.second.scale > g.max_image_2d || e.second.height * e.second.scale > g.max_image_2d;
    });
    for (auto& [at, c] : g_copies) {
        const uint32_t w = c.width * c.scale, h = c.height * c.scale;
        const size_t bytes = size_t{w} * h * 4;
        c.image = make_image(w, h, VK_FORMAT_R8G8B8A8_UNORM, kCopyUse, VK_IMAGE_ASPECT_COLOR_BIT, 1, ImageUse::Texture);
        Slice up{};
        if (c.kept_frame == c.made_frame && c.kept.size() == bytes) {
            up = take(cur().upload, bytes, 16);
            std::memcpy(up.ptr, c.kept.data(), bytes);
        }
        record([img = c.image.img, w, h, up] {
            VkCommandBuffer cb = rcur().cb;
            transition(cb, img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
            if (up.buf) {
                VkBufferImageCopy copy{};
                copy.bufferOffset = up.offset;
                copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                copy.imageExtent = {w, h, 1};
                vkCmdCopyBufferToImage(cb, up.buf, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
            } else {
                const VkClearColorValue none{};
                const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                vkCmdClearColorImage(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &none, 1, &range);
            }
            transition(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        });
    }
}

// Why a texture can't be read from memory (nullptr: it can), and the value that says so. Each stopped the game.
const char* unreadable(const State& s, const TexMap& t, uint32_t bytes, uint32_t& value) {
    if (!guest_range_ok(t.image, bytes)) return value = t.image, "a texture outside MEM1 and MEM2";
    if (t.format != kTexC4 && t.format != kTexC8 && t.format != kTexC14X2) return nullptr;
    if (t.tlut >= s.tlut.size() || !s.tlut[t.tlut].loaded) return value = t.tlut, "a colour-indexed texture whose TLUT isn't loaded";
    const Tlut& p = s.tlut[t.tlut];
    if (!p.bytes && !guest_range_ok(p.data, 2u * p.entries)) return value = p.data, "a TLUT outside MEM1 and MEM2";
    return nullptr;
}

// Replacements and dumps (texture_packs.hpp), the settings' texture_packs and
// dump_textures: textures/load and textures/dump in the game's data folder.
TexturePacks& packs() {
    static TexturePacks p;
    return p;
}
void configure_texture_packs() {
    const Settings& s = settings();
    const std::filesystem::path dir = game_data_dir();
    if (dir.empty()) return;  // (no data folder: nothing to read or write)
    packs().configure(s.texture_packs ? dir / "textures" / "load" : std::filesystem::path{},
                      s.dump_textures ? dir / "textures" / "dump" : std::filesystem::path{});
}

// A texture over a copy of the picture that can't be drawn as the console would: as other texels than the copy's (what
// is in memory shows), or through a palette (the copy shows without it). Said a few times, for reports.
void say_copy_not_followed(const TexMap& t, uint32_t at, const EfbCopy& c) {
    static unsigned said = 0;
    if (said >= 8) return;
    ++said;
    std::fprintf(stderr, "qilin_run: texture at 0x%08X (format %u, %ux%u) lies where a copy of the picture was made that isn't read so: "
                         "0x%08X, format %u, %ux%u, frame %llu (now %llu)\n",
                 t.image, unsigned(t.format), unsigned(t.width), unsigned(t.height), at, c.format, c.width, c.height,
                 static_cast<unsigned long long>(c.made_frame), static_cast<unsigned long long>(g.frame_number + 1));
}

Texture& memory_texture(const State& s, const TexMap& t, uint32_t levels, uint32_t bytes, bool under_copies);

// A texture in memory with the copies over parts of it: drawn on the GPU over its image, at the internal resolution.
struct CopyPart {
    const EfbCopy* copy;
    CopyPatch at;
    uint32_t level;
};
// nullptr: there is no memory for it.
const Image* compose(Texture& tex, const TexMap& t, uint32_t levels, const std::vector<CopyPart>& parts) {
    uint64_t made_of = hash_bytes(nullptr, 0, 0x51C0FFEEull);
    const auto mix = [&made_of](uint64_t v) { made_of = hash_bytes(reinterpret_cast<const uint8_t*>(&v), sizeof v, made_of); };
    mix(tex.uploads), mix(g.scale);
    for (const CopyPart& p : parts) mix(p.copy->serial);
    const uint32_t scale = composite_scale(t.width, t.height, g.scale, g.max_image_2d);
    const uint32_t w = t.width * scale, h = t.height * scale;
    Image& im = tex.composite;
    if (im.img && tex.composed == made_of) return &im;
    if (im.img && (im.w != w || im.h != h)) g.garbage.emplace_back(g.frame_number, im), im = Image{};
    if (!im.img) {
        if (g.frame_number < g_no_composites_until) return nullptr;
        if (!g_composites_fail) im = try_image(w, h, VK_FORMAT_R8G8B8A8_UNORM, kTextureUse, VK_IMAGE_ASPECT_COLOR_BIT, levels, ImageUse::Texture);
        if (!im.img) {
            g_no_composites_until = g.frame_number + 60;
            static bool said = false;
            if (!std::exchange(said, true))
                std::fprintf(stderr, "qilin_run: Vulkan: no memory for a texture with copies of the picture in it (%ux%u): drawn without them (said once)\n", w, h);
            return nullptr;
        }
        g_composites = true;
    }
    tex.composed = made_of;
    const auto size = [](uint32_t n, uint32_t level) { return std::max(1u, n >> level); };
    struct Blit {
        VkImage from;
        VkImageBlit region;
    };
    std::vector<Blit> blits;
    blits.reserve(levels + parts.size());
    const auto offset = [](uint32_t x, uint32_t y, int32_t z) { return VkOffset3D{int32_t(x), int32_t(y), z}; };
    for (uint32_t l = 0; l < levels; ++l) {
        const uint32_t from = std::min(l, tex.image.levels - 1);
        VkImageBlit b{};
        b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, from, 0, 1}, b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
        b.srcOffsets[1] = offset(size(tex.image.w, from), size(tex.image.h, from), 1), b.dstOffsets[1] = offset(size(w, l), size(h, l), 1);
        blits.push_back({tex.image.img, b});
    }
    for (const CopyPart& p : parts) {
        const uint32_t k = p.copy->scale, lw = size(t.width, p.level), lh = size(t.height, p.level), iw = size(w, p.level), ih = size(h, p.level);
        VkImageBlit b{};
        b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, p.level, 0, 1};
        b.srcOffsets[0] = offset(p.at.from_x * k, p.at.from_y * k, 0), b.srcOffsets[1] = offset((p.at.from_x + p.at.w) * k, (p.at.from_y + p.at.h) * k, 1);
        b.dstOffsets[0] = offset(p.at.to_x * iw / lw, p.at.to_y * ih / lh, 0);
        b.dstOffsets[1] = offset((p.at.to_x + p.at.w) * iw / lw, (p.at.to_y + p.at.h) * ih / lh, 1);
        blits.push_back({p.copy->image.img, b});
    }
    flush_batch();
    record([img = im.img, levels, base_levels = tex.image.levels, blits = std::move(blits)] {
        r_end_rendering();
        VkCommandBuffer cb = rcur().cb;
        transition(cb, img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, levels);
        for (size_t i = 0; i < blits.size();) {
            const VkImage from = blits[i].from;
            const uint32_t from_levels = i == 0 ? base_levels : 1;  // (the first are the texture's own)
            transition(cb, from, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, from_levels);
            for (; i < blits.size() && blits[i].from == from; ++i)
                vkCmdBlitImage(cb, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blits[i].region, VK_FILTER_NEAREST);
            // (And the next blits, which may lie over these, come after them.)
            transition(cb, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, from_levels);
        }
        transition(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, levels);
    });
    return &im;
}

// The texture a map holds: what is in memory (memory_texture), an EFB copy there, or memory with the
// copies made into parts of it, as the console's memory has them. Where there is none to read, white: what a stage
// without a texture has (as in Punch-Out and Wii Party QilinRecomp).
const Image& texture(const State& s, const TexMap& t) {
    const Timed timed(Section::Texture);
    const uint32_t levels = texture_levels(t);
    uint32_t bytes = 0;
    for (uint32_t l = 0; l < levels; ++l) bytes += texture_bytes(t.format, std::max(1u, uint32_t(t.width) >> l), std::max(1u, uint32_t(t.height) >> l));
    if (!t.loaded || !bytes) return goes_on(t.loaded ? "a texture of no known format" : "a texture map with nothing loaded", t.loaded ? t.format : unsigned(&t - s.tex.data()), &s), g.white;
    uint32_t value = 0;
    const char* const missing = unreadable(s, t, bytes, value);
    const auto in_memory = [&]() -> const Image& {
        if (missing) return goes_on(missing, value, &s), g.white;
        return memory_texture(s, t, levels, bytes, false).image;
    };
    // The copies over its memory that nothing has been written over since, oldest first.
    const uint32_t at = norm_addr(t.image);
    static std::vector<std::pair<uint32_t, EfbCopy*>> over;  // (the game's thread's, as the vertex buffers)
    const auto find = [at, bytes] {
        over.clear();
        for (auto it = g_copies.lower_bound(at - std::min(at, g_copy_span_most)); it != g_copies.end() && it->first < at + bytes;) {
            EfbCopy& c = it->second;
            if (it->first + c.guest_bytes <= at) {
                ++it;
            } else if (copy_backing_changed(it->first, c)) {  // the CPU rewrote it: those bytes are a texture again
                if (c.image.img) g.garbage.emplace_back(g.frame_number, c.image);
                it = g_copies.erase(it);
            } else {
                over.emplace_back(it->first, &c), ++it;
            }
        }
        std::ranges::sort(over, {}, [](const auto& c) { return c.second->serial; });
        return !over.empty();
    };
    if (!find()) return in_memory();
    const auto whole = [&](const std::pair<uint32_t, EfbCopy*>& c) {
        return c.first == at && c.second->stride == tile_row_bytes(t.format, t.width) &&
               copy_serves(texture_bytes(c.second->format, c.second->width, c.second->height), c.second->width, c.second->height, t.format, t.width, t.height);
    };
    const bool palette = t.format == kTexC4 || t.format == kTexC8 || t.format == kTexC14X2;
    // (In any format with tiles as the copy's: its texels are the copy's then.)
    const auto alike = [&](const EfbCopy& c) {
        const TileShape a = tile_shape(c.format), b = tile_shape(t.format);
        return a.w == b.w && a.h == b.h && a.bytes == b.bytes;
    };
    const auto itself = [&](const std::pair<uint32_t, EfbCopy*>& c) -> const Image& {
        c.second->last_used = g.frame_number;
        if (palette) say_copy_not_followed(t, c.first, *c.second);
        return c.second->image;
    };
    // The texture is the newest copy itself.
    if (whole(over.back()) && (levels == 1 || !alike(*over.back().second))) return itself(over.back());
    // Else it is put together. Bytes the CPU wrote over a copy count here though the game didn't flush them: compared
    // once a frame.
    bool written = false;
    for (const auto& [from, c] : over) {
        if (std::exchange(c->looked, g.frame_number + 1) == g.frame_number + 1) continue;
        if (!guest_range_ok(from, c->guest_bytes) || copy_bytes_hash(from, *c) == c->hash) continue;
        note_guest_write(from, c->guest_bytes), written = true;
    }
    if (written && !find()) return in_memory();
    // Each copy where it lies, from the newest one that is all of the texture on.
    static std::vector<CopyPart> parts;
    static std::vector<CopyPatch> patches;
    parts.clear();
    size_t first = over.size() - 1;
    while (first > 0 && !(whole(over[first]) && alike(*over[first].second))) --first;
    for (size_t i = first; i < over.size(); ++i) {
        EfbCopy& c = *over[i].second;
        if (palette || !alike(c)) say_copy_not_followed(t, over[i].first, c);
        if (!alike(c)) continue;  // (what is in memory)
        const uint32_t level = copy_patches(t.format, at, t.width, t.height, levels, over[i].first, c.width, c.height, c.stride, patches);
        for (const CopyPatch& p : patches) parts.push_back({&c, p, level});
        if (!patches.empty()) c.last_used = g.frame_number;
    }
    const auto newest_whole = std::find_if(over.rbegin(), over.rend(), whole);
    if (parts.empty()) return newest_whole != over.rend() ? itself(*newest_whole) : in_memory();
    if (missing) return in_memory();
    Texture& under = memory_texture(s, t, levels, bytes, true);
    if (const Image* const made = compose(under, t, levels, parts)) return *made;
    return newest_whole != over.rend() ? itself(*newest_whole) : under.image;
}

// The texture in memory, decoded and uploaded when it's new or its bytes (or its TLUT's) changed since
// it was last checked. Readable (texture() has looked: unreadable). `under_copies`: not all its bytes are the picture drawn (no texture packs then).
Texture& memory_texture(const State& s, const TexMap& t, uint32_t levels, uint32_t bytes, bool under_copies) {
    const bool indexed = t.format == kTexC4 || t.format == kTexC8 || t.format == kTexC14X2;
    const Tlut* tlut = nullptr;
    if (indexed) {
        tlut = &s.tlut[t.tlut];
    }
    // The palette is TMEM's copy, taken at GXLoadTlut (gx.cpp's snapshot_tlut), so the key holds
    // its contents: the same texture drawn with two palettes loaded one after the other from one
    // buffer is two textures, and a palette the game rewrites in memory after loading it changes
    // nothing until it is loaded again (it was read from memory whenever it was written there).
    const uint8_t* palette = tlut ? (tlut->bytes ? tlut->bytes : g_mem + tlut->data) : nullptr;
    uint64_t key = hash_bytes(nullptr, 0, 0x51C0FFEEull);
    const uint32_t palette_key[2] = {tlut ? uint32_t(tlut->hash) : 0u, tlut ? uint32_t(tlut->hash >> 32) : 0u};
    const uint32_t id[9] = {t.image,  t.format, t.width, t.height, tlut && !tlut->bytes ? tlut->data : 0u, tlut ? tlut->format : 0u, levels,
                            palette_key[0], palette_key[1]};
    key = hash_bytes(reinterpret_cast<const uint8_t*>(id), sizeof id, key);
    Texture& tex = g.textures[key];
    tex.last_used = g.frame_number;
    const uint64_t written =
        std::max(newest_write(t.image, bytes), tlut && !tlut->bytes ? newest_write(tlut->data, 2u * tlut->entries) : 0);
    // Texture packs: decoded again when the packs have changed since it was
    // last (or it is a replacement and they're off now), or its replacement
    // has been read since.
    TexturePacks& p = packs();
    const bool packs_again = tex.image.img && ((tex.pack_generation != p.generation() && (p.active() || tex.pack_replaced)) ||
                                               (!tex.pack_waiting.empty() && p.ready(tex.pack_waiting)));
    if (!packs_again && tex.image.img && written <= tex.validated) return tex;
    tex.validated = write_generation();
    uint64_t h = hash_bytes(g_mem + t.image, bytes, 0);
    if (tlut) h = hash_bytes(palette, 2u * tlut->entries, h);
    if (!packs_again && tex.image.img && tex.hash == h) return tex;  // written, but to the same bytes
    if (tex.image.img && !packs_again)
        tex.pack_churn = g.frame_number - tex.pack_changed <= 30 ? tex.pack_churn + 1 : 0, tex.pack_changed = g.frame_number;
    tex.hash = h;

    // Texture packs: the texture by its name (its bytes, format, size and
    // levels, and its TLUT's colours: texture_packs.hpp), drawn as its
    // replacement once that is ready, else dumped (once) if dumping is on.
    // Hashed only while there's something to replace or dump.
    const PackImage* replacement = nullptr;
    tex.pack_generation = p.generation(), tex.pack_waiting.clear(), tex.pack_replaced = false;
    if (p.active() && !under_copies) {
        // (The TLUT's entries the format reaches, as Billy Hatcher hashes them.)
        const uint32_t reach = t.format == kTexC4 ? 16u : t.format == kTexC8 ? 256u : 16384u;
        // (TMEM's copy of the palette, as the texture is drawn with it: the packs' names were
        // made from memory, which the game may have rewritten since it loaded the table.)
        const uint32_t palette_bytes = tlut ? 2u * std::min(reach, tlut->entries) : 0u;
        const std::string name = pack_name(t.format, t.width, t.height, levels, g_mem + t.image, bytes, palette, palette_bytes,
                                           tlut ? tlut->format : 0u);
        std::string dolphin_name;
        bool found = p.has(name);
        if (!found && p.has_dolphin_names()) {
            const bool mip_sampling = ((t.mode0 >> 5) & 3) != 0;
            const uint32_t base_bytes = texture_bytes(t.format, t.width, t.height);
            dolphin_name = dolphin_pack_name(t.format, t.width, t.height, mip_sampling, g_mem + t.image, base_bytes, palette, palette_bytes);
            found = p.has(dolphin_name);
            if (!found && tlut) {  // (a pack's one picture for every palette: Dolphin's "$")
                dolphin_name = dolphin_pack_name_any_palette(t.format, t.width, t.height, mip_sampling, g_mem + t.image, base_bytes);
                found = !dolphin_name.empty() && p.has(dolphin_name);
            }
            if (!found) dolphin_name.clear();
        }
        if (found) {
            const auto& replacement_name = dolphin_name.empty() ? name : dolphin_name;
            replacement = p.replacement(replacement_name, levels > 1);
            // Larger than this GPU's textures go (a pack's 8K or 16K picture, on a phone's or a
            // Pi's GPU taking 4096 or 8192): the game's own texture, said once, where making the
            // image failed and stopped the game.
            if (replacement && (replacement->width > g.max_image_2d || replacement->height > g.max_image_2d)) {
                static std::atomic<bool> said{false};
                if (!said.exchange(true))
                    std::fprintf(stderr, "qilin_run: texture pack: %s is %ux%u, larger than this GPU's textures go (%u): the game's own "
                                         "texture is used (this is said once)\n",
                                 replacement_name.c_str(), replacement->width, replacement->height, g.max_image_2d);
                replacement = nullptr;
            }
            if (replacement) tex.pack_replaced = true;
            else tex.pack_waiting = replacement_name;
        } else if (tex.pack_churn < 3 && p.want_dump(name)) {
            std::vector<uint32_t> first(size_t(t.width) * t.height);
            decode_texture(t.format, t.image, t.width, t.height, tlut, reinterpret_cast<uint8_t*>(first.data()));
            p.dump(name, t.width, t.height, std::move(first));
        }
    }
    // The replacement's image, or, with no graphics memory for it, the game's own texture.
    Image replaced;
    if (replacement && !(tex.image.img && tex.image.w == replacement->width && tex.image.h == replacement->height &&
                         tex.image.levels == replacement->levels)) {
        replaced = try_image(replacement->width, replacement->height, VK_FORMAT_R8G8B8A8_UNORM,
                             kTextureUse, VK_IMAGE_ASPECT_COLOR_BIT, replacement->levels,
                             ImageUse::Texture);
        if (!replaced.img) {
            static std::atomic<bool> said{false};
            if (!said.exchange(true))
                std::fprintf(stderr, "qilin_run: texture pack: no graphics memory for a %ux%u picture: the game's own texture is used (this is said "
                                     "once)\n",
                             replacement->width, replacement->height);
            replacement = nullptr, tex.pack_replaced = false;
        }
    }
    const uint32_t image_w = replacement ? replacement->width : uint32_t(t.width), image_h = replacement ? replacement->height : uint32_t(t.height);
    const uint32_t image_levels = replacement ? replacement->levels : levels;
    if (tex.image.img && (tex.image.w != image_w || tex.image.h != image_h || tex.image.levels != image_levels)) {
        g.garbage.emplace_back(g.frame_number, tex.image);  // (a replacement of another size, or back from one)
        tex.image = Image{};
    }
    if (replaced.img) tex.image = replaced;  // (the one before is of another size, so it has gone above)
    if (!tex.image.img)
        tex.image = make_image(image_w, image_h, VK_FORMAT_R8G8B8A8_UNORM,
                               kTextureUse, VK_IMAGE_ASPECT_COLOR_BIT, image_levels,
                               ImageUse::Texture);
    // Decoded here, from guest memory as it is now, into the upload ring;
    // the render thread records the copies. Every level is written, so the
    // image's old contents (UNDEFINED) don't matter, and the barrier still
    // orders the copies after this frame's earlier reads of it.
    Frame& f = cur();
    flush_batch();
    struct Level {
        VkBuffer buf;
        VkBufferImageCopy copy;
    };
    std::vector<Level> regions;
    regions.reserve(image_levels);
    uint32_t src = t.image;
    size_t replaced_at = 0;  // (in the replacement's pixels: its levels one after the other)
    for (uint32_t l = 0; l < image_levels; ++l) {
        const uint32_t w = std::max(1u, image_w >> l), hgt = std::max(1u, image_h >> l);
        const VkDeviceSize n = VkDeviceSize(w) * hgt * 4;
        const Slice up = take(f.upload, n, 16);
        if (replacement) {
            std::memcpy(up.ptr, replacement->pixels.data() + replaced_at, n);
            replaced_at += size_t(w) * hgt;
        } else {
            decode_texture(t.format, src, w, hgt, tlut, up.ptr);
            src += texture_bytes(t.format, w, hgt);
        }
        VkBufferImageCopy copy{};
        copy.bufferOffset = up.offset;
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
        copy.imageExtent = {w, hgt, 1};
        regions.push_back({up.buf, copy});
    }
    record([img = tex.image.img, view = tex.image.view, image_levels, regions = std::move(regions)] {
        // (The draws kept that don't read it can as well come after its copies: their pass isn't cut in two.)
        if (g_rendering || r_pass_reads(view)) r_end_rendering();
        VkCommandBuffer cb = rcur().cb;
        transition(cb, img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, image_levels);
        for (const Level& r : regions)
            vkCmdCopyBufferToImage(cb, r.buf, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r.copy);
        transition(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_IMAGE_ASPECT_COLOR_BIT, image_levels);
    });
    ++stats().textures_uploaded;
    ++tex.uploads;
    return tex;
}

// ---- GX's transform unit, on the CPU ----
float be_float(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return std::bit_cast<float>(std::byteswap(v));
}
uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }

float component(const uint8_t* p, uint8_t type, uint8_t frac) {
    const float scale = 1.0f / static_cast<float>(1u << frac);
    switch (type) {
    case kU8: return p[0] * scale;
    case kS8: return static_cast<int8_t>(p[0]) * scale;
    case kU16: return be16(p) * scale;
    case kS16: return static_cast<int16_t>(be16(p)) * scale;
    default: return be_float(p);
    }
}

struct Rgba {
    float r = 255, g = 255, b = 255, a = 255;
};
Rgba vertex_color(const uint8_t* p, uint8_t type) {
    switch (type) {
    // Fewer bits than eight are widened as the hardware widens them, the top bits repeated below
    // (they were scaled and truncated: 30 of 31 gave 246, not 247, one step darker for most values).
    case kRgb565: {
        const uint16_t v = be16(p);
        const uint32_t r = v >> 11, g5 = (v >> 5) & 63, b = v & 31;
        return {float(r << 3 | r >> 2), float(g5 << 2 | g5 >> 4), float(b << 3 | b >> 2), 255};
    }
    case kRgb8:
    case kRgbx8: return {float(p[0]), float(p[1]), float(p[2]), 255};
    case kRgba4: {
        const uint16_t v = be16(p);
        return {float((v >> 12) * 17), float(((v >> 8) & 15) * 17), float(((v >> 4) & 15) * 17), float((v & 15) * 17)};
    }
    case kRgba6: {
        const uint32_t v = uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2];
        auto x = [](uint32_t c) { return float(c << 2 | c >> 4); };
        return {x(v >> 18), x((v >> 12) & 63), x((v >> 6) & 63), x(v & 63)};
    }
    default: return {float(p[0]), float(p[1]), float(p[2]), float(p[3])};
    }
}

// One vertex as it arrived: its attributes, decoded.
struct InVertex {
    uint8_t pn_idx = 0;
    uint8_t tex_idx[8] = {};
    bool has_tex_idx[8] = {};
    float pos[3] = {};
    float nrm[3] = {};
    bool has_nrm = false;
    float bin[3] = {}, tan[3] = {};  // NBT normals' binormal and tangent
    bool has_nbt = false;
    Rgba col[2];
    bool has_col[2] = {};
    float tex[8][2] = {};
};

// An indexed attribute's bytes; one outside memory reads zeros (it stopped the game).
const uint8_t* indexed_attribute(uint32_t at, uint32_t bytes, const State& s) {
    static constexpr uint8_t kZeros[16] = {};
    if (guest_range_ok(at, bytes)) return g_mem + at;  // (summed in 64 bits: an element at FFFFFFF8 doesn't wrap into MEM2's bounds)
    return goes_on("an indexed vertex attribute outside MEM1 and MEM2", at, &s), kZeros;
}

void read_vertex(const State& s, const Draw& d, const uint8_t* v, InVertex& out) {
    const auto& f = s.fmt[d.vtxfmt];
    size_t off = 0;
    out.pn_idx = static_cast<uint8_t>(s.current_mtx & 63);
    // Matrix index bytes: the loader keeps their low six bits (matrix memory's 64 rows); a byte with
    // the top bits set stopped the game as a matrix past the memory.
    if (s.desc[kPnMtxIdx] != kNone) out.pn_idx = v[off++] & 63;
    for (unsigned i = 0; i < 8; ++i)
        if (s.desc[kTex0MtxIdx + i] != kNone) out.tex_idx[i] = v[off++] & 63, out.has_tex_idx[i] = true;
    for (uint32_t a = kPos; a < kPosMtxArray; ++a) {
        const uint8_t desc = s.desc[a];
        if (desc == kNone) continue;
        // Normals with a binormal and a tangent (GX_VA_NBT: GX_NRM_NBT, one index for the three, or
        // GX_NRM_NBT3, an index each): the normal comes first and is all lighting reads; the other
        // two feed bump-map (emboss) coordinates and the binormal and tangent texgen sources
        // (transform). Sized as vertex_size sizes them.
        const bool nbt = a == kNrm && f[a].cnt != 0;
        if (nbt) {
            const uint8_t frac = f[a].type == kS8 ? 6 : f[a].type == kS16 ? 14 : 0;
            const uint32_t cs = comp_size(f[a].type, a);
            const uint8_t* part[3];
            if (desc == kDirect) {
                for (unsigned k = 0; k < 3; ++k) part[k] = v + off + k * 3 * cs;
                off += 9u * cs;
            } else {
                const unsigned indices = f[a].cnt == 2 ? 3 : 1;  // NBT3: an index each; NBT: one for the three
                for (unsigned k = 0; k < 3; ++k) {
                    const unsigned n = indices == 3 ? k : 0;
                    const uint32_t index = desc == kIndex8 ? v[off + n] : be16(v + off + 2 * n);
                    // Vector k sits k * 3 components into its element with one index or three (the
                    // loader's offset is the vector's, either way): NBT3 read the binormal and the
                    // tangent from the start of their elements, the normal's place.
                    const uint32_t at = s.arrays[a].base + index * s.arrays[a].stride + k * 3 * cs;
                    part[k] = indexed_attribute(at, 3 * cs, s);
                }
                off += (desc == kIndex8 ? 1u : 2u) * indices;
            }
            float* const dst[3] = {out.nrm, out.bin, out.tan};
            for (unsigned k = 0; k < 3; ++k)
                for (unsigned e = 0; e < 3; ++e) dst[k][e] = component(part[k] + e * cs, f[a].type, frac);
            out.has_nrm = out.has_nbt = true;
            continue;
        }
        const uint8_t* src;
        if (desc == kDirect) {
            src = v + off;
            off += a == kPos                    ? (f[a].cnt ? 3u : 2u) * comp_size(f[a].type, a)
                   : a == kNrm                  ? 3u * comp_size(f[a].type, a)
                   : a == kClr0 || a == kClr1   ? color_size(f[a].type, a)
                                                : (f[a].cnt ? 2u : 1u) * comp_size(f[a].type, a);
        } else {
            const uint32_t index = desc == kIndex8 ? v[off] : be16(v + off);
            off += desc == kIndex8 ? 1u : 2u;
            const uint32_t at = s.arrays[a].base + index * s.arrays[a].stride;
            const uint32_t n = (a == kClr0 || a == kClr1) ? 4 : 3 * 4;  // at most one element's bytes
            src = indexed_attribute(at, n, s);
        }
        const uint32_t cs = (a == kClr0 || a == kClr1) ? 0 : comp_size(f[a].type, a);
        if (a == kPos) {
            for (unsigned k = 0; k < (f[a].cnt ? 3u : 2u); ++k) out.pos[k] = component(src + k * cs, f[a].type, f[a].frac);
        } else if (a == kNrm) {
            // Normals' fraction bits are fixed by their type (6 for s8, 14 for s16).
            const uint8_t frac = f[a].type == kS8 ? 6 : f[a].type == kS16 ? 14 : 0;
            for (unsigned k = 0; k < 3; ++k) out.nrm[k] = component(src + k * cs, f[a].type, frac);
            out.has_nrm = true;
        } else if (a == kClr0 || a == kClr1) {
            out.col[a - kClr0] = vertex_color(src, f[a].type), out.has_col[a - kClr0] = true;
        } else {
            const unsigned t = a - kTex0;
            for (unsigned k = 0; k < (f[a].cnt ? 2u : 1u); ++k) out.tex[t][k] = component(src + k * cs, f[a].type, f[a].frac);
        }
    }
}

// Matrix memory rows of four (position and texture matrices).
void mul34(const float* m, const float in[4], float out[3]) {
    for (unsigned r = 0; r < 3; ++r) out[r] = m[r * 4] * in[0] + m[r * 4 + 1] * in[1] + m[r * 4 + 2] * in[2] + m[r * 4 + 3] * in[3];
}

// A colour channel pair (GX's lighting): COLOR0/1 for RGB, ALPHA0/1 for
// alpha. The material and ambient come from the vertex or the registers;
// lights add diffuse times attenuation (spot or none) in view space.
void lit_color(const State& s, unsigned which, const InVertex& in, const float view[3], const float normal[3], float out[4]) {
    const Rgba& vc = in.col[which];
    const float vtx[4] = {vc.r, vc.g, vc.b, vc.a};
    for (unsigned part = 0; part < 2; ++part) {  // 0: RGB (COLOR0/1), 1: alpha (ALPHA0/1)
        const ChanCtrl& ch = s.chan[which + 2 * part];
        const Color& mat_reg = s.mat[which];
        const Color& amb_reg = s.amb[which];
        const float mreg[4] = {float(mat_reg.r), float(mat_reg.g), float(mat_reg.b), float(mat_reg.a)};
        const float areg[4] = {float(amb_reg.r), float(amb_reg.g), float(amb_reg.b), float(amb_reg.a)};
        const unsigned k0 = part == 0 ? 0 : 3, k1 = part == 0 ? 3 : 4;
        float light[4] = {0, 0, 0, 0};
        if (ch.enable) {
            for (unsigned k = k0; k < k1; ++k) light[k] = (ch.amb_src ? vtx[k] : areg[k]) / 255.0f;
            for (unsigned l = 0; l < 8; ++l) {
                if (!(ch.light_mask & (1u << l))) continue;
                const Light& L = s.lights[l];
                float d[3] = {L.pos[0] - view[0], L.pos[1] - view[1], L.pos[2] - view[2]};
                const float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                if (dist > 0) d[0] /= dist, d[1] /= dist, d[2] /= dist;
                float diffuse = 1.0f;
                if (ch.diff_fn != 0) {
                    const float dot = d[0] * normal[0] + d[1] * normal[1] + d[2] * normal[2];
                    diffuse = ch.diff_fn == 2 ? std::max(dot, 0.0f) : dot;
                }
                float attn = 1.0f;
                if (ch.attn_fn == 1) {  // GX_AF_SPOT
                    // The angle's cosine is taken from 0 up before the polynomial: a vertex behind the
                    // spot (cos < 0) was lit by a cos^2 term (GX_SP_COS2, GX_SP_SHARP).
                    const float cosv = std::max(0.0f, d[0] * L.dir[0] + d[1] * L.dir[1] + d[2] * L.dir[2]);
                    const float ang = std::max(0.0f, L.a[0] + L.a[1] * cosv + L.a[2] * cosv * cosv);
                    const float den = L.k[0] + L.k[1] * dist + L.k[2] * dist * dist;
                    attn = den != 0 ? ang / den : 0.0f;
                } else if (ch.attn_fn == 0) {
                    // GX_AF_SPEC (it stopped the game): the light's direction slot holds the
                    // half-angle (GXInitSpecularDir), and both polynomials are in N.H (GXInitLight-
                    // Shininess sets them so), lit only on the side facing the light. APPROX: the
                    // hardware's own precision.
                    const float facing = d[0] * normal[0] + d[1] * normal[1] + d[2] * normal[2];
                    const float h = facing >= 0.0f ? std::max(0.0f, L.dir[0] * normal[0] + L.dir[1] * normal[1] + L.dir[2] * normal[2]) : 0.0f;
                    const float num = std::max(0.0f, L.a[0] + L.a[1] * h + L.a[2] * h * h);
                    const float den = L.k[0] + L.k[1] * h + L.k[2] * h * h;
                    attn = den != 0 ? num / den : 0.0f;
                }
                const float lc[4] = {float(L.color.r), float(L.color.g), float(L.color.b), float(L.color.a)};
                for (unsigned k = k0; k < k1; ++k) light[k] += lc[k] / 255.0f * diffuse * attn;
            }
        }
        for (unsigned k = k0; k < k1; ++k) {
            const float mat = ch.mat_src ? vtx[k] : mreg[k];
            out[k] = ch.enable ? mat * std::clamp(light[k], 0.0f, 1.0f) : mat;
        }
    }
}

void transform(const State& s, const InVertex& in, GpuVertex& out) {
    // A position matrix is three rows of matrix memory (64 rows); its normal
    // matrix three rows of normal memory (32 rows of three).
    // (One past the last whole matrix takes that one: these ended the game.)
    const size_t last_normal = s.nrm_mtx.size() / 3 - 3;
    if (in.pn_idx > 61) goes_on("a position matrix past the memory's end", in.pn_idx, &s);
    if (in.has_nrm && in.pn_idx > last_normal) goes_on("a normal matrix past the memory's end", in.pn_idx, &s);
    const float* pm = &s.mtx[std::min<size_t>(in.pn_idx, 61) * 4];
    const float p4[4] = {in.pos[0], in.pos[1], in.pos[2], 1.0f};
    float view[3];
    mul34(pm, p4, view);
    const float* nm = &s.nrm_mtx[std::min<size_t>(in.pn_idx, last_normal) * 3];
    float normal[3] = {0, 0, 0};
    if (in.has_nrm) {
        for (unsigned r = 0; r < 3; ++r) normal[r] = nm[r * 3] * in.nrm[0] + nm[r * 3 + 1] * in.nrm[1] + nm[r * 3 + 2] * in.nrm[2];
        const float len = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
        if (len > 0) normal[0] /= len, normal[1] /= len, normal[2] /= len;
    }
    // Projection into GX's clip space (z/w from -1 at near to 0 at far),
    // then Vulkan's: y down, z/w from 0 to 1.
    const auto& P = s.projection;
    float x, y, z, w;
    if (s.projection_type == 0) {
        x = P[0] * view[0] + P[1] * view[2], y = P[2] * view[1] + P[3] * view[2];
        z = P[4] * view[2] + P[5], w = -view[2];
    } else {
        x = P[0] * view[0] + P[1], y = P[2] * view[1] + P[3], z = P[4] * view[2] + P[5], w = 1.0f;
    }
    out.pos[0] = x, out.pos[1] = -y, out.pos[2] = z + w, out.pos[3] = w;

    float c0[4] = {0, 0, 0, 0}, c1[4] = {0, 0, 0, 0};
    if (s.num_chans >= 1) lit_color(s, 0, in, view, normal, c0);
    if (s.num_chans >= 2) lit_color(s, 1, in, view, normal, c1);
    std::memcpy(out.col0, c0, sizeof c0);
    std::memcpy(out.col1, c1, sizeof c1);

    for (unsigned i = 0; i < 8; ++i) out.tex[i][0] = out.tex[i][1] = 0, out.tex[i][2] = 1;
    for (unsigned i = 0; i < s.num_texgens; ++i) {
        const TexGen& tg = s.texgen[i];
        float src[4] = {0, 0, 1, 1};
        const bool bump = tg.type >= 2 && tg.type <= 9;  // GX_TG_BUMP0-7: emboss offsets toward light 0-7
        if (tg.src == 0) src[0] = in.pos[0], src[1] = in.pos[1], src[2] = in.pos[2];
        else if (tg.src == 1) src[0] = in.nrm[0], src[1] = in.nrm[1], src[2] = in.nrm[2];
        else if ((tg.src == 2 || tg.src == 3) && in.has_nbt) {  // GX_TG_BINRM, GX_TG_TANGENT (they stopped the game)
            const float* b = tg.src == 2 ? in.bin : in.tan;
            src[0] = b[0], src[1] = b[1], src[2] = b[2];
        } else if (tg.src >= 4 && tg.src <= 11) src[0] = in.tex[tg.src - 4][0], src[1] = in.tex[tg.src - 4][1];
        else if (!(bump && tg.src >= 12 && tg.src <= 18) && tg.type != 10) goes_on("a texture coordinate's source, which the vertex doesn't have", tg.src, &s);
        float stq[3];
        if (bump) {
            // Emboss bump mapping (it stopped the game): an earlier coordinate (GX_TG_TEXCOORD0-6)
            // moved by the light's direction along the tangent (s) and the binormal (t), both in
            // view space through the normal matrix. No post-transform. APPROX: the earlier
            // coordinate as it came out (after its own post-transform).
            const unsigned from = tg.src >= 12 ? tg.src - 12u : 8u;
            if (from >= i || !in.has_nbt) {  // (without the offset: the earlier coordinate itself, or none)
                goes_on(from >= i ? "a bump-map coordinate from a coordinate not made before it" : "a bump-map coordinate without binormals and tangents",
                        from >= i ? tg.src : tg.type, &s);
                if (from < i) std::memcpy(out.tex[i], out.tex[from], sizeof out.tex[i]);
                continue;
            }
            const Light& L = s.lights[tg.type - 2u];
            float d[3] = {L.pos[0] - view[0], L.pos[1] - view[1], L.pos[2] - view[2]};
            const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (len > 0) d[0] /= len, d[1] /= len, d[2] /= len;
            float t[3], b[3];
            for (unsigned r = 0; r < 3; ++r) {
                t[r] = nm[r * 3] * in.tan[0] + nm[r * 3 + 1] * in.tan[1] + nm[r * 3 + 2] * in.tan[2];
                b[r] = nm[r * 3] * in.bin[0] + nm[r * 3 + 1] * in.bin[1] + nm[r * 3 + 2] * in.bin[2];
            }
            out.tex[i][0] = out.tex[from][0] + d[0] * t[0] + d[1] * t[1] + d[2] * t[2];
            out.tex[i][1] = out.tex[from][1] + d[0] * b[0] + d[1] * b[1] + d[2] * b[2];
            out.tex[i][2] = out.tex[from][2];
            continue;
        }
        if (tg.type == 10) {  // GX_TG_SRTG: the red and green of colour 0 (GX_TG_COLOR0), or of colour 1 (GX_TG_COLOR1, 20: it read colour 0's)
            const float* c = tg.src == 20 ? c1 : c0;
            stq[0] = c[0] / 255.0f, stq[1] = c[1] / 255.0f, stq[2] = 1.0f;
        } else if (tg.type <= 1) {
            const uint32_t id = in.has_tex_idx[i] ? in.tex_idx[i] : tg.mtx;
            if (id == 60) {  // GX_IDENTITY
                stq[0] = src[0], stq[1] = src[1], stq[2] = tg.type == 0 ? src[2] : 1.0f;
            } else {
                if (id > 61) goes_on("a texture matrix past the memory's end", id, &s);
                float r[3];
                mul34(&s.mtx[std::min<size_t>(id, 61) * 4], src, r);
                stq[0] = r[0], stq[1] = r[1], stq[2] = tg.type == 0 ? r[2] : 1.0f;
            }
        } else {
            goes_on("a texture coordinate generation of no known type", tg.type, &s);
            stq[0] = src[0], stq[1] = src[1], stq[2] = 1.0f;
        }
        // The post-transform (dual texture) stage serves the matrix texgens only: a colour (SRTG)
        // coordinate goes past it, as emboss does (the SDK writes normalize and the post matrix for
        // every texgen, and an SRTG one was normalised and transformed by them).
        if (tg.type <= 1 && (tg.normalize || tg.pt_mtx != 125)) {
            if (tg.normalize) {
                const float len = std::sqrt(stq[0] * stq[0] + stq[1] * stq[1] + stq[2] * stq[2]);
                if (len > 0) stq[0] /= len, stq[1] /= len, stq[2] /= len;
            }
            if (tg.pt_mtx != 125) {
                const float v4[4] = {stq[0], stq[1], stq[2], 1.0f};
                if (tg.pt_mtx < 64 || tg.pt_mtx > 125) goes_on("a post-transform matrix outside its memory", tg.pt_mtx, &s);
                else mul34(&s.post_mtx[size_t(tg.pt_mtx - 64) * 4], v4, stq);
            }
        }
        out.tex[i][0] = stq[0], out.tex[i][1] = stq[1], out.tex[i][2] = stq[2];
    }
}

// ---- a draw's configuration and uniform block ----
// GXSetIndTexMtx's matrix as GX holds it: each element in 11 bits with 10 of fraction, the
// float's 1024 times truncated and wrapped (the SDK's conversion: 1.0 becomes -1.0; the
// PowerPC's fctiwz saturates out of range and gives 0x80000000 for a NaN, so both wrap to 0).
// The scale exponent: the SDK writes it biased by 17 in 6 bits, two at bits 22-23 of each of
// the three registers, and the hardware reads all six (gx.hpp's indirect_scale_exp), pack_indirect below.
int32_t indirect_element(float v) {
    const float x = v * 1024.0f;
    const int32_t i = !(x == x) || x <= -2147483648.0f ? std::numeric_limits<int32_t>::min()
                      : x >= 2147483648.0f            ? std::numeric_limits<int32_t>::max()
                                                      : static_cast<int32_t>(x);
    return ((i & 0x7FF) ^ 0x400) - 0x400;
}

// A TEV stage's indirect word (gx.frag's S0I...), its indirect stage's order and scale and its
// matrix into the configuration and block. The formats (8, 5, 4 or 3 bits of each texel component
// give the offset, the rest the bump alpha) and bump alpha are drawn (they stopped the game).
uint32_t pack_indirect(const State& s, unsigned i, DrawBlock& b, Spec& k) {
    const TevStage& t = s.tev[i];
    // (Values past what the registers hold would run into the next ones' bits: the stage is drawn as a direct one.)
    const auto left = [&s](const char* what, uint32_t value) {
        goes_on(what, value, &s);
        return 0u;
    };
    if (t.ind_alpha > 3) return left("an indirect bump alpha selection", t.ind_alpha);
    if (t.ind_stage > 3) return left("an indirect stage", t.ind_stage);
    if (t.ind_format > 3) return left("an indirect format", t.ind_format);
    if (t.ind_bias > 7) return left("an indirect bias", t.ind_bias);
    // (A matrix the SDK doesn't name moves nothing, a wrap past the last is GX_ITW_0's, and a stage without a
    // coordinate moves from 0: gx_tev.glsl. A display list can hold them.)
    if (t.ind_mtx > 15) return left("an indirect matrix", t.ind_mtx);
    if (t.ind_wrap_s > 7 || t.ind_wrap_t > 7) return left("an indirect wrap", t.ind_wrap_s > 7 ? t.ind_wrap_s : t.ind_wrap_t);
    k.v[kSpecFlags] |= kFlagIndirect;
    uint32_t w = uint32_t(t.ind_stage) | uint32_t(t.ind_format) << 2 | uint32_t(t.ind_bias) << 4 | uint32_t(t.ind_mtx) << 9 |
                 uint32_t(t.ind_wrap_s) << 13 | uint32_t(t.ind_wrap_t) << 16 | (t.ind_add_prev ? kIndAddPrev : 0u) |
                 uint32_t(t.ind_utc_lod) << 20 | uint32_t(t.ind_alpha) << kIndAlphaShift | kIndActive;
    if (t.ind_mtx != 0 || t.ind_alpha != 0) {  // the indirect stage's texel: an offset through the matrix, or bump alpha
        // One that is off, or whose map or coordinate isn't set, has no texel: no offset, and a bump alpha of 0.
        if (t.ind_stage >= s.num_ind_stages) return goes_on("a TEV stage reading an indirect stage that is off", t.ind_stage, &s), w;
        const State::IndStage& n = s.ind[t.ind_stage];
        if (n.coord >= 8 || n.map >= 8) return goes_on("an indirect stage without a coordinate or a map", t.ind_stage, &s), w;
        if (n.scale_s > 15 || n.scale_t > 15) return left("an indirect texture coordinate scale", n.scale_s > 15 ? n.scale_s : n.scale_t);
        const unsigned shift = 8u * t.ind_stage;
        k.v[kSpecIndOrder] |= (uint32_t(n.map) | uint32_t(n.coord) << 3) << shift;
        k.v[kSpecIndScale] |= (uint32_t(n.scale_s) | uint32_t(n.scale_t) << 4) << shift;
        if ((t.ind_mtx & 3) != 0) {
            const State::IndMtx& m = s.ind_mtx[(t.ind_mtx & 3) - 1];
            int32_t* out = b.indmtx[(t.ind_mtx & 3) - 1];
            const auto pair = [&](float lo, float hi) {
                return static_cast<int32_t>((uint32_t(indirect_element(lo)) & 0xFFFFu) | uint32_t(indirect_element(hi)) << 16);
            };
            out[0] = pair(m.m[0], m.m[1]), out[1] = pair(m.m[2], m.m[3]), out[2] = pair(m.m[4], m.m[5]);
            out[3] = indirect_scale_exp(m.scale_exp);  // the 6 bits the hardware reads (-17 to 46)
        }
        w |= kIndLookup;
    }
    return w;
}

// A size in texels (s | t << 16) with a side of none taken as one: nothing is divided by 0.
uint32_t some_size(uint32_t size) { return size | uint32_t(!(size & 0xFFFFu)) | uint32_t(!(size >> 16)) << 16; }
uint32_t map_size(const TexMap& t) { return some_size(t.loaded ? t.width | uint32_t(t.height) << 16 : 0u); }

// What a configuration with indirect stages takes from the textures, which pack_draw doesn't see:
// each coordinate's scale into texels, as GX's setup unit has it (`scale`: setup_coord_scales), and
// each map's size; and the indirect stages' textures, bound. A coordinate that isn't generated is 0
// (transform), one that no map with something loaded has scaled is one texel's (the registers hold the
// scale less one), and a map with nothing loaded has the white texel's size.
void indirect_draw(const State& s, const Spec& k, const std::array<uint32_t, 8>& scale, DrawBlock& b, VkImageView (&views)[8],
                   VkSampler (&samps)[8]) {
    for (unsigned c = 0; c < 8; ++c) b.tcscale[c][0] = some_size(scale[c]), b.tcscale[c][3] = map_size(s.tex[c]);
    for (unsigned i = 0; i < s.num_tev_stages; ++i) {
        const uint32_t w = k.v[kSpecStageInd0 + i];
        if (!(w & kIndActive)) continue;
        if (!(w & kIndLookup)) continue;
        const uint32_t order = k.v[kSpecIndOrder] >> (8u * (w & 3u));
        const unsigned map = order & 7, coord = (order >> 3) & 7;
        if (coord >= s.num_texgens) goes_on("an indirect stage's texture coordinate, which isn't generated", coord, &s);
        const TexMap& tm = s.tex[map];
        begin_frame();
        const Image& im = texture(s, tm);
        views[map] = im.view;
        samps[map] = sampler(tm.mode0, tm.mode1, im.levels, finer_levels(im, tm));
    }
}

// The TEV configuration goes to the specialisation constants (shaders/
// gx.frag: a pipeline each, its selectors folded away); what changes from
// draw to draw goes to the uniform block.
void pack_draw(const State& s, DrawBlock& b, Spec& k) {
    std::memset(&b, 0, sizeof b);
    k = Spec{};
    for (unsigned i = 0; i < 4; ++i) {
        const ColorS10& r = s.tev_color[i];
        b.regs[i][0] = r.r, b.regs[i][1] = r.g, b.regs[i][2] = r.b, b.regs[i][3] = r.a;
        const Color& kc = s.kcolor[i];
        b.konst[i][0] = kc.r, b.konst[i][1] = kc.g, b.konst[i][2] = kc.b, b.konst[i][3] = kc.a;
        for (unsigned c = 0; c < 4; ++c) k.v[kSpecSwaps] |= uint32_t(s.swap_table[i][c] & 3) << (i * 8 + c * 2);
    }
    k.v[kSpecStages] = s.num_tev_stages;
    k.v[kSpecAlphaCompare] = uint32_t(s.alpha_comp0 & 7) | uint32_t(s.alpha_comp1 & 7) << 3 | uint32_t(s.alpha_op & 3) << 6;
    b.misc[0] = uint32_t(s.alpha_ref0) | uint32_t(s.alpha_ref1) << 8;
    // Destination alpha: the shader's alpha, but where the colour blends by the TEV's (dst_alpha_way).
    const DstAlpha dst_alpha = dst_alpha_way(s);
    if (dst_alpha != DstAlpha::None) b.misc[1] = s.dst_alpha;
    if (dst_alpha == DstAlpha::Written) k.v[kSpecFlags] |= kFlagDestAlpha;
    k.v[kSpecFlags] |= logic_help(s) << kLogicHelpShift;
    // Fog, from its registers (State::fog_regs, as GXSetFog or a display list wrote them): with
    // the depth zs from 0 at near to 1 at far, the distance into the fog (eye distance - start) /
    // (end - start) is A / (B - zs) - C in perspective (A = far * near / ((far - near) (end -
    // start)), B = far / (far - near), C = start / (end - start)) and A * zs - C orthographic
    // (A = (far - near) / (end - start), C = (start - near) / (end - start)). A and C carry the
    // registers' 11-bit mantissas, as the hardware's do (they were full floats). An empty range
    // is A = 0, B = 0.5, C = 0, which is no fog anywhere (a way to turn fog off with its type left
    // set).
    if (s.fog_type != 0) {
        // GXFogType: 2, 4-7 perspective, 10, 12-15 orthographic. The function's other two values
        // (1 and 3, which the SDK never names) still fog: drawn as linear, said once. (Function 0 is
        // no fog in either projection: State::fog_type is 0 for it.)
        if ((s.fog_type & 7) == 1 || (s.fog_type & 7) == 3) {
            static bool said = false;
            if (!said) said = true, std::fprintf(stderr, "qilin_run: GX: fog function %u (no GXFogType of its own): drawn as linear\n", unsigned(s.fog_type & 7));
        }
        k.v[kSpecFog] = s.fog_type;
        b.misc[2] = uint32_t(s.fog_color.r) | uint32_t(s.fog_color.g) << 8 | uint32_t(s.fog_color.b) << 16;
        const std::array<float, 3> abc = fog_constants(s);
        b.fog_abc[0] = abc[0], b.fog_abc[1] = abc[1], b.fog_abc[2] = abc[2];
        // GXSetFogRangeAdj (it was drawn as at the screen's centre everywhere): the eye's distance
        // grows towards the sides by k, the table's factor (256ths, 12 bits, 256 and up) at that
        // distance from the centre column, between its 32-pixel steps. draw() adds the centre's place.
        if (s.fog_range_adj) {
            k.v[kSpecFlags] |= kFlagFogRange;
            static bool said = false;
            if (!said) {
                said = true;
                std::fprintf(stderr, "qilin_run: GX: range fog on: centre %d, factors %u %u %u %u %u %u %u %u %u %u (256 = 1)\n",
                             int(int16_t(s.fog_range_center)), unsigned(s.fog_range_table[0]), unsigned(s.fog_range_table[1]),
                             unsigned(s.fog_range_table[2]), unsigned(s.fog_range_table[3]), unsigned(s.fog_range_table[4]),
                             unsigned(s.fog_range_table[5]), unsigned(s.fog_range_table[6]), unsigned(s.fog_range_table[7]),
                             unsigned(s.fog_range_table[8]), unsigned(s.fog_range_table[9]));
            }
            for (unsigned i = 0; i < 10; ++i) {
                const float f = float(s.fog_range_table[i] & 0xFFF) / 256.0f;
                b.fog_range[i / 4][i % 4] = f > 0.0f ? f : 1.0f / 256.0f;
            }
        }
    }
    b.depth_range[0] = std::clamp(s.viewport[4], 0.0f, 1.0f), b.depth_range[1] = std::clamp(s.viewport[5], 0.0f, 1.0f);
    // GXSetZTexture (it stopped every draw): the last stage's texel, read as an 8-, 16- or 24-bit
    // depth by the format the SDK names it with, replaces the pixel's depth or is added to it,
    // with the bias (gx_ztex.frag).
    const uint32_t zbits = s.ztex_fmt == kTexZ8 ? 0u : s.ztex_fmt == kTexZ16 ? 1u : s.ztex_fmt == kTexZ24X8 ? 2u : 3u;
    if (s.ztex_op != 0 && (s.ztex_op > 2 || zbits == 3 || !g.frag_ztex)) {
        goes_on(!g.frag_ztex ? "a Z texture (these shaders have no Z texture variant)" : "a Z texture of no known kind", s.ztex_op, &s);
    } else if (s.ztex_op != 0) {
        k.v[kSpecFlags] |= uint32_t(s.ztex_op) << 3 | zbits << 5;
        b.misc[3] = s.ztex_bias & 0xFFFFFFu;
    }
    for (unsigned i = 0; i < 8; ++i)
        if (s.tex_scale_manual[i]) {
            k.v[kSpecFlags] |= 1u << (8 + i);
            b.tcscale[i][1] = s.tex_scale_s[i], b.tcscale[i][2] = s.tex_scale_t[i];
        }
    for (unsigned i = 0; i < s.num_tev_stages; ++i) {
        TevStage t = s.tev[i];
        // Indirect texturing changes a stage's coordinate only through a matrix, a wrap or adding
        // the stage before's, and gives bump alpha; with none of them (GX_ITM_OFF, GX_ITW_OFF, no
        // add, GX_ITBA_OFF: GXSetTevDirect) the stage is direct, whatever its other settings.
        if (t.ind_mtx || t.ind_wrap_s || t.ind_wrap_t || t.ind_add_prev || t.ind_alpha)
            k.v[kSpecStageInd0 + i] = pack_indirect(s, i, b, k);
        // Values the shader would misread are replaced here (they ended the game): GXTevKColorSel
        // 0-7 and 12-31, GXTevKAlphaSel 0-7 and 16-31, ops 0-1 and 8-15, the
        // raster channels COLOR0A0, COLOR1A1, COLOR_ZERO and COLOR_NULL.
        if (t.kcolor_sel > 31 || (t.kcolor_sel >= 8 && t.kcolor_sel < 12)) goes_on("a TEV konst colour GX has no name for", t.kcolor_sel, &s), t.kcolor_sel = 0;
        if (t.kalpha_sel > 31 || (t.kalpha_sel >= 8 && t.kalpha_sel < 16)) goes_on("a TEV konst alpha GX has no name for", t.kalpha_sel, &s), t.kalpha_sel = 0;
        if (t.color_op > 15 || (t.color_op >= 2 && t.color_op < 8)) goes_on("a TEV colour op GX has no name for", t.color_op, &s), t.color_op = 0;
        if (t.alpha_op > 15 || (t.alpha_op >= 2 && t.alpha_op < 8)) goes_on("a TEV alpha op GX has no name for", t.alpha_op, &s), t.alpha_op = 0;
        // GX_ALPHA_BUMP and GX_ALPHA_BUMPN (7, 8: they stopped the game) read the bump alpha.
        if (t.channel != 4 && t.channel != 5 && t.channel != 6 && t.channel != 7 && t.channel != 8 && t.channel != 0xFF)
            goes_on("a TEV raster channel GX has no name for", t.channel, &s), t.channel = 6;  // (COLOR_ZERO)
        if ((t.coord != 0xFF && t.coord >= 8) || (t.map != 0xFF && t.map >= 8)) goes_on("a TEV stage's coordinate or map past the eighth", t.coord, &s), t.coord = t.map = 0xFF;
        if (t.color_out > 3 || t.alpha_out > 3) goes_on("a TEV output register past the fourth", t.color_out, &s), t.color_out &= 3, t.alpha_out &= 3;
        const uint32_t color_op = uint32_t(t.color_op) | uint32_t(t.color_bias) << 4 | uint32_t(t.color_scale) << 6 |
                                  uint32_t(t.color_clamp) << 8 | uint32_t(t.color_out) << 9;
        const uint32_t alpha_op = uint32_t(t.alpha_op) | uint32_t(t.alpha_bias) << 4 | uint32_t(t.alpha_scale) << 6 |
                                  uint32_t(t.alpha_clamp) << 8 | uint32_t(t.alpha_out) << 9;
        const bool textured = t.map != 0xFF && t.coord != 0xFF && !t.tex_disabled;
        uint32_t* w = &k.v[kSpecStage0 + 4 * i];
        w[0] = uint32_t(t.color_in[0]) | uint32_t(t.color_in[1]) << 4 | uint32_t(t.color_in[2]) << 8 |
               uint32_t(t.color_in[3]) << 12 | color_op << 16;
        w[1] = uint32_t(t.alpha_in[0]) | uint32_t(t.alpha_in[1]) << 4 | uint32_t(t.alpha_in[2]) << 8 |
               uint32_t(t.alpha_in[3]) << 12 | alpha_op << 16;
        w[2] = (textured ? (t.map & 7u) : 255u) | (textured ? (t.coord & 7u) : 0u) << 8 | uint32_t(t.channel) << 16;
        w[3] = uint32_t(t.kcolor_sel) | uint32_t(t.kalpha_sel) << 8 | uint32_t(t.ras_swap & 3) << 16 | uint32_t(t.tex_swap & 3) << 18;
    }
    // With indirect stages, every stage's coordinate (a next stage may add to it); without, none,
    // so the key of a direct configuration doesn't depend on coordinates no stage samples.
    if (k.v[kSpecFlags] & kFlagIndirect)
        for (unsigned i = 0; i < s.num_tev_stages; ++i) {
            const TevStage& t = s.tev[i];
            if (t.coord < 8) k.v[kSpecStageInd0 + i] |= uint32_t(t.coord) << 22 | kIndHasCoord;
            // (Adding to the first stage's, or to one without a coordinate: what was last moved, 0 at first.)
        }
}
// ---- the draw state, translated once for a run of draws alike ----
// pack_draw's and pipeline_key's results, kept with the bytes of the state
// they read (a superset: the TEV block from the stage count to the fog
// colour, the manual texture-coordinate scales, the depth range and the
// EFB's pixel format). A draw
// whose bytes there are the draw before's takes its block, specialisation
// and pipeline as they are (a run of draws of one material: a layout's
// panes, a font's glyphs). The bytes are compared where they are, and copied
// only when they differ. QILIN_CHECK_STATE_CACHE=1 translates every such
// draw again too and reports any difference (and the count at the end).
static_assert(std::is_standard_layout_v<State>);
constexpr size_t kTevBytesFrom = offsetof(State, num_tev_stages), kTevBytesTo = offsetof(State, pixel_fmt);  // (with the fog range table and the Z texture)
constexpr size_t kScaleBytesFrom = offsetof(State, tex_scale_manual), kScaleBytesTo = offsetof(State, cyl_wrap_s);
static_assert(kTevBytesFrom < offsetof(State, fog_color) && offsetof(State, fog_color) + sizeof(Color) <= kTevBytesTo);
static_assert(kScaleBytesFrom < offsetof(State, tex_scale_t) && offsetof(State, tex_scale_t) + sizeof(State::tex_scale_t) <= kScaleBytesTo);
struct DrawStateCache {
    bool valid = false;
    uint8_t tev[kTevBytesTo - kTevBytesFrom];
    uint8_t scales[kScaleBytesTo - kScaleBytesFrom];
    float depth[2];
    uint8_t pixel_fmt = 0;  // (pipeline_key's blend factors and pack_draw's destination alpha follow it)
    DrawBlock block;
    PipelineKey key;
    VkPipeline pipeline = VK_NULL_HANDLE, alpha_pipeline = VK_NULL_HANDLE;  // (Batch's)
} g_state_cache;

bool check_state_cache() {
    static const bool on = env_flag("QILIN_CHECK_STATE_CACHE");
    return on;
}

// The draw's block and pipeline: the cached ones if the state they come
// from is unchanged, else made again (and kept).
const DrawStateCache& translate_draw(const State& s) {
    DrawStateCache& c = g_state_cache;
    const auto* bytes = reinterpret_cast<const uint8_t*>(&s);
    if (c.valid && std::memcmp(c.tev, bytes + kTevBytesFrom, sizeof c.tev) == 0 &&
        std::memcmp(c.scales, bytes + kScaleBytesFrom, sizeof c.scales) == 0 && std::memcmp(c.depth, &s.viewport[4], sizeof c.depth) == 0 &&
        c.pixel_fmt == s.pixel_fmt) {
        ++stats().state_cache_hits;
        if (check_state_cache()) {
            DrawBlock block{};
            PipelineKey key;
            pack_draw(s, block, key.spec);
            key.blend = pipeline_key(s);
            ++stats().state_cache_checked;
            if (std::memcmp(&block, &c.block, sizeof block) != 0 || !(key == c.key)) {
                if (++stats().state_cache_differed <= 20)
                    std::fprintf(stderr, "qilin_run: state cache: draw %llu kept a translation that differs (%s)\n",
                                 static_cast<unsigned long long>(stats().draws),
                                 std::memcmp(&block, &c.block, sizeof block) != 0 ? "the uniform block" : "the pipeline key");
            }
        }
        return c;
    }
    c.valid = false;  // (pack_draw may stop the game: not kept half-made)
    pack_draw(s, c.block, c.key.spec);
    c.key.blend = pipeline_key(s);
    c.pipeline = pipeline(c.key), c.alpha_pipeline = VK_NULL_HANDLE;
    if (dst_alpha_way(s) == DstAlpha::Apart) {
        PipelineKey alpha = c.key;
        alpha.blend = (c.key.blend & (1u << 15 | 1u << 24)) | 1u << 9;  // the same depth, no blending, the alpha alone
        alpha.spec.v[kSpecFlags] |= kFlagDestAlpha;
        c.alpha_pipeline = pipeline(alpha);
    }
    std::memcpy(c.tev, bytes + kTevBytesFrom, sizeof c.tev);
    std::memcpy(c.scales, bytes + kScaleBytesFrom, sizeof c.scales);
    std::memcpy(c.depth, &s.viewport[4], sizeof c.depth);
    c.pixel_fmt = s.pixel_fmt;
    c.valid = true;
    return c;
}

// ---- the sink ----
class Renderer final : public Sink {
public:
    void draw(const State& s, const Draw& d) override {
        on_card([&] { draw_now(s, d); });
    }
    void before_draw() override {
        if (!g.recording) on_card([] { wait_for_frame_slot(); });
    }
    void copy_display(const State& s, uint32_t xfb, bool clear) override {
        on_card([&] { copy_display_now(s, xfb, clear); });
    }
    void show_display(uint32_t xfb, bool black) override {
        on_card([&] { show_display_now(xfb, black); });
        // The device lost, now or while the frame was drawn: the game parks here until there is one again.
        if (g_lost.load(std::memory_order_acquire)) request_lost_pause(true), park_if_requested();
    }
    void copy_texture(const State& s, uint32_t dest, bool clear) override {
        on_card([&] { copy_texture_now(s, dest, clear); });
    }

private:
    void draw_now(const State& s, const Draw& d);
    void copy_display_now(const State& s, uint32_t xfb, bool clear);
    void show_display_now(uint32_t xfb, bool black);
    void copy_texture_now(const State& s, uint32_t dest, bool clear);
} g_renderer;

// A copy's rectangle (EFB pixels: x, y, width, height) within the EFB, at the internal resolution.
VkRect2D efb_rect(const uint16_t rect[4]) {
    const uint32_t x = std::min<uint32_t>(rect[0], kEfbWidth), y = std::min<uint32_t>(rect[1], kEfbHeight);
    return {{int32_t(x * g.scale), int32_t(y * g.scale)},
            {std::min<uint32_t>(rect[2], kEfbWidth - x) * g.scale, std::min<uint32_t>(rect[3], kEfbHeight - y) * g.scale}};
}
// The render thread's: `colour` drawn over `r` through one of the masked clear pipelines.
void r_masked_fill(VkPipeline pipeline, const std::array<float, 4>& colour, const VkRect2D& r) {
    VkCommandBuffer cb = rcur().cb;
    const VkViewport viewport{float(r.offset.x), float(r.offset.y), float(r.extent.width), float(r.extent.height), 0, 1};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdSetViewport(cb, 0, 1, &viewport);
    vkCmdSetScissor(cb, 0, 1, &r);
    vkCmdPushConstants(cb, g.copy_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof colour, colour.data());
    vkCmdDraw(cb, 3, 1, 0, 0);
    g_rec.valid = false;  // (its pipeline and state replaced the draws')
}

// GX copies clear only the channels enabled for updates. Shrimp Shuffle
// clears alpha while retaining the RGB background for its next texture copy.
// In a format without alpha (efb_without_alpha) there is none to clear: the
// colour's clear leaves it at 255, as such an EFB reads, and an alpha update
// alone clears nothing.
void clear_efb(const State& s, const uint16_t rect[4]) {
    const bool no_alpha = efb_without_alpha(s);
    const bool rgb = s.color_update, alpha = no_alpha ? s.color_update : s.alpha_update;
    if (!rgb && !alpha && !s.z_update) return;
    begin_rendering();
    flush_batch();  // the draws before the clear are recorded before it
    VkClearAttachment ca[2]{};
    unsigned count = 0;
    const std::array<float, 4> colour = {s.clear_color.r / 255.0f, s.clear_color.g / 255.0f, s.clear_color.b / 255.0f,
                                         no_alpha ? 1.0f : s.clear_color.a / 255.0f};
    if (rgb && alpha) {
        VkClearAttachment& attachment = ca[count++];
        attachment.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        std::copy(colour.begin(), colour.end(), attachment.clearValue.color.float32);
    }
    if (s.z_update) {
        VkClearAttachment& attachment = ca[count++];
        attachment.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        attachment.clearValue.depthStencil = {float(s.clear_z) / float(0xFFFFFF), 0};
    }
    const VkClearRect r{efb_rect(rect), 0, 1};
    if (!r.rect.extent.width || !r.rect.extent.height) return;
    const VkPipeline masked_clear = rgb != alpha ? (rgb ? g.clear_rgb : g.clear_alpha) : VK_NULL_HANDLE;
    record([c0 = ca[0], c1 = ca[1], count, colour, masked_clear, r] {
        r_end_rendering();
        const VkClearAttachment both[2] = {c0, c1};
        for (unsigned i = 0; i < count; ++i) r_clear(both[i].aspectMask == VK_IMAGE_ASPECT_COLOR_BIT ? g_owed_color : g_owed_depth, r.rect, both[i].clearValue);
        if (masked_clear) r_fill(masked_clear, colour, r.rect);
        if (whole_passes()) {
            if (g_owed_color.is || g_owed_depth.is) r_begin_whole();
            r_end_rendering();
        }
    });
}

// Before a copy to a texture with alpha from a format without (efb_without_alpha): the EFB's
// alpha made 255 over the copy's source, as that format reads it. The renderer's EFB keeps the
// alpha draws write (RGBA8 underneath); copied as it was, a scene's translucent sprites, or the
// copy clear's alpha, came out as holes in a texture that is opaque on the console.
void opaque_efb_alpha(const uint16_t rect[4]) {
    const VkRect2D r = efb_rect(rect);
    if (!r.extent.width || !r.extent.height) return;
    begin_rendering();
    flush_batch();
    record([r] { r_fill(g.clear_alpha, {0.0f, 0.0f, 0.0f, 1.0f}, r); });
}

// What clear_efb clears of the depth after a copy of `rect`, if it is asked to.
VkRect2D depth_clear(const State& s, const uint16_t rect[4], bool clear) { return clear && s.z_update ? efb_rect(rect) : VkRect2D{}; }

// The copy pass's constants for a copy of `rect` (EFB pixels): the conversion, the 2x2 box, the
// format's bits; for a display copy GXSetDispCopyGamma's exponent. The copy filter (GXSetCopyFilter's
// vertical filter, the console's deflicker), unless the settings turn it off: its three lines'
// weights, the line above and below read one line away at the internal resolution (APPROX above
// 1x: the console's line is `scale` texels away, which would show three offset copies of an edge),
// kept within the source rectangle at an edge GXSetCopyClamp clamps, else read from the EFB beyond.
CopyBlock copy_block(const State& s, const uint16_t rect[4], uint32_t conversion, bool box, uint32_t quant, bool display) {
    const float k = float(g.scale);
    CopyBlock pc{};
    pc.src[0] = rect[0] * k, pc.src[1] = rect[1] * k, pc.src[2] = rect[2] * k, pc.src[3] = rect[3] * k;
    pc.mode[0] = conversion, pc.mode[1] = box ? 1u : 0u, pc.mode[2] = quant, pc.mode[3] = display ? 1u : 0u;
    // The setting is the display's deflicker: a texture copy keeps the game's filter (a blur
    // it draws with, for a glow or a soft shadow, is the picture's content).
    const std::array<uint32_t, 3> lines = copy_filter_lines(s.vfilter_enable && (!display || settings().copy_filter), s.vfilter);
    pc.filter[0] = float(lines[0]) / 64.0f, pc.filter[1] = float(lines[1]) / 64.0f, pc.filter[2] = float(lines[2]) / 64.0f;
    pc.filter[3] = display ? copy_gamma_exponent(s.gamma) : 1.0f;
    const float top = (s.copy_clamp & 1) ? float(rect[1]) * k : 0.0f;
    const float bottom = (s.copy_clamp & 2) ? float(uint32_t(rect[1]) + rect[3]) * k - 1.0f : float(kEfbHeight) * k - 1.0f;
    pc.rows[0] = top + 0.5f, pc.rows[1] = bottom + 0.5f, pc.rows[2] = 1.0f;
    return pc;
}

// The render thread's: the copy pass from the EFB into `view` (w x h, in COLOR_ATTACHMENT_OPTIMAL),
// from its colour or (`depth`: a depth copy) its depth. The depth goes back to an attachment at
// the next rendering pass (r_begin_pass).
void r_copy_pass(VkImageView view, uint32_t w, uint32_t h, const CopyBlock& pc, bool depth = false) {
    Frame& f = rcur();
    Image& source = depth ? g.efb_depth : g.efb_color;
    if (depth ? g_owed_depth.is : g_owed_color.is) r_settle();
    transition(f.cb, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT);
    const VkDescriptorSet set = allocate_set(f, g.copy_set_layout);
    VkDescriptorImageInfo ii{g.efb_sampler, source.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wr = vk_struct<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    wr.dstSet = set, wr.descriptorCount = 1, wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, wr.pImageInfo = &ii;
    vkUpdateDescriptorSets(g.device, 1, &wr, 0, nullptr);
    VkRenderingAttachmentInfo color = vk_struct<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
    color.imageView = view, color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri = vk_struct<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
    ri.renderArea = {{0, 0}, {w, h}}, ri.layerCount = 1, ri.colorAttachmentCount = 1, ri.pColorAttachments = &color;
    vkCmdBeginRendering(f.cb, &ri);
    vkCmdBindPipeline(f.cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.copy_pipeline);
    vkCmdBindDescriptorSets(f.cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.copy_layout, 0, 1, &set, 0, nullptr);
    const VkViewport vp{0, 0, float(w), float(h), 0, 1};
    const VkRect2D sc{{0, 0}, {w, h}};
    vkCmdSetViewport(f.cb, 0, 1, &vp);
    vkCmdSetScissor(f.cb, 0, 1, &sc);
    vkCmdPushConstants(f.cb, g.copy_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
    vkCmdDraw(f.cb, 3, 1, 0, 0);
    vkCmdEndRendering(f.cb);
    g_rec.valid = false;  // the copy's pipeline and state replaced the draws'
}

// GXCopyTex: the EFB's source rectangle into a texture image the later
// GXLoadTexObj of `dest` picks up (texture()), converted as the format says,
// halved by a 2x2 box with the mipmap flag. The copy stays on the GPU.
// A depth format copies the EFB's depth (the SDK switches the copy's source to Z for them): the
// bits the format keeps, laid out as the texture format of its size reads them (copy_format_of).
// They stopped the game. APPROX: the depth isn't averaged by the halving box nor put through the
// copy filter (the top-left texel of each 2x2 is taken).
void Renderer::copy_texture_now(const State& s, uint32_t dest, bool clear) {
    ++stats().texture_copies;
    const CopyFormat cf = copy_format(s.tex_dst_format);
    const bool depth = cf.depth();
    // One that can't be made leaves the texture as it is in memory; the clear it asks for is done all the same.
    if (!cf.known || (depth && !g.depth_sampled)) {
        goes_on(depth ? "a depth copy (this GPU can't read its depth images in shaders)" : "a copy to a texture in this format (YUV)", s.tex_dst_format, &s);
        begin_frame();
        if (clear) clear_efb(s, s.tex_src);
        return;
    }
    // The copy is as large as its source (halved, half as large); the texture's width only says how far apart
    // the rows lie. (It was stretched to the texture's size: a copy into a part of one filled it all.)
    const CopyShape shape = copy_shape(cf.mem_format, s.tex_src, s.tex_dst_width, s.tex_dst_height, s.tex_dst_mipmap, kEfbWidth, kEfbHeight, s.tex_dst_stride);
    const uint32_t w = shape.w, h = shape.h;
    begin_frame();
    if (w == 0 || h == 0) {  // nothing, or from outside the EFB (these ended the game)
        static bool said = false;
        if (!std::exchange(said, true))
            std::fprintf(stderr, "qilin_run: GX: a texture copy of %ux%u at %u, %u to a texture %u wide%s: not made (said once)\n", unsigned(s.tex_src[2]),
                         unsigned(s.tex_src[3]), unsigned(s.tex_src[0]), unsigned(s.tex_src[1]), unsigned(s.tex_dst_width), s.tex_dst_mipmap ? ", halved" : "");
        if (clear) clear_efb(s, s.tex_src);
        return;
    }
    // (RGBA8 and RGB5A3, IA, RA and A8: the copy formats that keep alpha)
    if (!depth && efb_without_alpha(s) && (cf.mode == 0 || cf.mode == 3 || cf.mode == 5 || cf.mode == 8)) opaque_efb_alpha(s.tex_src);
    flush_batch();
    // As texture() reads it: the cached mirror, and a whole 32 bytes, all GX's address register holds (the mark went
    // into the bytes past the copy's end, and no texture found the copy).
    const uint32_t at = norm_addr(dest) & ~31u;
    auto place = g_copies.end();  // the copy made there before in the same shape: made again
    for (auto [it, end] = g_copies.equal_range(at); it != end && place == g_copies.end(); ++it)
        if (const EfbCopy& o = it->second; o.width == w && o.height == h && o.row == shape.row && o.stride == shape.stride) place = it;
    if (place == g_copies.end()) place = g_copies.emplace(at, EfbCopy{});
    EfbCopy& c = place->second;
    if (c.image.img && (c.width != w || c.height != h || c.scale != g.scale))  // (the menu can change the scale)
        g.garbage.emplace_back(g.frame_number, c.image), c.image = Image{};
    c.scale = g.scale;
    const bool fresh = !c.image.img;  // a new image: nothing in it yet; else it was left ready to sample
    if (fresh)
        c.image = make_image(w * g.scale, h * g.scale, VK_FORMAT_R8G8B8A8_UNORM, kCopyUse, VK_IMAGE_ASPECT_COLOR_BIT, 1, ImageUse::Texture);
    // Its memory is marked again only if it isn't already (a copy every frame costs nothing).
    const bool marked = c.made && c.guest_bytes == shape.bytes && c.sure == shape.sure && !copy_backing_changed(at, c);
    c.width = w, c.height = h, c.format = cf.mem_format;
    c.row = shape.row, c.stride = shape.stride, c.guest_bytes = shape.bytes, c.sure = shape.sure;
    if (!marked) mark_copy(at, c);
    g_copy_span_most = std::max(g_copy_span_most, shape.bytes);
    c.serial = ++g_copy_serial, c.last_used = g.frame_number;
    const auto gone = [](auto it) {
        if (it->second.image.img) g.garbage.emplace_back(g.frame_number, it->second.image);
        return g_copies.erase(it);
    };
    // Copies made before into bytes that are all this one's now are gone, as on the console.
    for (auto it = g_copies.lower_bound(at); it != g_copies.end() && it->first < at + c.guest_bytes;) {
        const EfbCopy& o = it->second;
        if (&o != &c && copy_covers(at, shape, it->first, o.row, o.stride, o.guest_bytes)) it = gone(it);
        else ++it;
    }
    // (At most eight at one address, the oldest going first: made smaller and smaller, none covers the one before.)
    constexpr size_t kMostAtOnePlace = 8;
    while (g_copies.count(at) > kMostAtOnePlace) {
        const auto [from, end] = g_copies.equal_range(at);
        gone(std::min_element(from, end, [](const auto& a, const auto& b) { return a.second.serial < b.second.serial; }));
    }
    c.made_frame = g.frame_number + 1;
    if (!c.kept.empty()) std::vector<uint8_t>().swap(c.kept);  // (the picture before)

    // The copy keeps the internal resolution; its colour is cut to the format's bits, as the
    // console's copy writes them (they were kept whole: an RGB565 or I4 copy sampled back smoother
    // than the console's, with no banding where a game's effect counts on it).
    const uint32_t quant = depth                                                  ? kQuantNone  // (the shader keeps the format's bits)
                           : cf.mem_format == kTexRgb565                          ? kQuantRgb565
                           : cf.mem_format == kTexRgb5A3                          ? kQuantRgb5A3
                           : cf.mem_format == kTexI4 || cf.mem_format == kTexIA4 ? kQuant4
                                                                                  : kQuantNone;
    const unsigned half = s.tex_dst_mipmap ? 1 : 0;
    const uint16_t source[4] = {s.tex_src[0], s.tex_src[1], uint16_t(w << half), uint16_t(h << half)};
    CopyBlock pc = copy_block(s, source, cf.mode, s.tex_dst_mipmap, quant, false);
    if (depth) pc.filter[0] = 0.0f, pc.filter[1] = 1.0f, pc.filter[2] = 0.0f;
    record([img = c.image.img, view = c.image.view, fresh, w = w * g.scale, h = h * g.scale, pc, depth, cleared = depth_clear(s, s.tex_src, clear && !depth)] {
        r_end_rendering(cleared);
        Frame& f = rcur();
        transition(f.cb, img, fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        r_copy_pass(view, w, h, pc, depth);
        transition(f.cb, img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    });
    if (clear) clear_efb(s, s.tex_src);
}

void Renderer::draw_now(const State& s, const Draw& d) {
    const Timed timed(Section::Draw);
    ++stats().draws;
    stats().vertices += d.count;
    const uint8_t prim = d.primitive;
    const bool lines = prim == kLines || prim == kLineStrip, points = prim == kPoints;
    // Indirect stages (s.num_ind_stages) change nothing drawn unless a TEV
    // stage uses their offsets (pack_indirect, indirect_draw): set up but
    // unused, they are left alone (Shrimp Shuffle's layouts stopped here, #6).
    if (d.count == 0 || (s.cull == 3 && !lines && !points)) return;  // GX_CULL_ALL draws no triangles
    // A negative height flips the picture (Vulkan takes it as GX does); an empty viewport draws
    // nothing, nor does a negative width, which Vulkan can't take (it ended the game).
    if (s.viewport[2] == 0 || s.viewport[3] == 0) return;
    if (!(s.viewport[2] > 0) || !(s.viewport[3] == s.viewport[3])) return goes_on("a viewport with a negative width", 0, &s);
    // The scissor box offset (GXSetScissorBoxOffset, for drawing a picture larger than the EFB a
    // part at a time): screen coordinates less it are EFB pixels, the viewport's and the scissor's.
    const float box_x = float(s.scissor_offset[0]), box_y = float(s.scissor_offset[1]);
    const float vp_top = s.viewport[1] + (s.viewport_jitter ? 0.5f : 0.0f);  // (field 0's half line: not drawn, gx.cpp)
    const float placed[6] = {s.viewport[0] - box_x, vp_top - box_y, s.viewport[2], s.viewport[3], s.viewport[4], s.viewport[5]};
    if (!viewport_fits(placed, float(g.scale), g.max_viewport, g.viewport_bounds)) return;  // (one the device can't take)

    // vertices, transformed (into buffers kept from draw to draw: no
    // allocation per draw)
    static std::vector<GpuVertex> v, wide;  // wide: lines and points become quads in screen space
    static std::vector<uint32_t> order;
    v.resize(d.count), wide.clear(), order.clear();
    // A vertex whose position index is all ones never reaches primitive assembly (vertex_skipped):
    // the primitive is made of the others, a strip going on with the next vertex.
    uint32_t count = 0;
    for (uint32_t i = 0; i < d.count; ++i) {
        const uint8_t* bytes = d.vertices.data() + size_t(i) * d.vertex_size;
        if (vertex_skipped(s, bytes)) continue;
        InVertex in;
        read_vertex(s, d, bytes, in);
        transform(s, in, v[count++]);
    }
    v.resize(count);
    switch (prim) {
    case kQuads:
    case kQuads2:
        for (uint32_t q = 0; q + 3 < count; q += 4) order.insert(order.end(), {q, q + 1, q + 2, q, q + 2, q + 3});
        break;
    case kTriangles:
        for (uint32_t i = 0; i + 2 < count; i += 3) order.insert(order.end(), {i, i + 1, i + 2});
        break;
    case kTriangleStrip:
        for (uint32_t i = 2; i < count; ++i) {
            if (i & 1) order.insert(order.end(), {i - 1, i - 2, i});
            else order.insert(order.end(), {i - 2, i - 1, i});
        }
        break;
    case kTriangleFan:
        for (uint32_t i = 2; i < count; ++i) order.insert(order.end(), {0u, i - 1, i});
        break;
    default: {
        // GX widens a line across its minor axis (vertically if it's more
        // horizontal than vertical), by the line width in sixths of a pixel;
        // a point is a square of the point size. Offsets are made in pixels
        // and taken back into clip space at each vertex's w. APPROX: the
        // texture coordinate offsets (GXSetLineWidth's second argument).
        const float vw = std::max(std::fabs(s.viewport[2]), 1.0f), vh = std::max(std::fabs(s.viewport[3]), 1.0f);
        auto shifted = [&](const GpuVertex& p, float dx_px, float dy_px) {
            GpuVertex q = p;
            q.pos[0] += dx_px * 2.0f / vw * p.pos[3];
            q.pos[1] += dy_px * 2.0f / vh * p.pos[3];
            return q;
        };
        if (points) {
            const float r = s.point_size / 2;
            for (const GpuVertex& p : v) {
                const GpuVertex a = shifted(p, -r, -r), b = shifted(p, r, -r), c = shifted(p, r, r), e = shifted(p, -r, r);
                wide.insert(wide.end(), {a, b, c, a, c, e});
            }
            break;
        }
        const float r = s.line_width / 2;
        const uint32_t step = prim == kLines ? 2 : 1;
        for (uint32_t i = 0; i + 1 < count; i += step) {
            const GpuVertex& a = v[i];
            const GpuVertex& b = v[i + 1];
            if (a.pos[3] == 0 || b.pos[3] == 0) continue;
            const float dx = (b.pos[0] / b.pos[3] - a.pos[0] / a.pos[3]) * vw, dy = (b.pos[1] / b.pos[3] - a.pos[1] / a.pos[3]) * vh;
            const bool horizontal = std::fabs(dx) >= std::fabs(dy);
            const float ox = horizontal ? 0 : r, oy = horizontal ? r : 0;
            const GpuVertex a0 = shifted(a, -ox, -oy), a1 = shifted(a, ox, oy), b0 = shifted(b, -ox, -oy), b1 = shifted(b, ox, oy);
            wide.insert(wide.end(), {a0, a1, b1, a0, b1, b0});
        }
        break;
    }
    }
    if (order.empty() && wide.empty()) return;
    const bool use_wide = !wide.empty();
    const std::vector<GpuVertex>& src = use_wide ? wide : v;
    const uint32_t n = static_cast<uint32_t>(use_wide ? wide.size() : order.size());

    const DrawStateCache& translated = translate_draw(s);
    // Whole blocks, so two compare by their bytes; copied only to be changed.
    const DrawBlock* blockp = &translated.block;
    static DrawBlock scaled;  // (the game's thread's, as the vertex buffers above)
    VkPipeline pipe = translated.pipeline;  // (pipelines are never destroyed while the game runs)
    const VkPipeline alpha_pipe = translated.alpha_pipeline;
    const auto by_efb_alpha = [](uint8_t factor) { return (factor & 7) >= 6; };
    const bool alpha_last = alpha_pipe && (by_efb_alpha(s.blend_src) || by_efb_alpha(s.blend_dst));
    // The setup unit's coordinate scales as this draw leaves them (kept from draw to draw: a
    // coordinate no stage scales keeps an earlier draw's, as the registers do).
    static std::array<uint32_t, 8> su{};
    setup_coord_scales(s, su);
    const VkSampler plain = sampler(0);  // looked up once (the menu remakes samplers: not kept across draws)
    VkImageView views[8];
    VkSampler samps[8];
    for (unsigned m = 0; m < 8; ++m) views[m] = g.blank.view, samps[m] = plain;
    // Coordinates a direct stage samples with, scaled by another map's size than its own: one
    // coordinate feeding stages whose maps differ in size is scaled by the last such map only
    // (setup_coord_scales), so the others' textures are sampled at that map's scale, as on the
    // console. They were each sampled whole, at their own size.
    uint32_t rescaled = 0;
    for (unsigned i = 0; i < s.num_tev_stages; ++i) {
        const TevStage& t = s.tev[i];
        if (t.map == 0xFF || t.coord == 0xFF || t.tex_disabled) continue;
        const TexMap& tm = s.tex[t.map & 7];
        begin_frame();
        const Image& im = texture(s, tm);
        views[t.map & 7] = im.view;
        samps[t.map & 7] = sampler(tm.mode0, tm.mode1, im.levels, finer_levels(im, tm));
        const uint32_t own = map_size(tm);
        if (t.coord < 8 && !s.tex_scale_manual[t.coord] && !(translated.key.spec.v[kSpecStageInd0 + i] & kIndActive) && su[t.coord] &&
            su[t.coord] != own)
            rescaled |= 1u << t.coord;
    }
    // A coordinate scaled by hand or by another map: the shader takes it into texels and divides by
    // each map's size in the game's texels (not its image's: a texture pack's replacement, or an
    // EFB copy at an internal resolution above 1x, is larger; dividing by the image's size took one
    // scale correction per coordinate, wrong for all but one of two maps of different sizes).
    if (rescaled || ((translated.key.spec.v[kSpecFlags] >> 8) & 0xFFu)) {
        if (blockp != &scaled) scaled = *blockp, blockp = &scaled;
        for (unsigned c = 0; c < 8; ++c) {
            const TexMap& tm = s.tex[c];
            scaled.tcscale[c][3] = map_size(tm);
            if (rescaled & (1u << c)) scaled.tcscale[c][1] = su[c] & 0xFFFFu, scaled.tcscale[c][2] = su[c] >> 16;
        }
    }
    if (rescaled) {
        PipelineKey key = translated.key;
        key.spec.v[kSpecFlags] |= rescaled << 8;
        pipe = pipeline(key);
    }
    if (translated.key.spec.v[kSpecFlags] & kFlagIndirect) {
        if (blockp != &scaled) scaled = *blockp, blockp = &scaled;
        indirect_draw(s, translated.key.spec, su, scaled, views, samps);
    }
    if (translated.key.spec.v[kSpecFlags] & kFlagFogRange) {  // the centre column (screen pixels) in EFB texels
        if (blockp != &scaled) scaled = *blockp, blockp = &scaled;
        scaled.fog_range[2][2] = (float(s.fog_range_center) - float(s.scissor_offset[0])) * float(g.scale);
        scaled.fog_range[2][3] = 1.0f / (32.0f * float(g.scale));
    }
    const DrawBlock& block = *blockp;

    begin_rendering();
    Frame& f = cur();
    // GX's viewport and scissor are in EFB pixels: times the internal scale.
    const float k = float(g.scale);
    VkViewport vp{placed[0] * k, placed[1] * k, placed[2] * k, placed[3] * k, placed[4], placed[5]};
    vp.minDepth = std::clamp(vp.minDepth, 0.0f, 1.0f), vp.maxDepth = std::clamp(vp.maxDepth, 0.0f, 1.0f);
    // The scissor box, moved by the offset, within the EFB (Vulkan takes no negative corner).
    const auto within = [](int64_t at, uint32_t most) { return uint32_t(std::clamp<int64_t>(at, 0, most)); };
    const int64_t left = int64_t(s.scissor[0]) - s.scissor_offset[0], top = int64_t(s.scissor[1]) - s.scissor_offset[1];
    const uint32_t sx = within(left, kEfbWidth), sy = within(top, kEfbHeight);
    const uint32_t sx1 = within(left + s.scissor[2], kEfbWidth), sy1 = within(top + s.scissor[3], kEfbHeight);
    const VkRect2D sc{{int32_t(sx * g.scale), int32_t(sy * g.scale)}, {(sx1 - sx) * g.scale, (sy1 - sy) * g.scale}};
    // GX culls by its screen-space winding: front faces are clockwise there,
    // as in Vulkan's framebuffer space (both y down). GX culls triangles only.
    const VkCullModeFlags cull = lines || points ? VK_CULL_MODE_NONE
                                 : s.cull == 1   ? VK_CULL_MODE_FRONT_BIT
                                 : s.cull == 2   ? VK_CULL_MODE_BACK_BIT
                                                 : VK_CULL_MODE_NONE;
    const VkBool32 ztest = s.z_enable ? VK_TRUE : VK_FALSE, zwrite = s.z_enable && s.z_update ? VK_TRUE : VK_FALSE;
    const auto zop = static_cast<VkCompareOp>(s.z_func & 7);  // GX's order is Vulkan's

    const Slice vs = take(f.vtx, VkDeviceSize(n) * sizeof(GpuVertex), 16);
    auto* dst = reinterpret_cast<GpuVertex*>(vs.ptr);
    if (use_wide) std::memcpy(dst, src.data(), size_t(n) * sizeof(GpuVertex));
    else
        for (uint32_t i = 0; i < n; ++i) dst[i] = src[order[i]];

    // The same as the open batch, its vertices right after the batch's: one
    // draw longer.
    Batch& b = g_batch;
    if (b.open && b.pipeline == pipe && b.alpha_pipeline == alpha_pipe && b.alpha_last == alpha_last && b.vbuf == vs.buf &&
        vs.offset == b.voffset + VkDeviceSize(b.count) * sizeof(GpuVertex) &&
        b.cull == cull && b.ztest == ztest && b.zwrite == zwrite && b.zop == zop && std::memcmp(&b.vp, &vp, sizeof vp) == 0 &&
        std::memcmp(&b.sc, &sc, sizeof sc) == 0 && std::memcmp(b.views, views, sizeof views) == 0 &&
        std::memcmp(b.samps, samps, sizeof samps) == 0 && std::memcmp(&b.block, &block, sizeof block) == 0) {
        b.count += n;
        return;
    }
    flush_batch();

    // The uniform block: the batch before's if this frame's and the same
    // (a draw that differs only in its state, its depth or its place),
    // so the render thread finds the same set at the same offset bound.
    if (!(g_batch_ubo_frame == g.frame_number + 1 && std::memcmp(&b.block, &block, sizeof block) == 0)) {
        const Slice us = take(f.ubo, sizeof block, g.ubo_align);  // the render thread makes the descriptor set
        std::memcpy(us.ptr, &block, sizeof block);
        b.ubo = us.buf, b.ubo_offset = us.offset, g_batch_ubo_frame = g.frame_number + 1;
    }
    b.open = true, b.pipeline = pipe, b.alpha_pipeline = alpha_pipe, b.alpha_last = alpha_last;
    b.block = block, b.vp = vp, b.sc = sc, b.cull = cull;
    b.ztest = ztest, b.zwrite = zwrite, b.zop = zop, b.vbuf = vs.buf, b.voffset = vs.offset, b.count = n;
    std::memcpy(b.views, views, sizeof views);
    std::memcpy(b.samps, samps, sizeof samps);
}

// A frame (RGBA rows, top first) as a 24-bit BMP (bottom-up BGR rows, each
// padded to 4 bytes). A file that can't be written stops: the run asked.
void write_bmp(const char* dir, uint64_t number, const uint8_t* rgba, uint32_t w, uint32_t h) {
    char path[1024];
    std::snprintf(path, sizeof path, "%s/frame_%06llu.bmp", dir, static_cast<unsigned long long>(number));
    std::FILE* out = std::fopen(path, "wb");
    if (!out) {
        std::fprintf(stderr, "qilin_run: QILIN_FRAME_DUMP: can't write %s\n", path);
        throw Stop{Stop::Unsupported, 0, 0};
    }
    const uint32_t row = (w * 3 + 3) & ~3u, image = row * h;
    uint8_t header[54] = {'B', 'M'};
    auto put32 = [&](unsigned at, uint32_t v) {
        for (unsigned i = 0; i < 4; ++i) header[at + i] = uint8_t(v >> (8 * i));
    };
    put32(2, 54 + image), put32(10, 54), put32(14, 40), put32(18, w), put32(22, h);
    header[26] = 1, header[28] = 24;
    put32(34, image);
    std::fwrite(header, 1, sizeof header, out);
    std::vector<uint8_t> line(row, 0);
    for (uint32_t y = h; y-- > 0;) {
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t* p = rgba + 4 * (size_t(y) * w + x);
            line[3 * x] = p[2], line[3 * x + 1] = p[1], line[3 * x + 2] = p[0];
        }
        std::fwrite(line.data(), 1, row, out);
    }
    std::fclose(out);
}

// The picture's place in the window, as the settings say: whole multiples
// of the console's picture (854x480 at 16:9, 640x480 at 4:3; the sharpest),
// the largest that keeps its shape, or the whole window.
VkRect2D picture_rect() {
    const float W = float(g.extent.width), H = float(g.extent.height);
    const bool wide = console().widescreen;
    const Scaling mode = settings().scaling;
    if (mode == Scaling::stretch) return {{0, 0}, g.extent};
    if (mode == Scaling::integer) {
        // The picture's own lines (528 for a PAL 50 Hz copy, 456 for some): 480 squeezed
        // those into uneven multiples, the line doubling the mode is there to avoid.
        const uint32_t bh = g.last_h && g.scale ? std::max<uint32_t>(g.last_h / g.scale, 1) : 480;
        const uint32_t bw = uint32_t(std::ceil(float(bh) * (wide ? 16.0f / 9.0f : 4.0f / 3.0f) - 0.01f));
        const uint32_t k = std::min(g.extent.width / bw, g.extent.height / bh);
        if (k >= 1)
            return {{int32_t((g.extent.width - bw * k) / 2), int32_t((g.extent.height - bh * k) / 2)}, {bw * k, bh * k}};
    }
    const float aspect = wide ? 16.0f / 9.0f : 4.0f / 3.0f;
    float w = W, h = H;
    if (w / h > aspect) w = h * aspect;
    else h = w / aspect;
    return {{int32_t((W - w) / 2), int32_t((H - h) / 2)}, {uint32_t(w), uint32_t(h)}};
}

// The internal resolution for a setting: as set, or for 0 the whole number of
// times the console's 480 lines fit the display's height in pixels (3x on a
// 1440-line display, 2x at 1080, 4x at 2160), 1-8.
// At most what the GPU's images and viewports take for the EFB (640 x 528 times it): a phone's
// or a Pi's GPU with 4096 takes 6x, and 7x or 8x made images it can't (said once).
uint32_t resolve_scale(uint32_t setting) {
    uint32_t scale = setting;
    if (!scale) {
        const SDL_DisplayMode* m = g.window ? SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(g.window)) : nullptr;
        const double h = m ? double(m->h) * double(m->pixel_density > 0 ? m->pixel_density : 1.0f) : 480.0;
        scale = std::clamp(uint32_t(h / 480.0), 1u, 8u);
    }
    const uint32_t most = std::max(1u, std::min({g.max_image_2d / kEfbWidth, g.max_viewport[0] / kEfbWidth, g.max_viewport[1] / kEfbHeight}));
    if (scale > most) {
        static bool said = false;
        if (g.device && !std::exchange(said, true))
            std::fprintf(stderr, "qilin_run: an internal resolution of %ux is more than this GPU's images take: %ux\n", scale, most);
        scale = most;
    }
    return scale;
}

// ---- the CRT look (settings: look = crt; shaders/crt.frag) ----
// The picture drawn into the window's image through the CRT shader instead
// of blitted: made on first use, for the window's format (made again if that
// changes). The render thread's.
struct CrtPass {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipeline plain = VK_NULL_HANDLE;  // shaders/plain.frag: the picture shown smaller than drawn, averaged
    VkPipeline graded[2] = {};          // the averaging one and the CRT with the player's own colours: made when first asked for
    VkSampler sampler = VK_NULL_HANDLE, nearest = VK_NULL_HANDLE;
    VkShaderModule vert = VK_NULL_HANDLE, frag = VK_NULL_HANDLE, plain_frag = VK_NULL_HANDLE, graded_frag[2] = {};
} g_crt;
struct CrtPush {
    float uv_scale[2];
    float lines, scanlines, mask, unused[3];
    float rows[3][4], power;  // the player's colours (shaders/grade.glsl; from byte 32 there)
};
static_assert(offsetof(CrtPush, rows) == 32 && sizeof(CrtPush) == 84);
// Only what colours_of makes of the settings; nothing asked for: any is false, and the passes are those without it.
Colours own_colours() {
    const Settings& s = settings();
    return colours_of(s.brightness, s.contrast, s.gamma, s.saturation, s.colour_aid, s.colour_aid_strength);
}

void make_crt_pass(bool graded) {
    const bool same_format = g_crt.format == g.swap_format;
    if (g_crt.pipeline && same_format && (!graded || g_crt.graded[0])) return;
    if (!g_crt.set_layout) {
        VkDescriptorSetLayoutBinding b{};
        b.binding = 0, b.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, b.descriptorCount = 1;
        b.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo li = vk_struct<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
        li.bindingCount = 1, li.pBindings = &b;
        vk_check(vkCreateDescriptorSetLayout(g.device, &li, nullptr, &g_crt.set_layout), "vkCreateDescriptorSetLayout");
        const VkPushConstantRange pr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(CrtPush)};
        VkPipelineLayoutCreateInfo pl = vk_struct<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        pl.setLayoutCount = 1, pl.pSetLayouts = &g_crt.set_layout, pl.pushConstantRangeCount = 1, pl.pPushConstantRanges = &pr;
        vk_check(vkCreatePipelineLayout(g.device, &pl, nullptr, &g_crt.layout), "vkCreatePipelineLayout");
        VkSamplerCreateInfo si = vk_struct<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;  // along a line: the frame's own detail
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vk_check(vkCreateSampler(g.device, &si, nullptr, &g_crt.sampler), "vkCreateSampler");
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;
        vk_check(vkCreateSampler(g.device, &si, nullptr, &g_crt.nearest), "vkCreateSampler");
        g_crt.vert = shader(k_present_vert, sizeof k_present_vert);
        g_crt.frag = shader(k_crt_frag, sizeof k_crt_frag);
        g_crt.plain_frag = shader(k_plain_frag, sizeof k_plain_frag);
    }
    if (!same_format)  // the window's format changed (the GPU is idle then)
        for (VkPipeline* p : {&g_crt.plain, &g_crt.pipeline, &g_crt.graded[0], &g_crt.graded[1]})
            if (const VkPipeline old = std::exchange(*p, VkPipeline(VK_NULL_HANDLE))) vkDestroyPipeline(g.device, old, nullptr);
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT, stages[0].module = g_crt.vert, stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT, stages[1].module = g_crt.frag, stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vin = vk_struct<VkPipelineVertexInputStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
    VkPipelineInputAssemblyStateCreateInfo ia = vk_struct<VkPipelineInputAssemblyStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = vk_struct<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
    vp.viewportCount = 1, vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = vk_struct<VkPipelineRasterizationStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
    rs.polygonMode = VK_POLYGON_MODE_FILL, rs.cullMode = VK_CULL_MODE_NONE, rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = vk_struct<VkPipelineMultisampleStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState att{};
    att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb = vk_struct<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
    cb.attachmentCount = 1, cb.pAttachments = &att;
    const VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy = vk_struct<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
    dy.dynamicStateCount = 2, dy.pDynamicStates = dyn;
    VkPipelineRenderingCreateInfo ri = vk_struct<VkPipelineRenderingCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
    ri.colorAttachmentCount = 1, ri.pColorAttachmentFormats = &g.swap_format;
    VkGraphicsPipelineCreateInfo pi = vk_struct<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    pi.pNext = &ri, pi.stageCount = 2, pi.pStages = stages, pi.pVertexInputState = &vin, pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vp, pi.pRasterizationState = &rs, pi.pMultisampleState = &ms, pi.pColorBlendState = &cb;
    pi.pDynamicState = &dy, pi.layout = g_crt.layout;
    const auto make = [&](VkPipeline& into, VkShaderModule frag) {
        if (into) return;
        stages[1].module = frag;
        vk_check(vkCreateGraphicsPipelines(g.device, g.pipeline_cache, 1, &pi, nullptr, &into), "vkCreateGraphicsPipelines");
        g_pipeline_keys.made_apart();
    };
    make(g_crt.pipeline, g_crt.frag);
    make(g_crt.plain, g_crt.plain_frag);
    if (graded) {
        if (!g_crt.graded_frag[0]) {
            g_crt.graded_frag[0] = shader(k_plain_graded_frag, sizeof k_plain_graded_frag);
            g_crt.graded_frag[1] = shader(k_crt_graded_frag, sizeof k_crt_graded_frag);
        }
        for (int i = 0; i < 2; ++i) make(g_crt.graded[i], g_crt.graded_frag[i]);
    }
    g_crt.format = g.swap_format;
}

// The picture to show: its image, and the corner of it that holds the
// picture (the last frame's, or the SMAA and FSR passes' result).
struct Shown {
    Image* image;
    uint32_t w, h;
};

// The picture through the CRT shader (or, `crt` false, the averaging one) into
// the window's image `image` (its layout TRANSFER_DST before and after), within `r`.
void crt_pass(Frame& f, VkCommandBuffer cb, uint32_t image, const VkRect2D& r, const Shown& shown, const Colours& colours, bool crt = true) {
    make_crt_pass(colours.any);
    const VkImage dst = g.swap_images[image];
    transition(cb, *shown.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    transition(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    const VkDescriptorSet set = allocate_set(f, g_crt.set_layout);
    const VkDescriptorImageInfo ii{crt || settings().smooth ? g_crt.sampler : g_crt.nearest, shown.image->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w = vk_struct<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    w.dstSet = set, w.descriptorCount = 1, w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w.pImageInfo = &ii;
    vkUpdateDescriptorSets(g.device, 1, &w, 0, nullptr);
    VkRenderingAttachmentInfo color = vk_struct<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
    color.imageView = g.swap_views[image], color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;  // the bars around it stay black
    VkRenderingInfo ri = vk_struct<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
    ri.renderArea = {{0, 0}, g.extent}, ri.layerCount = 1, ri.colorAttachmentCount = 1, ri.pColorAttachments = &color;
    vkCmdBeginRendering(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, colours.any ? g_crt.graded[crt] : crt ? g_crt.pipeline : g_crt.plain);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_crt.layout, 0, 1, &set, 0, nullptr);
    const VkViewport vp{float(r.offset.x), float(r.offset.y), float(r.extent.width), float(r.extent.height), 0, 1};
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &r);
    const Settings& s = settings();
    CrtPush push{{float(shown.w) / float(shown.image->w), float(shown.h) / float(shown.image->h)},
                 float(g.last_h) / float(g.scale), float(s.scanlines) / 100.0f, float(s.mask) / 100.0f, {}, {}, colours.power};
    for (size_t i = 0; i < 3; ++i) std::copy(colours.rows[i].begin(), colours.rows[i].end(), push.rows[i]);
    vkCmdPushConstants(cb, g_crt.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
    transition(cb, dst, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
}

// ---- SMAA and FSR 1 (settings: smaa, fsr, sharpness; shaders/post) ----
// Before the picture is shown, as Billy Hatcher QilinRecomp's host does it
// (its post.cpp): SMAA 1x at the picture's own size, then AMD FSR 1 up to the
// size it's shown at (EASU scales, RCAS sharpens; compute shaders, so only on
// a queue that runs them, and never at whole multiples, where it would only
// blur). The picture (a corner of last_frame) is first copied to an image of
// its own size, which the passes read whole. Everything is made on first use,
// and the images again when a size changes (the GPU idle first: a window
// resized, a new internal resolution). The descriptor sets are the frame's
// own. The render thread's.
namespace smaa_tables {  // SMAA's area and search textures (iryoku/smaa, MIT), fetched at configure
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-variable"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#endif
#include "smaa/AreaTex.h"
#include "smaa/SearchTex.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
}  // namespace smaa_tables
constexpr uint32_t kAreaW = 160, kAreaH = 560, kSearchW = 64, kSearchH = 16;
static_assert(sizeof smaa_tables::areaTexBytes == size_t{kAreaW} * kAreaH * 2 &&
              sizeof smaa_tables::searchTexBytes == size_t{kSearchW} * kSearchH);

struct PostPass {
    VkSampler linear = VK_NULL_HANDLE, nearest = VK_NULL_HANDLE;
    VkDescriptorSetLayout smaa_set_layout = VK_NULL_HANDLE, fsr_set_layout = VK_NULL_HANDLE;
    VkPipelineLayout smaa_layout = VK_NULL_HANDLE, fsr_layout = VK_NULL_HANDLE;
    VkPipeline smaa[3] = {}, fsr[2] = {};
    Image input;          // the picture, at its own size
    Image smaa_images[3];  // edges, blending weights, the result
    Image fsr_images[2];   // EASU's output, RCAS's
    Image area, search;    // SMAA's tables
    Buffer tables;         // their bytes, uploaded by the first frame with SMAA
    bool tables_uploaded = false;
} g_post;

void make_post_samplers() {
    if (g_post.linear) return;
    VkSamplerCreateInfo si = vk_struct<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    vk_check(vkCreateSampler(g.device, &si, nullptr, &g_post.linear), "vkCreateSampler");
    si.magFilter = si.minFilter = VK_FILTER_NEAREST;
    vk_check(vkCreateSampler(g.device, &si, nullptr, &g_post.nearest), "vkCreateSampler");
}

VkPipelineLayout post_layout(VkDescriptorSetLayout& set_layout, const VkDescriptorType* types, uint32_t bindings,
                             VkShaderStageFlags stages, VkShaderStageFlags push_stages, uint32_t push_bytes) {
    VkDescriptorSetLayoutBinding b[3]{};
    for (uint32_t i = 0; i < bindings; ++i)
        b[i].binding = i, b[i].descriptorType = types[i], b[i].descriptorCount = 1, b[i].stageFlags = stages;
    VkDescriptorSetLayoutCreateInfo li = vk_struct<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    li.bindingCount = bindings, li.pBindings = b;
    vk_check(vkCreateDescriptorSetLayout(g.device, &li, nullptr, &set_layout), "vkCreateDescriptorSetLayout");
    const VkPushConstantRange pr{push_stages, 0, push_bytes};
    VkPipelineLayoutCreateInfo pl = vk_struct<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    pl.setLayoutCount = 1, pl.pSetLayouts = &set_layout, pl.pushConstantRangeCount = 1, pl.pPushConstantRanges = &pr;
    VkPipelineLayout layout;
    vk_check(vkCreatePipelineLayout(g.device, &pl, nullptr, &layout), "vkCreatePipelineLayout");
    return layout;
}

void make_smaa() {
    if (g_post.smaa_layout) return;
    const VkDescriptorType sampled[3] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                         VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
    g_post.smaa_layout = post_layout(g_post.smaa_set_layout, sampled, 3, VK_SHADER_STAGE_FRAGMENT_BIT,
                                     VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 16);
    const struct {
        const uint32_t* code;
        size_t bytes;
    } code[3][2] = {{{k_smaa1_vert, sizeof k_smaa1_vert}, {k_smaa1_frag, sizeof k_smaa1_frag}},
                    {{k_smaa2_vert, sizeof k_smaa2_vert}, {k_smaa2_frag, sizeof k_smaa2_frag}},
                    {{k_smaa3_vert, sizeof k_smaa3_vert}, {k_smaa3_frag, sizeof k_smaa3_frag}}};
    for (uint32_t pass = 0; pass < 3; ++pass) {
        VkPipelineShaderStageCreateInfo stages[2]{};
        for (int i = 0; i < 2; ++i) {
            stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
            stages[i].module = shader(code[pass][i].code, code[pass][i].bytes);
            stages[i].pName = "main";
        }
        VkPipelineVertexInputStateCreateInfo vin = vk_struct<VkPipelineVertexInputStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
        VkPipelineInputAssemblyStateCreateInfo ia = vk_struct<VkPipelineInputAssemblyStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp = vk_struct<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
        vp.viewportCount = 1, vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs = vk_struct<VkPipelineRasterizationStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
        rs.polygonMode = VK_POLYGON_MODE_FILL, rs.cullMode = VK_CULL_MODE_NONE, rs.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo ms = vk_struct<VkPipelineMultisampleStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState att{};
        att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cb = vk_struct<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
        cb.attachmentCount = 1, cb.pAttachments = &att;
        const VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dy = vk_struct<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
        dy.dynamicStateCount = 2, dy.pDynamicStates = dyn;
        VkPipelineRenderingCreateInfo ri = vk_struct<VkPipelineRenderingCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
        ri.colorAttachmentCount = 1, ri.pColorAttachmentFormats = &kEfbColor;
        VkGraphicsPipelineCreateInfo pi = vk_struct<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
        pi.pNext = &ri, pi.stageCount = 2, pi.pStages = stages, pi.pVertexInputState = &vin, pi.pInputAssemblyState = &ia;
        pi.pViewportState = &vp, pi.pRasterizationState = &rs, pi.pMultisampleState = &ms, pi.pColorBlendState = &cb;
        pi.pDynamicState = &dy, pi.layout = g_post.smaa_layout;
        vk_check(vkCreateGraphicsPipelines(g.device, g.pipeline_cache, 1, &pi, nullptr, &g_post.smaa[pass]), "vkCreateGraphicsPipelines");
        g_pipeline_keys.made_apart();
        for (const VkPipelineShaderStageCreateInfo& stage : stages) vkDestroyShaderModule(g.device, stage.module, nullptr);
    }
    // The tables: the area texture (two channels) and the search texture (one).
    g_post.area = make_image(kAreaW, kAreaH, VK_FORMAT_R8G8_UNORM, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                             VK_IMAGE_ASPECT_COLOR_BIT);
    g_post.search = make_image(kSearchW, kSearchH, VK_FORMAT_R8_UNORM, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT);
    g_post.tables = make_buffer(sizeof smaa_tables::areaTexBytes + sizeof smaa_tables::searchTexBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    std::memcpy(g_post.tables.map, smaa_tables::areaTexBytes, sizeof smaa_tables::areaTexBytes);
    std::memcpy(g_post.tables.map + sizeof smaa_tables::areaTexBytes, smaa_tables::searchTexBytes, sizeof smaa_tables::searchTexBytes);
}

void make_fsr() {
    if (g_post.fsr_layout) return;
    const VkDescriptorType types[2] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
    g_post.fsr_layout = post_layout(g_post.fsr_set_layout, types, 2, VK_SHADER_STAGE_COMPUTE_BIT, VK_SHADER_STAGE_COMPUTE_BIT, 80);
    const struct {
        const uint32_t* code;
        size_t bytes;
    } code[2] = {{k_fsr_easu, sizeof k_fsr_easu}, {k_fsr_rcas, sizeof k_fsr_rcas}};
    for (int i = 0; i < 2; ++i) {
        VkComputePipelineCreateInfo ci = vk_struct<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = shader(code[i].code, code[i].bytes);
        ci.stage.pName = "main";
        ci.layout = g_post.fsr_layout;
        vk_check(vkCreateComputePipelines(g.device, g.pipeline_cache, 1, &ci, nullptr, &g_post.fsr[i]), "vkCreateComputePipelines");
        g_pipeline_keys.made_apart();
        vkDestroyShaderModule(g.device, ci.stage.module, nullptr);
    }
}

// An image of the passes', `w` x `h`: made again (the GPU idle first) when its size changes.
// False: no graphics memory for it.
bool post_image(Image& im, uint32_t w, uint32_t h, VkImageUsageFlags usage) {
    if (im.img && im.w == w && im.h == h) return true;
    if (im.img) {
        vk_check(vkDeviceWaitIdle(g.device), "vkDeviceWaitIdle");
        free_image(im);
    }
    im = try_image(w, h, kEfbColor, usage, VK_IMAGE_ASPECT_COLOR_BIT);
    return im.img != VK_NULL_HANDLE;
}
// Out of graphics memory: the picture is shown without this pass until the settings are applied
// again (apply_display_settings), instead of the game ending.
bool g_no_smaa = false, g_no_fsr = false;
void leave_out(bool& pass, const char* name, Image* images, size_t count) {
    pass = true;
    vk_check(vkDeviceWaitIdle(g.device), "vkDeviceWaitIdle");
    for (size_t i = 0; i < count; ++i) free_image(images[i]);
    std::fprintf(stderr, "qilin_run: Vulkan: no graphics memory for %s: the picture is shown without it\n", name);
}

void write_set(VkDescriptorSet set, uint32_t binding, VkDescriptorType type, VkSampler sampler, VkImageView view, VkImageLayout layout) {
    const VkDescriptorImageInfo ii{sampler, view, layout};
    VkWriteDescriptorSet w = vk_struct<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    w.dstSet = set, w.dstBinding = binding, w.descriptorCount = 1, w.descriptorType = type, w.pImageInfo = &ii;
    vkUpdateDescriptorSets(g.device, 1, &w, 0, nullptr);
}

// Whether FSR runs for a picture `w` x `h` shown in `r`: asked for, on a
// queue with compute, not at whole multiples, and shown larger than drawn.
bool fsr_runs(const Settings& s, uint32_t w, uint32_t h, const VkRect2D& r) {
    return s.fsr && g.compute && s.scaling != Scaling::integer && r.extent.width && r.extent.height &&
           (r.extent.width > w || r.extent.height > h);
}

// The passes the settings ask for, recorded into `cb` before the picture is
// shown in `r`: the picture to show then (the last frame itself with none).
Shown post_pass(Frame& f, VkCommandBuffer cb, const VkRect2D& r) {
    const Settings& s = settings();
    const uint32_t w = g.last_w, h = g.last_h;
    // (A hot phone, or one saving its battery, does the game's own work only, if the player wants that.)
    const bool sparing = s.ease_off && phone::sparing();
    bool smaa = s.smaa && !g_no_smaa && !sparing, fsr = fsr_runs(s, w, h, r) && !g_no_fsr && !sparing;
    // Their images first, before anything is recorded into them: a pass without room is left out.
    if ((smaa || fsr) && !post_image(g_post.input, w, h, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)) {
        if (smaa) leave_out(g_no_smaa, "SMAA", g_post.smaa_images, 3);
        if (fsr) leave_out(g_no_fsr, "FSR", g_post.fsr_images, 2);
        smaa = fsr = false;
    }
    if (smaa)
        for (Image& im : g_post.smaa_images)
            if (!post_image(im, w, h, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) {
                leave_out(g_no_smaa, "SMAA", g_post.smaa_images, 3);
                smaa = false;
                break;
            }
    if (fsr)
        for (Image& im : g_post.fsr_images)
            if (!post_image(im, r.extent.width, r.extent.height,
                            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) {
                leave_out(g_no_fsr, "FSR", g_post.fsr_images, 2);
                fsr = false;
                break;
            }
    if (!smaa && !fsr) return {&g.last_frame, w, h};
    constexpr VkImageLayout read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    constexpr VkImageAspectFlags colour = VK_IMAGE_ASPECT_COLOR_BIT;
    constexpr VkDescriptorType sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    make_post_samplers();
    // The picture, copied out of its corner of the last frame.
    transition(cb, g.last_frame, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, colour);
    transition(cb, g_post.input, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, colour);
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {colour, 0, 0, 1};
    region.extent = {w, h, 1};
    vkCmdCopyImage(cb, g.last_frame.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_post.input.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                   &region);
    transition(cb, g_post.input, read, colour);
    Shown out{&g_post.input, w, h};
    if (smaa) {
        make_smaa();
        if (!g_post.tables_uploaded) {
            const struct {
                Image* image;
                VkDeviceSize offset;
            } uploads[] = {{&g_post.area, 0}, {&g_post.search, sizeof smaa_tables::areaTexBytes}};
            for (const auto& u : uploads) {
                transition(cb, *u.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, colour);
                VkBufferImageCopy bic{};
                bic.bufferOffset = u.offset;
                bic.imageSubresource = {colour, 0, 0, 1};
                bic.imageExtent = {u.image->w, u.image->h, 1};
                vkCmdCopyBufferToImage(cb, g_post.tables.buf, u.image->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
                transition(cb, *u.image, read, colour);
            }
            g_post.tables_uploaded = true;
        }
        // What each pass reads: the colour; the edges, the area and search tables; the colour and the weights.
        const VkImageView inputs[3][3] = {{g_post.input.view, g_post.area.view, g_post.search.view},
                                          {g_post.smaa_images[0].view, g_post.area.view, g_post.search.view},
                                          {g_post.input.view, g_post.smaa_images[1].view, g_post.search.view}};
        const float metrics[4] = {1.0f / float(w), 1.0f / float(h), float(w), float(h)};
        for (uint32_t pass = 0; pass < 3; ++pass) {
            const VkDescriptorSet set = allocate_set(f, g_post.smaa_set_layout);
            for (uint32_t i = 0; i < 3; ++i) write_set(set, i, sampled, i == 2 ? g_post.nearest : g_post.linear, inputs[pass][i], read);
            Image& target = g_post.smaa_images[pass];
            transition(cb, target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, colour);
            VkRenderingAttachmentInfo ca = vk_struct<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
            ca.imageView = target.view, ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ca.loadOp = pass == 2 ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_CLEAR;  // edge detection discards the rest
            ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo ri = vk_struct<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
            ri.renderArea = {{0, 0}, {w, h}}, ri.layerCount = 1, ri.colorAttachmentCount = 1, ri.pColorAttachments = &ca;
            vkCmdBeginRendering(cb, &ri);
            const VkViewport viewport{0, 0, float(w), float(h), 0, 1};
            const VkRect2D scissor{{0, 0}, {w, h}};
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_post.smaa[pass]);
            vkCmdSetViewport(cb, 0, 1, &viewport);
            vkCmdSetScissor(cb, 0, 1, &scissor);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_post.smaa_layout, 0, 1, &set, 0, nullptr);
            vkCmdPushConstants(cb, g_post.smaa_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof metrics, metrics);
            vkCmdDraw(cb, 3, 1, 0, 0);
            vkCmdEndRendering(cb);
            transition(cb, target, read, colour);
        }
        out.image = &g_post.smaa_images[2];
    }
    if (fsr) {
        make_fsr();
        const uint32_t ow = r.extent.width, oh = r.extent.height;
        const float sharpness = float(std::min<uint32_t>(s.sharpness, 100)) / 100.0f;
        for (uint32_t pass = 0; pass < 2; ++pass) {
            Image& target = g_post.fsr_images[pass];
            const VkDescriptorSet set = allocate_set(f, g_post.fsr_set_layout);
            write_set(set, 0, sampled, g_post.linear, pass == 0 ? out.image->view : g_post.fsr_images[0].view, read);
            write_set(set, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, target.view, VK_IMAGE_LAYOUT_GENERAL);
            transition(cb, target, VK_IMAGE_LAYOUT_GENERAL, colour);
            uint32_t push[20] = {};
            if (pass == 0) fsr::easu_constants(w, h, ow, oh, push);
            else fsr::rcas_constants(sharpness, push);
            push[16] = ow, push[17] = oh;
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_post.fsr[pass]);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_post.fsr_layout, 0, 1, &set, 0, nullptr);
            vkCmdPushConstants(cb, g_post.fsr_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, push);
            vkCmdDispatch(cb, (ow + 15) / 16, (oh + 15) / 16, 1);  // a 16x16 tile a group
            transition(cb, target, read, colour);
        }
        out = {&g_post.fsr_images[1], ow, oh};
    }
    return out;
}

// ---- frame times (the F3 readout) ----
// The time between presents, over the last 20 s at 60 frames a second: the
// render thread adds, the main thread reads, under a lock (once a frame).
std::mutex g_ft_lock;
std::array<float, kFrameTimeWindow> g_ft{};
size_t g_ft_next = 0, g_ft_count = 0;
uint64_t g_ft_last = 0;  // the render thread's: the last present (steady ns)

void note_frame_time() {
    const auto now = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    const uint64_t last = std::exchange(g_ft_last, now);
    if (!last) return;
    std::lock_guard l(g_ft_lock);
    g_ft[g_ft_next] = float(double(now - last) / 1e6);
    g_ft_next = (g_ft_next + 1) % kFrameTimeWindow;
    if (g_ft_count < kFrameTimeWindow) ++g_ft_count;
}

// Tests: a frame's end is taken for a lost device, at lose_device's word or once the game has shown as
// many seconds of frames (60 a second) as QILIN_TEST_DEVICE_LOST says (several: with commas between).
std::atomic<bool> g_lose{false};
bool lose_now() {
    static std::vector<double> at = [] {
        std::vector<double> seconds;
        const char* v = std::getenv("QILIN_TEST_DEVICE_LOST");
        for (char* end = nullptr; v && *v; v = *end == ',' ? end + 1 : end) {
            const double s = std::strtod(v, &end);
            if (end == v || !(s >= 0)) {
                std::fprintf(stderr, "qilin_run: QILIN_TEST_DEVICE_LOST is seconds, with commas between them\n");
                break;
            }
            seconds.push_back(s);
        }
        return seconds;
    }();
    if (g_lose.exchange(false)) return true;
    if (at.empty()) return false;
    const std::lock_guard l(g_rq.m);
    return std::erase_if(at, [](double s) { return double(g_rq.frames_submitted) / 60.0 >= s; }) > 0;
}

// The end of a frame: a window image gets the last picture (and the menu
// over it, if one is open), then the frame is submitted and presented.
void finish_frame(Frame& f) {
    VkCommandBuffer cb = f.cb;
    const char* missed = "it has no swapchain";  // why this picture doesn't reach the window, if it doesn't
    g.surface_lost.renew(recreate_surface);
    if (!g.surface_lost.is() && (g.resized.exchange(false) || !g.swapchain)) {
        // Minimised (no size: make_swapchain fails), tried again every quarter second, not
        // every frame: each try waited for the GPU to go idle, a stall in every frame for as
        // long as the window stayed minimised.
        static std::chrono::steady_clock::time_point s_failed{};
        const auto now = std::chrono::steady_clock::now();
        if (s_failed != std::chrono::steady_clock::time_point{} && now - s_failed < std::chrono::milliseconds(250)) {
            g.resized.store(true);
        } else {
            vk_check(vkDeviceWaitIdle(g.device), "vkDeviceWaitIdle");
            s_failed = make_swapchain() ? std::chrono::steady_clock::time_point{} : now;
        }
    }
    uint32_t image = UINT32_MAX;
    if (g.swapchain && !g.surface_lost.is()) {
        // Bounded (it waited for ever): a compositor that stops releasing
        // images (a covered window on some Wayland ones, a display asleep)
        // drops this picture instead of stopping the renderer, and the game
        // behind it. A quarter of a second: far beyond any wait in play.
        // Without an image the frame is still submitted, with nothing to
        // show (as for a minimised window); a timed-out acquire leaves the
        // semaphore unsignalled, so there is nothing to undo. Once one has
        // timed out, the next ones only ask (no wait) until an image comes
        // again: the wait is paid once, not by every frame, so the game and
        // its sound go on at their own speed behind a window nobody shows.
        constexpr uint64_t kAcquireNs = 250'000'000;
        const VkResult r =
            vkAcquireNextImageKHR(g.device, g.swapchain, g.acquire_stuck ? 0 : kAcquireNs, f.acquired, VK_NULL_HANDLE, &image);
        g.acquire_stuck = r == VK_TIMEOUT || r == VK_NOT_READY;
        if (r == VK_ERROR_OUT_OF_DATE_KHR) g.resized = true, image = UINT32_MAX, missed = "its swapchain is out of date each time";
        else if (r == VK_ERROR_SURFACE_LOST_KHR) g.surface_lost.set(), image = UINT32_MAX, missed = "its surface was lost";
        else if (g.acquire_stuck) image = UINT32_MAX, missed = "the display gives no image back";
        else if (r != VK_SUBOPTIMAL_KHR) vk_check(r, "vkAcquireNextImageKHR");
        // This image's last present done with its semaphore before it is
        // signalled again (this frame's submit), and its fence ready for this one.
        if (image != UINT32_MAX && wait_presented(&g.presented[image], 1))
            vk_check(vkResetFences(g.device, 1, &g.presented[image]), "vkResetFences");
    }
    if (image != UINT32_MAX) {
        const VkImage dst = g.swap_images[image];
        transition(cb, dst, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        const VkClearColorValue black{};
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
        writes_done(cb);  // the bars' black before the picture's blit over it
        if (g.last_w && g.last_h) {
            const VkRect2D r = picture_rect();
            const Shown shown = post_pass(f, cb, r);  // SMAA and FSR, if asked
            const Colours colours = own_colours();
            if (settings().look == Look::crt && g.swap_drawable) {
                crt_pass(f, cb, image, r, shown, colours);
            } else if (g.swap_drawable && r.extent.width && r.extent.height &&
                       (colours.any || (settings().smooth && (shown.w > r.extent.width || shown.h > r.extent.height)))) {
                crt_pass(f, cb, image, r, shown, colours, false);  // drawn larger than it is shown: averaged down
            } else {
                transition(cb, *shown.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
                VkImageBlit blit{};
                blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                blit.srcOffsets[1] = {int32_t(shown.w), int32_t(shown.h), 1};
                blit.dstOffsets[0] = {r.offset.x, r.offset.y, 0};
                blit.dstOffsets[1] = {r.offset.x + int32_t(r.extent.width), r.offset.y + int32_t(r.extent.height), 1};
                vkCmdBlitImage(cb, shown.image->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                               &blit, settings().smooth ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
            }
        }
        std::function<void(VkCommandBuffer)> overlay;
        {
            std::lock_guard l(g.overlay_lock);  // the menu sets it from the main thread
            overlay = g.overlay;
        }
        if (overlay && g.swap_drawable) {  // the menu, over the picture
            transition(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
            VkRenderingAttachmentInfo color = vk_struct<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
            color.imageView = g.swap_views[image], color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo ri = vk_struct<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
            ri.renderArea = {{0, 0}, g.extent}, ri.layerCount = 1, ri.colorAttachmentCount = 1, ri.pColorAttachments = &color;
            vkCmdBeginRendering(cb, &ri);
            overlay(cb);
            vkCmdEndRendering(cb);
            transition(cb, dst, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_ASPECT_COLOR_BIT);
        } else {
            transition(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_ASPECT_COLOR_BIT);
        }
    }
    if (f.stamped) {
        vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, g.timestamps, g_rslot * 2 + 1);
        f.timed = true;
    }
    vk_check(vkEndCommandBuffer(cb), "vkEndCommandBuffer");
    VkCommandBufferSubmitInfo cbi = vk_struct<VkCommandBufferSubmitInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO);
    cbi.commandBuffer = cb;
    VkSemaphoreSubmitInfo wait = vk_struct<VkSemaphoreSubmitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO);
    VkSemaphoreSubmitInfo signal = vk_struct<VkSemaphoreSubmitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO);
    // The window's image is waited for only where it is first written (its clear and blit, the
    // CRT pass and the menu: transfers and colour output): the frame's draws into the EFB, its
    // copies and its passes run while the display still holds the image. Waited for at every stage,
    // the whole frame waited behind the display, and a heavy frame at a high internal resolution
    // started late enough to miss its vblank with vsync on.
    wait.semaphore = f.acquired;
    wait.stageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo2 si = vk_struct<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
    si.commandBufferInfoCount = 1, si.pCommandBufferInfos = &cbi;
    if (image != UINT32_MAX) {
        signal.semaphore = g.rendered[image], signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        si.waitSemaphoreInfoCount = 1, si.pWaitSemaphoreInfos = &wait;
        si.signalSemaphoreInfoCount = 1, si.pSignalSemaphoreInfos = &signal;
    }
    if (lose_now()) vk_check(VK_ERROR_DEVICE_LOST, "vkQueueSubmit2 (a test)");
    queue_submit(g.device, g.queue, si, f.fence);
    g_last_frame_unsubmitted = false;
    bool reached = false;
    if (image != UINT32_MAX) {
        VkPresentInfoKHR pi = vk_struct<VkPresentInfoKHR>(VK_STRUCTURE_TYPE_PRESENT_INFO_KHR);
        pi.waitSemaphoreCount = 1, pi.pWaitSemaphores = &g.rendered[image];
        pi.swapchainCount = 1, pi.pSwapchains = &g.swapchain, pi.pImageIndices = &image;
        VkSwapchainPresentFenceInfoEXT fenced = vk_struct<VkSwapchainPresentFenceInfoEXT>(VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT);
        if (g.present_fences) {
            fenced.swapchainCount = 1, fenced.pFences = &g.presented[image];
            pi.pNext = &fenced;
        }
        const VkResult r = vkQueuePresentKHR(g.queue, &pi);
        if (r == VK_ERROR_OUT_OF_DATE_KHR) g.resized = true;
        else if (r == VK_SUBOPTIMAL_KHR) {
            if (g.suboptimal_rebuilds.fetch_add(1) < 3) g.resized = true;  // (else used as it is: see suboptimal_rebuilds)
        } else if (r == VK_ERROR_SURFACE_LOST_KHR) {
            g.surface_lost.set();
        } else {
            vk_check(r, "vkQueuePresentKHR");
        }
        reached = r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR;
        if (reached) g.surface_wait.shown();
        else missed = r == VK_ERROR_SURFACE_LOST_KHR ? "its surface was lost" : "its swapchain is out of date each time";
        g_presented.fetch_add(1, std::memory_order_relaxed);
        note_frame_time();
        if (start_steps() && reached) {
            static bool shown = false, drawn = false;
            if (!std::exchange(shown, true)) start_step("the first picture handed over");
            if (!drawn && stats().draws) drawn = true, start_step("the first picture with something of the game's drawn");
        }
    }
    // A window that is there to be seen and gets no picture (ShowWatch): said, and the swapchain made
    // again, then, where the player is at the window, its surface as well. Before, a display that
    // never gave an image back left the last picture standing until the game was started again.
    std::string said;
    if (reached) {
        said = g.watch.shown(steady_ms());
    } else if (const SDL_WindowFlags flags = SDL_GetWindowFlags(g.window); flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN | SDL_WINDOW_OCCLUDED)) {
        g.watch.idle();
    } else {
        const uint64_t now = steady_ms();
        said = g.watch.missed(now, missed);
        if ([[maybe_unused]] const unsigned times = g.watch.remake(now)) {
            g.resized = true;
#if !defined(__APPLE__)  // (a view's layer there: recreate_surface can't make it)
            if (times >= 2 && (flags & SDL_WINDOW_INPUT_FOCUS)) g.surface_lost.set();
#endif
        }
    }
    if (!said.empty()) std::fprintf(stderr, "qilin_run: Vulkan: %s\n", said.c_str());
}

// ---- the vblank lock ----
// With the display lock on (host.cpp: the game's clock at the display's
// rate), the frames come at the display's rate but at no particular moment
// of its refresh: a present lands anywhere between two vblanks and waits up
// to a whole refresh to be shown, and as the two clocks drift (a few in a
// hundred thousand) the moment slides until it crosses a vblank, when frames
// are shown unevenly for a while. Here each present's slack (the time to the
// next vblank, from the compositor's timing) is steered to a small target by
// nudging the game's clock (within 0.2% of the lock's speed, a PI loop on
// the slack's average): the frame is shown as soon after it is drawn as the
// display allows, every frame alike. The target keeps a margin for the
// frames' own spread (1 ms plus four standard deviations, at least 3 ms for
// the GPU and the compositor's latch: at 2.5 ms about one frame in 500 just
// missed its vblank, measured at 120 Hz on a GTX 1080 Ti). Windows only
// (the compositor's vblank times); elsewhere the display lock alone.
// Switched by the main thread (lock_frames_to_vblank, whenever the display
// changes); the rest is the render thread's.
std::atomic<double> g_vbl_base{0.0};  // the display lock's speed; 0: off
std::mutex g_vbl_switch;              // g_vbl_base's changes, against the steering's last setting
std::atomic<double> g_vbl_last_slack{0.0};  // ms before the vblank, averaged (the F3 readout)
struct VblankLock {
    double base = 0;                  // the speed the averages below are for (a new one starts them again)
    double mean = 0, var = 0;         // the slack's error from the target (ns), averaged
    double integral = 0, delta = 0;   // the loop's state; the speed is base * (1 + delta)
    uint64_t last = 0, frames = 0, skipped = 0;
    double slack_sum = 0, target = 0;
    uint64_t slack_count = 0, late = 0;
} g_vbl;

void steer_to_vblank() {
    const double base = g_vbl_base.load(std::memory_order_relaxed);
    if (base == 0) return;
    if (base != g_vbl.base) {  // a new lock: start again
        g_vbl.base = base, g_vbl.frames = 0, g_vbl.integral = 0, g_vbl.delta = 0, g_vbl.last = 0;
    }
    uint64_t vblank = 0, period = 0;
    if (!display_vblank(vblank, period)) return;
    const auto now = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    const double dt = g_vbl.last ? double(now - g_vbl.last) : 0;
    g_vbl.last = now;
    // A frame that took far longer (loading, a pause) says nothing of the
    // phase: start the averages again from the next.
    if (dt <= 0 || dt > 4.0 * 1e9 / 59.0) {
        ++g_vbl.skipped;
        g_vbl.frames = 0;
        return;
    }
    const double p = double(period);
    double since = std::fmod(double(int64_t(now - vblank)), p);
    if (since < 0) since += p;
    const double slack = p - since;  // to the next vblank
    // The target from the spread so far; the error wrapped into half a
    // refresh either way, so a frame just past a vblank reads as late, not as
    // a whole refresh early.
    // (Above 166 Hz half a refresh is under the 3 ms floor: half a refresh
    // then. std::clamp with its floor above its ceiling is undefined, and a
    // 240 Hz display locks, each frame shown four times.)
    g_vbl.target = std::clamp(1e6 + 4.0 * std::sqrt(g_vbl.var), std::min(3.0e6, p / 2), p / 2);
    double e = slack - g_vbl.target;
    if (e > p / 2) e -= p;
    if (e < -p / 2) e += p;
    // Just missed a vblank, once locked (the average within half a
    // millisecond of the target): counted for the report.
    if (g_vbl.frames >= 16 && std::abs(g_vbl.mean) < 0.5e6 && slack > p - 0.5e6) ++g_vbl.late;
    ++g_vbl.frames;
    constexpr double a = 1.0 / 16;  // about a quarter of a second
    if (g_vbl.frames == 1) g_vbl.mean = e, g_vbl.var = 0;
    const double d = e - g_vbl.mean;
    g_vbl.mean += a * d;
    g_vbl.var = (1 - a) * (g_vbl.var + a * d * d);
    if (g_vbl.frames < 16) return;  // the averages settle first
    g_vbl.slack_sum += slack, ++g_vbl.slack_count;
    g_vbl_last_slack.store((g_vbl.target + g_vbl.mean) / 1e6, std::memory_order_relaxed);  // the F3 readout
    // PI: presenting early (slack above the target) slows the game a little,
    // so its frames come later. Gains for a well-damped loop that settles in
    // about 10 s: Kp 1/s, Ki 0.25/s^2 (e in seconds).
    const double es = g_vbl.mean / 1e9, dts = dt / 1e9;
    g_vbl.integral = std::clamp(g_vbl.integral + 0.25 * es * dts, -0.001, 0.001);
    g_vbl.delta = std::clamp(-(1.0 * es + g_vbl.integral), -0.002, 0.002);
    // Only while this lock still holds (the main thread may have changed it): looked at and set
    // under the switch's lock, so a change of the display between the two (a laptop's panel going
    // from 60 to 144 Hz on its charger) can't be overtaken by a speed steered for the display before,
    // which held the game's clock, and its sound, off the new display's for good.
    if (g_vbl.frames % 4 == 0) {
        const std::lock_guard l(g_vbl_switch);
        if (g_vbl_base.load(std::memory_order_relaxed) == base) set_time_base_speed(base * (1.0 + g_vbl.delta));
    }
}

// GXCopyDisp: the EFB's source rectangle goes to the XFB at `xfb` (its slot's picture: gx.hpp's
// XfbSlots), through the copy pass: GXSetDispCopyGamma's curve and the copy filter (the settings'
// copy_filter), as the console's copy does (it was copied as it was: no gamma, no filter). The EFB
// is cleared there if asked. It goes to the window only at VIFlush (show_display), and only if VI
// scans that XFB, as on the console, where a copy to an XFB is seen only once VI is told to scan
// it: a game may copy several times in a frame. Rhythm Heaven Fever's CDynTex::update (Shrimp
// Shuffle) copies twice around drawing a texture, only to clear the EFB; shown, those copies made
// the picture flicker black, and at 180 frames a second with vsync off (#9).
void Renderer::copy_display_now(const State& s, uint32_t xfb, bool clear) {
    const Timed timed(Section::Present);
    ++stats().display_copies;
    begin_frame();
    if (s.disp_src[2] == 0 || s.disp_src[3] == 0 || uint32_t(s.disp_src[0]) + s.disp_src[2] > kEfbWidth ||
        uint32_t(s.disp_src[1]) + s.disp_src[3] > kEfbHeight) {  // (as a texture copy of these: it ended the game)
        static bool said = false;
        if (!std::exchange(said, true))
            std::fprintf(stderr, "qilin_run: GX: a display copy of %ux%u at %u, %u: not made (said once)\n", unsigned(s.disp_src[2]), unsigned(s.disp_src[3]),
                         unsigned(s.disp_src[0]), unsigned(s.disp_src[1]));
        if (clear) clear_efb(s, s.disp_src);
        return;
    }
    flush_batch();
    // The XFB's lines: GXSetDispCopyYScale's scale stretches the source's lines (a PAL game's
    // shorter EFB to VI's 574 or 528 lines), as the copy writes them. They were the source's:
    // a scaled picture came out short, and the integer scaling mode took its lines for the
    // picture's.
    const uint32_t lines = std::min(display_copy_lines(s.disp_src[3], s.disp_yscale), kXfbHeight);
    const uint32_t rw = s.disp_src[2] * g.scale, rh = lines * g.scale;
    const unsigned at = g.xfb_book.copy(xfb, rw, rh);
    if (!g.xfb[at].img)
        g.xfb[at] = make_image(kEfbWidth * g.scale, kXfbHeight * g.scale, kEfbColor,
                               VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    const CopyBlock pc = copy_block(s, s.disp_src, 1, false, kQuantNone, true);  // (1: RGB, opaque: an XFB has no alpha)
    record([at, rw, rh, pc, cleared = depth_clear(s, s.disp_src, clear)] {
        r_end_rendering(cleared);
        transition(rcur().cb, g.xfb[at], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        r_copy_pass(g.xfb[at].view, rw, rh, pc);
    });
    if (clear) clear_efb(s, s.disp_src);
}

// The size of the picture last shown, the game's side (a black screen keeps it).
uint32_t g_shown_w = 0, g_shown_h = 0;

// VIFlush: the frame. The XFB VI scans goes to the window (nothing new to show if it is the
// picture shown already: no copy to it since); black while VISetBlack blanks the screen. Then the
// game parks here if the menu asked.
void Renderer::show_display_now(uint32_t xfb, bool black) {
    // -1: nothing new (the same XFB again, or the screen still blanked): the picture on screen is
    // shown again, as VI scans the same memory. The frame still ends here: before, nothing was
    // submitted while the screen stayed black or unchanged, every draw piled into one command
    // buffer, the menu couldn't pause the game and the frame counters stood still.
    const int at = g.xfb_book.show(xfb, black);
    const bool repeat = at == -1;
    // Nothing drawn or copied since the last one (two VIFlush in a row, a screen blanked while the
    // game loads): the frame is begun here, or its end went into a command buffer never begun.
    begin_frame();
    {
        const Timed timed(Section::Present);
        Frame& f = cur();
        const unsigned slot = g.frame;
        if (at >= 0) {
            g_shown_w = g.xfb_book.slot[unsigned(at)].w, g_shown_h = g.xfb_book.slot[unsigned(at)].h;
        } else if (!g_shown_w || !g_shown_h) {  // (black, or a repeat with nothing shown yet)
            g_shown_w = kEfbWidth * g.scale, g_shown_h = 480 * g.scale;
        }
        const uint32_t rw = g_shown_w, rh = g_shown_h;
        record([at, rw, rh, repeat] {
            r_end_rendering();
            if (repeat) {
                if (!g.last_w || !g.last_h) g.last_w = rw, g.last_h = rh;
                g_last_frame_unsubmitted = true;
                return;
            }
            VkCommandBuffer cb = rcur().cb;
            transition(cb, g.last_frame, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
            if (at >= 0) {
                Image& src = g.xfb[unsigned(at)];
                transition(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
                VkImageCopy region{};
                region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                region.extent = {rw, rh, 1};
                vkCmdCopyImage(cb, src.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.last_frame.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                               &region);
            } else {  // VISetBlack: a black screen, opaque
                VkClearColorValue black_colour{};
                black_colour.float32[3] = 1.0f;
                const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                vkCmdClearColorImage(cb, g.last_frame.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black_colour, 1, &range);
            }
            writes_done(cb);
            g.last_w = rw, g.last_h = rh;
            g_last_frame_unsubmitted = true;
        });
        keep_still_copy();
        // QILIN_FRAME_STATS / QILIN_FRAME_DUMP: the picture read back with
        // the frame, looked at when its fence is next waited on (sample_frame).
        const bool sampled = sample_every() && g.frame_number % sample_every() == 0;
        const bool captured = capture_this_frame(f, rw, rh);  // F9
        const bool readback = sampled || captured || bot::active();  // the lockstep bot sees every frame
        if (sampled) f.sampled = true, f.sample_w = rw, f.sample_h = rh, f.sample_number = g.frame_number;
        g_frames_shown.fetch_add(1, std::memory_order_relaxed);
        if (readback)
            record([slot, rw, rh] {
                r_end_rendering();
                Frame& rf = g.frames[slot];
                transition(rf.cb, g.last_frame, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
                VkBufferImageCopy back{};
                back.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                back.imageExtent = {rw, rh, 1};
                vkCmdCopyImageToBuffer(rf.cb, g.last_frame.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rf.readback.buf, 1, &back);
            });
        flush_batch();
        record([slot] {
            r_end_rendering();
            finish_frame(g.frames[slot]);
            steer_to_vblank();
            note_frame_submitted();
        });
        publish();  // the frame goes at once: the render thread records its end while the game goes on
        g.recording = false;
        stats().frames_presented = g_presented.load(std::memory_order_relaxed);
        if (bot::active()) {
            // The game's clock stops from here until the bot has answered:
            // the wait for the picture and the bot's thinking aren't the game's.
            // Frozen for every thread (it ran on for the others, the audio DMA's and the
            // remotes' interrupts among them, then stepped back by the whole wait).
            freeze_time_base();
            struct Thaw {
                ~Thaw() { thaw_time_base(); }
            } thaw;
            wait_submitted(g.frame_number + 1);
            wait_fence(g.device, f.fence);
            bot::frame(g.frame_number, f.readback.map, rw, rh);
        }
        g.frame = (g.frame + 1) % kFrames;
        ++g.frame_number;
        packs().update();  // (texture packs: the settings' changes, and the replacements read since)
        // Every 5 s the list, if it is new (or its save failed), on the file thread: a file is synced to
        // the disk, which held up the game's frame here. The driver's cache too as the game is about to
        // stand still (pipeline_saves.hpp).
        const bool still = pause_requested();
        if (still ? g_pipeline_keys.dirty() : g.frame_number % 300 == 0 && g_pipeline_keys.list_dirty())
            qilin::host::file_writes().post([still] {
                save_pipelines(!still);
                return std::string();
            }, qilin::host::kPipelinesSlot);
    }
    // The settings menu: the render thread finishes what it was given, then
    // the main thread has the renderer while the game is parked.
    if (pause_requested()) drain();
    park_if_requested();
}
// ---- start-up ----
bool g_surface_maintenance = false;  // the instance has what present fences need (init_vulkan)

std::string g_init_problem;  // why the renderer couldn't start (init_problem)
bool fail(const char* what) {
    std::fprintf(stderr, "qilin_run: Vulkan: %s\n", what);
    g_init_problem = what;
    return false;
}
// The driver as its maker names it: the version in Vulkan's own number is packed differently by each.
std::string driver_of(VkPhysicalDevice gpu) {
    VkPhysicalDeviceDriverProperties driver = vk_struct<VkPhysicalDeviceDriverProperties>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES);
    VkPhysicalDeviceProperties2 p = vk_struct<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
    p.pNext = &driver;
    vkGetPhysicalDeviceProperties2(gpu, &p);
    return std::string(driver.driverName) + " " + driver.driverInfo;
}

// A graphics card the window can be drawn with, and the queue family to do it on.
struct Candidate {
    VkPhysicalDevice gpu;
    uint32_t family;
    int rank;
    std::string name;  // as the menu lists it (card_labels)
};
bool use_device(const Candidate& c);

uint64_t g_lose_surfaces = 0;  // tests (QILIN_TEST_LOSE_FIRST_SURFACES): this many more of the window's surfaces are lost as they are made
// Whether a card's queue family shows the window.
VkResult surface_shows(VkPhysicalDevice gpu, uint32_t family, VkBool32& shows) {
    shows = VK_FALSE;
    return g_lose_surfaces ? VK_ERROR_SURFACE_LOST_KHR : vkGetPhysicalDeviceSurfaceSupportKHR(gpu, family, g.surface, &shows);
}
#if !defined(QILIN_IOS)
// The window's surface; with `wait` another while it is lost already, for ten seconds at most: the screen can change its
// mode as the game starts, and then no card can show the window, which ended the start. (As kept_surface in
// AV-Flipper QilinRecomp's host/src/vulkan.cpp.)
bool make_surface(SDL_Window* window, bool wait) {
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(g.instance, &n, nullptr);
    std::vector<VkPhysicalDevice> cards(n);
    vkEnumeratePhysicalDevices(g.instance, &n, cards.data());
    cards.resize(n);
    const uint64_t until = steady_ms() + 10'000;
    for (bool told = false;;) {
        if (!SDL_Vulkan_CreateSurface(window, g.instance, nullptr, &g.surface)) {
            g.surface = VK_NULL_HANDLE;
            std::fprintf(stderr, "qilin_run: Vulkan: no surface for the window: %s\n", SDL_GetError());
            return false;
        }
        const bool lost = std::any_of(cards.begin(), cards.end(), [](VkPhysicalDevice card) {
            VkBool32 shows;
            return surface_shows(card, 0, shows) == VK_ERROR_SURFACE_LOST_KHR;
        });
        if (!lost || !wait || steady_ms() > until) return true;
        if (!std::exchange(told, true)) std::fprintf(stderr, "qilin_run: Vulkan: the window's surface was lost before a graphics card was chosen: made again\n");
        vkDestroySurfaceKHR(g.instance, std::exchange(g.surface, VK_NULL_HANDLE), nullptr);
        if (g_lose_surfaces) --g_lose_surfaces;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}
#endif

// Why a card below Vulkan 1.3 can't be used: its version, and which of what the renderer takes
// from 1.3 the driver doesn't offer as an extension either.
std::string older_than_1_3(VkPhysicalDevice gpu, uint32_t version) {
    std::string why = "its driver has Vulkan " + std::to_string(VK_API_VERSION_MAJOR(version)) + "." + std::to_string(VK_API_VERSION_MINOR(version)) +
                      "." + std::to_string(VK_API_VERSION_PATCH(version)) + ", older than 1.3";
    uint32_t n = 0;
    if (vkEnumerateDeviceExtensionProperties(gpu, nullptr, &n, nullptr) != VK_SUCCESS) return why;
    std::vector<VkExtensionProperties> offered(n);
    if (vkEnumerateDeviceExtensionProperties(gpu, nullptr, &n, offered.data()) != VK_SUCCESS) return why;
    offered.resize(n);
    std::string missing;
    for (const char* name : {VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME, VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME, VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME})
        if (std::none_of(offered.begin(), offered.end(), [&](const VkExtensionProperties& e) { return std::strcmp(e.extensionName, name) == 0; }))
            missing += (missing.empty() ? "" : ", ") + std::string(name);
    if (!missing.empty()) why += " and without " + missing;
    return why;
}

bool create_device() {
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(g.instance, &n, nullptr);
    std::vector<VkPhysicalDevice> gpus(n);
    vkEnumeratePhysicalDevices(g.instance, &n, gpus.data());
    gpus.resize(n);
    // Two alike are told apart (card_labels): by the name alone the second of them couldn't be chosen.
    std::vector<CardId> ids;
    for (VkPhysicalDevice gpu : gpus) {
        VkPhysicalDeviceIDProperties id = vk_struct<VkPhysicalDeviceIDProperties>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES);
        VkPhysicalDeviceProperties2 p = vk_struct<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
        p.pNext = &id;
        vkGetPhysicalDeviceProperties2(gpu, &p);
        CardId& card = ids.emplace_back();
        card.name = p.properties.deviceName;
        std::copy_n(id.deviceUUID, card.id.size(), card.id.begin());
    }
    const std::vector<std::string> labels = card_labels(ids);
    // Why each that is here can't be used: said for the settings' own, which the menu and the log
    // otherwise called missing, and where none can.
    std::vector<std::pair<std::string, std::string>> refused;
    std::vector<Candidate> found;
    for (size_t at = 0; at < gpus.size(); ++at) {
        const VkPhysicalDevice gpu = gpus[at];
        const std::string& label = labels[at];
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(gpu, &p);
        // (Each card passed over is named with why: "no GPU can draw to this window" told a player
        // with an old driver nothing.)
        if (p.apiVersion < VK_API_VERSION_1_3) {
            refused.emplace_back(label, older_than_1_3(gpu, p.apiVersion));
            std::fprintf(stderr, "qilin_run: Vulkan: %s can't be used: %s\n", label.c_str(), refused.back().second.c_str());
            continue;
        }
        uint32_t qn = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qn, nullptr);
        std::vector<VkQueueFamilyProperties> qs(qn);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qn, qs.data());
        bool can = false;
        for (uint32_t q = 0; q < qn && !can; ++q) {
            VkBool32 present;
            if (surface_shows(gpu, q, present) != VK_SUCCESS) present = VK_FALSE;
            if (!(qs[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !present) continue;
            can = true;
            std::fprintf(stderr, "qilin_run: Vulkan: %s (Vulkan %u.%u.%u, driver %s)\n", label.c_str(), VK_API_VERSION_MAJOR(p.apiVersion),
                         VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion), driver_of(gpu).c_str());
            if (std::find(g.gpu_names.begin(), g.gpu_names.end(), label) == g.gpu_names.end()) g.gpu_names.push_back(label);
            found.push_back({gpu, q, gpu_rank(settings().gpu == label, int(p.deviceType)), label});
        }
        if (!can) {
            refused.emplace_back(label, "no queue of it draws and shows this window");
            std::fprintf(stderr, "qilin_run: Vulkan: %s can't be used: %s\n", label.c_str(), refused.back().second.c_str());
        }
    }
    if (found.empty()) {
        std::string why = "no GPU with Vulkan 1.3 can draw to this window: update the graphics driver";
        for (const auto& [name, reason] : refused) why += "\n" + name + ": " + reason;
        return fail(why.c_str());
    }
    std::stable_sort(found.begin(), found.end(), [](const Candidate& a, const Candidate& b) { return a.rank > b.rank; });
    // The best one; if its driver won't start (a laptop with one broken driver), the next.
    for (size_t i = 0; i < found.size(); ++i) {
        if (use_device(found[i])) {
            g.gpu_label = found[i].name;
            if (const std::string& wanted = settings().gpu; !wanted.empty() && wanted != g.gpu_label) {
                const auto why = std::find_if(refused.begin(), refused.end(), [&](const auto& r) { return r.first == wanted; });
                g.gpu_note = why == refused.end() ? "The chosen device, " + wanted + ", isn't in this computer."
                                                  : "The chosen device, " + wanted + ", is here but can't be used: " + why->second + ".";
                std::fprintf(stderr, "qilin_run: %s The best other one draws: %s\n", g.gpu_note.c_str(), g.gpu_label.c_str());
            }
            if (found[i].rank == 0) {  // (in the menu too: a player with a slow game doesn't read the log)
                const std::string slow = found[i].name + " draws on the processor, not a graphics card: far too slow to play. Install the graphics card's driver.";
                std::fprintf(stderr, "qilin_run: %s\n", slow.c_str());
                g.gpu_note += (g.gpu_note.empty() ? "" : " ") + slow;
            }
            return true;
        }
        if (g.device) vkDestroyDevice(g.device, nullptr);
        g.device = VK_NULL_HANDLE;
        refused.emplace_back(found[i].name, g_init_problem);
        if (i + 1 < found.size())
            std::fprintf(stderr, "qilin_run: Vulkan: %s doesn't start; trying %s\n", found[i].name.c_str(), found[i + 1].name.c_str());
    }
    return false;
}

// What the driver says of a lost device (VK_EXT_device_fault), for the log: the address the GPU couldn't
// reach, or the maker's own words. As Grabbed by the Ghoulies QilinRecomp's.
void say_device_fault() {
    if (!vkGetDeviceFaultInfoEXT || !g.device) return;
    VkDeviceFaultCountsEXT counts = vk_struct<VkDeviceFaultCountsEXT>(VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT);
    if (vkGetDeviceFaultInfoEXT(g.device, &counts, nullptr) != VK_SUCCESS) return;
    VkDeviceFaultAddressInfoEXT addresses[4] = {};
    VkDeviceFaultVendorInfoEXT vendor[4] = {};
    counts.addressInfoCount = std::min(counts.addressInfoCount, 4u), counts.vendorInfoCount = std::min(counts.vendorInfoCount, 4u);
    counts.vendorBinarySize = 0;
    VkDeviceFaultInfoEXT info = vk_struct<VkDeviceFaultInfoEXT>(VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT);
    info.pAddressInfos = addresses, info.pVendorInfos = vendor;
    if (const VkResult r = vkGetDeviceFaultInfoEXT(g.device, &counts, &info); r != VK_SUCCESS && r != VK_INCOMPLETE) return;
    std::fprintf(stderr, "qilin_run: Vulkan: the driver's fault report: %s\n", info.description[0] ? info.description : "(nothing)");
    for (uint32_t i = 0; i < std::min(counts.addressInfoCount, 4u); ++i)
        std::fprintf(stderr, "qilin_run: Vulkan:   address %#llx, kind %d\n", static_cast<unsigned long long>(addresses[i].reportedAddress),
                     static_cast<int>(addresses[i].addressType));
    for (uint32_t i = 0; i < std::min(counts.vendorInfoCount, 4u); ++i)
        std::fprintf(stderr, "qilin_run: Vulkan:   %s (%llu)\n", vendor[i].description, static_cast<unsigned long long>(vendor[i].vendorFaultCode));
}

bool use_device(const Candidate& c) {
    uint32_t n = 0;
    g.gpu = c.gpu, g.family = c.family;
    g.anisotropy_limit = 1, g.logic_ops = false, g.present_fences = false;  // (another card's, tried before)
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(g.gpu, &props);
    g.ubo_align = std::max<VkDeviceSize>(props.limits.minUniformBufferOffsetAlignment, 16);
    std::fprintf(stderr, "qilin_run: Vulkan on %s\n", c.name.c_str());
    g_software_gpu = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
    g.max_lod_bias = props.limits.maxSamplerLodBias;
    g.max_image_2d = std::max<uint32_t>(props.limits.maxImageDimension2D, 4096);
    std::copy_n(props.limits.maxViewportDimensions, 2, g.max_viewport);
    std::copy_n(props.limits.viewportBoundsRange, 2, g.viewport_bounds);

    VkPhysicalDeviceVulkan13Features f13 = vk_struct<VkPhysicalDeviceVulkan13Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
    VkPhysicalDeviceFeatures2 f2 = vk_struct<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
    f2.pNext = &f13;
    vkGetPhysicalDeviceFeatures2(g.gpu, &f2);
    if (!f13.dynamicRendering || !f13.synchronization2) return fail("the GPU lacks dynamic rendering or synchronization2");
    VkPhysicalDeviceVulkan13Features want13 = vk_struct<VkPhysicalDeviceVulkan13Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
    want13.dynamicRendering = VK_TRUE, want13.synchronization2 = VK_TRUE;
    // gx.frag's discard is SPIR-V's demote to a helper invocation (glslang's
    // for Vulkan 1.3): a feature every 1.3 device has, but one to enable
    // (VUID-VkShaderModuleCreateInfo-pCode-08740).
    want13.shaderDemoteToHelperInvocation = f13.shaderDemoteToHelperInvocation;
    // Anisotropic filtering, wherever the GPU has it (the settings menu can
    // turn it on while the game runs).
    VkPhysicalDeviceFeatures2 want = vk_struct<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
    want.pNext = &want13;
    if (f2.features.samplerAnisotropy) {
        want.features.samplerAnisotropy = VK_TRUE;
        g.anisotropy_limit = props.limits.maxSamplerAnisotropy;
    } else if (settings().anisotropy > 1) {
        std::fprintf(stderr, "qilin_run: this GPU has no anisotropic filtering: textures are filtered as the console does\n");
    }
    g.max_anisotropy = std::min(float(settings().anisotropy), g.anisotropy_limit);
    // Logic ops (GX_BM_LOGIC), where the GPU has them: without, they are drawn by blending (kLogicBlend; the render test
    // tries that way too, with QILIN_TEST_NO_LOGIC_OPS).
    if (f2.features.logicOp && !env_flag("QILIN_TEST_NO_LOGIC_OPS")) want.features.logicOp = VK_TRUE, g.logic_ops = true;

    std::vector<const char*> exts = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    vkEnumerateDeviceExtensionProperties(g.gpu, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> avail(n);
    vkEnumerateDeviceExtensionProperties(g.gpu, nullptr, &n, avail.data());
    for (const auto& e : avail)  // MoltenVK: must be enabled where it exists
        if (std::strcmp(e.extensionName, "VK_KHR_portability_subset") == 0) exts.push_back("VK_KHR_portability_subset");
    // Optional: a fence for each present (g.present_fences).
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT fsm1 =
        vk_struct<VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT);
    if (g_surface_maintenance && std::any_of(avail.begin(), avail.end(), [](const VkExtensionProperties& e) {
            return std::strcmp(e.extensionName, VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME) == 0;
        })) {
        VkPhysicalDeviceFeatures2 q = vk_struct<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
        q.pNext = &fsm1;
        vkGetPhysicalDeviceFeatures2(g.gpu, &q);
        if (fsm1.swapchainMaintenance1) {
            g.present_fences = true;
            exts.push_back(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
            fsm1.pNext = want13.pNext;
            want13.pNext = &fsm1;
        }
    }
    // The driver's reason for a lost device, where it can give one (say_device_fault).
    vkGetDeviceFaultInfoEXT = nullptr;  // (another device's)
    VkPhysicalDeviceFaultFeaturesEXT fault = vk_struct<VkPhysicalDeviceFaultFeaturesEXT>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT);
    if (std::any_of(avail.begin(), avail.end(), [](const VkExtensionProperties& e) { return std::strcmp(e.extensionName, VK_EXT_DEVICE_FAULT_EXTENSION_NAME) == 0; })) {
        VkPhysicalDeviceFeatures2 q = vk_struct<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
        q.pNext = &fault;
        vkGetPhysicalDeviceFeatures2(g.gpu, &q);
        if (fault.deviceFault) {
            exts.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
            fault.deviceFaultVendorBinary = VK_FALSE;  // (not read)
            fault.pNext = want13.pNext;
            want13.pNext = &fault;
        }
    }
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo qi = vk_struct<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
    qi.queueFamilyIndex = g.family, qi.queueCount = 1, qi.pQueuePriorities = &priority;
    VkDeviceCreateInfo di = vk_struct<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
    di.pNext = &want, di.queueCreateInfoCount = 1, di.pQueueCreateInfos = &qi;
    di.enabledExtensionCount = static_cast<uint32_t>(exts.size()), di.ppEnabledExtensionNames = exts.data();
    if (const VkResult r = vkCreateDevice(g.gpu, &di, nullptr, &g.device); r != VK_SUCCESS) {
        g.device = VK_NULL_HANDLE;
        return fail((std::string("vkCreateDevice failed with ") + result_name(r) + " (" + std::to_string(static_cast<int>(r)) + ")").c_str());
    }
#define QILIN_VK_LOAD_DEVICE(f)                                                                     \
    f = reinterpret_cast<PFN_##f>(vkGetDeviceProcAddr(g.device, #f));                              \
    if (!f) return fail("device function " #f " is missing");
    QILIN_VK_DEVICE(QILIN_VK_LOAD_DEVICE)
#undef QILIN_VK_LOAD_DEVICE
    if (fault.deviceFault) vkGetDeviceFaultInfoEXT = reinterpret_cast<PFN_vkGetDeviceFaultInfoEXT>(vkGetDeviceProcAddr(g.device, "vkGetDeviceFaultInfoEXT"));
    vkGetDeviceQueue(g.device, g.family, 0, &g.queue);
    vkGetPhysicalDeviceMemoryProperties(g.gpu, &g.memory);
    {
        uint32_t qn = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(g.gpu, &qn, nullptr);
        std::vector<VkQueueFamilyProperties> qs(qn);
        vkGetPhysicalDeviceQueueFamilyProperties(g.gpu, &qn, qs.data());
        g.compute = g.family < qn && (qs[g.family].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0;
    }
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(g.gpu, kEfbDepth, &fp);
    if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) return fail("D32_SFLOAT depth isn't supported");
    g.depth_sampled = (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0;
    return true;
}

// The images at the internal resolution: the EFB (colour and depth), the
// picture last shown, and each frame's statistics readback. Made at start
// and again when the menu changes the resolution (the game parked, the GPU
// idle); begin_frame clears them before they're first used.
// The new ones are all made before the old go: with no graphics memory for them, false, and
// everything is left as it was.
bool create_efb_images(uint32_t scale) {
    constexpr VkImageUsageFlags kXfbUse = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    Image color = try_image(kEfbWidth * scale, kEfbHeight * scale, kEfbColor,
                            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                VK_IMAGE_USAGE_SAMPLED_BIT,
                            VK_IMAGE_ASPECT_COLOR_BIT);
    Image depth = try_image(kEfbWidth * scale, kEfbHeight * scale, kEfbDepth,
                            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                (g.depth_sampled ? VkImageUsageFlags(VK_IMAGE_USAGE_SAMPLED_BIT) : VkImageUsageFlags(0)),
                            VK_IMAGE_ASPECT_DEPTH_BIT);  // (sampled by depth copies)
    Image last = try_image(kEfbWidth * scale, kXfbHeight * scale, kEfbColor,
                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT);  // sampled by the CRT look
    // The XFBs the game has copied to (two at start: it draws to one while the other is shown), so
    // the next copies find them rather than run out.
    Image xfb[XfbSlots::kSlots];
    bool made = color.img && depth.img && last.img;
    for (unsigned i = 0; made && i < XfbSlots::kSlots; ++i)
        if (g.xfb[i].img || i < 2) {
            xfb[i] = try_image(kEfbWidth * scale, kXfbHeight * scale, kEfbColor, kXfbUse, VK_IMAGE_ASPECT_COLOR_BIT);
            made = xfb[i].img != VK_NULL_HANDLE;
        }
    if (!made) {
        free_image(color), free_image(depth), free_image(last);
        for (Image& im : xfb) free_image(im);
        return false;
    }
    for (Frame& f : g.frames) {
        f.sampled = f.captured = false;  // its readback goes
        free_buffer(f.readback);
        f.readback = make_buffer(VkDeviceSize(kEfbWidth) * kXfbHeight * 4 * scale * scale, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    }
    free_image(g.efb_color), free_image(g.efb_depth), free_image(g.last_frame);
    g.efb_color = color, g.efb_depth = depth, g.last_frame = last;
    for (unsigned i = 0; i < XfbSlots::kSlots; ++i) free_image(g.xfb[i]), g.xfb[i] = xfb[i];
    g.xfb_book.clear();
    g.last_w = g.last_h = 0;
    g_shown_w = g_shown_h = 0;  // the picture shown was the old resolution's: its size would overrun the new images
    g.efb_fresh = true;
    g.scale = scale;
    return true;
}
// Resolutions refused for want of graphics memory: at this setting, the one used instead (the menu
// says so; the setting itself stays as the player has it).
uint32_t g_refused_scale = 0;

bool create_resources() {
    g.scale = resolve_scale(settings().internal_scale);  // (again, within the GPU's limits now they're known)
    VkCommandPoolCreateInfo pi = vk_struct<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, pi.queueFamilyIndex = g.family;
    vk_check(vkCreateCommandPool(g.device, &pi, nullptr, &g.cmd_pool), "vkCreateCommandPool");
    for (Frame& f : g.frames) {
        VkCommandBufferAllocateInfo ai = vk_struct<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        ai.commandPool = g.cmd_pool, ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, ai.commandBufferCount = 1;
        vk_check(vkAllocateCommandBuffers(g.device, &ai, &f.cb), "vkAllocateCommandBuffers");
        VkFenceCreateInfo fi = vk_struct<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        vk_check(vkCreateFence(g.device, &fi, nullptr, &f.fence), "vkCreateFence");
        VkSemaphoreCreateInfo si = vk_struct<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
        vk_check(vkCreateSemaphore(g.device, &si, nullptr, &f.acquired), "vkCreateSemaphore");
        f.pools.push_back(make_pool());
        f.vtx = make_ring(kVertexBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        f.ubo = make_ring(kUniformBytes, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        f.upload = make_ring(kUploadBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    }
    // At start with a setting the card has no memory for: the next one down it has, where the game
    // ended here at every start until the setting was changed by hand.
    const uint32_t wanted = g.scale;
    while (!create_efb_images(g.scale)) {
        if (g.scale == 1) vk_check(VK_ERROR_OUT_OF_DEVICE_MEMORY, "making the frame buffers");
        --g.scale;
    }
    if (g.scale != wanted) {
        g_refused_scale = wanted;
        std::fprintf(stderr, "qilin_run: no graphics memory for an internal resolution of %ux: %ux is used\n", wanted, g.scale);
    }
    for (Image* const one : {&g.blank, &g.white})
        *one = make_image(1, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);

    // The uniform block at a dynamic offset: a set names the uniform ring's
    // buffer and the textures, not where in the ring the block is, so draws
    // with the same textures share one (r_draw's set cache).
    VkDescriptorSetLayoutBinding b[2]{};
    b[0].binding = 0, b[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, b[0].descriptorCount = 1;
    b[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    b[1].binding = 1, b[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, b[1].descriptorCount = 8;
    b[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo li = vk_struct<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    li.bindingCount = 2, li.pBindings = b;
    vk_check(vkCreateDescriptorSetLayout(g.device, &li, nullptr, &g.set_layout), "vkCreateDescriptorSetLayout");
    VkPipelineLayoutCreateInfo pl = vk_struct<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    pl.setLayoutCount = 1, pl.pSetLayouts = &g.set_layout;
    vk_check(vkCreatePipelineLayout(g.device, &pl, nullptr, &g.layout), "vkCreatePipelineLayout");
    g.vert = shader(k_gx_vert, sizeof k_gx_vert);
    g.frag = shader(k_gx_frag, sizeof k_gx_frag);
    if (const std::vector<uint32_t> early = spirv_with_early_fragment_tests(k_gx_frag, sizeof k_gx_frag / 4); !early.empty())
        g.frag_early = shader(early.data(), early.size() * 4);
#ifdef QILIN_HAVE_ZTEX_SHADER
    g.frag_ztex = shader(k_gx_ztex_frag, sizeof k_gx_ztex_frag);
#endif
    create_pipeline_cache();
    start_precompiling();
    create_copy_pipeline();
    {  // GPU time per frame, where the queue can stamp time (taken only while asked for: Frame::stamped)
        uint32_t qn = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(g.gpu, &qn, nullptr);
        std::vector<VkQueueFamilyProperties> qs(qn);
        vkGetPhysicalDeviceQueueFamilyProperties(g.gpu, &qn, qs.data());
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(g.gpu, &props);
        if (qs[g.family].timestampValidBits >= 32 && props.limits.timestampPeriod > 0) {
            VkQueryPoolCreateInfo qi = vk_struct<VkQueryPoolCreateInfo>(VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO);
            qi.queryType = VK_QUERY_TYPE_TIMESTAMP, qi.queryCount = 2 * kFrames;
            vk_check(vkCreateQueryPool(g.device, &qi, nullptr, &g.timestamps), "vkCreateQueryPool");
            g.timestamp_ns = props.limits.timestampPeriod;
        }
    }

    // The first frame clears the EFB (begin_frame), and the blank texture
    // is transparent black, the other opaque white.
    begin_frame();
    record([] {
        VkCommandBuffer cb = rcur().cb;
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        for (Image* const one : {&g.blank, &g.white}) {
            const float level = one == &g.white ? 1.0f : 0.0f;
            const VkClearColorValue colour{{level, level, level, level}};
            transition(cb, *one, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
            vkCmdClearColorImage(cb, one->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &colour, 1, &range);
            transition(cb, *one, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        }
    });
    return true;
}

}  // namespace

void save_pipelines_at_exit() {
    if (g.device == VK_NULL_HANDLE || g.pipeline_cache == VK_NULL_HANDLE) return;  // (no renderer: nothing made)
    try {
        save_pipelines();
    } catch (...) {
        // The program is ending: what could not be written is made again next time.
    }
}

void window_resized() { g.suboptimal_rebuilds = 0, g.resized = true; }
void window_replaced() { g.surface_lost.set(); }

void low_memory(bool parked) {
    g_low_memory.store(true, std::memory_order_relaxed);
    if (!parked) return;  // (the game's next frame)
    on_card([] {
        drain();
        vk_check(vkDeviceWaitIdle(g.device), "vkDeviceWaitIdle");
        give_back_textures();
        for (auto& [frame, image] : g.garbage) free_image(image);
        g.garbage.clear();
    });
}

#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
void wait_gpu_idle() {
    try {
        drain();
        vk_check(vkDeviceWaitIdle(g.device), "vkDeviceWaitIdle");
        // The system may end an app in the background without a word: the pipelines made since
        // the last save are written now, as a quit writes them.
        save_pipelines();
    } catch (const DeviceLost&) {
        note_lost();
    } catch (...) {
        // A failure here (a Stop, or what the render thread threw) shows
        // again at the next frame, which stops the game; nothing may be
        // thrown through UIKit's notification, which this is called from.
    }
}
#endif

void lock_frames_to_vblank(double speed) {
    uint64_t vblank = 0, period = 0;
    if (speed != 0 && !display_vblank(vblank, period)) {
        static bool said = false;
        if (!said) std::fprintf(stderr, "qilin_run: no vblank times on this platform: frames follow the display's rate, not its vblanks\n");
        said = true;
        // Off: the lock before (another display, another refresh) went on steering the game's
        // clock by the display it was for, over the speed just set for this one.
        speed = 0;
    }
    const std::lock_guard l(g_vbl_switch);
    g_vbl_base.store(speed, std::memory_order_relaxed);
}

double vblank_slack_ms() {  // the main thread's readout; 0 without a lock
    const double base = g_vbl_base.load(std::memory_order_relaxed);
    return base != 0 ? g_vbl_last_slack.load(std::memory_order_relaxed) : 0.0;
}

void time_gpu(bool on) {
    if (g_time_gpu.exchange(on, std::memory_order_relaxed) != on) g_gpu_recent_ms.store(0, std::memory_order_relaxed);
}
double gpu_frame_ms() { return double(g_gpu_recent_ms.load(std::memory_order_relaxed)); }

FrameTimeSummary frame_time_summary() {
    std::vector<float> t;
    {
        std::lock_guard l(g_ft_lock);
        t.assign(g_ft.begin(), g_ft.begin() + std::ptrdiff_t(g_ft_count));
    }
    FrameTimeSummary s;
    s.frames = t.size();
    if (t.empty()) return s;
    double sum = 0;
    for (float v : t) sum += v;
    s.average_ms = sum / double(t.size());
    s.fps = s.average_ms > 0 ? 1000.0 / s.average_ms : 0;
    std::sort(t.begin(), t.end(), std::greater<float>());
    s.worst_ms = t[0];
    auto low = [&](size_t per_thousand) {
        const size_t n = std::max<size_t>(1, t.size() * per_thousand / 1000);
        double w = 0;
        for (size_t i = 0; i < n; ++i) w += t[i];
        w /= double(n);
        return w > 0 ? 1000.0 / w : 0.0;
    };
    s.low1_fps = low(10), s.low01_fps = low(1);
    return s;
}

std::vector<float> recent_frame_times(size_t n) {
    std::lock_guard l(g_ft_lock);
    n = std::min(n, g_ft_count);
    std::vector<float> out(n);
    for (size_t i = 0; i < n; ++i) out[i] = g_ft[(g_ft_next + kFrameTimeWindow - n + i) % kFrameTimeWindow];
    return out;
}

uint32_t internal_scale() { return g.scale; }

std::string vblank_report() {
    if (!g_vbl.slack_count) return {};
    char line[256];
    std::snprintf(line, sizeof line,
                  "vblank lock: each frame presented %.2f ms before its vblank on average (target %.2f ms, spread %.2f ms), "
                  "%llu just missed one, the clock steered by %+.4f%%",
                  g_vbl.slack_sum / double(g_vbl.slack_count) / 1e6, g_vbl.target / 1e6, std::sqrt(g_vbl.var) / 1e6,
                  static_cast<unsigned long long>(g_vbl.late), g_vbl.delta * 100.0);
    return line;
}

// ---- for the settings menu (on the main thread, while the game is parked) ----
bool overlay_target(OverlayTarget& t) {
    if (!g.device || g_lost.load()) return false;
    // (Minimised from the start there are no images yet: the surface says whether they'll take drawing.)
    VkSurfaceCapabilitiesKHR caps{};
    const bool drawable = !g.swap_images.empty() ? g.swap_drawable
                                                 : g.surface && vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g.gpu, g.surface, &caps) == VK_SUCCESS &&
                                                       (caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    if (!drawable) return false;
    t.instance = g.instance, t.physical_device = g.gpu, t.device = g.device, t.queue = g.queue;
    t.pipeline_cache = g.pipeline_cache, t.queue_family = g.family, t.images = static_cast<uint32_t>(g.swap_images.size());
    t.format = static_cast<uint32_t>(g.swap_format);
    t.get_instance_proc_addr = reinterpret_cast<void (*)()>(vkGetInstanceProcAddr);
    return true;
}

void overlay_pipeline_made() { g_pipeline_keys.made_apart(); }

uint32_t overlay_format() { return static_cast<uint32_t>(g.swap_format); }

void set_overlay(std::function<void(void* command_buffer)> draw) {
    std::lock_guard l(g.overlay_lock);
    if (!draw) g.overlay = nullptr;
    else g.overlay = [draw = std::move(draw)](VkCommandBuffer cb) { draw(cb); };
}

// While the game is parked the main thread produces the frames (the game's
// thread is still, so the queue has one producer still); each is run to the
// end before the next.
static void present_paused_now() {
    begin_frame();
    end_rendering();
    const unsigned slot = g.frame;
    record([slot] {
        r_end_rendering();
        finish_frame(g.frames[slot]);
        note_frame_submitted();
    });
    g.recording = false;
    drain();
    stats().frames_presented = g_presented.load(std::memory_order_relaxed);
    g.frame = (g.frame + 1) % kFrames;
    ++g.frame_number;
}

void present_paused() { on_card(present_paused_now); }

void capture_frames(unsigned frames) {
    std::lock_guard l(g_capture.m);
    g_capture.wanted = frames;
    ++g_capture.generation;
    g_capture.taken.clear();
}

std::vector<Picture> take_captured(bool stop) {
    std::lock_guard l(g_capture.m);
    if (stop) {
        g_capture.wanted = 0;
        ++g_capture.generation;
    }
    return std::exchange(g_capture.taken, {});
}

std::string init_problem() { return g_init_problem.empty() ? std::string("the log says why") : g_init_problem; }
EfbTraffic efb_traffic() { return {g_efb_passes.load(), g_efb_read.load(), g_efb_written.load()}; }
uint64_t frames_shown() { return g_frames_shown.load(std::memory_order_relaxed); }

// A copy of last_frame into a buffer, on a command buffer of its own,
// submitted and waited for here. Safe while the render thread waits for work
// (the lock held keeps it waiting: the queue, the command pool and the
// images' recorded layouts are its) and no command it has recorded but not
// submitted has touched last_frame; the game's thread may be anywhere, as
// it records nothing itself (a publish waits for the lock).
static bool read_shown_picture_now(Picture& out) {
    std::lock_guard l(g_rq.m);
    if (g_rq.error || g_rq.busy || !g_rq.queued.empty() || g_last_frame_unsubmitted || !g.last_w || !g.last_h ||
        g_capture.gpu_hung)
        return false;
    if (!g_capture.cb) {
        VkCommandBufferAllocateInfo ai = vk_struct<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        ai.commandPool = g.cmd_pool, ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, ai.commandBufferCount = 1;
        VkFenceCreateInfo fi = vk_struct<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        VkCommandBuffer cb = VK_NULL_HANDLE;
        if (vkAllocateCommandBuffers(g.device, &ai, &cb) != VK_SUCCESS) return false;
        VkFence fence = VK_NULL_HANDLE;
        if (vkCreateFence(g.device, &fi, nullptr, &fence) != VK_SUCCESS) {
            vkFreeCommandBuffers(g.device, g.cmd_pool, 1, &cb);
            return false;
        }
        g_capture.cb = cb;
        g_capture.fence = fence;
    }
    const uint32_t w = g.last_w, h = g.last_h;
    Buffer buf = make_buffer(VkDeviceSize(w) * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, true);
    if (!buf.map) return false;  // (a screenshot at a high resolution with the graphics memory full: it ended the game)
    VkCommandBuffer cb = g_capture.cb;
    VkCommandBufferBeginInfo bi = vk_struct<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk_check(vkResetCommandBuffer(cb, 0), "vkResetCommandBuffer");
    vk_check(vkBeginCommandBuffer(cb, &bi), "vkBeginCommandBuffer");
    transition(cb, g.last_frame, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy back{};
    back.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    back.imageExtent = {w, h, 1};
    vkCmdCopyImageToBuffer(cb, g.last_frame.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf.buf, 1, &back);
    vk_check(vkEndCommandBuffer(cb), "vkEndCommandBuffer");
    VkCommandBufferSubmitInfo cbi = vk_struct<VkCommandBufferSubmitInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO);
    cbi.commandBuffer = cb;
    VkSubmitInfo2 si = vk_struct<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
    si.commandBufferInfoCount = 1, si.pCommandBufferInfos = &cbi;
    vk_check(vkResetFences(g.device, 1, &g_capture.fence), "vkResetFences");
    queue_submit(g.device, g.queue, si, g_capture.fence);
    // Two seconds at most: a GPU that hung is what a stuck game may be. The
    // buffer is then left as it is (the GPU may still write it).
    if (vkWaitForFences(g.device, 1, &g_capture.fence, VK_TRUE, 2'000'000'000ull) != VK_SUCCESS) {
        g_capture.gpu_hung = true;
        return false;
    }
    out.width = w, out.height = h;
    out.rgba.assign(buf.map, buf.map + size_t(w) * h * 4);
    free_buffer(buf);
    return true;
}

bool read_shown_picture(Picture& out) {
    bool read = false;
    on_card([&] { read = read_shown_picture_now(out); });
    return read;
}

static void apply_display_settings_now() {
    const Settings& s = settings();
    drain();  // nothing in hand on the render thread while images and samplers are remade
    vk_check(vkDeviceWaitIdle(g.device), "vkDeviceWaitIdle");
    if (const uint32_t scale = resolve_scale(s.internal_scale); scale == g.scale) {
        g_refused_scale = 0;
    } else if (scale != g_refused_scale) {  // new EFB images (copies already made stay: they're textures at any size)
        const bool made = create_efb_images(scale);
        g_refused_scale = made ? 0 : scale;
        if (!made) std::fprintf(stderr, "qilin_run: no graphics memory for an internal resolution of %ux: it stays at %ux\n", scale, g.scale);
    }
    g_no_smaa = g_no_fsr = false;  // (left out for want of graphics memory: tried again)
    // What the passes turned off kept: at 8x and in a 4K window more than 500 MB of graphics memory.
    if (!s.smaa)
        for (Image& im : g_post.smaa_images) free_image(im);
    if (!s.fsr)
        for (Image& im : g_post.fsr_images) free_image(im);
    if (!s.smaa && !s.fsr) free_image(g_post.input);
    const float aniso = std::min(float(s.anisotropy), g.anisotropy_limit);
    if (aniso != g.max_anisotropy) {  // samplers are made again as draws ask for them
        g.max_anisotropy = aniso;
        for (auto& [key, sampler] : g.samplers) vkDestroySampler(g.device, sampler, nullptr);
        g.samplers.clear();
    }
    g.resized = true;  // vsync (the present mode) is the swapchain's: made again at the next frame
}
void apply_display_settings() {
    on_card(apply_display_settings_now);  // (a device made after a loss has the settings as they are then)
    configure_texture_packs();  // (taken up by the game's thread at its next frame)
}

std::string graphics_memory_note() {
    std::string note;
    if (g_refused_scale)
        note = "No graphics memory for " + std::to_string(g_refused_scale) + "x: the internal resolution in use is " + std::to_string(g.scale) + "x.";
    const auto left_out = [&](const char* name) { note += (note.empty() ? "No graphics memory for " : " Nor for ") + std::string(name) + ": it is left out."; };
    if (g_no_smaa) left_out("SMAA");
    if (g_no_fsr) left_out("FSR");
    return note;
}

void reload_texture_packs() { packs().reload(); }
std::pair<size_t, size_t> texture_pack_count() { return {packs().found(), packs().in_use()}; }

const std::vector<std::string>& gpu_names() { return g.gpu_names; }
std::string gpu_in_use() { return g.gpu_label; }
std::string gpu_note() { return g.gpu_note; }
float anisotropy_limit() { return g.anisotropy_limit; }
bool fsr_available() { return g.compute; }

// Other programs' overlays and recorders kept out of the game (QILIN_VULKAN_LAYERS=off): the
// loader's own filter (1.3.234 and later), added to what is set already, and the switches their
// makers give, for older loaders. Before the loader makes the instance.
void leave_out_overlays() {
    const auto set = [](const char* name, const char* value) {
#if defined(_WIN32)
        _putenv_s(name, value);  // (the C library's copy and the process's, which the loader reads)
#else
        setenv(name, value, 1);
#endif
    };
    std::string filter;
    if (const char* before = std::getenv("VK_LOADER_LAYERS_DISABLE"); before && *before) filter = before;
    for (const char* start : kOverlayLayers) filter += (filter.empty() ? "" : ",") + std::string(start) + "*";
    set("VK_LOADER_LAYERS_DISABLE", filter.c_str());
    for (const char* name : {"DISABLE_VK_LAYER_VALVE_steam_overlay_1", "DISABLE_VK_LAYER_VALVE_steam_fossilize_1", "DISABLE_VULKAN_OBS_CAPTURE",
                             "DISABLE_RTSS_LAYER", "DISABLE_MANGOHUD"})
        set(name, "1");
    std::fprintf(stderr, "qilin_run: Vulkan: other programs' overlays and recorders are left out of the game\n");
}

// QILIN_VULKAN_LAYERS=off, once. (Any value of the variable that means off: it is a switch that is on by itself.)
static void leave_out_as_asked() {
    static bool looked = false;
    if (std::exchange(looked, true)) return;
    if (const char* layers = std::getenv("QILIN_VULKAN_LAYERS"); layers && *layers && flag_value(layers) == false) leave_out_overlays();
}
void load_driver_ahead() {
    leave_out_as_asked();
    driver_ahead::begin();
}

// The Vulkan instance, with what the window's surface needs of it. Null, with the reason said.
static VkInstance make_instance() {
    const auto none = [](const char* why) { return fail(why), VkInstance{}; };
#if defined(QILIN_IOS)
    vkGetInstanceProcAddr = moltenvk_loader();  // linked in: nothing to look for (moltenvk.cpp)
#else
    vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
#endif
    if (!vkGetInstanceProcAddr) return none("the system has no Vulkan (no graphics driver with it is installed)");
#define QILIN_VK_LOAD_GLOBAL(f) f = reinterpret_cast<PFN_##f>(vkGetInstanceProcAddr(nullptr, #f));
    QILIN_VK_GLOBAL(QILIN_VK_LOAD_GLOBAL)
#undef QILIN_VK_LOAD_GLOBAL
    uint32_t version = VK_API_VERSION_1_0;
    if (vkEnumerateInstanceVersion) vkEnumerateInstanceVersion(&version);
    if (version < VK_API_VERSION_1_3) return none("the system's Vulkan is older than 1.3");
    // The layers the loader offers, for the log: another program's comes into the game unasked, and
    // one that misbehaves can stop it with nothing said.
    if (const auto enumerate = reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(
            vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceLayerProperties"))) {
        uint32_t count = 0;
        enumerate(&count, nullptr);
        std::vector<VkLayerProperties> offered(count);
        if (count == 0 || enumerate(&count, offered.data()) < VK_SUCCESS) count = 0;
        offered.resize(std::min<size_t>(count, offered.size()));
        for (const VkLayerProperties& l : offered)
            std::fprintf(stderr, "qilin_run: Vulkan layer: %s%s\n", l.layerName, overlay_layer(l.layerName) ? " (another program's overlay or recorder)" : "");
    }

#if defined(QILIN_IOS)
    // The window is a Metal one: its surface is made from its layer below,
    // so SDL never looks for a Vulkan library of its own.
    std::vector<const char*> exts = {VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_METAL_SURFACE_EXTENSION_NAME};
#else
    Uint32 count = 0;
    const char* const* sdl_exts = SDL_Vulkan_GetInstanceExtensions(&count);
    std::vector<const char*> exts(sdl_exts, sdl_exts + count);
#endif
    VkInstanceCreateInfo ii = vk_struct<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
#ifdef __APPLE__  // macOS, and iPadOS, where MoltenVK is linked in
    // MoltenVK is a portability implementation: through the Vulkan loader
    // it's only listed if asked for. MoltenVK on its own (the macOS
    // download's app, which carries its dylib and no loader) may not offer
    // the loader's extension, and asking for one that isn't offered fails
    // vkCreateInstance: asked for only if offered (Toy Commander's,
    // Punch-Out's and Mario Kart's).
    if (const auto enumerate = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
            vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceExtensionProperties"))) {
        uint32_t offered_count = 0;
        enumerate(nullptr, &offered_count, nullptr);
        std::vector<VkExtensionProperties> offered(offered_count);
        enumerate(nullptr, &offered_count, offered.data());
        offered.resize(offered_count);
        for (const VkExtensionProperties& e : offered)
            if (std::strcmp(e.extensionName, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME) == 0) {
                exts.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
                ii.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
            }
    }
#endif
    // What VK_EXT_swapchain_maintenance1 (g.present_fences) needs of the
    // instance, where it's offered (create_device asks the GPU for the rest).
    if (!env_flag("QILIN_NO_PRESENT_FENCES"))
        if (const auto enumerate = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
                vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceExtensionProperties"))) {
            uint32_t offered_count = 0;
            enumerate(nullptr, &offered_count, nullptr);
            std::vector<VkExtensionProperties> offered(offered_count);
            enumerate(nullptr, &offered_count, offered.data());
            offered.resize(offered_count);
            const auto offers = [&](const char* name) {
                return std::any_of(offered.begin(), offered.end(), [&](const VkExtensionProperties& e) { return std::strcmp(e.extensionName, name) == 0; });
            };
            g_surface_maintenance = offers(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME) && offers(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
            if (g_surface_maintenance)
                for (const char* name : {VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME, VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME})
                    if (std::none_of(exts.begin(), exts.end(), [&](const char* e) { return std::strcmp(e, name) == 0; })) exts.push_back(name);
        }
    VkApplicationInfo app = vk_struct<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
    app.pApplicationName = "qilin_run", app.apiVersion = VK_API_VERSION_1_3;
    ii.pApplicationInfo = &app;
    ii.enabledExtensionCount = static_cast<uint32_t>(exts.size()), ii.ppEnabledExtensionNames = exts.data();
    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&ii, nullptr, &instance) != VK_SUCCESS) return none("vkCreateInstance failed");
    return instance;
}

// An instance no longer needed is destroyed when the next one is let go of: with the process's last
// NVIDIA's driver is unloaded, now and then while a thread of its own still runs in it, and the game
// went down with that.
static void let_go_of_instance(VkInstance instance) {
    static VkInstance kept = VK_NULL_HANDLE;
    if (const VkInstance before = std::exchange(kept, instance)) vkDestroyInstance(before, nullptr);
}

// Everything that draws, on the window: the instance, the device, what is made on it, the swapchain. Not `first`, after a
// lost device: tried again once a second by who asks (host.cpp), so a lost surface isn't waited for.
static bool start_on_card(SDL_Window* window, [[maybe_unused]] bool first) {
    g.window = window;
    g.scale = resolve_scale(settings().internal_scale);
    g.instance = make_instance();
    if (!g.instance) return false;
#define QILIN_VK_LOAD_INSTANCE(f)                                                                   \
    f = reinterpret_cast<PFN_##f>(vkGetInstanceProcAddr(g.instance, #f));                          \
    if (!f) return fail("instance function " #f " is missing");
    QILIN_VK_INSTANCE(QILIN_VK_LOAD_INSTANCE)
#undef QILIN_VK_LOAD_INSTANCE
#if defined(QILIN_IOS)
    {
        static const SDL_MetalView view = SDL_Metal_CreateView(window);  // kept for the app's life
        const void* layer = view ? SDL_Metal_GetLayer(view) : nullptr;
        const auto create = reinterpret_cast<PFN_vkCreateMetalSurfaceEXT>(vkGetInstanceProcAddr(g.instance, "vkCreateMetalSurfaceEXT"));
        if (!layer || !create) {
            std::fprintf(stderr, "qilin_run: Vulkan: no Metal layer for the window: %s\n", SDL_GetError());
            return false;
        }
        VkMetalSurfaceCreateInfoEXT mi = vk_struct<VkMetalSurfaceCreateInfoEXT>(VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT);
        mi.pLayer = static_cast<const CAMetalLayer*>(layer);
        if (create(g.instance, &mi, nullptr, &g.surface) != VK_SUCCESS) return fail("vkCreateMetalSurfaceEXT failed");
    }
#else
    g.surface_lost.clear();  // (Android has said the first one too)
    if (!make_surface(window, first)) return false;
#endif
    // A start-up failing past create_resources' start of the precompiling thread waits for it to
    // stop first (Precompiling): the caller returns from main.
    try {
        if (!create_device() || !create_resources()) {
            stop_precompiling();
            return false;
        }
        make_swapchain();
    } catch (const Stop&) {
        stop_precompiling();
        return false;
    }
    return true;
}

bool init_vulkan(SDL_Window* window) {
    leave_out_as_asked();
    driver_ahead::wait();
    // QILIN_TEST_LOSE_FIRST_SURFACES=n (tests): the first n surfaces of the window are lost.
    g_lose_surfaces = env_count("QILIN_TEST_LOSE_FIRST_SURFACES", 0);
    if (!start_on_card(window, true)) return false;
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
    start_guest_thread(render_loop);  // not the system's 512 KB (Android's 1 MB): the CRT pass's shaders are compiled here
#else
    needed_thread(render_loop).detach();  // runs what create_resources queued, then the game's frames
#endif
    set_sink(&g_renderer);
    configure_texture_packs();
    return true;
}

// ---- the device lost while the game runs ----
// The main thread's (host.cpp), with the game parked. What the GPU had is gone; the renderer's own
// books are emptied with it, and what the game had drawn into the EFB and its copies' images with them.

bool device_lost() { return g_lost.load(std::memory_order_acquire); }
void lose_device() { g_lose = true; }
size_t copies_held() { return g_copies.size(); }
size_t images_held() { return g_images.load(std::memory_order_relaxed); }
void composites_fail(bool on) { g_composites_fail = on, g_no_composites_until = 0; }
void hold_render_thread(bool on) { g_hold.store(on, std::memory_order_release); }
bool has_logic_ops() { return g.logic_ops; }
size_t copies_kept() {
    return size_t(std::count_if(g_copies.begin(), g_copies.end(), [](const auto& e) { return e.second.kept_frame && e.second.kept_frame == e.second.made_frame; }));
}

// Everything of the device's: nothing is submitted, and what is waited for is bounded (a lost device
// answers at once; one a test calls lost is done with its work first).
static void destroy_device() {
    const auto gone = [](auto& handle, auto destroy) {
        if (handle) destroy(g.device, handle, nullptr);
        handle = VK_NULL_HANDLE;
    };
    if (g.device) {
        (void)vkDeviceWaitIdle(g.device);
        if (std::exchange(g.present_fences, false) && !g.presented.empty())
            (void)vkWaitForFences(g.device, uint32_t(g.presented.size()), g.presented.data(), VK_TRUE, 200'000'000);
        drop_swapchain();
        for (VkFence& f : g.presented) gone(f, vkDestroyFence);
        for (Frame& f : g.frames) {
            gone(f.fence, vkDestroyFence), gone(f.acquired, vkDestroySemaphore);
            for (VkDescriptorPool& p : f.pools) gone(p, vkDestroyDescriptorPool);
            for (Ring* r : {&f.vtx, &f.ubo, &f.upload}) {
                for (Buffer& b : r->spill) free_buffer(b);
                free_buffer(r->buf);
            }
            free_buffer(f.readback);
        }
        gone(g_capture.fence, vkDestroyFence);
        gone(g.cmd_pool, vkDestroyCommandPool);  // (its command buffers with it)

        for (auto& [key, tex] : g.textures) free_image(tex.image), free_image(tex.composite);
        for (auto& [at, copy] : g_copies) free_image(copy.image);
        for (auto& [frame, image] : g.garbage) free_image(image);
        for (Image& im : g.xfb) free_image(im);
        for (Image* im : {&g.efb_color, &g.efb_depth, &g.last_frame, &g.blank, &g.white, &g_post.input, &g_post.area, &g_post.search}) free_image(*im);
        for (Image& im : g_post.smaa_images) free_image(im);
        for (Image& im : g_post.fsr_images) free_image(im);
        free_buffer(g_post.tables), free_buffer(g_still.buffer);
        for (const auto& b : g_image_blocks) vkFreeMemory(g.device, b->mem, nullptr);
        g_image_blocks.clear();

        // (Those made ahead and those made when drawn: most are in both lists.)
        std::vector<VkPipeline> pipelines;
        for (const auto& [key, p] : g.pipelines) pipelines.push_back(p);
        for (const auto& [key, p] : g_prebuilt) pipelines.push_back(p);
        std::ranges::sort(pipelines);
        const auto twice = std::ranges::unique(pipelines);
        pipelines.erase(twice.begin(), twice.end());
        for (const VkPipeline p : pipelines) vkDestroyPipeline(g.device, p, nullptr);
        for (VkPipeline* p : {&g.copy_pipeline, &g.clear_rgb, &g.clear_alpha, &g_crt.pipeline, &g_crt.plain, &g_crt.graded[0], &g_crt.graded[1], &g_post.smaa[0], &g_post.smaa[1],
                              &g_post.smaa[2], &g_post.fsr[0], &g_post.fsr[1]})
            gone(*p, vkDestroyPipeline);
        for (auto& [key, sampler] : g.samplers) gone(sampler, vkDestroySampler);
        for (VkSampler* s : {&g.efb_sampler, &g_crt.sampler, &g_crt.nearest, &g_post.linear, &g_post.nearest}) gone(*s, vkDestroySampler);
        for (VkPipelineLayout* l : {&g.layout, &g.copy_layout, &g_crt.layout, &g_post.smaa_layout, &g_post.fsr_layout}) gone(*l, vkDestroyPipelineLayout);
        for (VkDescriptorSetLayout* l : {&g.set_layout, &g.copy_set_layout, &g_crt.set_layout, &g_post.smaa_set_layout, &g_post.fsr_set_layout})
            gone(*l, vkDestroyDescriptorSetLayout);
        for (VkShaderModule* m : {&g.vert, &g.frag, &g.frag_early, &g.frag_ztex, &g.copy_vert, &g.copy_frag, &g_crt.vert, &g_crt.frag, &g_crt.plain_frag, &g_crt.graded_frag[0], &g_crt.graded_frag[1]})
            gone(*m, vkDestroyShaderModule);
        gone(g.pipeline_cache, vkDestroyPipelineCache), gone(g.timestamps, vkDestroyQueryPool);
        vkDestroyDevice(g.device, nullptr);
        g.device = VK_NULL_HANDLE;
    }
    if (g.surface) vkDestroySurfaceKHR(g.instance, g.surface, nullptr);
    if (g.instance) let_go_of_instance(g.instance);
}

void let_go_device(const std::function<void()>& first) {
    note_lost();
    {
        std::unique_lock l(g_rq.m);  // the render thread done with what it has in hand, and no more given to it
        if (!g_rq.error) g_rq.error = std::make_exception_ptr(DeviceLost());
        g_rq.queued.clear();
        qilin::wait_answering(g_rq.done, l, [] { return !g_rq.busy; });
    }
    stop_precompiling();
    if (first) first();
    const std::lock_guard saving(g_pipeline_save_lock);  // (a save of the pipelines on the file thread)
    destroy_device();
    g_pending.clear();
    // The renderer as before its start, but for the window and the frames' count (textures' and copies' ages).
    SDL_Window* const window = g.window;
    const uint64_t frame_number = g.frame_number;
    const SaveFailures saves = g.pipeline_saves;
    std::destroy_at(&g);
    std::construct_at(&g);
    g.window = window, g.frame_number = frame_number, g.pipeline_saves = saves;
    g_prebuilt.clear();
    g_crt = {}, g_post = {}, g_still = {};
    g_no_smaa = g_no_fsr = g_no_stills = false;
    g_refused_scale = 0;
    // The draws kept for a pass, the clears owed to the next, the batch still open: none of it can be drawn.
    g_pass = {}, g_owed_color = g_owed_depth = Owed{};
    g_rec = {}, g_sets.clear(), g_rslot = 0, g_rendering = false, g_last_frame_unsubmitted = false;
    g_batch = {}, g_batch_ubo_frame = 0;
    g_state_cache.valid = false;  // (it holds pipelines)
    g_shown_w = g_shown_h = 0;
    {
        const std::lock_guard l(g_capture.m);
        g_capture.cb = VK_NULL_HANDLE, g_capture.gpu_hung = false;
    }
}

bool card_there() {
    // QILIN_TEST_NO_CARD=n (tests): the first n looks find none.
    static uint64_t refuse = env_count("QILIN_TEST_NO_CARD", 0);
    if (refuse) return --refuse, false;
    const VkInstance instance = make_instance();
    if (!instance) return false;
    bool there = false;
    const auto list = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(vkGetInstanceProcAddr(instance, "vkEnumeratePhysicalDevices"));
    const auto look = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties"));
    uint32_t n = 0;
    if (list && look && list(instance, &n, nullptr) == VK_SUCCESS) {
        std::vector<VkPhysicalDevice> cards(n);
        if (list(instance, &n, cards.data()) < VK_SUCCESS) n = 0;
        cards.resize(n);
        there = std::ranges::any_of(cards, [look](VkPhysicalDevice card) {
            VkPhysicalDeviceProperties p;
            look(card, &p);
            return p.apiVersion >= VK_API_VERSION_1_3;
        });
    }
    let_go_of_instance(instance);
    return there;
}

bool start_again() {
    {
        const std::lock_guard l(g_rq.m);
        g_rq.error = nullptr;
        g_rq.frames_submitted = g.frame_number;  // (none is waited for)
    }
    g_lost = false;  // (from here on a loss is a new one)
    bool started = false;
    try {
        started = start_on_card(g.window, false);
        if (started) bring_back_copies();
    } catch (const Stop&) {  // (lost again already)
        started = false;
    }
    if (started && !g_lost.load()) return true;
    let_go_device({});
    return false;
}

}  // namespace qilin::rt::gx
