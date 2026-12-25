// `qilin extract` (extract.hpp). Developer tool code: std::format is fine here.
#include "extract.hpp"
#include "path.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <format>
#include <functional>
#include <mutex>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "compressed_disc.hpp"
#include "disc_assets.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace qilin {

namespace fs = std::filesystem;

namespace {

using compressed::Result;

constexpr uint32_t kBootSize = 0x440, kBi2Offset = 0x440, kBi2Size = 0x2000, kApploaderOffset = 0x2440;
constexpr uint32_t kDolHeaderSize = 0x100;
constexpr uint32_t kMaxSystemFile = 64u << 20;  // more than any apploader, DOL or FST the console can load
constexpr size_t kMaxPathBytes = 4096;           // one file's path on the disc; more is a damaged table
constexpr size_t kMaxPathsBytes = 64u << 20;     // all of them together (directories in directories, long names)
constexpr size_t kPiece = 4u << 20;             // what a file is copied in

uint32_t be32(const uint8_t* p) { return uint32_t{p[0]} << 24 | uint32_t{p[1]} << 16 | uint32_t{p[2]} << 8 | uint32_t{p[3]}; }

std::string shown(const fs::path& p) {
    const std::u8string text = p.u8string();
    return {text.begin(), text.end()};
}

std::unexpected<std::string> fail(std::string message) { return std::unexpected(std::move(message)); }

// std::fopen through the UTF-16 name on Windows (a narrow name is read in the
// ANSI code page there): the tool's own, so the file is the same in every
// project whatever its runtime offers.
std::FILE* open_file(const fs::path& path, const char* mode) {
#if defined(_WIN32)
    const std::wstring wide_mode(mode, mode + std::strlen(mode));
    return _wfopen(path.c_str(), wide_mode.c_str());
#else
    return std::fopen(path.c_str(), mode);
#endif
}

// The image file, read at any offset from any thread. Positioned reads (pread, or ReadFile at an
// offset): one FILE* behind a lock made the extraction's workers wait on each other's seek and
// read, so the disc was read one piece at a time whatever the number of threads.
class ImageFile {
public:
    explicit ImageFile(const fs::path& path) {
#if defined(_WIN32)
        file_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_ == INVALID_HANDLE_VALUE) {
            error_ = std::system_category().message(static_cast<int>(GetLastError()));
            while (!error_.empty() && (error_.back() == '.' || error_.back() == ' ' || error_.back() == '\n' || error_.back() == '\r'))
                error_.pop_back();  // (Windows ends its texts with a full stop; the message adds its own)
            return;
        }
        LARGE_INTEGER size{};
        if (GetFileSizeEx(file_, &size) && size.QuadPart > 0) size_ = static_cast<uint64_t>(size.QuadPart);
#else
        fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd_ < 0) {
            error_ = std::strerror(errno);
            return;
        }
        struct stat st{};
        if (::fstat(fd_, &st) == 0 && st.st_size > 0) size_ = static_cast<uint64_t>(st.st_size);
#endif
    }
    ~ImageFile() {
#if defined(_WIN32)
        if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
#else
        if (fd_ >= 0) ::close(fd_);
#endif
    }
    ImageFile(const ImageFile&) = delete;
    ImageFile& operator=(const ImageFile&) = delete;
#if defined(_WIN32)
    bool is_open() const { return file_ != INVALID_HANDLE_VALUE; }
#else
    bool is_open() const { return fd_ >= 0; }
#endif
    const std::string& error() const { return error_; }  // why it didn't open
    uint64_t size() const { return size_; }
    bool read(uint64_t offset, std::span<uint8_t> out) const {
        if (!is_open() || offset > size_ || out.size() > size_ - offset) return false;
        while (!out.empty()) {
#if defined(_WIN32)
            const DWORD want = static_cast<DWORD>(std::min<size_t>(out.size(), 1u << 30));
            OVERLAPPED at{};
            at.Offset = static_cast<DWORD>(offset);
            at.OffsetHigh = static_cast<DWORD>(offset >> 32);
            DWORD got = 0;
            if (!ReadFile(file_, out.data(), want, &got, &at) || got == 0) return false;
#else
#if defined(__ANDROID__) && !defined(__LP64__)  // (a 32-bit off_t stops at 2 GiB: a disc is larger)
            const ssize_t got = ::pread64(fd_, out.data(), std::min<size_t>(out.size(), 1u << 30), static_cast<off64_t>(offset));
#else
            const ssize_t got = ::pread(fd_, out.data(), std::min<size_t>(out.size(), 1u << 30), static_cast<off_t>(offset));
#endif
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) return false;
#endif
            offset += static_cast<uint64_t>(got);
            out = out.subspan(static_cast<size_t>(got));
        }
        return true;
    }

