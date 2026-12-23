#!/usr/bin/env python3
"""tools/analysis/unregistered_natives.py on the repository itself: no disc needed.

The decomp's symbols with the runtime lift's plan: a function of a lifted translation unit (AX,
OSThread.c), one lifted anyway (OSReport, GXInitTexObj) and one with native code (GXInit,
VISetTimeToDimming) are not listed; a replaced function without native code is, under its library,
with its translation unit. And the SDK-caller scan tells a call from a definition, a declaration
and a comment.
"""
import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "analysis"))
import unregistered_natives as u  # noqa: E402

failures = 0


def check(ok, what):
    global failures
    print(("ok   " if ok else "FAIL ") + what)
    failures += not ok


todo = u.unregistered("SOME01")
listed = {name: lib for lib, fs in todo.items() for name, *_ in fs}
check(listed.get("__GXSetVAT") == "gx", "a replaced GX function without native code is listed under gx")
check(dict((f[0], f[2]) for f in todo["gx"]).get("__GXSetVAT") == "revolution/gx/GXAttr.c", "with its translation unit")
for name in ["AXInit", "OSCreateThread", "OSReport", "GXInitTexObj", "__GXInitGX"]:
    check(name not in listed, f"{name} is lifted: not listed")
for name in ["GXInit", "VISetTimeToDimming", "OSInit", "WPADRead", "SelectThread"]:
    check(name not in listed, f"{name} has native code: not listed")
check(u.public("GXInitTlutRegion", False) and not u.public("__GXSetVAT", False) and not u.public("OnShutdown", True),
      "--public keeps the API's names: no leading underscore, no file-local helper")

with tempfile.TemporaryDirectory() as tmp:
    with open(os.path.join(tmp, "a.c"), "w", encoding="utf-8") as f:
        f.write("void Foo(void);\nvoid Foo(void) {\n}\n// Bar();\nstatic void Baz(int x) { Bar(x); }\nvoid* p = Qux;\n")
    found = u.sdk_callers([tmp], {"Foo", "Bar", "Baz", "Qux"})
    check("Foo" not in found and "Baz" not in found, "a definition or declaration is no call")
    check(found.get("Bar") == {"a.c"} and found.get("Qux") == {"a.c"}, "a call or a pointer taken is")

print("FAILED" if failures else "all passed")
sys.exit(1 if failures else 0)
