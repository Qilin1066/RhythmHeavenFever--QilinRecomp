// revolution/dvd, native: the game's files from an extracted disc
// (docs/runtime.md). The disc's own file table (sys/fst.bin) gives the
// entry numbers and directories, so they are the console's; the contents
// come from files/. Synchronous reads complete at once; an asynchronous one
// is read by a host thread of its own meanwhile, and its bytes and callback
// arrive as the drive's interrupt, after the drive's time, as on the console.
// Runtime code: no std::format.
#include "dvd.hpp"
#include "env_flag.hpp"

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "blocking.hpp"
#include "coherence.hpp"
#include "interrupts.hpp"
#include "native.hpp"
#include "disc_assets.hpp"
#include "path.hpp"

namespace qilin::rt {

namespace {

// DVDFileInfo, as the game uses it (a 60-byte structure, the length at
// +0x34): a command block, then the file's place and the user's callback.
constexpr uint32_t kCbState = 0x0C, kCbTransferred = 0x20, kStart = 0x30, kLength = 0x34, kCallback = 0x38;
// Command block states and results (the SDK's values).
constexpr uint32_t kStateEnd = 0, kStateBusy = 1, kStateWaiting = 2, kStateCanceled = 10, kStateFatal = 0xFFFFFFFFu;  // FATAL_ERROR is -1
constexpr int32_t kResultCanceled = -3, kResultFatal = -1;

struct Entry {
    bool dir = false;
    std::string name;  // the last component
    std::string path;  // under files/, with '/'
    uint32_t disc_offset = 0, size = 0;  // files
    uint32_t parent = 0, next = 0;       // directories: parent, one past the last child
    std::filesystem::path instead{};     // files: the player's own, read in its place (use_mods)
};

struct Disc {
    bool open = false;
    uint32_t fst_size = 0;
    std::filesystem::path assets;
    std::vector<Entry> entries;
    std::map<uint32_t, uint32_t> by_offset;  // a file's disc offset -> its entry (non-empty files)
    // Empty files' disc offsets that no file with bytes starts at -> the first such entry: a read
    // of one (of nothing, or rounded up to the drive's 32 bytes) gets what follows on the disc.
    std::map<uint32_t, uint32_t> empty_at;
} disc;
// A read failed (a file missing or cut short, a drive that stopped answering): the SDK's
// FatalErrorFlag. The block that failed reads as FATAL_ERROR and so does the drive from then on,
// as on a console (where the game then shows its own disc error); before, both read as ended and
// the game took the failed read for a good one. APPROX: a console's drive takes no more requests
// after one; here later ones are still carried out (the log has said what failed).
bool g_fatal = false;

constexpr uintmax_t kMaxFstSize = (24ull + 64ull) << 20;  // Wii MEM1 and MEM2 combined.

// Disc names become host path components. Reject names interpreted as paths or devices.
bool fst_host_name(std::string_view name) {
    if (name.empty() || name == "." || name == ".." || name.back() == '.' || name.back() == ' ') return false;
    for (unsigned char c : name)
        if (c < 0x20 || c == 0x7f || std::string_view("/\\:*?\"<>|").find(char(c)) != std::string_view::npos) return false;
    std::string stem(name.substr(0, name.find('.')));
    for (char& c : stem) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" || stem == "CONIN$" || stem == "CONOUT$") return false;
    return !(stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) && stem[3] >= '1' && stem[3] <= '9');
}

uint32_t be32(const std::vector<uint8_t>& b, size_t o) {
    return uint32_t(b[o]) << 24 | uint32_t(b[o + 1]) << 16 | uint32_t(b[o + 2]) << 8 | b[o + 3];
}

char lower(char ch) { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch; }
bool same_name(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}

std::string guest_string(const Context& c, uint32_t addr) { return guest_cstring(addr, 1024, c.lr - 4, "DVD: a path"); }

[[noreturn]] void no_disc(uint32_t pc) {
    std::fprintf(stderr, "qilin_run: the game reads the disc: run qilin_run on the extracted disc's folder "
                         "(Dolphin: Extract Entire Disc), not on main.dol alone\n");
    throw Stop{Stop::Unsupported, pc, 0};
}

// The SDK's lookup: from the root for an absolute path (the current
// directory is always the root here: nothing the game lifts changes it);
// "." and ".." as usual; names compared without case.
int32_t entry_of(const std::string& path) {
    uint32_t dir = 0;
    size_t i = 0;
    while (i <= path.size()) {
        const size_t slash = path.find('/', i);
        const std::string part = path.substr(i, slash == std::string::npos ? std::string::npos : slash - i);
        const bool last = slash == std::string::npos;
        i = last ? path.size() + 1 : slash + 1;
        // A '/' that starts a component (the path's first, or one right after another '/') goes
        // back to the root, as the SDK's lookup does: "d//f" is "/f". It was read as "d/f".
        if (part.empty() && !last) {
            dir = 0;
            continue;
        }
        if (part.empty() || part == ".") {
            if (last) return static_cast<int32_t>(dir);
            continue;
        }
        if (part == "..") {
            dir = disc.entries[dir].parent;
            if (last) return static_cast<int32_t>(dir);
            continue;
        }
        uint32_t found = 0;
        for (uint32_t k = dir + 1; k < disc.entries[dir].next;) {
            // A component before a '/' names a directory: files of that name are passed over.
            if (same_name(disc.entries[k].name, part) && (last || disc.entries[k].dir)) {
                found = k;
                break;
            }
            k = disc.entries[k].dir ? disc.entries[k].next : k + 1;
        }
        if (!found) return -1;
        if (last) return static_cast<int32_t>(found);
        if (!disc.entries[found].dir) return -1;  // a file used as a directory
        dir = found;
    }
    return -1;
}

// QILIN_DVD_TRACE=1: each file opened and each read, on stderr (what the
// game loaded last, when it waits for something).
bool tracing() {
    static const bool on = env_flag("QILIN_DVD_TRACE");
    return on;
}

bool fast_open(const Context& c, int32_t entry, uint32_t fi) {
    if (entry < 0 || static_cast<size_t>(entry) >= disc.entries.size() || disc.entries[entry].dir) return false;
    // The file info is written below: one outside guest memory (a null pointer) stops, naming it,
    // instead of writing into the host's memory.
    require_guest_range(fi, kCallback + sizeof(uint32_t), c.lr - 4, "DVD: a file info");
    const Entry& e = disc.entries[entry];
    if (tracing()) std::fprintf(stderr, "[dvd %.3f] open %s (%u bytes) -> %08X\n", double(time_base()) / kTimeBaseHz, e.path.c_str(), e.size, fi);
    poke32(fi + kStart, e.disc_offset);
    poke32(fi + kLength, e.size);
    poke32(fi + kCbTransferred, 0);
    poke32(fi + kCallback, 0);
    poke32(fi + kCbState, kStateEnd);
    ++stats().files_opened;
    return true;
}

// A read, worked out on the guest's thread from the disc's table and carried out with host file
// reads only (run_plan): so it can be carried out on another thread, while the drive's time runs,
// and the table be replaced meanwhile (a disc opened again) without a race.
struct Piece {
    std::filesystem::path host;  // the file on the host
    uint64_t from = 0;           // where in it
    uint32_t at = 0, count = 0;  // where in the read's bytes, and how many
};
struct Plan {
    uint32_t length = 0;
    // The file the read is of, and its part of the bytes (none if the read starts past its end).
    std::string path;
    uint32_t size = 0, offset = 0;
    Piece main;
    bool has_main = false;
    // Bytes past its end (the game rounds lengths up to 32): what follows it on the disc, as the
    // console's drive returns them, the next files' bytes where they lie (the disc packs files 4
    // bytes apart), zeros between them. A file that can't be read there leaves its part zero.
    std::vector<Piece> following;
    std::filesystem::path assets;
};

// The host file of a disc path: as extracted (fst_host_path: a Shift-JIS name's bytes as %XX);
// for a name with such bytes that isn't there, as the path's bytes (a folder another tool
// extracted, in the system's code page), as before. With the system's separators: a disc folder
// given as \\?\C:\... (the launcher does so for one very deep in others) takes no '/'.
std::filesystem::path host_file(const std::filesystem::path& assets, const std::string& path) {
    const std::string escaped = qilin::fst_host_path(path);
    if (escaped == path) return assets / std::filesystem::path(path).make_preferred();
    std::error_code ec;
    std::filesystem::path p = assets / std::filesystem::path(escaped).make_preferred();
    if (std::filesystem::exists(p, ec)) return p;
    return assets / std::filesystem::path(path).make_preferred();
}

std::filesystem::path host_file(const Entry& e) { return e.instead.empty() ? host_file(disc.assets, e.path) : e.instead; }

void plan_following(Plan& p, uint64_t at, uint32_t into, uint32_t count) {
    auto it = disc.by_offset.upper_bound(static_cast<uint32_t>(at >> 2));
    if (it != disc.by_offset.begin()) --it;
    for (; it != disc.by_offset.end() && (uint64_t{it->first} << 2) < at + count; ++it) {
        const Entry& f = disc.entries[it->second];
        const uint64_t start = uint64_t{f.disc_offset} << 2;
        const uint64_t lo = std::max(at, start), hi = std::min(at + count, start + f.size);
        if (lo >= hi) continue;
        p.following.push_back(Piece{host_file(f), lo - start, into + static_cast<uint32_t>(lo - at),
                                    static_cast<uint32_t>(hi - lo)});
    }
}

// The read of `length` bytes at `offset` in the file whose disc offset (in words) is `start`, as
// the SDK finds the file: by the place its open stored in the file info. False, said, if no file
// of the disc starts at or holds that place.
bool plan_read(uint32_t fi, uint32_t start, uint32_t addr, uint32_t length, uint32_t offset, Plan& plan) {
    auto it = disc.by_offset.find(start);
    Entry empty;  // an empty file: no bytes of its own
    if (it == disc.by_offset.end()) {
        // A place inside a file (a file info whose start the game moved into an archive, to read a
        // part of it as a file of its own): the drive reads the disc there, so that file's bytes
        // from the place's distance into it.
        it = disc.by_offset.upper_bound(start);
        if (it != disc.by_offset.begin()) --it;
        const uint64_t into = (uint64_t{start} - (it == disc.by_offset.end() ? 0 : it->first)) << 2;
        if (it != disc.by_offset.end() && it->first < start && into < disc.entries[it->second].size &&
            into + offset <= UINT32_MAX) {
            offset += static_cast<uint32_t>(into);
        } else {
            it = disc.by_offset.end();
            const auto zero = disc.empty_at.find(start);
            if (zero == disc.empty_at.end()) {
                std::fprintf(stderr, "qilin_run: a read from %08X, which no file of the disc starts at or holds\n", start);
                return false;
            }
            empty = disc.entries[zero->second];
        }
    }
    const Entry& e = it == disc.by_offset.end() ? empty : disc.entries[it->second];
    if (tracing())
        std::fprintf(stderr, "[dvd %.3f] read %s at %u, %u bytes -> %08X (block %08X)\n", double(time_base()) / kTimeBaseHz,
                     e.path.c_str(), offset, length, addr, fi);
    if (!guest_range_ok(addr, length)) {
        std::fprintf(stderr, "qilin_run: a read of %u bytes to %08X, outside guest memory\n", length, addr);
        return false;
    }
    plan = Plan{};
    plan.length = length, plan.path = e.path, plan.size = e.size, plan.offset = offset, plan.assets = disc.assets;
    if (uint64_t{offset} + length > e.size) {
        const uint32_t from = std::max(offset, e.size);
        plan_following(plan, (uint64_t{e.disc_offset} << 2) + from, from - offset, static_cast<uint32_t>(uint64_t{offset} + length - from));
    }
    if (offset < e.size) {
        plan.has_main = true;
        plan.main = Piece{host_file(e), offset, 0, std::min(length, e.size - offset)};
    }
    return true;
}

// A disc file opened for reading. On Windows through its UTF-16 name, and shared for writing,
// deletion and renaming as well (the C runtime's fopen shares only reading and writing): a file
// kept open between reads (OpenFiles) doesn't stop the disc folder being replaced.
FILE* open_disc_file(const std::filesystem::path& path) {
#if defined(_WIN32)
    const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return nullptr;
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h), _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(h);
        return nullptr;
    }
    FILE* f = _fdopen(fd, "rb");
    if (!f) _close(fd);
    return f;