private:
#if defined(_WIN32)
    HANDLE file_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
    uint64_t size_ = 0;
    std::string error_;
};

// Whether an FST name can be a file's name on every host: printable ASCII,
// none of / \ : * ? " < > |, no trailing space or full stop, no device name.
bool host_safe(std::string_view name) {
    if (name.empty() || name == "." || name == ".." || name.back() == ' ' || name.back() == '.') return false;
    if (std::ranges::any_of(name, [](char c) { return c < 0x20 || c > 0x7E || std::string_view("/\\:*?\"<>|").contains(c); }))
        return false;
    std::string stem(name.substr(0, name.find('.')));
    for (char& c : stem)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" || stem == "conin$" || stem == "conout$") return false;
    return !(stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem.back() >= '0' && stem.back() <= '9');
}

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

struct Item {
    bool directory = false;
    fs::path path;          // relative to files/
    uint64_t offset = 0, size = 0;  // a file's, in the volume
};

// The FST: its entries as paths, files' offsets as bytes (a Wii disc stores them >> 2).
Result<std::vector<Item>> parse_fst(std::span<const uint8_t> fst, unsigned shift, uint64_t volume_size) {
    if (fst.size() < 12 || fst[0] != 1) return fail("its file system table is malformed (no root directory)");
    const uint32_t count = be32(fst.data() + 8);
    if (count == 0 || uint64_t{count} * 12 > fst.size()) return fail("its file system table is malformed (" + std::to_string(count) + " entries)");
    const std::span<const uint8_t> names = fst.subspan(size_t{count} * 12);
    std::vector<Item> items;
    std::vector<std::pair<uint32_t, fs::path>> open{{count, fs::path()}};  // directories being walked: their end, their path
    std::vector<std::set<std::string>> seen(1);
    std::vector<size_t> lengths{0};  // of the open directories' paths, in bytes
    size_t paths = 0;                // of all paths so far
    for (uint32_t i = 1; i < count; ++i) {
        while (open.size() > 1 && open.back().first <= i) {
            open.pop_back();
            seen.pop_back();
            lengths.pop_back();
        }
        const uint8_t* e = fst.data() + size_t{i} * 12;
        const uint32_t name_at = be32(e) & 0xFFFFFF;
        if (e[0] > 1 || name_at >= names.size()) return fail(std::format("its file system table's entry {} is malformed", i));
        const char* text = reinterpret_cast<const char*>(names.data()) + name_at;
        const void* end = std::memchr(text, 0, names.size() - name_at);
        if (!end) return fail(std::format("its file system table's entry {} has no name", i));
        // (A Japanese disc's Shift-JIS bytes as %XX: disc_assets.hpp. They stopped the extraction.)
        const std::string name = fst_host_component(std::string_view(text, static_cast<const char*>(end)));
        if (!host_safe(name)) return fail(std::format("its file system table names a file \"{}\", which can't be a file's name here", name));
        if (!seen.back().insert(lower(name)).second)
            return fail(std::format("its file system table has two entries called \"{}\" in one folder", name));
        const size_t path_bytes = lengths.back() + 1 + name.size();
        if (path_bytes > kMaxPathBytes)
            return fail(std::format("its file system table's entry {} has a path longer than {} bytes", i, kMaxPathBytes));
        paths += path_bytes;
        if (paths > kMaxPathsBytes) return fail("its file system table's paths are impossibly long together: it is damaged");
        Item item;
        item.directory = e[0] == 1;
        item.path = open.back().second / name;
        if (item.directory) {
            const uint32_t next = be32(e + 8);
            if (next <= i || next > open.back().first || open.size() > 64)
                return fail(std::format("its file system table's directory {} is malformed", name));
            open.emplace_back(next, item.path);
            seen.emplace_back();
            lengths.push_back(path_bytes);
        } else {
            item.offset = uint64_t{be32(e + 4)} << shift;
            item.size = be32(e + 8);
            if (item.offset > volume_size || item.size > volume_size - item.offset)
                return fail(std::format("file {} lies outside the disc", shown(item.path.generic_u8string())));
        }
        items.push_back(std::move(item));
    }
    return items;
}

