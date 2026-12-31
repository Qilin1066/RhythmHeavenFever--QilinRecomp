// The renderer's choices that need no graphics card to test (gx_vulkan.cpp): which card is best,
// how two alike are told apart, how long a lost window surface or a refused swapchain is waited for,
// what is done when no picture reaches the window, and where an image goes in a shared block of
// graphics memory. Header only, without Vulkan's headers.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

// What the player chooses a card by: its name, and "X (2)" for the second of two alike, which the
// name alone couldn't choose. One listed twice (its driver installed twice) is one card, told by the
// ID its driver gives it (deviceUUID), and has one label.
struct CardId {
    std::string name;
    std::array<uint8_t, 16> id{};
};
inline std::vector<std::string> card_labels(const std::vector<CardId>& cards) {
    std::vector<std::string> labels;
    for (size_t i = 0; i < cards.size(); ++i) {
        std::string label;
        int alike = 1;
        for (size_t k = 0; k < i && label.empty(); ++k) {
            if (cards[k].name != cards[i].name) continue;
            if (cards[k].id == cards[i].id) label = labels[k];
            else if (labels[k] == (alike == 1 ? cards[i].name : cards[i].name + " (" + std::to_string(alike) + ")")) ++alike;
        }
        if (label.empty()) label = alike == 1 ? cards[i].name : cards[i].name + " (" + std::to_string(alike) + ")";
        labels.push_back(std::move(label));
    }
    return labels;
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

// Whether the window's surface is to be made again. Said by the thread that draws, and by Android's
// for the window at every new surface: one said while another is being made is not forgotten.
class SurfaceLost {
public:
    void set() { lost_.store(true); }
    void clear() { lost_.store(false); }
    bool is() const { return lost_.load(); }
    template <class Make> void renew(Make&& make) {  // `make`: whether there is a new one
        if (lost_.exchange(false) && !make()) set();
    }

private:
    std::atomic<bool> lost_{false};
};

// How long something has gone on failing, in ms, counting only while it is tried: a break of more
// than two seconds (the window minimised, the computer asleep) starts the time anew. One refused
// try, a minute away from the game and one more would otherwise read as a minute of refusals.
class FailingFor {
public:
    uint64_t failed(uint64_t now_ms) {
        if (!failing_ || now_ms - last_ > 2000) failing_ = true, since_ = now_ms;
        last_ = now_ms;
        return now_ms - since_;
    }
    void worked() { failing_ = false; }

private:
    bool failing_ = false;
    uint64_t since_ = 0, last_ = 0;
};

// Pictures that don't get as far as a window that is there to show them. Each miss costs one
// picture and is nothing by itself; a window that stayed empty because every one missed left no
// word of why, and nothing was done about it. After two seconds the swapchain is worth making
// again, then after twice as long each time, a minute at most.
class ShowWatch {
public:
    static constexpr uint64_t kFirstWaitMs = 2000, kLongestWaitMs = 60'000, kSaidAfterMs = 3000;
    // A picture was handed to the display. Returns a line for the log, or "".
    std::string shown(uint64_t now_ms) {
        const bool told = std::exchange(told_, false);
        missing_ = false, wait_ = kFirstWaitMs, remade_ = 0;
        if (!told) return {};
        char line[96];
        std::snprintf(line, sizeof line, "pictures reach the window again, after %.1f s", double(now_ms - since_) / 1000.0);
        return line;
    }
    // One wasn't, and why. Said once it has lasted three seconds, five times a run.
    std::string missed(uint64_t now_ms, const char* why) {
        if (!std::exchange(missing_, true)) since_ = now_ms, remake_at_ = now_ms + wait_;
        if (told_ || said_ >= 5 || now_ms - since_ < kSaidAfterMs) return {};
        told_ = true, ++said_;
        return std::string("no picture has reached the window for 3 s: ") + why;
    }
    // Nothing is to be shown (minimised, covered, in the background): no miss.
    void idle() { missing_ = told_ = false, wait_ = kFirstWaitMs, remade_ = 0; }
    // Whether the swapchain is to be made again now: how many times that makes (1: the first), or 0.
    unsigned remake(uint64_t now_ms) {
        if (!missing_ || now_ms < remake_at_) return 0;
        wait_ = std::min(2 * wait_, kLongestWaitMs);
        remake_at_ = now_ms + wait_;
        return ++remade_;
    }

private:
    bool missing_ = false, told_ = false;
    uint64_t since_ = 0, remake_at_ = 0, wait_ = kFirstWaitMs;
    unsigned said_ = 0, remade_ = 0;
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
