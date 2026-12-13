// The PAL OS font uses Windows-1252 and the NW4R RomFont expects GX I4.
// The bundled replacement glyphs are Droid Sans (third_party/romfont).
#include <array>

#include "coherence.hpp"
#include "machine.hpp"
#include "native.hpp"

namespace {

using namespace qilin::rt;

constexpr uint8_t kCompressedFont[] = {
#include "font_western.inc"
};

constexpr uint32_t kSheetWidth = 512, kSheetHeight = 512;
constexpr uint32_t kCellWidth = 24, kCellHeight = 28;
constexpr uint32_t kColumns = kSheetWidth / kCellWidth;
constexpr uint32_t kWidthOffset = 0x30, kImageOffset = 0x110;
constexpr uint32_t kPackedBytes = kSheetWidth * kSheetHeight / 4;
constexpr uint32_t kSheetBytes = kPackedBytes * 2;
// IOS's heap is outside the game's arenas and unused by the native IOS
// replacements. GX can still address this part of MEM2.
constexpr uint32_t kSheetAddress = kMem2IosBase;
static_assert(kSheetAddress + kSheetBytes <= kMem2 + kMem2Bytes);

uint32_t compressed_u32(size_t at) {
    return uint32_t(kCompressedFont[at]) << 24 | uint32_t(kCompressedFont[at + 1]) << 16 |
           uint32_t(kCompressedFont[at + 2]) << 8 | kCompressedFont[at + 3];
}

const auto& unpacked_font() {
    // Yay0 has three streams: a bit mask, back-references, and literals
    // (also used for the extra length byte of a long back-reference).
    static const auto font = [] {
        std::array<uint8_t, kImageOffset + kPackedBytes> bytes{};
        size_t links = compressed_u32(8), literals = compressed_u32(12);
        for (size_t pos = 0, mask = 16; pos < bytes.size(); ++mask) {
            for (uint8_t bit = 0x80; bit && pos < bytes.size(); bit >>= 1) {
                if (kCompressedFont[mask] & bit) {
                    bytes[pos++] = kCompressedFont[literals++];
                } else {
                    const uint16_t link = uint16_t(kCompressedFont[links] << 8 | kCompressedFont[links + 1]);
                    links += 2;
                    const size_t distance = (link & 0xFFFu) + 1u;
                    const size_t length = link >> 12 ? (link >> 12) + 2u : kCompressedFont[literals++] + 18u;
                    for (size_t i = 0; i < length; ++i, ++pos) bytes[pos] = bytes[pos - distance];
                }
            }
        }
        return bytes;
    }();
    return font;
}

uint32_t guest_sheet() {
    static const uint32_t address = [] {
        constexpr uint8_t intensity[] = {0, 5, 10, 15};
        const auto& font = unpacked_font();
        for (uint32_t i = 0; i < kPackedBytes; ++i) {
            const uint8_t pixels = font[kImageOffset + i];
            poke8(kSheetAddress + i * 2, uint8_t(intensity[pixels >> 6] << 4 | intensity[(pixels >> 4) & 3]));
            poke8(kSheetAddress + i * 2 + 1, uint8_t(intensity[(pixels >> 2) & 3] << 4 | intensity[pixels & 3]));
        }
        note_guest_write(kSheetAddress, kSheetBytes);
        return kSheetAddress;
    }();
    return address;
}

uint32_t next_glyph(Context& c) {
    require_guest_range(c.r[3], 1, c.lr - 4, "OS font character");
    const uint8_t byte = peek8(c.r[3]);
    if (byte) ++c.r[3];  // the SDK leaves the string pointer on a terminator
    return byte >= ' ' ? byte - ' ' : 0;  // unmapped control codes use the space glyph
}

void write_width(const Context& c, uint32_t out, uint32_t glyph) {
    if (!out) return;  // glyph width is optional in both SDK calls
    require_guest_range(out, 4, c.lr - 4, "OS font glyph width");
    poke32(out, unpacked_font()[kWidthOffset + glyph]);
}

QILIN_NATIVE(OSGetFontWidth) {
    const uint32_t glyph = next_glyph(c);
    write_width(c, c.r[4], glyph);
}

QILIN_NATIVE(OSGetFontTexture) {
    const uint32_t glyph = next_glyph(c);
    require_guest_range(c.r[4], 4, c.lr - 4, "OS font texture pointer");
    require_guest_range(c.r[5], 4, c.lr - 4, "OS font texture X");
    require_guest_range(c.r[6], 4, c.lr - 4, "OS font texture Y");
    poke32(c.r[4], guest_sheet());
    poke32(c.r[5], glyph % kColumns * kCellWidth);
    poke32(c.r[6], glyph / kColumns * kCellHeight);
    write_width(c, c.r[7], glyph);
}

}  // namespace
