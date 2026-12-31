// GX, native at its API (docs/runtime.md): the state the game's GX calls set
// up, kept as the API describes it (not as Hollywood's registers), and the
// draws decoded from the vertex stream lifted code writes to the FIFO. What
// draws it (Vulkan) reads this state through a Sink. Runtime code: no
// std::format.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace qilin::rt::gx {

// ---- the API's numbers ----
// Vertex attributes (GXAttr).
enum : uint32_t {
    kPnMtxIdx = 0, kTex0MtxIdx = 1, kPos = 9, kNrm = 10, kClr0 = 11, kClr1 = 12, kTex0 = 13,
    kPosMtxArray = 21, kNrmMtxArray = 22, kTexMtxArray = 23, kLightArray = 24, kNbt = 25,
    kAttrCount = 26, kAttrNull = 0xFF,
};
// How an attribute arrives (GXAttrType).
enum : uint8_t { kNone = 0, kDirect = 1, kIndex8 = 2, kIndex16 = 3 };
// Component types; colours use their own (GXCompType).
enum : uint8_t { kU8 = 0, kS8 = 1, kU16 = 2, kS16 = 3, kF32 = 4 };
enum : uint8_t { kRgb565 = 0, kRgb8 = 1, kRgbx8 = 2, kRgba4 = 3, kRgba6 = 4, kRgba8 = 5 };
// Primitives (GXPrimitive): the command byte, with the vertex format in the low 3 bits.
enum : uint8_t {
    kQuads = 0x80, kQuads2 = 0x88, kTriangles = 0x90, kTriangleStrip = 0x98, kTriangleFan = 0xA0,
    kLines = 0xA8, kLineStrip = 0xB0, kPoints = 0xB8,
};

struct Color {
    uint8_t r = 0, g = 0, b = 0, a = 0;
};
struct ColorS10 {
    int16_t r = 0, g = 0, b = 0, a = 0;
};

struct AttrFmt {
    uint8_t cnt = 0, type = 0, frac = 0;
};

// A texture as GXLoadTexObj gave it to a map.
struct TexMap {
    bool loaded = false;
    uint32_t image = 0;  // guest address of the texels
    uint16_t width = 0, height = 0;
    uint32_t format = 0;
    uint8_t wrap_s = 0, wrap_t = 0;
    bool mipmap = false;
    uint32_t tlut = 0;
    uint32_t mode0 = 0, mode1 = 0;  // the object's filter and LOD words, decoded by the renderer
};

struct Tlut {
    bool loaded = false;
    uint32_t data = 0, format = 0, entries = 0;
    // The entries as GXLoadTlut copied them into TMEM (2 bytes each, as in memory): what draws
    // read until the next GXLoadTlut of this name, whatever the game writes at `data` after it
    // (a palette rewritten for the next frame, or a heap buffer reused, changed textures drawn
    // with the table already loaded). Null: read from memory at `data` (a table that isn't in
    // MEM1 or MEM2, or one made by hand). `hash`: of the format and those bytes, for the
    // texture cache's key.
    const uint8_t* bytes = nullptr;
    uint64_t hash = 0;
};
// GXLoadTlut's copy: `t`'s entries from memory at t.data into `store`, and t.bytes and t.hash
// set from it (gx.cpp). Nothing is copied for a table outside MEM1 and MEM2 (bytes null).
void snapshot_tlut(Tlut& t, std::vector<uint8_t>& store);

struct TevStage {
    uint8_t color_in[4] = {15, 15, 15, 15}, alpha_in[4] = {7, 7, 7, 7};  // ZERO
    uint8_t color_op = 0, color_bias = 0, color_scale = 0, color_out = 0;
    uint8_t alpha_op = 0, alpha_bias = 0, alpha_scale = 0, alpha_out = 0;
    bool color_clamp = true, alpha_clamp = true;
    uint8_t coord = 0xFF, map = 0xFF, channel = 0xFF;  // GXSetTevOrder
    bool tex_disabled = false;  // GX_TEX_DISABLE with the map: the coordinate kept, no texture looked up
    uint8_t ras_swap = 0, tex_swap = 0;
    uint8_t kcolor_sel = 0, kalpha_sel = 0;
    // GXSetTevIndirect
    uint8_t ind_stage = 0, ind_format = 0, ind_bias = 0, ind_mtx = 0, ind_wrap_s = 0, ind_wrap_t = 0;
    bool ind_add_prev = false, ind_utc_lod = false;
    uint8_t ind_alpha = 0;
};

struct TexGen {
    uint8_t type = 1, src = 4, normalize = 0;  // GX_TG_MTX2x4, GX_TG_TEX0
    uint32_t mtx = 60, pt_mtx = 125;           // GX_IDENTITY, GX_PTIDENTITY
};

struct ChanCtrl {
    bool enable = false;
    uint8_t amb_src = 0, mat_src = 0, diff_fn = 0, attn_fn = 0;
    uint32_t light_mask = 0;
};

