"""vtnames.py ADDR... -- C++ class names (RTTI) for libscorpio.so code or vtable addresses.

For a function address: every vtable slot (relocated pointer) that holds it, with the slot's method index and
the class name from the vtable's type info. For a vtable address as stored in an object (vtable + 0x10): the
class name. Addresses are image offsets.
"""
import struct
import sys
import os

HERE = os.path.dirname(os.path.abspath(__file__))
LIB = os.path.join(os.path.dirname(HERE), "lib-shipped", "arm64-v8a", "libscorpio.so")


def load():
    d = open(LIB, "rb").read()
    shoff, = struct.unpack_from("<Q", d, 0x28)
    shentsize, shnum = struct.unpack_from("<HH", d, 0x3a)
    rel = {}
    for i in range(shnum):
        name, typ, flags, addr, off, size = struct.unpack_from("<IIQQQQ", d, shoff + i * shentsize)
        if typ == 4:  # SHT_RELA
            for k in range(0, size, 24):
                r_off, r_info, r_add = struct.unpack_from("<QQq", d, off + k)
                if (r_info & 0xffffffff) in (1027, 257):  # R_AARCH64_RELATIVE / ABS64
                    rel[r_off] = r_add
    return d, rel


def cstr(d, a):
    return d[a:d.index(b"\0", a)].decode("latin-1")


def vt_name(d, rel, vt):
    """vt = the address objects store (start of the method array)."""
    ti = rel.get(vt - 8)
    if not ti:
        return None
    nm = rel.get(ti + 8)
    return cstr(d, nm) if nm else None


def main():
    d, rel = load()
    rev = {}
    for slot, tgt in rel.items():
        rev.setdefault(tgt, []).append(slot)
    for arg in sys.argv[1:]:
        a = int(arg, 16)
        n = vt_name(d, rel, a)
        if n:
            print(f"{a:#x}: vtable of {n}")
            continue
        for slot in sorted(rev.get(a, [])):
            # walk back to the vtable start: the slot before the methods is the type-info pointer, and the
            # one before that offset-to-top (0, not relocated)
            for back in range(0, 0x1000, 8):
                vt = slot - back
                n = vt_name(d, rel, vt)
                if n and (vt - 16) not in rel:
                    print(f"{a:#x}: method {back // 8} of {n} (vtable {vt:#x}, slot {slot:#x})")
                    break
            else:
                print(f"{a:#x}: slot {slot:#x}, no vtable found")


if __name__ == "__main__":
    main()
