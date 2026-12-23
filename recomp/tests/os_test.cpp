// The OS's natives (os.cpp) on synthetic guest memory: no game. OSPanic's message, formatted
// with its arguments as the PowerPC EABI passes a variadic call's (words in r3-r10, a 64-bit one
// in an odd-even pair, doubles in f1-f8, the rest in the caller's parameter area 8 bytes above its
// stack pointer).
#include "../runtime/os.cpp"

#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// What `qilin lift --runtime` and the rest of qilin_run would supply: nothing is called here.
namespace qilin::rt {
extern const NativeEntry g_natives[] = {{0, "", ""}};
extern const size_t g_native_count = 0;
// The SDK's default power and reset callbacks (OSSetPowerCallback's and OSSetResetCallback's first answers).
extern const Symbol g_symbols[] = {{0x800E4AB0u, "__OSDefaultResetCallback"}, {0x800E4AC0u, "__OSDefaultPowerCallback"}};
extern const size_t g_symbol_count = 2;
void call(Context&, uint32_t target, uint32_t from) { bad_jump(from, target); }
void report_profile() {}
uint32_t disc_fst_size() { return 0; }
void set_scratch(uint32_t, uint32_t) {}
// OSRestart's reset code (restart.cpp keeps it in the data folder): here in memory.
std::optional<uint32_t> g_kept_code;
bool keep_reset_code(uint32_t code) { return g_kept_code = code, true; }
std::optional<uint32_t> take_reset_code() { return std::exchange(g_kept_code, std::nullopt); }
}  // namespace qilin::rt

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

namespace rt = qilin::rt;
constexpr uint32_t kText = 0x80001000u, kStack = 0x80002000u;

void put_string(uint32_t at, const char* s) {
    for (size_t i = 0; s[i]; ++i) rt::poke8(at + static_cast<uint32_t>(i), static_cast<uint8_t>(s[i]));
    rt::poke8(at + static_cast<uint32_t>(std::strlen(s)), 0);
}
void put_double(uint32_t at, double d) {
    const auto bits = std::bit_cast<uint64_t>(d);
    rt::poke32(at, static_cast<uint32_t>(bits >> 32));
    rt::poke32(at + 4, static_cast<uint32_t>(bits));
}

// The message for `format` with the registers and stack `c` holds, OSPanic's way (from r6).
std::string format(const char* text, const rt::Context& c) { return format_guest(text, c, 6); }

void expect(const char* what, const std::string& got, const std::string& want) {
    if (got != want) std::printf("     got \"%s\", want \"%s\"\n", got.c_str(), want.c_str());
    check(got == want, what);
}
}  // namespace

