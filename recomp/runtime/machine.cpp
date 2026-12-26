#include "machine.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <cerrno>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#include "path.hpp"
#include "qilin/host/thread_priority.hpp"
#include "report.hpp"
#include "settings.hpp"

#if defined(_WIN32)
#include <windows.h>
#include "multimedia_class.hpp"
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <share.h>
#include <sys/stat.h>
#include <dwmapi.h>
#include <timeapi.h>

#include <chrono>
#else
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#endif

namespace qilin::rt {

void fine_timers() {
#if defined(_WIN32)
    // Windows rounds short waits up to its 15.6 ms tick by default; the
    // audio clock needs 3 ms (the setting lasts until the process exits).
    timeBeginPeriod(1);
    // Windows 11 throttles a process whose window is hidden, minimised or
    // covered: slower cores (EcoQoS) and its timer request ignored. The
    // game's clock keeps running whether it's seen or not, so the audio
    // would break up. Opt out of both.
    PROCESS_POWER_THROTTLING_STATE p{};
    p.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    p.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    p.StateMask = 0;  // neither
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &p, sizeof p);  // older Windows: refused, harmless
#endif
}

void run_above_background() {
    // QILIN_PRIORITY=normal keeps the process at normal priority (any case, spaces around it);
    // anything else is said, not silently taken as the default.
    if (const char* e = std::getenv("QILIN_PRIORITY"); e && *e) {
        std::string v(e);
        v.erase(0, v.find_first_not_of(" \t"));
        v.erase(v.find_last_not_of(" \t") + 1);
        for (char& ch : v) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (v == "normal") {  // (thread_priority.hpp, which the threads ask, knows it so written)
#if defined(_WIN32)
            _putenv_s("QILIN_PRIORITY", "normal");
#else
            setenv("QILIN_PRIORITY", "normal", 1);
#endif
            return;
        }
        if (v != "above_normal" && v != "above")
            std::fprintf(stderr, "qilin_run: QILIN_PRIORITY=%s isn't \"normal\": the process runs above normal\n", e);
    }
#if defined(_WIN32)
    if (!SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS))
        std::fprintf(stderr, "qilin_run: the process's priority stays normal (error %lu)\n", static_cast<unsigned long>(GetLastError()));
#endif
}

bool display_vblank(uint64_t& vblank_ns, uint64_t& period_ns) {
#if defined(_WIN32)
    // The compositor's timing: the last vblank and the refresh period, on
    // the performance counter. Read with the counter's present value and the
    // steady clock's, so the vblank lands on the steady clock however the
    // C++ library scales the counter.
    DWM_TIMING_INFO ti{};
    ti.cbSize = sizeof ti;
    if (FAILED(DwmGetCompositionTimingInfo(nullptr, &ti)) || ti.qpcRefreshPeriod == 0) return false;
    LARGE_INTEGER freq, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    const auto steady = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    const double ns_per_tick = 1e9 / double(freq.QuadPart);
    const double ago = double(int64_t(now.QuadPart) - int64_t(ti.qpcVBlank)) * ns_per_tick;  // negative: a vblank ahead
    vblank_ns = uint64_t(int64_t(steady) - int64_t(ago));
    period_ns = uint64_t(double(ti.qpcRefreshPeriod) * ns_per_tick);
    return period_ns > 0;
#else
    (void)vblank_ns, (void)period_ns;
    return false;
#endif
}

