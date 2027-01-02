// The save history (save_history.hpp), Wii Sports/Play's and Punch-Out!!'s
// (rp/src/save_history.cpp) for this runtime's NAND. Runtime code: no
// std::format.
#include "save_history.hpp"
#include "file_time.hpp"
#include "held_save.hpp"
#include "path.hpp"
#include "settings.hpp"
#include <utility>
#include <cstdint>
#include <algorithm>
#include <map>
#include <atomic>
#include <array>
#include <charconv>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <set>
#include <string_view>
#include <stdexcept>
#include <system_error>
#include <ctime>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#endif
#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

namespace qilin::rt {
namespace fs = std::filesystem;
namespace {
constexpr size_t kRestoreRequestBytes = 1024;

bool digits(std::string_view text) {
    return !text.empty() && std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

// Existing histories use a timestamp and sequence. Merged card histories may
// also have numbered collision suffixes.
bool backup_name(const fs::path& path, int64_t* saved_at = nullptr) {
    if (path.extension() != ".bak") return false;
    const std::string name = qilin::utf8_path(path.stem());
    if (name.size() < 27 || name[20] != '-') return false;
    const auto first = std::string_view(name).substr(0, 20);
    if (!digits(first) || !digits(std::string_view(name).substr(21, 6))) return false;
    int64_t ticks = 0;
    const auto result = std::from_chars(first.data(), first.data() + first.size(), ticks);
    if (result.ec != std::errc{}) return false;
    std::string_view suffix(name.data() + 27, name.size() - 27);
    while (suffix.starts_with('-')) {
        suffix.remove_prefix(1);
        const auto next = std::min(suffix.find('-'), suffix.size());
        if (!digits(suffix.substr(0, next))) return false;
        suffix.remove_prefix(next);
    }
    if (!suffix.empty()) return false;
    if (saved_at) *saved_at = ticks;
    return true;
}

bool is_backup_entry(const fs::directory_entry& entry) {
    std::error_code ec;
    return backup_name(entry.path()) && fs::is_regular_file(entry.symlink_status(ec));
}

std::string g_restore_failure;  // apply_save_restore's last, for the menu
// The newest five copies of each save, and the newest copy of each of the seven days before them that
// has one (Wii Fit's rule): the game saves after every song, so five alone were all from the last
// session, and a save that went wrong one day couldn't be taken back to the day before.
constexpr size_t kKeep = 5, kDays = 7;
constexpr const char* kSuffix = ".history";
std::FILE* open_file(const fs::path& p, const char* mode) {
#if defined(_WIN32)
    const std::wstring wide(mode, mode + std::char_traits<char>::length(mode));
    return _wfopen(p.c_str(), wide.c_str());
#else
    return std::fopen(p.c_str(), mode);
#endif
}
bool sync_file(std::FILE* f) {
    if (std::fflush(f) != 0) return false;
#if defined(_WIN32)
    return _commit(_fileno(f)) == 0;
#else
    return sync_descriptor(fileno(f));
#endif
}
// A rename on the disk before it returns (settings.hpp's move_data_file).
void rename_file(const fs::path& from, const fs::path& to, std::error_code& ec) {
    ec.clear();
    if (!move_data_file(from, to, true, &ec) && !ec) ec = std::make_error_code(std::errc::io_error);
}
// The system's error behind the last failure (keep_before_change_error): the callers tell a full
// disk from the rest by it.
thread_local std::error_code g_cause;
bool fail(std::string& error, const std::string& text, const std::error_code& ec = {}) {
    g_cause = ec;
    error = text + (ec ? ": " + ec.message() : ""); return false;
}
bool no_space(const std::error_code& ec) {
#if defined(EDQUOT)
    if (ec == std::error_code(EDQUOT, std::generic_category())) return true;
#endif
    return ec == std::errc::no_space_on_device;
}
std::error_code errno_code() { return errno ? std::error_code(errno, std::generic_category()) : std::error_code{}; }
bool relative_safe(const fs::path& path) {
    if (path.empty() || path.is_absolute() || path.has_root_name()) return false;
    for (const auto& part : path)
        if (part == "." || part == ".." || qilin::utf8_path(part).find_first_of("\\:") != std::string::npos) return false;
    return true;
}
// Reject symlinks in either the history or the destination, not just '..'. On the flash's side a
// link below the root is the player's own (a title's folder moved to another drive), and is
// followed (`links`): refusing it failed every save and delete there (ACCESS).
bool plain_path(const fs::path& root, const fs::path& relative, bool links = false) {
    if (!relative_safe(relative)) return false;
    std::error_code ec;
    fs::path at = root;
    // The root itself may be a link (a save folder moved elsewhere, or QILIN_NAND set to
    // one): it is the player's choice. Only what lies below it must not be.
    for (const auto& part : relative) {
        at /= part;
        ec.clear();
        const auto status = fs::symlink_status(at, ec);
        if (fs::is_symlink(status) && !links) return false;
        if (ec && ec != std::errc::no_such_file_or_directory) return false;
    }
    return true;
}
bool copy_flushed(const fs::path& from, const fs::path& to, std::string& error) {
    std::error_code ec;
    bool held = false;  // (another program's, for a moment: waited for)
    (void)qilin::saves::open_waiting(from, false, &held, [&] {
        fs::copy_file(from, to, fs::copy_options::none, ec);
        return !ec || no_space(ec) || ec == std::errc::file_exists;
    });
    if (held) qilin::saves::unread_saves().not_written(from);
    if (ec) return fail(error, "cannot copy save", ec);
    // The copy is this program's to flush, whatever the save's own permissions: a read-only save (or
    // backup) was copied read-only and couldn't be opened to flush, so it could be neither kept (nor
    // then deleted by the game) nor restored.
    fs::permissions(to, fs::perms::owner_write, fs::perm_options::add, ec);
    errno = 0;
    FILE* f = open_file(to, "r+b");
    if (!f) { const std::error_code why = errno_code(); fs::remove(to, ec); return fail(error, "cannot flush save copy", why); }
    bool ok = sync_file(f);
    ok = std::fclose(f) == 0 && ok;
    if (!ok) { const std::error_code why = errno_code(); fs::remove(to, ec); return fail(error, "save copy flush/close failed", why); }
    return true;
}
bool backup_paths(const fs::path& nand, const fs::path& backup, fs::path& relative, fs::path& target, std::string& error, bool require_file = true) {
    const fs::path history = nand.parent_path() / "save-backups";
    relative = backup.lexically_relative(history);
    if (!plain_path(history, relative) || !backup_name(backup)) return fail(error, "invalid backup path");
    std::string parent = qilin::utf8_path(relative.parent_path().filename());
    if (!parent.ends_with(kSuffix)) return fail(error, "invalid backup directory");
    parent.resize(parent.size() - std::char_traits<char>::length(kSuffix));
    const fs::path destination = relative.parent_path().parent_path() / qilin::native_path(parent);
    if (!plain_path(nand, destination, true)) return fail(error, "invalid save destination");
    target = nand / destination;
    std::error_code ec;
    if (require_file && !fs::is_regular_file(backup, ec)) return fail(error, "backup is missing", ec);
    return true;
}
struct RestorePreparation {
    std::string stage;
    bool had_save = false;
    bool has_expected = false;
    bool committed = false;
};

bool read_restore_backup(const fs::path& folder, const fs::path& request, fs::path& backup, std::string& error,
                         RestorePreparation* preparation = nullptr) {
    const bool applying = request.filename() == "restore-save.applying.txt";
    const size_t limit = kRestoreRequestBytes + (applying ? 96 : 0);
    std::string name;
    {
        std::ifstream input(request, std::ios::binary);
        if (!input) return fail(error, "cannot open the restore request");
        name.resize(limit + 1);
        input.read(name.data(), std::streamsize(name.size()));
        if (input.bad() || (!input && !input.eof())) return fail(error, "cannot read the restore request");
        name.resize(static_cast<size_t>(input.gcount()));
        if (name.size() > limit) return fail(error, "the restore request is too long");
    }
    if (name.starts_with("\xEF\xBB\xBF")) name.erase(0, 3);
    if (name.ends_with('\n')) name.pop_back();
    if (name.ends_with('\r')) name.pop_back();
    if (name.find('\0') != std::string::npos) return fail(error, "invalid restore request");
    if (const auto split = name.find('\n'); split != std::string::npos) {
        constexpr std::string_view prefix = "prepared ";
        std::string_view record(name.data() + split + 1, name.size() - split - 1);
        constexpr std::string_view commit_suffix = " committed", image_suffix = " image";
        const bool committed = record.ends_with(commit_suffix);
        const bool has_expected = committed || record.ends_with(image_suffix);
        if (has_expected) record.remove_suffix(committed ? commit_suffix.size() : image_suffix.size());
        if (!applying || !record.starts_with(prefix) || record.size() < prefix.size() + 3 ||
            record[record.size() - 2] != ' ' || (record.back() != '0' && record.back() != '1'))
            return fail(error, "invalid prepared restore request");
        const auto stage = record.substr(prefix.size(), record.size() - prefix.size() - 2);
        constexpr std::string_view stage_prefix = ".qilin-restore-";
        if (!stage.starts_with(stage_prefix)) return fail(error, "invalid prepared restore stage");
        const auto suffix = stage.substr(stage_prefix.size());
        const auto dash = suffix.find('-');
        if (dash == suffix.npos || !digits(suffix.substr(0, dash)) || !digits(suffix.substr(dash + 1)))
            return fail(error, "invalid prepared restore stage");
        if (preparation) *preparation = {std::string(stage), record.back() == '1', has_expected, committed};
        name.resize(split);
    }
    if (name.empty() || name.size() > kRestoreRequestBytes || name.find('\r') != std::string::npos)
        return fail(error, "invalid restore request");
    try {
        backup = folder / "save-backups" / qilin::native_path(name);
    } catch (const std::system_error& e) {
        return fail(error, "invalid UTF-8 in restore request", e.code());
    } catch (const std::runtime_error&) {
        return fail(error, "invalid UTF-8 in restore request");
    }
    return true;
}

// The local calendar day of a copy's time (microseconds since 1970), as the menu's list shows it.
int64_t local_day(int64_t ticks) {
    const auto seconds = static_cast<std::time_t>(ticks / 1000000);
    std::tm local{};
#if defined(_WIN32)
    const bool converted = localtime_s(&local, &seconds) == 0;
#else
    const bool converted = localtime_r(&seconds, &local) != nullptr;
#endif
    return converted ? int64_t{local.tm_year} * 400 + local.tm_yday : ticks / (int64_t{86400} * 1000000);
}

// `make_room`: the disk is full; the oldest copy goes too, while more than kKeep - 1 are kept.
bool prune(const fs::path& folder, const fs::path& dir, std::string& error, bool make_room = false) {
    std::error_code ec;
    // The copies past those kept (kKeep, kDays) go, as far as they can: the new copy is kept already,
    // and an old one that can't be removed (held open by another program, say) mustn't refuse the save
    // it was made for (and every later one); it is tried again at the next.
    std::vector<fs::path> backups;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (is_backup_entry(*it)) backups.push_back(it->path());
    std::sort(backups.begin(), backups.end());
    std::vector<bool> keep(backups.size());
    std::set<int64_t> days;  // those a copy is kept of
    size_t daily = 0;
    for (size_t k = 0; k < backups.size(); ++k) {  // newest first
        const size_t i = backups.size() - 1 - k;
        int64_t ticks = 0;
        backup_name(backups[i], &ticks);
        const bool new_day = days.insert(local_day(ticks)).second;
        keep[i] = k < kKeep || (new_day && daily < kDays);
        if (k >= kKeep && keep[i]) ++daily;
    }
    if (make_room || std::find(keep.begin(), keep.end(), false) != keep.end()) {
        // A save can rotate history between selection and the next startup.
        // Keep both requests while they wait to be consumed.
        fs::path selected[2];
        std::string ignored;
        const fs::path pending = folder / "restore-save.txt";
        const fs::path applying = folder / "restore-save.applying.txt";
        if (fs::is_regular_file(fs::symlink_status(pending, ec)))
            read_restore_backup(folder, pending, selected[0], ignored);
        if (fs::is_regular_file(fs::symlink_status(applying, ec)))
            read_restore_backup(folder, applying, selected[1], ignored);
        for (size_t i = 0; i < backups.size(); ++i) {
            if (backups[i] == selected[0] || backups[i] == selected[1]) continue;
            if (!keep[i]) {
                fs::remove(backups[i], ec);
            } else if (make_room && backups.size() - i >= kKeep) {  // (oldest first: one that would be kept)
                make_room = !fs::remove(backups[i], ec);
            }
        }
    }
    error.clear(); return true;
}
// Compare in chunks because Wii saves can be much larger than a card entry.
bool same_save(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    const auto size = fs::file_size(a, ec);
    if (ec || fs::file_size(b, ec) != size || ec) return false;
    std::ifstream left(a, std::ios::binary), right(b, std::ios::binary);
    if (!left || !right) return false;
    std::array<char, 16384> x, y;
    for (;;) {
        left.read(x.data(), x.size());
        right.read(y.data(), y.size());
        const auto count = left.gcount();
        if (left.bad() || right.bad() || right.gcount() != count ||
            !std::equal(x.begin(), x.begin() + count, y.begin())) return false;
        if (left.eof() || right.eof()) return left.eof() && right.eof();
        if (!left || !right) return false;
    }
}

// Rename without replacing a name reserved by another writer.
void rename_save_exclusively(const fs::path& from, const fs::path& to, std::error_code& ec) {
    ec.clear();
#if defined(_WIN32)
    for (int tries = 0;; ++tries) {
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH)) return;
        const DWORD error = GetLastError();
        if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS || GetFileAttributesW(to.c_str()) != INVALID_FILE_ATTRIBUTES) {
            ec = std::make_error_code(std::errc::file_exists);
            return;
        }
        if (tries == 100 || (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION)) {
            ec.assign(static_cast<int>(error), std::system_category());
            return;
        }
        Sleep(10);
    }
#else
    bool moved = false;
#if defined(__linux__) && defined(SYS_renameat2)
    constexpr unsigned rename_noreplace = 1;
    moved = syscall(SYS_renameat2, AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), rename_noreplace) == 0;
    if (!moved && errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP) {
        ec.assign(errno, std::generic_category());
        return;
    }
