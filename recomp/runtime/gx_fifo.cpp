// GX's command stream: draws. GXBegin (native) opens one; lifted code then
// writes its vertices to the write-gather pipe (rt::fifo_st8/16/32, from the
// stores the lifter found there), and the draw is complete when its vertex
// count has arrived. Display lists (GXCallDisplayList) carry the same draw
// commands in guest memory, and register loads (BP, CP, XF, XF indexed),
// decoded here back into the API-level state (load_bp, load_cp, load_xf):
// what a list made by the SDK's setters, or a model's material list, sets.
// A register not decoded, or data outside a draw, stops: guessing would
// draw wrong without a word. Runtime code: no std::format.
#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

#include "coherence.hpp"
#include "gx.hpp"
#include "native.hpp"

namespace qilin::rt::gx {

namespace {

constexpr uint32_t kWgp = 0xCC008000u;  // the write-gather pipe

// The lifted store's address, for reports (checked builds keep it).
uint32_t store_pc() {
#ifdef QILIN_CHECKED_MEMORY
    return g_pc;
#else
    return 0;
#endif
}

}  // namespace

// Something in the command stream that no console program should send: said once each (by its text), and passed over.
// Each ended the game, in the middle of whatever was played, for one wrong draw.
namespace {
void passed_over(const char* what, uint32_t value, uint32_t at) {
    static std::vector<const char*> said;
    if (std::find(said.begin(), said.end(), what) != said.end()) return;
    said.push_back(what);
    std::fprintf(stderr, "qilin_run: GX: %s (%X, at %08X): passed over (this is said once)\n", what, value, at);
}
}  // namespace

// The bytes one component of type `type` takes; one GX doesn't define counts as a float.
uint32_t comp_size(uint8_t type, uint32_t attr) {
    switch (type) {
    case kU8:
    case kS8: return 1;
    case kU16:
    case kS16: return 2;
    case kF32: return 4;
    default: return passed_over("a vertex attribute's component type GX has no name for", attr << 8 | type, 0), 4;
    }
}
uint32_t color_size(uint8_t type, uint32_t attr) {
    switch (type) {
    case kRgb565:
    case kRgba4: return 2;
    case kRgb8:
    case kRgba6: return 3;
    case kRgbx8:
    case kRgba8: return 4;
    default: return passed_over("a vertex colour's type GX has no name for", attr << 8 | type, 0), 4;
    }
}

namespace {

struct Stream {
    bool open = false;
    Draw draw;
    uint32_t expected = 0;  // bytes
    uint32_t filled = 0;    // of them arrived (draw.vertices is sized for all of them while open)
} g_stream;

// GXBeginDisplayList .. GXEndDisplayList: the command stream goes to guest
// memory instead of the GPU, as the console's FIFO does when pointed at a
// buffer: draws (GXBegin and the vertex bytes after it) and the state the GX
// calls in between set, as the register loads the SDK's setters write
// (CP, XF and BP: record_state below), which GXCallDisplayList decodes back.
// The SDK keeps its own state around a list (GXInit's display-list save
// context): what the calls set while recording is put back at
// GXEndDisplayList, so it reaches the GPU only when the list is called. A call
// whose effect no register load carries stops, naming it.
struct Registers;
struct Recording {
    bool on = false;
    bool overflowed = false;  // more was recorded than the buffer holds
    uint32_t start = 0, size = 0, pos = 0;
};
Recording g_rec;
State& saved_state() {  // the state at GXBeginDisplayList, put back at GXEndDisplayList
    static State saved;
    return saved;
}
void recording_guard(Context& c, const NativeEntry& e, Fn fn);
void begin_recording_state();

// A list that outgrows its buffer goes on being recorded into nothing, and GXEndDisplayList
// returns 0 for it, as the SDK's does (the FIFO wrapped): a game can make a larger buffer and
// record it again. It stopped the game.
void record8(uint32_t v) {
    if (g_rec.pos >= g_rec.size) {
        if (!g_rec.overflowed)
            std::fprintf(stderr, "qilin_run: GX: the display list at %08X overflows its %u bytes: GXEndDisplayList returns 0\n",
                         g_rec.start, g_rec.size);
        g_rec.overflowed = true;
        return;
    }
    poke8(g_rec.start + g_rec.pos++, static_cast<uint8_t>(v));
}

void finish(Draw& d) {
    sink().draw(state(), d);
    d.vertices.clear();
}

void begin(uint8_t primitive, uint8_t vtxfmt, uint16_t count, uint32_t pc) {
    if (g_stream.open) {  // (the one cut short isn't drawn)
        passed_over("a draw that the next one begins inside of", g_stream.draw.count, pc);
        g_stream.open = false;
    }
    if (g_rec.on) {  // into the list: the draw command (primitive | format), then the count
        // The vertex bytes follow as they are stored (append). How large a vertex is, is the layout's
        // of the time the list is called: the Mii library records its lists before it sets one.
        record8(primitive | vtxfmt);
        record8(count >> 8), record8(count & 0xFF);
        return;
    }
    Draw& d = g_stream.draw;
    d.primitive = primitive, d.vtxfmt = vtxfmt, d.count = count;
    d.vertex_size = vertex_size(state(), vtxfmt);
    d.vertices.clear();
    g_stream.expected = d.vertex_size * count;
    if (g_stream.expected == 0) return finish(d);
    d.vertices.resize(g_stream.expected);  // written in place as the stores arrive (append)
    g_stream.filled = 0;
    g_stream.open = true;
}

void append(uint32_t ea, uint32_t v, unsigned bytes) {
    // The gather pipe takes every store to the 32-byte block WPAR names (750CL manual: WPAR's
    // address bits 0-26), in program order whatever the offset in it: an update-form store walking
    // a pointer through it, stmw, stswi and stfd's second word all land there. Anywhere else, a lifted
    // store the analysis put on the pipe went somewhere it can't follow.
    if ((ea & ~31u) != kWgp) throw Stop{Stop::Memory, store_pc(), ea};
    if (g_rec.on) {  // into the list, as the bytes arrive (big-endian, as the pipe writes them)
        for (unsigned i = bytes; i-- > 0;) record8(v >> (8 * i));
        return;
    }
    if (!g_stream.open) return passed_over("vertex data outside a draw", v, store_pc());
    Draw& d = g_stream.draw;
    const uint32_t at = g_stream.filled;
    if (at + bytes > g_stream.expected) {  // (a store across the draw's end: its first bytes are the draw's)
        passed_over("more vertex data than the draw's vertices take", at + bytes, store_pc());
        v >>= 8 * (at + bytes - g_stream.expected), bytes = g_stream.expected - at;
    }
    // The store's bytes, big-endian, written in place (the draw's bytes
    // were sized at its start), not a push_back each.
    uint8_t* out = d.vertices.data() + at;
    for (unsigned i = 0; i < bytes; ++i) out[i] = static_cast<uint8_t>(v >> (8 * (bytes - 1 - i)));
    g_stream.filled = at + bytes;
    if (g_stream.filled == g_stream.expected) {
        g_stream.open = false;
        // (Inside a lifted store: its registers aren't stored, so no interrupt is taken in the draw.)
        const UnsyncedRegisters unsynced;
        finish(d);
    }
}

bool is_draw(uint8_t cmd) { return cmd >= kQuads && cmd < kPoints + 8; }

}  // namespace

uint32_t vertex_size(const State& s, unsigned vf) {
    const auto& f = s.fmt[vf];
    uint32_t n = 0;
    auto index = [](uint8_t desc) { return desc == kIndex8 ? 1u : 2u; };
    // Matrix indices: a byte each, direct only.
    for (uint32_t a = kPnMtxIdx; a < kPos; ++a)
        if (s.desc[a] != kNone) n += 1;
    for (uint32_t a = kPos; a < kPosMtxArray; ++a) {
        const uint8_t desc = s.desc[a];
        if (desc == kNone) continue;
        if (a == kNrm) {
            // The vertex format's element count decides, as the command
            // processor parses: GX_NRM_XYZ one normal, GX_NRM_NBT/NBT3 three.
            const bool three = f[a].cnt != 0;
            if (desc == kDirect) n += (three ? 9 : 3) * comp_size(f[a].type, a);
            else n += (three && f[a].cnt == 2 ? 3 : 1) * index(desc);  // NBT3: an index each
        } else if (desc != kDirect) {
            n += index(desc);
        } else if (a == kPos) {
            n += (f[a].cnt ? 3 : 2) * comp_size(f[a].type, a);
        } else if (a == kClr0 || a == kClr1) {
            n += color_size(f[a].type, a);
        } else {
            n += (f[a].cnt ? 2 : 1) * comp_size(f[a].type, a);
        }
    }
    return n;
}

// GXBegin(primitive, vtxfmt, count)
QILIN_NATIVE(GXBegin) {
    const uint32_t prim = c.r[3], vf = c.r[4];
    if (!is_draw(static_cast<uint8_t>(prim)) || (prim & 7) || vf >= 8) {
        std::fprintf(stderr, "qilin_run: GX: GXBegin(%u, %u)\n", prim, vf);
        throw Stop{Stop::Unsupported, c.lr - 4, prim};
    }
    const auto count = static_cast<uint16_t>(c.r[5]);
    if (!g_rec.on && !g_stream.open) sink().before_draw();  // (it may take interrupts, which put the registers back)
    begin(static_cast<uint8_t>(prim), static_cast<uint8_t>(vf), count, c.lr - 4);
}

// GXBeginDisplayList(list, size): commands go to the list from here.
QILIN_NATIVE(GXBeginDisplayList) {
    const uint32_t list = c.r[3], size = c.r[4];
    if (g_rec.on || g_stream.open) {
        std::fprintf(stderr, "qilin_run: GX: GXBeginDisplayList inside %s\n", g_rec.on ? "another list" : "a draw");
        throw Stop{Stop::Unsupported, c.lr - 4, list};
    }
    if ((list & 31) || (size & 31) || size == 0) {  // the FIFO writes 32-byte bursts
        std::fprintf(stderr, "qilin_run: GX: GXBeginDisplayList(%08X, %u) isn't 32-byte aligned\n", list, size);
        throw Stop{Stop::Unsupported, c.lr - 4, list};
    }
    require_guest_range(list, size, c.lr - 4, "GXBeginDisplayList's list");
    g_rec.on = true, g_rec.overflowed = false, g_rec.start = list, g_rec.size = size, g_rec.pos = 0;
    saved_state() = state();
    begin_recording_state();
    g_native_guard = recording_guard;
}

// GXEndDisplayList(): the list's length, padded with NOPs (zero bytes) to the
// FIFO's 32-byte bursts, or 0 for a list that overflowed its buffer. The bytes
// are memory the GPU wrote, so caches over them are re-checked (coherence.hpp).
QILIN_NATIVE(GXEndDisplayList) {
    if (!g_rec.on) {
        std::fprintf(stderr, "qilin_run: GX: GXEndDisplayList without GXBeginDisplayList\n");
        throw Stop{Stop::Unsupported, c.lr - 4, 0};
    }
    if (g_stream.open) {
        std::fprintf(stderr, "qilin_run: GX: GXEndDisplayList inside a draw (%u of its vertex bytes missing)\n",
                     g_stream.expected - g_stream.filled);
        throw Stop{Stop::Unsupported, c.lr - 4, g_rec.start};
    }
    while (!g_rec.overflowed && (g_rec.pos & 31)) record8(0);
    note_guest_write(g_rec.start, g_rec.pos);
    g_rec.on = false;
    g_native_guard = nullptr;
    state() = saved_state();  // what the list's calls set reaches the GPU when it is called
    c.r[3] = g_rec.overflowed ? 0 : g_rec.pos;
}


// ---- register loads (YAGCD's and the SDK's register layouts) ----
namespace {

// A register value and which of its bits are written (BP's mask register narrows the next write).
struct Fields {
    uint32_t v, mask;
    bool has(unsigned lo, unsigned n) const {
        const uint32_t m = ((1u << n) - 1u) << lo;
        return (mask & m) == m;
    }
    uint32_t at(unsigned lo, unsigned n) const { return (v >> lo) & ((1u << n) - 1u); }
};

uint32_t g_bp_mask = 0xFFFFFFu;  // BP 0xFE: the bits the next BP write changes

// The registers an EFB copy reads at its trigger (BP 0x52), written before it: the source's corner
// and size, the destination's address and stride. They aren't the API's: the SDK writes them at
// each GXCopyDisp and GXCopyTex from its own copy settings, which a copy in a list leaves as they
// were. And BP 0x64, the TLUT a TLUT load (0x65) copies from.
struct CopyRegs {
    uint32_t src = 0, size = 0, addr = 0, stride = 0;
} g_copy;
uint32_t g_tlut_src = 0;

// The plain copy filter (the line itself), as GXSetCopyFilter writes it off.
constexpr uint8_t kPlainFilter[7] = {0, 0, 21, 22, 21, 0, 0};

// A texture copy's format from its trigger (BP 0x52): the format's number in bits 3-6 (its bit 3
// first, then its low three), the intensity conversion (bit 15), and whether the pixel engine was
// switched to depth for it (the SDK does, around a depth copy). 0xFF: none GX defines.
uint32_t texture_copy_format(uint32_t cntrl, bool depth) {
    const uint32_t f = ((cntrl >> 4) & 7) | ((cntrl >> 3) & 1) << 3;
    if (depth) {
        switch (f) {
        case 0: return kCopyZ4;
        case 1: return kTexZ8;
        case 3: case 0xB: return kTexZ16;
        case 6: return kTexZ24X8;
        case 9: return kCopyZ8M;
        case 10: return kCopyZ8L;
        case 12: return kCopyZ16L;
        default: return 0xFF;
        }
    }
    if ((cntrl >> 15) & 1) return f <= 3 ? f : 0xFF;  // I4, I8, IA4, IA8
    static constexpr uint32_t kRaw[13] = {0x20, 0xFF, 0x22, 0x23, kTexRgb565, kTexRgb5A3, kTexRgba8, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C};
    return f < 13 ? kRaw[f] : 0xFF;
}
// And back: the trigger's format bits for GXSetTexCopyDst's format, whether it is a depth copy.
uint32_t texture_copy_bits(uint32_t format, bool& depth) {
    depth = format == kTexZ8 || format == kTexZ16 || format == kTexZ24X8 || (format >= 0x30 && format < 0x40);
    const uint32_t f = format == kTexZ16 ? 0xBu : format & 0xF;
    const bool intensity = format <= kTexIA8;
    return (f & 7) << 4 | (f >> 3) << 3 | uint32_t(intensity) << 15;
}

// An EFB copy a list triggers (BP 0x52): a display copy (bit 14) or a texture copy, with the copy
// registers written before it, on a copy of the state (the API's copy settings stay the game's).
// False for a format GX doesn't define.
bool efb_copy(const State& s, uint32_t cntrl) {
    State t = s;
    const uint16_t rect[4] = {static_cast<uint16_t>(g_copy.src & 0x3FF), static_cast<uint16_t>((g_copy.src >> 10) & 0x3FF),
                              static_cast<uint16_t>((g_copy.size & 0x3FF) + 1), static_cast<uint16_t>(((g_copy.size >> 10) & 0x3FF) + 1)};
    const uint32_t addr = ((g_copy.addr & 0xFFFFFF) << 5 & 0x1FFFFFE0u) | 0x80000000u;
    const bool clear = (cntrl >> 11) & 1;
    t.copy_clamp = static_cast<uint8_t>(cntrl & 3);
    if ((cntrl >> 14) & 1) {
        std::copy(rect, rect + 4, t.disp_src);
        t.disp_dst_width = static_cast<uint16_t>((g_copy.stride & 0x3FF) * 16);  // 32-byte units of two-byte pixels
        t.gamma = static_cast<uint8_t>((cntrl >> 7) & 3);
        t.frame2field = ((cntrl >> 12) & 3) != 0;
        if (!((cntrl >> 10) & 1)) t.disp_yscale = 256;  // the Y scale register is used only with bit 10
        sink().copy_display(t, addr, clear);
        return true;
    }
    const uint32_t format = texture_copy_format(cntrl, s.pixel_fmt == 3);
    if (format == 0xFF) return false;
    const bool half = (cntrl >> 9) & 1;
    std::copy(rect, rect + 4, t.tex_src);
    t.tex_dst_width = static_cast<uint16_t>(rect[2] >> (half ? 1 : 0)), t.tex_dst_height = static_cast<uint16_t>(rect[3] >> (half ? 1 : 0));
    t.tex_dst_format = format, t.tex_dst_mipmap = half;
    // How far apart its rows lie: a texture it is copied into a part of is wider than the copy.
    const uint32_t stride = (g_copy.stride & 0x3FF) * 32;
    t.tex_dst_stride = stride ? stride : kCopyStrideUnset;
    sink().copy_texture(t, addr, clear);
    return true;
}
uint32_t merged(uint32_t old, uint32_t v, uint32_t mask) { return (old & ~mask) | (v & mask); }

// The hardware's raster channel IDs (0 COLOR0A0, 1 COLOR1A1, 5 bump alpha, 6 its normalised
// form, 7 zero) as the API's (GX_COLOR0A0 4, GX_COLOR1A1 5, GX_ALPHA_BUMP 7, GX_ALPHA_BUMPN 8,
// GX_COLOR_ZERO 6). The others aren't defined: kept so that the renderer stops on them.
uint8_t api_channel(uint32_t hw) {
    switch (hw) {
    case 0: return 4;
    case 1: return 5;
    case 5: return 7;
    case 6: return 8;
    case 7: return 6;
    default: return static_cast<uint8_t>(0x80 | hw);
    }
}

void tev_env(TevStage& t, const Fields& f, bool alpha) {
    if (alpha) {
        if (f.has(0, 2)) t.ras_swap = static_cast<uint8_t>(f.at(0, 2));
        if (f.has(2, 2)) t.tex_swap = static_cast<uint8_t>(f.at(2, 2));
        for (unsigned i = 0; i < 4; ++i)  // d, c, b, a from bit 4 up
            if (f.has(4 + 3 * i, 3)) t.alpha_in[3 - i] = static_cast<uint8_t>(f.at(4 + 3 * i, 3));
    } else {
        for (unsigned i = 0; i < 4; ++i)
            if (f.has(4 * i, 4)) t.color_in[3 - i] = static_cast<uint8_t>(f.at(4 * i, 4));
    }
    // Bias, subtract and scale together are the op: a bias of 3 marks a compare, whose kind is
    // the scale and the subtract bit (as GXSetTevColorOp writes them).
    uint8_t& op = alpha ? t.alpha_op : t.color_op;
    uint8_t& bias = alpha ? t.alpha_bias : t.color_bias;
    uint8_t& scale = alpha ? t.alpha_scale : t.color_scale;
    if (f.has(16, 3) && f.has(20, 2)) {
        const uint8_t b = static_cast<uint8_t>(f.at(16, 2)), sub = static_cast<uint8_t>(f.at(18, 1)),
                      sc = static_cast<uint8_t>(f.at(20, 2));
        op = b == 3 ? static_cast<uint8_t>(8 + (sc << 1) + sub) : sub;
        bias = b == 3 ? 0 : b, scale = b == 3 ? 0 : sc;
    }
    if (f.has(19, 1)) (alpha ? t.alpha_clamp : t.color_clamp) = f.at(19, 1) != 0;
    if (f.has(22, 2)) (alpha ? t.alpha_out : t.color_out) = static_cast<uint8_t>(f.at(22, 2));
}

// An 11-bit signed field.
int16_t s11_field(uint32_t v) { return static_cast<int16_t>(((v & 0x7FF) ^ 0x400) - 0x400); }

// The viewport as XF keeps it (scale x, y, z, offset x, y, z) from the API's x, y, w, h, near,
// far, as GXSetViewport writes it, and back.
void viewport_to_xf(const float (&vp)[6], float (&xf)[6]) {
    xf[0] = vp[2] / 2, xf[1] = -vp[3] / 2, xf[2] = (vp[5] - vp[4]) * 16777215.0f;
    xf[3] = vp[0] + vp[2] / 2 + 342, xf[4] = vp[1] + vp[3] / 2 + 342, xf[5] = vp[5] * 16777215.0f;
}
void viewport_from_xf(const float (&xf)[6], float (&vp)[6]) {
    vp[2] = 2 * xf[0], vp[3] = -2 * xf[1];
    vp[0] = xf[3] - 342 - vp[2] / 2, vp[1] = xf[4] - 342 - vp[3] / 2;
    vp[5] = xf[5] / 16777215.0f, vp[4] = (xf[5] - xf[2]) / 16777215.0f;
}

void chan_ctrl(ChanCtrl& ch, uint32_t v) {
    ch.mat_src = v & 1, ch.enable = (v >> 1) & 1, ch.amb_src = (v >> 6) & 1;
    ch.light_mask = ((v >> 2) & 15) | ((v >> 11) & 15) << 4;
    ch.diff_fn = static_cast<uint8_t>((v >> 7) & 3);
    // Attenuation on (bit 9) and its kind (bit 10: spot, else specular); off is GX_AF_NONE.
    ch.attn_fn = (v >> 9) & 1 ? static_cast<uint8_t>((v >> 10) & 1) : uint8_t(2);
}
Color rgba_word(uint32_t v) {
    return Color{static_cast<uint8_t>(v >> 24), static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v)};
}

// A texture coordinate generator's XF register as GXSetTexCoordGen2 writes it, back into its
// type and source.
void texgen_reg(TexGen& t, uint32_t v) {
    const uint32_t proj = (v >> 1) & 1, kind = (v >> 4) & 7, row = (v >> 7) & 31;
    if (kind == 1) {  // emboss: GX_TG_BUMP0 + light, from GX_TG_TEXCOORD0 + source
        t.type = static_cast<uint8_t>(2 + ((v >> 15) & 7)), t.src = static_cast<uint8_t>(12 + ((v >> 12) & 7));
    } else if (kind == 2 || kind == 3) {  // GX_TG_SRTG from GX_TG_COLOR0 / COLOR1
        t.type = 10, t.src = kind == 2 ? 19 : 20;
    } else {
        t.type = proj ? 0 : 1;  // GX_TG_MTX3x4, GX_TG_MTX2x4
        static constexpr uint8_t kSrc[5] = {0, 1, 19, 2, 3};  // POS, NRM, (colours), BINRM, TANGENT
        t.src = row < 5 ? kSrc[row] : static_cast<uint8_t>(4 + (row - 5));  // GX_TG_TEX0 + n from row 5
    }
}

// Matrix index registers (CP 0x30/0x40, XF 0x1018/0x1019): the position matrix and texture
// matrices 0-3 in the first, 4-7 in the second, six bits each.
void matrix_index(State& s, bool second, uint32_t v) {
    if (!second) {
        s.current_mtx = v & 63;
        for (unsigned i = 0; i < 4; ++i) s.texgen[i].mtx = (v >> (6 + 6 * i)) & 63;
    } else {
        for (unsigned i = 0; i < 4; ++i) s.texgen[4 + i].mtx = (v >> (6 * i)) & 63;
    }
}

}  // namespace

