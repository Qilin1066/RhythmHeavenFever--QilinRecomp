#!/usr/bin/env python3
"""guest.hpp's floating-point and quantisation helpers against the differential test's model, with no disc.

tools/difftest/paired.py is the reference the Unicorn differential test runs beside the original
code, written from the IBM 750CL user's manual apart from guest.hpp: the same specification, other
code. The differential test needs the game; this needs nothing. It draws seeded random operands
(singles, doubles, rounding ties, values at the edge of the single range, infinities, NaNs with
payloads), has `qilin_tests --paired-model` compute each case with guest.hpp's helpers
(fadd ... fmas, frsp, lfs, stfs, psq_l, psq_st through every GQR type and scale), computes the same
with the model, and fails on any difference.

Left out, as the differential test leaves them out: cases where non-IEEE mode flushes a denormal
operand or result (OSInit sets FPSCR[NI]; the model, like Unicorn, is IEEE). A psq_st of a denormal
single is not one of those: the 750CL stores a zero of its sign whatever the mode, on both sides.

    paired_model_test.py --tests path/to/qilin_tests [--cases 4000] [--seed 1]
"""
import argparse
import os
import random
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "difftest"))
import paired  # noqa: E402

SIGN = paired.SIGN
MIN_SINGLE = 2.0 ** -126


def f2b(x):
    return paired.d2b(x)


def single_bits(x):
    """x rounded to a single, as a double's bits."""
    return paired.d2b(struct.unpack("<f", struct.pack("<f", x))[0])


SPECIALS = [0.0, -0.0, 1.0, -1.0, 0.5, 3.0, -2.5, 2147483648.0, 3.4028234663852886e38, -3.4028234663852886e38,
            MIN_SINGLE, -MIN_SINGLE, 2.0 ** 127, 2.0 ** 128, 1e300, -1e-300]
NANS_AND_INFS = [0x7FF0000000000000, 0xFFF0000000000000, 0x7FF8000000000000, 0xFFF8000000001234,
                 0x7FF4000000000000, 0x7FF0000000000001, 0x7FF00000E0000000, 0xFFF7FFFFFFFFFFFF]


def operand(rng):
    """An FPR's bits: mostly what game code holds, and the edges of every rounding rule."""
    k = rng.random()
    if k < 0.35:  # a single
        return single_bits(rng.uniform(-1000.0, 1000.0) * 2.0 ** rng.randrange(-40, 40))
    if k < 0.5:  # a double that isn't a single
        return f2b(rng.uniform(-1e6, 1e6) * 2.0 ** rng.randrange(-60, 60))
    if k < 0.6:
        return f2b(rng.choice(SPECIALS))
    if k < 0.68:
        return rng.choice(NANS_AND_INFS)
    if k < 0.76:  # around the largest single: rounding to it, or overflowing to infinity
        return f2b(rng.choice([1.0, -1.0]) * 3.4028234663852886e38 * rng.uniform(0.25, 2.0))
    if k < 0.86:  # a rounding tie, or just either side of one, at single precision
        m = rng.getrandbits(23) | 1 << 23
        tie = (2 * m + 1) * 2.0 ** -24
        nudge = rng.choice([0.0, 2.0 ** -40, -2.0 ** -40])
        return f2b(rng.choice([1.0, -1.0]) * (tie + nudge) * 2.0 ** rng.randrange(-100, 100))
    if k < 0.92:  # just above the smallest normal single (results may round to it)
        return f2b(rng.choice([1.0, -1.0]) * MIN_SINGLE * rng.uniform(1.0, 4.0))
    return rng.getrandbits(64)


def multiplier(rng):
    """frC of a single-precision multiply: a single's significand (lifted code stops on any other)."""
    b = operand(rng)
    return b if paired.is_nan(b) else b & ~0x1FFFFFFF


def denormal_d(b):
    return (b >> 52) & 0x7FF == 0 and b & ~SIGN != 0


def denormal_s(b):
    """A nonzero value below the smallest normal single (NaNs and infinities aren't)."""
    if (b >> 52) & 0x7FF == 0x7FF:
        return False
    return 0.0 < abs(paired.b2d(b)) < MIN_SINGLE


