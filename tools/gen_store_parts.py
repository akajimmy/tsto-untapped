r"""gen_store_parts.py OUT NAMELIST [--only N,N] [--report]: the store's 26 component builders as C++ functions.

The store menu class (StoreMenus, vtable 0x1a05078) has one machine-made builder per component of
StoreMenusNameList.txt: component k (1 to 26) is method 10 + k, called as builder(menu, arg, instance) and returning
the component's top element. They have the same shape as the main layout 0xb65ca4 (one block per element: offsets,
make, store in the page table, add to the parent, size, place), so this reuses the tracer of gen_store_layout.py and
adds what a whole function needs: the entry registers (x0 menu, x1 arg, w2 instance), the prologue and epilogue, the
stack block the offsets call fills (found per function), and the return value.

OUT gets one function per component: uint64_t PartK_Name(uint64_t menu, uint64_t arg, uint32_t instance).
--report only prints, per component, how far the tracer got (nothing is written). A builder the tracer cannot follow
to its end is left out of OUT and named in the report; the game's own method stays in use for it.
Run with py -I (tools\re.py shadows the library's re).
"""
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
LIB = os.path.join(os.path.dirname(HERE), "lib-shipped", "arm64-v8a", "libscorpio.so")
VTABLE = 0x1a05078

# The tracer: gen_store_layout.py without its last line (the call of main).
_src = open(os.path.join(HERE, "gen_store_layout.py"), encoding="utf-8").read()
_src = _src[:_src.rindex("\nmain()")]
G = {"__name__": "gen_store_layout"}
exec(compile(_src, "gen_store_layout.py", "exec"), G)
import re  # the library's (py -I), after the tracer's own import

Tracer, V, const, parse = G["Tracer"], G["V"], G["const"], G["parse"]
# Two element makers the main layout does not use (arguments from their first instructions, a static reading):
# 0x127feec -> 0x127ff18 reads x0..x4 and s0; 0x127f794 reads x0, x1, w2, s0, s1 and makes a 0x1b0-byte element
# with w2 as its id (+0x90) and 0x127e6ac as its callback (+0x178).
G["HELPERS"]["0x127feec"] = ("TextInWidth", 5, 1, "element")
G["HELPERS"]["0x127f794"] = ("PressArea", 3, 2, "element")
SAVED_X = {"x%d" % n for n in range(19, 31)}
SAVED_D = {"d%d" % n for n in range(8, 16)}


def relocs():
    d = open(LIB, "rb").read()
    shoff, = struct.unpack_from("<Q", d, 0x28)
    shentsize, shnum = struct.unpack_from("<HH", d, 0x3a)
    rel = {}
    for i in range(shnum):
        typ, = struct.unpack_from("<I", d, shoff + i * shentsize + 4)
        off, size = struct.unpack_from("<QQ", d, shoff + i * shentsize + 0x18)
        if typ == 4:
            for p in range(off, off + size, 24):
                r_off, r_info, r_add = struct.unpack_from("<QQq", d, p)
                if r_info & 0xffffffff == 0x403:
                    rel[r_off] = r_add
    return rel


def listing(addr):
    cache = os.path.join(os.path.dirname(HERE), "_deps", "decomp", "storeparts")
    os.makedirs(cache, exist_ok=True)
    path = os.path.join(cache, "%x.asm" % addr)
    if not os.path.exists(path):
        out = subprocess.run([sys.executable, "-I", os.path.join(HERE, "re.py"), "fn", hex(addr)], capture_output=True,
                             env=dict(os.environ, PYTHONIOENCODING="utf-8")).stdout
        open(path, "wb").write(out)
    return path


