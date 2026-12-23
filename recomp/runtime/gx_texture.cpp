// GX texture formats to RGBA8 (gx_texture in gx.hpp). GX stores texels in
// tiles of 32 bytes (64 for RGBA8, whose AR and GB halves are separate),
// tiles left to right, then top to bottom, rows of a texture padded to whole
// tiles.
// Runtime code: no std::format.
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstring>

#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#elif defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#endif

#include "gx.hpp"
#include "native.hpp"

namespace qilin::rt::gx {

namespace {

struct Tile {
    uint32_t w, h, bytes;
};

bool tile_of(uint32_t format, Tile& t) {
    switch (format) {
    case kTexI4: case kTexC4: case kTexCmpr: t = {8, 8, 32}; return true;
    case kTexI8: case kTexIA4: case kTexC8: t = {8, 4, 32}; return true;
    case kTexIA8: case kTexRgb565: case kTexRgb5A3: case kTexC14X2: t = {4, 4, 32}; return true;
    case kTexRgba8: t = {4, 4, 64}; return true;
    default: return false;
    }
}

uint8_t x4(uint32_t v) { return static_cast<uint8_t>(v * 17); }
uint8_t x5(uint32_t v) { return static_cast<uint8_t>(v << 3 | v >> 2); }
uint8_t x6(uint32_t v) { return static_cast<uint8_t>(v << 2 | v >> 4); }
uint8_t x3(uint32_t v) { return static_cast<uint8_t>(v << 5 | v << 2 | v >> 1); }

void put(uint8_t* p, uint8_t r, uint8_t g, uint8_t b, uint8_t a) { p[0] = r, p[1] = g, p[2] = b, p[3] = a; }

// A full RGBA8 tile stores the AR and GB byte pairs in separate planes.
// Interleave them in four-pixel rows, matching the host RGBA byte order.
void decode_rgba8_tile(const uint8_t* src, uint8_t* dst, size_t pitch) {
#if defined(__x86_64__) || defined(_M_X64)
    for (unsigned y = 0; y < 4; y += 2) {
        const __m128i ar = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + y * 8));
        const __m128i gb = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + 32 + y * 8));
        const __m128i rg = _mm_or_si128(_mm_srli_epi16(ar, 8), _mm_slli_epi16(gb, 8));
        const __m128i ba = _mm_or_si128(_mm_srli_epi16(gb, 8), _mm_slli_epi16(ar, 8));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + y * pitch), _mm_unpacklo_epi16(rg, ba));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + (y + 1) * pitch), _mm_unpackhi_epi16(rg, ba));
    }
#elif defined(__aarch64__) || defined(_M_ARM64)
    static constexpr uint8_t kOrder[] = {1, 8, 9, 0, 3, 10, 11, 2, 5, 12, 13, 4, 7, 14, 15, 6};
    const uint8x16_t order = vld1q_u8(kOrder);
    for (unsigned y = 0; y < 4; ++y) {
        const uint8x16_t planes = vcombine_u8(vld1_u8(src + y * 8), vld1_u8(src + 32 + y * 8));
        vst1q_u8(dst + y * pitch, vqtbl1q_u8(planes, order));
    }
#else
    for (unsigned y = 0; y < 4; ++y) {
        for (unsigned x = 0; x < 4; ++x) {
            const unsigned i = y * 8 + x * 2;
            put(dst + y * pitch + x * 4, src[i + 1], src[32 + i], src[33 + i], src[i]);
        }
    }
#endif
}

void rgb565(uint8_t* p, uint16_t v) { put(p, x5(v >> 11), x6((v >> 5) & 63), x5(v & 31), 255); }
void rgb5a3(uint8_t* p, uint16_t v) {
    if (v & 0x8000) put(p, x5((v >> 10) & 31), x5((v >> 5) & 31), x5(v & 31), 255);
    else put(p, x4((v >> 8) & 15), x4((v >> 4) & 15), x4(v & 15), x3((v >> 12) & 7));
}
void ia8(uint8_t* p, uint16_t v) {  // alpha in the high byte, intensity in the low
    const uint8_t i = static_cast<uint8_t>(v), a = static_cast<uint8_t>(v >> 8);
    put(p, i, i, i, a);
}

