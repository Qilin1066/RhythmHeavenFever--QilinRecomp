// A cache file sealed with its own length and hash: one cut short or changed on the disk (a power
// cut, a failing drive, a sync program's half copy) is told from a whole one before it is used. The
// graphics driver's pipeline cache is what needs it: drivers check its header, not its contents,
// and some crash on a damaged one, at every start until the file is deleted. In this computer's
// byte order: the file is only ever this computer's. Header only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>

namespace qilin::rt {

// The mark, the length, the hash and eight zero bytes: the bytes after it stay as aligned as the file's own.
inline constexpr std::string_view kSeal = "QILSEAL1";
inline constexpr size_t kSealBytes = 32;

// Eight bytes at a time (a cache can be tens of MB), each step undoable, so no one changed byte goes unseen.
inline uint64_t seal_hash(std::string_view bytes) {
    uint64_t h = 0x9E3779B97F4A7C15u ^ bytes.size();
    for (size_t at = 0; at < bytes.size(); at += 8) {
        uint64_t word = 0;
        std::memcpy(&word, bytes.data() + at, bytes.size() - at < 8 ? bytes.size() - at : 8);
        h = (h ^ word) * 0x9FB21C651E98DF25u;
        h ^= h >> 32;
    }
    return h;
}

inline std::string sealed(std::string_view bytes) {
    std::string file(kSealBytes, '\0');
    const uint64_t numbers[2] = {bytes.size(), seal_hash(bytes)};
    std::memcpy(file.data(), kSeal.data(), kSeal.size());
    std::memcpy(file.data() + kSeal.size(), numbers, sizeof numbers);
    file.append(bytes);
    return file;
}

// What a sealed file holds; nothing if it is damaged; the file itself if it has no seal (one an
// earlier version wrote).
inline std::optional<std::string_view> unsealed(std::string_view file) {
    if (!file.starts_with(kSeal)) return file;
    if (file.size() < kSealBytes) return std::nullopt;
    uint64_t numbers[2];
    std::memcpy(numbers, file.data() + kSeal.size(), sizeof numbers);
    const std::string_view bytes = file.substr(kSealBytes);
    if (numbers[0] != bytes.size() || numbers[1] != seal_hash(bytes)) return std::nullopt;
    return bytes;
}

}  // namespace qilin::rt
