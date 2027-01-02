// Texture packs (texture_packs.hpp): Ridge Racer 7's class, with Billy
// Hatcher's names for GX textures. Runtime code: no std::format.
#include "texture_packs.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <new>
#include <bit>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <system_error>

#include "path.hpp"
#include "qilin/host/dds_read.hpp"

namespace qilin::rt::gx {

static_assert(std::endian::native == std::endian::little, "pack_hash reads little-endian words: the names must be the same everywhere");

namespace {

constexpr const char* kFormatNames[16] = {"I4", "I8", "IA4", "IA8", "RGB565", "RGB5A3", "RGBA8", nullptr,
                                          "C4", "C8", "C14X2", nullptr, nullptr, nullptr, "CMPR", nullptr};
bool is_dds(const std::filesystem::path& file) {
    std::string end = qilin::utf8_path(file.extension());
    for (char& c : end) c = char(std::tolower(static_cast<unsigned char>(c)));
    return end == ".dds";
}
constexpr bool has_tlut(uint32_t format) { return format >= 8 && format <= 10; }

std::string name_of(uint64_t texture, uint32_t format, uint32_t width, uint32_t height, uint64_t tlut) {
    char name[96];
    if (has_tlut(format))
        std::snprintf(name, sizeof name, "%016llx_%s_%ux%u_%016llx.png", static_cast<unsigned long long>(texture), texture_format_name(format).c_str(),
                      width, height, static_cast<unsigned long long>(tlut));
    else
        std::snprintf(name, sizeof name, "%016llx_%s_%ux%u.png", static_cast<unsigned long long>(texture), texture_format_name(format).c_str(), width,
                      height);
    return name;
}

// Seed-zero XXH64 is part of Dolphin's filename format. The native pack hash is independent.
uint64_t dolphin_hash(const uint8_t* data, size_t size) {
    constexpr uint64_t p1 = 11400714785074694791ull, p2 = 14029467366897019727ull, p3 = 1609587929392839161ull;
    constexpr uint64_t p4 = 9650029242287828579ull, p5 = 2870177450012600261ull;
    const auto read64 = [](const uint8_t* p) {
        uint64_t value;
        std::memcpy(&value, p, sizeof value);
        return value;
    };
    const auto round = [=](uint64_t lane, uint64_t word) { return std::rotl(lane + word * p2, 31) * p1; };
    uint64_t hash = p5;
    size_t offset = 0;
    if (size >= 32) {
        std::array<uint64_t, 4> lanes{p1 + p2, p2, 0, 0 - p1};
        while (size - offset >= 32) {
            for (auto& lane : lanes) {
                lane = round(lane, read64(data + offset));
                offset += 8;
            }
        }
        hash = std::rotl(lanes[0], 1) + std::rotl(lanes[1], 7) + std::rotl(lanes[2], 12) + std::rotl(lanes[3], 18);
        for (uint64_t lane : lanes) hash = (hash ^ round(0, lane)) * p1 + p4;
    }
    hash += size;
    while (size - offset >= 8) {
        hash = std::rotl(hash ^ round(0, read64(data + offset)), 27) * p1 + p4;
        offset += 8;
    }
    if (size - offset >= 4) {
        uint32_t word;
        std::memcpy(&word, data + offset, sizeof word);
        hash = std::rotl(hash ^ (word * p1), 23) * p2 + p3;
        offset += 4;
    }
    for (; offset < size; ++offset) hash = std::rotl(hash ^ (data[offset] * p5), 11) * p1;
    hash = (hash ^ (hash >> 33)) * p2;
    hash = (hash ^ (hash >> 29)) * p3;
    return hash ^ (hash >> 32);
}

constexpr bool supported_dolphin_format(uint32_t format) { return format < 16 && kFormatNames[format]; }

// `any_palette`: Dolphin's wildcard for an indexed texture's palette ("$" for its hash), one
// picture whatever TLUT the texture is drawn with.
std::string dolphin_name_of(uint64_t texture, uint32_t format, uint32_t width, uint32_t height, bool mipmapped, uint64_t tlut,
                            bool any_palette = false) {
    char name[96];
    const char* mip = mipmapped ? "_m" : "";
    if (has_tlut(format) && any_palette)
        std::snprintf(name, sizeof name, "tex1_%ux%u%s_%016llx_$_%u.png", width, height, mip, static_cast<unsigned long long>(texture), format);
    else if (has_tlut(format))
        std::snprintf(name, sizeof name, "tex1_%ux%u%s_%016llx_%016llx_%u.png", width, height, mip,
                      static_cast<unsigned long long>(texture), static_cast<unsigned long long>(tlut), format);
    else
        std::snprintf(name, sizeof name, "tex1_%ux%u%s_%016llx_%u.png", width, height, mip, static_cast<unsigned long long>(texture), format);
    return name;
}

// For an odd extent, an output texel covers up to three input texels
// on each axis. Weigh fractional overlaps so the last row and column count.
void downsample_odd_level(const uint8_t* src, uint8_t* dst, uint32_t w, uint32_t h, uint32_t nw, uint32_t nh) {
    const uint64_t area = uint64_t{w} * h;
    for (uint32_t y = 0; y < nh; ++y) {
        const uint32_t top = y * h, bottom = top + h;
        for (uint32_t x = 0; x < nw; ++x) {
            const uint32_t left = x * w, right = left + w;
            std::array<uint64_t, 4> rgba{};
            for (uint32_t sy = top / nh; sy <= (bottom - 1) / nh; ++sy) {
                const uint32_t height = std::min(bottom, (sy + 1) * nh) - std::max(top, sy * nh);
                for (uint32_t sx = left / nw; sx <= (right - 1) / nw; ++sx) {
                    const uint32_t width = std::min(right, (sx + 1) * nw) - std::max(left, sx * nw);
                    const uint64_t weight = uint64_t{width} * height;
                    const uint8_t* pixel = src + (size_t(sy) * w + sx) * 4;
                    for (size_t channel = 0; channel < rgba.size(); ++channel)
                        rgba[channel] += weight * pixel[channel];
                }
            }
            uint8_t* pixel = dst + (size_t(y) * nw + x) * 4;
            for (size_t channel = 0; channel < rgba.size(); ++channel)
                pixel[channel] = static_cast<uint8_t>((rgba[channel] + area / 2) / area);
        }
    }
}

}  // namespace

uint64_t pack_hash(const uint8_t* p, size_t n, uint64_t seed) {
    constexpr uint64_t m = 0x9FB21C651E98DF25ull;
    uint64_t a = seed ^ 0x243F6A8885A308D3ull, b = seed + 0x13198A2E03707344ull, c = ~seed ^ 0xA4093822299F31D0ull, d = seed * m + n;
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
        uint64_t v[4];
        std::memcpy(v, p + i, 32);
        a = (a ^ v[0]) * m, a ^= a >> 29;
        b = (b ^ v[1]) * m, b ^= b >> 29;
        c = (c ^ v[2]) * m, c ^= c >> 29;
        d = (d ^ v[3]) * m, d ^= d >> 29;
    }
    uint64_t h = a ^ std::rotl(b, 16) ^ std::rotl(c, 32) ^ std::rotl(d, 48) ^ n;
    for (; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
    h ^= h >> 33, h *= 0xFF51AFD7ED558CCDull, h ^= h >> 33, h *= 0xC4CEB9FE1A85EC53ull, h ^= h >> 33;  // (MurmurHash3's finaliser)
    return h;
}

std::string texture_format_name(uint32_t format) {
    return format < 16 && kFormatNames[format] ? kFormatNames[format] : "F" + std::to_string(format);
}

std::string pack_name(uint32_t format, uint32_t width, uint32_t height, uint32_t levels, const uint8_t* data, size_t bytes, const uint8_t* tlut,
                      size_t tlut_bytes, uint32_t tlut_format) {
    const uint64_t shape = uint64_t(format) << 56 | uint64_t(levels) << 48 | uint64_t(width) << 24 | height;
    const uint64_t texture = pack_hash(data, bytes, shape);
    const uint64_t palette = has_tlut(format) && tlut ? pack_hash(tlut, tlut_bytes, 0x50414C00u | tlut_format) : 0;
    return name_of(texture, format, width, height, palette);
}

std::string dolphin_pack_name(uint32_t format, uint32_t width, uint32_t height, bool mipmapped,
                              const uint8_t* data, size_t base_bytes, const uint8_t* tlut, size_t tlut_bytes) {
    if (!supported_dolphin_format(format) || !base_bytes) return {};
    uint64_t palette = 0;
    if (has_tlut(format)) {
        if (!tlut) return {};
        unsigned first = format == 10 ? 0x3FFFu : 255u, last = 0;
        // C14X2 (10): big-endian 16-bit texels, the index their low 14 bits, as Dolphin reads
        // them for its names. (Such textures had no Dolphin name, so a pack's were never drawn.)
        const size_t step = format == 10 ? 2 : 1;
        for (size_t i = 0; i + step <= base_bytes; i += step) {
            const unsigned value = format == 10 ? (unsigned{data[i]} << 8 | data[i + 1]) & 0x3FFFu : data[i];
            if (format == 8) {
                first = std::min({first, value >> 4, value & 15});
                last = std::max({last, value >> 4, value & 15});
            } else {
                first = std::min(first, value);
                last = std::max(last, value);
            }
        }
        if (2u * (last + 1) > tlut_bytes) return {};
        palette = dolphin_hash(tlut + 2u * first, 2u * (last - first + 1));
    }
    return dolphin_name_of(dolphin_hash(data, base_bytes), format, width, height, mipmapped, palette);
}

std::string dolphin_pack_name_any_palette(uint32_t format, uint32_t width, uint32_t height, bool mipmapped, const uint8_t* data,
                                          size_t base_bytes) {
    if (!supported_dolphin_format(format) || !has_tlut(format) || !base_bytes) return {};
    return dolphin_name_of(dolphin_hash(data, base_bytes), format, width, height, mipmapped, 0, true);
}

bool parse_pack_name(std::string_view file_name, std::string& canonical) {
    std::string s(file_name);
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (!s.ends_with(".png") && !s.ends_with(".dds")) return false;
    s.resize(s.size() - 4);
    std::vector<std::string_view> parts;
    for (size_t at = 0;;) {
        const size_t end = s.find('_', at);
        parts.emplace_back(std::string_view(s).substr(at, end == std::string::npos ? std::string::npos : end - at));
        if (end == std::string::npos) break;
        at = end + 1;
    }
    // Dolphin's marker for a replacement whose mipmaps are drawn by hand (..._14_arb.png): the
    // same texture, its levels made here. Such files were passed over without a word.
    if (parts.size() > 1 && parts.front() == "tex1" && parts.back() == "arb") parts.pop_back();
    const auto hex = [](std::string_view v, uint64_t& out) {
        if (v.size() != 16) return false;
        out = 0;
        for (char c : v) {
            const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (digit < 0) return false;
            out = out << 4 | unsigned(digit);
        }
        return true;
    };
    const auto number = [](std::string_view text, unsigned& value) {
        const char* end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, value);
        return parsed.ec == std::errc{} && parsed.ptr == end;
    };
    const auto dimensions = [&](std::string_view size, unsigned& w, unsigned& h) {
        const auto x = size.find('x');
        return x != size.npos && number(size.substr(0, x), w) && number(size.substr(x + 1), h) && w > 0 && h > 0 && w <= 1024 && h <= 1024;
    };
    unsigned w = 0, h = 0;
    uint64_t texture = 0, palette = 0;
    if (parts[0] == "tex1") {
        if (parts.size() < 4 || !dimensions(parts[1], w, h)) return false;
        const bool mipmapped = parts[2] == "m";
        const size_t hash_part = mipmapped ? 3 : 2;
        unsigned format = 0;
        if (!number(parts.back(), format) || !supported_dolphin_format(format)) return false;
        if (parts.size() != hash_part + (has_tlut(format) ? 3 : 2) || !hex(parts[hash_part], texture)) return false;
        const bool any_palette = has_tlut(format) && parts[hash_part + 1] == "$";
        if (has_tlut(format) && !any_palette && !hex(parts[hash_part + 1], palette)) return false;
        canonical = dolphin_name_of(texture, format, w, h, mipmapped, palette, any_palette);
        return true;
    }
    if (parts.size() != 3 && parts.size() != 4) return false;
    uint32_t format = 16;
    for (uint32_t f = 0; f < 16; ++f)
        if (kFormatNames[f] && std::strlen(kFormatNames[f]) == parts[1].size() &&
            std::equal(parts[1].begin(), parts[1].end(), kFormatNames[f], [](char a, char b) { return a == std::tolower(static_cast<unsigned char>(b)); }))
            format = f;
    if (format == 16 || (parts.size() == 4) != has_tlut(format)) return false;
    if (!dimensions(parts[2], w, h)) return false;
    if (!hex(parts[0], texture) || (parts.size() == 4 && !hex(parts[3], palette))) return false;
    canonical = name_of(texture, format, w, h, palette);
    return true;
}

