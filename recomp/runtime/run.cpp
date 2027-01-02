// qilin_run: the game.
//
//   qilin_run <extracted disc folder>     (or main.dol, until the game reads the disc)
//
// Loads the DOL into MEM1 and runs start-up as the SDK's __start does, with
// native code where the plan replaces a library (docs/code-analysis.md).
// Whatever the runtime doesn't provide yet stops the game with a report: the
// replaced function, the hardware address or the instruction, and where it
// was reached from. Exit status: 0 the game ended itself, 1 it stopped,
// 2 the runtime couldn't start, 3 the time limit (QILIN_RUN_SECONDS) ended
// it, 4 another copy of the game has the data folder, 5 the game asked to start again
// (OSRestart: restart.hpp), 70 it crashed
// (report.hpp: the report is in the log). Runtime code:
// no std::format.
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <thread>

#include "bot.hpp"
#include "env_flag.hpp"
#include "file_worker.hpp"
#include "builds.hpp"
#include "command_line.hpp"
#include "console.hpp"
#include "dol.hpp"
#include "dvd.hpp"
#include "host.hpp"
#include "interrupts.hpp"
#include "machine.hpp"
#include "nand.hpp"
#include "native.hpp"
#include "path.hpp"
#include "profile.hpp"
#include "report.hpp"
#include "restart.hpp"
#include "start_began.hpp"
#include "save_history.hpp"
#include "settings.hpp"
#include "short_memory.hpp"
#include "threads.hpp"
#if !defined(QILIN_IOS) && !defined(QILIN_HEADLESS_ONLY)
#include <SDL3/SDL_messagebox.h>

#include <string>
#endif
#if !defined(QILIN_HEADLESS_ONLY)
#include "player_language.hpp"
#endif
#if defined(QILIN_IOS)
#include <SDL3/SDL_main.h>  // SDL's own main starts UIKit, then calls ours on the main thread

#include <exception>
#include <string>

#include "ios.hpp"
#endif
#if defined(QILIN_ANDROID)
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_main.h>  // SDL's Java activity loads the app's library and calls ours on its own thread

#include <exception>
#endif

using namespace qilin;

#ifndef QILIN_VERSION  // (CMake's project version)
#define QILIN_VERSION "?"
#endif

namespace {

// What __start has done by the time it calls OSInit (docs/dol-analysis.md):
// __init_registers' stack pointer and small-data bases (the build's,
// builds.hpp's Startup), the 8-byte terminating stack frame, and
// __init_hardware's paired-single set-up (HID2's LSQE and PSE bits; the GQRs
// cleared). __init_data has nothing to do: its ROM copy table maps each
// section onto itself and the loader leaves BSS zeroed. __start's return
// addresses are the build's too, so the game sees the link register it would.
constexpr uint32_t kHid2 = 920, kHid2Lsqe = 0x80000000u, kHid2Pse = 0x20000000u;

// The build: the game, its version and the platform (report.hpp's g_build).
constexpr const char* kBuild = "Beat the Beat: Rhythm Paradise QilinRecomp " QILIN_VERSION " (" QILIN_BUILD_PLATFORM ")";

// The build, first in the log and named again in a crash's or a stop's
// report (which may be sent on its own, or be all that is left of a log past
// its 64 MiB). Once a start: iOS's main logs it before ios.cpp's messages,
// then qilin_run's start-up finds it done.
void log_build() {
    static bool done = false;
    if (done) return;
    done = true;
    rt::g_build = kBuild;
    std::fprintf(stderr, "qilin_run: %s\n", kBuild);
}

// What to give qilin_run instead of a folder without sys/main.dol, as `qilin identify` tells the
// launcher (recomp/src/identify.cpp): the folder above the disc's sys folder, the DATA partition
// inside Dolphin's extraction, or a whole extraction.
std::string folder_advice(const std::filesystem::path& folder) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(folder / "main.dol", ec) && std::filesystem::is_regular_file(folder / "boot.bin", ec))
        return "this is the disc's sys folder: give the folder above it, the one holding sys and either files or root";
    if (std::filesystem::is_regular_file(folder / "DATA" / "sys" / "main.dol", ec))
        return "this folder holds the disc's partitions: give the DATA folder inside it";
    return "give the folder the whole disc was extracted into (Dolphin: Extract Entire Disc), the one holding sys and either files or root";
}

