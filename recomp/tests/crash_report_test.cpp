// The crash handler writes a report (report.hpp), run by CTest once for each
// kind and judged by what it prints: a bad access on a named host thread, a
// stack overflow, which needs the handler's own stack (prepare_crash_stack),
// and an exception nothing caught. Punch-Out's test, for this runtime.
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <thread>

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

int main(int argc, char** argv) {
    namespace rt = qilin::rt;
    if (argc != 2) {
        std::fprintf(stderr, "usage: qilin_crash_report_test overflow|fault|exception\n");
        return 2;
    }
    rt::install_crash_handler();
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