bool load_xf(State& s, uint32_t addr, uint32_t v) {
    const float f = std::bit_cast<float>(v);
    if (addr < 0x100) return s.mtx[addr] = f, true;
    if (addr >= 0x400 && addr < 0x460) return s.nrm_mtx[addr - 0x400] = f, true;
    if (addr >= 0x500 && addr < 0x600) return s.post_mtx[addr - 0x500] = f, true;
    if (addr >= 0x600 && addr < 0x680) {  // lights: 16 words each, the colour at 3, then A, K, position, direction
        Light& l = s.lights[(addr - 0x600) >> 4];
        const uint32_t w = addr & 15;
        l.loaded = true;
        if (w == 3) l.color = rgba_word(v);
        else if (w >= 4 && w < 7) l.a[w - 4] = f;
        else if (w >= 7 && w < 10) l.k[w - 7] = f;
        else if (w >= 10 && w < 13) l.pos[w - 10] = f;
        else if (w >= 13) l.dir[w - 13] = f;
        return true;
    }
    switch (addr) {
    case 0x1005: s.clip = static_cast<uint8_t>(v & 1); return true;  // GXSetClipMode's (1: clipping off)
    case 0x1008: return true;  // the vertex's specs: what the descriptors say already
    case 0x1009: s.num_chans = static_cast<uint8_t>(v & 3); return true;
    case 0x100A: case 0x100B: s.amb[addr - 0x100A] = rgba_word(v); return true;
    case 0x100C: case 0x100D: s.mat[addr - 0x100C] = rgba_word(v); return true;
    case 0x100E: case 0x100F: case 0x1010: case 0x1011: chan_ctrl(s.chan[addr - 0x100E], v); return true;
    case 0x1012: return true;  // the post-transform stage's enable: on in all the SDK sets up
    case 0x1018: case 0x1019: matrix_index(s, addr == 0x1019, v); return true;
    case 0x103F: s.num_texgens = static_cast<uint8_t>(v & 15); return true;
    default: break;
    }
    if (addr >= 0x101A && addr < 0x1020) {
        float xf[6];
        viewport_to_xf(s.viewport, xf);
        xf[addr - 0x101A] = f;
        viewport_from_xf(xf, s.viewport);
        s.viewport_jitter = false;
        return true;
    }
    if (addr >= 0x1020 && addr < 0x1026) return s.projection[addr - 0x1020] = f, true;
    if (addr == 0x1026) return s.projection_type = v & 1, true;
    if (addr >= 0x1040 && addr < 0x1048) return texgen_reg(s.texgen[addr - 0x1040], v), true;
    if (addr >= 0x1050 && addr < 0x1058) {
        TexGen& t = s.texgen[addr - 0x1050];
        t.pt_mtx = (v & 63) + 64, t.normalize = static_cast<uint8_t>((v >> 8) & 1);
        return true;
    }
    return false;
}

