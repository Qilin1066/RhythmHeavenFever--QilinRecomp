#pragma once

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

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
        // (N: not inherited by a program started meanwhile, a capture's or the launcher's, whose
        // copy of the handle held the staged file open and made its rename over the settings
        // fail for a second, then for good: the settings change was lost.)
        std::FILE* out = _wfopen(candidate.c_str(), L"wbxN");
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

// What a run cut short (a crash or a power cut between a staged write and its rename) left
// beside the files it replaces: its staged output, and a settings file's staged bad copy. Each
// stayed in the data folder for good, one more at every such end. Removed once ten minutes old
// (no writer still at work on one then; another copy of the game is refused the folder anyway).
inline void remove_stale_staged_outputs(const std::filesystem::path& folder) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto now = fs::file_time_type::clock::now();
    std::vector<fs::path> stale;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path file = it->path().filename();  // (compared as the system has it: u8string() throws at half a UTF-16 pair)
        const auto& name = file.native();
        if (!name.starts_with(fs::path(".qilin.tmp.write.").native()) && !name.starts_with(fs::path(".qilin-settings-backup-").native())) continue;
        std::error_code entry_ec;
        if (!fs::is_regular_file(it->symlink_status(entry_ec)) || entry_ec) continue;
        const auto written = fs::last_write_time(it->path(), entry_ec);
        if (!entry_ec && now - written > std::chrono::minutes(10)) stale.push_back(it->path());
    }
    for (const fs::path& file : stale) fs::remove(file, ec);
}

#if !defined(_WIN32)
inline bool sync_output_descriptor(int fd) {
#if defined(__APPLE__) && defined(F_FULLFSYNC)
    if (fcntl(fd, F_FULLFSYNC) == 0) return true;
#endif
    // A signal arriving during the sync (EINTR, which POSIX allows fsync to give) isn't a failed
    // write: it is asked again, where the save or the settings were reported not written.
    int result;
    do {
        result = fsync(fd);
    } while (result == -1 && errno == EINTR);
    return result == 0;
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
