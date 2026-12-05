import struct
import sys

# BSV3 as decoded from homerwhale.bsv3 (2026-12-04): u16 version 0x103, u16 region count, u8 flag; regions
# (u8 name length incl. NUL, name, u16 x y w h); u16 frame count; frames (u16 part count, u8, parts of 27 bytes:
# u16 region, f32 x y, f32 a b c d, u8 alpha); then the animation table, dumped raw for reading.
d = open(sys.argv[1], "rb").read()
ver, nreg, flag = struct.unpack_from("<HHB", d, 0)
o = 5
names = []
for i in range(nreg):
    n = d[o]
    names.append(d[o + 1:o + n].split(b"\0")[0].decode())
    o += 1 + n + 8
nframes = struct.unpack_from("<H", d, o)[0]
o += 2
counts = []
for f in range(nframes):
    pc = struct.unpack_from("<H", d, o)[0]
    o += 3
    for p in range(pc):
        reg = struct.unpack_from("<H", d, o)[0]
        if reg >= nreg:
            raise SystemExit("frame %d part %d: region %d out of range at %#x" % (f, p, reg, o))
        o += 27
    counts.append(pc)
print("frames %d; frames end at %#x of %#x" % (nframes, o, len(d)))
print("empty frames:", [i for i, c in enumerate(counts) if c == 0])
print("frame 20..30 part counts:", counts[20:31])
# animation table
rest = d[o:]
print("rest %d bytes; first 64:" % len(rest), " ".join("%02x" % b for b in rest[:64]))
na = struct.unpack_from("<H", rest, 0)[0]
q = 2
print("animation count (u16):", na)
for a in range(min(na, 80)):
    n = rest[q]
    name = rest[q + 1:q + n].split(b"\0")[0].decode("latin-1")
    start, end = struct.unpack_from("<HH", rest, q + 1 + n)
    q += 1 + n + 4
    mark = "  <- holds frame 24" if start <= 24 <= end else ""
    empty = [i for i in range(start, end + 1) if i < len(counts) and counts[i] == 0]
    print("  %-28s frames %d..%d%s%s" % (name, start, end, mark, ("  empty: %s" % empty) if empty else ""))
print("table ends at +%d of %d" % (q, len(rest)))
