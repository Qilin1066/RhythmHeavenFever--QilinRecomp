// The flash's replacements (nand.cpp), called as the game calls them, on a
// temporary folder: no game files.
#include "../runtime/nand.cpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <functional>
#include <fstream>
#include <future>
#include <initializer_list>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// What `qilin lift --runtime` and the rest of qilin_run would supply. The scheduler calls an
// interrupt's delivery makes do nothing; any other guest function called is a callback, noted with
// its arguments.
namespace qilin::rt {
extern const NativeEntry g_natives[] = {{0, "", ""}};
extern const size_t g_native_count = 0;
extern const Symbol g_symbols[] = {{0x80200000u, "OSDisableScheduler"}, {0x80200010u, "OSEnableScheduler"}, {0x80200020u, "__OSReschedule"}};
extern const size_t g_symbol_count = 3;
struct Called {
    uint32_t fn, r3, r4;
    bool operator==(const Called&) const = default;
};
std::vector<Called> g_calls;
void call(Context& c, uint32_t target, uint32_t from) {
    if (target < 0x80200000u || target > 0x80200020u) g_calls.push_back({target, c.r[3], c.r[4]});
    c.ret = from;
}
void report_profile() {}
}  // namespace qilin::rt

namespace {
int failures = 0;
std::shared_future<void> g_gate_open;  // (the asynchronous requests' work held until the test lets it go)
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) ++failures;
}
}  // namespace