#elif defined(__APPLE__) && defined(RENAME_EXCL)
    moved = renamex_np(from.c_str(), to.c_str(), RENAME_EXCL) == 0;
    if (!moved && errno != EINVAL && errno != EOPNOTSUPP && errno != ENOTSUP) {
        ec.assign(errno, std::generic_category());
        return;
    }
#endif
    if (!moved && link(from.c_str(), to.c_str()) != 0) {
        // No hard links either (exFAT, FAT32: an SD card or a USB drive): a plain rename
        // where the name is free; the data folder's lock keeps other writers out.
        const int error = errno;
        if (error != EPERM && error != ENOTSUP && error != EOPNOTSUPP && error != EMLINK && error != ENOSYS) {
            ec.assign(error, std::generic_category());
            return;
        }
        struct stat st {};
        if (lstat(to.c_str(), &st) == 0) {
            ec.assign(EEXIST, std::generic_category());
            return;
        }
        if (errno != ENOENT) {
            ec.assign(errno, std::generic_category());
            return;
        }
        if (rename(from.c_str(), to.c_str()) != 0) {
            ec.assign(errno, std::generic_category());
            return;
        }
        moved = true;
    }
    if (!moved && unlink(from.c_str()) != 0) {
        ec.assign(errno, std::generic_category());
        return;
    }
    const int dir = open(to.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir >= 0) {
        (void)fsync(dir);
        close(dir);
    }