DOUBLE = {
    "fadd": (2, lambda a, b: paired.add(a, b)),
    "fsub": (2, lambda a, b: paired.add(a, b, True)),
    "fmul": (2, lambda a, c: paired.mul(a, c)),
    "fdiv": (2, lambda a, b: paired.div(a, b)),
}
SINGLE = {
    "fadds": (2, lambda a, b: paired.to_single(paired.add(a, b))),
    "fsubs": (2, lambda a, b: paired.to_single(paired.add(a, b, True))),
    "fmuls": (2, lambda a, c: paired.to_single(paired.mul(a, c))),
    "fdivs": (2, lambda a, b: paired.to_single(paired.div(a, b))),
}


class Cpu:
    """The registers paired.Paired reads and writes, without Unicorn."""
    UC_PPC_REG_0, UC_PPC_REG_FPR0, UC_PPC_REG_CR = 0, 32, 64

    def __init__(self):
        self.regs = [0] * 65

    def reg_read(self, r):
        return self.regs[r]

    def reg_write(self, r, v):
        self.regs[r] = v


EA = 0x1000


def model_psq(load, gqr, w, mem, p0=0, p1=0):
    """psq_l f1,0(r3) or psq_st f1,0(r3) with GQR0 = gqr, through the model's own decoding."""
    cpu = Cpu()
    buf = bytearray(mem)

    def read(ea, n):
        return bytes(buf[ea - EA:ea - EA + n]) if EA <= ea and ea + n <= EA + len(buf) else None

    def write(ea, blob):
        if EA <= ea and ea + len(blob) <= EA + len(buf):
            buf[ea - EA:ea - EA + len(blob)] = blob
            return True
        return False

    model = paired.Paired(cpu, Cpu, read, write)
    model.gqr[0] = gqr
    cpu.regs[3] = EA
    cpu.regs[32 + 1], model.ps1[1] = p0, p1
    word = (56 if load else 60) << 26 | 1 << 21 | 3 << 16 | w << 15
    stop = model.execute(0x80003000, word)
    if stop is not None:
        return "stop" if stop[0] == 6 else f"fault {stop}"
    return f"{cpu.regs[33]:016X} {model.ps1[1]:016X}" if load else buf.hex().upper()


def gqr_value(rng):
    def half():
        t = rng.choice([0, 4, 5, 6, 7, 0, 4, 5, 6, 7, 1, 2, 3]) if rng.random() < 0.97 else rng.randrange(8)
        return t, rng.choice([0, rng.randrange(-8, 9), rng.randrange(-32, 32)]) & 0x3F
    lt, ls = half()
    st, ss = half()
    return ls << 24 | lt << 16 | ss << 8 | st


def store_value(rng, gqr):
    """A value for psq_st: mostly inside the store type's range at its scale, or at its edges."""
    scale = paired.scale_of((gqr >> 8) & 0x3F)
    k = rng.random()
    if k < 0.5:
        return f2b(rng.uniform(-300.0, 70000.0) * 2.0 ** -scale)
    if k < 0.6:  # just around an integer: truncation toward zero
        return f2b((rng.randrange(-300, 300) + rng.choice([0.0, 0.5, 0.999, -0.001])) * 2.0 ** -scale)
    if k < 0.7:  # a denormal or tiny single: stored as a zero of its sign when the type is single
        return f2b(rng.choice([1.0, -1.0]) * rng.choice([1e-40, 1e-45, 2.0 ** -127, 1e-300]))
    return operand(rng)