namespace {
// The console's copy of the log (log_to_file): stderr writes the file, and
// what is new in the file is copied to the console the program was started
// with, by a thread of its own and by flush_log. One copy at a time: the
// flag, not a mutex (flush_log runs in the crash handler too).
int g_console = -1, g_log_read = -1;
std::atomic_flag g_copying = ATOMIC_FLAG_INIT;

#if defined(_WIN32)
long os_read(int fd, char* p, size_t n) { return _read(fd, p, unsigned(n)); }
long os_write(int fd, const char* p, size_t n) { return _write(fd, p, unsigned(n)); }
void os_close(int fd) { _close(fd); }
void pause_ms(unsigned ms) { Sleep(ms); }
#else
long os_read(int fd, char* p, size_t n) { return long(read(fd, p, n)); }
long os_write(int fd, const char* p, size_t n) { return long(write(fd, p, n)); }
void os_close(int fd) { close(fd); }
void pause_ms(unsigned ms) {
    timespec ts{0, long(ms) * 1000000L};
    nanosleep(&ts, nullptr);  // (allowed in a signal handler)
}
#endif

// What the log has gained since the last copy, onto the console; false if
// another copy is under way.
bool copy_to_console() {
    if (g_copying.test_and_set(std::memory_order_acquire)) return false;
    char buf[4096];
    for (;;) {
        const long n = os_read(g_log_read, buf, sizeof buf);
        if (n <= 0) break;
        for (long at = 0; at < n;) {
            const long w = os_write(g_console, buf + at, size_t(n - at));
            if (w <= 0) break;  // the console has gone: the file still has it
            at += w;
        }
    }
    g_copying.clear(std::memory_order_release);
    return true;
}

// The log stops taking ordinary lines at kLogMost (Billy Hatcher's, Mario
// Kart's, Punch-Out!!'s and Wii Sports/Play's 64 MiB): a game left running
// with a message a frame can't fill the disk. stderr is the file itself here,
// written by every fprintf, so the size is watched instead: past the cap
// stderr is turned to the console (else to nowhere), and turned back to the
// file for a stop or a crash (log_last_words), so those are still in it.
constexpr int64_t kLogMost = int64_t(64) << 20;
int g_log_file = -1;       // the file, kept while stderr is turned away
int g_log_elsewhere = -1;  // where stderr goes past the cap
std::atomic<bool> g_log_full{false};

int stderr_fd() {
#if defined(_WIN32)
    return _fileno(stderr);
#else
    return fileno(stderr);
#endif
}

int64_t file_size(int fd) {
#if defined(_WIN32)
    struct _stat64 st;
    return _fstat64(fd, &st) == 0 ? int64_t(st.st_size) : -1;
#else
    struct stat st;
    return fstat(fd, &st) == 0 ? int64_t(st.st_size) : -1;
#endif
}

int os_dup(int fd) {
#if defined(_WIN32)
    return _dup(fd);
#else
    return fcntl(fd, F_DUPFD_CLOEXEC, 3);
#endif
}

int os_dup2(int from, int to) {
#if defined(_WIN32)
    return _dup2(from, to);
#else
    return dup2(from, to);
#endif
}

int open_null() {
#if defined(_WIN32)
    int fd = -1;
    return _wsopen_s(&fd, L"NUL", _O_WRONLY | _O_BINARY | _O_NOINHERIT, _SH_DENYNO, 0) == 0 ? fd : -1;
#else
    return open("/dev/null", O_WRONLY | O_CLOEXEC);
#endif
}

// stderr's file, watched from here on (a thread of its own, a look every
// 100 ms); `console` is where the lines go past the cap, -1 for nowhere.
void watch_log_size(int console) {
    g_log_file = os_dup(stderr_fd());
    g_log_elsewhere = console >= 0 ? os_dup(console) : open_null();
    if (g_log_file < 0 || g_log_elsewhere < 0) return;  // (unwatched: as before)
    g_last_words = [] {  // (dup2 only: a crash handler's call)
        if (g_log_full.load(std::memory_order_acquire)) os_dup2(g_log_file, stderr_fd());
    };
    try {  // (no thread to be had: the log is unwatched, and the game starts all the same)
    std::thread([] {
        while (file_size(g_log_file) < kLogMost) pause_ms(100);
        static constexpr char kNotice[] = "qilin_run: the log has reached 64 MiB: what follows is only on the console (where there is one), but for a stop or a crash\n";
        os_write(g_log_file, kNotice, sizeof kNotice - 1);
        g_log_full.store(true, std::memory_order_release);
        os_dup2(g_log_elsewhere, stderr_fd());
    }).detach();
    } catch (const std::exception&) {
    }
}

// The log file, written from the start (truncated), or after the run
// before's (`append`: that log couldn't be kept as qilin_run.old.log). -1 if
// it can't be.
int open_log(const std::filesystem::path& path, bool append) {
#if defined(_WIN32)
    int fd = -1;
    // Text mode, as the file has always been (CR LF lines, for Notepad).
    if (_wsopen_s(&fd, path.c_str(), _O_WRONLY | _O_CREAT | (append ? _O_APPEND : _O_TRUNC) | _O_TEXT | _O_NOINHERIT, _SH_DENYNO,
                  _S_IREAD | _S_IWRITE) != 0)
        return -1;
    return fd;
#else
    return open(path.c_str(), O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC) | O_CLOEXEC, 0644);
#endif
}
}  // namespace

