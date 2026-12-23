#!/usr/bin/env python3
"""The replaced SDK functions with no native code, from the decomp's symbols: no disc needed.

  unregistered_natives.py [--build SOME01] [--public] [--sdk-source DIR ...]

`qilin lift --runtime` turns every function of a replaced library into a call to its native
replacement, and a function nobody registered stops the game when it is called (native.hpp).
runtime_todo.py finds which of those lifted code calls, but it needs main.dol. This needs only the
repository: the library table of a build (recomp/src/builds.cpp), what is lifted anyway
(recomp/src/libraries.cpp: names and translation units), the decomp's symbols and splits
(third_party/rhf) and the runtime's registrations (QILIN_NATIVE* in recomp/runtime). It lists, by
library, each replaced function no registration names.

--public keeps the API's names (no leading underscore, not a file-local helper), the ones the
game's own code could call. --sdk-source points at a decompiled SDK's C sources (one or more
folders): a function some SDK source calls is marked with the files that call it, so the ones
left unmarked are called only from outside the SDK (the linker keeps no function nobody calls):
from the game, unless the build kept it for another reason. Each is worth a native or a reason.
"""
import argparse
import collections
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LIBRARY = re.compile(r'\{0x([0-9A-Fa-f]{8}), 0x([0-9A-Fa-f]{8}), "([^"]+)", (Lift|Replace|Drop)\}')
REGISTRATION = re.compile(r"\bQILIN_NATIVE(?:_OPTIONAL|_CODE)?\((\w+)")
SYMBOL = re.compile(r"^(\S+) = \.text:0x([0-9A-Fa-f]{8}); // type:function size:0x([0-9A-Fa-f]+)(.*)$")
SPLIT_TEXT = re.compile(r"^\s+\.text\s+start:0x([0-9A-Fa-f]{8}) end:0x([0-9A-Fa-f]{8})")
WORD = re.compile(r"[A-Za-z_]\w*")


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def libraries(build):
    """[(lo, hi, name, plan)] of the build's table in builds.cpp ("SOME01" is kSome01Libraries)."""
    src = read(os.path.join(ROOT, "recomp", "src", "builds.cpp"))
    table = f"k{build[0]}{build[1:].lower()}Libraries[]"
    at = src.find(table)
    if at < 0:
        sys.exit(f"unregistered_natives: no {table} in builds.cpp")
    body = src[at:src.index("};", at)]
    rows = [(int(lo, 16), int(hi, 16), name, plan) for lo, hi, name, plan in LIBRARY.findall(body)]
    if len(rows) < 10:
        sys.exit(f"unregistered_natives: only {len(rows)} libraries in {table}; has its format changed?")
    return rows


def string_array(src, name):
    at = src.index(name)
    return set(re.findall(r'"([^"]+)"', src[at:src.index("};", at)]))


def lift_lists():
    src = read(os.path.join(ROOT, "recomp", "src", "libraries.cpp"))
    return string_array(src, "kLiftAnyway[]"), string_array(src, "kLiftUnits[]"), string_array(src, "kNativeAnyway[]")


def registrations():
    runtime = os.path.join(ROOT, "recomp", "runtime")
    names = set()
    for f in os.listdir(runtime):
        if f.endswith(".cpp"):
            names.update(REGISTRATION.findall(read(os.path.join(runtime, f))))
    return names


def units(splits):
    """[(lo, hi, unit)]: each translation unit's .text range."""
    out, unit = [], None
    for line in read(splits).splitlines():
        if line and not line[0].isspace() and line.rstrip().endswith(":"):
            unit = line.rstrip()[:-1]
        elif unit and (m := SPLIT_TEXT.match(line)):
            out.append((int(m[1], 16), int(m[2], 16), unit))
    return out


def unregistered(build="SOME01"):
    """{library: [(name, address, unit)]}: the replaced functions no registration names."""
    decomp = os.path.join(ROOT, "third_party", "rhf", build)
    libs = libraries(build)
    lift_anyway, lift_units, native_anyway = lift_lists()
    registered = registrations()
    ranges = units(os.path.join(decomp, "splits.txt"))
    out = collections.defaultdict(list)
    for line in read(os.path.join(decomp, "symbols.txt")).splitlines():
        m = SYMBOL.match(line)
        if not m:
            continue
        name, addr = m[1], int(m[2], 16)
        lib = next((row for row in libs if row[0] <= addr < row[1]), None)
        if lib is None or name in registered:
            continue
        unit = next((u for lo, hi, u in ranges if lo <= addr < hi), "")
        plan = "Replace" if name in native_anyway else lib[3]
        if plan == "Lift" or (name not in native_anyway and (name in lift_anyway or unit in lift_units)):
            continue
        out[lib[2]].append((name, addr, unit, "scope:local" in m[4]))
    return out


def public(name, local):
    return not local and not name.startswith("_") and name[:1].isupper()


def sdk_callers(folders, names):
    """{name: {file}}: the C sources that use each name other than to define or declare it."""
    found = collections.defaultdict(set)
    for folder in folders:
        for here, _, files in os.walk(folder):
            for f in files:
                if not f.endswith((".c", ".cpp")):
                    continue
                for line in read(os.path.join(here, f)).splitlines():
                    s = line.strip()
                    if s.startswith(("//", "/*", "*")):
                        continue
                    for w in set(WORD.findall(s)) & names:
                        definition = re.match(r"^(static\s+|extern\s+|inline\s+)*[A-Za-z_][\w\s\*]*\b" + w + r"\s*\(", s)
                        if definition and not s.startswith("return") and "=" not in s.split(w)[0]:
                            continue
                        found[w].add(f)
    return found


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", default="SOME01", help="the decomp's build (third_party/rhf/<build>)")
    ap.add_argument("--public", action="store_true", help="only the API's names")
    ap.add_argument("--sdk-source", nargs="+", default=[], metavar="DIR", help="decompiled SDK sources to find callers in")
    args = ap.parse_args()
    todo = unregistered(args.build)
    if args.public:
        todo = {lib: [f for f in fs if public(f[0], f[3])] for lib, fs in todo.items()}
    names = {f[0] for fs in todo.values() for f in fs}
    callers = sdk_callers(args.sdk_source, names) if args.sdk_source else None
    for lib in sorted(todo, key=lambda k: min(f[1] for f in todo[k]) if todo[k] else 0):
        if not todo[lib]:
            continue
        print(f"{lib}: {len(todo[lib])}")
        for name, addr, unit, _ in todo[lib]:
            mark = ""
            if callers is not None:
                mark = "  called by " + ", ".join(sorted(callers[name])) if callers.get(name) else "  NO SDK CALLER"
            print(f"  {addr:08X} {name}  ({unit or 'no unit'}){mark}")


if __name__ == "__main__":
    main()
