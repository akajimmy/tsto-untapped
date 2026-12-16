"""sharp_splash.py -- keep the sharper loading screen when the server sends the same one again with smaller pictures.

    py -I tools\\sharp_splash.py OVERLAY --assets=work-springfield\\assets

A loading screen is a package core-splashes-TIER-rN in an event's folder (0 the index, 1 the archive). On 2026-12-13
the Christmas one came again under the name "large" with the pictures of the "medium" size: 1422 x 800 in place of
2731 x 1536. The game uses the revision the server names and leaves the older one on the disk.

For each such package this looks for another revision beside it with the same pictures, larger, and writes a package
with those into OVERLAY, which the port opens in place of the game's (ARC_ASSET_OVERLAY). The game's own files are only
read. Nothing is written when the art differs (a new loading screen stays as the server sent it) or when there is
nothing larger; a file named none says it was looked at.
"""
import io
import os
import re
import struct
import sys
import zipfile
import zlib

NAME = re.compile(r"^(core-splashes-[a-z0-9]+)-r(\d+)$")


def picture_size(z, name):
    """Width and height of a .rgb's picture: its .txt when it has one, as the file's own size is a power of two."""
    for txt in (name + ".txt", name[:-4] + ".txt"):
        if txt in z.namelist():
            w, h = z.read(txt).decode().strip().split(",")[:2]
            return int(w), int(h)
    with z.open(name) as f:
        return struct.unpack("<IHH", f.read(8))[1:]


