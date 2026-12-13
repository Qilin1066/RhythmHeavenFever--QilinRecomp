#pragma once

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <string>

#if defined(_WIN32)
#include <io.h>
#include <process.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace qilin::rt {

inline bool valid_data_path(const std::filesystem::path& path) {
    return !path.empty() &&
           path.native().find(std::filesystem::path::value_type{}) == std::filesystem::path::string_type::npos;
}

// A neighbor opened exclusively, so another writer's partial output is never reused.
inline std::FILE* open_staged_output(const std::filesystem::path& path, std::filesystem::path& temporary) {
    if (!valid_data_path(path)) {
        errno = EINVAL;
        return nullptr;
    }
    static std::atomic<unsigned> serial{0};
#if defined(_WIN32)
    const auto pid = _getpid();
#else
    const auto pid = getpid();
#endif
    for (int attempt = 0; attempt < 32; ++attempt) {
        auto candidate = path.parent_path() /
                         (".qilin.tmp.write." + std::to_string(pid) + "." +
                          std::to_string(serial.fetch_add(1, std::memory_order_relaxed)));
#if defined(_WIN32)
        std::FILE* out = _wfopen(candidate.c_str(), L"wbx");
#else
        std::FILE* out = std::fopen(candidate.c_str(), "wbx");
#endif
        if (out) {
            temporary.swap(candidate);
            return out;
        }
        if (errno != EEXIST) break;
    }
    return nullptr;
}

#if !defined(_WIN32)
inline bool sync_output_descriptor(int fd) {
#if defined(__APPLE__) && defined(F_FULLFSYNC)
    if (fcntl(fd, F_FULLFSYNC) == 0) return true;
#endif
    return fsync(fd) == 0;
}
#endif

inline bool sync_output(std::FILE* file) {
    if (std::fflush(file) != 0) return false;
#if defined(_WIN32)
    return _commit(_fileno(file)) == 0;
#else
    return sync_output_descriptor(fileno(file));
#endif
}

}  // namespace qilin::rt
