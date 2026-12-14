"""ppm2png.py IN.ppm OUT.png [MAXW] -- binary PPM (P6, as arc_boot --shot and the GL census write) to PNG,
downscaled to at most MAXW pixels wide (default: full size). Prints size and how much of it is non-black."""
# This folder has its own re.py (the reverse-engineering helper). Started as a script, Python would put this
# folder first on its search path and that file would hide the standard re module, so the folder is taken off.
import os as _os, sys as _sys
_sys.path[:] = [p for p in _sys.path if _os.path.abspath(p or '.') != _os.path.dirname(_os.path.abspath(__file__))]
import struct
import sys
import zlib


def main(src, dst, maxw=0):
    d = open(src, 'rb').read()
    parts = d.split(b'\n', 3)
    w, h = map(int, parts[1].split())
    px = parts[3][:w * h * 3]
    s = max(1, w // maxw) if maxw else 1
    W, H = w // s, h // s
    rows = []
    for y in range(H):
        row = bytearray(b'\x00')
        base = y * s * w
        for x in range(W):
            i = (base + x * s) * 3
            row += px[i:i + 3]
        rows.append(bytes(row))

    def ch(t, b):
        return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))

    open(dst, 'wb').write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 2, 0, 0, 0))
                          + ch(b'IDAT', zlib.compress(b''.join(rows), 6)) + ch(b'IEND', b''))
    sample = px[::997]
    print(f'{src}: {w}x{h}, {sum(1 for b in sample if b) * 100 // max(1, len(sample))}% non-zero bytes -> {dst}')


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 0)
