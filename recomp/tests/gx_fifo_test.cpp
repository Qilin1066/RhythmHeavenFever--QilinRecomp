// GXCallDisplayList (gx_fifo.cpp) on lists in synthetic guest memory: no game, no renderer
// (the headless sink is replaced by one that notes the draws it is given).
#include "../runtime/gx_fifo.cpp"
// VIFlush (vi.cpp): the frame is shown there, not at GXCopyDisp (#9).
#include "../runtime/vi.cpp"
// The renderer's SPIR-V variant (gx_vulkan.hpp: no Vulkan needed).
#include "../runtime/gx_vulkan.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

// What `qilin lift --runtime` and the rest of qilin_run would supply: nothing is called here.
namespace qilin::rt {
extern const NativeEntry g_natives[] = {{0, "", ""}};
extern const size_t g_native_count = 0;
extern const Symbol g_symbols[] = {{0, ""}};
extern const size_t g_symbol_count = 0;
void call(Context&, uint32_t target, uint32_t from) { bad_jump(from, target); }
void report_profile() {}
uint32_t guest_alloc(uint32_t, uint32_t) { return 0; }  // (GXInit's FIFO: not called)
}  // namespace qilin::rt
// GXSetVtxAttrFmt's setter (gx.cpp).
namespace qilin::rt::gx {
void set_attr_fmt(const Context& c, uint32_t vf, uint32_t attr, uint32_t cnt, uint32_t type, uint32_t frac);
int16_t s11(uint16_t v);  // GXSetTevColorS10's components
}

namespace {
namespace gx = qilin::rt::gx;

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

struct Counting : gx::Sink {
    unsigned draws = 0, last_count = 0;
    void draw(const gx::State&, const gx::Draw& d) override { ++draws, last_count = d.count; }
    void copy_display(const gx::State&, uint32_t, bool) override {}
    uint32_t copied_w = 0, copied_across = 0, copied_stride = 0;  // the texture copy's: its source's width, the texture's, and its rows'
    void copy_texture(const gx::State& s, uint32_t, bool) override { copied_w = s.tex_src[2], copied_across = s.tex_dst_width, copied_stride = s.tex_dst_stride; }
};

// What the renderer is asked: display copies and shows, in order.
struct Presenting : gx::Sink {
    std::string log;
    void draw(const gx::State&, const gx::Draw&) override {}
    void copy_display(const gx::State&, uint32_t, bool) override { log += 'c'; }
    uint32_t shown_xfb = 0;
    bool shown_black = false;
    void show_display(uint32_t xfb, bool black) override { log += 's', shown_xfb = xfb, shown_black = black; }
    void copy_texture(const gx::State&, uint32_t, bool) override { log += 't'; }
};

// Calls the list; true if it stopped.
bool call_list(uint32_t list, uint32_t bytes) {
    qilin::rt::Context c;
    c.r[3] = list, c.r[4] = bytes, c.lr = 0x80004000u;
    try {
        gx::qilin_native_GXCallDisplayList(c);
    } catch (const qilin::rt::Stop&) {
        return true;
    }
    return false;
}
}  // namespace

