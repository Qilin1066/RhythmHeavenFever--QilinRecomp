// `qilin identify` (identify.hpp). Developer tool code: std::format is fine here.
#include "identify.hpp"
#include "path.hpp"

#include "disc_assets.hpp"

#include "compressed_disc.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <system_error>
#include <vector>

namespace qilin {

namespace fs = std::filesystem;

namespace {

// A file's bytes, at most `limit` of them; nothing if it can't be read.
std::optional<std::vector<uint8_t>> read_bytes(const fs::path& file, size_t limit) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return std::nullopt;
    std::ifstream f(file, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<uint8_t> bytes;
    bytes.reserve(std::min<size_t>(limit, 1u << 20));
    std::array<uint8_t, 65536> buffer;
    while (bytes.size() < limit) {
        const auto needed = static_cast<std::streamsize>(std::min(buffer.size(), limit - bytes.size()));
        f.read(reinterpret_cast<char*>(buffer.data()), needed);
        if (f.bad() || (f.fail() && !f.eof())) return std::nullopt;
        bytes.insert(bytes.end(), buffer.data(), buffer.data() + f.gcount());
        if (f.eof()) break;
    }
    return bytes;
}

// Whether a file that is there opens for reading. (Not one that another program holds alone, or another account's. What
// isn't a plain file isn't opened: a pipe would wait for its writer.)
bool opens(const fs::path& file) {
    std::error_code ec;
    return !fs::is_regular_file(file, ec) || std::ifstream(file, std::ios::binary).is_open();
}
constexpr const char* kHeld = "another program may have it open, or it isn't yours to read.";

std::string shown(const fs::path& p) {
    return qilin::utf8_path(p);
}

// "Beat the Beat: Rhythm Paradise (Europe, Australia), disc SOMP01 revision 0"
std::string describe(const KnownBuild& b) {
    return std::format("{}, disc {} revision {}", b.title, b.disc_id, b.revision);
}

// The region a disc ID's fourth letter names.
std::string_view region_name(char c) {
    switch (c) {
    case 'E': return "North America";
    case 'P': return "Europe and Australia";
    case 'J': return "Japan";
    case 'K': return "Korea";
    case 'W': return "Taiwan and Hong Kong";
    case 'D': return "Germany";
    case 'F': return "France";
    case 'S': return "Spain";
    case 'I': return "Italy";
    case 'U': return "Australia";
    case 'X': case 'Y': case 'Z': return "Europe";
    default: return "";
    }
}

// "A, disc X revision 0 or B, disc Y revision 0": the builds wanted.
std::string describe(std::span<const KnownBuild* const> builds) {
    std::string s;
    for (size_t k = 0; k < builds.size(); ++k)
        s += (k == 0 ? "" : k + 1 == builds.size() ? " or " : "; ") + describe(*builds[k]);
    return s;
}

// The game's release for a region this project has no build of, such as
// Japan's (SOMJ01) or Korea's (SOMK01): another program. "This is the
// game's release for Japan (SOMJ01)" plus `detail` (", revision 0, an RVZ
// image"), and that there is no build for it.
std::string other_release(const std::string& id, std::string_view detail) {
    const std::string_view region = id.size() > 3 ? region_name(id[3]) : std::string_view();
    return std::format("This is the game's release for {} ({}){}. There is no build of this project for it.",
                       region.empty() ? "another region" : region, id, detail);
}

Identity answer(int code, std::string message) {
    Identity i;
    i.code = code;
    i.ok = code == 0;
    i.message = std::move(message);
    return i;
}

std::string json_string(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (u < 0x20) {
            out += std::format("\\u{:04x}", u);
        } else {
            out += c;  // UTF-8 as it is
        }
    }
    return out + "\"";
}

// `n` bytes of a file from `offset`; nothing if it is shorter or can't be read.
std::optional<std::vector<uint8_t>> read_range(const fs::path& file, uint64_t offset, size_t n) {
    std::ifstream f(file, std::ios::binary);
    if (!f) return std::nullopt;
    f.seekg(static_cast<std::streamoff>(offset));
    std::vector<uint8_t> bytes(n);
    f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(n));
    if (!f || static_cast<size_t>(f.gcount()) != n) return std::nullopt;
    return bytes;
}