#else
    return std::fopen(path.c_str(), "rb");
#endif
}
// `count` bytes at `from` in an open file, into `out`. On Linux and macOS straight from the file
// (pread), not through the stream's buffer: a file kept open (OpenFiles) keeps the bytes its last
// read buffered, and their C libraries' fseeko moves within that buffer without reading the file
// again, so a file cut short or replaced since was still read as it had been. (The Windows C
// runtime's seek drops the buffer.)
bool read_at(FILE* f, uint64_t from, uint8_t* out, uint32_t count) {
#if defined(_WIN32)
    const bool ok = _fseeki64(f, static_cast<int64_t>(from), SEEK_SET) == 0 && std::fread(out, 1, count, f) == count;
    if (!ok) std::clearerr(f);
    return ok;
#else
    const int fd = fileno(f);
    for (uint32_t done = 0; done < count;) {
        const ssize_t got = pread(fd, out + done, count - done, static_cast<off_t>(from + done));
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return false;  // (0: the file ends first)
        done += static_cast<uint32_t>(got);
    }
    return true;
#endif
}

// The disc's files kept open between reads. Each read opened its file and closed it again (and a
// read past a file's end the next files too): a scene's loads read a few archives in many pieces,
// and the music streams one file a block at a time, so nearly every open was of the file the read
// before had just closed, each going through the path lookup and the virus scanner's look at an
// opened file again (a fraction of a millisecond to tens of milliseconds a time). Now a reader
// takes a file out while it reads (another thread reading the same file meanwhile opens one of its
// own), puts it back after, and the kMost used last stay open, the least recently used closed
// first; all are closed once the drive has been idle for kIdle (the reader thread's wait), so
// between scenes nothing is held. A read that fails drops its file, so the retry opens it afresh.
// Any thread (the reader, and the guest's for a synchronous read).
class OpenFiles {
public:
    static constexpr size_t kMost = 8;
    static constexpr auto kIdle = std::chrono::seconds(2);
    // The file at `path` for one read: one kept open, or opened now (`opened`).
    FILE* take(const std::filesystem::path& path, bool& opened) {
        {
            const std::lock_guard l(lock_);
            for (auto it = files_.begin(); it != files_.end(); ++it)
                if (it->path == path) {
                    FILE* f = it->file;
                    files_.erase(it);
                    opened = false;
                    return f;
                }
        }
        opened = true;
        FILE* f = open_disc_file(path);
        if (f) {
            const std::lock_guard l(lock_);
            ++opens_;
            if (path == last_closed_) ++reopens_;
        }
        return f;
    }
    // The read is done with it: kept, unless it failed (`drop`: closed, the retry opens it afresh).
    void give_back(const std::filesystem::path& path, FILE* f, bool drop) {
        const std::lock_guard l(lock_);
        if (drop) return close(path, f);
        if (files_.size() >= kMost) {
            const auto oldest = std::min_element(files_.begin(), files_.end(), [](const Open& a, const Open& b) { return a.used < b.used; });
            close(oldest->path, oldest->file);
            files_.erase(oldest);
        }
        files_.push_back({path, f, std::chrono::steady_clock::now()});
    }
    void close_idle() {
        const std::lock_guard l(lock_);
        const auto now = std::chrono::steady_clock::now();
        for (auto it = files_.begin(); it != files_.end();)
            if (now - it->used >= kIdle) close(it->path, it->file), it = files_.erase(it);
            else ++it;
    }
    void close_all() {
        const std::lock_guard l(lock_);
        for (const Open& o : files_) close(o.path, o.file);
        files_.clear();
    }
    size_t size() {
        const std::lock_guard l(lock_);
        return files_.size();
    }
    uint64_t opens() {
        const std::lock_guard l(lock_);
        return opens_;
    }
    uint64_t reopens() {  // opens of the file closed last: what keeping them open spares
        const std::lock_guard l(lock_);
        return reopens_;
    }

private:
    struct Open {
        std::filesystem::path path;
        FILE* file;
        std::chrono::steady_clock::time_point used;
    };
    void close(const std::filesystem::path& path, FILE* f) {
        std::fclose(f);
        last_closed_ = path;
    }
    std::mutex lock_;
    std::vector<Open> files_;
    std::filesystem::path last_closed_;
    uint64_t opens_ = 0, reopens_ = 0;
};
// Never destroyed: the reader thread may be reading as the program ends.
OpenFiles& g_open_files = *new OpenFiles;

