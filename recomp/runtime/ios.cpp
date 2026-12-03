// iPadOS and iOS (ios.hpp): QILIN_IOS builds only. Runtime code: no std::format.
#include "ios.hpp"

#include <SDL3/SDL.h>
#include <TargetConditionals.h>
#include <execinfo.h>
#include <sys/mman.h>

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <system_error>
#include <vector>

#include "path.hpp"

// Calls fn(arg) with the stack pointer at `top` (rounded down to 16 bytes),
// and puts the caller's back after it (Toy Commander's host/src/ios.cpp). The
// frame pointer chain runs on into the caller's frame, so backtraces cross
// over. fn must not throw.
extern "C" int qilin_call_on_stack(void* arg, int (*fn)(void*), void* top);
#if defined(__aarch64__)
asm(R"(
	.text
	.globl _qilin_call_on_stack
	.p2align 2
_qilin_call_on_stack:
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	and x2, x2, #0xfffffffffffffff0
	mov sp, x2
	blr x1
	mov sp, x29
	ldp x29, x30, [sp], #16
	ret
)");
#else
#error "the iOS kit is arm64 only (recomp/runtime/ios.cpp)"
#endif

namespace qilin::rt::ios {

namespace {
constexpr const char* kTitle = "Beat the Beat";  // the app's name under its icon and in the Files app
}

bool self_test() {
    static const bool on = [] {
        const char* v = std::getenv("QILIN_IOS_SELFTEST");
        return v && *v && *v != '0';
    }();
    return on;
}

std::filesystem::path documents() {
    // An app's HOME is its own container; Documents is made with it.
    const char* home = std::getenv("HOME");
    if (!home || !*home) return {};
    return std::filesystem::path(home) / "Documents";
}

void start() {
    // The home indicator hidden, and a swipe from any edge kept for the game
    // first (a second swipe goes to the system): SDL's "2". Landscape only.
    SDL_SetHint(SDL_HINT_IOS_HIDE_HOME_INDICATOR, "2");
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#if TARGET_OS_SIMULATOR
    // The Simulator's Metal (GPU family Apple 2, argument buffers tier 1)
    // aborts in MoltenVK's argument-buffer descriptors at the first
    // vkUpdateDescriptorSets (found by Toy Commander's port): MoltenVK binds
    // resources directly there instead. A real iPad keeps MoltenVK's default.
    setenv("MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS", "0", 0);
#endif
    if (!SDL_Init(SDL_INIT_VIDEO)) std::fprintf(stderr, "qilin_run: SDL can't start: %s\n", SDL_GetError());
}

void tell(const char* title, const char* text) {
    std::fprintf(stderr, "qilin_run: %s: %s\n", title, text);
    if (self_test()) return;
    if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, title, text, nullptr))
        std::fprintf(stderr, "qilin_run: can't show the message: %s\n", SDL_GetError());
}

bool ask(const char* title, const char* text, const char* yes, const char* no) {
    std::fprintf(stderr, "qilin_run: %s: %s\n", title, text);
    if (self_test()) return false;
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, yes},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, no},
    };
    SDL_MessageBoxData box{};
    box.flags = SDL_MESSAGEBOX_INFORMATION;
    box.title = title;
    box.message = text;
    box.numbuttons = 2;
    box.buttons = buttons;
    int pressed = 0;
    if (!SDL_ShowMessageBox(&box, &pressed)) {
        std::fprintf(stderr, "qilin_run: can't show the message: %s\n", SDL_GetError());
        return false;
    }
    return pressed == 1;
}

void show_fatal(const char* message) {
    if (self_test()) return;  // the log has it
    static bool showing = false;  // a stop while showing one: the first is enough
    if (showing) return;
    showing = true;
    const std::string text = std::string(message) + "\n\nThe log is in the Files app: On My iPad, " + kTitle +
                             ", qilin, beatthebeat, qilin_run.log.";
    if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, (std::string(kTitle) + " stopped").c_str(), text.c_str(), nullptr))
        std::fprintf(stderr, "qilin_run: can't show the message: %s\n", SDL_GetError());
}

std::filesystem::path find_game_data() {
    const std::filesystem::path docs = documents();
    for (;;) {
        // Each folder in Documents holding sys/main.dol, as the Mac app copies
        // it (Documents/<the folder's name>/sys, files). Names starting with a
        // dot (the Mac's ._ files) and the data folder (qilin) don't count.
        std::vector<std::filesystem::path> found;
        std::error_code ec;
        if (!docs.empty())
            for (std::filesystem::directory_iterator it(docs, ec), end; !ec && it != end; it.increment(ec)) {
                const std::string name = qilin::utf8_path(it->path().filename());
                if (name.empty() || name[0] == '.' || name == "qilin") continue;
                std::error_code e2;
                if (it->is_directory(e2) && std::filesystem::is_regular_file(it->path() / "sys" / "main.dol", e2)) found.push_back(it->path());
            }
        std::sort(found.begin(), found.end());
        if (found.size() == 1) {
            std::fprintf(stderr, "qilin_run: the game's data: %s\n", qilin::utf8_path(found[0]).c_str());
            return found[0];
        }
        std::string text;
        if (found.empty()) {
            text = "No game data here yet.\n\nOn your Mac, open the Beat the Beat app and choose \"Play on iPad\": it copies "
                   "your extracted disc here. Or copy the folder you extracted the disc into (the one holding sys and files) "
                   "with the Files app: On My iPad, Beat the Beat.";
        } else {
            text = "There is more than one game folder here:";
            for (const auto& f : found) text += "\n" + qilin::utf8_path(f.filename());
            text += "\n\nKeep one (the Files app: On My iPad, Beat the Beat) and check again.";
        }
        if (self_test()) {
            std::fprintf(stderr, "QILIN_IOS_SELFTEST: no game data: %s\n", text.c_str());
            return {};
        }
        if (!ask(kTitle, text.c_str(), "Check again", "Quit")) return {};
    }
}

int run_on_big_stack(int (*body)(void*), void* arg, size_t bytes) {
    // A guard region below it: running off the end faults at once.
    constexpr size_t kGuard = 64 * 1024;
    bytes = (bytes + kGuard - 1) & ~(kGuard - 1);
    void* p = mmap(nullptr, bytes + kGuard, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (p == MAP_FAILED || mprotect(p, kGuard, PROT_NONE) != 0) {
        std::fprintf(stderr, "qilin_run: can't make the main thread's stack (%zu MB)\n", bytes >> 20);
        return 2;
    }
    return qilin_call_on_stack(arg, body, static_cast<char*>(p) + kGuard + bytes);
}

namespace {
void say_where(const char* what) {
    std::fprintf(stderr, "QILIN_IOS_SELFTEST: ended by %s\n", what);
    void* frames[64];
    const int n = backtrace(frames, 64);
    backtrace_symbols_fd(frames, n, 2);
}
void on_signal(int sig) {
    say_where(sig == SIGSEGV ? "SIGSEGV" : sig == SIGBUS ? "SIGBUS" : sig == SIGABRT ? "SIGABRT" : sig == SIGILL ? "SIGILL" : sig == SIGTRAP ? "SIGTRAP" : "a signal");
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}
}  // namespace

void diagnose_ends() {
    for (int sig : {SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGTRAP, SIGPIPE}) std::signal(sig, on_signal);
    std::atexit([] { say_where("exit()"); });
}

}  // namespace qilin::rt::ios