bool load_dds(const std::filesystem::path& file, uint32_t& width, uint32_t& height, std::vector<uint32_t>& rgba, std::string& error) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) return error = "it can't be opened: " + ec.message(), false;
    if (size > (uint64_t{1} << 30)) return error = "it is larger than 1 GB", false;
    std::ifstream in(file, std::ios::binary);
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (!in || !in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) return error = "it can't be read", false;
    // (A side as long as a PNG's may be, looked at before its pixels are made: load_png.)
    const auto side = [&](size_t at) { return uint32_t{bytes[at]} | uint32_t{bytes[at + 1]} << 8 | uint32_t{bytes[at + 2]} << 16 | uint32_t{bytes[at + 3]} << 24; };
    if (bytes.size() >= 20 && (side(12) > 8192 || side(16) > 8192)) return error = "a too large picture (at most 8192 pixels a side)", false;
    return qilin::host::dds_pixels(bytes, width, height, rgba, error);
}

bool mip_chain(std::vector<uint32_t>& px, uint32_t width, uint32_t height, uint32_t levels) {
    size_t total = size_t{width} * height;
    for (uint32_t l = 1; l < levels; ++l)
        total += size_t{std::max(width >> l, 1u)} * std::max(height >> l, 1u);
    try {
        px.resize(total);
    } catch (const std::bad_alloc&) {
        return false;
    }
    size_t from = 0;
    for (uint32_t l = 1; l < levels; ++l) {
        const uint32_t w = std::max(width >> (l - 1), 1u), h = std::max(height >> (l - 1), 1u);
        const uint32_t nw = std::max(w / 2, 1u), nh = std::max(h / 2, 1u);
        const size_t to = from + size_t{w} * h;
        if ((w > 1 && w % 2) || (h > 1 && h % 2)) {
            const auto* input = reinterpret_cast<const uint8_t*>(px.data() + from);
            auto* output = reinterpret_cast<uint8_t*>(px.data() + to);
            downsample_odd_level(input, output, w, h, nw, nh);
            from = to;
            continue;
        }
        for (uint32_t y = 0; y < nh; ++y)
            for (uint32_t x = 0; x < nw; ++x) {
                uint32_t sum[4] = {};
                for (uint32_t dy = 0; dy < 2; ++dy)
                    for (uint32_t dx = 0; dx < 2; ++dx) {
                        const uint32_t v = px[from + size_t{std::min(2 * y + dy, h - 1)} * w + std::min(2 * x + dx, w - 1)];
                        for (unsigned k = 0; k < 4; ++k) sum[k] += v >> (8 * k) & 0xffu;
                    }
                uint32_t v = 0;
                for (unsigned k = 0; k < 4; ++k) v |= ((sum[k] + 2) / 4) << (8 * k);
                px[to + size_t{y} * nw + x] = v;
            }
        from = to;
    }
    return true;
}