// Carries out a read into `out` (its length bytes): host file reads only, no guest state, so any
// thread may. False, said, if the file's own part can't be read.
bool run_plan(const Plan& plan, uint8_t* out) {
    std::memset(out, 0, plan.length);
    for (const Piece& f : plan.following) {
        bool opened = false;
        FILE* in = g_open_files.take(f.host, opened);
        const bool ok = in && read_at(in, f.from, out + f.at, f.count);
        if (!ok) std::memset(out + f.at, 0, f.count);
        if (in) g_open_files.give_back(f.host, in, !ok);
    }
    if (!plan.has_main) return true;
    const uint32_t n = plan.main.count, offset = plan.offset;
    const std::filesystem::path& host = plan.main.host;
    const char* const name = plan.path.c_str();
    // One try at the read.
    const auto once = [&] {
        bool opened = false;
        FILE* f = g_open_files.take(host, opened);
        if (!f) return false;
        const bool ok = read_at(f, offset, out, n);
        g_open_files.give_back(host, f, !ok);  // (a failed read's file opened afresh for the retry)
        return ok;
    };
    bool ok = once();
    // A file shorter than the disc's table says (an extraction cut short, a copy that stopped)
    // can't be read however often it's tried: said at once, by name, not after 6 seconds of
    // retries blamed on the drive.
    if (std::error_code size_ec; !ok) {
        const uintmax_t have = std::filesystem::file_size(host, size_ec);
        if (!size_ec && have < uint64_t{offset} + n) {
            std::fprintf(stderr, "qilin_run: cannot read %s: it is %ju bytes, and the disc's table says %u: the disc's extraction is "
                                 "incomplete or damaged, extract the whole disc again (Dolphin: Extract Entire Disc)\n",
                         name, static_cast<uintmax_t>(have), plan.size);
            return false;
        }
    }
    // A read that fails from a file that is there is tried again for a few
    // seconds (Mario Kart's drive; it stopped the game at once): a folder on
    // a network or USB drive can stop answering for a moment (a drive
    // spinning up, a network hiccup). The game waits, as it would for the
    // console's drive retrying a bad sector; only then does it stop. A file
    // that isn't there stops at once, as before.
    std::error_code ec;
    for (unsigned attempt = 0; !ok && attempt < 6 && std::filesystem::exists(host, ec); ++attempt) {
        std::fprintf(stderr, "qilin_run: the read of %u bytes at %u from %s failed: trying again\n", n, offset, name);
        std::this_thread::sleep_for(std::chrono::milliseconds(100u << attempt));  // 0.1 s, then twice as long: 6.3 s in all
        ok = once();
    }
    if (!ok) {
        // A file the disc's table lists but the folder doesn't hold (an extraction cut short, or
        // files deleted from it) is told apart from a drive that stopped answering.
        if (std::error_code missing; !std::filesystem::exists(host, missing) && std::filesystem::is_directory(plan.assets, missing))
            std::fprintf(stderr, "qilin_run: cannot read %s: it is missing from %s: the disc's extraction is incomplete, extract the whole disc again "
                                 "(Dolphin: Extract Entire Disc)\n", name, qilin::utf8_path(plan.assets).c_str());
        else
            std::fprintf(stderr, "qilin_run: cannot read %s (%u bytes at %u): the folder was removed, or the drive it is on stopped answering\n",
                         name, n, offset);
        return false;
    }
    return true;
}

bool start_reader();

// A synchronous read: the file's bytes straight into guest memory (DMA: the GPU sees them without
// a flush). Its thread would wait for the drive either way.
bool read(uint32_t fi, uint32_t addr, uint32_t length, uint32_t offset) {
    Plan plan;
    if (!plan_read(fi, peek32(fi + kStart), addr, length, offset, plan)) return false;
    (void)start_reader();  // (whose wait closes the files kept open once the drive is idle)
    const bool ok = run_plan(plan, g_mem + addr);
    note_guest_write(addr, length);
    if (ok && plan.has_main) stats().bytes_read += plan.main.count;
    return ok;
}

// The reads the drive carries out for asynchronous requests, on a host thread of their own. They
// were made on the game's thread at the call, into guest memory at once: the host's file reads
// (a large archive from a slow or sleeping drive, tens of milliseconds and more) held up every
// guest thread and the interrupts with them, the audio's and the retrace's; and the bytes were in
// the game's buffer before the console's drive would even have started, and in it even when the
// request was cancelled. Now the bytes are read meanwhile into a buffer of the request's own and
// copied to the game's at the drive's interrupt (complete), as its DMA puts them there; a
// cancelled request leaves the game's buffer as it was.
struct Job {
    Plan plan;
    uint32_t prio = 2;  // the request's priority (DVDReadAsyncPrio's): the reader takes them in the drive's order
    std::vector<uint8_t> bytes;
    bool done = false, ok = false;  // (under the reader's lock)
    std::chrono::steady_clock::time_point queued{};
    // Called by the reader once the bytes are read (a synchronous read asleep meanwhile: blocking.hpp).
    std::function<void()> on_done;
};
struct Reader {
    std::mutex lock;
    std::condition_variable work, finished;
    std::deque<std::shared_ptr<Job>> queue;
    bool started = false;  // once its thread exists
    bool told = false;     // that the thread could not be made (said once)
};
// Never destroyed: its thread may still wait on it as the program ends.
Reader& reader() {
    static Reader* const r = new Reader;
    return *r;
}

