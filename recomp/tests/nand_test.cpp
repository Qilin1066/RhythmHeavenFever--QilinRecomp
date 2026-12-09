// The flash's replacements (nand.cpp), called as the game calls them, on a
// temporary folder: no game files.
#include "../runtime/nand.cpp"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <random>
#include <string>
#include <vector>

// What `qilin lift --runtime` and the rest of qilin_run would supply: nothing is called here.
namespace qilin::rt {
extern const NativeEntry g_natives[] = {{0, "", ""}};
extern const size_t g_native_count = 0;
extern const Symbol g_symbols[] = {{0, ""}};
extern const size_t g_symbol_count = 0;
void call(Context&, uint32_t target, uint32_t from) { bad_jump(from, target); }
void report_profile() {}
}  // namespace qilin::rt

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) ++failures;
}
}  // namespace

int main() {
    namespace fs = std::filesystem;
    fs::path root = fs::temp_directory_path() / ("qilin_nand_test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    root += "-" + std::to_string(std::random_device{}());  // this run's own: runs at once can't share it
    fs::create_directories(root);
    qilin::rt::nand.root = root;
    qilin::rt::nand.home = "/title/00010000/534f4d50/data";
    std::vector<uint8_t> memory(0x1000, 0xEE);
    qilin::rt::g_mem = memory.data() - 0x80000000u;
    constexpr uint32_t answer = 0x80000100u;
    qilin::rt::Context c;

    // Whether a save would fit: by the disk's free space. One block fits; 0xFFFFFFFF blocks
    // (64 TiB) doesn't, and is said so (NAND_CHECK_SYS_INSSPACE) rather than "fits", as it was
    // whatever the disk had.
    c.r[3] = 1, c.r[4] = 1, c.r[5] = answer;
    qilin::rt::qilin_native_NANDCheck(c);
    check(c.r[3] == 0 && qilin::rt::peek32(answer) == 0, "a save the disk can hold fits");
    c.r[3] = 0xFFFFFFFFu, c.r[4] = 1, c.r[5] = answer;
    qilin::rt::qilin_native_NANDCheck(c);
    check(c.r[3] == 0 && qilin::rt::peek32(answer) == 4, "one the disk can't hold doesn't");

    // A start finds /tmp empty, as on a console: a save left there by a run cut short (written, not
    // yet moved home) goes; the home folder's save stays.
    const fs::path flash = root / "flash", home = flash / "title" / "00010000" / "534f4d50" / "data";
    fs::create_directories(flash / "tmp" / "folder");
    fs::create_directories(home);
    std::ofstream(flash / "tmp" / "save.dat", std::ios::binary) << "half";
    std::ofstream(home / "save.dat", std::ios::binary) << "whole";
#if defined(_WIN32)
    _wputenv_s(L"QILIN_NAND", flash.c_str());
#else
    setenv("QILIN_NAND", flash.c_str(), 1);
#endif
    qilin::rt::init_nand("SOMP");
    check(qilin::rt::nand.root == flash && fs::is_directory(flash / "tmp") && fs::is_empty(flash / "tmp") &&
              fs::exists(home / "save.dat"),
          "a start empties /tmp, as a console does, and keeps the home folder's save");

    std::error_code ec;
    fs::remove_all(root, ec);
    return failures ? 1 : 0;
}
