// revolution/nand (the console's flash), native: the game's save data in a
// host folder, laid out as the flash's own paths
// (<root>/title/00010000/534f4d50/data/...). Every region's release keeps its
// save in that one folder, the PAL release's (builds.hpp's save_game_code):
// the USA release's title folder (534f4d45) is the same folder on the host,
// so a save carries over, while the game still sees its own title's paths.
// The root is QILIN_NAND, or the
// platform's per-user data folder (qilin/beatthebeat/nand): never the
// repository, since saves are the game's data. Functions are added as
// bring-up reaches them, each checked against how its callers use the
// result. Runtime code: no std::format.
#include "nand.hpp"
#include "nand_io.hpp"

#include <cerrno>
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include "blocking.hpp"
#include "coherence.hpp"
#include "file_worker.hpp"
#include "held_save.hpp"
#include "interrupts.hpp"
#include "machine.hpp"
#include "native.hpp"
#include "path.hpp"
#include "save_history.hpp"
#include "settings.hpp"

namespace qilin::rt {

namespace {

// NAND results, as the game's callers test them (CBackupManager: 0 is fine,
// -12 means "not there yet", anything else is an error).
constexpr int32_t kOk = 0, kAccess = -1, kExists = -6, kInvalid = -8, kMaxFd = -10, kNoExists = -12, kOpenFd = -14, kUnknown = -64;
// The NAND's blocks used up (a full disk here): the result a game says "not enough space" for,
// where it said a corrupt NAND (UNKNOWN) or a refused one (ACCESS).
constexpr int32_t kMaxBlocks = -9;
// The flash's file system keeps a name in 12 bytes (its table's entries hold no more): a longer
// component is refused by IOS (as invalid), however roomy the host's folder.
constexpr size_t kMaxName = 12;
constexpr size_t kOpenLimit = 15;
constexpr uint8_t kTypeFile = 1, kTypeDir = 2;
constexpr uint32_t kModeRead = 1, kModeWrite = 2;  // NANDOpen's access bits

// Open files, by the address of the game's NANDFileInfo (only the replaced
// NAND library looks inside it).
struct OpenFile {
    std::fstream stream;
    uint32_t mode = 0;
    std::filesystem::path path;  // where it is on the host
    // Opened for writing: the copy beside it that is read and written, which replaces the file
    // at the close (NANDClose). Empty for a file opened only for reading.
    std::filesystem::path stage;
    bool written = false;        // written to since it was opened (committed at the close)
    bool failed = false;         // a write failed: the file isn't what the game wrote (an error at the close too)
};

// The console's file system keeps a file's changes in flash blocks of their own and makes them
// the file only when it is closed (its superblock is written then), so a power cut while a save
// is being written leaves the save as it was. Here the file was written in place: a crash, a
// power cut or a full disk partway through left half a save where the whole one had been, and
// a game whose checksum then failed started over. A file opened for writing is now written in a
// copy beside it (this name, longer than the flash's 12 characters, so the game never sees it),
// which replaces it at the close, after it is on the disk.
constexpr std::string_view kStagePrefix = ".qilin-nand-";

// A file's bytes from the system's cache to the disk (fstream has no sync of
// its own: the file is opened again for it, and a sync covers the file, not
// the handle).
bool sync_path(const std::filesystem::path& p) {
#if defined(_WIN32)
    // A virus scanner or the search indexer reading the file just written can hold it without
    // sharing writes for a moment: the open is tried again for up to a second (as
    // move_data_file's replace is), so a save on the disk isn't reported to the game as failed.
    int fd = _wopen(p.c_str(), _O_RDWR | _O_BINARY);
    for (int tries = 0; fd < 0 && errno == EACCES && tries < 100; ++tries) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        fd = _wopen(p.c_str(), _O_RDWR | _O_BINARY);
    }
    if (fd < 0) return false;
    const bool ok = _commit(fd) == 0;
    return _close(fd) == 0 && ok;
#else
    const int fd = open(p.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) return false;
    const bool ok = sync_descriptor(fd);
    return close(fd) == 0 && ok;
#endif
}
std::map<uint32_t, OpenFile> g_open;

// The folder holding `p` on the disk (its entries: a file made or deleted there). The console's
// file system has a create or a delete on its flash when the call returns; a host keeps a
// folder's change in its cache for a while, so a power cut just after the game was told could
// bring a deleted save back, or lose a made file. (Windows' NTFS logs such changes itself, and
// has no folder sync.)
void sync_parent(const std::filesystem::path& p) {
#if defined(_WIN32)
    (void)p;
#else
    if (const int dir = open(p.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); dir >= 0) {
        (void)sync_descriptor(dir);
        close(dir);
    }
#endif
}

// A copy of `p` beside it under a name of its own, to be written (OpenFile::stage); empty, with the
// reason in `ec`, if it can't be made (a full disk is ENOSPC there).
std::filesystem::path stage_copy(const std::filesystem::path& p, std::error_code& ec) {
    static uint64_t serial = 0;
    const auto tick = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    for (int attempt = 0; attempt < 64; ++attempt) {
        std::filesystem::path stage = p.parent_path() / (std::string(kStagePrefix) + std::to_string(tick) + "-" + std::to_string(serial++));
        ec.clear();
        if (std::filesystem::copy_file(p, stage, std::filesystem::copy_options::none, ec)) {
            // (A copy keeps the save's permissions: the copy is this program's to write.)
            std::error_code perms_ec;
            std::filesystem::permissions(stage, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                         std::filesystem::perm_options::add, perms_ec);
            return stage;
        }
        if (ec != std::errc::file_exists) {
            std::error_code ignored;
            std::filesystem::remove(stage, ignored);  // (a copy cut short by a full disk)
            return {};
        }
    }
    ec = std::make_error_code(std::errc::file_exists);
    return {};
}

struct Nand {
    std::string home;  // the title's data directory, as the game sees it
    std::filesystem::path root;
    // The game's title folder ("/title/00010000/534f4d45") and the one on the
    // host that holds it ("/title/00010000/534f4d50"): the same unless the
    // save is shared with another region's release.
    std::string title, save_title;
} nand;

// (In the form without Windows' length limit where the folder is a long one: the flash, and the history beside it.)
std::filesystem::path default_root() {
    if (std::filesystem::path p = env_path("QILIN_NAND"); !p.empty()) return qilin::long_folder(p);  // (wide on Windows: any folder name)
    const std::filesystem::path dir = game_data_dir();
    return dir.empty() ? dir : qilin::long_folder(dir / "nand");
}

void poke_string(uint32_t addr, const std::string& s) {
    for (size_t i = 0; i < s.size(); ++i) poke8(addr + static_cast<uint32_t>(i), static_cast<uint8_t>(s[i]));
    poke8(addr + static_cast<uint32_t>(s.size()), 0);
}

// The flash's paths are at most 63 characters (NAND_MAX_PATH 64 with the
// NUL); a longer one is a game bug or a misread argument: stop.
std::string guest_string(const Context& c, uint32_t addr) { return guest_cstring(addr, 63, c.lr - 4, "NAND: a path"); }

[[noreturn]] void no_root(const Context& c) {
    std::fprintf(stderr, "qilin_run: NAND: no folder for the console's flash (set QILIN_NAND)\n");
    throw Stop{Stop::Unsupported, c.lr - 4, 0};
}

// A NAND path on the host: absolute as given, relative from the title's
// home directory (a game's current directory). Empty (the callers' INVALID)
// if it could leave the flash's folder: a ".." component, or one a host
// would read as a separator or a drive ('\\', ':').
void wait_for_commits();
void settle_nand();
// A synchronous call's disk work, the calling guest thread asleep meanwhile where it may sleep
// (below, with the commit thread).
void host_work(Context& c, std::function<void()> work, std::function<void()> finish = {});

// One call, in the parts its synchronous and asynchronous forms run apart. What the call asks is
// read at the call, on the guest's thread (its arguments, its path, the checks that stop the game);
// `work` is the host's part (the disk, the open files' streams; no guest state), on the commit
// thread; `finish` puts in guest memory what the work brought (a read's bytes), at its interrupt,
// and never stops; `answer` is the rest of the guest's part (the output pointers: it may stop,
// naming the call), after. Any of them sets the NAND result.
struct Plan {
    std::shared_ptr<int32_t> result = std::make_shared<int32_t>(kUnknown);
    std::function<void()> work, finish, answer;
};
Plan answered(int32_t result) {
    Plan p;
    *p.result = result;
    return p;
}
// The synchronous form: the work with the caller asleep where it may sleep (host_work); the result.
int32_t run_sync(Context& c, Plan p);
// The asynchronous form: accepted at once (OK in r3); the work on the commit thread, after what was
// asked before it; callback(result, block) as an interrupt once it is done.
void run_async(Context& c, Plan p, uint32_t callback, uint32_t block);
template <Plan (*Make)(Context&)>
void async_form(Context& c, unsigned callback_reg) {
    const uint32_t callback = c.r[callback_reg], block = c.r[callback_reg + 1];
    Plan p = Make(c);
    run_async(c, std::move(p), callback, block);
}

std::filesystem::path host_path(const Context& c, const std::string& path) {
    if (nand.root.empty()) no_root(c);
    wait_for_commits();  // (a save an asynchronous close is still committing is the file's first)
    settle_nand();
    std::string full = path.starts_with("/") ? path : nand.home + "/" + path;
    // The game's own title folder is the shared save's (init_nand).
    if (nand.title != nand.save_title && full.starts_with(nand.title) &&
        (full.size() == nand.title.size() || full[nand.title.size()] == '/'))
        full = nand.save_title + full.substr(nand.title.size());
    std::filesystem::path p = nand.root;
    size_t i = 1;
    while (i <= full.size()) {
        const size_t slash = full.find('/', i);
        const std::string part = full.substr(i, slash == std::string::npos ? std::string::npos : slash - i);
        if (part == ".." || part.find_first_of("\\:") != std::string::npos || part.size() > kMaxName) return {};
        if (!part.empty() && part != ".") p /= part;
        if (slash == std::string::npos) break;
        i = slash + 1;
    }
    return p;
}

// What a path is on the host. A path the host can't look at (no permission, a network drive that
// stopped answering) is `error`, not `missing`: told "not there", the game takes it for no save
// yet and starts a new one (CBackupManager), where the save is there and only unreadable.
enum class Kind { missing, file, dir, other, error };
Kind kind_of(const std::filesystem::path& p) {
    std::error_code ec;
    const std::filesystem::file_status st = std::filesystem::status(p, ec);
    if (st.type() == std::filesystem::file_type::not_found) return Kind::missing;
    if (ec) {
        std::fprintf(stderr, "qilin_run: NAND: %s can't be looked at (%s)\n", qilin::utf8_path(p).c_str(), ec.message().c_str());
        return Kind::error;
    }
    return std::filesystem::is_regular_file(st) ? Kind::file : std::filesystem::is_directory(st) ? Kind::dir : Kind::other;
}
// A host failure as IOS would give it: ACCESS for a permission refused, else UNKNOWN.
int32_t host_error(const std::error_code& ec) {
    if (ec == std::errc::no_space_on_device || ec == std::errc::file_too_large) return kMaxBlocks;
    return ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted ? kAccess : kUnknown;
}

// Whether a file the game has open lies at `p` or under it: IOS refuses to delete or move
// one (OPENFD). Here Windows refused it as ACCESS and other systems deleted the file under
// the open stream, whose close then failed.
bool holds_open_file(const std::filesystem::path& p);

// A guest pointer a result is written through: one outside guest memory stops, naming it,
// instead of writing into the host's memory.
void out_range(const Context& c, uint32_t addr, uint32_t size, const char* what) { require_guest_range(addr, size, c.lr - 4, what); }

// NANDGetHomeDir(path): the title's data directory; NAND_RESULT_OK.
QILIN_NATIVE(NANDGetHomeDir) {
    out_range(c, c.r[3], static_cast<uint32_t>(nand.home.size() + 1), "NANDGetHomeDir's buffer");
    poke_string(c.r[3], nand.home);
    c.r[3] = static_cast<uint32_t>(kOk);
}

// NANDCheck(blocks, inodes, u32* answer): whether a save of that size fits;
// the answer's bits name the limits it would exceed (the game reads 5 as "no
// space" and 10 as "too many files"). The console answers from its flash's
// free blocks; here from the free space of the disk the folder is on, so a
// save the disk can't take is said not to fit before it's begun
// (NAND_CHECK_SYS_INSSPACE), as on a full console, rather than failing
// partway through its writing (Punch-Out's). Files have no limit here.
QILIN_NATIVE(NANDCheck) {
    out_range(c, c.r[5], 4, "NANDCheck's answer");
    constexpr uint64_t kBlockBytes = 16 * 1024;  // NAND_FSBLOCK_SIZE
    constexpr uint32_t kSystemFull = 0x4;        // NAND_CHECK_SYS_INSSPACE
    // (The disk asked on the commit thread: a network folder or a sleeping disk can take a while.)
    Plan plan;
    const auto full = std::make_shared<bool>(false);
    plan.work = [full, blocks = c.r[3]] {
        std::error_code ec;
        const std::filesystem::space_info room = std::filesystem::space(nand.root, ec);
        // Writing a save here takes twice its room for a while: the copy written beside it (committed
        // at the close) and the save as it was, kept in the history, before the old file goes. A save
        // that fit only once was said to fit, then failed partway (MAXBLOCKS at a write).
        *full = !ec && room.available / kBlockBytes < 2ull * blocks;
    };
    plan.answer = [full, out = c.r[5], result = plan.result] {
        poke32(out, *full ? kSystemFull : 0);
        *result = kOk;
    };
    c.r[3] = static_cast<uint32_t>(run_sync(c, std::move(plan)));
}

// NANDGetStatus(path, NANDStatus*): owner ID (u32), group ID (u16),
// attribute and permission (bytes). The game's one caller asks only whether
// its save exists (the result) and reads none of the fields. The host
// folder doesn't keep owners or groups (0 here); the permission is owner
// read/write, as the game creates its files.
constexpr uint8_t kPermOwnerReadWrite = 0x30;
Plan plan_get_status(Context& c) {
    const std::filesystem::path p = host_path(c, guest_string(c, c.r[3]));
    if (p.empty()) return answered(kInvalid);
    Plan plan;
    const auto kind = std::make_shared<Kind>(Kind::missing);
    plan.work = [p, kind] { *kind = kind_of(p); };
    plan.answer = [kind, st = c.r[4], at = c.lr - 4, result = plan.result] {
        if (*kind == Kind::error) {
            *result = kUnknown;
        } else if (*kind != Kind::missing) {
            require_guest_range(st, 8, at, "NANDGetStatus's status");
            poke32(st, 0);
            poke16(st + 4, 0);
            poke8(st + 6, 0);
            poke8(st + 7, kPermOwnerReadWrite);
            *result = kOk;
        } else {
            *result = kNoExists;
        }
    };
    return plan;
}
QILIN_NATIVE(NANDGetStatus) { c.r[3] = static_cast<uint32_t>(run_sync(c, plan_get_status(c))); }

// NANDCreate(path, permission, attribute): a new empty file; EXISTS if it's
// there already. Permissions and attributes aren't kept by the host folder.
// The work on the disk (any thread): the NAND result.
int32_t create_file(const std::filesystem::path& p) {
    std::error_code ec;
    if (const Kind kind = kind_of(p); kind != Kind::missing) return kind == Kind::error ? kUnknown : kExists;
    // The file's folder must be there, as IOS's create needs it (NOEXISTS): every missing folder
    // on the way was made, however deep, where NANDCreateDir already refused one. The title's own
    // folders are there from the start (init_nand), as on a console.
    if (const Kind parent = kind_of(p.parent_path()); parent != Kind::dir) return parent == Kind::error ? kUnknown : kNoExists;
#if defined(_WIN32)
    std::FILE* file = _wfopen(p.c_str(), L"wbxN");  // (N: not inherited by a program started meanwhile)
#else
    std::FILE* file = std::fopen(p.c_str(), "wbx");
#endif
    // Other failures as the other calls map them (a disk error or a read-only disk is UNKNOWN, not
    // ACCESS); a close that fails (a full disk found late) leaves no file behind.
    if (!file) return errno == EEXIST ? kExists : host_error(std::error_code(errno, std::generic_category()));
    if (std::fclose(file) != 0) {
        const std::error_code why(errno, std::generic_category());
        std::filesystem::remove(p, ec);
        return host_error(why);
    }
    sync_parent(p);
    return kOk;
}
Plan plan_create(Context& c) {
    const std::filesystem::path p = host_path(c, guest_string(c, c.r[3]));
    if (p.empty()) return answered(kInvalid);
    Plan plan;
    plan.work = [p, result = plan.result] { *result = create_file(p); };
    return plan;
}
QILIN_NATIVE(NANDCreate) { c.r[3] = static_cast<uint32_t>(run_sync(c, plan_create(c))); }

int32_t open_at(const std::filesystem::path& p, uint32_t fi, uint32_t mode);

// NANDOpen(path, fileInfo, mode): 1 read, 2 write, 3 both. Writing keeps the
// contents, as NAND does.
Plan plan_open(Context& c) {
    const std::filesystem::path p = host_path(c, guest_string(c, c.r[3]));
    // (Writing, the open copies the file: the copy that is written, OpenFile::stage.)
    Plan plan;
    plan.work = [p, fi = c.r[4], mode = c.r[5], result = plan.result] { *result = open_at(p, fi, mode); };
    return plan;
}
QILIN_NATIVE(NANDOpen) { c.r[3] = static_cast<uint32_t>(run_sync(c, plan_open(c))); }

// The file a call names. One the runtime hasn't open (never opened, closed
// already, or an open that failed) stops: on a console the call goes to IOS
// with whatever descriptor the stale NANDFileInfo still holds (one now
// closed, or another file's), and what IOS answers to that isn't pinned
// down; the game only uses file infos its own opens filled.
OpenFile& open_file(const Context& c) {
    settle_nand();  // (another guest thread's call on the files, asleep in it, is done first)
    const auto it = g_open.find(c.r[3]);
    if (it == g_open.end()) {
        std::fprintf(stderr, "qilin_run: NAND: file info %08X isn't open\n", c.r[3]);
        throw Stop{Stop::Unsupported, c.lr - 4, c.r[3]};
    }
    return it->second;
}

// NANDRead / NANDWrite(fileInfo, buffer, length): the bytes moved, or an error.
Plan plan_read(Context& c) {
    OpenFile* const f = &open_file(c);
    if (!(f->mode & kModeRead)) return answered(kAccess);
    if (c.r[5] == 0) return answered(0);
    const uint32_t addr = c.r[4], length = c.r[5];
    require_guest_range(addr, length, c.lr - 4, "NANDRead's buffer");
    // Read into a buffer of the call's own (host_work: the file read without the run token), then
    // into the game's, as IOS hands it the bytes when the read is done. A read that fails leaves
    // the game's buffer as it was.
    const auto got = std::make_shared<std::vector<char>>(length);
    Plan plan;
    plan.work = [f, got, result = plan.result] {
        if ((f->mode & kModeWrite) && !position_for_read(f->stream)) return;
        *result = nand_read(f->stream, got->data(), static_cast<uint32_t>(got->size()));
        if (*result >= 0) saves::unread_saves().read(f->path);
        // A failed read is said by its result alone: the stream is cleared, so it doesn't later count
        // as a failed write and drop, at the close, what the game wrote (only NANDWrite's failures do).
        if (*result < 0) f->stream.clear();
    };
    plan.finish = [got, result = plan.result, addr] {
        if (*result <= 0) return;
        std::memcpy(g_mem + addr, got->data(), static_cast<size_t>(*result));
        note_guest_write(addr, static_cast<uint32_t>(*result));
    };
    return plan;
}
QILIN_NATIVE(NANDRead) { c.r[3] = static_cast<uint32_t>(run_sync(c, plan_read(c))); }
Plan plan_write(Context& c) {
    OpenFile* const f = &open_file(c);
    if (!(f->mode & kModeWrite)) return answered(kAccess);
    if (c.r[5] == 0) return answered(0);
    const uint32_t length = c.r[5];
    require_guest_range(c.r[4], length, c.lr - 4, "NANDWrite's buffer");
    // The game's bytes as they are at the call (IOS takes them then), written without the run token
    // (host_work), with the save history's copy of the file before it.
    const auto bytes = std::make_shared<std::vector<char>>(length);
    std::memcpy(bytes->data(), g_mem + c.r[4], length);
    Plan plan;
    plan.work = [f, bytes, result = plan.result] {
        // The file as it was goes to the save history first (save_history.hpp), once for each opening;
        // a file that can't be kept isn't written.
        if (!f->written) {
            if (saves::unread_saves().refuses(f->path)) {  // (not before the game has read it: held_save.hpp)
                *result = kAccess;
                return;
            }
            std::string error;
            if (!keep_before_change(nand.root, f->path, error)) {
                // A full disk is the console's MAXBLOCKS (the game says the flash is full); it was ACCESS.
                const std::error_code why = keep_before_change_error();
                std::fprintf(stderr, "qilin_run: saves: %s: %s isn't written\n", error.c_str(), qilin::utf8_path(f->path).c_str());
                *result = why && host_error(why) == kMaxBlocks ? kMaxBlocks : kAccess;
                return;
            }
        }
        f->stream.clear();
        // A write after a read needs the file positioned between them (the C
        // library's rule, which a file stream's buffer keeps): put where the read
        // left it, or the write may land elsewhere (Punch-Out's fix).
        f->stream.seekp(f->stream.tellg());
        errno = 0;
        f->stream.write(bytes->data(), static_cast<std::streamsize>(bytes->size()));
        f->stream.flush();  // (a full disk shows here, not at the close, and is said as one)
        const bool full = !f->stream && (errno == ENOSPC || errno == EFBIG);
        f->written = true;
        // A failure stays with the file (Punch-Out's): the stream is cleared for the next call, and a
        // write after a failed one could otherwise leave a file with a hole that closes as saved.
        if (!f->stream) f->failed = true;
        *result = f->stream ? static_cast<int32_t>(bytes->size()) : full ? kMaxBlocks : kUnknown;
    };
    return plan;
}
QILIN_NATIVE(NANDWrite) { c.r[3] = static_cast<uint32_t>(run_sync(c, plan_write(c))); }

struct FileBounds {
    int64_t position, length;
};

std::optional<FileBounds> file_bounds(std::fstream& file) {
    file.clear();
    const auto position = file.tellg();
    if (position < 0) return {};
    file.seekg(0, std::ios::end);
    const auto length = file.tellg();
    file.clear();
    if (!file.seekg(position) || length < 0) return {};
    return FileBounds{static_cast<int64_t>(position), static_cast<int64_t>(length)};
}

// NANDSeek(fileInfo, offset, whence): 0 from the start, 1 from here, 2 from
// the end; the new position.
// (At the call, synchronous or not: the stream's position and its length, which a write flushed
// already leaves in the host's file table, not on the disk.)
Plan plan_seek(Context& c) {
    OpenFile* const f = &open_file(c);
    const auto offset = static_cast<int32_t>(c.r[4]);
    const uint32_t whence = c.r[5];
    if (whence > 2) return answered(kInvalid);
    // A position outside the file: host streams allow one past the end, the
    // console's file system doesn't. IOS's ISFS_Seek refuses it and keeps
    // the position (Dolphin's HostFileSystem::SeekFile, "differs from
    // POSIX"), and the SDK passes that on as INVALID; so does this (it
    // stopped the game before, when the answer wasn't pinned down).
    const auto bounds = file_bounds(f->stream);
    if (!bounds) return answered(kInvalid);
    const int64_t base = whence == 0 ? 0 : whence == 1 ? bounds->position : bounds->length;
    if (base > int64_t{std::numeric_limits<int32_t>::max()} - offset || base + offset < 0 || base + offset > bounds->length) {
        std::fprintf(stderr, "qilin_run: NAND: a seek to %lld in a file of %lld bytes: refused, as the console does\n",
                     static_cast<long long>(base) + offset, static_cast<long long>(bounds->length));
        return answered(kInvalid);
    }
    const int64_t target = base + offset;
    if (!f->stream.seekg(target)) {
        f->stream.clear();
        f->stream.seekg(bounds->position);
        return answered(kInvalid);
    }
    return answered(static_cast<int32_t>(target));
}
QILIN_NATIVE(NANDSeek) { c.r[3] = static_cast<uint32_t>(run_sync(c, plan_seek(c))); }
// NANDGetLength(fileInfo, u32* length). (At the call, as a seek.)
Plan plan_get_length(Context& c) {
    OpenFile* const f = &open_file(c);
    out_range(c, c.r[4], 4, "NANDGetLength's length");
    const auto bounds = file_bounds(f->stream);
    if (!bounds || uint64_t(bounds->length) > std::numeric_limits<uint32_t>::max()) return answered(kAccess);
    poke32(c.r[4], static_cast<uint32_t>(bounds->length));
    return answered(kOk);
}
QILIN_NATIVE(NANDGetLength) { c.r[3] = static_cast<uint32_t>(run_sync(c, plan_get_length(c))); }
// What a close leaves to do on the host: the copy written becomes the file, or is dropped.
struct Commit {
    std::filesystem::path path, stage;
    bool ok = false, written = false;
};

// Closes the game's file `fi` (its stream and its file info; host state only, on the commit
// thread): what is left to do.
Commit close_stream(uint32_t fi) {
    const auto it = g_open.find(fi);
    if (it == g_open.end()) return {};
    OpenFile* const f = &it->second;
    f->stream.flush();
    bool ok = static_cast<bool>(f->stream) && !f->failed;
    f->stream.close();
    ok = !f->stream.fail() && ok;
    Commit k{f->path, f->stage, ok, f->written};
    g_open.erase(it);
    return k;
}

// The close's work on the disk, on any thread (no guest state): the NAND result.
int32_t commit(const Commit& k) {
    int32_t result = k.ok ? kOk : kUnknown;
    if (k.stage.empty()) return result;
    // The copy written becomes the file: on the disk first, then renamed over it (the rename
    // on the disk too, move_data_file), so a power cut or a crash of the PC just after
    // "saved" doesn't take it (Punch-Out's), and one before it leaves the save as it was.
    // One whose writing failed (a full disk) is dropped and the file is kept as it was, as
    // the console's is when a write fails; the game hears the failure.
    std::error_code ec;
    if (k.ok && k.written) {
        if (!sync_path(k.stage)) result = kUnknown;
        else if (!move_data_file(k.stage, k.path, true, &ec)) result = ec ? host_error(ec) : kUnknown;
        if (result != kOk) saves::unread_saves().failed(k.path, ec ? ec.message() : "its bytes didn't reach the disk");
        if (result != kOk)
            std::fprintf(stderr, "qilin_run: NAND: %s couldn't be saved (%s): the file is kept as it was\n", qilin::utf8_path(k.path).c_str(),
                         ec ? ec.message().c_str() : "its bytes didn't reach the disk");
    } else if (k.written) {
        saves::unread_saves().failed(k.path, "is the disk full?");
        std::fprintf(stderr, "qilin_run: NAND: a write to %s failed: the file is kept as it was\n", qilin::utf8_path(k.path).c_str());
    }
    if (result != kOk || !k.written) std::filesystem::remove(k.stage, ec);
    return result;
}

// The asynchronous closes' commits, in the order asked. Never destroyed: the program ends by _Exit.
qilin::host::FileWorker& commits() {
    static qilin::host::FileWorker* const worker = new qilin::host::FileWorker;
    return *worker;
}
void wait_for_commits() { (void)commits().wait(); }

// ---- the calls' host work, without the run token (blocking.hpp) ----
// Every call that goes to the disk (the open's copy, a read, a write with the save history's copy,
// the close's flush, sync and rename, a create, a delete with its history copy, a move, a
// directory made, a status or a type looked up, the free space asked) did its disk work with the
// run token held: every guest thread waited for the disk, the music's and the frames' interrupts
// with them. On the console only the caller waits for IOS, and an asynchronous request not even it.
// The work now runs on the commit thread, in the order asked (after any asynchronous close's
// commit): a synchronous call's caller sleeps meanwhile; an asynchronous one goes on, its callback
// an interrupt once the work is done.
//
// The work touches the flash's host state (the open files, their streams) and nothing of the
// guest's; `finish` and `answer` do the guest's part on a guest thread. Another guest thread's NAND
// call meanwhile settles what is under way first (settle_nand, from host_path and open_file): it
// waits for the commit thread (with the run token, which the work never needs: no deadlock) and
// finishes the work itself, so no call sees the files half changed, and every call sees the ones
// asked before it done, as IOS takes a title's requests one after another.
std::vector<std::shared_ptr<HostOp>> g_unfinished;  // the run token's

void settle_nand() {
    for (const std::shared_ptr<HostOp>& op : g_unfinished) op->settle();
    g_unfinished.clear();
}

// A call's work, on whichever thread: a failure (bad_alloc, a host library's exception) is said and
// leaves the call's failure as its result; the caller still wakes, the callback still comes.
void run_work(const std::function<void()>& work) {
    try {
        work();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "qilin_run: NAND: %s\n", e.what());
    } catch (...) {
        std::fprintf(stderr, "qilin_run: NAND: a call's work failed\n");
    }
}