std::optional<DiscHeader> parse_disc_header(const std::vector<uint8_t>& bytes);

// An archive, by its contents whatever its name (a .zip renamed .iso, a .7z as downloaded): what is
// inside it is the disc. Its kind, or null.
const char* archive_kind(const fs::path& file) {
    const auto magic = read_range(file, 0, 6);
    if (!magic) return nullptr;
    const std::string_view m(reinterpret_cast<const char*>(magic->data()), magic->size());
    if (m.starts_with("PK\x03\x04")) return "a ZIP archive";
    if (m.starts_with(std::string_view("7z\xBC\xAF\x27\x1C", 6))) return "a 7-Zip archive";
    if (m.starts_with("Rar!\x1A\x07")) return "a RAR archive";
    if (m.starts_with("\x1F\x8B")) return "a gzip archive";
    return nullptr;
}
std::string archive_advice(const char* kind) {
    return std::string("This is ") + kind + ", not a disc image: unpack it first (7-Zip opens every kind; Windows opens a ZIP with "
           "Extract All), then choose the disc image or the extracted disc's folder inside it.";
}

// A disc image's own disc header (its first bytes: ID, revision, name),
// where the format keeps it plain: an ISO (or GCM) at its start, a WBFS file
// in its first disc slot one of its sectors in, a CISO after its 0x8000-byte
// block map, WIA and RVZ in their second header (0x58), a GCZ in its first
// block (decompressed here). Nothing is decrypted: a Wii disc's header is not
// encrypted. `format` is what the file's contents say it is.
// `cut` is set when the file ends before the header (or is empty), so the
// answer can say the copy is unfinished instead of "not a disc image".
std::optional<DiscHeader> image_disc_header(const fs::path& file, std::string& format, bool& cut) {
    std::error_code size_ec;
    const uint64_t file_size = fs::file_size(file, size_ec);
    const auto ends_before = [&](uint64_t end) {
        cut = !size_ec && file_size < end;
        return std::nullopt;
    };
    const auto start = read_range(file, 0, 0x60);
    if (!start) return ends_before(0x60);
    const std::string_view magic(reinterpret_cast<const char*>(start->data()), 4);
    uint64_t at = 0;
    if (magic == "WBFS") {
        format = "WBFS";
        const unsigned shift = (*start)[8];  // the sector size's power of two
        if (shift < 9 || shift > 16) return std::nullopt;
        at = uint64_t{1} << shift;
        if (!size_ec && file_size < at + 0x60) return ends_before(at + 0x60);
    } else if (magic == "CISO") {
        format = "CISO";
        if (!(*start)[8]) return std::nullopt;  // its block map: the disc's first block isn't stored
        at = 0x8000;
        if (!size_ec && file_size < at + 0x60) return ends_before(at + 0x60);
    } else if (magic == std::string_view("WIA\x01", 4) || magic == std::string_view("RVZ\x01", 4)) {
        format = std::string(magic.substr(0, 3));
        at = 0x58;
    } else if (read_be32(start->data()) == 0x01C00BB1) {  // 0xB10BC001, little-endian
        format = "GCZ";
        std::ifstream f(file, std::ios::binary);
        if (!f) return std::nullopt;
        std::error_code ec;
        const uint64_t size = fs::file_size(file, ec);
        auto image = compressed::Image::open(
            [&f](uint64_t offset, std::span<uint8_t> out) {
                f.clear();
                f.seekg(static_cast<std::streamoff>(offset));
                f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
                return f.gcount() == static_cast<std::streamsize>(out.size());
            },
            ec ? 0 : size);
        std::vector<uint8_t> h;
        if (image) h.assign(image->header().begin(), image->header().end());
        if (h.empty() || (read_be32(h.data() + 0x18) != 0x5D1C9EA3 && read_be32(h.data() + 0x1C) != 0xC2339F3D)) return std::nullopt;
        return parse_disc_header(h);
    } else {
        format = "ISO";
        // Nothing but zeros where the header goes: a file allocated in full but never written
        // (a download or copy that stopped at once), not some other kind of file.
        if (std::ranges::all_of(*start, [](uint8_t b) { return b == 0; })) {
            cut = true;
            return std::nullopt;
        }
    }
    const auto bytes = at ? read_range(file, at, 0x60) : start;
    if (!bytes) return ends_before(at + 0x60);
    // A Wii disc says so at 0x18, a GameCube disc at 0x1C.
    if (read_be32(bytes->data() + 0x18) != 0x5D1C9EA3 && read_be32(bytes->data() + 0x1C) != 0xC2339F3D) return std::nullopt;
    return parse_disc_header(*bytes);
}

