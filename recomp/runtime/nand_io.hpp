#pragma once

#include <cstdint>
#include <istream>

namespace qilin::rt {

// EOF is a successful short read; a host I/O failure is NAND_RESULT_UNKNOWN.
// Clear a successful EOF so a later NANDClose does not mistake it for an
// I/O failure. Keep hard errors available to the caller.
inline int32_t nand_read(std::istream& stream, char* bytes, uint32_t length) {
    stream.clear();
    stream.read(bytes, length);
    if (stream.bad() || (stream.fail() && !stream.eof())) return -64;
    const auto count = static_cast<int32_t>(stream.gcount());
    stream.clear();
    return count;
}

// A read straight after a write on a file open both ways: C requires a seek
// between them on a FILE, and Microsoft's file streams keep that rule (a
// read there returned other bytes, and the file was cut short at the
// write's end when closed). Position the stream where the write left it.
inline bool position_for_read(std::iostream& stream) {
    stream.clear();
    const auto position = stream.tellp();
    return position >= 0 && static_cast<bool>(stream.seekg(position));
}

}  // namespace qilin::rt