int main() {
    std::vector<uint8_t> memory(0x10000, 0);
    rt::g_mem = memory.data() - 0x80000000u;
    rt::Context c{};
    c.r[1] = kStack;

    put_string(kText, "abc");
    c.r[6] = static_cast<uint32_t>(-5), c.r[7] = kText, c.r[8] = 0xBEEF;
    expect("words from r6 on: a signed number, a string, hexadecimal", format("%d %s %x", c), "-5 abc beef");

    // A 64-bit argument takes the next odd-even pair: after one word (r6) it is r7:r8; at r6
    // itself it skips to r7:r8 as well.
    c.r[6] = 1, c.r[7] = 1, c.r[8] = 2, c.r[9] = 7;
    expect("a long long after a word: r7:r8, the next word r9", format("%d %lld %d", c), "1 4294967298 7");
    expect("a long long first: r6 skipped, r7:r8", format("%lld", c), "4294967298");

    // Past r10: the caller's parameter area, 8 bytes above its stack pointer.
    for (unsigned r = 6; r <= 10; ++r) c.r[r] = r;
    rt::poke32(kStack + 8, 11), rt::poke32(kStack + 12, 12);
    expect("words past r10 from the stack", format("%d %d %d %d %d %d %d", c), "6 7 8 9 10 11 12");
    // A long long that no pair is left for: on the stack, 8-aligned, and the words after it too.
    rt::poke32(kStack + 16, 0), rt::poke32(kStack + 20, 99), rt::poke32(kStack + 24, 100);
    expect("a long long with only r10 left: from the stack, 8-aligned; later words after it",
           format("%d %d %d %d %d %d %lld %d", c), "6 7 8 9 10 11 99 100");

    // Doubles in f1-f8, then the stack (8-aligned, in the same area as the words, in order).
    for (unsigned f = 1; f <= 8; ++f) c.f[f] = f + 0.5;
    for (unsigned r = 6; r <= 10; ++r) c.r[r] = 0;
    put_double(kStack + 8, 9.25);
    expect("doubles in f1-f8, then from the stack", format("%.1f %.1f %.1f %.1f %.1f %.1f %.1f %.1f %.2f", c),
           "1.5 2.5 3.5 4.5 5.5 6.5 7.5 8.5 9.25");

    // Flags, widths (a '*' taking an argument; negative: left-justified), precisions, lengths.
    c.r[6] = kText, c.r[7] = 42, c.r[8] = 4, c.r[9] = static_cast<uint32_t>(-3), c.r[10] = static_cast<uint32_t>(-3);
    rt::poke32(kStack + 8, 7);
    expect("widths, flags and '*'", format("[%5s][%-4d][%*d][%*d]", c), "[  abc][42  ][  -3][7  ]");
    c.r[6] = 0x1FF, c.r[7] = 0x12345, c.r[8] = kText;
    expect("hh and h cut to their size; a precision cuts a string", format("%hhd %hu %.2s", c), "-1 9029 ab");
    c.r[6] = 0, c.r[7] = 0x70000000u;
    expect("a null string and one outside memory are named, not read", format("%s|%s", c),
           "(null)|(a string at 70000000, outside memory)");
    expect("%% and a conversion that isn't one, as written", format("100%% %y", c), "100% %y");

    // OSPanic(file, line, format, ...) stops the run, as the SDK halts.
    put_string(kText + 0x100, "file.c");
    put_string(kText + 0x200, "bad %d");
    c.r[3] = kText + 0x100, c.r[4] = 12, c.r[5] = kText + 0x200, c.r[6] = 3, c.lr = 0x80004004u;
    bool stopped = false;
    try {
        qilin_native_OSPanic(c);
    } catch (const rt::Stop& s) {
        stopped = s.kind == rt::Stop::Trap && s.value == 12;
    }
    check(stopped, "OSPanic stops the run, as a trap at its line");

    // The power and reset callbacks start as the SDK's defaults, which NULL puts back.
    {
        rt::Context k;
        k.r[3] = 0x80005000u;
        qilin_native_OSSetResetCallback(k);
        const uint32_t first = k.r[3];
        k.r[3] = 0;
        qilin_native_OSSetResetCallback(k);
        const uint32_t mine = k.r[3];
        k.r[3] = 0x80005100u;
        qilin_native_OSSetResetCallback(k);
        check(first == 0x800E4AB0u && mine == 0x80005000u && k.r[3] == 0x800E4AB0u,
              "OSSetResetCallback: the default first, the game's next, NULL putting the default back");
        k.r[3] = 0x80005200u;
        qilin_native_OSSetPowerCallback(k);
        check(k.r[3] == 0x800E4AC0u, "OSSetPowerCallback answers the default power callback first");
    }

    // OSGetResetCode: 0 from cold; after OSRestart, its code with the restart bit, in the new start.
    {
        rt::Context rc;
        qilin_native_OSGetResetCode(rc);
        check(rc.r[3] == 0, "OSGetResetCode is 0 from a cold start");
        rc.r[3] = 0x1234u;
        bool restarted = false;
        try {
            qilin_native_OSRestart(rc);
        } catch (const rt::Exit& e) {
            restarted = e.code == rt::kExitRestart;
        }
        check(restarted && rt::g_kept_code == 0x1234u, "OSRestart keeps its reset code for the new start");
        os.reset_code = rt::take_reset_code();  // (as OSInit takes it in the new start)
        qilin_native_OSGetResetCode(rc);
        check(rc.r[3] == 0x80001234u && !rt::g_kept_code, "the new start's OSGetResetCode answers it with the restart bit, once");
        os.reset_code.reset();
    }

    return failures ? 1 : 0;
}
