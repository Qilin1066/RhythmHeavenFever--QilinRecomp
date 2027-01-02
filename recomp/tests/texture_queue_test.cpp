// Exercise the real worker with deterministic blocking image I/O.
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>
#include "texture_packs.hpp"

namespace {
std::mutex mutex;
std::condition_variable changed;
bool first_entered = false, release_first = false, barrier_entered = false;
unsigned reads = 0;
std::string first_name, barrier_name, odd_name, flat_name;
}

namespace qilin::rt::gx {
bool load_png(const std::filesystem::path& file, uint32_t& width, uint32_t& height, std::vector<uint32_t>& pixels, std::string&) {
    std::unique_lock lock(mutex);
    ++reads;
    if (file.filename().string() == first_name) {
        first_entered = true; changed.notify_all();
        changed.wait(lock, [] { return release_first; });
    }
    if (file.filename().string() == barrier_name) { barrier_entered = true; changed.notify_all(); }
    if (file.filename() == odd_name || file.filename() == flat_name) {
        width = 5;
        height = 1;
        pixels = {0xff000000, 0xff000000, 0xff000000, 0xff000000, 0xff0000ff};
        return true;
    }
    width = height = 1; pixels = {0xffffffff};
    return true;
}
bool save_png(const std::filesystem::path&, uint32_t, uint32_t, const uint32_t*, std::string&) { return true; }
NewPng save_new_png(const std::filesystem::path& file, uint32_t width, uint32_t height, const uint32_t* pixels, std::string& error) {
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) return NewPng::kept;
    return save_png(file, width, height, pixels, error) ? NewPng::written : NewPng::failed;
}

}

namespace {
// A DDS picture of 4x4 DXT1 pixels in one colour (565), its header as the tools write it.
std::vector<uint8_t> small_dds(uint32_t width, uint32_t height, uint16_t colour) {
    std::vector<uint8_t> b(128 + 8, 0);
    const auto put = [&](size_t at, uint32_t v) { for (unsigned k = 0; k < 4; ++k) b[at + k] = uint8_t(v >> (8 * k)); };
    put(0, 0x20534444), put(4, 124), put(8, 0x1007), put(12, height), put(16, width), put(20, 8);
    put(76, 32), put(80, 4), put(84, 0x31545844), put(108, 0x1000);
    b[128] = uint8_t(colour), b[129] = uint8_t(colour >> 8);
    return b;
}
}  // namespace

