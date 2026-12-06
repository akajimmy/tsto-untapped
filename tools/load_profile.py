"""load_profile.py LOG [TOP] -- a load, frame by frame, from a run made with ARC_FN_CENSUS=1.

For every slow frame: how long it took, what the game logged since the slow frame before (shortened), and the
functions entered most often in it, with names where known (imports from tools\\re_cache.json, functions from
tools\\re_names.txt). Addresses above 0x100000000000000 are the other libraries (image 1), printed as lib1+OFFSET.
Entry counts are not time: a function entered 30 million times that does little can cost less than one entered
once that loops. They show where the work is called from, which is what a rewrite needs.
"""
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def names():
    out = {}
    try:
        cache = json.load(open(os.path.join(HERE, "re_cache.json"), encoding="utf-8"))
        for a, n in cache.get("plt", {}).items():
            out[int(a, 16)] = "import " + str(n)[:60]
    except (OSError, ValueError):
        pass
    for line in open(os.path.join(HERE, "re_names.txt"), encoding="utf-8"):
        w = line.split("#", 1)[0].split()
        if len(w) >= 2:
            out[int(w[0], 16)] = w[1]
    return out


def main():
    log = sys.argv[1]
    top = int(sys.argv[2]) if len(sys.argv) > 2 else 14
    known = names()
    since = []
    lines = open(log, encoding="utf-8", errors="replace").read().splitlines()
    i = 0
    total = 0
    while i < len(lines):
        ln = lines[i]
        m = re.match(r"\[slow\] \+([\d.]+)s frame (\d+) took (\d+) ms in (\S+)", ln)
        if not m:
            g = re.match(r"\[game\] .*?\$ (.*)", ln)
            if g:
                since.append(g.group(1)[:110])
            elif ln.startswith("[stage]"):
                since.append(ln[:110])
            i += 1
            continue
        total += int(m.group(3))
        print("\nframe %s, %s ms, in %s (at +%s s)" % (m.group(2), m.group(3), m.group(4), m.group(1)))
        seen = []
        for s in since:
            if s not in seen:
                seen.append(s)
        for s in seen[-12:]:
            print("    log: " + s)
        since = []
        i += 1
        n = 0
        while i < len(lines) and lines[i].startswith("[fncensus]"):
            c = re.match(r"\[fncensus\]\s+0x([0-9a-f]+)\s+(\d+)", lines[i])
            if c and n < top:
                a = int(c.group(1), 16)
                label = "lib1+0x%x" % (a & 0xFFFFFFFFFF) if a >> 56 else "0x%x" % a
                print("    %12s  %-16s %s" % (format(int(c.group(2)), ","), label, known.get(a, "")))
                n += 1
            i += 1
    print("\nslow frames in all: %d ms" % total)


main()
