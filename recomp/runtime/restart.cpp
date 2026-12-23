// OSRestart's new start (restart.hpp). Runtime code: no std::format.
#include "restart.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "env_flag.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif !defined(QILIN_IOS) && !defined(QILIN_ANDROID)
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif

namespace qilin::rt {

namespace {
std::vector<std::string> g_args;  // qilin_run's arguments, as main had them
}  // namespace

void remember_command_line(int argc, char** argv) {
    g_args.clear();
    for (int i = 0; i < argc; ++i) g_args.emplace_back(argv[i] ? argv[i] : "");
}

bool started_by_launcher() {
    static const bool launched = flag_value(std::getenv("QILIN_LAUNCHED")).value_or(false);
    return launched;
}

void restart_process() {
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
    // An app is started by the system: the run ends as a quit, and the player opens it again.
    std::fprintf(stderr, "qilin_run: an app can't start itself again: the run ends\n");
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
    std::wstring line = GetCommandLineW();
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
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
