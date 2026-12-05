// Native paths for the RVL SDK's memory and string routines. The lifter
// selects these only after matching the original instructions.
#pragma once

#include <algorithm>

#include "guest.hpp"

namespace qilin::rt {
namespace native_memory_detail {

inline uint32_t cached_remaining(uint32_t address) {
    const uint32_t mem1 = address - 0x80000000u, mem2 = address - 0x90000000u;
    const uint32_t size = mem1 < 0x01800000u ? 0x01800000u - mem1 : mem2 < 0x04000000u ? 0x04000000u - mem2 : 0;
#ifdef QILIN_CHECKED_MEMORY
    for (unsigned i = 0; i < g_region_count; ++i) {
        if (address >= g_regions[i].lo && address < g_regions[i].hi)
            return std::min(size, g_regions[i].hi - address);
    }
    return 0;
#else
    return size;
#endif
}

constexpr uint32_t kMaxBytes = 256 * 1024;

inline bool ram_pair(uint32_t a, uint32_t b, uint32_t size) {
    return size <= kMaxBytes && size <= cached_remaining(a) && size <= cached_remaining(b);
}

inline uint32_t until_poll() { return 1024 - (g_poll_tick & 1023u); }

inline bool account(uint32_t checks) {
    // Lifted code checks the timer before each backward branch, even on the
    // final iteration. If this call would deliver an
    // interrupt or poll a timer, execute its original body to keep that point.
    if (checks >= until_poll() || g_irq_pending.load(std::memory_order_relaxed)) return false;
    g_poll_tick += checks;
    return true;
}

inline uint32_t first_difference(const uint8_t* a, const uint8_t* b, uint32_t size) {
    if (*a != *b) return 0;
    if (std::memcmp(a, b, size) == 0) return size;
    uint32_t lo = 1, hi = size;
    while (hi - lo > 16) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (std::memcmp(a + lo, b + lo, mid - lo) == 0) lo = mid;
        else hi = mid;
    }
    return static_cast<uint32_t>(std::mismatch(a + lo, a + hi, b + lo).first - a);
}

}  // namespace native_memory_detail

inline bool try_native_memcpy(Context& c) {
    using namespace native_memory_detail;
    const uint32_t dst = c.r[3], src = c.r[4], size = c.r[5];
    if (size < 128 || dst == src || !ram_pair(dst, src, size)) return false;

    const bool reverse = src < dst;
    const uint32_t dst_align = (dst + (reverse ? size : 0)) & 7u;
    const uint32_t src_align = (src + (reverse ? size : 0)) & 7u;
    const uint32_t mismatch = dst_align ^ src_align;
    const uint32_t peel = reverse ? dst_align : (8u - dst_align) & 7u;
    const uint32_t remaining = size - peel;
    const uint32_t tail = remaining & 31u;
    if (!account(mismatch ? size : peel + remaining / 32 + tail)) return false;

    uint32_t condition = mismatch;
    c.r[10] = dst_align;
    c.r[11] = mismatch;
    if (mismatch) {
        c.r[6] = 128;
        if (reverse) {
            c.r[4] = src;
            c.r[12] = dst;
            c.r[9] = g_mem[src];
        } else {
            c.r[7] = src + size - 1;
            c.r[8] = dst + size - 1;
            c.r[9] = g_mem[src + size - 1];
        }
    } else {
        const uint32_t last_block = reverse ? src + tail : src + size - tail - 32;
        for (unsigned i = 0; i < 4; ++i) {
            const uint32_t address = last_block + 8 * (reverse ? 3 - i : i);
            uint64_t bits;
            std::memcpy(&bits, g_mem + address, sizeof bits);
            c.f[1 + i] = std::bit_cast<double>(std::byteswap(bits));
        }
        c.r[5] = remaining;
        c.r[6] = tail;
        c.r[9] = 0;
        if (tail) c.r[9] = g_mem[reverse ? src : src + size - 1];
        else if (peel) c.r[9] = g_mem[reverse ? src + size - peel : src + peel - 1];
        if (reverse) {
            c.r[4] = src;
            c.r[12] = dst;
        } else {
            c.r[4] = src + size - (tail != 0);
            c.r[8] = dst + size - (tail != 0);
        }
        condition = tail;
    }
    c.ctr = 0;
    c.cr = set_cr0(c.cr, condition, c.xer);
    c.cr = set_crf(c.cr, 1, cmpu(src, dst, c.xer));
    c.cr = set_crf(c.cr, 5, cmpu(size, 128, c.xer));
    c.ret = c.lr;
    std::memmove(g_mem + dst, g_mem + src, size);
    return true;
}

