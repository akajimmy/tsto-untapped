"""time_package_reads.py [DLC_DIR] -- how long it takes to open and read the index file (file 0) of every package.

For the slow first start (BACKLOG, Loading and start-up): the game opens these in one frame before the title. Run it
when a start was slow and again straight after; a large difference between the two runs means the cost is in the
first open of each file (virus scan or file cache), not in the game. Read only. Prints the total, the slowest opens,
and how the time splits between opening and reading.
"""
import os
import sys
import time

root = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                                                          "work", "assets", "dlc")
paths = []
for d, _, files in os.walk(root):
    if "0" in files:
        paths.append(os.path.join(d, "0"))
t_open = t_read = 0.0
size = 0
slow = []
start = time.perf_counter()
for p in paths:
    a = time.perf_counter()
    try:
        f = open(p, "rb", buffering=0)
    except OSError:
        continue
    b = time.perf_counter()
    size += len(f.read())
    f.close()
    c = time.perf_counter()
    t_open += b - a
    t_read += c - b
    slow.append((c - a, p))
total = time.perf_counter() - start
slow.sort(reverse=True)
print("%s  %d index files, %.1f MB: %.2f s in all (opening %.2f s, reading %.2f s)" % (
    time.strftime("%Y-%m-%d %H:%M:%S"), len(paths), size / 1e6, total, t_open, t_read))
print("slowest: " + ", ".join("%.0f ms" % (s * 1000) for s, _ in slow[:5]))
print("over 5 ms: %d files" % sum(1 for s, _ in slow if s > 0.005))