void palette(uint8_t* p, uint32_t index, const Tlut& t) {
    uint16_t v;
    if (index < t.entries && t.bytes) {  // TMEM's copy, as GXLoadTlut took it
        v = static_cast<uint16_t>(t.bytes[2 * index] << 8 | t.bytes[2 * index + 1]);
    } else if (index >= t.entries) {
        // GX reads whatever TMEM holds past the loaded table: here what memory holds past it
        // (APPROX), or transparent black outside memory. It stopped the game (a palette padded
        // past its loaded size, a C8 image drawn with a 16-entry table).
        static std::atomic<bool> said{false};
        if (!said.exchange(true, std::memory_order_relaxed)) {
            std::fprintf(stderr, "qilin_run: GX: texel index %u past the TLUT's %u entries (APPROX: memory past it is read)\n",
                         index, t.entries);
        }
        if (!guest_range_ok(t.data + 2 * index, 2)) {
            put(p, 0, 0, 0, 0);
            return;
        }
        v = peek16(t.data + 2 * index);
    } else {
        v = peek16(t.data + 2 * index);
    }
    switch (t.format) {
    case 0: ia8(p, v); break;
    case 1: rgb565(p, v); break;
    case 2: rgb5a3(p, v); break;
    default:
        std::fprintf(stderr, "qilin_run: GX: TLUT format %u\n", t.format);  // (a stop said, as the others are)
        throw Stop{Stop::Unsupported, 0, t.format};
    }
}

// A CMPR sub-block: 4x4 texels, two RGB565 colours and 2-bit indices.
void cmpr_block(uint32_t src, uint8_t* out, uint32_t stride, uint32_t x0, uint32_t y0, uint32_t w, uint32_t h) {
    const uint16_t c0 = peek16(src), c1 = peek16(src + 2);
    uint8_t pal[4][4];
    rgb565(pal[0], c0);
    rgb565(pal[1], c1);
    for (unsigned k = 0; k < 3; ++k) {
        if (c0 > c1) {  // 5/8 and 3/8, as the console blends (not DXT1's thirds)
            pal[2][k] = static_cast<uint8_t>((5 * pal[0][k] + 3 * pal[1][k]) >> 3);
            pal[3][k] = static_cast<uint8_t>((3 * pal[0][k] + 5 * pal[1][k]) >> 3);
        } else {  // the fourth is the average, transparent: not DXT1's black, which filtering would bleed into edges
            pal[2][k] = pal[3][k] = static_cast<uint8_t>((pal[0][k] + pal[1][k]) / 2);
        }
    }
    pal[2][3] = 255, pal[3][3] = c0 > c1 ? 255 : 0;
    for (uint32_t y = 0; y < 4; ++y) {
        const uint8_t bits = peek8(src + 4 + y);
        for (uint32_t x = 0; x < 4; ++x) {
            if (x0 + x >= w || y0 + y >= h) continue;
            const uint8_t* c = pal[(bits >> (6 - 2 * x)) & 3];
            put(out + ((y0 + y) * stride + x0 + x) * 4, c[0], c[1], c[2], c[3]);
        }
    }
}

// ---- the faster paths (Punch-Out!! QilinRecomp's, in its texture.cpp), each giving exactly what
// the texel-at-a-time decoder above gives. They read the texture through one host pointer.

uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }

