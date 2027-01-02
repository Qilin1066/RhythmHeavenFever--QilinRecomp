// What the host side says over the picture, and when: a controller's battery, the sound's device, a sound that keeps
// breaking off, a graphics card that can't keep up, and in the log where crackling comes from. No SDL here
// (qilin_host_rules_test). Each says a thing once and not again until it has changed. Runtime code: no std::format.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <string>

#include "audio_health.hpp"
#include "frame_holder.hpp"

namespace qilin::rt::host {

// One that goes flat does it in the middle of a song: said as it runs low, and again only once it has been charged.
template <std::size_t N>
class BatteryLow {
public:
    static constexpr int kLow = 10, kCharged = 20;
    // `percent`: -1 unknown or on its cable; `there`: a controller plays this Wii Remote.
    std::string look(std::size_t channel, bool there, int percent) {
        bool& said = said_[channel];
        std::string text;
        if (there && percent > 0 && percent <= kLow && !said)
            said = true, text = "Wii Remote " + std::to_string(channel + 1) + ": its controller's battery is at " + std::to_string(percent) + "%.";
        if (!there || percent > kCharged) said = false;
        return text;
    }

private:
    std::array<bool, N> said_{};
};

// Where the sound plays, as far as the player can't know it: not on the device chosen, or nowhere.
class SoundPlace {
public:
    static constexpr uint64_t kNoneMs = 5000;  // (a device changed or restarted is back sooner)
    // `chosen`: the settings' device ("": the system's default). `open`: there is an output; `on_chosen`: on that device.
    std::string look(const std::string& chosen, bool open, bool on_chosen, uint64_t now) {
        if (!open) {
            if (!gone_) gone_ = now + 1;
            if (none_said_ || now + 1 - gone_ < kNoneMs) return {};
            none_said_ = true;
            return "No sound: the system has no sound device that opens. The game goes on, and the sound comes back with one.";
        }
        gone_ = 0;
        const bool was_none = none_said_;
        none_said_ = false;
        const bool away = !chosen.empty() && !on_chosen;
        if (away && away_ != chosen) {
            away_ = chosen;
            return "The sound device \"" + chosen + "\" isn't connected: the system's default plays.";
        }
        if (!away && !away_.empty()) {
            const bool same = away_ == chosen;  // (not the default chosen instead, in the menu)
            away_.clear();
            if (same) return "The sound plays on \"" + chosen + "\" again.";
        }
        return was_none ? "The sound is back." : std::string();
    }

private:
    std::string away_;  // the device whose absence was said
    uint64_t gone_ = 0;  // plus 1 (0: an output is there)
    bool none_said_ = false;
};

// Crackling that holding more sound ahead doesn't end: what the player can do, once a run.
class BreakingOff {
public:
    static constexpr uint32_t kGaps = 10;
    static constexpr uint64_t kWithinMs = 60'000;
    // `gaps`: the run's so far; `cushion_ms`: what is held ahead besides the setting.
    bool look(uint64_t gaps, int cushion_ms, uint64_t now) {
        if (said_) return false;
        if (cushion_ms < AudioCushion::kMostMs) {
            counting_ = false;
            return false;
        }
        if (!counting_ || now - since_ > kWithinMs) counting_ = true, since_ = now, from_ = gaps;
        return said_ = gaps - from_ >= kGaps;
    }

private:
    bool said_ = false, counting_ = false;
    uint64_t since_ = 0, from_ = 0;
};

// The game and its sound slowed down by the graphics card: which setting helps, once until the resolution is lower.
class SlowPicture {
public:
    static constexpr unsigned kSeconds = 8;
    // Once a second: the frames in it, the game's own rate, the card's time for one (0: not known), the resolution drawn at.
    bool second(double frames, double game_hz, double gpu_ms, unsigned scale) {
        if (scale < said_at_) said_at_ = 0;
        const bool slow = scale > 1 && frame_holder(frames, game_hz, 0, gpu_ms) == FrameHolder::graphics;
        slow_ = slow ? slow_ + 1 : slow_ > 1 ? slow_ - 2 : 0;  // (a heavy moment in between only takes a little off)
        if (slow_ < kSeconds || said_at_) return false;
        slow_ = 0, said_at_ = scale;
        return true;
    }

private:
    unsigned slow_ = 0, said_at_ = 0;
};

// Where the crackling a player hears comes from, by what the sound's output saw, on the battery, on the charger and where
// that isn't known apart: a report's log or copied details answer by themselves whether it was made here, and by what.
class SoundVerdict {
public:
    enum class From { nothing, game, device, both };
    static constexpr double kDeviceLate = 2.0;

    // `held_ms`: what was queued ahead meanwhile; `period_ms`: the device's buffer (0: not known).
    void add(const SoundWatch::Seen& s, int power, int held_ms, double period_ms) {
        Side& side = sides_[std::size_t(power) % sides_.size()];
        side.seen.add(s);
        if (!s.short_reads) return;
        // (A queue of `held_ms` lasts through a block that comes later than the last by less than that.)
        const bool game = s.game_wait_ms >= double(held_ms > 0 ? held_ms : 1);
        const bool device = period_ms > 0 && s.device_wait_ms >= kDeviceLate * period_ms && s.device_wait_ms > 10;
        if (game) side.by_game += s.short_reads;
        else if (device) side.by_device += s.short_reads;
        else side.by_other += s.short_reads;
    }
    From from(int power) const {
        const Side& side = sides_[std::size_t(power) % sides_.size()];
        if (!side.seen.short_reads) return From::nothing;
        if (side.by_game > 2 * side.by_device) return From::game;
        if (side.by_device > 2 * side.by_game) return From::device;
        return From::both;
    }
    // A line a power source, "" for one never seen.
    std::string text(int power) const {
        static constexpr const char* kWhere[] = {"", " on the battery", " on the charger"};
        const Side& side = sides_[std::size_t(power) % sides_.size()];
        if (!side.seen.reads) return {};
        char line[400];
        std::snprintf(line, sizeof line, "sound%s: %u short of %u reads (%u with the game late, %u with the device late, %u with neither; the game's sound up "
                                         "to %.0f ms apart, the reads up to %.0f ms): ",
                      kWhere[std::size_t(power) % std::size(kWhere)], side.seen.short_reads, side.seen.reads, side.by_game, side.by_device, side.by_other,
                      side.seen.game_wait_ms, side.seen.device_wait_ms);
        switch (from(power)) {
        case From::nothing: return std::string(line) + "none was made here, so crackling heard then comes after the game: the driver's effects, the device or its cable";
        case From::game: return std::string(line) + "the game or the processor was late (a power plan, another program)";
        case From::device: return std::string(line) + "the sound device's driver was late";
        case From::both: return std::string(line) + "no one cause";
        }
        return line;
    }

private:
    struct Side {
        SoundWatch::Seen seen;
        uint32_t by_game = 0, by_device = 0, by_other = 0;
    };
    std::array<Side, 3> sides_{};  // PowerSource's: not known, battery, charger
};

}  // namespace qilin::rt::host
