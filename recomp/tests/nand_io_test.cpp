#include "nand_io.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <string>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
}
struct ReadFailure : std::streambuf {
    std::streamsize xsgetn(char*, std::streamsize) override { throw std::runtime_error("synthetic disk read failure"); }
};
}  // namespace

int main() {
    char bytes[8]{};
    std::istringstream file("save");
    check(qilin::rt::nand_read(file, bytes, 2) == 2 && std::string(bytes, 2) == "sa", "full read");
    check(qilin::rt::nand_read(file, bytes, 8) == 2 && std::string(bytes, 2) == "ve", "EOF is a successful short read");
    check(file.good(), "successful short read leaves the stream ready to close");
    check(qilin::rt::nand_read(file, bytes, 8) == 0, "EOF returns zero");
    check(file.good(), "zero-byte EOF leaves the stream ready to close");
    file.clear(); file.seekg(0);
    check(qilin::rt::nand_read(file, bytes, 0) == 0, "zero length read");
    ReadFailure buffer;
    std::istream broken(&buffer);
    check(qilin::rt::nand_read(broken, bytes, 8) == -64, "host error returns NAND_RESULT_UNKNOWN");
    check(broken.bad(), "hard error is available to the caller");
    std::iostream unavailable(&buffer);
    check(!qilin::rt::position_for_read(unavailable), "failed position before a mixed-mode read is reported");
    // A file open both ways (NANDOpen's mode 3): a write, then a read straight after it.
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / ("qilin_nand_io_test-" + std::to_string(std::random_device{}()) + ".bin");
    {
        std::ofstream(path, std::ios::binary) << "abcdefgh";
        std::fstream both(path, std::ios::binary | std::ios::in | std::ios::out);
        both.write("XY", 2);
        check(qilin::rt::position_for_read(both) && qilin::rt::nand_read(both, bytes, 2) == 2 && std::string(bytes, 2) == "cd",
              "a read after a write starts where the write ended");
        both.close();
        check(!both.fail(), "the file closes cleanly");
        std::ifstream in(path, std::ios::binary);
        const std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        check(all == "XYcdefgh", "the file keeps its bytes after the write");
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
    return failures ? 1 : 0;
}
