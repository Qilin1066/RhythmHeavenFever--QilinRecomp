// GXCallDisplayList (gx_fifo.cpp) on lists in synthetic guest memory: no game, no renderer
// (the headless sink is replaced by one that notes the draws it is given).
#include "../runtime/gx_fifo.cpp"
// VIFlush (vi.cpp): the frame is shown there, not at GXCopyDisp (#9).
#include "../runtime/vi.cpp"
// The renderer's SPIR-V variant (gx_vulkan.hpp: no Vulkan needed).
#include "../runtime/gx_vulkan.hpp"

#include <cstdio>
#include <cstring>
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
    void copy_texture(const gx::State&, uint32_t, bool) override {}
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
    // That draw isn't in the list: it stops, and no draw with a count from past the list is made.
    sink.draws = 0;
    std::memset(list, 0, 64);
    list[31] = 0x98;
    check(call_list(kList, 32) && sink.draws == 0, "a draw command in the list's last byte stops, reading nothing past it");
    // The same with one byte of its count in the list.
    list[31] = 0x00, list[29] = 0x98;
    check(call_list(kList, 31) && sink.draws == 0, "a draw command with half its count in the list stops");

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
