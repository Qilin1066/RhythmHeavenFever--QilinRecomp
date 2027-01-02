// GX's texture side without a GPU (gx_texture.cpp, gx.cpp, gx.hpp), in synthetic guest memory:
// TLUTs read from TMEM's copy made at GXLoadTlut, depth textures read in the layouts depth copies
// write, and the copy formats' layouts a later texture read takes.
#include "../runtime/gx_fifo.cpp"
#include "../runtime/vi.cpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <vector>

// What `qilin lift --runtime` and the rest of qilin_run would supply: nothing is called here.
namespace qilin::rt {
extern const NativeEntry g_natives[] = {{0, "", ""}};
extern const size_t g_native_count = 0;
extern const Symbol g_symbols[] = {{0, ""}};
extern const size_t g_symbol_count = 0;
void call(Context&, uint32_t target, uint32_t from) { bad_jump(from, target); }
void report_profile() {}
uint32_t guest_alloc(uint32_t, uint32_t) { return 0; }
}  // namespace qilin::rt

namespace {
namespace gx = qilin::rt::gx;

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

uint8_t* at_host(uint32_t a) { return qilin::rt::g_mem + a; }
void put16(uint32_t a, uint16_t v) { at_host(a)[0] = uint8_t(v >> 8), at_host(a)[1] = uint8_t(v); }

// Both decoders (the fast paths and the texel-at-a-time reference) of one texture.
std::vector<uint8_t> decoded(uint32_t format, uint32_t at, uint32_t w, uint32_t h, const gx::Tlut* t, bool reference = false) {
    std::vector<uint8_t> out(size_t(w) * h * 4);
    if (reference) gx::decode_texture_reference(format, at, w, h, t, out.data());
    else gx::decode_texture(format, at, w, h, t, out.data());
    return out;
}
}  // namespace

