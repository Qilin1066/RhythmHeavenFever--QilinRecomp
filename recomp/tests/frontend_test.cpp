// The recompiler's front end without a disc: a GameCube disc of the test's own
// unpacked from an ISO, a CISO and a GCZ (`qilin extract`, and what `qilin
// identify` says of each), into a folder with a Japanese and accented name
// and into one deep enough to pass Windows' 260-character limit; a Wii disc
// as a CISO (encrypted: Dolphin's disc tool); a damaged RVZ header; and the
// control-flow analysis on hand-written instructions (a jump table past a
// dcbz_l, a `bc` that branches always).
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include "cfg.hpp"
#include "compressed_disc_test.hpp"
#include "decoder.hpp"
#include "dol.hpp"
#include "extract.hpp"
#include "identify.hpp"

namespace fs = std::filesystem;
using namespace qilin;
using Bytes = std::vector<uint8_t>;

namespace {

int failures = 0;
void check(bool ok, const std::string& what) {
    if (ok) return;
    ++failures;
    std::fprintf(stderr, "frontend_test: FAILED %s\n", what.c_str());
}

void put32(Bytes& b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) b[at + static_cast<size_t>(i)] = static_cast<uint8_t>(v >> (24 - 8 * i));
}

// A path that works past 260 characters on Windows (the test reads back what extract wrote).
fs::path reachable(const fs::path& p) {
#if defined(_WIN32)
    const std::wstring text = fs::absolute(p).lexically_normal().make_preferred().native();
    if (text.starts_with(L"\\\\?\\")) return text;
    if (text.starts_with(L"\\\\")) return fs::path(L"\\\\?\\UNC\\" + text.substr(2));
    return fs::path(L"\\\\?\\" + text);
#else
    return p;
#endif
}