std::string queue_test_name(unsigned i) {
    char name[64]; std::snprintf(name,sizeof name,"%016llx_I4_1x1.png", static_cast<unsigned long long>(i)); return name;
}

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    using namespace std::chrono_literals;
    if (argc != 2) return 2;
    const auto root = fs::absolute(argv[1]).lexically_normal();
    if (root.parent_path() != fs::current_path() || !root.filename().string().starts_with("packs-queue-")) return 2;
    std::error_code ec;
    fs::remove_all(root, ec);
    struct Cleanup { fs::path root; ~Cleanup() { std::error_code e; fs::remove_all(root,e); } } cleanup{root};
    fs::create_directories(root / "load");
    for (unsigned i = 1; i <= 6; ++i) std::ofstream(root / "load" / queue_test_name(i)) << "mock image";
    first_name = queue_test_name(1); barrier_name = queue_test_name(4);
    odd_name = queue_test_name(5); flat_name = queue_test_name(6);
    int failures = 0;
    qilin::rt::gx::TexturePacks packs;
    // This guard unblocks I/O even if an assertion fails, before joining the worker.
    struct Release { ~Release() { std::lock_guard lock(mutex); release_first = true; changed.notify_all(); } } release;
    packs.configure(root / "load", root / "dump-a"); (void)packs.update();
    // (The folder is indexed on the worker: its names are taken up at the update after.)
    packs.wait_idle();
    if (!packs.update() || !packs.active()) { ++failures; std::fprintf(stderr, "the load folder's index wasn't taken up\n"); }
    (void)packs.replacement(first_name, false);
    {
        std::unique_lock lock(mutex);
        if (!changed.wait_for(lock,5s,[] { return first_entered; })) return 2;
    }
    (void)packs.replacement(queue_test_name(2), false);
    (void)packs.replacement(queue_test_name(3), false);
    packs.reload(); (void)packs.update();
    (void)packs.replacement(barrier_name, false);
    {
        std::unique_lock lock(mutex);
        release_first = true; changed.notify_all();
        if (!changed.wait_for(lock,5s,[] { return barrier_entered; })) return 2;
        if (reads != 2) { ++failures; std::fprintf(stderr,"reload decoded %u images, including obsolete queued jobs\n", reads); }
    }
    packs.dump(first_name,1,1,{0xffffffff});
    packs.configure(root / "load", root / "dump-b"); (void)packs.update();
    if (!packs.want_dump(first_name)) { ++failures; std::fprintf(stderr,"changing dump folder suppressed its first texture\n"); }
    std::string canonical;
    for (const char* name : {"0000000000000005_I4_+1x1.png", "0000000000000005_I4_4294967297x1.png"}) {
        if (qilin::rt::gx::parse_pack_name(name, canonical)) {
            ++failures;
            std::fprintf(stderr, "accepted invalid dimensions: %s\n", name);
        }
    }
    // Dolphin's wildcard palette ("$"): read in any case, and the name a C8 texture is looked up by.
    {
        std::string wild;
        const uint8_t texels[32] = {1, 2, 3};
        const std::string made = qilin::rt::gx::dolphin_pack_name_any_palette(9, 8, 4, false, texels, sizeof texels);
        if (!qilin::rt::gx::parse_pack_name("TEX1_64x32_0123456789ABCDEF_$_9.png", wild) || wild != "tex1_64x32_0123456789abcdef_$_9.png" ||
            made.empty() || !qilin::rt::gx::parse_pack_name(made, canonical) || canonical != made ||
            !qilin::rt::gx::dolphin_pack_name_any_palette(1, 8, 4, false, texels, sizeof texels).empty()) {
            ++failures;
            std::fprintf(stderr, "Dolphin's wildcard palette names aren't read or made\n");
        }
    }
    // C14X2's Dolphin names: big-endian texels, the index their low 14 bits, the palette's hash over
    // the entries they reach (as C8's over the same entries); they had no name before.
    {
        uint8_t tlut[16] = {};
        for (size_t i = 0; i < sizeof tlut; ++i) tlut[i] = static_cast<uint8_t>(i * 7 + 1);
        const uint8_t c14[4] = {0xC0, 0x03, 0x00, 0x05}, c8[2] = {3, 5};
        const std::string wide = qilin::rt::gx::dolphin_pack_name(10, 2, 1, false, c14, sizeof c14, tlut, sizeof tlut);
        const std::string narrow = qilin::rt::gx::dolphin_pack_name(9, 2, 1, false, c8, sizeof c8, tlut, sizeof tlut);
        const auto palette_of = [](const std::string& n) { return n.size() > 40 ? n.substr(n.size() - 22 - (n.ends_with("_10.png") ? 1 : 0), 16) : n; };
        std::string parsed;
        if (wide.empty() || !wide.ends_with("_10.png") || palette_of(wide) != palette_of(narrow) || !qilin::rt::gx::parse_pack_name(wide, parsed) ||
            parsed != wide || !qilin::rt::gx::dolphin_pack_name(10, 2, 1, false, c14, sizeof c14, tlut, 10).empty()) {
            ++failures;
            std::fprintf(stderr, "C14X2 textures get no Dolphin name, or the wrong palette hash: %s / %s\n", wide.c_str(), narrow.c_str());
        }
    }
    (void)packs.replacement(odd_name, true);
    (void)packs.replacement(flat_name, false);
    packs.wait_idle();
    (void)packs.update();
    const auto* odd = packs.replacement(odd_name, true);
    if (!odd || odd->levels != 3 || odd->pixels.size() != 8 ||
        odd->pixels[5] != 0xff000000 || odd->pixels[6] != 0xff000066 || odd->pixels[7] != 0xff000033) {
        ++failures;
        std::fprintf(stderr, "odd replacement lost its edge or mip chain\n");
    }
    const auto* flat = packs.replacement(flat_name, false);
    if (!flat || flat->levels != 1 || flat->pixels.size() != 5) {
        ++failures;
        std::fprintf(stderr, "non-mipmapped texture acquired extra levels\n");
    }
    // DDS pictures, in any case of their name, and how many of the folder's pictures there are and were drawn.
    {
        const fs::path load = root / "dds";
        fs::create_directories(load);
        const auto write = [&](const char* name, const std::vector<uint8_t>& bytes) {
            std::ofstream(load / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        };
        write("000000000000000a_I4_4x4.DDS", small_dds(4, 4, 0xF800));
        write("000000000000000b_I4_4x4.dds", small_dds(16384, 4, 0xF800));
        write("readme.dds", small_dds(4, 4, 0xF800));
        packs.configure(load, {});
        (void)packs.update();
        packs.wait_idle();
        (void)packs.update();
        const std::string name = "000000000000000a_I4_4x4.png", large = "000000000000000b_I4_4x4.png";
        if (packs.found() != 2 || packs.in_use() != 0) ++failures, std::fprintf(stderr, "a folder of two pictures counts %zu, %zu in use\n", packs.found(), packs.in_use());
        (void)packs.replacement(name, false), (void)packs.replacement(large, false);
        packs.wait_idle();
        (void)packs.update();
        const auto* red = packs.replacement(name, false);
        if (!red || red->width != 4 || red->height != 4 || red->pixels.size() != 16 || red->pixels[0] != 0xff0000ff || red->pixels[15] != 0xff0000ff)
            ++failures, std::fprintf(stderr, "a DDS picture isn't drawn\n");
        if (packs.replacement(large, false)) ++failures, std::fprintf(stderr, "a DDS picture past 8192 pixels is taken\n");
        if (packs.in_use() != 1) ++failures, std::fprintf(stderr, "one picture drawn counts %zu\n", packs.in_use());
    }
    return failures ? 1 : 0;
}
