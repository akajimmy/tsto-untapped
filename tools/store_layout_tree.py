"""layout_tree.py BODY.inc [LOG]: the main page's elements as a tree (who each is added to), with the kind of maker
used, and with LOG the position each had in the last layout logged there."""
import re
import sys

sys.stdout.reconfigure(encoding="utf-8")
names, maker, parent, var_of = {}, {}, {}, {}
cur = None
for line in open(sys.argv[1], encoding="utf-8"):
    m = re.match(r"\s*// (\d+): (\S+)", line)
    if m:
        cur = int(m.group(1))
        names[cur] = m.group(2)
        continue
    m = re.match(r"\s*const uint64_t (e\d+) = (\w+)\(", line)
    if m and cur is not None:
        var_of[m.group(1)] = cur
        maker[cur] = m.group(2)
        continue
    m = re.match(r"\s*AddChild\((\w+), (e\d+)\);", line)
    if m and m.group(2) in var_of:
        parent[var_of[m.group(2)]] = m.group(1)
pos = {}
if len(sys.argv) > 2:
    for line in open(sys.argv[2], encoding="utf-8", errors="replace"):
        m = re.search(r"src Element 0\.(\d+): at \w+ type (\w+) pos (-?\d+) (-?\d+) \S+ size (\S+) (\S+)", line)
        if m:
            pos[int(m.group(1))] = (m.group(2), m.group(3), m.group(4), m.group(5), m.group(6))
kids = {}
for i in sorted(names):
    p = parent.get(i, "?")
    p = var_of.get(p, p)
    kids.setdefault(p, []).append(i)


def show(i, depth):
    t = pos.get(i, ("", "", "", "", ""))
    print(f"{'  ' * depth}{i} {names[i]} [{maker.get(i, '-')}] type {t[0]} pos {t[1]},{t[2]} scale {t[3]},{t[4]}")
    for k in kids.get(i, []):
        show(k, depth + 1)


for p in kids:
    if not isinstance(p, int):
        print(f"-- added to {p}:")
        for i in kids[p]:
            show(i, 1)
