// The library plan: which code is lifted, which is replaced by native code
// at its API, and which is dropped. The address ranges are each build's
// (builds.hpp; the PAL build's are the table in docs/code-analysis.md: keep
// the two in step); the per-function and per-unit exceptions here are by
// name, so they hold for every build.
//
// `qilin lift --runtime` uses it: a function on the replaced or dropped side
// becomes a call into the runtime's registry of native functions instead of
// lifted code, unless it is named in lift_anyway().
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "builds.hpp"  // Plan, Library, library_at

namespace qilin {

// Functions inside replaced libraries that are lifted all the same: software
// with no hardware under it, which the runtime calls or lifted code needs
// exactly as the SDK wrote it. By name (the decomp's) or by whole translation
// unit ("revolution/os/OSMutex.c"), so no address list is kept here.
// native_anyway() names the exceptions inside a lifted unit.
bool lift_anyway(std::string_view name);
std::span<const std::string_view> lift_anyway_names();
bool lift_unit(std::string_view unit);
std::span<const std::string_view> lift_unit_names();
bool native_anyway(std::string_view name);
std::span<const std::string_view> native_anyway_names();

// What to do with the function at `addr` named `name` in `unit` ("" if
// unknown), in the runtime's lift of `build`: lift it, or call native code.
// Nullopt if `addr` is in no library of the build's plan.
std::optional<Plan> runtime_plan(const Build& build, uint32_t addr, std::string_view name, std::string_view unit);

// The symbol list tools/analysis/port_symbols.py writes
// ("name = .text:0x80038314; // ... unit:revolution/os/OS.c"): address ->
// name and translation unit. Throws std::runtime_error with the reason if
// the file can't be read or holds no symbols.
struct SymbolInfo {
    std::string name, unit;  // unit: "" if the line has none
};
std::map<uint32_t, SymbolInfo> load_symbols(const std::filesystem::path& path);

}  // namespace qilin
