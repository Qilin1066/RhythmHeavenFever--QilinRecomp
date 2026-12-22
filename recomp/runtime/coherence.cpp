// Write generations per 4 KB page of MEM1 and MEM2 (coherence.hpp).
// Runtime code: no std::format.
#include "coherence.hpp"

#include <algorithm>
#include <vector>

#include "guest.hpp"

namespace qilin::rt {

namespace {

constexpr uint32_t kPageShift = 12;
constexpr uint32_t kMem1Size = 24u << 20, kMem2Base = 0x10000000u, kMem2Size = 64u << 20;

uint64_t g_generation = 0;
std::vector<uint64_t> g_mem1(kMem1Size >> kPageShift), g_mem2(kMem2Size >> kPageShift);

// The pages [first, last] of the part of a physical range in MEM1 or in MEM2 (`which`: 0, 1);
// false if none of it is there. A range running past either's end is clipped, not dropped: a
// flush from inside MEM1 to beyond its end (a whole arena's) marked nothing, and the textures in
// the part that is memory kept their stale decodes.
bool pages(int which, uint32_t addr, uint32_t length, std::vector<uint64_t>*& v, uint32_t& first, uint32_t& last) {
    if (length == 0) return false;
    const uint64_t phys = addr & 0x1FFFFFFFu, end = phys + length;  // [phys, end)
    const uint64_t base = which == 0 ? 0 : kMem2Base, size = which == 0 ? kMem1Size : kMem2Size;
    const uint64_t from = std::max(phys, base), to = std::min(end, base + size);
    if (from >= to) return false;
    v = which == 0 ? &g_mem1 : &g_mem2;
    first = static_cast<uint32_t>((from - base) >> kPageShift), last = static_cast<uint32_t>((to - 1 - base) >> kPageShift);
    return true;
}

}  // namespace

void note_guest_write(uint32_t addr, uint32_t length) {
    bool counted = false;
    for (int which = 0; which < 2; ++which) {
        std::vector<uint64_t>* v;
        uint32_t first, last;
        if (!pages(which, addr, length, v, first, last)) continue;
        if (!counted) ++g_generation, counted = true;
        std::fill(v->begin() + first, v->begin() + last + 1, g_generation);
    }
}

uint64_t write_generation() { return g_generation; }

uint64_t newest_write(uint32_t addr, uint32_t length) {
    uint64_t newest = 0;
    for (int which = 0; which < 2; ++which) {
        std::vector<uint64_t>* v;
        uint32_t first, last;
        if (pages(which, addr, length, v, first, last)) newest = std::max(newest, *std::max_element(v->begin() + first, v->begin() + last + 1));
    }
    return newest;
}

// Lifted dcbf and dcbst (guest.hpp): a cache line (32 bytes) written back.
void cache_store(uint32_t ea) { note_guest_write(ea & ~31u, 32); }

}  // namespace qilin::rt