void host_work(Context& c, std::function<void()> work_in, std::function<void()> finish) {
    auto op = std::make_shared<HostOp>();
    op->finish = std::move(finish);
    // Shared, not moved into the job: a post that fails (sleep_for_host then false) leaves it here.
    const auto work = std::make_shared<std::function<void()>>(std::move(work_in));
    // Listed once posted, so another thread's call settles it; not before: if the post fails, the
    // interrupts sleep_for_host then delivers may run a callback whose NAND call would wait for
    // ever on work that never runs. (The room made first: the listing after the post can't fail.)
    g_unfinished.reserve(g_unfinished.size() + 1);
    const bool slept = sleep_for_host(c, op, [&](std::function<void()> done) {
        commits().post([w = work, d = std::move(done)] {
            run_work(*w);
            d();
            return std::string();
        });
        g_unfinished.push_back(op);
    });
    if (slept) return;  // (else this thread can't sleep here, or the post failed: at once)
    run_work(*work);
    op->worked();
    op->settle();
}

int32_t run_sync(Context& c, Plan p) {
    if (p.work) host_work(c, std::move(p.work), std::move(p.finish));
    else if (p.finish) p.finish();
    if (p.answer) p.answer();
    return *p.result;
}

// ---- asynchronous requests ----
// The request is accepted at once (NAND_RESULT_OK) and its result comes through callback(result,
// block) as an interrupt, after the call returns and no sooner than kIoLatency, as on the console.
// Callbacks come in the order the requests were made: every one is posted from the commit thread,
// in its order, the ones answered at the call (a seek, a bad path) too, so a quick request never
// overtakes a slow one asked before it.
#ifdef QILIN_DETERMINISTIC_TIME
// The differential build: everything at the call, the callback kIoLatency later, as before (a host
// thread's timing would make the time base's reads differ from run to run).
constexpr bool kThreadedAsync = false;
#else
constexpr bool kThreadedAsync = true;
#endif
// (A test's: run on the commit thread before each asynchronous request's work.)
void (*g_async_gate)() = nullptr;

