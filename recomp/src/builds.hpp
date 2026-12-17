// The builds of the game this port knows: one description per main.dol,
// holding every value that belongs to one build rather than to the game
// (docs/runtime.md, "Builds and regions"). The tools and the runtime take
// addresses only from here, never from their own constants.
//
//  - Pinned (checked): its main.dol's SHA-256 is recorded, and the port is
//    known to play it. SOME01 rev 0, USA, and SOMP01 rev 0, Europe/Australia.
//  - Unchecked (none now; SOME01 was until v0.22): described from a decomp
//    and recognised by the SHA-1 it records for main.dol, but never run
//    here. The tools and the runtime check what they can of its description
//    against its own code (verify_build) and stop with a message on
//    anything that doesn't agree.
//
// The description is chosen by main.dol (build_for), never by the disc ID
// alone. Runtime code: no std::format.
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace qilin {

class Dol;

// What the runtime's lift does with a library's code.
enum class Plan { Lift, Replace, Drop };

struct Library {
    uint32_t lo, hi;        // the build's addresses, [lo, hi)
    std::string_view name;  // short: "os", "gx", "nw4r/snd"
    Plan plan;
};

// An SDK routine lifted with a native fast path (native_memory.hpp): found
// at its address in the build, and used only if its bytes are the ones
// recorded (otherwise it is lifted plainly).
struct MemoryRoutine {
    uint32_t address, size;
    std::string_view digest;  // SHA-256 of its bytes
    const char* helper;       // the try_native_ function in native_memory.hpp
};

// What __start has set up by the time it calls OSInit, and where its calls
// return (docs/dol-analysis.md), and the arena OSInit picks when the loader
// gives none (os.cpp).
struct Startup {
    uint32_t stack_top;   // __init_registers' r1 (the linker's _stack_addr)
    uint32_t sda_base;    // r13 (_SDA_BASE_: .sdata + 0x8000)
    uint32_t sda2_base;   // r2 (_SDA2_BASE_: .sdata2 + 0x8000)
    uint32_t after_os_init, after_init_user, after_main;  // __start's return addresses
    uint32_t mem1_arena_lo, mem1_arena_hi;
};

// The console the build is for: what VI and SC report (vi.cpp, console.hpp).
enum class Video { Ntsc, Pal };

struct Build {
    std::string_view disc_id;  // "SOMP01"
    unsigned revision;
    std::string_view title;
    std::string_view sha256;   // of main.dol; empty: not pinned (unchecked)
    std::string_view sha1;     // of main.dol, as the decomp records it; may be empty for a pinned build
    std::string_view source;   // where the description comes from, for messages
    Startup startup;
    std::span<const Library> libraries;  // in address order, no overlaps
    std::span<const MemoryRoutine> memory_routines;
    Video video;
    uint8_t default_language;  // SC's code (1 English): when the settings' language isn't the console's
    uint8_t languages;         // SC's codes a console of the region offers, one bit each (1 << code)
    // The game code (4 characters) whose title folder on the flash holds the
    // save. One for every region, so a save carries over from one release to
    // another (nand.cpp; docs/runtime.md).
    std::string_view save_game_code;

    bool checked() const { return !sha256.empty(); }
    bool offers_language(unsigned code) const { return code < 8 && (languages >> code & 1u) != 0; }
};

// Every build described, the pinned ones first.
std::span<const Build> builds();
// The description of main.dol by its hashes (lower-case hex): the pinned
// build with this SHA-256, else the unchecked one with this SHA-1; nullptr
// if neither.
const Build* build_for(std::string_view sha256_hex, std::string_view sha1_hex);
const Build* build_for(const Dol& dol);
// By disc ID ("SOME01"), for a developer's --build; nullptr if none.
const Build* build_named(std::string_view disc_id);

// The build qilin_run is running, once main.dol has chosen it (run.cpp);
// nullptr before. The runtime's build-specific values come from here.
const Build* running_build();
void set_running_build(const Build& build);

// The library holding a function that starts at `addr`; nullptr if none does.
const Library* library_at(const Build& build, uint32_t addr);

// The functions __start calls, for verify_build (their addresses in the lift).
struct StartCalls {
    uint32_t os_init = 0, init_user = 0, main = 0;
};

// Checks the parts of a description that the build's own code can confirm:
// __init_registers' stack pointer and small-data bases (its lis/ori pairs in
// the first text section), and that each of __start's return addresses
// follows a `bl` to the function it returns from. Empty if all agree, else
// what doesn't, one line each. For unchecked builds (a pinned one was
// checked when it was pinned).
std::string verify_build(const Build& build, const Dol& dol, const StartCalls& calls);

}  // namespace qilin
