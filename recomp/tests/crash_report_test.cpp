// The crash handler writes a report (report.hpp), run by CTest once for each
// kind and judged by what it prints: a bad access on a named host thread, a
// stack overflow, which needs the handler's own stack (prepare_crash_stack),
// and an exception nothing caught. Punch-Out's test, for this runtime.
// "log": the log's 64 MiB cap (machine.cpp), with a crash's report still
// written to the file past it. "old-log": the run before's log kept as
// qilin_run.old.log while another program holds it for a moment.
// "old-log-stuck": one that can't be kept (qilin_run.old.log can't be
// replaced) is added to, not emptied.
// "guest-fault": an access to guest memory the runtime doesn't map (MEM1's uncached mirror), named
// in the report by its guest address. "two-faults": two threads faulting at once give one whole
// report, not two mixed (or the second ending the program in the middle of the first's).
// "saving": a file another thread is writing as this one crashes is waited for.
// "log-cleanup", after them (CTest's fixture, run however they ended): their
// folders and the 80 MiB file removed, which they can't do themselves (the
// log stays open until the process ends).
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>

#include "file_worker.hpp"
#include "guest.hpp"
#include "machine.hpp"
#include "report.hpp"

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
volatile bool g_stop = false;
volatile int g_sum = 0;
volatile int* volatile g_nowhere = nullptr;

#if defined(_MSC_VER)
__declspec(noinline)
#else
[[gnu::noinline]]
#endif
int deeper(int n) {
    volatile char frame[512];
    frame[0] = static_cast<char>(n);
    if (g_stop) return n;
    const int below = deeper(n + 1);  // (not a tail call: the frame is used after it)
    g_sum = g_sum + frame[0];
    return below + frame[0];
}
}  // namespace

std::filesystem::path log_cap_folder() { return std::filesystem::temp_directory_path() / "qilin_log_cap_test"; }
std::filesystem::path old_log_folder() { return std::filesystem::temp_directory_path() / "qilin_old_log_test"; }

// The last run's log held open by another program (a virus scanner reading it, sharing all but
// its removal) for 200 ms as this run starts: it is kept as qilin_run.old.log all the same.
// (Before, the rename failed at once and the new log's open emptied it.)
int old_log() {
    namespace fs = std::filesystem;
    const fs::path folder = old_log_folder();
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    const std::string before = "the run before's log\n";
    std::ofstream(folder / "qilin_run.log", std::ios::binary) << before;
#if defined(_WIN32)
    _putenv_s("BEATTHEBEAT_SAVE_DIR", folder.string().c_str());
    _putenv_s("QILIN_LOG", "");
    const HANDLE held = CreateFileW((folder / "qilin_run.log").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (held == INVALID_HANDLE_VALUE) {
        std::printf("FAIL the old log can't be held\n");
        return 1;
    }
    std::thread release([held] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CloseHandle(held);
    });
#else
    setenv("BEATTHEBEAT_SAVE_DIR", folder.c_str(), 1);
    unsetenv("QILIN_LOG");
#endif
    const bool logged = !qilin::rt::log_to_file().empty();
#if defined(_WIN32)
    release.join();
#endif
    std::ifstream in(folder / "qilin_run.old.log", std::ios::binary);
    const std::string kept((std::istreambuf_iterator<char>(in)), {});
    std::printf("%s the log is the file\n%s the run before's is qilin_run.old.log\n", logged ? "ok" : "FAIL", kept == before ? "ok" : "FAIL");
    return logged && kept == before ? 0 : 1;
}

std::filesystem::path stuck_log_folder() { return std::filesystem::temp_directory_path() / "qilin_stuck_log_test"; }

// The run before's log can't become qilin_run.old.log (a folder of that name here; a program
// holding it past the second's wait does the same): this run's log goes after it. (Before, the
// open emptied it: the only copy of a crash's report, perhaps.)
int stuck_log() {
    namespace fs = std::filesystem;
    const fs::path folder = stuck_log_folder();
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder / "qilin_run.old.log", ec);
    std::ofstream(folder / "qilin_run.old.log" / "in the way", std::ios::binary) << "a file";
    const std::string before = "the run before's log\n";
    std::ofstream(folder / "qilin_run.log", std::ios::binary) << before;
#if defined(_WIN32)
    _putenv_s("BEATTHEBEAT_SAVE_DIR", folder.string().c_str());
    _putenv_s("QILIN_LOG", "");
#else
    setenv("BEATTHEBEAT_SAVE_DIR", folder.c_str(), 1);
    unsetenv("QILIN_LOG");
#endif
    const bool logged = !qilin::rt::log_to_file().empty();
    std::fputs("this run's line\n", stderr);
    std::ifstream in(folder / "qilin_run.log", std::ios::binary);
    const std::string log((std::istreambuf_iterator<char>(in)), {});
    const bool kept = log.starts_with(before) && log.find("this run's line") != std::string::npos;
    std::printf("%s the log is the file\n%s the run before's is still in it, this run's after\n", logged ? "ok" : "FAIL", kept ? "ok" : "FAIL");
    return logged && kept ? 0 : 1;
}

