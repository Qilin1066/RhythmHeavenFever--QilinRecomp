// The data folder (settings.hpp's game_data_dir) and its lock, one case a
// process (the folder is worked out once a run):
//   game      BEATTHEBEAT_SAVE_DIR names it, over QILIN_SAVE_DIR; a name
//             outside the ANSI code page is kept whole
//   launcher  QILIN_SAVE_DIR alone (the player kit's launcher's name)
//   settings  QILIN_SETTINGS names the file, its name kept whole
//   lock      taken once, refused to a second taker while held, taken again
//             once let go (Punch-Out's folder_lock_test)
//   move      none named: the per-user folder, the old one (up to v0.16.0)
//             moved to it
//   move-held that move refused (a file in the old folder held open): the run
//             stays in the old place, and nothing in the new one stops the
//             next start's move (Windows: elsewhere an open file doesn't stop it)
//   xdg-relative  a relative XDG_DATA_HOME is ignored (Linux and other XDG
//             systems): ~/.local/share, not a folder under the working one
//   no-folder no per-user folder and none named: the defaults, said, nothing saved
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#include "settings.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
int g_failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// Sets (or, empty, clears) an environment variable to a path, wide on Windows.
bool set_env(const char* name, const std::filesystem::path& value) {
#if defined(_WIN32)
    const std::wstring wide(name, name + std::strlen(name));
    return _wputenv_s(wide.c_str(), value.c_str()) == 0;
#else
    return value.empty() ? unsetenv(name) == 0 : setenv(name, value.c_str(), 1) == 0;
#endif
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    std::filesystem::path base = std::filesystem::temp_directory_path() / ("qilin_data_folder_test_" + mode);
    base += "-" + std::to_string(std::random_device{}());  // this run's own: runs at once can't share it
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    // A Japanese and accented name: the narrow environment would lose it on Windows.
    const std::filesystem::path chosen = base / std::filesystem::path(u8"データ-é"), other = base / "other";
    if (mode == "game") {
        if (!set_env("BEATTHEBEAT_SAVE_DIR", chosen) || !set_env("QILIN_SAVE_DIR", other)) return 2;
        check(qilin::rt::game_data_dir() == chosen, "the data folder is BEATTHEBEAT_SAVE_DIR's, over QILIN_SAVE_DIR");
        check(std::filesystem::is_directory(chosen, ec), "and it is made");
        check(!std::filesystem::exists(other, ec), "QILIN_SAVE_DIR's isn't");
        check(qilin::rt::settings_path() == chosen / "beatthebeat.ini", "the settings file is in it");
        // A staged write a crash left (an hour old) goes at the next write there; one just made stays.
        namespace fs = std::filesystem;
        const fs::path stale = chosen / ".qilin.tmp.write.1.0", fresh = chosen / ".qilin.tmp.write.1.1";
        std::ofstream(stale) << "half";
        std::ofstream(fresh) << "half";
        fs::last_write_time(stale, fs::file_time_type::clock::now() - std::chrono::hours(1), ec);
        check(qilin::rt::write_data_file_atomically(chosen / "written.txt", "whole"), "a file is written in the folder");
        check(!fs::exists(stale, ec) && fs::exists(fresh, ec), "and a staged write a crash left long ago goes, a recent one stays");
    } else if (mode == "launcher") {
        if (!set_env("BEATTHEBEAT_SAVE_DIR", {}) || !set_env("QILIN_SAVE_DIR", chosen)) return 2;
        check(qilin::rt::game_data_dir() == chosen, "the data folder is QILIN_SAVE_DIR's, BEATTHEBEAT_SAVE_DIR unset");
        check(std::filesystem::is_directory(chosen, ec), "and it is made");
    } else if (mode == "settings") {
        // QILIN_SETTINGS (and QILIN_NAND, read the same way) with a name outside the ANSI code page.
        if (!set_env("QILIN_SETTINGS", chosen / "x.ini")) return 2;
        check(qilin::rt::settings_path() == chosen / "x.ini", "the settings file is the one QILIN_SETTINGS names, its name whole");
    } else if (mode == "lock") {
        if (!set_env("BEATTHEBEAT_SAVE_DIR", chosen)) return 2;
        check(qilin::rt::game_data_dir() == chosen, "the folder is BEATTHEBEAT_SAVE_DIR's");
        check(qilin::rt::lock_data_folder(0), "the first taker gets the lock");
        check(std::filesystem::exists(chosen / "beatthebeat.lock", ec), "the lock is beatthebeat.lock in the folder");
        check(!qilin::rt::lock_data_folder(0), "a second taker is refused while it's held");
        check(!qilin::rt::lock_data_folder(200), "and still refused after waiting");
        qilin::rt::unlock_data_folder();
#if defined(_WIN32)
        check(!std::filesystem::exists(chosen / "beatthebeat.lock", ec), "let go, beatthebeat.lock is gone (none left behind after a run)");
#endif
        check(qilin::rt::lock_data_folder(0), "once let go, it can be taken again");
        qilin::rt::unlock_data_folder();
    } else if (mode == "move-into-launcher") {
        // The launcher made the new folder first (its disc choice and build): the old folder's saves
        // still move in, beside its files, and a name in both stays as it is.
#if defined(_WIN32)
        const char* per_user = "LOCALAPPDATA";
#elif defined(__APPLE__)
        const char* per_user = "HOME";
#else
        const char* per_user = "XDG_DATA_HOME";
#endif
        if (!set_env("BEATTHEBEAT_SAVE_DIR", {}) || !set_env("QILIN_SAVE_DIR", {}) || !set_env(per_user, chosen)) return 2;
        namespace fs = std::filesystem;
        const fs::path data = qilin::rt::user_data_base(), before = data / "BeatTheBeat-QilinComp", now = data / "qilin" / "beatthebeat";
        fs::create_directories(before / "nand", ec);
        std::ofstream(before / "nand" / "save.bin") << "the save";
        std::ofstream(before / "launcher-disc.txt") << "old";
        fs::create_directories(now, ec);
        std::ofstream(now / "launcher-disc.txt") << "the launcher's";
        check(qilin::rt::game_data_dir() == now, "the run is in the new place");
        check(fs::exists(now / "nand" / "save.bin", ec), "with the old folder's saves");
        std::ifstream kept(now / "launcher-disc.txt");
        std::string text;
        std::getline(kept, text);
        check(text == "the launcher's", "a name in both stays as the new place has it");
        check(fs::exists(before / "launcher-disc.txt", ec) && !fs::exists(before / "nand", ec), "the old copy of it stays behind, the rest moved");
    } else if (mode == "move" || mode == "move-held") {
#if defined(_WIN32)
        const char* per_user = "LOCALAPPDATA";
#elif defined(__APPLE__)
        const char* per_user = "HOME";
#else
        const char* per_user = "XDG_DATA_HOME";
#endif
        if (!set_env("BEATTHEBEAT_SAVE_DIR", {}) || !set_env("QILIN_SAVE_DIR", {}) || !set_env(per_user, chosen)) return 2;
        namespace fs = std::filesystem;
        const fs::path data = qilin::rt::user_data_base(), before = data / "BeatTheBeat-QilinComp", now = data / "qilin" / "beatthebeat";
        fs::create_directories(before, ec);
        std::ofstream(before / "save.bin") << "the save";
        if (mode == "move") {
            check(qilin::rt::game_data_dir() == now, "the old folder moves to the new place");
            check(fs::exists(now / "save.bin", ec) && !fs::exists(before, ec), "with what was in it");
        } else {
#if defined(_WIN32)
            const HANDLE held = CreateFileW((before / "save.bin").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            check(held != INVALID_HANDLE_VALUE, "a file in the old folder is held open");
            check(qilin::rt::game_data_dir() == before, "the move refused, the run is in the old place, with the saves");
            if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
            check(fs::exists(before / "save.bin", ec) && !fs::exists(now, ec), "nothing in the new place: the next start moves it");
#else
            std::puts("(an open file stops a folder's move on Windows only: nothing to check here)");
#endif
        }
    } else if (mode == "no-folder") {
        // No per-user folder and none named: the settings are the defaults, that is said at start
        // (it was said nowhere), and a save is refused rather than written somewhere else.
        if (!set_env("BEATTHEBEAT_SAVE_DIR", {}) || !set_env("QILIN_SAVE_DIR", {}) || !set_env("QILIN_SETTINGS", {})) return 2;
#if defined(_WIN32)
        if (!set_env("LOCALAPPDATA", {})) return 2;
#else
        if (!set_env("HOME", {}) || !set_env("XDG_DATA_HOME", {})) return 2;
#endif
        check(qilin::rt::game_data_dir().empty() && qilin::rt::settings_path().empty(), "no data folder, no settings file");
        const auto& problems = qilin::rt::settings_problems();
        check(problems.size() == 1 && problems[0].find("no data folder") != std::string::npos, "said with the settings' problems");
        check(!qilin::rt::save_settings(), "and a save says it isn't kept");
    } else if (mode == "xdg-relative") {
#if defined(_WIN32) || defined(__APPLE__)
        std::puts("(XDG_DATA_HOME is read on Linux and the other XDG systems only: nothing to check here)");
#else
        if (!set_env("BEATTHEBEAT_SAVE_DIR", {}) || !set_env("QILIN_SAVE_DIR", {}) || !set_env("HOME", chosen) ||
            !set_env("XDG_DATA_HOME", "relative/share"))
            return 2;
        check(qilin::rt::user_data_base() == chosen / ".local" / "share", "a relative XDG_DATA_HOME is ignored: ~/.local/share");
        check(qilin::rt::game_data_dir() == chosen / ".local" / "share" / "qilin" / "beatthebeat", "the data folder is under it");
        if (!set_env("XDG_DATA_HOME", base / "absolute")) return 2;
        check(qilin::rt::user_data_base() == base / "absolute", "an absolute one is used");
#endif
    } else {
        std::fprintf(stderr, "usage: qilin_data_folder_test game | launcher | settings | lock | move | move-held | move-into-launcher | xdg-relative | no-folder\n");
        return 2;
    }
    std::filesystem::remove_all(base, ec);
    std::puts(g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
