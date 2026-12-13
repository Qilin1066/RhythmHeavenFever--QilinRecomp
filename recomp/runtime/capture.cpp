// PNG and tar, the little of each a capture needs (capture.hpp).
#include "capture.hpp"
#include "staged_file.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <ctime>
#include <fstream>

namespace qilin::host {

namespace {
uint32_t crc32(const uint8_t* p, size_t n) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}
void put32(std::vector<uint8_t>& v, uint32_t x) {
    for (int s = 24; s >= 0; s -= 8) v.push_back(uint8_t(x >> s));
}
void chunk(std::vector<uint8_t>& png, const char* type, const std::vector<uint8_t>& data) {
    put32(png, uint32_t(data.size()));
    const size_t from = png.size();
    png.insert(png.end(), type, type + 4);
    png.insert(png.end(), data.begin(), data.end());
    put32(png, crc32(png.data() + from, png.size() - from));
}
}  // namespace

std::vector<uint8_t> png_rgb(std::span<const uint8_t> rgba, uint32_t width, uint32_t height) {
    constexpr uint32_t max_chunk = 0x7FFFFFFF;
    constexpr uint32_t block_size = 65535;
    if (!width || !height || width > max_chunk || height > max_chunk) return {};
    const uint64_t raw_size = (uint64_t{width} * 3 + 1) * height;
    const uint64_t z_size = raw_size + (raw_size / block_size + (raw_size % block_size != 0)) * 5 + 6;
    if (z_size > max_chunk || uint64_t{width} * height * 4 != rgba.size()) return {};
    std::vector<uint8_t> png = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};  // "\x89PNG", CR LF, ^Z, LF
    constexpr size_t framing_bytes = 8 + 3 * 12 + 13;
    if (z_size + framing_bytes > png.max_size()) return {};
    png.reserve(static_cast<size_t>(z_size + framing_bytes));
    std::vector<uint8_t> header;
    put32(header, width), put32(header, height);
    header.insert(header.end(), {8, 2, 0, 0, 0});  // 8 bits a channel, RGB, deflate, the one filter set, not interlaced
    chunk(png, "IHDR", header);
    // Write the stored zlib blocks directly into IDAT, buffering one RGB row
    // rather than keeping both a full unfiltered image and a second zlib stream.
    const size_t stride = size_t{width} * 3 + 1;
    constexpr size_t kAdlerBatch = 5552;
    size_t remaining = static_cast<size_t>(raw_size), block_left = 0;
    put32(png, static_cast<uint32_t>(z_size));
    const size_t idat = png.size();
    png.insert(png.end(), {'I', 'D', 'A', 'T', 0x78, 0x01});
    std::vector<uint8_t> row(stride);
    uint32_t a = 1, b = 0;
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* line = rgba.data() + size_t{y} * width * 4;
        uint8_t* out = row.data() + 1;  // first byte is filter 0
        for (uint32_t x = 0; x < width; ++x, out += 3, line += 4) out[0] = line[0], out[1] = line[1], out[2] = line[2];
        for (size_t i = 0; i < stride;) {
            if (!block_left) {
                block_left = std::min<size_t>(remaining, block_size);
                remaining -= block_left;
                png.insert(png.end(), {uint8_t(remaining == 0), uint8_t(block_left), uint8_t(block_left >> 8),
                                       uint8_t(~block_left), uint8_t(~block_left >> 8)});
            }
            const size_t count = std::min({stride - i, block_left, kAdlerBatch});
            png.insert(png.end(), row.data() + i, row.data() + i + count);
            block_left -= count;
            const size_t end = i + count;
            for (; i < end; ++i) a += row[i], b += a;
            a %= 65521, b %= 65521;
        }
    }
    put32(png, b << 16 | a);
    put32(png, crc32(png.data() + idat, png.size() - idat));
    chunk(png, "IEND", {});
    return png;
}

