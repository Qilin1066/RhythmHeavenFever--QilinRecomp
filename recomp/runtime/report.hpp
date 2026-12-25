// What a crash says (report.cpp; Punch-Out's and Mario Kart's report.cpp,
// for this runtime). A fault the runtime didn't catch itself (an access
// violation, an illegal instruction, a used-up stack) and an exception
// nothing caught (std::terminate) used to end the game with nothing in the
// log. install_crash_handler's handler writes what happened to stderr (the
// log, where the game has no console), with the host thread's role and, on a
// thread that runs the game's code, the guest's registers and call stack as
// last synced; then the process ends with exit status 70.
// Runtime code: no std::format.
#pragma once

// The platform the runtime is built for, as g_build names it: "<OS> <arch>"
// (the same words in every QilinRecomp's log).
#if defined(QILIN_ANDROID) || defined(__ANDROID__)
#define QILIN_BUILD_OS "Android"
#elif defined(QILIN_IOS)
#define QILIN_BUILD_OS "iOS"
#elif defined(_WIN32)
#define QILIN_BUILD_OS "Windows"
#elif defined(__APPLE__)
#define QILIN_BUILD_OS "macOS"
#else
#define QILIN_BUILD_OS "Linux"
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
#define QILIN_BUILD_ARCH "ARM64"
#elif defined(__x86_64__) || defined(_M_X64)
#define QILIN_BUILD_ARCH "x86-64"
#else
#define QILIN_BUILD_ARCH "?"
#endif
#define QILIN_BUILD_PLATFORM QILIN_BUILD_OS " " QILIN_BUILD_ARCH

namespace qilin::rt {

// Report crashes the program didn't catch, then end it (exit status 70).
// Also an exception nothing caught (std::terminate). Called once, at start,
// on the main thread (which gets prepare_crash_stack too).
void install_crash_handler();
// Room for the handler once this thread's stack has run out, so a stack
// overflow is reported too (the handler can't run on the stack that ran
// out): an alternate signal stack on POSIX, SetThreadStackGuarantee on
// Windows. Each thread that may overflow calls it once (every thread that
// runs guest code does: lifted calls nest as deeply as the guest's). It
// also gives the thread the std::terminate report, which Microsoft's
// runtime keeps per thread.
void prepare_crash_stack();
// What this host thread is, for a crash on it ("the render thread"): a
// string that lives as long as the program. Guest threads need none.
void set_thread_role(const char* role);
// Report a crash: `what`, this thread's role, then g_crash_details. The
// program's last report: the caller ends the program after it, and another
// thread's crash waits (unreported) for that end.
void report_crash(const char* what);
// More for the report, from the part that knows the guest (native.cpp's
// report_crash_context: this thread's guest registers and call stack);
// null in programs without one (the handler's own test).
inline void (*g_crash_details)() = nullptr;
// Called before a crash's or a stop's report (report_stop's): the log file
// takes them even past its cap (machine.cpp's log_last_words, set when the
// log is the file). Async-signal-safe; null where there is no such log.
inline void (*g_last_words)() = nullptr;
// The log's lines copied to the console (machine.cpp's flush_log), set once that copy runs: for
// parts that end the program with std::_Exit and don't link machine.cpp themselves (native.cpp
// in the unit tests). Null where there is no copy.
inline void (*g_flush_log)() = nullptr;
// Called last, once a crash's report is written: Windows' box for a player who started the game
// without the launcher (host_end.cpp). Null where nobody is to be shown one.
inline void (*g_show_crash)() = nullptr;
// Called once a crash's report is written, before the box and the end: waits, two seconds at most,
// for the saves and files other threads are writing (run.cpp). It takes no lock.
inline void (*g_finish_files)() = nullptr;
// The game, its version and the platform (run.cpp: "Beat the Beat: Rhythm Paradise QilinRecomp
// 0.21.5 (Windows x86-64)"), the log's first line and named in a crash's and a stop's report: one
// sent on its own says which build it came from.
inline const char* g_build = nullptr;

}  // namespace qilin::rt