void reader_main() {
    Reader& r = reader();
    for (;;) {
        std::shared_ptr<Job> job;
        {
            std::unique_lock l(r.lock);
            // Idle: the files kept open are closed once it has been so for a while.
            while (r.queue.empty()) {
                if (g_open_files.size() == 0) {
                    r.work.wait(l, [&] { return !r.queue.empty(); });
                } else if (!r.work.wait_for(l, OpenFiles::kIdle, [&] { return !r.queue.empty(); })) {
                    l.unlock();
                    g_open_files.close_idle();
                    l.lock();
                }
            }
            job = std::move(r.queue.front());
            r.queue.pop_front();
        }
        const auto began = std::chrono::steady_clock::now();
        std::vector<uint8_t> bytes(job->plan.length);
        const bool ok = run_plan(job->plan, bytes.data());
        if (tracing())
            std::fprintf(stderr, "[dvd] read of %s (%u bytes, priority %u): %.1f ms waiting for other reads, %.1f ms reading; %llu files opened (%llu the file closed last)\n",
                         job->plan.path.c_str(), job->plan.length, job->prio,
                         std::chrono::duration<double, std::milli>(began - job->queued).count(),
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count(),
                         static_cast<unsigned long long>(g_open_files.opens()), static_cast<unsigned long long>(g_open_files.reopens()));
        std::function<void()> on_done = std::move(job->on_done);  // (set before it was queued: the reader's alone now)
        {
            std::lock_guard l(r.lock);
            job->bytes = std::move(bytes);
            job->ok = ok, job->done = true;
        }
        r.finished.notify_all();
        if (on_done) on_done();
    }
}

// How the reader's thread is made (a test makes it fail).
void (*g_spawn_reader)() = [] { std::thread(reader_main).detach(); };

// Whether the reader runs: its thread made at the first read. It was marked started before the
// thread was made, so a thread that could not be made (std::system_error: the process out of
// threads or memory) left it marked started with nobody reading: every later asynchronous read
// waited for good. It is marked so only once the thread exists; until then (it is tried again at
// each read) the reads are made at once, on the game's thread, as they were before the reader.
bool start_reader() {
    Reader& r = reader();
    std::lock_guard l(r.lock);
    if (r.started) return true;
    try {
        g_spawn_reader();
        r.started = true;
    } catch (const std::exception& e) {
        if (!r.told) {
            r.told = true;
            std::fprintf(stderr, "qilin_run: the disc's reader thread could not be made (%s): the disc's reads are made at once, on the game's thread\n",
                         e.what());
        }
    }
    return r.started;
}

// Where a job of priority `prio` goes in the reader's queue: in the drive's order (complete), so a
// request the drive takes first has its bytes read first. Behind the running request's job (the
// drive never stops the request it is running) if that is still waiting to be read, and behind
// every job waiting of `prio` or a higher priority. They were read in the order asked, so the
// bytes of a request that went ahead of a large waiting load on the drive were read after that
// load's, and its interrupt waited for them (finish_job).
size_t reader_place(const std::deque<std::shared_ptr<Job>>& queue, uint32_t prio, const Job* running) {
    size_t at = 0;
    if (running)
        if (const auto it = std::find_if(queue.begin(), queue.end(), [&](const std::shared_ptr<Job>& j) { return j.get() == running; });
            it != queue.end())
            at = static_cast<size_t>(it - queue.begin()) + 1;
    while (at < queue.size() && queue[at]->prio <= prio) ++at;
    return at;
}

// `running`: the job of the request the drive is running, if any.
std::shared_ptr<Job> start_job(Plan plan, uint32_t prio, const Job* running, std::function<void()> on_done = {}) {
    auto job = std::make_shared<Job>();
    job->plan = std::move(plan);
    job->on_done = std::move(on_done);
    job->prio = std::min(prio, 3u);
    job->queued = std::chrono::steady_clock::now();
    Reader& r = reader();
    if (!start_reader()) {  // no reader: read here, at once (on_done as the reader calls it)
        std::vector<uint8_t> bytes(job->plan.length);
        const bool ok = run_plan(job->plan, bytes.data());
        std::function<void()> done = std::move(job->on_done);
        {
            std::lock_guard l(r.lock);
            job->bytes = std::move(bytes);
            job->ok = ok, job->done = true;
        }
        if (done) done();
        return job;
    }
    {
        std::lock_guard l(r.lock);
        r.queue.insert(r.queue.begin() + static_cast<std::ptrdiff_t>(reader_place(r.queue, job->prio, running)), job);
    }
    r.work.notify_one();
    return job;
}

// The job's bytes, waited for if the host hasn't read them yet (rare: the drive's time is longer).
bool finish_job(Job& job) {
    Reader& r = reader();
    std::unique_lock l(r.lock);
    r.finished.wait(l, [&] { return job.done; });
    return job.ok;
}

// A job the reader hasn't taken yet, taken back (its request cancelled): ended unread, its on_done
// called here. False once the reader has it: it reads on, and its bytes are dropped.
bool withdraw_job(const std::shared_ptr<Job>& job) {
    Reader& r = reader();
    std::function<void()> on_done;
    {
        std::lock_guard l(r.lock);
        const auto it = std::find(r.queue.begin(), r.queue.end(), job);
        if (it == r.queue.end()) return false;
        r.queue.erase(it);
        on_done = std::move(job->on_done);
        job->ok = false, job->done = true;
    }
    r.finished.notify_all();
    if (on_done) on_done();
    return true;
}

// The synchronous reads asleep (read_asleep), by command block, so that a cancel from another
// guest thread (DVDCancel, DVDCancelAsync, DVDCancelAll, DVDClose) reaches them. On the console the
// read is a request on the drive's queue like any other: the cancel sets the block CANCELED and
// calls its callback, the SDK's own cbForReadSync, which wakes the reader; its DVDReadPrio then
// answers CANCELED (-3). Here the cancel went past it (nothing pending on the block): the read went
// on, filled the buffer and ended as END with its length. The run token's.
struct SyncRead {
    std::weak_ptr<HostOp> op;  // (weak: the op's finish holds this)
    std::shared_ptr<Job> job;  // once queued
    bool canceled = false;
};
std::map<uint32_t, std::shared_ptr<SyncRead>> g_sync_reads;

// A cancel of `block`'s synchronous read asleep, if it has one: the block CANCELED at once (a
// synchronous read has no place in the drive's time here, so it is cancelled as a waiting request
// is), and the caller woken as soon as the host lets go of the read: at once if the reader hasn't
// taken it yet, else once its host read ends (a file read can't be stopped partway), its bytes
// then dropped, the game's buffer left as it was. False with no such read.
bool cancel_sync_read(uint32_t block) {
    const auto it = g_sync_reads.find(block);
    if (it == g_sync_reads.end()) return false;
    const std::shared_ptr<SyncRead> listed = it->second;
    if (const auto op = listed->op.lock(); !op || op->abandoned.load()) {  // (its thread ended asleep: nobody reads it)
        g_sync_reads.erase(it);
        return false;
    }
    if (listed->canceled) return false;
    listed->canceled = true;
    poke32(block + kCbState, kStateCanceled);
    if (listed->job) withdraw_job(listed->job);
    return true;
}

// Asynchronous requests not yet completed, by command block, each with its
// request's number: a completion finds its own request still there, or
// does nothing (it was cancelled and finished, or the block reused).
std::map<uint32_t, uint64_t> g_pending;
uint64_t g_next_request = 1;
// DVDCancelAsync of the request the drive is running (the earliest pending: one at a time, in
// order): the SDK's Canceling flag and CancelCallback (800ED9A0). The request stays busy until
// the drive's next interrupt, which ends it as cancelled.
bool g_canceling = false;
uint32_t g_canceling_block = 0, g_cancel_callback = 0;

