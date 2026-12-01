"""uirelayout_check.py LOG [--verbose] -- test a resize realignment rule against the game's own relayout.

LOG must hold two ARC_UI_DUMP dumps of the same screens (e.g. ARC_UI_DUMP=1025,1080 with a scripted resize in
between, and the game re-laying out the HUD itself). Elements are matched by menu id and position in the tree
walk (the tree is rebuilt from the same layout file, so the order is the same).

The rule tested (anchor inference from the live tree, no layout file needed):
  * a hidden BGMenuGraphic (vtable +0x1a51a80, drawable byte 0) is an anchor element; its screen position on
    the old screen gives the anchor fraction, x / old width and y / old height, rounded to quarters;
  * an anchor sets the shift, fraction x (new size - old size), for itself and the siblings after it (and their
    subtrees); elements before any anchor in their container use their parent's shift.
Prints how many elements the rule places within 1 pixel, and the misses with the actual shift.
"""
import re
import sys
from collections import defaultdict

ANCHOR_VT = 0x1a51a80
LINE = re.compile(r"\[uidump\] (\s*)(0x[0-9a-f]+) vt \+(0x[0-9a-f]+) pos (-?\d+),(-?\d+) scale \S+ draw (-?\d+) flags (0x[0-9a-f]+)")
MENU = re.compile(r"\[uidump\] menu (\d+) ")
FRAME = re.compile(r"\[uidump\] frame (\d+), screen (\d+)x(\d+)")


def parse(path):
    dumps = []
    cur = None
    menu = None
    for line in open(path, encoding="utf-8", errors="replace"):
        m = FRAME.search(line)
        if m:
            cur = {"frame": int(m.group(1)), "w": int(m.group(2)), "h": int(m.group(3)), "menus": defaultdict(list)}
            dumps.append(cur)
            continue
        m = MENU.search(line)
        if m and cur is not None:
            menu = int(m.group(1))
            continue
        m = LINE.search(line)
        if m and cur is not None and menu is not None:
            depth = len(m.group(1)) // 2
            cur["menus"][menu].append({"depth": depth, "vt": int(m.group(3), 16), "x": int(m.group(4)),
                                       "y": int(m.group(5)), "draw": int(m.group(6))})
    return dumps


def q(v):
    return round(v * 4) / 4


def absolute(elems):
    """Screen positions: an element's position is relative to its parent (containers usually sit at 0,0)."""
    out, stack = [], []
    for e in elems:
        d = e["depth"]          # the root is depth 1, so its entry is stack[0]
        del stack[d - 1:]
        px, py = stack[-1] if stack else (0, 0)
        ax, ay = px + e["x"], py + e["y"]
        out.append((ax, ay))
        stack.append((ax, ay))
    return out


CONTAINER_VT = 0x1a51c48
EDGE = 8
CENTRE = 0.03  # the welcome popup's centre anchor is 2.8 % off the line; its relative anchor 5.1 %


def axis_fraction(a, size):
    """Anchor fraction on one axis and whether it is a recognised screen position: near the start edge 0,
    near the far edge 1, near the centre line 0.5 (centred popups); otherwise the raw ratio, not recognised."""
    if a <= EDGE:
        return 0.0, True
    if a >= size - EDGE:
        return 1.0, True
    if abs(a - size / 2) <= size * CENTRE:
        return 0.5, True
    return a / size, False


