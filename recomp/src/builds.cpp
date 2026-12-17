#include "builds.hpp"

#include <algorithm>
#include <cstdio>
#include <iterator>

#include "dol.hpp"

namespace qilin {

namespace {

using enum Plan;

// ---- SOMP01, revision 0 (Europe, Australia): pinned ----
// docs/code-analysis.md, "Libraries in the PAL build", in address order.
constexpr Library kSomp01Libraries[] = {
    {0x80004000, 0x800043C4, "init/start", Replace},  // the runtime starts the game
    {0x800043C4, 0x80004744, "init/runtime", Lift},   // memcpy, __fill_mem, memset
    {0x80004744, 0x80006720, "init/trk", Drop},       // debugger vectors, __init_data's tables
    // The game's last three functions (0x800DA6A4-0x800DA6BC, each returning
    // a constant) sit just before base: port_symbols.py once put base's
    // first names on them (fixed in v0.13.0 by checking names against code).
    {0x80006F00, 0x800DA6C0, "game", Lift},
    {0x800DA6C0, 0x800DA8E0, "base", Replace},
    {0x800DA8E0, 0x800E81FC, "os", Replace},
    {0x800E8200, 0x800E8CD8, "mtx", Lift},
    {0x800E8CE0, 0x800F1A28, "dvd", Replace},
    {0x800F1A30, 0x800F646C, "vi", Replace},
    {0x800F6470, 0x800F7CDC, "pad", Replace},
    {0x800F7CE0, 0x800F828C, "ai", Replace},
    {0x800F8290, 0x800FB5D0, "ax", Replace},
    {0x800FB5D0, 0x800FC714, "axfx", Lift},
    {0x800FC720, 0x800FD268, "dsp", Replace},
    {0x800FD270, 0x80104EF0, "gx", Replace},
    {0x80104EF0, 0x80107694, "runtime", Lift},
    {0x80107694, 0x80112124, "msl", Lift},
    {0x80112130, 0x80113EF8, "exi", Replace},
    {0x80113F00, 0x801155D8, "si", Replace},
    {0x801155D8, 0x8011A6A0, "trk", Drop},
    {0x8011A6A0, 0x8011B160, "ndevexi2a", Drop},
    {0x8011B160, 0x8011C6D0, "mem", Lift},
    {0x8011C6D0, 0x8011CA50, "euart", Replace},
    {0x8011CA50, 0x8011E1F0, "fs", Replace},
    {0x8011E1F0, 0x8012067C, "ipc", Replace},
    {0x80120680, 0x801244A8, "nand", Replace},
    {0x801244B0, 0x801265D4, "sc", Replace},
    {0x801265D4, 0x801268AC, "wenc", Lift},
    {0x801268B0, 0x80127288, "arc", Lift},
    {0x80127290, 0x80127890, "cx", Lift},
    {0x80127890, 0x8013EBE8, "wpad", Replace},
    {0x8013EBF0, 0x8016C3C4, "bte", Replace},
    {0x8016C3D0, 0x8016D91C, "usb", Replace},
    {0x8016D920, 0x80175494, "kpad", Lift},
    {0x801754A0, 0x801757D8, "tpl", Lift},
    {0x801757E0, 0x80175E00, "esp", Replace},
    {0x80175E00, 0x801995B8, "hbm", Lift},
    {0x801995C0, 0x8019B628, "nw4r/db", Lift},
    {0x8019B630, 0x8019CFEC, "nw4r/g3d", Lift},
    {0x8019CFF0, 0x801A9140, "nw4r/lyt", Lift},
    {0x801A9140, 0x801A9684, "nw4r/math", Lift},
    {0x801A9690, 0x801C966C, "nw4r/snd", Lift},
    {0x801C9670, 0x801D4CE4, "nw4r/ut", Lift},
    {0x801D4CE4, 0x801EFBF0, "gameutil", Lift},
    {0x801EFBF0, 0x801F968C, "rfl", Lift},
};

// The PAL RVL SDK functions whose instructions match the shared Wii runtime paths.
constexpr MemoryRoutine kSomp01Memory[] = {
    {0x800043C4u, 0x29C, "4b0937a77677e415129d2bd25a0e7f39d5b343260cdb65575a3044fac5bf9281", "try_native_memcpy"},
    {0x80004660u, 0xB4, "5c05dd3ef66ec373c547f7d833fbd49a94758ee85bb65eea3509074be3e9c792", "try_native_fill_mem"},
    {0x80104EF0u, 0x1C, "f58f7c8d679971405aab2dad8962c759a9df2175d01e58db592f9ae361e706db", "try_native_strlen"},
    {0x80109290u, 0x4C, "ab681fe16038d8d49dd2cb6d793333d30bdf07835454dd43af45f03296fe3bcd", "try_native_memcmp"},
    {0x8010BE10u, 0x40, "24e8c9534c8f394b64dc4a77d2b554b37dffe12239c2edb866851283eac57039", "try_native_strncmp"},
};

// ---- SOME01 (USA): pinned ----
// Every value below was derived from third_party/rhf/SOME01 (conhlee/rhf at
// 02b140c9e7007e2a4ddd61c80ac3f2eb35251ed7; build_test.cpp re-derives them
// from the decomp's files), then checked on a USA disc's main.dol (v0.22):
// each library's range holds exactly its own units' functions (all 3,197 in
// "game" are Game/ units), every memory routine's bytes match its digest, and
// __init_registers, __start and OSInit's own code give the start-up values
// and the arena below.
//
// The library ranges follow the PAL table's rule: from a library's first
// function to the end of its last (symbols.txt's functions, grouped by
// splits.txt's units: a unit's library is its directory). The SDK's
// libraries come out the same sizes as the PAL build's, moved; the game's
// own code is 0x18F8 bytes shorter.
constexpr Library kSome01Libraries[] = {
    {0x80004000, 0x800043C4, "init/start", Replace},  // revolution/os/__start.c, __ppc_eabi_init's .init part
    {0x800043C4, 0x80004744, "init/runtime", Lift},   // memcpy, __fill_mem, memset (symbols.txt)
    // gTRKInterruptVectorTable (0x80004744) to the end of _bss_init_info
    // (0x800066FC + 0x20), rounded up to 32 bytes as .init ends.
    {0x80004744, 0x80006720, "init/trk", Drop},
    {0x80006F00, 0x800D8DC8, "game", Lift},
    {0x800D8DD0, 0x800D8FF0, "base", Replace},
    {0x800D8FF0, 0x800E690C, "os", Replace},
    {0x800E6910, 0x800E73E8, "mtx", Lift},
    {0x800E73F0, 0x800F0138, "dvd", Replace},
    {0x800F0140, 0x800F4B7C, "vi", Replace},
    {0x800F4B80, 0x800F63EC, "pad", Replace},
    {0x800F63F0, 0x800F699C, "ai", Replace},
    {0x800F69A0, 0x800F9CE0, "ax", Replace},
    {0x800F9CE0, 0x800FAE24, "axfx", Lift},
    {0x800FAE30, 0x800FB978, "dsp", Replace},
    {0x800FB980, 0x80103600, "gx", Replace},
    {0x80103600, 0x80105DA4, "runtime", Lift},
    {0x80105DA4, 0x80110834, "msl", Lift},
    {0x80110840, 0x80112608, "exi", Replace},
    {0x80112610, 0x80113CE8, "si", Replace},
    {0x80113CE8, 0x80118DB0, "trk", Drop},
    {0x80118DB0, 0x80119870, "ndevexi2a", Drop},
    {0x80119870, 0x8011ADE0, "mem", Lift},
    {0x8011ADE0, 0x8011B160, "euart", Replace},
    {0x8011B160, 0x8011C900, "fs", Replace},
    {0x8011C900, 0x8011ED8C, "ipc", Replace},
    {0x8011ED90, 0x80122BB8, "nand", Replace},
    {0x80122BC0, 0x80124CE4, "sc", Replace},
    {0x80124CE4, 0x80124FBC, "wenc", Lift},
    {0x80124FC0, 0x80125998, "arc", Lift},
    {0x801259A0, 0x80125FA0, "cx", Lift},
    {0x80125FA0, 0x8013D2F8, "wpad", Replace},
    {0x8013D300, 0x8016AAD4, "bte", Replace},
    {0x8016AAE0, 0x8016C02C, "usb", Replace},
    {0x8016C030, 0x80173BA4, "kpad", Lift},
    {0x80173BB0, 0x80173EE8, "tpl", Lift},
    {0x80173EF0, 0x80174510, "esp", Replace},
    {0x80174510, 0x80197CC8, "hbm", Lift},
    {0x80197CD0, 0x80199D38, "nw4r/db", Lift},
    {0x80199D40, 0x8019B6FC, "nw4r/g3d", Lift},
    {0x8019B700, 0x801A7850, "nw4r/lyt", Lift},
    {0x801A7850, 0x801A7D94, "nw4r/math", Lift},
    {0x801A7DA0, 0x801C7C0C, "nw4r/snd", Lift},
    {0x801C7C10, 0x801D3284, "nw4r/ut", Lift},
    {0x801D3284, 0x801EDA30, "gameutil", Lift},
    {0x801EDA30, 0x801F74CC, "rfl", Lift},
};

// Addresses and sizes: symbols.txt. Digests: the PAL build's (the same SDK
// objects, position-independent code), and the USA main.dol's bytes match
// all five.
constexpr MemoryRoutine kSome01Memory[] = {
    {0x800043C4u, 0x29C, "4b0937a77677e415129d2bd25a0e7f39d5b343260cdb65575a3044fac5bf9281", "try_native_memcpy"},
    {0x80004660u, 0xB4, "5c05dd3ef66ec373c547f7d833fbd49a94758ee85bb65eea3509074be3e9c792", "try_native_fill_mem"},
    {0x80103600u, 0x1C, "f58f7c8d679971405aab2dad8962c759a9df2175d01e58db592f9ae361e706db", "try_native_strlen"},
    {0x801079A0u, 0x4C, "ab681fe16038d8d49dd2cb6d793333d30bdf07835454dd43af45f03296fe3bcd", "try_native_memcmp"},
    {0x8010A520u, 0x40, "24e8c9534c8f394b64dc4a77d2b554b37dffe12239c2edb866851283eac57039", "try_native_strncmp"},
};

// SC's language codes, one bit each: 0 Japanese, 1 English, 2 German,
// 3 French, 4 Spanish, 5 Italian, 6 Dutch.
constexpr uint8_t kPalLanguages = 1u << 1 | 1u << 2 | 1u << 3 | 1u << 4 | 1u << 5 | 1u << 6;
constexpr uint8_t kUsaLanguages = 1u << 1 | 1u << 3 | 1u << 4;  // an American Wii: English, French, Spanish

constexpr Build kBuilds[] = {
    {
        .disc_id = "SOMP01",
        .revision = 0,
        .title = "Beat the Beat: Rhythm Paradise (Europe, Australia)",
        // Recorded in the 0.1 phase; docs/dol-analysis.md has what was checked.
        .sha256 = "2e0368359106a2eef773c70ef083e89aafe1e49603eefc7f16b9ed414cd098fe",
        .sha1 = "",
        .source = "pinned: played and checked",
        .startup =
            {
                // __init_registers (docs/dol-analysis.md): the stack 64 KB above
                // .bss's end (0x803D7488), r13 and r2 0x8000 into .sdata
                // (0x80320500) and .sdata2 (0x80322680).
                .stack_top = 0x803E7488u,
                .sda_base = 0x80328500u,
                .sda2_base = 0x8032A680u,
                .after_os_init = 0x80004170u,
                .after_init_user = 0x800041A8u,
                .after_main = 0x800041B4u,
                // os.cpp: the debugger stack's end rounded up to 32 bytes, and
                // OSInit's own default end.
                .mem1_arena_lo = 0x803E94A0u,
                .mem1_arena_hi = 0x81730000u,
            },
        .libraries = kSomp01Libraries,
        .memory_routines = kSomp01Memory,
        .video = Video::Pal,  // PAL 50 Hz, or EuRGB60 by the settings
        .default_language = 1,
        .languages = kPalLanguages,
        .save_game_code = "SOMP",
    },
    {
        .disc_id = "SOME01",
        .revision = 0,
        .title = "Rhythm Heaven Fever (USA)",
        // Recorded in v0.22 from the USA disc (revision 0), played from start-up
        // into several rhythm games; its SHA-1 is the decomp's
        // config/SOME01/build.sha1 at the commit above.
        .sha256 = "e6ebeb5c894369f65dbe24cef3081d1ecb8653d611dcf258673fad649e2367ff",
        .sha1 = "d96d2c7e50b0c713cb8fcb18835258351ada5576",
        .source = "pinned: played and checked",
        .startup =
            {
                // .bss ends at 0x803D5D88 (its last symbol, 0x803D5D78 + 0x10);
                // the stack is 64 KB above it, as in the PAL build.
                .stack_top = 0x803E5D88u,
                // .sdata starts at 0x8031EEC0 and .sdata2 at 0x80320FE0 (their
                // first symbols, 32-byte aligned after .data and .sbss end).
                .sda_base = 0x80326EC0u,
                .sda2_base = 0x80328FE0u,
                // __start is at 0x80004050, 0x168 bytes, in both builds, and
                // .init's start-up code is the same size: its calls are taken
                // to return where the PAL build's do (verify_build checks
                // each follows its bl).
                .after_os_init = 0x80004170u,
                .after_init_user = 0x800041A8u,
                .after_main = 0x800041B4u,
                // The debugger stack (8 KB) above the stack, rounded up to 32
                // bytes, and OSInit's default end: OSInit's own lis/addi
                // (0x803E7D88, which it rounds) and lis 0x8173. With a disc
                // the arena ends at its file table (os.cpp).
                .mem1_arena_lo = 0x803E7DA0u,
                .mem1_arena_hi = 0x81730000u,
            },
        .libraries = kSome01Libraries,
        .memory_routines = kSome01Memory,
        .video = Video::Ntsc,
        .default_language = 1,
        .languages = kUsaLanguages,
        .save_game_code = "SOMP",  // the PAL release's folder: one save for both
    },
};

// The pinned builds, as dol.hpp's KnownBuild (what identify.cpp checks a disc
// against): the USA release first (the repository's title), both under the
// downloads' name, which takes either disc (games.sh's BUILD_TITLE).
constexpr std::string_view kDownload = "Rhythm Heaven Fever";
constexpr KnownBuild kKnownBuilds[] = {
    {kBuilds[1].sha256, kBuilds[1].disc_id, kBuilds[1].revision, kBuilds[1].title, kDownload},
    {kBuilds[0].sha256, kBuilds[0].disc_id, kBuilds[0].revision, kBuilds[0].title, kDownload},
};
static_assert(!kBuilds[0].sha256.empty() && !kBuilds[1].sha256.empty(), "kKnownBuilds lists exactly the pinned builds");

void hex(std::string& out, uint32_t v) {
    char s[16];
    std::snprintf(s, sizeof s, "0x%08X", static_cast<unsigned>(v));
    out += s;
}

const Build* g_running = nullptr;

}  // namespace

std::span<const Build> builds() { return kBuilds; }

const Build* running_build() { return g_running; }
void set_running_build(const Build& build) { g_running = &build; }

std::span<const KnownBuild> known_builds() { return kKnownBuilds; }

const KnownBuild* known_build(std::string_view sha256_hex) {
    for (const KnownBuild& b : kKnownBuilds)
        if (b.sha256 == sha256_hex) return &b;
    return nullptr;
}

const Build* build_for(std::string_view sha256_hex, std::string_view sha1_hex) {
    for (const Build& b : kBuilds)
        if (!b.sha256.empty() && b.sha256 == sha256_hex) return &b;
    for (const Build& b : kBuilds)
        if (b.sha256.empty() && !b.sha1.empty() && b.sha1 == sha1_hex) return &b;
    return nullptr;
}

const Build* build_for(const Dol& dol) { return build_for(dol.sha256, dol.sha1); }

const Build* build_named(std::string_view disc_id) {
    for (const Build& b : kBuilds)
        if (b.disc_id == disc_id) return &b;
    return nullptr;
}

const Library* library_at(const Build& build, uint32_t addr) {
    const auto libs = build.libraries;
    const auto it = std::ranges::upper_bound(libs, addr, {}, &Library::lo);
    if (it == libs.begin()) return nullptr;
    const Library& l = *(it - 1);
    return addr < l.hi ? &l : nullptr;
}

std::string verify_build(const Build& build, const Dol& dol, const StartCalls& calls) {
    std::string problems;
    const Startup& s = build.startup;
    // __init_registers: lis rD,hi then ori rD,rD,lo, for r1, r2 and r13, in
    // the first text section (.init).
    const DolSection* init = nullptr;
    for (const DolSection& sec : dol.sections)
        if (sec.text) {
            init = &sec;
            break;
        }
    uint32_t found[32] = {};
    bool seen[32] = {};
    if (init) {
        for (uint32_t a = init->address; a + 8 <= init->end(); a += 4) {
            const uint32_t lis = dol.u32(a), ori = dol.u32(a + 4);
            const uint32_t d = lis >> 21 & 31;
            const bool is_lis = (lis >> 26) == 15 && (lis >> 16 & 31) == 0;
            const bool is_ori = (ori >> 26) == 24 && (ori >> 21 & 31) == d && (ori >> 16 & 31) == d;
            if (!is_lis || !is_ori || seen[d] || (d != 1 && d != 2 && d != 13)) continue;
            seen[d] = true;
            found[d] = (lis & 0xFFFFu) << 16 | (ori & 0xFFFFu);
        }
    }
    const struct {
        unsigned reg;
        uint32_t want;
        const char* what;
    } registers[] = {{1, s.stack_top, "the stack pointer (r1)"}, {13, s.sda_base, "the small-data base (r13)"},
                     {2, s.sda2_base, "the small-constant base (r2)"}};
    for (const auto& r : registers) {
        if (!seen[r.reg]) {
            problems += "__init_registers: no lis/ori pair sets ";
            problems += r.what;
            problems += " in the first text section\n";
        } else if (found[r.reg] != r.want) {
            problems += "__init_registers sets ";
            problems += r.what;
            problems += " to ";
            hex(problems, found[r.reg]);
            problems += ", the description says ";
            hex(problems, r.want);
            problems += "\n";
        }
    }
    // __start's calls: a bl just before each return address, to the function.
    const struct {
        uint32_t ret, fn;
        const char* name;
    } sites[] = {{s.after_os_init, calls.os_init, "OSInit"}, {s.after_init_user, calls.init_user, "__init_user"},
                 {s.after_main, calls.main, "main"}};
    for (const auto& site : sites) {
        const uint32_t at = site.ret - 4;
        if (!dol.mapped(at, 4)) {
            problems += "__start's return address after ";
            problems += site.name;
            problems += " (";
            hex(problems, site.ret);
            problems += ") is outside main.dol\n";
            continue;
        }
        const uint32_t w = dol.u32(at);
        const bool bl = (w >> 26) == 18 && (w & 3u) == 1u;
        uint32_t li = w & 0x03FFFFFCu;
        if (li & 0x02000000u) li |= 0xFC000000u;  // sign-extend the 26-bit offset
        const uint32_t target = at + li;
        if (!bl || target != site.fn) {
            problems += "__start: the instruction before ";
            hex(problems, site.ret);
            problems += " is not a bl to ";
            problems += site.name;
            if (site.fn) {
                problems += " (";
                hex(problems, site.fn);
                problems += ")";
            }
            problems += "\n";
        }
    }
    return problems;
}

}  // namespace qilin
