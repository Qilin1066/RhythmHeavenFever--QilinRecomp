#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace qilin {

// Dolphin uses files/. Some extractors put the same disc assets in root/.
inline std::filesystem::path disc_assets(const std::filesystem::path& disc) {
    const auto files = disc / "files";
    std::error_code ec;
    if (std::filesystem::status(files, ec).type() == std::filesystem::file_type::not_found) {
        const auto root = disc / "root";
        if (std::filesystem::is_directory(root, ec)) return root;
    }
    return files;
}

// An FST name (its bytes as on the disc) as a host file name: ASCII as it is, a byte from 0x80 as
// %XX (hex, upper case). Japanese discs name files in Shift-JIS, which no host takes as such: the
// extraction refused them, and the runtime looked for the raw bytes (the system's code page on
// Windows, a name no extraction wrote elsewhere). Both sides use this, so an extracted file is
// found again; escaped names are ASCII on every host.
inline std::string fst_host_component(std::string_view name) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(name.size());
    for (const char ch : name) {
        const auto b = static_cast<unsigned char>(ch);
        if (b < 0x80) {
            out += ch;
        } else {
            out += '%';
            out += kHex[b >> 4];
            out += kHex[b & 15];
        }
    }
    return out;
}
// A path of FST names joined by '/', each as fst_host_component makes it.
inline std::string fst_host_path(std::string_view path) {
    std::string out;
    size_t i = 0;
    while (true) {
        const size_t slash = path.find('/', i);
        out += fst_host_component(path.substr(i, slash == std::string_view::npos ? std::string_view::npos : slash - i));
        if (slash == std::string_view::npos) break;
        out += '/';
        i = slash + 1;
    }
    return out;
}

} // namespace qilin
