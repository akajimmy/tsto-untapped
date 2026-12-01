"""mod_scripts.py OVERLAY_DIR -- build the port's modded copy of the game scripts package into an asset overlay.

Reads the game's own package (work\\assets\\dlc\\Main\\gamescripts-r*\\0 index and 1 zip; only read, never
changed), applies the mods below to the files inside, and writes the package to
OVERLAY_DIR\\dlc\\Main\\gamescripts-r*\\{0,1}. The port opens it instead of the game's copy when ARC_ASSET_OVERLAY
names OVERLAY_DIR (runtime\\shim_file.cpp OverlayPath). Game data: generated, never committed.

Package format (from the MuMu shop filter, D:\\GAMES\\_MODDING\\TSTO-zoom\\shopfilter.py, confirmed there): the zip is
rewritten in the same entry order; in the index each changed file's uncompressed size is a big-endian u32 right
after the second copy of its length-prefixed name; the whole zip's CRC32 is a big-endian u32 at 0x24 (left
stale, the game re-downloads the package).

Mods:
  zoom buttons: three round buttons at the top left of the main HUD (mainhud.mnt), ZoomMinButton,
    ZoomDefaultButton, ZoomMaxButton, anchored to the screen's top-left corner like the idle-character button.
    Their presses are handled by the port (arc_boot HudPressOverride). CODE-MAP "UI input".
"""
import glob
import io
import os
import struct
import sys
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PKG = glob.glob(os.path.join(ROOT, "work", "assets", "dlc", "Main", "gamescripts-r*"))

ZOOM_BUTTONS = """\tStdLayer "set canvas screen", {0,0,0,0}
\tStdLayer "set anchor position 0 0", {0,0,0,0}
\tStdLayer "ZoomButtonsAnchor g BSE_GENR_Anchor hide", {0,0,4,4}
\tStdLayer "set canvas ZoomButtonsAnchor", {0,0,0,0}
\tStdLayer "set anchor object ZoomButtonsAnchor", {0,0,0,0}
\tStartGroup "ZoomMinButton b"
\t\tStdLayer "set area", {116,24,152,60}
\t\tStdLayer "ZoomMinButtonBase g BUT_GENR_Round_SM colour ItemCount", {116,24,152,60}
\t\tStdLayer "ZoomMinButtonHighlight g BUT_GENR_Round_SM colour ButtonHL", {116,24,152,60}
\tEndGroup
\tStartGroup "ZoomDefaultButton b"
\t\tStdLayer "set area", {156,24,192,60}
\t\tStdLayer "ZoomDefaultButtonBase g BUT_GENR_Round_SM colour ProgressFill", {156,24,192,60}
\t\tStdLayer "ZoomDefaultButtonHighlight g BUT_GENR_Round_SM colour ButtonHL", {156,24,192,60}
\tEndGroup
\tStartGroup "ZoomMaxButton b"
\t\tStdLayer "set area", {196,24,232,60}
\t\tStdLayer "ZoomMaxButtonBase g BUT_GENR_Round_SM colour ButtonPink", {196,24,232,60}
\t\tStdLayer "ZoomMaxButtonHighlight g BUT_GENR_Round_SM colour ButtonHL", {196,24,232,60}
\tEndGroup
"""


def mod_mainhud(text):
    """Insert the zoom buttons before the file's last EndGroup (the root group's end)."""
    nl = "\r\n" if "\r\n" in text else "\n"
    block = ZOOM_BUTTONS.replace("\n", nl)
    end = text.rstrip().rfind("EndGroup")
    assert end > 0, "mainhud.mnt: root EndGroup not found"
    assert "ZoomMinButton" not in text, "mainhud.mnt already has the zoom buttons"
    return text[:end] + block + text[end:]


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    out_root = sys.argv[1]
    assert len(PKG) == 1, f"expected one scripts package, found {PKG}"
    src = PKG[0]
    out = os.path.join(out_root, os.path.relpath(src, os.path.join(ROOT, "work", "assets")))
    idx = bytearray(open(os.path.join(src, "0"), "rb").read())
    zin = zipfile.ZipFile(os.path.join(src, "1"))

    changed = {}
    raw = zin.read("mainhud.mnt")
    changed["mainhud.mnt"] = mod_mainhud(raw.decode("latin-1")).encode("latin-1")

    os.makedirs(out, exist_ok=True)
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as zout:
        for info in zin.infolist():
            data = changed.get(info.filename, zin.read(info.filename))
            zi = zipfile.ZipInfo(info.filename, date_time=info.date_time)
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
    assert struct.unpack_from(">I", idx, 0x24)[0] == zlib.crc32(open(os.path.join(src, "1"), "rb").read()) & 0xFFFFFFFF
    struct.pack_into(">I", idx, 0x24, zlib.crc32(zbytes) & 0xFFFFFFFF)
    open(os.path.join(out, "1"), "wb").write(zbytes)
    open(os.path.join(out, "0"), "wb").write(idx)
    print(f"wrote {out}: zip {len(zbytes)} bytes, index {len(idx)} bytes; changed: {', '.join(changed)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