def cases(rng, n):
    for _ in range(n):
        k = rng.random()
        if k < 0.2:
            op = rng.choice(list(DOUBLE))
            yield op, [operand(rng), operand(rng)]
        elif k < 0.4:
            op = rng.choice(list(SINGLE))
            yield op, [operand(rng), multiplier(rng) if op == "fmuls" else operand(rng)]
        elif k < 0.5:
            yield "fma", [operand(rng), operand(rng), operand(rng), rng.getrandbits(1), rng.getrandbits(1)]
        elif k < 0.6:
            yield "fmas", [operand(rng), multiplier(rng), operand(rng), rng.getrandbits(1), rng.getrandbits(1)]
        elif k < 0.66:
            yield "frsp", [operand(rng)]
        elif k < 0.71:
            word = rng.choice([rng.getrandbits(32), paired.double_to_single_bits(operand(rng))])
            yield "lfs", [word]
        elif k < 0.76:
            yield "stfs", [operand(rng)]
        elif k < 0.88:
            gqr = gqr_value(rng)
            mem = bytearray(rng.randbytes(16))
            if (gqr >> 16) & 7 == 0 and rng.random() < 0.7:  # singles, as a game stores them
                mem[0:4] = struct.pack(">I", paired.double_to_single_bits(operand(rng)))
                mem[4:8] = struct.pack(">I", paired.double_to_single_bits(operand(rng)))
            yield "psq_l", [gqr, rng.getrandbits(1), bytes(mem)]
        else:
            gqr = gqr_value(rng)
            yield "psq_st", [gqr, rng.getrandbits(1), store_value(rng, gqr), store_value(rng, gqr), rng.randbytes(16)]


def model_result(op, args):
    """The model's answer, or None where non-IEEE mode makes it a known difference."""
    if op in DOUBLE:
        a, b = args
        r = DOUBLE[op][1](a, b)
        return None if denormal_d(a) or denormal_d(b) or denormal_d(r) else f"{r:016X}"
    if op in SINGLE:
        a, b = args
        r = SINGLE[op][1](a, b)
        return None if denormal_s(a) or denormal_s(b) or denormal_s(r) else f"{r:016X}"
    if op in ("fma", "fmas"):
        a, c, b, sub, neg = args
        r = paired.fma(a, c, b, sub, neg)
        if op == "fma":
            return None if any(denormal_d(x) for x in (a, b, c, r)) else f"{r:016X}"
        r = paired.to_single(r)
        return None if any(denormal_s(x) for x in (a, b, c, r)) else f"{r:016X}"
    if op == "frsp":
        (b,) = args
        r = paired.frsp(b)
        return None if denormal_d(b) or denormal_s(r) else f"{r:016X}"
    if op == "lfs":
        return f"{paired.single_to_double_bits(args[0]):016X}"
    if op == "stfs":
        return f"{paired.double_to_single_bits(args[0]):08X}"
    if op == "psq_l":
        gqr, w, mem = args
        return model_psq(True, gqr, w, mem)
    gqr, w, p0, p1, mem = args
    return model_psq(False, gqr, w, mem, p0, p1)


def line(op, args):
    def text(x):
        return x.hex() if isinstance(x, (bytes, bytearray)) else f"{x:X}"
    return " ".join([op] + [text(x) for x in args])


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--tests", required=True, help="the qilin_tests executable")
    ap.add_argument("--cases", type=int, default=4000)
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()
    rng = random.Random(a.seed)
    todo = list(cases(rng, a.cases))
    fd, path = tempfile.mkstemp(prefix="qilin-paired-", suffix=".txt")
    try:
        with os.fdopen(fd, "w", newline="\n") as f:
            for op, args in todo:
                f.write(line(op, args) + "\n")
        run = subprocess.run([a.tests, "--paired-model", path], capture_output=True, text=True, timeout=60)
    finally:
        os.remove(path)
    if run.returncode != 0:
        print(run.stderr, file=sys.stderr)
        print(f"qilin_tests --paired-model exited with status {run.returncode}", file=sys.stderr)
        return 1
    got = run.stdout.splitlines()
    if len(got) != len(todo):
        print(f"{len(got)} results for {len(todo)} cases", file=sys.stderr)
        return 1
    compared, skipped, wrong = 0, 0, []
    per_op = {}
    for (op, args), lifted in zip(todo, got):
        want = model_result(op, args)
        if want is None:
            skipped += 1
            continue
        compared += 1
        per_op[op] = per_op.get(op, 0) + 1
        if lifted.strip().upper() != want.upper():
            wrong.append(f"{line(op, args)}: guest.hpp {lifted.strip()}, model {want}")
    for w in wrong[:20]:
        print(w, file=sys.stderr)
    print(f"{compared} cases compared ({', '.join(f'{k} {v}' for k, v in sorted(per_op.items()))}); "
          f"{skipped} left out (non-IEEE flush); {len(wrong)} differ")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