// A whole RGB565 or RGB5A3 tile (4x4, big-endian texels), into four RGBA8 rows: eight texels at a
// time with SSE2, else a texel at a time without the per-texel format switch and edge tests.
template <bool HasAlpha>
void decode_rgb16_tile(const uint8_t* src, uint8_t* dst, size_t pitch) {
#if defined(__x86_64__) || defined(_M_X64)
    const auto expand5 = [](__m128i v) {
        v = _mm_and_si128(v, _mm_set1_epi16(31));
        return _mm_or_si128(_mm_slli_epi16(v, 3), _mm_srli_epi16(v, 2));
    };
    const auto expand4 = [](__m128i v) { return _mm_mullo_epi16(_mm_and_si128(v, _mm_set1_epi16(15)), _mm_set1_epi16(17)); };
    const auto bytes = [](__m128i low, __m128i high) { return _mm_or_si128(low, _mm_slli_epi16(high, 8)); };
    const auto choose = [](__m128i mask, __m128i a, __m128i b) { return _mm_or_si128(_mm_and_si128(mask, a), _mm_andnot_si128(mask, b)); };
    const __m128i opaque = _mm_set1_epi16(255);
    for (unsigned y = 0; y < 4; y += 2) {
        const __m128i raw = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + y * 8));
        const __m128i v = _mm_or_si128(_mm_slli_epi16(raw, 8), _mm_srli_epi16(raw, 8));
        __m128i rg, ba;
        if constexpr (HasAlpha) {
            const __m128i rgb555 = _mm_srai_epi16(v, 15);  // (the top bit: all ones where set)
            const __m128i a3 = _mm_and_si128(_mm_srli_epi16(v, 12), _mm_set1_epi16(7));
            const __m128i alpha = _mm_or_si128(_mm_mullo_epi16(a3, _mm_set1_epi16(36)), _mm_srli_epi16(a3, 1));  // x3
            rg = choose(rgb555, bytes(expand5(_mm_srli_epi16(v, 10)), expand5(_mm_srli_epi16(v, 5))),
                        bytes(expand4(_mm_srli_epi16(v, 8)), expand4(_mm_srli_epi16(v, 4))));
            ba = choose(rgb555, bytes(expand5(v), opaque), bytes(expand4(v), alpha));
        } else {
            const __m128i g6 = _mm_and_si128(_mm_srli_epi16(v, 5), _mm_set1_epi16(63));
            rg = bytes(expand5(_mm_srli_epi16(v, 11)), _mm_or_si128(_mm_slli_epi16(g6, 2), _mm_srli_epi16(g6, 4)));
            ba = bytes(expand5(v), opaque);
        }
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + y * pitch), _mm_unpacklo_epi16(rg, ba));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + (y + 1) * pitch), _mm_unpackhi_epi16(rg, ba));
    }
#else
    for (unsigned i = 0; i < 16; ++i) {
        uint8_t* p = dst + (i / 4) * pitch + (i % 4) * 4;
        if constexpr (HasAlpha) rgb5a3(p, be16(src + 2 * i));
        else rgb565(p, be16(src + 2 * i));
    }
#endif
}

template <bool HasAlpha>
void decode_rgb16(const uint8_t* src, uint32_t w, uint32_t h, uint8_t* out) {
    const size_t pitch = size_t(w) * 4;
    for (uint32_t y0 = 0; y0 < h; y0 += 4)
        for (uint32_t x0 = 0; x0 < w; x0 += 4, src += 32) {
            uint8_t* dst = out + size_t(y0) * pitch + size_t(x0) * 4;
            if (w - x0 >= 4 && h - y0 >= 4) {
                decode_rgb16_tile<HasAlpha>(src, dst, pitch);
                continue;
            }
            const unsigned rows = std::min(h - y0, 4u), columns = std::min(w - x0, 4u);
            for (unsigned y = 0; y < rows; ++y)
                for (unsigned x = 0; x < columns; ++x) {
                    uint8_t* p = dst + y * pitch + x * 4;
                    if constexpr (HasAlpha) rgb5a3(p, be16(src + 8 * y + 2 * x));
                    else rgb565(p, be16(src + 8 * y + 2 * x));
                }
        }
}

