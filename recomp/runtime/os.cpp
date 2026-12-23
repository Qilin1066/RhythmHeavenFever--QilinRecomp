// revolution/os and revolution/base, native: what lifted code calls of them
// (the runtime's to-do list, tools/analysis/runtime_todo.py), added as
// bring-up reaches each one. Runtime code: no std::format.
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "builds.hpp"
#include "coherence.hpp"
#include "dvd.hpp"
#include "interrupts.hpp"
#include "machine.hpp"
#include "native.hpp"
#include "restart.hpp"

namespace {

using namespace qilin::rt;

// ---- What the loader hands OSInit ----
// OSInit takes the arenas from low memory, which IOS and the apploader fill
// in before the game starts; nothing in the DOL says what they put there.
// MEM1's (below) are the build's (builds.hpp's Startup).
//  - MEM1's arena starts where OSInit puts it when low memory gives no start
//    (0x8000310C = 0): the end of the debugger stack that follows the main
//    stack, rounded up to 32 bytes.
//  - MEM1's arena end is OSInit's own default for when neither low memory
//    (0x80003110) nor the boot information (0x80000034) gives one. A console
//    gives one (the start of the disc's file table, which the native DVD
//    code keeps outside guest memory), so this is on the small side.
//  - MEM2's arena: OSInit raises a start below 0x90000800 to that, and takes
//    the end as IOS gives it; 0x933E0000 is the documented start of IOS's own
//    heap at the top of MEM2.
// TO CONFIRM against the original game in Dolphin (the reference): dump
// 0x80000000-0x80003400 at the entry point and set these from it.
constexpr uint32_t kMem1Top = 0x81800000u;
constexpr uint32_t kMem2ArenaLo = 0x90000800u, kMem2ArenaHi = kMem2IosBase;

// The clocks the SDK's tick conversions read from low memory: the bus at
// 243 MHz (the time base runs at a quarter of it) and the CPU at 729 MHz.
// TO CONFIRM with lowmem.py, as the arenas above.
constexpr uint32_t kBusClockAddr = 0x800000F8u, kCpuClockAddr = 0x800000FCu;
constexpr uint32_t kBusClock = 243'000'000u, kCpuClock = 729'000'000u;
static_assert(kBusClock / 4 == kTimeBaseHz);

struct Os {
    bool initialised = false;
    std::optional<uint32_t> reset_code;  // the code OSRestart gave the run before this one, if it asked for this start
    uint32_t mem1_lo = 0, mem1_hi = 0, mem2_lo = 0, mem2_hi = 0;
    std::vector<uint32_t> shutdown_functions;  // OSRegisterShutdownFunction, for when shutdown is native
} os;

// ---- start-up and shutdown ----
QILIN_NATIVE(OSInit) {
    if (os.initialised) return;  // as the original: a second call does nothing
    os.initialised = true;
    os.reset_code = take_reset_code();
    const qilin::Startup& start = qilin::running_build()->startup;  // (run.cpp chose it before the game started)
    const uint32_t kMem1ArenaLo = start.mem1_arena_lo, kMem1ArenaHi = start.mem1_arena_hi;
    // MEM1's arena ends where a console's apploader puts the disc's file
    // table: at the top of MEM1, rounded down to 32 bytes. The runtime's
    // guest scratch lives in that table's place (the game doesn't read the
    // table there: DVD is native), so the game's heap is the console's size.
    // The scratch holds a few hundred bytes, so any disc's table has room for
    // it: the USA disc's is 15,200 bytes (one language), the Europe/Australia
    // one's over 64 KB. Requiring 64 KB took OSInit's default end for the USA
    // disc, leaving its heap 800 KB short of a console's, and its first file
    // load failed ("Can't Alloc Heap").
    // Without a disc, OSInit's own default end, with the scratch below it.
    if (const uint32_t fst = disc_fst_size(); fst >= kMinScratchBytes) {
        os.mem1_hi = (kMem1Top - fst) & ~31u;
        set_scratch(os.mem1_hi, kMem1Top);
    } else {
        os.mem1_hi = kMem1ArenaHi - kScratchBytes;
        set_scratch(os.mem1_hi, kMem1ArenaHi);
    }
    os.mem1_lo = kMem1ArenaLo;
    os.mem2_lo = kMem2ArenaLo, os.mem2_hi = kMem2ArenaHi;
    poke32(kBusClockAddr, kBusClock);
    poke32(kCpuClockAddr, kCpuClock);
    // The initialisers of the OS units that are lifted, in OSInit's order.
    call_guest(c, require_function("__OSInitAlarm"));
    call_guest(c, require_function("__OSThreadInit"));
    set_interrupts_enabled(true);  // OSInit ends with OSEnableInterrupts
}

QILIN_NATIVE(OSRegisterShutdownFunction) { os.shutdown_functions.push_back(c.r[3]); }

// The console's power and reset buttons: the game's callbacks, kept for when
// the host maps a "power" or "reset" action to them. Each setter returns the
// previous callback.
// As the SDK's, each starts as its default callback (__OSDefaultPowerCallback,
// __OSDefaultResetCallback), which NULL puts back: the first setter returned 0, which a game
// keeping the old callback to call or to test took for none. (0 below: the default.)
uint32_t g_power_cb = 0, g_reset_cb = 0;
uint32_t set_callback(uint32_t& slot, uint32_t to, const char* fallback) {
    const uint32_t old = slot ? slot : symbol_address(fallback);
    slot = to;
    return old;
}
QILIN_NATIVE(OSSetPowerCallback) { c.r[3] = set_callback(g_power_cb, c.r[3], "__OSDefaultPowerCallback"); }
QILIN_NATIVE(OSSetResetCallback) { c.r[3] = set_callback(g_reset_cb, c.r[3], "__OSDefaultResetCallback"); }

// base: where exit ends after the static destructors (sync; nop; li r3,0).
QILIN_NATIVE_CODE(PPCHalt, 0x7C0004ACu, 0x60000000u, 0x38600000u) { throw Exit{0}; }

// ---- interrupts ----
// Each returns whether interrupts were enabled before. Enabling them is a
// safe point: what is due is delivered there.
QILIN_NATIVE(OSDisableInterrupts) {
    c.r[3] = interrupts_enabled();
    set_interrupts_enabled(false);
}
QILIN_NATIVE(OSEnableInterrupts) {
    const bool was = interrupts_enabled();
    set_interrupts_enabled(true);
    deliver_due(c);
    c.r[3] = was;
}
QILIN_NATIVE(OSRestoreInterrupts) {
    const bool level = c.r[3] != 0, was = interrupts_enabled();
    set_interrupts_enabled(level);
    if (level) deliver_due(c);
    c.r[3] = was;
}

// ---- exceptions and the decrementer ----
QILIN_NATIVE(__OSSetExceptionHandler) { c.r[3] = set_exception_handler(c.r[3] & 0xFF, c.r[4]); }
QILIN_NATIVE(__OSGetExceptionHandler) { c.r[3] = exception_handler(c.r[3] & 0xFF); }
// mtspr DEC, r3; blr. The alarm code sets the next deadline through it.
QILIN_NATIVE_CODE(PPCMtdec, 0x7C7603A6u, 0x4E800020u) { set_decrementer(c.r[3]); }

// ---- arenas ----
QILIN_NATIVE(OSGetMEM1ArenaLo) { c.r[3] = os.mem1_lo; }
QILIN_NATIVE(OSGetMEM1ArenaHi) { c.r[3] = os.mem1_hi; }
QILIN_NATIVE(OSGetMEM2ArenaLo) { c.r[3] = os.mem2_lo; }
QILIN_NATIVE(OSGetMEM2ArenaHi) { c.r[3] = os.mem2_hi; }
QILIN_NATIVE(OSGetArenaLo) { c.r[3] = os.mem1_lo; }  // the plain arena is MEM1's
QILIN_NATIVE(OSGetArenaHi) { c.r[3] = os.mem1_hi; }
QILIN_NATIVE(OSSetMEM1ArenaLo) { os.mem1_lo = c.r[3]; }
QILIN_NATIVE(OSSetMEM1ArenaHi) { os.mem1_hi = c.r[3]; }
QILIN_NATIVE(OSSetMEM2ArenaLo) { os.mem2_lo = c.r[3]; }
QILIN_NATIVE(OSSetMEM2ArenaHi) { os.mem2_hi = c.r[3]; }
QILIN_NATIVE(OSSetArenaLo) { os.mem1_lo = c.r[3]; }
QILIN_NATIVE(OSSetArenaHi) { os.mem1_hi = c.r[3]; }

// ---- caches ----
// Guest memory has no caches behind it, so there is nothing to write back
// or invalidate. A store or flush still marks the range: on the console it
// is what makes the CPU's writes visible to the GPU, and the renderer
// re-checks its textures there (coherence.hpp). (start, bytes)
QILIN_NATIVE(DCStoreRange) { note_guest_write(c.r[3], c.r[4]); }
QILIN_NATIVE(DCFlushRange) { note_guest_write(c.r[3], c.r[4]); }
QILIN_NATIVE(DCFlushRangeNoSync) { note_guest_write(c.r[3], c.r[4]); }
QILIN_NATIVE(DCInvalidateRange) {}
QILIN_NATIVE(ICInvalidateRange) {}
// DCZeroRange(start, bytes): dcbz over the range, which zeroes whole 32-byte blocks: from the
// block `start` is in to the one the last byte is in. It stopped the game, as a function with no
// native code.
QILIN_NATIVE_OPTIONAL(DCZeroRange) {
    const uint32_t n = c.r[4];
    if (n == 0) return;
    const uint32_t first = c.r[3] & ~31u, end = (c.r[3] + n + 31u) & ~31u;
    const uint32_t bytes = end - first;
    require_guest_range(first, bytes, c.lr - 4, "DCZeroRange's range");
    std::memset(g_mem + first, 0, bytes);
    note_guest_write(first, bytes);
}

// ---- the locked cache ----
// A 16 KB scratchpad at 0xE0000000 that DMA fills and empties. NW4R turns it
// on and off around its work, but no lifted code addresses it (nothing
// outside the replaced libraries builds 0xE000xxxx, and only the debugger
// stub touches the DMA registers): so there is no DMA, and an access to it
// would stop under checked memory.
[[maybe_unused]] bool g_lc_enabled = false;  // recorded only: nothing reads the locked cache
QILIN_NATIVE(LCEnable) { g_lc_enabled = true; }
QILIN_NATIVE(LCDisable) { g_lc_enabled = false; }
QILIN_NATIVE(LCQueueLength) { c.r[3] = 0; }  // no DMA transfers pending

// ---- the console and its debug output ----
// A retail console (a retail Hollywood revision; the exact value is a boot
// value lowmem.py confirms). What lifted code tests are the development-kit
// bits (0x10000000, 0x20000000), clear here, as on retail.
constexpr uint32_t kConsoleRetail = 0x00000011u;
QILIN_NATIVE(OSGetConsoleType) { c.r[3] = kConsoleRetail; }

// The debug UART (revolution/euart), which MSL's console writes to. On a
// retail console InitializeUART fails and the game's reports go nowhere.
// Here they go to stderr, as a development kit's serial port shows them: a
// deliberate difference, whose only effect the game could see is printf's
// return value, which OSReport ignores.
QILIN_NATIVE(InitializeUART) { c.r[3] = 0; }
QILIN_NATIVE(WriteUARTN) {
    const uint32_t buf = c.r[3], n = c.r[4];
    require_guest_range(buf, n, c.lr - 4, "WriteUARTN's text");
    // Gathered, then written at once: stderr is unbuffered (the log, machine.cpp), so a character
    // at a time was a write to the file for each, and another thread's line could land inside.
    static bool line_start = true;
    std::string text;
    text.reserve(size_t{n} + 16);
    for (uint32_t i = 0; i < n; ++i) {
        const char ch = static_cast<char>(peek8(buf + i));
        if (line_start) text += "[game] ";
        text += ch;
        line_start = ch == '\n';
    }
    std::fwrite(text.data(), 1, text.size(), stderr);
    c.r[3] = 0;
}

// MetroTRK's console write (mslsupp.c), which MSL's __TRK_write_console
// calls as __write_file(handle 1, buffer, size_t* count, idle): the debugger
// is dropped, so the text goes where the UART's does. Returns __no_io_error.
QILIN_NATIVE(__write_file) {
    require_guest_range(c.r[5], 4, c.lr - 4, "__write_file's count");
    const uint32_t buf = c.r[4], n = peek32(c.r[5]);
    require_guest_range(buf, n, c.lr - 4, "__write_file's text");
    std::fwrite(g_mem + buf, 1, n, stderr);  // (in guest memory, checked above; at once, as WriteUARTN's)
    c.r[3] = 0;
}

// ---- the game ending itself ----
// A variadic call's arguments as the PowerPC EABI passes them: words in r3-r10
// (a 64-bit one in a pair that starts at an odd register), doubles in f1-f8,
// the rest in the caller's parameter area, 8 bytes above its stack pointer
// (a native makes no frame of its own), 64-bit ones there 8-aligned. Reads
// past guest memory give 0 (it is a message being shown, not the game).
struct GuestArgs {
    const Context& c;
    unsigned gpr, fpr = 1;
    uint32_t stack;
    GuestArgs(const Context& ctx, unsigned first) : c(ctx), gpr(first), stack(ctx.r[1] + 8) {}
    uint32_t mem32(uint32_t a) const { return guest_range_ok(a, 4) ? peek32(a) : 0; }
    uint32_t word() {
        if (gpr <= 10) return c.r[gpr++];
        const uint32_t v = mem32(stack);
        stack += 4;
        return v;
    }
    uint64_t dword() {
        if (gpr <= 9) {
            gpr += (gpr & 1) ^ 1;  // to the odd register
            const uint64_t v = uint64_t(c.r[gpr]) << 32 | c.r[gpr + 1];
            gpr += 2;
            return v;
        }
        gpr = 11;
        stack = (stack + 7) & ~7u;
        const uint64_t v = uint64_t(mem32(stack)) << 32 | mem32(stack + 4);
        stack += 8;
        return v;
    }
    double fp() {
        if (fpr <= 8) return c.f[fpr++];
        stack = (stack + 7) & ~7u;
        const uint64_t bits = uint64_t(mem32(stack)) << 32 | mem32(stack + 4);
        stack += 8;
        return std::bit_cast<double>(bits);
    }
};

// A guest string for %s: at most `most` characters; a pointer outside guest
// memory is named, not followed.
std::string guest_text(uint32_t addr, size_t most) {
    if (!addr) return "(null)";
    std::string out;
    for (uint32_t i = 0; out.size() < most; ++i) {
        if (!guest_range_ok(addr + i, 1)) {
            if (i == 0) {
                char bad[48];
                std::snprintf(bad, sizeof bad, "(a string at %08X, outside memory)", addr);
                return bad;
            }
            break;
        }
        const char ch = static_cast<char>(peek8(addr + i));
        if (!ch) break;
        out += ch;
    }
    return out;
}

// One conversion, at whatever length it comes to: a 512-byte piece cut a padded or long one
// ("%-600s", a long string with a width) short.
template <class T>
void append_formatted(std::string& out, const std::string& spec, T value) {
    char piece[512];
    const int n = std::snprintf(piece, sizeof piece, spec.c_str(), value);
    if (n < 0) return;
    if (size_t(n) < sizeof piece) {
        out.append(piece, size_t(n));
        return;
    }
    std::string big(size_t(n) + 1, '\0');
    std::snprintf(big.data(), big.size(), spec.c_str(), value);
    out.append(big.data(), size_t(n));
}

// printf's formatting of `format` with a variadic call's arguments from
// register `first_gpr` on (C99's conversions and lengths, as MSL's vprintf
// takes them). For a message the game shows as it ends: at most 4 KB.
std::string format_guest(const std::string& format, const Context& c, unsigned first_gpr) {
    GuestArgs args(c, first_gpr);
    std::string out;
    for (size_t i = 0; i < format.size() && out.size() < 4096;) {
        if (format[i] != '%') {
            out += format[i++];
            continue;
        }
        const size_t start = i++;
        std::string spec = "%";
        while (i < format.size() && std::strchr("-+ #0", format[i])) spec += format[i++];
        // Widths and precisions as given (an argument's for '*'), held to 256: a message, not a
        // way to make a megabyte of spaces.
        const auto number = [&] {
            int n = 0;
            while (i < format.size() && format[i] >= '0' && format[i] <= '9') n = std::min(n * 10 + (format[i++] - '0'), 256);
            return n;
        };
        if (i < format.size() && format[i] == '*') {
            ++i;
            const int64_t w = static_cast<int32_t>(args.word());  // negative: left-justified
            if (w < 0) spec += '-';
            spec += std::to_string(std::min<int64_t>(w < 0 ? -w : w, 256));
        } else if (i < format.size() && format[i] >= '1' && format[i] <= '9') {
            spec += std::to_string(number());
        }
        int precision = -1;
        if (i < format.size() && format[i] == '.') {
            ++i;
            if (i < format.size() && format[i] == '*') {
                ++i;
                precision = std::min(static_cast<int32_t>(args.word()), 256);  // negative: as if none was given
            } else {
                precision = number();
            }
            if (precision >= 0) spec += "." + std::to_string(precision);
        }
        unsigned longs = 0;  // 0 int, 1 h, 2 hh, 3 l, 4 ll
        while (i < format.size() && std::strchr("hlLqjzt", format[i])) {
            const char l = format[i++];
            if (l == 'h') longs = longs == 1 ? 2 : 1;
            else if (l == 'l') longs = longs == 3 ? 4 : 3;
            else if (l == 'L' || l == 'q' || l == 'j') longs = 4;
            else longs = 3;  // z, t: 32 bits on the console
        }
        if (i >= format.size()) {
            out += format.substr(start);
            break;
        }
        const char conv = format[i++];
        switch (conv) {
        case 'd':
        case 'i': {
            const int64_t v = longs == 4 ? static_cast<int64_t>(args.dword())
                              : longs == 2 ? static_cast<int8_t>(args.word())
                              : longs == 1 ? static_cast<int16_t>(args.word())
                                           : static_cast<int32_t>(args.word());
            append_formatted(out, spec + "lld", static_cast<long long>(v));
            break;
        }
        case 'u':
        case 'o':
        case 'x':
        case 'X': {
            const uint64_t v = longs == 4 ? args.dword() : longs == 2 ? uint8_t(args.word()) : longs == 1 ? uint16_t(args.word()) : args.word();
            append_formatted(out, spec + "ll" + conv, static_cast<unsigned long long>(v));
            break;
        }
        case 'c':
            append_formatted(out, spec + "c", static_cast<int>(static_cast<unsigned char>(args.word())));
            break;
        case 's': {
            const std::string text = guest_text(args.word(), precision >= 0 ? size_t(precision) : 1024);
            if (spec == "%" || spec.size() == 1) {
                out += text;  // (whole: a piece's buffer would cut a long one)
            } else {
                append_formatted(out, spec + "s", text.c_str());
            }
            break;
        }
        case 'p':
            append_formatted(out, "0x%08X", args.word());
            break;
        case 'f':
        case 'F':
        case 'e':
        case 'E':
        case 'g':
        case 'G':
        case 'a':
        case 'A':
            append_formatted(out, spec + conv, args.fp());
            break;
        case 'n': args.word(); break;  // where to store the count: nothing is stored
        case '%': out += '%'; break;
        default: out += format.substr(start, i - start); break;  // not a conversion: as written
        }
    }
    return out;
}

// OSPanic(file, line, format, ...): the SDK prints and halts. The message is
// formatted with its arguments, as the console prints it, with where it came
// from, and the run stops.
// Its file name and format are read as %s reads a string: a pointer outside memory, or text
// running on past the limit, is named or cut rather than stopping the run over it (which put a
// stop about the string in place of the panic's own message).
QILIN_NATIVE(OSPanic) {
    const std::string file = guest_text(c.r[3], 256);
    const std::string message = format_guest(guest_text(c.r[5], 2048), c, 6);
    std::fprintf(stderr, "qilin_run: OSPanic in %s line %u: %s\n", file.c_str(), c.r[4], message.c_str());
    throw Stop{Stop::Trap, c.lr - 4, c.r[4]};
}
// Leaving the game: to the Wii Menu, the Data Management screen, a restart,
// or off. There is no system to go to, so the run ends (status 0), as when
// the game ends itself.
[[noreturn]] void leave(const char* where) {
    std::fprintf(stderr, "qilin_run: the game %s: the run ends\n", where);
    throw Exit{0};
}
QILIN_NATIVE(OSReturnToMenu) { leave("returns to the Wii Menu"); }
// OSFatal(fg, bg, message): the console puts the message up in those colours and halts. Here it is
// said and the run stops on it (the player sees the stop with the game's own words); it stopped
// as a function with no native code, the message lost.
QILIN_NATIVE_OPTIONAL(OSFatal) {
    const std::string message = guest_text(c.r[5], 2048);
    std::fprintf(stderr, "qilin_run: OSFatal: %s\n", message.c_str());
    throw Stop{Stop::Trap, c.lr - 4, 0};
}
QILIN_NATIVE(OSReturnToDataManager) { leave("returns to Data Management"); }
// OSRestart(resetCode): the HOME Menu's Reset, or the game starting itself again. It ended the
// run as a quit, so Reset closed the game: the game starts again from the disc (restart.hpp).
// The code goes to the new start, which OSGetResetCode answers there (it was dropped: the game
// started again as from cold, whatever it had asked to be told).
QILIN_NATIVE(OSRestart) {
    std::fprintf(stderr, "qilin_run: the game restarts (OSRestart, reset code %08X): it starts again\n", c.r[3]);
    keep_reset_code(c.r[3]);
    throw Exit{kExitRestart};
}
// OSGetResetCode(): after OSRestart, its code with the restart bit (0x80000000), as the SDK's
// answers from the boot's reboot parameters; 0 for a start from cold (the console's power-on
// reset). Unregistered, it stopped the game.
QILIN_NATIVE_OPTIONAL(OSGetResetCode) { c.r[3] = os.reset_code ? 0x80000000u | *os.reset_code : 0u; }
QILIN_NATIVE(OSShutdownSystem) { leave("turns the console off"); }

// ---- reports ----
// OSRegisterVersion(const char* id) reports the library's version string.
// Only shown: a string the runtime can't read whole (longer than 256 characters, outside
// memory) is shown as far as it goes, where it stopped the game, which the console never does.
QILIN_NATIVE(OSRegisterVersion) { std::fprintf(stderr, "[game] %s\n", guest_text(c.r[3], 256).c_str()); }

}  // namespace