std::function<void(Context&)> callback_handler(uint32_t callback, uint32_t block, std::shared_ptr<int32_t> answer_of,
                                               std::shared_ptr<HostOp> op) {
    return [callback, block, answer_of, op](Context& ctx) {
        if (op) op->settle();  // (its guest part, unless a later call did it first)
        ctx.r[3] = static_cast<uint32_t>(*answer_of);
        ctx.r[4] = block;
        call_guest(ctx, callback);
    };
}
// From the commit thread: the callback at `due` (not before the next tick: 0 is an "at once"
// answer, interrupts.hpp).
void post_callback(uint32_t callback, uint32_t block, std::shared_ptr<int32_t> answer_of, std::shared_ptr<HostOp> op, uint64_t due) {
    const uint64_t now = time_base();
    post_interrupt(callback_handler(callback, block, std::move(answer_of), std::move(op)), due > now ? due - now : 1);
}

// An answer known at the call.
void complete(uint32_t callback, int32_t result, uint32_t block) {
    const auto answer_of = std::make_shared<int32_t>(result);
    if (kThreadedAsync) {
        const uint64_t due = time_base() + kIoLatency;
        expect_host_interrupt(1);
        bool posted = false;
        try {
            commits().post([callback, block, answer_of, due] {
                post_callback(callback, block, answer_of, nullptr, due);
                expect_host_interrupt(-1);
                return std::string();
            });
            posted = true;
        } catch (const std::exception&) {  // (no room for the job: posted from here)
        }
        if (posted) return;
        expect_host_interrupt(-1);
    }
    post_interrupt(callback_handler(callback, block, answer_of, nullptr), kIoLatency);
}