// Once guest threads exist on host threads, the process ends without
// running static destructors under them.
[[noreturn]] void end(int code) {
    // A controller the game left rumbling stops: SDL ends a request's time from its own updates,
    // which a process that has gone never runs (a stop or the game's own end buzzed on).
    rt::host::stop_rumble();
    rt::host::save_pipelines();  // (the pipelines made since the renderer's last save)
    rt::finish_settings_saves(2000);  // (an F3 or F11 just before is kept)
    (void)rt::finish_nand_commits(5000);  // (a save the game just closed, still going to the disk)
    (void)qilin::host::file_writes().wait(std::chrono::seconds(10));  // (and an F9 capture)
    std::fflush(stdout);
    std::fflush(stderr);
    rt::flush_log();
    if (code == rt::kExitRestart) {
        rt::restart_process();  // (comes back only if it couldn't: the run ends as a quit)
        code = 0;
    }
    std::_Exit(code);
}

// QILIN_RUN_SECONDS: end the run after that long, with the counters (exit
// status 3), for runs that no longer stop on their own.
void start_time_limit() {
    const char* v = std::getenv("QILIN_RUN_SECONDS");
    if (!v || !*v) return;
    // Whole seconds, up to a year: "10abc" or a number past that (whose time would wrap, ending
    // the run at once) is said and ignored, not taken in part.
    char* rest = nullptr;
    const long seconds = std::strtol(v, &rest, 10);
    if (rest == v || *rest || seconds <= 0 || seconds > 366L * 24 * 3600) {
        std::fprintf(stderr, "qilin_run: QILIN_RUN_SECONDS=%s isn't a whole number of seconds from 1 to 31622400: no time limit\n", v);
        return;
    }
    try {
    std::thread([seconds] {
        // The game's time: a pause for the settings menu doesn't count.
        const uint64_t until = rt::time_base() + uint64_t(seconds) * rt::kTimeBaseHz;
        while (rt::time_base() < until) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        // The report runs in the game, at its next safe point (as an
        // interrupt), so it reads the threads and counters while nothing
        // changes them.
        rt::post_interrupt([seconds](rt::Context&) {
            std::fprintf(stderr, "qilin_run: time limit (%ld s) reached\n", seconds);
            rt::report_stats();
            rt::report_threads();
            end(3);
        });
        // A game stuck where interrupts can't reach it still ends; its
        // counters may be a moment stale then.
        std::this_thread::sleep_for(std::chrono::seconds(5));
        std::fprintf(stderr, "qilin_run: time limit (%ld s) reached, and the game reached no safe point for 5 s\n", seconds);
        rt::report_stats();
        end(3);
    }).detach();
    } catch (const std::system_error&) {
        std::fprintf(stderr, "qilin_run: the system gives no thread for QILIN_RUN_SECONDS: no time limit\n");
    }
}

[[noreturn]] void run_game(rt::Context& c);

// Calls a guest function as a `bl` at return_to - 4 would.
void call_from(rt::Context& c, uint32_t fn, uint32_t return_to) {
    c.lr = return_to;
    rt::call(c, fn, return_to - 4);
    if (c.ret != return_to) rt::bad_return(fn, c.ret);
}

}  // namespace