std::string log_to_file() {
    // Once a start: iOS's main asks first (ios.cpp's messages are logged
    // too), then qilin_run's.
    static const std::string once = []() -> std::string {
        // QILIN_LOG=console: the log stays on stderr only (scripted runs:
        // they leave the player's log alone).
        // In any case and with spaces around it, as the on/off variables are read; another word
        // is said (it was taken in silence as "the file", and a script meaning to keep the
        // player's log alone wrote over it).
        if (const char* log = std::getenv("QILIN_LOG"); log && *log) {
            std::string v(log);
            v.erase(0, v.find_first_not_of(" \t"));
            v.erase(v.find_last_not_of(" \t") + 1);
            for (char& ch : v) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (v == "console") return {};
            if (v != "file")
                std::fprintf(stderr, "qilin_run: QILIN_LOG=%s isn't \"console\" (or \"file\"): the log goes to the file\n", log);
        }
        const std::filesystem::path dir = game_data_dir();
        if (dir.empty()) return {};
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const std::filesystem::path path = dir / "qilin_run.log";
        // The run before's log is kept as qilin_run.old.log (Mario Kart's):
        // starting the game again to see whether a crash repeats would
        // otherwise destroy the only record of it. Waiting a moment for a log
        // that is held (a virus scanner or the indexer reading it as the last
        // run ended; move_data_file): a plain rename failed then, and the open
        // below emptied the only copy.
        // One held for longer (a log viewer or a scanner that doesn't share
        // its removal) is added to instead: emptied, the run before's log, a
        // crash's report in it perhaps, was lost. (Not one past half the cap:
        // added to, this run's lines would soon, or at once, go only to the
        // console, and runs that kept failing to move it would pile up.)
        std::error_code exists_error;
        const bool append = !move_data_file(path, dir / "qilin_run.old.log", true) && std::filesystem::exists(path, exists_error) &&
                            std::filesystem::file_size(path, exists_error) < std::uintmax_t(kLogMost / 2) && !exists_error;
#if defined(_WIN32)
        const HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
        if (!h || h == INVALID_HANDLE_VALUE || GetFileType(h) == FILE_TYPE_UNKNOWN) {
            // Started from a shortcut or Explorer there is no console: stderr
            // goes nowhere, and becomes the file.
            if (!_wfreopen(path.c_str(), append ? L"a" : L"w", stderr)) return {};
            std::setvbuf(stderr, nullptr, _IONBF, 0);  // every line reaches the file, a hang or a crash included
            if (append) std::fputs("qilin_run: the run before's log couldn't be kept as qilin_run.old.log (held by another program): it is above\n", stderr);
            watch_log_size(-1);
            return qilin::utf8_path(path);
        }
#endif
        // Not freopen: failing (the folder not writable, the disk full) it
        // closes stderr all the same, and every later message would be
        // written to a closed stream (Billy Hatcher's fix). The file is
        // opened first, then put under stderr's descriptor.
        const int fd = open_log(path, append);
        if (fd < 0) {
            std::fprintf(stderr, "qilin_run: the log %s can't be written: only here\n", qilin::utf8_path(path).c_str());
            return {};
        }
        std::fflush(stderr);
#if defined(_WIN32)
        // A console (or the launcher's pipe): it keeps the log's lines too,
        // copied from the file (the file first: a crash or a hang loses none
        // of them there).
        const int console = _dup(2);
        const int read_fd = [&] {
            int r = -1;
            return console >= 0 && _wsopen_s(&r, path.c_str(), _O_RDONLY | _O_BINARY | _O_NOINHERIT, _SH_DENYNO, 0) == 0 ? r : -1;
        }();
        if (console >= 0) _setmode(console, _O_BINARY);  // the file's CR LF as they are
        if (append && read_fd >= 0) _lseeki64(read_fd, 0, SEEK_END);  // the console has had the run before's
        // (With no way to copy it to the console, stderr stays the console.)
        const bool moved = (console < 0 || read_fd >= 0) && _dup2(fd, 2) == 0;
        _close(fd);
#else
#if defined(QILIN_IOS) || defined(QILIN_ANDROID)
        const int console = -1;  // nobody sees an app's stderr (Android's logcat doesn't take it either)
#else
        // A terminal (or the launcher's pipe) keeps the log's lines too,
        // copied from the file (the file first: a crash or a hang loses none
        // of them there).
        const int console = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 3);
#endif
        const int read_fd = console >= 0 ? open(path.c_str(), O_RDONLY | O_CLOEXEC) : -1;
        if (append && read_fd >= 0) lseek(read_fd, 0, SEEK_END);  // the terminal has had the run before's
        // (With no way to copy it to the terminal, stderr stays the terminal.)
        const bool moved = (console < 0 || read_fd >= 0) && dup2(fd, STDERR_FILENO) >= 0;
        close(fd);
#endif
        if (!moved) {
            if (console >= 0) os_close(console);
            if (read_fd >= 0) os_close(read_fd);
            return {};
        }
        std::setvbuf(stderr, nullptr, _IONBF, 0);  // every line reaches the file, a hang or a crash included
        watch_log_size(console);
        if (append) std::fputs("qilin_run: the run before's log couldn't be kept as qilin_run.old.log (held by another program): it is above\n", stderr);
        if (console >= 0 && read_fd >= 0) {
            g_console = console, g_log_read = read_fd;
            g_flush_log = flush_log;
            std::atexit(flush_log);  // a return from main; the program's own ends call flush_log
            try {
                std::thread([] {
                    for (;;) {
                        copy_to_console();
                        pause_ms(10);
                    }
                }).detach();
            } catch (const std::exception&) {  // (the console gets it all as the game ends: flush_log)
            }
        }
        return qilin::utf8_path(path);
    }();
    return once;
}

