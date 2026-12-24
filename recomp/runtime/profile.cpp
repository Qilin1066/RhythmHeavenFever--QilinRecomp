// The profile's report (profile.hpp). Runtime code: no std::format.
#include "profile.hpp"
#include "env_flag.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

namespace qilin::rt {

namespace {

const auto g_start = std::chrono::steady_clock::now();

// QILIN_SAMPLE=1 (Windows): a sampling profiler. Every millisecond a thread
// looks at each of the process's other threads in turn; one that has used a
// millisecond of CPU time since it was last sampled (QueryThreadCycleTime) is
// paused, where it is read and it is let go on, so a sample is a millisecond
// of CPU time (as the GameCube recomps' profilers count). One found waiting in
// a system call keeps its time for when it is next found running
// (in_system_call). The report names the hottest functions from the debug
// symbols (a build with QILIN_DEBUG_SYMBOLS). Nothing is allocated while a
// thread is paused (it may hold the heap's lock). Threads with no millisecond
// to give, or found in the OS's waits, count as idle, apart. Each sample keeps
// its thread, so the report also gives each busy thread's share and its own
// hottest functions, the thread named by its description (set_thread_role's)
// or else by the function it started in.
#if defined(_WIN32)
std::mutex g_sample_lock;
std::unordered_map<uint64_t, uint64_t> g_samples;  // the thread's slot in the top 8 bits, the address below -> samples
std::vector<std::pair<DWORD, HANDLE>> g_sample_threads;  // a slot's thread id and handle (kept open for its name)
uint64_t g_sample_ticks = 0;
// When sampling began, and the steady clock at the last tick (under g_sample_lock): the shares
// of a core are of the time sampled. Counted in ticks, they took each Sleep(1) as a millisecond,
// where a tick is a millisecond and more (the sleep rounds up, and suspending and reading each
// busy thread takes its time), so "threads busy" and each thread's "% of a core" read high.
std::chrono::steady_clock::time_point g_sample_from, g_sample_last;
constexpr unsigned kSampleSlots = 255;  // more threads than that: the last slot takes the rest

// The CPU's cycles (as QueryThreadCycleTime counts them) in a millisecond of one thread's CPU
// time: this thread's own, spinning for 20 ms.
ULONG64 cycles_per_ms() {
    ULONG64 c0 = 0, c1 = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c0);
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(20)) {
    }
    QueryThreadCycleTime(GetCurrentThread(), &c1);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return std::max<ULONG64>(1, static_cast<ULONG64>(double(c1 - c0) / ms));
}

constexpr ULONG64 kHold = 100;  // ms of a thread's CPU time kept back while it is found in a system call

// Whether a thread stopped there is in a system call: just after a `syscall` in ntdll or win32u
// (their stubs), where a thread waits in the kernel. (x64; ARM64 always says no.)
bool in_system_call(uint64_t pc) {
#if defined(_M_ARM64)
    (void)pc;
    return false;
#else
    static const auto ranges = [] {
        std::vector<std::pair<uint64_t, uint64_t>> r;
        for (const wchar_t* name : {L"ntdll.dll", L"win32u.dll"}) {
            MODULEINFO mi{};
            if (HMODULE m = GetModuleHandleW(name); m && K32GetModuleInformation(GetCurrentProcess(), m, &mi, sizeof mi))
                r.emplace_back(reinterpret_cast<uint64_t>(mi.lpBaseOfDll), reinterpret_cast<uint64_t>(mi.lpBaseOfDll) + mi.SizeOfImage);
        }
        return r;
    }();
    for (const auto& [lo, hi] : ranges)
        if (pc >= lo + 2 && pc < hi) {
            const auto* code = reinterpret_cast<const unsigned char*>(pc);
            return code[-2] == 0x0F && code[-1] == 0x05;
        }
    return false;
#endif
}