// The register a CP load writes. The command processor decodes only part of the address: 0x30-0x3F
// all write matrix index A, 0x40-0x4F B, 0x50-0x5F and 0x60-0x6F the two vertex descriptor words,
// and in each attribute-format table (0x70, 0x80, 0x90) the low three bits pick the format, so
// 0x7B writes format 3's 0x73. A list loading one through such an alias stopped the game as an
// undecoded register (Mario Kart's and Billy Hatcher's decoders lost the vertex size it set).
constexpr uint8_t cp_register(uint8_t reg) {
    switch (reg & 0xF0u) {
    case 0x30: case 0x40: case 0x50: case 0x60: return static_cast<uint8_t>(reg & 0xF0u);
    case 0x70: case 0x80: case 0x90: return static_cast<uint8_t>((reg & 0xF0u) | (reg & 7u));
    default: return reg;
    }
}
static_assert(cp_register(0x58) == 0x50 && cp_register(0x7B) == 0x73 && cp_register(0x9F) == 0x97 && cp_register(0x3C) == 0x30 &&
              cp_register(0xA5) == 0xA5 && cp_register(0xBF) == 0xBF);

bool load_cp(State& s, uint8_t written, uint32_t v) {
    const uint8_t reg = cp_register(written);
    const auto desc = [](uint32_t bits) { return static_cast<uint8_t>(bits & 3); };
    if (reg == 0x30 || reg == 0x40) return matrix_index(s, reg == 0x40, v), true;
    if (reg == 0x50) {  // matrix indices (a bit each: direct), position, normal, colours
        for (unsigned i = 0; i < 9; ++i) s.desc[kPnMtxIdx + i] = (v >> i) & 1 ? kDirect : kNone;
        s.desc[kPos] = desc(v >> 9), s.desc[kNrm] = desc(v >> 11);
        s.has_nrm = s.desc[kNrm] != kNone, s.has_binrm = false, s.nrm_type = s.desc[kNrm];
        s.desc[kClr0] = desc(v >> 13), s.desc[kClr1] = desc(v >> 15);
        return true;
    }
    if (reg == 0x60) {
        for (unsigned i = 0; i < 8; ++i) s.desc[kTex0 + i] = desc(v >> (2 * i));
        return true;
    }
    const auto fmt = [](uint32_t cnt, uint32_t type, uint32_t frac) {
        return AttrFmt{static_cast<uint8_t>(cnt), static_cast<uint8_t>(type), static_cast<uint8_t>(frac)};
    };
    if (reg >= 0x70 && reg < 0x78) {
        auto& f = s.fmt[reg - 0x70];
        f[kPos] = fmt(v & 1, (v >> 1) & 7, (v >> 4) & 31);
        // NBT (count 1) with the three-index bit (31) is NBT3, which the format keeps as 2.
        f[kNrm] = fmt((v >> 9) & 1 ? ((v >> 31) & 1 ? 2 : 1) : 0, (v >> 10) & 7, 0);
        f[kClr0] = fmt((v >> 13) & 1, (v >> 14) & 7, 0);
        f[kClr1] = fmt((v >> 17) & 1, (v >> 18) & 7, 0);
        f[kTex0] = fmt((v >> 21) & 1, (v >> 22) & 7, (v >> 25) & 31);
        return true;
    }
    if (reg >= 0x80 && reg < 0x88) {
        auto& f = s.fmt[reg - 0x80];
        f[kTex0 + 1] = fmt(v & 1, (v >> 1) & 7, (v >> 4) & 31);
        f[kTex0 + 2] = fmt((v >> 9) & 1, (v >> 10) & 7, (v >> 13) & 31);
        f[kTex0 + 3] = fmt((v >> 18) & 1, (v >> 19) & 7, (v >> 22) & 31);
        f[kTex0 + 4].cnt = static_cast<uint8_t>((v >> 27) & 1), f[kTex0 + 4].type = static_cast<uint8_t>((v >> 28) & 7);
        return true;
    }
    if (reg >= 0x90 && reg < 0x98) {
        auto& f = s.fmt[reg - 0x90];
        f[kTex0 + 4].frac = static_cast<uint8_t>(v & 31);
        f[kTex0 + 5] = fmt((v >> 5) & 1, (v >> 6) & 7, (v >> 9) & 31);
        f[kTex0 + 6] = fmt((v >> 14) & 1, (v >> 15) & 7, (v >> 18) & 31);
        f[kTex0 + 7] = fmt((v >> 23) & 1, (v >> 24) & 7, (v >> 27) & 31);
        return true;
    }
    // Arrays 0-15: position, normal, colours, texture coordinates, then the four XF arrays the
    // indexed loads read; the base is physical.
    if (reg >= 0xA0 && reg < 0xB0) return s.arrays[kPos + (reg - 0xA0)].base = (v & 0x1FFFFFFFu) | 0x80000000u, true;
    if (reg >= 0xB0 && reg < 0xC0) return s.arrays[kPos + (reg - 0xB0)].stride = static_cast<uint8_t>(v), true;
    return false;
}

bool load_xf_indexed(State& s, unsigned array, uint32_t word) {
    const uint32_t index = word >> 16, count = ((word >> 12) & 15) + 1, addr = word & 0xFFF;
    const State::Array& a = s.arrays[kPosMtxArray + array];
    const uint32_t at = a.base + index * a.stride;
    if (!guest_range_ok(at, 4 * count)) return false;
    for (uint32_t i = 0; i < count; ++i)
        if (!load_xf(s, addr + i, peek32(at + 4 * i))) return false;
    return true;
}

