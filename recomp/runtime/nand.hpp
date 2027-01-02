// The console's flash (NAND), as a host folder (nand.cpp). Runtime code: no
// std::format.
#pragma once

#include <filesystem>
#include <string_view>

namespace qilin::rt {

// The game's identity on the flash: its disc ID ("SOMP01"), whose first four
// characters make its title's home directory.
// save_game_code: the game code whose title folder holds the save on the
// host (builds.hpp; empty: the disc's own), so that every region's release
// shares one save. The game still sees its own title's paths.
void init_nand(std::string_view disc_id, std::string_view save_game_code = {});
// The flash's folder on the host (QILIN_NAND, or the data folder's nand);
// empty if there is none.
const std::filesystem::path& nand_root();
// Where the game's save is in it (its title's data folder); empty if there is none.
std::filesystem::path save_home();
// Waits (up to `timeout_ms`) for the saves asynchronous closes are still committing to the disk;
// false if one is still going. The program's ends call it before they exit.
bool finish_nand_commits(unsigned timeout_ms);
// The same for a crash's handler: no lock taken, and never longer than `timeout_ms` (FileWorker::settle).
bool settle_nand_commits(unsigned timeout_ms);

}  // namespace qilin::rt