struct Light {
    bool loaded = false;
    float pos[3] = {}, dir[3] = {}, a[3] = {}, k[3] = {};
    Color color;
};

struct State {
    // vertices
    std::array<uint8_t, kAttrCount> desc{};  // how each attribute arrives
    // GXSetVtxDesc's normal flags (GX_VA_NRM, GX_VA_NBT) and the type they share in desc[kNrm].
    bool has_nrm = false, has_binrm = false;
    uint8_t nrm_type = kNone;
    std::array<std::array<AttrFmt, kAttrCount>, 8> fmt{};
    struct Array {
        uint32_t base = 0;
        uint8_t stride = 0;
    };
    std::array<Array, kAttrCount> arrays{};
    // transforms: the transform unit's matrix memory, as GXLoad*MtxImm fills it
    std::array<float, 256> mtx{};       // position and texture matrices (row-major 4-wide rows)
    std::array<float, 96> nrm_mtx{};    // normal matrices (3x3)
    std::array<float, 256> post_mtx{};  // post-transform texture matrices
    uint32_t current_mtx = 0;
    std::array<uint32_t, 8> tex_mtx{};  // GXSetCurrentMtx doesn't set these; texgens do
    uint32_t projection_type = 0;       // 0 perspective, 1 orthographic
    std::array<float, 6> projection{};
    float viewport[6] = {};             // x, y, w, h, near, far
    bool viewport_jitter = false;
    uint32_t scissor[4] = {};
    // GXSetScissorBoxOffset's, as the hardware keeps it: in steps of two pixels from -342
    // (an odd offset is taken down to the even one below). Screen coordinates (the viewport's
    // and the scissor box's) less the offset are EFB pixels.
    int32_t scissor_offset[2] = {};
    uint8_t cull = 0, clip = 0;
    bool coplanar = false;
    // lighting
    uint8_t num_chans = 0;
    std::array<ChanCtrl, 4> chan{};  // COLOR0, COLOR1, ALPHA0, ALPHA1
    std::array<Color, 2> amb{}, mat{};
    std::array<Light, 8> lights{};
    // texture coordinates
    uint8_t num_texgens = 0;
    std::array<TexGen, 8> texgen{};
    std::array<bool, 8> tex_offset_lines{}, tex_offset_points{};
    std::array<bool, 8> tex_scale_manual{};
    std::array<uint16_t, 8> tex_scale_s{}, tex_scale_t{};
    std::array<bool, 8> cyl_wrap_s{}, cyl_wrap_t{};
    // TEV
    uint8_t num_tev_stages = 0, num_ind_stages = 0;
    std::array<TevStage, 16> tev{};
    std::array<ColorS10, 4> tev_color{};  // PREV, REG0, REG1, REG2
    std::array<Color, 4> kcolor{};
    std::array<std::array<uint8_t, 4>, 4> swap_table{};
    struct IndStage {
        uint8_t coord = 0, map = 0, scale_s = 0, scale_t = 0;
    };
    std::array<IndStage, 4> ind{};
    struct IndMtx {
        float m[6] = {};
        int8_t scale_exp = 0;
    };
    std::array<IndMtx, 3> ind_mtx{};
    // pixels
    uint8_t alpha_comp0 = 7, alpha_ref0 = 0, alpha_op = 0, alpha_comp1 = 7, alpha_ref1 = 0;
    bool z_enable = true, z_update = true;
    uint8_t z_func = 3;
    bool z_comp_before_tex = true;
    uint8_t blend_type = 0, blend_src = 4, blend_dst = 5, logic_op = 0;
    bool color_update = true, alpha_update = true, dither = true;
    bool dst_alpha_enable = false;
    uint8_t dst_alpha = 0;
    uint8_t fog_type = 0;
    float fog_start = 0, fog_end = 0, fog_near = 0, fog_far = 0;
    // The fog as the hardware takes it (BP 0xEE-0xF1, fog_registers): A, B's magnitude, B's shift,
    // C with the projection and the function. What draws read (fog_constants), whether GXSetFog
    // or a display list set it. GXInit's: no fog anywhere (A 0, B 0.5, C 0).
    uint32_t fog_regs[4] = {0, 4194319u, 1, 0};
    Color fog_color;
    bool fog_range_adj = false;
    uint16_t fog_range_center = 0;
    uint16_t fog_range_table[10] = {};  // GXFogAdjTable: the factors for the screen's edges, 4.8 fixed point
    uint8_t ztex_op = 0, ztex_fmt = 0;
    uint32_t ztex_bias = 0;
    uint8_t pixel_fmt = 0, z_fmt = 0;
    float line_width = 0, point_size = 0;
    uint8_t line_tex_offset = 0, point_tex_offset = 0;
    // textures
    std::array<TexMap, 8> tex{};
    std::array<Tlut, 20> tlut{};
    // copies
    Color clear_color;
    uint32_t clear_z = 0xFFFFFF;
    uint16_t disp_src[4] = {}, disp_dst_width = 0, disp_dst_height = 0;
    uint32_t disp_yscale = 256;  // 256 / scale, 9 bits
    uint16_t tex_src[4] = {}, tex_dst_width = 0, tex_dst_height = 0;
    uint32_t tex_dst_format = 0;
    bool tex_dst_mipmap = false;
    // A copy in a display list: the bytes from one row of tiles to the next, by its register (kCopyStrideUnset: 0,
    // never set). 0, a copy by GXCopyTex: tex_dst_width's.
    uint32_t tex_dst_stride = 0;
    uint8_t copy_clamp = 0, gamma = 0;
    bool frame2field = false;
    bool aa = false;
    uint8_t sample_pattern[12][2] = {};
    bool vfilter_enable = false;
    uint8_t vfilter[7] = {};
    uint8_t field_mask_odd = 1, field_mask_even = 1, field_mode = 0;
    bool half_aspect = false;
};

