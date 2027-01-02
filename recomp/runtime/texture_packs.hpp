// Texture packs, as the other Qilin recomps have them (Ridge Racer 7's
// texture_packs.hpp, Toy Commander's design), with textures named as Billy
// Hatcher QilinRecomp names its GX textures: each is known by what the game
// gave GX for it, not where it lies: a hash of its bytes in guest memory
// (every mip level the sampler reaches), its format, size and level count,
// and for the colour-indexed formats (C4, C8, C14X2) a second hash of its
// TLUT's colours and format, so one picture under two palettes is two
// textures. Its file is <hash>_<format>_<width>x<height>.png, with
// _<TLUT hash> before .png for an indexed one:
// 1a2b3c4d5e6f7a8b_CMPR_128x64.png, 0123456789abcdef_C8_64x64_fedcba9876543210.png.
// The hashes are a file format: the same bytes give the same name on every
// system and in every version.
//
// With dumping on, each texture decoded is saved once a run (its first level,
// RGBA8) to the dump folder under that name (a file already there is kept);
// PNG or DDS files so named in the load folder, or in folders in it, are drawn in
// their textures' place, at any size (mipmapped where the original is).
// Files are read, decoded and given
// their levels, and dumps written, on a thread of their own: a frame never
// waits for the disk or a PNG coder; a texture is drawn as the game has it
// until its replacement is ready. A file that can't be read is said in the
// log and the game's own texture drawn: a pack's mistake never stops the game.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace qilin::rt::gx {

// A texture's file name. `data`: its bytes in guest memory, every level
// (`bytes`); `tlut`: an indexed format's TLUT entries as the guest has them
// (2 bytes each; `tlut_bytes`, the entries the format reaches), else null.
std::string pack_name(uint32_t format, uint32_t width, uint32_t height, uint32_t levels, const uint8_t* data, size_t bytes, const uint8_t* tlut,
                      size_t tlut_bytes, uint32_t tlut_format);
// An exact Dolphin PNG name, using the base level and the referenced palette range.
// Returns an empty string for formats whose Dolphin names are not supported.
std::string dolphin_pack_name(uint32_t format, uint32_t width, uint32_t height, bool mipmapped,
                              const uint8_t* data, size_t base_bytes, const uint8_t* tlut, size_t tlut_bytes);
// The same with Dolphin's wildcard palette (tex1_<w>x<h>[_m]_<hash>_$_<format>.png: one picture
// for an indexed texture under any TLUT); empty for a format without a TLUT.
std::string dolphin_pack_name_any_palette(uint32_t format, uint32_t width, uint32_t height, bool mipmapped, const uint8_t* data,
                                          size_t base_bytes);
// A native or supported Dolphin PNG or DDS name (the wildcard palette too), in any case, normalized into `canonical` (.png).
bool parse_pack_name(std::string_view file_name, std::string& canonical);
// GX's name for a texture format (I4 ... CMPR); "F<n>" for one that isn't.
std::string texture_format_name(uint32_t format);
// The hash names are made of (Billy Hatcher's): four lanes of 8 bytes, then a full avalanche.
uint64_t pack_hash(const uint8_t* p, size_t n, uint64_t seed);

// A replacement ready to upload: RGBA8 (bytes R, G, B, A), every level one after the other, from the largest.
struct PackImage {
    uint32_t width = 0, height = 0, levels = 1;
    std::vector<uint32_t> pixels;
};
// Append each smaller level in `px`, averaging its full footprint in the previous level.
bool mip_chain(std::vector<uint32_t>& px, uint32_t width, uint32_t height, uint32_t levels);

// PNG files of RGBA8 pictures (texture_png.cpp: SDL 3.4's own reader and
// writer, as Ridge Racer 7's host/image.cpp). `rgba`: width * height pixels,
// rows top to bottom, each pixel's bytes red, green, blue, alpha. False, with
// the reason in `error`, if it can't be read or written.
bool save_png(const std::filesystem::path& file, uint32_t width, uint32_t height, const uint32_t* rgba, std::string& error);
enum class NewPng { written, kept, failed };
NewPng save_new_png(const std::filesystem::path& file, uint32_t width, uint32_t height, const uint32_t* rgba, std::string& error);
bool load_png(const std::filesystem::path& file, uint32_t& width, uint32_t& height, std::vector<uint32_t>& rgba, std::string& error);
// The same of a DDS picture (DXT1, DXT3, DXT5, BC7 or 32-bit pixels: qilin/host/dds_read.hpp), its largest level.
bool load_dds(const std::filesystem::path& file, uint32_t& width, uint32_t& height, std::vector<uint32_t>& rgba, std::string& error);