// I4, I8, IA4 and IA8 (fonts, masks, shadows and the like): each texel from its byte (or half or
// two) directly, without the texel-at-a-time decoder's format switch, guest reads and edge tests
// on every texel. Whole tile rows of I8 sixteen texels at a time with SSE2.
template <uint32_t Format>
void decode_intensity(const uint8_t* src, uint32_t w, uint32_t h, uint8_t* out) {
    constexpr unsigned kTileWidth = Format == kTexIA8 ? 4 : 8, kTileHeight = Format == kTexI4 ? 8 : 4;
    const size_t pitch = size_t(w) * 4;
    for (uint32_t y0 = 0; y0 < h; y0 += kTileHeight) {
        const unsigned rows = std::min(h - y0, kTileHeight);
        for (uint32_t x0 = 0; x0 < w; x0 += kTileWidth, src += 32) {
            const unsigned columns = std::min(w - x0, kTileWidth);
#if defined(__x86_64__) || defined(_M_X64)
            if constexpr (Format == kTexI8) {
                if (columns == 8 && rows == 4) {  // the tile's 32 texels: each byte four times
                    for (unsigned y = 0; y < 4; y += 2) {
                        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + y * 8));
                        const __m128i lo = _mm_unpacklo_epi8(v, v), hi = _mm_unpackhi_epi8(v, v);
                        uint8_t* row0 = out + (size_t(y0) + y) * pitch + size_t(x0) * 4;
                        uint8_t* row1 = row0 + pitch;
                        _mm_storeu_si128(reinterpret_cast<__m128i*>(row0), _mm_unpacklo_epi16(lo, lo));
                        _mm_storeu_si128(reinterpret_cast<__m128i*>(row0 + 16), _mm_unpackhi_epi16(lo, lo));
                        _mm_storeu_si128(reinterpret_cast<__m128i*>(row1), _mm_unpacklo_epi16(hi, hi));
                        _mm_storeu_si128(reinterpret_cast<__m128i*>(row1 + 16), _mm_unpackhi_epi16(hi, hi));
                    }
                    continue;
                }
            }
#endif
            for (unsigned y = 0; y < rows; ++y) {
                uint8_t* dst = out + (size_t(y0) + y) * pitch + size_t(x0) * 4;
                for (unsigned x = 0; x < columns; ++x, dst += 4) {
                    const unsigned i = y * kTileWidth + x;  // texel within the tile
                    if constexpr (Format == kTexI4) {
                        const uint8_t v = x4((src[i / 2] >> ((i & 1) ? 0 : 4)) & 15);
                        put(dst, v, v, v, v);
                    } else if constexpr (Format == kTexI8) {
                        const uint8_t v = src[i];
                        put(dst, v, v, v, v);
                    } else if constexpr (Format == kTexIA4) {
                        const uint8_t v = x4(src[i] & 15u);
                        put(dst, v, v, v, x4(src[i] >> 4));
                    } else {  // IA8: alpha first, then intensity
                        put(dst, src[2 * i + 1], src[2 * i + 1], src[2 * i + 1], src[2 * i]);
                    }
                }
            }
        }
    }
}

// C4 and C8 through a TLUT of a format GX defines: its colours made once, then a 4-byte copy a
// texel. False, with the output unfinished, for an index past the TLUT's entries, so that the
// per-texel path stops there as it would have.
template <bool FourBit>
bool decode_indexed(const uint8_t* src, uint32_t w, uint32_t h, const Tlut& t, uint8_t* out) {
    constexpr unsigned kEntries = FourBit ? 16 : 256, kTileHeight = FourBit ? 8 : 4, kRowBytes = FourBit ? 4 : 8;
    const unsigned entries = std::min(t.entries, kEntries);
    uint8_t rgba[kEntries][4] = {};
    for (unsigned i = 0; i < entries; ++i) palette(rgba[i], i, t);
    const size_t pitch = size_t(w) * 4;
    for (uint32_t y0 = 0; y0 < h; y0 += kTileHeight) {
        const unsigned rows = std::min(h - y0, kTileHeight);
        for (uint32_t x0 = 0; x0 < w; x0 += 8, src += 32) {
            const unsigned columns = std::min(w - x0, 8u);
            for (unsigned y = 0; y < rows; ++y) {
                const uint8_t* row = src + y * kRowBytes;
                uint8_t* dst = out + (size_t(y0) + y) * pitch + size_t(x0) * 4;
                if constexpr (FourBit) {
                    unsigned x = 0;
                    for (; x + 1 < columns; x += 2) {
                        const unsigned hi = row[x / 2] >> 4, lo = row[x / 2] & 15u;
                        if (std::max(hi, lo) >= entries) return false;
                        std::memcpy(dst + x * 4, rgba[hi], 4);
                        std::memcpy(dst + x * 4 + 4, rgba[lo], 4);
                    }
                    if (x < columns) {
                        const unsigned hi = row[x / 2] >> 4;
                        if (hi >= entries) return false;
                        std::memcpy(dst + x * 4, rgba[hi], 4);
                    }
                } else {
                    for (unsigned x = 0; x < columns; ++x) {
                        if (row[x] >= entries) return false;
                        std::memcpy(dst + x * 4, rgba[row[x]], 4);
                    }
                }
            }
        }
    }
    return true;
}