State& state();

// GXSetFog's registers, as the SDK computes them (BP 0xEE A, 0xEF B's magnitude, 0xF0 its shift,
// 0xF1 C with the projection bit and the function): A and C in the hardware's 20-bit float (an
// 11-bit mantissa, truncated), B as a 23-bit fraction and a power of two. An empty range (end ==
// start, or far == near) is no fog anywhere, as the SDK writes it.
std::array<uint32_t, 4> fog_registers(uint8_t type, float start, float end, float znear, float zfar);
// The A, B and C the fog's distance is made from (perspective: A / (B - z) - C; orthographic:
// A z - C, z the depth from 0 at near to 1 at far), from State::fog_regs.
std::array<float, 3> fog_constants(const State& s);
// The fog type the registers name (0: none).
uint8_t fog_type_of(uint32_t c_reg);
// An indirect matrix's scale exponent as the hardware holds it (GXSetIndTexMtx): biased by 17 in six
// bits, two at bits 22-23 of each of the matrix's three registers, so -17 to 46, wrapping past them.
inline int indirect_scale_exp(int scale_exp) { return ((scale_exp + 17) & 63) - 17; }

// GXLoadTlut's copy of TLUT `name` into TMEM: s.tlut[name]'s entries from its data address,
// snapshotted (Tlut::bytes, hash). A table's format changed after the copy (a display list's
// texture TLUT register) keeps the bytes and takes a new hash.
void load_tlut(State& s, unsigned name);
void set_tlut_format(Tlut& t, uint32_t format);
// Where GXInit's default TLUT regions put each name in TMEM (16 tables of 256 entries from 0xC0000,
// then 4 of 1024 from 0xE0000), in the hardware's form (512-byte units from 0x80000, BP 0x65 and
// the textures' TLUT registers), and back: -1 for an offset no name has.
inline uint32_t tlut_tmem(unsigned name) { return name < 16 ? 0x200u + 16u * name : 0x300u + 64u * (name - 16); }
inline int tlut_name_at(uint32_t tmem) {
    tmem &= 0x3FF;
    if (tmem >= 0x200 && tmem < 0x300 && (tmem & 15) == 0) return int((tmem - 0x200) / 16);
    if (tmem >= 0x300 && (tmem & 63) == 0) return int(16 + (tmem - 0x300) / 64);
    return -1;
}

// The lines a display copy of `height` EFB lines writes to its XFB with GXSetDispCopyYScale's
// register `yscale` (256 / scale, 9 bits; 256 no scaling): the SDK's own arithmetic, (height - 1)
// * 256 / yscale + 1, one more when yscale is in 129..255 and its odd part divides the height; at
// most 1024.
inline uint32_t display_copy_lines(uint32_t height, uint32_t yscale) {
    if (height == 0 || yscale == 0) return height;
    uint32_t lines = ((height - 1) << 8) / yscale + 1;
    if (yscale >= 129 && yscale <= 255) {
        uint32_t odd = yscale;
        while (!(odd & 1)) odd >>= 1;
        if (height % odd == 0) ++lines;
    }
    return lines > 1024 ? 1024 : lines;
}

// GXSetScissorBoxOffset's argument as the hardware keeps it (gx.cpp): (offset + 342) / 2 in
// 10 bits, so an odd offset is the even one below it.
int32_t scissor_box_offset(uint32_t v);

