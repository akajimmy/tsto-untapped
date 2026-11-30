"""vtmethods.py VTABLE [COUNT] -- list a class's virtual methods: slot, target function, size and first instructions.

VTABLE is the address an object's first word points at (image offset, e.g. 0x1a51c48 for BGMenuContainer, as
printed by ARC_UI_DUMP / ARC_PEEK_UI). Short methods usually say what a field is: a getter that loads two
pointers and subtracts them is a list's size, and names the list's offset. Uses tools\\re.py for everything.
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PY = sys.executable


def re_py(*args):
    out = subprocess.run([PY, "-I", os.path.join(HERE, "re.py"), *args], capture_output=True, text=True)
    return out.stdout.splitlines()


def main():
    vt = int(sys.argv[1], 16)
    count = int(sys.argv[2]) if len(sys.argv) > 2 else 40
    cls = re_py("class", hex(vt + 0x10))
    print(cls[0] if cls else "?")
    for i in range(count):
        slot = vt + i * 8
        line = (re_py("slot", hex(slot)) or ["?"])[0]
        target = line.rsplit("0x", 1)[-1] if "->" in line or "points" in line else ""
        try:
            fn = int(target, 16)
        except ValueError:
            print(f"m{i:<3} {hex(slot)}: {line}")
            continue
        body = re_py("fn", hex(fn))
        head = body[0] if body else "?"
        insns = " ; ".join(" ".join(l.split()[1:]) for l in body[1:6])
        print(f"m{i:<3} +{i*8:#05x} {head:<40} {insns}")


if __name__ == "__main__":
    main()
