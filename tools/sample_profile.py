"""sample_profile.py SAMPLES [--min N] [--top N] [--frame F] -- where the frame thread's time went.

SAMPLES is the file a run writes with ARC_SAMPLE_MS=N (one line a sample: the frame number, then the call chain
as offsets inside arc_boot.exe, innermost first). Frames are named with androidrecomp\\build-opt\\arc_boot.map
(fn0_ADDR is the game function at ADDR) and tools\\re_names.txt.

For every frame with at least --min samples (default 100):
  self:      where the thread was (the innermost frame), most samples first
  inclusive: game functions that were anywhere on the chain (each once a sample): what a rewrite of that
             function and everything under it could save at most
  chains:    for the busiest self entries, the game functions that called them (the nearest callers first)
--frame F prints one frame only, with longer lists.
"""
import bisect
import collections
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
MAP = os.path.join(ROOT, "androidrecomp", "build-opt", "arc_boot.map")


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


def main():
    args = sys.argv[1:]
    path = args[0]
    minimum = int(args[args.index("--min") + 1]) if "--min" in args else 100
    top = int(args[args.index("--top") + 1]) if "--top" in args else 12
    only = int(args[args.index("--frame") + 1]) if "--frame" in args else None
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
                s = ("0x%x" % a if m.group(1) == "0" else "lib%s+0x%x" % (m.group(1), a))
                if m.group(1) == "0" and a in names:
                    s += " " + names[a]
            else:
                s = "host " + s[:48]
            cache[off] = s
        return s

    frames = collections.defaultdict(list)
    for line in open(path, encoding="utf-8", errors="replace"):
        w = line.split()
        if len(w) < 2:
            continue
        chain = ["outside arc_boot.exe" if x == "x" else sym(int(x, 16)) for x in w[1:]]
        frames[int(w[0])].append(chain)
    total = sum(len(v) for v in frames.values())
    print("%d samples over %d frames" % (total, len(frames)))
    for f in sorted(frames):
        chains = frames[f]
        if only is not None and f != only:
            continue
        if only is None and len(chains) < minimum:
            continue
        n = len(chains)
        print("\n=== frame %d: %d samples" % (f, n))
        self_count = collections.Counter(c[0] for c in chains)
        incl = collections.Counter()
        for c in chains:
            for s in set(x for x in c if not x.startswith("host ") and x != "outside arc_boot.exe"):
                incl[s] += 1
        print("  self:")
        for s, k in self_count.most_common(top):
            print("    %5.1f%%  %s" % (100.0 * k / n, s))
        print("  inclusive (game functions):")
        for s, k in incl.most_common(top * 2):
            print("    %5.1f%%  %s" % (100.0 * k / n, s))
        print("  chains (callers of the busiest self entries, nearest first):")
        for s, k in self_count.most_common(5 if only is None else 10):
            callers = collections.Counter()
            for c in chains:
                if c[0] != s:
                    continue
                guest = [x for x in c[1:] if not x.startswith("host ")]
                callers[" < ".join(x.split()[0] for x in guest[:7])] += 1
            for chain, kk in callers.most_common(2 if only is None else 4):
                print("    %5.1f%%  %s < %s" % (100.0 * kk / n, s.split()[0] if not s.startswith("host") else s, chain))


main()
