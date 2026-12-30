#pragma once
// UTF-8/native filesystem conversion, with no platform API headers.
//
// Neither direction throws. std::filesystem's own conversions do on Windows: a name with a
// UTF-16 surrogate that has no pair (NTFS allows one; a file a tool or another system made)
// threw from path::u8string, and text that isn't UTF-8 (a byte from a file read, a script's
// argument) threw from the path's constructor, so a log line naming such a file ended the
// program. Each unit that can't be carried over is U+FFFD instead.
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace qilin {

namespace path_detail {

inline void put_utf8(std::string& out, char32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

// The code point at `at` (moved past it), or U+FFFD for a byte that doesn't begin a well-formed
// sequence (moved past that byte alone): a stray continuation byte, an overlong form, a
// surrogate's encoding, a value past U+10FFFF or a sequence cut short.
inline char32_t next_utf8(std::string_view text, size_t& at) {
    const auto byte = [&](size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned char lead = byte(at);
    if (lead < 0x80) {
        ++at;
        return lead;
    }
    size_t length = 0;
    char32_t c = 0, least = 0;
    if (lead >= 0xC2 && lead <= 0xDF) length = 2, c = lead & 0x1F, least = 0x80;
    else if (lead >= 0xE0 && lead <= 0xEF) length = 3, c = lead & 0x0F, least = 0x800;
    else if (lead >= 0xF0 && lead <= 0xF4) length = 4, c = lead & 0x07, least = 0x10000;
    if (length == 0 || at + length > text.size()) {
        ++at;
        return 0xFFFD;
    }
    for (size_t i = 1; i < length; ++i) {
        const unsigned char b = byte(at + i);
        if ((b & 0xC0) != 0x80) {
            ++at;
            return 0xFFFD;
        }
        c = (c << 6) | (b & 0x3F);
    }
    if (c < least || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) {
        ++at;
        return 0xFFFD;
    }
    at += length;
    return c;
}

}  // namespace path_detail

// UTF-16 code units (Windows' names) as UTF-8; a surrogate without its pair as U+FFFD.
template <class Unit>
std::string utf16_to_utf8(std::basic_string_view<Unit> units) {
    std::string out;
    out.reserve(units.size());
    for (size_t i = 0; i < units.size(); ++i) {
        char32_t c = static_cast<char32_t>(static_cast<uint32_t>(units[i]) & 0xFFFF);
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < units.size()) {
            const auto low = static_cast<char32_t>(static_cast<uint32_t>(units[i + 1]) & 0xFFFF);
            if (low >= 0xDC00 && low < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                ++i;
            }
        }
        if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;  // (a pair's half on its own)
        path_detail::put_utf8(out, c);
    }
    return out;
}

// UTF-8 as UTF-16 code units, each byte that doesn't begin a well-formed sequence as U+FFFD.
template <class Unit>
std::basic_string<Unit> utf8_to_utf16(std::string_view text) {
    std::basic_string<Unit> out;
    out.reserve(text.size());
    for (size_t at = 0; at < text.size();) {
        const char32_t c = path_detail::next_utf8(text, at);
        if (c >= 0x10000) {
            out += static_cast<Unit>(0xD800 + ((c - 0x10000) >> 10));
            out += static_cast<Unit>(0xDC00 + ((c - 0x10000) & 0x3FF));
        } else {
            out += static_cast<Unit>(c);
        }
    }
    return out;
}

// The text with U+FFFD in place of each byte that doesn't begin a well-formed UTF-8 sequence.
inline std::string valid_utf8(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t at = 0; at < text.size();) path_detail::put_utf8(out, path_detail::next_utf8(text, at));
    return out;
}

// On Windows with '\' between the folders: in a \\?\C:\... path, as the launcher names a folder very deep in others,
// '/' separates nothing and the file isn't found. (Text joined to a path with a '/' in it goes through here too.)
inline std::filesystem::path native_path(std::string_view text) {
#if defined(_WIN32)
    return std::filesystem::path(utf8_to_utf16<wchar_t>(text)).make_preferred();
#else
    return std::filesystem::path(std::string(text));  // (the bytes as they are: any name the system holds)
#endif
}
inline std::string utf8_path(const std::filesystem::path& path) {
#if defined(_WIN32)
    return utf16_to_utf8<wchar_t>(path.native());
#else
    return path.native();
#endif
}

// The path without "." and "..", also in Windows' form without the length limit (\\?\C:\...), as the launcher names a
// folder very deep in others. (libc++, which the downloads are built with, takes that beginning off, and "C:folder" is
// another place.)
inline std::filesystem::path normal_path(const std::filesystem::path& path) {
#if defined(_WIN32)
    if (path.native().starts_with(L"\\\\?\\"))
        return std::filesystem::path(L"\\\\?\\" +
                                     std::filesystem::path(path.native().substr(4)).lexically_normal().make_preferred().native());
#endif
    return path.lexically_normal();
}

// A folder whose files' names may pass Windows' limit of 260 characters: once its own name is long, in the form without
// the limit (\\?\ before it). The save history's names add well over a hundred, so in a long data folder a save could be
// written once, and no copy of it be made before the next: each later save was refused. Shorter names, and other
// systems', stay as they are.
inline std::filesystem::path long_folder(const std::filesystem::path& folder) {
#if defined(_WIN32)
    const std::wstring text = normal_path(folder).make_preferred().native();
    if (text.size() < 100 || !folder.is_absolute() || text.starts_with(L"\\\\?\\") || text.starts_with(L"\\\\.\\")) return folder;
    if (text.starts_with(L"\\\\")) return std::filesystem::path(L"\\\\?\\UNC" + text.substr(1));
    return std::filesystem::path(L"\\\\?\\" + text);
#else
    return folder;
#endif
}
} // namespace qilin
