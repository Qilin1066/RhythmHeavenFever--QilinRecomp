// The crash handler (report.hpp): signals on POSIX, the unhandled-exception
// filter on Windows, and std::terminate; Punch-Out's and Mario Kart's
// report.cpp for this runtime. What it does isn't async-signal-safe
// (formatting, stdio), but the program is ending either way; a second fault
// inside the handler just ends it. It takes no lock the program uses (the
// thread that crashed may hold any of them), only its own, so two crashes'
// reports don't mix. Runtime code: no std::format.
#include "report.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <new>
#include <string>
#include <system_error>

#include "guest.hpp"
#include "machine.hpp"
#include "threads.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <csignal>
#include <io.h>
#else
#include <csignal>
#include <cstring>
#include <time.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <dlfcn.h>
#include <sys/ucontext.h>  // (ucontext.h itself wants _XOPEN_SOURCE there, for routines not used here)
#else
#include <link.h>
#include <ucontext.h>
#endif
#endif

namespace qilin::rt {

namespace {
thread_local const char* t_role = nullptr;

// An address in the guest's 4 GB (and the guard after it, machine.cpp's map_guest_memory) as the
// guest address it is: a lifted load or store gone outside the memory the console has (an
// unchecked build stops at no such access itself) faults there, and the host address alone said
// nothing of which guest address it was. Empty for any other address.
void guest_address(char* out, size_t n, const void* host) {
    out[0] = '\0';
    if (!g_mem || !host) return;
    const auto a = reinterpret_cast<uintptr_t>(host), base = reinterpret_cast<uintptr_t>(g_mem);
    if (a < base || a - base >= (uint64_t(1) << 32) + (64u << 10)) return;
    const uint64_t guest = a - base;
    if (guest >> 32) {
        std::snprintf(out, n, ", past the top of the guest's address space");
        return;
    }
    const auto g = static_cast<uint32_t>(guest);
    // Only MEM1 and MEM2 at their cached addresses are mapped; the console has more there.
    const char* place = g >= 0xC0000000u && g < 0xC1800000u   ? "MEM1's uncached mirror, which the runtime doesn't map"
                        : g >= 0xD0000000u && g < 0xD4000000u ? "MEM2's uncached mirror, which the runtime doesn't map"
                        : g >= 0xCC000000u && g < 0xCE000000u ? "the hardware registers, which lifted code doesn't reach"
                                                              : "not memory on the console";
    std::snprintf(out, n, ", guest address %08X: %s", static_cast<unsigned>(g), place);
}

void pause_a_moment() {
#if defined(_WIN32)
    Sleep(10);
#else
    timespec ts{0, 10'000'000L};
    nanosleep(&ts, nullptr);
#endif
}

// Where in which file an instruction's address is: the program or a library, and how far in. The
// address alone is another one at every start (the system loads programs somewhere else each time),
// so two players' reports of one crash had nothing in common, and it could be looked up in no build.
[[maybe_unused]] const char* file_name(const char* path) {
    const char* name = path;
    for (const char* p = path; *p; ++p)
        if (*p == '/' || *p == '\\') name = p + 1;
    return name;
}
void host_place(char* out, size_t n, const void* address) {
    const auto at = reinterpret_cast<uintptr_t>(address);
#if defined(_WIN32)
    HMODULE module = nullptr;
    char path[MAX_PATH];
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(address),
                           &module) &&
        module && GetModuleFileNameA(module, path, sizeof path) > 0) {
        std::snprintf(out, n, "%s+0x%llX (%p)", file_name(path), static_cast<unsigned long long>(at - reinterpret_cast<uintptr_t>(module)), address);
        return;
    }
#elif defined(__APPLE__)
    Dl_info info;
    if (dladdr(address, &info) && info.dli_fname && info.dli_fbase) {
        std::snprintf(out, n, "%s+0x%llX (%p)", file_name(info.dli_fname),
                      static_cast<unsigned long long>(at - reinterpret_cast<uintptr_t>(info.dli_fbase)), address);
        return;
    }
#else
    struct Search {
        uintptr_t at;
        char* out;
        size_t n;
    } search{at, out, n};
    const auto look = [](dl_phdr_info* info, size_t, void* p) {
        const Search& s = *static_cast<const Search*>(p);
        for (int i = 0; i < int(info->dlpi_phnum); ++i) {
            const auto& part = info->dlpi_phdr[i];
            if (part.p_type != PT_LOAD || s.at < info->dlpi_addr + part.p_vaddr || s.at - info->dlpi_addr - part.p_vaddr >= part.p_memsz) continue;
            std::snprintf(s.out, s.n, "%s+0x%llX (%p)", info->dlpi_name && *info->dlpi_name ? file_name(info->dlpi_name) : "the program",
                          static_cast<unsigned long long>(s.at - info->dlpi_addr), reinterpret_cast<const void*>(s.at));
            return 1;
        }
        return 0;
    };
    if (dl_iterate_phdr(look, &search)) return;
#endif
    std::snprintf(out, n, "%p", address);
}

