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
#include <system_error>

#include "path.hpp"

namespace qilin::rt::gx {

static_assert(std::endian::native == std::endian::little, "pack_hash reads little-endian words: the names must be the same everywhere");

namespace {

constexpr const char* kFormatNames[16] = {"I4", "I8", "IA4", "IA8", "RGB565", "RGB5A3", "RGBA8", nullptr,
                                          "C4", "C8", "C14X2", nullptr, nullptr, nullptr, "CMPR", nullptr};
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

bool parse_pack_name(std::string_view file_name, std::string& canonical) {
    std::string s(file_name);
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (!s.ends_with(".png")) return false;
    s.resize(s.size() - 4);
    std::vector<std::string_view> parts;
    for (size_t at = 0;;) {
        const size_t end = s.find('_', at);
        parts.emplace_back(std::string_view(s).substr(at, end == std::string::npos ? std::string::npos : end - at));
        if (end == std::string::npos) break;
        at = end + 1;
    }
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
    if (parts.size() != 3 && parts.size() != 4) return false;
    uint32_t format = 16;
    for (uint32_t f = 0; f < 16; ++f)
        if (kFormatNames[f] && std::strlen(kFormatNames[f]) == parts[1].size() &&
            std::equal(parts[1].begin(), parts[1].end(), kFormatNames[f], [](char a, char b) { return a == std::tolower(static_cast<unsigned char>(b)); }))
            format = f;
    if (format == 16 || (parts.size() == 4) != has_tlut(format)) return false;
    const auto dimension = [](std::string_view text, unsigned& value) {
        const char* end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, value);
        return parsed.ec == std::errc{} && parsed.ptr == end && value > 0 && value <= 1024;
    };
    unsigned w = 0, h = 0;
    const std::string_view size = parts[2];
    const auto x = size.find('x');
    if (x == size.npos || !dimension(size.substr(0, x), w) || !dimension(size.substr(x + 1), h)) return false;
    uint64_t texture = 0, palette = 0;
    if (!hex(parts[0], texture) || (parts.size() == 4 && !hex(parts[3], palette))) return false;
    canonical = name_of(texture, format, w, h, palette);
    return true;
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
            load_ = asked_load_, dump_ = asked_dump_;
            ++generation_;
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
                if (queue_.empty() && !busy_) idle_.notify_all();
            }

            index_.clear(), ready_.clear(), requested_.clear();
            // The load folder's files named as pack_name names them, in it or
            // in folders in it. (Two for one texture: the first found is used,
            // and both are named in the log.)
            std::error_code ec;
            if (!load_.empty() && std::filesystem::is_directory(load_, ec)) {
                const auto options = std::filesystem::directory_options::skip_permission_denied;
                for (auto it = std::filesystem::recursive_directory_iterator(load_, options, ec);
                     !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
                    if (!it->is_regular_file(ec)) continue;
                    std::string name;
                    if (!parse_pack_name(qilin::utf8_path(it->path().filename()), name)) continue;
                    if (const auto [at, fresh] = index_.emplace(name, it->path()); !fresh) {
                        auto ignored = it->path();
                        if (ignored.lexically_relative(load_).generic_u8string() < at->second.lexically_relative(load_).generic_u8string())
                            std::swap(at->second, ignored);
                        std::fprintf(stderr, "qilin_run: texture packs: using %s; ignoring duplicate %s\n",
                                       qilin::utf8_path(at->second).c_str(), qilin::utf8_path(ignored).c_str());
                    }
                }
                if (ec)
                    std::fprintf(stderr, "qilin_run: texture packs: can't read all of %s: %s\n", qilin::utf8_path(load_).c_str(), ec.message().c_str());
                std::fprintf(stderr, "qilin_run: texture packs: %zu replacements in %s\n", index_.size(), qilin::utf8_path(load_).c_str());
            }
            if (!dump_.empty()) {
                ec.clear();
                std::filesystem::create_directories(dump_, ec);
                if (ec) {
                    std::fprintf(stderr, "qilin_run: texture packs: can't make %s: %s; not dumping\n", qilin::utf8_path(dump_).c_str(),
                                 ec.message().c_str());
                    dump_.clear();
                } else {
                    std::fprintf(stderr, "qilin_run: texture packs: dumping the textures drawn to %s\n", qilin::utf8_path(dump_).c_str());
                }
            }
            return true;
        }
    }
    // Replacements read since: kept for their names (those read for an earlier generation dropped).
    std::vector<std::pair<std::string, std::unique_ptr<PackImage>>> done;
    std::vector<uint64_t> generations;
    {
        const std::lock_guard lock(m_);
        done.swap(done_), generations.swap(done_generation_);
    }
    for (size_t i = 0; i < done.size(); ++i)
        if (generations[i] == generation_ && done[i].second) ready_[done[i].first] = std::move(done[i].second);
    return false;
}

const PackImage* TexturePacks::replacement(const std::string& name, bool mipmapped) {
    if (const auto it = ready_.find(name); it != ready_.end()) return ++replaced_, it->second.get();
    const auto file = index_.find(name);
    if (file == index_.end() || !requested_.insert(name).second) return nullptr;
    {
        const std::lock_guard lock(m_);
        queue_.push_back(Job{generation_, name, file->second, mipmapped, false, 0, 0, {}});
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
        queue_.push_back(Job{dump_generation_, name, dump_ / name, false, true, width, height, std::move(rgba)});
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
        if (load_png(job.file, image->width, image->height, image->pixels, error)) {
            image->levels = job.mipmapped ? std::bit_width(std::max(image->width, image->height)) : 1u;
            if (!mip_chain(image->pixels, image->width, image->height, image->levels)) image->levels = 1;
        } else {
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
