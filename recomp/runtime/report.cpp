// The crash handler (report.hpp): signals on POSIX, the unhandled-exception
// filter on Windows, and std::terminate; Punch-Out's and Mario Kart's
// report.cpp for this runtime. What it does isn't async-signal-safe
// (formatting, stdio), but the program is ending either way; SA_RESETHAND
// means a second fault inside the handler just ends it. It takes no lock:
// the thread that crashed may hold any of them. Runtime code: no std::format.
#include "report.hpp"

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <csignal>
#else
#include <csignal>
#include <cstring>
#endif

namespace qilin::rt {

namespace {
thread_local const char* t_role = nullptr;

[[noreturn]] void on_terminate() {
    const char* what = "an error nothing caught (std::terminate)";
    std::string text;
    if (const std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& x) {
            text = std::string("an exception nothing caught: ") + x.what();
            what = text.c_str();
        } catch (...) {
            what = "an exception nothing caught";
        }
    }
    report_crash(what);
    std::_Exit(70);
}

#if defined(_WIN32)
// abort() (an assert, a library giving up) and the C runtime's own fatal errors end the process
// with __fastfail, past the unhandled-exception filter: no report, and the log's last lines lost.
// These see them first.
void on_abort(int) {
    report_crash("an abort (abort() was called)");
    std::_Exit(70);
}
#if defined(_MSC_VER)
void on_invalid_parameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
    report_crash("an invalid argument to a C runtime function");
    std::_Exit(70);
}
void on_purecall() {
    report_crash("a call of a pure virtual function");
    std::_Exit(70);
}
#endif
LONG WINAPI on_exception(EXCEPTION_POINTERS* e) {
    const EXCEPTION_RECORD& r = *e->ExceptionRecord;
    // A C++ throw under GCC's or LLVM's runtime on Windows (MinGW, zig) is an SEH exception
    // whose code is 0x20474343 ("GCC" with bit 29: thrown, unwinding or forced unwinding in
    // the top byte). One that reaches this filter has no catch: the unwinder expects the
    // filter to continue it (mingw-w64's start-up filter, which this one replaces, does),
    // then returns, and the C++ runtime calls std::terminate, which reports it with its
    // message (on_terminate). Microsoft's runtime throws 0xE06D7363 and calls terminate itself.
    if ((r.ExceptionCode & 0x20FFFFFFu) == 0x20474343u && !(r.ExceptionFlags & EXCEPTION_NONCONTINUABLE))
        return EXCEPTION_CONTINUE_EXECUTION;
    const char* kind = r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION        ? "an access violation"
                       : r.ExceptionCode == EXCEPTION_STACK_OVERFLOW        ? "a stack overflow"
                       : r.ExceptionCode == EXCEPTION_ILLEGAL_INSTRUCTION   ? "an illegal instruction"
                       : r.ExceptionCode == EXCEPTION_INT_DIVIDE_BY_ZERO    ? "an integer division by zero"
                       : r.ExceptionCode == EXCEPTION_IN_PAGE_ERROR         ? "a page that couldn't be read in"
                       : r.ExceptionCode == 0xE06D7363u                     ? "a C++ exception nothing caught"
                                                                            : "an exception";
    char what[160];
    if (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2)
        std::snprintf(what, sizeof what, "%s (%s address %p) at %p", kind, r.ExceptionInformation[0] == 1 ? "writing" : "reading",
                      reinterpret_cast<void*>(r.ExceptionInformation[1]), r.ExceptionAddress);
    else
        std::snprintf(what, sizeof what, "%s (code %08lX) at %p", kind, static_cast<unsigned long>(r.ExceptionCode), r.ExceptionAddress);
    report_crash(what);
    std::_Exit(70);
}
#else
void on_signal(int sig, siginfo_t* info, void*) {
    const char* kind = sig == SIGSEGV ? "a segmentation fault"
                       : sig == SIGBUS ? "a bus error"
                       : sig == SIGILL ? "an illegal instruction"
                       : sig == SIGFPE ? "an arithmetic fault"
                                       : "an abort";
    char what[128];
    std::snprintf(what, sizeof what, "%s (address %p)", kind, info ? info->si_addr : nullptr);
    report_crash(what);
    std::_Exit(70);
}
#endif
}  // namespace

void set_thread_role(const char* role) {
    t_role = role;
#if defined(_WIN32)
    // Also the thread's description, which debuggers and QILIN_SAMPLE's report show
    // (SetThreadDescription: Windows 10 1607 and newer).
    using SetDescription = HRESULT(WINAPI*)(HANDLE, PCWSTR);
    static const auto set_description =
        reinterpret_cast<SetDescription>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
    wchar_t wide[128];
    if (set_description && MultiByteToWideChar(CP_UTF8, 0, role, -1, wide, 128) > 0) set_description(GetCurrentThread(), wide);
#endif
}

void report_crash(const char* what) {
    if (g_last_words) g_last_words();
    std::fprintf(stderr, "qilin_run: crashed: %s\n", what);
    if (t_role) std::fprintf(stderr, "qilin_run: on %s\n", t_role);
    if (g_build) std::fprintf(stderr, "qilin_run: build: %s\n", g_build);
    if (g_crash_details) g_crash_details();
    std::fflush(stderr);
}

void install_crash_handler() {
#if defined(_WIN32)
    SetUnhandledExceptionFilter(on_exception);
    std::signal(SIGABRT, on_abort);
#if defined(_MSC_VER)
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _set_invalid_parameter_handler(on_invalid_parameter);
    _set_purecall_handler(on_purecall);
#endif
#else
    struct sigaction sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_signal;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND | SA_ONSTACK;  // (on prepare_crash_stack's stack where the thread has one)
    sigemptyset(&sa.sa_mask);
    for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) sigaction(sig, &sa, nullptr);
#endif
    prepare_crash_stack();
}

void prepare_crash_stack() {
    // Microsoft's runtime keeps the terminate handler per thread (the
    // standard's is the program's): each thread that asks gets it.
    std::set_terminate(on_terminate);
#if defined(_WIN32)
    // What is left for the handler once the stack has overflowed: without it, a
    // report of the overflow would overflow again and end the program silently.
    ULONG reserve = 64u << 10;
    SetThreadStackGuarantee(&reserve);
#else
    struct AltStack {
        stack_t s{};
        AltStack() {
            s.ss_size = 64u << 10;
            s.ss_sp = std::malloc(s.ss_size);
            if (s.ss_sp && sigaltstack(&s, nullptr) != 0) std::free(s.ss_sp), s.ss_sp = nullptr;
        }
        ~AltStack() {  // the thread ends: the stack goes with it
            if (!s.ss_sp) return;
            stack_t off{};
            off.ss_flags = SS_DISABLE;
            sigaltstack(&off, nullptr);
            std::free(s.ss_sp);
        }
    };
    thread_local AltStack stack;
    (void)stack;
#endif
}

}  // namespace qilin::rt