int main() {
    std::vector<uint8_t> memory(0x2000, 0);
    qilin::rt::g_mem = memory.data() - 0x80000000u;
    Counting sink;
    gx::set_sink(&sink);  // (no vertex attributes are described: a vertex takes no bytes)
    constexpr uint32_t kList = 0x80001000u;
    uint8_t* list = memory.data() + 0x1000;

    // A draw of three vertices, then NOPs to the end of the list's 32 bytes.
    list[0] = 0x98, list[1] = 0x00, list[2] = 0x03;
    check(!call_list(kList, 32) && sink.draws == 1 && sink.last_count == 3, "a whole list draws its one triangle strip");

    // The list's last byte is a draw command; the two bytes after the list would read as a count of 0.
    // That draw isn't in the list: it is dropped (it stopped the game), and no draw with a count from past the list is made.
    sink.draws = 0;
    std::memset(list, 0, 64);
    list[31] = 0x98;
    check(!call_list(kList, 32) && sink.draws == 0, "a draw command in the list's last byte is dropped, reading nothing past it");
    // The same with one byte of its count in the list.
    list[31] = 0x00, list[29] = 0x98;
    check(!call_list(kList, 31) && sink.draws == 0, "a draw command with half its count in the list is dropped");
    // A draw whose vertices the list's end cuts off, after a whole one: the whole one is drawn, and the next list too.
    gx::state().desc[gx::kPos] = gx::kDirect, gx::state().fmt[0][gx::kPos] = {1, gx::kF32, 0};
    std::memset(list, 0, 64);
    list[0] = 0x90, list[2] = 1, list[15] = 0x90, list[17] = 9;
    check(!call_list(kList, 32) && sink.draws == 1 && sink.last_count == 1, "a draw cut short by the list's end is dropped, the one before it drawn");
    check(!call_list(kList, 15) && sink.draws == 2, "the next list draws");
    // Bytes that are no command, and a store that belongs to no draw: passed over, and what comes after is drawn.
    std::memset(list, 0, 64);
    list[0] = 0x90, list[2] = 1, list[15] = 0x77;
    sink.draws = 0;
    check(!call_list(kList, 32) && sink.draws == 1, "a list's unknown command ends the list, not the game");
    bool ended = false;
    try {
        qilin::rt::fifo_st8(0xCC008000u, 1);  // outside a draw
        qilin::rt::Context dc;
        dc.lr = 0x80004000u, dc.r[3] = gx::kTriangles, dc.r[4] = 0, dc.r[5] = 1;
        gx::qilin_native_GXBegin(dc);  // a vertex of 12 bytes, 4 of them stored, and the next draw begins
        qilin::rt::fifo_st32(0xCC008000u, 0);
        gx::qilin_native_GXBegin(dc);
        for (int i = 0; i < 2; ++i) qilin::rt::fifo_st32(0xCC008000u, 0);
        qilin::rt::fifo_st8(0xCC008000u, 0);
        qilin::rt::fifo_st32(0xCC008000u, 0);  // (one byte past the draw's end)
    } catch (const qilin::rt::Stop&) {
        ended = true;
    }
    check(!ended && sink.draws == 2, "stray vertex data and a draw cut short by the next are passed over");
    gx::state() = gx::State{};

    // A texture copy in a list, 32x16 as RGBA8 into textures 32 and 64 wide, over 1024, narrower than it, and with no stride.
    for (const uint32_t across : {32u, 64u, 2044u, 16u, 0u}) {
        std::memset(list, 0, 64);
        const uint32_t regs[5] = {0x49000000u, 0x4A000000u | 31u | 15u << 10, 0x4B000000u | 0x00200000u >> 5, 0x4D000000u | across / 4 * 2,
                                  0x52000000u | 6u << 4};
        for (unsigned i = 0; i < 5; ++i) {
            list[5 * i] = 0x61;
            for (unsigned b = 0; b < 4; ++b) list[5 * i + 1 + b] = static_cast<uint8_t>(regs[i] >> (24 - 8 * b));
        }
        check(!call_list(kList, 32) && sink.copied_w == 32 && sink.copied_across == 32 &&
                  sink.copied_stride == (across ? across / 4 * 64 : gx::kCopyStrideUnset),
              "a copy in a list keeps its rows' stride");
    }

    // Shrimp Shuffle's frame (CDynTex::update, then CGraphicManager's end of
    // frame): a display copy, the texture's copy, another display copy, the
    // frame's display copy, then VISetNextFrameBuffer and VIFlush. The flush
    // asks the renderer to show the picture, once, after every copy (#9);
    // the copies themselves show nothing (gx_vulkan.cpp's copy_display).
    {
        Presenting presenting;
        gx::set_sink(&presenting);
        const gx::State st{};
        qilin::rt::Context vc;
        presenting.copy_display(st, 0x81000000u, true);
        presenting.copy_texture(st, 0x81200000u, true);
        presenting.copy_display(st, 0x81000000u, true);
        presenting.copy_display(st, 0x81000000u, true);
        vc.r[3] = 0x81000000u;
        qilin_native_VISetNextFrameBuffer(vc);
        qilin_native_VIFlush(vc);
        check(presenting.log == "ctccs" && vi.pending_fb == 0x81000000u && vi.flushed && presenting.shown_xfb == 0x81000000u &&
                  !presenting.shown_black,
              "VIFlush shows the frame once, after its copies, naming the XFB VI scans");
        // VISetBlack blanks the screen from the next VIFlush, and unblanking shows pictures again.
        vc.r[3] = 1;
        qilin_native_VISetBlack(vc);
        check(!presenting.shown_black, "VISetBlack waits for VIFlush");
        qilin_native_VIFlush(vc);
        check(presenting.shown_black, "VIFlush after VISetBlack(TRUE) shows black");
        vc.r[3] = 0;
        qilin_native_VISetBlack(vc);
        qilin_native_VIFlush(vc);
        check(!presenting.shown_black, "VISetBlack(FALSE) shows pictures again");
        gx::set_sink(&sink);
    }

    // Each XFB keeps its own last copy (gx.hpp's XfbSlots): VI shows the one it scans.
    {
        gx::XfbSlots x;
        const unsigned a = x.copy(0x80700000u, 640, 528);
        const unsigned b = x.copy(0x80800000u, 640, 528);  // drawn ahead into the other buffer
        check(a != b, "two XFBs take two slots");
        check(x.show(0xC0700000u, false) == int(a), "VI scanning the first XFB (its uncached mirror) shows its copy, not the newest");
        check(x.show(0x80700000u, false) == -1, "the same XFB with no copy since shows nothing new");
        check(x.show(0x80800000u, false) == int(b), "flipping to the other XFB shows its copy");
        x.copy(0x80800000u, 640, 528);
        check(x.show(0x80800000u, false) == int(b), "a new copy to the XFB shown is shown");
        check(x.show(0x80800000u, true) == -2 && x.show(0x80800000u, true) == -1, "a blanked screen is shown black once");
        check(x.show(0x80800000u, false) == int(b), "unblanked, the XFB's picture comes back");
        check(x.show(0x81000000u, false) == -1, "an XFB no copy went to shows nothing new once the newest is shown");
        const unsigned c2 = x.copy(0x80900000u, 320, 240), d = x.copy(0x80A00000u, 320, 240);
        check(c2 != a && c2 != b && d == a, "a fourth XFB takes the slot written longest ago");
        check(x.show(0x81000000u, false) == int(d), "VI pointed where no copy went shows the newest copy");
    }
    // GXSetCopyFilter's seven coefficients on the hardware's three lines.
    {
        const uint8_t deflicker[7] = {8, 8, 10, 12, 10, 8, 8}, sharp[7] = {0, 0, 21, 22, 21, 0, 0};
        check(gx::copy_filter_lines(true, deflicker) == std::array<uint32_t, 3>{16, 32, 16}, "the deflicker filter weighs 16, 32, 16");
        check(gx::copy_filter_lines(true, sharp) == std::array<uint32_t, 3>{0, 64, 0}, "the plain modes' filter is the line itself");
        check(gx::copy_filter_lines(false, deflicker) == std::array<uint32_t, 3>{0, 64, 0}, "a disabled filter is the line itself");
        check(gx::copy_gamma_exponent(0) == 1.0f && gx::copy_gamma_exponent(2) < gx::copy_gamma_exponent(1), "copy gamma 1.0, 1.7, 2.2");
    }

    // A flush running past MEM1's end marks its part in MEM1 (coherence.hpp): textures there are
    // checked again. One wholly outside memory marks nothing.
    {
        const uint64_t before = qilin::rt::write_generation();
        qilin::rt::note_guest_write(0x817FF000u, 0x4000);
        check(qilin::rt::newest_write(0x817FF800u, 32) > before, "a flush past MEM1's end marks the part in MEM1");
        const uint64_t marked = qilin::rt::write_generation();
        qilin::rt::note_guest_write(0x88000000u, 0x1000);
        check(qilin::rt::write_generation() == marked && qilin::rt::newest_write(0x88000000u, 0x1000) == 0,
              "a flush outside MEM1 and MEM2 marks nothing");
    }

    // GXSetScissorBoxOffset's offsets, as the hardware holds them: even, from -342.
    check(gx::scissor_box_offset(0) == 0 && gx::scissor_box_offset(64) == 64 && gx::scissor_box_offset(static_cast<uint32_t>(-342)) == -342 &&
              gx::scissor_box_offset(382) == 382,
          "a scissor box offset that is even and in range is kept");
    check(gx::scissor_box_offset(1) == 0 && gx::scissor_box_offset(static_cast<uint32_t>(-1)) == -2 && gx::scissor_box_offset(17) == 16,
          "an odd scissor box offset is the even one below it");

    // GXSetIndTexMtx's scale exponent: biased by 17 in six bits, two in each of matrix 0's registers
    // (BP 0x06-0x08), the top two in the third; the renderer keeps all six (it kept five: 2^15 drew as 2^-17).
    {
        gx::State ind{};
        const auto exp_of = [&](uint32_t biased) {
            gx::load_bp(ind, 0x06u << 24 | (biased & 3u) << 22);
            gx::load_bp(ind, 0x07u << 24 | ((biased >> 2) & 3u) << 22);
            gx::load_bp(ind, 0x08u << 24 | ((biased >> 4) & 3u) << 22);
            return gx::indirect_scale_exp(ind.ind_mtx[0].scale_exp);
        };
        check(exp_of(17) == 0 && exp_of(0) == -17 && exp_of(31) == 14 && exp_of(32) == 15 && exp_of(63) == 46,
              "an indirect matrix's scale exponent from its three registers: six bits, -17 to 46");
        check(gx::indirect_scale_exp(20) == 20 && gx::indirect_scale_exp(47) == -17, "GXSetIndTexMtx's exponent kept to its six bits");
    }
    // A vertex whose position index is all ones is left out (the vertex loader skips it).
    {
        gx::State st{};
        st.desc[gx::kPnMtxIdx] = gx::kDirect, st.desc[gx::kPos] = gx::kIndex16;
        const uint8_t dropped[] = {3, 0xFF, 0xFF}, kept[] = {3, 0xFF, 0xFE};
        check(gx::vertex_skipped(st, dropped) && !gx::vertex_skipped(st, kept), "a 16-bit position index of FFFF drops the vertex, after the matrix index");
        st.desc[gx::kPnMtxIdx] = gx::kNone, st.desc[gx::kPos] = gx::kIndex8;
        const uint8_t byte_dropped[] = {0xFF}, byte_kept[] = {0xFE};
        check(gx::vertex_skipped(st, byte_dropped) && !gx::vertex_skipped(st, byte_kept), "an 8-bit position index of FF drops the vertex");
        st.desc[gx::kPos] = gx::kDirect;
        check(!gx::vertex_skipped(st, byte_dropped), "a direct position is never dropped");
    }
    // The setup unit's coordinate scales: the last map on a coordinate wins.
    {
        gx::State st{};
        const auto load = [&](unsigned map, uint16_t w, uint16_t h) { st.tex[map].loaded = true, st.tex[map].width = w, st.tex[map].height = h; };
        load(0, 64, 64), load(1, 128, 32), load(2, 16, 8);
        st.num_tev_stages = 3, st.num_ind_stages = 1;
        st.tev[0].coord = 0, st.tev[0].map = 0;
        st.tev[1].coord = 0, st.tev[1].map = 1;
        st.ind[0].coord = 1, st.ind[0].map = 2;
        st.tev[2].coord = 1, st.tev[2].map = 0, st.tev[2].tex_disabled = true;
        st.tex_scale_manual[3] = true, st.tex_scale_s[3] = 10, st.tex_scale_t[3] = 20;
        std::array<uint32_t, 8> su{};
        su[5] = 8u | 8u << 16;
        gx::setup_coord_scales(st, su);
        check(su[0] == (128u | 32u << 16), "a coordinate two stages share is scaled by the later stage's map");
        check(su[1] == (16u | 8u << 16), "a stage with GX_TEX_DISABLE doesn't scale its coordinate; the indirect stage's map does");
        check(su[3] == (10u | 20u << 16), "a coordinate scaled by hand keeps the game's scale");
        check(su[5] == (8u | 8u << 16), "a coordinate no stage scales keeps the scale an earlier draw left");
    }
    // GXSetVtxAttrFmt's fraction: the register's 5 bits.
    {
        const qilin::rt::Context fc{};
        gx::set_attr_fmt(fc, 0, gx::kPos, 1, gx::kS16, 0x25);
        check(gx::state().fmt[0][gx::kPos].frac == 5, "a vertex fraction keeps its 5 bits");
    }
    check(gx::s11(1023) == 1023 && gx::s11(static_cast<uint16_t>(-1024)) == -1024 && gx::s11(1500) == -548 && gx::s11(0xFFFF) == -1,
          "TEV colour registers keep 11 signed bits, wrapping past them");
    // A display list that outgrows its buffer: GXEndDisplayList returns 0, as the SDK's does.
    {
        constexpr uint32_t kDl = 0x80001800u;
        const auto record = [&](unsigned draws) {
            qilin::rt::Context dc;
            dc.lr = 0x80004000u;
            dc.r[3] = kDl, dc.r[4] = 32;
            gx::qilin_native_GXBeginDisplayList(dc);
            for (unsigned i = 0; i < draws; ++i) {  // (no attributes described: three bytes each)
                dc.r[3] = gx::kTriangleStrip, dc.r[4] = 0, dc.r[5] = 1;
                gx::qilin_native_GXBegin(dc);
            }
            gx::qilin_native_GXEndDisplayList(dc);
            return dc.r[3];
        };
        bool stopped = false;
        uint32_t fits = 0, overflowed = 1;
        try {
            fits = record(10), overflowed = record(11);
        } catch (const qilin::rt::Stop&) {
            stopped = true;
        }
        check(!stopped && fits == 32 && overflowed == 0, "a display list past its buffer gives 0 from GXEndDisplayList, one that fits its size");
        check(!gx::g_rec.on && !qilin::rt::g_native_guard, "recording ends with GXEndDisplayList after an overflow");
        // Recorded before the layout is set, as the Mii library does: the bytes go in as they are stored, whatever a
        // vertex holds at that time (here a position of 12 bytes, while the list has two or three indices each).
        const gx::State before = gx::state();
        gx::state().desc[gx::kPos] = gx::kDirect;
        gx::state().fmt[0][gx::kPos].cnt = 1, gx::state().fmt[0][gx::kPos].type = 4;
        stopped = false;
        uint32_t length = 0;
        try {
            qilin::rt::Context dc;
            dc.lr = 0x80004000u;
            dc.r[3] = kDl, dc.r[4] = 64;
            gx::qilin_native_GXBeginDisplayList(dc);
            for (uint32_t draw = 0; draw < 2; ++draw) {
                dc.r[3] = gx::kTriangleStrip, dc.r[4] = 0, dc.r[5] = 3;
                gx::qilin_native_GXBegin(dc);
                for (uint32_t i = 0; i < 3 * (2 + draw); ++i) qilin::rt::fifo_st8(0xCC008000u, 0x10 * (draw + 1) + i);
            }
            gx::qilin_native_GXEndDisplayList(dc);
            length = dc.r[3];
        } catch (const qilin::rt::Stop&) {
            stopped = true;
        }
        const uint8_t want[] = {gx::kTriangleStrip, 0, 3, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15,
                                gx::kTriangleStrip, 0, 3, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0, 0};
        bool same = true;
        for (uint32_t i = 0; i < sizeof want; ++i) same = same && qilin::rt::ld8(kDl + i) == want[i];
        check(!stopped && length == 32 && same, "a list recorded before its vertex layout is set holds the bytes as they were stored");
        gx::state() = before;
    }
    // Register loads in a display list (BP, CP, XF and indexed XF) set the state the SDK's setters
    // would have; before, the first of them stopped the game.
    {
        std::vector<uint8_t> dl;
        const auto u8 = [&](uint32_t v) { dl.push_back(static_cast<uint8_t>(v)); };
        const auto u32 = [&](uint32_t v) {
            for (int i = 3; i >= 0; --i) u8(v >> (8 * i));
        };
        const auto cp = [&](uint8_t reg, uint32_t v) { u8(0x08), u8(reg), u32(v); };
        const auto bp = [&](uint32_t reg, uint32_t v) { u8(0x61), u32(reg << 24 | (v & 0xFFFFFF)); };
        const auto f32 = [](float f) { uint32_t w; std::memcpy(&w, &f, 4); return w; };
        cp(0x50, 1u << 9 | 2u << 13);                     // position direct, colour 0 indexed (8 bits)
        cp(0x70, 1u | 4u << 1 | 1u << 9 | 3u << 10 | 1u << 31 | 1u << 13 | 5u << 14);  // XYZ F32, NBT3 S16, RGBA8
        cp(0xA2, 0x00001800u), cp(0xB2, 4);               // colour 0's array
        cp(0xAC, 0x00001C00u), cp(0xBC, 48);              // the position matrices' array
        u8(0x10), u32(1u << 16 | 0x1020), u32(f32(1.5f)), u32(f32(-2.0f));  // projection p0, p1
        u8(0x10), u32(0x1018), u32(3u | 30u << 6);       // matrix indices: position 3, texture 0 = GX_TEXMTX0
        u8(0x10), u32(0x103F), u32(2);                   // two texgens
        u8(0x10), u32(0x1040), u32(1u << 1 | 5u << 7);   // texgen 0: 3x4 from GX_TG_TEX0
        u8(0x10), u32(0x100E), u32(1u << 1 | 1u << 2 | 2u << 7 | 1u << 9 | 1u << 10);  // COLOR0: lit, light 0, clamp, spot
        u8(0x20), u32(1u << 16 | 11u << 12 | 0x000);     // 12 words from position-matrix element 1 to XF 0
        bp(0x00, 1u | 1u << 4 | 1u << 10 | 1u << 14);    // 1 texgen, 1 channel, 2 stages, the hardware's cull 1
        bp(0xC0, 10u | 8u << 4 | 15u << 8 | 15u << 12 | 1u << 19);  // stage 0 colour: d C0, c TEXC, clamp
        bp(0xC2, 3u << 16 | 1u << 18 | 2u << 20);        // stage 1 colour: compare (bias 3), sub, scale 2: op 13
        bp(0xFE, 0x00000F), bp(0xC0, 12);                // masked: only stage 0's d changes
        bp(0x28, 1u | 2u << 3 | 1u << 6 | 7u << 19);     // stage 0: map 1, coord 2, COLOR0A0; stage 1 off, zero
        bp(0xF3, 0x80u | 4u << 16 | 1u << 22);           // alpha compare: GREATER 0x80, OR
        bp(0x88, 7u | 3u << 10 | 1u << 20), bp(0x94, 0x00001A00u >> 5);  // map 0: 8 x 4 I8 at 0x1A00
        bp(0xE0, 0x11u | 0x22u << 12 | 1u << 23);        // konst 0: red 0x11, alpha 0x22
        bp(0x41, 1u | 1u << 3 | 1u << 4 | 5u << 5 | 4u << 8);  // blend SRCALPHA, INVSRCALPHA, updates on
        u8(0x90), u8(0x00), u8(0x01);                    // a triangle list of one vertex: 12 bytes + 1
        for (int i = 0; i < 13; ++i) u8(0);
        while (dl.size() & 31) u8(0);
        std::memset(memory.data() + 0x1000, 0, 0x1000);
        std::memcpy(memory.data() + 0x1000, dl.data(), dl.size());
        for (unsigned i = 0; i < 12; ++i) {  // element 1 of the matrix array: 1, 2, 3 ...
            const uint32_t w = f32(float(i + 1));
            for (unsigned b = 0; b < 4; ++b) memory[0x1C00 + 48 + 4 * i + b] = static_cast<uint8_t>(w >> (24 - 8 * b));
        }
        gx::State& st = gx::state();
        st = gx::State{};
        sink.draws = 0;
        const bool stopped = call_list(kList, static_cast<uint32_t>(dl.size()));
        check(!stopped && sink.draws == 1, "a display list with BP, CP and XF loads draws instead of stopping");
        check(st.desc[gx::kPos] == gx::kDirect && st.desc[gx::kClr0] == gx::kIndex8 && st.desc[gx::kNrm] == gx::kNone,
              "CP's vertex descriptor sets how attributes arrive");
        check(st.fmt[0][gx::kPos].cnt == 1 && st.fmt[0][gx::kPos].type == gx::kF32 && st.fmt[0][gx::kNrm].cnt == 2 &&
                  st.fmt[0][gx::kClr0].type == gx::kRgba8,
              "CP's vertex attribute format, NBT3 from its three-index bit");
        check(st.arrays[gx::kClr0].base == 0x80001800u && st.arrays[gx::kClr0].stride == 4, "CP's array base and stride");
        check(st.projection[0] == 1.5f && st.projection[1] == -2.0f, "XF's projection registers");
        check(st.current_mtx == 3 && st.texgen[0].mtx == 30, "XF's matrix index register");
        check(st.num_texgens == 1 && st.texgen[0].type == 0 && st.texgen[0].src == 4, "XF texgen registers (GenMode's count last)");
        check(st.chan[0].enable && st.chan[0].light_mask == 1 && st.chan[0].diff_fn == 2 && st.chan[0].attn_fn == 1,
              "XF's channel control");
        check(st.mtx[0] == 1.0f && st.mtx[11] == 12.0f, "an indexed XF load reads the matrix array's element");
        check(st.num_tev_stages == 2 && st.num_chans == 1 && st.cull == 2, "BP's gen mode (the hardware's cull mode swapped back)");
        check(st.tev[0].color_in[3] == 12 && st.tev[0].color_in[2] == 8 && st.tev[0].color_in[0] == 15 && st.tev[0].color_clamp,
              "BP's colour combiner, a masked write changing only its field");
        check(st.tev[1].color_op == 13 && st.tev[1].color_bias == 0, "a compare op from bias 3");
        check(st.tev[0].map == 1 && st.tev[0].coord == 2 && !st.tev[0].tex_disabled && st.tev[0].channel == 4 &&
                  st.tev[1].tex_disabled && st.tev[1].channel == 6,
              "BP's TEV order, raster channels as the API names them");
        check(st.alpha_comp0 == 4 && st.alpha_ref0 == 0x80 && st.alpha_op == 1, "BP's alpha compare");
        check(st.tex[0].loaded && st.tex[0].width == 8 && st.tex[0].height == 4 && st.tex[0].format == gx::kTexI8 &&
                  st.tex[0].image == 0x80001A00u,
              "BP's texture image registers");
        check(st.kcolor[0].r == 0x11 && st.kcolor[0].a == 0x22 && st.tev_color[0].r == 0, "BP's konst colour (bit 23), not the register");
        check(st.blend_type == 1 && st.blend_src == 4 && st.blend_dst == 5, "BP's blend mode");
        // A register that isn't followed (BP 0x45, the draw-done token) is passed over (it stopped the game), what comes after
        // it isn't.
        dl.clear();
        bp(0x45, 2), bp(0xF3, 0x40u | 4u << 16);
        while (dl.size() & 31) u8(0);
        std::memcpy(memory.data() + 0x1000, dl.data(), dl.size());
        check(!call_list(kList, 32) && st.alpha_ref0 == 0x40, "a register that isn't followed is passed over, the next one loaded");
        // Neither is an indexed load from outside memory: the matrix stays as it is.
        st.arrays[gx::kPosMtxArray].base = 0x80000000u + 0x02000000u, st.arrays[gx::kPosMtxArray].stride = 48, st.mtx[0] = 7;
        dl.clear();
        u8(0x20), u32(1u << 16 | 11u << 12 | 0x000), bp(0xF3, 0x30u | 4u << 16);
        while (dl.size() & 31) u8(0);
        std::memcpy(memory.data() + 0x1000, dl.data(), dl.size());
        check(!call_list(kList, 32) && st.mtx[0] == 7 && st.alpha_ref0 == 0x30, "a matrix from outside memory isn't loaded, and the list goes on");
        // A register load cut short by the list's end is dropped without reading past it.
        dl.clear();
        for (int i = 0; i < 29; ++i) u8(0);
        u8(0x61), u8(0x40), u8(0x00);
        std::memcpy(memory.data() + 0x1000, dl.data(), dl.size());
        check(!call_list(kList, 32), "a BP load in the list's last bytes is dropped");
        st = gx::State{};

        // CP loads through the command processor's address aliases write the register they alias
        // (the low bits it doesn't decode); each stopped the list as an undecoded register.
        check(gx::load_cp(st, 0x3C, 5u | 7u << 6) && st.current_mtx == 5 && st.texgen[0].mtx == 7, "CP 0x3C writes matrix index A (0x30)");
        check(gx::load_cp(st, 0x47, 9u) && st.texgen[4].mtx == 9, "CP 0x47 writes matrix index B (0x40)");
        check(gx::load_cp(st, 0x58, 1u << 9 | 2u << 13) && st.desc[gx::kPos] == gx::kDirect && st.desc[gx::kClr0] == gx::kIndex8,
              "CP 0x58 writes the vertex descriptor's low word (0x50)");
        check(gx::load_cp(st, 0x6F, 3u << 2) && st.desc[gx::kTex0 + 1] == gx::kIndex16, "CP 0x6F writes its high word (0x60)");
        check(gx::load_cp(st, 0x7B, 1u | 4u << 1) && st.fmt[3][gx::kPos].cnt == 1 && st.fmt[3][gx::kPos].type == gx::kF32,
              "CP 0x7B writes vertex format 3's first word (0x73)");
        check(gx::load_cp(st, 0x8F, 1u | 3u << 1) && st.fmt[7][gx::kTex0 + 1].cnt == 1 && st.fmt[7][gx::kTex0 + 1].type == gx::kS16,
              "CP 0x8F writes format 7's second word (0x87)");
        check(gx::load_cp(st, 0x9C, 9u) && st.fmt[4][gx::kTex0 + 4].frac == 9, "CP 0x9C writes format 4's third word (0x94)");
        check(!gx::load_cp(st, 0x20, 0) && !gx::load_cp(st, 0xC0, 0), "registers outside the decoded ranges still aren't taken");
        // In a list: the descriptor and format set through aliases size the draw that follows.
        dl.clear();
        cp(0x5C, 1u << 9);           // position direct, through 0x5C
        cp(0x78, 1u | 4u << 1);      // format 0: XYZ F32, through 0x78
        u8(0x90), u8(0x00), u8(0x01);  // a triangle list of one vertex: 12 bytes
        for (int i = 0; i < 12; ++i) u8(0);
        while (dl.size() & 31) u8(0);
        std::memset(memory.data() + 0x1000, 0, 0x1000);
        std::memcpy(memory.data() + 0x1000, dl.data(), dl.size());
        st = gx::State{};
        sink.draws = 0;
        check(!call_list(kList, static_cast<uint32_t>(dl.size())) && sink.draws == 1 && gx::vertex_size(st, 0) == 12,
              "a list setting its vertex format through CP aliases draws with that format");
        st = gx::State{};
    }
    // A display list recorded with state calls in it: each call becomes the register loads the
    // SDK's setters write (they stopped the game), the state outside the list stays as it was, and
    // the list, called, sets what they set.
    {
        namespace rt = qilin::rt;
        const auto put32 = [&](uint32_t a, uint32_t v) { rt::poke32(a, v); };
        const auto f32 = [](float f) { uint32_t w; std::memcpy(&w, &f, 4); return w; };
        const auto via = [&](const char* name, rt::Context& c) {
            const rt::NativeEntry e{0x80000000u, name, "gx"};
            const rt::Fn fn = rt::registered_native(name);
            if (rt::g_native_guard) rt::g_native_guard(c, e, fn);
            else fn(c);
        };
        const auto call = [&](const char* name, std::initializer_list<uint32_t> r, std::initializer_list<double> f = {}) {
            rt::Context c;
            c.lr = 0x80004000u, c.r[1] = 0x80001F00u;
            unsigned i = 3;
            for (const uint32_t v : r) c.r[i++] = v;
            i = 1;
            for (const double v : f) c.f[i++] = v;
            via(name, c);
            return c.r[3];
        };
        std::memset(memory.data() + 0x1000, 0, 0x1000);
        constexpr uint32_t kDl = 0x80001000u, kMtx = 0x80001E00u, kTlutObj = 0x80001C00u, kTexObj = 0x80001C20u,
                           kColor = 0x80001C40u;
        for (unsigned i = 0; i < 12; ++i) put32(kMtx + 4 * i, f32(float(i) + 0.5f));
        put32(kTlutObj, 1u << 10), put32(kTlutObj + 4, 0x00001A00u >> 5), rt::poke16(kTlutObj + 8, 16);  // RGB565, 16 entries
        put32(kTexObj, 1u | 1u << 2), put32(kTexObj + 4, 0), put32(kTexObj + 8, 7u | 7u << 10), put32(kTexObj + 12, 0x00001800u >> 5);
        put32(kTexObj + 20, gx::kTexC4), put32(kTexObj + 24, 3);  // an 8 x 8 C4 texture with TLUT 3
        put32(kColor, 0x11223344u);
        for (unsigned i = 0; i < 32; ++i) memory[0x1A00 + i] = static_cast<uint8_t>(i);
        gx::State& st = gx::state();
        st = gx::State{};
        st.num_tev_stages = 1;
        Presenting copies;
        gx::set_sink(&copies);
        call("GXBeginDisplayList", {kDl, 0x800});
        call("GXSetTevColorIn", {0, 2, 8, 10, 15});
        call("GXSetTevColorOp", {0, 1, 1, 3, 1, 2});
        call("GXSetTevAlphaOp", {1, 13, 0, 0, 0, 1});  // a compare op
        call("GXSetNumTevStages", {2});
        call("GXSetTevOrder", {1, 0, 1, 4});
        call("GXSetTevKColor", {1, kColor});
        call("GXSetBlendMode", {1, 4, 5, 0});
        call("GXSetZMode", {1, 3, 0});
        call("GXSetFog", {2, kColor}, {10.0, 100.0, 1.0, 1000.0});
        call("GXLoadPosMtxImm", {kMtx, 3});
        call("GXSetCurrentMtx", {3});
        call("GXSetChanCtrl", {4, 1, 0, 1, 1, 2, 1});
        call("GXSetTexCoordGen2", {0, 1, 4, 30, 0, 125});
        call("GXSetViewport", {}, {10.0, 20.0, 600.0, 400.0, 0.0, 1.0});
        call("GXSetScissor", {8, 16, 320, 240});
        call("GXSetArray", {gx::kClr0, 0x80001800u, 4});
        call("GXSetVtxAttrFmt", {0, gx::kClr0, 1, gx::kRgba8, 0});
        call("GXLoadTlut", {kTlutObj, 3});
        call("GXLoadTexObj", {kTexObj, 1});
        call("GXSetCopyClear", {kColor, 0x123456});
        call("GXSetTexCopySrc", {0, 0, 64, 32});
        call("GXSetTexCopyDst", {32, 16, gx::kTexRgb565, 1});
        call("GXCopyTex", {0x80001900u, 0});
        call("GXSetDispCopySrc", {0, 0, 640, 456});
        call("GXSetDispCopyDst", {640, 456});
        call("GXSetDispCopyYScale", {}, {528.0 / 456.0});
        call("GXCopyDisp", {0x80001980u, 1});
        call("GXBegin", {gx::kTriangleStrip, 0, 1});
        const uint32_t bytes = call("GXEndDisplayList", {});
        check(bytes > 0 && bytes % 32 == 0 && !gx::g_rec.on && !rt::g_native_guard, "a list recorded with state calls ends at a 32-byte size");
        check(st.tev[0].color_in[1] == 15 && st.blend_type == 0 && st.num_tev_stages == 1 && st.mtx[12] == 0.0f && !st.tex[1].loaded &&
                  !st.tlut[3].loaded && copies.log.empty(),
              "what a list's calls set stays out of the state until it is called, and its copy isn't made yet");
        sink.draws = 0;
        gx::set_sink(&copies);
        rt::Context lc;
        lc.r[3] = kDl, lc.r[4] = bytes, lc.lr = 0x80004000u;
        bool stopped = false;
        try {
            gx::qilin_native_GXCallDisplayList(lc);
        } catch (const rt::Stop&) {
            stopped = true;
        }
        check(!stopped, "a list recorded with state calls is called without stopping");
        const gx::TevStage& t0 = st.tev[0];
        check(t0.color_in[0] == 2 && t0.color_in[1] == 8 && t0.color_in[2] == 10 && t0.color_in[3] == 15 && t0.color_op == 1 &&
                  t0.color_bias == 1 && t0.color_scale == 3 && t0.color_clamp && t0.color_out == 2,
              "recorded: GXSetTevColorIn and GXSetTevColorOp, as BP's combiner word");
        check(st.tev[1].alpha_op == 13 && st.tev[1].alpha_out == 1 && st.num_tev_stages == 2 && st.tev[1].map == 1 &&
                  st.tev[1].coord == 0 && st.tev[1].channel == 4 && !st.tev[1].tex_disabled,
              "recorded: a compare op, the stage count and the TEV order");
        check(st.kcolor[1].r == 0x11 && st.kcolor[1].g == 0x22 && st.kcolor[1].b == 0x33 && st.kcolor[1].a == 0x44, "recorded: a konst colour");
        check(st.blend_type == 1 && st.blend_src == 4 && st.blend_dst == 5 && st.z_enable && st.z_func == 3 && !st.z_update,
              "recorded: the blend and depth modes");
        const std::array<float, 3> abc = gx::fog_constants(st);
        const auto near_to = [](float a, float b) { return std::fabs(a - b) <= 1e-3f * std::fabs(b); };
        check(st.fog_type == 2 && near_to(abc[0], 1000.0f / (999.0f * 90.0f)) && near_to(abc[1], 1000.0f / 999.0f) && near_to(abc[2], 10.0f / 90.0f) &&
                  st.fog_color.r == 0x11 && st.fog_color.b == 0x33,
              "recorded: GXSetFog's registers (A, B, C, the type, the colour)");
        {
            // The type is the registers' (C's function and projection bits): an orthographic type with
            // function 0 is no fog, as the hardware reads it; the orthographic types keep their own.
            const gx::State fog_kept = st;
            call("GXSetFog", {8, kColor}, {10.0, 100.0, 1.0, 1000.0});
            const bool none = st.fog_type == 0 && ((st.fog_regs[3] >> 20) & 1) != 0;
            call("GXSetFog", {12, kColor}, {10.0, 100.0, 1.0, 1000.0});
            check(none && st.fog_type == 12 && ((st.fog_regs[3] >> 21) & 7) == 4, "GXSetFog: type 8 is no fog, type 12 orthographic exponential");
            st = fog_kept;
        }
        check(st.mtx[12] == 0.5f && st.mtx[23] == 11.5f && st.current_mtx == 3, "recorded: a position matrix into XF and the matrix index");
        check(st.chan[0].enable && st.chan[0].mat_src == 1 && st.chan[0].light_mask == 1 && st.chan[0].diff_fn == 2 && st.chan[0].attn_fn == 1 &&
                  st.chan[2].enable,
              "recorded: a channel control, colour and alpha");
        check(st.texgen[0].type == 1 && st.texgen[0].src == 4 && st.texgen[0].mtx == 30 && st.texgen[0].pt_mtx == 125, "recorded: a texgen");
        check(near_to(st.viewport[2], 600.0f) && near_to(st.viewport[3], 400.0f) && near_to(st.viewport[0], 10.0f) && st.scissor[0] == 8 &&
                  st.scissor[1] == 16 && st.scissor[2] == 320 && st.scissor[3] == 240,
              "recorded: the viewport and the scissor");
        check(st.arrays[gx::kClr0].base == 0x80001800u && st.arrays[gx::kClr0].stride == 4 && st.fmt[0][gx::kClr0].cnt == 1 &&
                  st.fmt[0][gx::kClr0].type == gx::kRgba8,
              "recorded: an array and a vertex format, as CP's");
        check(st.tex[1].loaded && st.tex[1].width == 8 && st.tex[1].format == gx::kTexC4 && st.tex[1].image == 0x80001800u && st.tex[1].tlut == 3,
              "recorded: GXLoadTexObj, with its TLUT register");
        check(st.tlut[3].loaded && st.tlut[3].data == 0x80001A00u && st.tlut[3].format == 1 && st.tlut[3].entries == 256 && st.tlut[3].bytes &&
                  st.tlut[3].bytes[5] == 5,
              "recorded: GXLoadTlut into TMEM's region for its name, copied at the call");
        check(st.clear_color.r == 0x11 && st.clear_color.a == 0x44 && st.clear_z == 0x123456, "recorded: GXSetCopyClear's registers");
        check(copies.log == "tc", "recorded: GXCopyTex and GXCopyDisp made when the list is called");
        check(st.disp_yscale == 221 && gx::display_copy_lines(456, 221) == 528,
              "recorded: GXSetDispCopyYScale's register");
        // A call whose effect a list can't carry stops, naming it.
        call("GXBeginDisplayList", {kDl, 0x800});
        bool refused = false;
        try {
            call("GXSetTexCoordScaleManually", {0, 1, 16, 16});
        } catch (const rt::Stop&) {
            refused = true;
        }
        call("GXEndDisplayList", {});
        check(refused && !st.tex_scale_manual[0], "a manual coordinate scale while recording stops, and the state comes back at the list's end");
        gx::set_sink(&sink);
        st = gx::State{};
    }
    // GXSetVtxDesc: GX_VA_NRM and GX_VA_NBT share the normal field with a flag each (the SDK's).
    {
        const auto desc = [](uint32_t attr, uint32_t type) {
            qilin::rt::Context dc;
            dc.r[3] = attr, dc.r[4] = type;
            qilin::rt::registered_native("GXSetVtxDesc")(dc);
        };
        qilin::rt::Context dc;
        qilin::rt::registered_native("GXClearVtxDesc")(dc);
        gx::State& st = gx::state();
        desc(gx::kNrm, gx::kDirect), desc(gx::kNbt, gx::kNone);
        check(st.desc[gx::kNrm] == gx::kDirect, "GX_VA_NBT set to GX_NONE keeps a normal GX_VA_NRM set");
        desc(gx::kNbt, gx::kIndex8), desc(gx::kNrm, gx::kNone);
        check(st.desc[gx::kNrm] == gx::kIndex8, "GX_VA_NRM set to GX_NONE keeps the GX_VA_NBT normal");
        desc(gx::kNbt, gx::kNone);
        check(st.desc[gx::kNrm] == gx::kNone, "both off: no normal");
        qilin::rt::registered_native("GXClearVtxDesc")(dc);
    }
    // VIGetTvFormat answers the mode VIConfigure set (the debugger's formats as NTSC and PAL).
    {
        const auto format_after = [&](uint32_t tv_mode) {
            std::memset(memory.data() + 0x1800, 0, 32);
            for (unsigned b = 0; b < 4; ++b) memory[0x1800 + b] = static_cast<uint8_t>(tv_mode >> (24 - 8 * b));
            qilin::rt::Context vc;
            vc.r[3] = 0x80001800u;
            qilin_native_VIConfigure(vc);
            qilin_native_VIGetTvFormat(vc);
            return vc.r[3];
        };
        check(format_after(4) == 1 && format_after(20) == 5 && format_after(8) == 2 && format_after(12) == 0 &&
                  format_after(16) == 1 && format_after(1) == 0,
              "VIGetTvFormat follows VIConfigure's mode: PAL, EuRGB60, MPAL, the debugger's as NTSC and PAL, NTSC");
        // VISetTimeToDimming answers the setting before and counts the time in the format's fields.
        const auto dim = [](uint32_t time) {
            qilin::rt::Context vc;
            vc.r[3] = time;
            qilin_native_VISetTimeToDimming(vc);
            return std::pair{vc.r[3], vi.dim_after};
        };
        format_after(4);  // PAL: 50 fields a second
        const auto pal10 = dim(1);
        format_after(0);  // NTSC: 60
        const auto ntsc15 = dim(2), ntsc5 = dim(0);
        format_after(20);  // EuRGB60: 60
        const auto eu10 = dim(1);
        qilin::rt::Context rc;
        qilin_native_VIResetDimmingCount(rc);
        check(pal10 == std::pair{0u, 30000u} && ntsc15 == std::pair{1u, 54000u} && ntsc5 == std::pair{2u, 18000u} &&
                  eu10 == std::pair{0u, 36000u} && rc.r[3] == 1,
              "VISetTimeToDimming returns the setting before; 5, 10 or 15 minutes of fields at 50 Hz on PAL, 60 Hz otherwise");
    }
    // gx.frag's variant with the depth test before the shader (GXSetZCompLoc(GX_TRUE)).
    {
        const uint32_t module[] = {0x07230203u, 0x00010600u, 0, 20, 0,
                                   4u << 16 | 15u, 4, 4, 0x6E69616Du,  // OpEntryPoint Fragment %4 "main"
                                   3u << 16 | 16u, 4, 7,               // OpExecutionMode %4 OriginUpperLeft
                                   2u << 16 | 17u, 1};                 // OpCapability Shader
        const std::vector<uint32_t> early = gx::spirv_with_early_fragment_tests(module, std::size(module));
        const std::vector<uint32_t> want = {0x07230203u, 0x00010600u, 0, 20, 0, 4u << 16 | 15u, 4, 4, 0x6E69616Du, 3u << 16 | 16u, 4, 7,
                                            3u << 16 | 16u, 4, 9, 2u << 16 | 17u, 1};
        check(early == want, "EarlyFragmentTests goes right after the module's execution mode");
        check(gx::spirv_with_early_fragment_tests(module, 9).empty(), "a module without an execution mode gives no variant");
    }

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
