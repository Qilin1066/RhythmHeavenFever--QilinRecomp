// The save history: the five latest copies of each save on the console's
// (and the last of each of the seven days before them)
// flash (nand.cpp) from before it was changed or deleted, kept beside the
// flash's folder in <its parent>/save-backups/<path>.history/<time>.bak, and
// a chosen one put back at the next start (the settings menu's Save
// recovery). Wii Sports/Play's and Punch-Out!!'s. `nand` is the flash's
// folder throughout. Runtime code: no std::format.
#pragma once
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace qilin::rt {

struct SaveBackup {
    std::filesystem::path file;
    std::string label;  // "Game save: <file> / <date> <time>"
};
// A copy of `file` (under `nand`) into its history, those no longer kept removed.
bool backup_save(const std::filesystem::path& nand, const std::filesystem::path& file, std::string& error);
// Before a file is written or a file or folder deleted: each file in it kept
// (not /tmp's, the game's staging, nor an empty one). False, with the reason, if one can't be:
// then the change isn't made.
bool keep_before_change(const std::filesystem::path& nand, const std::filesystem::path& path, std::string& error);
// The system's error behind keep_before_change's last failure on this thread (none for one of its
// own checks): a full disk is no_space_on_device.
std::error_code keep_before_change_error();
// Every backup, newest first.
std::vector<SaveBackup> save_backups(const std::filesystem::path& nand);
// A restore is asked for now (restore-save.txt beside the flash's folder) and
// carried out at the next start, before the game opens a file; the save it
// replaces goes into the history first. A request that can't be carried out
// is set aside (restore-save.failed.txt) and the error given. apply_save_restore
// also removes backup copies a crash cut short (<name>.bak.tmp untouched for ten minutes).
// Cancel any unfinished restore before choosing another backup.
bool request_save_restore(const std::filesystem::path& nand, const std::filesystem::path& backup, std::string& error);
bool apply_save_restore(const std::filesystem::path& nand, std::string& error);
// Pending selections live beside the save history (`folder`: the flash's
// folder's parent). A restore already claimed by startup is kept separately
// and is never removed by cancellation. cancel_save_restore takes the flash's
// folder, as the calls above do, and removes a prepared restore's stage in it.
bool save_restore_pending(const std::filesystem::path& folder);
bool cancel_save_restore(const std::filesystem::path& nand, std::string& error);
// The last failed restore's reason (apply_save_restore), for the settings menu; empty if none.
const std::string& last_restore_failure();

}  // namespace qilin::rt