// CMPR: each 4x4 block's four colours made once as packed RGBA words (red and blue blended
// together in separate 16-bit lanes), then a row of four written at a time.
void decode_cmpr(const uint8_t* src, uint32_t w, uint32_t h, uint8_t* out) {
    static_assert(std::endian::native == std::endian::little);
    constexpr uint32_t kAlpha = 0xFF000000u;
    const size_t pitch = size_t(w) * 4;
    const auto expand = [](unsigned v) { return uint32_t(x5(v >> 11)) | uint32_t(x6((v >> 5) & 63)) << 8 | uint32_t(x5(v & 31)) << 16; };
    const auto mix = [](uint32_t a, uint32_t b, unsigned wa, unsigned wb, unsigned shift) {
        constexpr uint32_t kRB = 0x00FF00FFu, kG = 0x0000FF00u;
        const uint32_t rb = ((a & kRB) * wa + (b & kRB) * wb) >> shift;
        const uint32_t g = ((a & kG) * wa + (b & kG) * wb) >> shift;
        return (rb & kRB) | (g & kG);
    };
    for (uint32_t ty = 0; ty < h; ty += 8)
        for (uint32_t tx = 0; tx < w; tx += 8, src += 32)
            for (unsigned b = 0; b < 4; ++b) {
                const uint32_t bx = tx + (b & 1) * 4, by = ty + (b >> 1) * 4;
                if (bx >= w || by >= h) continue;
                const uint8_t* block = src + b * 8;
                const unsigned v0 = be16(block), v1 = be16(block + 2);
                const uint32_t c0 = expand(v0), c1 = expand(v1);
                uint32_t colours[4] = {c0 | kAlpha, c1 | kAlpha, 0, 0};
                if (v0 > v1) {
                    colours[2] = mix(c0, c1, 5, 3, 3) | kAlpha;
                    colours[3] = mix(c0, c1, 3, 5, 3) | kAlpha;
                } else {
                    colours[3] = mix(c0, c1, 1, 1, 1);  // transparent, the average's colour as index 2's
                    colours[2] = colours[3] | kAlpha;
                }
                const unsigned rows = std::min(h - by, 4u), columns = std::min(w - bx, 4u);
                for (unsigned y = 0; y < rows; ++y) {
                    uint8_t* dst = out + (size_t(by) + y) * pitch + size_t(bx) * 4;
                    const unsigned indices = block[4 + y];
                    if (columns == 4) {
                        const uint32_t row[] = {colours[indices >> 6], colours[(indices >> 4) & 3], colours[(indices >> 2) & 3],
                                                colours[indices & 3]};
                        std::memcpy(dst, row, sizeof row);
                    } else {
                        for (unsigned x = 0; x < columns; ++x) std::memcpy(dst + x * 4, &colours[(indices >> (6 - 2 * x)) & 3], 4);
                    }
                }
            }
}

