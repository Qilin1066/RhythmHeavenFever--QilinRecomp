// The crash handler writes a report (report.hpp), run by CTest once for each
// kind and judged by what it prints: a bad access on a named host thread, a
// stack overflow, which needs the handler's own stack (prepare_crash_stack),
// and an exception nothing caught. Punch-Out's test, for this runtime.
// "log": the log's 64 MiB cap (machine.cpp), with a crash's report still
// written to the file past it. "log-cleanup", after it (CTest's fixture, run
// however "log" ended): its folder and the 80 MiB file removed, which "log"
// can't do itself (the log stays open until the process ends).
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

#include "machine.hpp"
#include "report.hpp"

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
        std::fprintf(stderr, "usage: qilin_crash_report_test overflow|fault|exception|log\n");
        return 2;
    }
    if (std::strcmp(argv[1], "log") == 0) return log_cap();
    if (std::strcmp(argv[1], "log-cleanup") == 0) {
        std::error_code ec;
        std::filesystem::remove_all(log_cap_folder(), ec);
        if (ec || std::filesystem::exists(log_cap_folder(), ec)) {
            std::printf("FAIL %s can't be removed: %s\n", log_cap_folder().string().c_str(), ec.message().c_str());
            return 1;
        }
        return 0;
    }
    rt::install_crash_handler();
    rt::g_build = "the test's build 1.2.3";  // (named in the report)
    rt::g_crash_details = [] { std::fprintf(stderr, "qilin_run: (the details)\n"); };
    const bool overflow = std::strcmp(argv[1], "overflow") == 0, exception = std::strcmp(argv[1], "exception") == 0;
    std::thread([overflow, exception] {
        rt::set_thread_role("the test's thread");
        rt::prepare_crash_stack();
        if (exception) throw std::runtime_error("the test's exception");
        if (overflow) g_sum = deeper(0);
        else *g_nowhere = 1;
    }).join();
    std::printf("FAIL the fault was not taken\n");
    return 1;
}
