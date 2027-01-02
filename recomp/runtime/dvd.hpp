// The disc, from a folder Dolphin's "Extract Entire Disc" wrote (sys/ and
// files/). Runtime code: no std::format.
#pragma once

#include <filesystem>

namespace qilin::rt {

// Reads sys/fst.bin under `root`. False, with the reason on stderr, if it
// isn't an extracted disc.
bool open_disc(const std::filesystem::path& root);
// The player's own files in place of the disc's, from now on: each file under `folder` whose path there is one of the
// disc's (in any case), or is one below a folder of its own (<mod>/<the disc's path>). Of two for one file, the later
// in name order plays. How many are used; 0 too where there is no such folder. After open_disc, before the game runs.
size_t use_mods(const std::filesystem::path& folder);
// The size of the disc's file table (sys/fst.bin), which a console's
// apploader loads to the top of MEM1, below which the arena ends; 0 without
// a disc.
uint32_t disc_fst_size();

}  // namespace qilin::rt
