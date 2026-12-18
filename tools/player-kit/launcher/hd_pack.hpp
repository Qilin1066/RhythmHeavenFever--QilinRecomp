#pragma once

#include "update.hpp"

namespace qilin::launcher {

inline constexpr std::uint64_t hd_pack_bytes = 220510287;

bool hd_pack_present(const Kit& kit);
std::expected<void, std::string> install_hd_pack(const Kit& kit, UpdateProgress& progress, const std::atomic<bool>& cancel);

}  // namespace qilin::launcher