Bytes slurp(const fs::path& p) {
    std::ifstream f(reachable(p), std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

void spill(const fs::path& p, const Bytes& bytes) {
    std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// A GameCube disc: boot.bin, bi2.bin, an apploader, main.dol, the FST and two files, one of them
// three long names deep; a block of zeros (left out of the CISO).
struct Cube {
    Bytes iso;
    static constexpr const char* kDeepDir1 = "a-folder-with-a-rather-long-name-0123456789";
    static constexpr const char* kDeepDir2 = "another-long-folder-name-abcdefghijklmno";
    static constexpr const char* kDeepFile = "a-file-whose-name-is-long-as-well.bin";
    Bytes file_bytes(uint32_t offset, uint32_t size) const { return Bytes(iso.begin() + offset, iso.begin() + offset + size); }
};

Cube make_cube() {
    Cube c;
    Bytes& d = c.iso;
    d.assign(0x20000, 0);
    std::memcpy(d.data(), "GQLE01", 6);
    std::memcpy(d.data() + 0x20, "QILIN CUBE", 10);
    put32(d, 0x1C, 0xC2339F3Du);
    for (size_t i = 0x440; i < 0x2440; ++i) d[i] = static_cast<uint8_t>(i * 3);  // bi2.bin
    std::memcpy(d.data() + 0x2440, "2026/12/23", 10);                         // the apploader
    put32(d, 0x2440 + 0x14, 0x200);
    put32(d, 0x2440 + 0x18, 0x10);
    for (size_t i = 0x2460; i < 0x2670; ++i) d[i] = static_cast<uint8_t>(i * 7 + 1);
    put32(d, 0x4000, 0x100);  // main.dol: one text section of 0x400 bytes
    put32(d, 0x4000 + 0x48, 0x80003100u);
    put32(d, 0x4000 + 0x90, 0x400);
    put32(d, 0x4000 + 0xE0, 0x80003100u);
    for (size_t i = 0x4100; i < 0x4500; ++i) d[i] = static_cast<uint8_t>(i * 11);
    for (size_t i = 0x8000; i < 0x8040; ++i) d[i] = static_cast<uint8_t>(i ^ 0x5A);
    for (size_t i = 0x9000; i < 0x9000 + 0x2345; ++i) d[i] = static_cast<uint8_t>(i * 13 + (i >> 8));
    // The FST at 0x6000: root, opening.bnr, dir1/, dir1/dir2/, dir1/dir2/file. GameCube offsets
    // are as they are (a Wii disc's are >> 2).
    Bytes fst(6 * 12, 0), names;
    const auto entry = [&](size_t i, bool dir, const char* name, uint32_t a, uint32_t b) {
        put32(fst, i * 12, (dir ? 0x01000000u : 0) | static_cast<uint32_t>(names.size()));
        put32(fst, i * 12 + 4, a);
        put32(fst, i * 12 + 8, b);
        for (const char* s = name; *s; ++s) names.push_back(static_cast<uint8_t>(*s));  // (an insert of it all: GCC 14 warns of an overflow that isn't)
        names.push_back(0);
    };
    entry(0, true, "", 0, 6);
    names.clear();
    put32(fst, 0, 0x01000000u);
    entry(1, false, "opening.bnr", 0x8000, 0x40);
    entry(2, true, Cube::kDeepDir1, 0, 5);
    entry(3, true, Cube::kDeepDir2, 2, 5);
    entry(4, false, Cube::kDeepFile, 0x9000, 0x2345);
    entry(5, false, "\x83\x65\x83\x58\x83\x67.bin", 0x8000, 0x20);  // a Shift-JIS name (a Japanese disc's)
    fst.insert(fst.end(), names.begin(), names.end());
    while (fst.size() % 4) fst.push_back(0);
    std::memcpy(d.data() + 0x6000, fst.data(), fst.size());
    put32(d, 0x420, 0x4000);
    put32(d, 0x424, 0x6000);
    put32(d, 0x428, static_cast<uint32_t>(fst.size()));
    put32(d, 0x42C, static_cast<uint32_t>(fst.size()));
    // 0x10000-0x18000 stays zero (a CISO leaves it out); the rest after the files is padding.
    for (size_t i = 0x18000; i < d.size(); ++i) d[i] = static_cast<uint8_t>(i * 29);
    return c;
}

void test_gamecube_images(const fs::path& root) {
    const Cube cube = make_cube();
    namespace t = compressed::testing;
    const KnownBuild builds[] = {{std::string_view("0000000000000000000000000000000000000000000000000000000000000000"), "GQLE01", 0,
                                  "Fixture Cube"}};
    struct Kind {
        const char* extension;
        Bytes bytes;
    };
    const Kind kinds[] = {{"iso", cube.iso}, {"ciso", t::write_ciso(cube.iso, 0x8000)}, {"gcz", t::write_gcz(cube.iso, 0x4000)}};
    for (const Kind& kind : kinds) {
        const std::string ext = kind.extension;
        const fs::path image = root / ("cube." + ext);
        spill(image, kind.bytes);
        // identify: the right disc, read directly (a GameCube disc keeps nothing encrypted; it was
        // said to need Dolphin's disc tool).
        const Identity id = identify(image, "", builds);
        check(id.code == 0 && id.message.contains("It is read directly"), ext + ": identify reads it directly: " + id.message);
        const fs::path out = root / ("out-" + ext);
        const Extracted e = extract_image(image, out);
        check(e.code == 0, ext + ": extracted: " + e.message);
        if (e.code != 0) continue;
        check(slurp(out / "sys" / "boot.bin") == cube.file_bytes(0, 0x440), ext + ": boot.bin");
        check(slurp(out / "sys" / "apploader.img") == cube.file_bytes(0x2440, 0x230), ext + ": apploader.img");
        check(slurp(out / "sys" / "main.dol") == cube.file_bytes(0x4000, 0x500), ext + ": main.dol");
        check(slurp(out / "files" / "opening.bnr") == cube.file_bytes(0x8000, 0x40), ext + ": opening.bnr");
        check(slurp(out / "files" / "%83e%83X%83g.bin") == cube.file_bytes(0x8000, 0x20), ext + ": a Shift-JIS name, its bytes as %XX");
        check(slurp(out / "files" / Cube::kDeepDir1 / Cube::kDeepDir2 / Cube::kDeepFile) == cube.file_bytes(0x9000, 0x2345),
              ext + ": the deep file");
    }

    // Into a folder with a Japanese and accented name: the work folder beside it is named from
    // it in UTF-8 (on Windows a narrow name went through the ANSI code page).
    {
        const fs::path out = root / fs::path(u8"ディスク-é");
        const Extracted e = extract_image(root / "cube.iso", out);
        check(e.code == 0 && fs::is_regular_file(out / "files" / "opening.bnr"), "a Unicode folder: " + e.message);
        check(!fs::exists(root / fs::path(u8".ディスク-é.partial")), "a Unicode folder: no work folder left");
    }

    // Deep enough for the deepest file to pass 260 characters (the folder itself doesn't): on
    // Windows that failed with "can't create" unless the system allowed long paths.
    {
        fs::path parent = root;
        while (parent.native().size() < 170) parent /= "deeper-and-deeper";
        fs::create_directories(parent);
        const fs::path out = parent / "out";
        const Extracted e = extract_image(root / "cube.iso", out);
        check(e.code == 0, "a deep folder: " + e.message);
        check(slurp(out / "files" / Cube::kDeepDir1 / Cube::kDeepDir2 / Cube::kDeepFile) == cube.file_bytes(0x9000, 0x2345),
              "a deep folder: the deepest file");
    }

    // A cut-short CISO: refused at the open, nothing written.
    {
        Bytes cut = t::write_ciso(cube.iso, 0x8000);
        cut.resize(cut.size() - 0x8000);
        spill(root / "cut.ciso", cut);
        const Extracted e = extract_image(root / "cut.ciso", root / "from-cut");
        check(e.code == 2 && e.message.contains("cut short") && !fs::exists(root / "from-cut"), "a cut-short CISO: " + e.message);
    }
}

void test_wii_images(const fs::path& root) {
    namespace t = compressed::testing;
    const t::Source wii = t::wii_sample();
    // A Wii disc as a CISO: its partition is encrypted, so Dolphin's disc tool unpacks it (exit 4).
    spill(root / "wii.ciso", t::write_ciso(wii.iso, 0x8000));
    const Extracted e = extract_image(root / "wii.ciso", root / "from-wii-ciso");
    check(e.code == 4 && e.message.contains("a CISO image") && e.message.contains("Dolphin's disc tool unpacks it") &&
              !fs::exists(root / "from-wii-ciso"),
          "a Wii CISO: " + e.message);
    // An RVZ whose header was damaged in the copy: said so at once, nothing written.
    Bytes rvz = t::write_wia(wii, {true, t::kZstd, 0x8000});
    rvz[0x25] ^= 1;  // the disc's size
    spill(root / "damaged.rvz", rvz);
    const Extracted bad = extract_image(root / "damaged.rvz", root / "from-damaged");
    check(bad.code == 2 && bad.message.contains("header is damaged") && !fs::exists(root / "from-damaged"), "a damaged RVZ header: " + bad.message);
}

// ---------------------------------------------------------------- control flow

// A DOL of one text section (`code` at 0x80003100) and one data section (`data` at 0x80010000).
Bytes make_dol(const std::vector<uint32_t>& code, const std::vector<uint32_t>& data) {
    const uint32_t text_size = static_cast<uint32_t>(4 * code.size()), data_size = static_cast<uint32_t>(4 * data.size());
    Bytes b(0x100 + text_size + data_size, 0);
    put32(b, 0x00, 0x100);
    put32(b, 0x48, 0x80003100u);
    put32(b, 0x90, text_size);
    put32(b, 0x1C, 0x100 + text_size);  // data0
    put32(b, 0x64, 0x80010000u);
    put32(b, 0xAC, data_size);
    put32(b, 0xE0, 0x80003100u);
    for (size_t i = 0; i < code.size(); ++i) put32(b, 0x100 + 4 * i, code[i]);
    for (size_t i = 0; i < data.size(); ++i) put32(b, 0x100 + text_size + 4 * i, data[i]);
    return b;
}

void test_cfg() {
    // A switch whose table address is built before a dcbz_l on it: dcbz_l reads rA (it names rA
    // first), so the address still comes from the lis/addi pair.
    const std::vector<uint32_t> code = {
        0x28030002u,  // cmplwi r3, 2
        0x4181002Cu,  // bgt default
        0x3C808001u,  // lis r4, 0x8001
        0x5460103Au,  // slwi r0, r3, 2
        0x38840000u,  // addi r4, r4, 0
        0x10042FECu,  // dcbz_l r4, r5
        0x7C84002Eu,  // lwzx r4, r4, r0
        0x7C8903A6u,  // mtctr r4
        0x4E800420u,  // bctr
        0x4E800020u,  // case 0: blr
        0x4E800020u,  // case 1: blr
        0x4E800020u,  // case 2: blr
        0x4E800020u,  // default: blr
    };
    const Bytes bytes = make_dol(code, {0x80003124u, 0x80003128u, 0x8000312Cu, 0});
    const auto dol = Dol::parse(bytes);
    check(dol.has_value(), "the test DOL parses");
    if (dol) {
        check(ppc::decode(0x10042FECu).op == ppc::Op::dcbz_l, "dcbz_l r4, r5 decodes");
        Cfg cfg(*dol);
        cfg.run();
        const auto it = cfg.functions().find(0x80003100u);
        check(it != cfg.functions().end(), "the function is found");
        if (it != cfg.functions().end()) {
            const Function& f = it->second;
            check(f.jtabs.size() == 1 && f.jtabs[0].proven && f.jtabs[0].entries.size() == 3 && f.itails.empty(),
                  "a jump table past a dcbz_l on its address is resolved and proven");
        }
    }
    // bc with BO 1z1zz (20) branches always: nothing falls through it.
    check(Cfg::is_terminator(ppc::decode(0x42800008u)), "bc 20,0,+8 ends the straight line");
    check(!Cfg::is_terminator(ppc::decode(0x41820008u)), "beq +8 doesn't");
    check(!Cfg::is_terminator(ppc::decode(0x42800009u)), "bcl 20,0,+8 (a call) doesn't");
}

// Images with bytes changed at random (a fixed seed): opened or refused, never a crash, a read
// out of place or gigabytes of tables; and sizes no disc has, refused by name.
void test_damaged_images(const fs::path& root) {
    namespace t = compressed::testing;
    const Cube cube = make_cube();
    const t::Spec specs[] = {{.rvz = true, .method = 5}, {.rvz = false, .method = 0}};
    std::vector<std::pair<Bytes, bool>> images;  // the image; whether its headers have hashes
    images.emplace_back(t::write_ciso(cube.iso, 0x8000), false);
    images.emplace_back(t::write_gcz(cube.iso, 0x4000), false);
    for (const t::Spec& spec : specs) images.emplace_back(t::write_wia(t::gamecube_sample(), spec), true);
    std::mt19937 random(20261224);
    for (const auto& [image, hashed] : images)
        for (int round = 0; round < 200; ++round) {
            Bytes b = image;
            for (uint32_t n = random() % 4 + 1; n; --n) b[random() % (round % 2 ? b.size() : 0x140)] = static_cast<uint8_t>(random());
            if (round % 5 == 0) b.resize(random() % b.size());
            else if (hashed) t::rehash(b);
            const auto opened = compressed::Image::open(t::reader(b), b.size());
            if (!opened) {
                check(!opened.error().empty(), "a refused image says why");
                continue;
            }
            Bytes part(0x9000);
            const uint64_t size = opened->disc_size();
            for (const uint64_t at : {uint64_t{0}, uint64_t{0x7FF1}, size / 2}) (void)opened->read_disc(at, part);
        }
    {
        Bytes b = t::write_gcz(cube.iso, 0x4000);
        b[21] = 0x10;  // 2^44 bytes
        const auto opened = compressed::Image::open(t::reader(b), b.size());
        check(!opened && opened.error().contains("more than any disc holds"), "a GCZ of 17 TB is refused");
    }
    {
        Bytes b = t::write_wia(t::gamecube_sample(), specs[0]);
        put32(b, 0x48 + 0xC4, 0x00FFFFFF);
        t::rehash(b);
        const auto opened = compressed::Image::open(t::reader(b), b.size());
        check(!opened && opened.error().contains("has room for"), "an RVZ of 16 million chunks is refused");
    }
    // The file system table of a plain image.
    for (int round = 0; round < 25; ++round) {
        Bytes b = cube.iso;
        for (int n = 0; n < 3; ++n) b[0x6000 + random() % 0x100] = static_cast<uint8_t>(random());
        spill(root / "damaged.iso", b);
        const Extracted e = extract_image(root / "damaged.iso", root / ("from-damaged-" + std::to_string(round)));
        check(e.code == 0 || !e.message.empty(), "a damaged table says why");
    }
}

}  // namespace

int main() {
    std::error_code ec;
    const fs::path root = fs::temp_directory_path() / ("qilin-frontend-" + std::to_string(std::random_device{}()));
    fs::create_directories(root, ec);
    // (compressed_disc_test.hpp's own: the readers these extractions go through.)
    failures += compressed::testing::run_compressed_disc_tests();
    test_gamecube_images(root);
    test_wii_images(root);
    test_damaged_images(root);
    test_cfg();
    fs::remove_all(reachable(root), ec);
    if (failures) std::fprintf(stderr, "frontend_test: %d failed\n", failures);
    else std::printf("frontend_test: all passed\n");
    return failures ? 1 : 0;
}
