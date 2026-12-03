"""draw_tapboxes.py LOG FRAME SHOT.ppm OUT.png -- draw the mouse path's tap boxes over a test screenshot (2026-12-02).

Reads the [indicators] and [buttons] listings a test run logged at FRAME (test actions indicators and buttons, taken
on the same frame as the screenshot) and draws each box:
- menu buttons in cyan (labelled with menu and id);
- for each indicator: the game's own tap box as a thin grey outline, the icon (its picture) in white, and the mouse's
  hit box (icon + margins) thick, orange for rent ready (type 2) and yellow for other types. An indicator with no
  picture of its own falls back to the game's box, drawn thick and dashed-looking (double outline).
Boxes partly off screen are drawn clipped.
"""
import re
import sys

from PIL import Image, ImageDraw

log, frame, shot, out = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
img = Image.open(shot).convert("RGB")
draw = ImageDraw.Draw(img)

NUM = r"(-?\d+)"
BOX = NUM + "," + NUM + "-" + NUM + "," + NUM
ind, btn = [], []
section = None
with open(log, encoding="utf-8", errors="replace") as f:
    for line in f:
        m = re.match(r"\[(indicators|buttons)\] frame (\d+):", line)
        if m:
            section = m.group(1) if m.group(2) == frame else None
            continue
        if section == "indicators":
            m = re.match(r"\[indicators\]   type (\d+) item \S+ box " + BOX + r" drawn (\d)", line)
            if m:
                ind.append({"type": int(m.group(1)), "game": tuple(map(int, m.group(2, 3, 4, 5))),
                            "drawn": m.group(6) == "1", "icon": None, "hit": None})
                continue
            m = re.match(r"\[indicators\]     icon (yes|no) " + BOX + r" \(\d+ pictures\) hit " + BOX, line)
            if m and ind:
                if m.group(1) == "yes":
                    ind[-1]["icon"] = tuple(map(int, m.group(2, 3, 4, 5)))
                ind[-1]["hit"] = tuple(map(int, m.group(6, 7, 8, 9)))
                continue
        if section == "buttons":
            m = re.match(r"\[buttons\]   menu (\d+) id (\S+) box " + BOX, line)
            if m:
                btn.append((int(m.group(1)), m.group(2), *map(int, m.group(3, 4, 5, 6))))
                continue
        if not line.startswith("[" + (section or "") + "]"):
            section = None

for menu, bid, x0, y0, x1, y1 in btn:
    draw.rectangle([x0, y0, x1, y1], outline=(0, 230, 255), width=3)
    draw.text((x0 + 4, y0 + 2), f"menu {menu} {bid}", fill=(0, 230, 255))
drawn = [i for i in ind if i["drawn"]]
for i in drawn:  # game boxes first, underneath
    draw.rectangle(list(i["game"]), outline=(150, 150, 150), width=1)
for i in drawn:
    colour = (255, 120, 0) if i["type"] == 2 else (255, 230, 0)
    hit = i["hit"] or i["game"]
    draw.rectangle(list(hit), outline=colour, width=4)
    if i["icon"]:
        draw.rectangle(list(i["icon"]), outline=(255, 255, 255), width=1)
    else:  # no picture: the hit box is the game's box
        x0, y0, x1, y1 = hit
        draw.rectangle([x0 + 8, y0 + 8, x1 - 8, y1 - 8], outline=colour, width=1)
    draw.text((hit[0] + 4, hit[3] + 2), "rent" if i["type"] == 2 else f"type {i['type']}", fill=colour)

img.save(out)
print(f"{out}: {len(btn)} menu buttons, {len(drawn)} drawn indicators, "
      f"{sum(1 for i in drawn if i['icon'])} with an icon box")