bool load_bp(State& s, uint32_t word) {
    const uint32_t reg = word >> 24;
    if (reg == 0xFE) {
        g_bp_mask = word & 0xFFFFFFu;
        return true;
    }
    const Fields f{word & 0xFFFFFFu, g_bp_mask};
    g_bp_mask = 0xFFFFFFu;
    if (reg == 0x00) {  // gen mode
        if (f.has(0, 4)) s.num_texgens = static_cast<uint8_t>(f.at(0, 4));
        if (f.has(4, 3)) s.num_chans = static_cast<uint8_t>(f.at(4, 3));
        if (f.has(10, 4)) s.num_tev_stages = static_cast<uint8_t>(f.at(10, 4) + 1);
        if (f.has(14, 2)) {  // the hardware's front and back are the API's other way round
            const uint32_t cull = f.at(14, 2);
            s.cull = static_cast<uint8_t>(cull == 1 ? 2 : cull == 2 ? 1 : cull);
        }
        if (f.has(16, 3)) s.num_ind_stages = static_cast<uint8_t>(f.at(16, 3));
        if (f.has(19, 1)) s.coplanar = f.at(19, 1) != 0;
        return true;
    }
    if (reg >= 0x06 && reg < 0x0F) {  // indirect matrices: (MA, MB), (MC, MD), (ME, MF), the scale in two bits each
        State::IndMtx& m = s.ind_mtx[(reg - 6) / 3];
        const unsigned part = (reg - 6) % 3;
        if (f.has(0, 11)) m.m[part] = s11_field(f.at(0, 11)) / 1024.0f;
        if (f.has(11, 11)) m.m[3 + part] = s11_field(f.at(11, 11)) / 1024.0f;
        if (f.has(22, 2)) {
            uint32_t e = static_cast<uint32_t>(m.scale_exp + 17) & 63;
            e = (e & ~(3u << (2 * part))) | f.at(22, 2) << (2 * part);
            m.scale_exp = static_cast<int8_t>(int(e) - 17);
        }
        return true;
    }
    if (reg >= 0x01 && reg <= 0x04) {  // the copy's sample pattern: three samples (x, y in 4 bits) a register
        for (unsigned k = 0; k < 6; ++k)
            if (f.has(4 * k, 4)) s.sample_pattern[3 * (reg - 1) + k / 2][k % 2] = static_cast<uint8_t>(f.at(4 * k, 4));
        bool aa = false;
        for (const auto& p : s.sample_pattern) aa = aa || p[0] != 6 || p[1] != 6;  // (off: all at the pixel's centre, 6)
        s.aa = aa;
        return true;
    }
    if (reg == 0x0F) return true;  // the indirect texture mask: TMEM's, nothing drawn reads it
    if (reg >= 0x10 && reg < 0x20) {  // indirect command of a TEV stage
        TevStage& t = s.tev[reg - 0x10];
        if (f.has(0, 2)) t.ind_stage = static_cast<uint8_t>(f.at(0, 2));
        if (f.has(2, 2)) t.ind_format = static_cast<uint8_t>(f.at(2, 2));
        if (f.has(4, 3)) t.ind_bias = static_cast<uint8_t>(f.at(4, 3));
        if (f.has(7, 2)) t.ind_alpha = static_cast<uint8_t>(f.at(7, 2));
        if (f.has(9, 4)) t.ind_mtx = static_cast<uint8_t>(f.at(9, 4));
        if (f.has(13, 3)) t.ind_wrap_s = static_cast<uint8_t>(f.at(13, 3));
        if (f.has(16, 3)) t.ind_wrap_t = static_cast<uint8_t>(f.at(16, 3));
        if (f.has(19, 1)) t.ind_utc_lod = f.at(19, 1) != 0;
        if (f.has(20, 1)) t.ind_add_prev = f.at(20, 1) != 0;
        return true;
    }
    if (reg == 0x20 || reg == 0x21) {  // the scissor's corners, 342 added, inclusive
        if (!f.has(0, 11) || !f.has(12, 11)) return false;
        const int y = int(f.at(0, 11)) - 342, x = int(f.at(12, 11)) - 342;
        int x0 = int(s.scissor[0]), y0 = int(s.scissor[1]);
        int x1 = x0 + int(s.scissor[2]) - 1, y1 = y0 + int(s.scissor[3]) - 1;
        if (reg == 0x20) x0 = x, y0 = y;
        else x1 = x, y1 = y;
        s.scissor[0] = uint32_t(x0), s.scissor[1] = uint32_t(y0);
        s.scissor[2] = uint32_t(std::max(0, x1 - x0 + 1)), s.scissor[3] = uint32_t(std::max(0, y1 - y0 + 1));
        return true;
    }
    if (reg == 0x22) {  // line and point sizes (sixths of a pixel), their texture offsets
        if (f.has(0, 8)) s.line_width = float(f.at(0, 8)) / 6.0f;
        if (f.has(8, 8)) s.point_size = float(f.at(8, 8)) / 6.0f;
        if (f.has(16, 3)) s.line_tex_offset = static_cast<uint8_t>(f.at(16, 3));
        if (f.has(19, 3)) s.point_tex_offset = static_cast<uint8_t>(f.at(19, 3));
        if (f.has(22, 1)) s.half_aspect = f.at(22, 1) != 0;  // GXSetFieldMode's half-aspect lines
        return true;
    }
    if (reg == 0x23 || reg == 0x24) return true;  // performance counters: not modelled
    if (reg == 0x25 || reg == 0x26) {  // indirect coordinate scales, two stages each
        for (unsigned k = 0; k < 2; ++k) {
            State::IndStage& st = s.ind[2 * (reg - 0x25) + k];
            if (f.has(8 * k, 4)) st.scale_s = static_cast<uint8_t>(f.at(8 * k, 4));
            if (f.has(8 * k + 4, 4)) st.scale_t = static_cast<uint8_t>(f.at(8 * k + 4, 4));
        }
        return true;
    }
    if (reg == 0x27) {  // indirect stages' maps and coordinates
        for (unsigned i = 0; i < 4; ++i) {
            if (f.has(6 * i, 3)) s.ind[i].map = static_cast<uint8_t>(f.at(6 * i, 3));
            if (f.has(6 * i + 3, 3)) s.ind[i].coord = static_cast<uint8_t>(f.at(6 * i + 3, 3));
        }
        return true;
    }
    if (reg >= 0x28 && reg < 0x30) {  // TEV orders, two stages each
        for (unsigned k = 0; k < 2; ++k) {
            TevStage& t = s.tev[2 * (reg - 0x28) + k];
            const unsigned b = 12 * k;
            if (f.has(b, 7)) {  // map, coordinate and the lookup's enable: a disabled one keeps its coordinate
                t.map = static_cast<uint8_t>(f.at(b, 3)), t.coord = static_cast<uint8_t>(f.at(b + 3, 3));
                t.tex_disabled = f.at(b + 6, 1) == 0;
            }
            if (f.has(b + 7, 3)) t.channel = api_channel(f.at(b + 7, 3));
        }
        return true;
    }
    if (reg >= 0x30 && reg < 0x40) {  // the setup unit's coordinate sizes: offsets and wrapping
        // (The size itself follows the maps' at each draw, as the SDK's flush writes it.)
        const unsigned coord = (reg - 0x30) / 2;
        const bool s_reg = (reg & 1) == 0;
        if (f.has(17, 1)) (s_reg ? s.cyl_wrap_s : s.cyl_wrap_t)[coord] = f.at(17, 1) != 0;
        if (s_reg && f.has(18, 1)) s.tex_offset_lines[coord] = f.at(18, 1) != 0;
        if (s_reg && f.has(19, 1)) s.tex_offset_points[coord] = f.at(19, 1) != 0;
        return true;
    }
    if (reg == 0x40) {
        if (f.has(0, 1)) s.z_enable = f.at(0, 1) != 0;
        if (f.has(1, 3)) s.z_func = static_cast<uint8_t>(f.at(1, 3));
        if (f.has(4, 1)) s.z_update = f.at(4, 1) != 0;
        return true;
    }
    if (reg == 0x41) {  // blend: enable, logic op enable, dither, colour and alpha update, factors, subtract, logic op
        if (f.has(0, 2) && f.has(11, 1))
            s.blend_type = f.at(11, 1) ? 3 : f.at(0, 1) ? 1 : f.at(1, 1) ? 2 : 0;
        if (f.has(2, 1)) s.dither = f.at(2, 1) != 0;
        if (f.has(3, 1)) s.color_update = f.at(3, 1) != 0;
        if (f.has(4, 1)) s.alpha_update = f.at(4, 1) != 0;
        if (f.has(5, 3)) s.blend_dst = static_cast<uint8_t>(f.at(5, 3));
        if (f.has(8, 3)) s.blend_src = static_cast<uint8_t>(f.at(8, 3));
        if (f.has(12, 4)) s.logic_op = static_cast<uint8_t>(f.at(12, 4));
        return true;
    }
    if (reg == 0x42) {
        if (f.has(0, 8)) s.dst_alpha = static_cast<uint8_t>(f.at(0, 8));
        if (f.has(8, 1)) s.dst_alpha_enable = f.at(8, 1) != 0;
        return true;
    }
    if (reg == 0x43) {  // pixel and depth formats, depth test before texturing
        if (f.has(0, 3)) s.pixel_fmt = static_cast<uint8_t>(f.at(0, 3));
        if (f.has(3, 3)) s.z_fmt = static_cast<uint8_t>(f.at(3, 3));
        if (f.has(6, 1)) s.z_comp_before_tex = f.at(6, 1) != 0;
        return true;
    }
    if (reg == 0x44) {  // GXSetFieldMask: the odd field's lines, the even field's
        if (f.has(0, 1)) s.field_mask_odd = static_cast<uint8_t>(f.at(0, 1));
        if (f.has(1, 1)) s.field_mask_even = static_cast<uint8_t>(f.at(1, 1));
        return true;
    }
    if (reg == 0x49) return g_copy.src = merged(g_copy.src, f.v, f.mask), true;
    if (reg == 0x4A) return g_copy.size = merged(g_copy.size, f.v, f.mask), true;
    if (reg == 0x4B) return g_copy.addr = merged(g_copy.addr, f.v, f.mask), true;
    if (reg == 0x4D) return g_copy.stride = merged(g_copy.stride, f.v, f.mask), true;
    if (reg == 0x4E) {  // GXSetDispCopyYScale's register (256 / scale)
        if (f.has(0, 9)) s.disp_yscale = f.at(0, 9);
        return true;
    }
    if (reg == 0x4F || reg == 0x50) {  // GXSetCopyClear's colour: alpha and red, then green and blue
        Color& k = s.clear_color;
        if (f.has(0, 8)) (reg == 0x4F ? k.r : k.b) = static_cast<uint8_t>(f.at(0, 8));
        if (f.has(8, 8)) (reg == 0x4F ? k.a : k.g) = static_cast<uint8_t>(f.at(8, 8));
        return true;
    }
    if (reg == 0x51) return s.clear_z = merged(s.clear_z, f.v, f.mask) & 0xFFFFFF, true;
    if (reg == 0x52) return f.has(0, 16) && efb_copy(s, f.v);
    if (reg == 0x53 || reg == 0x54) {  // the copy filter's seven coefficients, 6 bits each: four, then three
        const unsigned first = reg == 0x53 ? 0 : 4, n = reg == 0x53 ? 4 : 3;
        for (unsigned k = 0; k < n; ++k)
            if (f.has(6 * k, 6)) s.vfilter[first + k] = static_cast<uint8_t>(f.at(6 * k, 6));
        s.vfilter_enable = !std::equal(s.vfilter, s.vfilter + 7, kPlainFilter);
        return true;
    }
    if (reg == 0x64) return g_tlut_src = merged(g_tlut_src, f.v, f.mask), true;
    if (reg == 0x65) {  // a TLUT load: TMEM's offset (GXInit's regions name it) and the count in 16s, from 0x64's address
        if (!f.has(0, 21)) return false;
        const int name = tlut_name_at(f.at(0, 10));
        if (name < 0) return false;
        Tlut& t = s.tlut[unsigned(name)];
        t.loaded = true;
        t.data = ((g_tlut_src & 0xFFFFFF) << 5 & 0x1FFFFFE0u) | 0x80000000u;
        t.entries = f.at(10, 11) * 16;
        load_tlut(s, unsigned(name));
        return true;
    }
    if (reg == 0x66) return true;  // TMEM's texture cache invalidated: the renderer follows memory itself
    if (reg == 0x68) {             // GXSetFieldMode's field rendering
        if (f.has(0, 1)) s.field_mode = static_cast<uint8_t>(f.at(0, 1));
        return true;
    }
    if (reg == 0x59) {  // the scissor box offset, (offset + 342) / 2 in ten bits each
        if (f.has(0, 10)) s.scissor_offset[0] = int32_t(f.at(0, 10)) * 2 - 342;
        if (f.has(10, 10)) s.scissor_offset[1] = int32_t(f.at(10, 10)) * 2 - 342;
        return true;
    }
    // Texture maps 0-3 at 0x80.., 4-7 at 0xA0..: mode 0 and 1, the image's size and format, its
    // TMEM regions, its address. (The TLUT register, 0x98/0xB8, is above: the table names follow
    // GXInit's default TLUT regions.)
    if ((reg >= 0x98 && reg < 0x9C) || (reg >= 0xB8 && reg < 0xBC)) {  // a map's TLUT: TMEM's offset, the format
        if (!f.has(0, 12)) return false;
        const int name = tlut_name_at(f.at(0, 10));
        if (name < 0) return false;
        s.tex[(reg & 3) + (reg >= 0xB8 ? 4 : 0)].tlut = uint32_t(name);
        set_tlut_format(s.tlut[unsigned(name)], f.at(10, 2));
        return true;
    }
    if ((reg >= 0x80 && reg < 0x98) || (reg >= 0xA0 && reg < 0xB8)) {
        const unsigned group = (reg & 0x1F) >> 2, map = (reg & 3) + (reg >= 0xA0 ? 4 : 0);
        TexMap& t = s.tex[map];
        if (!f.has(0, 24)) return false;
        switch (group) {
        case 0:  // mode 0: wrap modes, filters
            t.mode0 = f.v, t.wrap_s = static_cast<uint8_t>(f.at(0, 2)), t.wrap_t = static_cast<uint8_t>(f.at(2, 2));
            t.mipmap = (f.at(5, 3) & 3) != 0;  // a minification filter between levels
            break;
        case 1: t.mode1 = f.v; break;
        case 2:
            t.width = static_cast<uint16_t>(f.at(0, 10) + 1), t.height = static_cast<uint16_t>(f.at(10, 10) + 1);
            t.format = f.at(20, 4);
            t.loaded = true;
            break;
        case 3: case 4: break;  // TMEM regions: the renderer reads textures from memory
        default: t.image = (f.v << 5 & 0x1FFFFFE0u) | 0x80000000u, t.loaded = true; break;
        }
        return true;
    }
    if (reg >= 0xC0 && reg < 0xE0) return tev_env(s.tev[(reg - 0xC0) / 2], f, reg & 1), true;
    if (reg >= 0xE0 && reg < 0xE8) {  // TEV registers (bit 23 clear) or konst colours (set): red/alpha, blue/green
        if (!f.has(23, 1)) return false;
        const unsigned id = (reg - 0xE0) / 2;
        const bool ra = (reg & 1) == 0, konst = f.at(23, 1) != 0;
        if (konst) {
            Color& k = s.kcolor[id];
            if (f.has(0, 8)) (ra ? k.r : k.b) = static_cast<uint8_t>(f.at(0, 8));
            if (f.has(12, 8)) (ra ? k.a : k.g) = static_cast<uint8_t>(f.at(12, 8));
        } else {
            ColorS10& r = s.tev_color[id];
            if (f.has(0, 11)) (ra ? r.r : r.b) = s11_field(f.at(0, 11));
            if (f.has(12, 11)) (ra ? r.a : r.g) = s11_field(f.at(12, 11));
        }
        return true;
    }
    if (reg == 0xE8) {  // GXSetFogRangeAdj: the centre column (342 added), the enable
        if (f.has(0, 10)) s.fog_range_center = static_cast<uint16_t>(int(f.at(0, 10)) - 342);
        if (f.has(10, 1)) s.fog_range_adj = f.at(10, 1) != 0;
        return true;
    }
    if (reg >= 0xE9 && reg <= 0xED) {  // its table, two 12-bit factors a register
        if (f.has(0, 12)) s.fog_range_table[2 * (reg - 0xE9)] = static_cast<uint16_t>(f.at(0, 12));
        if (f.has(12, 12)) s.fog_range_table[2 * (reg - 0xE9) + 1] = static_cast<uint16_t>(f.at(12, 12));
        return true;
    }
    if (reg >= 0xEE && reg <= 0xF1) {  // GXSetFog's A, B's magnitude, B's shift, C (with the type)
        uint32_t& r = s.fog_regs[reg - 0xEE];
        r = merged(r, f.v, f.mask);
        if (reg == 0xF1) s.fog_type = fog_type_of(r);
        return true;
    }
    if (reg == 0xF2) {  // the fog's colour: red, green, blue from the top
        Color& k = s.fog_color;
        if (f.has(16, 8)) k.r = static_cast<uint8_t>(f.at(16, 8));
        if (f.has(8, 8)) k.g = static_cast<uint8_t>(f.at(8, 8));
        if (f.has(0, 8)) k.b = static_cast<uint8_t>(f.at(0, 8));
        return true;
    }
    if (reg == 0xF3) {  // alpha compare: references, functions, the logic between them
        if (f.has(0, 8)) s.alpha_ref0 = static_cast<uint8_t>(f.at(0, 8));
        if (f.has(8, 8)) s.alpha_ref1 = static_cast<uint8_t>(f.at(8, 8));
        if (f.has(16, 3)) s.alpha_comp0 = static_cast<uint8_t>(f.at(16, 3));
        if (f.has(19, 3)) s.alpha_comp1 = static_cast<uint8_t>(f.at(19, 3));
        if (f.has(22, 2)) s.alpha_op = static_cast<uint8_t>(f.at(22, 2));
        return true;
    }
    if (reg == 0xF4) {
        if (f.has(0, 24)) s.ztex_bias = f.v;
        return true;
    }
    if (reg == 0xF5) {  // Z texture: the format (Z8, Z16, Z24X8) and the op
        static constexpr uint8_t kZFmt[4] = {kTexZ8, kTexZ16, kTexZ24X8, 0xFF};
        if (f.has(0, 2)) s.ztex_fmt = kZFmt[f.at(0, 2)];
        if (f.has(2, 2)) s.ztex_op = static_cast<uint8_t>(f.at(2, 2));
        return true;
    }
    if (reg >= 0xF6 && reg < 0xFE) {  // konst selections of two stages; half a swap table
        const unsigned i = reg - 0xF6;
        auto& table = s.swap_table[i / 2];
        if (f.has(0, 2)) table[(i & 1) * 2] = static_cast<uint8_t>(f.at(0, 2));
        if (f.has(2, 2)) table[(i & 1) * 2 + 1] = static_cast<uint8_t>(f.at(2, 2));
        for (unsigned k = 0; k < 2; ++k) {
            TevStage& t = s.tev[2 * i + k];
            if (f.has(4 + 10 * k, 5)) t.kcolor_sel = static_cast<uint8_t>(f.at(4 + 10 * k, 5));
            if (f.has(9 + 10 * k, 5)) t.kalpha_sel = static_cast<uint8_t>(f.at(9 + 10 * k, 5));
        }
        return true;
    }
    return false;
}