// Whether a viewport (State's) at an internal scale is one a Vulkan device with these limits
// (maxViewportDimensions, viewportBoundsRange) can take: XF registers left wild, not a number or
// millions of pixels across, give one it can't (VUIDs 01234/01235, 01770-01777), not drawn.
inline bool viewport_fits(const float (&vp)[6], float scale, const uint32_t (&most)[2], const float (&bounds)[2]) {
    // A negative height (a picture drawn upside down, as GX allows) is Vulkan's too: its rows
    // run from y + h to y.
    const float x = vp[0] * scale, y = vp[1] * scale, w = vp[2] * scale, h = vp[3] * scale;
    const float top = h < 0.0f ? y + h : y, height = h < 0.0f ? -h : h;
    return w > 0.0f && height > 0.0f && w <= float(most[0]) && height <= float(most[1]) && x >= bounds[0] && top >= bounds[0] &&
           x + w <= bounds[1] && top + height <= bounds[1] && vp[4] == vp[4] && vp[5] == vp[5];  // (NaN fails each)
}

// The texture cache's bound besides time (gx_vulkan.cpp frees a texture unused for ten seconds).
// A texture is cached by its address, size, format and TLUT, so textures at many places within ten
// seconds (a movie or text decoded into a heap that moves on) would each stay: an image and a memory
// allocation each, where some drivers allow 4096 allocations in all. Past kTextureCacheEntries or
// kTextureCacheBytes (decoded, every level), the least recently drawn go until a quarter of the room
// is free again, never one drawn in the frame just ended (a scene that draws more keeps them all).
inline constexpr size_t kTextureCacheEntries = 2048;
inline constexpr uint64_t kTextureCacheBytes = uint64_t(512) << 20;
struct CachedTexture {
    uint64_t last_used = 0, bytes = 0;  // the frame it was last drawn in; its decoded size
};
// Which of `cached` go as frame `frame` begins: indices, least recently drawn first; none while
// the cache is within both bounds.
inline std::vector<size_t> textures_past_bound(const std::vector<CachedTexture>& cached, uint64_t frame) {
    uint64_t bytes = 0;
    for (const CachedTexture& t : cached) bytes += t.bytes;
    std::vector<size_t> out;
    if (cached.size() <= kTextureCacheEntries && bytes <= kTextureCacheBytes) return out;
    std::vector<size_t> old;
    for (size_t i = 0; i < cached.size(); ++i)
        if (cached[i].last_used + 1 < frame) old.push_back(i);
    std::stable_sort(old.begin(), old.end(), [&](size_t a, size_t b) { return cached[a].last_used < cached[b].last_used; });
    size_t left = cached.size();
    for (const size_t i : old) {
        if (left <= kTextureCacheEntries / 4 * 3 && bytes <= kTextureCacheBytes / 4 * 3) break;
        out.push_back(i);
        --left, bytes -= cached[i].bytes;
    }
    return out;
}

// A draw, decoded: its primitive, its vertex format and the raw vertex
// bytes as they arrived (direct attributes; indices for indexed ones). The
// renderer decodes the attributes with the state at the time of the draw.
struct Draw {
    uint8_t primitive = 0, vtxfmt = 0;
    uint16_t count = 0;
    uint32_t vertex_size = 0;
    std::vector<uint8_t> vertices;
};

// Whether the vertex loader leaves vertex `v` (its bytes as they arrived) out of its primitive:
// its position indexed (GX_INDEX8, GX_INDEX16) with the all-ones index, 0xFF or 0xFFFF, which
// games use to drop a vertex from a strip or a list. The position comes right after the matrix
// indices (a byte each). Such a vertex was drawn with array element 255 or 65535.
inline bool vertex_skipped(const State& s, const uint8_t* v) {
    const uint8_t desc = s.desc[kPos];
    if (desc != kIndex8 && desc != kIndex16) return false;
    size_t at = 0;
    for (uint32_t a = kPnMtxIdx; a < kPos; ++a)
        if (s.desc[a] != kNone) ++at;
    return desc == kIndex8 ? v[at] == 0xFF : v[at] == 0xFF && v[at + 1] == 0xFF;
}

// GX's setup unit scales each texture coordinate into texels by the size of one map, as the SDK
// sets it when a draw begins (__GXSetSUTexRegs): each indirect stage's map on its coordinate,
// then each TEV stage that looks a texture up (not GX_TEX_DISABLE) its map on its coordinate, the
// last written winning; a coordinate scaled by hand (GXSetTexCoordScaleManually) keeps the game's
// scale. `su` is the registers (s | t << 16, texels): a coordinate this draw doesn't scale keeps
// what an earlier draw left, as the hardware's do, and so does one scaled by a map with nothing
// loaded.
inline void setup_coord_scales(const State& s, std::array<uint32_t, 8>& su) {
    const auto set = [&](unsigned coord, unsigned map) {
        if (coord < 8 && map < 8 && s.tex[map].loaded) su[coord] = s.tex[map].width | uint32_t(s.tex[map].height) << 16;
    };
    for (unsigned i = 0; i < s.num_ind_stages && i < 4; ++i) set(s.ind[i].coord, s.ind[i].map);
    for (unsigned i = 0; i < s.num_tev_stages && i < 16; ++i) {
        const TevStage& t = s.tev[i];
        if (t.map != 0xFF && !t.tex_disabled) set(t.coord, t.map);
    }
    for (unsigned c = 0; c < 8; ++c)
        if (s.tex_scale_manual[c]) su[c] = s.tex_scale_s[c] | uint32_t(s.tex_scale_t[c]) << 16;
}

