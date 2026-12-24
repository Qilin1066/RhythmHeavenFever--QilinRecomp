// The game ending other than by its window or its menu (host_end.hpp). Runtime code: no std::format.
#include "host_end.hpp"

#include <atomic>
#include <cstddef>

#include "path.hpp"
#include "report.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif !defined(QILIN_IOS) && !defined(QILIN_ANDROID)
#include <csignal>
#include <unistd.h>
#endif

namespace qilin::rt::host {

namespace {
std::atomic<int> g_quits{0};
std::atomic<bool> g_soon{false};

#if defined(_WIN32)
BOOL WINAPI on_console_event(DWORD event) {
    const int before = g_quits.fetch_add(1);
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) return before < 2;  // (a third: the main loop isn't answering, and Windows ends it)
    g_soon.store(true);
    // Windows ends the process as soon as this returns: the main loop ends it first, within the 5 s
    // the system gives.
    Sleep(4800);
    return TRUE;
}

wchar_t g_crash_text[1024];
HANDLE g_box_up = nullptr;
DWORD WINAPI crash_box(void*) {
    SetEvent(g_box_up);
    MessageBoxW(nullptr, g_crash_text, L"Beat the Beat stopped", MB_OK | MB_ICONERROR | MB_SETFOREGROUND | MB_TOPMOST);
    return 0;
}
// On a thread of its own: the one that crashed may hold the window's messages, or have no stack left
// for a box. A thread the system won't start any more (what the crash left held) is waited for a
// moment only.
void show_crash() {
    const HANDLE box = CreateThread(nullptr, 256u << 10, crash_box, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (box && WaitForSingleObject(g_box_up, 5000) == WAIT_OBJECT_0) WaitForSingleObject(box, INFINITE);
}
#elif !defined(QILIN_IOS) && !defined(QILIN_ANDROID)
void on_hang_up(int) {
    if (g_quits.fetch_add(1) >= 2) _exit(130);  // a third: the main loop isn't answering
}
#endif
}  // namespace

void catch_host_quits() {
#if defined(_WIN32)
    SetConsoleCtrlHandler(on_console_event, TRUE);
#elif !defined(QILIN_IOS) && !defined(QILIN_ANDROID)
    struct sigaction action {};
    action.sa_handler = on_hang_up;
    sigemptyset(&action.sa_mask);
    sigaction(SIGHUP, &action, nullptr);
#endif
}
int host_quits() { return g_quits.load(); }
bool host_quit_soon() { return g_soon.load(); }

void show_crashes([[maybe_unused]] const std::string& log) {
#if defined(_WIN32)
    // The text is made now: at the crash there may be no memory to make it with.
    const std::wstring text = utf8_to_utf16<wchar_t>(
        "The game crashed.\n\n" +
        (log.empty() ? std::string("This run's log went to the console only (QILIN_LOG=console, or no data folder).")
                     : "What happened is in the log: " + log + "\nIt is kept until the next start. Send it with a report."));
    const size_t n = text.size() < 1023 ? text.size() : 1023;
    text.copy(g_crash_text, n);
    g_crash_text[n] = 0;
    g_box_up = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (g_box_up) g_show_crash = show_crash;
#endif
}

}  // namespace qilin::rt::host
