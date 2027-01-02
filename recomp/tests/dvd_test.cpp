// The disc's reads (dvd.cpp) on a synthetic extracted disc: no game files.
#include "../runtime/dvd.cpp"
#include "deep_folder.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <random>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

// What `qilin lift --runtime` and the rest of qilin_run would supply: nothing is called here.
namespace qilin::rt {
extern const NativeEntry g_natives[] = {{0, "", ""}};
extern const size_t g_native_count = 0;
// The scheduler calls an interrupt's delivery makes, which do nothing here.
extern const Symbol g_symbols[] = {{0x80200000u, "OSDisableScheduler"}, {0x80200010u, "OSEnableScheduler"}, {0x80200020u, "__OSReschedule"}};
extern const size_t g_symbol_count = 3;
// (The guest functions the test has: callbacks at kTestCallback and the next few words, which note
// their arguments and the interrupt enable.)
constexpr uint32_t kTestCallback = 0x80300000u;
uint32_t g_called = 0, g_called_r3 = ~0u, g_called_r4 = 0;
bool g_called_enabled = true;
struct Called {
    uint32_t fn, r3, r4;
    bool enabled;
    bool operator==(const Called&) const = default;
};
std::vector<Called> g_calls;
void call(Context& c, uint32_t target, uint32_t from) {
    if (target >= 0x80200000u && target <= 0x80200020u) {  // the scheduler
        c.ret = from;
        return;
    }
    if (target < kTestCallback || target >= kTestCallback + 0x20) bad_jump(from, target);
    ++g_called, g_called_r3 = c.r[3], g_called_r4 = c.r[4], g_called_enabled = interrupts_enabled();
    g_calls.push_back({target, c.r[3], c.r[4], g_called_enabled});
    c.ret = from;
}
void report_profile() {}
}  // namespace qilin::rt

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}
void put32(std::vector<uint8_t>& b, size_t at, uint32_t v) {
    for (unsigned k = 0; k < 4; ++k) b[at + k] = static_cast<uint8_t>(v >> (24 - 8 * k));
}
}  // namespace