#endif
}

// Stage on the destination filesystem, in a private directory.
fs::path reserve_stage(const fs::path& parent, std::string_view kind, std::string& error) {
    static std::atomic<uint64_t> sequence{0};
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string prefix = ".qilin-" + std::string(kind) + "-" + std::to_string(static_cast<uint64_t>(ticks)) + "-";
    for (unsigned attempt = 0; attempt < 64; ++attempt) {
        const auto stage = parent /
            (prefix + std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)));
        std::error_code ec;
        if (fs::create_directory(stage, ec)) return stage;
        if (ec && ec != std::errc::file_exists) {
            fail(error, "cannot reserve save staging directory", ec);
            return {};
        }
    }
    fail(error, "cannot find an unused save staging directory");
    return {};
}

struct SaveStage {
    fs::path directory;
    ~SaveStage() {
        if (directory.empty()) return;
        std::error_code ec;
        if (!fs::is_directory(fs::symlink_status(directory, ec))) return;
        fs::remove(directory / "save", ec);
        fs::remove(directory / "before", ec);
        fs::remove(directory / "expected", ec);
        fs::remove(directory, ec);
    }
};

struct Snapshot {
    fs::path directory;
    fs::path created;
};

bool make_snapshot(const fs::path& nand, const fs::path& file, Snapshot& snapshot, std::string& error) {
    const fs::path relative = file.lexically_relative(nand);
    if (!plain_path(nand, relative, true)) return fail(error, "invalid save path");
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return fail(error, "save is not a regular file", ec);
    const fs::path history_root = nand.parent_path() / "save-backups";
    fs::path history_relative = relative;
    history_relative += kSuffix;
    if (!plain_path(history_root, history_relative)) return fail(error, "invalid history path");
    const fs::path dir = history_root / history_relative;
    fs::create_directories(dir, ec);
    if (ec) return fail(error, "cannot create save history", ec);
    // Named by the time, so that the names sort in the order the copies were made and pruning takes
    // the oldest. A clock set back (by hand, a flat CMOS battery) would name a new copy before the
    // ones kept, and the pruning below would take it at once: it is named after the newest instead.
    long long ticks = std::max<long long>(
        0, std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    fs::path latest;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!is_backup_entry(*it)) continue;
        if (latest.empty() || it->path().filename() > latest.filename()) latest = it->path();
        int64_t stamp = 0;
        if (backup_name(it->path(), &stamp) && stamp < std::numeric_limits<int64_t>::max())
            ticks = std::max(ticks, static_cast<long long>(stamp + 1));
    }
    if (ec) return fail(error, "cannot list the save's backups", ec);
    snapshot.directory = dir;
    if (!latest.empty() && same_save(file, latest)) {
        return true;
    }
    auto stage = reserve_stage(dir, "backup", error);
    if (stage.empty()) return false;
    const SaveStage staged{std::move(stage)};
    const auto temporary = staged.directory / "save";
    if (!copy_flushed(file, temporary, error)) {
        // A disk too full for one more copy, with the copies kept before taking their room: the copy
        // failed, and with it the save it was made for (a write isn't made without its copy). The
        // oldest goes first, and it is tried again.
        if (!no_space(g_cause)) return false;
        std::error_code ignored;
        std::string unsaid;
        fs::remove(temporary, ignored);  // (one cut short)
        prune(nand.parent_path(), dir, unsaid, true);
        if (!copy_flushed(file, temporary, error)) return false;
    }
    for (unsigned sequence = 0; sequence <= 999999; ++sequence) {
        char name[32];
        std::snprintf(name, sizeof name, "%020lld-%06u.bak", ticks, sequence);
        const auto destination = dir / name;
        rename_save_exclusively(temporary, destination, ec);
        if (!ec) {
            snapshot.created = destination;
            // When it was made, by the clock as it is: the name's time can be later (named after
            // the newest copy, above), and the list's label then reads this instead.
            std::error_code time_ec;
            fs::last_write_time(destination, fs::file_time_type::clock::now(), time_ec);
            return true;
        }
        if (ec != std::errc::file_exists) return fail(error, "cannot commit save backup", ec);
    }
    return fail(error, "no free backup name");
}
}  // namespace