void run_async(Context& c, Plan p, uint32_t callback, uint32_t block) {
    c.r[3] = static_cast<uint32_t>(kOk);
    if (!kThreadedAsync || !p.work) {
        if (p.work) run_work(p.work);
        if (p.finish) p.finish();
        if (p.answer) p.answer();
        complete(callback, *p.result, block);
        return;
    }
    auto op = std::make_shared<HostOp>();
    op->finish = [finish = std::move(p.finish), answer = std::move(p.answer)] {
        if (finish) finish();
        if (answer) answer();
    };
    const auto work = std::make_shared<std::function<void()>>(std::move(p.work));
    const std::shared_ptr<int32_t> answer_of = p.result;
    const uint64_t due = time_base() + kIoLatency;
    // (Listed once posted, the room made first: as host_work.)
    g_unfinished.reserve(g_unfinished.size() + 1);
    expect_host_interrupt(1);  // (the idle loop waits for the callback rather than calling the game stuck)
    bool posted = false;
    try {
        commits().post([work, op, answer_of, callback, block, due] {
            if (g_async_gate) g_async_gate();
            run_work(*work);
            op->worked();
            post_callback(callback, block, answer_of, op, due);
            expect_host_interrupt(-1);
            return std::string();
        });
        posted = true;
    } catch (const std::exception&) {
    }
    if (!posted && !op->is_worked()) {  // (never handed on: done here, the callback as before)
        expect_host_interrupt(-1);
        run_work(*work);
        op->worked();
        op->settle();
        complete(callback, *answer_of, block);
        return;
    }
    g_unfinished.push_back(op);
}