def same_art(a, b, name):
    """The two pictures sampled at the same places: the mean difference of their colours, 0 to 255."""
    sizes, data = [], []
    for z in (a, b):
        raw = z.read(name)
        fmt, tw, th = struct.unpack("<IHH", raw[:8])
        if fmt != 0 or len(raw) != 8 + 4 * tw * th:  # (only plain RGBA 8888, as these packages have)
            return None
        sizes.append((tw, picture_size(z, name)))
        data.append(raw)
    total = n = 0
    for gy in range(24):
        for gx in range(24):
            mean = []
            for (tw, (w, h)), raw in zip(sizes, data):
                # The mean of a small patch, as one picture is a scaled copy of the other.
                px, py, r = int((gx + 0.5) * w / 24), int((gy + 0.5) * h / 24), max(1, w // 200)
                acc, k = [0, 0, 0, 0], 0
                for y in range(max(0, py - r), min(h, py + r + 1)):
                    for x in range(max(0, px - r), min(w, px + r + 1)):
                        at = 8 + 4 * (y * tw + x)
                        for c in range(4):
                            acc[c] += raw[at + c]
                        k += 1
                mean.append([v / k for v in acc])
            total += sum(abs(p - q) for p, q in zip(*mean)) / 4
            n += 1
    return total / n


def read_index(b):
    """(everything before the entries, the entries) of a package's index."""
    if b[:4] != b"BGrm" or struct.unpack(">I", b[-4:])[0] != zlib.crc32(b[:-4]) & 0xFFFFFFFF:
        raise ValueError("not an index this tool knows")
    at = 12
    at += 2 + struct.unpack(">H", b[at:at + 2])[0]
    count, length = struct.unpack(">HH", b[at:at + 4])
    if count != 1:
        raise ValueError("more than one archive")
    at += 4 + length
    n = struct.unpack(">H", b[at:at + 2])[0]
    at += 2
    head, entries = b[:at], []
    for _ in range(n):
        size = struct.unpack(">H", b[at:at + 2])[0]
        entries.append(b[at + 2:at + 2 + size])
        at += 2 + size
    if at != len(b) - 4:
        raise ValueError("the index has more in it than entries")
    return head, entries


def entry_name(e):
    return e[1:e[0]].decode()


def build(wanted, larger):
    """(index, archive): the wanted package with the larger one's pictures (and the sizes that go with them)."""
    za, zb = (zipfile.ZipFile(os.path.join(d, "1")) for d in (wanted, larger))
    old_crc = zlib.crc32(open(os.path.join(wanted, "1"), "rb").read()) & 0xFFFFFFFF
    head, entries = read_index(open(os.path.join(wanted, "0"), "rb").read())
    if head.count(struct.pack(">I", old_crc)) != 1:
        raise ValueError("the archive's checksum is not where it was expected")
    buf, sizes = io.BytesIO(), {}
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as out:
        for i in za.infolist():
            src = zb if i.filename in zb.namelist() else za
            data = src.read(i.filename)
            zi = zipfile.ZipInfo(i.filename, date_time=(1980, 1, 1, 0, 0, 0))
            zi.compress_type = i.compress_type
            out.writestr(zi, data)
            sizes[i.filename] = len(data)
    archive = buf.getvalue()
    body = b""
    for e in entries:  # an entry ends with the file's size (4 bytes) and four more that stay
        e = e[:-8] + struct.pack(">I", sizes[entry_name(e)]) + e[-4:]
        body += struct.pack(">H", len(e)) + e
    index = head.replace(struct.pack(">I", old_crc), struct.pack(">I", zlib.crc32(archive) & 0xFFFFFFFF)) + body
    return index + struct.pack(">I", zlib.crc32(index) & 0xFFFFFFFF), archive


def larger_than(wanted, other):
    """None when other has the same pictures, all at least as large and the background 1.2 times; else the reason."""
    za, zb = (zipfile.ZipFile(os.path.join(d, "1")) for d in (wanted, other))
    pictures = [n for n in za.namelist() if n.endswith(".rgb")]
    if not pictures or any(n not in zb.namelist() for n in pictures):
        return "not the same pictures"
    grown = []
    for n in pictures:
        (w, h), (w2, h2) = picture_size(za, n), picture_size(zb, n)
        if w2 < w or h2 < h:
            return f"{n} is not larger"
        grown.append((w * h, n, w2 / w, h2 / h))
    grown.sort(reverse=True)
    if grown[0][2] < 1.2 or abs(grown[0][2] - grown[0][3]) > 0.03 * grown[0][2]:
        return "the background is not a larger copy"
    for _, n, _, _ in grown[:6]:  # the biggest pictures: background, characters
        d = same_art(za, zb, n)
        if d is None or d > 14:
            return f"{n} is other art ({'format' if d is None else round(d, 1)})"
    return None


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    assets = next((a[9:] for a in sys.argv[1:] if a.startswith("--assets=")), None)
    if len(args) != 1 or not assets:
        print(__doc__)
        return 2
    overlay, dlc = args[0], os.path.join(assets, "dlc")
    for event in sorted(os.listdir(dlc)):
        folder = os.path.join(dlc, event)
        if not os.path.isdir(folder):
            continue
        tiers = {}
        for p in os.listdir(folder):
            m = NAME.match(p)
            if m and all(os.path.isfile(os.path.join(folder, p, f)) for f in "01"):
                tiers.setdefault(m.group(1), []).append(p)
        for packages in tiers.values():
            if len(packages) < 2:
                continue
            for p in sorted(packages):
                out = os.path.join(overlay, "dlc", event, p)
                if os.path.isfile(os.path.join(out, "none")) or all(os.path.isfile(os.path.join(out, f)) for f in "01"):
                    continue
                wanted = os.path.join(folder, p)
                others = sorted((os.path.join(folder, q) for q in packages if q != p),
                                key=lambda d: -os.path.getsize(os.path.join(d, "1")))
                pick = None
                for o in others:
                    try:
                        why = larger_than(wanted, o)
                    except (ValueError, KeyError, zipfile.BadZipFile, struct.error) as e:
                        why = f"could not be read: {e}"
                    print(f"{event}\\{p}: {os.path.basename(o)}: {why or 'the same pictures, larger'}")
                    if not why:
                        pick = o
                        break
                os.makedirs(out, exist_ok=True)
                if not pick:
                    open(os.path.join(out, "none"), "w").close()
                    continue
                index, archive = build(wanted, pick)
                for f, data in (("1", archive), ("0", index)):  # the index last: without it the package is not complete
                    with open(os.path.join(out, f + ".part"), "wb") as fh:
                        fh.write(data)
                    os.replace(os.path.join(out, f + ".part"), os.path.join(out, f))
                print(f"wrote {out}: pictures of {os.path.basename(pick)}, archive {len(archive)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
