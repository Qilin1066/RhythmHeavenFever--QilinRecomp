// GXCallDisplayList (gx_fifo.cpp) on lists in synthetic guest memory: no game, no renderer
// (the headless sink is replaced by one that notes the draws it is given).
#include "../runtime/gx_fifo.cpp"
// VIFlush (vi.cpp): the frame is shown there, not at GXCopyDisp (#9).
#include "../runtime/vi.cpp"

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
    void show_display() override { log += 's'; }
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
        check(presenting.log == "ctccs" && vi.pending_fb == 0x81000000u && vi.flushed, "VIFlush shows the frame once, after its copies");
        gx::set_sink(&sink);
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

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