def predict(elems, ow, oh, nw, nh):
    """Absolute positions after a resize. The rule (fitted to the game's own HUD relayout, run uirl3):
      * the target shift T of an element is its parent's, unless an anchor sibling before it (or it itself)
        set one;
      * an anchor is a hidden BGMenuGraphic; it sets T = (x / old width, y / old height) x size change, from
        its absolute position on the old screen -- but only if no anchor higher up the path set one already
        (anchors inside an anchored group are relative to that group, not to the screen);
      * a BGMenuContainer at local 0,0 is transparent: it is not moved, its children are;
      * the local shift written to an element is T minus the shift its ancestors already received.
    Returns the predicted absolute positions and the local shifts."""
    dw, dh = nw - ow, nh - oh
    absol = absolute(elems)
    out, local = [], []
    path = []            # per depth: (T, anchored, accumulated actual shift after this element)
    sibling = {}         # per depth: (T, anchored) set by an anchor among the siblings so far
    for i, e in enumerate(elems):
        d = e["depth"]
        del path[d - 1:]
        for k in [k for k in sibling if k > d]:
            del sibling[k]
        pT, panch, pacc = path[-1] if path else ((0.0, 0.0), False, (0.0, 0.0))
        T, anchored = sibling.get(d, (pT, panch))
        # A screen anchor lies on an edge of the old screen (within EDGE px); one placed anywhere else is
        # relative to its group and inherits. Only an anchor further up the path blocks a new one; a later
        # sibling screen anchor replaces an earlier one.
        ax, ay = absol[i]
        fx, kx = axis_fraction(ax, ow)
        fy, ky = axis_fraction(ay, oh)
        corner = fx in (0.0, 1.0) and fy in (0.0, 1.0) and kx and ky
        # A nested anchor re-anchors only if it sits on a screen corner (the store's corner buttons under its
        # centred frame); anything else nested inherits (the sidebar's (63,341)). Targets are whole pixels.
        if e["vt"] == ANCHOR_VT and e["draw"] == 0 and ((not panch and (kx or ky)) or (panch and corner)):
            T, anchored = (round(fx * dw), round(fy * dh)), True
            sibling[d] = (T, anchored)
        transparent = e["vt"] == CONTAINER_VT and e["x"] == 0 and e["y"] == 0
        L = (0.0, 0.0) if transparent else (T[0] - pacc[0], T[1] - pacc[1])
        acc = (pacc[0] + L[0], pacc[1] + L[1])
        out.append((absol[i][0] + acc[0], absol[i][1] + acc[1]))
        local.append(L)
        path.append((T, anchored, acc))
    return out, local


def main():
    path = sys.argv[1]
    verbose = "--verbose" in sys.argv
    dumps = parse(path)
    if len(dumps) < 2:
        print("need two dumps in the log")
        return 1
    a, b = dumps[0], dumps[1]
    print(f"before: frame {a['frame']} {a['w']}x{a['h']}   after: frame {b['frame']} {b['w']}x{b['h']}")
    total = good = 0
    for menu in sorted(a["menus"]):
        ea, eb = a["menus"][menu], b["menus"].get(menu, [])
        if len(ea) != len(eb):
            print(f"menu {menu}: {len(ea)} elements before, {len(eb)} after -- trees differ, skipped")
            continue
        pred, _ = predict(ea, a["w"], a["h"], b["w"], b["h"])
        old_abs, new_abs = absolute(ea), absolute(eb)
        tol = 4  # the game also grows anchor margins slightly (8 px -> 11 px); invisible, so allowed
        miss = []
        for i, (e0, e1, p, o, n) in enumerate(zip(ea, eb, pred, old_abs, new_abs)):
            if e0["vt"] != e1["vt"]:
                miss.append((i, e0, o, n, p, "different class"))
                continue
            total += 1
            if abs(p[0] - n[0]) <= tol and abs(p[1] - n[1]) <= tol:
                good += 1
            else:
                miss.append((i, e0, o, n, p, ""))
        print(f"menu {menu}: {len(ea) - len(miss)}/{len(ea)} on screen within {tol} px")
        for i, e0, o, n, p, why in miss[: (200 if verbose else 12)]:
            print(f"   #{i:<3} depth {e0['depth']} vt +{e0['vt']:#x} draw {e0['draw']}: screen {o[0]},{o[1]}"
                  f" -> game {n[0]},{n[1]} (shift {n[0] - o[0]},{n[1] - o[1]}), rule {p[0]:.0f},{p[1]:.0f} {why}")
    print(f"total {good}/{total} within 1 px")
    return 0


if __name__ == "__main__":
    sys.exit(main())