// What draws GX's output. The runtime has one; until the Vulkan renderer
// exists it is a headless one that counts what it is given.
class Sink {
public:
    virtual ~Sink() = default;
    virtual void draw(const State& s, const Draw& d) = 0;
    // GXBegin, before the draw's vertices: whatever a new frame has to wait for is waited for here,
    // where the game's interrupts can be taken (native.hpp's take_due_interrupts). The draw itself is
    // completed by its last vertex's store, where they can't (UnsyncedRegisters).
    virtual void before_draw() {}
    // GXCopyDisp: the embedded frame buffer to the external one at `xfb`.
    virtual void copy_display(const State& s, uint32_t xfb, bool clear) = 0;
    // VIFlush: the frame buffer VI was told to scan (VISetNextFrameBuffer's `xfb`) goes on
    // screen, the last display copy made to it; black while VISetBlack has the screen blanked.
    // Nothing to show for a headless sink.
    virtual void show_display(uint32_t /*xfb*/, bool /*black*/) {}
    // GXCopyTex: the embedded frame buffer to a texture at `dest`.
    virtual void copy_texture(const State& s, uint32_t dest, bool clear) = 0;
};
Sink& sink();

// Register loads in a display list (GXCallDisplayList, gx_fifo.cpp), decoded back into the
// API-level state as the SDK's setters would have set it: a BP word (its register in the top
// byte; 0xFE masks the next write), a CP register, an XF address and its value, and an indexed XF
// load from array 12 + `array`. False: a register not decoded (the list stops, naming it).
bool load_bp(State& s, uint32_t word);
bool load_cp(State& s, uint8_t reg, uint32_t value);
bool load_xf(State& s, uint32_t addr, uint32_t value);
bool load_xf_indexed(State& s, unsigned array, uint32_t word);

// The size of one vertex in format `vtxfmt` with the current descriptors.
uint32_t vertex_size(const State& s, unsigned vtxfmt);
// The size of one attribute component and of a colour (gx_fifo.cpp); an
// undefined type stops.
uint32_t comp_size(uint8_t type, uint32_t attr);
uint32_t color_size(uint8_t type, uint32_t attr);