#if defined(QILIN_IOS)
static int qilin_run_main(int argc, char** argv) {  // iOS's main (below) gives it the folder in Documents
#elif defined(QILIN_ANDROID)
static int qilin_run_main(int argc, char** argv) {  // Android's main (below) runs it on a thread of its own
#else
int main(int argc, char** argv) {
#endif
    qilin::start_began();
    // UTF-8 on Windows too (not the ANSI code page): a disc folder may have any name.
    rt::remember_command_line(argc, argv);  // (as given: OSRestart starts the program again with it)
    // Windows' command line read again as UTF-16: one it can't give or convert threw out of main,
    // which ended the program (an abort, with Windows' own box at most) with no word of why.
    std::optional<qilin::CommandLine> command_line;
    try {
        command_line.emplace(argc, argv);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "qilin_run: %s\nqilin_run: the command line can't be read\n", e.what());
        return 2;
    }
    argc = command_line->count();
    argv = command_line->values();
#ifndef QILIN_HEADLESS_ONLY
    // qilin_run --controllers: what SDL sees, and each button as it's
    // pressed, for 20 s: to check a controller without the game.
    if (argc == 2 && std::strcmp(argv[1], "--controllers") == 0) return rt::host::test_controllers(20) ? 0 : 2;
#endif
    // --help and --version answer on standard output and end there (exit 0), as qilin's do: taken
    // as the disc's folder, --help was "can't be opened" and --version a main.dol not found.
    if (argc == 2 && (std::strcmp(argv[1], "--version") == 0)) {
        std::printf("%s\n", kBuild);
        return 0;
    }
    const bool help = argc == 2 && (std::strcmp(argv[1], "--help") == 0 || std::strcmp(argv[1], "-h") == 0);
    if (argc != 2 || help) {
        std::FILE* to = help ? stdout : stderr;
        std::fprintf(to, "qilin_run: %s\n", kBuild);
        std::fprintf(to, "usage: qilin_run <extracted disc folder | main.dol>\n"
                         "       qilin_run --controllers   (lists the controllers and shows their buttons as pressed)\n"
                         "       qilin_run --version\n");
        return help ? 0 : 2;
    }
    rt::bot::at_end = rt::report_threads;  // a bot's run ends with where the threads are
#if !defined(QILIN_IOS) && !defined(QILIN_ANDROID) && !defined(QILIN_HEADLESS_ONLY)  // (an app runs once, in a container of its own)
    // One copy of the game to a data folder (settings.hpp), taken before the
    // log is turned over: two would overwrite each other's saves, settings
    // and log. Not for scripted runs, which may run side by side and beside
    // a player's game: no window (QILIN_HEADLESS), a hidden one
    // (QILIN_HIDDEN) or a bot's (QILIN_BOT). Side-by-side games:
    // BEATTHEBEAT_SAVE_DIR. Exit status 4 (3 is the time limit's).
    const bool scripted = !rt::host::windowed() || rt::bot::active() || rt::env_flag("QILIN_HIDDEN");
    if (!scripted && !rt::lock_data_folder(3000)) {
        const std::string text = "Beat the Beat is already running with the data folder " + utf8_path(rt::game_data_dir()) +
                                 ". Close it first: two copies would overwrite each other's saves and settings.";
        std::fprintf(stderr, "qilin_run: %s\n", kBuild);
        std::fprintf(stderr, "qilin_run: %s\n", text.c_str());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "Beat the Beat", text.c_str(), nullptr);
        return 4;
    }
#endif
    const std::string log = rt::log_to_file();
    log_build();
    if (!log.empty()) std::fprintf(stderr, "qilin_run: the log of this run: %s\n", log.c_str());
    // From here a fault or an exception nothing caught leaves a report in the
    // log (the guest's registers and call stack with it) instead of nothing,
    // and on the console too.
    rt::g_crash_details = [] {
        rt::report_crash_context();
        rt::flush_log();
    };
    // (Asked once here: both are made at their first use, which no crash's handler should be.)
    (void)rt::settle_nand_commits(0), (void)qilin::host::file_writes().idle();
    rt::g_finish_files = [] {
        const auto from = std::chrono::steady_clock::now();
        const bool saved = rt::settle_nand_commits(2000);
        const auto left = std::chrono::milliseconds(2000) - std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from);
        const bool written = qilin::host::file_writes().settle(std::max(left, std::chrono::milliseconds(0)));
        if (!saved || !written) {
            std::fprintf(stderr, "qilin_run: %s was still being written as the program ends\n", saved ? "a file" : "a save");
            rt::flush_log();
        }
    };
    rt::set_thread_role("the main thread");
    rt::install_crash_handler();
    rt::watch_memory();
    // The extracted disc's folder (Dolphin: Extract Entire Disc) gives the
    // game and its files; main.dol alone runs until the game reads the disc.
    const std::filesystem::path arg = native_path(argv[1]);
    // (The overload that doesn't throw: a folder that can't be looked at, no permission or a network
    // path that stopped answering, is said as a disc that can't be read, not reported as a crash.)
    std::error_code look;
    const bool folder = std::filesystem::is_directory(arg, look);
    if (look && look != std::errc::no_such_file_or_directory) {
        std::fprintf(stderr, "qilin_run: %s can't be opened: %s\n", utf8_path(arg).c_str(), look.message().c_str());
        return 2;
    }
    const std::filesystem::path dol_path = folder ? arg / "sys" / "main.dol" : arg;
    const auto dol = Dol::load(dol_path);
    if (!dol) {
        std::fprintf(stderr, "qilin_run: %s: %s\n", utf8_path(dol_path).c_str(), dol.error().c_str());
        // A disc image given where the extracted folder goes (dropped on the game, or named on a
        // command line): said what to do with it, not only that it isn't a DOL.
        std::string ext = utf8_path(arg.extension());
        for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (!folder && (ext == ".iso" || ext == ".rvz" || ext == ".wia" || ext == ".wbfs" || ext == ".gcz" || ext == ".ciso" ||
                        ext == ".gcm" || ext == ".nkit"))
            std::fprintf(stderr, "qilin_run: that is a disc image: the game runs from the disc extracted to a folder "
                                 "(`qilin extract <image> --out <folder>`, or the launcher), given as that folder\n");
        if (std::error_code ec; folder && !std::filesystem::exists(dol_path, ec))
            std::fprintf(stderr, "qilin_run: %s has no sys/main.dol: %s\n", utf8_path(arg).c_str(), folder_advice(arg).c_str());
        return 2;
    }
    qilin::start_step("the settings and the game's program");
    if (folder && !rt::open_disc(arg)) return 2;
    // The build's description (builds.hpp), chosen by main.dol: a pinned
    // build by its SHA-256, an unchecked one by the SHA-1 its decomp records.
    const Build* build = build_for(*dol);
    if (!build) {
        std::fprintf(stderr, "qilin_run: %s is not a build this port knows (SHA-256 %s)\n", argv[1], dol->sha256.c_str());
        // What is: another revision or a modified main.dol won't run (its code is another's).
        for (const KnownBuild& b : known_builds())
            std::fprintf(stderr, "qilin_run: this port plays %.*s: disc %.*s, revision %u, extracted unmodified\n", int(b.title.size()),
                         b.title.data(), int(b.disc_id.size()), b.disc_id.data(), b.revision);
        return 2;
    }
    if (!build->checked())
        std::fprintf(stderr,
                     "qilin_run: %.*s (%.*s) isn't officially supported (%.*s; main.dol SHA-256 %s): anything its description gets wrong "
                     "stops with a message\n",
                     int(build->title.size()), build->title.data(), int(build->disc_id.size()), build->disc_id.data(),
                     int(build->source.size()), build->source.data(), dol->sha256.c_str());
    set_running_build(*build);
    rt::g_console_region = {build->video == Video::Ntsc, build->default_language, build->languages};
