// The disc's reads (dvd.cpp) on a synthetic extracted disc: no game files.
#include "../runtime/dvd.cpp"

#include <cstdio>
#include <cstring>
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
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}
void put32(std::vector<uint8_t>& b, size_t at, uint32_t v) {
    for (unsigned k = 0; k < 4; ++k) b[at + k] = static_cast<uint8_t>(v >> (24 - 8 * k));
}
}  // namespace

int main() {
    namespace fs = std::filesystem;
    fs::path root = fs::temp_directory_path() / "qilin_dvd_test";
    root += "-" + std::to_string(std::random_device{}());  // this run's own: runs at once can't share it
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "sys");
    fs::create_directories(root / "files");
    // The root, then a.dat (5 bytes at 0x40) and b.dat (8 bytes at 0x48): packed 4 bytes apart.
    std::vector<uint8_t> fst(3 * 12 + 12, 0);
    fst[0] = 1;
    put32(fst, 8, 3);
    put32(fst, 16, 0x40 >> 2), put32(fst, 20, 5);
    put32(fst, 24, 6), put32(fst, 28, 0x48 >> 2), put32(fst, 32, 8);
    std::memcpy(fst.data() + 36, "a.dat\0b.dat", 11);
    { std::ofstream(root / "sys" / "fst.bin", std::ios::binary).write(reinterpret_cast<const char*>(fst.data()), std::streamsize(fst.size())); }
    { std::ofstream(root / "files" / "a.dat", std::ios::binary) << "AAAAA"; }
    { std::ofstream(root / "files" / "b.dat", std::ios::binary) << "BBBBBBBB"; }
    check(qilin::rt::open_disc(root), "the disc opens");

    std::vector<uint8_t> memory(0x2000, 0xEE);
    qilin::rt::g_mem = memory.data() - 0x80000000u;
    constexpr uint32_t fi = 0x80000100u, buffer = 0x80001000u;
    qilin::rt::Context c;
    c.r[3] = 1, c.r[4] = fi;  // a.dat
    qilin::rt::qilin_native_DVDFastOpen(c);
    check(c.r[3] == 1, "a.dat opens");
    // 32 bytes from a.dat (the drive's unit): its five, the gap's three (zeros), b.dat's eight, then nothing.
    c.r[3] = fi, c.r[4] = buffer, c.r[5] = 32, c.r[6] = 0, c.r[7] = 2;
    qilin::rt::qilin_native_DVDReadPrio(c);
    const std::string want = std::string("AAAAA") + std::string(3, '\0') + "BBBBBBBB" + std::string(16, '\0');
    check(c.r[3] == 32, "the read reports its length");
    check(std::memcmp(memory.data() + 0x1000, want.data(), 32) == 0, "a read past a file's end gets what follows it on the disc");
    // From inside the tail only.
    c.r[3] = fi, c.r[4] = buffer, c.r[5] = 8, c.r[6] = 8, c.r[7] = 2;
    qilin::rt::qilin_native_DVDReadPrio(c);
    check(std::memcmp(memory.data() + 0x1000, "BBBBBBBB", 8) == 0, "a read starting past the end");

    fs::remove_all(root, ec);
    return failures ? 1 : 0;
}
