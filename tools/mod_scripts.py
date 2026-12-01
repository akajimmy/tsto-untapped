"""mod_scripts.py OVERLAY_DIR -- build the port's modded copies of game packages into an asset overlay.

Reads the game's own packages under work\\assets\\dlc (each a folder with 0 = index, 1 = zip; only read, never
changed), applies the mods below, and writes the modded packages to the same relative paths under OVERLAY_DIR.
The port opens them instead of the game's copies when ARC_ASSET_OVERLAY names OVERLAY_DIR (runtime\\shim_file.cpp
OverlayPath). Generated output: never committed. The mod's own art is in mods\\art (tools\\make_mod_art.py), kept
apart from game assets; it is only packed in here.

Package format (BGrm index, CODE-MAP "Package index"): zip and index entries are in name order; an added file gets
its own index entry at its sorted place; a changed file's size is updated; the zip CRC, entry count, total length and
the trailing CRC32 are rewritten.

Mods:
  zoom bar (Nick's sketch, 2026-12-01): mods\\art\\zoombar.png -> mod_zoombar.rgb added to the scripts package;
    mainhud.mnt gets a layer ZoomBarImage ("g align c c": the image comes from the HUD's resource provider, which the
    port answers with MOD_ZoomBar.rgb, arc_boot HudImageOverride) plus three invisible buttons over its thirds
    (ZoomMinButton, ZoomDefaultButton, ZoomMaxButton), anchored to the screen's top-left corner. Presses are handled
    by the port (arc_boot HudPressOverride). CODE-MAP "UI input" and "Port art on the HUD".
"""
import glob
import io
import os
import struct
import sys
import zipfile
import zlib

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
ASSETS = os.path.join(ROOT, "work", "assets")
ART = os.path.join(ROOT, "mods", "art")

# The bar: 132 x 44 canvas units (the art is drawn to that shape), at the top left beside the idle character.
BAR = (116, 12, 248, 56)
ZOOM_BAR = """\tStdLayer "set canvas screen", {0,0,0,0}
\tStdLayer "set anchor position 0 0", {0,0,0,0}
\tStdLayer "ZoomBarAnchor g BSE_GENR_Anchor hide", {0,0,4,4}
\tStdLayer "set canvas ZoomBarAnchor", {0,0,0,0}
\tStdLayer "set anchor object ZoomBarAnchor", {0,0,0,0}
\tStdLayer "ZoomBarImage g align c c", {X0,Y0,X1,Y1}
\tStartGroup "ZoomMinButton b"
\t\tStdLayer "set area", {X0,Y0,XA,Y1}
\tEndGroup
\tStartGroup "ZoomDefaultButton b"
\t\tStdLayer "set area", {XA,Y0,XB,Y1}
\tEndGroup
\tStartGroup "ZoomMaxButton b"
\t\tStdLayer "set area", {XB,Y0,X1,Y1}
\tEndGroup
"""


def zoom_bar_block():
    x0, y0, x1, y1 = BAR
    third = (x1 - x0) // 3
    vals = {"X0": x0, "Y0": y0, "X1": x1, "Y1": y1, "XA": x0 + third, "XB": x0 + 2 * third}
    text = ZOOM_BAR
    for k in sorted(vals, key=len, reverse=True):
        text = text.replace(k, str(vals[k]))
    return text


def mod_mainhud(text):
    """Insert the zoom bar before the file's last EndGroup (the root group's end)."""
    nl = "\r\n" if "\r\n" in text else "\n"
    block = zoom_bar_block().replace("\n", nl)
    end = text.rstrip().rfind("EndGroup")
    assert end > 0, "mainhud.mnt: root EndGroup not found"
    assert "ZoomMinButton" not in text, "mainhud.mnt already has the zoom bar"
    return text[:end] + block + text[end:]


def png_to_rgb(path):
    """The game's .rgb image: 00 00 00 20, width and height as little-endian u16, then RGBA 4444 pixels as
    little-endian u16, red in the top bits (decoded from ico_mhud_irshand.rgb, 2026-12-01)."""
    im = Image.open(path).convert("RGBA")
    w, h = im.size
    out = bytearray(b"\x00\x00\x00\x20" + struct.pack("<HH", w, h))
    for r, g, b, a in im.getdata():
        q = lambda v: (v * 15 + 127) // 255
        out += struct.pack("<H", (q(r) << 12) | (q(g) << 8) | (q(b) << 4) | q(a))
    return bytes(out)


