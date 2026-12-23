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
#if defined(__APPLE__)
#include <sys/ucontext.h>  // (ucontext.h itself wants _XOPEN_SOURCE there, for routines not used here)
#else
#include <ucontext.h>
#endif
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
LPTOP_LEVEL_EXCEPTION_FILTER g_previous_filter = nullptr;  // the C runtime's (install_crash_handler)
LONG WINAPI on_exception(EXCEPTION_POINTERS* e) {
    const EXCEPTION_RECORD& r = *e->ExceptionRecord;
#if defined(_MSC_VER)
    // Microsoft's C++ throw nothing caught (0xE06D7363): its runtime's own filter, replaced here,
    // is what makes it the current exception and calls std::terminate, whose report then says the
    // exception's message (on_terminate). Without it the report said only its code.
    if (r.ExceptionCode == 0xE06D7363u && g_previous_filter) return g_previous_filter(e);
#endif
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
                       : r.ExceptionCode == EXCEPTION_PRIV_INSTRUCTION      ? "a privileged instruction"
                       : r.ExceptionCode == EXCEPTION_DATATYPE_MISALIGNMENT ? "a misaligned access"
                       : r.ExceptionCode == EXCEPTION_INT_OVERFLOW          ? "an integer overflow (a division)"
                       : r.ExceptionCode == 0xC0000374u                     ? "a corrupted heap"
                       : r.ExceptionCode == 0xC0000409u                     ? "a corrupted stack (a buffer overrun found)"
                       : r.ExceptionCode == 0xE06D7363u                     ? "a C++ exception nothing caught"
                                                                            : "an exception";
    char what[200];
    // The access's kind: 0 a read, 1 a write, 8 running code there (a call through a pointer gone
    // wrong: data execution prevention), which was said as a read. A page that couldn't be read
    // in (a disc file or the program on a drive that went away) has the address too.
    if ((r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION || r.ExceptionCode == EXCEPTION_IN_PAGE_ERROR) && r.NumberParameters >= 2)
        std::snprintf(what, sizeof what, "%s (%s address %p) at %p", kind,
                      r.ExceptionInformation[0] == 1   ? "writing"
                      : r.ExceptionInformation[0] == 8 ? "running code at"
                                                       : "reading",
                      reinterpret_cast<void*>(r.ExceptionInformation[1]), r.ExceptionAddress);
    else
        std::snprintf(what, sizeof what, "%s (code %08lX) at %p", kind, static_cast<unsigned long>(r.ExceptionCode), r.ExceptionAddress);
    report_crash(what);
    std::_Exit(70);
}
#else
// Where the fault happened: the instruction's address from the interrupted context, as Windows'
// report gives it (si_addr is only the address the access was to). Null where it isn't known.
const void* fault_pc([[maybe_unused]] void* context) {
    if (!context) return nullptr;
    [[maybe_unused]] const auto* uc = static_cast<const ucontext_t*>(context);
#if defined(__APPLE__) && defined(__aarch64__)
    return reinterpret_cast<const void*>(uc->uc_mcontext->__ss.__pc);
#elif defined(__APPLE__) && defined(__x86_64__)
    return reinterpret_cast<const void*>(uc->uc_mcontext->__ss.__rip);
#elif defined(__linux__) && defined(__aarch64__)
    return reinterpret_cast<const void*>(uc->uc_mcontext.pc);
#elif defined(__linux__) && defined(__x86_64__) && defined(REG_RIP)
    return reinterpret_cast<const void*>(uc->uc_mcontext.gregs[REG_RIP]);
#else
    return nullptr;
#endif
}

void on_signal(int sig, siginfo_t* info, void* context) {
    const char* kind = sig == SIGSEGV ? "a segmentation fault"
                       : sig == SIGBUS ? "a bus error"
                       : sig == SIGILL ? "an illegal instruction"
                       : sig == SIGFPE ? "an arithmetic fault"
                       : sig == SIGTRAP ? "a trap (a failed check in the program)"
                                       : "an abort";
    // What kind of fault, where the system says (an unmapped address, or one the program may not
    // touch; an integer division by zero).
    const int code = info ? info->si_code : 0;
    const char* detail = sig == SIGSEGV && code == SEGV_MAPERR   ? ", nothing mapped there"
                         : sig == SIGSEGV && code == SEGV_ACCERR ? ", not allowed there"
                         : sig == SIGFPE && code == FPE_INTDIV   ? ", an integer division by zero"
                         : sig == SIGFPE && code == FPE_INTOVF   ? ", an integer overflow"
                                                                 : "";
    char what[192];
    if (const void* pc = sig == SIGABRT ? nullptr : fault_pc(context))
        std::snprintf(what, sizeof what, "%s (address %p%s) at %p", kind, info ? info->si_addr : nullptr, detail, pc);
    else
        std::snprintf(what, sizeof what, "%s (address %p%s)", kind, info ? info->si_addr : nullptr, detail);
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
    if (LPTOP_LEVEL_EXCEPTION_FILTER previous = SetUnhandledExceptionFilter(on_exception); previous != on_exception)
        g_previous_filter = previous;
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
    // SIGTRAP too: on ARM64 a trap instruction (a hardening check, __builtin_trap) raises it,
    // and the program ended with no report.
    for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP}) sigaction(sig, &sa, nullptr);
#if !defined(QILIN_IOS)
    // A launcher that closed (or crashed) while the game runs closes the pipe its
    // log goes to: the next write killed the game with SIGPIPE, mid-save perhaps.
    // Ignored, the write fails, which the log's console copy handles.
    std::signal(SIGPIPE, SIG_IGN);
#endif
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