inline bool try_native_fill_mem(Context& c) {
    using namespace native_memory_detail;
    const uint32_t dst = c.r[3], size = c.r[5];
    if (size < 32 || size > kMaxBytes || size > cached_remaining(dst)) return false;
    const uint32_t peel = (0u - dst) & 3u;
    const uint32_t len = size - peel;
    if (!account(peel + len / 32 + ((len / 4) & 7u) + (len & 3u))) return false;

    const uint32_t value = c.r[4] & 0xFFu;
    const uint32_t end = dst + size;
    c.r[0] = 0;
    c.r[3] = (end & ~3u) - 4;
    if (value != 0) c.r[4] = value * 0x101u;
    c.r[5] = 0;
    c.r[6] = end - 1;
    c.r[7] = value * 0x01010101u;
    c.cr = set_cr0(c.cr, 0, c.xer);
    c.xer = set_ca(c.xer, 1);
    c.ret = c.lr;
    std::memset(g_mem + dst, static_cast<int>(value), size);
    return true;
}

inline bool try_native_strlen(Context& c) {
    using namespace native_memory_detail;
    const uint32_t address = c.r[3];
    const uint32_t size = std::min(cached_remaining(address), until_poll());
    if (size == 0) return false;
    const uint8_t* const start = g_mem + address;
    const auto* end = static_cast<const uint8_t*>(std::memchr(start, 0, size));
    if (!end || !account(static_cast<uint32_t>(end - start) + 1)) return false;

    c.r[0] = 0;
    c.r[3] = static_cast<uint32_t>(end - start);
    c.r[4] = address + c.r[3];
    c.cr = set_cr0(c.cr, 0, c.xer);
    c.ret = c.lr;
    return true;
}

inline bool try_native_memcmp(Context& c) {
    using namespace native_memory_detail;
    const uint32_t lhs = c.r[3], rhs = c.r[4], size = c.r[5];
    if (size == 0 || !ram_pair(lhs, rhs, size)) return false;
    const uint8_t* const a = g_mem + lhs;
    const uint8_t* const b = g_mem + rhs;
    const uint32_t max_scan = std::min(size, until_poll());
    const uint32_t diff = first_difference(a, b, max_scan);
    if (diff == max_scan && max_scan != size) return false;
    const bool equal = diff == size;
    const uint32_t last = equal ? size - 1 : diff;
    if (!account(equal ? size + 1 : last + 1)) return false;

    c.r[0] = b[last];
    c.r[3] = 0;
    if (!equal) c.r[3] = a[last] < b[last] ? UINT32_MAX : 1;
    c.r[4] = equal ? 0 : a[last];
    c.r[6] = lhs + last;
    c.r[7] = rhs + last;
    c.cr = set_crf(c.cr, 0, cmpu(a[last], b[last], c.xer));
    c.xer = set_ca(c.xer, 1);
    c.ret = c.lr;
    return true;
}

inline bool try_native_strncmp(Context& c) {
    using namespace native_memory_detail;
    const uint32_t lhs = c.r[3], rhs = c.r[4], size = c.r[5];
    if (size == 0 || !ram_pair(lhs, rhs, size)) return false;
    const uint8_t* const a = g_mem + lhs;
    const uint8_t* const b = g_mem + rhs;
    const uint32_t max_scan = std::min(size, until_poll());
    uint32_t offset = 0;
    constexpr uint64_t low_bits = 0x0101010101010101ull, high_bits = 0x8080808080808080ull;
    if (*a != 0 && *a == *b) {
        for (; max_scan - offset >= 8; offset += 8) {
            uint64_t aw, bw;
            std::memcpy(&aw, a + offset, sizeof aw);
            std::memcpy(&bw, b + offset, sizeof bw);
            if (aw != bw || ((aw - low_bits) & ~aw & high_bits)) break;
        }
        while (offset < max_scan && a[offset] != 0 && a[offset] == b[offset]) ++offset;
    }
    if (!account(offset + 1)) return false;
    const uint32_t last = offset == size ? size - 1 : offset;

    c.r[0] = a[last];
    c.r[3] = uint32_t{a[last]} - b[last];
    c.r[4] = rhs + last;
    c.r[5] = b[last];
    c.r[6] = size - offset;
    c.cr = set_crf(c.cr, 0, cmpu(a[last], b[last], c.xer));
    c.xer = set_ca(c.xer, 1);
    c.ret = c.lr;
    return true;
}

}  // namespace qilin::rt
