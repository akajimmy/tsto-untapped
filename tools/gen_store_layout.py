"""gen_store_layout.py ASM OUT: turn the store layout routine 0xb65ca4 into C++ statements.

The routine is machine-made, straight-line code (9,300 instructions, three forward branches): one block per screen
element. This walks the instructions once, keeps what every register holds as an expression, and writes one C++
statement per call or memory write. ASM is the listing from "re.py fn 0xb65ca4"; OUT is the body the hand-written
part of mods\\store_layout_src.cpp includes.

What it relies on (all checked against the listing, and it stops on anything else):
  - x19 = menu, x20 = the build argument, from the prologue; they are never written again before the end.
  - sp+0x28 .. sp+0x3f is the 24-byte block the offsets call 0x127e8a4 fills ("out", six floats).
  - a call clobbers x0..x18 and s0..s7 / s16..s31; x0 is the result.
"""
import re
import struct
import sys

START = 0xb66294   # the first offsets call; everything before is the hand-written preamble
END = 0xb6edc4     # the epilogue
OUT_LO, OUT_HI = 0x28, 0x40

# How many integer and float argument registers a callee reads, from its first instructions (re.py fn). A callee
# not listed gets every register that holds a value at the call.
SIGNATURES = {
    "0x127e8a4": (5, 0),   # offsets of a name: menu, index, page, x3, out (forwards x1..x4 to the provider's +0x40)
    "0x13fb7f0": (1, 3),   # set position: element; x, y, z
    "0x13fb5b4": (1, 2),   # set size: element; width, height
    "0x13fb900": (2, 0),   # set shown: element, flag
    "0x13fb4ec": (1, 0), "0x13fb728": (1, 0), "0x13fb660": (1, 0),   # the three flips
    "0x13fb638": (1, 3),   # rotate: element; three floats
    "0x127e9a8": (4, 0),   # the provider's +0x50 with x1..x3
    "0x127e998": (3, 0),   # the provider's +0x48 with x1, x2
    "0x1280778": (2, 0),   # container: menu (x1 kept as the caller left it)
    "0x127eb54": (3, 0),   # graphic: menu, sprite name, flag
    "0x12807e4": (2, 2),   # rect: menu, colour; width, height
    "0x127eddc": (6, 0),   # text: menu and five numbers
    "0x1280160": (5, 2),   # button: menu and four numbers; width, height
    "0x127f5c8": (3, 2),   # touch area: menu, x1 as the caller left it, id; width, height
    "method 0x38": (1, 0), "method 0x40": (1, 0), "method 0x48": (1, 0), "method 0x50": (1, 0),  # width, height, x, y
    "method 0xb0": (2, 0),  # add child: parent, child
    "method 0x80": (2, 0),  # set colour: element, colour
}

# The same callees under the names the hand-written part of store_layout_src.cpp gives them: name, integer
# arguments, float arguments, and what comes back.
HELPERS = {
    "0x127e8a4": ("Offsets", 5, 0, None),
    "0x127eb54": ("Graphic", 3, 0, "element"),
    "0x1280778": ("Container", 2, 0, "element"),
    "0x12807e4": ("Rect", 2, 2, "element"),
    "0x127eddc": ("Text", 6, 0, "element"),
    "0x1280160": ("Button", 5, 2, "element"),
    "0x127f5c8": ("TouchArea", 3, 2, "element"),
    "0x13fb7f0": ("SetPosition", 1, 3, None),
    "0x13fb5b4": ("SetSize", 1, 2, None),
    "0x13fb900": ("SetShown", 2, 0, None),
    "0x13fb4ec": ("FlipAcross", 1, 0, None),
    "0x13fb660": ("FlipDown", 1, 0, None),
    "0x13fb728": ("FlipBoth", 1, 0, None),
    "0x13fb638": ("MoveBy", 1, 3, None),
    "0x127e9a8": ("HasPart", 4, 0, None),
    "0x127e998": ("LayoutDone", 3, 0, None),
    "method 0x38": ("Width", 1, 0, "int"),
    "method 0x40": ("Height", 1, 0, "int"),
    "method 0x48": ("Left", 1, 0, "int"),
    "method 0x50": ("Top", 1, 0, "int"),
    "method 0xb0": ("AddChild", 2, 0, None),
    "method 0x80": ("SetColour", 2, 0, None),
}

# Menu fields the body only reads: (offset, register kind) -> the local the hand-written part declares.
MENU_FIELDS = {(0x10, "x"): "root", (0x94, "s"): "menu_width", (0x98, "s"): "menu_height"}