// A close: the stream's flush and close, and the commit of what was written (the copy synced to the
// disk and renamed over the file, tens of milliseconds and more on a hard disk or a busy one), on
// the commit thread. Asked asynchronously (the game's own saves) the callback comes when it is done,
// as the console's file system works while the game goes on: it held up the game's thread, its
// music and its frames with it, after each save. A later NAND call waits for it first.
Plan plan_close(Context& c) {
    (void)open_file(c);  // (one not open stops, at the call)
    Plan plan;
    plan.work = [fi = c.r[3], result = plan.result] { *result = commit(close_stream(fi)); };
    return plan;
}
QILIN_NATIVE(NANDClose) {
    wait_for_commits();  // (after an asynchronous close asked before it)
    c.r[3] = static_cast<uint32_t>(run_sync(c, plan_close(c)));
}

// NANDMove(path, directory): the file goes into the directory, keeping its
// name (a safe save's last step, from /tmp). EXISTS if the destination is
// there already, as on the console: a game deletes the old save first.
int32_t move_into(const std::filesystem::path& from, const std::filesystem::path& dir) {
    std::error_code ec;
    const Kind from_kind = kind_of(from), dir_kind = kind_of(dir);
    if (from_kind == Kind::error || dir_kind == Kind::error) return kUnknown;
    if (from_kind == Kind::missing || dir_kind != Kind::dir) return kNoExists;
    if (holds_open_file(from)) return kOpenFd;
    if (saves::unread_saves().refuses(from)) return kAccess;
    const std::filesystem::path to = dir / from.filename();
    if (const Kind to_kind = kind_of(to); to_kind != Kind::missing) return to_kind == Kind::error ? kUnknown : kExists;
    // On the disk before the game hears it: the move is the save's last step
    // (the file was synced at its close), and a power cut just after it
    // could otherwise leave the save in /tmp, where the next start doesn't look.
    return move_data_file(from, to, false, &ec) ? kOk : host_error(ec);
}
Plan plan_move(Context& c) {
    const std::string from_path = guest_string(c, c.r[3]);
    const std::filesystem::path from = host_path(c, from_path), dir = host_path(c, guest_string(c, c.r[4]));
    if (from.empty() || dir.empty()) return answered(kInvalid);
    Plan plan;
    plan.work = [from, dir, result = plan.result] { *result = move_into(from, dir); };
    return plan;
}
QILIN_NATIVE(NANDMove) { c.r[3] = static_cast<uint32_t>(run_sync(c, plan_move(c))); }