TexturePacks::TexturePacks() : thread_([this] { run(); }) {}

TexturePacks::~TexturePacks() {
    {
        const std::lock_guard lock(m_);
        // Finish requested dumps before joining; obsolete loads need no shutdown I/O.
        std::erase_if(queue_, [](const Job& job) { return !job.save; });
        stop_ = true;
    }
    work_.notify_all();
    thread_.join();
}

void TexturePacks::configure(const std::filesystem::path& load, const std::filesystem::path& dump) {
    const std::lock_guard lock(asked_m_);
    if (load == asked_load_ && dump == asked_dump_) return;  // (the same as asked before: nothing to do)
    if (dump != asked_dump_) {
        const std::lock_guard jobs(m_);
        ++dump_generation_;
        failed_dumps_.clear();
        std::erase_if(queue_, [this](const Job& job) {
            if (!job.save) return false;
            dump_bytes_ -= job.pixels.capacity() * sizeof(uint32_t);
            return true;
        });
        dump_config_changed_ = true;
        idle_.notify_all();
    }
    asked_load_ = load, asked_dump_ = dump, asked_ = true;
}

void TexturePacks::reload() {
    const std::lock_guard lock(asked_m_);
    asked_ = true;
    retry_failed_dumps_ = true;
}

bool TexturePacks::update() {
    {
        const std::lock_guard lock(asked_m_);
        if (asked_) {
            asked_ = false;
            if (dump_config_changed_) {
                dumped_.clear();
                dump_config_changed_ = false;
            }
            const bool same_load = load_ == asked_load_;
            load_ = asked_load_, dump_ = asked_dump_;
            ++generation_;
            const bool look = !load_.empty() || !dump_.empty();
            // A reload makes pending replacements obsolete. Keep queued saves for the current dump folder.
            // Stop spending I/O and decode time on the old load generation.
            {
                const std::lock_guard jobs(m_);
                if (retry_failed_dumps_) {
                    for (const auto& name : failed_dumps_) dumped_.erase(name);
                    failed_dumps_.clear();
                    retry_failed_dumps_ = false;
                }
                std::erase_if(queue_, [generation = generation_](const Job& job) { return !job.save && job.generation != generation; });
                indexed_.reset();  // (one read for an earlier change)
                // The folders on the worker, first: the walk of a pack of thousands of files (on a slow
                // or sleeping disk, or a network folder) held up the game's frame here, at the start and
                // at each Reload. The dump folder is made there too, before the dumps queued after it.
                Job index{generation_, {}, load_, false, false, 0, 0, {}, true, dump_};
                if (look) queue_.push_front(std::move(index));
                if (queue_.empty() && !busy_) idle_.notify_all();
            }
            if (look) work_.notify_one();
            ready_.clear(), requested_.clear();
            // A reload of the same folder keeps the index in use until the new one is read (its
            // replacements go on being found meanwhile); another folder's is dropped at once.
            in_use_.store(0, std::memory_order_relaxed);
            if (!same_load || load_.empty()) {
                index_.clear();
                found_.store(0, std::memory_order_relaxed);
                has_dolphin_names_ = false;
            }
            return true;
        }
    }
    // The index read since, and the replacements read since: kept for their names (those read for
    // an earlier generation dropped).
    std::unique_ptr<Index> fresh;
    std::vector<std::pair<std::string, std::unique_ptr<PackImage>>> done;
    std::vector<uint64_t> generations;
    {
        const std::lock_guard lock(m_);
        fresh = std::move(indexed_);
        done.swap(done_), generations.swap(done_generation_);
    }
    if (fresh && fresh->generation == generation_) {
        bool changed = false;
        if (fresh->dump_failed && !dump_.empty()) dump_.clear(), changed = true;  // (said by the worker)
        if (fresh->names != index_ || fresh->dolphin != has_dolphin_names_) {
            index_ = std::move(fresh->names);
            found_.store(index_.size(), std::memory_order_relaxed);
            has_dolphin_names_ = fresh->dolphin;
            changed = true;
        }
        if (changed) {
            // Every texture looked at again, with the new names; what was read or asked for under
            // the old ones dropped.
            ++generation_;
            ready_.clear(), requested_.clear();
            const std::lock_guard jobs(m_);
            std::erase_if(queue_, [generation = generation_](const Job& job) { return !job.save && job.generation != generation; });
            if (queue_.empty() && !busy_) idle_.notify_all();
            return true;
        }
    }
    for (size_t i = 0; i < done.size(); ++i)
        if (generations[i] == generation_ && done[i].second) ready_[done[i].first] = std::move(done[i].second);
    in_use_.store(ready_.size(), std::memory_order_relaxed);
    return false;
}