class TexturePacks {
public:
    TexturePacks();
    ~TexturePacks();
    TexturePacks(const TexturePacks&) = delete;
    TexturePacks& operator=(const TexturePacks&) = delete;

    // Any thread: the folders (empty: none), or the load folder read again
    // (`reload`). The game's GX thread takes it up at its next update().
    void configure(const std::filesystem::path& load, const std::filesystem::path& dump);
    void reload();

    // ---- The game's GX thread (the one that decodes textures) ----
    // Takes up a change: what was read dropped, and the load folder indexed again on the worker
    // (a folder of thousands of files on a slow disk held up the game's frame for the walk); its
    // index is taken up at a later update(), once read. True when anything changed (every texture
    // is then looked at again: generation()): at the change, and again when the index read differs
    // from the one in use (a reload of the same folder keeps the old one meanwhile).
    bool update();
    uint64_t generation() const { return generation_; }
    bool active() const { return !index_.empty() || !dump_.empty(); }
    bool dumping() const { return !dump_.empty(); }
    bool has_dolphin_names() const { return has_dolphin_names_; }
    // Whether the load folder has a replacement for this name; the
    // replacement, once it has been read (else null, and it is asked for, once).
    bool has(const std::string& name) const { return index_.contains(name); }
    bool ready(const std::string& name) const { return ready_.contains(name); }
    const PackImage* replacement(const std::string& name, bool mipmapped);
    // A texture as decoded (RGBA8 rows), saved to the dump folder under `name`, once a run.
    bool want_dump(const std::string& name) const { return !dump_.empty() && !dumped_.contains(name); }
    void dump(const std::string& name, uint32_t width, uint32_t height, std::vector<uint32_t> rgba);
    uint32_t replaced() const { return replaced_; }
    // Any thread: how many pictures the load folder in use has, and how many of them have been drawn.
    size_t found() const { return found_.load(std::memory_order_relaxed); }
    size_t in_use() const { return in_use_.load(std::memory_order_relaxed); }
    // Until the worker has nothing left to do (tests).
    void wait_idle();

private:
    void run();
    // The worker's part of update(): the load folder's names, the dump folder made.
    struct Index {
        uint64_t generation = 0;
        std::unordered_map<std::string, std::filesystem::path> names;
        bool dolphin = false, dump_failed = false;
    };
    static void read_index(const std::filesystem::path& load, const std::filesystem::path& dump, Index& out);

    // Asked from any thread (configure, reload).
    std::mutex asked_m_;
    std::filesystem::path asked_load_, asked_dump_;
    bool asked_ = false, dump_config_changed_ = false, retry_failed_dumps_ = false;
    // The GX thread's.
    std::filesystem::path load_, dump_;
    std::unordered_map<std::string, std::filesystem::path> index_;
    std::unordered_map<std::string, std::unique_ptr<PackImage>> ready_;
    std::unordered_set<std::string> requested_, dumped_;
    uint64_t generation_ = 0;
    uint32_t replaced_ = 0;
    std::atomic<size_t> found_{0}, in_use_{0};
    bool has_dolphin_names_ = false;
    // The worker: jobs in, replacements out.
    struct Job {
        uint64_t generation;
        std::string name;
        std::filesystem::path file;
        bool mipmapped = false, save = false;
        uint32_t width = 0, height = 0;
        std::vector<uint32_t> pixels;
        bool index = false;  // the load folder (`file`) to index, and the dump folder to make
        std::filesystem::path dump;
    };
    std::mutex m_;
    std::condition_variable work_, idle_;
    std::deque<Job> queue_;
    // Texture dump state shared with the worker (protected by m_).
    uint64_t dump_generation_ = 0;
    std::vector<std::string> failed_dumps_;
    size_t dump_bytes_ = 0; // Queued PNG snapshots and the active write.
    std::vector<std::pair<std::string, std::unique_ptr<PackImage>>> done_;
    std::vector<uint64_t> done_generation_;
    std::unique_ptr<Index> indexed_;  // the newest index read, until update() takes it
    bool stop_ = false, busy_ = false;
    std::thread thread_;  // last: it starts once the rest is made
};

}  // namespace qilin::rt::gx