void sample_forever() {
    const DWORD self = GetCurrentThreadId(), pid = GetCurrentProcessId();
    const ULONG64 per_ms = cycles_per_ms();
    struct Sampled {
        HANDLE handle;
        uint64_t slot;
        ULONG64 cycles;  // QueryThreadCycleTime at the last tick
        ULONG64 credit;  // cycles run and not yet sampled
    };
    std::unordered_map<DWORD, Sampled> threads;
    std::vector<std::pair<uint64_t, uint64_t>> found;  // key, samples
    found.reserve(256);
    {
        std::lock_guard l(g_sample_lock);
        g_sample_from = g_sample_last = std::chrono::steady_clock::now();
    }
    for (unsigned tick = 0;; ++tick) {
        if (tick % 100 == 0) {  // new threads (each guest thread has its own)
            const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            THREADENTRY32 te{};
            te.dwSize = sizeof te;
            for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
                if (te.th32OwnerProcessID == pid && te.th32ThreadID != self && !threads.contains(te.th32ThreadID))
                    if (const HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                                                    FALSE, te.th32ThreadID)) {
                        HANDLE named = nullptr;  // a handle of the report's own, open after the thread ends
                        DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &named, 0, FALSE, DUPLICATE_SAME_ACCESS);
                        std::lock_guard l(g_sample_lock);
                        const uint64_t slot = std::min<size_t>(g_sample_threads.size(), kSampleSlots);
                        if (g_sample_threads.size() < kSampleSlots) g_sample_threads.emplace_back(te.th32ThreadID, named);
                        else if (named) CloseHandle(named);
                        ULONG64 cycles = 0;
                        QueryThreadCycleTime(h, &cycles);
                        threads.emplace(te.th32ThreadID, Sampled{h, slot, cycles, 0});
                    }
            CloseHandle(snap);
        }
        found.clear();
        for (auto it = threads.begin(); it != threads.end();) {
            Sampled& t = it->second;
            // A sample is a millisecond of the thread's CPU time: a thread that hasn't used one
            // since it was last sampled is idle (address 0), whatever it waits in (a pipe's
            // ReadFile as well as the waits named below).
            ULONG64 cycles = t.cycles;
            if (QueryThreadCycleTime(t.handle, &cycles)) {
                t.credit += cycles - t.cycles;
                t.cycles = cycles;
            }
            ULONG64 n = t.credit / per_ms;
            // A thread that ended uses no time, so it was never suspended (where an ended one is
            // noticed): its handle stayed open, it counted as idle for the rest of the run, and a
            // new thread given its ID (Windows reuses them) was never sampled.
            if (DWORD code = 0; n == 0 && GetExitCodeThread(t.handle, &code) && code != STILL_ACTIVE) {
                CloseHandle(t.handle);
                it = threads.erase(it);
                continue;
            }
            if (n == 0) {
                found.emplace_back(t.slot << 56, 1);
                ++it;
                continue;
            }
            if (SuspendThread(t.handle) == DWORD(-1)) {  // gone
                CloseHandle(t.handle);
                it = threads.erase(it);
                continue;
            }
            CONTEXT c{};
            c.ContextFlags = CONTEXT_CONTROL;
            const BOOL got = GetThreadContext(t.handle, &c);
            ResumeThread(t.handle);
#if defined(_M_ARM64)
            const uint64_t pc = c.Pc;
#else
            const uint64_t pc = c.Rip;
#endif
            // A thread that ran in short bursts is mostly found waiting in the kernel: its time
            // is kept for when it is caught running (a moment independent of what it runs, so
            // the place is a fair sample), up to kHold ms; past that it goes to the system call.
            if (got && !(in_system_call(pc) && n < kHold)) {
                // Only what is booked leaves the credit (all of it went: a thread caught after a
                // long burst lost everything past kHold ms, and read as less busy than it was).
                const ULONG64 booked = std::min<ULONG64>(n, kHold);
                t.credit -= booked * per_ms;
                found.emplace_back((pc & 0x00FFFFFFFFFFFFFFull) | t.slot << 56, booked);
            }
            ++it;
        }
        {
            std::lock_guard l(g_sample_lock);
            ++g_sample_ticks;
            g_sample_last = std::chrono::steady_clock::now();
            for (const auto& [key, n] : found) g_samples[key] += n;
        }
        Sleep(1);
    }
}

std::string utf8(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
    return out;
}

// A sampled thread's name: its description, or "started in <function>".
std::string sampled_thread_name(HANDLE proc, HANDLE h) {
    using GetDescription = HRESULT(WINAPI*)(HANDLE, PWSTR*);
    using QueryThread = LONG(WINAPI*)(HANDLE, int, PVOID, ULONG, PULONG);
    static const auto get_description =
        reinterpret_cast<GetDescription>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription")));
    static const auto query =
        reinterpret_cast<QueryThread>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread")));
    PWSTR text = nullptr;
    if (h && get_description && SUCCEEDED(get_description(h, &text)) && text) {
        std::string name = utf8(text);
        LocalFree(text);
        if (!name.empty()) return name;
    }
    void* start = nullptr;
    if (h && query && query(h, 9 /* ThreadQuerySetWin32StartAddress */, &start, sizeof start, nullptr) >= 0) {
        alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 512] = {};
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO), sym->MaxNameLen = 511;
        DWORD64 off = 0;
        if (SymFromAddr(proc, reinterpret_cast<DWORD64>(start), &off, sym)) return std::string("started in ") + sym->Name;
    }
    return "?";
}