int main() {
    namespace fs = std::filesystem;
    fs::path root = fs::temp_directory_path() / "qilin_dvd_test";
    root += "-" + std::to_string(std::random_device{}());  // this run's own: runs at once can't share it
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "sys");
    fs::create_directories(root / "files");
    // The root, then a.dat (5 bytes at 0x40) and b.dat (8 bytes at 0x48): packed 4 bytes apart.
    std::vector<uint8_t> fst(3 * 12 + 12, 0);
    fst[0] = 1;
    put32(fst, 8, 3);
    put32(fst, 16, 0x40 >> 2), put32(fst, 20, 5);
    put32(fst, 24, 6), put32(fst, 28, 0x48 >> 2), put32(fst, 32, 8);
    std::memcpy(fst.data() + 36, "a.dat\0b.dat", 11);
    { std::ofstream(root / "sys" / "fst.bin", std::ios::binary).write(reinterpret_cast<const char*>(fst.data()), std::streamsize(fst.size())); }
    { std::ofstream(root / "files" / "a.dat", std::ios::binary) << "AAAAA"; }
    { std::ofstream(root / "files" / "b.dat", std::ios::binary) << "BBBBBBBB"; }
    check(qilin::rt::open_disc(root), "the disc opens");

    // Invalid tables must not replace the mounted disc, and another valid
    // table must not inherit its predecessor's offset index.
    const auto write_table = [&](const std::vector<uint8_t>& bytes) {
        std::ofstream(root / "sys" / "fst.bin", std::ios::binary | std::ios::trunc)
            .write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    };
    auto invalid = fst;
    invalid[12] = 2;
    write_table(invalid);
    check(!qilin::rt::open_disc(root) && qilin::rt::disc_fst_size() == fst.size(), "a failed mount preserves the previous disc");
    qilin::rt::disc = {};
    check(!qilin::rt::open_disc(root), "unknown entry types are rejected");
    qilin::rt::disc = {};
    invalid = fst;
    invalid.pop_back();
    write_table(invalid);
    check(!qilin::rt::open_disc(root), "unterminated names are rejected");
    qilin::rt::disc = {};
    invalid = fst;
    put32(invalid, 4, 1);
    write_table(invalid);
    check(!qilin::rt::open_disc(root), "the root must name itself as parent");
    qilin::rt::disc = {};
    invalid = fst;
    put32(invalid, 12, 0x01000000);
    put32(invalid, 16, 1);
    put32(invalid, 20, 2);
    write_table(invalid);
    check(!qilin::rt::open_disc(root), "directory parent indices must match the enclosing directory");
    write_table(fst);
    qilin::rt::disc = {};
    check(qilin::rt::open_disc(root), "a valid mount can follow invalid tables");
    check(qilin::rt::open_disc(root), "a second valid mount rebuilds its offset index");
    std::error_code resize_error;
    fs::resize_file(root / "sys" / "fst.bin", (88ull << 20) + 1, resize_error);
    check(!resize_error && !qilin::rt::open_disc(root), "an oversized file table is rejected before parsing");
    write_table(fst);
    // An extraction without files/ (cut short) is turned away at the start, not at the first read.
    std::error_code rename_error;
    fs::rename(root / "files", root / "files-gone", rename_error);
    check(!rename_error && !qilin::rt::open_disc(root) && qilin::rt::disc_fst_size() == fst.size(), "a disc without its files folder is rejected");
    fs::rename(root / "files-gone", root / "files", rename_error);
    check(!rename_error && qilin::rt::open_disc(root), "the disc opens again with its files folder back");

    // The player's own files in the disc's place: by their path, or below a folder of the mod's; others aren't used.
    {
        const auto saved = qilin::rt::disc;
        const fs::path mods = root / "mods";
        check(qilin::rt::use_mods(mods) == 0, "without a mods folder the disc's files play");
        fs::create_directories(mods / "z pack"), fs::create_directories(mods / "b pack" / "deeper");
        { std::ofstream(mods / "A.DAT", std::ios::binary) << "my own file"; }
        { std::ofstream(mods / "b.dat", std::ios::binary); }  // (empty)
        { std::ofstream(mods / "b pack" / "deeper" / "b.dat", std::ios::binary) << "too deep"; }
        { std::ofstream(mods / "read me.txt", std::ios::binary) << "words"; }
        check(qilin::rt::use_mods(mods) == 1, "one of the disc's files is replaced, in any case of its name");
        const auto& e = qilin::rt::disc.entries[1];
        check(e.size == 11 && e.instead == mods / "A.DAT" && qilin::rt::disc.entries[2].instead.empty(), "with its own length, and the others stay");
        qilin::rt::Plan plan;
        const bool planned = qilin::rt::plan_read(0, 0x40 >> 2, 0x80001000u, 32, 0, plan);
        check(planned && plan.has_main && plan.main.host == mods / "A.DAT" && plan.main.count == 11 && plan.size == 11, "what the game reads there is the player's file");
        { std::ofstream(mods / "z pack" / "a.dat", std::ios::binary) << "the pack's"; }
        qilin::rt::disc = saved;
        check(qilin::rt::use_mods(mods) == 1 && qilin::rt::disc.entries[1].size == 10, "of two the later in name order plays");
        qilin::rt::disc = saved;
        fs::remove_all(mods);
    }
    // A disc very deep in folders, as the launcher names one on Windows (\\?\C:\...): a file in a
    // folder of the disc is found, one whose name isn't ASCII too.
    {
        const auto saved = qilin::rt::disc;
        const deep::Folder far_down("qilin-dvd-test");
        const fs::path deep_disc = far_down.path / "disc";
        fs::create_directories(deep_disc / "sys");
        fs::create_directories(deep_disc / "files" / "d");
        std::vector<uint8_t> table(4 * 12 + 16, 0);
        table[0] = 1;
        put32(table, 8, 4);
        put32(table, 12, 0x01000000), put32(table, 20, 4);  // d/
        put32(table, 24, 2), put32(table, 28, 0x40 >> 2), put32(table, 32, 5);
        put32(table, 36, 8), put32(table, 40, 0x48 >> 2), put32(table, 44, 5);
        std::memcpy(table.data() + 48, "d\0a.dat\0\x83" "b.dat\0", 15);
        std::ofstream(deep_disc / "sys" / "fst.bin", std::ios::binary)
            .write(reinterpret_cast<const char*>(table.data()), std::streamsize(table.size()));
        std::ofstream(deep_disc / "files" / "d" / "a.dat", std::ios::binary) << "AAAAA";
        std::ofstream(deep_disc / "files" / "d" / "%83b.dat", std::ios::binary) << "BBBBB";
        check(qilin::rt::open_disc(deep_disc), "a disc very deep in folders opens");
        const auto text = [](size_t entry) {
            std::ifstream f(qilin::rt::host_file(qilin::rt::disc.assets, qilin::rt::disc.entries[entry].path), std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(f), {});
        };
        check(qilin::rt::disc.entries.size() == 4 && text(2) == "AAAAA" && text(3) == "BBBBB", "and so do the files in its folders");
        qilin::rt::disc = saved;
    }

    // The SDK's path lookup: a '/' after a '/' goes back to the root; a component before a '/'
    // names a directory (a file of that name is passed over).
    {
        const auto saved = qilin::rt::disc;
        auto& en = qilin::rt::disc.entries;
        en.clear();
        en.resize(5);
        en[0].dir = true, en[0].next = 5;
        en[1].dir = true, en[1].name = "d", en[1].parent = 0, en[1].next = 3;
        en[2].name = "f.dat";
        en[3].name = "f2.dat";
        en[4].dir = false, en[4].name = "e";  // a file "e" before a directory "e" would be passed over
        check(qilin::rt::entry_of("d//f2.dat") == 3 && qilin::rt::entry_of("d//f.dat") == -1, "\"d//x\" is looked up from the root");
        check(qilin::rt::entry_of("d/f.dat") == 2 && qilin::rt::entry_of("D/F.DAT") == 2 && qilin::rt::entry_of("/d/../d/f.dat") == 2 &&
                  qilin::rt::entry_of("d/") == 1 && qilin::rt::entry_of("../f2.dat") == 3,
              "paths: case, '..', a trailing '/'");
        check(qilin::rt::entry_of("d/f.dat/") == -1 && qilin::rt::entry_of("e/x") == -1, "a file isn't a directory");
        qilin::rt::disc = saved;
    }
    // A Shift-JIS name (a Japanese disc's) is found as the extraction writes it, its bytes as %XX;
    // another tool's raw name is still the fallback.
    { std::ofstream(root / "files" / "%83e.dat", std::ios::binary) << "J"; }
    check(qilin::rt::host_file(root / "files", "\x83" "e.dat") == root / "files" / "%83e.dat",
          "a Shift-JIS name is read from its escaped file");
    check(qilin::rt::host_file(root / "files", "a.dat") == root / "files" / "a.dat", "an ASCII name is as it is");
    fs::remove(root / "files" / "%83e.dat", ec);

    std::vector<uint8_t> memory(0x2000, 0xEE);
    qilin::rt::g_mem = memory.data() - 0x80000000u;
    constexpr uint32_t fi = 0x80000100u, buffer = 0x80001000u;
    qilin::rt::Context c;
    qilin::rt::poke32(fi + qilin::rt::kCbTransferred, 123);
    c.r[3] = 1, c.r[4] = fi;  // a.dat
    qilin::rt::qilin_native_DVDFastOpen(c);
    check(c.r[3] == 1, "a.dat opens");
    check(qilin::rt::peek32(fi + qilin::rt::kCbTransferred) == 0, "opening a file clears the previous byte count");
    // The reader's thread can't be made (the first read starts it): an asynchronous read is made at
    // once and completes, and the reader isn't taken as started; once a thread can be made, it is.
    {
        namespace rt = qilin::rt;
        const auto spawn = rt::g_spawn_reader;
        rt::g_spawn_reader = [] { throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again)); };
        rt::set_interrupts_enabled(true);
        const auto read_once = [&](uint32_t callback) {
            std::memset(memory.data() + 0x1000, 0xEE, 8);
            rt::g_calls.clear();
            c.r[3] = fi, c.r[4] = buffer, c.r[5] = 8, c.r[6] = 0, c.r[7] = callback, c.r[8] = 2;
            rt::qilin_native_DVDReadAsyncPrio(c);
            const bool asked = c.r[3] == 1;
            while (rt::wait_and_deliver(c)) {
            }
            return asked && rt::g_calls.size() == 1 && rt::g_calls[0].fn == callback && rt::g_calls[0].r3 == 8 && rt::g_calls[0].r4 == fi &&
                   std::memcmp(memory.data() + 0x1000, "AAAAA\0\0\0", 8) == 0 && rt::peek32(fi + rt::kCbState) == rt::kStateEnd;
        };
        check(read_once(rt::kTestCallback) && !rt::reader().started, "without a reader thread an asynchronous read is made at once and completes");
        check(read_once(rt::kTestCallback + 4) && !rt::reader().started, "and so is the next (no read left waiting for a reader that never ran)");
        rt::g_spawn_reader = spawn;
        check(read_once(rt::kTestCallback) && rt::reader().started, "the reader starts at a later read once its thread can be made");
        rt::g_calls.clear();
        rt::g_called = 0, rt::g_called_r3 = ~0u, rt::g_called_r4 = 0, rt::g_called_enabled = true;
    }
    // 32 bytes from a.dat (the drive's unit): its five, the gap's three (zeros), b.dat's eight, then nothing.
    c.r[3] = fi, c.r[4] = buffer, c.r[5] = 32, c.r[6] = 0, c.r[7] = 2;
    qilin::rt::qilin_native_DVDReadPrio(c);
    const std::string want = std::string("AAAAA") + std::string(3, '\0') + "BBBBBBBB" + std::string(16, '\0');
    check(c.r[3] == 32, "the read reports its length");
    check(qilin::rt::peek32(fi + qilin::rt::kCbTransferred) == 32, "a synchronous read records the transferred bytes");
    check(std::memcmp(memory.data() + 0x1000, want.data(), 32) == 0, "a read past a file's end gets what follows it on the disc");
    qilin::rt::g_open_files.close_all();  // (the files the reads keep open, before the folder moves)
    fs::rename(root / "files", root / "root");
    check(qilin::rt::open_disc(root), "a disc with assets under root opens");
    std::memset(memory.data() + 0x1000, 0xEE, 32);
    c.r[3] = fi, c.r[4] = buffer, c.r[5] = 32, c.r[6] = 0, c.r[7] = 2;
    qilin::rt::qilin_native_DVDReadPrio(c);
    check(c.r[3] == 32 && std::memcmp(memory.data() + 0x1000, want.data(), 32) == 0,
          "assets under root use the same offsets and padding");
    qilin::rt::g_open_files.close_all();  // (the files the reads keep open, before the folder moves)
    fs::rename(root / "root", root / "files");
    check(qilin::rt::open_disc(root), "a disc with assets under files opens again");
    // From inside the tail only.
    c.r[3] = fi, c.r[4] = buffer, c.r[5] = 8, c.r[6] = 8, c.r[7] = 2;
    qilin::rt::qilin_native_DVDReadPrio(c);
    check(std::memcmp(memory.data() + 0x1000, "BBBBBBBB", 8) == 0, "a read starting past the end");
    qilin::rt::poke32(fi + qilin::rt::kCbTransferred, 8);
    c.r[3] = fi, c.r[4] = 0, c.r[5] = 8, c.r[6] = 0;
    qilin::rt::qilin_native_DVDReadPrio(c);
    check(c.r[3] == 0xFFFFFFFFu && qilin::rt::peek32(fi + qilin::rt::kCbTransferred) == 0,
          "a failed synchronous read clears the previous byte count");
    c.r[3] = 0xFFFFFFD0u, c.r[4] = buffer, c.r[5] = 8, c.r[6] = 0;
    qilin::rt::qilin_native_DVDReadPrio(c);
    check(c.r[3] == 0xFFFFFFFFu, "a wrapped command block is rejected");

    // The idle loop with nothing queued and no timer, while host work will post an interrupt
    // (blocking.hpp): it waits for that interrupt, rather than finding nothing could wake a thread.
    {
        bool ran = false;
        qilin::rt::expect_host_interrupt(1);
        std::thread poster([&ran] {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            qilin::rt::post_interrupt([&ran](qilin::rt::Context&) { ran = true; }, 1);
            qilin::rt::expect_host_interrupt(-1);
        });
        const bool waited = qilin::rt::wait_and_deliver(c);
        poster.join();
        check(waited && ran && !qilin::rt::wait_and_deliver(c), "the idle loop waits for an interrupt host work will post, and only then");
    }
    // DVDReadPrio from a guest thread that may sleep: the reader reads it while the caller sleeps
    // (the other guest threads run); its bytes land in the game's buffer at the interrupt that
    // wakes the caller, not while the host reads; the block reads as busy meanwhile.
    {
        namespace rt = qilin::rt;
        struct OneThread final : rt::Sleeper {
            uint32_t buffer = 0;
            int sleeps = 0, wakes = 0;
            bool untouched = true, busy = true;
            uint32_t block = 0;
            std::function<void()> during;  // once, at the first sleep: another guest thread's call
            bool can_sleep(const rt::Context&) override { return true; }
            uint32_t open_queue(rt::Context& ctx) override {
                ctx.r[1] -= 16;
                return ctx.r[1] + 8;
            }
            void close_queue(rt::Context& ctx, uint32_t queue) override { ctx.r[1] = queue + 8; }
            void sleep(rt::Context& ctx, uint32_t) override {
                ++sleeps;
                untouched = untouched && rt::peek32(buffer) == 0xEEEEEEEEu;
                busy = busy && rt::peek32(block + rt::kCbState) == rt::kStateBusy;
                if (during) std::exchange(during, nullptr)();
                (void)rt::wait_and_deliver(ctx);  // (another thread's safe point, or the idle loop)
            }
            void wake(rt::Context&, uint32_t) override { ++wakes; }
            void post(std::function<void(rt::Context&)> handler) override { rt::post_interrupt(std::move(handler), 1); }
            bool disable() override {
                const bool was = rt::interrupts_enabled();
                rt::set_interrupts_enabled(false);
                return was;
            }
            void restore(rt::Context&, bool on) override { rt::set_interrupts_enabled(on); }
            void expect(int delta) override { rt::expect_host_interrupt(delta); }
        } one;
        constexpr uint32_t asleep_fi = 0x80000500u, asleep_buffer = 0x80001800u, stack = 0x80001F00u;
        one.buffer = asleep_buffer, one.block = asleep_fi;
        std::memset(memory.data() + 0x1800, 0xEE, 16);
        c.r[3] = 1, c.r[4] = asleep_fi;  // a.dat
        rt::qilin_native_DVDFastOpen(c);
        rt::g_sleeper = &one;
        c.r[1] = stack;
        c.r[3] = asleep_fi, c.r[4] = asleep_buffer, c.r[5] = 8, c.r[6] = 0, c.r[7] = 2;
        rt::qilin_native_DVDReadPrio(c);
        rt::g_sleeper = nullptr;
        check(c.r[3] == 8 && std::memcmp(memory.data() + 0x1800, "AAAAA\0\0\0", 8) == 0 && rt::peek32(asleep_fi + rt::kCbTransferred) == 8 &&
                  rt::peek32(asleep_fi + rt::kCbState) == rt::kStateEnd,
              "a synchronous read asleep reads what one at once does");
        check(one.sleeps >= 1 && one.wakes == 1 && one.untouched && one.busy && c.r[1] == stack,
              "it sleeps until its interrupt wakes it; the buffer untouched and the block busy meanwhile");

        // Cancelled by another guest thread while it sleeps, as the SDK's: the block CANCELED,
        // DVDReadPrio CANCELED (-3), the game's buffer as it was (the host's bytes dropped), the
        // cancel's callback (0, block) with interrupts off, and the caller woken once. It read on
        // and ended as END with its length.
        const auto cancelled_while_asleep = [&](const std::function<uint32_t(rt::Context&)>& cancel, uint32_t& answer) {
            std::memset(memory.data() + 0x1800, 0xEE, 16);
            rt::poke32(asleep_fi + rt::kCbTransferred, 123);
            rt::g_calls.clear();
            one.sleeps = 0, one.wakes = 0, one.untouched = true, one.busy = true;
            one.during = [&] {
                rt::Context other;
                answer = cancel(other);
            };
            rt::g_sleeper = &one;
            c.r[1] = stack;
            c.r[3] = asleep_fi, c.r[4] = asleep_buffer, c.r[5] = 8, c.r[6] = 0, c.r[7] = 2;
            rt::qilin_native_DVDReadPrio(c);
            rt::g_sleeper = nullptr;
            return c.r[3] == 0xFFFFFFFDu && rt::peek32(asleep_fi + rt::kCbState) == rt::kStateCanceled &&
                   rt::peek32(asleep_fi + rt::kCbTransferred) == 0 && rt::peek32(asleep_buffer) == 0xEEEEEEEEu &&
                   rt::peek32(asleep_buffer + 4) == 0xEEEEEEEEu && one.wakes == 1 && one.untouched && c.r[1] == stack && rt::g_sync_reads.empty();
        };
        uint32_t answer = ~0u;
        check(cancelled_while_asleep(
                  [&](rt::Context& other) {
                      other.r[3] = asleep_fi, other.r[4] = rt::kTestCallback + 24;
                      rt::qilin_native_DVDCancelAsync(other);
                      return other.r[3];
                  },
                  answer) &&
                  answer == 1 && rt::g_calls == std::vector<rt::Called>{{rt::kTestCallback + 24, 0, asleep_fi, false}},
              "DVDCancelAsync of a synchronous read asleep: TRUE, the cancel's callback (0, block), and the read answers CANCELED");
        check(cancelled_while_asleep(
                  [&](rt::Context& other) {
                      other.r[3] = asleep_fi;
                      rt::qilin_native_DVDCancel(other);
                      return other.r[3];
                  },
                  answer) &&
                  answer == 0 && rt::g_calls.empty(),
              "DVDCancel of a synchronous read asleep: 0, and the read answers CANCELED");
        check(cancelled_while_asleep(
                  [&](rt::Context& other) {
                      other.r[3] = rt::kTestCallback + 28;
                      rt::qilin_native_DVDCancelAllAsync(other);
                      return other.r[3];
                  },
                  answer) &&
                  answer == 1 && rt::g_calls == std::vector<rt::Called>{{rt::kTestCallback + 28, 0, 0, false}},
              "DVDCancelAllAsync with a synchronous read asleep: it is cancelled too, the callback (0, NULL)");
        // The block reads again as usual afterwards.
        rt::g_sleeper = &one;
        c.r[1] = stack;
        c.r[3] = asleep_fi, c.r[4] = asleep_buffer, c.r[5] = 8, c.r[6] = 0, c.r[7] = 2;
        rt::qilin_native_DVDReadPrio(c);
        rt::g_sleeper = nullptr;
        check(c.r[3] == 8 && rt::peek32(asleep_fi + rt::kCbState) == rt::kStateEnd && std::memcmp(memory.data() + 0x1800, "AAAAA\0\0\0", 8) == 0,
              "and a later read of the block ends as usual");
        rt::g_calls.clear();
        rt::g_called = 0, rt::g_called_r3 = ~0u, rt::g_called_r4 = 0, rt::g_called_enabled = true;
    }

    // DVDCancelAsync of a block with nothing pending: the callback (0, block) before the call returns, interrupts off.
    namespace rt = qilin::rt;
    qilin::rt::set_interrupts_enabled(true);
    c.r[3] = fi, c.r[4] = rt::kTestCallback;
    qilin::rt::qilin_native_DVDCancelAsync(c);
    check(c.r[3] == 1 && rt::g_called == 1 && rt::g_called_r3 == 0 && rt::g_called_r4 == fi && !rt::g_called_enabled &&
              qilin::rt::interrupts_enabled(),
          "DVDCancelAsync of an ended read calls its callback at once, interrupts off");
    c.r[3] = rt::kTestCallback;
    qilin::rt::qilin_native_DVDCancelAllAsync(c);
    check(c.r[3] == 1 && rt::g_called == 2 && rt::g_called_r3 == 0 && rt::g_called_r4 == 0 && !rt::g_called_enabled &&
              qilin::rt::interrupts_enabled(),
          "DVDCancelAllAsync with nothing in flight calls its callback (0, NULL) at once, interrupts off");

    // Two asynchronous reads: the drive runs the first, the second waits.
    using Called = rt::Called;
    constexpr uint32_t fi2 = 0x80000200u, read1 = rt::kTestCallback + 4, read2 = rt::kTestCallback + 8;
    const auto read_async = [&](uint32_t block, uint32_t entry, uint32_t callback) {
        c.r[3] = entry, c.r[4] = block;
        qilin::rt::qilin_native_DVDFastOpen(c);
        rt::poke32(block + rt::kCbTransferred, 123);
        c.r[3] = block, c.r[4] = buffer, c.r[5] = 4, c.r[6] = 0, c.r[7] = callback, c.r[8] = 2;
        qilin::rt::qilin_native_DVDReadAsyncPrio(c);
        check(rt::peek32(block + rt::kCbTransferred) == 0, "an asynchronous read starts with zero transferred bytes");
    };
    const auto cancel_async = [&](uint32_t block, uint32_t callback) {
        c.r[3] = block, c.r[4] = callback;
        qilin::rt::qilin_native_DVDCancelAsync(c);
        return c.r[3];
    };
    const auto deliver_all = [&] {
        while (qilin::rt::wait_and_deliver(c)) {
        }
    };
    rt::g_calls.clear();
    read_async(fi, 1, read1);
    read_async(fi2, 2, read2);
    check(cancel_async(fi2, rt::kTestCallback + 12) == 1 && rt::peek32(fi2 + rt::kCbState) == rt::kStateCanceled &&
              rt::g_calls == std::vector<Called>{{read2, 0xFFFFFFFDu, fi2, false}, {rt::kTestCallback + 12, 0, fi2, false}} &&
              qilin::rt::interrupts_enabled(),
          "DVDCancelAsync of a waiting read: cancelled at once, its callback hears -3, then the cancel's 0, interrupts off");
    rt::g_calls.clear();
    check(cancel_async(fi, rt::kTestCallback + 16) == 1 && rt::peek32(fi + rt::kCbState) == rt::kStateBusy && rt::g_calls.empty(),
          "DVDCancelAsync of the read in flight: TRUE, still busy, nobody told yet");
    c.r[3] = fi;
    qilin::rt::qilin_native_DVDCancel(c);
    const uint32_t sync_cancel = c.r[3];
    check(cancel_async(fi, rt::kTestCallback + 20) == 0 && sync_cancel == 0xFFFFFFFFu && rt::peek32(fi + rt::kCbState) == rt::kStateBusy && rt::g_calls.empty(),
          "while it stops, another DVDCancelAsync is FALSE and DVDCancel -1");
    deliver_all();
    check(rt::g_calls == std::vector<Called>{{read1, 0xFFFFFFFDu, fi, false}, {rt::kTestCallback + 16, 0, fi, false}} &&
              rt::peek32(fi + rt::kCbState) == rt::kStateCanceled,
          "the drive stops: the block reads as cancelled, its read's callback hears -3, then the cancel's 0, and nothing more");
    // DVDCancelAllAsync: the waiting read at once, the running one when the drive stops, then the callback (0, that block).
    rt::g_calls.clear();
    read_async(fi, 1, read1);
    read_async(fi2, 2, read2);
    c.r[3] = rt::kTestCallback + 12;
    qilin::rt::qilin_native_DVDCancelAllAsync(c);
    check(c.r[3] == 1 && rt::g_calls == std::vector<Called>{{read2, 0xFFFFFFFDu, fi2, false}} && rt::peek32(fi + rt::kCbState) == rt::kStateBusy,
          "DVDCancelAllAsync: the waiting read is cancelled at once, the running one stays busy");
    deliver_all();
    check(rt::g_calls == std::vector<Called>{{read2, 0xFFFFFFFDu, fi2, false}, {read1, 0xFFFFFFFDu, fi, false}, {rt::kTestCallback + 12, 0, fi, false}},
          "then the running read hears -3 and the callback (0, its block)");
    // DVDCancel: done before it returns, the read's callback hearing -3 with interrupts off.
    rt::g_calls.clear();
    read_async(fi, 1, read1);
    qilin::rt::set_interrupts_enabled(true);
    c.r[3] = fi;
    qilin::rt::qilin_native_DVDCancel(c);
    check(c.r[3] == 0 && rt::g_calls == std::vector<Called>{{read1, 0xFFFFFFFDu, fi, false}} && rt::peek32(fi + rt::kCbState) == rt::kStateCanceled &&
              qilin::rt::interrupts_enabled(),
          "DVDCancel of a pending read: cancelled before it returns, its callback hearing -3 with interrupts off");
    deliver_all();
    check(rt::g_calls.size() == 1, "and its completion brings nothing more");

    // A cancelled read gives the drive's time it had left back: the reads behind it move up, and
    // complete once, at their new time.
    rt::g_calls.clear();
    constexpr uint32_t fi3 = 0x80000300u, read3 = rt::kTestCallback + 24;
    read_async(fi, 1, read1);
    read_async(fi2, 2, read2);
    read_async(fi3, 1, read3);
    const uint64_t first_end = rt::g_slots.at(fi).end, third_ticks = rt::g_slots.at(fi3).end - rt::g_slots.at(fi3).start;
    check(rt::g_slots.at(fi3).start == rt::g_slots.at(fi2).end, "three reads queue back to back on the drive");
    check(cancel_async(fi2, 0) == 1 && rt::g_slots.at(fi3).start == first_end && rt::g_slots.at(fi3).end == first_end + third_ticks &&
              rt::g_drive_free == first_end + third_ticks,
          "a waiting read cancelled: the one behind it starts where it would have");
    const uint64_t before = rt::time_base();
    c.r[3] = fi;
    qilin::rt::qilin_native_DVDCancel(c);
    const uint64_t after = rt::time_base();
    check(rt::g_slots.at(fi3).start >= before && rt::g_slots.at(fi3).start <= after && rt::g_slots.at(fi3).end == rt::g_slots.at(fi3).start + third_ticks,
          "the running read cancelled: the next one starts at once");
    deliver_all();
    check(rt::g_calls == std::vector<Called>{{read2, 0xFFFFFFFDu, fi2, false}, {read1, 0xFFFFFFFDu, fi, false}, {read3, 4, fi3, false}} &&
              rt::g_slots.empty() && rt::peek32(fi3 + rt::kCbState) == rt::kStateEnd,
          "and it completes once, its earlier completions finding nothing");

    // Priorities, as the SDK's queue: the running read finishes, then a waiting one of a higher
    // priority (a lower number) goes before those of a lower one asked for earlier.
    {
        rt::g_calls.clear();
        const auto read_prio = [&](uint32_t block, uint32_t entry, uint32_t callback, uint32_t prio) {
            c.r[3] = entry, c.r[4] = block;
            qilin::rt::qilin_native_DVDFastOpen(c);
            c.r[3] = block, c.r[4] = buffer, c.r[5] = 4, c.r[6] = 0, c.r[7] = callback, c.r[8] = prio;
            qilin::rt::qilin_native_DVDReadAsyncPrio(c);
        };
        read_prio(fi, 1, read1, 2);
        read_prio(fi2, 2, read2, 3);
        read_prio(fi3, 1, read3, 0);
        check(rt::g_slots.at(fi3).start == rt::g_slots.at(fi).end && rt::g_slots.at(fi2).start == rt::g_slots.at(fi3).end &&
                  rt::g_drive_free == rt::g_slots.at(fi2).end,
              "a read of a higher priority goes ahead of a waiting one of a lower priority, not of the running one");
        c.r[3] = fi3;
        qilin::rt::qilin_native_DVDGetCommandBlockStatus(c);
        check(c.r[3] == rt::kStateWaiting, "DVDGetCommandBlockStatus: a read waiting for the drive reads WAITING, as the SDK's queue leaves it");
        deliver_all();
        check(rt::g_calls == std::vector<Called>{{read1, 4, fi, false}, {read3, 4, fi3, false}, {read2, 4, fi2, false}} && rt::g_slots.empty(),
              "the reads complete in the drive's order, each once");
        c.r[3] = fi3;
        qilin::rt::qilin_native_DVDGetCommandBlockStatus(c);
        check(c.r[3] == rt::kStateEnd, "and its block has ended");
        rt::poke32(fi3 + rt::kCbState, 3);
        c.r[3] = fi3;
        qilin::rt::qilin_native_DVDGetCommandBlockStatus(c);
        check(c.r[3] == rt::kStateBusy, "a block waiting for the cover reads as busy");
        rt::poke32(fi3 + rt::kCbState, rt::kStateEnd);
    }

    // An asynchronous read's bytes reach the buffer at the drive's interrupt, as its DMA puts them
    // there, not at the call; one waiting behind another reads WAITING until the drive takes it,
    // then BUSY; a cancelled one leaves its buffer as it was.
    {
        rt::g_calls.clear();
        constexpr uint32_t buffer2 = 0x80001100u;
        const auto untouched = [&](uint32_t at, size_t n) {
            return std::all_of(memory.begin() + (at - 0x80000000u), memory.begin() + (at - 0x80000000u) + n, [](uint8_t b) { return b == 0xEE; });
        };
        const auto async_read = [&](uint32_t block, uint32_t entry, uint32_t to, uint32_t length, uint32_t callback) {
            c.r[3] = entry, c.r[4] = block;
            qilin::rt::qilin_native_DVDFastOpen(c);
            c.r[3] = block, c.r[4] = to, c.r[5] = length, c.r[6] = 0, c.r[7] = callback, c.r[8] = 2;
            qilin::rt::qilin_native_DVDReadAsyncPrio(c);
        };
        std::memset(memory.data() + 0x1000, 0xEE, 0x200);
        async_read(fi, 1, buffer, 5, read1);
        check(untouched(buffer, 5) && rt::peek32(fi + rt::kCbState) == rt::kStateBusy,
              "an asynchronous read: nothing in the buffer at the call, the block busy (the drive was free)");
        async_read(fi2, 2, buffer2, 8, read2);
        check(rt::peek32(fi2 + rt::kCbState) == rt::kStateWaiting, "a second one waits behind it (WAITING)");
        c.reserve = 1, c.reserve_addr = 0x80001F00u;  // an lwarx the interrupt comes between
        qilin::rt::wait_and_deliver(c);
        check(c.reserve == 0, "an interrupt delivered clears the interrupted code's reservation (its stwcx. retries)");
        check(std::memcmp(memory.data() + 0x1000, "AAAAA", 5) == 0 && rt::peek32(fi + rt::kCbState) == rt::kStateEnd &&
                  rt::peek32(fi + rt::kCbTransferred) == 5 && !rt::g_calls.empty() && rt::g_calls.front() == Called{read1, 5, fi, false},
              "at the drive's interrupt: the bytes in the buffer, the block ended, then the callback");
        if (rt::g_slots.contains(fi2))
            check(rt::peek32(fi2 + rt::kCbState) == rt::kStateBusy && untouched(buffer2, 8),
                  "the drive takes the waiting one as the first ends: BUSY, its buffer not yet written");
        deliver_all();
        check(std::memcmp(memory.data() + 0x1100, "BBBBBBBB", 8) == 0 && rt::peek32(fi2 + rt::kCbState) == rt::kStateEnd,
              "and its bytes arrive at its own interrupt");
        std::memset(memory.data() + 0x1000, 0xEE, 0x200);
        async_read(fi, 1, buffer, 5, read1);
        async_read(fi2, 2, buffer2, 8, read2);
        check(cancel_async(fi2, 0) == 1, "the waiting read cancelled");
        c.r[3] = fi;
        qilin::rt::qilin_native_DVDCancel(c);
        deliver_all();
        check(untouched(buffer, 5) && untouched(buffer2, 8) && rt::g_slots.empty(),
              "cancelled reads, the running one and a waiting one, leave their buffers as they were");
    }

    // A file shorter than the table says (a copy that stopped): fails at once too, not after retries.
    {
        { std::ofstream(root / "files" / "a.dat", std::ios::binary | std::ios::trunc) << "AAA"; }
        constexpr uint32_t fi5 = 0x80000500u;
        c.r[3] = 1, c.r[4] = fi5;  // a.dat
        qilin::rt::qilin_native_DVDFastOpen(c);
        const auto start = std::chrono::steady_clock::now();
        c.r[3] = fi5, c.r[4] = buffer, c.r[5] = 5, c.r[6] = 0, c.r[7] = 2;
        qilin::rt::qilin_native_DVDReadPrio(c);
        check(c.r[3] == 0xFFFFFFFFu && std::chrono::steady_clock::now() - start < std::chrono::seconds(1),
              "a read of a file cut shorter than the disc's table fails at once");
        { std::ofstream(root / "files" / "a.dat", std::ios::binary | std::ios::trunc) << "AAAAA"; }
    }
    // An asynchronous read with a command block that wraps: refused (FALSE), nothing written.
    c.r[3] = 0xFFFFFFD0u, c.r[4] = buffer, c.r[5] = 8, c.r[6] = 0, c.r[7] = 0;
    qilin::rt::qilin_native_DVDReadAsyncPrio(c);
    check(c.r[3] == 0, "an asynchronous read with a wrapped command block is refused");

    // A file the table lists but the folder lacks (an extraction cut short): the read fails at
    // once (no retries, which are for a drive that stopped answering) and reports -1.
    rt::g_open_files.close_all();  // (the files the reads keep open, before one goes)
    fs::remove(root / "files" / "b.dat", ec);
    constexpr uint32_t fi4 = 0x80000400u;
    c.r[3] = 2, c.r[4] = fi4;  // b.dat
    qilin::rt::qilin_native_DVDFastOpen(c);
    const auto asked = std::chrono::steady_clock::now();
    c.r[3] = fi4, c.r[4] = buffer, c.r[5] = 8, c.r[6] = 0, c.r[7] = 2;
    qilin::rt::qilin_native_DVDReadPrio(c);
    check(c.r[3] == 0xFFFFFFFFu && std::chrono::steady_clock::now() - asked < std::chrono::seconds(1),
          "a read of a file missing from the extraction fails at once");
    check(rt::peek32(fi4 + rt::kCbState) == rt::kStateFatal, "a failed read leaves its block FATAL_ERROR, as the SDK's");
    qilin::rt::qilin_native_DVDGetDriveStatus(c);
    check(c.r[3] == 0xFFFFFFFFu, "and the drive says FATAL_ERROR from then on");

    // An empty file: opened and read as on a console (nothing of its own, then what follows it on
    // the disc), where the read failed as one from a place no file starts at.
    {
        { std::ofstream(root / "files" / "b.dat", std::ios::binary) << "BBBBBBBB"; }
        { std::ofstream(root / "files" / "e.dat", std::ios::binary); }
        std::vector<uint8_t> table(4 * 12 + 18, 0);
        table[0] = 1;
        put32(table, 8, 4);
        put32(table, 16, 0x40 >> 2), put32(table, 20, 5);
        put32(table, 24, 6), put32(table, 28, 0x48 >> 2), put32(table, 32, 8);
        put32(table, 36, 12), put32(table, 40, 0x50 >> 2), put32(table, 44, 0);
        std::memcpy(table.data() + 48, "a.dat\0b.dat\0e.dat", 17);
        write_table(table);
        check(qilin::rt::open_disc(root), "a disc with an empty file opens");
        qilin::rt::qilin_native_DVDGetDriveStatus(c);
        check(c.r[3] == 0, "a disc newly opened: the drive is ready again");
        constexpr uint32_t fi6 = 0x80000600u;
        c.r[3] = 3, c.r[4] = fi6;  // e.dat
        qilin::rt::qilin_native_DVDFastOpen(c);
        std::memset(memory.data() + 0x1000, 0xEE, 32);
        c.r[3] = fi6, c.r[4] = buffer, c.r[5] = 32, c.r[6] = 0, c.r[7] = 2;
        qilin::rt::qilin_native_DVDReadPrio(c);
        check(c.r[3] == 32 && std::all_of(memory.begin() + 0x1000, memory.begin() + 0x1020, [](uint8_t b) { return b == 0; }) &&
                  rt::peek32(fi6 + rt::kCbState) == rt::kStateEnd,
              "a read of an empty file reads what follows it on the disc");
        // A file info whose start the game moved inside a file: the disc's bytes there.
        rt::poke32(fi6 + rt::kStart, (0x40 >> 2) + 1);  // 4 bytes into a.dat
        c.r[3] = fi6, c.r[4] = buffer, c.r[5] = 8, c.r[6] = 0, c.r[7] = 2;
        qilin::rt::qilin_native_DVDReadPrio(c);
        check(c.r[3] == 8 && std::memcmp(memory.data() + 0x1000, "A\0\0\0BBBB", 8) == 0, "a read from inside a file reads the disc there");
    }

    // The reader's queue, in the drive's order: behind the running request's job while that waits
    // to be read, then behind every job of the same or a higher priority.
    {
        std::deque<std::shared_ptr<rt::Job>> queue;
        const auto job = [](uint32_t prio) {
            auto j = std::make_shared<rt::Job>();
            j->prio = prio;
            return j;
        };
        const auto running = job(3);
        queue.push_back(running);
        const auto ask = [&](uint32_t prio) {
            auto j = job(prio);
            queue.insert(queue.begin() + static_cast<std::ptrdiff_t>(rt::reader_place(queue, prio, running.get())), j);
        };
        ask(2), ask(3), ask(1), ask(0), ask(1);
        std::vector<uint32_t> order;
        for (const auto& j : queue) order.push_back(j->prio);
        check(order == std::vector<uint32_t>{3, 0, 1, 1, 2, 3}, "the reader takes the jobs in the drive's order: the running one's, then by priority");
        check(rt::reader_place(queue, 0, nullptr) == 0, "with nothing running, the best job goes first");
    }
    // The files kept open: a file read again is taken from them, not opened again; past eight the
    // least recently used is closed; a failed read's is dropped and opened afresh.
    {
        rt::g_open_files.close_all();
        const uint64_t opens_before = rt::g_open_files.opens(), reopens_before = rt::g_open_files.reopens();
        std::vector<fs::path> paths;
        for (int k = 0; k < 10; ++k) {
            paths.push_back(root / ("keep" + std::to_string(k) + ".dat"));
            std::ofstream(paths.back(), std::ios::binary) << "KEEP";
        }
        bool opened = false, ok = true;
        for (int k = 0; k < 4; ++k) {
            FILE* f = rt::g_open_files.take(paths[0], opened);
            uint8_t got[4] = {};
            ok = ok && f && opened == (k == 0) && rt::read_at(f, 0, got, 4) && std::memcmp(got, "KEEP", 4) == 0;
            if (f) rt::g_open_files.give_back(paths[0], f, false);
        }
        for (size_t k = 1; k < paths.size(); ++k) {
            FILE* f = rt::g_open_files.take(paths[k], opened);
            ok = ok && f && opened;
            if (f) rt::g_open_files.give_back(paths[k], f, false);
        }
        const size_t kept = rt::g_open_files.size();
        FILE* failed = rt::g_open_files.take(paths[9], opened);
        ok = ok && failed && !opened;
        if (failed) rt::g_open_files.give_back(paths[9], failed, true);
        FILE* afresh = rt::g_open_files.take(paths[9], opened);
        ok = ok && afresh && opened;
        if (afresh) rt::g_open_files.give_back(paths[9], afresh, false);
        const uint64_t opens = rt::g_open_files.opens() - opens_before, reopens = rt::g_open_files.reopens() - reopens_before;
        rt::g_open_files.close_all();
        check(ok && kept == rt::OpenFiles::kMost && opens == 11 && reopens == 1 && rt::g_open_files.size() == 0,
              "the files kept open: taken again without opening, eight at most, a failed read's opened afresh");
    }

    rt::g_open_files.close_all();
    fs::remove_all(root, ec);
    return failures ? 1 : 0;
}