bool backup_save(const fs::path& nand, const fs::path& file, std::string& error) {
    Snapshot snapshot;
    return make_snapshot(nand, file, snapshot, error) && prune(nand.parent_path(), snapshot.directory, error);
}

std::error_code keep_before_change_error() { return g_cause; }

bool keep_before_change(const fs::path& nand, const fs::path& path, std::string& error) {
    error.clear();
    g_cause.clear();
    std::error_code ec;
    std::vector<fs::path> files;
    const fs::file_status status = fs::status(path, ec);
    if (status.type() == fs::file_type::not_found) return true;  // a new file: nothing to keep
    if (fs::is_regular_file(status)) files.push_back(path);
    else if (fs::is_directory(status))
        for (fs::recursive_directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec)) files.push_back(it->path());
    if (ec) return fail(error, "cannot list what is to be kept", ec);
    for (const fs::path& file : files) {
        // /tmp is the game's own staging (a save written there, then moved into its folder): not a save yet.
        const fs::path relative = file.lexically_relative(nand);
        if (!relative.empty() && *relative.begin() == "tmp") continue;
        // An empty file (just created, NANDCreate) holds no save.
        if (std::error_code size_ec; fs::file_size(file, size_ec) == 0 && !size_ec) continue;
        if (!backup_save(nand, file, error)) return false;
    }
    return true;
}

