"""perf_frames.py LOG A-B [C-D ...] [--samples FILE] [--top N] [--callers TEXT] [--seconds] -- frame times and profile of a span of frames.

LOG is a run made with ARC_SLOW_FRAME_MS=1 (tools\\perf_run.ps1): one [slow] line a frame with the time since launch
and the milliseconds the game's frame call took. For each span: the time from frame to frame (which includes the
host's own part and the buffer swap) and the game call's part.

With --samples (ARC_SAMPLE_MS) the samples of the whole span are added up: by kind, the innermost function (self),
and the game functions on the chain (inclusive). --callers TEXT: who called the function
with TEXT in its name. --chains TEXT: the whole chain above it, the commonest first. --map FILE: the map of
the build that was sampled, when it has been built again since. --seconds: the spans are seconds since launch, for a load.
Names come from androidrecomp\\build-opt\\arc_boot.map, so it must belong to the build that was sampled.
"""
import bisect
import collections
import re
import statistics
import sys

import os

HERE = os.path.dirname(os.path.abspath(__file__))
MAP = os.path.join(os.path.dirname(HERE), "androidrecomp", "build-opt", "arc_boot.map")


def load_map():
    pairs = []
    for line in open(MAP, encoding="utf-8", errors="replace"):
        m = re.match(r"\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s", line)
        if m:
            pairs.append((int(m.group(2), 16) - 0x140000000, m.group(1)))
    pairs.sort()
    return [p[0] for p in pairs], [p[1] for p in pairs]


def load_names():
    out = {}
    for line in open(os.path.join(HERE, "re_names.txt"), encoding="utf-8"):
        w = line.split("#", 1)[0].split()
        if len(w) >= 2:
            out[int(w[0], 16)] = w[1]
    return out


def opt(name, default=None):
    a = sys.argv
    if name in a:
        i = a.index(name)
        v = a[i + 1]
        del a[i:i + 2]
        return v
    return default


callers = opt("--callers")
chain_of = opt("--chains")
MAP = opt("--map", MAP)
samples, top = opt("--samples"), int(opt("--top", "25"))
seconds = "--seconds" in sys.argv
if seconds:
    sys.argv.remove("--seconds")
log, spans = sys.argv[1], [tuple(float(x) for x in s.split("-")) for s in sys.argv[2:]]
frames = {}
for line in open(log, encoding="utf-8", errors="replace"):
    m = re.search(r"\[slow\] \+([\d.]+)s frame (\d+) took (\d+) ms in (.*)", line)
    if m:
        frames[int(m.group(2))] = (float(m.group(1)), int(m.group(3)), m.group(4).strip())

chains = []
if samples:
    rvas, syms = load_map()
    names = load_names()
    cache = {}

    def sym(off):
        s = cache.get(off)
        if s is None:
            i = bisect.bisect_right(rvas, off) - 1
            s = syms[i] if i >= 0 else "?"
            m = re.match(r"fn(\d+)_([0-9a-f]+)$", s)
            if m:
                a = int(m.group(2), 16)
                s = "0x%x" % a if m.group(1) == "0" else "lib%s+0x%x" % (m.group(1), a)
                if m.group(1) == "0" and a in names:
                    s += " " + names[a]
            else:
                s = "host " + s[:60]
            cache[off] = s
        return s

    for line in open(samples, encoding="utf-8", errors="replace"):
        w = line.split()
        if len(w) > 1:
            chains.append((int(w[0]), ["system" if x == "x" else sym(int(x, 16)) for x in w[1:]]))


def kind(c):
    """What the thread was doing: the game's own code, or the port's layer, named by its innermost host function."""
    if c[0] == "system":
        h = c[1] if len(c) > 1 else "?"
        return "system or graphics driver, called from " + (h if h.startswith("host") else "game code")
    if c[0].startswith("host "):
        return "port: " + c[0][5:]
    return "game code"


for a, b in spans:
    if seconds:
        sel = [f for f, v in frames.items() if a <= v[0] <= b]
        if not sel:
            print("no frames in", a, b)
            continue
        lo, hi = min(sel), max(sel)
    else:
        lo, hi = int(a), int(b)
    got = [f for f in range(lo, hi + 1) if f in frames]
    print("=== frames %d-%d: %d timed" % (lo, hi, len(got)))
    if len(got) > 1:
        wall = (frames[got[-1]][0] - frames[got[0]][0]) * 1000.0 / (got[-1] - got[0])
        ms = sorted(frames[f][1] for f in got)
        print("  frame to frame %.1f ms (%.1f a second); the game's call: mean %.1f, median %d, 95%% %d, longest %d ms" % (
            wall, 1000.0 / wall if wall else 0, statistics.mean(ms), ms[len(ms) // 2], ms[int(len(ms) * 0.95)], ms[-1]))
        print("  states: " + ", ".join("%s %d" % kv for kv in collections.Counter(frames[f][2] for f in got).most_common(3)))
    sel = [c for f, c in chains if lo <= f <= hi]
    if not sel:
        continue
    n = float(len(sel))
    print("  %d samples" % n)
    print("  by kind:")
    for k, v in collections.Counter(kind(c) for c in sel).most_common(16):
        print("    %5.1f%%  %s" % (100 * v / n, k))
    if chain_of:
        print("  chains above %s:" % chain_of)
        above = collections.Counter()
        for c in sel:
            at = next((i for i, f in enumerate(c) if chain_of in f), None)
            if at is not None:
                above[" < ".join(f for f in c[at:] if not f.startswith("host arc_"))[:700]] += 1
        for k, v in above.most_common(8):
            print("    %5.1f%%  %s" % (100 * v / n, k))
        print("    %5.1f%% in all" % (100 * sum(above.values()) / n))
        continue
    print("  self:")
    for k, v in collections.Counter(c[0] for c in sel).most_common(top):
        print("    %5.1f%%  %s" % (100 * v / n, k))
    if callers:
        who = collections.Counter()
        for c in sel:
            at = [i for i, x in enumerate(c[:4]) if callers in x]
            if at:
                who[" < ".join(x.split()[0] if not x.startswith("host") else x[5:45] for x in c[at[-1] + 1:at[-1] + 6])] += 1
        print("  callers of %s:" % callers)
        for k, v in who.most_common(top):
            print("    %5.1f%%  %s" % (100 * v / n, k))
        continue
    inc = collections.Counter()
    for c in sel:
        for s in set(x for x in c if not x.startswith("host ") and x != "system"):
            inc[s] += 1
    print("  inclusive (game functions):")
    for k, v in inc.most_common(top * 2):
        print("    %5.1f%%  %s" % (100 * v / n, k))