uint32_t executing() {  // the block the drive is running, or 0
    uint32_t block = 0;
    uint64_t first = UINT64_MAX;
    for (const auto& [b, request] : g_pending)
        if (request < first) first = request, block = b;
    return block;
}

// Calls a guest callback(r3, r4) from a native, interrupts off, as the SDK's DVDCancelAsync
// calls them; the caller's registers as they were.
void call_off(Context& c, uint32_t callback, uint32_t r3, uint32_t r4) {
    const bool enabled = interrupts_enabled();
    set_interrupts_enabled(false);
    const uint32_t old3 = c.r[3], old4 = c.r[4];
    c.r[3] = r3, c.r[4] = r4;
    call_guest(c, callback);
    c.r[3] = old3, c.r[4] = old4;
    set_interrupts_enabled(enabled);
}

void release_drive(uint32_t block);

// The drive's interrupt after a DVDCancelAsync of the running request, as the SDK's: the block
// reads as cancelled, its callback hears -3, then the cancel's callback 0 (from an interrupt:
// interrupts off already).
void end_cancelled(Context& c, uint32_t block) {
    release_drive(block);
    g_pending.erase(block);
    stats().dvd_pending = g_pending.size();
    const uint32_t cancel_callback = g_cancel_callback;
    g_canceling = false, g_canceling_block = 0, g_cancel_callback = 0;
    poke32(block + kCbState, kStateCanceled);
    if (const uint32_t callback = peek32(block + kCallback)) {
        c.r[3] = static_cast<uint32_t>(kResultCanceled), c.r[4] = block;
        call_guest(c, callback);
    }
    if (cancel_callback) {
        c.r[3] = 0, c.r[4] = block;
        call_guest(c, cancel_callback);
    }
}

// The drive's time. An asynchronous read finishes after the time the
// console's drive would take: one request at a time, each an access time
// plus its bytes at the drive's rate. The game depends on it: its file
// manager (CFileManager) frees a file slot when a read completes, but an
// archive keeps the slot's address until it has been decompressed, a frame
// or more later; a read on the reused slot that completes before then is
// matched to the older archive, and the newer one is never marked read. With
// reads finishing in 1 ms that happened at the first remix (four games'
// archives on five slots): a black screen for good (found 2026-11-21).
// APPROX: no measurement of the Wii's drive is at hand; the figures are of
// the order of a DVD drive's (megabytes a second, milliseconds an access),
// and leave a read of a large archive well past a frame, as on the console.
// Synchronous reads still return at once (their thread would wait either way).
constexpr uint64_t kDriveAccess = kTimeBaseHz / 100;            // 10 ms a request
constexpr uint64_t kDriveBytesPerSecond = 8 * 1024 * 1024;      // 8 MB/s
uint64_t g_drive_free = 0;                                       // when the drive finishes what it has (time base)
// Each pending request's place in the drive's time, by block: when it was asked for, starts and ends.
struct Slot {
    uint64_t asked, start, end;
    int32_t result;  // a request refused at once (no file there, a buffer outside memory): FATAL_ERROR
    uint32_t callback;
    uint32_t prio = 2;  // the request's priority: 0 the highest, 3 the lowest (DVDReadAsyncPrio's)
    uint32_t addr = 0, length = 0;  // where its bytes go
    std::shared_ptr<Job> job;       // its bytes being read (none for one refused at once)
};
std::map<uint32_t, Slot> g_slots;

// The drive's interrupt at a request's end: its bytes into the game's buffer (the DMA's), then
// the block ended (or FATAL_ERROR) and its callback.
void deliver_read(Context& c, uint32_t fi, Slot slot) {
    int32_t result = slot.result;
    if (slot.job) {
        if (finish_job(*slot.job)) {
            std::memcpy(g_mem + slot.addr, slot.job->bytes.data(), slot.length);
            if (slot.job->plan.has_main) stats().bytes_read += slot.job->plan.main.count;
            result = static_cast<int32_t>(slot.length);
        } else {
            // (What a failed read reached is in the buffer too, as the synchronous read leaves it.)
            std::memcpy(g_mem + slot.addr, slot.job->bytes.data(), slot.length);
            result = kResultFatal;
        }
        note_guest_write(slot.addr, slot.length);  // DMA: the GPU sees it without a flush
    }
    poke32(fi + kCbState, result >= 0 ? kStateEnd : kStateFatal);
    if (result >= 0) poke32(fi + kCbTransferred, static_cast<uint32_t>(result));
    else g_fatal = true;
    if (!slot.callback) return;
    c.r[3] = static_cast<uint32_t>(result);
    c.r[4] = fi;
    call_guest(c, slot.callback);
}

// A request's drive interrupt at its end, and the moment the drive takes it (a block waiting
// behind another reads as waiting until then, as the SDK's stateBusy makes it busy only once the
// drive starts it). Posted again, under a new number, whenever its place on the drive moves.
void schedule(uint32_t fi, uint64_t request, uint64_t now) {
    const Slot& s = g_slots.at(fi);
    if (s.start > now)
        post_interrupt([fi, request](Context&) {
            const auto it = g_pending.find(fi);
            if (it != g_pending.end() && it->second == request && peek32(fi + kCbState) == kStateWaiting) poke32(fi + kCbState, kStateBusy);
        }, s.start - now);
    post_interrupt([fi, request](Context& c) {
        const auto it = g_pending.find(fi);
        if (tracing())
            std::fprintf(stderr, "[dvd %.3f] completion of block %08X: %s\n", double(time_base()) / kTimeBaseHz, fi,
                         it == g_pending.end() || it->second != request ? "nothing pending (cancelled or reused)" : "delivered");
        if (it == g_pending.end() || it->second != request) return;
        if (g_canceling && g_canceling_block == fi) return end_cancelled(c, fi);  // done as the drive stopped
        g_pending.erase(it);
        const auto slot = g_slots.find(fi);
        Slot done = std::move(slot->second);
        g_slots.erase(slot);
        stats().dvd_pending = g_pending.size();
        deliver_read(c, fi, std::move(done));
    }, s.end > now ? s.end - now : 0);
}

// The SDK's drive queue has a waiting list for each of four priorities (0 the highest): the drive
// finishes the request it is running, then takes the oldest of the highest priority waiting. Here
// requests were run in the order asked whatever their priority, so a read the game asked for
// urgently (a sound or the next scene's data, ahead of a background stream) waited behind every
// read queued before it. A new request goes ahead of the waiting ones of a lower priority, which
// move back (their completions posted again for their new times, under new numbers in the new
// order); the running one is never stopped for it.
void complete(uint32_t fi, int32_t result, uint32_t callback, uint32_t bytes, uint32_t prio = 2, uint32_t addr = 0,
              std::shared_ptr<Job> job = nullptr) {
    const uint32_t running = executing();
    const uint64_t request = g_next_request++;
    if (g_canceling && g_canceling_block == fi)  // read again before its cancel ended: that cancel is dropped
        g_canceling = false, g_canceling_block = 0, g_cancel_callback = 0;
    prio = std::min(prio, 3u);  // (the SDK takes 0 to 3)
    std::vector<std::pair<uint64_t, uint32_t>> behind;  // waiting requests of a lower priority, in the drive's order
    for (const auto& [b, r] : g_pending)
        if (b != running && b != fi && g_slots.contains(b) && g_slots.at(b).prio > prio) behind.emplace_back(r, b);
    std::sort(behind.begin(), behind.end());
    g_pending[fi] = request;
    stats().dvd_pending = g_pending.size();
    const uint64_t now = time_base(), ticks = kDriveAccess + uint64_t(bytes) * kTimeBaseHz / kDriveBytesPerSecond;
    const uint64_t start = std::max(now, behind.empty() ? g_drive_free : g_slots.at(behind.front().second).start);
    uint64_t free = start + ticks;
    g_slots[fi] = {now, start, free, result, callback, prio, addr, bytes, std::move(job)};
    poke32(fi + kCbState, start > now ? kStateWaiting : kStateBusy);
    schedule(fi, request, now);
    for (const auto& [r, b] : behind) {
        Slot& s = g_slots.at(b);
        const uint64_t length = s.end - s.start;
        s.start = std::max(s.asked, free);
        s.end = s.start + length;
        free = s.end;
        const uint64_t again = g_next_request++;
        g_pending[b] = again;
        if (s.start > now && peek32(b + kCbState) == kStateBusy) poke32(b + kCbState, kStateWaiting);  // (moved back: it waits again)
        schedule(b, again, now);
    }
    g_drive_free = behind.empty() ? std::max(g_drive_free, start + ticks) : free;
}