bool holds_open_file(const std::filesystem::path& p) {
    const std::filesystem::path under = p.lexically_normal();
    for (const auto& entry : g_open) {
        const std::filesystem::path open = entry.second.path.lexically_normal();
        auto a = under.begin(), b = open.begin();
        while (a != under.end() && b != open.end() && *a == *b) ++a, ++b;
        if (a == under.end()) return true;  // p itself, or a folder holding it
    }
    return false;
}

// Opens `path` for `fi` (the work of NANDOpen); the NAND result.
int32_t open_at(const std::filesystem::path& p, uint32_t fi, uint32_t mode) {
    if (p.empty() || !fi || mode == 0 || mode > 3) return kInvalid;
    if (g_open.contains(fi)) return kInvalid;  // a file info opened twice
    if (const Kind kind = kind_of(p); kind != Kind::file) return kind == Kind::missing ? kNoExists : kind == Kind::error ? kUnknown : kInvalid;
    if (g_open.size() >= kOpenLimit) return kMaxFd;
    std::ios::openmode m = std::ios::binary;
    if (mode & kModeRead) m |= std::ios::in;
    if (mode & kModeWrite) m |= std::ios::out | std::ios::in;
    std::filesystem::path stage;
    // A save another program holds for a moment is waited for (on the commit thread, the game's
    // thread asleep), and one held for longer isn't written or deleted before the game has read it:
    // told ACCESS at once, the game may take its save for damaged and make a new one.
    bool held = false;
    const auto refused = [&] {
        if (held && (mode & kModeRead)) saves::unread_saves().add(p);
        else if (held) saves::unread_saves().not_written(p);
        return kAccess;
    };
    if (mode & kModeWrite) {
        if (!(mode & kModeRead) && saves::unread_saves().refuses(p)) return kAccess;
        // A file the host won't let be written (read-only, another program's) is refused at the
        // open (ACCESS), as before, not at the close; then the copy that is written (kStagePrefix).
        if (!saves::open_waiting(p, true, &held, [&] { return std::fstream(p, m).is_open(); })) return refused();
        std::error_code ec;
        const bool copied = saves::open_waiting(p, false, &held, [&] {
            stage = stage_copy(p, ec);
            return !stage.empty() || host_error(ec) == kMaxBlocks;  // (a full disk: no second try)
        });
        if (!copied && held) return refused();
        if (stage.empty()) {
            std::fprintf(stderr, "qilin_run: NAND: %s can't be opened for writing (%s)\n", qilin::utf8_path(p).c_str(), ec.message().c_str());
            saves::unread_saves().failed(p, ec.message());
            return host_error(ec);
        }
    }
    OpenFile& f = g_open[fi];
    const std::filesystem::path& opened = stage.empty() ? p : stage;
    (void)saves::open_waiting(opened, (mode & kModeWrite) != 0, &held, [&] {
        f.stream.clear();
        f.stream.open(opened, m);
        return f.stream.is_open();
    });
    f.mode = mode;
    f.path = p;
    f.stage = stage;
    if (!f.stream) {
        g_open.erase(fi);
        std::error_code ec;
        if (!stage.empty()) std::filesystem::remove(stage, ec);
        return refused();
    }
    return kOk;
}

// NANDPrivateSafeOpenAsync(path, fileInfo, mode, buffer, bufferSize,
// callback, block). "Private": a path outside the title's directory (the
// system's shared files, the Mii database among them; the host folder has
// them only if the owner copied in their own). A safe open for reading is a
// plain open. For writing the SDK works on a copy of the file in /tmp and
// puts it in the file's place at the safe close, so the file is either as it
// was or as written, whatever happens between: what every open for writing
// does here (OpenFile::stage), so it is an open too. (It stopped the game
// before.) The SDK's buffer for its copy isn't needed.
QILIN_NATIVE(NANDPrivateSafeOpenAsync) {
    const uint32_t callback = c.r[8], block = c.r[9];
    Plan p = plan_open(c);
    run_async(c, std::move(p), callback, block);
}

