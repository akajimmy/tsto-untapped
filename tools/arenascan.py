"""arenascan.py -- functions that take space from a menu's element block (MenuManager pool entry: base +0,
cursor +8, capacity +0x10, remaining +0x18; the menu keeps its entry at +0x18).

The pattern (0x12807e4, the Rect element): ldr xA, [xM, #0x18]; ... ldr xB, [xA, #0x18]; ... sub xB, xB, ...;
str xB, [xA, #0x18] within a few instructions. Prints each function with the amount taken.
"""
import os
import re
import sys

GEN = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "androidrecomp", "generated")
INSN = re.compile(r"/\* ([0-9a-f]+): (.*?) \*/")
FN = re.compile(r"^void fn0_([0-9a-f]+)\(")


def main():
    hits = []
    for name in sorted(os.listdir(GEN)):
        if not name.startswith("lifted_"):
            continue
        fn = None
        window = []
        for line in open(os.path.join(GEN, name), encoding="utf-8", errors="replace"):
            m = FN.match(line)
            if m:
                fn, window = m.group(1), []
                continue
            m = INSN.search(line)
            if not m:
                continue
            addr, ins = m.group(1), m.group(2)
            window.append((addr, ins))
            window = window[-10:]
            s = re.match(r"str (x\d+), \[(x\d+), #0x18\]", ins)
            if not s:
                continue
            reg, base = s.group(1), s.group(2)
            subs = [i for a, i in window if re.match(rf"sub {reg}, {reg}, ", i)]
            loads = [i for a, i in window if re.match(rf"ldr {reg}, \[{base}, #0x18\]", i)]
            cur = [i for a, i in window if re.match(rf"ldr x\d+, \[{base}, #8\]", i)]
            if subs and loads and cur:
                hits.append((fn, addr, subs[-1]))
    for fn, addr, sub in hits:
        print(f"fn {fn}  at {addr}: {sub}")
    print(f"{len(hits)} sites")


if __name__ == "__main__":
    sys.exit(main())