bool sampling() {
    static const bool on = env_flag("QILIN_SAMPLE");
    return on;
}
#endif

void report_samples() {
#if defined(_WIN32)
    if (!sampling()) return;
    std::unordered_map<uint64_t, uint64_t> samples;
    uint64_t ticks;
    double ms = 0;  // the time sampled, in milliseconds (a sample is a millisecond of CPU time)
    {
        std::lock_guard l(g_sample_lock);
        samples = g_samples, ticks = g_sample_ticks;
        ms = std::chrono::duration<double, std::milli>(g_sample_last - g_sample_from).count();
    }
    const HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    if (!SymInitialize(proc, nullptr, TRUE)) return;
    std::unordered_map<std::string, uint64_t> by_name;
    std::unordered_map<uint64_t, std::unordered_map<std::string, uint64_t>> by_thread;  // slot -> name -> busy samples
    uint64_t busy = 0, idle = 0;
    alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 512];
    for (const auto& [key, n] : samples) {
        const uint64_t addr = key & 0x00FFFFFFFFFFFFFFull;
        if (addr == 0) {  // idle: no millisecond of CPU time since its last sample
            idle += n;
            continue;
        }
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        std::memset(buf, 0, sizeof buf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO), sym->MaxNameLen = 511;
        DWORD64 off = 0;
        std::string name = SymFromAddr(proc, addr, &off, sym) ? std::string(sym->Name) : std::string("?");
        IMAGEHLP_MODULE64 mod{};
        mod.SizeOfStruct = sizeof mod;
        const std::string module = SymGetModuleInfo64(proc, addr, &mod) ? std::string(mod.ModuleName) : std::string("?");
        // Waiting in the OS: idle, not work.
        const bool waiting = (module == "ntdll" || module == "win32u") &&
                             (name.find("Wait") != std::string::npos || name.find("Delay") != std::string::npos ||
                              name.find("RemoveIoCompletion") != std::string::npos || name.find("Alert") != std::string::npos ||
                              name.find("GetMessage") != std::string::npos);  // the window's thread waiting for events
        if (waiting) {
            idle += n;
            continue;
        }
        busy += n;
        by_name[module + "!" + name] += n;
        by_thread[key >> 56][module + "!" + name] += n;
    }
    std::vector<std::pair<std::string, uint64_t>> top(by_name.begin(), by_name.end());
    std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::fprintf(stderr, "qilin_run: samples: %llu ticks over %.1f s, %.2f threads busy on average (%llu busy samples, %llu waiting)\n",
                 static_cast<unsigned long long>(ticks), ms / 1000.0, ms > 0 ? double(busy) / ms : 0.0,
                 static_cast<unsigned long long>(busy), static_cast<unsigned long long>(idle));
    for (size_t i = 0; i < top.size() && i < 60; ++i)
        std::fprintf(stderr, "qilin_run:   %6.2f%%  %s\n", busy ? 100.0 * double(top[i].second) / double(busy) : 0.0, top[i].first.c_str());
    // By thread: each with at least 0.5% of the busy samples, its share of them (and of one core)
    // and its own hottest functions.
    std::vector<std::pair<uint64_t, uint64_t>> thread_totals;  // slot, busy samples
    for (const auto& [slot, names] : by_thread) {
        uint64_t n = 0;
        for (const auto& [name, k] : names) n += k;
        thread_totals.emplace_back(slot, n);
    }
    std::sort(thread_totals.begin(), thread_totals.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::vector<std::pair<DWORD, HANDLE>> slots;
    {
        std::lock_guard l(g_sample_lock);
        slots = g_sample_threads;
    }
    for (const auto& [slot, n] : thread_totals) {
        if (n * 200 < busy) break;
        const std::string name = slot < slots.size() ? sampled_thread_name(proc, slots[slot].second) : std::string("(the rest)");
        std::fprintf(stderr, "qilin_run: thread %llu (tid %lu) %s: %.2f%% of the busy samples, %.0f%% of a core\n",
                     static_cast<unsigned long long>(slot), slot < slots.size() ? static_cast<unsigned long>(slots[slot].first) : 0ul,
                     name.c_str(), 100.0 * double(n) / double(busy), ms > 0 ? 100.0 * double(n) / ms : 0.0);
        std::vector<std::pair<std::string, uint64_t>> mine(by_thread[slot].begin(), by_thread[slot].end());
        std::sort(mine.begin(), mine.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        for (size_t i = 0; i < mine.size() && i < 15; ++i)
            std::fprintf(stderr, "qilin_run:     %6.2f%%  %s\n", 100.0 * double(mine[i].second) / double(n), mine[i].first.c_str());
    }
    SymCleanup(proc);
#endif
}

// The process's CPU time (user and system), in seconds.
double cpu_seconds() {
#if defined(_WIN32)
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0;
    auto s = [](const FILETIME& f) { return double(uint64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 1e7; };
    return s(kernel) + s(user);
#else
    rusage u{};
    if (getrusage(RUSAGE_SELF, &u) != 0) return 0;
    auto s = [](const timeval& t) { return double(t.tv_sec) + double(t.tv_usec) / 1e6; };
    return s(u.ru_utime) + s(u.ru_stime);
#endif
}

}  // namespace

bool profiling() {
    static const bool on = env_flag("QILIN_PROFILE");
    return on;
}

void start_sampling() {
#if defined(_WIN32)
    if (!sampling()) return;
    try {
        std::thread(sample_forever).detach();
    } catch (const std::system_error&) {
        std::fprintf(stderr, "qilin_run: QILIN_SAMPLE: the system gives no thread for it\n");
    }
#else
    // The sampler is Windows' (it suspends and reads each thread): said, where it was silently
    // nothing. QILIN_PROFILE's sections work everywhere; perf (Linux) or Instruments (macOS) sample.
    if (env_flag("QILIN_SAMPLE"))
        std::fprintf(stderr, "qilin_run: QILIN_SAMPLE samples on Windows only: here, QILIN_PROFILE=1 or the system's profiler (perf, Instruments)\n");
#endif
}

void report_profile() {
    report_samples();
    if (!profiling()) return;
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
    const double cpu = cpu_seconds();
    std::fprintf(stderr, "qilin_run: profile: %.1f s of CPU in %.1f s (%.0f%% of one core)\n", cpu, wall,
                 wall > 0 ? 100.0 * cpu / wall : 0.0);
    static const char* const names[] = {"draws (all of each, textures included)", "  of which textures (check, decode)",
                                        "  of which new pipelines (compiles)", "frames (copy, submit, present)", "the mixer"};
    double sections = 0;
    for (unsigned i = 0; i < static_cast<unsigned>(Section::Count); ++i) {
        const double s = double(g_section_ns[i].load()) / 1e9;
        const uint64_t n = g_section_calls[i].load();
        const auto sec = static_cast<Section>(i);
        if (sec != Section::Texture && sec != Section::Pipeline) sections += s;  // those are inside draws
        std::fprintf(stderr, "qilin_run:          %-38s %7.2f s  %9llu calls  %7.1f us each\n", names[i], s,
                     static_cast<unsigned long long>(n), n ? s * 1e6 / double(n) : 0.0);
    }
    std::fprintf(stderr, "qilin_run:          %-38s %7.2f s\n", "the rest (lifted code, OS, waits' CPU)", cpu - sections);
    if (const uint64_t frames = g_gpu_frames.load(), ns = g_gpu_ns.load(); frames)
        std::fprintf(stderr, "qilin_run:          the GPU: %.3f ms a frame on average, %.3f ms at most (%llu frames)\n",
                     double(ns) / double(frames) / 1e6, double(g_gpu_max_ns.load()) / 1e6, static_cast<unsigned long long>(frames));
    std::fprintf(stderr,
                 "qilin_run:          a frame's peak use: %llu KB of vertices, %llu KB of uniforms, %llu KB of texture "
                 "uploads, %llu descriptor sets\n",
                 static_cast<unsigned long long>(g_peak_vertex_bytes.load() >> 10),
                 static_cast<unsigned long long>(g_peak_uniform_bytes.load() >> 10),
                 static_cast<unsigned long long>(g_peak_upload_bytes.load() >> 10), static_cast<unsigned long long>(g_peak_sets.load()));
    std::fprintf(stderr, "qilin_run:          %llu descriptor sets written for draws\n",
                 static_cast<unsigned long long>(g_sets_written.load()));
}

}  // namespace qilin::rt