class PartTracer(Tracer):
    """The layout tracer plus whole-function control flow. The builders branch forward only: an if, an if with an
    else, and trees of those where a leaf ends with a jump to the common end. run() follows them by recursion, so
    every instruction is read once and the C++ comes out as nested if / else."""

    def __init__(self, rows):
        Tracer.__init__(self, rows)
        self.x = {0: V("menu", "x", atom=True), 1: V("arg", "x", atom=True), 2: V("instance", "w", atom=True)}
        self.result = None
        self.rows = rows
        self.index = {row[0]: i for i, row in enumerate(rows)}
        self.fflags = None

    def load(self, reg, base_name, off):
        if base_name != "sp" and reg[0] == "x" and off % 8 == 0:
            base = self.rd(base_name)
            if base.page is not None:  # an element made earlier, read back from its page's table
                return V("page[%d][%d]" % (base.page, off // 8), "x", mem=True, atom=True, load=(base, off))
        return Tracer.load(self, reg, base_name, off)

    def restore(self, state):
        self.x, self.f, self.stack = dict(state[0]), dict(state[1]), dict(state[2])

    def join(self, other, at, else_at, lazy=None):
        """Tracer.merge for every register (a value both paths set is carried in a variable, whichever register it
        is in). lazy = the other path's state before its values were bound: a value both paths would read the same
        way after the join stays as it is."""
        phis, made = [], {}

        def carried(m, t):  # the variable that holds m on this path and t on the other
            if (m.text, t.text, m.kind) not in made:
                name = self.temp("v")
                phis.append((name, {"x": "uint64_t", "w": "uint32_t", "f": "float"}[m.kind], t.text))
                self.emit("%s = %s;" % (name, m.text))
                made[(m.text, t.text, m.kind)] = V(name, m.kind, atom=True, sint=m.sint and t.sint)
            return made[(m.text, t.text, m.kind)]

        def chain(v):  # the object a method pointer was read from, and the offsets of the reads
            offs = []
            while v.load and v.kind == "x" and v.page is None and not v.addr:
                offs.append(v.load[1])
                v = v.load[0]
            return v, offs

        for n, (mine, theirs) in enumerate(((self.x, other[0]), (self.f, other[1]), (self.stack, other[2]))):
            for key in sorted(set(mine) | set(theirs)):
                m, t = mine.get(key), theirs.get(key)
                if m is t or (m is not None and t is not None and m.text == t.text):
                    continue
                unbound = lazy[n].get(key) if lazy is not None else None
                if m is not None and unbound is not None and unbound.text == m.text:
                    continue
                if m is not None and t is not None:
                    if unbound is not None and n == 0 and m.text.startswith("Ref<uint64_t>("):
                        # the same read on both paths, of different objects (a method about to be called): carry
                        # the object, and read after the join
                        (mo, moffs), (to, toffs) = chain(m), chain(unbound)
                        if moffs and moffs == toffs and mo.text != to.text and not mo.load and not to.load:
                            v = carried(mo, to)
                            for off in reversed(moffs):
                                v = V("Ref<uint64_t>(%s)" % self.addr(v, off), "x", mem=True, load=(v, off), atom=True)
                            mine[key] = v
                            continue
                    mine[key] = carried(m, t)
                else:
                    mine.pop(key, None)
        pad = "  " * (self.indent - 1)
        if else_at is not None:
            for name, ctype, text in reversed(phis):
                self.out.insert(else_at, pad + "  %s = %s;" % (name, text))
            for name, ctype, text in reversed(phis):
                self.out.insert(at, pad + "%s %s = 0;" % (ctype, name))
        else:
            for name, ctype, text in reversed(phis):
                self.out.insert(at, pad + "%s %s = %s;" % (ctype, name, text))

    def condition(self, op, a):
        """The C++ condition under which the code after a forward branch runs (the branch not taken)."""
        if op in ("tbz", "tbnz"):
            v = self.rd(a[0])
            bit = 1 << int(a[1].lstrip("#"), 0)
            return ("%s & %d" if op == "tbz" else "!(%s & %d)") % (v.p(), bit)
        if op == "b.pl" and self.fflags:   # after fcmp l, r: taken unless l < r
            return "%s < %s" % (self.fflags[0].p(), self.fflags[1].p())
        raise KeyError("branch form " + op)

    def run(self, i, limit):
        """Trace from row i. Returns limit when the code runs into that address, the target of a jump that leaves,
        or None at the function's return."""
        while True:
            pc, op, a, note = self.rows[i]
            if pc == limit:
                return pc
            if op == "ret":
                self.step(pc, op, a, note)
                if i != len(self.rows) - 1:
                    raise KeyError("returns before its end")
                return None
            if op == "b":
                return int(a[0].lstrip("#"), 0)
            if op in ("tbz", "tbnz", "b.pl"):
                target = int(a[-1].lstrip("#"), 0)
                if target <= pc:
                    raise KeyError("backward branch")
                self.settle(True)
                cond = self.condition(op, a)
                self.emit("if (%s) {" % cond)
                at = len(self.out) - 1
                before = self.snapshot()
                self.indent += 1
                left = self.run(i + 1, target)
                if left == target:
                    self.join(before, at, None)
                    self.indent -= 1
                    self.emit("}")
                    if limit is not None and target > limit:
                        return target   # skipped past the end of the part this is in (a shared tail)
                    i = self.index[target]
                    continue
                if left is None:
                    raise KeyError("return inside a branch")
                lazy = self.snapshot()
                self.settle(True)
                ended = self.snapshot()
                self.restore(before)
                self.out.append("  " * (self.indent - 1) + "} else {")
                else_at = len(self.out) - 1
                got = self.run(self.index[target], left)
                if got != left:
                    # The else part skipped past the if part's end: the code between the two ends is a tail the
                    # compiler shared. Read it again for the if part and put it at that part's end.
                    if got is None or got < left:
                        raise KeyError("the two parts of a branch end in different places")
                    else_state, else_out = self.snapshot(), self.out
                    self.restore(lazy)
                    self.out = []
                    if self.run(self.index[left], got) != got:
                        raise KeyError("shared tail form")
                    lazy = self.snapshot()
                    self.settle(True)
                    ended = self.snapshot()
                    tail, self.out = self.out, else_out
                    self.out[else_at:else_at] = tail
                    else_at += len(tail)
                    self.restore(else_state)
                    left = got
                self.join(ended, at, else_at, lazy)
                self.indent -= 1
                self.emit("}")
                if limit is not None and left > limit:
                    return left   # a leaf of a tree: the whole branch left for the common end
                i = self.index[left]
                continue
            self.step(pc, op, a, note)
            i += 1

    def step(self, pc, op, a, note):
        if op == "fcmp":
            self.fflags = (self.bind(self.rd(a[0])), self.bind(self.rd(a[1])))
            return
        if op == "fcsel":
            if a[3] != "mi" or not self.fflags:
                raise KeyError("fcsel form")
            l, r = self.fflags
            x, y = self.rd(a[1]), self.rd(a[2])
            self.wr(a[0], V("%s < %s ? %s : %s" % (l.p(), r.p(), x.p(), y.p()), "f", mem=x.mem or y.mem))
            return
        if op == "fdiv":
            l, r = self.rd(a[1]), self.rd(a[2])
            self.wr(a[0], V("%s / %s" % (l.p(), r.p()), "f", mem=l.mem or r.mem))
            return
        # prologue and epilogue: the stack frame and the saved registers
        if op in ("sub", "add") and a[0] == "sp":
            return
        if op == "add" and a[0] == "x29":
            return
        if op in ("stp", "str", "ldp", "ldr") and "sp" in a[-2 if len(a) > 2 and a[-1].endswith("]") and "[" not in a[-1] else -1]:
            regs = a[:2] if op in ("stp", "ldp") else a[:1]
            if all(r in SAVED_X or r in SAVED_D for r in regs):
                saving = op in ("stp", "str")
                undefined = all((r[0] == "d") or (int(r[1:]) not in self.x) for r in regs)
                if (saving and undefined) or (not saving and self.result_ready(regs)):
                    return
        if op == "ret":
            self.settle(True)
            self.emit("return %s;" % self.rd("x0").text)
            self.result = True
            return
        Tracer.step(self, pc, op, a, note)

    def result_ready(self, regs):
        # an epilogue load: the slot was never written by the body (it holds the caller's register)
        return True


def trace(addr, names):
    rows = parse(listing(addr))
    # the block the offsets call fills: "add x4, sp, #N" before a call of 0x127e8a4
    lo = None
    for pc, op, a, note in rows:
        if op == "add" and len(a) == 3 and a[0] == "x4" and a[1] == "sp":
            lo = int(a[2].lstrip("#"), 0)
            break
    G["OUT_LO"], G["OUT_HI"] = (lo, lo + 0x18) if lo is not None else (-1, -1)
    t = PartTracer(rows)
    t.names = names
    stopped = None
    t.at = None
    inner = t.step

    def step(pc, op, a, note):  # remember where the tracer is, for the report
        t.at = (pc, op, a)
        inner(pc, op, a, note)

    t.step = step
    try:
        if t.run(0, None) is not None:
            stopped = "left by a jump"
    except Exception as e:  # anything the tracer was not written for
        pc, op, a = t.at or (0, "?", [])
        stopped = "stopped near %x %s %s: %s" % (pc, op, " ".join(a), e if isinstance(e, KeyError) else repr(e))
    return t, rows, stopped


def tidy(lines):
    while True:
        uses = {}
        for line in lines:
            m = re.match(r"\s*(?:const )?(?:\w+ )?([rtv]\d+) = (.*)$", line)
            body = m.group(2) if m else line
            for name in re.findall(r"\b[rtv]\d+\b", body):
                uses[name] = uses.get(name, 0) + 1
        kept, changed = [], False
        for line in lines:
            m = re.match(r"(\s*)(?:const )?(?:\w+ )?([rtv]\d+) = (.*)$", line)
            if m and m.group(2) not in uses:
                changed = True
                if m.group(2)[0] == "r":
                    kept.append(m.group(1) + re.sub(r"\.x0;$", ";", m.group(3)))
                continue
            kept.append(line)
        lines = kept
        if not changed:
            return lines


def components(path):
    """[(name, {index: element name})] for components 1.. of the name list (component 0 is the main page)."""
    comps, cur = [], None
    for line in open(path, encoding="utf-8", errors="replace"):
        line = line.strip()
        m = re.match(r"(\w+): (\d+)$", line)
        if m and m.group(1) not in ("Components", "Objects"):
            cur = (m.group(1), {})
            comps.append(cur)
            continue
        m = re.match(r"(\d+), (\w+)", line)
        if m and cur:
            cur[1][int(m.group(1))] = m.group(2)
    return comps


def main():
    out, namelist = sys.argv[1], sys.argv[2]
    only = None
    report = "--report" in sys.argv
    if "--only" in sys.argv:
        only = {int(n) for n in sys.argv[sys.argv.index("--only") + 1].split(",")}
    comps = components(namelist)
    rel = relocs()
    text = ["// Generated by tools/gen_store_parts.py (tstorecomp) from the store's 26 component builders. Do not edit."]
    table = []
    for k, (name, names) in enumerate(comps, start=1):
        if only and k not in only:
            continue
        addr = rel[VTABLE + 8 * (10 + k)]
        t, rows, stopped = trace(addr, names)
        done = sum(1 for pc, *_ in rows) if not stopped else None
        print("component %2d %-28s method %2d fn %x %5d instructions: %s" %
              (k, name, 10 + k, addr, len(rows), stopped or ("ok, %d lines" % len(tidy(t.out)))), flush=True)
        if stopped or report:
            continue
        text.append("")
        text.append("// component %d, %s: method %d, 0x%x (%d instructions, %d elements)" % (k, name, 10 + k, addr, len(rows), len(names)))
        text.append("uint64_t Part%d_%s(uint64_t menu, uint64_t arg, uint32_t instance) {" % (k, name))
        text.append("  [[maybe_unused]] const uint64_t root = Ref<uint64_t>(menu + 0x10);")
        text.append("  [[maybe_unused]] const float menu_width = Ref<float>(menu + 0x94), menu_height = Ref<float>(menu + 0x98);")
        text.append("  uint64_t* page[27];")
        text.append("  for (int p = 0; p < 27; ++p) page[p] = reinterpret_cast<uint64_t*>(Ref<uint64_t>(menu + 0x1f8 + 8 * p));")
        text.append("  float out[6] = {};")
        text.extend(tidy(t.out))
        text.append("}")
        table.append((10 + k, addr, "Part%d_%s" % (k, name)))
    if report:
        return
    text.append("")
    text.append("// method index, the game's function, the source function")
    text.append("struct StorePart { int method; uint64_t address; uint64_t (*build)(uint64_t, uint64_t, uint32_t); };")
    text.append("constexpr StorePart kStoreParts[] = {")
    for method, addr, fn in table:
        text.append("  {%d, 0x%x, %s}," % (method, addr, fn))
    text.append("};")
    open(out, "w", newline="\n").write("\n".join(text) + "\n")
    print(len(table), "of", len(comps), "components written,", len(text), "lines")


main()