// Why a write failed, in the system's words: "is the drive full?" was said for every failure,
// a drive gone read-only, a permission, or a FAT32 drive's 4 GiB limit on a file included.
std::string write_error(const fs::path& path, int error) {
    std::string why = error ? std::strerror(error) : "the drive may be full";
    if (error == EFBIG) why += ": this drive's file system can't hold a file that large (FAT32 stops at 4 GiB); use an NTFS or exFAT drive";
    return "can't write " + shown(path) + " (" + why + ")";
}

// A file written whole: an error names it.
Result<void> write_file(const fs::path& path, std::span<const uint8_t> bytes) {
    std::FILE* f = open_file(path, "wb");
    if (!f) return fail("can't create " + shown(path) + ": " + std::strerror(errno));
    errno = 0;
    const bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    const int write_errno = errno;
    if (std::fclose(f) != 0 || !ok) return fail(write_error(path, write_errno ? write_errno : errno));
    return {};
}

using Reader = std::function<Result<void>(uint64_t, std::span<uint8_t>)>;

Result<void> copy_out(const Reader& read, uint64_t offset, uint64_t size, const fs::path& path) {
    std::FILE* f = open_file(path, "wb");
    if (!f) return fail("can't create " + shown(path) + ": " + std::strerror(errno));
    std::vector<uint8_t> buffer(static_cast<size_t>(std::min<uint64_t>(size, kPiece)));
    for (uint64_t done = 0; done < size;) {
        const size_t n = static_cast<size_t>(std::min<uint64_t>(kPiece, size - done));
        const std::span<uint8_t> piece(buffer.data(), n);
        if (auto r = read(offset + done, piece); !r) {
            std::fclose(f);
            return r;
        }
        errno = 0;
        if (std::fwrite(piece.data(), 1, n, f) != n) {
            const int write_errno = errno;
            std::fclose(f);
            return fail(write_error(path, write_errno));
        }
        done += n;
    }
    errno = 0;
    if (std::fclose(f) != 0) return fail(write_error(path, errno));
    return {};
}

// A system file read whole from the volume.
Result<std::vector<uint8_t>> take(const Reader& read, uint64_t offset, uint64_t size, uint64_t volume_size, std::string_view what) {
    if (size > kMaxSystemFile) return fail(std::format("its {} is {} bytes: more than the console can load", what, size));
    if (offset > volume_size || size > volume_size - offset) return fail(std::format("its {} lies outside the disc", what));
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (auto r = read(offset, bytes); !r) return fail(std::move(r.error()));
    return bytes;
}