// A pending request taken off the drive (cancelled) gives back the time it had left: the running
// one stops now, a waiting one never starts, and the requests behind it move up, each starting
// when the one before it ends (or when it was asked for, if later), as the SDK's drive starts the
// next request once a cancel ends (stateReady). Their completions are posted again for the new
// times (under new numbers, in the same order; the old ones then find nothing).
void release_drive(uint32_t block) {
    const auto slot = g_slots.find(block);
    const auto pending = g_pending.find(block);
    if (slot == g_slots.end() || pending == g_pending.end()) return;
    const uint64_t now = time_base(), request = pending->second;
    uint64_t free = block == executing() ? std::min(slot->second.end, now) : slot->second.start;
    g_slots.erase(slot);
    std::vector<std::pair<uint64_t, uint32_t>> behind;
    for (const auto& [b, r] : g_pending)
        if (r > request) behind.emplace_back(r, b);
    std::sort(behind.begin(), behind.end());
    for (const auto& [r, b] : behind) {
        Slot& s = g_slots.at(b);
        const uint64_t ticks = s.end - s.start;
        s.start = std::max(s.asked, free);
        s.end = s.start + ticks;
        free = s.end;
        const uint64_t again = g_next_request++;
        g_pending[b] = again;
        if (s.start <= now && peek32(b + kCbState) == kStateWaiting) poke32(b + kCbState, kStateBusy);  // the drive takes it now
        schedule(b, again, now);
    }
    g_drive_free = free;
}

// A synchronous cancel (DVDCancel, and DVDClose's): as the SDK's, the request
// is finished before it returns, its callback run with DVD_RESULT_CANCELED,
// interrupts off (the SDK calls it from DVDCancelAsync or the drive's
// interrupt, both with them off), so the game may free the block right after. Its queued completion then
// finds nothing to do.
void cancel_now(Context& c, uint32_t block) {
    if (g_canceling && g_canceling_block == block) return;  // DVDCancelAsync's stop ends it
    if (!g_pending.contains(block)) {
        cancel_sync_read(block);  // (its callback is the SDK's own, which wakes its reader)
        return;
    }
    release_drive(block);
    g_pending.erase(block);
    stats().dvd_pending = g_pending.size();
    poke32(block + kCbState, kStateCanceled);
    if (const uint32_t callback = peek32(block + kCallback)) call_off(c, callback, static_cast<uint32_t>(kResultCanceled), block);
}

// DVDCancelAsync's work: TRUE, or FALSE for the running request while a cancel of it is under
// way (800ED9A0). A waiting request is taken out at once, its callback hearing -3, then the
// cancel's 0 (800EDA04); one with nothing pending calls the cancel's at once (800ED980); both
// interrupts off. The running one is stopped at the drive's next interrupt (a millisecond here),
// which tells the read's callback -3, then the cancel's 0, in that order.
bool cancel_async(Context& c, uint32_t block, uint32_t callback) {
    if (!g_pending.contains(block)) {
        cancel_sync_read(block);  // (the read's callback first: its reader's wake; then the cancel's)
        if (callback) call_off(c, callback, 0, block);
        return true;
    }
    if (block != executing()) {
        release_drive(block);
        g_pending.erase(block);
        stats().dvd_pending = g_pending.size();
        poke32(block + kCbState, kStateCanceled);
        if (const uint32_t read_callback = peek32(block + kCallback)) call_off(c, read_callback, static_cast<uint32_t>(kResultCanceled), block);
        if (callback) call_off(c, callback, 0, block);
        return true;
    }
    if (g_canceling) return false;
    g_canceling = true, g_canceling_block = block, g_cancel_callback = callback;
    const uint64_t request = g_pending[block];
    post_interrupt([block, request](Context& ctx) {
        const auto it = g_pending.find(block);
        if (g_canceling && g_canceling_block == block && it != g_pending.end() && it->second == request) end_cancelled(ctx, block);
    }, kIoLatency);
    return true;
}

// A synchronous read with the calling guest thread asleep (blocking.hpp): the reader reads it in
// the drive's order with the asynchronous ones, into a buffer of its own; the bytes reach the
// game's buffer at the interrupt that wakes the caller, as the drive's DMA puts them there, so no
// other guest thread sees them land partway. The other guest threads (and their interrupts: the
// audio's, the retrace's) run meanwhile, as on the console, where only the caller waits for the
// drive. False, with nothing done, where the caller can't sleep (read() then, as before); else
// `ok` is the read's, and `canceled` whether another thread cancelled it meanwhile
// (cancel_sync_read: its bytes then dropped).
bool read_asleep(Context& c, uint32_t fi, uint32_t addr, uint32_t length, uint32_t offset, uint32_t prio, bool& ok, bool& canceled) {
    if (!g_sleeper || !g_sleeper->can_sleep(c)) return false;
    if (!start_reader()) return false;  // (no reader thread: read() at once, without a sleep)
    Plan plan;
    if (!plan_read(fi, peek32(fi + kStart), addr, length, offset, plan)) {
        ok = false;
        return true;
    }
    // The block is busy while it reads, as the SDK's (DVDGetCommandBlockStatus from another thread).
    if (!g_pending.contains(fi)) poke32(fi + kCbState, kStateBusy);
    const Job* running = nullptr;
    if (const uint32_t block = executing(); block != fi)
        if (const auto it = g_slots.find(block); it != g_slots.end()) running = it->second.job.get();
    auto op = std::make_shared<HostOp>();
    auto job = std::make_shared<std::shared_ptr<Job>>();  // (the job, once queued: the finish needs it)
    auto listed = std::make_shared<SyncRead>();
    listed->op = op;
    op->finish = [job, listed, addr, length] {
        if (listed->canceled) return;  // (cancelled meanwhile: the game's buffer as it was)
        const Job& j = **job;  // (done: the reader calls on_done after it has set it)
        if (length) std::memcpy(g_mem + addr, j.bytes.data(), length);  // (a failed read's too, as read() leaves it)
        note_guest_write(addr, length);
        if (j.ok && j.plan.has_main) stats().bytes_read += j.plan.main.count;
    };
    g_sync_reads[fi] = listed;  // (listed before the sleep: a cancel can come only while it sleeps)
    const bool slept = sleep_for_host(c, op, [&](std::function<void()> done) {
        *job = start_job(std::move(plan), prio, running, std::move(done));
        listed->job = *job;
    });
    if (const auto it = g_sync_reads.find(fi); it != g_sync_reads.end() && it->second == listed) g_sync_reads.erase(it);
    if (!slept) return false;  // (the job couldn't be queued: read() at once)
    ok = finish_job(**job);
    canceled = listed->canceled;
    return true;
}

