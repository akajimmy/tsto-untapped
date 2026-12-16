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
# The bar in HUD canvas units: as wide as the daily missions button (88), three square cells (Nick's mockup,
# 2026-12-03).
UNITS_W, UNITS_H = 88, 88 / 3
# Final pixels per unit. The game draws a runtime .rgb at its own pixel size, centred in the layer's rect (run zb10,
# 2026-12-01), so the art is made the rect's size on Nick's window: 2560x1440 fullscreen, where one HUD unit is
# 1.5 px (the daily missions button is 88 units and 132 px, run zb1). Result 132 x 44 px. At other window sizes
# the art keeps this pixel size while the HUD around it scales.
SCALE = 1.5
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
    r = H * 10 / 44                # corner radius in the same proportion as the first (44-unit tall) bar
    d.rounded_rectangle([0, 0, W - 1, H - 1], radius=r, fill=PANEL)
    cell = W / 3
    # dividers: thin, most of the height, as in the sketch
    lw = 2 * SS                    # 2 px final, the nearest whole pixel to the first bar's proportion
    for i in (1, 2):
        x = cell * i
        d.rectangle([x - lw / 2, H * 0.16, x + lw / 2, H * 0.84], fill=YELLOW)
    for i, frac in enumerate((0.42, 0.56, 0.72)):
        house(d, cell * i + cell / 2, H / 2 + H * 0.01, H * frac)
    # Sizes rounded to a multiple of 4: at 223 px wide the game drew the rows sheared (run zb12, 2026-12-01).
    m4 = lambda v: int(-(-v // 4) * 4)
    return im.resize((m4(UNITS_W * SCALE), m4(UNITS_H * SCALE)), Image.LANCZOS)


# The store's sort and filter bar (2026-12-08, Nick: the chips' outlines "look low res and jagged" when built from
# flat rectangles, "and do the same for the constructed parts of the dropdown sorting control"): the round parts as
# smooth white pictures, which the port colours (a picture's colour multiplies it, as the game greys a locked card's
# art) and scales to the bar's size. The straight parts stay rectangles. White with alpha; sizes multiples of 4.
#   bar_cap_fill_l / _r     a chip's round end, filled: half a disc, 32 x 64 (for a chip 64 high)
#   bar_cap_ring_l / _r     the same end as an outline 1/24 of the chip's height thick (1 px in a 24 px chip)
#   bar_corner_fill_tl ...  a box corner (the sort control and its list), filled: a quarter disc, 32 x 32
#   bar_corner_ring_tl ...  the same as an outline a quarter of the radius thick (1 px at radius 4)
#   bar_arrow_down / _up    the sort control's arrow, 64 x 32
BAR_SS = 8
CLEAR = (255, 255, 255, 0)
WHITE = (255, 255, 255, 255)


def bar_pieces():
    def make(w, h, draw):
        im = Image.new("RGBA", (w * BAR_SS, h * BAR_SS), CLEAR)
        draw(ImageDraw.Draw(im), BAR_SS)
        return im.resize((w, h), Image.LANCZOS)

    def cap(ring, left):
        def draw(d, s):
            H = 64 * s
            cx = H / 2 if left else 0  # the disc's centre on the cap's inner edge
            box = [cx - H / 2, 0, cx + H / 2, H]
            d.ellipse(box, fill=WHITE)
            if ring:
                t = H / 24
                d.ellipse([box[0] + t, t, box[2] - t, H - t], fill=CLEAR)
        return make(32, 64, draw)

    def corner(ring, where):
        def draw(d, s):
            R = 32 * s
            cx = R if where[1] == "l" else 0
            cy = R if where[0] == "t" else 0
            box = [cx - R, cy - R, cx + R, cy + R]
            d.ellipse(box, fill=WHITE)
            if ring:
                t = R / 4
                d.ellipse([box[0] + t, box[1] + t, box[2] - t, box[3] - t], fill=CLEAR)
        return make(32, 32, draw)

    def arrow(down):
        def draw(d, s):
            W, H = 64 * s, 32 * s
            d.polygon([(0, 0), (W, 0), (W / 2, H)] if down else [(0, H), (W, H), (W / 2, 0)], fill=WHITE)
        return make(64, 32, draw)

    out = {}
    for ring in (False, True):
        kind = "ring" if ring else "fill"
        for left in (True, False):
            out[f"bar_cap_{kind}_{'l' if left else 'r'}"] = cap(ring, left)
        for where in ("tl", "tr", "bl", "br"):
            out[f"bar_corner_{kind}_{where}"] = corner(ring, where)
    out["bar_arrow_down"] = arrow(True)
    out["bar_arrow_up"] = arrow(False)
    return out


# The new character job list (2026-12-16, mockup docs/mockups/job-list-chosen.html): the portrait's disc (white, coloured
# by the port) and ring, the round close button (idle and held) and the sort button's two arrows.
def job_pieces():
    S = 8

    def make(n, draw):
        im = Image.new("RGBA", (n * S, n * S), CLEAR)
        draw(ImageDraw.Draw(im), n * S)
        return im.resize((n, n), Image.LANCZOS)

    def ring(d, n):  # 3 of the portrait's 62 units wide
        t = n * 3 / 62
        d.ellipse([0, 0, n - 1, n - 1], fill=(244, 244, 244, 255))
        d.ellipse([t, t, n - 1 - t, n - 1 - t], fill=CLEAR)

    def disc(d, n):  # a little smaller than the ring's outside, so no grey shows around it
        t = n * 1.5 / 62
        d.ellipse([t, t, n - 1 - t, n - 1 - t], fill=WHITE)

    def close(colour):
        def draw(d, n):
            t, a, w = n * 2 / 24, n * 8 / 24, round(n * 2 / 24)
            d.ellipse([0, 0, n - 1, n - 1], fill=WHITE)
            d.ellipse([t, t, n - 1 - t, n - 1 - t], fill=colour)
            for p, q in (((a, a), (n - a, n - a)), ((a, n - a), (n - a, a))):
                d.line([p, q], fill=WHITE, width=w)
                for x, y in (p, q):
                    d.ellipse([x - w / 2, y - w / 2, x + w / 2, y + w / 2], fill=WHITE)
        return draw

    def sort(d, n):  # an arrow up and an arrow down, side by side
        w, hw, hh = n * 0.11, n * 0.2, n * 0.28
        for cx, tip, tail, into in ((n * 0.27, n * 0.08, n * 0.88, 1), (n * 0.73, n * 0.92, n * 0.12, -1)):
            base = tip + into * hh
            d.rectangle([cx - w / 2, min(base, tail), cx + w / 2, max(base, tail)], fill=WHITE)
            d.polygon([(cx, tip), (cx - hw, base), (cx + hw, base)], fill=WHITE)

    def arrow(d, n):  # after what a press does
        a, b, w = n * 0.34, n * 0.68, round(n * 0.15)
        p = [(a, n * 0.16), (b, n * 0.5), (a, n * 0.84)]
        d.line(p, fill=WHITE, width=w, joint="curve")
        for x, y in p:
            d.ellipse([x - w / 2, y - w / 2, x + w / 2, y + w / 2], fill=WHITE)

    def eye(off):  # the jobs that cannot be started: shown, or (struck through) not
        def draw(d, n):
            w, r = round(n * 0.085), n * 0.56
            for cy, lo, hi in ((n * 0.5 + r * 0.62, 218, 322), (n * 0.5 - r * 0.62, 38, 142)):
                d.arc([n / 2 - r, cy - r, n / 2 + r, cy + r], lo, hi, fill=WHITE, width=w)
            d.ellipse([n * 0.36, n * 0.36, n * 0.64, n * 0.64], fill=WHITE)
            if off:
                for width, colour in ((w * 2.6, CLEAR), (w, WHITE)):
                    d.line([(n * 0.16, n * 0.86), (n * 0.84, n * 0.14)], fill=colour, width=round(width))
        return draw

    return {"job_arrow": make(32, arrow), "job_eye": make(64, eye(False)), "job_eye_off": make(64, eye(True)),
            "job_ring": make(128, ring), "job_disc": make(128, disc), "job_close": make(96, close((221, 51, 51, 255))),
            "job_close_on": make(96, close((240, 110, 100, 255))), "job_sort": make(32, sort)}


def main():
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, "zoombar.png")
    zoombar().save(path)
    print(f"wrote {path}")
    for name, im in {**bar_pieces(), **job_pieces()}.items():
        p = os.path.join(OUT, name + ".png")
        im.save(p)
        print(f"wrote {p}")


if __name__ == "__main__":
    main()
