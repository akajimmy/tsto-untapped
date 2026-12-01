"""elfsyms.py PATTERN -- exported symbols of libscorpio.so whose name contains PATTERN, with image offsets.

Reads .dynsym / .dynstr directly; e.g. py tools\\elfsyms.py BGCoreJNIBridge lists the JNI entry points.
"""
import os
import struct
import sys

LIB = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "work", "lib", "arm64-v8a",
                   "libscorpio.so")


def main():
    pat = sys.argv[1] if len(sys.argv) > 1 else ""
    d = open(LIB, "rb").read()
    shoff, = struct.unpack_from("<Q", d, 0x28)
    shentsize, shnum = struct.unpack_from("<HH", d, 0x3a)
    secs = [struct.unpack_from("<IIQQQQIIQQ", d, shoff + i * shentsize) for i in range(shnum)]
    for name, typ, flags, addr, off, size, link, info, align, entsize in secs:
        if typ != 11:  # SHT_DYNSYM
            continue
        stroff = secs[link][4]
        for k in range(0, size, 24):
            st_name, st_info, st_other, st_shndx, st_value, st_size = struct.unpack_from("<IBBHQQ", d, off + k)
            if not st_value:
                continue
            s = d[stroff + st_name:d.index(b"\0", stroff + st_name)].decode("latin-1")
            if pat in s:
                print(f"{st_value:#x}  {st_size:6d}  {s}")


if __name__ == "__main__":
    main()