// __DVDTestAlarm(alarm): whether an OS alarm is one of DVD's own (OSAlarm's
// reset handling leaves those alone). The native DVD sets no OS alarms, so
// none is.
QILIN_NATIVE(__DVDTestAlarm) { c.r[3] = 0; }

QILIN_NATIVE(DVDInit) {
    if (!disc.open) no_disc(c.lr - 4);
}

QILIN_NATIVE(DVDConvertPathToEntrynum) { c.r[3] = static_cast<uint32_t>(entry_of(guest_string(c, c.r[3]))); }

QILIN_NATIVE(DVDFastOpen) { c.r[3] = fast_open(c, static_cast<int32_t>(c.r[3]), c.r[4]) ? 1 : 0; }

QILIN_NATIVE(DVDOpen) {
    const std::string path = guest_string(c, c.r[3]);
    const int32_t entry = entry_of(path);
    if (entry < 0) std::fprintf(stderr, "[dvd] %s: not on the disc\n", path.c_str());  // the SDK warns too
    c.r[3] = fast_open(c, entry, c.r[4]) ? 1 : 0;
}

// DVDClose(fileInfo): the SDK's cancels any request still pending on it.
QILIN_NATIVE(DVDClose) {
    cancel_now(c, c.r[3]);
    c.r[3] = 1;
}

// DVDReadPrio(fileInfo, addr, length, offset, prio): the bytes read, or a
// negative result.
QILIN_NATIVE(DVDReadPrio) {
    const uint32_t fi = c.r[3], addr = c.r[4], length = c.r[5], offset = c.r[6], prio = c.r[7];
    if (!guest_range_ok(fi, kStart + sizeof(uint32_t))) {
        c.r[3] = static_cast<uint32_t>(kResultFatal);
        return;
    }
    // (Asleep, the other guest threads run meanwhile; where this thread can't sleep, at once.)
    bool ok = false, canceled = false;
    if (!read_asleep(c, fi, addr, length, offset, prio, ok, canceled)) ok = read(fi, addr, length, offset);
    if (canceled) {  // cancelled while it slept: CANCELED, the block left cancelled, as the SDK's
        poke32(fi + kCbTransferred, 0);
        c.r[3] = static_cast<uint32_t>(kResultCanceled);
        return;
    }
    poke32(fi + kCbTransferred, ok ? length : 0);
    // The block as the SDK leaves it: ended, or FATAL_ERROR (one cancelled before no longer reads as
    // cancelled after a read that worked). A block with an asynchronous read still pending keeps
    // that read's state.
    if (!g_pending.contains(fi)) poke32(fi + kCbState, ok ? kStateEnd : kStateFatal);
    if (!ok) g_fatal = true;
    c.r[3] = ok ? length : static_cast<uint32_t>(kResultFatal);
}

// DVDReadAsyncPrio(fileInfo, addr, length, offset, callback, prio): TRUE;
// the callback gets (result, fileInfo) later.
QILIN_NATIVE(DVDReadAsyncPrio) {
    const uint32_t fi = c.r[3], callback = c.r[7];
    // A command block that wraps past guest memory (as DVDReadPrio checks): refused, not written.
    if (!guest_range_ok(fi, kCallback + sizeof(uint32_t))) {
        c.r[3] = 0;
        return;
    }
    // The read is worked out now (the file the block names, the buffer) and carried out by the
    // reader meanwhile; its bytes reach the buffer at the drive's interrupt (Job).
    const uint32_t addr = c.r[4], length = c.r[5];
    Plan plan;
    std::shared_ptr<Job> job;
    if (plan_read(fi, peek32(fi + kStart), addr, length, c.r[6], plan)) {
        const auto running = g_slots.find(executing());
        job = start_job(std::move(plan), c.r[8], running != g_slots.end() && running->first != fi ? running->second.job.get() : nullptr);
    }
    poke32(fi + kCallback, callback);
    poke32(fi + kCbTransferred, 0);
    complete(fi, job ? static_cast<int32_t>(length) : kResultFatal, callback, length, c.r[8], addr, std::move(job));
    c.r[3] = 1;
}

// The drive: FATAL_ERROR (-1) once a read has failed (the SDK's FatalErrorFlag comes first), busy
// while a request waits for its completion, else idle.
QILIN_NATIVE(DVDGetDriveStatus) { c.r[3] = g_fatal ? kStateFatal : g_pending.empty() ? kStateEnd : kStateBusy; }

// DVDGetCommandBlockStatus(block): the block's state, as the SDK's, which reads it with interrupts
// off and gives a block waiting for the cover to close (3) as busy. DVDGetFileInfoStatus is this
// call on a file info's block; it stopped the game ("no native code yet").
QILIN_NATIVE_OPTIONAL(DVDGetCommandBlockStatus) {
    require_guest_range(c.r[3], kCbState + sizeof(uint32_t), c.lr - 4, "DVD: a command block");
    const uint32_t state = peek32(c.r[3] + kCbState);
    c.r[3] = state == 3 ? kStateBusy : state;
}

// DVDSetAutoFatalMessaging(enable): whether the SDK puts up its own disc error screen when the
// drive fails; the previous setting. There is no such screen here (a failed read is said in the
// log, and the game's own error handling sees FATAL_ERROR): the setting is only kept for the
// answer. DVDResume: the drive's queue is never paused here (no DVDPause), so nothing to resume.
// Both stopped the game.
bool g_auto_fatal_messaging = false;
QILIN_NATIVE_OPTIONAL(DVDSetAutoFatalMessaging) {
    const bool previous = g_auto_fatal_messaging;
    g_auto_fatal_messaging = c.r[3] != 0;
    c.r[3] = previous ? 1 : 0;
}
QILIN_NATIVE_OPTIONAL(DVDResume) {}

// DVDCancel(block): 0 once cancelled, the request finished (cancel_now).
// -1 while an asynchronous cancel of the block is under way, as the SDK's DVDCancel answers
// when its DVDCancelAsync is refused.
QILIN_NATIVE(DVDCancel) {
    if (g_canceling && g_canceling_block == c.r[3]) {
        c.r[3] = static_cast<uint32_t>(-1);
        return;
    }
    cancel_now(c, c.r[3]);
    c.r[3] = 0;
}

// DVDCancelAsync(block, callback) -> TRUE, or FALSE (cancel_async).
QILIN_NATIVE(DVDCancelAsync) { c.r[3] = cancel_async(c, c.r[3], c.r[4]) ? 1 : 0; }

// DVDCancelAllAsync(callback), as the SDK's (800EDD70): every waiting request cancelled at once
// (its callback -3), in the drive's order, then the running one through DVDCancelAsync with
// the callback, which hears (0, that block) once the drive has stopped; with nothing running,
// (0, NULL) at once (800EDDE8). Its answer is DVDCancelAsync's.
QILIN_NATIVE(DVDCancelAllAsync) {
    const uint32_t callback = c.r[3];
    // The synchronous reads asleep first: they are cancelled as waiting requests are (cancel_sync_read).
    std::vector<uint32_t> asleep;
    for (const auto& entry : g_sync_reads)
        if (!g_pending.contains(entry.first)) asleep.push_back(entry.first);
    for (const uint32_t block : asleep) cancel_sync_read(block);
    const uint32_t running = executing();
    std::vector<std::pair<uint64_t, uint32_t>> waiting;
    for (const auto& [block, request] : g_pending)
        if (block != running) waiting.emplace_back(request, block);
    std::sort(waiting.begin(), waiting.end());
    for (const auto& w : waiting) cancel_async(c, w.second, 0);
    if (!running) {
        if (callback) call_off(c, callback, 0, 0);
        c.r[3] = 1;
        return;
    }
    c.r[3] = cancel_async(c, running, callback) ? 1 : 0;
}

}  // namespace

