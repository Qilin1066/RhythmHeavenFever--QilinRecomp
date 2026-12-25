// OSRestart's new start (restart.hpp). Runtime code: no std::format.
#include "restart.hpp"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "env_flag.hpp"
#include "settings.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(QILIN_ANDROID)
#include <SDL3/SDL.h>
#include <jni.h>
#elif defined(QILIN_IOS)
#include "ios.hpp"
#else
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif

namespace qilin::rt {

namespace {
std::vector<std::string> g_args;  // qilin_run's arguments, as main had them

#if defined(QILIN_ANDROID)
// What GameActivity.restartGame answers (tools/player-kit/android).
enum class AppRestart { Started, TooOften, Failed };

// Asks the game's activity to start the game again once this process has ended: a process of its
// own (RestartActivity) waits for this one to go, then starts the game. Any thread: SDL attaches
// it to Java. The activity's own class is looked up through the object, since a thread started
// in C++ sees only the system's classes by name.
AppRestart ask_activity() {
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env) return AppRestart::Failed;
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!activity) return AppRestart::Failed;
    jint answer = 2;
    if (jclass type = env->GetObjectClass(activity)) {
        if (jmethodID restart = env->GetMethodID(type, "restartGame", "()I")) answer = env->CallIntMethod(activity, restart);
        env->DeleteLocalRef(type);
    }
    if (env->ExceptionCheck()) {  // (no such method in an older app, or it threw)
        env->ExceptionDescribe();
        env->ExceptionClear();
        answer = 2;
    }
    env->DeleteLocalRef(activity);
    return answer == 0 ? AppRestart::Started : answer == 1 ? AppRestart::TooOften : AppRestart::Failed;
}
#endif
}  // namespace

void remember_command_line(int argc, char** argv) {
    g_args.clear();
    for (int i = 0; i < argc; ++i) g_args.emplace_back(argv[i] ? argv[i] : "");
}

bool started_by_launcher() {
    static const bool launched = flag_value(std::getenv("QILIN_LAUNCHED")).value_or(false);
    return launched;
}

namespace {
std::filesystem::path reset_code_path() { return game_data_dir() / "reset_code"; }
}  // namespace

bool keep_reset_code(uint32_t code) {
    const std::filesystem::path path = reset_code_path();
    char text[16];
    std::snprintf(text, sizeof text, "%08X\n", code);
    std::error_code error;
    if (write_data_file_atomically(path, text, &error)) return true;
    std::fprintf(stderr, "qilin_run: can't keep the reset code for the new start (%s): it starts as from cold\n", error.message().c_str());
    return false;
}

std::optional<uint32_t> take_reset_code() {
    const std::filesystem::path path = reset_code_path();
    std::error_code error;
    if (!std::filesystem::exists(path, error)) return std::nullopt;
    const auto written = std::filesystem::last_write_time(path, error);
    const bool fresh = !error && std::filesystem::file_time_type::clock::now() - written < std::chrono::minutes(2);
    std::optional<uint32_t> code;
    if (std::ifstream in(path); in && fresh) {
        std::string text;
        std::getline(in, text);
        char* end = nullptr;
        const unsigned long v = std::strtoul(text.c_str(), &end, 16);
        if (end && end != text.c_str() && v <= 0xFFFFFFFFul) code = static_cast<uint32_t>(v);
    }
    std::filesystem::remove(path, error);
    return code;
}

void restart_process() {
#if defined(QILIN_ANDROID)
    // The process can't replace itself (the system started it, with Java in it): the activity
    // has the game started again in a new process, and this one ends.
    switch (ask_activity()) {
    case AppRestart::Started:
        std::fprintf(stderr, "qilin_run: the game starts again in a new process\n");
        std::fflush(nullptr);
        std::_Exit(0);
    case AppRestart::TooOften: {
        constexpr const char* kText = "The game asked to restart 3 times as it started, so it was stopped.\n\n"
                                      "On the start screen, Save troubleshooting log keeps the log (qilin_run.log) where you choose.";
        std::fprintf(stderr, "qilin_run: the game asked to restart 3 times as it started: it was stopped\n");
        if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Beat the Beat stopped", kText, nullptr))
            std::fprintf(stderr, "qilin_run: can't show the message: %s\n", SDL_GetError());
        return;
    }
    case AppRestart::Failed: break;
    }
    std::fprintf(stderr, "qilin_run: can't start the game again: the app didn't take the restart (%s)\n", SDL_GetError());
#elif defined(QILIN_IOS)
    // iOS lets no app start itself, nor a process of its own: the run ends, and the player is told
    // to open the game again, instead of it vanishing to the Home Screen at the HOME Menu's Reset.
    std::fprintf(stderr, "qilin_run: iOS doesn't let an app start itself again: the run ends\n");
    ios::tell("Beat the Beat",
              "The game was reset (the HOME Menu's Reset). iPadOS doesn't let an app start itself again: "
              "open Beat the Beat again from the Home Screen to play from the start.");
#else
    if (started_by_launcher()) std::_Exit(kExitRestart);  // the launcher starts the game again
#if defined(_WIN32)
    // A new process with this one's command line, working folder and standard handles (the log
    // and the launcher's pipes), then this one ends: its data folder lock goes with it, which the
    // new one waits for (lock_data_folder's 3 s).
    wchar_t exe[32768];
    const DWORD n = GetModuleFileNameW(nullptr, exe, DWORD(sizeof exe / sizeof exe[0]));
    if (n == 0 || n >= sizeof exe / sizeof exe[0]) {
        std::fprintf(stderr, "qilin_run: can't start the game again: its own file name isn't known (error %lu)\n",
                     static_cast<unsigned long>(GetLastError()));
        return;
    }
    // (Longer than MAX_PATH it needs the long form, a network folder's its own: a game in a deep folder
    // started, the launcher naming it so, and its first reset failed.)
    std::wstring self(exe, n);
    if (self.size() >= MAX_PATH && !self.starts_with(L"\\\\?\\"))
        self = self.starts_with(L"\\\\") ? L"\\\\?\\UNC\\" + self.substr(2) : L"\\\\?\\" + self;
    std::wstring line = GetCommandLineW();
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(self.c_str(), line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
        std::fprintf(stderr, "qilin_run: can't start the game again (error %lu)\n", static_cast<unsigned long>(GetLastError()));
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    std::fflush(nullptr);
    std::_Exit(0);
#else
    if (g_args.empty()) {
        std::fprintf(stderr, "qilin_run: can't start the game again: its command line wasn't kept\n");
        return;
    }
    // The same program, replacing this one (the same process: a launcher or a shell waiting on it
    // goes on waiting). The data folder's lock is opened close-on-exec, so it is free for the new start.
    std::string self;
#if defined(__APPLE__)
    char path[4096];
    uint32_t size = sizeof path;
    if (_NSGetExecutablePath(path, &size) == 0) self = path;
#else
    char path[4096];
    const ssize_t got = readlink("/proc/self/exe", path, sizeof path - 1);
    if (got > 0) self.assign(path, static_cast<size_t>(got));
#endif
    std::vector<char*> argv;
    for (std::string& a : g_args) argv.push_back(a.data());
    argv.push_back(nullptr);
    std::fflush(nullptr);
    if (!self.empty()) execv(self.c_str(), argv.data());
    execvp(argv[0], argv.data());  // (no path of its own: as the shell found it)
    std::fprintf(stderr, "qilin_run: can't start the game again: %s\n", std::strerror(errno));
#endif
#endif
}

}  // namespace qilin::rt