std::vector<SaveBackup> save_backups(const fs::path& nand) {
    const fs::path folder = nand.parent_path();
    std::vector<SaveBackup> out;
    const fs::path root = folder / "save-backups";
    std::error_code ec;
    if (!fs::exists(root, ec)) return out;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (!is_backup_entry(*it)) continue;
        fs::path relative, target;
        std::string error;
        if (backup_paths(nand, it->path(), relative, target, error))
        {
            const std::string stamp = qilin::utf8_path(it->path().stem()).substr(0, 20);
            int64_t ticks = 0;
            const char* stamp_end = stamp.data() + stamp.size();
            const auto parsed = std::from_chars(stamp.data(), stamp_end, ticks);
            const char* label = "Unknown date";
            char formatted[64]{};
            // A copy named after a later one than the clock says now (made with the clock set
            // back: make_snapshot) is labelled by when it was written, not by a date to come.
            ticks = qilin::kept_at(it->path(), ticks);
            if (parsed.ec == std::errc{} && parsed.ptr == stamp_end && ticks >= 0 && std::in_range<std::time_t>(ticks / 1000000)) {
                const auto seconds = static_cast<std::time_t>(ticks / 1000000);
                std::tm calendar{};
#if defined(_WIN32)
                const bool converted = localtime_s(&calendar, &seconds) == 0;
#else
                const bool converted = localtime_r(&seconds, &calendar) != nullptr;
#endif
                if (converted && std::strftime(formatted, sizeof formatted, "%Y-%m-%d %H:%M:%S", &calendar) != 0)
                    label = formatted;
            }
            // A game's own save is in its title's data folder, title/00010000/<the game code in hex>/data.
            const std::u8string relative_save = target.lexically_relative(nand).generic_u8string();
            const std::u8string_view prefix = u8"title/00010000/", data = u8"/data/";
            const bool game_save = relative_save.starts_with(prefix) && relative_save.size() > prefix.size() + 8 + data.size() &&
                                   std::all_of(relative_save.begin() + prefix.size(), relative_save.begin() + prefix.size() + 8,
                                               [](char8_t ch) { return (ch >= u8'0' && ch <= u8'9') || (ch >= u8'a' && ch <= u8'f'); }) &&
                                   relative_save.compare(prefix.size() + 8, data.size(), data) == 0;
            const std::string kind = game_save ? "Game save: " : "Wii data: ";
            out.push_back({it->path(), kind + qilin::utf8_path(target.filename()) + " / " + label});
        }
    }
    std::sort(out.begin(), out.end(), [](const SaveBackup& a, const SaveBackup& b) {
        const auto a_name = a.file.filename();
        const auto b_name = b.file.filename();
        return a_name == b_name ? a.file > b.file : a_name > b_name;
    });
    // Separate choices that have the same local time, including unknown dates.
    struct Position {
        size_t total = 0;
        size_t newest_first = 0;
    };
    std::map<std::string, Position> labels;
    for (const auto& backup : out) ++labels[backup.label].total;
    for (auto& backup : out) {
        auto& position = labels.at(backup.label);
        if (position.total > 1) {
            backup.label += " (" + std::to_string(++position.newest_first) + " of " +
                            std::to_string(position.total) + ")";
        }
    }
    return out;
}

bool request_save_restore(const fs::path& nand, const fs::path& backup, std::string& error) {
    const fs::path folder = nand.parent_path();
    std::error_code inspection;
    const auto applying = fs::symlink_status(folder / "restore-save.applying.txt", inspection);
    if (applying.type() != fs::file_type::not_found) {
        if (inspection) return fail(error, "Cannot inspect the previous restore request", inspection);
        return fail(error, "Cancel the unfinished restore before choosing another backup.");
    }
    fs::path relative, target;
    if (!backup_paths(nand, backup, relative, target, error)) return false;
    const std::u8string line = relative.generic_u8string();
    if (line.size() >= kRestoreRequestBytes || line.find_first_of(u8"\r\n") != line.npos)
        return fail(error, "the backup path cannot fit on one restore request line");
    const std::string text = std::string(line.begin(), line.end()) + '\n';
    // On the disk before it is renamed in and the game restarts (as the settings and the saves are):
    // a power cut or a crash between could otherwise leave an empty request, set aside at the next
    // start as a failed one, and the chosen save never restored.
    std::error_code ec;
    if (!write_data_file_atomically(folder / "restore-save.txt", text, &ec))
        return fail(error, "cannot commit restore request", ec);
    error.clear(); return true;
}