// ---- recording: the state as register loads (the decoders above, the other way) ----
namespace {

// Every register the decoders take, as state `s` has it: what the SDK's setters write for it.
struct Registers {
    std::array<uint32_t, 256> cp{};
    std::bitset<256> has_cp;
    std::array<uint32_t, 512> bp{};  // [reg], and at [256 + reg] the TEV registers' konst form (bit 23)
    std::bitset<512> has_bp;
    std::array<uint32_t, 0x680> xfm{};  // XF's matrix memory and lights
    std::bitset<0x680> has_xfm;
    std::array<uint32_t, 0x60> xfr{};  // XF's registers from 0x1000
    std::bitset<0x60> has_xfr;
};

uint32_t word_of(float f) { return std::bit_cast<uint32_t>(f); }
uint32_t rgba_of(Color k) { return uint32_t(k.r) << 24 | uint32_t(k.g) << 16 | uint32_t(k.b) << 8 | k.a; }
uint32_t s11_of(int v) { return uint32_t(v) & 0x7FF; }
// The API's raster channel as the hardware's (api_channel's other way); GX_COLOR_NULL is zero.
uint32_t hw_channel(uint8_t api) {
    switch (api) {
    case 0: case 2: case 4: return 0;
    case 1: case 3: case 5: return 1;
    case 7: return 5;
    case 8: return 6;
    default: return api & 0x80 ? api & 7u : 7u;
    }
}
// A TEV stage's colour or alpha combiner word (tev_env's other way).
uint32_t tev_env_word(const TevStage& t, bool alpha) {
    const uint8_t* in = alpha ? t.alpha_in : t.color_in;
    const unsigned w = alpha ? 3 : 4, from = alpha ? 4 : 0;
    uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i) v |= uint32_t(in[3 - i] & ((1u << w) - 1)) << (from + w * i);
    const uint8_t op = alpha ? t.alpha_op : t.color_op;
    const uint32_t bias = op >= 8 ? 3u : (alpha ? t.alpha_bias : t.color_bias) & 3u;
    const uint32_t sub = op & 1u, scale = op >= 8 ? (op >> 1) & 3u : (alpha ? t.alpha_scale : t.color_scale) & 3u;
    v |= bias << 16 | sub << 18 | uint32_t(alpha ? t.alpha_clamp : t.color_clamp) << 19 | scale << 20;
    v |= uint32_t((alpha ? t.alpha_out : t.color_out) & 3) << 22;
    if (alpha) v |= uint32_t(t.ras_swap & 3) | uint32_t(t.tex_swap & 3) << 2;
    return v;
}
// A texture coordinate generator's XF register (texgen_reg's other way), as GXSetTexCoordGen2
// writes it: the projection, the input form, the kind, the source row, an emboss's source and light.
uint32_t texgen_word(const TexGen& t) {
    uint32_t row = 5, form = 0, kind = 0, proj = 0, emboss = 0;
    switch (t.src) {
    case 0: row = 0, form = 1; break;  // position, normal, binormal, tangent: ABC1
    case 1: row = 1, form = 1; break;
    case 2: row = 3, form = 1; break;
    case 3: row = 4, form = 1; break;
    case 19: case 20: row = 2; break;  // the colours
    default: row = t.src >= 4 && t.src < 12 ? 5u + (t.src - 4) : t.src >= 12 && t.src < 19 ? 5u + (t.src - 12) : 5u; break;
    }
    if (t.type >= 2 && t.type <= 9) {  // GX_TG_BUMP0..7: from a texture coordinate, by a light
        kind = 1, emboss = uint32_t(t.src >= 12 ? (t.src - 12) & 7 : 0) << 12 | uint32_t(t.type - 2) << 15;
    } else if (t.type == 10) {  // GX_TG_SRTG
        kind = t.src == 20 ? 3 : 2, row = 2;
    } else {
        proj = t.type == 0 ? 1 : 0;
    }
    return proj << 1 | form << 2 | kind << 4 | row << 7 | emboss;
}
// A colour channel's XF control register (chan_ctrl's other way).
uint32_t chan_word(const ChanCtrl& ch) {
    return uint32_t(ch.mat_src & 1) | uint32_t(ch.enable) << 1 | (ch.light_mask & 15) << 2 | uint32_t(ch.amb_src & 1) << 6 |
           uint32_t(ch.diff_fn & 3) << 7 | uint32_t(ch.attn_fn != 2) << 9 | uint32_t(ch.attn_fn != 0) << 10 | ((ch.light_mask >> 4) & 15) << 11;
}
bool colour_indexed(uint32_t format) { return format == kTexC4 || format == kTexC8 || format == kTexC14X2; }
uint32_t attr_bits(const AttrFmt& a, bool frac) { return (a.cnt & 1u) | uint32_t(a.type & 7) << 1 | (frac ? uint32_t(a.frac & 31) << 4 : 0u); }