def write_package(src, out_root, changed, added):
    """Copy package src (folder with 0 and 1) to the overlay with files changed / added."""
    out = os.path.join(out_root, os.path.relpath(src, ASSETS))
    idx = bytearray(open(os.path.join(src, "0"), "rb").read())
    assert struct.unpack_from(">I", idx, 6)[0] == len(idx) and \
        zlib.crc32(bytes(idx[:-4])) & 0xFFFFFFFF == struct.unpack_from(">I", idx, len(idx) - 4)[0], \
        f"{src}: index header length or trailing CRC32 not as expected"
    zpath = os.path.join(src, "1")
    zin = zipfile.ZipFile(zpath)
    old_crc = zlib.crc32(open(zpath, "rb").read()) & 0xFFFFFFFF
    buf = io.BytesIO()
    # Both the index and the zip list files in byte order of their names (checked on both packages); an added file
    # goes in its sorted place in both (run zb5: appended at the end, the game read the index and never opened the
    # zip).
    infos = zin.infolist()
    for name in added:
        assert name not in zin.namelist(), f"{name} already in {src}"
    order = sorted([i.filename for i in infos] + list(added), key=lambda s: s.encode())
    assert [i.filename for i in infos] == [n for n in order if n not in added], f"{src}: zip not in name order"
    template = infos[-1]
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as zout:
        for name in order:
            info = zin.getinfo(name) if name not in added else template
            data = added[name] if name in added else changed.get(name, zin.read(name))
            zi = zipfile.ZipInfo(name, date_time=info.date_time)
            zi.compress_type = zipfile.ZIP_DEFLATED
            zi.external_attr = info.external_attr
            zout.writestr(zi, data)
    zbytes = buf.getvalue()
    for n, data in changed.items():
        nb = bytes([len(n) + 1]) + n.encode() + b"\0"
        p = idx.find(nb)
        assert p >= 0, n
        q = idx.find(nb, p + len(nb))
        assert q >= 0 and q - p < 2 * len(nb) + 16, n
        s = q + len(nb)
        old = struct.unpack_from(">I", idx, s)[0]
        assert old == zin.getinfo(n).file_size, (n, old)
        struct.pack_into(">I", idx, s, len(data))
    # Header (decoded 2026-12-01): "BGrm" 03 02, u32 BE total index length at 6, u8 path length at 0xd and the
    # package path, 8 bytes, u32 BE zip CRC32, u16 BE entry count, then the entries; u32 BE CRC32 of everything
    # before it at the very end.
    at = idx.find(struct.pack(">I", old_crc))
    assert at >= 0 and at < 0x100, f"zip CRC not in the index header of {src}"
    path_end = 0xE + idx[0xD]
    assert at == path_end + 8, f"unexpected header layout in {src}"
    count_at = at + 4
    struct.pack_into(">I", idx, at, zlib.crc32(zbytes) & 0xFFFFFFFF)
    # An entry: u16 BE length of the rest, then u8 n + name\0, u8 e + ext\0, u8 n + name\0, u32 BE size, 00 01 00 00.
    for name, data in added.items():
        nb = name.encode() + b"\0"
        ext = name.rsplit(".", 1)[-1].encode() + b"\0"
        body = bytes([len(nb)]) + nb + bytes([len(ext)]) + ext + bytes([len(nb)]) + nb + struct.pack(">I", len(data)) \
            + b"\x00\x01\x00\x00"
        # find the sorted place: walk the entries (u16 length, then u8 n + name)
        q = count_at + 2
        while q < len(idx) - 4:
            ln = struct.unpack_from(">H", idx, q)[0]
            nl = idx[q + 2]
            if bytes(idx[q + 3:q + 3 + nl - 1]) > name.encode():
                break
            q += 2 + ln
        idx[q:q] = struct.pack(">H", len(body)) + body
        struct.pack_into(">H", idx, count_at, struct.unpack_from(">H", idx, count_at)[0] + 1)
    struct.pack_into(">I", idx, 6, len(idx))
    struct.pack_into(">I", idx, len(idx) - 4, zlib.crc32(bytes(idx[:-4])) & 0xFFFFFFFF)
    os.makedirs(out, exist_ok=True)
    open(os.path.join(out, "1"), "wb").write(zbytes)
    open(os.path.join(out, "0"), "wb").write(idx)
    print(f"wrote {out}: zip {len(zbytes)} bytes (CRC at index {at:#x}); changed {list(changed)}, added {list(added)}")


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    out_root = sys.argv[1]
    scripts = glob.glob(os.path.join(ASSETS, "dlc", "Main", "gamescripts-r*"))
    menu = glob.glob(os.path.join(ASSETS, "dlc", "3_0_30", "menu-ipad3-*"))
    assert len(scripts) == 1 and len(menu) == 1, (scripts, menu)
    zin = zipfile.ZipFile(os.path.join(scripts[0], "1"))
    hud = mod_mainhud(zin.read("mainhud.mnt").decode("latin-1")).encode("latin-1")
    art = os.path.join(ART, "zoombar.png")
    assert os.path.exists(art), "run tools\\make_mod_art.py first"
    # The art goes into the scripts package (whose index the game has accepted edited in every run); the base menu
    # package refused a longer index (runs zb5, zb7: index read, zip never opened). A stale copy of that package in
    # the overlay is removed so the game's own one is used again.
    write_package(scripts[0], out_root, {"mainhud.mnt": hud}, {"mod_zoombar.rgb": png_to_rgb(art)})
    stale = os.path.join(out_root, os.path.relpath(menu[0], ASSETS))
    for f in ("0", "1"):
        p = os.path.join(stale, f)
        if os.path.exists(p):
            os.remove(p)
            print(f"removed stale overlay copy {p}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