void flush_log() {
    if (g_console < 0) return;
    for (int i = 0; i < 200 && !copy_to_console(); ++i) pause_ms(1);  // the copying thread's turn first
}

void game_thread_started() {
#if defined(_WIN32)
    // The multimedia scheduler's "Games" class: the game's threads aren't
    // held back behind background work, so the retrace and the audio DMA
    // run when due. Each guest thread has its own host thread, so each asks.
    (void)join_multimedia_class(L"Games");  // (without the service: no change)
#endif
}

namespace {
#if defined(_WIN32)
unsigned __stdcall guest_thread_entry(void* arg) {
#else
void* guest_thread_entry(void* arg) {
#endif
    const std::unique_ptr<std::function<void()>> fn(static_cast<std::function<void()>*>(arg));
    prepare_crash_stack();  // lifted calls nest deep: a used-up stack is reported too
#if !defined(_WIN32)
    qilin::host::raise_this_thread(qilin::host::ThreadRole::game);
#endif
    (*fn)();
    return {};
}
}  // namespace

void start_guest_thread(std::function<void()> fn, bool wait) {
    auto arg = std::make_unique<std::function<void()>>(std::move(fn));
#if defined(_WIN32)
    // The size as the reservation, as the linker's /STACK (--stack) sets one.
    const uintptr_t h = _beginthreadex(nullptr, unsigned(kGuestStackBytes), guest_thread_entry, arg.get(),
                                       STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!h) throw std::system_error(errno, std::generic_category(), "cannot start a guest thread");
    arg.release();  // the thread owns it now
    if (wait) WaitForSingleObject(reinterpret_cast<HANDLE>(h), INFINITE);
    CloseHandle(reinterpret_cast<HANDLE>(h));
#else
    pthread_attr_t attr;
    if (const int e = pthread_attr_init(&attr)) throw std::system_error(e, std::generic_category(), "pthread_attr_init");
    int e = pthread_attr_setstacksize(&attr, kGuestStackBytes);
    pthread_t t{};
    if (!e) e = pthread_create(&t, &attr, guest_thread_entry, arg.get());
    pthread_attr_destroy(&attr);
    if (e) throw std::system_error(e, std::generic_category(), "cannot start a guest thread");
    arg.release();  // the thread owns it now
    if (wait) pthread_join(t, nullptr);
    else pthread_detach(t);
#endif
}

bool map_guest_memory() {
    // The guest's 4 GB and a guard after it that is never committed: an
    // access of up to 8 bytes at the very top of the space (a lifted load or
    // store near guest 0xFFFFFFFF, in an unchecked build) faults there
    // instead of running into whatever the host mapped next (Mario Kart's).
    constexpr uint64_t kSpace = (1ull << 32) + (64u << 10);
#if defined(_WIN32)
    // Windows has no overcommit: reserve the space, commit only the RAM.
    auto* base = static_cast<uint8_t*>(VirtualAlloc(nullptr, kSpace, MEM_RESERVE, PAGE_NOACCESS));
    if (!base) return false;
    if (!VirtualAlloc(base + kMem1, kMem1Bytes, MEM_COMMIT, PAGE_READWRITE) ||
        !VirtualAlloc(base + kMem2, kMem2Bytes, MEM_COMMIT, PAGE_READWRITE))
        return false;
#else
    void* p = mmap(nullptr, kSpace, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) return false;
    auto* base = static_cast<uint8_t*>(p);
    if (mprotect(base + kMem1, kMem1Bytes, PROT_READ | PROT_WRITE) != 0 ||
        mprotect(base + kMem2, kMem2Bytes, PROT_READ | PROT_WRITE) != 0)
        return false;
#endif
    g_mem = base;
    return true;
}

namespace {
uint32_t g_scratch_next = 0, g_scratch_end = 0;
}

void set_scratch(uint32_t lo, uint32_t hi) { g_scratch_next = lo, g_scratch_end = hi; }

uint32_t guest_alloc(uint32_t bytes, uint32_t align) {
    const uint32_t at = (g_scratch_next + align - 1) & ~(align - 1);
    if (!g_scratch_end || at + bytes > g_scratch_end) {
        std::fprintf(stderr, "qilin_run: the runtime's guest scratch (up to %08X) is used up\n", static_cast<unsigned>(g_scratch_end));
        throw Stop{Stop::Unsupported, 0, bytes};
    }
    g_scratch_next = at + bytes;
    std::memset(g_mem + at, 0, bytes);
    return at;
}

}  // namespace qilin::rt