// GXTexFmt (gx_texture.cpp decodes them).
enum : uint32_t {
    kTexI4 = 0, kTexI8 = 1, kTexIA4 = 2, kTexIA8 = 3, kTexRgb565 = 4, kTexRgb5A3 = 5, kTexRgba8 = 6,
    kTexC4 = 8, kTexC8 = 9, kTexC14X2 = 10, kTexCmpr = 14,
    // The depth formats (GX_TF_Z8, Z16, Z24X8: _GX_TF_ZTF with I8's, IA8's and RGBA8's number), and
    // the copy-only depth formats (GX_CTF_Z4, Z8M, Z8L, Z16L).
    kTexZ8 = 0x11, kTexZ16 = 0x13, kTexZ24X8 = 0x16, kCopyZ4 = 0x30, kCopyZ8M = 0x39, kCopyZ8L = 0x3A, kCopyZ16L = 0x3C,
};
// The format the texture unit reads a texture object in: GXInitTexObj writes the format's low 4
// bits to the hardware, so a depth texture (a depth copy drawn back) is read as I8, IA8 or RGBA8,
// the layouts the copy wrote it in. (They stopped the game as unknown formats.)
inline uint32_t texture_unit_format(uint32_t format) {
    return format == kTexZ8 || format == kTexZ16 || format == kTexZ24X8 ? format & 0xFu : format;
}
// A GXSetTexCopyDst format as the copy writes it: the copy shader's conversion (shaders/copy.frag:
// 0-10 colour, 11-17 depth), and the texture format of the same layout in memory (what a texture
// read of the copy's bytes takes: copy_serves; and the bits the copy keeps). `known` false: a
// format the renderer doesn't copy (YUVA8, or none GX defines).
struct CopyFormat {
    uint32_t mode = 0, mem_format = 0;
    bool known = false;
    bool depth() const { return mode >= 11; }
};
// Depth copies take the EFB's 24-bit depth: GX_TF_Z24X8 all of it (RGBA8's layout: red the top
// byte, then green, then blue), GX_TF_Z16 the top 16 bits and GX_CTF_Z16L the low 16 (IA8's: the
// first, higher, byte where IA8 has alpha), GX_TF_Z8 the top byte, GX_CTF_Z8M the middle one,
// GX_CTF_Z8L the low one (I8's), GX_CTF_Z4 the top 4 bits (I4's).
inline CopyFormat copy_format_of(uint32_t f) {
    switch (f) {
    case kTexRgba8: return {0, kTexRgba8, true};
    case kTexRgb5A3: return {0, kTexRgb5A3, true};
    case kTexRgb565: return {1, kTexRgb565, true};
    case kTexI4: return {2, kTexI4, true};
    case kTexI8: return {2, kTexI8, true};
    case kTexIA4: return {3, kTexIA4, true};
    case kTexIA8: return {3, kTexIA8, true};
    case 0x20: return {4, kTexI4, true};    // GX_CTF_R4
    case 0x28: return {4, kTexI8, true};    // GX_CTF_R8
    case 0x22: return {5, kTexIA4, true};   // GX_CTF_RA4
    case 0x23: return {5, kTexIA8, true};   // GX_CTF_RA8
    case 0x29: return {6, kTexI8, true};    // GX_CTF_G8
    case 0x2A: return {7, kTexI8, true};    // GX_CTF_B8
    case 0x27: return {8, kTexI8, true};    // GX_CTF_A8
    case 0x2B: return {9, kTexIA8, true};   // GX_CTF_RG8
    case 0x2C: return {10, kTexIA8, true};  // GX_CTF_GB8
    case kTexZ24X8: return {11, kTexRgba8, true};
    case kTexZ16: return {12, kTexIA8, true};
    case kTexZ8: return {13, kTexI8, true};
    case kCopyZ8M: return {14, kTexI8, true};
    case kCopyZ8L: return {15, kTexI8, true};
    case kCopyZ4: return {16, kTexI4, true};
    case kCopyZ16L: return {17, kTexIA8, true};
    default: return {};
    }
}
// The bytes a texture's first level takes in guest memory; 0 for a format
// GX doesn't define.
uint32_t texture_bytes(uint32_t format, uint32_t w, uint32_t h);
// Whether a texture read at an EFB copy's address is that copy: the same size, in a format of the
// copy's texel size (`copy_bytes`: texture_bytes of the format the copy is in memory), so the read
// takes just the bytes the copy stands for (Dolphin likewise matches a copy by those bytes' hash).
// One of another texel size covers other bytes in another layout: not the copy's picture.
inline bool copy_serves(uint32_t copy_bytes, uint32_t copy_w, uint32_t copy_h, uint32_t format, uint32_t w, uint32_t h) {
    return copy_w == w && copy_h == h && texture_bytes(format, w, h) == copy_bytes;
}
// GX's tiles, which a texture lies in memory in, a row of them after the other: texels wide and high, and bytes.
struct TileShape {
    uint32_t w, h, bytes;
};
inline TileShape tile_shape(uint32_t format) {
    switch (format) {
    case kTexI4: case kTexC4: case kTexCmpr: return {8, 8, 32};
    case kTexI8: case kTexIA4: case kTexC8: return {8, 4, 32};
    case kTexRgba8: return {4, 4, 64};
    default: return {4, 4, 32};
    }
}
inline uint32_t tile_row_bytes(uint32_t format, uint32_t w) {
    const TileShape tile = tile_shape(format);
    return (w + tile.w - 1) / tile.w * tile.bytes;
}
// What GXCopyTex writes of `src` (x, y, width, height) to a texture `dst_w` wide in memory format `format`: as
// much as the source (halved: half of it), its rows of tiles as far apart as that texture's. Whole tiles: a
// source and a texture that end in the same tile are taken as of one size (the texture's, where the EFB has it).
// Wider than the texture, each row runs into the next one's place, and that one is written over it.
// `stride_bytes`: State::tex_dst_stride. Without one its rows are taken as back to back, though the console would
// write them all to one place: only the first is surely the copy's (`sure`). Nothing copied: w and h 0.
struct CopyShape {
    uint32_t w, h, row, stride, bytes;  // bytes: from the first to past the last
    uint32_t sure;                      // of them, those the console writes too
};
constexpr uint32_t kCopyStrideUnset = ~0u;
inline CopyShape copy_shape(uint32_t format, const uint16_t (&src)[4], uint32_t dst_w, uint32_t dst_h, bool halved, uint32_t efb_w, uint32_t efb_h,
                            uint32_t stride_bytes = 0) {
    if (!(src[2] >> (halved ? 1 : 0)) || !(src[3] >> (halved ? 1 : 0)) || !dst_w || uint32_t(src[0]) + src[2] > efb_w || uint32_t(src[1]) + src[3] > efb_h) return {};
    const TileShape tile = tile_shape(format);
    const unsigned half = halved ? 1 : 0;
    const auto extent = [half](uint32_t from, uint32_t size, uint32_t dst, uint32_t tile_size, uint32_t efb) {
        size >>= half;
        const bool same = size && (size + tile_size - 1) / tile_size == (dst + tile_size - 1) / tile_size;
        return same && (dst <= size || from + (dst << half) <= efb) ? dst : size;
    };
    CopyShape c{};
    c.stride = stride_bytes && stride_bytes != kCopyStrideUnset ? stride_bytes : tile_row_bytes(format, dst_w);
    c.w = (std::min)(extent(src[0], src[2], dst_w, tile.w, efb_w), (std::max)(1u, c.stride / tile.bytes) * tile.w);
    c.h = extent(src[1], src[3], dst_h, tile.h, efb_h);
    c.row = tile_row_bytes(format, c.w);
    const uint32_t rows = (c.h + tile.h - 1) / tile.h;
    c.bytes = (rows - 1) * c.stride + c.row;
    c.sure = stride_bytes == kCopyStrideUnset ? c.row : c.bytes;
    return c;
}
// Whether a copy of shape `c` at `at` writes over all of an older one: at `old_at`, `old_bytes` in all, its rows of
// `old_row` bytes `old_stride` apart.
inline bool copy_covers(uint32_t at, const CopyShape& c, uint32_t old_at, uint32_t old_row, uint32_t old_stride, uint32_t old_bytes) {
    if (old_at < at || uint64_t(old_at) + old_bytes > uint64_t(at) + c.bytes) return false;
    if (c.stride <= c.row) return true;  // (all of the bytes between are its own)
    return (old_at - at) % c.stride + old_row <= c.row && (old_stride == c.stride || old_bytes == old_row);
}
// The internal resolution a texture put together with copies is made at: the picture's, or the largest below it that
// the card takes and that stays within 128 MB (1024x1024 at 8x were 256).
inline uint32_t composite_scale(uint32_t w, uint32_t h, uint32_t scale, uint32_t max_side) {
    constexpr uint64_t kMost = uint64_t{128} << 20;
    while (scale > 1 && ((std::max)(w, h) * scale > max_side || uint64_t{w} * h * scale * scale * 4 > kMost)) --scale;
    return scale;
}
// Where a copy of the texture's format lies in a texture: rectangles in texels, at `at` and of `levels` levels; the
// copy at `copy_at`, `copy_w` by `copy_h`, its rows of tiles `stride` bytes apart. Returns the level they are in, the
// one the copy begins in (GX halves the picture into the next level by a copy of its own).
struct CopyPatch {
    uint32_t from_x, from_y, to_x, to_y, w, h;
};
inline uint32_t copy_patches(uint32_t format, uint32_t at, uint32_t w, uint32_t h, uint32_t levels, uint32_t copy_at, uint32_t copy_w, uint32_t copy_h,
                             uint32_t stride, std::vector<CopyPatch>& out) {
    constexpr size_t kMost = 1024;  // (rectangles: rows of another width than the texture's each make their own)
    out.clear();
    const TileShape tile = tile_shape(format);
    int64_t from = int64_t(copy_at) - int64_t(at);
    uint32_t level = 0;
    for (; level + 1 < levels; ++level) {
        const int64_t bytes = texture_bytes(format, (std::max)(1u, w >> level), (std::max)(1u, h >> level));
        if (from < bytes) break;
        from -= bytes;
    }
    if (from % tile.bytes || stride % tile.bytes) return level;
    w = (std::max)(1u, w >> level), h = (std::max)(1u, h >> level);
    const int64_t across = (w + tile.w - 1) / tile.w, down = (h + tile.h - 1) / tile.h;
    const int64_t copy_across = (copy_w + tile.w - 1) / tile.w, copy_down = (copy_h + tile.h - 1) / tile.h;
    for (int64_t y = 0; y < copy_down; ++y) {
        const int64_t start = from / tile.bytes + y * (stride / tile.bytes);  // the texture's tile this row begins at
        for (int64_t x = (std::max)(int64_t{0}, -start); x < copy_across;) {
            const int64_t to = start + x;
            if (to >= across * down || out.size() == kMost) return level;
            const int64_t n = (std::min)(copy_across - x, across - to % across);
            CopyPatch p{uint32_t(x) * tile.w, uint32_t(y) * tile.h, uint32_t(to % across) * tile.w, uint32_t(to / across) * tile.h, 0, 0};
            p.w = (std::min)({uint32_t(n) * tile.w, copy_w - p.from_x, w - p.to_x});
            p.h = (std::min)({tile.h, copy_h - p.from_y, h - p.to_y});
            x += n;
            // (Under the row before, in both: one rectangle.)
            if (!out.empty()) {
                CopyPatch& last = out.back();
                if (last.from_x == p.from_x && last.to_x == p.to_x && last.w == p.w && last.from_y + last.h == p.from_y && last.to_y + last.h == p.to_y) {
                    last.h += p.h;
                    continue;
                }
            }
            out.push_back(p);
        }
    }
    return level;
}
// The first level as RGBA8 (r, g, b, a bytes, w * h * 4); colour-indexed
// formats through `tlut`. An unknown format stops.
void decode_texture(uint32_t format, uint32_t addr, uint32_t w, uint32_t h, const Tlut* tlut, uint8_t* out);
// The same without decode_texture's faster paths for I4, I8, IA4, IA8, RGB565, RGB5A3, C4, C8 and CMPR: a texel at a
// time (RGBA8 four at a time), as decode_texture was before them. Their reference, which they must
// match byte for byte (tests).
void decode_texture_reference(uint32_t format, uint32_t addr, uint32_t w, uint32_t h, const Tlut* tlut, uint8_t* out);