// The worker's: the load folder's native or Dolphin PNG names, in it or in folders in it (two for one
// texture: the first in name order is used, and both are named in the log), and the dump folder made.
void TexturePacks::read_index(const std::filesystem::path& load, const std::filesystem::path& dump, Index& out) {
    std::error_code ec;
    if (!load.empty() && std::filesystem::is_directory(load, ec)) {
        const auto options = std::filesystem::directory_options::skip_permission_denied;
        for (auto it = std::filesystem::recursive_directory_iterator(load, options, ec);
             !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            std::string name;
            if (!parse_pack_name(qilin::utf8_path(it->path().filename()), name)) continue;
            out.dolphin |= name.starts_with("tex1_");
            if (const auto [at, fresh] = out.names.emplace(name, it->path()); !fresh) {
                auto ignored = it->path();
                if (ignored.lexically_relative(load).generic_string<std::filesystem::path::value_type>() <
                    at->second.lexically_relative(load).generic_string<std::filesystem::path::value_type>())
                    std::swap(at->second, ignored);
                std::fprintf(stderr, "qilin_run: texture packs: using %s; ignoring duplicate %s\n", qilin::utf8_path(at->second).c_str(),
                             qilin::utf8_path(ignored).c_str());
            }
        }
        if (ec) std::fprintf(stderr, "qilin_run: texture packs: can't read all of %s: %s\n", qilin::utf8_path(load).c_str(), ec.message().c_str());
        std::fprintf(stderr, "qilin_run: texture packs: %zu replacements in %s\n", out.names.size(), qilin::utf8_path(load).c_str());
    }
    if (!dump.empty()) {
        ec.clear();
        std::filesystem::create_directories(dump, ec);
        if (ec) {
            std::fprintf(stderr, "qilin_run: texture packs: can't make %s: %s; not dumping\n", qilin::utf8_path(dump).c_str(), ec.message().c_str());
            out.dump_failed = true;
        } else {
            std::fprintf(stderr, "qilin_run: texture packs: dumping the textures drawn to %s\n", qilin::utf8_path(dump).c_str());
        }
    }
}

