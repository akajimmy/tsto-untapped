"""logsum.py -- read a tstorecomp run log and say what happened, short enough to read.

    python tools\\logsum.py _play.log            summary
    python tools\\logsum.py _play.log --full     also every stall / dump / fault report, symbolized
    python tools\\logsum.py --sym 0x2023482      one arc_boot.exe offset -> lifted function -> guest name

What the summary covers, in order:
  * the stage timeline ([stage] lines) and every slow frame ([slow]), with the time each stage took
  * window events ([window]): maximize, minimize, focus, resizes and how long OGLESResize took
  * memory and frame rate over the session ([memstats] every 10 s)
  * anything that looks like a failure: stall reports, faults, traps, guest failures, unusual exits
  * how the run ended (the last [boot] lines and the === exit code)

Stacks are symbolized two ways. "host arc_boot.exe +0xRVA" frames are lifted C functions; the linker map
(androidrecomp\\build-opt\\arc_boot.map) turns the offset into fn0_<guest address>, and tools\\re_names.txt
names the guest address where it is known. "libscorpio.so +0x..." frames are named from re_names.txt
directly. The map must be from the build that wrote the log: a later rebuild moves everything, and the
summary warns when the map is newer than the log.

Repeated lines (a lock loop in a trail, ExceptionCheck counters, the per-second audio peek) are collapsed.
"""
import bisect
import os
import re
import sys
from collections import Counter

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
MAP = os.path.join(ROOT, "androidrecomp", "build-opt", "arc_boot.map")       # the test build
STABLE_MAP = os.path.join(ROOT, "stable", "arc_boot.map")                     # the build play-native plays
# Play logs (_play.log, _play-prev.log) were written by stable\arc_boot.exe, so their stacks are named with its
# map; everything else (test runs) with the test build's. --map PATH overrides.


def map_for(argv):
    if "--map" in argv:
        i = argv.index("--map")
        if i + 1 < len(argv):
            return argv[i + 1]
    if argv and not argv[0].startswith("--") and os.path.basename(argv[0]).startswith("_play"):
        return STABLE_MAP
    return MAP
NAMES = os.path.join(HERE, "re_names.txt")
BASE = 0x140000000


def load_names():
    names = {}
    if os.path.exists(NAMES):
        for line in open(NAMES, encoding="utf-8"):
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            parts = line.split(None, 1)
            if len(parts) == 2:
                try:
                    names[int(parts[0], 16)] = parts[1].strip()
                except ValueError:
                    pass
    return names


class HostMap:
    """arc_boot.exe RVA -> symbol, from the MSVC-format linker map."""

    LINE = re.compile(r"^\s*0001:[0-9a-fA-F]+\s+(\S+)\s+([0-9a-fA-F]{16})\s")

    def __init__(self, path):
        self.rvas, self.syms = [], []
        self.ok = os.path.exists(path)
        if not self.ok:
            return
        pairs = []
        for line in open(path, encoding="utf-8", errors="replace"):
            m = self.LINE.match(line)
            if m:
                pairs.append((int(m.group(2), 16) - BASE, m.group(1)))
        pairs.sort()
        self.rvas = [p[0] for p in pairs]
        self.syms = [p[1] for p in pairs]

    def lookup(self, rva):
        i = bisect.bisect_right(self.rvas, rva) - 1
        if i < 0:
            return None, 0
        return self.syms[i], rva - self.rvas[i]


def guest_of(sym):
    """fn0_d9fa8c -> 0xd9fa8c (image 0 = libscorpio); None for host code."""
    m = re.match(r"fn(\d+)_([0-9a-f]+)$", sym or "")
    if not m:
        return None, None
    return int(m.group(1)), int(m.group(2), 16)