// The other asynchronous requests: the synchronous call's work (arguments first, then callback and
// block), its result through the callback. The Mii library (RFL) reads its database this way.
QILIN_NATIVE(NANDReadAsync) { async_form<plan_read>(c, 6); }            // (info, buffer, length, cb, block)
QILIN_NATIVE(NANDSeekAsync) { async_form<plan_seek>(c, 6); }            // (info, offset, whence, cb, block)
QILIN_NATIVE(NANDGetLengthAsync) { async_form<plan_get_length>(c, 5); }  // (info, u32* length, cb, block)
// A safe close commits the copy that was written, as every close of a file opened for writing does
// here (NANDClose).
QILIN_NATIVE(NANDSafeCloseAsync) { async_form<plan_close>(c, 4); }  // (info, cb, block)
// "Private" versions take any path in the flash, not only the title's.
QILIN_NATIVE(NANDPrivateOpen) { qilin_native_NANDOpen(c); }
QILIN_NATIVE(NANDPrivateCreateAsync) { async_form<plan_create>(c, 6); }  // (path, perm, attr, cb, block)
// The rest of the library's asynchronous and private forms, which stopped the game ("no native
// code yet") wherever it reached one.
QILIN_NATIVE_OPTIONAL(NANDOpenAsync) { async_form<plan_open>(c, 6); }         // (path, info, mode, cb, block)
QILIN_NATIVE_OPTIONAL(NANDPrivateOpenAsync) { async_form<plan_open>(c, 6); }  // (path, info, mode, cb, block)
QILIN_NATIVE_OPTIONAL(NANDWriteAsync) { async_form<plan_write>(c, 6); }       // (info, buffer, length, cb, block)
QILIN_NATIVE_OPTIONAL(NANDCloseAsync) { async_form<plan_close>(c, 4); }       // (info, cb, block)
QILIN_NATIVE_OPTIONAL(NANDPrivateCreate) { qilin_native_NANDCreate(c); }
QILIN_NATIVE_OPTIONAL(NANDPrivateGetStatus) { qilin_native_NANDGetStatus(c); }
QILIN_NATIVE_OPTIONAL(NANDPrivateGetStatusAsync) { async_form<plan_get_status>(c, 5); }  // (path, status, cb, block)

// NANDCreateDir's work (path, permission, attribute): a new directory. EXISTS if something of
// that name is there, NOEXISTS if the directory it would be in isn't (the console's file system
// makes one level at a time), INVALID for a path outside the flash or a name too long.
int32_t make_dir(const std::filesystem::path& p) {
    const Kind kind = kind_of(p), parent = kind == Kind::missing ? kind_of(p.parent_path()) : Kind::dir;
    std::error_code ec;
    if (kind == Kind::error || parent == Kind::error) return kUnknown;
    if (kind != Kind::missing) return kExists;
    if (parent != Kind::dir) return kNoExists;
    if (!std::filesystem::create_directory(p, ec) && !ec) return kExists;
    if (ec) return host_error(ec);
    sync_parent(p);
    return kOk;
}
Plan plan_create_dir(Context& c) {
    const std::filesystem::path p = host_path(c, guest_string(c, c.r[3]));
    if (p.empty() || p == nand.root) return answered(p.empty() ? kInvalid : kExists);
    Plan plan;
    plan.work = [p, result = plan.result] { *result = make_dir(p); };
    return plan;
}
// (The synchronous form: the tests'.)
[[maybe_unused]] void create_dir(Context& c) { c.r[3] = static_cast<uint32_t>(run_sync(c, plan_create_dir(c))); }
QILIN_NATIVE_OPTIONAL(NANDPrivateCreateDirAsync) { async_form<plan_create_dir>(c, 6); }  // (path, perm, attr, cb, block)

// NANDSetAutoErrorMessaging(enable): whether the SDK shows its own NAND error screen on a
// broken flash; the previous setting. There is no such screen here (the log says what failed):
// the setting is only kept, for the answer. (It stopped the game.)
bool g_auto_error_messaging = false;
QILIN_NATIVE_OPTIONAL(NANDSetAutoErrorMessaging) {
    const bool previous = g_auto_error_messaging;
    g_auto_error_messaging = c.r[3] != 0;
    c.r[3] = previous ? 1 : 0;
}
// NANDDelete(path): a file, or a directory with what's in it; NOEXISTS if
// it isn't there.
int32_t delete_path(const std::filesystem::path& p) {
    std::error_code ec;
    const Kind kind = kind_of(p);
    if (kind == Kind::error) return kUnknown;
    if (kind == Kind::missing) return kNoExists;
    if (holds_open_file(p)) return kOpenFd;
    if (saves::unread_saves().refuses(p)) return kAccess;  // (a save the game was told it can't open: held_save.hpp)
    if (std::string error; !keep_before_change(nand.root, p, error) && host_error(keep_before_change_error()) != kMaxBlocks) {
        // What is deleted goes to the save history first; what can't be kept isn't deleted. On a
        // full disk it is deleted all the same, said (a delete frees room on the console, and the
        // game deletes to make room: refusing it left a full disk with no way out).
        std::fprintf(stderr, "qilin_run: saves: %s: %s isn't deleted\n", error.c_str(), qilin::utf8_path(p).c_str());
        return kAccess;
    } else if (!error.empty()) {
        std::fprintf(stderr, "qilin_run: saves: %s: %s is deleted without a backup (the disk is full)\n", error.c_str(),
                     qilin::utf8_path(p).c_str());
    }
    std::filesystem::remove_all(p, ec);
    if (!ec) sync_parent(p);
    return ec ? host_error(ec) : kOk;
}
Plan plan_delete(Context& c) {
    const std::filesystem::path p = host_path(c, guest_string(c, c.r[3]));
    if (p.empty() || p == nand.root) return answered(kInvalid);
    Plan plan;
    plan.work = [p, result = plan.result] { *result = delete_path(p); };
    return plan;
}
QILIN_NATIVE(NANDDelete) { c.r[3] = static_cast<uint32_t>(run_sync(c, plan_delete(c))); }

