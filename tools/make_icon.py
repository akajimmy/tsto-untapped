"""make_icon.py [SOURCE_PNG] [OUT_ICO] -- the window and taskbar icon for the port (2026-12-01).

Makes a Windows .ico from the APK's own launcher icon (res/drawable-xxxhdpi/ic_launcher.png in the decoded
resources), so no game art is kept in git: the icon is game data and is made from the player's APK, like the init
text (make_init_meta.py). run-tsto.bat hands the file to the game as ARC_WINDOW_ICON.

Defaults: SOURCE_PNG = _deps\\jadx\\springfield-v08-res\\resources\\res\\drawable-xxxhdpi\\ic_launcher.png,
OUT_ICO = tsto.ico beside this folder's parent (the tstorecomp folder). Needs Pillow.
"""
import sys
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "_deps" / "jadx" / "springfield-v08-res" / "resources" / "res" / "drawable-xxxhdpi" / "ic_launcher.png"
OUT = ROOT / "tsto.ico"
SIZES = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]


def main() -> int:
    src = Path(sys.argv[1]) if len(sys.argv) > 1 else SRC
    out = Path(sys.argv[2]) if len(sys.argv) > 2 else OUT
    if not src.exists():
        print(f"no launcher icon at {src}", file=sys.stderr)
        return 1
    img = Image.open(src).convert("RGBA")
    # The .ico keeps one picture per size; Windows picks the nearest for the title bar (16-24), the taskbar (32-48)
    # and Alt+Tab or Explorer (up to 256). The source is 192 px, so 256 is a gentle upscale.
    side = max(img.size)
    if side < 256:
        img = img.resize((256, 256), Image.LANCZOS)
    img.save(out, format="ICO", sizes=[(s, s) for s in SIZES])
    print(f"icon written: {out} ({out.stat().st_size} bytes, from {src.name} {side} px)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
