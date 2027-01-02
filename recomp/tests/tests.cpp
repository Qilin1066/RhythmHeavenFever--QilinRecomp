// Self-contained tests: SHA-256, a synthetic DOL built in memory, the
// Broadway decoder, function discovery and the lifter on a synthetic
// program, and the runtime helpers lifted code calls. No game files required (runs in CI).
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <map>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <print>
#include <random>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#if defined(_WIN32)
#include <share.h>
#endif
#ifndef _WIN32
#include <sys/wait.h>
#endif

#include "audio_health.hpp"
#include "audio_queue_recovery.hpp"
#include "cfg.hpp"
#include "decoder.hpp"
#include "dol.hpp"
#include "dpl2.hpp"
#include "env_flag.hpp"
#include "guest.hpp"
#include "gx.hpp"
#include "hwaccess.hpp"
#include "compressed_disc_test.hpp"
#include "deep_folder.hpp"
#include "extract.hpp"
#include "identify.hpp"
#include "input.hpp"
#include "libraries.hpp"
#include "lifter.hpp"
#include "native.hpp"
#include "native_memory.hpp"
#include "held_save.hpp"
#include "path.hpp"
#include "settings.hpp"
#include "sha256.hpp"
#include "symbols.hpp"
#include "texture_packs.hpp"

// The texture packs' PNG coder is SDL's (texture_png.cpp, the game's side);
// here a stand-in of its own: the size, then the pixels, as they are.
namespace qilin::rt::gx {
bool save_png(const std::filesystem::path& file, uint32_t width, uint32_t height, const uint32_t* rgba, std::string& error) {
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&width), 4).write(reinterpret_cast<const char*>(&height), 4);
    out.write(reinterpret_cast<const char*>(rgba), std::streamsize(size_t(width) * height * 4));
    if (!out) error = "can't write";
    return bool(out);
}
NewPng save_new_png(const std::filesystem::path& file, uint32_t width, uint32_t height, const uint32_t* pixels, std::string& error) {
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) return NewPng::kept;
    return save_png(file, width, height, pixels, error) ? NewPng::written : NewPng::failed;
}

bool load_png(const std::filesystem::path& file, uint32_t& width, uint32_t& height, std::vector<uint32_t>& rgba, std::string& error) {
    std::ifstream in(file, std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(&width), 4).read(reinterpret_cast<char*>(&height), 4) || width == 0 || height == 0 || width > 4096 ||
        height > 4096)
        return error = "not a picture", false;
    rgba.resize(size_t(width) * height);
    if (!in.read(reinterpret_cast<char*>(rgba.data()), std::streamsize(rgba.size() * 4))) return error = "cut short", false;
    return true;
}
}  // namespace qilin::rt::gx

using namespace qilin;

