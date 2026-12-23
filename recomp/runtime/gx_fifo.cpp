// GX's command stream: draws. GXBegin (native) opens one; lifted code then
// writes its vertices to the write-gather pipe (rt::fifo_st8/16/32, from the
// stores the lifter found there), and the draw is complete when its vertex
// count has arrived. Display lists (GXCallDisplayList) carry the same draw
// commands in guest memory. Any other command, or data outside a draw,
// stops: nothing in the game needs one yet, and guessing would draw wrong
// without a word. Runtime code: no std::format.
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

// GXCallDisplayList(list, bytes): its draw commands; NOPs and vertex-cache
// invalidations do nothing here.
QILIN_NATIVE(GXCallDisplayList) {
    const uint32_t list = c.r[3], bytes = c.r[4];
    require_guest_range(list, bytes, c.lr - 4, "GXCallDisplayList's list");
    for (uint32_t p = list; p < list + bytes;) {
        const uint8_t cmd = peek8(p++);
        if (cmd == 0x00 || cmd == 0x48) continue;  // NOP, invalidate the vertex cache
        if (!is_draw(cmd)) {
            std::fprintf(stderr, "qilin_run: GX: display list %08X has command %02X at +%u (only draws are decoded yet)\n",
                         list, cmd, p - 1 - list);
            throw Stop{Stop::Unsupported, c.lr - 4, cmd};
        }
        if (p + 2 > list + bytes) {  // the vertex count isn't in the list: no byte past it is read
            std::fprintf(stderr, "qilin_run: GX: display list %08X ends inside a draw\n", list);
            throw Stop{Stop::Unsupported, c.lr - 4, list};
        }
        const uint16_t count = peek16(p);
        p += 2;
        begin(cmd & 0xF8, cmd & 7, count, c.lr - 4);
        if (!g_stream.open) continue;
        if (p + g_stream.expected > list + bytes) {
            std::fprintf(stderr, "qilin_run: GX: display list %08X ends inside a draw\n", list);
            throw Stop{Stop::Unsupported, c.lr - 4, list};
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