// The removal of a half-written folder, whatever happens.
struct Scratch {
    fs::path path;
    bool keep = false;
    ~Scratch() {
        if (keep || path.empty()) return;
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

Extracted done(int code, std::string message) { return Extracted{code, std::move(message)}; }

// A path as Windows' extended-length form (\\?\C:\..., \\?\UNC\server\...): past 260
// characters, plain paths fail unless the system's long-path setting is on, and a disc's
// deepest file in a folder of the player's own easily goes past that. Elsewhere, as it is.
fs::path extended_path(const fs::path& path) {
#if defined(_WIN32)
    std::error_code ec;
    const fs::path whole = fs::absolute(path, ec);
    if (ec) return path;
    const std::wstring text = normal_path(whole).make_preferred().native();
    if (text.starts_with(L"\\\\?\\")) return text;
    if (text.starts_with(L"\\\\")) return fs::path(L"\\\\?\\UNC\\" + text.substr(2));
    return fs::path(L"\\\\?\\" + text);
#else
    return path;
#endif
}

// A system error's text without its own closing full stop (Windows ends them with one), so a
// message that adds its own doesn't end in "..".
std::string reason(const std::error_code& ec) {
    std::string text = ec.message();
    while (!text.empty() && (text.back() == '.' || text.back() == ' ' || text.back() == '\n' || text.back() == '\r')) text.pop_back();
    return text;
}

}  // namespace

Extracted extract_image(const fs::path& image, const fs::path& out_given) {
    // "game/" names the folder "game": without its trailing separator, so the work folder goes
    // beside it (".game.partial"), not inside it as "..partial", which can't be renamed to its parent.
    fs::path out = out_given;
    while (!out.has_filename() && out.has_relative_path()) out = out.parent_path();
    const std::string name = shown(image.filename());
    std::error_code ec;
    if (!fs::is_regular_file(image, ec)) {
        // A path that can't be looked at (no permission, a drive that stopped answering) isn't "not found".
        if (ec && fs::status(image, ec).type() != fs::file_type::not_found)
            return done(2, "Can't look at the disc image " + shown(image) + ": " + reason(ec) + ".");
        return done(2, "Can't find the disc image " + shown(image) + ".");
    }
    const ImageFile file(image);
    if (!file.is_open()) return done(2, "Can't open " + name + ": " + file.error() + ".");
    uint8_t start[0x60] = {};
    const size_t got = static_cast<size_t>(std::min<uint64_t>(file.size(), sizeof start));
    if (!file.read(0, std::span(start, got))) return done(2, "Can't read " + name + ".");
    if (got == 0) return done(2, name + " is empty (0 bytes): the download or copy didn't finish. Copy the disc image again.");
    const auto needs_dolphin = [&](std::string_view format) {
        return done(4, std::format("{} is a Wii disc as {} {} image, whose game partition is encrypted: this reads only RVZ and WIA "
                                   "images (which keep it decrypted), so Dolphin's disc tool unpacks it.",
                                   name, format == "ISO" ? "an" : "a", format));
    };

    // What is read: the game's partition of a Wii disc (offsets in its
    // header and FST stored >> 2), or a GameCube disc.
    std::optional<compressed::Image> compressed;
    Reader volume, disc;
    uint64_t volume_size = 0;
    bool wii = false;
    std::optional<compressed::Partition> partition;
    std::string kind;
    if (const auto format = compressed::detect(std::span(start, got))) {
        kind = std::string(compressed::name(*format));
        auto opened = compressed::Image::open([&file](uint64_t offset, std::span<uint8_t> bytes) { return file.read(offset, bytes); },
                                              file.size());
        if (!opened) return done(2, "Can't read " + name + ", " + (kind == "RVZ" ? "an " : "a ") + kind + " image: " + opened.error() + ".");
        // (A GameCube disc as a GCZ or CISO is read here too: neither keeps anything encrypted.)
        compressed.emplace(std::move(*opened));
        const compressed::Image& c = *compressed;
        disc = [&c](uint64_t offset, std::span<uint8_t> bytes) { return c.read_disc(offset, bytes); };
        if (c.disc_type() == compressed::DiscType::wii) {
            // GCZ and CISO hold the disc as an ISO does: its partitions encrypted.
            if (*format == compressed::Format::gcz || *format == compressed::Format::ciso) return needs_dolphin(kind);
            const auto data = c.data_partition();
            if (!data) return done(2, name + " is a Wii disc without a game partition.");
            if (!c.partitions()[*data].readable) return done(2, name + "'s game partition isn't stored in it.");
            partition = c.partitions()[*data];
            const size_t index = *data;
            volume = [&c, index](uint64_t offset, std::span<uint8_t> bytes) { return c.read_partition(index, offset, bytes); };
            volume_size = partition->size();
            wii = true;
        } else if (c.disc_type() == compressed::DiscType::gamecube) {
            volume = disc;
            volume_size = c.disc_size();
        } else {
            return done(2, name + " isn't a Wii or GameCube disc: its header has neither's magic word.");
        }
    } else if (got >= 4 && std::memcmp(start, "WBFS", 4) == 0) {
        return needs_dolphin("WBFS");
    } else if (got >= 0x20 && be32(start + 0x18) == compressed::kWiiMagic) {
        return needs_dolphin("ISO");
    } else if (got >= 0x20 && be32(start + 0x1C) == compressed::kGameCubeMagic) {
        kind = "ISO";
        disc = [&file](uint64_t offset, std::span<uint8_t> bytes) -> Result<void> {
            // A trimmed image's missing tail reads as zero.
            const uint64_t have = offset < file.size() ? std::min<uint64_t>(bytes.size(), file.size() - offset) : 0;
            if (have && !file.read(offset, bytes.first(static_cast<size_t>(have))))
                return fail("can't read " + std::to_string(have) + " bytes at offset " + std::to_string(offset));
            std::fill(bytes.begin() + static_cast<std::ptrdiff_t>(have), bytes.end(), uint8_t{0});
            return {};
        };
        volume = disc;
        volume_size = std::max<uint64_t>(file.size(), 1'459'978'240);
    } else {
        return done(2, name + " isn't a disc image this reads (RVZ, WIA, or a GameCube disc as an ISO, GCZ or CISO).");
    }
    const unsigned shift = wii ? 2 : 0;
    const auto unreadable = [&](const std::string& why) {
        return done(2, "Can't extract " + name + " (" + kind + "): " + why + ".");
    };

    // Everything but the files' contents, read and checked before anything is written.
    auto boot = take(volume, 0, kBootSize, volume_size, "boot.bin");
    if (!boot) return unreadable(boot.error());
    auto bi2 = take(volume, kBi2Offset, kBi2Size, volume_size, "bi2.bin");
    if (!bi2) return unreadable(bi2.error());
    auto apploader_head = take(volume, kApploaderOffset, 0x20, volume_size, "apploader");
    if (!apploader_head) return unreadable(apploader_head.error());
    const uint64_t apploader_size = 0x20 + uint64_t{be32(apploader_head->data() + 0x14)} + be32(apploader_head->data() + 0x18);
    auto apploader = take(volume, kApploaderOffset, apploader_size, volume_size, "apploader");
    if (!apploader) return unreadable(apploader.error());
    const uint64_t dol_offset = uint64_t{be32(boot->data() + 0x420)} << shift;
    auto dol_head = take(volume, dol_offset, kDolHeaderSize, volume_size, "main.dol");
    if (!dol_head) return unreadable(dol_head.error());
    uint64_t dol_size = 0;
    for (unsigned slot = 0; slot < 18; ++slot) {
        const uint32_t length = be32(dol_head->data() + 0x90 + 4 * slot);
        if (length) dol_size = std::max(dol_size, uint64_t{be32(dol_head->data() + 4 * slot)} + length);
    }
    if (dol_size <= kDolHeaderSize) return unreadable("its main.dol has no sections");
    auto dol = take(volume, dol_offset, dol_size, volume_size, "main.dol");
    if (!dol) return unreadable(dol.error());
    auto fst = take(volume, uint64_t{be32(boot->data() + 0x424)} << shift, uint64_t{be32(boot->data() + 0x428)} << shift, volume_size,
                    "file system table");
    if (!fst) return unreadable(fst.error());
    auto items = parse_fst(*fst, shift, volume_size);
    if (!items) return unreadable(items.error());
    // A plain GameCube image may be trimmed (the unused tail left off: it reads as zero), but what
    // the disc's table places past the file's end is gone: a download or copy cut short. Its files
    // were extracted as zeros, and the extraction said it had worked.
    if (kind == "ISO") {
        uint64_t end = std::max<uint64_t>(dol_offset + dol_size, (uint64_t{be32(boot->data() + 0x424)} << shift) + fst->size());
        const Item* last = nullptr;
        for (const Item& item : *items)
            if (!item.directory && item.size && item.offset + item.size > end) end = item.offset + item.size, last = &item;
        if (end > file.size())
            return done(2, std::format("{} is cut short: it is {} bytes, and its disc needs {} ({}): an unfinished download or copy. "
                                       "Copy the disc image again.",
                                       name, file.size(), end, last ? "files/" + shown(last->path.generic_u8string()) + " lies past its end"
                                                                    : "its system files lie past its end"));
    }
    // A Wii disc's own header and its game partition's header: plain on the disc.
    struct Extra {
        const char* path;
        uint64_t offset, size;
    };
    std::vector<Extra> extras;
    if (wii) {
        auto head = take(disc, partition->offset, 0x2C0, compressed->disc_size(), "partition header");
        if (!head) return unreadable(head.error());
        const uint8_t* h = head->data();
        const uint64_t p = partition->offset;
        extras = {{"disc/header.bin", 0, 0x100},
                  {"disc/region.bin", 0x4E000, 0x20},
                  {"ticket.bin", p, 0x2A4},
                  {"tmd.bin", p + (uint64_t{be32(h + 0x2A8)} << 2), be32(h + 0x2A4)},
                  {"cert.bin", p + (uint64_t{be32(h + 0x2B0)} << 2), be32(h + 0x2AC)},
                  {"h3.bin", p + (uint64_t{be32(h + 0x2B4)} << 2), 0x18000}};
    }
    std::vector<std::pair<const Extra*, std::vector<uint8_t>>> extra_bytes;
    for (const Extra& e : extras) {
        auto bytes = take(disc, e.offset, e.size, compressed->disc_size(), e.path);
        if (!bytes) return unreadable(bytes.error());
        extra_bytes.emplace_back(&e, std::move(*bytes));
    }

    // The folder: written beside `out`, then renamed.
    if (fs::exists(out, ec)) {
        if (!fs::is_directory(out, ec)) return done(2, "Can't extract into " + shown(out) + ": it is a file.");
        if (!fs::is_empty(out, ec)) return done(2, "Can't extract into " + shown(out) + ": the folder isn't empty.");
    }
    const fs::path parent = out.has_parent_path() ? out.parent_path() : fs::path(".");
    fs::create_directories(parent, ec);
    // Room for it all, asked before anything is written: a full drive was found only when a file's
    // write failed, after minutes of unpacking (a Wii disc is gigabytes), with "is the drive full?".
    {
        uint64_t needed = 0;
        for (const Item& item : *items) needed += item.size;
        for (const auto* bytes : {&*boot, &*bi2, &*apploader, &*dol, &*fst}) needed += bytes->size();
        for (const auto& extra : extra_bytes) needed += extra.second.size();
        std::error_code space_ec;
        const fs::space_info room = fs::space(parent, space_ec);
        if (!space_ec && room.available < needed)
            return done(2, std::format("Can't extract {}: it needs {} bytes ({:.1f} GB) and the drive {} is on has {} bytes ({:.1f} GB) free. "
                                       "Free some space, or extract it to another drive.",
                                       name, needed, double(needed) / 1e9, shown(parent), room.available, double(room.available) / 1e9));
    }
    // The work folder's name from the folder's own (UTF-8 on every host: a narrow string is read
    // in the ANSI code page on Windows, where a Japanese or accented name came out mangled, or
    // stopped the extraction with an exception).
    const fs::path scratch_leaf(u8"." + out.filename().u8string() + u8".partial");
    // Deep enough for a file to pass Windows' 260-character limit: the work folder and the folder
    // given in their extended-length forms, which have none.
    size_t deepest = 0;
    for (const Item& item : *items) deepest = std::max(deepest, item.path.native().size());
    std::error_code whole_ec;
    const fs::path whole_parent = fs::absolute(parent, whole_ec);  // (the limit is on the whole path, not on a relative one)
    const bool deep = ((whole_ec ? parent : whole_parent) / scratch_leaf).native().size() + std::string_view("/files/").size() + deepest >= 240;
    const fs::path work_parent = deep ? extended_path(parent) : parent;
    const fs::path out_final = deep ? extended_path(out) : out;
    Scratch scratch{work_parent / scratch_leaf};
    fs::remove_all(scratch.path, ec);  // an earlier attempt's, interrupted
    const auto made = [&](const fs::path& folder) -> bool { return fs::create_directories(folder, ec) || fs::is_directory(folder, ec); };
    if (!made(scratch.path / "sys") || !made(scratch.path / "files"))
        return done(2, "Can't create a folder in " + shown(parent) + ": " + reason(ec) + ".");
    const auto write_failed = [&](const std::string& why) { return done(2, "Can't extract " + name + ": " + why + "."); };
    const std::pair<const char*, const std::vector<uint8_t>*> system[] = {
        {"boot.bin", &*boot}, {"bi2.bin", &*bi2}, {"apploader.img", &*apploader}, {"main.dol", &*dol}, {"fst.bin", &*fst}};
    for (const auto& [leaf, bytes] : system)
        if (auto r = write_file(scratch.path / "sys" / leaf, *bytes); !r) return write_failed(r.error());
    for (const auto& [e, bytes] : extra_bytes) {
        const fs::path path = scratch.path / fs::path(e->path).make_preferred();  // (an extended-length path takes no '/')
        if (!made(path.parent_path())) return done(2, "Can't create a folder in " + shown(scratch.path) + ": " + reason(ec) + ".");
        if (auto r = write_file(path, bytes); !r) return write_failed(r.error());
    }
    std::vector<const Item*> files;
    uint64_t file_bytes = 0;
    for (const Item& item : *items) {
        if (item.directory) {
            if (!made(scratch.path / "files" / item.path))
                return done(2, "Can't create a folder in " + shown(scratch.path) + ": " + reason(ec) + ".");
        } else {
            files.push_back(&item);
            file_bytes += item.size;
        }
    }
    std::ranges::sort(files, {}, &Item::offset);

    // The files, a few at a time (each decompresses its own chunks).
    std::atomic<size_t> next{0};
    std::mutex error_mutex;
    std::string error;
    const auto worker = [&] {
        // (An exception on a thread of its own, out of memory for a large chunk say, ended the
        // program with no message and the partial folder left: it is this file's error instead.)
        try {
        for (size_t k = next++; k < files.size(); k = next++) {
            {
                const std::lock_guard lock(error_mutex);
                if (!error.empty()) return;
            }
            if (auto r = copy_out(volume, files[k]->offset, files[k]->size, scratch.path / "files" / files[k]->path); !r) {
                const std::lock_guard lock(error_mutex);
                if (error.empty()) error = "files/" + shown(files[k]->path.generic_u8string()) + ": " + r.error();
                return;
            }
        }
        } catch (const std::exception& e) {
            const std::lock_guard lock(error_mutex);
            if (error.empty()) error = std::string("unpacking stopped: ") + (dynamic_cast<const std::bad_alloc*>(&e) ? "out of memory" : e.what());
        }
    };
    const unsigned threads = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
    std::vector<std::thread> pool;
    pool.reserve(threads);
    // A thread the system won't start (a limit on threads, as on some phones) leaves fewer workers,
    // not an exception past the ones running (which ended the program with no word).
    for (unsigned t = 1; t < threads; ++t) {
        try {
            pool.emplace_back(worker);
        } catch (const std::system_error&) {
            break;
        }
    }
    worker();
    for (std::thread& t : pool) t.join();
    if (!error.empty()) return write_failed(error);

    const bool given_empty = fs::exists(out_final, ec);
    if (given_empty) fs::remove(out_final, ec);  // (an empty folder, checked above)
    fs::rename(scratch.path, out_final, ec);
    if (ec) {
        const std::string why = reason(ec);
        if (given_empty) fs::create_directory(out_final, ec);  // the empty folder given, put back
        return done(2, "Can't move the extracted disc into " + shown(out) + ": " + why + ".");
    }
    scratch.keep = true;
    const char* id_end = reinterpret_cast<const char*>(compressed ? compressed->header().data() : start);
    return done(0, std::format("Extracted {} ({}, disc {} revision {}): {} files, {} bytes, into {}.", name, kind,
                               std::string_view(id_end, 6), static_cast<unsigned>(static_cast<uint8_t>(id_end[7])), files.size(),
                               file_bytes, shown(out)));
}

}  // namespace qilin
