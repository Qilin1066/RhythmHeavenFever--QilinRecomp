// The renderer's choices that need no graphics card to test (gx_vulkan.cpp): which card is best,
// how long a lost window surface is waited for, and where an image goes in a shared block of
// graphics memory. Header only, without Vulkan's headers.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <string_view>

namespace qilin::rt::gx {

// A graphics card's rank: the settings' own by name first, then a card of its own, then one in the
// processor, then whatever else there is (a virtual machine's), and a software renderer (llvmpipe,
// WARP: a few frames a second) last. `type`: VkPhysicalDeviceType (0 other, 1 integrated,
// 2 discrete, 3 virtual, 4 the processor itself).
inline int gpu_rank(bool named, int type) {
    if (named) return 10;
    switch (type) {
    case 2: return 3;
    case 1: return 2;
    case 4: return 0;
    default: return 1;
    }
}

// Other programs' layers that load themselves into every Vulkan program: overlays, recorders and
// shader caches, by how their names start (any case).
inline constexpr const char* kOverlayLayers[] = {
    "VK_LAYER_VALVE_steam_overlay", "VK_LAYER_VALVE_steam_fossilize", "VK_LAYER_OBS_HOOK",        "VK_LAYER_RTSS",
    "VK_LAYER_OW_OVERLAY",          "VK_LAYER_OW_OBS_HOOK",           "VK_LAYER_bandicam_helper", "VK_LAYER_reshade",
    "VK_LAYER_EOS_Overlay",         "VK_LAYER_MANGOHUD_overlay",
};
inline bool overlay_layer(std::string_view name) {
    const auto lower = [](char c) { return std::tolower(static_cast<unsigned char>(c)); };
    return std::any_of(std::begin(kOverlayLayers), std::end(kOverlayLayers), [&](std::string_view start) {
        return name.size() >= start.size() &&
               std::equal(start.begin(), start.end(), name.begin(), [&](char a, char b) { return lower(a) == lower(b); });
    });
}

// The window's surface lost (the display switched off, a remote session, the display's driver
// restarted): it is asked for again every quarter second for half a minute, however many times that
// is. Five times in a row ended the game, a second or so. A stretch without a call counts as a
// second at most, so a computer asleep meanwhile isn't out of time as it wakes.
class SurfaceWait {
public:
    static constexpr uint64_t kPauseMs = 250, kLongestMs = 30'000;
    enum class Next { Try, Wait, GiveUp };
    Next lost(uint64_t now_ms) {
        if (!waiting_) {
            waiting_ = true, last_ = now_ms, tried_ = now_ms, waited_ = 0;
            return Next::Try;
        }
        waited_ += std::min<uint64_t>(now_ms - last_, 1000);
        last_ = now_ms;
        if (waited_ >= kLongestMs) return Next::GiveUp;
        if (now_ms - tried_ < kPauseMs) return Next::Wait;
        tried_ = now_ms;
        return Next::Try;
    }
    void shown() { waiting_ = false; }  // a picture was shown: the next loss starts afresh

private:
    bool waiting_ = false;
    uint64_t last_ = 0, tried_ = 0, waited_ = 0;
};

// The free ranges of one block of graphics memory: first fit, neighbours joined when given back.
class BlockSpace {
public:
    explicit BlockSpace(uint64_t size) : size_(size), left_(size) {
        if (size) free_.emplace(0, size);
    }
    // Where `size` bytes go, at a multiple of `align` (a power of two); none if they don't fit.
    std::optional<uint64_t> take(uint64_t size, uint64_t align) {
        for (auto it = free_.begin(); size && it != free_.end(); ++it) {
            const uint64_t from = it->first, end = from + it->second, at = (from + align - 1) & ~(align - 1);
            if (at < from || at > end || end - at < size) continue;
            free_.erase(it);
            if (at > from) free_.emplace(from, at - from);
            if (end > at + size) free_.emplace(at + size, end - at - size);
            left_ -= size;
            return at;
        }
        return std::nullopt;
    }
    void give(uint64_t at, uint64_t size) {
        left_ += size;
        auto it = free_.emplace(at, size).first;
        if (const auto next = std::next(it); next != free_.end() && it->first + it->second == next->first)
            it->second += next->second, free_.erase(next);
        if (it != free_.begin())
            if (const auto before = std::prev(it); before->first + before->second == it->first)
                before->second += it->second, free_.erase(it);
    }
    bool empty() const { return left_ == size_; }
    size_t ranges() const { return free_.size(); }

private:
    uint64_t size_, left_;
    std::map<uint64_t, uint64_t> free_;  // where -> how much
};

}  // namespace qilin::rt::gx