def describe_host(hmap, names, rva):
    sym, off = hmap.lookup(rva)
    if not sym:
        return "?"
    image, addr = guest_of(sym)
    if addr is None:
        return f"{sym}+{off:#x}"
    label = names.get(addr, "") if image == 0 else ""
    where = "libscorpio" if image == 0 else f"image{image}"
    return f"guest {where} {addr:#x}" + (f"  {label}" if label else "")


def describe_guest(names, addr):
    # Return addresses point after the bl; the function they are in is the nearest named start below,
    # but only exact starts are trusted here (re.py fn ADDR gives the containing function).
    return names.get(addr, "")


HOST_FRAME = re.compile(r"^(\s*)host (arc_boot\.exe)\s+\+0x([0-9a-f]+)\s*$")
GUEST_FRAME = re.compile(r"^(\s*\S*\s*)(libscorpio\.so)\s+\+0x([0-9a-f]+)(.*)$")


def symbolize(line, hmap, names):
    m = HOST_FRAME.match(line)
    if m and hmap.ok:
        return f"{m.group(1)}host +0x{m.group(3):<8} {describe_host(hmap, names, int(m.group(3), 16))}"
    m = GUEST_FRAME.match(line)
    if m:
        label = describe_guest(names, int(m.group(3), 16))
        if label:
            return line.rstrip() + f"   [{label}]"
    return line.rstrip()


def collapse(lines):
    """Runs of identical lines become one line with a count."""
    out, prev, n = [], None, 0
    for line in lines + [None]:
        if line == prev:
            n += 1
            continue
        if prev is not None:
            out.append(prev + (f"   (x{n})" if n > 1 else ""))
        prev, n = line, 1
    return out


NOISE = (
    re.compile(r"^\s+\d+ x\s+slot \d+"),        # JNI slot counters
    re.compile(r"^\[audiopeek\]"),
    re.compile(r"^\[audio\]"),
    re.compile(r"^\[vmwalk\]"),
)


def is_noise(line):
    return any(p.search(line) for p in NOISE)


