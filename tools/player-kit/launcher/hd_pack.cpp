#include "hd_pack.hpp"

#include <chrono>
#include <system_error>

#include "platform.hpp"

namespace qilin::launcher {
namespace {
namespace fs = std::filesystem;

// Pin the pack authors' PNG release. Its verified archive is the only input to unpack().
constexpr auto kPackUrl = "https://github.com/Borists1/RhythmHeavenFeverHD/releases/download/0.57/PNG.zip";
constexpr auto kPackHash = "65e9e922e79e3b27b9cc79373b9a8dc5b74f171df1e6bde7b6368dc3e196a8e8";

fs::path load_folder(const Kit& kit) {
    return kit.user / "textures" / "load";
}

bool occupied(const fs::path& path) {
    std::error_code ec;
    return fs::symlink_status(long_path(path), ec).type() != fs::file_type::not_found;
}

struct Staging {
    fs::path path;
    ~Staging() {
        std::error_code ignored;
        fs::remove_all(long_path(path), ignored);
    }
};
}  // namespace

bool hd_pack_present(const Kit& kit) {
    return occupied(load_folder(kit) / "SOM");
}

std::expected<void, std::string> install_hd_pack(const Kit& kit, UpdateProgress& progress, const std::atomic<bool>& cancel) {
    progress.received = 0;
    progress.total = hd_pack_bytes;
    progress.verifying = false;
    progress.unpacking = false;
    constexpr auto stopped = "HD texture pack installation stopped.";
    constexpr auto existing = "A SOM entry already exists in textures/load.";
    if (cancel) return std::unexpected(stopped);
    if (hd_pack_present(kit)) return std::unexpected(existing);

    const fs::path load = load_folder(kit);
    std::error_code ec;
    fs::create_directories(long_path(load), ec);
    if (ec) return std::unexpected("Can't create the texture pack folder (" + ec.message() + ").");
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path stage = load.parent_path() / ("hd-pack-" + std::to_string(stamp));
    if (!fs::create_directory(long_path(stage), ec))
        return std::unexpected("Can't reserve a folder for the HD texture pack download.");
    const Staging cleanup{stage};
    const fs::path archive = stage / "PNG.zip";
    const auto downloaded = download(kPackUrl, archive, progress.received, cancel);
    if (!downloaded) return std::unexpected(cancel ? stopped : "HD texture pack download failed (" + downloaded.error() + ").");

    progress.verifying = true;
    const auto size = fs::file_size(long_path(archive), ec);
    if (ec || size != hd_pack_bytes) return std::unexpected("The HD texture pack download has the wrong size.");
    const auto digest = sha256_file(archive, &cancel);
    if (cancel) return std::unexpected(stopped);
    if (!digest) return std::unexpected("Can't verify the HD texture pack download (" + digest.error() + ").");
    if (*digest != kPackHash) return std::unexpected("The HD texture pack checksum did not match.");
    progress.verifying = false;

    const fs::path extracted = stage / "extracted";
    fs::create_directory(long_path(extracted), ec);
    if (ec) return std::unexpected("Can't prepare the HD texture pack for unpacking (" + ec.message() + ").");
    progress.unpacking = true;
    const auto unpacked = unpack(archive, extracted, stage / "unpack.log", &cancel);
    if (cancel) return std::unexpected(stopped);
    if (!unpacked) return std::unexpected("Can't unpack the HD texture pack (" + unpacked.error() + ").");

    const fs::path source = extracted / "SOM";
    if (!fs::is_directory(fs::symlink_status(long_path(source), ec)) || ec)
        return std::unexpected("The HD texture pack is missing its SOM folder.");
    if (cancel) return std::unexpected(stopped);
    if (hd_pack_present(kit)) return std::unexpected(existing);
    fs::rename(long_path(source), long_path(load / "SOM"), ec);
    if (ec) return std::unexpected("Can't install the HD texture pack (" + ec.message() + ").");
    return {};
}

}  // namespace qilin::launcher