bool open_disc(const std::filesystem::path& root) {
    std::ifstream f(root / "sys" / "fst.bin", std::ios::binary | std::ios::ate);
    if (!f) {
        std::fprintf(stderr, "qilin_run: %s has no sys/fst.bin: not an extracted disc\n", qilin::utf8_path(root).c_str());
        return false;
    }
    // Check the assets directory before the first game read.
    const auto assets = qilin::disc_assets(root);
    if (std::error_code ec; !std::filesystem::is_directory(assets, ec)) {
        std::fprintf(stderr, "qilin_run: %s has no files or root folder: the disc's extraction is incomplete, extract the whole disc again "
                             "(Dolphin: Extract Entire Disc)\n", qilin::utf8_path(root).c_str());
        return false;
    }
    const auto file_size = f.tellg();
    if (file_size < 12 || static_cast<uintmax_t>(file_size) > kMaxFstSize) {
        std::fprintf(stderr, "qilin_run: sys/fst.bin has an invalid size\n");
        return false;
    }
    std::vector<uint8_t> b(static_cast<size_t>(file_size));
    if (!f.seekg(0) || !f.read(reinterpret_cast<char*>(b.data()), file_size) ||
        f.peek() != std::char_traits<char>::eof() || f.bad()) {
        std::fprintf(stderr, "qilin_run: cannot read a complete sys/fst.bin\n");
        return false;
    }
    if (b[0] != 1 || be32(b, 4) != 0) {
        std::fprintf(stderr, "qilin_run: sys/fst.bin doesn't start with the root directory\n");
        return false;
    }
    const uint32_t count = be32(b, 8);
    const size_t strings = size_t(count) * 12;
    if (count == 0 || strings > b.size()) {
        std::fprintf(stderr, "qilin_run: sys/fst.bin is malformed (%u entries)\n", count);
        return false;
    }
    Disc pending;
    pending.entries.resize(count);
    pending.entries[0] = Entry{true, "", "", 0, 0, 0, count};
    // Directories end where their `next` says; a stack of the open ones
    // gives each entry its path.
    std::vector<uint32_t> open{0};
    for (uint32_t i = 1; i < count; ++i) {
        while (open.size() > 1 && i >= pending.entries[open.back()].next) open.pop_back();
        const uint32_t w0 = be32(b, i * 12u), w1 = be32(b, i * 12u + 4), w2 = be32(b, i * 12u + 8);
        Entry& e = pending.entries[i];
        if (b[i * 12u] > 1) {
            std::fprintf(stderr, "qilin_run: sys/fst.bin: entry %u has an unknown type\n", i);
            return false;
        }
        e.dir = b[i * 12u] == 1;
        const size_t name = strings + (w0 & 0xFFFFFF);
        if (name >= b.size()) {
            std::fprintf(stderr, "qilin_run: sys/fst.bin: entry %u's name is outside the file\n", i);
            return false;
        }
        const auto first = b.begin() + static_cast<std::ptrdiff_t>(name);
        const auto end = std::find(first, b.end(), uint8_t{0});
        if (end == b.end()) {
            std::fprintf(stderr, "qilin_run: sys/fst.bin: entry %u has an unterminated name\n", i);
            return false;
        }
        e.name.assign(first, end);
        if (!fst_host_name(e.name)) {
            std::fprintf(stderr, "qilin_run: sys/fst.bin: entry %u has an invalid name\n", i);
            return false;
        }
        const std::string& parent_path = pending.entries[open.back()].path;
        e.path = parent_path.empty() ? e.name : parent_path + "/" + e.name;
        if (e.dir) {
            e.parent = w1, e.next = w2;
            if (w1 != open.back() || w2 <= i || w2 > pending.entries[open.back()].next || open.size() >= 128) {
                std::fprintf(stderr, "qilin_run: sys/fst.bin: directory %u has an invalid hierarchy (end %u)\n", i, w2);
                return false;
            }
            open.push_back(i);
        } else {
            e.disc_offset = w1, e.size = w2;
            if (!e.size) {
                pending.empty_at.emplace(e.disc_offset, i);
            } else if (!pending.by_offset.emplace(e.disc_offset, i).second) {
                std::fprintf(stderr, "qilin_run: sys/fst.bin: files %u and %u start at the same place\n",
                             pending.by_offset[e.disc_offset], i);
                return false;
            }
        }
    }
    for (auto at = pending.empty_at.begin(); at != pending.empty_at.end();)  // a file with bytes there reads as itself
        at = pending.by_offset.contains(at->first) ? pending.empty_at.erase(at) : std::next(at);
    pending.assets = assets;
    pending.fst_size = static_cast<uint32_t>(b.size());
    pending.open = true;
    disc = std::move(pending);
    g_fatal = false;  // a disc newly in the drive
    return true;
}

size_t use_mods(const std::filesystem::path& folder) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!disc.open || !fs::is_directory(folder, ec)) return 0;
    std::map<std::string, uint32_t> by_path;  // in lower case
    const auto lowered = [](std::string s) {
        for (char& ch : s) ch = lower(ch);
        return s;
    };
    for (uint32_t i = 0; i < disc.entries.size(); ++i)
        if (const Entry& e = disc.entries[i]; !e.dir && e.size) by_path.emplace(lowered(qilin::fst_host_path(e.path)), i);
    std::vector<std::pair<std::string, fs::path>> files;
    for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code entry;
        if (it->is_regular_file(entry)) files.emplace_back(lowered(qilin::utf8_path(it->path().lexically_relative(folder))), it->path());
        if (files.size() > 100'000) break;  // (a whole drive put there by mistake)
    }
    std::sort(files.begin(), files.end());
    size_t used = 0, unknown = 0;
    for (auto& [name, path] : files) {
        std::replace(name.begin(), name.end(), '\\', '/');
        auto at = by_path.find(name);
        if (const size_t slash = name.find('/'); at == by_path.end() && slash != std::string::npos) at = by_path.find(name.substr(slash + 1));
        std::error_code entry;
        const auto size = fs::file_size(path, entry);
        if (at == by_path.end() || entry || !size || size > UINT32_MAX - 64) {
            if (++unknown <= 5) std::fprintf(stderr, "qilin_run: mods: %s isn't a file of this disc: not used\n", qilin::utf8_path(path).c_str());
            continue;
        }
        Entry& e = disc.entries[at->second];
        used += e.instead.empty();
        // (Its own length: the game asks for it as it opens the file, and reads as much.)
        e.instead = path, e.size = static_cast<uint32_t>(size);
        std::fprintf(stderr, "qilin_run: mods: %s from %s\n", e.path.c_str(), qilin::utf8_path(path).c_str());
    }
    if (ec) std::fprintf(stderr, "qilin_run: mods: %s can't be read whole: %s\n", qilin::utf8_path(folder).c_str(), ec.message().c_str());
    std::fprintf(stderr, "qilin_run: mods: %zu of the disc's files are the player's own%s\n", used, unknown ? " (the folder has others, which aren't used)" : "");
    return used;
}

uint32_t disc_fst_size() { return disc.open ? disc.fst_size : 0; }

}  // namespace qilin::rt