int main() {
    std::vector<uint8_t> memory(0x20000, 0);
    qilin::rt::g_mem = memory.data() - 0x80000000u;
    constexpr uint32_t kTable = 0x80010000u, kCopyOfTable = 0x80011000u, kC4 = 0x80001000u, kC8 = 0x80002000u, kC14 = 0x80004000u;

    // A 256-entry RGB565 table, and textures indexing it: C4 8x8 (the fast path's least), C8 32x32,
    // C14X2 8x8 (the reference path).
    for (unsigned i = 0; i < 256; ++i) put16(kTable + 2 * i, uint16_t(i * 0x0101u + 7));
    std::memcpy(at_host(kCopyOfTable), at_host(kTable), 512);
    for (unsigned i = 0; i < 32; ++i) at_host(kC4)[i] = uint8_t(i * 37);
    for (unsigned i = 0; i < 1024; ++i) at_host(kC8)[i] = uint8_t(i * 13);
    for (unsigned i = 0; i < 64; ++i) put16(kC14 + 2 * i, uint16_t((i * 3) | 0xC000u));  // (the top two bits aren't the index)

    gx::Tlut loaded;
    loaded.loaded = true, loaded.data = kTable, loaded.format = 1, loaded.entries = 256;
    std::vector<uint8_t> tmem;
    gx::snapshot_tlut(loaded, tmem);
    check(loaded.bytes != nullptr && tmem.size() == 512 && std::memcmp(loaded.bytes, at_host(kTable), 512) == 0,
          "GXLoadTlut copies the table's entries as memory holds them");
    const uint64_t first_hash = loaded.hash;

    // The game rewrites the palette after loading it (the next frame's, or a reused buffer).
    for (unsigned i = 0; i < 256; ++i) put16(kTable + 2 * i, uint16_t(0xF800u | i));
    gx::Tlut as_loaded;  // (the old colours, read from memory where they still are)
    as_loaded.loaded = true, as_loaded.data = kCopyOfTable, as_loaded.format = 1, as_loaded.entries = 256;
    gx::Tlut live = loaded;
    live.bytes = nullptr;  // (memory as it is now: what draws read before)
    for (const bool reference : {false, true}) {
        const char* const how = reference ? " (reference decoder)" : "";
        char what[160];
        std::snprintf(what, sizeof what, "a C4 texture is drawn with the palette as loaded, not as rewritten since%s", how);
        check(decoded(gx::kTexC4, kC4, 8, 8, &loaded, reference) == decoded(gx::kTexC4, kC4, 8, 8, &as_loaded, reference) &&
                  decoded(gx::kTexC4, kC4, 8, 8, &loaded, reference) != decoded(gx::kTexC4, kC4, 8, 8, &live, reference),
              what);
        std::snprintf(what, sizeof what, "a C8 texture is drawn with the palette as loaded%s", how);
        check(decoded(gx::kTexC8, kC8, 32, 32, &loaded, reference) == decoded(gx::kTexC8, kC8, 32, 32, &as_loaded, reference), what);
        std::snprintf(what, sizeof what, "a C14X2 texture is drawn with the palette as loaded%s", how);
        check(decoded(gx::kTexC14X2, kC14, 8, 8, &loaded, reference) == decoded(gx::kTexC14X2, kC14, 8, 8, &as_loaded, reference), what);
    }

    // The hash (the texture cache's key) follows the copy's contents and format.
    gx::Tlut again = loaded;
    std::vector<uint8_t> tmem2;
    gx::snapshot_tlut(again, tmem2);
    check(again.hash != first_hash && loaded.hash == first_hash, "loading the rewritten palette again gives another key; the copy before keeps its own");
    gx::Tlut same = as_loaded;
    std::vector<uint8_t> tmem3;
    gx::snapshot_tlut(same, tmem3);
    check(same.hash == first_hash, "the same entries and format at another address give the same key");
    same.format = 2;
    gx::snapshot_tlut(same, tmem3);
    check(same.hash != first_hash, "the same entries in another format give another key");

    gx::Tlut named = as_loaded, unnamed = as_loaded;
    named.format = 2, unnamed.format = 3;
    check(decoded(gx::kTexC8, kC8, 32, 32, &unnamed) == decoded(gx::kTexC8, kC8, 32, 32, &named) &&
              decoded(gx::kTexC8, kC8, 32, 32, &unnamed, true) == decoded(gx::kTexC8, kC8, 32, 32, &named, true),
          "a palette of the register's fourth, nameless format draws as the third");

    // A table outside MEM1 and MEM2 copies nothing (the renderer stops on it as before).
    gx::Tlut outside;
    outside.loaded = true, outside.data = 0x817FFFF0u, outside.format = 1, outside.entries = 256;
    std::vector<uint8_t> tmem4;
    gx::snapshot_tlut(outside, tmem4);
    check(outside.bytes == nullptr && outside.hash == 0, "a table running past MEM1's end isn't copied");

    // An index past the loaded entries reads on in memory (APPROX), as before the copy.
    gx::Tlut small = as_loaded;
    small.entries = 4;
    std::vector<uint8_t> tmem5;
    gx::snapshot_tlut(small, tmem5);
    check(decoded(gx::kTexC4, kC4, 8, 8, &small) == decoded(gx::kTexC4, kC4, 8, 8, &as_loaded),
          "indices past a 4-entry copy read the memory after the table");

    // Depth textures: the texture unit reads GX_TF_Z8, Z16 and Z24X8 in I8's, IA8's and RGBA8's layouts.
    check(gx::texture_unit_format(gx::kTexZ8) == gx::kTexI8 && gx::texture_unit_format(gx::kTexZ16) == gx::kTexIA8 &&
              gx::texture_unit_format(gx::kTexZ24X8) == gx::kTexRgba8,
          "depth texture formats are read as I8, IA8 and RGBA8");
    check(gx::texture_unit_format(gx::kTexC8) == gx::kTexC8 && gx::texture_unit_format(gx::kTexCmpr) == gx::kTexCmpr &&
              gx::texture_unit_format(0x28) == 0x28,
          "other formats are left as they are");
    {
        constexpr uint32_t kZ16 = 0x80006000u;
        for (unsigned i = 0; i < 16; ++i) at_host(kZ16)[2 * i] = 0x12, at_host(kZ16)[2 * i + 1] = uint8_t(0x30 + i);
        const std::vector<uint8_t> z16 = decoded(gx::texture_unit_format(gx::kTexZ16), kZ16, 4, 4, nullptr);
        check(z16[0] == 0x30 && z16[1] == 0x30 && z16[2] == 0x30 && z16[3] == 0x12 && z16[4] == 0x31,
              "a Z16 texture reads its low byte as intensity and its high byte as alpha (IA8's layout)");
        check(gx::texture_bytes(gx::texture_unit_format(gx::kTexZ24X8), 8, 8) == 256, "a Z24X8 texture takes RGBA8's 4 bytes a texel");
    }

    // Copy formats: each depth copy's layout, and a later read in a format of its size takes the copy.
    struct Layout {
        uint32_t copy, read, mode;
    };
    const Layout layouts[] = {
        {gx::kTexZ24X8, gx::kTexZ24X8, 11}, {gx::kTexZ16, gx::kTexZ16, 12}, {gx::kTexZ8, gx::kTexZ8, 13},  {gx::kCopyZ8M, gx::kTexI8, 14},
        {gx::kCopyZ8L, gx::kTexI8, 15},     {gx::kCopyZ4, gx::kTexI4, 16},  {gx::kCopyZ16L, gx::kTexIA8, 17},
    };
    bool all = true;
    for (const Layout& l : layouts) {
        const gx::CopyFormat cf = gx::copy_format_of(l.copy);
        const uint32_t read = gx::texture_unit_format(l.read);
        all = all && cf.known && cf.depth() && cf.mode == l.mode &&
              gx::copy_serves(gx::texture_bytes(cf.mem_format, 64, 32), 64, 32, read, 64, 32) &&
              !gx::copy_serves(gx::texture_bytes(cf.mem_format, 64, 32), 64, 32, read == gx::kTexRgba8 ? gx::kTexI8 : gx::kTexRgba8, 64, 32);
    }
    check(all, "depth copies (Z24X8, Z16, Z8, Z8M, Z8L, Z4, Z16L) are read back by textures of their layout's size");
    check(gx::copy_format_of(gx::kTexRgb565).known && !gx::copy_format_of(gx::kTexRgb565).depth() &&
              gx::copy_format_of(gx::kTexRgb565).mem_format == gx::kTexRgb565,
          "colour copies stay colour copies");
    check(!gx::copy_format_of(0x26).known && !gx::copy_format_of(gx::kTexCmpr).known, "YUVA8 and CMPR aren't copy formats the renderer makes");

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
