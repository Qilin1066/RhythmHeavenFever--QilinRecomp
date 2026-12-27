// The pipelines made, as their save sees them (gx_vulkan.cpp writes them to pipelines.keys and
// pipelines.bin, so the next start makes them ahead instead of when the game first draws with them).
//
// The game's thread adds each pipeline it makes; a save takes a copy of what is new under the lock
// and writes it with the lock let go of. The save every 5 s used to run on the game's thread, both
// files written and synced to the disk there (tens of milliseconds, more on a hard disk), and with
// the lock held throughout, so a new pipeline made meanwhile by the game waited for it too. Now
// that save runs on the file thread and the game's thread only takes this lock for a moment. And while
// the game plays it writes the list alone, a few kilobytes: the driver's cache is tens of megabytes with
// some drivers, which lock out a pipeline being made while they hand it over. It waits for the game to
// stand still (the menu) or to end; what a crash loses of it is made again from the list, ahead.
// A write that fails leaves what it held as new for the next save; what is made during a save is
// saved by the next one. Header only: its test needs no Vulkan.
#pragma once

#include <algorithm>
#include <functional>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace qilin::rt::gx {

template <class Key>
class PipelineSaves {
public:
    // What one save writes.
    struct Taken {
        bool keys = false, cache = false;  // the key list, the driver's cache
        std::vector<Key> list;             // every key known, when `keys`
    };

    // Start-up, before the pipelines are made: the keys the last run saved.
    void load(std::vector<Key> keys) {
        const std::lock_guard hold(lock_);
        known_ = std::move(keys);
    }
    // Keys the program itself knows of (pipeline_seeds.hpp), after load: those no run has saved
    // are made ahead with the others.
    void seed(const std::vector<Key>& keys) {
        const std::lock_guard hold(lock_);
        for (const Key& key : keys)
            if (std::find(known_.begin(), known_.end(), key) == known_.end()) known_.push_back(key), seeded_ = true;
    }
    // All of known() were made: the seeds among them, and what the driver made of them, are to be
    // saved, or every start would compile them again.
    void made_ahead() {
        const std::lock_guard hold(lock_);
        if (std::exchange(seeded_, false)) keys_dirty_ = cache_dirty_ = true;
    }
    std::vector<Key> known() const {
        const std::lock_guard hold(lock_);
        return known_;
    }
    // The game's thread made a pipeline: the cache has it, and the list does if it is new.
    void made(const Key& key) {
        const std::lock_guard hold(lock_);
        if (std::find(known_.begin(), known_.end(), key) == known_.end()) known_.push_back(key), keys_dirty_ = true;
        cache_dirty_ = true;
    }
    // Another pipeline than those of the list (the menu's, SMAA's, FSR's, the picture's passes) was made with the cache.
    void made_apart() {
        const std::lock_guard hold(lock_);
        cache_dirty_ = true;
    }
    bool list_dirty() const {
        const std::lock_guard hold(lock_);
        return keys_dirty_;
    }
    bool dirty() const {
        const std::lock_guard hold(lock_);
        return keys_dirty_ || cache_dirty_;
    }
    // What is to be written now, marked as written; false when there is nothing. `list_only`: while the game plays.
    bool take(Taken& out, bool list_only = false) {
        const std::lock_guard hold(lock_);
        out.keys = keys_dirty_, out.cache = cache_dirty_ && !list_only;
        if (!out.keys && !out.cache) return false;
        if (out.keys) out.list = known_;
        keys_dirty_ = false;
        if (out.cache) cache_dirty_ = false;
        return true;
    }
    // How the save went: what it couldn't write is new again.
    void written(const Taken& taken, bool keys_ok, bool cache_ok) {
        const std::lock_guard hold(lock_);
        if (taken.keys && !keys_ok) keys_dirty_ = true;
        if (taken.cache && !cache_ok) cache_dirty_ = true;
    }

private:
    mutable std::mutex lock_;
    std::vector<Key> known_;
    bool keys_dirty_ = false, cache_dirty_ = false;
    bool seeded_ = false;  // keys no save has written yet, being made
};

// What a file holds, known by its hash. Every start makes its pipelines anew, which counts as
// something to save, though the driver had them all from the file: the same megabytes were written
// and synced again at each.
class FileHolds {
public:
    void set(std::string_view bytes) { hash_ = std::hash<std::string_view>{}(bytes); }
    void forget() { hash_.reset(); }
    bool same(std::string_view bytes) const { return hash_ == std::hash<std::string_view>{}(bytes); }

private:
    std::optional<size_t> hash_;
};

}  // namespace qilin::rt::gx
