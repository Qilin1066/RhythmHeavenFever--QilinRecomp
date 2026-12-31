// The write-gather pipe's store forms (guest.hpp's fifo_st16r/32r/64 and gx_fifo.cpp's append):
// the bytes a lifted sthbrx, stwbrx, stfd, stmw or stswi puts on the pipe, in synthetic guest
// memory with a headless sink that keeps the draw's bytes. No game, no renderer.
#include "../runtime/gx_fifo.cpp"
#include "../runtime/vi.cpp"

#include <cstdio>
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
namespace rt = qilin::rt;

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

struct Keeping : gx::Sink {
    std::vector<uint8_t> bytes;
    unsigned draws = 0, waits = 0;
    bool waited_first = true;  // before_draw came before each draw
    void draw(const gx::State&, const gx::Draw& d) override { ++draws, bytes = d.vertices, waited_first &= waits >= draws; }
    void before_draw() override { ++waits; }
    void copy_display(const gx::State&, uint32_t, bool) override {}
    void copy_texture(const gx::State&, uint32_t, bool) override {}
};

void begin(uint16_t count) {
    rt::Context c;
    c.r[3] = gx::kQuads, c.r[4] = 0, c.r[5] = count, c.lr = 0x80004000u;
    gx::qilin_native_GXBegin(c);
}

bool stops(void (*store)()) {
    try {
        store();
    } catch (const rt::Stop& s) {
        return s.kind == rt::Stop::Memory;
    }
    return false;
}
}  // namespace

int main() {
    std::vector<uint8_t> memory(0x2000, 0);
    rt::g_mem = memory.data() - 0x80000000u;
    Keeping sink;
    gx::set_sink(&sink);
    // A vertex of one direct f32 position, three components: 12 bytes.
    gx::State& st = gx::state();
    st.desc[gx::kPos] = gx::kDirect;
    st.fmt[0][gx::kPos].cnt = 1;
    st.fmt[0][gx::kPos].type = gx::kF32;

    // Two vertices, 24 bytes, from every store form the lifter puts on the pipe.
    begin(2);
    rt::fifo_st32r(0xCC008000u, 0x11223344u);          // stwbrx: 44 33 22 11
    rt::fifo_st16r(0xCC008000u, 0xAABBu);              // sthbrx: BB AA
    rt::fifo_st64(0xCC008008u, 0x0102030405060708ull);  // stfd: 01 .. 08, high word first
    rt::fifo_st8(0xCC008010u, 0xC1u);                  // stswi's bytes, at offsets in the block
    rt::fifo_st8(0xCC008011u, 0xC2u);
    rt::fifo_st32(0xCC008014u, 0xD1D2D3D4u);           // stmw's words
    rt::fifo_st32(0xCC00801Cu, 0xE1E2E3E4u);           // the block's last word
    const std::vector<uint8_t> want = {0x44, 0x33, 0x22, 0x11, 0xBB, 0xAA, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
                                       0x07, 0x08, 0xC1, 0xC2, 0xD1, 0xD2, 0xD3, 0xD4, 0xE1, 0xE2, 0xE3, 0xE4};
    check(sink.draws == 1 && sink.bytes == want,
          "byte-reversed, double, byte and word stores reach the draw in program order, as the pipe gathers them");
    // The renderer waits for its frame at GXBegin, a call, where the game's interrupts can be taken: at the
    // last vertex's store they can't, and the sound stood still for the wait (#13).
    check(sink.waits == 1 && sink.waited_first, "the renderer may wait at GXBegin, before the draw's vertices");

    // A store past the gather block isn't the pipe's: it stops, naming the address.
    begin(2);
    check(stops([] { rt::fifo_st32(0xCC008020u, 0); }), "a pipe store past the 32-byte block stops");
    check(stops([] { rt::fifo_st32(0xCC007FFCu, 0); }), "a pipe store below the block stops");
    check(!stops([] { rt::fifo_st32(0xCC008004u, 0); }), "a pipe store inside the block is taken");

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