#if !defined(QILIN_HEADLESS_ONLY)
    // No settings yet: the game in the computer's own language, if this console has it (read once, by console()).
    if (rt::host::windowed() && !rt::bot::active() && !rt::env_flag("QILIN_HIDDEN") && rt::first_start()) {
        const int own = qilin::host::players_language({"", "en", "de", "fr", "es", "it"}, [&](unsigned code) { return (build->languages >> code & 1u) != 0; });
        if (own > 0 && own != rt::settings().language) {
            rt::settings().language = static_cast<uint8_t>(own);
            rt::save_settings();
            std::fprintf(stderr, "qilin_run: the first start, in this computer's language (%d)\n", own);
        }
    }
#endif
    // One save for every region: the flash's title folder is the build's
    // save_game_code's (nand.cpp), whichever disc's ID the game sees.
    rt::init_nand(build->disc_id, build->save_game_code);
    // A save chosen in the settings menu's Save recovery goes back before the
    // game opens a file (save_history.hpp). One that can't is said here and
    // in the menu, and the game plays the save it has.
    if (std::string error; !rt::nand_root().empty() && !rt::apply_save_restore(rt::nand_root(), error))
        std::fprintf(stderr, "qilin_run: save recovery: %s\n", error.c_str());
    // A save brought in from another computer (the menu's "Bring a save in"), before the game opens a file.
    if (!rt::nand_root().empty() && rt::save_import_pending(rt::nand_root())) {
        std::string error;
        const bool done = rt::apply_save_import(rt::nand_root(), rt::save_home(), error);
        std::fprintf(stderr, "qilin_run: the save brought in %s%s\n", done ? "is in place, the one before it kept" : "couldn't be put in place, tried again at the next start: ", error.c_str());
    }
    if (const std::filesystem::path data = rt::game_data_dir(); folder && !data.empty()) (void)rt::use_mods(data / "mods");
    rt::fine_timers();
    rt::run_above_background();
    rt::start_sampling();
    if (!rt::map_guest_memory()) {
        std::fprintf(stderr, "qilin_run: cannot map the guest's memory (4 GB of address space, 88 MB of RAM)\n");
        return 2;
    }
    std::memcpy(rt::g_mem + dol->base(), dol->image().data(), dol->image().size());
    if (!rt::bind_natives()) return 2;  // after loading: some natives check the code they replace
