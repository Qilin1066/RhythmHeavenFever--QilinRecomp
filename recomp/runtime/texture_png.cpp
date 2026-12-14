// PNG files of RGBA8 pictures for the texture packs (texture_packs.hpp):
// SDL 3.4's own reader and writer, as Ridge Racer 7's host/image.cpp.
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
#include "texture_packs.hpp"

namespace qilin::rt::gx {

namespace {

struct PngOutput {
    std::FILE* file;
    bool complete = true;
};

size_t SDLCALL write_png(void* context, const void* data, size_t size, SDL_IOStatus* status) {
    auto& output = *static_cast<PngOutput*>(context);
    const auto written = std::fwrite(data, 1, size, output.file);
    if (written != size) {
        output.complete = false;
        *status = SDL_IO_STATUS_ERROR;
        SDL_SetError("Could not write complete PNG data");
    }
    return written;
}

}  // namespace

bool save_png(const std::filesystem::path& file, uint32_t width, uint32_t height, const uint32_t* rgba, std::string& error) {
    if (width == 0 || height == 0 || width > 16384 || height > 16384) return error = "an empty or too large picture", false;
    if (!rgba) return error = "missing picture pixels", false;
    const std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> s(SDL_CreateSurfaceFrom(static_cast<int>(width), static_cast<int>(height), SDL_PIXELFORMAT_RGBA32, const_cast<uint32_t*>(rgba),
                                           static_cast<int>(width * 4)), SDL_DestroySurface);
    if (!s) return error = SDL_GetError(), false;
    error.clear();
    const bool ok = qilin::host::replace_capture(file, [&](std::FILE* staged) {
        SDL_IOStreamInterface writer;
        SDL_INIT_INTERFACE(&writer);
        writer.write = write_png;
        PngOutput output{staged};
        auto* stream = SDL_OpenIO(&writer, &output);
        const bool encoded = stream && SDL_SavePNG_IO(s.get(), stream, true) && output.complete;
        if (!encoded) error = SDL_GetError();
        return encoded;
    });
    if (!ok && error.empty()) error = "Could not publish PNG: " + qilin::utf8_path(file);
    return ok;
}


NewPng save_new_png(const std::filesystem::path& file, uint32_t width, uint32_t height, const uint32_t* rgba, std::string& error) {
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
    const std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> surface(
        SDL_CreateSurfaceFrom(static_cast<int>(width), static_cast<int>(height), SDL_PIXELFORMAT_RGBA32,
                              const_cast<uint32_t*>(rgba), static_cast<int>(width * 4)), SDL_DestroySurface);
    if (!surface) {
        error = SDL_GetError();
        return NewPng::failed;
    }
    const bool saved = qilin::host::write_new_capture(file, [&](std::FILE* staged) {
        SDL_IOStreamInterface writer;
        SDL_INIT_INTERFACE(&writer);
        writer.write = write_png;
        PngOutput output{staged};
        auto* stream = SDL_OpenIO(&writer, &output);
        const bool encoded = stream && SDL_SavePNG_IO(surface.get(), stream, true) && output.complete;
        if (!encoded) error = SDL_GetError();
        return encoded;
    });
    if (saved) return NewPng::written;
    if (const auto result = existing()) return *result;
    if (error.empty()) error = "Could not publish PNG: " + qilin::utf8_path(file);
    return NewPng::failed;
}
bool load_png(const std::filesystem::path& file, uint32_t& width, uint32_t& height, std::vector<uint32_t>& rgba,
              std::string& error) {
    std::error_code file_error;
    if (!std::filesystem::is_regular_file(file, file_error))
        return error = "Cannot read PNG file: " + qilin::utf8_path(file), false;
    const std::unique_ptr<SDL_IOStream, decltype(&SDL_CloseIO)> stream(SDL_IOFromFile(qilin::utf8_path(file).c_str(), "rb"), SDL_CloseIO);
    if (!stream) return error = SDL_GetError(), false;
    const auto size = SDL_GetIOSize(stream.get());
    if (size < 24) return error = "invalid PNG file", false;
    uint8_t header[24];
    constexpr uint8_t signature[] = {137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    if (SDL_ReadIO(stream.get(), header, sizeof header) != sizeof header || std::memcmp(header, signature, sizeof signature))
        return error = "invalid PNG header", false;
    const auto be32 = [&](size_t i) {
        return uint32_t{header[i]} << 24 | uint32_t{header[i + 1]} << 16 | uint32_t{header[i + 2]} << 8 | header[i + 3];
    };
    const auto w = be32(16), h = be32(20);
    if (!w || !h || w > 16384 || h > 16384) return error = "an empty or too large picture", false;
    if (w > static_cast<uint32_t>(std::numeric_limits<int>::max() / 4) ||
        h > static_cast<uint32_t>(std::numeric_limits<int>::max()) || uint64_t{w} * h > rgba.max_size())
        return error = "PNG dimensions exceed the pixel buffer limits", false;
    if (SDL_SeekIO(stream.get(), 0, SDL_IO_SEEK_SET) != 0) return error = SDL_GetError(), false;
    using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;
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