const PackImage* TexturePacks::replacement(const std::string& name, bool mipmapped) {
    if (const auto it = ready_.find(name); it != ready_.end()) return ++replaced_, it->second.get();
    const auto file = index_.find(name);
    if (file == index_.end() || !requested_.insert(name).second) return nullptr;
    {
        const std::lock_guard lock(m_);
        queue_.push_back(Job{generation_, name, file->second, mipmapped, false, 0, 0, {}, false, {}});
    }
    work_.notify_one();
    return nullptr;
}

void TexturePacks::dump(const std::string& name, uint32_t width, uint32_t height, std::vector<uint32_t> rgba) {
    const std::lock_guard asked(asked_m_);
    if (dump_config_changed_) return;
    if (!want_dump(name) || !width || !height || rgba.size() != uint64_t(width) * height) return;

    static constexpr size_t kDumpBacklog = size_t{64} << 20;
    const size_t bytes = rgba.capacity() * sizeof(uint32_t);
    {
        const std::lock_guard lock(m_);
        // A single large snapshot can still be written when the queue is empty.
        if (dump_bytes_ && (dump_bytes_ >= kDumpBacklog || bytes > kDumpBacklog - dump_bytes_)) return;
        dumped_.insert(name);
        queue_.push_back(Job{dump_generation_, name, dump_ / name, false, true, width, height, std::move(rgba), false, {}});
        dump_bytes_ += bytes;
    }
    work_.notify_one();
}