// Saving the pipeline cache and its keys: a save that fails is tried again later, but once
// kTries in a row have failed (a read-only or full folder) not again this session.
struct SaveFailures {
    static constexpr int kTries = 3;
    int in_a_row = 0;
    bool given_up() const { return in_a_row >= kTries; }
    // Counts a save; true for the failure that gives up (to be told once).
    bool record(bool saved) {
        if (given_up()) return false;
        in_a_row = saved ? 0 : in_a_row + 1;
        return given_up();
    }
};

// The external frame buffers (XFBs) the game copies its pictures to and VI scans: which copy
// VIFlush shows. Each XFB keeps the last display copy made to it, as the console's memory does,
// so the picture shown is the one in the XFB VI is told to scan, not whichever copy came last
// (a copy made only to clear the EFB, to another address, or a frame drawn ahead into the other
// buffer of a pair). Addresses are compared physically (a cached and an uncached mirror are one
// XFB). The renderer keeps a picture per slot (gx_vulkan.cpp).
struct XfbSlots {
    static constexpr unsigned kSlots = 3;  // double or triple buffering
    struct Slot {
        uint32_t addr = 0, w = 0, h = 0;
        uint64_t copy = 0;  // the copy it holds (0: none)
    };
    std::array<Slot, kSlots> slot{};
    uint64_t copies = 0;  // display copies made
    uint64_t shown = 0;   // the copy last shown
    bool black_shown = false;
    static uint32_t physical(uint32_t a) { return a & 0x1FFFFFFFu; }
    // A display copy of w x h to `addr`: the slot it goes in (the address's own, else an empty one,
    // else the one written longest ago).
    unsigned copy(uint32_t addr, uint32_t w, uint32_t h) {
        const uint32_t p = physical(addr);
        unsigned at = kSlots;
        for (unsigned i = 0; i < kSlots && at == kSlots; ++i)
            if (slot[i].copy && slot[i].addr == p) at = i;
        for (unsigned i = 0; i < kSlots && at == kSlots; ++i)
            if (!slot[i].copy) at = i;
        if (at == kSlots) {
            at = 0;
            for (unsigned i = 1; i < kSlots; ++i)
                if (slot[i].copy < slot[at].copy) at = i;
        }
        slot[at] = Slot{p, w, h, ++copies};
        return at;
    }
    // VIFlush of `addr`: the slot to show, or -1 when nothing new is to be shown (the XFB's
    // picture is the one on screen already). VI pointed at an address no copy went to shows the
    // newest copy, if it is new (a game whose XFB address VI and GX take in different forms).
    // `black`: VISetBlack's blanked screen; -2 to show black (once, until a picture is shown again).
    int show(uint32_t addr, bool black) {
        if (black) {
            if (black_shown) return -1;
            black_shown = true;
            return -2;
        }
        const uint32_t p = physical(addr);
        int at = -1;
        for (unsigned i = 0; i < kSlots; ++i)
            if (slot[i].copy && slot[i].addr == p) at = int(i);
        if (at < 0)
            for (unsigned i = 0; i < kSlots; ++i)
                if (slot[i].copy && slot[i].copy == copies) at = int(i);
        if (at < 0 || (slot[unsigned(at)].copy == shown && !black_shown)) return -1;
        shown = slot[unsigned(at)].copy, black_shown = false;
        return at;
    }
    void clear() { *this = XfbSlots{}; }
};

// The copy filter's three line weights (above, the line, below), in 64ths, from GXSetCopyFilter's
// seven coefficients: the hardware reads 2 + 3 + 2 of them on the three lines a copy's line is
// made from (two on the line above, three on its own, two below). Unfiltered: 0, 64, 0.
inline std::array<uint32_t, 3> copy_filter_lines(bool enabled, const uint8_t (&v)[7]) {
    if (!enabled) return {0u, 64u, 0u};
    return {uint32_t(v[0] & 63) + (v[1] & 63), uint32_t(v[2] & 63) + (v[3] & 63) + (v[4] & 63), uint32_t(v[5] & 63) + (v[6] & 63)};
}
// GXSetDispCopyGamma's curve as an exponent on the copy's colour: GX_GM_1_0, GX_GM_1_7, GX_GM_2_2.
inline float copy_gamma_exponent(uint8_t gamma) { return gamma == 1 ? 1.0f / 1.7f : gamma == 2 ? 1.0f / 2.2f : 1.0f; }

// The renderer replaces the headless sink (gx_vulkan.cpp).
void set_sink(Sink* s);

}  // namespace qilin::rt::gx
