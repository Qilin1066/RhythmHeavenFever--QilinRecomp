// PNG files of RGBA8 pictures for the texture packs (texture_packs.hpp):
// the usual kinds read and all written by png_read.cpp and png_write.cpp, the others by SDL's reader.
#include <SDL3/SDL.h>

#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <new>
#include <string>

#include "capture.hpp"
#include "path.hpp"
#include "png_read.hpp"
#include "png_write.hpp"
#include "texture_packs.hpp"

namespace qilin::rt::gx {

namespace {

bool valid_png_path(const std::filesystem::path& file) {
    return !file.empty() && file.native().find(std::filesystem::path::value_type{}) == std::filesystem::path::string_type::npos;
}

std::filesystem::path png_path(const std::filesystem::path& file) {
#if defined(_WIN32)
    const auto& name = file.native();
    if (name.starts_with(L"\\\\?\\") || name.starts_with(L"\\\\.\\")) return file;
    std::error_code ec;
    auto absolute = std::filesystem::absolute(file, ec).lexically_normal().make_preferred();
    if (ec || absolute.native().size() < 248) return file;
    const auto& full = absolute.native();
    if (full.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + full.substr(2);
    return L"\\\\?\\" + full;
#else
    return file;
#endif
}

using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;
bool encode_png(uint32_t width, uint32_t height, const uint32_t* rgba, std::FILE* staged, std::string& error) {
    std::vector<uint8_t> png;
    try {
        png = qilin::host::png_file(reinterpret_cast<const uint8_t*>(rgba), width, height, true);
    } catch (const std::bad_alloc&) {
        return error = "no memory for the PNG file", false;
    }
    const bool written = std::fwrite(png.data(), 1, png.size(), staged) == png.size();
    if (!written) error = "Could not write complete PNG data";
    return written;
}

}  // namespace

bool save_png(const std::filesystem::path& file, uint32_t width, uint32_t height, const uint32_t* rgba, std::string& error) {
    if (!valid_png_path(file)) return error = "Invalid PNG destination path", false;
    if (width == 0 || height == 0 || width > 16384 || height > 16384) return error = "an empty or too large picture", false;
    if (!rgba) return error = "missing picture pixels", false;
    error.clear();
    const bool ok = qilin::host::replace_capture(png_path(file), [&](std::FILE* staged) { return encode_png(width, height, rgba, staged, error); });
    if (!ok && error.empty()) error = "Could not publish PNG: " + qilin::utf8_path(file);
    return ok;
}


NewPng save_new_png(const std::filesystem::path& requested, uint32_t width, uint32_t height, const uint32_t* rgba, std::string& error) {
    if (!valid_png_path(requested)) return error = "Invalid PNG destination path", NewPng::failed;
    const auto file = png_path(requested);
    const auto existing = [&]() -> std::optional<NewPng> {
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(file, ec);
        if (status.type() == std::filesystem::file_type::not_found) return std::nullopt;
        if (std::filesystem::is_regular_file(status) ||
            (std::filesystem::is_symlink(status) && std::filesystem::is_regular_file(file, ec))) {
            error.clear();
            return NewPng::kept;
        }
        error = "PNG destination is not a regular file: " + qilin::utf8_path(file);
        return NewPng::failed;
    };
    error.clear();
    if (const auto result = existing()) return *result;
    if (!width || !height || width > 16384 || height > 16384) {
        error = "an empty or too large picture";
        return NewPng::failed;
    }
    if (!rgba) {
        error = "missing picture pixels";
        return NewPng::failed;
    }
    const bool saved = qilin::host::write_new_capture(file, [&](std::FILE* staged) { return encode_png(width, height, rgba, staged, error); });
    if (saved) return NewPng::written;
    if (const auto result = existing()) return *result;
    if (error.empty()) error = "Could not publish PNG: " + qilin::utf8_path(file);
    return NewPng::failed;
}
bool load_png(const std::filesystem::path& requested, uint32_t& width, uint32_t& height, std::vector<uint32_t>& rgba,
              std::string& error) {
    if (!valid_png_path(requested)) return error = "Invalid PNG source path", false;
    const auto file = png_path(requested);
    std::error_code file_error;
    if (!std::filesystem::is_regular_file(file, file_error))
        return error = "Cannot read PNG file: " + qilin::utf8_path(file), false;
    const std::unique_ptr<SDL_IOStream, decltype(&SDL_CloseIO)> stream(SDL_IOFromFile(qilin::utf8_path(file).c_str(), "rb"), SDL_CloseIO);
    if (!stream) return error = SDL_GetError(), false;
    const auto size = SDL_GetIOSize(stream.get());
    if (size > std::numeric_limits<int32_t>::max()) return error = "PNG file is larger than 2 GB", false;
    if (size < 24) return error = "invalid PNG file", false;
    uint8_t header[24];
    constexpr uint8_t signature[] = {137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    if (SDL_ReadIO(stream.get(), header, sizeof header) != sizeof header || std::memcmp(header, signature, sizeof signature))
        return error = "invalid PNG header", false;
    const auto be32 = [&](size_t i) {
        return uint32_t{header[i]} << 24 | uint32_t{header[i + 1]} << 16 | uint32_t{header[i + 2]} << 8 | header[i + 3];
    };
    const auto w = be32(16), h = be32(20);
    // At most 8192 a side: one of 16384 took about 5 GB on its way to the GPU (the surface, a
    // converted copy, the pixels and the mipmap chain), enough to end the game on an 8 GB machine.
    if (!w || !h || w > 8192 || h > 8192) return error = "an empty or too large picture (at most 8192 pixels a side)", false;
    if (w > static_cast<uint32_t>(std::numeric_limits<int>::max() / 4) ||
        h > static_cast<uint32_t>(std::numeric_limits<int>::max()) || uint64_t{w} * h > rgba.max_size())
        return error = "PNG dimensions exceed the pixel buffer limits", false;
    if (SDL_SeekIO(stream.get(), 0, SDL_IO_SEEK_SET) != 0) return error = SDL_GetError(), false;
    // The usual kinds, several times as fast; anything else, or a damaged file, is SDL's to read or refuse.
    try {
        std::vector<uint8_t> bytes(static_cast<size_t>(size) + qilin::host::kPngPadding), pixels;
        if (SDL_ReadIO(stream.get(), bytes.data(), static_cast<size_t>(size)) == static_cast<size_t>(size) &&
            qilin::host::png_pixels({bytes.data(), static_cast<size_t>(size)}, w, h, pixels)) {
            rgba.resize(size_t{w} * h);
            std::memcpy(rgba.data(), pixels.data(), pixels.size());
            width = w, height = h;
            error.clear();
            return true;
        }
    } catch (const std::bad_alloc&) {
        return error = "Cannot allocate PNG pixels", false;
    }
    if (SDL_SeekIO(stream.get(), 0, SDL_IO_SEEK_SET) != 0) return error = SDL_GetError(), false;
    Surface loaded(SDL_LoadPNG_IO(stream.get(), false), SDL_DestroySurface);
    if (!loaded) return error = SDL_GetError(), false;
    if (loaded->w != static_cast<int>(w) || loaded->h != static_cast<int>(h))
        return error = "PNG dimensions differ from header", false;
    // SDL_ConvertSurface makes a copy even if the format already matches.
    if (loaded->format != SDL_PIXELFORMAT_RGBA32 || SDL_SurfaceHasColorKey(loaded.get())) {
        Surface converted(SDL_ConvertSurface(loaded.get(), SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
        if (!converted) return error = SDL_GetError(), false;
        loaded = std::move(converted);
    }
    if (!SDL_LockSurface(loaded.get())) return error = SDL_GetError(), false;
    const std::unique_ptr<SDL_Surface, decltype(&SDL_UnlockSurface)> locked(loaded.get(), SDL_UnlockSurface);
    const size_t row_bytes = size_t{w} * sizeof(uint32_t);
    if (!loaded->pixels || loaded->pitch < static_cast<int>(row_bytes))
        return error = "PNG decoder returned an invalid pixel buffer", false;
    try {
        rgba.resize(size_t{w} * h);
    } catch (const std::bad_alloc&) {
        return error = "Cannot allocate PNG pixels", false;
    }
    const auto* row = static_cast<const uint8_t*>(loaded->pixels);
    for (uint32_t y = 0; y < h; ++y)
        std::memcpy(rgba.data() + size_t{y} * w, row + size_t{y} * static_cast<size_t>(loaded->pitch), row_bytes);
    width = w;
    height = h;
    error.clear();
    return true;
}

}  // namespace qilin::rt::gx