#ifdef QILIN_CHECKED_MEMORY
    // Bring-up: lifted code may use MEM1, low memory included (the lifted OS
    // keeps its globals there, the current thread among them), and MEM2.
    // The uncached mirrors and the hardware registers stop, so each one
    // lifted code really uses is found and then provided on purpose.
    rt::g_regions[0] = {rt::kMem1, rt::kMem1 + rt::kMem1Bytes};
    rt::g_regions[1] = {rt::kMem2, rt::kMem2 + rt::kMem2Bytes};
    rt::g_region_count = 2;
#endif
    std::fprintf(stderr, "qilin_run: %zu of %zu replaced functions have native code\n", rt::natives_bound(),
                 rt::g_native_count);
    if (!build->checked()) {
        // What its own code can confirm of an unchecked build's description, before
        // anything runs on it (the lift checked the same; this catches a mixed-up build).
        const std::string problems = verify_build(*build, *dol,
                                                  {rt::require_function("OSInit"), rt::require_function("__init_user"),
                                                   rt::require_function("main")});
        if (!problems.empty()) {
            std::fprintf(stderr, "qilin_run: stopped: %.*s's description doesn't match this main.dol:\n%s",
                         int(build->disc_id.size()), build->disc_id.data(), problems.c_str());
            return 2;
        }
    }

    qilin::start_step("the disc, the save and the game's memory");
    const Startup& start = build->startup;
    rt::Context c;
    c.r[1] = start.stack_top - 8;
    rt::poke32(c.r[1], 0xFFFFFFFFu);
    rt::poke32(c.r[1] + 4, 0xFFFFFFFFu);
    c.r[2] = start.sda2_base;
    c.r[13] = start.sda_base;
    c.spr[kHid2] = kHid2Lsqe | kHid2Pse;
    // With a window, the game runs on a thread of its own and the main thread
    // keeps the window (host.hpp). The boot thread's context is adopted by
    // whichever host thread runs it.
    if (rt::host::windowed()) {
#ifndef QILIN_HEADLESS_ONLY
        const bool ok = rt::host::run([&c] { run_game(c); });
        if (!ok) std::fprintf(stderr, "qilin_run: QILIN_HEADLESS=1 runs without a window\n");
        return 2;
#endif
    }
    // Not on the main thread either: its stack is whatever the linker or
    // the shell gave (1 MB with MSVC). run_game ends the process itself.
    rt::start_guest_thread([&c] { run_game(c); }, true);
    return 2;
}

namespace {

void run_game(rt::Context& c) {
    rt::game_thread_started();
    rt::set_thread_context(&c);
    if (!rt::init_threads(c)) end(2);
    start_time_limit();
    const Startup& start = running_build()->startup;
    try {
        call_from(c, rt::require_function("OSInit"), start.after_os_init);
        rt::adopt_boot_thread(&c);
        call_from(c, rt::require_function("__init_user"), start.after_init_user);
        c.r[3] = 0;  // argc, argv: none (the disc's bi2 passes no arguments)
        c.r[4] = 0;
        call_from(c, rt::require_function("main"), start.after_main);
        // __start branches to exit without linking: it returns nowhere.
        c.lr = start.after_main;
        rt::call(c, rt::require_function("exit"), start.after_main);
        std::fprintf(stderr, "qilin_run: stopped: exit returned\n");
        end(1);
    } catch (const rt::Stop& s) {
        rt::report_stop(s);
        end(1);
    } catch (const rt::Exit& e) {
        end(e.code);
    } catch (const rt::ThreadEnd&) {
        // The boot thread exited; the game goes on in its other threads,
        // and one of them ends it.
        rt::wait_forever();
    }
}

}  // namespace

