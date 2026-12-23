// A Western replacement font for the OS font API. The glyphs are Droid Sans
// from Dolphin's open font package, and the guest reads their sheet as GX I4.
#include <array>
#include <span>

#include "coherence.hpp"
#include "machine.hpp"
#include "native.hpp"

namespace {
using namespace qilin::rt;

constexpr uint8_t kCompressedFont[] = {
#include "font_western.inc"
};

constexpr uint32_t kFirstGlyph = 0x20, kColumns = 21;
// OSFontHeader's cell (cellWidth, cellHeight at 0x10 and 0x12), which glyphs are cut from: 24 x 24.
// The row step was the font's leading (28, at 0x0e), so every glyph past the sheet's first row
// was cut from the wrong place (and the last rows from past the 512-line sheet).
constexpr uint32_t kCellWidth = 24, kCellHeight = 24;
constexpr size_t kWidthOffset = 0x30, kImageOffset = 0x110;
constexpr size_t kPackedBytes = 512 * 512 / 4;
constexpr size_t kSheetBytes = kPackedBytes * 2;
// IOS is provided by the host. Its guest heap is outside the exposed MEM2 arena.
constexpr uint32_t kSheetAddress = kMem2IosBase;
static_assert(kSheetAddress + kSheetBytes <= kMem2 + kMem2Bytes);

uint16_t font_u16(std::span<const uint8_t> source, size_t at) {
    return uint16_t(source[at] << 8 | source[at + 1]);
}

uint32_t font_u32(std::span<const uint8_t> source, size_t at) {
    return uint32_t(source[at]) << 24 | uint32_t(source[at + 1]) << 16 |
           uint32_t(source[at + 2]) << 8 | source[at + 3];
}

// Yay0 keeps its masks, links and literals in separate streams.
bool unpack_font(std::span<const uint8_t> source, std::span<uint8_t> output) {
    if (source.size() < 16 || font_u32(source, 0) != 0x59617930u ||
        font_u32(source, 4) != output.size()) return false;
    size_t mask = 16, link = font_u32(source, 8), literal = font_u32(source, 12);
    const size_t mask_end = link, link_end = literal;
    if (mask_end < mask || link_end < mask_end || link_end > source.size()) return false;
    size_t pos = 0;
    while (pos < output.size()) {
        if (mask == mask_end) return false;
        const uint8_t flags = source[mask++];
        for (unsigned bit = 0x80; bit && pos < output.size(); bit >>= 1) {
            if (flags & bit) {
                if (literal == source.size()) return false;
                output[pos++] = source[literal++];
                continue;
            }
            if (link_end - link < 2) return false;
            const uint16_t pair = font_u16(source, link);
            link += 2;
            const size_t distance = (pair & 0xfffu) + 1u;
            size_t length = (pair >> 12) + 2u;
            if (length == 2) {
                if (literal == source.size()) return false;
                length = source[literal++] + 18u;
            }
            if (distance > pos || length > output.size() - pos) return false;
            for (size_t i = 0; i < length; ++i, ++pos) output[pos] = output[pos - distance];
        }
    }
    return true;
}

const auto& font() {
    static const auto bytes = [] {
        std::array<uint8_t, kImageOffset + kPackedBytes> out{};
        if (!unpack_font(kCompressedFont, out) || font_u32(out, 2) != 0x002000ffu ||
            font_u16(out, 0x10) != kCellWidth || font_u16(out, 0x12) != kCellHeight ||
            font_u16(out, 0x1a) != kColumns || font_u16(out, 0x22) != kWidthOffset ||
            font_u32(out, 0x24) != kImageOffset || font_u32(out, 0x28) != kSheetBytes)
            throw Stop{Stop::Unsupported, 0, 0};
        return out;
    }();
    return bytes;
}

uint32_t guest_sheet() {
    static const uint8_t* installed_in = nullptr;
    if (installed_in == g_mem) return kSheetAddress;
    const auto& bytes = font();
    constexpr uint8_t intensity[] = {0, 5, 10, 15};
    for (uint32_t i = 0; i < kPackedBytes; ++i) {
        const uint8_t pixel = bytes[kImageOffset + i];
        poke8(kSheetAddress + i * 2, uint8_t(intensity[pixel >> 6] << 4 | intensity[(pixel >> 4) & 3]));
        poke8(kSheetAddress + i * 2 + 1, uint8_t(intensity[(pixel >> 2) & 3] << 4 | intensity[pixel & 3]));
    }
    note_guest_write(kSheetAddress, static_cast<uint32_t>(kSheetBytes));
    installed_in = g_mem;
    return kSheetAddress;
}

uint32_t next_glyph(Context& c) {
    require_guest_range(c.r[3], 1, c.lr - 4, "OS font character");
    const uint8_t byte = peek8(c.r[3]);
    if (byte) ++c.r[3];
    return byte >= kFirstGlyph ? byte - kFirstGlyph : 0;
}

void check_width(const Context& c, uint32_t address) {
    if (address) require_guest_range(address, 4, c.lr - 4, "OS font glyph width");
}

void write_width(uint32_t glyph, uint32_t address) {
    if (address) poke32(address, font()[kWidthOffset + glyph]);
}

QILIN_NATIVE(OSGetFontWidth) {
    check_width(c, c.r[4]);
    const uint32_t glyph = next_glyph(c);
    write_width(glyph, c.r[4]);
}

QILIN_NATIVE(OSGetFontTexture) {
    require_guest_range(c.r[4], 4, c.lr - 4, "OS font texture pointer");
    require_guest_range(c.r[5], 4, c.lr - 4, "OS font texture X");
    require_guest_range(c.r[6], 4, c.lr - 4, "OS font texture Y");
    check_width(c, c.r[7]);
    const uint32_t glyph = next_glyph(c);
    poke32(c.r[4], guest_sheet());
    poke32(c.r[5], glyph % kColumns * kCellWidth);
    poke32(c.r[6], glyph / kColumns * kCellHeight);
    write_width(glyph, c.r[7]);
}
}  // namespace