// NANDGetType(path, u8* type): file 1, directory 2; NOEXISTS if neither.
Plan plan_get_type(Context& c) {
    const std::filesystem::path p = host_path(c, guest_string(c, c.r[3]));
    if (p.empty()) return answered(kInvalid);
    Plan plan;
    const auto kind = std::make_shared<Kind>(Kind::missing);
    plan.work = [p, kind] { *kind = kind_of(p); };
    plan.answer = [kind, type = c.r[4], at = c.lr - 4, result = plan.result] {
        if (*kind == Kind::dir || *kind == Kind::file) {
            require_guest_range(type, 1, at, "NANDGetType's type");
            poke8(type, *kind == Kind::dir ? kTypeDir : kTypeFile);
            *result = kOk;
        } else {
            *result = *kind == Kind::error ? kUnknown : kNoExists;
        }
    };
    return plan;
}
QILIN_NATIVE(NANDGetType) { c.r[3] = static_cast<uint32_t>(run_sync(c, plan_get_type(c))); }
QILIN_NATIVE_OPTIONAL(NANDPrivateDelete) { qilin_native_NANDDelete(c); }
QILIN_NATIVE_OPTIONAL(NANDPrivateDeleteAsync) { async_form<plan_delete>(c, 4); }    // (path, cb, block)
QILIN_NATIVE_OPTIONAL(NANDPrivateGetTypeAsync) { async_form<plan_get_type>(c, 5); }  // (path, u8* type, cb, block)

}  // namespace

const std::filesystem::path& nand_root() { return nand.root; }
std::filesystem::path save_home() {
    return nand.root.empty() || nand.save_title.empty() ? std::filesystem::path{} : nand.root / std::filesystem::path(nand.save_title.substr(1)).make_preferred() / "data";
}

bool finish_nand_commits(unsigned timeout_ms) { return commits().wait(std::chrono::milliseconds(timeout_ms)); }
bool settle_nand_commits(unsigned timeout_ms) { return commits().settle(std::chrono::milliseconds(timeout_ms)); }

void init_nand(std::string_view disc_id, std::string_view save_game_code) {
    // The title ID's low half is the game code's four characters, in hex.
    const auto title_code = [](std::string_view id) {
        std::string hex;
        for (size_t i = 0; i < 4 && i < id.size(); ++i) {
            char two[3];
            std::snprintf(two, sizeof two, "%02x", static_cast<unsigned char>(id[i]));
            hex += two;
        }
        return hex;
    };
    const std::string own = title_code(disc_id), code = title_code(save_game_code.empty() ? disc_id : save_game_code);
    nand.title = "/title/00010000/" + own;
    nand.save_title = "/title/00010000/" + code;
    nand.home = nand.title + "/data";
    nand.root = default_root();
    // A console has the title's data directory and /tmp before the game
    // runs (the system makes them); so does the host folder.
    if (!nand.root.empty()) {
        std::error_code ec;
        // A folder that can't be made (a read-only or full drive, no permission) is said now: the
        // game's first save would fail with no word of why.
        for (const std::filesystem::path& dir : {nand.root / "title" / "00010000" / code / "data", nand.root / "tmp"}) {
            std::filesystem::create_directories(dir, ec);
            if (ec)
                std::fprintf(stderr, "qilin_run: NAND: %s can't be made (%s): the game's saves can't be written there\n",
                             qilin::utf8_path(dir).c_str(), ec.message().c_str());
        }
        // Copies being written when a run ended (a crash, a power cut, a stop: OpenFile::stage)
        // are what the console's file system drops at its next start, changes never committed;
        // the files they were for are as they were. Removed here, before /tmp is looked at (one
        // there isn't a save left unmoved). No other copy of the game uses the folder.
        {
            std::vector<std::filesystem::path> stages;
            std::error_code walk;
            for (std::filesystem::recursive_directory_iterator it(nand.root, std::filesystem::directory_options::skip_permission_denied, walk), end;
                 !walk && it != end; it.increment(walk)) {
                std::error_code entry;
                if (it->path().filename().native().starts_with(std::filesystem::path(".qilin-nand-").native()) && it->is_regular_file(entry)) stages.push_back(it->path());
            }
            for (const std::filesystem::path& stage : stages) std::filesystem::remove(stage, walk);
            if (!stages.empty())
                std::fprintf(stderr, "qilin_run: NAND: %zu file%s being written when the last run ended dropped; the saves are as they were before\n",
                             stages.size(), stages.size() == 1 ? "" : "s");
        }
        // The console's file system empties /tmp at every start (IOS's FS; Dolphin's
        // FileSystem::Init likewise), so a game finds it empty. What a run cut short left there (a
        // save written in /tmp and not yet moved home, the backup manager's last step) stayed, and
        // the game's next NANDCreate of that name was refused (EXISTS). It goes, as on a console:
        // the save it was to replace is still home.
        // One case is kept aside, not deleted: a save whose home copy is gone (the game deletes
        // the old save before it moves the new one home, and the run ended between the two), the
        // only copy of the newest progress. It goes to tmp-left beside /tmp, named in the log.
        std::vector<std::filesystem::path> left;
        for (std::filesystem::directory_iterator it(nand.root / "tmp", ec), end; !ec && it != end; it.increment(ec)) left.push_back(it->path());
        const std::filesystem::path home_dir = nand.root / "title" / "00010000" / code / "data", aside = nand.root / "tmp-left";
        size_t kept = 0, stuck = 0;
        for (const std::filesystem::path& p : left) {
            std::error_code e;
            if (std::filesystem::is_regular_file(p, e) && std::filesystem::file_size(p, e) > 0 && !e &&
                !std::filesystem::exists(home_dir / p.filename(), e)) {
                std::filesystem::create_directories(aside, e);
                std::filesystem::path to = aside / p.filename();
                for (unsigned n = 1; std::filesystem::exists(to, e) && n < 1000; ++n) (to = aside / p.filename()) += "." + std::to_string(n);
                // The only copy of the newest progress is never deleted: one that can't be moved
                // aside (a scanner holding it, every name taken) stays in /tmp, said. Before, a
                // failed move fell through to the removal below, and a full set of names renamed
                // over an earlier kept save.
                if (!std::filesystem::exists(to, e) && !e) std::filesystem::rename(p, to, e);
                else if (!e) e = std::make_error_code(std::errc::file_exists);
                if (!e) {
                    ++kept;
                    std::fprintf(stderr, "qilin_run: NAND: /tmp/%s is a save that wasn't moved home (the run ended first), and home has none: "
                                         "kept as %s\n", qilin::utf8_path(p.filename()).c_str(), qilin::utf8_path(to).c_str());
                } else {
                    ++stuck;
                    std::fprintf(stderr, "qilin_run: NAND: /tmp/%s is a save that wasn't moved home, and home has none; it can't be "
                                         "kept aside (%s), so it is left in /tmp\n", qilin::utf8_path(p.filename()).c_str(), e.message().c_str());
                }
                continue;
            }
            std::filesystem::remove_all(p, e);
            if (e) ++stuck;
        }
        if (!left.empty())
            std::fprintf(stderr, "qilin_run: NAND: /tmp held %zu file%s left by a run cut short: %s, as a console does at its start%s\n",
                         left.size(), left.size() == 1 ? "" : "s", kept == 1 ? "emptied (one kept aside, above)" : kept ? "emptied (some kept aside, above)" : "emptied",
                         stuck ? " (some couldn't be removed: the game may find their names taken)" : "");
    }
}

}  // namespace qilin::rt