void registers_of(const State& s, Registers& r) {
    r.has_cp.reset(), r.has_bp.reset(), r.has_xfm.reset(), r.has_xfr.reset();
    const auto cp = [&](unsigned reg, uint32_t v) { r.cp[reg] = v, r.has_cp.set(reg); };
    const auto bp = [&](unsigned reg, uint32_t v, bool konst = false) {
        const unsigned at = reg | (konst ? 256u : 0u);
        r.bp[at] = v & 0xFFFFFFu, r.has_bp.set(at);
    };
    const auto xf = [&](unsigned addr, uint32_t v) {
        if (addr < 0x1000) r.xfm[addr] = v, r.has_xfm.set(addr);
        else r.xfr[addr - 0x1000] = v, r.has_xfr.set(addr - 0x1000);
    };
    // CP: the vertex descriptor, the formats, the arrays, the matrix indices.
    uint32_t lo = 0, hi = 0;
    for (unsigned i = 0; i < 9; ++i) lo |= uint32_t(s.desc[kPnMtxIdx + i] != kNone) << i;
    lo |= uint32_t(s.desc[kPos] & 3) << 9 | uint32_t(s.desc[kNrm] & 3) << 11 | uint32_t(s.desc[kClr0] & 3) << 13 | uint32_t(s.desc[kClr1] & 3) << 15;
    for (unsigned i = 0; i < 8; ++i) hi |= uint32_t(s.desc[kTex0 + i] & 3) << (2 * i);
    cp(0x50, lo), cp(0x60, hi);
    for (unsigned vf = 0; vf < 8; ++vf) {
        const auto& f = s.fmt[vf];
        // (bit 30 and B's bit 31, the dequantisation and vertex cache flags, as the SDK always sets them)
        cp(0x70 + vf, attr_bits(f[kPos], true) | uint32_t(f[kNrm].cnt != 0) << 9 | uint32_t(f[kNrm].type & 7) << 10 |
                          attr_bits(f[kClr0], false) << 13 | attr_bits(f[kClr1], false) << 17 | attr_bits(f[kTex0], true) << 21 | 1u << 30 |
                          uint32_t(f[kNrm].cnt == 2) << 31);
        cp(0x80 + vf, attr_bits(f[kTex0 + 1], true) | attr_bits(f[kTex0 + 2], true) << 9 | attr_bits(f[kTex0 + 3], true) << 18 |
                          attr_bits(f[kTex0 + 4], false) << 27 | 1u << 31);
        cp(0x90 + vf, uint32_t(f[kTex0 + 4].frac & 31) | attr_bits(f[kTex0 + 5], true) << 5 | attr_bits(f[kTex0 + 6], true) << 14 |
                          attr_bits(f[kTex0 + 7], true) << 23);
    }
    for (unsigned i = 0; i < 16; ++i) cp(0xA0 + i, s.arrays[kPos + i].base & 0x1FFFFFFFu), cp(0xB0 + i, s.arrays[kPos + i].stride);
    uint32_t idx0 = s.current_mtx & 63, idx1 = 0;
    for (unsigned i = 0; i < 4; ++i) idx0 |= (s.texgen[i].mtx & 63) << (6 + 6 * i), idx1 |= (s.texgen[4 + i].mtx & 63) << (6 * i);
    cp(0x30, idx0), cp(0x40, idx1);
    // XF: matrix memory, lights, the registers.
    for (unsigned i = 0; i < 256; ++i) xf(i, word_of(s.mtx[i])), xf(0x500 + i, word_of(s.post_mtx[i]));
    for (unsigned i = 0; i < 96; ++i) xf(0x400 + i, word_of(s.nrm_mtx[i]));
    for (unsigned i = 0; i < 8; ++i) {
        const Light& l = s.lights[i];
        if (!l.loaded) continue;
        const unsigned at = 0x600 + 16 * i;
        xf(at + 3, rgba_of(l.color));
        for (unsigned k = 0; k < 3; ++k)
            xf(at + 4 + k, word_of(l.a[k])), xf(at + 7 + k, word_of(l.k[k])), xf(at + 10 + k, word_of(l.pos[k])), xf(at + 13 + k, word_of(l.dir[k]));
    }
    xf(0x1005, s.clip & 1u);
    xf(0x1009, s.num_chans);
    for (unsigned i = 0; i < 2; ++i) xf(0x100A + i, rgba_of(s.amb[i])), xf(0x100C + i, rgba_of(s.mat[i]));
    for (unsigned i = 0; i < 4; ++i) xf(0x100E + i, chan_word(s.chan[i]));
    xf(0x1018, idx0), xf(0x1019, idx1);
    float vp[6];
    viewport_to_xf(s.viewport, vp);
    for (unsigned i = 0; i < 6; ++i) xf(0x101A + i, word_of(vp[i])), xf(0x1020 + i, word_of(s.projection[i]));
    xf(0x1026, s.projection_type & 1);
    xf(0x103F, s.num_texgens);
    for (unsigned i = 0; i < 8; ++i) {
        xf(0x1040 + i, texgen_word(s.texgen[i]));
        xf(0x1050 + i, ((s.texgen[i].pt_mtx - 64) & 63) | uint32_t(s.texgen[i].normalize & 1) << 8);
    }
    // BP.
    const uint32_t cull = s.cull == 1 ? 2u : s.cull == 2 ? 1u : s.cull & 3u;
    bp(0x00, (s.num_texgens & 15u) | (s.num_chans & 7u) << 4 | ((s.num_tev_stages ? s.num_tev_stages - 1u : 0u) & 15) << 10 | cull << 14 |
                 (s.num_ind_stages & 7u) << 16 | uint32_t(s.coplanar) << 19);
    for (unsigned i = 0; i < 4; ++i) {
        uint32_t v = 0;
        for (unsigned k = 0; k < 6; ++k) v |= uint32_t(s.sample_pattern[3 * i + k / 2][k % 2] & 15) << (4 * k);
        bp(0x01 + i, v);
    }
    for (unsigned m = 0; m < 3; ++m) {
        const State::IndMtx& x = s.ind_mtx[m];
        const uint32_t e = static_cast<uint32_t>(x.scale_exp + 17) & 63;
        for (unsigned part = 0; part < 3; ++part)
            bp(0x06 + 3 * m + part, s11_of(int(x.m[part] * 1024.0f)) | s11_of(int(x.m[3 + part] * 1024.0f)) << 11 | ((e >> (2 * part)) & 3) << 22);
    }
    for (unsigned i = 0; i < 16; ++i) {
        const TevStage& t = s.tev[i];
        bp(0x10 + i, uint32_t(t.ind_stage & 3) | uint32_t(t.ind_format & 3) << 2 | uint32_t(t.ind_bias & 7) << 4 | uint32_t(t.ind_alpha & 3) << 7 |
                         uint32_t(t.ind_mtx & 15) << 9 | uint32_t(t.ind_wrap_s & 7) << 13 | uint32_t(t.ind_wrap_t & 7) << 16 |
                         uint32_t(t.ind_utc_lod) << 19 | uint32_t(t.ind_add_prev) << 20);
        bp(0xC0 + 2 * i, tev_env_word(t, false)), bp(0xC1 + 2 * i, tev_env_word(t, true));
    }
    {
        const int x0 = int(s.scissor[0]) + 342, y0 = int(s.scissor[1]) + 342;
        const int x1 = x0 + int(s.scissor[2]) - 1, y1 = y0 + int(s.scissor[3]) - 1;
        bp(0x20, (uint32_t(y0) & 0x7FF) | (uint32_t(x0) & 0x7FF) << 12), bp(0x21, (uint32_t(y1) & 0x7FF) | (uint32_t(x1) & 0x7FF) << 12);
    }
    bp(0x22, (uint32_t(std::lround(s.line_width * 6.0f)) & 0xFF) | (uint32_t(std::lround(s.point_size * 6.0f)) & 0xFF) << 8 |
                 uint32_t(s.line_tex_offset & 7) << 16 | uint32_t(s.point_tex_offset & 7) << 19 | uint32_t(s.half_aspect) << 22);
    for (unsigned i = 0; i < 2; ++i) {
        const State::IndStage &a = s.ind[2 * i], &b = s.ind[2 * i + 1];
        bp(0x25 + i, uint32_t(a.scale_s & 15) | uint32_t(a.scale_t & 15) << 4 | uint32_t(b.scale_s & 15) << 8 | uint32_t(b.scale_t & 15) << 12);
    }
    uint32_t iref = 0;
    for (unsigned i = 0; i < 4; ++i) iref |= (uint32_t(s.ind[i].map & 7) | uint32_t(s.ind[i].coord & 7) << 3) << (6 * i);
    bp(0x27, iref);
    for (unsigned i = 0; i < 8; ++i) {
        uint32_t v = 0;
        for (unsigned k = 0; k < 2; ++k) {
            const TevStage& t = s.tev[2 * i + k];
            const uint32_t map = t.map < 8 ? t.map : 0u, coord = t.coord < 8 ? t.coord : 0u;
            const uint32_t on = t.map < 8 && !t.tex_disabled;
            v |= (map | coord << 3 | on << 6 | hw_channel(t.channel) << 7) << (12 * k);
        }
        bp(0x28 + i, v);
    }
    for (unsigned i = 0; i < 8; ++i)  // the setup unit's offsets and wrapping (the sizes follow the maps at each draw)
        bp(0x30 + 2 * i, uint32_t(s.cyl_wrap_s[i]) << 17 | uint32_t(s.tex_offset_lines[i]) << 18 | uint32_t(s.tex_offset_points[i]) << 19),
            bp(0x31 + 2 * i, uint32_t(s.cyl_wrap_t[i]) << 17);
    bp(0x40, uint32_t(s.z_enable) | uint32_t(s.z_func & 7) << 1 | uint32_t(s.z_update) << 4);
    bp(0x41, uint32_t(s.blend_type == 1 || s.blend_type == 3) | uint32_t(s.blend_type == 2) << 1 | uint32_t(s.dither) << 2 |
                 uint32_t(s.color_update) << 3 | uint32_t(s.alpha_update) << 4 | uint32_t(s.blend_dst & 7) << 5 | uint32_t(s.blend_src & 7) << 8 |
                 uint32_t(s.blend_type == 3) << 11 | uint32_t(s.logic_op & 15) << 12);
    bp(0x42, s.dst_alpha | uint32_t(s.dst_alpha_enable) << 8);
    bp(0x43, uint32_t(s.pixel_fmt & 7) | uint32_t(s.z_fmt & 7) << 3 | uint32_t(s.z_comp_before_tex) << 6);
    bp(0x44, uint32_t(s.field_mask_odd & 1) | uint32_t(s.field_mask_even & 1) << 1);
    bp(0x4E, s.disp_yscale & 0x1FF);
    bp(0x4F, s.clear_color.r | uint32_t(s.clear_color.a) << 8), bp(0x50, s.clear_color.b | uint32_t(s.clear_color.g) << 8);
    bp(0x51, s.clear_z);
    bp(0x53, uint32_t(s.vfilter[0] & 63) | uint32_t(s.vfilter[1] & 63) << 6 | uint32_t(s.vfilter[2] & 63) << 12 | uint32_t(s.vfilter[3] & 63) << 18);
    bp(0x54, uint32_t(s.vfilter[4] & 63) | uint32_t(s.vfilter[5] & 63) << 6 | uint32_t(s.vfilter[6] & 63) << 12);
    bp(0x59, (uint32_t((s.scissor_offset[0] + 342) >> 1) & 0x3FF) | (uint32_t((s.scissor_offset[1] + 342) >> 1) & 0x3FF) << 10);
    bp(0x68, s.field_mode & 1u);
    for (unsigned m = 0; m < 8; ++m) {
        const TexMap& t = s.tex[m];
        if (!t.loaded) continue;
        const unsigned at = (m < 4 ? 0x80u : 0xA0u) + (m & 3);
        bp(at, t.mode0), bp(at + 4, t.mode1);
        bp(at + 8, ((t.width - 1u) & 0x3FF) | ((t.height - 1u) & 0x3FF) << 10 | (t.format & 15) << 20);
        bp(at + 0x14, (t.image & 0x1FFFFFFFu) >> 5);
        if (colour_indexed(t.format) && t.tlut < 20) bp(at + 0x18, tlut_tmem(t.tlut) | (s.tlut[t.tlut].format & 3) << 10);
    }
    for (unsigned i = 0; i < 4; ++i) {
        const ColorS10& c = s.tev_color[i];
        const Color& k = s.kcolor[i];
        bp(0xE0 + 2 * i, s11_of(c.r) | s11_of(c.a) << 12), bp(0xE1 + 2 * i, s11_of(c.b) | s11_of(c.g) << 12);
        bp(0xE0 + 2 * i, k.r | uint32_t(k.a) << 12 | 1u << 23, true), bp(0xE1 + 2 * i, k.b | uint32_t(k.g) << 12 | 1u << 23, true);
    }
    bp(0xE8, (uint32_t(int(int16_t(s.fog_range_center)) + 342) & 0x3FF) | uint32_t(s.fog_range_adj) << 10);
    for (unsigned i = 0; i < 5; ++i) bp(0xE9 + i, (s.fog_range_table[2 * i] & 0xFFFu) | (s.fog_range_table[2 * i + 1] & 0xFFFu) << 12);
    for (unsigned i = 0; i < 4; ++i) bp(0xEE + i, s.fog_regs[i]);
    bp(0xF2, s.fog_color.b | uint32_t(s.fog_color.g) << 8 | uint32_t(s.fog_color.r) << 16);
    bp(0xF3, s.alpha_ref0 | uint32_t(s.alpha_ref1) << 8 | uint32_t(s.alpha_comp0 & 7) << 16 | uint32_t(s.alpha_comp1 & 7) << 19 | uint32_t(s.alpha_op & 3) << 22);
    bp(0xF4, s.ztex_bias);
    const uint32_t zfmt = s.ztex_fmt == kTexZ8 ? 0u : s.ztex_fmt == kTexZ16 ? 1u : s.ztex_fmt == kTexZ24X8 ? 2u : 3u;
    bp(0xF5, zfmt | uint32_t(s.ztex_op & 3) << 2);
    for (unsigned i = 0; i < 8; ++i) {
        const auto& table = s.swap_table[i / 2];
        const TevStage &a = s.tev[2 * i], &b = s.tev[2 * i + 1];
        bp(0xF6 + i, uint32_t(table[(i & 1) * 2] & 3) | uint32_t(table[(i & 1) * 2 + 1] & 3) << 2 | uint32_t(a.kcolor_sel & 31) << 4 |
                         uint32_t(a.kalpha_sel & 31) << 9 | uint32_t(b.kcolor_sel & 31) << 14 | uint32_t(b.kalpha_sel & 31) << 19);
    }
}