TarWriter::TarWriter(const std::filesystem::path& file) : file_(file) {
    if (file_.empty()) return;
    out_ = qilin::rt::open_staged_output(file_, temporary_);
    ok_ = out_ != nullptr;
}

TarWriter::~TarWriter() {
    if (!out_) return;
    std::fclose(out_);  // never closed: not a whole archive
    std::error_code ec;
    std::filesystem::remove(temporary_, ec);
}

bool TarWriter::write_header(const std::string& name, uint64_t size) {
    constexpr uint64_t max_octal = (uint64_t{1} << 33) - 1;
    if (name.empty() || name.size() > 99 || size > max_octal) return false;
    for (const unsigned char c : name)
        if (c < 0x20 || c == 0x7f || c == '\\' || c == ':') return false;
    std::string_view components(name);
    for (;;) {
        const auto slash = components.find('/');
        const auto component = components.substr(0, slash);
        if (component.empty() || component == "." || component == "..") return false;
        if (slash == components.npos) break;
        components.remove_prefix(slash + 1);
    }
    char h[512] = {};
    std::memcpy(h, name.data(), name.size());
    std::snprintf(h + 100, 8, "%07o", 0644u);
    std::snprintf(h + 108, 8, "%07o", 0u);
    std::snprintf(h + 116, 8, "%07o", 0u);
    std::snprintf(h + 124, 12, "%011llo", static_cast<unsigned long long>(size));
    const auto seconds = static_cast<uint64_t>(std::time(nullptr));
    std::snprintf(h + 136, 12, "%011llo", static_cast<unsigned long long>(seconds <= max_octal ? seconds : 0));
    std::memset(h + 148, 0x20, 8);  // the checksum's own field counts as spaces
    h[156] = 0x30;                  // "0": a file
    std::memcpy(h + 257, "ustar", 6);
    h[263] = h[264] = 0x30;
    unsigned sum = 0;
    for (const char c : h) sum += static_cast<unsigned char>(c);
    std::snprintf(h + 148, 7, "%06o", sum);
    h[155] = 0x20;
    return std::fwrite(h, 1, sizeof h, out_) == sizeof h;
}

bool TarWriter::write_padding(uint64_t size) {
    static const char zeros[512] = {};
    const size_t pad = static_cast<size_t>((512 - size % 512) % 512);
    return pad == 0 || std::fwrite(zeros, 1, pad, out_) == pad;
}

void TarWriter::add(const std::string& name, const void* data, size_t size) {
    ok_ = ok_ && (!size || data) && write_header(name, size) &&
        (size == 0 || std::fwrite(data, 1, size, out_) == size) && write_padding(size);
}

bool TarWriter::add_file(const std::string& name, const std::filesystem::path& file) {
    if (!ok_) return false;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) return false;
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const std::streamoff end = in.tellg();
    if (end < 0) return false;
    in.seekg(0);
    if (!in) return false;
    const auto size = static_cast<uint64_t>(end);
    ok_ = write_header(name, size);
    std::array<char, 65536> buffer;
    for (uint64_t remaining = size; ok_ && remaining;) {
        const size_t count = static_cast<size_t>(std::min<uint64_t>(remaining, buffer.size()));
        in.read(buffer.data(), static_cast<std::streamsize>(count));
        ok_ = in && std::fwrite(buffer.data(), 1, count, out_) == count;
        remaining -= count;
    }
    ok_ = ok_ && write_padding(size);
    return ok_;
}

bool TarWriter::close() {
    if (!out_) return false;
    static const char zeros[1024] = {};
    ok_ = ok_ && std::fwrite(zeros, 1, sizeof zeros, out_) == sizeof zeros && qilin::rt::sync_output(out_);
    ok_ = std::fclose(out_) == 0 && ok_;
    out_ = nullptr;
    std::error_code ec;
    if (ok_) std::filesystem::rename(temporary_, file_, ec);
    ok_ = ok_ && !ec;
    if (!ok_) std::filesystem::remove(temporary_, ec);
    return ok_;
}

}  // namespace qilin::host
