"""fps.py LOG [LOG...] -- frames per second in town, from the [stage] stamps: from entering GameState_InGame the first
time to the last stage line, and the pieces between."""
import re
import sys

for path in sys.argv[1:]:
    pts = []
    mode = ""
    for line in open(path, encoding="utf-8", errors="replace"):
        m = re.match(r"\[stage\] \+([0-9.]+)s frame (\d+)\s+(.*)", line)
        if m:
            pts.append((float(m.group(1)), int(m.group(2)), m.group(3).strip()))
        if line.startswith("[cull-src] the culling"):
            mode = line.strip()[-48:]
    town = [i for i, p in enumerate(pts) if p[2].endswith("GameState_InGame")]
    if not town:
        print(path, "never in town")
        continue
    seg = pts[town[0]:]
    parts = []
    for a, b in zip(seg, seg[1:]):
        if b[1] - a[1] >= 30:
            parts.append("%d-%d: %.0f fps" % (a[1], b[1], (b[1] - a[1]) / max(b[0] - a[0], 1e-6)))
    print(path.split("/")[-1], "|", mode or "no cull-src line", "|", "; ".join(parts))