namespace {

int failures = 0;
#define CHECK(cond)                                                                     \
    do {                                                                                \
        if (!(cond)) {                                                                  \
            std::println(stderr, "{}:{}: CHECK failed: {}", __FILE__, __LINE__, #cond); \
            ++failures;                                                                 \
        }                                                                               \
    } while (0)

void put_be32(std::vector<uint8_t>& d, size_t o, uint32_t v) {
    d[o] = static_cast<uint8_t>(v >> 24);
    d[o + 1] = static_cast<uint8_t>(v >> 16);
    d[o + 2] = static_cast<uint8_t>(v >> 8);
    d[o + 3] = static_cast<uint8_t>(v);
}

// ---------------------------------------------------------------- SHA-256

std::vector<uint8_t> pattern(size_t n) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = static_cast<uint8_t>(i * 7 + 3);
    return v;
}

void test_sha256() {
    CHECK(sha256_hex({}) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    const std::string_view abc = "abc";
    CHECK(sha256_hex({reinterpret_cast<const uint8_t*>(abc.data()), abc.size()}) ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    // Padding edges: the length fits in the last block, just doesn't, and exact blocks.
    CHECK(sha256_hex(pattern(55)) == "e7313d333c272e639f790978283f9eb392e843d0f29b7016828bb1daa4aac70b");
    CHECK(sha256_hex(pattern(56)) == "4324d65f3c103567f5589c710bc08f8523f929a9272e3af36fc968e52abc6c27");
    CHECK(sha256_hex(pattern(63)) == "81c80242132f230c3bd41b3e63bbcff16107339549214a99614ff26664625055");
    CHECK(sha256_hex(pattern(64)) == "39e3d7b6b5d075d37d053ad89b24b41bef4f3c29760c84447cab3f3be1882241");
    CHECK(sha256_hex(pattern(119)) == "9ce7368e4daf32341631b492e80359dc9f594b48453cd0dd5bf0b19279cc177e");
    CHECK(sha256_hex(pattern(1000)) == "1e9bc38cbf860b9ec31918b065f9b52476c549a782e0e7990bed8ce3868d2371");
    const std::vector<uint8_t> million(1000000, 'a');
    CHECK(sha256_hex(million) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

// ---------------------------------------------------------------- DOL

// A synthetic DOL: code at 0x80003100, data at 0x80005000, a small-data
// section inside the BSS range (as Wii linkers lay them out), BSS 0x80006000-0x80007000.
struct SyntheticDol {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(0x400, 0);

    SyntheticDol() {
        section(0, 0x100, 0x80003100, 0x100);   // text0
        section(7, 0x200, 0x80005000, 0x100);   // data0
        section(8, 0x300, 0x80006800, 0x40);    // data1, inside BSS
        put_be32(bytes, 0xD8, 0x80006000);      // BSS
        put_be32(bytes, 0xDC, 0x1000);
        put_be32(bytes, 0xE0, 0x80003100);      // entry
        for (size_t i = 0x100; i < 0x200; i += 4) put_be32(bytes, i, 0x60000000);  // ori r0,r0,0
        put_be32(bytes, 0x100, 0x38600001);     // addi r3,0,1
        for (size_t i = 0x200; i < 0x340; ++i) bytes[i] = static_cast<uint8_t>(i);  // data0, data1
    }
    void section(unsigned slot, uint32_t offset, uint32_t address, uint32_t size) {
        put_be32(bytes, 4 * slot, offset);
        put_be32(bytes, 0x48 + 4 * slot, address);
        put_be32(bytes, 0x90 + 4 * slot, size);
    }
};

void test_dol() {
    SyntheticDol s;
    auto dol = Dol::parse(s.bytes);
    CHECK(dol.has_value());
    if (!dol) {
        std::println(stderr, "  {}", dol.error());
        return;
    }
    CHECK(dol->sections.size() == 3);
    CHECK(dol->sections[0].text && dol->sections[0].index == 0 && dol->sections[0].name() == "text0");
    CHECK(!dol->sections[1].text && dol->sections[1].name() == "data0");
    CHECK(dol->sections[2].name() == "data1" && dol->sections[2].address == 0x80006800);
    CHECK(dol->entry == 0x80003100);
    CHECK(dol->bss_address == 0x80006000 && dol->bss_size == 0x1000);
    CHECK(dol->base() == 0x80003100 && dol->image_end() == 0x80007000);
    CHECK(dol->u32(0x80003100) == 0x38600001);
    CHECK(dol->u32(0x80003104) == 0x60000000);
    CHECK(dol->u8(0x80005001) == 0x01);       // data0's second byte, file offset 0x201
    CHECK(dol->u8(0x80006000) == 0);           // BSS
    CHECK(dol->u8(0x80006801) == 0x01);       // data1 inside BSS keeps its bytes (offset 0x301)
    CHECK(dol->u8(0x80006840) == 0);           // BSS after data1
    CHECK(dol->u8(0x80004000) == 0);           // gap between sections
    CHECK(dol->mapped(0x80006FFC, 4) && !dol->mapped(0x80006FFD, 4) && !dol->mapped(0x800030FF));
    CHECK(dol->section_at(0x800031FC) == &dol->sections[0]);
    CHECK(dol->section_at(0x80003200) == nullptr);
    CHECK(dol->section_at(0x80005050) == &dol->sections[1]);
    CHECK(dol->text_section_at(0x80005050) == nullptr);
    CHECK(dol->text_section_at(0x80003100) != nullptr);
    CHECK(dol->file_size == 0x400);
    CHECK(dol->sha256 == sha256_hex(s.bytes));
    CHECK(known_build(dol->sha256) == nullptr);
    CHECK(known_build("2e0368359106a2eef773c70ef083e89aafe1e49603eefc7f16b9ed414cd098fe") != nullptr);
    bool threw = false;
    try {
        (void)dol->u32(0x80007000);
    } catch (const DolError&) {
        threw = true;
    }
    CHECK(threw);
    const std::string json = to_json(*dol);
    CHECK(json.contains("\"entry\": \"0x80003100\""));
    CHECK(json.contains("\"name\": \"data1\""));
    CHECK(json.contains("\"build\": null"));

    // Malformed files are error messages, not crashes.
    auto expect_error = [](std::vector<uint8_t> bytes, std::string_view what) {
        auto r = Dol::parse(bytes);
        CHECK(!r.has_value());
        if (!r) {
            if (!r.error().contains(what)) std::println(stderr, "  unexpected error: {}", r.error());
            CHECK(r.error().contains(what));
        }
    };
    expect_error(std::vector<uint8_t>(0x80, 0), "shorter than");
    expect_error(std::vector<uint8_t>(0x100, 0), "no sections");
    {
        SyntheticDol b;
        put_be32(b.bytes, 0x90, 0x400);  // text0 runs past the end of the file
        expect_error(b.bytes, "outside the file");
    }
    {
        SyntheticDol b;
        put_be32(b.bytes, 0x48, 0x7FFFFF00);  // text0 below MEM1
        expect_error(b.bytes, "outside MEM1");
    }
    {
        SyntheticDol b;
        put_be32(b.bytes, 0x48, 0x817FFFC0);  // text0 runs past the end of MEM1
        expect_error(b.bytes, "outside MEM1");
    }
    {
        SyntheticDol b;
        put_be32(b.bytes, 0x48 + 4 * 7, 0x80003180);  // data0 overlaps text0
        expect_error(b.bytes, "overlap");
    }
    {
        SyntheticDol b;
        put_be32(b.bytes, 0x48, 0x80003102);  // misaligned code
        expect_error(b.bytes, "word-aligned");
    }
    {
        SyntheticDol b;
        put_be32(b.bytes, 0xE0, 0x80005000);  // entry in data
        expect_error(b.bytes, "entry point");
    }
    {
        SyntheticDol b;
        put_be32(b.bytes, 0xD8, 0x81800000);  // BSS past MEM1
        expect_error(b.bytes, "BSS");
    }
}

// ---------------------------------------------------------------- decoder

struct Case {
    uint32_t pc, word;
    std::string_view text;
};

// Expected text from GNU objdump 2.42 `-M broadway,raw` (mftb excepted: see
// tools/check/verify_decoder.py). The sweep in CI checks millions more.
constexpr Case kCases[] = {
    {0x80003100, 0x38610008, "addi r3,r1,8"},
    {0x80003104, 0x38600000, "addi r3,0,0"},
    {0x80003108, 0x3C608000, "addis r3,0,-32768"},
    {0x8000310C, 0x3863FFFC, "addi r3,r3,-4"},
    {0x80003110, 0x80010014, "lwz r0,20(r1)"},
    {0x80003114, 0x8061FFF8, "lwz r3,-8(r1)"},
    {0x80003118, 0x9421FFE0, "stwu r1,-32(r1)"},
    {0x8000311C, 0x7C0802A6, "mfspr r0,8"},
    {0x80003120, 0x7C0803A6, "mtspr 8,r0"},
    {0x80003124, 0x7C6C42E6, "mftb r3,268"},
    {0x80003128, 0x4E800020, "bclr 20,lt,0"},
    {0x8000312C, 0x4E800421, "bcctrl 20,lt,0"},
    {0x80003130, 0x48000010, "b 0x80003140"},
    {0x80003134, 0x4BFFFFF1, "bl 0x80003124"},
    {0x80003138, 0x48000102, "ba 0x100"},
    {0x8000313C, 0x4182FFF0, "bc 12,eq,0x8000312c"},
    {0x80003140, 0x409E000C, "bc 4,4*cr7+eq,0x8000314c"},
    {0x80003144, 0x5483103A, "rlwinm r3,r4,2,0,29"},
    {0x80003148, 0x7C632214, "add r3,r3,r4"},
    {0x8000314C, 0x7C632615, "addo. r3,r3,r4"},
    {0x80003150, 0x7C032000, "cmp cr0,0,r3,r4"},
    {0x80003154, 0x2C030000, "cmpi cr0,0,r3,0"},
    {0x80003158, 0x2807FFFF, "cmpli cr0,0,r7,65535"},
    {0x8000315C, 0x4C063342, "crorc lt,4*cr1+eq,4*cr1+eq"},
    {0x80003160, 0x4C840000, "mcrf cr1,cr1"},
    {0x80003164, 0xFC20101E, "fctiwz f1,f2"},
    {0x80003168, 0xEC22182A, "fadds f1,f2,f3"},
    {0x8000316C, 0xFC2208FA, "fmadd f1,f2,f3,f1"},
    {0x80003170, 0xEC201830, "fres f1,f3,0"},
    {0x80003174, 0xFF80210C, "mtfsfi 7,2"},
    {0x80003178, 0xFDFE0D8E, "mtfsf 255,f1"},
    {0x8000317C, 0xFC20048F, "mffs. f1"},
    {0x80003180, 0xE0210008, "psq_l f1,8(r1),0,0"},
    {0x80003184, 0xF0A3FFF8, "psq_st f5,-8(r3),1,7"},
    {0x80003188, 0xE4C1C014, "psq_lu f6,20(r1),1,4"},
    {0x8000318C, 0x1062000C, "psq_lx f3,r2,r0,0,0"},
    {0x80003190, 0x1040208E, "psq_stx f2,r0,r4,0,1"},
    {0x80003194, 0x10821814, "ps_sum0 f4,f2,f0,f3"},
    {0x80003198, 0x102310FA, "ps_madd f1,f3,f3,f2"},
    {0x8000319C, 0x10642420, "ps_merge00 f3,f4,f4"},
    {0x800031A0, 0x10011040, "ps_cmpo0 cr0,f1,f2"},
    {0x800031A4, 0x100307EC, "dcbz_l r3,r0"},
    {0x800031A8, 0x7C6004AA, "lswi r3,0,32"},
    {0x800031AC, 0x44000002, "sc 0"},
    {0x800031B0, 0x7C0004AC, "sync 0"},
    {0x800031B4, 0x4C00012C, "isync"},
    {0x800031B8, 0x7C0006AC, "eieio"},
    {0x800031BC, 0x4C000064, "rfi"},
    {0x800031C0, 0x7C6FF120, "mtcrf 255,r3"},
    {0x800031C4, 0x7C64292D, "stwcx. r3,r4,r5"},
    {0x800031C8, 0x7C642828, "lwarx r3,r4,r5,0"},
    {0x800031CC, 0x7C002264, "tlbie r4,0"},
    {0x800031D0, 0x7C0018AC, "dcbf 0,r3,0"},
    {0x800031D4, 0x0C9F0000, "twi 4,r31,0"},
    {0x800031D8, 0x7FE00008, "tw 31,r0,r0"},
    {0x800031DC, 0x7C631670, "srawi r3,r3,2"},
    {0x800031E0, 0x7C640734, "extsh r4,r3"},
    {0x800031E4, 0x7C6003A6, "mtspr 0,r3"},
    {0x800031E8, 0xBBC1FFF8, "lmw r30,-8(r1)"},
    {0x800031EC, 0x7C8004A6, "mfsr r4,0"},
    {0x800031F0, 0x7C8401A4, "mtsr 4,r4"},
    {0x800031F4, 0x57E3063E, "rlwinm r3,r31,0,24,31"},
    {0x800031F8, 0x7D435378, "or r3,r10,r10"},
};

// Words that must not decode, and why.
struct Bad {
    uint32_t word;
    std::string_view why;
};
constexpr Bad kInvalid[] = {
    {0x00000000, "primary opcode 0"},
    {0x84630000, "lwzu r3,0(r3): base is the target"},
    {0x84600000, "lwzu r3,0(0): no base"},
    {0x94600000, "stwu r3,0(0): update with rA=0"},
    {0x40E00000, "bc with BO 0b00111: a z bit set"},
    {0x4E000420, "bcctr with BO 0b10000: decrements CTR"},
    {0x2C230000, "cmpi with L=1"},
    {0xFC20102C, "fsqrt: not on the 750CL"},
    {0xE4600000, "psq_lu with rA=0"},
    {0x7C641C2A, "lswx r3,r4,r3: rD = rB"},
    {0x7C83202F, "lwzx with the record bit set"},
    {0x7C632416, "mulhwu with bit 21 (OE) set"},
    {0x7C6304AA, "lswi r3,r3,32: rA among the registers it loads"},
    {0xBB9E0000, "lmw r28,0(r30): base among the loaded registers"},
    {0x44000003, "sc with bit 31 set"},
    {0x7C000265, "tlbie with the record bit set"},
    {0x7C4004AC, "sync with bit 9 set"},
    {0x7C0002E4, "tlbia: not on the 750CL"},
    {0x7C7C42E6, "mftb r3,284: only 268 and 269 name the time base"},
};

// One valid word per instruction: the opcode bits plus operand fields taken
// from a template chosen to satisfy every operand constraint (rD/BO/TO = 20,
// rA = 4, rB/NB = 5, frC = 6; mftb's TBR 268, the only numbers it takes being 268 and 269).
uint32_t canonical(const ppc::Spec& s) {
    constexpr uint32_t kTemplate = (20u << 21) | (4u << 16) | (5u << 11) | (6u << 6) | (7u << 1);
    uint32_t fields = 0;
    for (ppc::Opnd o : s.operands) fields |= ppc::field_mask(o);
    if (s.op == ppc::Op::mftb) return s.match | (20u << 21) | (12u << 16) | (8u << 11);
    return s.match | (kTemplate & fields & ~s.mask);
}

// ---------------------------------------------------------------- identify

// Where the tests of files put theirs: the system's temporary folder, or one very deep in others (main).
std::filesystem::path test_root;
std::filesystem::path temp_root() { return test_root.empty() ? std::filesystem::temp_directory_path() : test_root; }

// An extracted disc in a folder of its own, as Dolphin lays one out.
struct FakeDisc {
    std::filesystem::path dir;
    explicit FakeDisc(std::string_view name) {
        dir = temp_root() / std::format("qilin-identify-{}-{}", name, std::random_device{}());
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir / "sys");
        std::filesystem::create_directories(dir / "files");
        std::filesystem::create_directories(dir / "disc");
        write("sys/main.dol", SyntheticDol().bytes);
        std::vector<uint8_t> fst(16, 0);
        fst[0] = 1;
        put_be32(fst, 8, 1);
        write("sys/fst.bin", fst);
        header("sys/boot.bin", "SOMP01", 0, "Fixture");
        header("disc/header.bin", "SOMP01", 0, "Fixture");
    }
    ~FakeDisc() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    FakeDisc(const FakeDisc&) = delete;
    FakeDisc& operator=(const FakeDisc&) = delete;
    void write(const std::string& name, const std::vector<uint8_t>& bytes) const {
        std::ofstream(dir / native_path(name), std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    }
    void header(const std::string& name, std::string_view id, uint8_t revision, std::string_view title) const {
        std::vector<uint8_t> h(0x440, 0);
        std::copy(id.begin(), id.end(), h.begin());
        h[7] = revision;
        std::copy(title.begin(), title.end(), h.begin() + 0x20);
        write(name, h);
    }
};

void test_identify() {
    const std::string sha = sha256_hex(SyntheticDol().bytes);
    const std::string zeros(64, '0');
    const std::string title = "Fixture: Rhythm Paradise (Europe, Australia)";
    const KnownBuild ours[] = {{sha, "SOMP01", 0, title}};
    const KnownBuild other[] = {{zeros, "SOMP01", 0, title}, {sha, "SOME01", 0, "Fixture Fever (USA)"}};
    const KnownBuild none[] = {{zeros, "SOMP01", 0, title}};
    const std::string for_text = " This download is for " + title + ", disc SOMP01 revision 0.";
    FakeDisc disc("right");

    // The supported build.
    const Identity right = identify(disc.dir, "", ours);
    CHECK(right.ok && right.code == 0 && right.title == title && right.id == "SOMP01" && right.version == "0");
    CHECK(right.message == "This is " + title + ", disc SOMP01 revision 0: the right disc.");
    CHECK(identify(disc.dir, title, ours).code == 0);
    CHECK(identify(disc.dir, "No Such Build", ours).code == 2);
#if defined(_WIN32)
    {
        // Half a UTF-16 pair in a file's name (Windows allows it): the disc beside it is read, and the file itself answered for.
        FakeDisc beside("odd-name");
        const std::filesystem::path odd = beside.dir / std::filesystem::path(L"odd\xD83D.sav");
        std::ofstream(odd) << "x";
        CHECK(identify(beside.dir, "", ours).code == 0);
        CHECK(identify(odd, "", ours).code == 2);
        CHECK(!Dol::load(odd).has_value());
        std::error_code gone;
        std::filesystem::remove(odd, gone);
    }
#endif
    {
        FakeDisc reissue("reissue");
        reissue.header("disc/header.bin", "SOMP01", 99, "Fixture");
        const Identity alternate = identify(reissue.dir, "", ours);
        CHECK(alternate.ok && alternate.id == "SOMP01" && alternate.version == "99");
        CHECK(alternate.message.find("Its main.dol matches revision ") != std::string::npos);
    }
    CHECK(identify(disc.dir, "", known_builds()).code == 3);  // the real list: the fixture is no build of it
    // The real list: the USA release (the headline) and the Europe/Australia one, both under the downloads' name.
    CHECK(known_builds().size() == 2 && known_builds()[0].disc_id == "SOME01" && known_builds()[1].disc_id == "SOMP01" &&
          known_builds()[0].revision == 0 && known_builds()[1].revision == 0);
    CHECK(known_builds()[0].download == "Rhythm Heaven Fever" && known_builds()[1].download == "Rhythm Heaven Fever");

    // Another build this port knows.
    FakeDisc american("another-build");
    american.header("sys/boot.bin", "SOME01", 0, "Fixture Fever");
    american.header("disc/header.bin", "SOME01", 0, "Fixture Fever");
    const Identity usa = identify(american.dir, title, other);
    CHECK(!usa.ok && usa.code == 3 && usa.title == "Fixture Fever (USA)" && usa.id == "SOME01");
    CHECK(usa.message == "This is Fixture Fever (USA), disc SOME01 revision 0." + for_text);

    // The downloads' name takes every release under it; one release's title, that release alone.
    {
        const KnownBuild both[] = {{zeros, "SOME01", 0, "Fixture Fever (USA)", "Fixture Fever"}, {sha, "SOMP01", 0, title, "Fixture Fever"}};
        const std::string both_text =
            " This download is for Fixture Fever (USA), disc SOME01 revision 0 or " + title + ", disc SOMP01 revision 0.";
        const Identity pal = identify(disc.dir, "Fixture Fever", both);
        CHECK(pal.ok && pal.code == 0 && pal.id == "SOMP01" && pal.title == title);
        CHECK(identify(disc.dir, "", both).code == 0);
        CHECK(identify(disc.dir, title, both).code == 0);
        const Identity only_usa = identify(disc.dir, "Fixture Fever (USA)", both);
        CHECK(only_usa.code == 3 && only_usa.message == "This is " + title + ", disc SOMP01 revision 0. This download is for Fixture Fever (USA), disc SOME01 revision 0.");
        const KnownBuild usa_known[] = {{sha, "SOME01", 0, "Fixture Fever (USA)", "Fixture Fever"}, {zeros, "SOMP01", 0, title, "Fixture Fever"}};
        const Identity us = identify(american.dir, "Fixture Fever", usa_known);
        CHECK(us.ok && us.code == 0 && us.id == "SOME01" && us.message == "This is Fixture Fever (USA), disc SOME01 revision 0: the right disc.");
        // The USA disc's headers with a main.dol that is neither: its own revision's advice.
        const KnownBuild neither[] = {{zeros, "SOME01", 0, "Fixture Fever (USA)", "Fixture Fever"}, {zeros, "SOMP01", 0, title, "Fixture Fever"}};
        const Identity changed = identify(american.dir, "Fixture Fever", neither);
        CHECK(changed.code == 3 && changed.message.starts_with("This is disc SOME01, but its main.dol isn't revision 0's"));
        // Another region's disc (its main.dol none of these): both releases named.
        FakeDisc d("japan");
        d.header("sys/boot.bin", "SOMJ01", 0, "Fixture");
        d.header("disc/header.bin", "SOMJ01", 0, "Fixture");
        CHECK(identify(d.dir, "Fixture Fever", neither).message ==
              "This is the game's release for Japan (SOMJ01). There is no build of this project for it." + both_text);
    }

    // Unknown main.dols: named by what the disc's headers say.
    {
        FakeDisc d("revision");
        d.header("disc/header.bin", "SOMP01", 1, "Fixture");
        const Identity i = identify(d.dir, "", none);
        CHECK(!i.ok && i.code == 3 && i.title == "Fixture" && i.id == "SOMP01" && i.version == "1");
        CHECK(i.message == "This is " + title + ", disc SOMP01 revision 1. This download is for revision 0 of that disc.");
        std::filesystem::remove(d.dir / "disc" / "header.bin");  // no revision known
        const Identity j = identify(d.dir, "", none);
        CHECK(j.code == 3 && j.version.empty() && j.message.starts_with("This is disc SOMP01, but its main.dol isn't revision 0's (SHA-256 " + sha));
    }
    {
        const Identity i = identify(disc.dir, "", none);  // the right disc's headers, a changed main.dol
        CHECK(i.code == 3 && i.version == "0" && i.message.ends_with("If your disc is revision 0, extract it again."));
    }
    {
        FakeDisc d("region");
        d.header("sys/boot.bin", "SOME01", 0, "Fixture");
        d.header("disc/header.bin", "SOME01", 0, "Fixture");
        const Identity i = identify(d.dir, "", none);
        CHECK(i.code == 3 && i.id == "SOME01" && i.message == "This is the game's release for North America (SOME01). There is no build of this project for it." + for_text);
        d.header("sys/boot.bin", "SOMJ01", 0, "Fixture");
        CHECK(identify(d.dir, "", none).message == "This is the game's release for Japan (SOMJ01). There is no build of this project for it." + for_text);
        d.header("sys/boot.bin", "SOMQ01", 0, "Fixture");
        CHECK(identify(d.dir, "", none).message == "This is the game's release for another region (SOMQ01). There is no build of this project for it." + for_text);
    }
    {
        FakeDisc d("game");
        d.header("sys/boot.bin", "RSPP01", 0, "Wii Sports");
        const Identity i = identify(d.dir, "", none);
        CHECK(i.code == 3 && i.title == "Wii Sports" && i.id == "RSPP01" && i.message == "This is Wii Sports (RSPP01), another game." + for_text);
        std::filesystem::remove(d.dir / "sys" / "boot.bin");
        std::filesystem::remove(d.dir / "disc" / "header.bin");
        const Identity j = identify(d.dir, "", none);
        CHECK(j.code == 3 && j.title.empty() && j.message == "This folder's main.dol isn't a version this download knows (SHA-256 " + sha + ")." + for_text);
    }

    // Unreadable, or not the folder: exit 2, saying what to choose.
    // Its main.dol as the build steps name it (games.sh: {input}/sys/main.dol), whatever separates the folders in {input}.
    {
        const auto dol = Dol::load(native_path(utf8_path(disc.dir) + "/sys/main.dol"));
        CHECK(dol.has_value());
        if (!dol) std::println(stderr, "{}", dol.error());
    }
#if defined(_WIN32)
    // A file another program holds alone (a virus scanner, a download still running) is said to be that.
    {
        const FakeDisc d("held");
        d.header("held.iso", "SOMP01", 0, "Fixture");
        d.header("held.img", "SOMP01", 0, "Fixture");
        for (const char* name : {"held.iso", "held.img", "sys/main.dol", "sys/boot.bin"}) {
            const std::filesystem::path file = d.dir / native_path(name);
            std::FILE* held = _wfsopen(file.c_str(), L"rb", _SH_DENYRW);
            CHECK(held != nullptr);
            const Identity i = identify(std::string_view(name).starts_with("sys/") ? d.dir : file, "", ours);
            CHECK(i.code == 2 && i.message.starts_with("Can't read ") && i.message.contains("another program may have it open"));
            CHECK(qilin::saves::held_by_another(file));  // (as a save in use is told from a damaged one)
            if (held) std::fclose(held);
            CHECK(!qilin::saves::held_by_another(file));
        }
    }
#endif
    CHECK(identify(disc.dir / "missing", "", ours).code == 2);
    disc.write("two.bin", {9, 0});
    CHECK(identify(disc.dir / "two.bin", "", ours).code == 2);
    const Identity dol_alone = identify(disc.dir / "sys" / "main.dol", "", ours);
    CHECK(dol_alone.code == 2 && dol_alone.message.starts_with("This is main.dol on its own"));
    disc.write("game.WBFS", {1, 2, 3});
    CHECK(identify(disc.dir / "game.WBFS", "", ours).code == 2);
    CHECK(identify(disc.dir / "game.WBFS", "", ours).message.starts_with("This file ends before its disc header"));
    disc.write("game.WBFS", std::vector<uint8_t>(0x100, 0x41));
    CHECK(identify(disc.dir / "game.WBFS", "", ours).message.starts_with("This file isn't a Wii or GameCube disc image"));
    // An unfinished download or copy: empty, all zeros, or a format's own header with nothing after it.
    disc.write("empty.iso", {});
    const Identity empty = identify(disc.dir / "empty.iso", "", ours);
    CHECK(empty.code == 2 && empty.message.starts_with("This file is empty (0 bytes): the download or copy didn't finish."));
    disc.write("zeros.iso", std::vector<uint8_t>(0x10000, 0));
    CHECK(identify(disc.dir / "zeros.iso", "", ours).message.starts_with("This file ends before its disc header (or holds only zeros there)"));
    {
        std::vector<uint8_t> ciso(0x8000, 0);
        ciso[0] = 'C', ciso[1] = 'I', ciso[2] = 'S', ciso[3] = 'O', ciso[6] = 0x20, ciso[8] = 1;
        disc.write("cut.ciso", ciso);
        const Identity cut = identify(disc.dir / "cut.ciso", "", ours);
        CHECK(cut.code == 2 && cut.message.starts_with("This CISO image ends before its disc header") && cut.message.ends_with(for_text));
        std::vector<uint8_t> wbfs(0x200, 0);
        wbfs[0] = 'W', wbfs[1] = 'B', wbfs[2] = 'F', wbfs[3] = 'S', wbfs[8] = 9;
        disc.write("cut.wbfs", wbfs);
        CHECK(identify(disc.dir / "cut.wbfs", "", ours).message.starts_with("This WBFS image ends before its disc header"));
    }

    // A disc image: its plain disc header, in each format that keeps one (no decryption).
    {
        const auto header = [](std::string_view id, uint8_t revision) {
            std::vector<uint8_t> h(0x60, 0);
            std::copy(id.begin(), id.end(), h.begin());
            h[7] = revision;
            const std::string_view name = "FIXTURE";
            std::copy(name.begin(), name.end(), h.begin() + 0x20);
            h[0x18] = 0x5D, h[0x19] = 0x1C, h[0x1A] = 0x9E, h[0x1B] = 0xA3;  // a Wii disc
            return h;
        };
        const auto image = [&](std::string_view format, std::string_view id, uint8_t revision) {
            const std::vector<uint8_t> h = header(id, revision);
            std::vector<uint8_t> out;
            if (format == "iso") out = h;
            if (format == "wbfs") {
                out.assign(0x200, 0);
                out[0] = 'W', out[1] = 'B', out[2] = 'F', out[3] = 'S', out[8] = 9;  // 512-byte sectors
                out.insert(out.end(), h.begin(), h.end());
            }
            if (format == "rvz" || format == "wia") {
                out.assign(0x58, 0);
                const char* magic = format == "rvz" ? "RVZ" : "WIA";
                std::copy(magic, magic + 3, out.begin());
                out[3] = 1;
                out.insert(out.end(), h.begin(), h.end());
            }
            if (format == "ciso") {
                out.assign(0x8000, 0);
                out[0] = 'C', out[1] = 'I', out[2] = 'S', out[3] = 'O', out[6] = 0x20, out[8] = 1;  // 2 MiB blocks, the first stored
                out.insert(out.end(), h.begin(), h.end());
            }
            if (format == "gcz") {
                std::vector<uint8_t> padded = h;
                padded.resize(0x48000, 0);  // past the partition table (none)
                out = compressed::testing::write_gcz(padded, 0x4000);
            }
            out.resize(out.size() + 0x100, 0);
            return out;
        };
        for (const std::string_view format : {"iso", "wbfs", "rvz", "wia", "ciso", "gcz"}) {
            const std::string name = std::format("game.{}", format);
            std::string upper(format);
            for (char& c : upper) c = static_cast<char>(c - 'a' + 'A');
            disc.write(name, image(format, "SOMP01", 0));
            const Identity i = identify(disc.dir / name, "", ours);
            const std::string article = upper == "ISO" || upper == "RVZ" ? "an " : "a ";
            const std::string how = upper == "RVZ" || upper == "WIA" ? "It is read directly"
                                                                     : "Dolphin's disc tool unpacks it (fetched automatically)";
            CHECK(i.ok && i.code == 0 && i.id == "SOMP01" && i.version == "0" &&
                  i.message == "This is " + title + ", disc SOMP01 revision 0, " + article + upper +
                                   " image: the right disc. " + how + ", and its main.dol is checked then.");
        }
        // An NKit image is named as one, with the way back to a full ISO for a Wii disc.
        {
            std::vector<uint8_t> nkit = image("iso", "SOMP01", 0);
            if (nkit.size() < 0x400) nkit.resize(0x400, 0);
            std::memcpy(nkit.data() + 0x200, "NKIT", 4);
            disc.write("game.nkit.iso", nkit);
            const Identity n = identify(disc.dir / "game.nkit.iso", "", ours);
            CHECK(n.ok && n.code == 0 && n.message.contains("an NKit ISO image: the right disc") && n.message.contains("Recover tool"));
        }
        // A WIA or RVZ whose compression extract can't read: not "the right disc, read directly".
        {
            auto with_method = [&](std::string_view format, uint8_t method) {
                std::vector<uint8_t> out = image(format, "SOMP01", 0);
                out[0x4F] = method;
                return out;
            };
            disc.write("bz.wia", with_method("wia", 2));
            const Identity bz = identify(disc.dir / "bz.wia", "", ours);
            CHECK(bz.ok && bz.message.contains("It is read directly"));
            disc.write("bz.rvz", with_method("rvz", 2));
            CHECK(identify(disc.dir / "bz.rvz", "", ours).ok);
            disc.write("zstd.wia", with_method("wia", 5));  // Zstandard is RVZ's only
            CHECK(identify(disc.dir / "zstd.wia", "", ours).code == 2);
            disc.write("zstd.rvz", with_method("rvz", 5));
            CHECK(identify(disc.dir / "zstd.rvz", "", ours).ok);
            disc.write("lzma.wia", with_method("wia", 3));
            CHECK(identify(disc.dir / "lzma.wia", "", ours).ok);
        }
        disc.write("game.wbfs", image("wbfs", "SOMP01", 1));
        const Identity revision = identify(disc.dir / "game.wbfs", "", ours);
        CHECK(revision.ok && revision.version == "1" && revision.message.starts_with("This is " + title + ", disc SOMP01 revision 1") &&
              revision.message.ends_with("exactly matches the supported revision."));
        disc.write("game.rvz", image("rvz", "SOME01", 0));
        const Identity region = identify(disc.dir / "game.rvz", "", ours);
        CHECK(region.code == 3 && region.id == "SOME01" &&
              region.message == "This is the game's release for North America (SOME01), revision 0, an RVZ image. There is no build of this project for it." + for_text);
        disc.write("game.iso", image("iso", "RSPP01", 1));
        const Identity game = identify(disc.dir / "game.iso", "", ours);
        CHECK(game.code == 3 && game.title == "FIXTURE" && game.message == "This is FIXTURE (RSPP01), revision 1, an ISO image: another game." + for_text);
        // Another build this port knows (one game of several, wanted by --build).
        disc.write("game.iso", image("iso", "SOME01", 0));
        const Identity usa_image = identify(disc.dir / "game.iso", title, other);
        CHECK(usa_image.code == 3 && usa_image.title == "Fixture Fever (USA)" &&
              usa_image.message == "This is Fixture Fever (USA), disc SOME01 revision 0, an ISO image." + for_text);
        CHECK(identify(disc.dir / "game.iso", "Fixture Fever (USA)", other).code == 0);
        const KnownBuild both[] = {{zeros, "SOME01", 0, "Fixture Fever (USA)", "Fixture Fever"}, {zeros, "SOMP01", 0, title, "Fixture Fever"}};
        const Identity usa_any = identify(disc.dir / "game.iso", "Fixture Fever", both);
        CHECK(usa_any.ok && usa_any.code == 0 && usa_any.id == "SOME01" && usa_any.title == "Fixture Fever (USA)" &&
              usa_any.message == "This is Fixture Fever (USA), disc SOME01 revision 0, an ISO image: the right disc. Dolphin's disc tool "
                                 "unpacks it (fetched automatically), and its main.dol is checked then.");
        disc.write("game.iso", image("iso", "SOME01", 1));
        const Identity usa_revision = identify(disc.dir / "game.iso", "Fixture Fever", both);
        CHECK(usa_revision.ok && usa_revision.version == "1" &&
              usa_revision.message.starts_with("This is Fixture Fever (USA), disc SOME01 revision 1, an ISO image."));
        disc.write("game.iso", image("iso", "SOMK01", 0));
        CHECK(identify(disc.dir / "game.iso", "Fixture Fever", both).message ==
              "This is the game's release for Korea (SOMK01), revision 0, an ISO image. There is no build of this project for it. This "
              "download is for Fixture Fever (USA), disc SOME01 revision 0 or " + title + ", disc SOMP01 revision 0.");
        std::vector<uint8_t> broken_gcz(0x100, 0);
        broken_gcz[0] = 0x01, broken_gcz[1] = 0xC0, broken_gcz[2] = 0x0B, broken_gcz[3] = 0xB1;
        disc.write("game.gcz", broken_gcz);
        const Identity gcz = identify(disc.dir / "game.gcz", "", ours);
        CHECK(gcz.code == 2 && gcz.message.starts_with("This is a GCZ image whose disc header can't be read"));
    }
    const Identity sys = identify(disc.dir / "sys", "", ours);
    CHECK(sys.code == 2 && sys.message.starts_with("This is the disc's sys folder"));
    {
        FakeDisc d("partitions");
        std::filesystem::create_directories(d.dir / "DATA");
        std::filesystem::rename(d.dir / "sys", d.dir / "DATA" / "sys");
        const Identity i = identify(d.dir, "", ours);
        CHECK(i.code == 2 && i.message == "This folder holds the disc's partitions: choose the DATA folder inside it.");
        CHECK(identify(d.dir / "files", "", ours).message.starts_with("There's no sys/main.dol in this folder"));
    }
    {
        FakeDisc d("damaged");
        d.write("sys/main.dol", std::vector<uint8_t>(0x80, 0));
        const Identity i = identify(d.dir, "", ours);
        CHECK(i.code == 2 && i.message.starts_with("Can't read sys/main.dol in this folder: "));
    }
    {
        // Missing parts: the right main.dol, but no files (or fst.bin).
        FakeDisc d("partial");
        std::filesystem::remove_all(d.dir / "files");
        const Identity i = identify(d.dir, "", ours);
        CHECK(!i.ok && i.code == 2 && i.message.starts_with("This folder has the right main.dol but not the rest of the disc"));
        FakeDisc e("no-fst");
        std::filesystem::remove(e.dir / "sys" / "fst.bin");
        CHECK(identify(e.dir, "", ours).code == 2);
        e.write("sys/fst.bin", std::vector<uint8_t>(16, 0));
        const Identity malformed = identify(e.dir, "", ours);
        CHECK(malformed.code == 2 && malformed.message.contains("sys/fst.bin is incomplete or malformed"));
    }

    // The headers' reader, and the JSON: one object, the message escaped.
    const auto h = read_disc_header(disc.dir / "disc" / "header.bin");
    CHECK(h && h->id == "SOMP01" && h->revision == 0 && h->title == "Fixture");
    CHECK(!read_disc_header(disc.dir / "two.bin"));
    Identity quoted = right;
    quoted.message = "a \"quote\"\\ and\na line\x01";
    CHECK(to_json(quoted) == "{\"ok\": true, \"title\": \"" + title + "\", \"id\": \"SOMP01\", \"version\": \"0\", "
                             "\"message\": \"a \\\"quote\\\"\\\\ and\\na line\\u0001\"}\n");
    CHECK(to_json(Identity{}).starts_with("{\"ok\": false, "));
}

// What the program prints and its exit status, run with `args` (each quoted;
// these tests' paths hold no quotes). On Windows the command line is UTF-16
// all the way, so the program sees the names as they are, as the launcher
// starts it; qilin must read them back as UTF-8 (command_line.hpp).
std::pair<int, std::string> run_program(const std::filesystem::path& program, const std::vector<std::filesystem::path>& args) {
#ifdef _WIN32
    std::wstring line = L"\"\"" + program.wstring() + L"\"";
    for (const auto& a : args) line += L" \"" + a.wstring() + L"\"";
    line += L"\"";  // cmd /c takes off the outer quotes
    std::FILE* pipe = _wpopen(line.c_str(), L"rb");
#else
    std::string line = "'" + program.string() + "'";
    for (const auto& a : args) line += " '" + a.string() + "'";
    std::FILE* pipe = popen(line.c_str(), "r");
#endif
    if (!pipe) return {-1, {}};
    std::string out;
    char buffer[4096];
    for (size_t n; (n = std::fread(buffer, 1, sizeof buffer, pipe)) > 0;) out.append(buffer, n);
#ifdef _WIN32
    const int status = _pclose(pipe);
#else
    const int raw = pclose(pipe);
    const int status = WIFEXITED(raw) ? WEXITSTATUS(raw) : -1;
#endif
    return {status, out};
}

// `qilin identify` itself, the program the launcher runs, on a folder whose
// name is Japanese and accented: outside any one ANSI code page, so it fails
// on Windows if the arguments are read in that code page instead of UTF-8.
void test_identify_unicode(const std::filesystem::path& qilin) {
    FakeDisc disc("unicode");
    const std::filesystem::path named = disc.dir.parent_path() /
                                        std::filesystem::path(std::u8string(u8"qilin-リズム天国 Été ü-")) +=
                                        std::to_string(std::rand());
    std::filesystem::remove_all(named);
    std::filesystem::rename(disc.dir, named);
    disc.dir = named;  // removed with the fixture
    const std::u8string leaf = named.filename().u8string();
    const std::string leaf_utf8(leaf.begin(), leaf.end());

    // The folder found and read: the fixture's headers, a main.dol that isn't
    // the supported build's (exit 3, not 2).
    const auto [code, out] = run_program(qilin, {"identify", named, "--json"});
    CHECK(code == 3);
    CHECK(out.starts_with("{\"ok\": false, \"title\": \"Fixture\", \"id\": \"SOMP01\", \"version\": \"0\", "));
    CHECK(out.find("This is disc SOMP01, but its main.dol isn't revision 0's") != std::string::npos);
    // A path that doesn't exist: named back in UTF-8, exactly.
    const auto [missing_code, missing] = run_program(qilin, {"identify", named / "missing", "--json"});
    CHECK(missing_code == 2 && missing.find(leaf_utf8) != std::string::npos);
    if (failures) std::println(stderr, "qilin identify printed: {}{}", out, missing);

    // The command line's own checks. --help: the usage, on standard output, exit 0.
    const auto [help_code, help] = run_program(qilin, {"--help"});
    CHECK(help_code == 0 && help.contains("usage:") && help.contains("qilin identify <disc image or extracted folder>"));
    // An output naming the input: refused, main.dol left as it was.
    const std::filesystem::path dol = named / "sys" / "main.dol";
    const auto bytes_of = [](const std::filesystem::path& p) {
        std::ifstream f(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    };
    const std::string before = bytes_of(dol);
    CHECK(run_program(qilin, {"info", dol, "--json", dol}).first == 1 && bytes_of(dol) == before);
    CHECK(run_program(qilin, {"insns", dol, "-o", dol}).first == 1 && bytes_of(dol) == before);
    CHECK(run_program(qilin, {"cfg", dol, "--json", dol}).first == 1 && bytes_of(dol) == before);
    // lift --out naming a file: an error, not an internal one (exit 1 either way; the file kept).
    CHECK(run_program(qilin, {"lift", dol, "--out", dol}).first == 1 && bytes_of(dol) == before);
    // identify --build with nothing after it: says what it needs, in the JSON.
    const auto [build_code, build_out] = run_program(qilin, {"identify", named, "--json", "--build"});
    CHECK(build_code == 2 && build_out.contains("--build needs the title of a build"));
    // extract --out with nothing after it.
    CHECK(run_program(qilin, {"extract", dol, "--out"}).first == 2);
#ifdef _WIN32
    // A name with a lone UTF-16 surrogate (NTFS allows one): not found, said so (exit 2), where
    // reading the command line threw before main and the program died with no message.
    {
        const std::filesystem::path lone = named / std::wstring(L"lone-\xD800-name");
        const auto [lone_code, lone_out] = run_program(qilin, {"identify", lone, "--json"});
        CHECK(lone_code == 2 && lone_out.starts_with("{\"ok\": false"));
    }
#endif
    // --only and --range together: refused.
    CHECK(run_program(qilin, {"lift", dol, "--out", named / "lifted", "--only", "0x80003100", "--range", "0x80003100-0x80003200"}).first == 1 &&
          !std::filesystem::exists(named / "lifted"));
}

// ---------------------------------------------------------------- symbols

void test_symbols() {
    using symbols::Opcode;
    // difflib's opcodes, as Python's SequenceMatcher(None, a, b, autojunk=False).get_opcodes() gives them.
    auto ops = [](std::vector<uint32_t> a, std::vector<uint32_t> b) { return symbols::opcodes(a, b); };
    CHECK((ops({1, 2, 3, 4, 5}, {1, 2, 3, 4, 5}) == std::vector<Opcode>{{'e', 0, 5, 0, 5}}));
    CHECK((ops({8, 8, 8, 16, 4, 12}, {8, 8, 16, 8, 4, 4, 8}) ==
          (std::vector<Opcode>{{'d', 0, 1, 0, 0}, {'e', 1, 4, 0, 3}, {'i', 4, 4, 3, 4}, {'e', 4, 5, 4, 5}, {'r', 5, 6, 5, 7}})));
    CHECK((ops({1, 2, 3, 9, 9, 4, 5, 6}, {1, 2, 3, 7, 4, 5, 6}) ==
          (std::vector<Opcode>{{'e', 0, 3, 0, 3}, {'r', 3, 5, 3, 4}, {'e', 5, 8, 4, 7}})));
    CHECK((ops({}, {3, 4}) == std::vector<Opcode>{{'i', 0, 0, 0, 2}}));
    CHECK((ops({5, 5, 5}, {}) == std::vector<Opcode>{{'d', 0, 3, 0, 0}}));
    CHECK((ops({7, 1, 7, 1, 7}, {1, 7, 1, 7, 1}) == (std::vector<Opcode>{{'i', 0, 0, 0, 1}, {'e', 0, 4, 1, 5}, {'d', 4, 5, 5, 5}})));
    CHECK((ops({12, 8, 16, 4, 4, 20, 4, 12, 20, 4, 20, 8, 4, 4, 16, 16, 4, 8, 4, 20, 16, 4, 20, 4, 8, 20, 4, 20, 20, 16, 4, 8, 4, 20, 8, 12, 16, 8, 20, 4},
              {12, 8, 16, 4, 4, 20, 4, 20, 8, 4, 24, 8, 4, 16, 16, 4, 8, 4, 20, 16, 99, 20, 4, 8, 20, 4, 20, 20, 16, 4, 12, 20, 8, 12, 16, 8, 20, 4}) ==
          (std::vector<Opcode>{{'e', 0, 7, 0, 7}, {'d', 7, 10, 7, 7}, {'e', 10, 13, 7, 10}, {'i', 13, 13, 10, 12}, {'e', 13, 21, 12, 20},
                               {'r', 21, 22, 20, 21}, {'e', 22, 31, 21, 30}, {'r', 31, 33, 30, 31}, {'e', 33, 40, 31, 38}})));

    // The decomp's files, read as port_symbols.py reads them.
    const auto dir = std::filesystem::temp_directory_path() / std::format("qilin-symbols-{}", std::random_device{}());
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "symbols.txt", std::ios::binary)
        << "B = .init:0x80004008; // type:function size:0x8 scope:global\r\n"
           "A = .init:0x80004000; // type:function size:0x8 scope:local\n"
           "Data = .data:0x80005000; // type:object size:0x10\n"
           "Label = .init:0x80004010; // type:label scope:global\n"
           "PPCMfmsr = .init:0x80004010; // type:function size:0x8\n"
           "E = .init:0x80004018; // type:function size:0xC\n";
    std::ofstream(dir / "splits.txt", std::ios::binary) << "Sections:\n\t.init       type:code align:4\n\nrevolution/base/PPCArch.c:\n"
                                                           "\t.init       start:0x80004000 end:0x80004018\n\t.data       start:0x80005000 end:0x80005010\n";
    const auto us = symbols::load_decomp(dir);
    std::filesystem::remove_all(dir);
    CHECK(us && us->size() == 4);
    if (!us || us->size() != 4) return;
    CHECK((*us)[0].name == "A" && (*us)[1].name == "B" && (*us)[2].name == "PPCMfmsr" && (*us)[3].name == "E");
    CHECK((*us)[0].unit == "revolution/base/PPCArch.c" && (*us)[3].unit == "(unsplit)" && (*us)[3].size == 0xC);
    CHECK(!symbols::load_decomp(dir));  // gone: an error, not an empty list

    // The port: A and B one to one, PPCMfmsr moved to the function whose
    // code is `mfmsr r3; blr`, E split in two.
    SyntheticDol s;
    put_be32(s.bytes, 0x124, 0x7C6000A6);  // 0x80003124: mfmsr r3
    put_be32(s.bytes, 0x128, 0x4E800020);  //             blr
    const auto dol = Dol::parse(s.bytes);
    CHECK(dol.has_value());
    if (!dol) return;
    const std::vector<symbols::PalFunction> pal = {{".init", 0x80003100, 8}, {".init", 0x80003108, 8}, {".init", 0x80003110, 8},
                                                   {".init", 0x80003118, 4}, {".init", 0x8000311C, 8}, {".init", 0x80003124, 8}};
    // US sizes 8 8 8 12 against PAL 8 8 8 4 8 8: A, B, PPCMfmsr anchored at
    // the first three; E (12) is 4 + 8; PPCMfmsr moves to the last.
    const auto ported = symbols::port(*dol, pal, *us);
    CHECK(ported.has_value());
    if (!ported) return;
    CHECK(ported->list == "A = .init:0x80003100; // size:0x8 us:0x80004000 match:anchored unit:revolution/base/PPCArch.c\n"
                          "B = .init:0x80003108; // size:0x8 us:0x80004008 match:anchored unit:revolution/base/PPCArch.c\n"
                          "PPCMfmsr = .init:0x80003124; // size:0x8 us:0x80004010 match:signature unit:revolution/base/PPCArch.c\n"
                          "E = .init:0x80003118; // size:0x4 us:0x80004018 match:split unit:(unsplit)\n"
                          "E.part2 = .init:0x8000311C; // size:0x8 us:0x80004018 match:split unit:(unsplit)\n");
    CHECK(std::ranges::find(ported->summary, "moved by its code: PPCMfmsr 80003110 -> 80003124") != ported->summary.end());
    // A name whose code is nowhere near: stop rather than guess.
    put_be32(s.bytes, 0x124, 0x60000000);
    CHECK(!symbols::port(*Dol::parse(s.bytes), pal, *us).has_value());
}

void test_decoder() {
    for (const Case& c : kCases) {
        const ppc::Insn in = ppc::decode(c.word);
        const std::string text = ppc::disasm(in, c.pc);
        if (text != c.text) std::println(stderr, "  {:08x}: got '{}', want '{}'", c.word, text, c.text);
        CHECK(text == c.text);
    }
    for (const Bad& b : kInvalid) {
        const bool invalid = !ppc::decode(b.word).valid();
        if (!invalid) std::println(stderr, "  {:08x} decoded as {} ({})", b.word, ppc::disasm(ppc::decode(b.word), 0), b.why);
        CHECK(invalid);
    }

    // Every instruction decodes from its canonical word, and setting any one
    // bit it doesn't define (a reserved bit) makes the word invalid.
    CHECK(ppc::specs().size() == static_cast<size_t>(ppc::Op::count_) - 1);
    size_t checked = 0;
    for (const ppc::Spec& s : ppc::specs()) {
        const uint32_t word = canonical(s);
        const ppc::Insn in = ppc::decode(word);
        if (in.op != s.op) std::println(stderr, "  {}: canonical word {:08x} decodes as {}", s.name, word, ppc::spec(in.op).name);
        CHECK(in.op == s.op);
        CHECK(ppc::spec(s.op).name == s.name);
        uint32_t defined = s.mask;
        for (ppc::Opnd o : s.operands) defined |= ppc::field_mask(o);
        if (s.flags & (ppc::kRc | ppc::kLk)) defined |= 1;
        if (s.flags & ppc::kOe) defined |= 0x400;
        if (s.flags & ppc::kAa) defined |= 2;
        for (unsigned bit = 0; bit < 32; ++bit) {
            if (defined & (1u << bit)) continue;
            const ppc::Insn flipped = ppc::decode(word ^ (1u << bit));
            if (flipped.valid())
                std::println(stderr, "  {}: reserved bit {} set still decodes ({:08x} -> {})", s.name, bit,
                             word ^ (1u << bit), ppc::disasm(flipped, 0));
            CHECK(!flipped.valid());
        }
        ++checked;
    }
    CHECK(checked == 222);  // the 750CL's instructions, paired singles included

    // Fields and suffixes.
    CHECK(ppc::decode(0x3863FFFC).simm() == -4);
    CHECK(ppc::decode(0x4BFFFFF1).branch_target(0x80003134) == 0x80003124);
    CHECK(ppc::decode(0x4BFFFFF3).branch_target(0x80003134) == 0xFFFFFFF0);  // bla -16
    CHECK(ppc::decode(0x4182FFF0).branch_target(0x8000313C) == 0x8000312C);
    CHECK(ppc::decode(0xF0A3FFF8).psq_d() == -8);
    CHECK(ppc::decode(0xF0A3FFF8).psq_w() == 1 && ppc::decode(0xF0A3FFF8).psq_i() == 7);
    CHECK(ppc::decode(0x1040208E).psqx_w() == 0 && ppc::decode(0x1040208E).psqx_i() == 1);
    CHECK(ppc::decode(0x7C6C42E6).spr() == 268);
    CHECK(ppc::mnemonic(ppc::decode(0x4BFFFFF3)) == "bla");
    CHECK(ppc::mnemonic(ppc::decode(0x7C632615)) == "addo.");
    CHECK(ppc::mnemonic(ppc::decode(0x4E800421)) == "bcctrl");
    CHECK(ppc::spec(ppc::Op::psq_l).flags & ppc::kPaired);
    CHECK(ppc::spec(ppc::Op::mtmsr).flags & ppc::kPrivileged);
    CHECK(ppc::spec(ppc::Op::bc).flags & ppc::kBranch);
    CHECK(ppc::disasm(ppc::decode(0), 0) == ".long 0x0");
}

// ---------------------------------------------------------------- CFG

// A synthetic program with one function for each way a function is found,
// a CodeWarrior switch, a register-save chain, the get-PC idiom, an indirect
// tail call, padding and dead code. text0 0x80003100-0x80003300, data0 0x80005000.
struct Program {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(0x400, 0);
    static constexpr uint32_t kText = 0x80003100, kData = 0x80005000;

    void word(uint32_t a, uint32_t w) {
        put_be32(bytes, a >= kData ? 0x300 + (a - kData) : 0x100 + (a - kText), w);
    }
    static uint32_t b(uint32_t pc, uint32_t to, bool link = false) {
        return 0x48000000u | ((to - pc) & 0x03FFFFFCu) | (link ? 1u : 0u);
    }
    static uint32_t bc(uint32_t pc, unsigned bo, unsigned bi, uint32_t to) {
        return (16u << 26) | (bo << 21) | (bi << 16) | ((to - pc) & 0xFFFCu);
    }
    static uint32_t li(unsigned rd, int16_t v) { return (14u << 26) | (rd << 21) | static_cast<uint16_t>(v); }

    Program() {
        put_be32(bytes, 0x00, 0x100);  // text0
        put_be32(bytes, 0x48, kText);
        put_be32(bytes, 0x90, 0x200);
        put_be32(bytes, 0x1C, 0x300);  // data0
        put_be32(bytes, 0x64, kData);
        put_be32(bytes, 0xAC, 0x100);
        put_be32(bytes, 0xE0, kText);  // entry

        // 80003100 entry: calls, a lis/addi pointer, then a tail call.
        word(0x80003100, 0x9421FFF0);                     // stwu r1,-16(r1)
        word(0x80003104, b(0x80003104, 0x80003140, true)); // bl switch
        word(0x80003108, b(0x80003108, 0x80003180, true)); // bl save chain, first entry
        word(0x8000310C, b(0x8000310C, 0x80003184, true)); // bl save chain, second entry
        word(0x80003110, b(0x80003110, 0x800031A0, true)); // bl get-PC user
        word(0x80003114, 0x3C608000);                     // lis r3,0x8000
        word(0x80003118, 0x386331D0);                     // addi r3,r3,0x31D0: thread entry
        word(0x8000311C, 0x38210010);                     // addi r1,r1,16
        word(0x80003120, b(0x80003120, 0x800031C0));      // b: tail call
        // 80003140 switch (r3) with cases 0, 1, 2 and a default.
        word(0x80003140, 0x28030002);                     // cmplwi r3,2
        word(0x80003144, bc(0x80003144, 12, 1, 0x80003170)); // bgt default
        word(0x80003148, 0x3C808000);                     // lis r4,0x8000
        word(0x8000314C, 0x5460103A);                     // slwi r0,r3,2
        word(0x80003150, 0x38845000);                     // addi r4,r4,0x5000
        word(0x80003154, 0x7C04002E);                     // lwzx r0,r4,r0
        word(0x80003158, 0x7C0903A6);                     // mtctr r0
        word(0x8000315C, 0x4E800420);                     // bctr
        word(0x80003160, li(3, 0));
        word(0x80003164, 0x4E800020);
        word(0x80003168, li(3, 1));
        word(0x8000316C, 0x4E800020);
        word(0x80003170, li(3, -1));                      // default
        word(0x80003174, 0x4E800020);
        word(0x80003178, li(3, 2));                       // case 2, after the default
        word(0x8000317C, 0x4E800020);
        // 80003180 register-save chain: two entry points, the first falls into the second.
        word(0x80003180, 0x91CBFFF8);                     // stw r14,-8(r11)
        word(0x80003184, 0x91EBFFFC);                     // stw r15,-4(r11)
        word(0x80003188, 0x4E800020);
        // 800031A0 reads the PC: bl to the next instruction is not a call.
        word(0x800031A0, b(0x800031A0, 0x800031A4, true));
        word(0x800031A4, 0x7C6802A6);                     // mflr r3
        word(0x800031A8, 0x4E800020);
        word(0x800031C0, li(3, 5));                       // reached only by the tail call
        word(0x800031C4, 0x4E800020);
        word(0x800031D0, li(3, 6));                       // reached only through lis/addi
        word(0x800031D4, 0x4E800020);
        word(0x800031E0, li(3, 7));                       // reached only through a vtable in data
        word(0x800031E4, b(0x800031E4, 0x800031EC));
        word(0x800031E8, li(3, 9));                       // dead: nothing reaches it
        word(0x800031EC, 0x4E800020);
        word(0x80003200, li(3, 8));                       // referenced by nothing: a gap
        word(0x80003204, 0x4E800020);
        word(0x80003210, 0x81830000);                     // lwz r12,0(r3)
        word(0x80003214, 0x7D8903A6);                     // mtctr r12
        word(0x80003218, 0x4E800420);                     // bctr: an indirect tail call
        // 80003220 tail-calls a function that sets up a frame inside its own
        // bound, leaving its blr unreachable after the tail call.
        word(0x80003220, li(3, 1));
        word(0x80003224, b(0x80003224, 0x8000322C));
        word(0x80003228, 0x4E800020);                     // leftover blr: dead
        word(0x8000322C, 0x9421FFF0);                     // stwu r1,-16(r1): a function
        word(0x80003230, 0x38210010);
        word(0x80003234, 0x4E800020);
        // 80003240 ends with a call through bctr; its epilogue stays behind.
        word(0x80003240, 0x9421FFF0);
        word(0x80003244, 0x7C6903A6);                     // mtctr r3
        word(0x80003248, 0x4E800420);                     // bctr
        word(0x8000324C, 0x38210010);                     // leftover epilogue: dead
        word(0x80003250, 0x4E800020);

        word(0x80005000, 0x80003160);                     // the switch's table
        word(0x80005004, 0x80003168);
        word(0x80005008, 0x80003178);
        word(0x8000500C, 0x800031E0);                     // a vtable
        word(0x80005010, 0x80003210);
        word(0x80005014, 0x80003220);
        word(0x80005018, 0x80003240);
    }
};

void test_cfg_ori_table_address() {
    Program p;
    for (uint32_t a = 0x80003100; a < 0x80003260; a += 4)
        p.word(a, 0x60000000);  // space the pool setup far enough to use constant-register analysis
    p.word(0x80003100, 0x3FE08000);  // lis r31,0x8000
    p.word(0x80003104, 0x63FF5040);  // ori r31,r31,0x5040
    p.word(0x80003260, 0x28030001);  // cmplwi r3,1
    p.word(0x80003264, Program::bc(0x80003264, 12, 1, 0x80003284));  // bgt default
    p.word(0x80003268, 0x5460103A);  // slwi r0,r3,2
    p.word(0x8000326C, 0x63E40040);  // ori r4,r31,0x0040, a bit already set in the base
    p.word(0x80003270, 0x7C04002E);  // lwzx r0,r4,r0
    p.word(0x80003274, 0x7C0903A6);  // mtctr r0
    p.word(0x80003278, 0x4E800420);  // bctr
    p.word(0x8000327C, Program::li(3, 0));
    p.word(0x80003280, 0x4E800020);
    p.word(0x80003284, 0x4E800020);
    p.word(0x80003288, Program::li(3, 1));
    p.word(0x8000328C, 0x4E800020);
    p.word(0x80005040, 0x8000327C);
    p.word(0x80005044, 0x80003288);
    const auto dol = Dol::parse(p.bytes);
    CHECK(dol.has_value());
    if (!dol) return;
    Cfg cfg(*dol);
    cfg.run();
    const auto& fs = cfg.functions();
    const auto f = fs.find(0x80003100);
    CHECK(f != fs.end() && f->second.jtabs.size() == 1 && f->second.jtabs[0].proven &&
          f->second.jtabs[0].table == 0x80005040);
}

void test_cfg() {
    const Program p;
    auto dol = Dol::parse(p.bytes);
    CHECK(dol.has_value());
    if (!dol) return;
    Cfg cfg(*dol);
    cfg.run();
    const auto& fs = cfg.functions();
    const std::vector<std::pair<uint32_t, Origin>> expected = {
        {0x80003100, Origin::Entry},   {0x80003140, Origin::Call},    {0x80003180, Origin::Call},
        {0x80003184, Origin::Call},    {0x800031A0, Origin::Call},    {0x800031C0, Origin::TailCall},
        {0x800031D0, Origin::ImmPtr},  {0x800031E0, Origin::DataPtr}, {0x80003200, Origin::Gap},
        {0x80003210, Origin::DataPtr}, {0x80003220, Origin::DataPtr}, {0x8000322C, Origin::TailCall},
        {0x80003240, Origin::DataPtr},
    };
    CHECK(fs.size() == expected.size());
    for (const auto& [start, origin] : expected) {
        auto it = fs.find(start);
        if (it == fs.end() || it->second.origin != origin)
            std::println(stderr, "  function {:08x}: {}", start, it == fs.end() ? "missing" : origin_name(it->second.origin));
        CHECK(it != fs.end() && it->second.origin == origin);
    }
    if (fs.size() != expected.size()) return;

    const Function& entry = fs.at(0x80003100);
    CHECK(entry.calls == (std::set<uint32_t>{0x80003140, 0x80003180, 0x80003184, 0x800031A0}));
    CHECK(entry.tails == (std::set<uint32_t>{0x800031C0}));
    CHECK(entry.insns.size() == 9);
    const Function& sw = fs.at(0x80003140);
    CHECK(sw.jtabs.size() == 1);
    if (sw.jtabs.size() == 1) {
        CHECK(sw.jtabs[0].proven);
        CHECK(sw.jtabs[0].table == 0x80005000);
        CHECK(sw.jtabs[0].entries == (std::vector<uint32_t>{0x80003160, 0x80003168, 0x80003178}));
    }
    CHECK(sw.insns.size() == 16);
    CHECK(sw.leaders.contains(0x80003178) && sw.leaders.contains(0x80003170));
    CHECK(fs.at(0x80003180).falls_into == 0x80003184 && fs.at(0x80003180).insns.size() == 1);
    CHECK(fs.at(0x800031A0).calls.empty() && fs.at(0x800031A0).insns.size() == 3);
    CHECK(fs.at(0x800031E0).insns.size() == 3);
    CHECK(fs.at(0x80003210).itails == (std::vector<uint32_t>{0x80003218}));
    CHECK(fs.at(0x80003220).tails == (std::set<uint32_t>{0x8000322C}) && fs.at(0x80003220).insns.size() == 2);
    CHECK(fs.at(0x80003240).itails == (std::vector<uint32_t>{0x80003248}));
    CHECK(cfg.suspects().empty());
    CHECK(cfg.rejected().empty());

    const auto cov = cfg.coverage();
    CHECK(cov.size() == 1);
    if (cov.size() == 1) {
        CHECK(cov[0].code == 51);
        CHECK(cov[0].dead == 4);  // 800031E8, the leftover blr at 80003228, the epilogue at 8000324C
        CHECK(cov[0].unknown == 0);
        CHECK(cov[0].padding == 128 - 55);
    }
    CHECK(cfg.to_json().contains("\"falls_into\": \"0x80003184\""));
    CHECK(percent(1, 3, 2) == "33.33%" && percent(2, 3, 0) == "67%" && percent(0, 0, 1) == "n/a");

    // Weak evidence that reaches an invalid word is rejected: a data pointer
    // to a clean boundary whose code runs into a reserved encoding.
    Program q;
    q.word(0x80003260, Program::li(3, 1));
    q.word(0x80003264, 0x7C83202F);  // lwzx with the record bit: invalid
    q.word(0x80005020, 0x80003260);
    auto dol2 = Dol::parse(q.bytes);
    CHECK(dol2.has_value());
    if (!dol2) return;
    Cfg cfg2(*dol2);
    cfg2.run();
    CHECK(!cfg2.functions().contains(0x80003260));
    CHECK(cfg2.rejected() == (std::vector<uint32_t>{0x80003260}));
    CHECK(cfg2.coverage()[0].unknown == 2);
}

// CodeWarrior can hoist a callback's lis out of the loop that builds the
// pointer: the addi's base is then the register's one constant value (Wii
// Play's fix).
void test_cfg_loop_callback() {
    Program p;
    put_be32(p.bytes, 0xE0, 0x80003260);                           // entry
    p.word(0x80003260, 0x3FC08000);                                // lis r30,0x8000
    p.word(0x80003264, Program::b(0x80003264, 0x80003180, true));  // bl preserves r30
    p.word(0x80003268, Program::b(0x80003268, 0x80003270));        // b to loop
    p.word(0x8000326C, 0x60000000);                                // nop
    p.word(0x80003270, 0x389E327C);                                // addi r4,r30,0x327C
    p.word(0x80003274, Program::bc(0x80003274, 4, 2, 0x80003270));  // bne loop
    p.word(0x80003278, 0x4E800020);                                // blr
    p.word(0x8000327C, 0x4E800020);                                // empty callback

    auto dol = Dol::parse(p.bytes);
    CHECK(dol.has_value());
    if (!dol) return;
    Cfg cfg(*dol);
    cfg.run();
    const auto& functions = cfg.functions();
    const auto callback = functions.find(0x8000327C);
    CHECK(callback != functions.end() && callback->second.origin == Origin::ImmPtr);
}

// A switch whose bound check CodeWarrior scheduled far above the bctr (35
// instructions, as in Wii Sports' 802FD318, among floating-point stores):
// the table is still proven.
void test_cfg_far_bound_check() {
    Program p;
    put_be32(p.bytes, 0xE0, 0x80003260);  // entry
    p.word(0x80003260, 0x28030001);       // cmplwi r3,1
    for (uint32_t a = 0x80003264; a < 0x800032D4; a += 4) p.word(a, 0x90810008);  // stw r4,8(r1)
    p.word(0x800032D4, Program::bc(0x800032D4, 12, 1, 0x800032F4));  // bgt default
    p.word(0x800032D8, 0x3C808000);  // lis r4,0x8000
    p.word(0x800032DC, 0x5460103A);  // slwi r0,r3,2
    p.word(0x800032E0, 0x38845040);  // addi r4,r4,0x5040
    p.word(0x800032E4, 0x7C04002E);  // lwzx r0,r4,r0
    p.word(0x800032E8, 0x7C0903A6);  // mtctr r0
    p.word(0x800032EC, 0x4E800420);  // bctr
    p.word(0x800032F0, Program::li(3, 0));
    p.word(0x800032F4, 0x4E800020);  // blr
    p.word(0x800032F8, Program::li(3, 1));
    p.word(0x800032FC, 0x4E800020);  // blr
    p.word(0x80005040, 0x800032F0);
    p.word(0x80005044, 0x800032F8);

    auto dol = Dol::parse(p.bytes);
    CHECK(dol.has_value());
    if (!dol) return;
    Cfg cfg(*dol);
    cfg.run();
    const auto f = cfg.functions().find(0x80003260);
    CHECK(f != cfg.functions().end());
    if (f == cfg.functions().end()) return;
    CHECK(f->second.jtabs.size() == 1);
    if (f->second.jtabs.size() != 1) return;
    CHECK(f->second.jtabs[0].proven);
    CHECK(f->second.jtabs[0].entries == (std::vector<uint32_t>{0x800032F0, 0x800032F8}));
}

// A switch whose shift CodeWarrior scheduled above its bound check, one whose
// bound check's CR field is rewritten before the branch (not proven), one on
// a nibble (clrlslwi: the mask bounds it), and nop padding between functions.
namespace {
const Function* cfg_function(const Cfg& cfg, uint32_t a) {
    const auto it = cfg.functions().find(a);
    return it == cfg.functions().end() ? nullptr : &it->second;
}
}  // namespace

void test_cfg_table_bounds() {
    {  // slwi, then cmplwi and bgt
        Program p;
        put_be32(p.bytes, 0xE0, 0x80003260);
        p.word(0x80003260, 0x5460103A);  // slwi r0,r3,2
        p.word(0x80003264, 0x28030001);  // cmplwi r3,1
        p.word(0x80003268, 0x3C808000);  // lis r4,0x8000
        p.word(0x8000326C, Program::bc(0x8000326C, 12, 1, 0x8000328C));  // bgt default
        p.word(0x80003270, 0x38845040);  // addi r4,r4,0x5040
        p.word(0x80003274, 0x7C04002E);  // lwzx r0,r4,r0
        p.word(0x80003278, 0x7C0903A6);  // mtctr r0
        p.word(0x8000327C, 0x4E800420);  // bctr
        p.word(0x80003280, Program::li(3, 0));
        p.word(0x80003284, 0x4E800020);
        p.word(0x80003288, Program::li(3, 1));
        p.word(0x8000328C, 0x4E800020);
        p.word(0x80005040, 0x80003280);
        p.word(0x80005044, 0x80003288);
        p.word(0x80005048, 0x80003284);  // past the bound: not an entry
        const auto dol = Dol::parse(p.bytes);
        CHECK(dol.has_value());
        if (!dol) return;
        Cfg cfg(*dol);
        cfg.run();
        const Function* f = cfg_function(cfg, 0x80003260);
        CHECK(f && f->jtabs.size() == 1 && f->jtabs[0].proven && f->jtabs[0].entries.size() == 2);
    }
    {  // lwzx r0,r0,r4 with the index in its rA slot (r5) and the table in rB
        Program p;
        put_be32(p.bytes, 0xE0, 0x80003260);
        p.word(0x80003260, 0x5465103A);  // slwi r5,r3,2
        p.word(0x80003264, 0x28030001);  // cmplwi r3,1
        p.word(0x80003268, 0x3C808000);  // lis r4,0x8000
        p.word(0x8000326C, Program::bc(0x8000326C, 12, 1, 0x8000328C));  // bgt default
        p.word(0x80003270, 0x38845040);  // addi r4,r4,0x5040
        p.word(0x80003274, 0x7C05202E);  // lwzx r0,r5,r4
        p.word(0x80003278, 0x7C0903A6);  // mtctr r0
        p.word(0x8000327C, 0x4E800420);  // bctr
        p.word(0x80003280, Program::li(3, 0));
        p.word(0x80003284, 0x4E800020);
        p.word(0x80003288, Program::li(3, 1));
        p.word(0x8000328C, 0x4E800020);
        p.word(0x80005040, 0x80003280);
        p.word(0x80005044, 0x80003288);
        const auto dol = Dol::parse(p.bytes);
        CHECK(dol.has_value());
        if (!dol) return;
        Cfg cfg(*dol);
        cfg.run();
        const Function* f = cfg_function(cfg, 0x80003260);
        CHECK(f && f->jtabs.size() == 1 && f->jtabs[0].proven && f->jtabs[0].entries.size() == 2);
    }
    {  // cmplwi r3,1; cmpwi r5,0; bgt: the branch tests r5's compare
        Program p;
        put_be32(p.bytes, 0xE0, 0x80003260);
        p.word(0x80003260, 0x28030001);  // cmplwi r3,1
        p.word(0x80003264, 0x2C050000);  // cmpwi r5,0
        p.word(0x80003268, Program::bc(0x80003268, 12, 1, 0x8000328C));  // bgt
        p.word(0x8000326C, 0x3C808000);  // lis r4,0x8000
        p.word(0x80003270, 0x5460103A);  // slwi r0,r3,2
        p.word(0x80003274, 0x38845040);  // addi r4,r4,0x5040
        p.word(0x80003278, 0x7C04002E);  // lwzx r0,r4,r0
        p.word(0x8000327C, 0x7C0903A6);  // mtctr r0
        p.word(0x80003280, 0x4E800420);  // bctr
        p.word(0x80003284, Program::li(3, 0));
        p.word(0x80003288, Program::li(3, 1));
        p.word(0x8000328C, 0x4E800020);
        p.word(0x80005040, 0x80003284);
        p.word(0x80005044, 0x80003288);
        const auto dol = Dol::parse(p.bytes);
        CHECK(dol.has_value());
        if (!dol) return;
        Cfg cfg(*dol);
        cfg.run();
        const Function* f = cfg_function(cfg, 0x80003260);
        CHECK(f && f->jtabs.size() == 1 && !f->jtabs[0].proven);
    }
    {  // clrlslwi r0,r3,28,2 with no compare: 16 entries
        Program p;
        put_be32(p.bytes, 0xE0, 0x80003260);
        p.word(0x80003260, 0x3C808000);  // lis r4,0x8000
        p.word(0x80003264, 0x546016BA);  // rlwinm r0,r3,2,26,29
        p.word(0x80003268, 0x38845040);  // addi r4,r4,0x5040
        p.word(0x8000326C, 0x7C04002E);  // lwzx r0,r4,r0
        p.word(0x80003270, 0x7C0903A6);  // mtctr r0
        p.word(0x80003274, 0x4E800420);  // bctr
        p.word(0x80003278, Program::li(3, 0));
        p.word(0x8000327C, 0x4E800020);
        p.word(0x80003280, Program::li(3, 1));
        p.word(0x80003284, 0x4E800020);
        for (uint32_t k = 0; k < 17; ++k) p.word(0x80005040 + 4 * k, k % 2 ? 0x80003280 : 0x80003278);
        const auto dol = Dol::parse(p.bytes);
        CHECK(dol.has_value());
        if (!dol) return;
        Cfg cfg(*dol);
        cfg.run();
        const Function* f = cfg_function(cfg, 0x80003260);
        CHECK(f && f->jtabs.size() == 1 && f->jtabs[0].proven && f->jtabs[0].entries.size() == 16);
    }
    {  // a branch straight to the bctr, past the mtctr: that path's CTR isn't the table's
        Program p;
        put_be32(p.bytes, 0xE0, 0x80003260);
        p.word(0x80003260, 0x28030001);  // cmplwi r3,1
        p.word(0x80003264, 0x2C850000);  // cmpwi cr1,r5,0
        p.word(0x80003268, Program::bc(0x80003268, 12, 6, 0x80003284));  // beq cr1, to the bctr
        p.word(0x8000326C, Program::bc(0x8000326C, 12, 1, 0x8000328C));  // bgt default
        p.word(0x80003270, 0x3C808000);  // lis r4,0x8000
        p.word(0x80003274, 0x5460103A);  // slwi r0,r3,2
        p.word(0x80003278, 0x38845040);  // addi r4,r4,0x5040
        p.word(0x8000327C, 0x7C04002E);  // lwzx r0,r4,r0
        p.word(0x80003280, 0x7C0903A6);  // mtctr r0
        p.word(0x80003284, 0x4E800420);  // bctr
        p.word(0x80003288, Program::li(3, 0));
        p.word(0x8000328C, 0x4E800020);
        p.word(0x80003290, Program::li(3, 1));
        p.word(0x80003294, 0x4E800020);
        p.word(0x80005040, 0x80003288);
        p.word(0x80005044, 0x80003290);
        const auto dol = Dol::parse(p.bytes);
        CHECK(dol.has_value());
        if (!dol) return;
        Cfg cfg(*dol);
        cfg.run();
        const Function* f = cfg_function(cfg, 0x80003260);
        CHECK(f && f->jtabs.empty() && std::ranges::find(f->itails, 0x80003284u) != f->itails.end());
    }
    // The table's upper half set once above several paths, one of which uses the register for another address and
    // leaves: found, unless a path that skips the lis comes to the switch too, or that other path goes on into it.
    for (const int way : {0, 1, 2}) {
        using P = Program;
        constexpr uint32_t blr = 0x4E800020u, bctr = 0x4E800420u;
        Program p;
        put_be32(p.bytes, 0xE0, 0x80003260);
        p.word(0x80003260, 0x3CA08001);
        p.word(0x80003264, way == 1 ? P::bc(0x80003264, 12, 6, 0x8000327C) : 0x60000000u);
        p.word(0x80003268, 0x3CA08000);
        p.word(0x8000326C, P::bc(0x8000326C, 12, 2, 0x8000327C));
        p.word(0x80003270, 0x3CA08002);
        p.word(0x80003274, way == 2 ? P::bc(0x80003274, 20, 0, 0x8000327C) : blr);
        p.word(0x80003278, 0x60000000);
        p.word(0x8000327C, 0x28030001);
        p.word(0x80003280, P::bc(0x80003280, 12, 1, 0x800032A8));
        p.word(0x80003284, 0x5460103A);
        p.word(0x80003288, 0x38855040);
        p.word(0x8000328C, 0x7C04002E);
        p.word(0x80003290, 0x7C0903A6);
        p.word(0x80003294, bctr);
        p.word(0x80003298, P::li(3, 0));
        p.word(0x8000329C, P::bc(0x8000329C, 20, 0, 0x800032A8));
        p.word(0x800032A0, P::li(3, 1));
        p.word(0x800032A4, 0x60000000);
        p.word(0x800032A8, 0x2C060000);
        p.word(0x800032AC, P::bc(0x800032AC, 12, 0, 0x8000327C));
        p.word(0x800032B0, blr);
        p.word(0x80005040, 0x80003298);
        p.word(0x80005044, 0x800032A0);
        const auto dol = Dol::parse(p.bytes);
        CHECK(dol.has_value());
        if (!dol) return;
        Cfg cfg(*dol);
        cfg.run();
        const Function* f = cfg_function(cfg, 0x80003260);
        CHECK(f && (way != 0 ? f->jtabs.empty() : f->jtabs.size() == 1 && f->jtabs[0].proven &&
            f->jtabs[0].entries == (std::vector<uint32_t>{0x80003298, 0x800032A0})));
    }
    // The net under all of them: a switch whose shape nothing above knows is found by its table's
    // entries, however the code comes to it: 0 the index doubled twice, 1 the base handed in by the caller, 2 the
    // word loaded after an add. 3: a table of functions stays a tail call.
    for (const int way : {0, 1, 2, 3}) {
        const bool functions = way == 3;
        using P = Program;
        constexpr uint32_t blr = 0x4E800020u, kNopWord = 0x60000000u;
        Program p;
        put_be32(p.bytes, 0xE0, 0x80003260);
        p.word(0x80003260, way == 1 ? kNopWord : 0x3C808000u);  // lis r4,0x8000
        p.word(0x80003264, 0x7C031A14);  // add r0,r3,r3
        p.word(0x80003268, way == 1 ? kNopWord : 0x38845040u);  // addi r4,r4,0x5040
        p.word(0x8000326C, way == 2 ? 0x7CA40214u : 0x7C000214u);  // add r0,r0,r0 (or add r5,r4,r0)
        p.word(0x80003270, way == 2 ? 0x80050000u : 0x7C04002Eu);  // lwzx r0,r4,r0 (or lwz r0,0(r5))
        p.word(0x80003274, 0x7C0903A6);  // mtctr r0
        p.word(0x80003278, 0x4E800420);  // bctr
        p.word(0x8000327C, P::li(3, 0));
        p.word(0x80003280, functions ? blr : P::li(5, 7));
        p.word(0x80003284, P::li(3, 1));  // the second case, which the first runs into
        p.word(0x80003288, blr);
        p.word(0x8000328C, P::li(3, 2));
        p.word(0x80003290, blr);
        p.word(0x80005040, 0x8000327C);
        p.word(0x80005044, 0x80003284);
        p.word(0x80005048, 0x8000328C);
        const auto dol = Dol::parse(p.bytes);
        CHECK(dol.has_value());
        if (!dol) return;
        Cfg cfg(*dol);
        cfg.run();
        const Function* f = cfg_function(cfg, 0x80003260);
        const std::vector<uint32_t> cases{0x8000327C, 0x80003284, 0x8000328C};
        if (functions) {
            CHECK(f && f->guesses.empty() && f->itails.size() == 1 && cfg.unread_jumps() == (std::vector<uint32_t>{0x80003278}));
            for (const uint32_t a : cases) CHECK(cfg_function(cfg, a) != nullptr);
            continue;
        }
        CHECK(f && f->guesses.size() == 1 && f->guesses[0].targets == cases && f->end == 0x80003294);
        for (const uint32_t a : cases) CHECK(cfg_function(cfg, a) == nullptr);
        if (!f) return;
        const LiftResult r = Lifter(cfg).lift(*f);
        CHECK(r.ok && r.code.contains("case 0x80003284u: goto ") && r.code.contains("default: break; }") &&
              r.code.contains("rt::call(c, ctr, 0x80003278u); return;"));
    }
    // What looks like such a table and isn't, or not all of it. A function that calls through a table of
    // functions, and three behind it, the last of which the table points into the middle of. 0: data
    // elsewhere points at the second as well: it stays a function, and so does what follows it. 1: the second
    // sets up a stack frame: none is a case. 2: the word into the middle leads to what isn't code: none is.
    for (const int way : {0, 1, 2}) {
        using P = Program;
        constexpr uint32_t blr = 0x4E800020u;
        Program p;
        put_be32(p.bytes, 0xE0, 0x80003260);
        p.word(0x80003260, 0x3C808000u);  // lis r4,0x8000
        p.word(0x80003264, 0x7C031A14);   // add r0,r3,r3
        p.word(0x80003268, 0x38845040u);  // addi r4,r4,0x5040
        p.word(0x8000326C, 0x7C000214u);  // add r0,r0,r0
        p.word(0x80003270, 0x7C04002Eu);  // lwzx r0,r4,r0
        p.word(0x80003274, 0x7C0903A6);   // mtctr r0
        p.word(0x80003278, 0x4E800420);   // bctr
        p.word(0x8000327C, P::li(3, 0));
        p.word(0x80003280, blr);
        p.word(0x80003284, way == 1 ? 0x9421FFF0u : P::li(3, 1));  // stwu r1,-16(r1)
        p.word(0x80003288, blr);
        p.word(0x8000328C, P::li(3, 2));
        p.word(0x80003290, P::li(4, 2));
        p.word(0x80003294, way == 2 ? 0x00000001u : blr);
        p.word(0x80005040, 0x8000327C);
        p.word(0x80005044, 0x80003284);
        p.word(0x80005048, 0x80003290);
        if (way == 0) p.word(0x80005060, 0x80003284);
        const auto dol = Dol::parse(p.bytes);
        CHECK(dol.has_value());
        if (!dol) return;
        Cfg cfg(*dol);
        cfg.run();
        CHECK(cfg_function(cfg, 0x80003284) != nullptr);
        const Function* f = cfg_function(cfg, 0x80003260);
        CHECK(f && f->bad.empty() && f->itails.size() == 1);
        if (way != 0) CHECK(f && f->guesses.empty() && cfg_function(cfg, 0x8000327C) != nullptr);
        if (f) CHECK(Lifter(cfg).lift(*f).ok);
    }
    // Two functions that only data points at, each with such a switch, and their tables one behind the other: to each its own.
    {
        using P = Program;
        constexpr uint32_t blr = 0x4E800020u;
        Program p;
        put_be32(p.bytes, 0xE0, 0x80003240);
        p.word(0x80003240, blr);
        for (const uint32_t at : {0x80003260u, 0x80003290u}) {
            p.word(at, 0x3C808000u);
            p.word(at + 0x04, 0x7C031A14);
            p.word(at + 0x08, at == 0x80003260u ? 0x38845040u : 0x38845048u);
            p.word(at + 0x0C, 0x7C000214u);
            p.word(at + 0x10, 0x7C04002Eu);
            p.word(at + 0x14, 0x7C0903A6);
            p.word(at + 0x18, 0x4E800420);
            p.word(at + 0x1C, P::li(5, 7));
            p.word(at + 0x20, P::li(3, 1));
            p.word(at + 0x24, blr);
        }
        p.word(0x80005040, 0x8000327C);
        p.word(0x80005044, 0x80003280);
        p.word(0x80005048, 0x800032AC);
        p.word(0x8000504C, 0x800032B0);
        p.word(0x80005060, 0x80003260);
        p.word(0x80005068, 0x80003290);
        const auto dol = Dol::parse(p.bytes);
        CHECK(dol.has_value());
        if (!dol) return;
        Cfg cfg(*dol);
        cfg.run();
        const Function *a = cfg_function(cfg, 0x80003260), *b = cfg_function(cfg, 0x80003290);
        CHECK(a && a->guesses.size() == 1 && a->guesses[0].targets == (std::vector<uint32_t>{0x8000327C, 0x80003280}));
        CHECK(b && b->guesses.size() == 1 && b->guesses[0].targets == (std::vector<uint32_t>{0x800032AC, 0x800032B0}));
    }
    // A loop around a switch whose table's upper half was set before it, in a register that held another address
    // until then: found, unless a path that skips the lis comes to the loop too.
    for (const bool skipped : {false, true}) {
        Program p;
        put_be32(p.bytes, 0xE0, 0x80003260);
        p.word(0x80003260, 0x3CA08001);  // lis r5,0x8001
        p.word(0x80003264, 0x38A50010);  // addi r5,r5,0x10
        p.word(0x80003268, 0x2C850000);  // cmpwi cr1,r5,0
        p.word(0x8000326C, skipped ? Program::bc(0x8000326C, 12, 6, 0x80003274) : 0x60000000u);  // beq cr1, past the lis
        p.word(0x80003270, 0x3CA08000);  // lis r5,0x8000
        p.word(0x80003274, 0x28030001);  // cmplwi r3,1 (the loop's head)
        p.word(0x80003278, Program::bc(0x80003278, 12, 1, 0x800032A0));  // bgt default
        p.word(0x8000327C, 0x5460103A);  // slwi r0,r3,2
        p.word(0x80003280, 0x38855040);  // addi r4,r5,0x5040
        p.word(0x80003284, 0x7C04002E);  // lwzx r0,r4,r0
        p.word(0x80003288, 0x7C0903A6);  // mtctr r0
        p.word(0x8000328C, 0x4E800420);  // bctr
        p.word(0x80003290, Program::li(3, 0));
        p.word(0x80003294, Program::bc(0x80003294, 20, 0, 0x800032A0));
        p.word(0x80003298, Program::li(3, 1));
        p.word(0x8000329C, 0x60000000);
        p.word(0x800032A0, 0x2C060000);  // cmpwi r6,0
        p.word(0x800032A4, Program::bc(0x800032A4, 12, 0, 0x80003274));  // blt, to the loop's head
        p.word(0x800032A8, 0x4E800020);
        p.word(0x80005040, 0x80003290);
        p.word(0x80005044, 0x80003298);
        const auto dol = Dol::parse(p.bytes);
        CHECK(dol.has_value());
        if (!dol) return;
        Cfg cfg(*dol);
        cfg.run();
        const Function* f = cfg_function(cfg, 0x80003260);
        CHECK(f && (skipped ? f->jtabs.empty() : f->jtabs.size() == 1 && f->jtabs[0].proven && f->jtabs[0].entries.size() == 2));
    }
    // A loop whose compiler keeps the index twice: r24 goes by 1 and is compared, r19 goes by 4 and is the
    // table's. Found when the two go together from the same start, up or down; not otherwise.
    struct Stepped {
        const char* what;
        std::vector<std::pair<uint32_t, uint32_t>> changed;
        bool found;
    };
    const uint32_t slwi = 0x5713103A;  // slwi r19,r24,2
    const std::vector<Stepped> cases = {
        {"up from 0", {}, true},
        {"by 8", {{0x80003294, 0x3A730008}}, false},
        {"down, the one made of the other", {{0x80003260, Program::li(24, 5)}, {0x80003264, slwi}, {0x80003290, 0x3B18FFFF}, {0x80003294, 0x3A73FFFC}}, true},
        {"one up, one down", {{0x80003260, Program::li(24, 5)}, {0x80003264, slwi}, {0x80003294, 0x3A73FFFC}}, false},
        {"made of a third register", {{0x80003264, 0x56F3103A}}, false},  // slwi r19,r23,2
        {"not from 0", {{0x80003264, Program::li(19, 4)}}, false},
        {"written in a case too", {{0x80003284, Program::li(24, 0)}}, false},
        {"entered from before its start", {{0x8000325C, Program::bc(0x8000325C, 12, 6, 0x80003268)}}, false},
        {"a pointer to a case elsewhere", {{0x80005060, 0x80003284}}, false},
    };
    for (const Stepped& c : cases) {
        Program p;
        put_be32(p.bytes, 0xE0, 0x80003258);
        p.word(0x80003258, 0x2C850000);          // cmpwi cr1,r5,0
        p.word(0x8000325C, 0x60000000);
        p.word(0x80003260, Program::li(24, 0));
        p.word(0x80003264, Program::li(19, 0));
        p.word(0x80003268, 0x28180001);          // cmplwi r24,1 (the loop's head)
        p.word(0x8000326C, Program::bc(0x8000326C, 12, 1, 0x80003290));  // bgt, past the switch
        p.word(0x80003270, 0x3C608000);          // lis r3,0x8000
        p.word(0x80003274, 0x38635040);          // addi r3,r3,0x5040
        p.word(0x80003278, 0x7C63982E);          // lwzx r3,r3,r19
        p.word(0x8000327C, 0x7C6903A6);          // mtctr r3
        p.word(0x80003280, 0x4E800420);          // bctr
        p.word(0x80003284, Program::li(5, 0));
        p.word(0x80003288, Program::bc(0x80003288, 20, 0, 0x80003290));
        p.word(0x8000328C, Program::li(5, 1));
        p.word(0x80003290, 0x3B180001);          // addi r24,r24,1
        p.word(0x80003294, 0x3A730004);          // addi r19,r19,4
        p.word(0x80003298, 0x2C180007);          // cmpwi r24,7
        p.word(0x8000329C, Program::bc(0x8000329C, 12, 0, 0x80003268));  // blt, to the loop's head
        p.word(0x800032A0, 0x4E800020);
        p.word(0x80005040, 0x80003284);
        p.word(0x80005044, 0x8000328C);
        for (const auto& [address, word] : c.changed) p.word(address, word);
        const auto dol = Dol::parse(p.bytes);
        CHECK(dol.has_value());
        if (!dol) return;
        Cfg cfg(*dol);
        cfg.run();
        const Function* f = cfg_function(cfg, 0x80003258);
        const bool right = f && (c.found ? f->jtabs.size() == 1 && f->jtabs[0].proven && f->jtabs[0].entries.size() == 2 : f->jtabs.empty());
        if (!right) std::printf("a stepped index: %s\n", c.what);
        CHECK(right);
    }
}

void test_cfg_nop_padding() {
    Program p;
    put_be32(p.bytes, 0xE0, 0x80003260);
    p.word(0x80003260, Program::li(3, 1));
    p.word(0x80003264, 0x4E800020);  // blr
    p.word(0x80003268, 0x60000000);  // nop padding
    p.word(0x8000326C, 0x60000000);
    p.word(0x80003270, Program::li(3, 2));  // reached only through a pointer in data
    p.word(0x80003274, 0x4E800020);
    p.word(0x80005040, 0x80003270);
    const auto dol = Dol::parse(p.bytes);
    CHECK(dol.has_value());
    if (!dol) return;
    Cfg cfg(*dol);
    cfg.run();
    CHECK(!cfg_function(cfg, 0x80003268));
    const Function* f = cfg_function(cfg, 0x80003270);
    CHECK(f && f->origin == Origin::DataPtr);
}

// ---------------------------------------------------------------- lifter

void test_lifter() {
    const Program p;
    auto dol = Dol::parse(p.bytes);
    CHECK(dol.has_value());
    if (!dol) return;
    Cfg cfg(*dol);
    cfg.run();
    const Lifter lifter(cfg);
    std::map<uint32_t, std::string> code;
    for (const auto& [start, f] : cfg.functions()) {
        const LiftResult r = lifter.lift(f);
        if (!r.ok) std::println(stderr, "  {:08x} not lifted: {} at {:08x}", start, r.why, r.fail_at);
        CHECK(r.ok);
        code[start] = r.code;
    }
    if (code.size() != cfg.functions().size()) return;
    auto has = [&](uint32_t fn, std::string_view text) {
        const bool ok = code[fn].contains(text);
        if (!ok) std::println(stderr, "  {:08x} lacks: {}\n{}", fn, text, code[fn]);
        CHECK(ok);
    };
    has(0x80003100, "void fn_80003100(rt::Context& c) {");
    // Register dataflow: a call stores only what changed since the last sync
    // and reloads only what is read before being overwritten.
    has(0x80003100, "lr = 0x80003108u; c.r[1] = r1; c.lr = lr; fn_80003140(c); if (c.ret != 0x80003108u) rt::bad_return(0x80003104u, c.ret);");
    has(0x80003100, "lr = 0x8000310Cu; c.lr = lr; fn_80003180(c); if");          // r1 is already in the context
    has(0x80003100, "fn_800031A0(c); r1 = c.r[1]; if");                         // r1 is read afterwards, r3 overwritten
    has(0x80003100, "r3 = 0x80000000u;");                      // lis r3,0x8000
    has(0x80003100, "c.r[1] = r1; c.r[3] = r3; fn_800031C0(c); return;");          // tail call
    has(0x80003140, "switch (ctr) { case 0x80003160u: goto L_80003160; case 0x80003168u: goto L_80003168; "
                    "case 0x80003178u: goto L_80003178; default: rt::bad_jump(0x8000315Cu, ctr); }");
    has(0x80003140, "if (rt::crb(cr, 1)) { goto L_80003170; }");  // bgt
    has(0x80003140, "L_80003170:;");
    has(0x80003140, "c.r[3] = r3; c.cr = cr; c.ret = lr; return;");  // xer is only read
    has(0x80003180, "    fn_80003184(c); return;");                  // nothing written          // falls into the next entry
    has(0x800031A0, "lr = 0x800031A4u;");                       // the get-PC idiom
    CHECK(!code[0x800031A0].contains("rt::bad_return"));
    has(0x80003210, "c.r[12] = r12; c.ctr = ctr; rt::call(c, ctr, 0x80003218u); return;");
    has(0x80003220, "c.r[3] = r3; fn_8000322C(c); return;");

    // ori/xori have no record bit: an odd immediate must not update CR0
    // (found by the differential test).
    CHECK(!code[0x800031A0].contains("set_cr0"));
    {
        Program o;
        o.word(0x80003260, 0x60630001);  // ori r3,r3,1
        o.word(0x80003264, 0x68630001);  // xori r3,r3,1
        o.word(0x80003268, 0x4E800020);
        o.word(0x80005020, 0x80003260);
        auto d = Dol::parse(o.bytes);
        CHECK(d.has_value());
        if (d) {
            Cfg c(*d);
            c.run();
            const LiftResult lr = Lifter(c).lift(c.functions().at(0x80003260));
            CHECK(lr.ok && lr.code.contains("r3 = r3 | 0x1u;") && !lr.code.contains("set_cr0"));
        }
    }

    // Slice 3: floating point through the runtime's helpers; FPSCR access
    // (only in replaced code) is refused with the reason.
    auto lift_one = [](std::initializer_list<uint32_t> words) {
        Program q;
        uint32_t at = 0x80003260;
        for (uint32_t w : words) q.word(at, w), at += 4;
        q.word(0x80005020, 0x80003260);
        auto d = Dol::parse(q.bytes);
        CHECK(d.has_value());
        if (!d) return LiftResult{};
        Cfg c(*d);
        c.run();
        return Lifter(c).lift(c.functions().at(0x80003260));
    };
    LiftResult r = lift_one({0xC0230000,    // lfs f1,0(r3)
                             0xC8430008,    // lfd f2,8(r3)
                             0xEC6100B2,    // fmuls f3,f1,f2
                             0xFC011040,    // fcmpo cr0,f1,f2
                             0xD0630010,    // stfs f3,16(r3)
                             0x4E800020});  // blr
    CHECK(r.ok);
    CHECK(r.code.contains("f1 = rt::lfs(rt::ld32(ea));"));
    CHECK(r.code.contains("f2 = rt::dbl(rt::ld64(ea));"));
    CHECK(r.code.contains("if (!rt::single_significand(f2)) rt::fp_unknown(0x80003268u); f3 = rt::fmuls(f1, f2);") ||
          (r.code.contains("if (!rt::single_significand(f2)) rt::fp_unknown(0x80003268u);") &&
           r.code.contains("f3 = rt::fmuls(f1, f2);")));
    CHECK(r.code.contains("if (rt::denormal_d(f1) || rt::denormal_d(f2)) rt::fp_unknown(0x8000326Cu); "
                          "cr = rt::set_crf(cr, 0, rt::fcmp(f1, f2));"));
    CHECK(r.code.contains("rt::st32(ea, rt::stfs(f3));"));
    CHECK(r.code.contains("[[maybe_unused]] double f1 = c.f[1];") && r.code.contains("c.f[3] = f3;"));
    r = lift_one({0xFC00048E, 0x4E800020});  // mffs f0
    CHECK(!r.ok && r.fail_at == 0x80003260 &&
          r.why == "FPSCR access (only in replaced code; FPSCR not modelled): mffs");
    r = lift_one({0xEC22182B, 0x4E800020});  // fadds. f1,f2,f3
    CHECK(!r.ok && r.why.starts_with("floating-point record form"));
}

// ---------------------------------------------------------------- runtime helpers

void test_float() {
    using rt::bits;
    using rt::dbl;
    // Non-IEEE mode: denormal operands and results are zero of their sign.
    CHECK(bits(rt::fmul(0x1p-1000, 0x1p-30)) == 0);                       // denormal result
    CHECK(bits(rt::fmul(-0x1p-1000, 0x1p-30)) == 0x8000000000000000ull);   // keeps the sign
    CHECK(rt::fadd(0x1p-1060, 1.0) == 1.0 && rt::fadd(0x1p-1060, 0x1p-1060) == 0.0);  // denormal operands
    CHECK(rt::fadds(1e-40, 0.0) == 0.0);                       // single precision: by the single format
    CHECK(rt::fadds(0x1p-120, 0x1p-120) == 0x1p-119);          // a normal single stays
    CHECK(rt::fadd(1e-300, 0.0) == 1e-300);                    // a normal double stays in double precision
    // NaNs: the first NaN operand (frA, frB, frC), quieted; else the positive default QNaN.
    const double inf = dbl(0x7FF0000000000000ull);
    CHECK(bits(rt::fsub(inf, inf)) == 0x7FF8000000000000ull);
    CHECK(bits(rt::fmul(0.0, inf)) == 0x7FF8000000000000ull);
    CHECK(bits(rt::fadd(dbl(0x7FF0000000000001ull), dbl(0xFFF8000000000002ull))) == 0x7FF8000000000001ull);
    CHECK(bits(rt::fadd(1.0, dbl(0xFFF8000000000002ull))) == 0xFFF8000000000002ull);
    CHECK(bits(rt::fma_(1.0, 2.0, dbl(0x7FF4000000000000ull), false, true)) == 0x7FFC000000000000ull);  // no negation
    CHECK(bits(rt::fadds(dbl(0x7FF800000FFFFFFFull), 1.0)) == 0x7FF8000000000000ull);  // single keeps 23 bits
    // Fused multiply-add rounds once: (1 + 2^-30)^2 - 1 keeps the 2^-60 term.
    CHECK(rt::fma_(1.0 + 0x1p-30, 1.0 + 0x1p-30, 1.0, true, false) == 0x1p-29 + 0x1p-60);
    CHECK(rt::fma_(2.0, 3.0, 1.0, false, true) == -7.0 && rt::fma_(2.0, 3.0, 1.0, true, true) == -5.0);
    // Single precision rounds the double result.
    CHECK(rt::fadds(1.0, 0x1p-24 + 0x1p-40) == 1.0 + 0x1p-23);
    CHECK(rt::frsp(1.0 + 0x1p-25) == 1.0);
    // A single-precision multiply's frC at 25 bits: 1 + 2^-24 is kept (bit 25), 2^-25 rounds it up,
    // less is cut, a carry reaches the exponent; infinities and NaNs stay.
    CHECK(rt::round25(1.0 + 0x1p-23) == 1.0 + 0x1p-23 && rt::round25(1.0 + 0x1p-24) == 1.0 + 0x1p-24);
    CHECK(rt::round25(1.0 + 0x1p-25) == 1.0 + 0x1p-24 && rt::round25(1.0 + 0x1p-26) == 1.0);
    CHECK(rt::round25(-1.0 - 0x1p-25) == -1.0 - 0x1p-24 && rt::round25(2.0 - 0x1p-52) == 2.0);
    CHECK(rt::round25(inf) == inf && bits(rt::round25(dbl(0x7FFFFFFFFFFFFFFFull))) == 0x7FFFFFFFFFFFFFFFull);
    CHECK(rt::fmuls(1.5, 1.0 + 0x1p-25) == 1.5 + 0x1p-23 && rt::fmuls(1.0, 1.0 + 0x1p-26) == 1.0);
    CHECK(rt::fmas(1.0, 1.0 + 0x1p-25, -1.0, false, false) == 0x1p-24 && rt::fmas(1.0, 1.0 + 0x1p-26, -1.0, false, false) == 0.0);
    // fctiwz: truncation, saturation, NaN, and the 750 family's high word.
    CHECK(bits(rt::fctiwz(3.7)) == 0xFFF8000000000003ull && bits(rt::fctiwz(-3.7)) == 0xFFF80000FFFFFFFDull);
    CHECK(bits(rt::fctiwz(1e10)) == 0xFFF800007FFFFFFFull && bits(rt::fctiwz(-1e10)) == 0xFFF8000080000000ull);
    CHECK(bits(rt::fctiwz(dbl(0x7FF8000000000000ull))) == 0xFFF8000080000000ull);
    CHECK(bits(rt::fctiwz(-2147483648.9)) == 0xFFF8000080000000ull);
    // A negative value that truncates to zero sets the high word's low bit; +0 and NaN don't.
    CHECK(bits(rt::fctiwz(-0.0)) == 0xFFF8000100000000ull && bits(rt::fctiwz(-0.75)) == 0xFFF8000100000000ull);
    CHECK(bits(rt::fctiwz(0.75)) == 0xFFF8000000000000ull && bits(rt::fctiwz(dbl(0xFFF8000000000000ull))) == 0xFFF8000080000000ull);
    // Compares: FL FG FE FU.
    CHECK(rt::fcmp(1.0, 2.0) == rt::kLt && rt::fcmp(2.0, 1.0) == rt::kGt && rt::fcmp(-0.0, 0.0) == rt::kEq);
    CHECK(rt::fcmp(dbl(0x7FF8000000000000ull), 1.0) == 1);
    // lfs: exact, NaN payloads kept (a signalling NaN stays signalling).
    CHECK(rt::lfs(0x3F800000u) == 1.0 && rt::lfs(0x00000001u) == 0x1p-149);
    CHECK(bits(rt::lfs(0x7F800001u)) == 0x7FF0000020000000ull && bits(rt::lfs(0xFF800000u)) == 0xFFF0000000000000ull);
    // stfs: the architecture's bit copy (no rounding) and denormalisation.
    CHECK(rt::stfs(1.0 + 0x1p-24 + 0x1p-40) == 0x3F800000u);  // truncated, where a conversion rounds up
    CHECK(rt::stfs(0x1p-149) == 0x00000001u && rt::stfs(0x1p-127) == 0x00400000u && rt::stfs(-0x1p-126) == 0x80800000u);
    CHECK(rt::stfs(0x1p-200) == 0 && rt::stfs(-0.0) == 0x80000000u);
    CHECK(rt::stfs(dbl(0x7FF4000000000000ull)) == 0x7FA00000u);  // a signalling NaN stays signalling
    for (const uint32_t w : {0x3F800000u, 0xC2F6E979u, 0x00000001u, 0x807FFFFFu, 0x7F7FFFFFu, 0x7FC00001u, 0xFF800000u})
        CHECK(rt::stfs(rt::lfs(w)) == w);  // lfs then stfs is the identity
    // fmuls's frC check.
    CHECK(rt::single_significand(1.5) && rt::single_significand(rt::lfs(0x3DCCCCCDu)) && !rt::single_significand(0.1));
}

void test_hwaccess() {
    // Regions of the address map.
    CHECK(hw_region(0x80001234u).empty() && hw_region(0x817FFFFFu).empty());
    CHECK(hw_region(0xCC008000u) == "GX FIFO (write-gather pipe)" && hw_region(0xCC002000u) == "VI (video interface)");
    CHECK(hw_region(0xCD006C00u) == "AI (audio interface)" && hw_region(0xCD000004u) == "Hollywood registers (IPC and others)");
    CHECK(hw_region(0x90000000u) == "MEM2" && hw_region(0xC0001000u) == "MEM1 uncached" && hw_region(0x12345678u) == "unmapped");

    // Constant propagation: lis/ori addresses are followed, a cached MEM1
    // store isn't reported, and a call makes registers unknown.
    Program q;
    const uint32_t words[] = {
        0x3C60CC01,  // lis r3,0xCC01
        0xD0238000,  // stfs f1,-0x8000(r3)   -> GX FIFO store at 0xCC008000
        0x3C80CC00,  // lis r4,0xCC00
        0x60842000,  // ori r4,r4,0x2000
        0xA0A40000,  // lhz r5,0(r4)          -> VI load at 0xCC002000
        0x3CC08000,  // lis r6,0x8000
        0x90A60000,  // stw r5,0(r6)          -> cached MEM1: not reported
        0x48000085,  // bl 0x80003300
        0x90A30004,  // stw r5,4(r3)          -> r3 unknown after the call: not reported
        0x4E800020,  // blr
    };
    uint32_t at = 0x80003260;
    for (uint32_t w : words) q.word(at, w), at += 4;
    q.word(0x80003300, 0x4E800020);  // the callee: blr
    q.word(0x80005020, 0x80003260);
    auto d = Dol::parse(q.bytes);
    CHECK(d.has_value());
    if (!d) return;
    Cfg c(*d);
    c.run();
    const std::vector<HwAccess> found = hardware_accesses(c, c.functions().at(0x80003260));
    CHECK(found.size() == 2);
    if (found.size() != 2) return;
    CHECK(found[0].pc == 0x80003264u && found[0].ea == 0xCC008000u && found[0].size == 4 && found[0].store);
    CHECK(found[1].pc == 0x80003270u && found[1].ea == 0xCC002000u && found[1].size == 2 && !found[1].store);

    // The lifter hands exactly the FIFO stores to the runtime; the other
    // stores stay memory stores.
    const LiftResult r = Lifter(c).lift(c.functions().at(0x80003260));
    CHECK(r.ok);
    CHECK(r.code.contains("rt::fifo_st32(ea, rt::stfs(f1))"));
    CHECK(r.code.contains("rt::st32(ea, r5)"));
    CHECK(!r.code.contains("rt::fifo_st32(ea, r5)"));

    // A callee-saved register keeps its constant across a call (the EABI);
    // a volatile one doesn't.
    Program k;
    const uint32_t keep[] = {
        0x3F00CC01,  // lis r24,0xCC01
        0x3C60CC01,  // lis r3,0xCC01
        0x48000099,  // bl 0x80003300
        0xD0388000,  // stfs f1,-0x8000(r24)  -> still the GX FIFO
        0xD0438000,  // stfs f2,-0x8000(r3)   -> r3 unknown after the call
        0x4E800020,  // blr
    };
    at = 0x80003260;
    for (uint32_t w : keep) k.word(at, w), at += 4;
    k.word(0x80003300, 0x4E800020);
    k.word(0x80005020, 0x80003260);
    auto dk = Dol::parse(k.bytes);
    CHECK(dk.has_value());
    if (!dk) return;
    Cfg ck(*dk);
    ck.run();
    const std::vector<HwAccess> kept = hardware_accesses(ck, ck.functions().at(0x80003260));
    CHECK(kept.size() == 1 && kept[0].pc == 0x8000326Cu && kept[0].ea == 0xCC008000u);

    // Instructions that only read the base (the rS of an rlwinm, an add's rA) or name CR bits
    // in the register fields (creqv) leave it known.
    Program rs;
    const uint32_t reads[] = {
        0x3C60CC01,  // lis r3,0xCC01
        0x5460043E,  // rlwinm r0,r3,0,16,31  (rS = r3)
        0x7CA32214,  // add r5,r3,r4
        0x4C631A42,  // creqv 3,3,3
        0xD0238000,  // stfs f1,-0x8000(r3)   -> the GX FIFO
        0xD0258000,  // stfs f1,-0x8000(r5)   -> r5 unknown: not reported
        0x4E800020,  // blr
    };
    at = 0x80003260;
    for (uint32_t w : reads) rs.word(at, w), at += 4;
    rs.word(0x80005020, 0x80003260);
    auto drs = Dol::parse(rs.bytes);
    CHECK(drs.has_value());
    if (!drs) return;
    Cfg crs(*drs);
    crs.run();
    const std::vector<HwAccess> through = hardware_accesses(crs, crs.functions().at(0x80003260));
    CHECK(through.size() == 1 && through[0].pc == 0x80003270u && through[0].ea == 0xCC008000u);

    // Every store form on the pipe is lifted as a pipe store: update forms walk a pointer through
    // the gather block (rA stays known, at the address stored to), the byte-reversed forms swap,
    // stfd stores two words, stmw and stswi store theirs in order.
    Program fs;
    const uint32_t forms[] = {
        0x3C60CC01,  // lis r3,0xCC01
        0x94A38000,  // stwu r5,-0x8000(r3)   -> 0xCC008000, r3 = 0xCC008000
        0x94C30004,  // stwu r6,4(r3)         -> 0xCC008004, r3 = 0xCC008004
        0x7CA01F2C,  // sthbrx r5,0,r3        -> 0xCC008004
        0x7CA01D2C,  // stwbrx r5,0,r3        -> 0xCC008004
        0xD8230000,  // stfd f1,0(r3)         -> 0xCC008004
        0xDC430004,  // stfdu f2,4(r3)        -> 0xCC008008, r3 = 0xCC008008
        0x38800004,  // li r4,4
        0x7C63256E,  // stfsux f3,r3,r4       -> 0xCC00800C, r3 = 0xCC00800C
        0xBFC30000,  // stmw r30,0(r3)        -> 0xCC00800C
        0x7CA325AA,  // stswi r5,r3,4         -> 0xCC00800C
        0x4E800020,  // blr
    };
    at = 0x80003260;
    for (uint32_t w : forms) fs.word(at, w), at += 4;
    fs.word(0x80005020, 0x80003260);
    auto dfs = Dol::parse(fs.bytes);
    CHECK(dfs.has_value());
    if (!dfs) return;
    Cfg cfs(*dfs);
    cfs.run();
    const std::vector<HwAccess> pipe = hardware_accesses(cfs, cfs.functions().at(0x80003260));
    const std::pair<uint32_t, uint32_t> want[] = {{0x80003264u, 0xCC008000u}, {0x80003268u, 0xCC008004u},
                                                  {0x8000326Cu, 0xCC008004u}, {0x80003270u, 0xCC008004u},
                                                  {0x80003274u, 0xCC008004u}, {0x80003278u, 0xCC008008u},
                                                  {0x80003280u, 0xCC00800Cu}, {0x80003284u, 0xCC00800Cu},
                                                  {0x80003288u, 0xCC00800Cu}};
    CHECK(pipe.size() == std::size(want));
    for (size_t i = 0; i < pipe.size() && i < std::size(want); ++i)
        CHECK(pipe[i].pc == want[i].first && pipe[i].ea == want[i].second && pipe[i].store);
    if (pipe.size() == std::size(want)) CHECK(pipe[7].size == 8 && pipe[8].size == 4);  // stmw r30: two words; stswi: 4 bytes
    const LiftResult lf = Lifter(cfs).lift(cfs.functions().at(0x80003260));
    CHECK(lf.ok);
    CHECK(lf.code.contains("rt::fifo_st32(ea, r5); r3 = ea;") && lf.code.contains("rt::fifo_st32(ea, r6); r3 = ea;"));
    CHECK(lf.code.contains("rt::fifo_st16r(ea, r5);") && lf.code.contains("rt::fifo_st32r(ea, r5);"));
    CHECK(lf.code.contains("rt::fifo_st64(ea, rt::bits(f1));") && lf.code.contains("rt::fifo_st64(ea, rt::bits(f2)); r3 = ea;"));
    CHECK(lf.code.contains("rt::fifo_st32(ea, rt::stfs(f3)); r3 = ea;"));
    CHECK(lf.code.contains("rt::fifo_st32(ea + 0, r30); rt::fifo_st32(ea + 4, r31);"));
    CHECK(lf.code.contains("rt::fifo_st8(ea + 0, r5 >> 24);") && lf.code.contains("rt::fifo_st8(ea + 3, r5 >> 0);"));
    CHECK(!lf.code.contains("rt::st32(") && !lf.code.contains("rt::st64(") && !lf.code.contains("rt::st16r(") &&
          !lf.code.contains("rt::st8("));  // nothing of it went to memory

    // A store form the runtime can't take on the pipe is refused by name, not written as memory.
    const std::pair<uint32_t, const char*> refused[] = {
        {0x7CA01D2A, "stswx to the GX FIFO"},   // stswx r5,0,r3 (its count is in XER at run time)
        {0x7CA0192D, "stwcx. to the GX FIFO"},  // stwcx. r5,0,r3
        {0x7C001FEC, "dcbz to the GX FIFO"},    // dcbz 0,r3
    };
    for (const auto& [word, why] : refused) {
        Program rf;
        const uint32_t body[] = {
            0x3C60CC01,  // lis r3,0xCC01
            0x38638000,  // addi r3,r3,-0x8000    -> 0xCC008000
            word,
            0x4E800020,  // blr
        };
        at = 0x80003260;
        for (uint32_t w : body) rf.word(at, w), at += 4;
        rf.word(0x80005020, 0x80003260);
        auto drf = Dol::parse(rf.bytes);
        CHECK(drf.has_value());
        if (!drf) return;
        Cfg crf(*drf);
        crf.run();
        const LiftResult lr2 = Lifter(crf).lift(crf.functions().at(0x80003260));
        CHECK(!lr2.ok && lr2.fail_at == 0x80003268u && lr2.why.contains(why));
    }

    // A pointer walked with an update form through cached memory stays known too, and the store after
    // it is no hardware access (the walk doesn't put it anywhere).
    Program wk;
    const uint32_t walk[] = {
        0x3C608000,  // lis r3,0x8000
        0x94A30010,  // stwu r5,16(r3)        -> 0x80000010, r3 = 0x80000010
        0x90A30000,  // stw r5,0(r3)          -> cached MEM1: not reported
        0x4E800020,  // blr
    };
    at = 0x80003260;
    for (uint32_t w : walk) wk.word(at, w), at += 4;
    wk.word(0x80005020, 0x80003260);
    auto dwk = Dol::parse(wk.bytes);
    CHECK(dwk.has_value());
    if (!dwk) return;
    Cfg cwk(*dwk);
    cwk.run();
    CHECK(hardware_accesses(cwk, cwk.functions().at(0x80003260)).empty());

    // A loop walking a pointer through the pipe with an update form: at the loop's head the
    // address it starts at meets the one it moved to, and the register stays "on the pipe", so
    // the stores in the loop and after it are pipe stores (they were memory stores).
    Program pl;
    const uint32_t pipe_loop[] = {
        0x3C60CC01,  // lis r3,0xCC01
        0x38638000,  // addi r3,r3,-0x8000    -> 0xCC008000
        0x38800004,  // li r4,4
        0x94A30004,  // loop: stwu r5,4(r3)   -> on the pipe
        0x3484FFFF,  // addic. r4,r4,-1
        0x4082FFF8,  // bne loop
        0x90C30000,  // stw r6,0(r3)          -> on the pipe
        0x38630010,  // addi r3,r3,16         -> a step within the block: still on the pipe
        0x90E30000,  // stw r7,0(r3)          -> on the pipe
        0x3863F000,  // addi r3,r3,-0x1000    -> off the page: unknown
        0x91030000,  // stw r8,0(r3)          -> not reported
        0x4E800020,  // blr
    };
    at = 0x80003260;
    for (uint32_t w : pipe_loop) pl.word(at, w), at += 4;
    pl.word(0x80005020, 0x80003260);
    auto dpl = Dol::parse(pl.bytes);
    CHECK(dpl.has_value());
    if (!dpl) return;
    Cfg cpl(*dpl);
    cpl.run();
    const std::vector<HwAccess> walked = hardware_accesses(cpl, cpl.functions().at(0x80003260));
    CHECK(walked.size() == 3);
    if (walked.size() == 3)
        CHECK(walked[0].pc == 0x8000326Cu && walked[1].pc == 0x80003278u && walked[2].pc == 0x80003280u &&
              hw_region(walked[0].ea) == "GX FIFO (write-gather pipe)" && walked[0].store);
    const LiftResult lpl = Lifter(cpl).lift(cpl.functions().at(0x80003260));
    CHECK(lpl.ok);
    CHECK(lpl.code.contains("rt::fifo_st32(ea, r5); r3 = ea;") && lpl.code.contains("rt::fifo_st32(ea, r6)") &&
          lpl.code.contains("rt::fifo_st32(ea, r7)") && lpl.code.contains("rt::st32(ea, r8)"));

    // A loop's backward branch is a safe point, with the loop's stack pointer.
    Program lp;
    const uint32_t loop[] = {
        0x3863FFFF,  // addi r3,r3,-1
        0x2C030000,  // cmpwi r3,0
        0x4082FFF8,  // bne 0x80003260
        0x4E800020,  // blr
    };
    at = 0x80003260;
    for (uint32_t w : loop) lp.word(at, w), at += 4;
    lp.word(0x80005020, 0x80003260);
    auto dl = Dol::parse(lp.bytes);
    CHECK(dl.has_value());
    if (!dl) return;
    Cfg cl(*dl);
    cl.run();
    const LiftResult lr = Lifter(cl).lift(cl.functions().at(0x80003260));
    CHECK(lr.ok && lr.code.contains("if (rt::poll_due()) [[unlikely]] { c.r[1] = r1; rt::poll(c); }"));
}

void test_paired() {
    using rt::bits;
    using rt::dbl;
    // GQR fields (750CL manual, table 2-19): LD_SCALE bits 2-7, LD_TYPE 13-15, ST_SCALE 18-23, ST_TYPE 29-31.
    const uint32_t g = 0x3F07'0205u;  // load: scale -1, type 7 (s16); store: scale 2, type 5 (u16)
    CHECK(rt::gqr_ld_scale(g) == -1 && rt::gqr_ld_type(g) == 7 && rt::gqr_st_scale(g) == 2 && rt::gqr_st_type(g) == 5);
    CHECK(rt::quant_size(0) == 4 && rt::quant_size(4) == 1 && rt::quant_size(5) == 2 && rt::quant_size(6) == 1 &&
          rt::quant_size(7) == 2);

    std::vector<uint8_t> mem(0x100, 0);
    uint8_t* const saved = rt::g_mem;
    rt::g_mem = mem.data() - 0x1000;  // guest 0x1000-0x10FF (unchecked memory in this build)
    // Stores: round toward zero, then clamp; +inf and positive NaNs clamp high, -inf and negative NaNs low.
    auto st = [&](double v, unsigned type, int scale) {
        rt::quantize(0x1000, v, type, scale);
        return type == 0 ? uint32_t(mem[0]) << 24 | uint32_t(mem[1]) << 16 | uint32_t(mem[2]) << 8 | mem[3]
               : (type & 1) ? uint32_t(mem[0]) << 8 | mem[1]
                            : uint32_t(mem[0]);
    };
    CHECK(st(100.0, 4, 1) == 200 && st(100.0, 4, 2) == 255 && st(100.0, 6, 1) == 127 && st(100.0, 5, 2) == 400);
    CHECK(st(100.0, 4, -2) == 25 && st(2.9, 4, 0) == 2 && st(-2.9, 6, 0) == 0xFE && st(-5.0, 4, 0) == 0);
    CHECK(st(-1e9, 7, 0) == 0x8000 && st(1e9, 7, 0) == 0x7FFF && st(1e9, 5, 0) == 0xFFFF);
    CHECK(st(dbl(0x7FF0000000000000ull), 6, 0) == 127 && st(dbl(0xFFF0000000000000ull), 6, 0) == 0x80);
    CHECK(st(dbl(0x7FF8000000000000ull), 7, 0) == 0x7FFF && st(dbl(0xFFF8000000000000ull), 7, 0) == 0x8000);
    CHECK(st(1.5, 0, 5) == 0x3FC00000u);  // single: no scaling, no conversion
    CHECK(st(1e-40, 0, 0) == 0 && st(-1e-40, 0, 0) == 0x80000000u);  // a denormal stores a zero of its sign
    CHECK(st(-0.0, 0, 0) == 0x80000000u);
    // Loads: I * 2^-S; W = 1 loads one value and sets ps1 to 1.0.
    mem[0] = 0xFF, mem[1] = 0x80;  // s16 -128, or u8 255 and 128
    double p0 = 0, p1 = 0;
    rt::psq_l(p0, p1, 0x1000, false, 4u << 16 | 1u << 24, 0);  // u8, scale 1
    CHECK(p0 == 127.5 && p1 == 64.0);
    rt::psq_l(p0, p1, 0x1000, true, 7u << 16 | 0x3Fu << 24, 0);  // s16, scale -1, W = 1
    CHECK(p0 == -256.0 && p1 == 1.0);
    rt::psq_l(p0, p1, 0x1000, false, 6u << 16, 0);  // s8: -1, -128
    CHECK(p0 == -1.0 && p1 == -128.0);
    rt::psq_st(3.0, -2.0, 0x1000, false, 0x0000'0007u | 0x01u << 8, 0);  // s16, scale 1
    CHECK(mem[0] == 0x00 && mem[1] == 0x06 && mem[2] == 0xFF && mem[3] == 0xFC);
    rt::g_mem = saved;

    // The lifter: GQRs from the context, both halves of a pair, frD written after both lanes.
    auto lift_one = [](std::initializer_list<uint32_t> words) {
        Program q;
        uint32_t at = 0x80003260;
        for (uint32_t w : words) q.word(at, w), at += 4;
        q.word(0x80005020, 0x80003260);
        auto d = Dol::parse(q.bytes);
        CHECK(d.has_value());
        if (!d) return LiftResult{};
        Cfg c(*d);
        c.run();
        return Lifter(c).lift(c.functions().at(0x80003260));
    };
    LiftResult r = lift_one({0xF3E10028,    // psq_st f31,40(r1),0,0
                             0xE3E1F028,    // psq_l f31,40(r1),1,7
                             0x102214A0,    // ps_merge10 f1,f2,f2
                             0xC0230000,    // lfs f1,0(r3)
                             0xFC40F890,    // fmr f2,f31
                             0x4E800020});  // blr
    CHECK(r.ok);
    CHECK(r.code.contains("rt::psq_st(f31, p31, ea, false, c.spr[912], 0x80003260u);"));
    CHECK(r.code.contains("rt::psq_l(f31, p31, ea, true, c.spr[919], 0x80003264u);"));
    CHECK(r.code.contains("{ const double x0 = p2, x1 = f2; f1 = x0; p1 = x1; }"));
    CHECK(r.code.contains("f1 = rt::lfs(rt::ld32(ea)); p1 = f1;"));  // lfs fills both halves
    CHECK(r.code.contains("f2 = f31;") && !r.code.contains("p2 = f2;"));  // fmr leaves ps1 alone
    r = lift_one({0x10200834, 0x4E800020});  // ps_rsqrte f1,f1
    CHECK(!r.ok && r.why == "floating-point estimate (Broadway's table not known): ps_rsqrte");
    // ps_sum0/ps_sum1: the lane copied from frC is rounded to single as frsp rounds it.
    r = lift_one({0x102220D4,    // ps_sum0 f1,f2,f3,f4
                  0x102220D6,    // ps_sum1 f1,f2,f3,f4
                  0x4E800020});  // blr
    CHECK(r.ok);
    CHECK(r.code.contains("{ const double x0 = rt::fadds(f2, p4), x1 = rt::frsp(p3); f1 = x0; p1 = x1; }"));
    CHECK(r.code.contains("{ const double x0 = rt::frsp(f3), x1 = rt::fadds(f2, p4); f1 = x0; p1 = x1; }"));
    // mftb reads the time base's halves; any other TBR doesn't decode.
    r = lift_one({0x7C6C42E6, 0x7C8D42E6, 0x4E800020});  // mftb r3,268; mftb r4,269
    CHECK(r.ok && r.code.contains("r3 = rt::mftb(c, 268);") && r.code.contains("r4 = rt::mftb(c, 269);"));
}

// qilin_tests --paired-model <cases>: guest.hpp's arithmetic, conversion and quantisation
// helpers on each line's operands, for tools/tests/paired_model_test.py, which checks them
// against the differential test's own model (tools/difftest/paired.py) with no disc. One line
// out per line in; operands and results are hex bits, and a helper that stops gives "stop":
//   fadd A B, fsub A B, fmul A C, fdiv A B, fma A C B SUB NEG       (double precision)
//   fadds A B, fsubs A B, fmuls A C, fdivs A B, fmas A C B SUB NEG, frsp B
//   lfs W (the double), stfs D (the word)
//   psq_l GQR W MEM -> ps0 ps1; psq_st GQR W PS0 PS1 MEM -> MEM after the store
// MEM is 16 bytes at guest address 0x1000, the access's EA.
int run_paired_model(const char* path) {
    std::ifstream file(path);
    if (!file) {
        std::println(stderr, "cannot open {}", path);
        return 2;
    }
    // Guest memory 0x0000-0x100F, so the base pointer points into the buffer it addresses
    // (a base 0x1000 bytes before a 16-byte array was out-of-bounds pointer arithmetic).
    std::vector<uint8_t> guest(0x1010);
    const std::span<uint8_t, 16> mem(guest.data() + 0x1000, 16);
    uint8_t* const saved = rt::g_mem;
    rt::g_mem = guest.data();  // unchecked memory in this build
    std::string text, out;
    size_t number = 0;
    while (std::getline(file, text)) {
        ++number;
        if (!text.empty() && text.back() == '\r') text.pop_back();
        if (text.empty()) continue;
        std::istringstream fields(text);
        std::string op;
        fields >> op;
        std::vector<std::string> args;
        for (std::string a; fields >> a;) args.push_back(a);
        const auto u = [&](size_t i) { return static_cast<uint64_t>(std::stoull(args.at(i), nullptr, 16)); };
        const auto d = [&](size_t i) { return rt::dbl(u(i)); };
        const auto w32 = [&](size_t i) { return static_cast<uint32_t>(u(i)); };
        const auto put_mem = [&](size_t i) {
            const std::string& h = args.at(i);
            if (h.size() != 2 * mem.size()) throw std::invalid_argument("memory is 16 bytes");
            for (size_t k = 0; k < mem.size(); ++k) mem[k] = static_cast<uint8_t>(std::stoul(h.substr(2 * k, 2), nullptr, 16));
        };
        const auto mem_hex = [&] {
            std::string h;
            for (uint8_t b : mem) h += std::format("{:02X}", b);
            return h;
        };
        const auto bits = [](double x) { return std::format("{:016X}", rt::bits(x)); };
        std::string result;
        try {
            if (op == "fadd") result = bits(rt::fadd(d(0), d(1)));
            else if (op == "fsub") result = bits(rt::fsub(d(0), d(1)));
            else if (op == "fmul") result = bits(rt::fmul(d(0), d(1)));
            else if (op == "fdiv") result = bits(rt::fdiv(d(0), d(1)));
            else if (op == "fma") result = bits(rt::fma_(d(0), d(1), d(2), u(3) != 0, u(4) != 0));
            else if (op == "fadds") result = bits(rt::fadds(d(0), d(1)));
            else if (op == "fsubs") result = bits(rt::fsubs(d(0), d(1)));
            else if (op == "fmuls") result = bits(rt::fmuls(d(0), d(1)));
            else if (op == "fdivs") result = bits(rt::fdivs(d(0), d(1)));
            else if (op == "fmas") result = bits(rt::fmas(d(0), d(1), d(2), u(3) != 0, u(4) != 0));
            else if (op == "frsp") result = bits(rt::frsp(d(0)));
            else if (op == "lfs") result = bits(rt::lfs(w32(0)));
            else if (op == "stfs") result = std::format("{:08X}", rt::stfs(d(0)));
            else if (op == "psq_l") {
                put_mem(2);
                double p0 = 0, p1 = 0;
                rt::psq_l(p0, p1, 0x1000, u(1) != 0, w32(0), 0);
                result = bits(p0) + " " + bits(p1);
            } else if (op == "psq_st") {
                put_mem(4);
                rt::psq_st(d(2), d(3), 0x1000, u(1) != 0, w32(0), 0);
                result = mem_hex();
            } else {
                throw std::invalid_argument("unknown operation " + op);
            }
        } catch (const rt::Stop&) {
            result = "stop";
        } catch (const std::exception& e) {
            std::println(stderr, "{}:{}: {}", path, number, e.what());
            rt::g_mem = saved;
            return 2;
        }
        out += result;
        out += '\n';
    }
    rt::g_mem = saved;
    std::print("{}", out);
    return 0;
}

void test_native_memory_polling() {
    constexpr uint32_t address = 0x80001000u;
    uint8_t mem[160] = {};
    auto* const saved_mem = rt::g_mem;
    const uint32_t saved_tick = rt::g_poll_tick;
    const bool saved_irq = rt::g_irq_pending.load();
    rt::g_mem = reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(mem) - address);
    rt::g_irq_pending = false;

    rt::Context c;
    c.r[3] = address + 1;
    c.r[4] = 0x53;
    c.r[5] = 37;
    // Three alignment bytes, one 32-byte block, then two tail bytes.
    rt::g_poll_tick = 1018;
    CHECK(!rt::try_native_fill_mem(c));
    CHECK(rt::g_poll_tick == 1018 && mem[1] == 0 && c.r[5] == 37);
    rt::g_poll_tick = 1017;
    CHECK(rt::try_native_fill_mem(c));
    CHECK(rt::g_poll_tick == 1023 && mem[1] == 0x53 && mem[37] == 0x53 && mem[38] == 0);

    c.r[3] = address + 37;
    rt::g_poll_tick = 1022;
    CHECK(!rt::try_native_strlen(c));
    CHECK(rt::g_poll_tick == 1022 && c.r[3] == address + 37);
    rt::g_poll_tick = 1021;
    CHECK(rt::try_native_strlen(c));
    CHECK(rt::g_poll_tick == 1023 && c.r[3] == 1);

    c.r[3] = address + 1;
    c.r[4] = address + 2;
    c.r[5] = 2;
    rt::g_poll_tick = 1021;
    CHECK(!rt::try_native_memcmp(c));
    CHECK(rt::g_poll_tick == 1021 && c.r[3] == address + 1);
    rt::g_poll_tick = 1020;
    CHECK(rt::try_native_memcmp(c));
    CHECK(rt::g_poll_tick == 1023 && c.r[3] == 0);

    c.r[3] = address + 1;
    c.r[4] = address + 2;
    c.r[5] = 2;
    rt::g_poll_tick = 1000;
    rt::g_irq_pending = true;
    CHECK(!rt::try_native_strncmp(c));
    CHECK(rt::g_poll_tick == 1000 && rt::g_irq_pending.load() && c.r[3] == address + 1);

    rt::g_irq_pending = saved_irq;
    rt::g_poll_tick = saved_tick;
    rt::g_mem = saved_mem;
}

// The SDK routines the native paths replace, step by step as their instructions run
// (each loop, register and CR field as the PowerPC code leaves it, and the safe points
// its backward branches pass), against the native paths from random states: registers,
// CR, XER, CTR, FPRs, memory and the poll counter must agree, and a call the native path
// declines must leave everything as it was (the lifted body then runs from the start).
namespace sdk_model {

unsigned g_checks = 0;  // the safe points the lifted routine would pass (one per backward branch)

uint32_t rotl(uint32_t v, unsigned n) { return n ? (v << n) | (v >> (32 - n)) : v; }
void set_field(rt::Context& c, unsigned f, uint32_t v) {
    const unsigned shift = 28 - 4 * f;
    c.cr = (c.cr & ~(0xFu << shift)) | (v << shift);
}
void cr0_record(rt::Context& c, uint32_t v) { set_field(c, 0, rt::cmps(v, 0, c.xer)); }
// addic. rX,rX,-1
void decrement(rt::Context& c, uint32_t& r) {
    c.xer = rt::set_ca(c.xer, r != 0);
    --r;
    cr0_record(c, r);
}
uint64_t load64(const rt::Context&, uint32_t a) {
    uint64_t v;
    std::memcpy(&v, rt::g_mem + a, 8);
    return std::byteswap(v);
}
void store64(rt::Context&, uint32_t a, uint64_t v) {
    v = std::byteswap(v);
    std::memcpy(rt::g_mem + a, &v, 8);
}
void store32(rt::Context&, uint32_t a, uint32_t v) {
    v = std::byteswap(v);
    std::memcpy(rt::g_mem + a, &v, 4);
}

// The 2009 SDK's memcpy, for 128 bytes or more: bytes to align, blocks of four doubles
// through f1-f4, then the tail; a byte loop when the two alignments differ.
void memcpy_2009(rt::Context& c) {
    auto& r = c.r;
    set_field(c, 1, rt::cmpu(r[5], 0, c.xer));
    if (r[5] == 0) return;
    set_field(c, 1, rt::cmpu(r[4], r[3], c.xer));
    auto copy = [&](uint32_t& s, uint32_t& d, int step) {  // lbz(u)/stb(u) by `step`, CTR times
        do {
            if (step < 0) --s, --d;
            r[9] = rt::g_mem[s];
            rt::g_mem[d] = static_cast<uint8_t>(r[9]);
            if (step > 0) ++s, ++d;
        } while (++g_checks, --c.ctr != 0);
    };
    if (r[4] >= r[3]) {
        if (r[4] == r[3]) return;
        r[6] = 128;
        set_field(c, 5, rt::cmpu(r[5], r[6], c.xer));
        if (r[5] < 128) return;  // (the small copy: not a native path's)
        r[9] = r[4] & 7;
        r[10] = r[3] & 7;
        r[8] = r[3] - r[10];
        r[11] = r[10] ^ r[9];
        cr0_record(c, r[11]);
        if (r[11] != 0) {
            r[7] = r[4] - 1;
            r[8] = r[3] - 1;
            c.ctr = r[5];
            do {
                r[9] = rt::g_mem[++r[7]];
                rt::g_mem[++r[8]] = static_cast<uint8_t>(r[9]);
            } while (++g_checks, --c.ctr != 0);
            return;
        }
        r[10] &= 7;
        cr0_record(c, r[10]);
        if (r[10] != 0) {
            r[6] = 8;
            r[9] = r[6] - r[9];
            r[8] = r[3];
            c.ctr = r[9];
            r[5] -= r[9];
            copy(r[4], r[8], 1);
        }
        r[6] = r[5] >> 5;
        c.ctr = r[6];
        do {
            for (unsigned i = 0; i < 4; ++i) c.f[1 + i] = std::bit_cast<double>(load64(c, r[4] + 8 * i));
            r[4] += 32;
            for (unsigned i = 0; i < 4; ++i) store64(c, r[8] + 8 * i, std::bit_cast<uint64_t>(c.f[1 + i]));
            r[8] += 32;
        } while (++g_checks, --c.ctr != 0);
        r[6] = r[5] & 31;
        cr0_record(c, r[6]);
        if (r[6] == 0) return;
        r[4] -= 1;
        c.ctr = r[6];
        r[8] -= 1;
        do {
            r[9] = rt::g_mem[++r[4]];
            rt::g_mem[++r[8]] = static_cast<uint8_t>(r[9]);
        } while (++g_checks, --c.ctr != 0);
        return;
    }
    r[4] += r[5];
    r[12] = r[3] + r[5];
    r[6] = 128;
    set_field(c, 5, rt::cmpu(r[5], r[6], c.xer));
    if (r[5] < 128) return;
    r[9] = r[4] & 7;
    r[10] = r[12] & 7;
    r[11] = r[10] ^ r[9];
    cr0_record(c, r[11]);
    if (r[11] != 0) {
        c.ctr = r[5];
        copy(r[4], r[12], -1);
        return;
    }
    r[10] &= 7;
    cr0_record(c, r[10]);
    if (r[10] != 0) {
        c.ctr = r[10];
        copy(r[4], r[12], -1);
    }
    r[5] -= r[10];
    r[6] = r[5] >> 5;
    c.ctr = r[6];
    do {
        for (unsigned i = 0; i < 4; ++i) c.f[1 + i] = std::bit_cast<double>(load64(c, r[4] - 8 * (i + 1)));
        r[4] -= 32;
        for (unsigned i = 0; i < 4; ++i) store64(c, r[12] - 8 * (i + 1), std::bit_cast<uint64_t>(c.f[1 + i]));
        r[12] -= 32;
    } while (++g_checks, --c.ctr != 0);
    r[6] = r[5] & 31;
    cr0_record(c, r[6]);
    if (r[6] == 0) return;
    c.ctr = r[6];
    copy(r[4], r[12], -1);
}

// The RVL SDK's __fill_mem (memset's body): bytes to a word boundary, eight words at a
// time, single words, then the last bytes.
void fill_mem_rvl(rt::Context& c) {
    auto& r = c.r;
    set_field(c, 0, rt::cmpu(r[5], 32, c.xer));
    r[7] = r[4] & 0xFF;
    r[6] = r[3] - 1;
    if (r[5] >= 32) {
        r[0] = ~r[6] & 3;
        cr0_record(c, r[0]);
        if (r[0] != 0) {
            r[5] -= r[0];
            do {
                decrement(c, r[0]);
                rt::g_mem[++r[6]] = static_cast<uint8_t>(r[7]);
            } while (++g_checks, r[0] != 0);
        }
        set_field(c, 0, rt::cmps(r[7], 0, c.xer));
        if (r[7] != 0) {
            r[4] = rotl(r[7], 8) & 0xFFFFFF00u;
            r[3] = rotl(r[7], 24) & 0xFF000000u;
            r[0] = rotl(r[7], 16) & 0xFFFF0000u;
            r[4] = r[7] | r[4];
            r[0] = r[3] | r[0];
            r[7] = r[4] | r[0];
        }
        r[0] = r[5] >> 5;
        cr0_record(c, r[0]);
        r[3] = r[6] - 3;
        if (r[0] != 0) {
            do {
                store32(c, r[3] + 4, r[7]);
                decrement(c, r[0]);
                for (uint32_t k = 8; k < 32; k += 4) store32(c, r[3] + k, r[7]);
                r[3] += 32;
                store32(c, r[3], r[7]);
            } while (++g_checks, r[0] != 0);
        }
        r[0] = (r[5] >> 2) & 7;
        cr0_record(c, r[0]);
        if (r[0] != 0) {
            do {
                decrement(c, r[0]);
                r[3] += 4;
                store32(c, r[3], r[7]);
            } while (++g_checks, r[0] != 0);
        }
        r[6] = r[3] + 3;
        r[5] &= 3;
    }
    set_field(c, 0, rt::cmps(r[5], 0, c.xer));
    if (r[5] == 0) return;
    do {
        decrement(c, r[5]);
        rt::g_mem[++r[6]] = static_cast<uint8_t>(r[7]);
    } while (++g_checks, r[5] != 0);
}

void strlen(rt::Context& c) {
    auto& r = c.r;
    r[4] = r[3] - 1;
    r[3] = UINT32_MAX;
    do {
        r[0] = rt::g_mem[++r[4]];
        r[3] += 1;
        set_field(c, 0, rt::cmps(r[0], 0, c.xer));
    } while (++g_checks, r[0] != 0);
}

void memcmp(rt::Context& c) {
    auto& r = c.r;
    r[7] = r[4] - 1;
    r[6] = r[3] - 1;
    r[4] = r[5] + 1;
    for (;;) {
        decrement(c, r[4]);
        ++g_checks;
        if (r[4] == 0) {
            r[3] = 0;
            return;
        }
        r[3] = rt::g_mem[++r[6]];
        r[0] = rt::g_mem[++r[7]];
        set_field(c, 0, rt::cmpu(r[3], r[0], c.xer));
        if (r[3] == r[0]) continue;
        r[4] = rt::g_mem[r[6]];
        r[3] = 1;
        r[0] = rt::g_mem[r[7]];
        set_field(c, 0, rt::cmpu(r[4], r[0], c.xer));
        if (r[4] < r[0]) r[3] = UINT32_MAX;
        return;
    }
}

void strncmp(rt::Context& c) {
    auto& r = c.r;
    r[3] -= 1;
    r[4] -= 1;
    r[6] = r[5] + 1;
    for (;;) {
        decrement(c, r[6]);
        ++g_checks;
        if (r[6] == 0) break;
        r[0] = rt::g_mem[++r[3]];
        r[5] = rt::g_mem[++r[4]];
        set_field(c, 0, rt::cmpu(r[0], r[5], c.xer));
        if (r[0] != r[5]) {
            r[3] = r[0] - r[5];
            return;
        }
        set_field(c, 0, rt::cmps(r[0], 0, c.xer));
        if (r[0] == 0) break;
    }
    r[3] = 0;
}

}  // namespace sdk_model


std::string context_difference(const rt::Context& a, const rt::Context& b) {
    for (unsigned n = 0; n < 32; ++n)
        if (a.r[n] != b.r[n]) return std::format("r{} {:08X} vs {:08X}", n, a.r[n], b.r[n]);
    if (a.cr != b.cr) return std::format("cr {:08X} vs {:08X}", a.cr, b.cr);
    if (a.xer != b.xer) return std::format("xer {:08X} vs {:08X}", a.xer, b.xer);
    if (a.ctr != b.ctr) return std::format("ctr {:08X} vs {:08X}", a.ctr, b.ctr);
    if (a.lr != b.lr || a.ret != b.ret) return std::format("lr/ret {:08X}/{:08X} vs {:08X}/{:08X}", a.lr, a.ret, b.lr, b.ret);
    for (unsigned n = 0; n < 32; ++n) {
        if (std::bit_cast<uint64_t>(a.f[n]) != std::bit_cast<uint64_t>(b.f[n])) return std::format("f{}", n);
        if (std::bit_cast<uint64_t>(a.ps1[n]) != std::bit_cast<uint64_t>(b.ps1[n])) return std::format("f{} ps1", n);
    }
    return {};
}

void test_native_memory_model() {
    // Windows of the banks, two ending where the bank does (an access past them faults).
    struct Window {
        uint32_t lo, hi, bank_end;
    };
    static constexpr Window windows[] = {{0x80100000u, 0x80110000u, 0x81800000u},
                                         {0x817F0000u, 0x81800000u, 0x81800000u},
                                         {0x90100000u, 0x90110000u, 0x94000000u},
                                         {0x93FF0000u, 0x94000000u, 0x94000000u}};
    std::vector<uint8_t> banks[std::size(windows)];
    for (auto& bank : banks) bank.resize(0x10000);
    auto* const saved_mem = rt::g_mem;
    const uint32_t saved_tick = rt::g_poll_tick;
    const bool saved_irq = rt::g_irq_pending.load();

    enum Kind { kCopy, kFill, kString, kCompare, kStringCompare };
    struct Routine {
        const char* name;
        bool (*native)(rt::Context&);
        void (*model)(rt::Context&);
        Kind kind;
        uint32_t min_size;
    };
    static constexpr Routine routines[] = {
        {"memcpy", rt::try_native_memcpy, sdk_model::memcpy_2009, kCopy, 128},
        {"fill_mem", rt::try_native_fill_mem, sdk_model::fill_mem_rvl, kFill, 32},
        {"strlen", rt::try_native_strlen, sdk_model::strlen, kString, 0},
        {"memcmp", rt::try_native_memcmp, sdk_model::memcmp, kCompare, 1},
        {"strncmp", rt::try_native_strncmp, sdk_model::strncmp, kStringCompare, 1},
    };
    std::mt19937 rng(20261209);
    auto below = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    std::vector<uint8_t> before, after;
    for (const Routine& routine : routines) {
        unsigned failed = 0, accepted = 0;
        for (unsigned trial = 0; trial < 3000 && failed < 3; ++trial) {
            const unsigned which = below(std::size(windows));
            const Window& w = windows[which];
            rt::g_mem = banks[which].data() - w.lo;
            const uint32_t room = w.hi - w.lo;
            // The size: often just above the native path's minimum, sometimes below it, and
            // mostly short enough to come before the next timer poll.
            uint32_t size = below(4) == 0 ? routine.min_size + below(80) : below(8) == 0 ? below(routine.min_size + 1) : below(1500);
            if (routine.kind == kString) size = below(3) == 0 ? below(40) : below(1000);
            // The first range; the second near it (overlapping, for copies) or anywhere in the
            // window; or one ending at the bank's end, or just past it.
            uint32_t a = w.lo + 64 + below(room - size - 128);
            uint32_t b = below(2) ? a + below(96) - 48 : w.lo + 64 + below(room - size - 128);
            if (b < w.lo || b > w.hi - size) b = a;
            if (w.hi == w.bank_end && below(3) == 0)
                a = w.hi - size - below(3) + (routine.kind != kString && below(4) == 0 ? 3 : 0);
            if (below(2)) std::swap(a, b);
            const bool two = routine.kind == kCopy || routine.kind == kCompare || routine.kind == kStringCompare;
            const bool past_end = (two ? std::max(a, b) : a) > w.hi - size;
            const bool uncached = below(40) == 0;

            rt::Context c0{};
            for (uint32_t& r : c0.r) r = static_cast<uint32_t>(rng());
            c0.cr = static_cast<uint32_t>(rng());
            c0.xer = static_cast<uint32_t>(rng()) & 0xE000007Fu;
            c0.ctr = static_cast<uint32_t>(rng());
            c0.lr = static_cast<uint32_t>(rng());
            c0.ret = static_cast<uint32_t>(rng());
            for (unsigned n = 0; n < 32; ++n) {
                c0.f[n] = std::bit_cast<double>((uint64_t{rng()} << 32) | rng());
                c0.ps1[n] = std::bit_cast<double>((uint64_t{rng()} << 32) | rng());
            }
            uint8_t* const m = rt::g_mem;
            // The bytes the routine may see, with the ranges' surroundings, in the window.
            const uint32_t low = two ? std::min(a, b) : a;
            const uint32_t span_lo = low - std::min(low - w.lo, 32u);
            const uint32_t span_hi = std::min(w.hi, std::max(a, two ? b : a) + size + 32);
            for (uint32_t x = span_lo; x < span_hi; ++x) m[x] = static_cast<uint8_t>(rng());
            bool expect = size >= routine.min_size && !past_end;
            switch (routine.kind) {
            case kCopy:
                if (a == b) expect = false;  // (the copy returns at once)
                break;
            case kFill:
                c0.r[3] = a, c0.r[5] = size;
                if (below(4) == 0) c0.r[4] &= ~0xFFu;
                break;
            case kString:
                // A terminator at `size`, or none before the bank's end.
                for (uint32_t x = a; x < a + size; ++x) m[x] |= m[x] ? 0 : 0x20;
                if (a + size < w.hi) m[a + size] = 0;
                else expect = false;
                if (w.hi == w.bank_end && below(4) == 0) {
                    for (uint32_t x = a; x < w.hi; ++x) m[x] |= m[x] ? 0 : 1;
                    expect = false;
                }
                c0.r[3] = a;
                break;
            case kCompare:
            case kStringCompare:
                if (past_end) break;
                std::memmove(m + b, m + a, size);
                if (routine.kind == kStringCompare)
                    for (uint32_t x = 0; x < size; ++x) m[a + x] = m[b + x] = std::max<uint8_t>(m[a + x], 1);
                if (size && below(3)) m[b + below(size)] ^= static_cast<uint8_t>(1 + below(255));  // a difference
                if (size && routine.kind == kStringCompare && below(2)) m[a + below(size)] = 0;   // a terminator
                if (size && routine.kind == kStringCompare && below(3) == 0) m[b + below(size)] = 0;
                break;
            }
            if (two) c0.r[3] = routine.kind == kCopy ? b : a, c0.r[4] = routine.kind == kCopy ? a : b, c0.r[5] = size;
            if (uncached) {
                c0.r[3] += 0x40000000u;
                expect = false;
            }

            before.assign(m + span_lo, m + span_hi);
            // The model first, for the safe points it passes: a native path that would pass a
            // timer poll, or any with an interrupt pending, declines.
            rt::Context model = c0;
            sdk_model::g_checks = 0;
            if (expect) {
                routine.model(model);
                model.ret = model.lr;
            }
            std::vector<uint8_t> modelled(m + span_lo, m + span_hi);
            std::memcpy(m + span_lo, before.data(), before.size());
            const uint32_t tick = below(4) == 0 ? 1024 - std::min(sdk_model::g_checks + below(3), 1024u) : static_cast<uint32_t>(rng());
            const bool irq = below(30) == 0;
            if (expect && (irq || (tick & 1023u) + sdk_model::g_checks >= 1024)) expect = false;
            rt::g_poll_tick = tick;
            rt::g_irq_pending = irq;

            rt::Context native = c0;
            const bool took = routine.native(native);
            after.assign(m + span_lo, m + span_hi);
            std::string why;
            if (took != expect) {
                why = std::format("native path {} (expected {})", took ? "taken" : "declined", expect ? "taken" : "declined");
            } else if (!took) {
                why = context_difference(native, c0);
                if (why.empty() && after != before) why = "memory changed";
                if (why.empty() && rt::g_poll_tick != tick) why = "poll counter changed";
            } else {
                ++accepted;
                why = context_difference(native, model);
                if (why.empty() && after != modelled) why = "memory differs";
                if (why.empty() && rt::g_poll_tick != tick + sdk_model::g_checks)
                    why = std::format("{} safe points passed, the routine passes {}", rt::g_poll_tick - tick, sdk_model::g_checks);
            }
            if (!why.empty()) {
                ++failed;
                std::println(stderr, "native {}: trial {}: {:08X} {:08X} {}: {}", routine.name, trial, c0.r[3], c0.r[4], c0.r[5], why);
                ++failures;
            }
        }
        CHECK(accepted > 500);  // (the cases above reach the native paths)
    }
    rt::g_irq_pending = saved_irq;
    rt::g_poll_tick = saved_tick;
    rt::g_mem = saved_mem;
}

void test_runtime() {
    // add3: carry out and signed overflow.
    auto s = rt::add3(0xFFFFFFFFu, 1, 0);
    CHECK(s.v == 0 && s.carry == 1 && !s.ov);
    s = rt::add3(0x7FFFFFFFu, 1, 0);
    CHECK(s.v == 0x80000000u && s.carry == 0 && s.ov);
    s = rt::add3(~5u, 7, 1);  // subf: 7 - 5
    CHECK(s.v == 2 && s.carry == 1);
    s = rt::add3(~7u, 5, 1);  // 5 - 7 borrows: CA = 0
    CHECK(s.v == 0xFFFFFFFEu && s.carry == 0);
    s = rt::add3(~0x80000000u, 0, 1);  // neg 0x80000000 overflows
    CHECK(s.v == 0x80000000u && s.ov);
    // Broadway's divide-by-zero and overflow results.
    CHECK(rt::divw(7, 0) == 0 && rt::divw(0xFFFFFFF9u, 0) == 0xFFFFFFFFu);
    CHECK(rt::divw(0x80000000u, 0xFFFFFFFFu) == 0xFFFFFFFFu && rt::divw_ov(0x80000000u, 0xFFFFFFFFu));
    CHECK(rt::divw(0xFFFFFFF9u, 2) == 0xFFFFFFFDu);  // -7 / 2 = -3, truncated
    CHECK(rt::divwu(7, 0) == 0 && rt::divwu(0xFFFFFFFFu, 2) == 0x7FFFFFFFu);
    CHECK(rt::mulhw(0xFFFFFFFFu, 0xFFFFFFFFu) == 0 && rt::mulhwu(0xFFFFFFFFu, 0xFFFFFFFFu) == 0xFFFFFFFEu);
    CHECK(rt::mullw_ov(0x10000u, 0x8000u) && !rt::mullw_ov(0xFFFFFFFFu, 0x7FFFFFFFu));
    // Shifts by 32-63 give 0 (or all sign bits); only bits 0-5 of the count matter.
    CHECK(rt::slw(1, 32) == 0 && rt::slw(1, 31) == 0x80000000u && rt::slw(1, 64) == 1);
    CHECK(rt::srw(0x80000000u, 63) == 0 && rt::srw(0x80000000u, 31) == 1);
    auto a = rt::sraw(0x80000001u, 1);
    CHECK(a.v == 0xC0000000u && a.carry == 1);  // negative, a 1 shifted out
    a = rt::sraw(0x80000000u, 1);
    CHECK(a.v == 0xC0000000u && a.carry == 0);  // nothing lost
    a = rt::sraw(0x80000000u, 40);
    CHECK(a.v == 0xFFFFFFFFu && a.carry == 1);
    a = rt::sraw(0x7FFFFFFFu, 40);
    CHECK(a.v == 0 && a.carry == 0);
    // Condition register: field layout, SO from XER.
    CHECK(rt::cmps(0xFFFFFFFFu, 1, 0) == rt::kLt && rt::cmpu(0xFFFFFFFFu, 1, 0) == rt::kGt);
    CHECK(rt::cmps(3, 3, rt::kXerSo) == (rt::kEq | rt::kSo));
    CHECK(rt::set_crf(0, 0, rt::kLt) == 0x80000000u && rt::set_crf(0, 7, rt::kSo) == 1);
    CHECK(rt::set_cr0(0x0FFFFFFFu, 0, 0) == 0x2FFFFFFFu);
    CHECK(rt::crb(0x20000000u, 2) == 1 && rt::set_crb(0, 31, 1) == 1);
    CHECK(rt::set_ov(0, true) == (rt::kXerOv | rt::kXerSo) && rt::set_ov(rt::kXerOv | rt::kXerSo, false) == rt::kXerSo);
    CHECK(rt::ca(rt::set_ca(0, 1)) == 1);

    // Big-endian guest memory over a little-endian host.
    std::vector<uint8_t> mem(64, 0);
    uint8_t* saved = rt::g_mem;
    rt::g_mem = mem.data() - 0x100;  // guest 0x100 is mem[0]
    rt::st32(0x100, 0x11223344u);
    CHECK(mem[0] == 0x11 && mem[3] == 0x44 && rt::ld32(0x100) == 0x11223344u);
    CHECK(rt::ld16(0x102) == 0x3344 && rt::ld8(0x101) == 0x22);
    CHECK(rt::ld32r(0x100) == 0x44332211u && rt::ld16r(0x100) == 0x2211);
    rt::st16(0x104, 0xFFFE);
    CHECK(rt::lha(0x104) == 0xFFFFFFFEu);
    rt::st32(0x120, 0xFFFFFFFFu);
    rt::dcbz(0x13F);  // zeroes the block 0x120-0x13F
    CHECK(rt::ld32(0x120) == 0 && rt::ld32(0x13C) == 0 && rt::ld32(0x100) == 0x11223344u);
    rt::g_mem = saved;
}

// ---------------------------------------------------------------- estimates
// frsqrte and fres: exact where the architecture defines them, a stop
// wherever Broadway's table would be needed.
void test_estimates() {
    using rt::bits;
    const double inf = HUGE_VAL;
    CHECK(rt::frsqrte(0.0, 0) == inf && rt::frsqrte(-0.0, 0) == -inf);
    CHECK(rt::frsqrte(inf, 0) == 0.0 && !std::signbit(rt::frsqrte(inf, 0)));
    CHECK(bits(rt::frsqrte(-2.0, 0)) == 0x7FF8000000000000ull && bits(rt::frsqrte(-inf, 0)) == 0x7FF8000000000000ull);
    CHECK(bits(rt::frsqrte(rt::dbl(0x7FF0000000000001ull), 0)) == 0x7FF8000000000001ull);  // quietened
    CHECK(rt::frsqrte(rt::dbl(1), 0) == inf);                                             // a denormal is a zero (NI)
    CHECK(rt::fres(0.0, 0) == inf && rt::fres(-0.0, 0) == -inf);
    CHECK(rt::fres(-inf, 0) == 0.0 && std::signbit(rt::fres(-inf, 0)));
    CHECK(bits(rt::fres(rt::dbl(0x7FF0000000000001ull), 0)) == 0x7FF8000000000000ull);  // quietened, rounded to single
    CHECK(bits(rt::fres(rt::dbl(0xFFF8000080000000ull), 0)) == 0xFFF8000080000000ull);
    bool stopped = false;
    try {
        rt::frsqrte(4.0, 0x80001234u);
    } catch (const rt::Stop& s) {
        stopped = s.kind == rt::Stop::Unsupported && s.pc == 0x80001234u;
    }
    CHECK(stopped);
    stopped = false;
    try {
        rt::fres(3.0, 0x80001238u);
    } catch (const rt::Stop& s) {
        stopped = s.kind == rt::Stop::Unsupported && s.pc == 0x80001238u;
    }
    CHECK(stopped);
    // The runtime's approximation (QILIN_APPROX_ESTIMATES): 12 fraction bits,
    // rounded to nearest, so within IBM's stated 1/4096 relative accuracy.
    CHECK(bits(rt::estimate_12(1.0)) == bits(1.0));
    CHECK((bits(rt::estimate_12(1.0 / 3.0)) & ((1ull << 40) - 1)) == 0);
    CHECK(rt::estimate_12(2.0 - 0x1p-20) == 2.0);  // rounding carries into the exponent
    for (double x = 0.01; x < 1000.0; x *= 1.37) {
        const double exact = 1.0 / std::sqrt(x), e = rt::estimate_12(exact);
        CHECK(std::fabs(e - exact) / exact <= 1.0 / 4096.0);
    }
}

// ---------------------------------------------------------------- library plan

void test_libraries() {
    // The PAL build's plan (builds.cpp; build_test.cpp checks every build's).
    const Build& pal = *build_named("SOMP01");
    const auto lib_at = [&](uint32_t addr) { return qilin::library_at(pal, addr); };
    const auto plan_of = [&](uint32_t addr, std::string_view name, std::string_view unit) {
        return qilin::runtime_plan(pal, addr, name, unit);
    };
    // In address order, without overlaps: library_at searches by that.
    const auto libs = pal.libraries;
    CHECK(!libs.empty());
    for (size_t i = 0; i < libs.size(); ++i) {
        CHECK(libs[i].lo < libs[i].hi);
        if (i) CHECK(libs[i - 1].hi <= libs[i].lo);
    }
    const Library* game = lib_at(0x80038314u);
    CHECK(game && game->name == "game" && game->plan == Plan::Lift);
    const Library* os = lib_at(0x800DB3A0u);
    CHECK(os && os->name == "os" && os->plan == Plan::Replace);
    CHECK(lib_at(0x800DA8E0u) == os && lib_at(0x800E81F8u) == os);  // first and last word
    CHECK(lib_at(0x800DA8DCu)->name == "base");
    const Library* trk = lib_at(0x80115FCCu);
    CHECK(trk && trk->plan == Plan::Drop);
    CHECK(lib_at(0x80006800u) == nullptr);  // extab, between .init and .text
    CHECK(lib_at(0x7FFFFFFFu) == nullptr && lib_at(0x801F968Cu) == nullptr);
    CHECK(lift_anyway("exit") && lift_anyway("__init_cpp") && !lift_anyway("OSInit") && !lift_anyway(""));
    for (std::string_view n : lift_anyway_names()) CHECK(lift_anyway(n));
    for (std::string_view n : lift_unit_names()) CHECK(lift_unit(n));
    // The runtime's plan: library, then unit, then the exceptions by name.
    CHECK(plan_of(0x80038314u, "main", "Game/main.cpp") == Plan::Lift);
    CHECK(plan_of(0x800DB3A0u, "OSInit", "revolution/os/OS.c") == Plan::Replace);
    CHECK(plan_of(0x800E28B0u, "OSInitMutex", "revolution/os/OSMutex.c") == Plan::Lift);    // a lifted unit
    CHECK(plan_of(0x800E46E0u, "SelectThread", "revolution/os/OSThread.c") == Plan::Replace);  // native in it
    CHECK(plan_of(0x800E81B0u, "exit", "revolution/os/__ppc_eabi_init.c") == Plan::Lift);    // by name
    CHECK(plan_of(0x80115FCCu, "x", "") == Plan::Drop);
    CHECK(!plan_of(0x80006800u, "x", ""));

    // The PAL symbol list, as port_symbols.py writes it.
    const auto path = std::filesystem::temp_directory_path() / std::format("qilin_test_symbols-{}.txt", std::random_device{}());
    {
        std::ofstream f(path);
        f << "main = .text:0x80038314; // size:0x14C us:0x80038204 match:anchored unit:Game/main.cpp\n"
             "__start = .init:0x80004050; // size:0x168\n"
             "a line that is not a symbol\n"
             "__save_gpr.part2 = .text:0x80105000; // size:0x4\n";
    }
    const auto names = load_symbols(path);
    CHECK(names.size() == 3 && names.at(0x80038314u).name == "main" && names.at(0x80004050u).name == "__start");
    CHECK(names.at(0x80038314u).unit == "Game/main.cpp" && names.at(0x80004050u).unit.empty());
    CHECK(names.at(0x80105000u).name == "__save_gpr.part2");
    std::filesystem::remove(path);
    bool threw = false;
    try {
        load_symbols(path);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

// ---------------------------------------------------------------- native registry

QILIN_NATIVE(TestDouble) { c.r[3] *= 2; }
// One the game hasn't: left out, and the rest bind.
QILIN_NATIVE_OPTIONAL(TestNotInTheGame) { c.r[3] = 0; }

void test_natives() {
    CHECK(rt::bind_natives() && rt::natives_bound() == 1);
    rt::Context c;
    c.r[3] = 21;
    c.lr = 0x80001234u;
    rt::native(c, 0);
    CHECK(c.r[3] == 42 && c.ret == 0x80001234u);  // returns to the caller, as a blr
    // A replaced function without native code stops, naming itself and the caller.
    bool stopped = false;
    try {
        rt::native(c, 1);
    } catch (const rt::Stop& s) {
        stopped = s.kind == rt::Stop::Unregistered && s.pc == 0x80002000u && s.value == 0x80001234u;
    }
    CHECK(stopped);
    CHECK(rt::symbol_at(0x80001000u) && std::string_view(rt::symbol_at(0x80001000u)->name) == "TestDouble");
    CHECK(rt::symbol_at(0x80001004u) == nullptr);
    CHECK(rt::symbol_containing(0x80001004u) == rt::symbol_at(0x80001000u));
    CHECK(rt::symbol_containing(0x80000050u) == nullptr);
    CHECK(rt::symbol_address("alpha") == 0x80000100u);
    CHECK(rt::symbol_address("twice") == 0 && rt::symbol_address("absent") == 0);  // ambiguous, missing
}

}  // namespace

// What `qilin lift --runtime` generates, for test_natives.
namespace qilin::rt {
extern const NativeEntry g_natives[] = {{0x80001000u, "TestDouble", "os"}, {0x80002000u, "TestMissing", "gx"}};
extern const size_t g_native_count = 2;
extern const Symbol g_symbols[] = {{0x80000100u, "alpha"},
                                   {0x80001000u, "TestDouble"},
                                   {0x80002000u, "TestMissing"},
                                   {0x80003000u, "twice"},
                                   {0x80003100u, "twice"}};
extern const size_t g_symbol_count = 5;
// The function table isn't linked into the tests: native.cpp's call_guest
// would stop at any call.
void call(Context&, uint32_t target, uint32_t from) { bad_jump(from, target); }
}  // namespace qilin::rt

namespace {

// ---------------------------------------------------------------- GX textures
// Synthetic tiles in GX's documented layouts, decoded to RGBA8.
// A viewport the device can take, at the internal scale (gx.hpp): the game's own, up to 8x, fit the
// least a Vulkan device has; XF registers left wild (not a number, or millions of pixels across)
// don't, and that draw is skipped rather than handed to Vulkan.
void test_viewports() {
    namespace gx = qilin::rt::gx;
    const uint32_t most[2] = {4096, 4096};
    const float bounds[2] = {-8192, 8191}, nan = std::numeric_limits<float>::quiet_NaN();
    const float whole[6] = {0, 0, 640, 528, 1, 0}, wide[6] = {-160, 0, 960, 528, 0, 1};
    CHECK(gx::viewport_fits(whole, 1, most, bounds) && gx::viewport_fits(whole, 6, most, bounds) && gx::viewport_fits(wide, 4, most, bounds));
    CHECK(!gx::viewport_fits(whole, 8, most, bounds));  // (5120 across: past the least device's 4096)
    const float wild[][6] = {{nan, 0, 640, 528, 1, 0}, {0, 0, nan, 528, 1, 0}, {0, 0, 640, 528, nan, 0}, {0, 0, 640, 528, 1, nan},
                             {0, 0, 1.0e7f, 528, 1, 0}, {-4.0e6f, 0, 640, 528, 1, 0}, {0, 0, std::numeric_limits<float>::infinity(), 528, 1, 0},
                             {0, 0, 0, 528, 1, 0}};
    for (const auto& v : wild) CHECK(!gx::viewport_fits(v, 1, most, bounds));
    // Upside down (a negative height): its rows from y + h to y, checked as such.
    const float flipped[6] = {0, 528, 640, -528, 0, 1}, flipped_out[6] = {0, -8000, 640, -528, 0, 1};
    CHECK(gx::viewport_fits(flipped, 1, most, bounds) && !gx::viewport_fits(flipped_out, 1, most, bounds));
}

// Saving the pipelines into a folder that can't take them (gx.hpp): told once, at the third
// failure in a row, then never tried again; a save that works in between starts the count again.
void test_pipeline_save_failures() {
    qilin::rt::gx::SaveFailures s;
    CHECK(!s.record(false));
    CHECK(!s.record(true));
    CHECK(!s.record(false));
    CHECK(!s.record(false));
    CHECK(s.record(false));
    CHECK(!s.record(false));
    CHECK(!s.record(true));
    CHECK(s.given_up());
}

// The texture cache's bound (gx.hpp): textures at new places each frame keep no more than
// kTextureCacheEntries, large ones no more than kTextureCacheBytes, and what the frame just ended
// drew always stays.
void test_texture_cache_bound() {
    namespace gx = qilin::rt::gx;
    std::vector<gx::CachedTexture> cache;
    size_t most = 0;
    bool kept_last = true;
    const auto run = [&](unsigned frames, unsigned per_frame, uint64_t bytes) {
        cache.clear(), most = 0;
        for (uint64_t f = 1; f <= frames; ++f) {
            std::vector<size_t> drop = gx::textures_past_bound(cache, f);  // as frame f begins
            std::sort(drop.begin(), drop.end(), std::greater<>());
            for (const size_t i : drop) {
                if (cache[i].last_used + 1 >= f) kept_last = false;
                cache.erase(cache.begin() + std::ptrdiff_t(i));
            }
            for (unsigned k = 0; k < per_frame; ++k) cache.push_back({f, bytes});
            most = std::max(most, cache.size());
        }
    };
    run(500, 6, 256);  // 3000 small textures in 500 frames
    CHECK(most <= gx::kTextureCacheEntries + 6 && kept_last);
    run(200, 1, uint64_t(1024) * 1024 * 4 * 4 / 3);  // a large one at a new place each frame
    uint64_t total = 0;
    for (const auto& t : cache) total += t.bytes;
    CHECK(total <= gx::kTextureCacheBytes + uint64_t(1024) * 1024 * 4 * 4 / 3 && kept_last);
    // Within both bounds nothing goes; a scene that draws more than the bound keeps it all.
    std::vector<gx::CachedTexture> within(gx::kTextureCacheEntries, gx::CachedTexture{1, 4096});
    CHECK(gx::textures_past_bound(within, 1000).empty());
    std::vector<gx::CachedTexture> scene(3000, gx::CachedTexture{9, 4096});
    CHECK(gx::textures_past_bound(scene, 10).empty());
    // Past it, the least recently drawn go first, down to three quarters.
    scene[5].last_used = 2, scene[7].last_used = 1;
    const std::vector<size_t> drop = gx::textures_past_bound(scene, 11);
    CHECK(drop.size() == 3000 - gx::kTextureCacheEntries / 4 * 3 && drop[0] == 7 && drop[1] == 5);
}

// An EFB copy is what a texture read at its address shows only when the read takes the copy's
// bytes: the same size, in a format of the same texel size (gx.hpp's copy_serves).
void test_copy_reads() {
    namespace gx = qilin::rt::gx;
    const uint32_t i8 = gx::texture_bytes(gx::kTexI8, 64, 64), rgba8 = gx::texture_bytes(gx::kTexRgba8, 64, 64);
    const uint32_t rgb565 = gx::texture_bytes(gx::kTexRgb565, 64, 64);
    CHECK(gx::copy_serves(i8, 64, 64, gx::kTexI8, 64, 64) && gx::copy_serves(rgba8, 64, 64, gx::kTexRgba8, 64, 64));
    CHECK(gx::copy_serves(i8, 64, 64, gx::kTexC8, 64, 64));            // (an 8-bit copy read through a palette)
    CHECK(gx::copy_serves(rgb565, 64, 64, gx::kTexRgb5A3, 64, 64));    // (the same 16-bit texels)
    CHECK(!gx::copy_serves(i8, 64, 64, gx::kTexRgba8, 64, 64));        // four times the bytes: past the copy
    CHECK(!gx::copy_serves(rgba8, 64, 64, gx::kTexI4, 64, 64));        // an eighth of them, in another layout
    CHECK(!gx::copy_serves(rgb565, 64, 64, gx::kTexI8, 64, 64));
    CHECK(!gx::copy_serves(i8, 64, 64, gx::kTexI8, 32, 64) && !gx::copy_serves(i8, 64, 64, gx::kTexI8, 64, 32));
    // What a copy writes: as much as its source, its rows as far apart as the texture's.
    const auto shape = [](uint32_t format, uint16_t w, uint16_t h, uint32_t dst_w, uint32_t dst_h, bool half = false, uint16_t x = 0) {
        const uint16_t src[4] = {x, 0, w, h};
        const gx::CopyShape c = gx::copy_shape(format, src, dst_w, dst_h, half, 640, 528);
        return std::array<uint32_t, 5>{c.w, c.h, c.row, c.stride, c.bytes};
    };
    using Shape = std::array<uint32_t, 5>;
    CHECK(shape(gx::kTexRgba8, 64, 64, 64, 64) == Shape({64, 64, 1024, 1024, rgba8}));
    CHECK(shape(gx::kTexI8, 128, 128, 64, 64, true) == Shape({64, 64, 256, 256, i8}));
    CHECK(shape(gx::kTexRgb565, 32, 16, 64, 64) == Shape({32, 16, 256, 512, 3 * 512 + 256}));  // (into a corner)
    CHECK(shape(gx::kTexRgb565, 128, 16, 64, 64) == Shape({64, 16, 512, 512, 4 * 512}));       // (each row's end written over)
    CHECK(shape(gx::kTexI8, 60, 30, 64, 32)[0] == 64 && shape(gx::kTexI8, 60, 30, 64, 32)[1] == 32);  // (whole tiles)
    CHECK(shape(gx::kTexI8, 60, 30, 64, 32, false, 580)[0] == 60);                                     // (the EFB ends there)
    CHECK(shape(gx::kTexI8, 0, 30, 64, 32)[0] == 0);
    // By a list's stride: never more bytes than the console writes.
    const auto listed = [](uint16_t w, uint16_t h, uint32_t stride) {
        const uint16_t src[4] = {0, 0, w, h};
        const gx::CopyShape c = gx::copy_shape(gx::kTexRgba8, src, w, h, false, 640, 528, stride);
        return std::array<uint32_t, 6>{c.w, c.h, c.row, c.stride, c.bytes, c.sure};
    };
    using Listed = std::array<uint32_t, 6>;
    CHECK(listed(16, 16, 512) == Listed({16, 16, 256, 512, 3 * 512 + 256, 3 * 512 + 256}));
    CHECK(listed(16, 16, 128) == Listed({8, 16, 128, 128, 512, 512}));                         // (narrower: each row's end written over)
    CHECK(listed(16, 16, 32) == Listed({4, 16, 64, 32, 3 * 32 + 64, 3 * 32 + 64}));
    CHECK(listed(16, 16, gx::kCopyStrideUnset) == Listed({16, 16, 256, 256, 1024, 256}));
    CHECK(listed(16, 16, 32736)[4] == 3 * 32736 + 256);
    // Nothing: no size, outside the EFB, half of one texel, no texture.
    CHECK(shape(gx::kTexI8, 30, 0, 64, 32)[0] == 0 && shape(gx::kTexI8, 30, 30, 64, 32, false, 620)[0] == 0 && shape(gx::kTexI8, 1, 30, 8, 16, true)[0] == 0 &&
          shape(gx::kTexI8, 30, 30, 0, 32)[0] == 0);
    // A copy over all of another: within its rows where others lie between them, anywhere where none do.
    const gx::CopyShape apart{16, 16, 256, 512, 3 * 512 + 256, 3 * 512 + 256}, close{16, 16, 256, 256, 1024, 1024};
    CHECK(gx::copy_covers(0x1000, apart, 0x1000, 128, 512, 2 * 512 + 128) && gx::copy_covers(0x1000, apart, 0x1000 + 512 + 64, 128, 512, 512 + 128));
    CHECK(!gx::copy_covers(0x1000, apart, 0x1000 + 192, 128, 512, 512 + 128) && !gx::copy_covers(0x1000, apart, 0x1000, 256, 512, 4 * 512 + 256));
    CHECK(!gx::copy_covers(0x1000, apart, 0x1000, 128, 128, 1024) && gx::copy_covers(0x1000, close, 0x1000, 128, 128, 1024));
    CHECK(!gx::copy_covers(0x1000, close, 0xF80, 128, 128, 256));
    CHECK(gx::composite_scale(1024, 1024, 8, 16384) == 5 && gx::composite_scale(640, 528, 8, 16384) == 8 && gx::composite_scale(1024, 8, 8, 4096) == 4 &&
          gx::composite_scale(1024, 1024, 1, 512) == 1);
    // Where a copy lies in a texture.
    std::vector<gx::CopyPatch> at;
    const auto one = [&](uint32_t fx, uint32_t fy, uint32_t tx, uint32_t ty, uint32_t w, uint32_t h) {
        return at.size() == 1 && at[0].from_x == fx && at[0].from_y == fy && at[0].to_x == tx && at[0].to_y == ty && at[0].w == w && at[0].h == h;
    };
    CHECK(gx::copy_patches(gx::kTexI8, 0x1000, 64, 64, 1, 0x1000, 64, 64, 256, at) == 0 && !at.empty());
    CHECK(gx::copy_patches(gx::kTexI8, 0x1000, 64, 64, 1, 0x1000 + 256 * 2 + 64, 16, 8, 256, at) == 0 && one(0, 0, 16, 8, 16, 8));
    CHECK(gx::copy_patches(gx::kTexI8, 0x1000, 64, 64, 1, 0x1000 - 256 * 2, 64, 16, 256, at) == 0 && one(0, 8, 0, 0, 64, 8));  // (begins before it)
    CHECK(gx::copy_patches(gx::kTexI8, 0x1000, 64, 64, 2, 0x1000 + 64 * 64, 32, 32, 128, at) == 1 && one(0, 0, 0, 0, 32, 32));
    CHECK(gx::copy_patches(gx::kTexI8, 0x1000, 64, 64, 1, 0x1000 + 64 * 64, 32, 32, 128, at) == 0 && at.empty());  // (past its end)
    CHECK(gx::copy_patches(gx::kTexI8, 0x1000, 64, 64, 1, 0x1010, 32, 32, 128, at) == 0 && at.empty());            // (between tiles)
    CHECK(gx::copy_patches(gx::kTexI8, 0x1000, 32, 8, 1, 0x1000, 16, 16, 64, at) == 0 && at.size() == 4 && at[1].to_x == 16 && at[1].to_y == 0 && at[1].from_y == 4);
}

void test_textures() {
    using namespace rt::gx;
    std::vector<uint8_t> backing(0x500);
    auto mem = std::span(backing).subspan(0x100);
    uint8_t* const saved = rt::g_mem;
    rt::g_mem = backing.data();  // guest 0x100 is mem[0]
    auto px = [](const std::vector<uint8_t>& out, uint32_t w, uint32_t x, uint32_t y) {
        const uint8_t* p = out.data() + (size_t(y) * w + x) * 4;
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    };

    // sizes: whole tiles, padded
    CHECK(texture_bytes(kTexI4, 8, 8) == 32 && texture_bytes(kTexRgba8, 4, 4) == 64);
    CHECK(texture_bytes(kTexI8, 9, 5) == 4 * 32);  // 2x2 tiles of 8x4
    CHECK(texture_bytes(kTexCmpr, 16, 8) == 64 && texture_bytes(3, 4, 4) == 32 && texture_bytes(7, 4, 4) == 0);

    // I8, two tiles side by side (16x4): texel (x, y) of tile t is byte t*32 + y*8 + x
    for (uint32_t i = 0; i < 64; ++i) mem[i] = uint8_t(i);
    std::vector<uint8_t> out(16 * 4 * 4);
    decode_texture(kTexI8, 0x100, 16, 4, nullptr, out.data());
    CHECK(px(out, 16, 0, 0) == 0x00000000u && px(out, 16, 7, 0) == 0x07070707u);
    CHECK(px(out, 16, 1, 2) == 0x11111111u && px(out, 16, 8, 0) == 0x20202020u && px(out, 16, 15, 3) == 0x3F3F3F3Fu);

    // I4: two texels a byte, high nibble first, each times 17
    mem[0] = 0xF1;
    std::vector<uint8_t> o4(8 * 8 * 4);
    decode_texture(kTexI4, 0x100, 8, 8, nullptr, o4.data());
    CHECK(px(o4, 8, 0, 0) == 0xFFFFFFFFu && px(o4, 8, 1, 0) == 0x11111111u);

    // IA8: alpha in the high byte; RGB5A3 both forms; RGB565
    mem[0] = 0x80, mem[1] = 0x40;                // IA8: a 0x80, i 0x40
    mem[2] = 0xFC, mem[3] = 0x00;                // RGB5A3 opaque: r 31
    mem[4] = 0x0F, mem[5] = 0x00;                // RGB5A3 translucent: a 0, r 15
    mem[6] = 0x07, mem[7] = 0xE0;                // RGB565: g 63
    std::vector<uint8_t> o16(4 * 4 * 4);
    decode_texture(kTexIA8, 0x100, 4, 4, nullptr, o16.data());
    CHECK(px(o16, 4, 0, 0) == 0x40404080u);
    decode_texture(kTexRgb5A3, 0x100, 4, 4, nullptr, o16.data());
    CHECK(px(o16, 4, 1, 0) == 0xFF0000FFu && px(o16, 4, 2, 0) == 0xFF000000u);
    decode_texture(kTexRgb565, 0x100, 4, 4, nullptr, o16.data());
    CHECK(px(o16, 4, 3, 0) == 0x00FF00FFu);

    // RGBA8: 32 bytes of (A, R) pairs, then 32 of (G, B)
    for (uint32_t i = 0; i < 16; ++i) mem[2 * i] = 0xA0, mem[2 * i + 1] = uint8_t(i), mem[32 + 2 * i] = 0x11, mem[33 + 2 * i] = 0x22;
    decode_texture(kTexRgba8, 0x100, 4, 4, nullptr, o16.data());
    CHECK(px(o16, 4, 1, 1) == 0x051122A0u);

    // Unaligned source and output, one full tile and three clipped tiles.
    constexpr uint32_t width = 7, height = 6;
    for (uint32_t i = 0; i < 4 * 64; ++i) mem[1 + i] = uint8_t(i);
    std::vector<uint8_t> clipped(width * height * 4 + 2, 0xDD);
    decode_texture(kTexRgba8, 0x101, width, height, nullptr, clipped.data() + 1);
    CHECK(clipped.front() == 0xDD && clipped.back() == 0xDD);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t tile = 64 * ((y / 4) * 2 + x / 4);
            const uint32_t ar = tile + 2 * ((y % 4) * 4 + x % 4);
            const uint8_t expected[] = {uint8_t(ar + 1), uint8_t(ar + 32), uint8_t(ar + 33), uint8_t(ar)};
            const size_t offset = 1 + (y * width + x) * 4;
            CHECK(std::memcmp(clipped.data() + offset, expected, sizeof expected) == 0);
        }
    }

    // C8 through an RGB565 TLUT at guest 0x300
    std::fill(mem.begin(), mem.begin() + 32, uint8_t{0});
    mem[0] = 2;
    mem[0x204] = 0xF8, mem[0x205] = 0x00;  // entry 2: red
    Tlut tlut;
    tlut.loaded = true, tlut.data = 0x300, tlut.format = 1, tlut.entries = 16;
    std::vector<uint8_t> o8(8 * 4 * 4);
    decode_texture(kTexC8, 0x100, 8, 4, &tlut, o8.data());
    CHECK(px(o8, 8, 0, 0) == 0xFF0000FFu);

    // CMPR: four 4x4 blocks; c0 > c1 gives four opaque colours (the middle two 5/8 and 3/8 of the
    // way, as the console blends), c0 <= c1 a transparent fourth with the average's colour
    std::fill(mem.begin(), mem.begin() + 32, uint8_t{0});
    mem[0] = 0xFF, mem[1] = 0xFF, mem[2] = 0x00, mem[3] = 0x00, mem[4] = 0x1B;  // white, black; row 0: 0 1 2 3
    mem[8] = 0x00, mem[9] = 0x00, mem[10] = 0xFF, mem[11] = 0xFF, mem[12] = 0xC0;  // black <= white; texel 0: index 3
    std::vector<uint8_t> oc(8 * 8 * 4);
    decode_texture(kTexCmpr, 0x100, 8, 8, nullptr, oc.data());
    CHECK(px(oc, 8, 0, 0) == 0xFFFFFFFFu && px(oc, 8, 1, 0) == 0x000000FFu);
    CHECK(px(oc, 8, 2, 0) == 0x9F9F9FFFu && px(oc, 8, 3, 0) == 0x5F5F5FFFu);
    CHECK(px(oc, 8, 4, 0) == 0x7F7F7F00u);  // second block (top right): transparent, not black

    bool stopped = false;
    try {
        decode_texture(7, 0x100, 4, 4, nullptr, o16.data());
    } catch (const rt::Stop&) {
        stopped = true;
    }
    CHECK(stopped);
    rt::g_mem = saved;
}

// decode_texture's faster paths (I4, I8, IA4 and IA8 without the per-texel switch, whole RGB565 and RGB5A3 tiles, C4 and C8 through a TLUT made
// once, CMPR's blocks a row at a time) against the texel-at-a-time decoder, byte for byte: random
// texels, every format and TLUT format, sizes of whole tiles and of part ones, source and output
// unaligned, and TLUTs short of the format's indices (both stop at the same texel).
void test_texture_paths() {
    using namespace rt::gx;
    std::mt19937 rng(20261211);
    std::vector<uint8_t> backing(0x40000);
    uint8_t* const saved = rt::g_mem;
    rt::g_mem = backing.data();
    constexpr uint32_t kTlutAt = 0x30000;  // (16,384 entries of 2 bytes reach the end)
    const uint32_t formats[] = {kTexI4, kTexI8, kTexIA4, kTexIA8, kTexRgb565, kTexRgb5A3, kTexRgba8, kTexC4, kTexC8, kTexC14X2, kTexCmpr};
    const uint32_t sizes[][2] = {{1, 1}, {3, 5}, {4, 4}, {7, 6}, {8, 8}, {8, 4}, {13, 9}, {16, 16}, {33, 17}, {32, 32}, {40, 31}, {64, 64}, {100, 60}};
    const auto run = [](auto&& decode, uint32_t& stop) {
        try {
            decode();
        } catch (const rt::Stop& e) {
            stop = e.value;
        }
    };
    unsigned compared = 0;
    for (const uint32_t format : formats) {
        const bool indexed = format == kTexC4 || format == kTexC8 || format == kTexC14X2;
        for (const auto& size : sizes) {
            for (unsigned trial = 0; trial < (indexed ? 6u : 2u); ++trial) {
                const uint32_t w = size[0], h = size[1], addr = 0x100 + trial % 2;
                for (auto& b : backing) b = uint8_t(rng());
                if (format == kTexRgb5A3 && trial == 1)  // every texel in one form, then the other
                    for (uint32_t i = 0; i < texture_bytes(format, w, h); i += 2) backing[addr + i] = uint8_t((backing[addr + i] & 0x7F) | (i & 2 ? 0x80 : 0));
                Tlut tlut;
                tlut.loaded = true, tlut.data = kTlutAt, tlut.format = trial / 2, tlut.entries = 16384;
                if (trial % 3 == 2) tlut.entries = format == kTexC4 ? 15 : format == kTexC8 ? 200 : 16000;  // (some indices past it)
                const size_t bytes = size_t(w) * h * 4;
                std::vector<uint8_t> fast(bytes + 2, 0xDD), slow(bytes + 2, 0xDD);
                uint32_t fast_stop = UINT32_MAX, slow_stop = UINT32_MAX;
                run([&] { decode_texture(format, addr, w, h, indexed ? &tlut : nullptr, fast.data() + 1); }, fast_stop);
                run([&] { decode_texture_reference(format, addr, w, h, indexed ? &tlut : nullptr, slow.data() + 1); }, slow_stop);
                CHECK(fast_stop == slow_stop);
                if (slow_stop == UINT32_MAX) {
                    CHECK(fast == slow);
                    ++compared;
                }
            }
        }
    }
    CHECK(compared > 200);
    rt::g_mem = saved;
}

// ---------------------------------------------------------------- time base
// The game's clock (timebase.cpp) as the display and vblank locks steer its speed: it carries on
// from where it was at each change and never goes back (past the ring of rates' 256 entries
// too), runs at the speed set, converts spans at it (host_ns_for_ticks), and a pause skipped
// (skip_time_base: the settings menu's) comes off it.
void test_time_base() {
    using Clock = std::chrono::steady_clock;
    const auto ticks = [](Clock::duration d) {
        return double(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count()) * double(rt::kTimeBaseHz) / double(rt::kNsPerSecond);
    };
    CHECK(rt::time_base_speed() == 1.0);
    CHECK(rt::host_ns_for_ticks(rt::kTimeBaseHz) == rt::kNsPerSecond);
    uint64_t last = rt::time_base_unpaused();
    bool forward = true;
    for (unsigned i = 0; i < 600; ++i) {
        rt::set_time_base_speed(i % 2 ? 1.0 : i % 4 ? 0.5 : 1.75);
        const uint64_t now = rt::time_base_unpaused();
        forward = forward && now >= last;
        last = now;
    }
    CHECK(forward);
    rt::set_time_base_speed(2.0);
    CHECK(rt::time_base_speed() == 2.0);
    CHECK(rt::host_ns_for_ticks(rt::kTimeBaseHz) == rt::kNsPerSecond / 2);
    const auto a0 = Clock::now();
    const uint64_t t0 = rt::time_base_unpaused();
    const auto b0 = Clock::now();
    CHECK(t0 >= last);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const auto a1 = Clock::now();
    const uint64_t t1 = rt::time_base_unpaused();
    const auto b1 = Clock::now();
    // (Bracketed by the host's clock read before and after each: a tick or two of rounding.)
    const double ran = double(t1 - t0);
    CHECK(ran >= 2.0 * ticks(a1 - b0) - 2.0 && ran <= 2.0 * ticks(b1 - a0) + 2.0);
    rt::set_time_base_speed(1.0);
    CHECK(rt::time_base_speed() == 1.0 && rt::time_base_unpaused() >= t1);
#ifndef QILIN_DETERMINISTIC_TIME
    const uint64_t skip = rt::kTimeBaseHz / 1000;
    rt::skip_time_base(skip);
    const uint64_t game_clock = rt::time_base(), host_clock = rt::time_base_unpaused();
    CHECK(host_clock - game_clock >= skip);
    // A pause: the clock stands for every reader until the last thaw, then goes on from there
    // (the 50 ms spent standing don't show; well under half of them may pass in the checks).
    rt::freeze_time_base();
    const uint64_t stood = rt::time_base();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(rt::time_base() == stood);
    rt::freeze_time_base();
    rt::thaw_time_base();  // an overlapping pause ending: still standing
    CHECK(rt::time_base() == stood);
    rt::thaw_time_base();
    const uint64_t resumed = rt::time_base();
    CHECK(resumed >= stood && resumed - stood < rt::kTimeBaseHz / 40);
#endif
    // A speed that isn't a positive number is refused: the clock keeps its own.
    rt::set_time_base_speed(0.0);
    rt::set_time_base_speed(std::numeric_limits<double>::quiet_NaN());
    rt::set_time_base_speed(-1.0);
    CHECK(rt::time_base_speed() == 1.0);
}

// ---------------------------------------------------------------- input script
void test_input_script() {
    std::vector<rt::ScriptedPress> p;
    std::string bad;
    CHECK(rt::parse_input_script("A@5,A@8.5,B+A@12:0.3", p, bad) && p.size() == 3);
    CHECK(p.size() == 3 && p[0].from == 5.0 && p[0].to == 5.0 + 0.1 && p[0].buttons == rt::kButtonA);
    CHECK(p.size() == 3 && p[2].buttons == (rt::kButtonA | rt::kButtonB) && p[2].to == 12.0 + 0.3);
    CHECK(rt::parse_input_script("UP@1,,HOME@2", p, bad) && p.size() == 2);
    CHECK(!rt::parse_input_script("A@1e308:1e308", p, bad));
    std::vector<rt::ScriptedPress> large;
    CHECK(!rt::parse_input_script("A@1e20:0.01", large, bad) && bad == "A@1e20:0.01");
    CHECK(!rt::parse_input_script("A@1e20", large, bad) && large.empty());
    CHECK(rt::parse_input_script("A@1e16:4", large, bad) && large.size() == 1 && large[0].to > large[0].from);
    for (const char* s : {"Q@1", "A@", "A@-1", "A@1:0", "A1", "A+@1", "A@1x", "A@:0.3", "A@nan", "A@1:", "A@inf"}) {
        CHECK(!rt::parse_input_script(s, p, bad));
    }
    CHECK(!rt::parse_input_script("A@1,Z@2", p, bad) && bad == "Z@2");
    CHECK(p.size() == 2 && (p[0].buttons & rt::kButtonUp) != 0);
    CHECK(!rt::parse_input_script(std::string_view("A@1\0extra", 9), p, bad) && p.size() == 2);
    CHECK(rt::parse_input_script("", p, bad) && p.empty() && bad.empty());
}

// ---------------------------------------------------------------- Pro Logic II
// The encoder against its matrix: Lt = L - j(a Ls + b Rs), Rt = R + j(b Ls + a Rs).
void test_dpl2() {
    constexpr uint32_t kFrame = 96;
    constexpr double kPi = 3.14159265358979323846;
    // Feeds `frames` frames of each channel's signal (a function of the
    // sample index), and returns Lt and Rt from the last frames, once the
    // filter has settled.
    auto run = [&](auto l, auto r, auto ls, auto rs, std::vector<float>& lt, std::vector<float>& rt) {
        rt::Dpl2Encoder<kFrame> e;
        lt.clear(), rt.clear();
        for (uint32_t f = 0; f < 300; ++f) {  // 0.9 s: settled after 200 frames, then 0.3 s measured (whole periods at the test tones)
            int32_t in[4][kFrame];
            for (uint32_t i = 0; i < kFrame; ++i) {
                const uint32_t n = f * kFrame + i;
                in[0][i] = l(n), in[1][i] = r(n), in[2][i] = ls(n), in[3][i] = rs(n);
            }
            float a[kFrame], b[kFrame];
            e.encode(in[0], in[1], in[2], in[3], a, b);
            if (f >= 200) lt.insert(lt.end(), a, a + kFrame), rt.insert(rt.end(), b, b + kFrame);
        }
    };
    auto zero = [](uint32_t) { return 0; };
    // 1 kHz at 32 kHz, amplitude 10000
    auto tone = [&](uint32_t n) { return int32_t(std::lrint(10000.0 * std::sin(2 * kPi * 1000.0 * n / 32000.0))); };
    auto rms = [](const std::vector<float>& v) {
        double s = 0;
        for (float x : v) s += double(x) * x;
        return std::sqrt(s / double(v.size()));
    };
    auto corr = [](const std::vector<float>& a, const std::vector<float>& b) {
        double ab = 0, aa = 0, bb = 0;
        for (size_t i = 0; i < a.size(); ++i) ab += double(a[i]) * b[i], aa += double(a[i]) * a[i], bb += double(b[i]) * b[i];
        return ab / std::sqrt(aa * bb);
    };
    const double tone_rms = 10000.0 / std::sqrt(2.0);
    std::vector<float> lt, rt;
    // front only: its own channel at unity gain (all-pass), nothing on the other
    for (double hz : {60.0, 1000.0, 12000.0}) {
        auto t = [&](uint32_t n) { return int32_t(std::lrint(10000.0 * std::sin(2 * kPi * hz * n / 32000.0))); };
        run(t, zero, zero, zero, lt, rt);
        CHECK(std::abs(rms(lt) / tone_rms - 1.0) < 0.01 && rms(rt) == 0);
        // and the surround at the matrix's level at every frequency
        run(zero, zero, t, zero, lt, rt);
        CHECK(std::abs(rms(lt) / tone_rms - 0.8718) < 0.01 && std::abs(rms(rt) / tone_rms - 0.4899) < 0.01);
    }
    // Ls: 0.8718 on Lt, 0.4899 on Rt, in opposite phase (-j and +j)
    run(zero, zero, tone, zero, lt, rt);
    CHECK(std::abs(rms(lt) / tone_rms - 0.8718) < 0.01 && std::abs(rms(rt) / tone_rms - 0.4899) < 0.01);
    CHECK(corr(lt, rt) < -0.99);
    // Rs: mirrored
    run(zero, zero, zero, tone, lt, rt);
    CHECK(std::abs(rms(lt) / tone_rms - 0.4899) < 0.01 && std::abs(rms(rt) / tone_rms - 0.8718) < 0.01);
    CHECK(corr(lt, rt) < -0.99);
    // the surround is 90 degrees from the front: Ls with the same tone on L
    // adds in quadrature (Lt's power is L's plus the surround's), within what
    // the filters' worst 1.4-degree phase error allows (1.2% here)
    run(tone, zero, tone, zero, lt, rt);
    CHECK(std::abs(rms(lt) / tone_rms - std::sqrt(1.0 + 0.8718 * 0.8718)) < 0.02);
}

// ---------------------------------------------------------------- settings
void test_settings() {
    // On/off environment variables: "false", "off" and "no" are off (they turned QILIN_BOT on).
    for (const char* off : {"", "0", "false", "FALSE", "off", "No", "00", " 0"})
        CHECK(rt::flag_value(off) == std::optional<bool>(false));
    CHECK(rt::flag_value(nullptr) == std::optional<bool>(false));
    for (const char* on : {"1", "true", "True", "yes", "ON", "2"}) CHECK(rt::flag_value(on) == std::optional<bool>(true));
    CHECK(!rt::flag_value("maybe") && !rt::flag_value("1x"));
    {
        rt::Settings display;
        display.internal_scale = 3;
        display.anisotropy = 8;
        display.scaling = rt::Scaling::stretch;
        const std::string saved = rt::settings_text(display);
        rt::Settings aided;
        aided.colour_aid = rt::ColourAid::deutan, aided.brightness = 120;
        rt::set_original_display(aided, true);
        CHECK(aided.colour_aid == rt::ColourAid::deutan && aided.brightness == 100);
        aided.colour_aid = rt::ColourAid::tritan;
        rt::set_original_display(aided, false);
        CHECK(aided.colour_aid == rt::ColourAid::tritan && aided.brightness == 120);
        rt::set_original_display(display, true);
        CHECK(display.scaling == rt::Scaling::fit);
        CHECK(display.internal_scale == 1 && display.anisotropy == 1);
        CHECK(rt::settings_text(display) == saved);
        rt::set_original_display(display, false);
        CHECK(display.scaling == rt::Scaling::stretch);
        CHECK(display.internal_scale == 3 && display.anisotropy == 8);
    }
    auto parse = [](const char* text, rt::Settings& s, std::string& error, unsigned& line) {
        std::istringstream in(text);
        s = rt::Settings{};
        return rt::parse_settings(in, s, error, line);
    };
    rt::Settings s;
    std::string error;
    unsigned line = 0;
    {
        std::istringstream input("[display]\nvsync = true\n[bad\nvsync = false\n[unknown]\nextra = \"unterminated\n"
                                 "  [display]\ninternal_scale = 3\n");
        std::vector<std::string> errors;
        rt::parse_settings_keeping_going(input, s, errors);
        CHECK(s.vsync && s.internal_scale == 3 && errors.size() == 2);
        // A misspelt section says how many settings under it went back to their defaults.
        std::istringstream typo("[dispaly]\nvsync = false\n# a comment\nscanlines = 5\n[audio]\nvolume = 50\n");
        rt::Settings t;
        std::vector<std::string> said;
        rt::parse_settings_keeping_going(typo, t, said);
        CHECK(said.size() == 1 && said[0].ends_with("(2 settings under it went back to the default)") && t.audio_volume == 50);
    }
    // A key set twice: the first kept, the second said; a first that was refused doesn't stop a later one.
    {
        std::istringstream in("[display]\ninternal_scale = 2\ninternal_scale = 5\nscanlines = 900\nscanlines = 40\n");
        rt::Settings d;
        std::vector<std::string> problems;
        rt::parse_settings_keeping_going(in, d, problems);
        CHECK(d.internal_scale == 2 && d.scanlines == 40);
        CHECK(problems.size() == 2 && problems[0].starts_with("line 3: ") && problems[0].find("set again") != std::string::npos &&
              problems[1].starts_with("line 4: "));
    }
    // Sections, keys and the words settings take in any case; a space after "key:"; key names
    // in any case are the same key.
    {
        std::istringstream in("[Display]\nVSync = FALSE\nScaling = Integer\nLook = CRT\n[CONTROLS]\nA = key: Space, Pad: rb\none = key:space, key:Space\n");
        rt::Settings c;
        std::vector<std::string> problems;
        rt::parse_settings_keeping_going(in, c, problems);
        CHECK(problems.empty() && !c.vsync && c.scaling == rt::Scaling::integer && c.look == rt::Look::crt);
        CHECK(c.controls[rt::kCtlA].size() == 2 && c.controls[rt::kCtlA][0].key == "Space" && c.controls[rt::kCtlA][1].kind == rt::Binding::kPad);
        CHECK(c.controls[rt::kCtlOne].size() == 1);
        CHECK((rt::Binding{rt::Binding::kKey, 0, "space"} == rt::Binding{rt::Binding::kKey, 0, "Space"}));
        CHECK(!(rt::Binding{rt::Binding::kKey, 0, "Space"} == rt::Binding{rt::Binding::kKey, 0, "Spade"}));
        for (const std::string& p : problems) std::println(stderr, "settings: {}", p);
    }
    {
        std::string text = "[display]\ngpu = adapter";
        text += '\0';
        text += "suffix\n";
        std::istringstream input(text);
        CHECK(!rt::parse_settings(input, s, error, line) && line == 2);
    }
    // a preset, then a key overriding it; comments and blank lines
    CHECK(parse("# comment\n[display]\npreset = desktop\nanisotropy = 4  # trailing\n\n[console]\nlanguage = 2\nwidescreen = false\n",
                s, error, line));
    CHECK(s.internal_scale == 3 && s.anisotropy == 4 && s.language == 2 && !s.widescreen);
    CHECK(parse("[display]\npreset = original\n", s, error, line) && s.internal_scale == 1 && s.anisotropy == 1);
    // a PAL Wii's languages, Dutch among them (the game reads 6), and no Japanese (0)
    CHECK(parse("[console]\nlanguage = 6\n", s, error, line) && s.language == 6);
    // each malformed form names its line
    struct BadFile {
        const char* text;
        unsigned line;
    };
    for (const BadFile& b : {BadFile{"[display]\ninternal_scale = 9\n", 2}, BadFile{"[display]\nanisotropy = 3\n", 2},
                         BadFile{"[display]\nvsync = yes\n", 2}, BadFile{"[nowhere]\n", 1}, BadFile{"[display]\npreset = fast\n", 2},
                         BadFile{"[display]\nnot_a_key = 1\n", 2}, BadFile{"[display]\nfullscreen\n", 2},
                         BadFile{"[console]\nlanguage = -1\n", 2}, BadFile{"[console]\nlanguage = 0\n", 2}, BadFile{"[console]\nlanguage = 7\n", 2},
                         BadFile{"[display\n", 1}, BadFile{"[console]\nsound_mode = 3\n", 2},
                         BadFile{"[audio]\nlatency_ms = 4\n", 2}, BadFile{"[audio]\nlatency_ms = 201\n", 2},
                         BadFile{"[display]\nlatency_ms = 30\n", 2}, BadFile{"[display]\nlock_to_display = 1\n", 2},
                         BadFile{"[controls]\na = pad:Z\n", 2}, BadFile{"[controls]\na = key:Escape\n", 2}, BadFile{"[controls]\na = key:F9\n", 2},
                         BadFile{"[controls]\nb = joystick:1\n", 2}, BadFile{"[controls]\nb = Space\n", 2},
                         BadFile{"[controls]\none = key:1,, key:2\n", 2}, BadFile{"[display]\nlook = vhs\n", 2},
                         BadFile{"[display]\nscanlines = 101\n", 2}, BadFile{"[display]\ninternal_scale = 9\n", 2},
                         BadFile{"[display]\nsharpness = 101\n", 2}, BadFile{"[display]\nmenu_scale = 50\n", 2}, BadFile{"[display]\nmenu_language = klingon\n", 2}, BadFile{"[display]\nfsr = on\n", 2},
                         BadFile{"[controls]\nrumble_strength = 101\n", 2}, BadFile{"[controls]\nkeyboard_remote = 0\n", 2}, BadFile{"[controls]\ntrigger_point = 95\n", 2}, BadFile{"[controls]\na = mouse:seven\n", 2},
                         BadFile{"[controls]\nkeyboard_remote = 3\n", 2}, BadFile{"[audio]\nmute_unfocused = 1\n", 2}}) {
        CHECK(!parse(b.text, s, error, line) && line == b.line && !error.empty());
    }
    CHECK(parse("[audio]\nvolume = 75\n", s, error, line) && s.audio_volume == 75 && !s.exclusive_audio);
#if defined(_WIN32)
    CHECK(s.audio_latency_ms == 55);
#else
    CHECK(s.audio_latency_ms == 10);
#endif
    // what the menu saves reads back as the same settings (every key, set
    // away from its default)
    rt::Settings w;
    w.fullscreen = true, w.monitor = "Second Display", w.scaling = rt::Scaling::integer;
    w.smooth = false, w.internal_scale = 5, w.anisotropy = 8, w.vsync = false, w.gpu = "Some GPU", w.rumble = false;
    w.language = 4, w.sixty_hz = false, w.widescreen = false, w.progressive = false, w.sound_mode = 2;
    w.sensor_bar_above = true, w.dpd_sensitivity = 5;
    w.lock_to_display = false, w.match_refresh = false, w.audio_latency_ms = 85, w.exclusive_audio = true, w.variable_refresh = true;
    w.audio_volume = 35, w.sound_defaults = 1;
    w.look = rt::Look::crt, w.scanlines = 75, w.mask = 10, w.performance_overlay = w.overlay_rate_only = true, w.overlay_corner = 2, w.touch_controls = !w.touch_controls;
    w.texture_packs = false, w.dump_textures = true;
    w.smaa = true, w.fsr = true, w.sharpness = 35, w.mute_unfocused = true, w.sound_device = "Speakers #2 (USB)", w.rumble_strength = 40, w.menu_scale = 150, w.menu_language = 3;
    w.window_width = 1281, w.window_height = 721, w.window_x = -1500, w.window_y = 40, w.window_maximized = true;
    w.pause_unfocused = true, w.pause_asleep = false, w.pause_on_disconnect = true;
    w.trigger_point = 20, w.count_down = 3, w.raw_sound = true, w.keyboard_remote = 2, w.second_keyboard = true, w.copy_filter = false, w.speaker_volume = 30;
    w.brightness = 110, w.contrast = 90, w.gamma = 120, w.saturation = 80, w.colour_aid = rt::ColourAid::deutan, w.colour_aid_strength = 60;
    w.muted = true, w.audio_shape = {.mono = true, .night = true, .balance = -20}, w.phone_rumble = w.ease_off = true;
    for (unsigned c = 0; c < rt::kControlCount; ++c) w.controls[c] = {{rt::Binding::kKey, 0, "Keypad " + std::to_string(c)}};
    w.controls[rt::kCtlA] = {{rt::Binding::kMouse, 0, {}}, {rt::Binding::kMouse, rt::kMouseRight, {}}, {rt::Binding::kPad, rt::kPadR3, {}}};
    w.controls[rt::kCtlHome].clear();  // nothing presses it
    w.controls[rt::kCtlB].push_back({rt::Binding::kKey, 0, "Keypad 5"});
    const std::string text = rt::settings_text(w);
    CHECK(parse(text.c_str(), s, error, line));
    CHECK(rt::settings_text(s) == text);
    {  // ... every key: each one the file has is written otherwise for w than for the defaults (a key
       // added to the file and not to w above would read back unchecked)
        const auto keys = [](const std::string& file) {
            std::map<std::string, std::string> out;
            std::string section;
            std::istringstream in(file);
            for (std::string l; std::getline(in, l);) {
                if (l.empty() || l[0] == '#') continue;
                if (l[0] == '[') section = l;
                else if (const size_t eq = l.find(" ="); eq != std::string::npos) out[section + l.substr(0, eq)] = l.substr(eq);
            }
            return out;
        };
        const auto written = keys(text), defaults = keys(rt::settings_text(rt::Settings{}));
        std::string unchanged;
        for (const auto& [key, value] : defaults)
            if (!written.contains(key) || written.at(key) == value) unchanged += " " + key;
        if (!unchanged.empty()) std::fprintf(stderr, "settings keys the round trip leaves at their defaults:%s\n", unchanged.c_str());
        CHECK(!defaults.empty() && unchanged.empty());
    }
    CHECK(!s.lock_to_display && !s.match_refresh && s.audio_latency_ms == 85 && s.exclusive_audio && s.variable_refresh);
    CHECK(s.audio_volume == 35 && rt::Settings{}.audio_volume == 100);
    CHECK(s.look == rt::Look::crt && s.scanlines == 75 && s.mask == 10 && s.performance_overlay);
    CHECK(s.overlay_rate_only && s.overlay_corner == 2 && s.touch_controls != rt::Settings{}.touch_controls);
    CHECK(!s.texture_packs && s.dump_textures && rt::Settings{}.texture_packs && !rt::Settings{}.dump_textures);
    CHECK(s.trigger_point == 20 && s.raw_sound && s.count_down == 3);
    CHECK(s.smaa && s.fsr && s.sharpness == 35 && s.mute_unfocused && s.sound_device == "Speakers #2 (USB)" && s.rumble_strength == 40);
    CHECK(s.menu_scale == 150 && rt::Settings{}.menu_scale == 100);
    CHECK(s.menu_language == 3 && rt::Settings{}.menu_language == 0);
    CHECK(s.second_keyboard && !rt::Settings{}.second_keyboard);
    CHECK(s.keyboard_remote == 2 && rt::Settings{}.keyboard_remote == 1);
    CHECK(s.controls == w.controls && s.controls[rt::kCtlHome].empty() && s.controls[rt::kCtlB].back().key == "Keypad 5");
    CHECK(s.monitor == "Second Display" && s.scaling == rt::Scaling::integer && !s.smooth && s.internal_scale == 5 &&
          s.anisotropy == 8 && s.gpu == "Some GPU" && !s.rumble && s.language == 4 && s.dpd_sensitivity == 5);
    // the original and low-end presets turn the passes off again; desktop leaves them as they are
    CHECK(parse("[display]\nsmaa = true\nfsr = true\npreset = low-end\n", s, error, line) && !s.smaa && !s.fsr);
    CHECK(parse("[display]\npreset = desktop\nsmaa = true\n", s, error, line) && s.smaa && !s.fsr && s.sharpness == 80);
    CHECK(parse("[display]\ninternal_scale = 0\n", s, error, line) && s.internal_scale == 0);  // 0: from the screen's height
    // an input listed twice is kept once; the default layout presses A with the right shoulder
    CHECK(parse("[controls]\none = key:1, key:1, pad:X\n", s, error, line) && s.controls[rt::kCtlOne].size() == 2);
    {  // the comma key (SDL names it ",", the menu binds it so) is written key:, and reads back, first or last in a list
        rt::Settings commas;
        commas.controls[rt::kCtlA] = {{rt::Binding::kKey, 0, ","}, {rt::Binding::kPad, rt::kPadB, {}}};
        commas.controls[rt::kCtlB] = {{rt::Binding::kPad, rt::kPadA, {}}, {rt::Binding::kKey, 0, ","}};
        commas.controls[rt::kCtlOne] = {{rt::Binding::kKey, 0, ","}};
        commas.controls[rt::kCtlTwo] = {{rt::Binding::kKey, 0, "Keypad ,"}, {rt::Binding::kPad, rt::kPadX, {}}};  // the keypad's
        commas.controls[rt::kCtlPlus] = {{rt::Binding::kPad, rt::kPadY, {}}, {rt::Binding::kKey, 0, "Keypad ,"}};
        CHECK(parse(rt::settings_text(commas).c_str(), s, error, line) && s.controls == commas.controls);
        CHECK(!parse("[controls]\na = key:, pad:B\n", s, error, line) && line == 2);  // key: before another input: no name
        // a key whose name has a # (the keypad's) isn't cut short at it, as a comment
        rt::Settings hashes;
        hashes.controls[rt::kCtlA] = {{rt::Binding::kKey, 0, "Keypad #"}, {rt::Binding::kPad, rt::kPadB, {}}};
        CHECK(parse(rt::settings_text(hashes).c_str(), s, error, line) && s.controls == hashes.controls);
    }
    const rt::Settings defaults;
    CHECK(std::find(defaults.controls[rt::kCtlA].begin(), defaults.controls[rt::kCtlA].end(),
                    rt::Binding{rt::Binding::kPad, rt::kPadRB, {}}) != defaults.controls[rt::kCtlA].end());
    {  // the face buttons (south, east, west, north) press pad:A B X Y by their letters, else by position (#7)
        using L = rt::FaceLabel;
        const std::array<uint32_t, 4> position = {rt::kPadA, rt::kPadB, rt::kPadX, rt::kPadY};
        CHECK(rt::face_buttons({L::a, L::b, L::x, L::y}) == position);                                  // Xbox: the same
        CHECK(rt::face_buttons({L::b, L::a, L::y, L::x}) ==                                             // Switch: A east
              (std::array<uint32_t, 4>{rt::kPadB, rt::kPadA, rt::kPadY, rt::kPadX}));
        CHECK(rt::face_buttons({L::a, L::x, L::b, L::y}) ==                                             // GameCube: X east
              (std::array<uint32_t, 4>{rt::kPadA, rt::kPadX, rt::kPadB, rt::kPadY}));
        CHECK(rt::face_buttons({L::other, L::other, L::other, L::other}) == position);                  // PlayStation
        CHECK(rt::face_buttons({L::unknown, L::unknown, L::unknown, L::unknown}) == position);
        CHECK(rt::face_buttons({L::a, L::a, L::x, L::y}) == position);  // a letter twice: by position
        CHECK(rt::face_buttons({L::b, L::a, L::unknown, L::unknown}) == position);
        // so the defaults press the Wii Remote's A with a Switch pad's A (east), and B with its B (south)
        const std::array<uint32_t, 4> sw = rt::face_buttons({L::b, L::a, L::y, L::x});
        auto presses = [&defaults](rt::Control c, uint32_t bit) {
            return std::find(defaults.controls[c].begin(), defaults.controls[c].end(), rt::Binding{rt::Binding::kPad, bit, {}}) !=
                   defaults.controls[c].end();
        };
        CHECK(presses(rt::kCtlA, sw[1]) && presses(rt::kCtlB, sw[0]) && !presses(rt::kCtlA, sw[0]) && !presses(rt::kCtlB, sw[1]));
    }
    // the default file is the defaults
    CHECK(parse(rt::settings_text(rt::Settings{}).c_str(), s, error, line) && rt::settings_text(s) == rt::settings_text(rt::Settings{}));
    CHECK(!parse("[display]\nscaling = zoom\n", s, error, line) && line == 2);

    // a file an editor began with a byte-order mark reads (it stopped the game at line 1)
    CHECK(parse("\xEF\xBB\xBF# Beat the Beat\n[display]\nscanlines = 7\n", s, error, line) && s.scanlines == 7);
    CHECK(parse("\xEF\xBB\xBF[display]\nscanlines = 8\n", s, error, line) && s.scanlines == 8);
    CHECK(!parse("[audio]\nvolume = 101\n", s, error, line) && line == 2 && s.audio_volume == 100);
    // a refused value leaves nothing behind: not the range's low end, not the 3, not half a list
    CHECK(!parse("[display]\ninternal_scale = 9\n", s, error, line) && s.internal_scale == rt::Settings{}.internal_scale);
    CHECK(!parse("[display]\nanisotropy = 8\nanisotropy = 3\n", s, error, line) && s.anisotropy == 8);
    CHECK(!parse("[controls]\na = key:Q, pad:Nowhere\n", s, error, line) && s.controls == rt::Settings{}.controls);
    // names with a #, outer white space or quotes survive being written and read
    for (const char* name : {"Screen #2", " leading", "trailing\t", "\"quoted\" name", "a \"b\" # c ", "plain", ""}) {
        rt::Settings named;
        named.monitor = name, named.gpu = name;
        CHECK(parse(rt::settings_text(named).c_str(), s, error, line) && s.monitor == name && s.gpu == name);
    }
    CHECK(parse("[display]\nmonitor = \"A # B\"  # the second one\n", s, error, line) && s.monitor == "A # B");
    CHECK(!parse("[display]\nmonitor = \"no end\n", s, error, line) && line == 2);
    CHECK(!parse("[display]\nmonitor = \"one\" two\n", s, error, line) && line == 2);

    // going on past mistakes: five kinds, each named with its line, and every good line kept
    {
        std::istringstream in("[display]\ninternal_scale = 4\nanisotropy = 3\nnot_a_key = 1\nvsync = maybe\n[nowhere]\nscanlines = 1\n"
                              "[console]\nlanguage = 3\nfullscreen\n[controls]\na = key:Q, pad:Nowhere\nb = key:Z\n");
        std::vector<std::string> problems;
        s = rt::Settings{};
        rt::parse_settings_keeping_going(in, s, problems);
        CHECK(problems.size() == 6);
        CHECK(problems.size() == 6 && problems[0].starts_with("line 3: ") && problems[1].starts_with("line 4: ") &&
              problems[2].starts_with("line 5: ") && problems[3].starts_with("line 6: ") && problems[4].starts_with("line 10: ") &&
              problems[5].starts_with("line 12: "));
        const rt::Settings d;
        CHECK(s.internal_scale == 4 && s.language == 3 && s.anisotropy == d.anisotropy && s.vsync == d.vsync && s.scanlines == d.scanlines);
        CHECK(s.controls[rt::kCtlA] == d.controls[rt::kCtlA] && s.controls[rt::kCtlB].size() == 1 && s.controls[rt::kCtlB][0].key == "Z");
    }

    // the file itself: written whole, read back; a mistake keeps the rest, leaves <file>.bad and a clean file
    {
        namespace fs = std::filesystem;
        fs::path dir = fs::temp_directory_path() / "qilin_settings_test";
        dir += "-" + std::to_string(std::random_device{}());  // this run's own: runs at once can't share it
        std::error_code ec;
        fs::remove_all(dir, ec);
        const fs::path file = dir / "sub" / "beatthebeat.ini", bad = dir / "sub" / "beatthebeat.ini.bad", tmp = dir / "sub" / "beatthebeat.ini.tmp";
        std::vector<std::string> problems;
        bool unreadable = true;
        // no file: the default one is written (its folder too), nothing to say
        CHECK(rt::settings_text(rt::load_settings_file(file, &problems, &unreadable)) == rt::settings_text(rt::Settings{}));
        CHECK(problems.empty() && !unreadable && fs::exists(file) && !fs::exists(tmp) && !fs::exists(bad));
        rt::Settings saved;
        saved.internal_scale = 6, saved.monitor = "Screen #2 ", saved.language = 5;
        CHECK(rt::save_settings_file(file, saved) && !fs::exists(tmp));
        CHECK(rt::settings_text(rt::load_settings_file(file, &problems, &unreadable)) == rt::settings_text(saved) && problems.empty());
        // a mistake, as an editor with a byte-order mark and CRLF would leave it
        const std::string broken = "\xEF\xBB\xBF[display]\r\ninternal_scale = 2\r\nanisotropy = 3\r\nsetting_from_another_version = 1\r\n"
                                   "[console]\r\nlanguage = 2\r\n";
        {
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out << broken;
        }
        const rt::Settings kept = rt::load_settings_file(file, &problems, &unreadable);
        CHECK(kept.internal_scale == 2 && kept.language == 2 && kept.anisotropy == rt::Settings{}.anisotropy && !unreadable);
        CHECK(problems.size() == 3 && problems[0].find("2 lines") != std::string::npos && problems[0].find("beatthebeat.ini.bad") != std::string::npos);
        CHECK(problems.size() == 3 && problems[1].find("line 3") != std::string::npos && problems[2].find("line 4") != std::string::npos);
        std::stringstream was;
        was << std::ifstream(bad, std::ios::binary).rdbuf();
        CHECK(was.str() == broken);  // the file as it was
        problems.clear();
        CHECK(rt::settings_text(rt::load_settings_file(file, &problems, &unreadable)) == rt::settings_text(kept) && problems.empty());  // the clean file
        // UTF-16 (Notepad's "Unicode") and CR-only line ends: read as the text they are
        {
            const std::string ini = "[display]\ninternal_scale = 5\nmonitor = \"\xC3\x89" "cran\"\n";
            std::string utf16 = "\xFF\xFE";
            for (size_t i = 0; i < ini.size();) {  // (this text: one- and two-byte UTF-8 only)
                const auto c = static_cast<unsigned char>(ini[i]);
                const unsigned v = c < 0x80 ? c : (c & 0x1F) << 6 | (static_cast<unsigned char>(ini[i + 1]) & 0x3F);
                i += c < 0x80 ? 1 : 2;
                utf16 += static_cast<char>(v & 0xFF), utf16 += static_cast<char>(v >> 8);
            }
            std::ofstream(file, std::ios::binary | std::ios::trunc) << utf16;
            problems.clear();
            const rt::Settings wide = rt::load_settings_file(file, &problems, &unreadable);
            CHECK(problems.empty() && wide.internal_scale == 5 && wide.monitor == "\xC3\x89" "cran");
            std::ofstream(file, std::ios::binary | std::ios::trunc) << "[display]\rinternal_scale = 7\rscanlines = 9\r";
            const rt::Settings mac = rt::load_settings_file(file, &problems, &unreadable);
            CHECK(problems.empty() && mac.internal_scale == 7 && mac.scanlines == 9);
#if defined(_WIN32)
            // a mistake in a read-only file: repaired all the same (move_data_file), its one .bad copy beside it, none more per start
            {
                const fs::path ro = dir / "sub" / "readonly.ini";
                std::ofstream(ro, std::ios::binary | std::ios::trunc) << "[display]\nvsync = maybe\n";
                fs::permissions(ro, fs::perms::all & ~(fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write), fs::perm_options::replace, ec);
                CHECK(!ec && (fs::status(ro, ec).permissions() & fs::perms::owner_write) == fs::perms::none);
                problems.clear();
                rt::load_settings_file(ro, &problems, &unreadable);
                rt::load_settings_file(ro, &problems, &unreadable);
                CHECK(fs::exists(dir / "sub" / "readonly.ini.bad") && !fs::exists(dir / "sub" / "readonly.ini.bad.1"));
                fs::permissions(ro, fs::perms::all, fs::perm_options::replace, ec);
                problems.clear();
            }
#endif
            // a first start where the file can't be written: said in the window, not only the log
            std::ofstream(dir / "a-file", std::ios::binary) << "x";
            rt::load_settings_file(dir / "a-file" / "beatthebeat.ini", &problems, &unreadable);
            CHECK(problems.size() == 1 && problems[0].contains("can't be written") && !unreadable);
            problems.clear();
            fs::remove(dir / "a-file", ec);
        }
        // a path that is there and can't be read as a file (a folder): the defaults, said, and nothing written
        problems.clear();
        CHECK(rt::settings_text(rt::load_settings_file(dir / "sub", &problems, &unreadable)) == rt::settings_text(rt::Settings{}));
        CHECK(unreadable && problems.size() == 1 && fs::is_directory(dir / "sub"));
        // a move (NANDMove's, a save's last step): onto a file only when asked to replace it
        const auto put = [](const fs::path& p, const char* contents) { std::ofstream(p, std::ios::binary) << contents; };
        const auto got = [](const fs::path& p) { std::ifstream in(p, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); };
        put(dir / "a", "a"), put(dir / "b", "b");
        CHECK(!rt::move_data_file(dir / "a", dir / "b", false) && got(dir / "a") == "a" && got(dir / "b") == "b");
        CHECK(rt::move_data_file(dir / "a", dir / "c", false) && !fs::exists(dir / "a") && got(dir / "c") == "a");
        CHECK(rt::move_data_file(dir / "c", dir / "b", true) && !fs::exists(dir / "c") && got(dir / "b") == "a");
        // a replacement over a file held for a moment (a virus scanner or the search indexer reading the
        // file just written; the C runtime's open doesn't share deletion, as theirs don't) waits for it
        put(dir / "c", "c");
        {
            auto held = std::make_unique<std::ifstream>(dir / "b", std::ios::binary);
            CHECK(held->is_open());
            std::thread release([&held] {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                held.reset();
            });
            const bool moved = rt::move_data_file(dir / "c", dir / "b", true);
            release.join();
            CHECK(moved && !fs::exists(dir / "c") && got(dir / "b") == "c");
        }
        // and a move of a file held for a moment (NANDMove's of a save just written in /tmp) too
        put(dir / "d", "d");
        {
            auto held = std::make_unique<std::ifstream>(dir / "d", std::ios::binary);
            CHECK(held->is_open());
            std::thread release([&held] {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                held.reset();
            });
            const bool moved = rt::move_data_file(dir / "d", dir / "e", false);
            release.join();
            CHECK(moved && !fs::exists(dir / "d") && got(dir / "e") == "d");
        }
        fs::remove_all(dir, ec);
    }
}

// Texture packs (texture_packs.hpp): Billy Hatcher's names, fixed values (a
// file format), read back in any case; the mip chain; and the class, a dump
// read back as a replacement through its worker (with the stand-in coder).
void test_texture_packs() {
    using namespace rt::gx;
    uint8_t data[32], tlut[32];
    for (unsigned i = 0; i < 32; ++i) data[i] = uint8_t(i + 1), tlut[i] = uint8_t(i + 100);
    // (Names already in packs depend on these values: they must never change.)
    CHECK(pack_name(kTexI8, 8, 4, 1, data, sizeof data, nullptr, 0, 0) == "f281725135c725fc_I8_8x4.png");
    CHECK(pack_name(kTexC4, 8, 8, 1, data, sizeof data, tlut, sizeof tlut, 2) == "e5b49d1f08c969e1_C4_8x8_a11816d7c1a769ae.png");
    CHECK(pack_name(kTexC4, 8, 8, 1, data, sizeof data, tlut, sizeof tlut, 1) != pack_name(kTexC4, 8, 8, 1, data, sizeof data, tlut, sizeof tlut, 2));
    CHECK(pack_name(kTexI8, 8, 4, 2, data, sizeof data, nullptr, 0, 0) != pack_name(kTexI8, 8, 4, 1, data, sizeof data, nullptr, 0, 0));
    // Seed-zero XXH64 reference vectors. Dolphin hashes only base-level texels and the span
    // between the smallest and largest referenced palette entries, inclusive.
    const std::string dolphin = "tex1_4x2_89614b7813c0bd7f_5.png";
    CHECK(dolphin_pack_name(kTexRgb5A3, 4, 2, false, data, sizeof data, nullptr, 0) == dolphin);
    CHECK(dolphin_pack_name(kTexRgb5A3, 4, 2, true, data, sizeof data, nullptr, 0) == "tex1_4x2_m_89614b7813c0bd7f_5.png");
    uint8_t indexed[32];
    for (unsigned i = 0; i < 32; ++i) indexed[i] = i % 2 ? 0x35 : 0x43;
    CHECK(dolphin_pack_name(kTexC4, 8, 8, false, indexed, sizeof indexed, tlut, sizeof tlut) == "tex1_8x8_ec0aa09a5df31c62_eb9879f4c1aae431_8.png");
    CHECK(dolphin_pack_name(kTexC4, 8, 8, false, indexed, sizeof indexed, tlut, 10).empty());
    std::string name;
    CHECK(parse_pack_name("E5B49D1F08C969E1_c4_8X8_A11816D7C1A769AE.PNG", name) && name == "e5b49d1f08c969e1_C4_8x8_a11816d7c1a769ae.png");
    CHECK(parse_pack_name("f281725135c725fc_CMPR_1024x512.png", name) && name == "f281725135c725fc_CMPR_1024x512.png");
    CHECK(parse_pack_name("TEX1_1024X1024_DF67EAAD439CE8A3_5.PNG", name) && name == "tex1_1024x1024_df67eaad439ce8a3_5.png");
    CHECK(parse_pack_name("TEX1_8X8_M_EC0AA09A5DF31C62_EB9879F4C1AAE431_8.PNG", name) &&
          name == "tex1_8x8_m_ec0aa09a5df31c62_eb9879f4c1aae431_8.png");
    CHECK(parse_pack_name("TEX1_8X8_EC0AA09A5DF31C62_$_8.PNG", name) && name == "tex1_8x8_ec0aa09a5df31c62_$_8.png");
    for (const char* not_one : {"f281725135c725fc_I8_8x4", "f281725135c725fc_I8_8x4_a11816d7c1a769ae.png", "e5b49d1f08c969e1_C4_8x8.png",
                                "f281725135c725f_I8_8x4.png", "f281725135c725fc_XY_8x4.png", "f281725135c725fc_I8_8x4x.png", "f281725135c725fc_I8_0x4.png",
                                "frame_00001.png", "tex1_4x2_89614b7813c0bd7f_5_mip1.png", "tex1_8x8_ec0aa09a5df31c62_$_5.png",
                                "tex1_8x8_ec0aa09a5df31c62_8.png", "tex1_8x8_ec0aa09a5df31c62_eb9879f4c1aae431_5.png"})
        CHECK(!parse_pack_name(not_one, name));
    CHECK(texture_format_name(kTexRgb5A3) == "RGB5A3" && texture_format_name(7) == "F7");
    std::vector<uint32_t> px = {0x000000FFu, 0x0000FF00u, 0x00FF0000u, 0xFF000000u, 0, 0, 0, 0};  // 4x2
    mip_chain(px, 4, 2, 3);
    CHECK(px.size() == 8 + 2 + 1 && px[8] == 0x00004040u && px[9] == 0x40400000u && px[10] == 0x20202020u);

    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / "qilin_texture_packs_test";
    dir += "-" + std::to_string(std::random_device{}());  // this run's own: runs at once can't share it
    std::error_code ec;
    fs::remove_all(dir, ec);
    name = "f281725135c725fc_I8_4x2.png";
    {
        TexturePacks packs;
        CHECK(!packs.update() && !packs.active());
        packs.configure({}, dir / "dump");
        CHECK(packs.update() && packs.active() && packs.dumping() && packs.generation() == 1 && packs.want_dump(name));
        packs.dump(name, 4, 2, std::vector<uint32_t>(px.begin(), px.begin() + 8));
        CHECK(!packs.want_dump(name));
        packs.wait_idle();
        CHECK(fs::is_regular_file(dir / "dump" / name));
        // The dump as a pack, in a folder in the load folder, under a name in capitals: read on the worker, levels made.
        fs::create_directories(dir / "load" / "sub", ec);
        fs::copy_file(dir / "dump" / name, dir / "load" / "sub" / "F281725135C725FC_I8_4X2.PNG", ec);
        fs::copy_file(dir / "dump" / name, dir / "load" / "sub" / dolphin, ec);
        packs.configure(dir / "load", {});
        // The folder is indexed on the worker, not in update() on the game's thread: its names come at a later update().
        CHECK(packs.update() && !packs.has(name) && !packs.dumping() && packs.generation() == 2);
        packs.wait_idle();
        CHECK(packs.update() && packs.has(name) && packs.has(dolphin) && packs.has_dolphin_names() && packs.generation() == 3);
        CHECK(packs.replacement(name, true) == nullptr);  // asked for
        packs.wait_idle();
        CHECK(!packs.update() && packs.ready(name));
        const PackImage* p = packs.replacement(name, true);
        CHECK(p && p->width == 4 && p->height == 2 && p->levels == 3 && p->pixels == px && packs.replaced() == 1);
        CHECK(packs.replacement(dolphin, false) == nullptr);
        packs.wait_idle();
        CHECK(!packs.update() && packs.ready(dolphin));
        const auto* alias = packs.replacement(dolphin, false);
        CHECK(alias && alias->pixels.size() == 8 && std::equal(alias->pixels.begin(), alias->pixels.end(), px.begin()));
        // Reload: what was read is dropped, the folder read again; the names in use are kept until then,
        // and the same names read again change nothing more.
        packs.reload();
        CHECK(packs.update() && packs.has(name) && !packs.ready(name) && packs.generation() == 4);
        packs.wait_idle();
        CHECK(!packs.update() && packs.has(name) && packs.generation() == 4);
        // A file that can't be read: the game's own texture stays, nothing stops.
        fs::remove(dir / "load" / "sub" / "F281725135C725FC_I8_4X2.PNG", ec);
        fs::remove(dir / "load" / "sub" / dolphin, ec);
        std::ofstream(dir / "load" / name, std::ios::binary) << "no";
        packs.reload();
        CHECK(packs.update() && packs.has(name) && packs.has_dolphin_names());  // (the names in use, until the folder is read)
        packs.wait_idle();
        CHECK(packs.update() && packs.has(name) && !packs.has(dolphin) && !packs.has_dolphin_names() && packs.generation() == 6 &&
              packs.replacement(name, false) == nullptr);
        packs.wait_idle();
        CHECK(!packs.update() && !packs.ready(name) && packs.replacement(name, false) == nullptr);
    }
    fs::remove_all(dir, ec);
}

}  // namespace

// ---------------------------------------------------------------- compressed images, `qilin extract`

std::vector<uint8_t> slurp(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

void test_extract() {
    namespace fs = std::filesystem;
    namespace t = compressed::testing;
    failures += t::run_compressed_disc_tests();
    // A GCZ whose last block (the disc ends 0x1007 bytes into it, a zlib block as write_gcz
    // alternates) was compressed whole, padding and all: read as the disc, the padding dropped.
    {
        // (Cut from the whole sample: gamecube_sample() puts its padding runs at fixed offsets.)
        t::Source gc = t::gamecube_sample();
        gc.iso.resize(2 * 0x4000 + 0x1007);
        std::vector<uint8_t> padded = gc.iso;
        padded.resize(3 * 0x4000, 0);
        std::vector<uint8_t> gcz = t::write_gcz(padded, 0x4000);
        for (int i = 0; i < 8; ++i) gcz[16 + size_t(i)] = static_cast<uint8_t>(uint64_t{gc.iso.size()} >> (8 * i));
        auto image = compressed::Image::open(t::reader(gcz), gcz.size());
        if (!image) std::println(stderr, "padded GCZ: {}", image.error());
        std::string why;
        CHECK(image && image->disc_size() == gc.iso.size());
        if (image) {
            CHECK(t::reads_back(gc.iso, [&](uint64_t o, std::span<uint8_t> out) { return image->read_disc(o, out); }, why));
            if (!why.empty()) std::println(stderr, "padded GCZ: {}", why);
        }
    }
    const fs::path root = temp_root() / std::format("qilin-extract-{}", std::random_device{}());
    fs::create_directories(root);
    const auto write = [&](const std::string& name, const std::vector<uint8_t>& bytes) {
        std::ofstream(root / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        return root / name;
    };
    std::vector<t::WiiFile> files;
    const t::Source wii = t::wii_sample(&files);
    const auto part = [&](uint64_t at, uint64_t n) { return std::vector<uint8_t>(wii.data.begin() + std::ptrdiff_t(at), wii.data.begin() + std::ptrdiff_t(at + n)); };
    const auto disc = [&](uint64_t at, uint64_t n) { return std::vector<uint8_t>(wii.iso.begin() + std::ptrdiff_t(at), wii.iso.begin() + std::ptrdiff_t(at + n)); };
    const uint64_t p = wii.partition;
    const t::Spec specs[] = {{true, t::kZstd, 0x8000}, {false, t::kLzma2, 0x200000},
                             {true, t::kBzip2, 0x8000}, {false, t::kBzip2, 0x200000}};
    for (const t::Spec& spec : specs) {
        const std::string extension = spec.rvz ? "rvz" : "wia";
        const bool bzip2 = spec.method == t::kBzip2;
        const std::string filename = (bzip2 ? "bzip2." : "game.") + extension;
        const fs::path image = write(filename, t::write_wia(wii, spec));
        const fs::path out = root / (bzip2 ? "bzip2-" + extension : extension);
        const Extracted e = extract_image(image, out);
        CHECK(e.code == 0);
        if (e.code != 0) {
            std::println(stderr, "extract: {}", e.message);
            continue;
        }
        CHECK(e.message.starts_with(std::format("Extracted {} ({}, disc RQLE01 revision 1): 4 files", filename,
                                                spec.rvz ? "RVZ" : "WIA")));
        CHECK(slurp(out / "sys" / "boot.bin") == part(0, 0x440));
        CHECK(slurp(out / "sys" / "bi2.bin") == part(0x440, 0x2000));
        CHECK(slurp(out / "sys" / "apploader.img") == part(0x2440, 0x230));
        CHECK(slurp(out / "sys" / "main.dol") == part(0x4000, 0x500));
        const uint32_t fst_size = uint32_t{wii.data[0x428]} << 24 | uint32_t{wii.data[0x429]} << 16 | uint32_t{wii.data[0x42A]} << 8 | wii.data[0x42B];
        CHECK(slurp(out / "sys" / "fst.bin") == part(0x6000, uint64_t{fst_size} << 2));
        for (const t::WiiFile& f : files) CHECK(slurp(out / "files" / native_path(f.path)) == part(f.offset, f.size));
        CHECK(fs::is_directory(out / "files" / "data"));
        CHECK(slurp(out / "disc" / "header.bin") == disc(0, 0x100));
        CHECK(slurp(out / "disc" / "region.bin") == disc(0x4E000, 0x20));
        CHECK(slurp(out / "ticket.bin") == disc(p, 0x2A4));
        CHECK(slurp(out / "tmd.bin") == disc(p + 0x2C0, 0x208));
        CHECK(slurp(out / "cert.bin") == disc(p + 0x500, 0x400));
        CHECK(slurp(out / "h3.bin") == disc(p + 0x8000, 0x18000));
        CHECK(!fs::exists(root / ("." + out.filename().string() + ".partial")));
        // identify reads the folder: the disc's ID and revision (its main.dol is no build this port knows).
        const Identity id = identify(out, "");
        CHECK(id.code == 3 && id.id == "RQLE01" && id.version == "1");
    }
    // Into a folder that isn't empty: refused.
    const Extracted again = extract_image(root / "game.rvz", root / "rvz");
    CHECK(again.code == 2 && again.message.find("isn't empty") != std::string::npos);
    // An empty folder is fine.
    fs::create_directories(root / "empty");
    CHECK(extract_image(root / "game.rvz", root / "empty").code == 0 && fs::is_regular_file(root / "empty" / "sys" / "main.dol"));
    // A folder named with a trailing separator ("slash/"): the same folder, its work folder beside it.
    {
        const Extracted slash = extract_image(root / "game.rvz", (root / "slash") / "");
        if (slash.code != 0) std::println(stderr, "extract into slash/: {}", slash.message);
        CHECK(slash.code == 0 && fs::is_regular_file(root / "slash" / "sys" / "main.dol") && !fs::exists(root / "slash" / "..partial") &&
              !fs::exists(root / ".slash.partial"));
    }
    // Into a folder under a file: can't be made, said once, with one full stop at the end.
    {
        const Extracted under_file = extract_image(root / "game.rvz", write("a-file", {1}) / "sub");
        CHECK(under_file.code == 2 && under_file.message.starts_with("Can't create a folder in ") && under_file.message.ends_with(".") &&
              !under_file.message.ends_with(".."));
    }
    // An empty image (a download that never started): said so.
    const Extracted empty_image = extract_image(write("empty.rvz", {}), root / "from-empty");
    CHECK(empty_image.code == 2 && empty_image.message == "empty.rvz is empty (0 bytes): the download or copy didn't finish. Copy the disc image again." &&
          !fs::exists(root / "from-empty"));
    // Encrypted Wii images: exit 4, Dolphin's disc tool unpacks them.
    std::vector<uint8_t> wbfs(0x400, 0);
    std::memcpy(wbfs.data(), "WBFS", 4);
    for (const fs::path& image : {write("game.iso", wii.iso), write("game.gcz", t::write_gcz(wii.iso, 0x8000)), write("game.wbfs", wbfs)}) {
        const Extracted e = extract_image(image, root / "encrypted");
        CHECK(e.code == 4 && e.message.find("Dolphin's disc tool unpacks it") != std::string::npos);
        CHECK(!fs::exists(root / "encrypted"));
    }
    // Damaged: exit 2, and no folder (a chunk late in the image, past the system files).
    std::vector<uint8_t> damaged = t::write_wia(wii, {true, t::kZstd, 0x8000});
    std::vector<size_t> frames;
    for (size_t i = 0; i + 4 <= damaged.size(); ++i)
        if (damaged[i] == 0x28 && damaged[i + 1] == 0xB5 && damaged[i + 2] == 0x2F && damaged[i + 3] == 0xFD) frames.push_back(i);
    CHECK(frames.size() > 6);
    if (frames.size() > 6) damaged[frames[frames.size() - 6]] ^= 0xFF;  // data/big.bin's (the last two frames are the tables)
    const Extracted bad = extract_image(write("damaged.rvz", damaged), root / "damaged");
    CHECK(bad.code == 2 && !fs::exists(root / "damaged") && !fs::exists(root / ".damaged.partial"));
    CHECK(extract_image(root / "missing.rvz", root / "missing").code == 2);
    std::error_code ec;
    fs::remove_all(root, ec);
}

// F3 and F11 write the settings off the main thread (save_settings_later): the latest copy is
// what ends up in the file, and a save_settings after it isn't undone by a copy still waiting.
void test_settings_later() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("qilin_settings_later-" + std::to_string(std::random_device{}()));
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path file = dir / "beatthebeat.ini";
    const auto set_env = [](const char* name, const std::string& value) {
#if defined(_WIN32)
        _putenv_s(name, value.c_str());
#else
        if (value.empty()) unsetenv(name);
        else setenv(name, value.c_str(), 1);
#endif
    };
    set_env("QILIN_SETTINGS", file.string());
    rt::Settings& s = rt::settings();
    const auto text = [&] {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    s.performance_overlay = true;
    rt::save_settings_later();
    CHECK(rt::finish_settings_saves(5000));
    CHECK(text().find("performance_overlay = true") != std::string::npos);
    s.performance_overlay = false;
    rt::save_settings_later();
    s.performance_overlay = true;
    rt::save_settings_later();  // the latest of the two
    CHECK(rt::finish_settings_saves(5000));
    CHECK(text().find("performance_overlay = true") != std::string::npos && !rt::settings_save_failed());
    s.performance_overlay = false;
    rt::save_settings_later();
    s.performance_overlay = true;
    CHECK(rt::save_settings());  // newer than the copy waiting, if it still is
    CHECK(rt::finish_settings_saves(5000));
    CHECK(text().find("performance_overlay = true") != std::string::npos);
    s.performance_overlay = false;
    set_env("QILIN_SETTINGS", "");
    fs::remove_all(dir, ec);
}

void test_audio_queue_recovery() {
    rt::host::AudioQueueRecovery recovery;
    constexpr int bytes_per_ms = 128;
    constexpr int old_target = 55 * bytes_per_ms, new_target = 84 * bytes_per_ms;
    constexpr int queued = 30 * bytes_per_ms, incoming = 3 * bytes_per_ms;
    CHECK(recovery.silence_needed(old_target, 0, incoming, false) == 0);
    CHECK(recovery.silence_needed(old_target, queued, incoming, true) == 0);
    CHECK(recovery.silence_needed(new_target, queued, incoming, true) == new_target - queued - incoming);
    recovery.queued_block(new_target, new_target);
    CHECK(recovery.silence_needed(new_target, queued, incoming, true) == 0);
    CHECK(recovery.silence_needed(new_target, 0, incoming, true) == new_target - incoming);
    recovery.queued_block(new_target, new_target);
    CHECK(recovery.silence_needed(old_target, queued, incoming, true) == 0);
    CHECK(recovery.silence_needed(new_target, new_target, incoming, true) == 0);
}

void test_audio_health() {
    // Three dry moments within ten seconds add 10 ms, four times at most.
    rt::host::AudioCushion cushion;
    CHECK(cushion.ms(0) == 0);
    CHECK(!cushion.dry(1'000, 60) && !cushion.dry(5'000, 60) && cushion.ms(5'000) == 0);
    CHECK(cushion.dry(9'000, 60) && cushion.ms(9'000) == 10);
    CHECK(!cushion.dry(13'000, 60) && !cushion.dry(14'000, 60) && cushion.dry(15'000, 60));  // (counted afresh after each)
    CHECK(cushion.dry(15'300, 60) && cushion.ms(15'300) == 30);  // (right after a step: it wasn't enough)
    for (int i = 0; i < 20; ++i) cushion.dry(15'400 + i, 60);
    CHECK(cushion.ms(15'500) == rt::host::AudioCushion::kMostMs);
    // A minute with none takes 10 ms back; one that proves too soon makes the next wait longer.
    CHECK(cushion.ms(75'000) == 40 && cushion.ms(75'500) == 30 && cushion.ms(100'000) == 30);
    cushion.dry(100'000, 60), cushion.dry(100'100, 60);
    CHECK(cushion.dry(100'200, 60) && cushion.ms(100'200) == 40);
    CHECK(cushion.ms(161'000) == 40 && cushion.ms(220'200) == 30);
    // Apart, or a stall no queue covers (a load): nothing is added.
    rt::host::AudioCushion apart;
    for (uint64_t t = 0; t < 100'000; t += 6'000) CHECK(!apart.dry(t, 60));
    for (uint64_t t = 200'000; t < 201'000; t += 100) CHECK(!apart.dry(t, 400));
    CHECK(apart.ms(201'000) == 0);

    rt::host::SoundWatch watch;
    constexpr uint64_t ms = 1'000'000;
    watch.device_read(5 * ms, true);  // before the game's first block: empty by right
    CHECK(watch.game_block(10 * ms) == -1);
    CHECK(watch.game_block(13 * ms) == 3.0 && watch.game_block(43 * ms) == 30.0);
    watch.device_read(15 * ms, false), watch.device_read(50 * ms, true);
    auto seen = watch.take();
    CHECK(seen.reads == 3 && seen.short_reads == 1 && seen.game_wait_ms == 30.0 && seen.device_wait_ms == 35.0);
    // A pause is no wait, and its empty queue no gap.
    watch.restart();
    watch.device_read(9'000 * ms, true);
    CHECK(watch.game_block(9'001 * ms) == -1);
    seen = watch.take();
    CHECK(seen.reads == 1 && seen.short_reads == 0 && seen.game_wait_ms == 0 && seen.device_wait_ms == 0);
}

int main(int argc, char** argv) {
    // qilin_tests --identify-unicode <qilin>: the one test that runs the program.
    if (argc == 3 && std::string_view(argv[1]) == "--identify-unicode") {
        test_identify_unicode(argv[2]);
        if (failures) return 1;
        std::println("all tests passed");
        return 0;
    }
    // qilin_tests --paired-model <cases>: guest.hpp's helpers for tools/tests/paired_model_test.py.
    if (argc == 3 && std::string_view(argv[1]) == "--paired-model") return run_paired_model(argv[2]);
    test_dpl2();
    test_audio_queue_recovery();
    test_audio_health();
    test_settings();
    test_settings_later();
    test_textures();
    test_texture_paths();
    test_viewports();
    test_texture_cache_bound();
    test_pipeline_save_failures();
    test_copy_reads();
    test_texture_packs();
    test_input_script();
    test_estimates();
    test_libraries();
    test_natives();
    test_sha256();
    test_dol();
    test_identify();
    test_extract();
    {
        // The same in a folder very deep in others, as the launcher names one on Windows (\\?\C:\...).
        const deep::Folder far_down("qilin-tests");
        test_root = far_down.path;
        test_identify();
        test_extract();
        test_root.clear();
    }
    test_symbols();
    test_decoder();
    test_cfg();
    test_cfg_ori_table_address();
    test_cfg_loop_callback();
    test_cfg_far_bound_check();
    test_cfg_table_bounds();
    test_cfg_nop_padding();
    test_lifter();
    test_runtime();
    test_native_memory_polling();
    test_native_memory_model();
    test_float();
    test_paired();
    test_hwaccess();
    test_time_base();  // last: it moves the game's clock back by a skipped pause
    if (failures) {
        std::println(stderr, "{} check(s) failed", failures);
        return 1;
    }
    std::println("all tests passed");
    return 0;
}
