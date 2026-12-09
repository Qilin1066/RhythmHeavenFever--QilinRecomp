// The data folder (settings.hpp's game_data_dir) and its lock, one case a
// process (the folder is worked out once a run):
//   game      BEATTHEBEAT_SAVE_DIR names it, over QILIN_SAVE_DIR; a name
//             outside the ANSI code page is kept whole
//   launcher  QILIN_SAVE_DIR alone (the player kit's launcher's name)
//   settings  QILIN_SETTINGS names the file, its name kept whole
//   lock      taken once, refused to a second taker while held, taken again
//             once let go (Punch-Out's folder_lock_test)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <random>
#include <string>

#include "settings.hpp"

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
        check(qilin::rt::lock_data_folder(0), "once let go, it can be taken again");
        qilin::rt::unlock_data_folder();
    } else {
        std::fprintf(stderr, "usage: qilin_data_folder_test game | launcher | settings | lock\n");
        return 2;
    }
    std::filesystem::remove_all(base, ec);
    std::puts(g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
