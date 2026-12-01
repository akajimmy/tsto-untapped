"""make_mod_art.py -- draw the port's own UI art into mods\\art (PNG, our source files; never game assets).

zoombar.png: the zoom bar on the HUD (Nick's sketch, 2026-12-01: the top of the task list panel mirrored, three
houses small / medium / large in one yellow, thin yellow dividers). Drawn at SS times the final size and scaled
down for smooth edges. Colours sampled from the HUD: panel (31, 35, 38), yellow (255, 204, 0) as on the build
arrows. tools\\mod_scripts.py converts it to the game's .rgb format and packs it with the modded HUD.

Sizes are in HUD canvas units x SCALE pixels (the HUD canvas is 960 x 640; at 1080p one unit is 1.5 px, so
SCALE 4 keeps the art sharp up to about 2.5x that).
"""
import os
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.path.dirname(HERE), "mods", "art")

PANEL = (31, 35, 38, 190)       # about 75 % opaque: semi-transparent like the HUD panels (Nick)
YELLOW = (255, 204, 0, 255)
UNITS_W, UNITS_H = 132, 44     # the bar in HUD canvas units (three cells of 44)
# Final pixels per unit. The game draws a runtime .rgb at its own pixel size, centred in the layer's rect (run zb10,
# 2026-12-01: 528 px drawn 528 px wide at 1920x1080), so the art is made the rect's size on a 1080-line window,
# where one HUD unit is 1080 / 640 = 1.6875 px.
SCALE = 1080 / 640
SS = 4                         # supersampling


def house(d, cx, cy, size):
    """A solid house centred on (cx, cy), size = overall height. Roof overhangs the body; chimney on the right
    slope; solid, no door."""
    h = size
    w = size * 1.0
    roof_h = h * 0.48
    top = cy - h / 2
    base = cy + h / 2
    eave = top + roof_h
    body_w = w * 0.74
    # chimney first, so the roof covers its lower part
    cw = w * 0.13
    cxl = cx + w * 0.18
    d.rectangle([cxl, top + h * 0.06, cxl + cw, eave - h * 0.08], fill=YELLOW)
    # roof: triangle with overhang
    d.polygon([(cx, top), (cx + w / 2, eave), (cx - w / 2, eave)], fill=YELLOW)
    # body
    d.rectangle([cx - body_w / 2, eave - 1, cx + body_w / 2, base], fill=YELLOW)
    # no door (Nick, 2026-12-01: "ditch the door")


def zoombar():
    W, H = round(UNITS_W * SCALE * SS), round(UNITS_H * SCALE * SS)
    im = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    r = 10 * SCALE * SS
    d.rounded_rectangle([0, 0, W - 1, H - 1], radius=r, fill=PANEL)
    cell = W / 3
    # dividers: thin, most of the height, as in the sketch
    lw = max(1, int(1.6 * SCALE * SS))
    for i in (1, 2):
        x = cell * i
        d.rectangle([x - lw / 2, H * 0.16, x + lw / 2, H * 0.84], fill=YELLOW)
    for i, frac in enumerate((0.42, 0.56, 0.72)):
        house(d, cell * i + cell / 2, H / 2 + H * 0.01, H * frac)
    # Sizes rounded to a multiple of 4: at 223 px wide the game drew the rows sheared (run zb12, 2026-12-01).
    m4 = lambda v: int(-(-v // 4) * 4)
    return im.resize((m4(UNITS_W * SCALE), m4(UNITS_H * SCALE)), Image.LANCZOS)


def main():
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, "zoombar.png")
    zoombar().save(path)
    print(f"wrote {path}")


if __name__ == "__main__":
    main()
