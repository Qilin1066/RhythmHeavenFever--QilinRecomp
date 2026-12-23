// GX's command stream: draws. GXBegin (native) opens one; lifted code then
// writes its vertices to the write-gather pipe (rt::fifo_st8/16/32, from the
// stores the lifter found there), and the draw is complete when its vertex
// count has arrived. Display lists (GXCallDisplayList) carry the same draw
// commands in guest memory, and register loads (BP, CP, XF, XF indexed),
// decoded here back into the API-level state (load_bp, load_cp, load_xf):
// what a list made by the SDK's setters, or a model's material list, sets.
// A register not decoded, or data outside a draw, stops: guessing would
// draw wrong without a word. Runtime code: no std::format.
#include <bit>
#include <cstdio>
#include <cstring>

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

// The bytes one component of type `type` takes; a type GX doesn't define stops.
uint32_t comp_size(uint8_t type, uint32_t attr) {
    switch (type) {
    case kU8:
    case kS8: return 1;
    case kU16:
    case kS16: return 2;
    case kF32: return 4;
    default:
        std::fprintf(stderr, "qilin_run: GX: attribute %u has component type %u\n", attr, type);
        throw Stop{Stop::Unsupported, 0, type};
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
    default:
        std::fprintf(stderr, "qilin_run: GX: colour attribute %u has type %u\n", attr, type);
        throw Stop{Stop::Unsupported, 0, type};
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
// buffer. Only draws are recorded (GXBegin and the vertex bytes after it,
// which is what GXCallDisplayList decodes and all the game records: RFL's
// Mii models); any other GX call while recording stops (native.cpp asks
// recording_guard), since it would have to be serialised as well.
struct Recording {
    bool on = false;
    bool overflowed = false;  // more was recorded than the buffer holds
    uint32_t start = 0, size = 0, pos = 0;
} g_rec;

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
    if (g_stream.open) {
        std::fprintf(stderr, "qilin_run: GX: a draw begins before the last one's %u vertices all arrived\n",
                     g_stream.draw.count);
        throw Stop{Stop::Unsupported, pc, g_stream.draw.count};
    }
    Draw& d = g_stream.draw;
    d.primitive = primitive, d.vtxfmt = vtxfmt, d.count = count;
    d.vertex_size = vertex_size(state(), vtxfmt);
    d.vertices.clear();
    g_stream.expected = d.vertex_size * count;
    if (g_rec.on) {  // the draw command: primitive | format, then the count
        record8(primitive | vtxfmt);
        record8(count >> 8), record8(count & 0xFF);
    }
    if (g_stream.expected == 0) {
        if (!g_rec.on) finish(d);
        return;
    }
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
    if (!g_stream.open) {
        std::fprintf(stderr, "qilin_run: GX: FIFO data outside a draw (%u bytes, %08X)\n", bytes, v);
        throw Stop{Stop::Unsupported, store_pc(), v};
    }
    Draw& d = g_stream.draw;
    const uint32_t at = g_stream.filled;
    if (at + bytes > g_stream.expected) {
        std::fprintf(stderr, "qilin_run: GX: more vertex data than the draw's %u vertices of %u bytes\n", d.count,
                     d.vertex_size);
        throw Stop{Stop::Unsupported, store_pc(), at + bytes};
    }
    // The store's bytes, big-endian, written in place (the draw's bytes
    // were sized at its start), not a push_back each.
    uint8_t* out = d.vertices.data() + at;
    for (unsigned i = 0; i < bytes; ++i) out[i] = static_cast<uint8_t>(v >> (8 * (bytes - 1 - i)));
    g_stream.filled = at + bytes;
    if (g_rec.on)  // into the list, as the bytes arrive (big-endian, as the pipe writes them)
        for (unsigned i = bytes; i-- > 0;) record8(v >> (8 * i));
    if (g_stream.filled == g_stream.expected) {
        g_stream.open = false;
        if (g_rec.on) d.vertices.clear();
        else finish(d);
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
    begin(static_cast<uint8_t>(prim), static_cast<uint8_t>(vf), static_cast<uint16_t>(c.r[5]), c.lr - 4);
}

// While recording, the other GX calls stop: they would have to go into the
// list too, and only draws are recorded yet.
void recording_guard(Context& c, const NativeEntry& e) {
    if (std::strcmp(e.library, "gx") != 0 || std::strcmp(e.name, "GXBegin") == 0 || std::strcmp(e.name, "GXEndDisplayList") == 0)
        return;
    std::fprintf(stderr, "qilin_run: GX: %s while a display list is recorded (only draws are recorded yet)\n", e.name);
    throw Stop{Stop::Unsupported, c.lr - 4, e.addr};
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
    g_rec = {true, false, list, size, 0};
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

bool load_cp(State& s, uint8_t reg, uint32_t v) {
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
    if (reg == 0x59) {  // the scissor box offset, (offset + 342) / 2 in ten bits each
        if (f.has(0, 10)) s.scissor_offset[0] = int32_t(f.at(0, 10)) * 2 - 342;
        if (f.has(10, 10)) s.scissor_offset[1] = int32_t(f.at(10, 10)) * 2 - 342;
        return true;
    }
    // Texture maps 0-3 at 0x80.., 4-7 at 0xA0..: mode 0 and 1, the image's size and format, its
    // TMEM regions, its address. (The TLUT register, 0x98/0xB8, isn't decoded: which table name a
    // TMEM offset is depends on the game's regions.)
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

// GXCallDisplayList(list, bytes): its draw commands and register loads; NOPs and vertex-cache
// invalidations do nothing here. A register load used to stop the game: a list made with the
// SDK's setters inside, or a model's material list, couldn't be called.
QILIN_NATIVE(GXCallDisplayList) {
    const uint32_t list = c.r[3], bytes = c.r[4];
    require_guest_range(list, bytes, c.lr - 4, "GXCallDisplayList's list");
    const uint32_t end = list + bytes;
    State& s = state();
    g_bp_mask = 0xFFFFFFu;
    const auto ends_inside = [&](const char* what) {
        std::fprintf(stderr, "qilin_run: GX: display list %08X ends inside %s\n", list, what);
        throw Stop{Stop::Unsupported, c.lr - 4, list};
    };
    const auto not_decoded = [&](const char* kind, uint32_t reg, uint32_t at) {
        std::fprintf(stderr, "qilin_run: GX: display list %08X loads %s register %X at +%u, which isn't decoded yet\n", list,
                     kind, reg, at - list);
        throw Stop{Stop::Unsupported, c.lr - 4, reg};
    };
    for (uint32_t p = list; p < end;) {
        const uint32_t at = p;
        const uint8_t cmd = peek8(p++);
        if (cmd == 0x00 || cmd == 0x48) continue;  // NOP, invalidate the vertex cache
        if (cmd == 0x08) {  // a CP register: its number, then the value
            if (p + 5 > end) ends_inside("a CP register load");
            const uint8_t reg = peek8(p);
            if (!load_cp(s, reg, peek32(p + 1))) not_decoded("CP", reg, at);
            p += 5;
            continue;
        }
        if (cmd == 0x10) {  // XF registers: count - 1 and the first address, then the values
            if (p + 4 > end) ends_inside("an XF register load");
            const uint32_t head = peek32(p), n = (head >> 16) + 1, addr = head & 0xFFFF;
            if (p + 4 + 4 * uint64_t(n) > end) ends_inside("an XF register load");
            for (uint32_t i = 0; i < n; ++i)
                if (!load_xf(s, addr + i, peek32(p + 4 + 4 * i))) not_decoded("XF", addr + i, at);
            p += 4 + 4 * n;
            continue;
        }
        if (cmd == 0x20 || cmd == 0x28 || cmd == 0x30 || cmd == 0x38) {  // XF loaded from arrays 12-15
            if (p + 4 > end) ends_inside("an indexed XF load");
            const uint32_t word = peek32(p);
            if (!load_xf_indexed(s, (cmd - 0x20) >> 3, word)) not_decoded("indexed XF", word & 0xFFF, at);
            p += 4;
            continue;
        }
        if (cmd == 0x61) {  // a BP register: its number in the top byte
            if (p + 4 > end) ends_inside("a BP register load");
            const uint32_t word = peek32(p);
            if (!load_bp(s, word)) not_decoded("BP", word >> 24, at);
            p += 4;
            continue;
        }
        if (!is_draw(cmd)) {
            std::fprintf(stderr, "qilin_run: GX: display list %08X has command %02X at +%u\n", list, cmd, at - list);
            throw Stop{Stop::Unsupported, c.lr - 4, cmd};
        }
        if (p + 2 > end) ends_inside("a draw");  // the vertex count isn't in the list: no byte past it is read
        const uint16_t count = peek16(p);
        p += 2;
        begin(cmd & 0xF8, cmd & 7, count, c.lr - 4);
        if (!g_stream.open) continue;
        if (p + g_stream.expected > end) {
            g_stream.open = false;
            ends_inside("a draw");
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