namespace {
// Keep the operation's request separate from new menu selections. A restart
// first resumes a request it had already claimed.
bool claim_restore(const fs::path& folder, fs::path& request, std::string& error) {
    request = folder / "restore-save.applying.txt";
    std::error_code ec;
    auto status = fs::symlink_status(request, ec);
    if (status.type() != fs::file_type::not_found) {
        if (ec) return fail(error, "cannot inspect the active restore request", ec);
        if (!fs::is_regular_file(status)) return fail(error, "active restore request is not a regular file");
        return true;
    }
    const auto pending = folder / "restore-save.txt";
    status = fs::symlink_status(pending, ec);
    if (status.type() == fs::file_type::not_found) {
        request.clear();
        return true;
    }
    if (ec) return fail(error, "cannot inspect restore request", ec);
    if (!fs::is_regular_file(status)) return fail(error, "restore request is not a regular file");
    rename_save_exclusively(pending, request, ec);
    return !ec || fail(error, "cannot claim restore request", ec);
}

bool active_restore(const fs::path& folder, RestorePreparation& preparation, std::string& error) {
    fs::path backup;
    return read_restore_backup(folder, folder / "restore-save.applying.txt", backup, error, &preparation);
}

bool apply_request(const fs::path& nand, const fs::path& request, bool& restored, bool& retry, fs::path& stage, std::string& error) {
    const fs::path folder = nand.parent_path();
    std::error_code ec;
    fs::path backup, relative, target;
    RestorePreparation preparation;
    if (!read_restore_backup(folder, request, backup, error, &preparation)) return false;
    const bool resuming = !preparation.stage.empty();
    if (!backup_paths(nand, backup, relative, target, error, !resuming)) return false;

    const auto finish_request = [&] {
        restored = true;
        // Clear the superseded request before discarding the in-progress proof.
        const auto queued = folder / "restore-save.txt";
        const auto status = fs::symlink_status(queued, ec);
        if (status.type() != fs::file_type::not_found) {
            if (ec) return fail(error, "the save was restored, but the older request couldn't be inspected", ec);
            if (!fs::is_regular_file(status)) return fail(error, "the save was restored, but the older request isn't a regular file");
            fs::remove(queued, ec);
            if (ec) return fail(error, "the save was restored, but the older request couldn't be removed", ec);
        }
        fs::remove(request, ec);
        if (ec) return fail(error, "save restored but restore request cannot be removed", ec);
        const SaveStage cleanup{std::move(stage)};
        stage.clear();
        if (fs::is_directory(backup.parent_path(), ec)) prune(folder, backup.parent_path(), error);
        error.clear();
        return true;
    };

    if (!resuming && same_save(backup, target)) return finish_request();

    const auto write_record = [&](const fs::path& directory, std::string_view state) {
        const auto source = relative.generic_u8string();
        const std::string record = std::string(source.begin(), source.end()) + "\nprepared " +
                                   qilin::utf8_path(directory.filename()) +
                                   (preparation.had_save ? " 1 " : " 0 ") + std::string(state) + "\n";
        return write_data_file_atomically(request, record, &ec);
    };

    if (resuming) {
        const auto candidate = target.parent_path() / preparation.stage;
        if (!fs::is_directory(fs::symlink_status(candidate, ec)))
            return fail(error, "the prepared restore stage is missing or invalid", ec);
        stage = candidate;
    } else {
        fs::create_directories(target.parent_path(), ec);
        if (ec) return fail(error, "cannot create restore destination", ec);
        SaveStage cleanup{reserve_stage(target.parent_path(), "restore", error)};
        if (cleanup.directory.empty()) return false;
        if (!copy_flushed(backup, cleanup.directory / "save", error) ||
            !copy_flushed(cleanup.directory / "save", cleanup.directory / "expected", error)) return false;
        preparation.had_save = fs::exists(target, ec);
        if (ec) return fail(error, "cannot inspect the current save", ec);
        if (preparation.had_save && !copy_flushed(target, cleanup.directory / "before", error)) return false;
        preparation.has_expected = true;
        if (!write_record(cleanup.directory, "image")) return fail(error, "cannot prepare restore request", ec);
        stage.swap(cleanup.directory);
    }

    if (preparation.committed) return finish_request();

    const auto temporary = stage / "save";
    const auto expected = stage / "expected";
    const auto staged = fs::symlink_status(temporary, ec);
    const auto plain_file = [](const fs::path& file) {
        std::error_code status_error;
        return fs::is_regular_file(fs::symlink_status(file, status_error));
    };
    if (resuming && (staged.type() == fs::file_type::not_found || ec == std::errc::no_such_file_or_directory)) {
        const auto& proof = preparation.has_expected ? expected : backup;
        if (plain_file(proof) && plain_file(target) && same_save(proof, target)) return finish_request();
        return fail(error, "the staged save is missing and the live save doesn't match the restore");
    }
    if (!fs::is_regular_file(staged) || ec) return fail(error, "the prepared save is missing or invalid", ec);
    if (preparation.has_expected && (!plain_file(expected) || !same_save(expected, temporary)))
        return fail(error, "the staged save no longer matches the selected backup");

    const bool target_exists = fs::exists(target, ec);
    if (ec) return fail(error, "cannot inspect the current save", ec);
    if (preparation.had_save) {
        const auto before = stage / "before";
        if (!fs::is_regular_file(fs::symlink_status(before, ec)) || ec || !same_save(before, target))
            return fail(error, "the current save changed before the restore could commit");
    } else if (target_exists) {
        return fail(error, "a new save appeared before the restore could commit");
    }

    Snapshot snapshot;
    if (preparation.had_save && !make_snapshot(nand, target, snapshot, error))
        return false;
    rename_file(temporary, target, ec);
    if (ec) {
        const auto replacement_error = ec;
        if (!snapshot.created.empty()) fs::remove(snapshot.created, ec);
        retry = true;
        return fail(error, "cannot restore save", replacement_error);
    }
    // Keep proof of the rename if the request can't be removed. If recording
    // it fails too, recovery can still compare the live save with the copy.
    (void)write_record(stage, "committed");
    return finish_request();
}
// Clear interrupted stages left by this and older versions. Leave recent copies
// alone because a second process may still be writing one.
bool stage_name(const fs::path& directory, std::string_view prefix) {
    const std::string name = qilin::utf8_path(directory.filename());
    if (!name.starts_with(prefix)) return false;
    const auto suffix = std::string_view(name).substr(prefix.size());
    const auto split = suffix.find('-');
    return split != suffix.npos && digits(suffix.substr(0, split)) && digits(suffix.substr(split + 1));
}
void remove_cut_short_stages(const fs::path& root, bool backup_history, std::string_view active = {}) {
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(root, ec))) return;
    const std::string_view prefix = backup_history ? ".qilin-backup-" : ".qilin-restore-";
    const auto now = fs::file_time_type::clock::now();
    const auto old = [&](const fs::path& path) {
        std::error_code age_error;
        const auto written = fs::last_write_time(path, age_error);
        return !age_error && now - written > std::chrono::minutes(10);
    };
    std::vector<fs::path> leftovers, stages;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        const fs::path& path = it->path();
        std::error_code entry_ec;
        const auto status = it->symlink_status(entry_ec);
        if (entry_ec) continue;
        if (fs::is_directory(status) && (!backup_history || path.parent_path().extension() == ".history") &&
            stage_name(path, prefix)) {
            it.disable_recursion_pending();
            if (!old(path) || (!active.empty() && qilin::utf8_path(path.filename()) == active)) continue;
            for (const char* name : {"save", "before", "expected"}) {
                const auto file = path / name;
                if (fs::is_regular_file(fs::symlink_status(file, entry_ec)) && old(file)) leftovers.push_back(file);
            }
            stages.push_back(path);
        } else if (backup_history && fs::is_regular_file(status) && path.extension() == ".tmp" &&
                   backup_name(path.stem()) && old(path)) {
            leftovers.push_back(path);
        }
    }
    for (const fs::path& path : leftovers) fs::remove(path, ec);
    for (const fs::path& stage : stages) fs::remove(stage, ec);
}
// Publish the original request directly so an interruption cannot leave an empty failure record.
std::string quarantine_request(const fs::path& request) {
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(request, ec))) return {};
    for (unsigned version = 0; version < 10000; ++version) {
        const std::string name = version ? "restore-save.failed." + std::to_string(version) + ".txt"
                                         : "restore-save.failed.txt";
        rename_save_exclusively(request, request.parent_path() / name, ec);
        if (!ec) return name;
        if (ec != std::errc::file_exists) break;
    }
    return {};
}

}  // namespace