// `qilin identify` given a disc image (the launcher asks before it is
// unpacked): what its header says, against the builds wanted. Exit 0 for a
// wanted build's disc ID and revision (the folder it is unpacked into is
// checked by main.dol's SHA-256 then), 3 for another game, region or
// revision, 2 when the header can't be read. RVZ and WIA images, and a
// GameCube disc in any format, are read directly (`qilin extract`); a Wii
// disc's encrypted formats (ISO, WBFS, CISO, GCZ) are unpacked by Dolphin's
// disc tool, which the launcher fetches.
Identity identify_image(const fs::path& input, std::span<const KnownBuild* const> wanted, std::span<const KnownBuild> builds) {
    std::string format;
    bool cut = false;
    const std::optional<DiscHeader> h = image_disc_header(input, format, cut);
    const auto is_wanted = [&](const KnownBuild& b) { return std::ranges::find(wanted, &b) != wanted.end(); };
    const std::string supported = describe(wanted);
    const std::string for_text = supported.empty() ? std::string() : " This download is for " + supported + ".";
    if (!h) {
        std::error_code ec;
        const uintmax_t size = fs::file_size(input, ec);
        if (!ec && size == 0)
            return answer(2, "This file is empty (0 bytes): the download or copy didn't finish. Copy the disc image again." + for_text);
        if (!opens(input)) return answer(2, "Can't read " + shown(input.filename()) + ": " + kHeld + for_text);
        if (cut) {
            const std::string what = format.empty() || format == "ISO" ? "This file" : "This " + format + " image";
            return answer(2, what + " ends before its disc header (or holds only zeros there): it is cut short, as an unfinished download "
                                    "or copy leaves it. Copy the disc image again." + for_text);
        }
        if (format == "GCZ")
            return answer(2, "This is a GCZ image whose disc header can't be read: it may be cut short or damaged." + for_text);
        if (const char* archive = archive_kind(input)) return answer(2, archive_advice(archive) + for_text);
        return answer(2, "This file isn't a Wii or GameCube disc image: no disc header in it (as an ISO, WBFS, CISO, WIA or RVZ image)." +
                             for_text);
    }
    // An NKit image (an ISO with "NKIT" at 0x200, Nanook's tool): a disc with its padding, and on
    // a Wii disc its update partition, left out. Named as such: it was called a plain ISO, and a
    // Wii one's unpacking could then fail with nothing said of why.
    decltype(read_range(input, 0, 0)) nkit_magic;
    if (format == "ISO") nkit_magic = read_range(input, 0x200, 4);
    const bool nkit = nkit_magic && std::string_view(reinterpret_cast<const char*>(nkit_magic->data()), 4) == "NKIT";
    const std::string kind = nkit ? std::string("an NKit ISO image")
                                  : std::format("{} {} image", format == "ISO" || format == "RVZ" ? "an" : "a", format);
    const std::string nkit_advice = nkit && !h->gamecube
                                        ? " NKit leaves parts of a Wii disc out: if unpacking fails, restore a full ISO with NKit's "
                                          "Recover tool and choose that."
                                        : "";
    Identity i = answer(3, "");
    i.id = h->id;
    i.title = h->title;
    i.version = std::to_string(h->revision);
    // Prefer an exact revision. For other revisions with this disc ID, check main.dol after extraction.
    const KnownBuild* candidate = nullptr;
    for (const KnownBuild& b : builds)
        if (b.disc_id == h->id && is_wanted(b) && (!candidate || b.revision == h->revision)) candidate = &b;
    if (candidate) {
        const KnownBuild& b = *candidate;
        // RVZ and WIA keep a Wii disc's game partition decrypted; a GameCube disc has nothing
        // encrypted, so `qilin extract` reads it in any of the formats it knows (it was said to
        // need Dolphin's disc tool as an ISO, GCZ or CISO).
        const bool direct = format == "RVZ" || format == "WIA" ||
                            (h->gamecube && (format == "ISO" || format == "GCZ" || format == "CISO"));
        // A WIA or RVZ image names its own file's size (0x2C): one shorter than that is a download or
        // copy that stopped, whose missing chunks fail the extraction minutes in. (0: not recorded.)
        if (format == "RVZ" || format == "WIA") {
            std::error_code size_ec;
            const uint64_t have = fs::file_size(input, size_ec);
            const auto recorded = read_range(input, 0x2C, 8);
            const uint64_t want = recorded ? uint64_t{read_be32(recorded->data())} << 32 | read_be32(recorded->data() + 4) : 0;
            if (!size_ec && want && have < want)
                return answer(2, std::format("This is {}, {}, but it is cut short: it is {} bytes, and the image says {}, as an unfinished "
                                             "download or copy leaves it. Copy the disc image again.",
                                             describe(b), kind, have, want));
        }
        // Check the compression method before calling the image directly readable.
        if (format == "RVZ" || format == "WIA") {
            const auto method = read_range(input, 0x4C, 4);
            const uint32_t m = method ? read_be32(method->data()) : 0xFFFFFFFFu;
            // none, bzip2, LZMA and LZMA2 in both; purge in WIA, Zstandard in RVZ (compressed_disc.cpp)
            const bool readable = m == 0 || m == 2 || m == 3 || m == 4 || (format == "WIA" ? m == 1 : m == 5);
            if (!readable)
                return answer(2, std::format("This is {}, but {} with a compression method this download can't read: convert it to RVZ in Dolphin "
                                             "(right-click the game, Convert File, format RVZ), then choose the RVZ.",
                                             describe(b), kind));
        }
        i = answer(0, std::format("This is {}, {}: the right disc. {}, and its main.dol is checked then.{}", describe(b), kind,
                                  direct ? "It is read directly" : "Dolphin's disc tool unpacks it (fetched automatically)", nkit_advice));
        i.title = std::string(b.title);
        i.id = std::string(b.disc_id);
        i.version = std::to_string(h->revision);
        if (h->revision != b.revision)
            i.message = std::format("This is {}, disc {} revision {}, {}. After extraction, this revision can build if its main.dol "
                                    "exactly matches the supported revision.", b.title, h->id, h->revision, kind);
        return i;
    }
    // Another build this port knows (a download of one of several games).
    for (const KnownBuild& b : builds)
        if (b.disc_id == h->id && b.revision == h->revision) {
            i.title = std::string(b.title);
            i.message = std::format("This is {}, {}.{}", describe(b), kind, for_text);
            return i;
        }
    // The same disc in another revision, the same game for another region, another game.
    const KnownBuild* same = nullptr;  // a wanted build of this disc ID, else of this game
    for (const KnownBuild* b : wanted)
        if (b->disc_id == h->id) same = b;
    if (!same)
        for (const KnownBuild* b : wanted)
            if (std::string_view(b->disc_id).substr(0, 3) == std::string_view(h->id).substr(0, 3)) same = b;
    if (same && h->id == same->disc_id) {
        i.title = std::string(same->title);
        i.message = std::format("This is {}, disc {} revision {}, {}. This download is for revision {} of that disc.", same->title, h->id,
                                h->revision, kind, same->revision);
    } else if (same && std::string_view(h->id).substr(0, 3) == std::string_view(same->disc_id).substr(0, 3)) {
        i.message = other_release(h->id, std::format(", revision {}, {}", h->revision, kind)) + for_text;
    } else {
        i.message = std::format("This is {} ({}), revision {}, {}: another game.{}", h->title.empty() ? "a disc" : h->title, h->id,
                                h->revision, kind, for_text);
    }
    return i;
}

}  // namespace

