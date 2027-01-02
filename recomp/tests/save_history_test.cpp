// The save history (recomp/runtime/save_history.cpp): Wii Sports/Play's test,
// with what the NAND keeps before a write or a delete (keep_before_change).
#include "save_history.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <cstdio>
#include <ctime>
#include <string>
#include <random>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
namespace fs = std::filesystem;
int main() {
    fs::path folder = fs::temp_directory_path() / u8"beatthebeat-history-セーブ-é-";  // a name outside the code page
    folder += std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(std::random_device{}());
    const fs::path nand = folder / "nand", save = nand / "title/game/save.dat";
    fs::create_directories(save.parent_path());
    int failures = 0;
    const auto check = [&](bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok" : "FAIL", what); if (!ok) ++failures; };
    const auto write = [&](const std::string& text) { std::ofstream out(save, std::ios::binary); out << text; };
    const auto read = [&](const fs::path& path) { std::ifstream in(path, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); };
    std::string error;
    for (int i = 0; i < 8; ++i) {
        write("version " + std::to_string(i));
        check(qilin::rt::backup_save(nand, save, error), "backup succeeds");
    }
#if defined(_WIN32)
    {
        // An old copy that can't be removed (held open by another program: an editor, a virus
        // scanner) doesn't refuse the save: the new copy is kept, and the old one goes at a later save.
        const fs::path history = folder / "save-backups/title/game/save.dat.history";
        std::vector<fs::path> kept;
        for (const auto& e : fs::directory_iterator(history)) kept.push_back(e.path());
        std::sort(kept.begin(), kept.end());
        {
            std::ifstream held(kept.front(), std::ios::binary);  // (shared for reading and writing, not for deleting)
            write("while the oldest is held");
            check(held && qilin::rt::backup_save(nand, save, error), "a backup is made while the oldest copy can't be removed");
            check(fs::exists(kept.front()), "the held copy stays meanwhile");
        }
        write("after it is let go");
        check(qilin::rt::backup_save(nand, save, error) && !fs::exists(kept.front()) &&
                  std::distance(fs::directory_iterator(history), fs::directory_iterator()) == 5,
              "and goes at the next save");
    }
#endif
    {
        // A folder under the flash's root that is a link (the player's: a title moved to another
        // drive) is followed: its save is kept like any other (it was refused, and the save with it).
        const fs::path elsewhere = folder / "moved", link = nand / "title/linked";
        fs::create_directories(elsewhere);
        std::error_code link_error;
        fs::create_directory_symlink(elsewhere, link, link_error);
        if (!link_error) {  // (Windows without developer mode can't make one: nothing to check there)
            { std::ofstream(elsewhere / "save.dat", std::ios::binary) << "linked save"; }
            check(qilin::rt::keep_before_change(nand, link / "save.dat", error) &&
                      fs::exists(folder / "save-backups/title/linked/save.dat.history"),
                  "a save in a linked folder is kept before a change");
            // Its copy is the linked title's, not the game's: taken out so the history counts below
            // see only the saves they made.
            fs::remove_all(folder / "save-backups/title/linked");
            fs::remove(link, link_error);
        }
    }
    {
        // A read-only save is kept (its copy made writable to flush it), not refused, so the game can
        // still delete it and a backup of it can be restored.
        write("read-only save");
        fs::permissions(save, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove);
        check(qilin::rt::backup_save(nand, save, error), "a read-only save is kept");
        fs::permissions(save, fs::perms::owner_write, fs::perm_options::add);
    }
    {
        // The clock set back (by hand, a flat CMOS battery): a copy kept from before is named two days
        // ahead of it, the new one after that, and neither is labelled with a date to come.
        const fs::path clocked = nand / "title/clock/save.dat";
        fs::create_directories(clocked.parent_path());
        std::ofstream(clocked, std::ios::binary) << "before";
        const fs::path history = folder / "save-backups/title/clock/save.dat.history";
        fs::create_directories(history);
        const long long ahead = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::system_clock::now().time_since_epoch() + std::chrono::hours(48)).count();
        char name[40];
        std::snprintf(name, sizeof name, "%020lld-%06u.bak", ahead, 0u);
        std::ofstream(history / name, std::ios::binary) << "earlier";
        std::ofstream(clocked, std::ios::binary) << "after";
        check(qilin::rt::backup_save(nand, clocked, error), "a backup with the clock set back");
        const std::time_t later = std::time(nullptr) + 48 * 3600;
        std::tm calendar{};
#if defined(_WIN32)
        localtime_s(&calendar, &later);
#else
        localtime_r(&later, &calendar);
#endif
        char future[16];
        std::strftime(future, sizeof future, "%Y-%m-%d", &calendar);
        unsigned seen = 0;
        bool dated_ahead = false;
        for (const auto& item : qilin::rt::save_backups(nand))
            if (item.file.parent_path() == history) {
                ++seen;
                dated_ahead |= item.label.find(future) != std::string::npos;
            }
        check(seen == 2 && !dated_ahead, "copies named ahead of the clock are labelled by when they were written");
        fs::remove_all(folder / "save-backups/title/clock");
        fs::remove_all(nand / "title/clock");
    }
    auto backups = qilin::rt::save_backups(nand);
    check(backups.size() == 5, "history bounded to five per save");
    check(backups.front().label.starts_with("Wii data: save.dat / "), "a file outside a title's data folder is Wii data");
    {
        // A game's own save: its title's data folder (SOMP, as init_nand makes it).
        const fs::path own = nand / "title/00010000/534f4d50/data/banner.bin";
        fs::create_directories(own.parent_path());
        std::ofstream(own, std::ios::binary) << "sports";
        check(qilin::rt::backup_save(nand, own, error), "backup of a game's own save");
        bool labelled = false;
        for (const auto& item : qilin::rt::save_backups(nand))
            labelled |= item.label.starts_with("Game save: banner.bin / ");
        check(labelled, "a game's own save is labelled Game save");
        fs::remove_all(folder / "save-backups/title/00010000");
        fs::remove_all(nand / "title/00010000");
    }
    const auto check_retention = [&](const char* fixture, bool restore) {
        const auto home = folder / fixture;
        const auto root = home / "nand";
        const auto live = root / "title/game/shared.dat";
        fs::create_directories(live.parent_path());
        const auto write_live = [&](const std::string& data) { std::ofstream(live, std::ios::binary) << data; };
        const std::string prefix(16401, 'a');
        bool saved = true;
        for (int i = 0; i < 5; ++i) {
            write_live(prefix + std::to_string(i));
            saved = qilin::rt::backup_save(root, live, error) && saved;
        }
        const auto original = qilin::rt::save_backups(root);
        check(saved && original.size() == 5 && read(original.back().file) == prefix + "0",
              "distinct saves spanning multiple comparison chunks fill the history");
        if (original.size() != 5) return;
        const auto selected = original.back().file;
        if (!restore) {
            for (int i = 0; i < 7; ++i)
                saved = qilin::rt::backup_save(root, live, error) && saved;
            const auto kept = qilin::rt::save_backups(root);
            check(saved && kept.size() == 5 && read(selected) == prefix + "0",
                  "identical writes preserve distinct restore points");
            return;
        }
#ifdef _WIN32
        write_live("current save before refused restore");
        check(qilin::rt::request_save_restore(root, selected, error), "queue the oldest backup before a refused restore");
        const HANDLE locked = CreateFileW(live.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                          nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        check(locked != INVALID_HANDLE_VALUE, "lock the restore destination without delete sharing");
        if (locked != INVALID_HANDLE_VALUE) {
            check(!qilin::rt::apply_save_restore(root, error) && error.find("cannot restore save") != std::string::npos,
                  "locked destination makes restore fail at replacement");
            CloseHandle(locked);
            check(read(live) == "current save before refused restore" &&
                  read(selected) == prefix + "0" && qilin::rt::save_backups(root).size() == 5,
                  "a failed restore preserves the live save and all previous restore points");
            check(qilin::rt::save_restore_pending(home), "the interrupted restore remains pending");
            check(qilin::rt::apply_save_restore(root, error) && read(live) == prefix + "0" &&
                  !qilin::rt::save_restore_pending(home), "unlocking the live save lets the pending restore finish");
        }
#endif
    };
    check_retention("repeat-fixture", false);
#ifdef _WIN32
    check_retention("restore-fixture", true);
#endif

    {
        const auto fixture = folder / "occupied-stages";
        const auto root = fixture / "nand";
        const auto live = root / "title/game/shared.dat";
        fs::create_directories(live.parent_path());
        std::ofstream(live, std::ios::binary) << "backup";
        const bool backed_up = qilin::rt::backup_save(root, live, error);
        const auto history = qilin::rt::save_backups(root);
        std::ofstream(live, std::ios::binary) << "current";
        auto old_stage = live;
        old_stage += ".restore.tmp";
        std::ofstream(old_stage, std::ios::binary) << "neighbor";
        for (int i = 0; i < 64; ++i) {
            auto occupied = live;
            occupied += ".stage" + std::to_string(i);
            fs::create_directory(occupied);
        }
        const bool restored = backed_up && history.size() == 1 &&
            qilin::rt::request_save_restore(root, history.front().file, error) &&
            qilin::rt::apply_save_restore(root, error);
        auto last_stage = live;
        last_stage += ".stage63";
        bool leaked = false;
        for (const auto& entry : fs::directory_iterator(live.parent_path()))
            leaked |= entry.path().filename().string().starts_with(".qilin-restore-");
        check(restored && read(live) == "backup" && read(old_stage) == "neighbor" &&
              fs::is_directory(last_stage) && !leaked,
              "restore reserves a fresh stage without touching old staging paths");
    }
    {
        const auto fixture = folder / "failure-records";
        const auto request = fixture / "restore-save.txt";
        const auto first = fixture / "restore-save.failed.txt";
        const auto second = fixture / "restore-save.failed.1.txt";
        fs::create_directories(fixture);
        std::ofstream(first, std::ios::binary) << "earlier failure";
        fs::create_directory(second);
        std::ofstream(second / "note", std::ios::binary) << "neighbor";
        std::ofstream(request, std::ios::binary) << "next invalid request";
        const bool failed = !qilin::rt::apply_save_restore(fixture / "nand", error);
        check(failed && !fs::exists(request) && read(first) == "earlier failure" &&
              read(second / "note") == "neighbor" &&
              read(fixture / "restore-save.failed.2.txt") == "next invalid request",
              "quarantine preserves prior failed requests and occupied paths");
    }
    const auto selected = backups.back().file; // oldest retained: exercises pruning during restore
    const std::string selected_data = read(selected);
    write("current save");
    const fs::path old_temporary = folder / "restore-save.txt.tmp";
    fs::create_directory(old_temporary);
    const auto pending_request_path = folder / "restore-save.txt";
    check(qilin::rt::request_save_restore(nand, backups.front().file, error), "queue a backup to supersede");
    const auto superseded_request = read(pending_request_path);
    check(qilin::rt::request_save_restore(nand, selected, error), "restore request queued");
    fs::rename(pending_request_path, folder / "restore-save.applying.txt");
    std::ofstream(pending_request_path, std::ios::binary) << superseded_request;
    check(fs::is_directory(old_temporary), "queueing a restore leaves a pre-existing staging path alone");
    check(read(save) == "current save", "queued restore leaves running game's save untouched");
    fs::path neighboring_save = save;
    neighboring_save += ".restore.tmp";
    std::ofstream(neighboring_save, std::ios::binary) << "another save";
    fs::path occupied_stage = save;
    occupied_stage += ".stage0";
    fs::create_directory(occupied_stage);
    std::ofstream(occupied_stage / "save", std::ios::binary) << "already there";
    fs::path occupied_file = save;
    occupied_file += ".stage1";
    std::ofstream(occupied_file, std::ios::binary) << "also there";
    check(qilin::rt::apply_save_restore(nand, error) && read(save) == selected_data, "restore applied before next boot");
    check(!fs::exists(pending_request_path), "a completed restore clears the superseded request");
    fs::remove(pending_request_path);
    fs::path owned_stage = save;
    owned_stage += ".stage2";
    check(read(neighboring_save) == "another save" && read(occupied_stage / "save") == "already there" &&
              read(occupied_file) == "also there" && !fs::exists(owned_stage),
          "restore preserves neighboring files and removes only its own stage");
    bool current_preserved = false;
    for (const auto& item : qilin::rt::save_backups(nand)) current_preserved |= read(item.file) == "current save";
    check(current_preserved, "pre-restore save can be recovered");
    check(!fs::exists(folder / "restore-save.txt"), "completed restore request removed");
    check(!qilin::rt::request_save_restore(nand, folder / "../outside.bak", error), "outside path rejected");
    { std::ofstream invalid(folder / "restore-save.txt"); invalid << "../../outside.bak\n"; }
    check(!qilin::rt::apply_save_restore(nand, error) && read(save) == selected_data, "bad request cannot modify current save");
    check(!fs::exists(folder / "restore-save.txt") && fs::exists(folder / "restore-save.failed.txt") &&
              qilin::rt::apply_save_restore(nand, error),
          "a failed request is set aside: the next start isn't stopped by it again");
    // A request edited on Windows: a byte-order mark and CR LF.
    write("current again");
    const auto second = qilin::rt::save_backups(nand).front().file;
    const std::string second_data = read(second);
    check(qilin::rt::request_save_restore(nand, second, error), "second restore request queued");
    {
        const std::string line = read(folder / "restore-save.txt");
        std::ofstream edited(folder / "restore-save.txt", std::ios::binary);
        edited << "\xEF\xBB\xBF" << line.substr(0, line.size() - 1) << "\r\n";
    }
    check(qilin::rt::apply_save_restore(nand, error) && read(save) == second_data, "request with a byte-order mark and CR LF applied");
    { std::ofstream huge(folder / "restore-save.txt", std::ios::binary); huge << std::string(2000, 'a') << '\n'; }
    check(!qilin::rt::apply_save_restore(nand, error), "oversized request refused");
#if defined(_WIN32)
    { std::ofstream malformed(folder / "restore-save.txt", std::ios::binary); malformed << "\xC3\x28\n"; }
    check(!qilin::rt::apply_save_restore(nand, error) && !fs::exists(folder / "restore-save.txt"),
          "a restore request with an invalid UTF-8 path is set aside");
#endif
    fs::remove(folder / "restore-save.txt");
    // A stale staging file from an interrupted operation is never offered as a backup.
    { fs::path tmp = backups.front().file; tmp += ".tmp"; std::ofstream partial(tmp); partial << "partial"; }
    check(qilin::rt::save_backups(nand).size() == 5, "incomplete backups ignored");
    fs::create_directories(folder / "save-backups/title/game/blocked.dat.history");
    const fs::path blocked = nand / "title/game/blocked.dat";
    fs::create_directory(blocked);
    check(!qilin::rt::backup_save(nand, blocked, error), "non-file destination reports failure");
    {
        // A rename that fails says why (before, every failure read "input/output error").
        fs::create_directory(folder / "restore-save.txt");
#if defined(_WIN32)
        const std::string why = std::error_code(5, std::system_category()).message();  // ERROR_ACCESS_DENIED
#else
        const std::string why = std::make_error_code(std::errc::is_a_directory).message();
#endif
        check(!qilin::rt::request_save_restore(nand, qilin::rt::save_backups(nand).back().file, error) && error.ends_with(": " + why),
              "a failed rename gives its own reason");
        std::printf("  (%s)\n", error.c_str());
        fs::remove(folder / "restore-save.txt");
    }
    {
        // The clock set back: a new copy is named after the newest kept, so the pruning doesn't take it at once.
        for (int i = 0; i < 5; ++i)
            std::ofstream(folder / "save-backups" / "title/game/save.dat.history" /
                          ("00007258118400000000-00000" + std::to_string(i) + ".bak"), std::ios::binary) << "from 2200";
        write("after the clock went back");
        check(qilin::rt::backup_save(nand, save, error), "a backup with the clock set back");
        bool kept = false;
        for (const auto& item : qilin::rt::save_backups(nand)) kept |= read(item.file) == "after the clock went back";
        check(kept, "is kept, not pruned at once as the oldest");
        // A copy cut short by a crash left its .tmp under the name the set-back clock gives next.
        std::ofstream(folder / "save-backups" / "title/game/save.dat.history" / "00007258118400000002-000000.bak.tmp", std::ios::binary) << "cut short";
        write("after a copy was cut short");
        check(qilin::rt::backup_save(nand, save, error), "a backup where a crash left a copy under its name");
        check(fs::exists(folder / "save-backups" / "title/game/save.dat.history" / "00007258118400000002-000000.bak.tmp"), "a new snapshot leaves a recent legacy temporary alone");
    }
    {
        // Besides the newest five, the newest copy of each of the seven days before is kept: five alone
        // held only the last session.
        const fs::path daily = nand / "title/daily/save.dat", history = folder / "save-backups/title/daily/save.dat.history";
        fs::create_directories(daily.parent_path());
        fs::create_directories(history);
        const long long now = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        const auto name = [&](int days_ago) {
            char text[32];
            std::snprintf(text, sizeof text, "%020lld-000000.bak", now - days_ago * 86400LL * 1000000LL);
            return history / text;
        };
        for (int d = 1; d <= 10; ++d) std::ofstream(name(d), std::ios::binary) << "day " << d;
        for (int i = 0; i < 6; ++i) {
            std::ofstream(daily, std::ios::binary) << "today " << i;
            check(qilin::rt::backup_save(nand, daily, error), "a backup of today's save");
        }
        check(std::distance(fs::directory_iterator(history), fs::directory_iterator()) == 12 && fs::exists(name(1)) && fs::exists(name(7)) &&
                  !fs::exists(name(8)) && !fs::exists(name(10)),
              "the newest five and one a day for the week before are kept");
        fs::remove_all(history.parent_path());
        fs::remove_all(daily.parent_path());
    }
    {
        // Before a write or a delete (nand.cpp): each file kept, a folder's too, but not the game's
        // staging in /tmp; a file that can't be kept is said, so the change isn't made.
        const fs::path title = nand / "title/00010000/534f4d50/data", staged = nand / "tmp/staged.bin";
        fs::create_directories(title / "sub");
        fs::create_directories(staged.parent_path());
        std::ofstream(title / "a.bin", std::ios::binary) << "a";
        std::ofstream(title / "sub/b.bin", std::ios::binary) << "b";
        std::ofstream(staged, std::ios::binary) << "staged";
        const size_t before = qilin::rt::save_backups(nand).size();
        check(qilin::rt::keep_before_change(nand, title / "a.bin", error) && qilin::rt::save_backups(nand).size() == before + 1,
              "a file is kept before it changes");
        std::ofstream(title / "a.bin", std::ios::binary) << "changed a";
        check(qilin::rt::keep_before_change(nand, title, error) && qilin::rt::save_backups(nand).size() == before + 3,
              "each file in a folder is kept before it is deleted");
        check(qilin::rt::keep_before_change(nand, staged, error) && qilin::rt::keep_before_change(nand, nand / "tmp", error) &&
                  qilin::rt::save_backups(nand).size() == before + 3 && !fs::exists(folder / "save-backups/tmp"),
              "the game's staging in /tmp isn't kept");
        check(qilin::rt::keep_before_change(nand, nand / "title/missing.bin", error), "nothing to keep: a new file");
        std::ofstream(title / "empty.bin", std::ios::binary).flush();
        check(qilin::rt::keep_before_change(nand, title / "empty.bin", error) && qilin::rt::save_backups(nand).size() == before + 3,
              "nor an empty one (just created)");
        fs::rename(folder / "save-backups", folder / "saved-history");
        std::ofstream(folder / "save-backups") << "blocked";
        check(!qilin::rt::keep_before_change(nand, title / "a.bin", error) && !error.empty(), "a file that can't be kept is an error");
        fs::remove(folder / "save-backups");
        fs::rename(folder / "saved-history", folder / "save-backups");
    }
    {
        // Copies cut short under names that never come round again go at the next start, unless recent.
        const fs::path history = folder / "save-backups" / "title/game/save.dat.history";
        const fs::path stale = history / "00000000000000000001-000000.bak.tmp", recent = history / "00000000000000000002-000000.bak.tmp";
        const fs::path other = history / "notes.tmp";
        fs::create_directories(history);
        for (const fs::path& path : {stale, recent, other}) std::ofstream(path, std::ios::binary) << "cut short";
        fs::last_write_time(stale, fs::file_time_type::clock::now() - std::chrono::hours(1));
        fs::last_write_time(other, fs::file_time_type::clock::now() - std::chrono::hours(1));
        const size_t before = qilin::rt::save_backups(nand).size();
        check(qilin::rt::apply_save_restore(nand, error), "a start with no restore request");
        check(!fs::exists(stale), "an old copy cut short is removed at the start");
        check(fs::exists(recent), "a recent one stays (it may be being written)");
        check(fs::exists(other), "a file that isn't a backup copy stays");
        check(qilin::rt::save_backups(nand).size() == before, "the backups themselves stay");
    }
    {
        const fs::path request = folder / "restore-save.txt";
        const fs::path failed = folder / "restore-save.failed.txt";
        const std::string earlier_failure = "previous failure";
        std::ofstream(failed, std::ios::binary) << earlier_failure;
        fs::create_directory(request);
        std::ofstream(request / "notes", std::ios::binary) << "keep";
        check(!qilin::rt::apply_save_restore(nand, error) && error == "restore request is not a regular file" &&
                  read(request / "notes") == "keep" && read(failed) == earlier_failure,
              "a directory at the request path stays in place");
        fs::remove(request / "notes");
        fs::remove(request);
        fs::remove(failed);

        fs::create_directory(failed);
        std::ofstream(request, std::ios::binary) << "invalid request";
        check(!qilin::rt::apply_save_restore(nand, error) && fs::is_directory(failed) &&
                  (!fs::exists(request) || read(request) == "invalid request"),
              "a directory at the first failure-record path stays in place");
        fs::remove(request);
        fs::remove(failed);

        check(qilin::rt::apply_save_restore(nand, error) && error.empty() && qilin::rt::last_restore_failure().empty(),
              "a start with no request clears earlier restore errors");
    }
    {
        const fs::path test_folder = folder / "ordering";
        const fs::path history = test_folder / "save-backups" / "title/game";
        const fs::path a = history / "a.history" / "00000000000000000001-000000.bak";
        const fs::path z = history / "z.history" / a.filename();
        fs::create_directories(a.parent_path());
        fs::create_directories(z.parent_path());
        std::ofstream(a, std::ios::binary) << "first";
        std::ofstream(z, std::ios::binary) << "second";
        const auto sorted = qilin::rt::save_backups(test_folder / "nand");
        check(sorted.size() == 2 && sorted[0].file == z && sorted[1].file == a,
              "backups with matching timestamps have a stable path order");
    }
    {
        // A restore startup prepared but couldn't finish (the save held open), cancelled from the
        // menu, with the flash in a folder not named "nand" (QILIN_NAND): its stage in the save's
        // folder goes with it (it was looked for under <parent>/nand, and left behind).
        const fs::path home = folder / "cancel-stage", flash = home / "flash";
        const fs::path stage = flash / "title/game/.qilin-restore-1-2";
        fs::create_directories(stage);
        std::ofstream(stage / "save", std::ios::binary) << "staged";
        std::ofstream(stage / "expected", std::ios::binary) << "staged";
        std::ofstream(home / "restore-save.applying.txt", std::ios::binary)
            << "title/game/shared.dat.history/00000000000000000001-000000.bak\nprepared .qilin-restore-1-2 0 image\n";
        check(qilin::rt::save_restore_pending(home), "a restore startup prepared is pending");
        check(qilin::rt::cancel_save_restore(flash, error) && !qilin::rt::save_restore_pending(home) && !fs::exists(stage),
              "cancelling it removes its stage, the flash's folder not named nand");
    }
    // The save carried to another computer and back.
    {
        using namespace qilin::rt;
        const fs::path base = folder / "carry", flash = base / "nand", home = flash / "title/00010000/534f4d50/data", stick = base / "stick", made_up = base / "other";
        fs::create_directories(stick), fs::create_directories(made_up);
        const auto put = [&](const fs::path& file, char fill, size_t size) { fs::create_directories(file.parent_path()); std::ofstream(file, std::ios::binary) << std::string(size, fill); };
        fs::path made;
        check(!copy_save_out(home, stick, made, error) && !error.empty(), "no save, nothing copied out");
        put(home / kSaveFile, 'a', kSaveBytes), put(home / "banner.bin", 'b', 100);
        check(copy_save_out(home, stick, made, error) && read(made / kSaveFile) == std::string(kSaveBytes, 'a') && read(made / "banner.bin") == std::string(100, 'b'),
              "the save is copied out with its banner");
        const fs::path first = made;
        check(copy_save_out(home, stick, made, error) && made != first && fs::exists(first / kSaveFile), "a second copy goes beside the first");
        check(!request_save_import(flash, home, made_up, error) && !save_import_pending(flash), "a folder without a save brings none in");
        put(made_up / kSaveFile, 'x', 100);
        check(!request_save_import(flash, home, made_up, error), "nor one of another length");
        check(!request_save_import(flash, home, stick, error), "nor of two saves either");
        put(home / kSaveFile, 'n', kSaveBytes);
        check(request_save_import(flash, home, first, error) && save_import_pending(flash) && read(home / kSaveFile)[0] == 'n', "one brought in waits for the next start");
        cancel_save_import(flash);
        check(!save_import_pending(flash) && apply_save_import(flash, home, error) && read(home / kSaveFile)[0] == 'n', "left out after all, nothing changes");
        const size_t kept = save_backups(flash).size();
        check(request_save_import(flash, home, first, error) && apply_save_import(flash, home, error) && read(home / kSaveFile) == std::string(kSaveBytes, 'a') && !save_import_pending(flash),
              "then the save is in place");
        check(save_backups(flash).size() == kept + 1 && read(save_backups(flash)[0].file).find('n') != std::string::npos, "and the one before it is kept");
        // A flash where the game has saved nothing yet: with its banner, or not at all (the game takes a save without one for none, and writes a new one over it).
        const fs::path fresh = base / "fresh/nand", fresh_home = fresh / "title/00010000/534f4d50/data";
        fs::create_directories(fresh);
        check(request_save_import(fresh, fresh_home, stick / first.filename(), error) && apply_save_import(fresh, fresh_home, error) && read(fresh_home / "banner.bin").size() == 100 &&
                  read(fresh_home / kSaveFile).size() == kSaveBytes, "a first save comes in with its banner");
        fs::remove_all(fresh_home), fs::remove(first / "banner.bin");
        check(!request_save_import(fresh, fresh_home, first, error) && !fs::exists(fresh_home / kSaveFile), "a save without a banner isn't taken where there is none");
        size_t left = 0;
        for (const auto& e : fs::directory_iterator(home)) left += e.path().filename().string().starts_with(".");
        check(left == 0, "nothing is left behind beside the save");
    }
    fs::remove_all(folder);
    return failures ? 1 : 0;
}
