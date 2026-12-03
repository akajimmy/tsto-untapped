"""draw_tapboxes.py LOG FRAME SHOT.ppm OUT.png -- draw the mouse path's tap boxes over a test screenshot (2026-12-02).

Reads the [indicators] and [buttons] listings a test run logged at FRAME (test actions indicators and buttons, taken
on the same frame as the screenshot) and draws each box: indicators in orange (rent ready, type 2) or yellow (other
types, labelled with the type), menu buttons in cyan (labelled with menu and id). Boxes partly off screen are drawn
clipped.
"""
import re
import sys

from PIL import Image, ImageDraw

log, frame, shot, out = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
img = Image.open(shot).convert("RGB")
draw = ImageDraw.Draw(img)

ind, btn = [], []
section = None
with open(log, encoding="utf-8", errors="replace") as f:
    for line in f:
        m = re.match(r"\[(indicators|buttons)\] frame (\d+):", line)
        if m:
            section = m.group(1) if m.group(2) == frame else None
            continue
        if section == "indicators":
            m = re.match(r"\[indicators\]   type (\d+) item \S+ box (-?\d+),(-?\d+)-(-?\d+),(-?\d+) drawn (\d)", line)
            if m:
                ind.append((int(m.group(1)), *map(int, m.group(2, 3, 4, 5)), m.group(6) == "1"))
                continue
        if section == "buttons":
            m = re.match(r"\[buttons\]   menu (\d+) id (\S+) box (-?\d+),(-?\d+)-(-?\d+),(-?\d+)", line)
            if m:
                btn.append((int(m.group(1)), m.group(2), *map(int, m.group(3, 4, 5, 6))))
                continue
        if not line.startswith("[" + (section or "") + "]"):
            section = None

for menu, bid, x0, y0, x1, y1 in btn:
    draw.rectangle([x0, y0, x1, y1], outline=(0, 230, 255), width=3)
    draw.text((x0 + 4, y0 + 2), f"menu {menu} {bid}", fill=(0, 230, 255))
for typ, x0, y0, x1, y1, drawn in ind:
    if not drawn:
        continue
    colour = (255, 120, 0) if typ == 2 else (255, 230, 0)
    draw.rectangle([x0, y0, x1, y1], outline=colour, width=4)
    draw.text((x0 + 6, y0 + 4), "rent" if typ == 2 else f"type {typ}", fill=colour)

img.save(out)
print(f"{out}: {len(btn)} menu buttons, {sum(1 for i in ind if i[5])} drawn indicators")
