// Test the native font API without a game or renderer.
#include "../runtime/os_font.cpp"

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace qilin::rt {
NativeRegistration::NativeRegistration(const char*, Fn, std::initializer_list<uint32_t>) {}
}

namespace {
constexpr size_t kGuestSpace = size_t{1} << 32;
constexpr uint32_t kInput = kSheetAddress - (64u << 10);
constexpr size_t kCommittedBytes = kSheetAddress - kInput + kSheetBytes;

struct Memory {
    uint8_t* storage = nullptr;

    Memory() {
#if defined(_WIN32)
        storage = static_cast<uint8_t*>(VirtualAlloc(nullptr, kGuestSpace, MEM_RESERVE, PAGE_NOACCESS));
        if (storage && !VirtualAlloc(storage + kInput, kCommittedBytes, MEM_COMMIT, PAGE_READWRITE)) {
            VirtualFree(storage, 0, MEM_RELEASE);
            storage = nullptr;
        }
#else
        void* base = mmap(nullptr, kGuestSpace, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (base == MAP_FAILED) return;
        storage = static_cast<uint8_t*>(base);
        if (mprotect(storage + kInput, kCommittedBytes, PROT_READ | PROT_WRITE) != 0) {
            munmap(storage, kGuestSpace);
            storage = nullptr;
        }
#endif
    }
    ~Memory() {
        if (!storage) return;
#if defined(_WIN32)
        VirtualFree(storage, 0, MEM_RELEASE);
#else
        munmap(storage, kGuestSpace);
#endif
    }
    Memory(const Memory&) = delete;
    Memory& operator=(const Memory&) = delete;
};

int failures = 0;
void expect(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::fprintf(stderr, "FAIL: %s\n", message);
    }
}

Context texture_args(uint32_t input) {
    Context c{};
    c.r[3] = input;
    c.r[4] = kInput + 8;
    c.r[5] = kInput + 12;
    c.r[6] = kInput + 16;
    c.r[7] = kInput + 20;
    return c;
}

uint32_t sheet_hash() {
    uint32_t hash = 2166136261u;
    for (uint32_t i = 0; i < kSheetBytes; ++i) hash = (hash ^ peek8(kSheetAddress + i)) * 16777619u;
    return hash;
}
}  // namespace

int main() {
    Memory first, second;
    if (!first.storage || !second.storage) {
        std::fputs("FAIL: cannot map synthetic guest memory\n", stderr);
        return 1;
    }
    g_mem = first.storage;
    poke8(kInput, 'A');
    poke8(kInput + 1, 'I');
    poke8(kInput + 2, 0);
    poke8(kInput + 3, 0xff);
    poke8(kInput + 4, 1);

    Context c = texture_args(kInput);
    qilin_native_OSGetFontWidth(c);
    expect(c.r[3] == kInput + 1 && peek32(c.r[4]) == 13, "A width and cursor");
    qilin_native_OSGetFontWidth(c);
    expect(c.r[3] == kInput + 2 && peek32(c.r[4]) == 7, "I width and cursor");
    qilin_native_OSGetFontWidth(c);
    expect(c.r[3] == kInput + 2 && peek32(c.r[4]) == 5, "terminator stays put and uses space width");
    c.r[3] = kInput + 4;
    qilin_native_OSGetFontWidth(c);
    expect(c.r[3] == kInput + 5 && peek32(c.r[4]) == 5, "nonzero control byte advances and uses space width");
    c.r[3] = kInput;
    c.r[4] = 0;
    qilin_native_OSGetFontWidth(c);
    expect(c.r[3] == kInput + 1, "width output is optional");

    c = texture_args(kInput + 3);
    qilin_native_OSGetFontTexture(c);
    expect(c.r[3] == kInput + 4 && peek32(c.r[4]) == kSheetAddress &&
           peek32(c.r[5]) == 312 && peek32(c.r[6]) == 240 && peek32(c.r[7]) == 10,
           "last Western glyph coordinates and width");
    expect(sheet_hash() == 0xde9d1880u, "complete GX I4 sheet matches the open font");
    const uint64_t installed = newest_write(kSheetAddress, static_cast<uint32_t>(kSheetBytes));
    expect(installed != 0, "the first upload marks the sheet visible to GX");
    c = texture_args(kInput);
    c.r[7] = 0;
    qilin_native_OSGetFontTexture(c);
    expect(newest_write(kSheetAddress, static_cast<uint32_t>(kSheetBytes)) == installed,
           "already-installed sheet does not invalidate GX again");

    c = texture_args(kInput);
    c.r[6] = 0;
    try {
        qilin_native_OSGetFontTexture(c);
        expect(false, "invalid required output pointer must stop");
    } catch (const Stop& s) {
        expect(s.kind == Stop::Memory && c.r[3] == kInput, "invalid pointer stops before advancing");
    }

    g_mem = second.storage;
    poke8(kInput, 'A');
    c = texture_args(kInput);
    qilin_native_OSGetFontTexture(c);
    expect(sheet_hash() == 0xde9d1880u, "a new guest mapping receives its own sheet");
    expect(newest_write(kSheetAddress, static_cast<uint32_t>(kSheetBytes)) > installed,
           "the new mapping's sheet is visible to GX");
    std::array<uint8_t, kImageOffset + kPackedBytes> output{};
    expect(!unpack_font(std::span{kCompressedFont}.first(16), output), "truncated compressed font is rejected");
    return failures ? 1 : 0;
}
