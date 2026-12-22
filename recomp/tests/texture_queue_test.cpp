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
    return failures ? 1 : 0;
}