void TexturePacks::wait_idle() {
    std::unique_lock lock(m_);
    idle_.wait(lock, [&] { return queue_.empty() && !busy_; });
}

void TexturePacks::run() {
    for (;;) {
        Job job;
        {
            std::unique_lock lock(m_);
            busy_ = false;
            if (queue_.empty()) idle_.notify_all();
            work_.wait(lock, [&] { return stop_ || !queue_.empty(); });
            if (stop_ && queue_.empty()) return;
            job = std::move(queue_.front());
            queue_.pop_front();
            busy_ = true;
        }
        if (job.index) {
            auto index = std::make_unique<Index>();
            index->generation = job.generation;
            try {  // (out of memory: no index, rather than the program ended)
                read_index(job.file, job.dump, *index);
            } catch (const std::exception& e) {
                std::fprintf(stderr, "qilin_run: texture packs: %s can't be indexed: %s\n", qilin::utf8_path(job.file).c_str(), e.what());
                index->names.clear();
            }
            const std::lock_guard lock(m_);
            if (!indexed_ || indexed_->generation <= index->generation) indexed_ = std::move(index);
            continue;
        }
        std::string error;
        if (job.save) {
            // (A file already there is kept: a pack's author may have edited it in place.)
            const bool failed = save_new_png(job.file, job.width, job.height, job.pixels.data(), error) == NewPng::failed;
            if (failed)
                std::fprintf(stderr, "qilin_run: texture packs: %s can't be written: %s\n", qilin::utf8_path(job.file).c_str(), error.c_str());
            const size_t bytes = job.pixels.capacity() * sizeof(uint32_t);
            std::vector<uint32_t>().swap(job.pixels);
            const std::lock_guard lock(m_);
            dump_bytes_ -= bytes;
            // An in-flight failure from an old folder must not reopen a dump in the new one.
            if (failed && job.generation == dump_generation_) failed_dumps_.push_back(std::move(job.name));
            continue;
        }
        auto image = std::make_unique<PackImage>();
        bool loaded = false;
        try {  // (out of memory here ended the program with no word, and left wait_idle waiting)
            loaded = (is_dds(job.file) ? load_dds : load_png)(job.file, image->width, image->height, image->pixels, error);
            if (loaded) {
                image->levels = job.mipmapped ? std::bit_width(std::max(image->width, image->height)) : 1u;
                if (!mip_chain(image->pixels, image->width, image->height, image->levels)) image->levels = 1;
            }
        } catch (const std::bad_alloc&) {
            loaded = false, error = "not enough memory for it";
            std::vector<uint32_t>().swap(image->pixels);
        }
        if (!loaded) {
            // (Null: the game's own texture stays.)
            std::fprintf(stderr, "qilin_run: texture packs: %s can't be read: %s; the game's own texture is drawn\n", qilin::utf8_path(job.file).c_str(),
                         error.c_str());
            image.reset();
        }
        const std::lock_guard lock(m_);
        done_.emplace_back(std::move(job.name), std::move(image));
        done_generation_.push_back(job.generation);
    }
}

}  // namespace qilin::rt::gx