#if defined(QILIN_IOS)
// iPadOS and iOS (docs/platforms.md, the iPad): no command line. The game's
// data is the extracted disc's folder in the app's Documents, where the Mac
// app's "Play on iPad" copies it; then qilin_run's start-up runs as on the
// desktops, with the folder as its argument. iOS gives the main thread 1 MB
// of stack (macOS 8 MB), and the main thread keeps the window, the renderer's
// start-up and the menu (host.hpp): it runs on a stack of the guest threads'
// size instead (machine.hpp; they and the render thread have their own).
namespace {

struct OnBigStack {
    int argc = 0;
    char** argv = nullptr;  // none: the self test's display
};

int on_big_stack(void* p) {
    const OnBigStack& a = *static_cast<const OnBigStack*>(p);
    try {  // nothing may be thrown across the stack switch
        if (!a.argv) {
            // The self test, with no game: the guest's memory as a real start
            // maps it (4 GB of address space reserved, MEM1 and MEM2 usable),
            // then the window, the renderer, the sound and the menu.
            if (!rt::map_guest_memory()) {
                std::fprintf(stderr, "QILIN_IOS_SELFTEST: the guest's memory can't be mapped (4 GB of address space)\n");
                return 1;
            }
            rt::g_mem[rt::kMem1] = 0x5A;
            rt::g_mem[rt::kMem2 + rt::kMem2Bytes - 1] = 0xA5;
            if (rt::g_mem[rt::kMem1] != 0x5A || rt::g_mem[rt::kMem2 + rt::kMem2Bytes - 1] != 0xA5) return 1;
            std::fprintf(stderr, "QILIN_IOS_SELFTEST: the guest's memory is mapped\n");
            return rt::host::self_test_display() ? 0 : 1;
        }
        return qilin_run_main(a.argc, a.argv);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "qilin_run: %s\n", e.what());
        return 2;
    } catch (...) {
        std::fprintf(stderr, "qilin_run: the start-up threw something that isn't an exception\n");
        return 2;
    }
}

}  // namespace

int main(int, char**) {
    rt::ios::start();
    rt::log_to_file();  // from here on (the data folder's qilin_run.log)
    log_build();
    if (rt::ios::self_test()) rt::ios::diagnose_ends();
    const std::filesystem::path data = rt::ios::find_game_data();
    if (data.empty()) {
        if (!rt::ios::self_test()) return 0;  // the player chose Quit
        OnBigStack none;
        return rt::ios::run_on_big_stack(on_big_stack, &none, rt::kGuestStackBytes);
    }
    std::string program = "BeatTheBeat", folder = utf8_path(data);
    char* args[] = {program.data(), folder.data(), nullptr};
    OnBigStack a{2, args};
    const int code = rt::ios::run_on_big_stack(on_big_stack, &a, rt::kGuestStackBytes);
    // qilin_run's start-up came back: it couldn't start (the reason is logged).
    rt::ios::show_fatal("The game couldn't start.");
    return code;
}
#endif

#if defined(QILIN_ANDROID)
// Android (experimental; Mario Kart: Double Dash!! QilinRecomp's start-up):
// SDL's Java activity (tools/player-kit/android, GameActivity.java) loads
// the app's library and calls this on its own thread, with the extracted
// disc's folder, which the app copied into its files, as the argument. That
// thread's stack is Java's 1 MB or so, and the main loop (the window, the
// renderer's start-up, the menu) runs where qilin_run_main runs: so it runs
// on a thread of the guest threads' size (machine.hpp), which starts SDL's
// video and keeps it, as one thread must.
int main(int argc, char** argv) {
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    // The activity's pause doesn't hold SDL's thread: the main loop parks
    // the game and pauses its sound itself (host.cpp, the background).
    SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "0");
    // A tap is the mouse's click for the settings menu (Dear ImGui's mouse
    // input); the touch controls are the app's overlay (android_touch.hpp).
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "1");
    int code = 2;
    try {
        rt::start_guest_thread(
            [argc, argv, &code] {
                try {  // nothing may be thrown out of a thread
                    code = qilin_run_main(argc, argv);
                } catch (const std::exception& e) {
                    std::fprintf(stderr, "qilin_run: %s\n", e.what());
                } catch (...) {
                    std::fprintf(stderr, "qilin_run: the start-up threw something that isn't an exception\n");
                }
            },
            true);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "qilin_run: %s\n", e.what());
    }
    // qilin_run's start-up came back: it couldn't start (the reason is logged).
    std::fflush(stderr);
    rt::host::show_fatal("The game couldn't start.");
    return code;
}
#endif