// Any format, a texel at a time (whole RGBA8 tiles four texels at a time), clipped at the
// texture's edges. A format GX doesn't define, or an indexed one without a loaded TLUT, stops.
// (Its checks are kept in it and it isn't a template: MSVC made the per-texel loop 5-15% slower
// with the checks in a function of their own, or with two instances of it.)
void decode_texels(uint32_t format, uint32_t addr, uint32_t w, uint32_t h, const Tlut* tlut, uint8_t* out) {
    Tile t;
    if (!tile_of(format, t)) {
        std::fprintf(stderr, "qilin_run: GX: texture format %u\n", format);
        throw Stop{Stop::Unsupported, 0, format};
    }
    const bool indexed = format == kTexC4 || format == kTexC8 || format == kTexC14X2;
    if (indexed && (!tlut || !tlut->loaded)) {
        std::fprintf(stderr, "qilin_run: GX: a colour-indexed texture without a loaded TLUT\n");
        throw Stop{Stop::Unsupported, 0, addr};
    }
    const uint32_t tiles_x = (w + t.w - 1) / t.w, tiles_y = (h + t.h - 1) / t.h;
    uint32_t src = addr;
    for (uint32_t ty = 0; ty < tiles_y; ++ty)
        for (uint32_t tx = 0; tx < tiles_x; ++tx, src += t.bytes) {
            const uint32_t x0 = tx * t.w, y0 = ty * t.h;
            if (format == kTexRgba8 && w - x0 >= 4 && h - y0 >= 4 && src <= UINT32_MAX - 63) {
                decode_rgba8_tile(g_mem + src, out + (size_t(y0) * w + x0) * 4, size_t(w) * 4);
                continue;
            }
            if (format == kTexCmpr) {
                for (uint32_t b = 0; b < 4; ++b) cmpr_block(src + 8 * b, out, w, x0 + 4 * (b & 1), y0 + 4 * (b >> 1), w, h);
                continue;
            }
            for (uint32_t y = 0; y < t.h; ++y)
                for (uint32_t x = 0; x < t.w; ++x) {
                    const uint32_t i = y * t.w + x;  // texel within the tile
                    if (x0 + x >= w || y0 + y >= h) continue;
                    uint8_t* p = out + ((y0 + y) * w + x0 + x) * 4;
                    switch (format) {
                    case kTexI4: {
                        const uint8_t v = x4((peek8(src + i / 2) >> ((i & 1) ? 0 : 4)) & 15);
                        put(p, v, v, v, v);
                        break;
                    }
                    case kTexI8: {
                        const uint8_t v = peek8(src + i);
                        put(p, v, v, v, v);
                        break;
                    }
                    case kTexIA4: {
                        const uint8_t b = peek8(src + i), v = x4(b & 15);
                        put(p, v, v, v, x4(b >> 4));
                        break;
                    }
                    case kTexIA8: ia8(p, peek16(src + 2 * i)); break;
                    case kTexRgb565: rgb565(p, peek16(src + 2 * i)); break;
                    case kTexRgb5A3: rgb5a3(p, peek16(src + 2 * i)); break;
                    case kTexRgba8:
                        put(p, peek8(src + 2 * i + 1), peek8(src + 32 + 2 * i), peek8(src + 32 + 2 * i + 1),
                            peek8(src + 2 * i));
                        break;
                    case kTexC4: palette(p, (peek8(src + i / 2) >> ((i & 1) ? 0 : 4)) & 15, *tlut); break;
                    case kTexC8: palette(p, peek8(src + i), *tlut); break;
                    default: palette(p, peek16(src + 2 * i) & 0x3FFF, *tlut); break;  // C14X2
                    }
                }
        }
}

}  // namespace

uint32_t texture_bytes(uint32_t format, uint32_t w, uint32_t h) {
    Tile t;
    if (!tile_of(format, t)) return 0;
    return ((w + t.w - 1) / t.w) * ((h + t.h - 1) / t.h) * t.bytes;
}

void decode_texture(uint32_t format, uint32_t addr, uint32_t w, uint32_t h, const Tlut* tlut, uint8_t* out) {
    // (The faster paths read through one host pointer: not a texture that wraps past 4 GB.)
    const auto whole = [&] { return uint64_t(addr) + texture_bytes(format, w, h) <= uint64_t(1) << 32; };
    const uint8_t* const src = g_mem + addr;
    const bool palette_ready = tlut && tlut->loaded && tlut->format <= 2;
    switch (format) {
    case kTexI4:
        if (whole()) return decode_intensity<kTexI4>(src, w, h, out);
        break;
    case kTexI8:
        if (whole()) return decode_intensity<kTexI8>(src, w, h, out);
        break;
    case kTexIA4:
        if (whole()) return decode_intensity<kTexIA4>(src, w, h, out);
        break;
    case kTexIA8:
        if (whole()) return decode_intensity<kTexIA8>(src, w, h, out);
        break;
    case kTexRgb565:
        if (whole()) return decode_rgb16<false>(src, w, h, out);
        break;
    case kTexRgb5A3:
        if (whole()) return decode_rgb16<true>(src, w, h, out);
        break;
    case kTexCmpr:
        if (whole()) return decode_cmpr(src, w, h, out);
        break;
    // (not a small level: making all the TLUT's colours first would cost about what it saves)
    case kTexC4:
        if (palette_ready && uint64_t(w) * h >= 64 && whole() && decode_indexed<true>(src, w, h, *tlut, out)) return;
        break;
    case kTexC8:
        if (palette_ready && uint64_t(w) * h >= 1024 && whole() && decode_indexed<false>(src, w, h, *tlut, out)) return;
        break;
    default: break;
    }
    decode_texels(format, addr, w, h, tlut, out);
}

void decode_texture_reference(uint32_t format, uint32_t addr, uint32_t w, uint32_t h, const Tlut* tlut, uint8_t* out) {
    decode_texels(format, addr, w, h, tlut, out);
}

}  // namespace qilin::rt::gx