// 80 MiB of lines, then a crash's report: the file stops near 64 MiB with
// the notice, and has the report after it.
int log_cap() {
    namespace fs = std::filesystem;
    const fs::path folder = log_cap_folder();
    std::error_code ec;
    fs::remove_all(folder, ec);  // (the last run's: its file was still open at its end)
#if defined(_WIN32)
    _putenv_s("BEATTHEBEAT_SAVE_DIR", folder.string().c_str());
    _putenv_s("QILIN_LOG", "");
    const char* nowhere = "NUL";
#else
    setenv("BEATTHEBEAT_SAVE_DIR", folder.c_str(), 1);
    unsetenv("QILIN_LOG");
    const char* nowhere = "/dev/null";
#endif
    // The console copy goes nowhere: 80 MiB isn't for CTest's output.
    if (!std::freopen(nowhere, "w", stderr)) return 2;
    if (qilin::rt::log_to_file().empty()) {
        std::printf("FAIL the log can't be the file\n");
        return 1;
    }
    const std::string line = std::string(64 * 1024 - 1, 'x') + '\n';  // (long lines: stderr is unbuffered)
    for (int chunk = 0; chunk < 8; ++chunk) {  // 10 MiB at a time; the size is looked at every 100 ms
        for (int i = 0; i < 10 * 16; ++i) std::fwrite(line.data(), 1, line.size(), stderr);
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
    }
    std::fprintf(stderr, "the last ordinary line\n");
    qilin::rt::report_crash("the test's report");
    qilin::rt::flush_log();
    std::ifstream in(folder / "qilin_run.log", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
        if (!ok) ++failures;
    };
    const size_t notice = text.find("the log has reached 64 MiB"), report = text.find("qilin_run: crashed: the test's report");
    check(text.size() >= (size_t(64) << 20) && text.size() < (size_t(76) << 20), "the file stops near 64 MiB");
    check(notice != std::string::npos, "with a notice");
    check(report != std::string::npos && report > notice, "a crash's report is in it after the cap");
    check(text.find("the last ordinary line") == std::string::npos, "ordinary lines after the cap aren't");
    return failures ? 1 : 0;
}

int main(int argc, char** argv) {
    namespace rt = qilin::rt;
    if (argc != 2) {
        std::fprintf(stderr,
                     "usage: qilin_crash_report_test overflow|fault|saving|guest-fault|two-faults|stuck-report|exception|abort|log|old-log|old-log-stuck|log-cleanup\n");
        return 2;
    }
    if (std::strcmp(argv[1], "log") == 0) return log_cap();
    if (std::strcmp(argv[1], "old-log") == 0) return old_log();
    if (std::strcmp(argv[1], "old-log-stuck") == 0) return stuck_log();
    if (std::strcmp(argv[1], "log-cleanup") == 0) {
        for (const std::filesystem::path& folder : {log_cap_folder(), old_log_folder(), stuck_log_folder()}) {
            std::error_code ec;
            std::filesystem::remove_all(folder, ec);
            if (ec || std::filesystem::exists(folder, ec)) {
                std::printf("FAIL %s can't be removed: %s\n", folder.string().c_str(), ec.message().c_str());
                return 1;
            }
        }
        return 0;
    }
    rt::install_crash_handler();
    rt::g_build = "the test's build 1.2.3";  // (named in the report)
    rt::g_crash_details = [] { std::fprintf(stderr, "qilin_run: (the details)\n"); };
    // A file another thread is writing as this one crashes: it is waited for.
    if (std::strcmp(argv[1], "saving") == 0) {
        static qilin::host::FileWorker* const files = new qilin::host::FileWorker;
        rt::g_finish_files = [] { (void)files->settle(std::chrono::seconds(5)); };
        static std::atomic<bool> writing{false};
        files->post([] {
            writing = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            std::fprintf(stderr, "qilin_run: (the file is written)\n");
            return std::string();
        });
        while (!writing) std::this_thread::yield();
        *g_nowhere = 1;
        std::printf("FAIL the fault was not taken\n");
        return 1;
    }
    // A report that can't finish (here its details wait for ever, as on a lock the crash left
    // held): the program ends all the same, with a line saying so, rather than hanging.
    if (std::strcmp(argv[1], "stuck-report") == 0) {
        rt::g_crash_details = [] {
            std::fprintf(stderr, "qilin_run: (the details)\n");
            for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
        };
        std::thread([] {
            rt::set_thread_role("the test's thread");
            rt::prepare_crash_stack();
            *g_nowhere = 1;
        }).join();
        std::printf("FAIL the fault was not taken\n");
        return 1;
    }
    if (std::strcmp(argv[1], "guest-fault") == 0) {
        if (!rt::map_guest_memory()) {
            std::printf("FAIL guest memory can't be mapped\n");
            return 1;
        }
        std::thread([] {
            rt::set_thread_role("the test's thread");
            rt::prepare_crash_stack();
            *static_cast<volatile uint8_t*>(rt::g_mem + 0xC0001234u) = 1;  // MEM1's uncached mirror: not mapped
        }).join();
        std::printf("FAIL the fault was not taken\n");
        return 1;
    }
    if (std::strcmp(argv[1], "two-faults") == 0) {
        static std::atomic<int> ready{0};
        const auto fault = [] {
            rt::set_thread_role("the test's thread");
            rt::prepare_crash_stack();
            ready.fetch_add(1);
            while (ready.load() < 2) {
            }
            *g_nowhere = 1;
        };
        std::thread a(fault), b(fault);
        a.join();
        b.join();
        std::printf("FAIL the fault was not taken\n");
        return 1;
    }
    const bool overflow = std::strcmp(argv[1], "overflow") == 0, exception = std::strcmp(argv[1], "exception") == 0;
    const bool abort_call = std::strcmp(argv[1], "abort") == 0;
    std::thread([overflow, exception, abort_call] {
        rt::set_thread_role("the test's thread");
        rt::prepare_crash_stack();
        if (abort_call) std::abort();
        if (exception) throw std::runtime_error("the test's exception");
        if (overflow) g_sum = deeper(0);
        else *g_nowhere = 1;
    }).join();
    std::printf("FAIL the fault was not taken\n");
    return 1;
}