// What the list says so far: the registers as last recorded.
Registers& recorded() {
    static Registers r;
    return r;
}

void record32(uint32_t v) {
    for (unsigned i = 4; i-- > 0;) record8(v >> (8 * i));
}
void record_bp(uint32_t reg, uint32_t v) { record8(0x61), record32(reg << 24 | (v & 0xFFFFFFu)); }
void record_cp(uint32_t reg, uint32_t v) { record8(0x08), record8(reg), record32(v); }
void record_xf(uint32_t addr, const uint32_t* v, uint32_t n) {
    record8(0x10), record32((n - 1) << 16 | addr);
    for (uint32_t i = 0; i < n; ++i) record32(v[i]);
}

// Into the list: each register whose value differs from what the list holds, XF's runs of
// changed words as one load each. (Both corners of the scissor, and all three registers of an
// indirect matrix, go together: each decodes against the other's state.)
void record_changes(const Registers& now) {
    Registers& was = recorded();
    for (unsigned i = 0; i < 256; ++i)
        if (now.has_cp[i] && (!was.has_cp[i] || was.cp[i] != now.cp[i])) record_cp(i, now.cp[i]);
    const auto xf_runs = [&](unsigned base, unsigned n, const auto& nv, const auto& nh, const auto& wv, const auto& wh) {
        for (unsigned i = 0; i < n;) {
            if (!nh[i] || (wh[i] && wv[i] == nv[i])) {
                ++i;
                continue;
            }
            unsigned j = i;
            while (j < n && j - i < 16 && nh[j] && !(wh[j] && wv[j] == nv[j])) ++j;
            record_xf(base + i, &nv[i], j - i);
            i = j;
        }
    };
    xf_runs(0, 0x680, now.xfm, now.has_xfm, was.xfm, was.has_xfm);
    xf_runs(0x1000, 0x60, now.xfr, now.has_xfr, was.xfr, was.has_xfr);
    const auto differs = [&](unsigned at) { return now.has_bp[at] && (!was.has_bp[at] || was.bp[at] != now.bp[at]); };
    for (unsigned at = 0; at < 512; ++at) {
        bool emit = differs(at);
        const unsigned reg = at & 0xFF;
        if (reg == 0x20 || reg == 0x21) emit = differs(0x20) || differs(0x21);
        if (reg >= 0x06 && reg < 0x0F) {
            const unsigned first = 0x06 + (reg - 0x06) / 3 * 3;
            emit = differs(first) || differs(first + 1) || differs(first + 2);
        }
        if (emit && now.has_bp[at]) record_bp(reg, now.bp[at]);
    }
    was = now;
}

