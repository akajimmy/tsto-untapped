"""glrec.py FILE -- what one recorded frame's graphics calls are (ARC_GL_RECORD=<frame>:<file>), and what stands between
two draws: whether draws could be joined."""
import collections
import sys

calls = [l.rstrip("\n").split(" ") for l in open(sys.argv[1], encoding="latin-1")]
count = collections.Counter(c[0] for c in calls)
print("calls:", ", ".join(f"{n} {k}" for n, k in count.most_common()))

# Calls that set what is already set.
state, same = {}, collections.Counter()
for c in calls:
    n, a = c[0], c[1:]
    u32 = [x[-8:].lstrip("0") or "0" for x in a[:8]]
    if n in ("glDrawElements", "glDrawArrays"):
        continue
    if n.startswith("glUniform"):
        key, val = (n, state.get("glUseProgram"), u32[0]), tuple(c[c.index("|"):]) if "|" in c else tuple(u32[1:3])
    elif n == "glBindTexture":
        key, val = (n, state.get("glActiveTexture"), u32[0]), u32[1]
    elif n in ("glEnable", "glDisable"):
        key, val = ("cap", u32[0]), n
    elif n == "glVertexAttribPointer":
        key, val = (n, u32[0]), (tuple(u32[1:5]), a[5], state.get(("glBindBuffer", "8892")))
    elif n in ("glEnableVertexAttribArray", "glDisableVertexAttribArray"):
        key, val = ("array", u32[0]), n
    elif n == "glBindBuffer":
        key, val = (n, u32[0]), u32[1]
    elif n in ("glUseProgram", "glActiveTexture"):
        key, val = n, u32[0]
    else:
        key, val = n, tuple(u32[:4])
    if state.get(key) == val:
        same[n] += 1
    state[key] = val
print("setting what was already set:", ", ".join(f"{n} {k}" for n, k in same.most_common()))

between, gap, sizes, src = collections.Counter(), [], [], collections.Counter()
for c in calls:
    if c[0] == "glDrawElements":
        between[" ".join(gap) or "(nothing)"] += 1
        gap = []
        n = int(c[2][-8:], 16)
        sizes.append(n)
        src["client" if "|" in c else "buffer"] += 1
    else:
        gap.append(c[0].replace("glVertexAttribPointer", "Ptr").replace("gl", "", 1))
print("draws:", len(sizes), dict(src), "indices in all", sum(sizes), "; by size:",
      dict(collections.Counter("6" if s == 6 else "<=60" if s <= 60 else "<=600" if s <= 600 else ">600" for s in sizes)))
print("between two draws:")
for g, n in between.most_common(25):
    print(f"  {n:5}  {g[:170]}")