bool save_restore_pending(const fs::path& folder) {
    std::error_code ec;
    return fs::is_regular_file(fs::symlink_status(folder / "restore-save.txt", ec)) ||
           fs::is_regular_file(fs::symlink_status(folder / "restore-save.applying.txt", ec));
}

bool cancel_save_restore(const fs::path& nand, std::string& error) {
    // The requests are beside the flash's folder; a prepared restore's stage
    // is in the save's own folder, under the flash's folder as it is named
    // (QILIN_NAND can name one that isn't "nand": the stage was left behind).
    const fs::path folder = nand.parent_path();
    std::error_code ec;
    for (const char* filename : {"restore-save.txt", "restore-save.applying.txt"}) {
        const auto request = folder / filename;
        const auto status = fs::symlink_status(request, ec);
        if (status.type() == fs::file_type::not_found) continue;
        if (ec) return fail(error, "Cannot inspect the restore request", ec);
        if (!fs::is_regular_file(status)) return fail(error, "The restore request is not a regular file.");
        fs::path stage;
        if (request.filename() == "restore-save.applying.txt") {
            fs::path backup, relative, target;
            RestorePreparation preparation;
            std::string inspection;
            if (read_restore_backup(folder, request, backup, inspection, &preparation) && !preparation.stage.empty() &&
                backup_paths(nand, backup, relative, target, inspection, false))
                stage = target.parent_path() / preparation.stage;
        }
        fs::remove(request, ec);
        if (ec) return fail(error, "Cannot cancel the restore request", ec);
        const SaveStage cleanup{std::move(stage)};
    }
    error.clear();
    return true;
}

bool apply_save_restore(const fs::path& nand, std::string& error) {
    const fs::path folder = nand.parent_path();
    RestorePreparation preparation;
    std::string inspection;
    std::error_code request_error;
    const auto active = fs::symlink_status(folder / "restore-save.applying.txt", request_error);
    const bool can_clean = active.type() == fs::file_type::not_found ||
                           active_restore(folder, preparation, inspection);
    remove_cut_short_stages(folder / "save-backups", true);
    if (can_clean) remove_cut_short_stages(nand, false, preparation.stage);
    fs::path request, stage;
    bool restored = false, retry = false;
    if (claim_restore(folder, request, error)) {
        if (request.empty() || apply_request(nand, request, restored, retry, stage, error)) {
            error.clear();
            g_restore_failure.clear();
            return true;
        }
        if (!restored && !retry) {
            const auto saved = quarantine_request(request);
            if (!saved.empty()) {
                const SaveStage cleanup{std::move(stage)};
                error += " (the request was set aside as " + saved + ")";
            }
        }
    }
    g_restore_failure = restored ? std::string{} : error;
    return false;
}

