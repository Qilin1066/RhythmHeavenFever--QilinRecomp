// A folder as the address the system's file manager opens (SDL_OpenURL). Header only.
#pragma once

#include <cstdio>
#include <string>

namespace qilin::rt {

// `path` in UTF-8, absolute, with / or Windows' \\ between its parts.
inline std::string folder_url(const std::string& path) {
    std::string url;
    for (const char ch : path) {
        const auto c = static_cast<unsigned char>(ch);
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == ':' || c == '-' ||
                           c == '_' || c == '.' || c == '~';
        if (c == '\\') url += '/';
        else if (plain) url += ch;
        else {
            char hex[4];
            std::snprintf(hex, sizeof hex, "%%%02X", unsigned(c));
            url += hex;
        }
    }
    if (url.starts_with("//")) return "file:" + url;  // a network share: its server comes first
    return (url.starts_with('/') ? "file://" : "file:///") + url;
}

}  // namespace qilin::rt