class V:
    """A value: a C++ expression, its kind ('x' 64-bit, 'w' 32-bit, 'f' float), and what the tracer knows about it."""

    def __init__(self, text, kind, const=None, mem=False, addr=False, load=None, atom=False, sint=False, page=None):
        self.text, self.kind, self.const, self.mem, self.addr, self.load, self.atom = text, kind, const, mem, addr, load, atom
        self.sint = sint   # already a signed 32-bit C++ value
        self.page = page   # the page table this is the address of

    def p(self):  # as an operand
        return self.text if self.atom else "(" + self.text + ")"


def const(n, kind="x", addr=False):
    n &= (1 << 64) - 1 if kind == "x" else (1 << 32) - 1
    if addr:
        return V("At(0x%x)" % n, "x", const=n, addr=True, atom=True)
    return V(("0x%x" % n) if n > 999 else str(n), kind, const=n, atom=True)


def fconst(x):
    x = struct.unpack("<f", struct.pack("<f", x))[0]
    t = "%.9g" % x
    if "." not in t and "e" not in t and "inf" not in t:
        t += ".0"
    return V(t + "f", "f", const=x, atom=True)


class Tracer:
    def __init__(self, lines):
        self.lines = lines
        self.x = {}        # int registers by number
        self.f = {}        # float registers by number
        self.stack = {}    # spills by sp offset
        self.out = []      # emitted lines
        self.n = 0
        self.flags = None
        self.strings = {}
        self.blocks = []   # open branches: dict(kind, target, state, at)
        self.indent = 1
        self.bound = {}
        self.names = {}      # name-list index -> the element's name, for the comments
        self.pending = None  # the index of the last offsets call, until an element is made for it
        self.x[19] = V("menu", "x", atom=True)
        self.x[20] = V("arg", "x", atom=True)
        self.x[0] = self.x[19]
        self.x[1] = const(0, "w")
        self.x[2] = const(0, "w")
        self.x[3] = const(0, "w")
        self.x[4] = V("Addr(out)", "x", atom=True)

    # ---- output -----------------------------------------------------------------------------------------------------
    def emit(self, text):
        self.out.append("  " * self.indent + text)

    def temp(self, prefix):
        self.n += 1
        return "%s%d" % (prefix, self.n)

    def bind(self, v):
        """Give a memory-dependent value a name now, so later memory changes do not change it."""
        if not v.mem:
            return v
        if id(v) in self.bound:
            return self.bound[id(v)][1]
        ctype = "int32_t" if v.sint else {"x": "uint64_t", "w": "uint32_t", "f": "float"}[v.kind]
        name = self.temp("t")
        self.emit("const %s %s = %s;" % (ctype, name, v.text))
        nv = V(name, v.kind, atom=True, sint=v.sint)
        self.bound[id(v)] = (v, nv)
        return nv

    def settle(self, everything):
        """Before a call (callee-saved registers and spills) or a store (everything): bind what depends on memory."""
        for reg in sorted(self.x):
            if everything or 19 <= reg <= 28:
                self.x[reg] = self.bind(self.x[reg])
        for reg in sorted(self.f):
            if everything or 8 <= reg <= 15:
                self.f[reg] = self.bind(self.f[reg])
        for off in sorted(self.stack):
            self.stack[off] = self.bind(self.stack[off])

    # ---- registers --------------------------------------------------------------------------------------------------
    def rd(self, name):
        if name in ("xzr", "wzr"):
            return const(0, name[0])
        kind, num = name[0], int(name[1:])
        if kind in "xw":
            if num not in self.x:
                raise KeyError("read of undefined " + name)
            v = self.x[num]
            if kind == "w" and v.kind == "x":
                if v.const is not None:
                    return const(v.const, "w")
                return V("uint32_t(%s)" % v.text, "w", mem=v.mem, atom=True)
            if kind == "x" and v.kind == "w":
                if v.const is not None:
                    return const(v.const, "x")
                return V("uint64_t(%s)" % v.text, "x", mem=v.mem, atom=True)
            return v
        if num not in self.f:
            raise KeyError("read of undefined " + name)
        return self.f[num]

    def wr(self, name, v):
        kind, num = name[0], int(name[1:])
        if kind in "xw":
            self.x[num] = v
        else:
            self.f[num] = v

    def signed(self, v):
        if v.sint:
            return v
        if v.const is not None:
            c = v.const & 0xffffffff
            return V(str(c - (1 << 32) if c >> 31 else c), "w", const=v.const, atom=True)
        return V("int32_t(%s)" % v.text, "w", mem=v.mem, atom=True)

    # ---- memory -----------------------------------------------------------------------------------------------------
    def addr(self, base, off):
        if base.const is not None and base.addr:
            return "At(0x%x)" % (base.const + off)
        return base.p() + (" + 0x%x" % off if off else "")

    def load(self, reg, base_name, off):
        if base_name == "sp":
            if OUT_LO <= off < OUT_HI and reg[0] == "s":
                return V("out[%d]" % ((off - OUT_LO) // 4), "f", mem=True, atom=True)
            if off in self.stack:
                return self.stack[off]
            raise KeyError("load of unknown stack slot 0x%x" % off)
        base = self.rd(base_name)
        ctype = {"x": "uint64_t", "w": "uint32_t", "s": "float"}[reg[0]]
        kind = "f" if reg[0] == "s" else reg[0]
        fixed = False
        if base.text == "menu":
            # Fields the routine sets before the body and nothing changes after: named locals of the hand-written part.
            if (off, reg[0]) in MENU_FIELDS:
                return V(MENU_FIELDS[(off, reg[0])], kind, atom=True, load=(base, off))
            if 0x1f8 <= off <= 0x2c8 and off % 8 == 0 and reg[0] == "x":
                return V("Addr(page[%d])" % ((off - 0x1f8) // 8), "x", atom=True, page=(off - 0x1f8) // 8)
        if base.const is not None and base.addr and reg[0] == "x":
            fixed = True  # a pointer the loader put in the image's table of addresses
        return V("Ref<%s>(%s)" % (ctype, self.addr(base, off)), kind, mem=not fixed, load=(base, off), atom=True)

    def store(self, reg, base_name, off):
        v = self.rd(reg)
        if base_name == "sp":
            if OUT_LO <= off < OUT_HI:
                raise KeyError("store into out")
            self.stack[off] = v
            return
        base = self.rd(base_name)
        self.settle(True)
        v, base = self.rd(reg), self.rd(base_name)
        ctype = {"x": "uint64_t", "w": "uint32_t", "s": "float", "b": "uint8_t"}[reg[0] if not self.byte else "b"]
        if base.page is not None and off % 8 == 0 and reg[0] == "x":
            self.emit("page[%d][%d] = %s;" % (base.page, off // 8, v.text))
            return
        self.emit("Ref<%s>(%s) = %s;" % (ctype, self.addr(base, off), v.text))

    # ---- calls ------------------------------------------------------------------------------------------------------
    def call(self, target):
        self.settle(False)
        m = re.match(r"Call\((0x[0-9a-f]+)|Method\((.*), (0x[0-9a-f]+), $", target)
        key = (m.group(1) or "method " + m.group(3)) if m else ""
        helper = HELPERS.get(key)
        if helper and m.group(2) is not None and self.x[0].text != m.group(2):
            helper = None  # a method called on something other than x0: written out in full
        result = V("", "x", atom=True)
        if helper:
            name, nx, nf, kind = helper
            args = [self.x[r].text if r in self.x else "0" for r in range(nx)]
            args = ["out" if a == "Addr(out)" else a for a in args]
            args += [self.f[r].text for r in range(nf)]
            text = "%s(%s)" % (name, ", ".join(args))
            if name == "Offsets":
                index = self.x[1].const
                self.out.append("")
                self.emit("// %d: %s" % (index, self.names.get(index, "?")))
                self.pending = index
            if kind == "element" and self.pending is not None:
                result.text, self.pending = "e%d" % self.pending, None
                self.emit("const uint64_t %s = %s;" % (result.text, text))
            elif kind == "int":
                result = V(self.temp("r"), "w", atom=True, sint=True)
                self.emit("const int32_t %s = %s;" % (result.text, text))
            else:
                result.text = self.temp("r")
                self.emit("const uint64_t %s = %s;" % (result.text, text))
        else:
            nx, nf = SIGNATURES.get(key, (8, 4))
            last = max([r for r in range(nx) if r in self.x], default=-1)
            args = []
            for r in range(last + 1):
                args.append(self.x[r].text if r in self.x else "0")
            regs = "Regs{" + ", ".join(args) + "}"
            for r in range(nf):
                if r in self.f:
                    regs += ".S(%d, %s)" % (r, self.f[r].text)
            result.text = self.temp("r")
            self.emit("const uint64_t %s = %s%s).x0;" % (result.text, target, regs))
        for r in list(self.x):
            if r <= 18 or r == 30:
                del self.x[r]
        for r in list(self.f):
            if r <= 7 or r >= 16:
                del self.f[r]
        self.x[0] = result
        self.flags = None

    # ---- branches ---------------------------------------------------------------------------------------------------
    def snapshot(self):
        return (dict(self.x), dict(self.f), dict(self.stack))

    def merge(self, other, at, else_at):
        """Join two paths: other = the other path's state, the current state is this path's. A callee-saved
        register or spill that differs becomes a variable declared before the branch (line index at); with an else
        part (else_at = the index of its opening line) the if part's value is assigned just before that line."""
        phis = []
        for mine, theirs, keep in ((self.x, other[0], range(19, 29)), (self.f, other[1], range(8, 16)),
                                   (self.stack, other[2], None)):
            for key in sorted(set(mine) | set(theirs)):
                m, t = mine.get(key), theirs.get(key)
                if m is t or (m is not None and t is not None and m.text == t.text):
                    continue
                if (keep is None or key in keep) and m is not None and t is not None:
                    name = self.temp("v")
                    phis.append((name, {"x": "uint64_t", "w": "uint32_t", "f": "float"}[m.kind], t.text))
                    self.emit("%s = %s;" % (name, m.text))
                    mine[key] = V(name, m.kind, atom=True)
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

    # ---- one instruction --------------------------------------------------------------------------------------------
    def step(self, pc, op, a, note):
        self.byte = False
        while self.blocks and self.blocks[-1]["target"] == pc and getattr(self, "skip_join", None) != pc:
            b = self.blocks.pop()
            self.merge(b["state"], b["at"], b.get("else_at"))
            self.indent -= 1
            self.emit("}")
        m = re.match(r'= 0x([0-9a-f]+) "(.*)"', note or "")
        if m:
            self.strings[int(m.group(1), 16)] = m.group(2)

        def imm(t):
            return int(t.lstrip("#"), 0)

        def mem(parts):  # "[x8, #0x10]" split over the operand list
            text = ", ".join(parts)
            mm = re.match(r"\[(\w+)(?:, #(-?\w+))?\]$", text)
            if not mm:
                raise KeyError("address form " + text)
            return mm.group(1), int(mm.group(2), 0) if mm.group(2) else 0

        if op == "mov":
            if a[0].startswith("v"):
                self.f[int(a[0][1:].split(".")[0])] = self.f[int(a[1][1:].split(".")[0])]
            elif a[1].startswith("#"):
                self.wr(a[0], const(imm(a[1]), a[0][0]))
            else:
                self.wr(a[0], self.rd(a[1]))
        elif op == "movk":
            old = self.rd(a[0]).const
            shift = int(a[2].split("#")[1], 0) if len(a) > 2 else 0
            self.wr(a[0], const((old & ~(0xffff << shift)) | (imm(a[1]) << shift), a[0][0]))
        elif op == "adrp":
            self.wr(a[0], const(imm(a[1]), "x", addr=True))
        elif op in ("add", "sub"):
            if a[1] == "sp":
                if op != "add" or imm(a[2]) != OUT_LO:
                    raise KeyError("stack address 0x%x" % imm(a[2]))
                self.wr(a[0], V("Addr(out)", "x", atom=True))
                return
            l = self.rd(a[1])
            r = const(imm(a[2]), a[0][0]) if a[2].startswith("#") else self.rd(a[2])
            if l.const is not None and r.const is not None:
                n = l.const + r.const if op == "add" else l.const - r.const
                v = const(n, a[0][0], addr=l.addr)
                if l.addr and (n & ((1 << 64) - 1)) in self.strings:
                    v.text += ' /* "%s" */' % self.strings[n & ((1 << 64) - 1)]
                self.wr(a[0], v)
            else:
                if a[0][0] == "w":
                    l, r = self.signed(l), self.signed(r)
                self.wr(a[0], V("%s %s %s" % (l.p(), "+" if op == "add" else "-", r.p()), a[0][0], mem=l.mem or r.mem,
                                sint=a[0][0] == "w"))
        elif op == "asr":
            l = self.signed(self.rd(a[1]))
            self.wr(a[0], V("%s >> %d" % (l.p(), imm(a[2])), a[0][0], mem=l.mem))
        elif op == "cmp":
            self.flags = (self.signed(self.rd(a[0])), imm(a[1]))
        elif op == "cinc":
            if a[2] != "lt" or self.flags is None:
                raise KeyError("cinc form")
            l, n = self.flags
            v = self.signed(self.rd(a[1]))
            self.wr(a[0], V("%s < %d ? %s + 1 : %s" % (l.p(), n, v.p(), v.p()), a[0][0], mem=l.mem or v.mem))
        elif op in ("ldr", "ldur"):
            base, off = mem(a[1:])
            self.wr(a[0], self.load(a[0], base, off))
        elif op == "ldp":
            base, off = mem(a[2:])
            size = 8 if a[0][0] == "x" else 4
            self.wr(a[0], self.load(a[0], base, off))
            self.wr(a[1], self.load(a[1], base, off + size))
        elif op in ("str", "strb", "stur"):
            self.byte = op == "strb"
            base, off = mem(a[1:])
            self.store(a[0], base, off)
        elif op == "stp":
            base, off = mem(a[2:])
            size = 8 if a[0][0] == "x" else 4
            self.store(a[0], base, off)
            self.store(a[1], base, off + size)
        elif op == "fmov":
            if a[1].startswith("#"):
                self.wr(a[0], fconst(float(a[1][1:])))
            else:
                bits = self.rd(a[1]).const
                if bits is None:
                    raise KeyError("fmov from a non-constant")
                self.wr(a[0], fconst(struct.unpack("<f", struct.pack("<I", bits & 0xffffffff))[0]))
        elif op in ("fadd", "fsub", "fmul"):
            l, r = self.rd(a[1]), self.rd(a[2])
            sign = {"fadd": "+", "fsub": "-", "fmul": "*"}[op]
            self.wr(a[0], V("%s %s %s" % (l.p(), sign, r.p()), "f", mem=l.mem or r.mem))
        elif op == "frinta":
            v = self.rd(a[1])
            self.wr(a[0], V("std::round(%s)" % v.text, "f", mem=v.mem, atom=True))
        elif op == "scvtf":
            v = self.signed(self.rd(a[1]))
            self.wr(a[0], V("float(%s)" % v.text, "f", mem=v.mem, atom=True))
        elif op == "bl":
            self.call("Call(0x%x, " % imm(a[0]))
        elif op == "blr":
            t = self.rd(a[0])
            if t.load and t.load[0].load and t.load[0].load[1] == 0:
                obj = t.load[0].load[0]
                self.call("Method(%s, 0x%x, " % (obj.text, t.load[1]))
            else:
                self.call("CallHookedAt(%s, " % t.text)
        elif op == "tbz":
            v = self.rd(a[0])
            self.settle(True)
            self.emit("if (%s & %d) {" % (v.p(), 1 << imm(a[1])))
            self.blocks.append({"kind": "if", "target": imm(a[2]), "state": self.snapshot(), "at": len(self.out) - 1})
            self.indent += 1
        elif op == "b":
            # the end of an if part with an else part after it: go back to the state at the branch
            b = self.blocks[-1]
            if b["target"] != pc + 4 or "else_at" in b:
                raise KeyError("jump form")
            self.settle(True)
            ended = self.snapshot()
            self.x, self.f, self.stack = dict(b["state"][0]), dict(b["state"][1]), dict(b["state"][2])
            b["state"], b["target"] = ended, imm(a[0])
            self.out.append("  " * (self.indent - 1) + "} else {")
            b["else_at"] = len(self.out) - 1
            self.skip_join = pc + 4
        else:
            raise KeyError("instruction " + op)


def parse(path):
    rows = []
    for line in open(path, errors="replace"):
        m = re.match(r"\s+([0-9a-f]+) (\S+)\s*(.*?)\s*(?:;\s*(.*))?$", line)
        if not m:
            continue
        pc = int(m.group(1), 16)
        ops = [t.strip() for t in m.group(3).split(",")] if m.group(3) else []
        rows.append((pc, m.group(2), ops, m.group(4)))
    return rows


def main():
    rows = parse(sys.argv[1])
    t = Tracer(rows)
    if len(sys.argv) > 3:  # NAMES: "index, name" lines, the main page's objects from StoreMenusNameList.txt
        for line in open(sys.argv[3]):
            m = re.match(r"(\d+), (\w+)", line)
            if m:
                t.names[int(m.group(1))] = m.group(2)
    for pc, op, a, note in rows:
        if pc < START or pc >= END:
            continue
        try:
            t.step(pc, op, a, note)
        except KeyError as e:
            print("stopped at %x %s %s: %s" % (pc, op, a, e))
            break
    # Drop names nothing reads: a call's result, a bound read, a variable carried across a branch.
    lines = t.out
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
                if m.group(2)[0] == "r":  # a call nobody reads the result of: still made
                    kept.append(m.group(1) + re.sub(r"\.x0;$", ";", m.group(3)))
                continue
            kept.append(line)
        lines = kept
        if not changed:
            break
    open(sys.argv[2], "w", newline="\n").write("\n".join(lines) + "\n")
    print(len(lines), "lines,", t.n, "names")


main()