const std::string& last_restore_failure() { return g_restore_failure; }
namespace {
constexpr const char* kBannerFile = "banner.bin";
fs::path import_folder(const fs::path& nand) { return nand.parent_path() / "save-import"; }
bool is_save(const fs::path& file) {
    std::error_code ec;
    return fs::is_regular_file(file, ec) && fs::file_size(file, ec) == kSaveBytes && !ec;
}
// Every save in `from`: in it, in its data folder, or deeper (a whole flash's folders).
std::vector<fs::path> saves_in(const fs::path& from) {
    for (const fs::path& at : {from / kSaveFile, from / "data" / kSaveFile})
        if (is_save(at)) return {at};
    std::vector<fs::path> out;
    std::error_code ec;
    size_t looked = 0;
    for (fs::recursive_directory_iterator it(from, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end && ++looked < 50'000; it.increment(ec)) {
        if (it.depth() >= 7) it.disable_recursion_pending();
        if (it->path().filename() == fs::path(kSaveFile) && is_save(it->path())) out.push_back(it->path());
    }
    return out;
}
}  // namespace

bool copy_save_out(const fs::path& home, const fs::path& to, fs::path& made, std::string& error) {
    if (home.empty() || !is_save(home / kSaveFile)) return fail(error, "there is no save yet");
    std::error_code ec;
    if (!fs::is_directory(to, ec)) return fail(error, "that folder isn't there", ec);
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    const bool known = localtime_s(&local, &now) == 0;
#else
    const bool known = localtime_r(&now, &local) != nullptr;
#endif
    char day[32] = "";
    if (known) std::strftime(day, sizeof day, " %Y-%m-%d", &local);
    made.clear();
    for (unsigned n = 1; n <= 999 && made.empty(); ++n) {
        const fs::path folder = to / (std::string("Beat the Beat save") + day + (n > 1 ? " (" + std::to_string(n) + ")" : std::string()));
        if (fs::create_directory(folder, ec)) made = folder;
        else if (ec) return fail(error, "no folder can be made there", ec);
    }
    if (made.empty()) return fail(error, "no folder can be made there");
    bool ok = copy_flushed(home / kSaveFile, made / kSaveFile, error);
    if (ok && fs::is_regular_file(home / kBannerFile, ec)) ok = copy_flushed(home / kBannerFile, made / kBannerFile, error);
    if (!ok) fs::remove_all(made, ec), made.clear();  // (its own new folder)
    return ok;
}

bool request_save_import(const fs::path& nand, const fs::path& home, const fs::path& from, std::string& error) {
    if (nand.empty() || home.empty()) return fail(error, "there is no folder for the saves");
    const std::vector<fs::path> found = saves_in(from);
    if (found.empty()) return fail(error, std::string("no save of this game is in that folder (a file ") + kSaveFile + ")");
    if (found.size() > 1) return fail(error, "more than one save is in that folder: choose the folder of the one to take");
    std::error_code ec;
    const fs::path banner = found[0].parent_path() / kBannerFile;
    const bool has_banner = fs::is_regular_file(banner, ec) && fs::file_size(banner, ec) > 0 && !ec;
    // (A save without its banner isn't whole to a Wii, nor to the game, which would begin a new one over it.)
    if (!has_banner && !fs::is_regular_file(home / kBannerFile, ec))
        return fail(error, "the save there has no banner.bin beside it, and this game has none yet: play until the game has saved once, then bring the save in");
    const fs::path into = import_folder(nand);
    fs::remove_all(into, ec);  // (one asked for before)
    fs::create_directories(into, ec);
    if (ec) return fail(error, "the save can't be kept for the next start", ec);
    // (The save last: with it there, the rest is.)
    if ((has_banner && !copy_flushed(banner, into / kBannerFile, error)) || !copy_flushed(found[0], into / kSaveFile, error)) {
        std::error_code ignored;
        fs::remove_all(into, ignored);
        return false;
    }
    error.clear();
    return true;
}

bool save_import_pending(const fs::path& nand) { return !nand.empty() && is_save(import_folder(nand) / kSaveFile); }
void cancel_save_import(const fs::path& nand) {
    std::error_code ec;
    if (!nand.empty()) fs::remove_all(import_folder(nand), ec);
}

bool apply_save_import(const fs::path& nand, const fs::path& home, std::string& error) {
    if (!save_import_pending(nand) || home.empty()) {
        cancel_save_import(nand);  // (one cut short as it was asked for)
        return true;
    }
    const fs::path from = import_folder(nand);
    std::error_code ec;
    fs::create_directories(home, ec);
    if (fs::exists(home / kSaveFile, ec) && !keep_before_change(nand, home / kSaveFile, error)) return false;
    // Each written beside its place and moved there whole, the banner first.
    for (const char* name : {kBannerFile, kSaveFile}) {
        if (!fs::is_regular_file(from / name, ec)) continue;
        if (name == kBannerFile && fs::exists(home / name, ec)) continue;
        const fs::path stage = reserve_stage(home, "import", error);
        if (stage.empty()) return false;
        const SaveStage staged{stage};
        if (!copy_flushed(from / name, stage / "save", error)) return false;
        rename_file(stage / "save", home / name, ec);
        if (ec) return fail(error, "the save can't be put in place", ec);
    }
    cancel_save_import(nand);
    error.clear();
    return true;
}
}  // namespace qilin::rt