// The state a call changed that no register carries (the SDK keeps it in its own memory: a
// manual texture coordinate scale is written at the next draw, from its own copy), or null.
const char* unrecorded_change(const State& a, const State& b) {
    if (a.tex_scale_manual != b.tex_scale_manual || a.tex_scale_s != b.tex_scale_s || a.tex_scale_t != b.tex_scale_t)
        return "a manual texture coordinate scale";
    if (a.tex_mtx != b.tex_mtx) return "the texture matrix indices";
    return nullptr;
}

// After a call while recording: what it set, into the list.
void record_state(const Context& c, const char* name, const State& before) {
    if (const char* what = unrecorded_change(before, state())) {
        std::fprintf(stderr, "qilin_run: GX: %s sets %s while a display list is recorded, which the list can't carry\n", name, what);
        throw Stop{Stop::Unsupported, c.lr - 4, g_rec.start};
    }
    static Registers now;
    registers_of(state(), now);
    record_changes(now);
}

void begin_recording_state() { registers_of(state(), recorded()); }

// GXLoadTlut(obj, name) while recording: the TLUT load's two registers (the table's address, then
// TMEM's place and size for the name, GXInit's regions), and the name's format for the textures
// that follow.
void record_tlut(Context& c) {
    const uint32_t o = c.r[3], name = c.r[4];
    if (name >= 20) {
        std::fprintf(stderr, "qilin_run: GX: GXLoadTlut(%u) while a display list is recorded\n", name);
        throw Stop{Stop::Unsupported, c.lr - 4, name};
    }
    record_bp(0x64, peek32(o + 4) & 0xFFFFFF);
    record_bp(0x65, tlut_tmem(name) | (name < 16 ? 16u : 64u) << 10);  // (the region's entries, in 16s: 256 or 1024)
    Tlut& t = state().tlut[name];  // (not loaded into TMEM: the list's call does that)
    t.loaded = true, t.format = (peek32(o) >> 10) & 3, t.data = ((peek32(o + 4) & 0xFFFFFF) << 5) | 0x80000000u;
    t.entries = name < 16 ? 256 : 1024;
    static Registers now;
    registers_of(state(), now);
    record_changes(now);
}

// GXCopyDisp(dest, clear) and GXCopyTex(dest, clear) while recording: the copy's registers from
// the API's copy settings and its trigger, as the SDK writes them at the copy. A depth copy
// switches the pixel engine to depth around it.
void record_copy(Context& c, bool display) {
    const State& s = state();
    const uint16_t* src = display ? s.disp_src : s.tex_src;
    const uint32_t dest = c.r[3];
    const bool clear = c.r[4] & 0xFF;
    record_bp(0x49, (src[0] & 0x3FFu) | (src[1] & 0x3FFu) << 10);
    record_bp(0x4A, ((src[2] - 1u) & 0x3FF) | ((src[3] - 1u) & 0x3FF) << 10);
    record_bp(0x4B, (dest & 0x1FFFFFFFu) >> 5);
    uint32_t cntrl = (s.copy_clamp & 3u) | uint32_t(clear) << 11;
    bool depth = false;
    if (display) {
        record_bp(0x4D, (s.disp_dst_width * 2u) >> 5);
        cntrl |= uint32_t(s.gamma & 3) << 7 | uint32_t(s.disp_yscale != 256) << 10 | (s.frame2field ? 2u : 0u) << 12 | 1u << 14;
    } else {
        const CopyFormat cf = copy_format_of(s.tex_dst_format);
        const uint32_t mem = cf.known ? cf.mem_format : static_cast<uint32_t>(kTexRgba8);
        const uint32_t tile = mem == kTexI4 ? 8u : (mem == kTexI8 || mem == kTexIA4) ? 8u : 4u;
        record_bp(0x4D, ((s.tex_dst_width + tile - 1) / tile) * (mem == kTexRgba8 ? 2u : 1u));
        cntrl |= texture_copy_bits(s.tex_dst_format, depth) | uint32_t(s.tex_dst_mipmap) << 9;
    }
    const uint32_t pe = recorded().bp[0x43];
    if (depth) record_bp(0x43, (pe & ~7u) | 3u);
    record_bp(0x52, cntrl);
    if (depth) record_bp(0x43, pe);
}

// While recording, every native goes through here: GX's calls are made and what they set is
// recorded (record_state); a TLUT load, an EFB copy and the cache invalidations become their
// commands in the list; GX's calls that wait for the GPU, start GX again or call a list (GX
// can't nest them) stop, as before. Other libraries' calls go ahead.
void recording_guard(Context& c, const NativeEntry& e, Fn fn) {
    if (std::strcmp(e.library, "gx") != 0) return fn(c);
    const std::string_view name = e.name;
    if (name == "GXBegin" || name == "GXEndDisplayList") return fn(c);
    if (name == "GXLoadTlut") return record_tlut(c);
    if (name == "GXCopyDisp" || name == "GXCopyTex") return record_copy(c, name == "GXCopyDisp");
    if (name == "GXInvalidateVtxCache") return record8(0x48);
    if (name == "GXInvalidateTexAll") {
        record_bp(0x66, 0x001000), record_bp(0x66, 0x001100);
        return;
    }
    if (name == "GXInit" || name == "GXDrawDone" || name == "GXCallDisplayList" || name == "GXBeginDisplayList") {
        std::fprintf(stderr, "qilin_run: GX: %s while a display list is recorded\n", e.name);
        throw Stop{Stop::Unsupported, c.lr - 4, e.addr};
    }
    const State before = state();
    fn(c);
    record_state(c, e.name, before);
}

}  // namespace

// GXCallDisplayList(list, bytes): its draw commands and register loads; NOPs and vertex-cache
// invalidations do nothing here. A register load used to stop the game: a list made with the
// SDK's setters inside, or a model's material list, couldn't be called.
QILIN_NATIVE(GXCallDisplayList) {
    const uint32_t list = c.r[3], bytes = c.r[4];
    require_guest_range(list, bytes, c.lr - 4, "GXCallDisplayList's list");
    const uint32_t end = list + bytes;
    State& s = state();
    g_bp_mask = 0xFFFFFFu;
    // A list cut short inside a command: what is left of it is no command, and is dropped. A register that isn't
    // decoded: nothing drawn follows it here, and the list goes on. Each is said, once, for a report; both stopped the
    // game, which the console goes on with.
    const auto ends_inside = [&](const char* what) {
        static bool said = false;
        if (!std::exchange(said, true))
            std::fprintf(stderr, "qilin_run: GX: display list %08X (%u bytes, called from %08X) ends inside %s: dropped (this is said once)\n", list, bytes,
                         c.lr - 4, what);
    };
    const auto not_decoded = [&](const char* kind, uint32_t reg, uint32_t at) {
        static std::vector<std::pair<const char*, uint32_t>> said;
        const std::pair<const char*, uint32_t> what{kind, reg};
        if (said.size() >= 32 || std::find(said.begin(), said.end(), what) != said.end()) return;
        said.push_back(what);
        std::fprintf(stderr, "qilin_run: GX: display list %08X (called from %08X) loads %s register %X at +%u, which isn't followed (this is said once)\n",
                     list, c.lr - 4, kind, reg, at - list);
    };
    for (uint32_t p = list; p < end;) {
        const uint32_t at = p;
        const uint8_t cmd = peek8(p++);
        if (cmd == 0x00 || cmd == 0x48) continue;  // NOP, invalidate the vertex cache
        if (cmd == 0x08) {  // a CP register: its number, then the value
            if (p + 5 > end) return ends_inside("a CP register load");
            const uint8_t reg = peek8(p);
            if (!load_cp(s, reg, peek32(p + 1))) not_decoded("CP", reg, at);
            p += 5;
            continue;
        }
        if (cmd == 0x10) {  // XF registers: count - 1 and the first address, then the values
            if (p + 4 > end) return ends_inside("an XF register load");
            const uint32_t head = peek32(p), n = (head >> 16) + 1, addr = head & 0xFFFF;
            if (p + 4 + 4 * uint64_t(n) > end) return ends_inside("an XF register load");
            for (uint32_t i = 0; i < n; ++i)
                if (!load_xf(s, addr + i, peek32(p + 4 + 4 * i))) not_decoded("XF", addr + i, at);
            p += 4 + 4 * n;
            continue;
        }
        if (cmd == 0x20 || cmd == 0x28 || cmd == 0x30 || cmd == 0x38) {  // XF loaded from arrays 12-15
            if (p + 4 > end) return ends_inside("an indexed XF load");
            const uint32_t word = peek32(p);
            if (!load_xf_indexed(s, (cmd - 0x20) >> 3, word)) not_decoded("(from an array, or from outside memory) XF", word & 0xFFF, at);
            p += 4;
            continue;
        }
        if (cmd == 0x61) {  // a BP register: its number in the top byte
            if (p + 4 > end) return ends_inside("a BP register load");
            const uint32_t word = peek32(p);
            if (!load_bp(s, word)) not_decoded("BP", word >> 24, at);
            p += 4;
            continue;
        }
        if (!is_draw(cmd)) {
            return passed_over("a display list's command GX has no name for, and the list's rest", cmd, at);
        }
        if (p + 2 > end) return ends_inside("a draw");  // the vertex count isn't in the list: no byte past it is read
        const uint16_t count = peek16(p);
        p += 2;
        begin(cmd & 0xF8, cmd & 7, count, c.lr - 4);
        if (!g_stream.open) continue;
        if (p + g_stream.expected > end) {
            g_stream.open = false;
            return ends_inside("a draw");
        }
        Draw& d = g_stream.draw;
        d.vertices.assign(g_mem + p, g_mem + p + g_stream.expected);
        p += g_stream.expected;
        g_stream.open = false;
        finish(d);
    }
}

}  // namespace qilin::rt::gx

namespace qilin::rt {
void fifo_st8(uint32_t ea, uint32_t v) { gx::append(ea, v & 0xFF, 1); }
void fifo_st16(uint32_t ea, uint32_t v) { gx::append(ea, v & 0xFFFF, 2); }
void fifo_st32(uint32_t ea, uint32_t v) { gx::append(ea, v, 4); }
}  // namespace qilin::rt
