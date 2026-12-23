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
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include "coherence.hpp"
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
    bool written = false;        // written to since it was opened (synced at the close)
    bool failed = false;         // a write failed: the file isn't what the game wrote (an error at the close too)
};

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

struct Nand {
    std::string home;  // the title's data directory, as the game sees it
    std::filesystem::path root;
    // The game's title folder ("/title/00010000/534f4d45") and the one on the
    // host that holds it ("/title/00010000/534f4d50"): the same unless the
    // save is shared with another region's release.
    std::string title, save_title;
} nand;

std::filesystem::path default_root() {
    if (std::filesystem::path p = env_path("QILIN_NAND"); !p.empty()) return p;  // (wide on Windows: any folder name)
    const std::filesystem::path dir = game_data_dir();
    return dir.empty() ? dir : dir / "nand";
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
std::filesystem::path host_path(const Context& c, const std::string& path) {
    if (nand.root.empty()) no_root(c);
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
    std::error_code ec;
    const std::filesystem::space_info room = std::filesystem::space(nand.root, ec);
    poke32(c.r[5], !ec && room.available / kBlockBytes < c.r[3] ? kSystemFull : 0);
    c.r[3] = static_cast<uint32_t>(kOk);
}

// NANDGetStatus(path, NANDStatus*): owner ID (u32), group ID (u16),
// attribute and permission (bytes). The game's one caller asks only whether
// its save exists (the result) and reads none of the fields. The host
// folder doesn't keep owners or groups (0 here); the permission is owner
// read/write, as the game creates its files.
constexpr uint8_t kPermOwnerReadWrite = 0x30;
QILIN_NATIVE(NANDGetStatus) {
    const std::filesystem::path p = host_path(c, guest_string(c, c.r[3]));
    const Kind kind = p.empty() ? Kind::missing : kind_of(p);
    if (p.empty()) {
        c.r[3] = static_cast<uint32_t>(kInvalid);
    } else if (kind == Kind::error) {
        c.r[3] = static_cast<uint32_t>(kUnknown);
    } else if (kind != Kind::missing) {
        const uint32_t st = c.r[4];
        out_range(c, st, 8, "NANDGetStatus's status");
        poke32(st, 0);
        poke16(st + 4, 0);
        poke8(st + 6, 0);
        poke8(st + 7, kPermOwnerReadWrite);
        c.r[3] = static_cast<uint32_t>(kOk);
    } else {
        c.r[3] = static_cast<uint32_t>(kNoExists);
    }
}

// NANDCreate(path, permission, attribute): a new empty file; EXISTS if it's
// there already. Permissions and attributes aren't kept by the host folder.
QILIN_NATIVE(NANDCreate) {
    const std::filesystem::path p = host_path(c, guest_string(c, c.r[3]));
    std::error_code ec;
    if (p.empty()) {
        c.r[3] = static_cast<uint32_t>(kInvalid);
        return;
    }
    if (const Kind kind = kind_of(p); kind != Kind::missing) {
        c.r[3] = static_cast<uint32_t>(kind == Kind::error ? kUnknown : kExists);
        return;
    }
    std::filesystem::create_directories(p.parent_path(), ec);  // the title's directory exists on a console
    if (ec) {
        c.r[3] = static_cast<uint32_t>(host_error(ec));
        return;
    }
#if defined(_WIN32)
    std::FILE* file = _wfopen(p.c_str(), L"wbx");
#else
    std::FILE* file = std::fopen(p.c_str(), "wbx");
#endif
    if (!file) c.r[3] = static_cast<uint32_t>(errno == EEXIST ? kExists : errno == ENOSPC ? kMaxBlocks : kAccess);
    else c.r[3] = static_cast<uint32_t>(std::fclose(file) == 0 ? kOk : kAccess);
}

int32_t open_at(const std::filesystem::path& p, uint32_t fi, uint32_t mode);

// NANDOpen(path, fileInfo, mode): 1 read, 2 write, 3 both. Writing keeps the
// contents, as NAND does.
QILIN_NATIVE(NANDOpen) {
    c.r[3] = static_cast<uint32_t>(open_at(host_path(c, guest_string(c, c.r[3])), c.r[4], c.r[5]));
}

// The file a call names. One the runtime hasn't open (never opened, closed
// already, or an open that failed) stops: on a console the call goes to IOS
// with whatever descriptor the stale NANDFileInfo still holds (one now
// closed, or another file's), and what IOS answers to that isn't pinned
// down; the game only uses file infos its own opens filled.
OpenFile& open_file(const Context& c) {
    const auto it = g_open.find(c.r[3]);
    if (it == g_open.end()) {
        std::fprintf(stderr, "qilin_run: NAND: file info %08X isn't open\n", c.r[3]);
        throw Stop{Stop::Unsupported, c.lr - 4, c.r[3]};
    }
    return it->second;
}

// NANDRead / NANDWrite(fileInfo, buffer, length): the bytes moved, or an error.
QILIN_NATIVE(NANDRead) {
    OpenFile* const f = &open_file(c);
    if (!(f->mode & kModeRead)) {
        c.r[3] = static_cast<uint32_t>(kAccess);
        return;
    }
    if (c.r[5] == 0) {
        c.r[3] = 0;
        return;
    }
    require_guest_range(c.r[4], c.r[5], c.lr - 4, "NANDRead's buffer");
    if ((f->mode & kModeWrite) && !position_for_read(f->stream)) {
        c.r[3] = static_cast<uint32_t>(kUnknown);
        return;
    }
    const int32_t result = nand_read(f->stream, reinterpret_cast<char*>(g_mem + c.r[4]), c.r[5]);
    // A hard failure may have changed part of the buffer without reporting
    // its size. Invalidate conservatively then; EOF reports an exact count.
    note_guest_write(c.r[4], result < 0 ? c.r[5] : static_cast<uint32_t>(result));
    c.r[3] = static_cast<uint32_t>(result);
}
QILIN_NATIVE(NANDWrite) {
    OpenFile* const f = &open_file(c);
    if (!(f->mode & kModeWrite)) {
        c.r[3] = static_cast<uint32_t>(kAccess);
        return;
    }
    if (c.r[5] == 0) {
        c.r[3] = 0;
        return;
    }
    require_guest_range(c.r[4], c.r[5], c.lr - 4, "NANDWrite's buffer");
    // The file as it was goes to the save history first (save_history.hpp), once for each opening;
    // a file that can't be kept isn't written.
    if (!f->written) {
        std::string error;
        if (!keep_before_change(nand.root, f->path, error)) {
            std::fprintf(stderr, "qilin_run: saves: %s: %s isn't written\n", error.c_str(), qilin::utf8_path(f->path).c_str());
            c.r[3] = static_cast<uint32_t>(kAccess);
            return;
        }
    }
    f->stream.clear();
    // A write after a read needs the file positioned between them (the C
    // library's rule, which a file stream's buffer keeps): put where the read
    // left it, or the write may land elsewhere (Punch-Out's fix).
    f->stream.seekp(f->stream.tellg());
    errno = 0;
    f->stream.write(reinterpret_cast<const char*>(g_mem + c.r[4]), c.r[5]);
    f->stream.flush();  // (a full disk shows here, not at the close, and is said as one)
    const bool full = !f->stream && (errno == ENOSPC || errno == EFBIG);
    f->written = true;
    // A failure stays with the file (Punch-Out's): the stream is cleared for the next call, and a
    // write after a failed one could otherwise leave a file with a hole that closes as saved.
    if (!f->stream) f->failed = true;
    c.r[3] = f->stream ? c.r[5] : static_cast<uint32_t>(full ? kMaxBlocks : kUnknown);
}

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
QILIN_NATIVE(NANDSeek) {
    OpenFile* const f = &open_file(c);
    const auto offset = static_cast<int32_t>(c.r[4]);
    const uint32_t whence = c.r[5];
    if (whence > 2) {
        c.r[3] = static_cast<uint32_t>(kInvalid);
        return;
    }
    // A position outside the file: host streams allow one past the end, the
    // console's file system doesn't. IOS's ISFS_Seek refuses it and keeps
    // the position (Dolphin's HostFileSystem::SeekFile, "differs from
    // POSIX"), and the SDK passes that on as INVALID; so does this (it
    // stopped the game before, when the answer wasn't pinned down).
    const auto bounds = file_bounds(f->stream);
    if (!bounds) {
        c.r[3] = static_cast<uint32_t>(kInvalid);
        return;
    }
    const int64_t base = whence == 0 ? 0 : whence == 1 ? bounds->position : bounds->length;
    if (base > int64_t{std::numeric_limits<int32_t>::max()} - offset || base + offset < 0 || base + offset > bounds->length) {
        std::fprintf(stderr, "qilin_run: NAND: a seek to %lld in a file of %lld bytes: refused, as the console does\n",
                     static_cast<long long>(base) + offset, static_cast<long long>(bounds->length));
        c.r[3] = static_cast<uint32_t>(kInvalid);
        return;
    }
    const int64_t target = base + offset;
    if (!f->stream.seekg(target)) {
        f->stream.clear();
        f->stream.seekg(bounds->position);
        c.r[3] = static_cast<uint32_t>(kInvalid);
        return;
    }
    c.r[3] = static_cast<uint32_t>(target);
}
// NANDGetLength(fileInfo, u32* length)
QILIN_NATIVE(NANDGetLength) {
    OpenFile* const f = &open_file(c);
    out_range(c, c.r[4], 4, "NANDGetLength's length");
    const auto bounds = file_bounds(f->stream);
    if (!bounds || uint64_t(bounds->length) > std::numeric_limits<uint32_t>::max()) {
        c.r[3] = static_cast<uint32_t>(kAccess);
        return;
    }
    poke32(c.r[4], static_cast<uint32_t>(bounds->length));
    c.r[3] = static_cast<uint32_t>(kOk);
}
QILIN_NATIVE(NANDClose) {
    OpenFile* const f = &open_file(c);
    f->stream.flush();
    bool ok = static_cast<bool>(f->stream) && !f->failed;
    f->stream.close();
    ok = !f->stream.fail() && ok;
    // A save written in place is on the disk before the game is told it's
    // closed, as the console's flash has it (Punch-Out's): a power cut or a
    // crash of the PC just after "saved" doesn't take it. A file only read is
    // closed as before.
    if (ok && f->written) ok = sync_path(f->path);
    g_open.erase(c.r[3]);
    c.r[3] = static_cast<uint32_t>(ok ? kOk : kUnknown);
}

// NANDMove(path, directory): the file goes into the directory, keeping its
// name (a safe save's last step, from /tmp). EXISTS if the destination is
// there already, as on the console: a game deletes the old save first.
QILIN_NATIVE(NANDMove) {
    const std::string from_path = guest_string(c, c.r[3]);
    const std::filesystem::path from = host_path(c, from_path), dir = host_path(c, guest_string(c, c.r[4]));
    std::error_code ec;
    if (from.empty() || dir.empty()) {
        c.r[3] = static_cast<uint32_t>(kInvalid);
        return;
    }
    const Kind from_kind = kind_of(from), dir_kind = kind_of(dir);
    if (from_kind == Kind::error || dir_kind == Kind::error) {
        c.r[3] = static_cast<uint32_t>(kUnknown);
        return;
    }
    if (from_kind == Kind::missing || dir_kind != Kind::dir) {
        c.r[3] = static_cast<uint32_t>(kNoExists);
        return;
    }
    if (holds_open_file(from)) {
        c.r[3] = static_cast<uint32_t>(kOpenFd);
        return;
    }
    const std::filesystem::path to = dir / from.filename();
    if (const Kind to_kind = kind_of(to); to_kind != Kind::missing) {
        c.r[3] = static_cast<uint32_t>(to_kind == Kind::error ? kUnknown : kExists);
        return;
    }
    // On the disk before the game hears it: the move is the save's last step
    // (the file was synced at its close), and a power cut just after it
    // could otherwise leave the save in /tmp, where the next start doesn't look.
    c.r[3] = static_cast<uint32_t>(move_data_file(from, to, false, &ec) ? kOk : host_error(ec));
}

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

// ---- asynchronous requests ----
// The request is accepted at once (NAND_RESULT_OK) and its result comes
// through callback(result, block) as an interrupt, after the call returns,
// as on the console. The work itself is done here at once.
void complete(uint32_t callback, int32_t result, uint32_t block) {
    post_interrupt([callback, result, block](Context& ctx) {
        ctx.r[3] = static_cast<uint32_t>(result);
        ctx.r[4] = block;
        call_guest(ctx, callback);
    }, kIoLatency);
}

// Opens `path` for `fi` (the work of NANDOpen); the NAND result.
int32_t open_at(const std::filesystem::path& p, uint32_t fi, uint32_t mode) {
    if (p.empty() || !fi || mode == 0 || mode > 3) return kInvalid;
    if (g_open.contains(fi)) return kInvalid;  // a file info opened twice
    if (const Kind kind = kind_of(p); kind != Kind::file) return kind == Kind::missing ? kNoExists : kind == Kind::error ? kUnknown : kInvalid;
    if (g_open.size() >= kOpenLimit) return kMaxFd;
    OpenFile& f = g_open[fi];
    std::ios::openmode m = std::ios::binary;
    if (mode & kModeRead) m |= std::ios::in;
    if (mode & kModeWrite) m |= std::ios::out | std::ios::in;
    f.stream.open(p, m);
    f.mode = mode;
    f.path = p;
    if (!f.stream) {
        g_open.erase(fi);
        return kAccess;
    }
    return kOk;
}

// NANDPrivateSafeOpenAsync(path, fileInfo, mode, buffer, bufferSize,
// callback, block). "Private": a path outside the title's directory (the
// system's shared files, the Mii database among them; the host folder has
// them only if the owner copied in their own). A safe open for reading is a
// plain open; for writing the SDK works on a copy in /tmp and commits it at
// close, which isn't modelled yet.
QILIN_NATIVE(NANDPrivateSafeOpenAsync) {
    const uint32_t mode = c.r[5];
    if (mode & kModeWrite) {
        std::fprintf(stderr, "qilin_run: NAND: a safe open for writing isn't modelled yet\n");
        throw Stop{Stop::Unsupported, c.lr - 4, mode};
    }
    const std::filesystem::path p = host_path(c, guest_string(c, c.r[3]));
    complete(c.r[8], open_at(p, c.r[4], mode), c.r[9]);
    c.r[3] = static_cast<uint32_t>(kOk);
}

// The other asynchronous requests: the synchronous call's work and result
// (arguments first, then callback and block), through the callback. The
// Mii library (RFL) reads its database this way.
template <void (*Sync)(Context&)>
void async_of(Context& c, unsigned callback_reg) {
    const uint32_t callback = c.r[callback_reg], block = c.r[callback_reg + 1];
    Sync(c);
    complete(callback, static_cast<int32_t>(c.r[3]), block);
    c.r[3] = static_cast<uint32_t>(kOk);
}
QILIN_NATIVE(NANDReadAsync) { async_of<qilin_native_NANDRead>(c, 6); }            // (info, buffer, length, cb, block)
QILIN_NATIVE(NANDSeekAsync) { async_of<qilin_native_NANDSeek>(c, 6); }            // (info, offset, whence, cb, block)
QILIN_NATIVE(NANDGetLengthAsync) { async_of<qilin_native_NANDGetLength>(c, 5); }  // (info, u32* length, cb, block)
// A safe close commits a copy written in /tmp; files are only safe-opened for
// reading here (NANDPrivateSafeOpenAsync), so it's a close.
QILIN_NATIVE(NANDSafeCloseAsync) { async_of<qilin_native_NANDClose>(c, 4); }  // (info, cb, block)
// "Private" versions take any path in the flash, not only the title's.
QILIN_NATIVE(NANDPrivateOpen) { qilin_native_NANDOpen(c); }
QILIN_NATIVE(NANDPrivateCreateAsync) { async_of<qilin_native_NANDCreate>(c, 6); }  // (path, perm, attr, cb, block)
// NANDDelete(path): a file, or a directory with what's in it; NOEXISTS if
// it isn't there.
QILIN_NATIVE(NANDDelete) {
    const std::filesystem::path p = host_path(c, guest_string(c, c.r[3]));
    std::error_code ec;
    const Kind kind = p.empty() ? Kind::missing : kind_of(p);
    if (p.empty() || p == nand.root) c.r[3] = static_cast<uint32_t>(kInvalid);
    else if (kind == Kind::error) c.r[3] = static_cast<uint32_t>(kUnknown);
    else if (kind == Kind::missing) c.r[3] = static_cast<uint32_t>(kNoExists);
    else if (holds_open_file(p)) c.r[3] = static_cast<uint32_t>(kOpenFd);
    else if (std::string error; !keep_before_change(nand.root, p, error)) {
        // What is deleted goes to the save history first; what can't be kept isn't deleted.
        std::fprintf(stderr, "qilin_run: saves: %s: %s isn't deleted\n", error.c_str(), qilin::utf8_path(p).c_str());
        c.r[3] = static_cast<uint32_t>(kAccess);
    } else {
        std::filesystem::remove_all(p, ec);
        c.r[3] = static_cast<uint32_t>(ec ? host_error(ec) : kOk);
    }
}

// NANDGetType(path, u8* type): file 1, directory 2; NOEXISTS if neither.
QILIN_NATIVE(NANDGetType) {
    const std::filesystem::path p = host_path(c, guest_string(c, c.r[3]));
    const Kind kind = p.empty() ? Kind::missing : kind_of(p);
    if (kind == Kind::dir || kind == Kind::file) out_range(c, c.r[4], 1, "NANDGetType's type");
    if (p.empty()) c.r[3] = static_cast<uint32_t>(kInvalid);
    else if (kind == Kind::dir) poke8(c.r[4], kTypeDir), c.r[3] = kOk;
    else if (kind == Kind::file) poke8(c.r[4], kTypeFile), c.r[3] = kOk;
    else c.r[3] = static_cast<uint32_t>(kind == Kind::error ? kUnknown : kNoExists);
}

}  // namespace

const std::filesystem::path& nand_root() { return nand.root; }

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