def main(argv):
    if len(argv) >= 2 and argv[0] == "--sym":
        hmap, names = HostMap(map_for(argv)), load_names()
        for a in argv[1:]:
            print(f"{a}: {describe_host(hmap, names, int(a, 16))}")
        return 0
    if not argv:
        print(__doc__)
        return 2
    if "--stacks" in argv:
        # Every "host arc_boot.exe +0x..." line in the log named (stall/dump reports, [gl] call chains,
        # [hwwatch]), with the line before each run of them for context.
        hmap, names = HostMap(map_for(argv)), load_names()
        lines = open(argv[0], encoding="utf-8", errors="replace").read().splitlines()
        for i, l in enumerate(lines):
            if HOST_FRAME.match(l):
                if i and not HOST_FRAME.match(lines[i - 1]):
                    print(lines[i - 1].rstrip())
                print(symbolize(l, hmap, names))
        return 0
    if "--hw" in argv:
        # ARC_HWWATCH results: each watched location with its call chain, every arc_boot.exe frame named.
        hmap, names = HostMap(map_for(argv)), load_names()
        lines = open(argv[0], encoding="utf-8", errors="replace").read().splitlines()
        for i, l in enumerate(lines):
            if l.startswith("[hwwatch]") or (l.startswith("      host") and i and
                                             (lines[i - 1].startswith("[hwwatch]") or lines[i - 1].startswith("      host"))):
                print(symbolize(l, hmap, names))
        return 0
    path = argv[0]
    full = "--full" in argv
    raw = open(path, encoding="utf-8", errors="replace").read().splitlines()
    hmap, names = HostMap(map_for(argv)), load_names()

    print(f"log: {path}  ({len(raw)} lines)")
    if hmap.ok and os.path.getmtime(map_for(argv)) > os.path.getmtime(path) + 5:
        print("WARNING: arc_boot.map is newer than this log; arc_boot.exe frames may be named wrongly")

    # Stage timeline with durations.
    stages = []
    for line in raw:
        m = re.search(r"\[stage\] \+([\d.]+)s frame (\d+)\s+(\S+) > (\S+)", line)
        if m:
            stages.append((float(m.group(1)), int(m.group(2)), m.group(3), m.group(4)))
    if stages:
        print("\nstages (time since launch, frame, change, how long until the next):")
        for i, (t, f, a, b) in enumerate(stages):
            nxt = stages[i + 1][0] - t if i + 1 < len(stages) else None
            print(f"  {t:6.1f}s  frame {f:<6} {a} > {b}" + (f"   ({nxt:.1f}s)" if nxt and nxt >= 1 else ""))

    slow = [l for l in raw if "[slow]" in l]
    if slow:
        print(f"\nslow frames ({len(slow)}):")
        for l in slow[:40]:
            print("  " + l[l.index("[slow]"):])
        if len(slow) > 40:
            print(f"  ... {len(slow) - 40} more")

    win = [l for l in raw if l.startswith("[window]")]
    if win:
        print(f"\nwindow events ({len(win)}):")
        for l in collapse(win)[:60]:
            print("  " + l)

    # Memory and frame rate: [memstats] HH:MM:SS frame N, then "live X MB" on the next line.
    mem = []
    for i, l in enumerate(raw):
        m = re.match(r"\[memstats\] (\d\d):(\d\d):(\d\d) frame (\d+)", l)
        if m:
            secs = int(m.group(1)) * 3600 + int(m.group(2)) * 60 + int(m.group(3))
            live = None
            for j in range(i + 1, min(i + 4, len(raw))):
                mm = re.search(r"live (\d+) MB", raw[j])
                if mm:
                    live = int(mm.group(1))
                    break
            mem.append((secs, int(m.group(4)), live, l[11:19]))
    if len(mem) >= 2:
        print("\nmemory and frame rate (every ~minute):")
        last = None
        for secs, frame, live, clock in mem:
            if last is None or secs - last[0] >= 60 or (secs, frame) == mem[-1][:2]:
                fps = (frame - last[1]) / (secs - last[0]) if last and secs > last[0] else 0
                print(f"  {clock}  frame {frame:<7} live {live if live is not None else '?':>5} MB"
                      + (f"   {fps:5.0f} fps" if last else ""))
                last = (secs, frame)

    # Failures and reports.
    keys = ("no frame completed", "faulted at", "[dump] on request", "trap", "FAILED", "guest failed",
            "access violation", "unhandled", "fatal")
    hits = [(i, l) for i, l in enumerate(raw)
            if any(k in l for k in keys) and "0 trapped, 0 faulted" not in l]
    if hits:
        print(f"\nfailures and reports ({len(hits)}):")
        for i, l in hits[:20]:
            print(f"  line {i + 1}: {l.strip()[:160]}")

    # How it ended.
    tail = [l for l in raw[-400:] if l.startswith("[boot]") or l.startswith("=== exit") or "stopped after" in l]
    print("\nend of run:")
    for l in tail[-6:]:
        print("  " + l)
    m = re.search(r"=== exit (-?\d+)", "\n".join(raw[-5:]))
    if m and m.group(1) not in ("0",):
        code = int(m.group(1)) & 0xFFFFFFFF
        print(f"  exit code {code:#x}" + ("  (access violation)" if code == 0xC0000005 else ""))

    # Full reports, symbolized and collapsed.
    if full:
        starts = [i for i, l in enumerate(raw) if "no frame completed" in l or l.startswith("[dump] on request")
                  or "faulted at" in l]
        for s in starts:
            block = []
            for l in raw[s:s + 2000]:
                if block and (l.startswith("[dump] end") or l.startswith("[stage]") or l.startswith("[memstats]")):
                    break
                if is_noise(l):
                    continue
                block.append(symbolize(l, hmap, names))
            print(f"\n==== report at line {s + 1} ====")
            for l in collapse(block):
                print(l)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