// What a player can do about it, after a refusal of the system's.
constexpr const char* kNoMemoryLeft = "the computer has no memory left for the game. Close other programs, then start it again";

[[noreturn]] void on_terminate() {
    const char* what = "an error nothing caught (std::terminate)";
    // The message is made in a buffer of its own, not on the heap: a terminate often comes from an
    // allocation that failed (std::bad_alloc) or a heap gone bad, where building it with
    // std::string allocated again and the report crashed or hung in its place.
    static char text[512];
    if (const std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::bad_alloc&) {
            what = kNoMemoryLeft;
        } catch (const std::system_error& x) {
            const bool thread = x.code() == std::errc::resource_unavailable_try_again || x.code() == std::errc::not_enough_memory;
            std::snprintf(text, sizeof text, "%s%s", thread ? "the system gave the game no more threads or memory. Close other programs, then start it again: "
                                                            : "an exception nothing caught: ", x.what());
            what = text;
        } catch (const std::exception& x) {
            std::snprintf(text, sizeof text, "an exception nothing caught: %s", x.what());
            what = text;
        } catch (const Stop& s) {
            // The runtime's own: a stop, the game's end or a guest thread's end thrown on a thread
            // that has nothing to catch it (one the runtime started for itself, or a destructor's
            // way out). It was "an exception nothing caught", with nothing to say which.
            std::snprintf(text, sizeof text, "a stop nothing caught (kind %u, at %08X, value %08X)", static_cast<unsigned>(s.kind), s.pc,
                          s.value);
            what = text;
        } catch (const Exit& end) {
            std::snprintf(text, sizeof text, "the game's end (status %d) where nothing could end the program", end.code);
            what = text;
        } catch (const ThreadEnd&) {
            what = "a guest thread's end outside its host thread";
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
LPTOP_LEVEL_EXCEPTION_FILTER g_previous_filter = nullptr;  // the C runtime's (install_crash_handler)
#endif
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
                       // A breakpoint instruction or a failed assertion (__debugbreak, int 3, int 2c) with no
                       // debugger attached: a check in the program (or a library) gave up.
                       : r.ExceptionCode == EXCEPTION_BREAKPOINT            ? "a breakpoint (a failed check in the program)"
                       : r.ExceptionCode == 0xC0000420u                     ? "a failed assertion"
                       : r.ExceptionCode == EXCEPTION_ARRAY_BOUNDS_EXCEEDED ? "an index out of bounds"
                       : r.ExceptionCode == EXCEPTION_FLT_DIVIDE_BY_ZERO    ? "a floating-point division by zero"
                       : r.ExceptionCode == EXCEPTION_FLT_INVALID_OPERATION ? "an invalid floating-point operation"
                       : r.ExceptionCode == EXCEPTION_FLT_OVERFLOW          ? "a floating-point overflow"
                       : r.ExceptionCode == EXCEPTION_FLT_UNDERFLOW         ? "a floating-point underflow"
                       : r.ExceptionCode == EXCEPTION_FLT_INEXACT_RESULT    ? "an inexact floating-point result"
                       : r.ExceptionCode == EXCEPTION_FLT_DENORMAL_OPERAND  ? "a denormal floating-point operand"
                       : r.ExceptionCode == EXCEPTION_FLT_STACK_CHECK       ? "a floating-point stack fault"
                                                                            : "an exception";
    char what[600], where[MAX_PATH + 48];
    host_place(where, sizeof where, r.ExceptionAddress);
    // The access's kind: 0 a read, 1 a write, 8 running code there (a call through a pointer gone
    // wrong: data execution prevention), which was said as a read. A page that couldn't be read
    // in (a disc file or the program on a drive that went away) has the address too.
    if ((r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION || r.ExceptionCode == EXCEPTION_IN_PAGE_ERROR) && r.NumberParameters >= 2) {
        char guest[128];
        guest_address(guest, sizeof guest, reinterpret_cast<void*>(r.ExceptionInformation[1]));
        std::snprintf(what, sizeof what, "%s (%s address %p%s) at %s", kind,
                      r.ExceptionInformation[0] == 1   ? "writing"
                      : r.ExceptionInformation[0] == 8 ? "running code at"
                                                       : "reading",
                      reinterpret_cast<void*>(r.ExceptionInformation[1]), guest, where);
    }
    else
        std::snprintf(what, sizeof what, "%s (code %08lX) at %s", kind, static_cast<unsigned long>(r.ExceptionCode), where);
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
    // A bus error's too: a misaligned access, an address with nothing behind it, or a mapped file
    // whose end the access is past (a file cut short, or on a drive that went away).
    const char* detail = sig == SIGSEGV && code == SEGV_MAPERR   ? ", nothing mapped there"
                         : sig == SIGSEGV && code == SEGV_ACCERR ? ", not allowed there"
                         : sig == SIGBUS && code == BUS_ADRALN   ? ", misaligned"
                         : sig == SIGBUS && code == BUS_ADRERR   ? ", no such address"
                         : sig == SIGBUS && code == BUS_OBJERR   ? ", past the end of a mapped file"
                         : sig == SIGFPE && code == FPE_INTDIV   ? ", an integer division by zero"
                         : sig == SIGFPE && code == FPE_INTOVF   ? ", an integer overflow"
                         // A floating-point trap (only where the program turned traps on) and an
                         // illegal instruction's kind, which were said with no word of which.
                         : sig == SIGFPE && code == FPE_FLTDIV   ? ", a floating-point division by zero"
                         : sig == SIGFPE && code == FPE_FLTOVF   ? ", a floating-point overflow"
                         : sig == SIGFPE && code == FPE_FLTUND   ? ", a floating-point underflow"
                         : sig == SIGFPE && code == FPE_FLTRES   ? ", an inexact floating-point result"
                         : sig == SIGFPE && code == FPE_FLTINV   ? ", an invalid floating-point operation"
                         : sig == SIGILL && code == ILL_ILLOPC   ? ", an instruction this processor doesn't have"
                         : sig == SIGILL && code == ILL_PRVOPC   ? ", a privileged instruction"
                         : sig == SIGILL && code == ILL_ILLTRP   ? ", an illegal trap"
                                                                 : "";
    char guest[128] = "";
    if (sig == SIGSEGV || sig == SIGBUS) guest_address(guest, sizeof guest, info ? info->si_addr : nullptr);
    char what[700];
    if (const void* pc = sig == SIGABRT ? nullptr : fault_pc(context)) {
        char where[320];
        host_place(where, sizeof where, pc);
        std::snprintf(what, sizeof what, "%s (address %p%s%s) at %s", kind, info ? info->si_addr : nullptr, detail, guest, where);
    } else
        std::snprintf(what, sizeof what, "%s (address %p%s%s)", kind, info ? info->si_addr : nullptr, detail, guest);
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

namespace {
std::atomic_flag g_reporting = ATOMIC_FLAG_INIT;  // a report is being written
thread_local bool t_reporting = false;           // by this thread

// A report that doesn't finish: the handler isn't async-signal-safe, and a lock the crashed thread
// held (the C library's, the heap's, the log copy's) can stop it for good. The game then hung
// instead of ending, with the window up and no report, and a second thread that crashed waited for
// the first's report for ever. A report not done in kReportSeconds ends the program with a line
// written straight to the log's descriptor (no lock, no formatting): exit status 70.
constexpr unsigned kReportSeconds = 10;
constexpr char kReportStuck[] = "\nqilin_run: the crash report didn't finish (it is stuck on something the crash left held): the program ends\n";
#if defined(_WIN32)
HANDLE g_watchdog = nullptr, g_report_done = nullptr;  // set as a report begins, and as it ends
DWORD WINAPI watchdog_main(void*) {
    for (;;) {
        WaitForSingleObject(g_watchdog, INFINITE);
        if (WaitForSingleObject(g_report_done, kReportSeconds * 1000) != WAIT_TIMEOUT) continue;  // it finished
        break;
    }
    const intptr_t h = _get_osfhandle(2);
    DWORD written = 0;
    if (h != -1 && h != -2) WriteFile(reinterpret_cast<HANDLE>(h), kReportStuck, DWORD(sizeof kReportStuck - 1), &written, nullptr);
    TerminateProcess(GetCurrentProcess(), 70);
    return 0;
}
void arm_watchdog() {
    if (g_watchdog) SetEvent(g_watchdog);
}
void disarm_watchdog() {
    if (g_report_done) SetEvent(g_report_done);
}
void make_watchdog() {
    if (g_watchdog) return;
    // Made at start: a thread can't safely be started inside the handler (the system's loader lock
    // may be what the crash left held).
    g_watchdog = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_report_done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const HANDLE t = g_watchdog && g_report_done
                         ? CreateThread(nullptr, 64u << 10, watchdog_main, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr)
                         : nullptr;
    if (t) {
        CloseHandle(t);
        return;
    }
    if (g_watchdog) CloseHandle(g_watchdog);
    if (g_report_done) CloseHandle(g_report_done);
    g_watchdog = g_report_done = nullptr;
}
#else
void on_report_stuck(int) {
    const ssize_t written = write(2, kReportStuck, sizeof kReportStuck - 1);
    (void)written;
    _exit(70);
}
void arm_watchdog() { alarm(kReportSeconds); }  // (async-signal-safe; SIGALRM's handler: make_watchdog)
void disarm_watchdog() { alarm(0); }
void make_watchdog() {
    struct sigaction sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_report_stuck;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGALRM, &sa, nullptr);
}
#endif
}  // namespace

void report_crash(const char* what) {
    // One report at a time. Two threads that fault together (both reading a pointer gone bad)
    // wrote their reports into each other, line by line: the second waits, and the first ends
    // the program. A fault inside the report itself (the details reading memory that's gone)
    // ran the handler again on top of it, without end or with a garbled second report: it is
    // said in a line and the program ends.
    if (t_reporting) {
        std::fprintf(stderr, "qilin_run: crashed again while reporting it: %s\n", what);
        std::fflush(stderr);
        if (g_flush_log) g_flush_log();
        std::_Exit(70);
    }
    t_reporting = true;
    while (g_reporting.test_and_set(std::memory_order_acquire)) pause_a_moment();
    arm_watchdog();
    if (g_last_words) g_last_words();
    std::fprintf(stderr, "qilin_run: crashed: %s\n", what);
    if (t_role) std::fprintf(stderr, "qilin_run: on %s\n", t_role);
    if (g_build) std::fprintf(stderr, "qilin_run: build: %s\n", g_build);
    if (g_crash_details) g_crash_details();
    std::fflush(stderr);
    // A save the game had just closed, or a picture, still on its way to the disk on a thread that
    // did nothing wrong: the program's end lost it. (The watchdog covers this too: the report itself
    // takes a moment, this two seconds at most of its ten.)
    if (g_finish_files) g_finish_files();
    disarm_watchdog();
    if (g_show_crash) g_show_crash();
    // The lock stays held: every caller ends the program next. Released here, a second thread
    // that faulted with this one (waiting above) took it in the moment before the process ended
    // and wrote a second report after the first (CI saw it on macOS arm64);
    // it now waits until the end. (t_reporting stays set too: this thread faulting again on its
    // way out is said in a line rather than waiting on its own lock.)
}

void install_crash_handler() {
    make_watchdog();
#if defined(_WIN32)
#if defined(_MSC_VER)
    if (LPTOP_LEVEL_EXCEPTION_FILTER previous = SetUnhandledExceptionFilter(on_exception); previous != on_exception)
        g_previous_filter = previous;
#else
    SetUnhandledExceptionFilter(on_exception);  // (only Microsoft's runtime's filter is called on)
#endif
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
    // Not SA_RESETHAND: it put the default action back for the whole process as the first fault's
    // report began, so a second thread faulting a moment later (both reading the same pointer gone
    // bad) killed the program in the middle of the first report. Now the second waits for the first
    // (report_crash), and a fault inside the report (SA_NODEFER: the same signal too, as
    // SA_RESETHAND's own default action took it) is said and ends the program.
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;  // (on prepare_crash_stack's stack where the thread has one)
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