std::optional<DiscHeader> read_disc_header(const fs::path& file) {
    const auto bytes = read_bytes(file, 0x60);
    if (!bytes) return std::nullopt;
    return parse_disc_header(*bytes);
}

namespace {

std::optional<DiscHeader> parse_disc_header(const std::vector<uint8_t>& bytes_in) {
    const auto* bytes = &bytes_in;
    if (bytes->size() < 0x20) return std::nullopt;
    DiscHeader h;
    for (size_t i = 0; i < 6; ++i) {
        const char c = static_cast<char>((*bytes)[i]);
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return std::nullopt;  // not a disc ID
        h.id += c;
    }
    h.revision = (*bytes)[7];
    h.gamecube = read_be32(bytes->data() + 0x1C) == 0xC2339F3D && read_be32(bytes->data() + 0x18) != 0x5D1C9EA3;
    for (size_t i = 0x20; i < bytes->size() && (*bytes)[i]; ++i) {
        const auto c = static_cast<char>((*bytes)[i]);
        h.title += c >= 0x20 && c < 0x7F ? c : '?';
    }
    while (!h.title.empty() && h.title.back() == ' ') h.title.pop_back();
    return h;
}

}  // namespace

Identity identify(const fs::path& input, std::string_view want, std::span<const KnownBuild> builds) {
    // The builds `want` names: one release's title, or the downloads' name
    // (every release under it); none named, every build this port knows.
    std::vector<const KnownBuild*> wanted;
    for (const KnownBuild& b : builds)
        if (want.empty() || b.title == want || (!b.download.empty() && b.download == want)) wanted.push_back(&b);
    if (!want.empty() && wanted.empty()) return answer(2, std::format("This recompiler knows no build called {}.", want));
    const auto is_wanted = [&](const KnownBuild& b) { return std::ranges::find(wanted, &b) != wanted.end(); };
    const std::string for_text = wanted.empty() ? std::string() : " This download is for " + describe(wanted) + ".";
    const std::string extract =
        " In Dolphin, right-click the game, choose Properties, and on the Filesystem tab right-click the disc and choose Extract Entire Disc.";
    std::error_code ec;
    if (!fs::exists(input, ec)) {
        // One that can't be looked at (no permission, a drive or share that stopped answering) isn't missing.
        if (ec) return answer(2, "Can't look at " + shown(input) + ": " + ec.message() + "." + for_text);
        return answer(2, "Can't find " + shown(input) + ".");
    }
    if (!fs::is_directory(input, ec)) {
        std::string name = shown(input.filename()), ext = shown(input.extension());
        std::ranges::transform(name, name.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        std::ranges::transform(ext, ext.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        if (name == "main.dol")
            return answer(2, "This is main.dol on its own: choose the folder you extracted the whole disc into, the one holding sys and either files or root.");
        for (const std::string_view image : {".iso", ".wbfs", ".rvz", ".wia", ".gcz", ".ciso", ".gcm", ".nkit"})
            if (ext == image) return identify_image(input, wanted, builds);
        // A download still under way (a browser's or a download manager's name for one): the image
        // it will be isn't there yet.
        for (const std::string_view partial : {".part", ".crdownload", ".download", ".partial", ".opdownload", ".!ut", ".!qb"})
            if (ext == partial)
                return answer(2, "This is a download that hasn't finished (" + shown(input.filename()) +
                                     "): wait for it to finish, then choose the disc image it becomes." + for_text);
        // A WBFS image split into parts (.wbfs, .wbf1, .wbf2, ...) is read from its first part.
        if (ext.size() == 5 && ext.starts_with(".wbf") && ext[4] >= '1' && ext[4] <= '9')
            return answer(2, "This is a later part of a split WBFS image: choose the .wbfs file beside it (the parts are read with it)." +
                                 for_text);
        if (const char* archive = archive_kind(input)) return answer(2, archive_advice(archive) + for_text);
        // A disc image under another name (.img, .bin, a renamed copy): known by its contents.
        {
            std::string format;
            bool cut = false;
            if (image_disc_header(input, format, cut)) return identify_image(input, wanted, builds);
        }
        if (!opens(input)) return answer(2, "Can't read " + shown(input.filename()) + ": " + kHeld + for_text);
        return answer(2, "This is a file, not the folder of an extracted disc." + extract);
    }

    // The folder: the one holding sys/ and files/ (a step too deep, sys/
    // itself, or one too high, Dolphin's partitions, are named as such).
    const fs::path sys = input / "sys", dol_path = sys / "main.dol";
    if (!fs::is_regular_file(dol_path, ec)) {
        if (fs::is_regular_file(input / "main.dol", ec) && fs::is_regular_file(input / "boot.bin", ec))
            return answer(2, "This is the disc's sys folder: choose the folder above it, the one holding sys and either files or root.");
        if (fs::is_regular_file(input / "DATA" / "sys" / "main.dol", ec))
            return answer(2, "This folder holds the disc's partitions: choose the DATA folder inside it.");
        // A folder holding a disc image (the image itself is what to choose).
        for (auto it = fs::directory_iterator(input, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::string ext = shown(it->path().extension());
            std::ranges::transform(ext, ext.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
            for (const std::string_view image : {".iso", ".wbfs", ".rvz", ".wia", ".gcz", ".ciso", ".gcm", ".nkit"})
                if (ext == image && it->is_regular_file(ec))
                    return answer(2, "This folder holds a disc image, " + shown(it->path().filename()) +
                                         ", not an extracted disc: choose the image itself (it is unpacked for you), or extract it and choose "
                                         "that folder." + extract);
        }
        return answer(2, "There's no sys/main.dol in this folder: choose the folder you extracted the whole disc into." + extract);
    }
    const auto dol_bytes = read_bytes(dol_path, size_t(kMem1Size) + 0x101);
    if (!dol_bytes)
        return answer(2, std::string("Can't read sys/main.dol in this folder: ") +
                             (opens(dol_path) ? "the drive stopped in the middle of it. Try again, or extract the disc again." : kHeld));
    const auto dol = Dol::parse(*dol_bytes);
    if (!dol) return answer(2, "Can't read sys/main.dol in this folder: " + dol.error() + ". Extract the disc again.");

    // What the disc says it is: its ID and name from sys/boot.bin, its
    // revision from disc/header.bin (Dolphin writes both).
    const std::optional<DiscHeader> boot = read_disc_header(sys / "boot.bin");
    const std::optional<DiscHeader> disc = read_disc_header(input / "disc" / "header.bin");
    const std::optional<DiscHeader>& says = boot ? boot : disc;
    const std::optional<unsigned> revision = disc && (!boot || boot->id == disc->id) ? std::optional(disc->revision) : std::nullopt;

    const KnownBuild* build = nullptr;
    for (const KnownBuild& b : builds)
        if (b.sha256 == dol->sha256) build = &b;
    if (!build) {
        Identity i = answer(3, "");
        if (says) {
            i.title = says->title;
            i.id = says->id;
        }
        if (revision) i.version = std::to_string(*revision);
        if (!says) {
            i.message = "This folder's main.dol isn't a version this download knows (SHA-256 " + dol->sha256 + ")." + for_text;
            return i;
        }
        const KnownBuild* same = nullptr;  // the wanted build of this disc ID
        bool same_game = false;            // a wanted build of this game, another region
        for (const KnownBuild* b : wanted) {
            if (b->disc_id == says->id) same = b;
            if (std::string_view(b->disc_id).substr(0, 3) == std::string_view(says->id).substr(0, 3)) same_game = true;
        }
        if (same) {
            if (revision && *revision != same->revision)
                i.message = std::format("This is {}, disc {} revision {}. This download is for revision {} of that disc.", same->title,
                                        says->id, *revision, same->revision);
            else
                i.message = std::format("This is disc {}, but its main.dol isn't revision {}'s (SHA-256 {}): it may be another revision, or "
                                        "changed or damaged. If your disc is revision {}, extract it again.",
                                        says->id, same->revision, dol->sha256, same->revision);
        } else if (same_game) {
            i.message = other_release(says->id, "") + for_text;
        } else {
            i.message = std::format("This is {} ({}), another game.{}", says->title.empty() ? "a disc" : says->title, says->id,
                                    for_text);
        }
        return i;
    }

    Identity i = answer(0, "");
    i.title = std::string(build->title);
    i.id = std::string(build->disc_id);
    i.version = std::to_string(build->revision);
    if (!boot) {
        i.code = 2;
        i.ok = false;
        i.message = opens(sys / "boot.bin") ? "This folder has the right main.dol but sys/boot.bin is missing or damaged." + extract
                                            : std::string("Can't read sys/boot.bin in this folder: ") + kHeld;
        return i;
    }
    if (boot->id != build->disc_id) {
        i.code = 3;
        i.ok = false;
        i.id = boot->id;
        i.title = boot->title;
        i.version = revision ? std::to_string(*revision) : std::string();
        i.message = std::format("sys/boot.bin says disc {}, but main.dol belongs to {}. Extract both from the same disc.",
                                boot->id, describe(*build));
        return i;
    }
    if (!is_wanted(*build)) {
        i.code = 3;
        i.ok = false;
        i.message = "This is " + describe(*build) + "." + for_text;
        return i;
    }
    // The right main.dol: the game reads the rest of the disc from the folder too.
    const auto fst_path = sys / "fst.bin";
    if (!fs::is_regular_file(fst_path, ec) || !fs::is_directory(qilin::disc_assets(input), ec)) {
        i.code = 2;
        i.ok = false;
        i.message = "This folder has the right main.dol but not the rest of the disc (sys/boot.bin, sys/fst.bin and either files or root): "
                    "extract the whole disc, not only main.dol." + extract;
        return i;
    }
    const auto fst_root = read_bytes(fst_path, 12);
    const uint32_t entries = fst_root && fst_root->size() == 12 ? read_be32(fst_root->data() + 8) : 0;
    const uintmax_t fst_size = fs::file_size(fst_path, ec);
    if (!entries || (*fst_root)[0] != 1 || read_be32(fst_root->data() + 4) != 0 || ec ||
        uint64_t{entries} * 12 > fst_size) {
        i.code = 2;
        i.ok = false;
        i.message = "This folder has the right main.dol but sys/fst.bin is incomplete or malformed." + extract;
        return i;
    }
    if (revision && *revision != build->revision) {
        i.version = std::to_string(*revision);
        i.message = std::format("This is {}, disc {} revision {}. Its main.dol matches revision {} exactly, "
                                "so the port can build it.", build->title, build->disc_id, *revision, build->revision);
        return i;
    }
    i.message = "This is " + describe(*build) + ": the right disc.";
    return i;
}

std::string to_json(const Identity& i) {
    return std::string("{\"ok\": ") + (i.ok ? "true" : "false") + ", \"title\": " + json_string(i.title) + ", \"id\": " + json_string(i.id) +
           ", \"version\": " + json_string(i.version) + ", \"message\": " + json_string(i.message) + "}\n";
}

}  // namespace qilin
