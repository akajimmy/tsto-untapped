r"""vtdump.py VTABLE [COUNT] [BASEVTABLE]: the methods of a class, one line each (read only).

VTABLE is the address as stored in an object (image offset). Prints method index, byte offset, function address and
its instruction count (from re.py fn), and marks a method that differs from BASEVTABLE's at the same index (the
class's own override). Stops at COUNT methods (default 64) or at the first slot that is not a function.
Run with py -I (tools\re.py shadows the library's re).
"""
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
LIB = os.path.join(os.path.dirname(HERE), "lib-shipped", "arm64-v8a", "libscorpio.so")


def relocs():
    d = open(LIB, "rb").read()
    shoff, = struct.unpack_from("<Q", d, 0x28)
    shentsize, shnum = struct.unpack_from("<HH", d, 0x3a)
    rel = {}
    for i in range(shnum):
        typ, = struct.unpack_from("<I", d, shoff + i * shentsize + 4)
        off, size = struct.unpack_from("<QQ", d, shoff + i * shentsize + 0x18)
        if typ == 4:  # SHT_RELA
            for p in range(off, off + size, 24):
                r_off, r_info, r_add = struct.unpack_from("<QQq", d, p)
                if r_info & 0xffffffff == 0x403:  # R_AARCH64_RELATIVE
                    rel[r_off] = r_add
    return rel


def size_of(addr):
    out = subprocess.run([sys.executable, "-I", os.path.join(HERE, "re.py"), "fn", hex(addr)], capture_output=True,
                         text=True, encoding="utf-8", errors="replace", env=dict(os.environ, PYTHONIOENCODING="utf-8")).stdout
    first = out.splitlines()[0] if out else ""
    return first[first.find("(") + 1:first.find(" instructions")] if "instructions" in first else "?"


def main():
    vt = int(sys.argv[1], 16)
    count = int(sys.argv[2]) if len(sys.argv) > 2 else 64
    base = int(sys.argv[3], 16) if len(sys.argv) > 3 else None
    rel = relocs()
    for i in range(count):
        fn = rel.get(vt + 8 * i)
        if fn is None:
            break
        own = "" if base is None else ("  own" if rel.get(base + 8 * i) != fn else "")
        print(f"method {i:3}  +0x{8 * i:03x}  fn {fn:x}  {size_of(fn):>5} instructions{own}", flush=True)


if __name__ == "__main__":
    main()
