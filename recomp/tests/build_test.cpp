// The builds' descriptions (builds.hpp): how main.dol chooses one, the PAL
// build's values as they were before they moved there, and the USA build's
// table re-derived from the decomp's own files (third_party/rhf/SOME01), so
// a mistake in either shows here. No game files needed.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "builds.hpp"
#include "dol.hpp"
#include "libraries.hpp"
#include "sha1.hpp"

using namespace qilin;

namespace {

int failures = 0;
#define CHECK(x)                                                                    \
    do {                                                                            \
        if (!(x)) {                                                                 \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

constexpr std::string_view kPalSha256 = "2e0368359106a2eef773c70ef083e89aafe1e49603eefc7f16b9ed414cd098fe";
constexpr std::string_view kUsaSha1 = "d96d2c7e50b0c713cb8fcb18835258351ada5576";  // the decomp's config/SOME01/build.sha1
constexpr std::string_view kUsaSha256 = "e6ebeb5c894369f65dbe24cef3081d1ecb8653d611dcf258673fad649e2367ff";  // the USA disc's, v0.22

std::string hex_of(std::string_view text) {
    return sha1_hex({reinterpret_cast<const uint8_t*>(text.data()), text.size()});
}

void test_sha1() {
    CHECK(hex_of("") == "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    CHECK(hex_of("abc") == "a9993e364706816aba3e25717850c26c9cd0d89d");
    CHECK(hex_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") == "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    CHECK(hex_of(std::string(1000, 'a')) == "291e9a6c66994949b57ba5e650361e98fc36b1ba");
}

void test_selection() {
    const auto all = builds();
    CHECK(all.size() == 2);
    const Build* pal = build_named("SOMP01");
    const Build* usa = build_named("SOME01");
    CHECK(pal && usa && build_named("SOMJ01") == nullptr && build_named("") == nullptr);
    if (!pal || !usa) return;
    // Both pinned (SOME01 since v0.22, from a USA disc); the pinned list (identify's)
    // is exactly the checked builds, the USA release first, both under the downloads' name.
    CHECK(pal->checked() && usa->checked() && &all[0] == pal);
    CHECK(known_builds().size() == 2 && known_builds()[0].sha256 == usa->sha256 && known_builds()[0].disc_id == "SOME01" &&
          known_builds()[1].sha256 == pal->sha256 && known_builds()[1].disc_id == "SOMP01");
    CHECK(known_builds()[0].download == "Rhythm Heaven Fever" && known_builds()[1].download == "Rhythm Heaven Fever");
    CHECK(known_build(kPalSha256) == &known_builds()[1] && known_build(kUsaSha256) == &known_builds()[0] && known_build("") == nullptr);
    CHECK(pal->sha256 == kPalSha256 && usa->sha1 == kUsaSha1 && usa->sha256 == kUsaSha256);
    // main.dol chooses: a pinned build by SHA-256 only (the SHA-1 picks only an unchecked build, and none is left).
    CHECK(build_for(kPalSha256, "") == pal);
    CHECK(build_for(kPalSha256, kUsaSha1) == pal);
    CHECK(build_for(kUsaSha256, "") == usa);
    CHECK(build_for(kUsaSha256, kUsaSha1) == usa);
    CHECK(build_for("0000", kUsaSha1) == nullptr);  // the decomp's SHA-1 alone: a pinned build wants its SHA-256
    CHECK(build_for("0000", "1111") == nullptr);
    CHECK(build_for("", "") == nullptr);  // an empty hash matches nothing
    CHECK(build_for(kUsaSha1, kPalSha256) == nullptr);  // each hash only as what it is
    // The region and the save.
    CHECK(pal->video == Video::Pal && usa->video == Video::Ntsc);
    CHECK(pal->default_language == 1 && usa->default_language == 1);
    CHECK(pal->languages == 0x7E && usa->languages == (1u << 1 | 1u << 3 | 1u << 4));
    CHECK(pal->offers_language(pal->default_language) && usa->offers_language(usa->default_language));
    CHECK(usa->offers_language(1) && !usa->offers_language(2) && !usa->offers_language(0) && !usa->offers_language(9));
    CHECK(pal->save_game_code == "SOMP" && usa->save_game_code == "SOMP");  // one save for both
}

// The PAL build's values, exactly as they were in run.cpp, os.cpp, main.cpp
// and libraries.cpp before v0.22 moved them into its description.
void test_pal_values() {
    const Build& b = *build_named("SOMP01");
    const Startup& s = b.startup;
    CHECK(s.stack_top == 0x803E7488u && s.sda2_base == 0x8032A680u && s.sda_base == 0x80328500u);
    CHECK(s.after_os_init == 0x80004170u && s.after_init_user == 0x800041A8u && s.after_main == 0x800041B4u);
    CHECK(s.mem1_arena_lo == 0x803E94A0u && s.mem1_arena_hi == 0x81730000u);
    CHECK(b.libraries.size() == 45 && b.libraries.front().lo == 0x80004000u && b.libraries.back().hi == 0x801F968Cu);
    uint64_t sum = 0;  // every bound, name and plan, folded: a change anywhere changes it
    for (const Library& l : b.libraries) {
        sum = sum * 1000003u + l.lo;
        sum = sum * 1000003u + l.hi;
        sum = sum * 1000003u + static_cast<unsigned>(l.plan);
        for (char ch : l.name) sum = sum * 31u + static_cast<unsigned char>(ch);
    }
    std::printf("SOMP01 library table checksum %016llx\n", static_cast<unsigned long long>(sum));
    CHECK(sum == 0x3f59cb0ad1952f63ull);  // v0.21.6's kLibraries (libraries.cpp), folded the same way
    CHECK(b.memory_routines.size() == 5 && b.memory_routines[0].address == 0x800043C4u &&
          b.memory_routines[2].address == 0x80104EF0u && b.memory_routines[3].address == 0x80109290u &&
          b.memory_routines[4].address == 0x8010BE10u);
}

void test_tables() {
    const Build& pal = *build_named("SOMP01");
    for (const Build& b : builds()) {
        // In address order, without overlaps (library_at searches by that),
        // the same libraries with the same plans in every build.
        CHECK(b.libraries.size() == pal.libraries.size());
        for (size_t i = 0; i < b.libraries.size() && i < pal.libraries.size(); ++i) {
            const Library& l = b.libraries[i];
            CHECK(l.lo < l.hi && l.lo % 4 == 0 && l.hi % 4 == 0);
            if (i) CHECK(b.libraries[i - 1].hi <= l.lo);
            CHECK(l.name == pal.libraries[i].name && l.plan == pal.libraries[i].plan);
            CHECK(library_at(b, l.lo) == &l && library_at(b, l.hi - 4) == &l);
            // The SDK is the same in both: only the game's own code differs in size
            // (and NW4R's sound library, by one function).
            const Library& p = pal.libraries[i];
            if (l.name != "game" && l.name != "gameutil" && l.name != "nw4r/snd") CHECK(l.hi - l.lo == p.hi - p.lo);
        }
        CHECK(library_at(b, 0x7FFFFFFCu) == nullptr && library_at(b, b.libraries.back().hi) == nullptr);
        CHECK(b.memory_routines.size() == pal.memory_routines.size());
        for (size_t i = 0; i < b.memory_routines.size() && i < pal.memory_routines.size(); ++i) {
            const MemoryRoutine& r = b.memory_routines[i];
            CHECK(std::string_view(r.helper) == pal.memory_routines[i].helper && r.size == pal.memory_routines[i].size);
            const Library* in = library_at(b, r.address);
            CHECK(in && (in->name == "init/runtime" || in->name == "runtime" || in->name == "msl"));
        }
        const Startup& s = b.startup;
        CHECK(s.mem1_arena_lo == ((s.stack_top + 0x2000u + 31u) & ~31u));  // the debugger stack's end, rounded
        CHECK(s.stack_top < s.mem1_arena_lo && s.mem1_arena_lo < s.mem1_arena_hi && s.mem1_arena_hi <= 0x81800000u);
        CHECK(!b.save_game_code.empty() && b.save_game_code == pal.save_game_code);
        CHECK(b.offers_language(b.default_language));
    }
}

// ---- the USA build against the decomp's files ----

struct Symbol {
    std::string name, section;
    uint32_t addr = 0, size = 0;
    bool function = false;
};
struct Unit {
    std::string name;
    uint32_t lo, hi;
    std::string section;
};

std::vector<Symbol> read_symbols(const std::string& path) {
    std::vector<Symbol> out;
    std::ifstream f(path);
    const std::regex line(R"(^(\S+) = (\.\w+):0x([0-9A-Fa-f]{8}); // type:(\w+)(?: size:0x([0-9A-Fa-f]+))?)");
    for (std::string l; std::getline(f, l);) {
        std::smatch m;
        if (!std::regex_search(l, m, line)) continue;
        Symbol s;
        s.name = m[1], s.section = m[2], s.addr = uint32_t(std::stoul(m[3], nullptr, 16));
        s.function = m[4] == "function";
        s.size = m[5].matched ? uint32_t(std::stoul(m[5], nullptr, 16)) : 0;
        out.push_back(s);
    }
    return out;
}

std::vector<Unit> read_splits(const std::string& path) {
    std::vector<Unit> out;
    std::ifstream f(path);
    const std::regex range(R"(^\t(\.\w+)\s+start:0x([0-9A-Fa-f]{8}) end:0x([0-9A-Fa-f]{8}))");
    std::string unit;
    for (std::string l; std::getline(f, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (!l.empty() && l[0] != '\t' && l.back() == ':') {
            unit = l.substr(0, l.size() - 1);
            continue;
        }
        std::smatch m;
        if (unit != "Sections" && std::regex_search(l, m, range))
            out.push_back({unit, uint32_t(std::stoul(m[2], nullptr, 16)), uint32_t(std::stoul(m[3], nullptr, 16)), m[1]});
    }
    return out;
}

// A unit's library, as builds.cpp's short names: its directory.
std::string library_of(const std::string& unit, const std::string& section) {
    const auto slash = unit.find('/');
    const std::string top = unit.substr(0, slash);
    const std::string second = slash == std::string::npos ? "" : unit.substr(slash + 1, unit.find('/', slash + 1) - slash - 1);
    if (top == "Game") return "game";
    if (top == "GameUtil") return "gameutil";
    if (top == "RVLFaceLibrary") return "rfl";
    if (top == "NdevExi2A") return "ndevexi2a";
    if (top == "PowerPC_EABI_Support") {
        if (second == "Runtime") return section == ".init" ? "init/runtime" : "runtime";
        if (second == "MSL") return "msl";
        if (second == "MetroTRK") return "trk";
    }
    if (top == "revolution") return section == ".init" && second == "os" ? "init/start" : second;
    if (top == "nw4r") return "nw4r/" + second;
    return "?" + unit;
}

void test_usa_against_decomp() {
    const std::string dir = QILIN_SOURCE_DIR "/third_party/rhf/SOME01/";
    const auto symbols = read_symbols(dir + "symbols.txt");
    const auto units = read_splits(dir + "splits.txt");
    CHECK(symbols.size() > 20000 && units.size() > 1000);
    if (symbols.empty() || units.empty()) return;
    const Build& b = *build_named("SOME01");
    std::map<std::string, const Symbol*> by_name;
    std::map<std::string, int> name_count;
    for (const Symbol& s : symbols) by_name[s.name] = &s, ++name_count[s.name];
    const auto sym = [&](const char* n) -> const Symbol* {
        const auto it = by_name.find(n);
        return it == by_name.end() || name_count[n] != 1 ? nullptr : it->second;
    };

    // Library ranges: each library's first function to the end of its last.
    std::map<std::string, std::pair<uint32_t, uint32_t>> extents;
    for (const Symbol& s : symbols) {
        if (!s.function || (s.section != ".init" && s.section != ".text")) continue;
        const Unit* u = nullptr;
        for (const Unit& x : units)
            if (x.section == s.section && s.addr >= x.lo && s.addr < x.hi) u = &x;
        CHECK(u != nullptr);
        if (!u) continue;
        auto [it, fresh] = extents.try_emplace(library_of(u->name, s.section), s.addr, s.addr + s.size);
        if (!fresh) it->second = {std::min(it->second.first, s.addr), std::max(it->second.second, s.addr + s.size)};
    }
    for (const Library& l : b.libraries) {
        if (l.name == "init/trk") {
            // The debugger's vectors and __init_data's tables: data, no functions.
            const Symbol* vectors = sym("gTRKInterruptVectorTable");
            const Symbol* bss_info = sym("_bss_init_info");
            CHECK(vectors && l.lo == vectors->addr);
            CHECK(bss_info && l.hi == ((bss_info->addr + bss_info->size + 31u) & ~31u));
            continue;
        }
        const auto e = extents.find(std::string(l.name));
        CHECK(e != extents.end());
        if (e == extents.end()) continue;
        if (l.lo != e->second.first || l.hi != e->second.second)
            std::fprintf(stderr, "SOME01 %.*s: table %08X-%08X, decomp %08X-%08X\n", int(l.name.size()), l.name.data(), l.lo, l.hi,
                         e->second.first, e->second.second);
        CHECK(l.lo == e->second.first && l.hi == e->second.second);
        extents.erase(e);
    }
    for (const auto& [name, range] : extents) std::fprintf(stderr, "SOME01: the decomp's library %s isn't in the table\n", name.c_str());
    CHECK(extents.empty());

    // The memory routines: at the decomp's functions of those names and sizes.
    const std::map<std::string_view, const char*> routine_names = {{"try_native_memcpy", "memcpy"},
                                                                   {"try_native_fill_mem", "__fill_mem"},
                                                                   {"try_native_strlen", "strlen"},
                                                                   {"try_native_memcmp", "memcmp"},
                                                                   {"try_native_strncmp", "strncmp"}};
    for (const MemoryRoutine& r : b.memory_routines) {
        const auto n = routine_names.find(r.helper);
        CHECK(n != routine_names.end());
        if (n == routine_names.end()) continue;
        const Symbol* s = sym(n->second);
        CHECK(s && s->function && s->addr == r.address && s->size == r.size);
    }

    // Start-up: .bss's end + 64 KB, .sdata + 0x8000, .sdata2 + 0x8000, and
    // __start's return addresses inside __start.
    uint32_t bss_end = 0, sdata = UINT32_MAX, sdata2 = UINT32_MAX;
    for (const Symbol& s : symbols) {
        if (s.section == ".bss") bss_end = std::max(bss_end, s.addr + s.size);
        if (s.section == ".sdata") sdata = std::min(sdata, s.addr);
        if (s.section == ".sdata2") sdata2 = std::min(sdata2, s.addr);
    }
    const Startup& st = b.startup;
    CHECK(st.stack_top == bss_end + 0x10000u);
    CHECK(sdata % 32 == 0 && st.sda_base == sdata + 0x8000u);
    CHECK(sdata2 % 32 == 0 && st.sda2_base == sdata2 + 0x8000u);
    const Symbol* start = sym("__start");
    CHECK(start && start->addr == 0x80004050u && start->size == 0x168u);
    if (start)
        for (uint32_t ret : {st.after_os_init, st.after_init_user, st.after_main})
            CHECK(ret - 4 >= start->addr && ret <= start->addr + start->size && ret % 4 == 0);
    for (const char* n : {"OSInit", "__init_user", "main", "exit", "__init_registers", "__OSInitAlarm", "__OSThreadInit"})
        CHECK(sym(n) && sym(n)->function);

    // The plan's names (libraries.cpp), which hold for every build: each is in the decomp.
    for (std::string_view n : lift_anyway_names()) CHECK(sym(std::string(n).c_str()) != nullptr);
    for (std::string_view n : native_anyway_names()) CHECK(sym(std::string(n).c_str()) != nullptr);
    std::set<std::string> unit_names;
    for (const Unit& u : units) unit_names.insert(u.name);
    for (std::string_view u : lift_unit_names()) CHECK(unit_names.contains(std::string(u)));
}

// ---- verify_build on a stand-in main.dol ----

void put(std::vector<uint8_t>& v, size_t at, uint32_t w) {
    for (int k = 0; k < 4; ++k) v[at + k] = uint8_t(w >> (24 - 8 * k));
}

// A DOL whose .init holds __init_registers' lis/ori pairs and __start's
// bl's as the build's description says (or not, by the flags).
std::vector<uint8_t> stand_in(const Build& b, bool good_registers, bool good_calls, const StartCalls& calls) {
    constexpr uint32_t kBase = 0x80004000u, kSize = 0x400u;
    std::vector<uint8_t> f(0x100 + kSize, 0);
    put(f, 0x00, 0x100);   // text0: offset
    put(f, 0x48, kBase);   // address
    put(f, 0x90, kSize);   // size
    put(f, 0xE0, kBase);   // entry point
    const Startup& s = b.startup;
    const auto lis = [](unsigned d, uint32_t v) { return 15u << 26 | d << 21 | v >> 16; };
    const auto ori = [](unsigned d, uint32_t v) { return 24u << 26 | d << 21 | d << 16 | (v & 0xFFFFu); };
    const uint32_t r1 = good_registers ? s.stack_top : s.stack_top + 0x100;
    size_t at = 0x100 + 0x210;  // __init_registers
    for (auto [d, v] : {std::pair{1u, r1}, std::pair{2u, s.sda2_base}, std::pair{13u, s.sda_base}}) {
        put(f, at, lis(d, v));
        put(f, at + 4, ori(d, v));
        at += 8;
    }
    put(f, at, 0x4E800020u);  // blr
    const auto bl = [](uint32_t from, uint32_t to) { return 18u << 26 | ((to - from) & 0x03FFFFFCu) | 1u; };
    put(f, 0x100 + (s.after_os_init - 4 - kBase), bl(s.after_os_init - 4, calls.os_init));
    put(f, 0x100 + (s.after_init_user - 4 - kBase), bl(s.after_init_user - 4, calls.init_user));
    put(f, 0x100 + (s.after_main - 4 - kBase), good_calls ? bl(s.after_main - 4, calls.main) : 0x60000000u);
    return f;
}

void test_verify() {
    const Build& b = *build_named("SOME01");
    const StartCalls calls{0x800D9AB0u, 0x800E6850u, 0x80038204u};  // the decomp's OSInit, __init_user, main
    const auto good = Dol::parse(stand_in(b, true, true, calls));
    CHECK(good.has_value());
    if (good) {
        CHECK(verify_build(b, *good, calls).empty());
        // A call that goes elsewhere (another build's OSInit) is said.
        const std::string wrong = verify_build(b, *good, {0x800DB3A0u, calls.init_user, calls.main});
        CHECK(wrong.find("OSInit") != std::string::npos && wrong.find("__init_user") == std::string::npos);
        // The PAL build's description doesn't fit the USA stand-in's registers.
        CHECK(verify_build(*build_named("SOMP01"), *good, calls).find("r13") != std::string::npos);
    }
    const auto bad_regs = Dol::parse(stand_in(b, false, true, calls));
    CHECK(bad_regs && verify_build(b, *bad_regs, calls).find("stack pointer (r1) to 0x803E5E88") != std::string::npos);
    const auto bad_call = Dol::parse(stand_in(b, true, false, calls));
    CHECK(bad_call && verify_build(b, *bad_call, calls).find("not a bl to main") != std::string::npos);
}

}  // namespace

int main() {
    test_sha1();
    test_selection();
    test_pal_values();
    test_tables();
    test_usa_against_decomp();
    test_verify();
    if (failures) std::fprintf(stderr, "%d check(s) failed\n", failures);
    else std::printf("build_test: all checks passed\n");
    return failures ? 1 : 0;
}