int main() {
    namespace fs = std::filesystem;
    fs::path root = fs::temp_directory_path() / ("qilin_nand_test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    root += "-" + std::to_string(std::random_device{}());  // this run's own: runs at once can't share it
    fs::create_directories(root);
    qilin::rt::nand.root = root;
    qilin::rt::nand.home = "/title/00010000/534f4d50/data";
    std::vector<uint8_t> memory(0x1000, 0xEE);
    qilin::rt::g_mem = memory.data() - 0x80000000u;
    constexpr uint32_t answer = 0x80000100u;
    qilin::rt::Context c;

    // Whether a save would fit: by the disk's free space. One block fits; 0xFFFFFFFF blocks
    // (64 TiB) doesn't, and is said so (NAND_CHECK_SYS_INSSPACE) rather than "fits", as it was
    // whatever the disk had.
    c.r[3] = 1, c.r[4] = 1, c.r[5] = answer;
    qilin::rt::qilin_native_NANDCheck(c);
    check(c.r[3] == 0 && qilin::rt::peek32(answer) == 0, "a save the disk can hold fits");
    c.r[3] = 0xFFFFFFFFu, c.r[4] = 1, c.r[5] = answer;
    qilin::rt::qilin_native_NANDCheck(c);
    check(c.r[3] == 0 && qilin::rt::peek32(answer) == 4, "one the disk can't hold doesn't");

    // A start finds /tmp empty, as on a console: a save left there by a run cut short (written, not
    // yet moved home) goes; the home folder's save stays.
    const fs::path flash = root / "flash", home = flash / "title" / "00010000" / "534f4d50" / "data";
    fs::create_directories(flash / "tmp" / "folder");
    fs::create_directories(home);
    std::ofstream(flash / "tmp" / "save.dat", std::ios::binary) << "half";
    std::ofstream(home / "save.dat", std::ios::binary) << "whole";
#if defined(_WIN32)
    _wputenv_s(L"QILIN_NAND", flash.c_str());
#else
    setenv("QILIN_NAND", flash.c_str(), 1);
#endif
    qilin::rt::init_nand("SOMP");
    check(qilin::rt::nand.root == qilin::long_folder(flash) && fs::is_directory(flash / "tmp") && fs::is_empty(flash / "tmp") &&
              fs::exists(home / "save.dat"),
          "a start empties /tmp, as a console does, and keeps the home folder's save");
    // ... but a save in /tmp whose home copy is gone (the run ended between the game's delete of
    // the old save and its move of the new one) is the only copy: kept aside, not deleted.
    fs::remove(home / "save.dat");
    std::ofstream(flash / "tmp" / "save.dat", std::ios::binary) << "newest";
    qilin::rt::init_nand("SOMP");
    {
        std::ifstream kept(flash / "tmp-left" / "save.dat", std::ios::binary);
        const std::string got((std::istreambuf_iterator<char>(kept)), std::istreambuf_iterator<char>());
        check(fs::is_empty(flash / "tmp") && got == "newest", "a save only /tmp holds is kept aside in tmp-left");
    }
    std::ofstream(home / "save.dat", std::ios::binary) << "whole";
#if defined(_WIN32)
    {
        // A data folder some 190 characters long: the save's own name fits in Windows' 260, its history copy's didn't,
        // and every save but the first was refused.
        fs::path deep = root;
        while (deep.native().size() < 180) deep /= std::string(std::min<size_t>(40, 189 - deep.native().size()), 'd');
        deep /= "flash";
        _wputenv_s(L"QILIN_NAND", deep.c_str());
        qilin::rt::init_nand("SOMP");
        const fs::path save = qilin::rt::nand.root / "title" / "00010000" / "534f4d50" / "data" / "save.dat";
        std::string error;
        { std::ofstream(save, std::ios::binary) << "first"; }
        const bool kept = qilin::rt::keep_before_change(qilin::rt::nand.root, save, error);
        { std::ofstream(save, std::ios::binary) << "second"; }
        const auto copies = qilin::rt::save_backups(qilin::rt::nand.root);
        check(kept && copies.size() == 1, "a save in a long data folder is copied before it changes");
        check(copies.size() == 1 && qilin::rt::request_save_restore(qilin::rt::nand.root, copies[0].file, error) &&
                  qilin::rt::apply_save_restore(qilin::rt::nand.root, error) && fs::file_size(save) == 5,
              "and can be put back");
        check(fs::file_size(deep / "title" / "00010000" / "534f4d50" / "data" / "save.dat") == 5, "the same file by its plain name");
        std::error_code gone;
        fs::remove_all(fs::path(L"\\\\?\\" + (root / std::string(40, 'd')).make_preferred().native()), gone);
        _wputenv_s(L"QILIN_NAND", flash.c_str());
        qilin::rt::init_nand("SOMP");
    }
    // A file held a moment without write sharing (a virus scanner reading the save just written):
    // its sync waits for it rather than failing (the game was told the save failed).
    {
        const HANDLE held = CreateFileW((home / "save.dat").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        check(held != INVALID_HANDLE_VALUE, "the save opened as a scanner would");
        std::thread release([held] {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            CloseHandle(held);
        });
        const bool synced = qilin::rt::sync_path(home / "save.dat");
        release.join();
        check(synced, "a sync waits for a file held a moment by another program");
    }
#endif

    using namespace qilin::rt;
    constexpr uint32_t name = 0x80000200u, info = 0x80000300u, buffer = 0x80000400u;
    const auto call = [&](void (*native)(Context&), uint32_t a, uint32_t b = 0, uint32_t d = 0) {
        c.r[3] = a, c.r[4] = b, c.r[5] = d;
        native(c);
        return static_cast<int32_t>(c.r[3]);
    };
    poke_string(name, "save.dat");
    check(call(qilin_native_NANDCreate, name) == -6 && fs::file_size(home / "save.dat") == 5,
          "a duplicate create preserves the existing save's bytes");
#if defined(_WIN32)
    {   // A save another program holds without sharing it (a virus scanner, a cloud folder) is waited for;
        // held for longer it is refused, and neither written nor deleted before the game has read it.
        const fs::path save = home / "save.dat";
        const auto hold = [&] { return CreateFileW(save.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr); };
        HANDLE held = hold();
        check(held != INVALID_HANDLE_VALUE, "the save held as a scanner would");
        std::thread release([held] {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            CloseHandle(held);
        });
        check(call(qilin_native_NANDOpen, name, info, 1) == 0, "an open waits for a save held a moment");
        release.join();
        check(call(qilin_native_NANDClose, info) == 0 && qilin::saves::unread_saves().take_note().empty(), "nothing is said of a moment's hold");
        qilin::saves::held_wait_ms = 50;
        held = hold();
        check(call(qilin_native_NANDOpen, name, info, 1) == -1, "a save held for longer is ACCESS, not missing");
        check(qilin::saves::unread_saves().take_note().find("save.dat") != std::string::npos, "the player is told which save is held");
        CloseHandle(held);
        check(call(qilin_native_NANDDelete, name) == -1 && call(qilin_native_NANDOpen, name, info, 2) == -1 && fs::file_size(save) == 5,
              "a save the game couldn't read isn't deleted or written");
        check(!qilin::saves::unread_saves().take_note().empty(), "the player is told that it wasn't saved");
        qilin::saves::unread_saves().failed("title/full.dat", "the disk is full");
        check(qilin::saves::unread_saves().take_note().starts_with("full.dat couldn't be saved (the disk is full)."), "and with the reason, when the disk refused it");
        check(call(qilin_native_NANDOpen, name, info, 3) == 0 && call(qilin_native_NANDWrite, info, buffer, 1) == -1 &&
                  call(qilin_native_NANDRead, info, buffer, 5) == 5 && call(qilin_native_NANDSeek, info, 0, 0) == 0 &&
                  call(qilin_native_NANDWrite, info, buffer, 5) == 5 && call(qilin_native_NANDClose, info) == 0,
              "once read it is the game's to write again");
        (void)qilin::saves::unread_saves().take_note();
        qilin::saves::held_wait_ms = 2000;
    }
#endif
    poke_string(name, "created.dat");
    check(call(qilin_native_NANDCreate, name) == 0 && fs::is_regular_file(home / "created.dat") &&
              fs::file_size(home / "created.dat") == 0,
          "exclusive create publishes an empty file");
    poke_string(name, "subdir");
    fs::create_directory(home / "subdir");
    check(call(qilin_native_NANDOpen, name, info, 1) == -8, "opening a directory as a file returns INVALID");

    poke_string(name, "save.dat");
    for (uint32_t i = 0; i < 15; ++i)
        check(call(qilin_native_NANDOpen, name, info + i * 4, 1) == 0, "open within the Wii descriptor limit");
    check(call(qilin_native_NANDOpen, name, info + 15 * 4, 1) == -10, "the sixteenth open returns MAXFD");
    for (uint32_t i = 0; i < 15; ++i) check(call(qilin_native_NANDClose, info + i * 4) == 0, "close a read-only descriptor");
    check(call(qilin_native_NANDOpen, name, info, 3) == 0, "reopen after releasing the descriptors");
    check(call(qilin_native_NANDWrite, info, 0, 0) == 0 && !g_open.at(info).written,
          "a zero-byte write does not mark an unchanged file as written");
    check(call(qilin_native_NANDRead, info, 0, 0) == 0, "a zero-byte read does not dereference a guest buffer");
    poke8(buffer, 'W');
    check(call(qilin_native_NANDWrite, info, buffer, 1) == 1 && call(qilin_native_NANDRead, info, buffer, 1) == 1 &&
              peek8(buffer) == 'h',
          "read after write resumes at the write position");
    check(call(qilin_native_NANDGetLength, info, answer) == 0 && peek32(answer) == 5,
          "length reports the file length");
    check(call(qilin_native_NANDSeek, info, 0, 1) == 2 && call(qilin_native_NANDSeek, info, 1, 2) == -8 &&
              call(qilin_native_NANDSeek, info, 0, 1) == 2,
          "length and invalid seeks preserve the active position");
    check(call(qilin_native_NANDClose, info) == 0, "close a written descriptor");
    // A file info that isn't open: what IOS answers depends on the stale descriptor it holds, so
    // the runtime stops there (Stop::Unsupported) rather than guess.
    const auto stops = [&](void (*native)(Context&), uint32_t a, uint32_t b = 0, uint32_t d = 0) {
        try {
            call(native, a, b, d);
        } catch (const Stop& stop) {
            return stop.kind == Stop::Unsupported && stop.value == a;
        }
        return false;
    };
    check(stops(qilin_native_NANDClose, info) && stops(qilin_native_NANDRead, info, buffer, 1) &&
              stops(qilin_native_NANDWrite, info, buffer, 1) && stops(qilin_native_NANDSeek, info, 0, 0) &&
              stops(qilin_native_NANDGetLength, info, answer),
          "operations on a closed file info stop");
    // The flash keeps names of at most 12 characters: a longer one is INVALID, not a file on the host.
    poke_string(name, "thirteen.chr");
    check(call(qilin_native_NANDCreate, name) == 0 && call(qilin_native_NANDDelete, name) == 0, "a 12-character name is a name");
    poke_string(name, "thirteen.char");
    check(call(qilin_native_NANDCreate, name) == -8 && !fs::exists(home / "thirteen.char"), "a 13-character name is INVALID");
    // A file the game has open isn't deleted (OPENFD), on any host.
    poke_string(name, "save.dat");
    check(call(qilin_native_NANDOpen, name, info, 1) == 0 && call(qilin_native_NANDDelete, name) == -14 && fs::exists(home / "save.dat") &&
              call(qilin_native_NANDClose, info) == 0,
          "an open file isn't deleted: OPENFD");
    poke_string(name, "/");
    check(call(qilin_native_NANDDelete, name) == -8 && fs::is_directory(home), "NAND deletion protects the root directory");

    // A file opened for writing is written in a copy beside it, which becomes the file at the close,
    // as the console's file system commits a file's changes then: a crash or a power cut partway
    // through a save leaves the save as it was, not half written.
    {
        const auto contents = [](const fs::path& p) {
            std::ifstream in(p, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        };
        const auto stages_in = [](const fs::path& dir) {
            size_t n = 0;
            std::error_code walk;
            for (fs::directory_iterator it(dir, walk), end; !walk && it != end; it.increment(walk))
                if (it->path().filename().u8string().starts_with(u8".qilin-nand-")) ++n;
            return n;
        };
        std::ofstream(home / "staged.dat", std::ios::binary) << "before";
        poke_string(name, "staged.dat");
        poke8(buffer, 'N');
        check(call(qilin_native_NANDOpen, name, info, 2) == 0 && call(qilin_native_NANDWrite, info, buffer, 1) == 1 &&
                  contents(home / "staged.dat") == "before" && stages_in(home) == 1,
              "a write isn't the file's before the close");
        check(call(qilin_native_NANDGetLength, info, answer) == 0 && peek32(answer) == 6, "the copy written has the file's length");
        check(call(qilin_native_NANDClose, info) == 0 && contents(home / "staged.dat") == "Nefore" && stages_in(home) == 0,
              "the close makes the copy the file, and leaves no copy behind");
        check(call(qilin_native_NANDOpen, name, info, 3) == 0 && call(qilin_native_NANDClose, info) == 0 && stages_in(home) == 0 &&
                  contents(home / "staged.dat") == "Nefore",
              "a file opened for writing and closed unwritten is unchanged, no copy left");
        // A run that ends with the file open for writing (a crash, a power cut): the save is as it was,
        // and the copy is dropped at the next start, as the console drops changes never committed.
        poke8(buffer, 'X');
        check(call(qilin_native_NANDOpen, name, info, 2) == 0 && call(qilin_native_NANDWrite, info, buffer, 1) == 1, "a write cut short by a crash");
        g_open.at(info).stream.close();
        g_open.erase(info);
        init_nand("SOMP");
        check(contents(home / "staged.dat") == "Nefore" && stages_in(home) == 0, "after a crash mid-save the save is as it was, the copy gone");
        // A safe open for writing (the Mii library's, NANDPrivateSafeOpenAsync) works on a copy and the
        // safe close commits it; it stopped the game before.
        poke8(buffer, 'S');
        c.r[3] = name, c.r[4] = info, c.r[5] = 3, c.r[6] = buffer, c.r[7] = 0x20, c.r[8] = 0, c.r[9] = 0;
        qilin_native_NANDPrivateSafeOpenAsync(c);
        const bool safe_opened = c.r[3] == 0;
        check(safe_opened && call(qilin_native_NANDWrite, info, buffer, 1) == 1 && g_open.contains(info) && contents(home / "staged.dat") == "Nefore",
              "a safe open for writing is accepted, its writes in a copy");
        c.r[3] = info, c.r[4] = 0, c.r[5] = 0;
        qilin_native_NANDSafeCloseAsync(c);
        const bool accepted = c.r[3] == 0;
        check(accepted && finish_nand_commits(5000) && !g_open.contains(info) && contents(home / "staged.dat") == "Sefore" && stages_in(home) == 0,
              "and the safe close puts the copy in the file's place");
        // The commit (sync and rename) runs off the game's thread: the call returns while the disk is
        // still busy with it (here a commit held up on purpose), and the next call naming a path, or a
        // synchronous close, waits for it, so the game never sees the file half saved.
        {
            poke8(buffer, 'A');
            c.r[3] = name, c.r[4] = info, c.r[5] = 3, c.r[6] = buffer, c.r[7] = 0x20, c.r[8] = 0, c.r[9] = 0;
            qilin_native_NANDPrivateSafeOpenAsync(c);
            check(c.r[3] == 0 && call(qilin_native_NANDWrite, info, buffer, 1) == 1, "a second save is written");
            std::promise<void> go;
            std::shared_future<void> released = go.get_future().share();
            commits().post([released] {
                released.wait();  // a disk slow to answer
                return std::string();
            });
            c.r[3] = info, c.r[4] = 0, c.r[5] = 0;
            const auto before = std::chrono::steady_clock::now();
            qilin_native_NANDSafeCloseAsync(c);
            const bool returned = std::chrono::steady_clock::now() - before < std::chrono::seconds(2);
            check(c.r[3] == 0 && returned && contents(home / "staged.dat") == "Sefore" && stages_in(home) == 1,
                  "an asynchronous safe close returns at once, its commit still waiting for the disk");
            std::thread disk([&go] {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                go.set_value();
            });
            const int32_t opened = call(qilin_native_NANDOpen, name, info, 1);  // waits for the commit
            const bool read_new = opened == 0 && call(qilin_native_NANDRead, info, buffer, 6) == 6 && std::string(reinterpret_cast<const char*>(memory.data() + (buffer - 0x80000000u)), 6) == "Aefore";
            check(read_new && call(qilin_native_NANDClose, info) == 0 && stages_in(home) == 0,
                  "the next open waits for the commit and reads the save as written");
            disk.join();
        }
        fs::remove(home / "staged.dat");
    }
    // Directories (NANDPrivateCreateDirAsync's work): one level at a time, EXISTS if there.
    poke_string(name, "newdir");
    check(call(create_dir, name) == 0 && fs::is_directory(home / "newdir") && call(create_dir, name) == -6, "a directory is made, once");
    poke_string(name, "nodir/sub");
    check(call(create_dir, name) == -12 && !fs::exists(home / "nodir"), "a directory in one that isn't there: NOEXISTS");
    poke_string(name, "nodir/x.dat");
    check(call(qilin_native_NANDCreate, name) == -12 && !fs::exists(home / "nodir"),
          "a file in a folder that isn't there: NOEXISTS, no folder made");
    poke_string(name, "thirteen.char");
    check(call(create_dir, name) == -8, "a directory name over 12 characters: INVALID");
    fs::remove(home / "newdir");
    check(call(qilin_native_NANDSetAutoErrorMessaging, 1) == 0 && call(qilin_native_NANDSetAutoErrorMessaging, 0) == 1,
          "NANDSetAutoErrorMessaging answers the previous setting");

    // One save for every region (builds.hpp's save_game_code): the USA release (SOME) sees its own
    // title's paths, and they are the PAL release's (SOMP) folder on the host.
    qilin::rt::init_nand("SOME01", "SOMP");
    const auto guest_text = [&](uint32_t addr, size_t most) {  // up to a NUL or `most` bytes
        std::string s;
        for (uint8_t ch; s.size() < most && (ch = peek8(addr)) != 0; ++addr) s += char(ch);
        return s;
    };
    c.r[3] = buffer;
    qilin_native_NANDGetHomeDir(c);
    check(guest_text(buffer, 64) == "/title/00010000/534f4d45/data", "the USA release's home is its own title's, as the game sees it");
    poke_string(name, "usa.dat");
    check(call(qilin_native_NANDCreate, name) == 0 && fs::is_regular_file(home / "usa.dat") &&
              !fs::exists(flash / "title" / "00010000" / "534f4d45"),
          "a relative path lands in the shared (PAL) title folder");
    poke_string(name, "/title/00010000/534f4d45/data/save.dat");
    check(call(qilin_native_NANDOpen, name, info, 1) == 0 && call(qilin_native_NANDRead, info, buffer, 5) == 5 &&
              guest_text(buffer + 1, 4) == "hole" && call(qilin_native_NANDClose, info) == 0,
          "the PAL release's save reads through the USA title's absolute path");
    poke_string(name, "/title/00010000/534f4d45x/data/save.dat");
    check(call(qilin_native_NANDOpen, name, info, 1) == -12, "only the whole title folder is shared, not a name that begins like it");
    qilin::rt::init_nand("SOMP01");
    c.r[3] = buffer;
    qilin_native_NANDGetHomeDir(c);
    check(guest_text(buffer, 64) == "/title/00010000/534f4d50/data", "the PAL release's home is unchanged");

    // The synchronous calls from a guest thread that may sleep (blocking.hpp): the open's copy, the
    // write, the read and the close's commit done on the commit thread while it sleeps. Another
    // guest thread's call on the files meanwhile settles the one under way first: it sees the
    // write made, and a read's bytes reach the game's buffer only when it is finished.
    {
        struct Asleep final : Sleeper {
            std::mutex m;
            std::condition_variable cv;
            std::deque<std::function<void(Context&)>> posted;
            std::function<void()> meanwhile;  // another guest thread's calls, while the caller sleeps
            int sleeps = 0, wakes = 0;
            bool can_sleep(const Context&) override { return true; }
            uint32_t open_queue(Context& ctx) override {
                ctx.r[1] -= 16;
                return ctx.r[1] + 8;
            }
            void close_queue(Context& ctx, uint32_t queue) override { ctx.r[1] = queue + 8; }
            void sleep(Context& ctx, uint32_t) override {
                ++sleeps;
                if (meanwhile) std::exchange(meanwhile, nullptr)();
                std::function<void(Context&)> handler;
                {
                    std::unique_lock l(m);
                    cv.wait(l, [this] { return !posted.empty(); });
                    handler = std::move(posted.front());
                    posted.pop_front();
                }
                handler(ctx);  // (the interrupt, at a safe point)
            }
            void wake(Context&, uint32_t) override { ++wakes; }
            void post(std::function<void(Context&)> handler) override {
                const std::lock_guard l(m);
                posted.push_back(std::move(handler));
                cv.notify_all();
            }
            bool disable() override { return true; }
            void restore(Context&, bool) override {}
            void expect(int) override {}
        } asleep;
        constexpr uint32_t length_at = 0x80000600u, back = 0x80000700u, stack = 0x80000F00u;
        Context other;
        uint32_t seen_length = 0;
        bool untouched = false;
        c.r[1] = stack;
        poke_string(name, "asleep.dat");
        const bool made = call(qilin_native_NANDCreate, name) == 0;
        g_sleeper = &asleep;
        const bool opened = call(qilin_native_NANDOpen, name, info, 3) == 0;
        poke_string(buffer, "WXYZ");
        asleep.meanwhile = [&] {
            other.r[3] = info, other.r[4] = length_at;
            qilin_native_NANDGetLength(other);
            seen_length = other.r[3] == 0 ? peek32(length_at) : ~0u;
        };
        const bool wrote = call(qilin_native_NANDWrite, info, buffer, 4) == 4;
        const bool sought = call(qilin_native_NANDSeek, info, 0, 0) == 0;
        for (uint32_t k = 0; k < 4; ++k) poke8(back + k, 0xEE);
        asleep.meanwhile = [&] { untouched = peek32(back) == 0xEEEEEEEEu; };
        const bool got_back = call(qilin_native_NANDRead, info, back, 4) == 4 && guest_text(back, 4) == "WXYZ";
        const bool closed = call(qilin_native_NANDClose, info) == 0;
        g_sleeper = nullptr;
        std::ifstream saved(home / "asleep.dat", std::ios::binary);
        const std::string on_disk((std::istreambuf_iterator<char>(saved)), std::istreambuf_iterator<char>());
        check(made && opened && wrote && sought && got_back && closed && on_disk == "WXYZ", "the synchronous calls asleep do what they do at once");
        check(asleep.sleeps == 4 && asleep.wakes == 4 && c.r[1] == stack, "the open, the write, the read and the close each sleep until their interrupt");
        check(seen_length == 4, "another thread's call meanwhile waits for the write under way (settled), and sees it made");
        check(untouched, "a read's bytes reach the game's buffer only when it is finished, not while the host reads");

        // The path calls asleep too: a create, a type and a status looked up, a move, a delete, a
        // directory made and the free space asked each go to the disk on the commit thread while the
        // caller sleeps (they did their disk work with every guest thread held up). Another guest
        // thread's path call meanwhile (here one that can't sleep, as an interrupt handler's) sees the
        // call under way done.
        const auto meanwhile_type = [&](const char* path, int32_t& seen) {
            asleep.meanwhile = [&, path] {
                g_sleeper = nullptr;  // (that thread can't sleep)
                poke_string(0x80000800u, path);
                other.r[3] = 0x80000800u, other.r[4] = 0x80000880u;
                qilin_native_NANDGetType(other);
                seen = other.r[3] == 0 ? peek8(0x80000880u) : static_cast<int32_t>(other.r[3]);
                g_sleeper = &asleep;
            };
        };
        asleep.sleeps = asleep.wakes = 0;
        g_sleeper = &asleep;
        int32_t seen_create = 0, seen_move = 0, seen_delete = 0;
        poke_string(name, "made.dat");
        meanwhile_type("made.dat", seen_create);
        const bool created = call(qilin_native_NANDCreate, name) == 0 && fs::is_regular_file(home / "made.dat");
        check(created && asleep.sleeps == 1 && asleep.wakes == 1 && c.r[1] == stack, "NANDCreate sleeps until its interrupt and makes the file");
        check(seen_create == 1, "another thread's call meanwhile sees the file made");
        const bool typed = call(qilin_native_NANDGetType, name, length_at) == 0 && peek8(length_at) == 1;
        const bool status = call(qilin_native_NANDGetStatus, name, length_at) == 0 && peek8(length_at + 7) == 0x30;
        poke_string(back, "nothere.dat");
        const bool no_status = call(qilin_native_NANDGetStatus, back, length_at) == -12;
        check(typed && status && no_status && asleep.sleeps == 4 && asleep.wakes == 4 && c.r[1] == stack,
              "NANDGetType and NANDGetStatus sleep for their look at the disk, their answers as before");
        poke_string(name, "made.dat");
        poke_string(back, "/tmp");
        meanwhile_type("/tmp/made.dat", seen_move);
        const bool moved = call(qilin_native_NANDMove, name, back) == 0 && fs::is_regular_file(flash / "tmp" / "made.dat") &&
                           !fs::exists(home / "made.dat");
        check(moved && asleep.sleeps == 5 && asleep.wakes == 5 && seen_move == 1, "NANDMove sleeps until its interrupt; another call meanwhile sees it moved");
        poke_string(name, "/tmp/made.dat");
        meanwhile_type("/tmp/made.dat", seen_delete);
        const bool deleted = call(qilin_native_NANDDelete, name) == 0 && !fs::exists(flash / "tmp" / "made.dat");
        check(deleted && asleep.sleeps == 6 && asleep.wakes == 6 && seen_delete == -12, "NANDDelete sleeps until its interrupt; another call meanwhile sees it gone");
        poke_string(name, "sleepdir");
        const bool dir_made = call(create_dir, name) == 0 && fs::is_directory(home / "sleepdir");
        c.r[3] = 1, c.r[4] = 1, c.r[5] = answer;
        qilin_native_NANDCheck(c);
        const bool fits = c.r[3] == 0 && peek32(answer) == 0;
        check(dir_made && fits && asleep.sleeps == 8 && asleep.wakes == 8 && c.r[1] == stack,
              "a directory made and NANDCheck's free space sleep too");
        // What is answered from the call alone doesn't sleep: a path the flash can't have, a seek.
        poke_string(name, "thirteen.char");
        check(call(qilin_native_NANDCreate, name) == -8 && call(qilin_native_NANDDelete, name) == -8 && asleep.sleeps == 8,
              "a call refused for its path is answered at once");
        g_sleeper = nullptr;
        std::error_code gone;
        fs::remove(home / "sleepdir", gone);
    }

    // The asynchronous forms: accepted at once, their work on the commit thread (held here until
    // the check at the call is made), their callbacks (result, block) as interrupts once it is done,
    // in the order asked. Before, the work was done at the call and only the callback came later.
    {
        const auto deliver_all = [&] {
            while (wait_and_deliver(c)) {
            }
        };
        (void)finish_nand_commits(5000);
        deliver_all();  // (the callbacks of the requests above)
        g_calls.clear();
        constexpr uint32_t cb = 0x80300000u, out = 0x80000600u, data = 0x80000700u;
        // `at_call` makes one request and says whether it is accepted, its work not done yet; then the
        // work goes on and its callback is delivered: the callback heard.
        const auto held = [&](const std::function<bool()>& at_call) {
            std::promise<void> go;
            g_gate_open = go.get_future().share();
            g_async_gate = [] { g_gate_open.wait(); };
            const bool ok = at_call() && g_calls.empty();
            go.set_value();
            (void)finish_nand_commits(5000);
            g_async_gate = nullptr;
            deliver_all();
            return ok;
        };
        const auto heard = [&](uint32_t fn, int32_t result, uint32_t block) {
            const bool ok = g_calls == std::vector<Called>{{fn, static_cast<uint32_t>(result), block}};
            g_calls.clear();
            return ok;
        };
        const auto request = [&](void (*native)(Context&), std::initializer_list<uint32_t> args) {
            unsigned r = 3;
            for (const uint32_t a : args) c.r[r++] = a;
            native(c);
            return c.r[3] == 0;
        };
        poke_string(name, "async.dat");
        check(held([&] { return request(qilin_native_NANDPrivateCreateAsync, {name, 0x30, 0, cb, 0x11}) && !fs::exists(home / "async.dat"); }) &&
                  heard(cb, 0, 0x11) && fs::is_regular_file(home / "async.dat"),
              "NANDPrivateCreateAsync: made on the commit thread, the callback (OK, block) after");
        check(held([&] { return request(qilin_native_NANDPrivateGetTypeAsync, {name, out, cb + 4, 0x12}) && peek8(out) != 1; }) &&
                  heard(cb + 4, 0, 0x12) && peek8(out) == 1,
              "NANDPrivateGetTypeAsync: the type written when its work is done, then the callback");
        poke32(out, 0xEEEEEEEEu), poke32(out + 4, 0xEEEEEEEEu);
        check(held([&] { return request(qilin_native_NANDPrivateGetStatusAsync, {name, out, cb + 8, 0x13}) && peek8(out + 7) == 0xEE; }) &&
                  heard(cb + 8, 0, 0x13) && peek8(out + 7) == 0x30,
              "NANDPrivateGetStatusAsync: the status written when its work is done, then the callback");
        check(held([&] { return request(qilin_native_NANDOpenAsync, {name, info, 3, cb + 12, 0x14}) && !g_open.contains(info); }) &&
                  heard(cb + 12, 0, 0x14) && g_open.contains(info),
              "NANDOpenAsync: opened on the commit thread, then the callback");
        poke_string(data, "QRST");
        check(held([&] { return request(qilin_native_NANDWriteAsync, {info, data, 4, cb + 16, 0x15}) && !g_open.at(info).written; }) &&
                  heard(cb + 16, 4, 0x15) && g_open.at(info).written,
              "NANDWriteAsync: written on the commit thread, the callback the bytes written");
        check(request(qilin_native_NANDSeekAsync, {info, 0, 0, cb + 20, 0x16}) && (deliver_all(), heard(cb + 20, 0, 0x16)),
              "NANDSeekAsync: the callback the new position");
        poke32(data, 0xEEEEEEEEu);
        check(held([&] { return request(qilin_native_NANDReadAsync, {info, data, 4, cb + 24, 0x17}) && peek32(data) == 0xEEEEEEEEu; }) &&
                  heard(cb + 24, 4, 0x17) && guest_text(data, 4) == "QRST",
              "NANDReadAsync: the bytes in the game's buffer when its work is done, then the callback");
        check(held([&] { return request(qilin_native_NANDCloseAsync, {info, cb + 28, 0x18}) && g_open.contains(info); }) &&
                  heard(cb + 28, 0, 0x18) && !g_open.contains(info) && fs::file_size(home / "async.dat") == 4,
              "NANDCloseAsync: closed and committed on the commit thread, then the callback");
        poke_string(name, "/tmp/adir");
        check(held([&] { return request(qilin_native_NANDPrivateCreateDirAsync, {name, 0x30, 0, cb + 32, 0x19}) && !fs::exists(flash / "tmp" / "adir"); }) &&
                  heard(cb + 32, 0, 0x19) && fs::is_directory(flash / "tmp" / "adir"),
              "NANDPrivateCreateDirAsync: made on the commit thread, then the callback");
        check(held([&] { return request(qilin_native_NANDPrivateDeleteAsync, {name, cb + 36, 0x1A}) && fs::exists(flash / "tmp" / "adir"); }) &&
                  heard(cb + 36, 0, 0x1A) && !fs::exists(flash / "tmp" / "adir"),
              "NANDPrivateDeleteAsync: deleted on the commit thread, then the callback");
        poke_string(name, "async.dat");
        check(held([&] { return request(qilin_native_NANDPrivateSafeOpenAsync, {name, info, 1, 0, 0, cb + 40, 0x1B}) && !g_open.contains(info); }) &&
                  heard(cb + 40, 0, 0x1B) && g_open.contains(info),
              "NANDPrivateSafeOpenAsync: opened on the commit thread, then the callback");
        // A failure is the callback's result, as the synchronous call's: a file that isn't there.
        constexpr uint32_t missing = 0x80000800u;
        poke_string(missing, "missing.dat");
        check(held([&] { return request(qilin_native_NANDPrivateGetTypeAsync, {missing, out, cb + 44, 0x1C}); }) && heard(cb + 44, -12, 0x1C),
              "a request that fails: its result through the callback");

        // In the order asked, the quick ones too: a chain made without waiting, its callbacks after.
        poke32(data, 0xEEEEEEEEu);
        const bool chain = request(qilin_native_NANDGetLengthAsync, {info, out, cb + 48, 0x21}) &&
                           request(qilin_native_NANDReadAsync, {info, data, 4, cb + 52, 0x22}) &&
                           request(qilin_native_NANDSeekAsync, {info, 1, 0, cb + 56, 0x23}) &&
                           request(qilin_native_NANDSafeCloseAsync, {info, cb + 60, 0x24}) &&
                           request(qilin_native_NANDPrivateDeleteAsync, {name, cb + 64, 0x25}) &&
                           request(qilin_native_NANDPrivateGetTypeAsync, {name, out + 8, cb + 68, 0x26});
        deliver_all();
        check(chain && g_calls == std::vector<Called>{{cb + 48, 0, 0x21}, {cb + 52, 4, 0x22}, {cb + 56, 1, 0x23}, {cb + 60, 0, 0x24},
                                                      {cb + 64, 0, 0x25}, {cb + 68, static_cast<uint32_t>(-12), 0x26}} &&
                  peek32(out) == 4 && guest_text(data, 4) == "QRST" && !fs::exists(home / "async.dat"),
              "a chain of requests: each sees the one before it done, the callbacks in the order asked");
        g_calls.clear();
    }

    std::error_code ec;
    fs::remove_all(root, ec);
    return failures ? 1 : 0;
}
