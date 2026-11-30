"""re.py -- read libscorpio.so's code through the lifted C, with names instead of numbers.

    py tools\\re.py fn 0x726f00            one function's instructions, annotated
    py tools\\re.py callers 0x727050       every direct call or branch to an address
    py tools\\re.py refs 0x1aeb4a0         every adrp+add/ldr that forms an address (data, strings, globals)
    py tools\\re.py str 0x364f4f           the text at an address
    py tools\\re.py find play_music        where a string is, and the code that uses it
    py tools\\re.py slot 0x1abf0d0         what a data slot (GOT-like pointer) points to
    py tools\\re.py import alcOpenDevice   an import's PLT stub, and who calls it
    py tools\\re.py class 0x19f1008        the C++ class and method number of a vtable slot

Annotations added to each instruction:
  * bl/b to a PLT stub  -> the imported function's name (sscanf, difftime, alSourcePlay, ...)
  * adrp + add / ldr    -> the address formed, and the string there if it is text
  * ldr from a data slot that is a relocated pointer -> what it points to
  * bl to a function noted in tools\\re_names.txt -> that name

Indexes (PLT names, function starts) are built on first use into tools\\re_cache.json; delete it after re-lifting.
Addresses are image offsets, as everywhere else in the port's logs and docs.
"""
import json
import os
import re
import struct
import sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
GEN = os.path.join(ROOT, "androidrecomp", "generated")
LIB = os.path.join(ROOT, "work-springfield", "lib", "arm64-v8a", "libscorpio.so")
CACHE = os.path.join(HERE, "re_cache.json")
NAMES = os.path.join(HERE, "re_names.txt")

INSN = re.compile(r"/\* ([0-9a-f]+): (.*?) \*/")
FN = re.compile(r"^void fn0_([0-9a-f]+)\(")

_elf = None


def elf():
    global _elf
    if _elf:
        return _elf
    d = open(LIB, "rb").read()
    shoff, = struct.unpack_from("<Q", d, 0x28)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", d, 0x3a)
    secs = [struct.unpack_from("<IIQQQQIIQQ", d, shoff + i * shentsize) for i in range(shnum)]
    phoff, = struct.unpack_from("<Q", d, 0x20)
    phnum, = struct.unpack_from("<H", d, 0x38)
    loads = []
    for i in range(phnum):
        t, f, off, va, pa, fs, ms, al = struct.unpack_from("<IIQQQQQQ", d, phoff + i * 56)
        if t == 1:
            loads.append((va, off, fs))
    dynsym = [s for s in secs if s[1] == 11][0]
    dynstr = secs[dynsym[6]]
    syms = []
    for k in range(dynsym[5] // 24):
        nm, info, oth, shn, val, sz = struct.unpack_from("<IBBHQQ", d, dynsym[4] + k * 24)
        syms.append(d[dynstr[4] + nm:d.index(b"\0", dynstr[4] + nm)].decode())
    got_name, rel = {}, {}
    for s in secs:
        if s[1] != 4:
            continue
        for k in range(s[5] // 24):
            off, info, add = struct.unpack_from("<QQq", d, s[4] + k * 24)
            typ, sym = info & 0xffffffff, info >> 32
            if typ == 1026:          # JUMP_SLOT
                got_name[off] = syms[sym]
            elif typ == 1027:        # RELATIVE
                rel[off] = add
            elif typ == 1025 and sym:  # GLOB_DAT
                got_name[off] = syms[sym]
    _elf = {"d": d, "loads": loads, "got": got_name, "rel": rel}
    return _elf


def v2o(v):
    for va, off, fs in elf()["loads"]:
        if va <= v < va + fs:
            return off + v - va
    return None


def text_at(addr, limit=80):
    o = v2o(addr)
    if o is None:
        return None
    d = elf()["d"]
    end = d.find(b"\0", o, o + 400)
    if end < 0 or end - o < 2:
        return None
    raw = d[o:end]
    if all(32 <= b < 127 or b in (9, 10) for b in raw):
        s = raw.decode()
        return s if len(s) <= limit else s[:limit] + "..."
    return None


def lifted_files():
    return sorted(os.path.join(GEN, f) for f in os.listdir(GEN) if f.startswith("lifted_") and f.endswith(".c"))


def build_cache():
    """PLT stub address -> import name; function start -> file."""
    got = elf()["got"]
    plt, fn_file = {}, {}
    for path in lifted_files():
        cur = None
        pending = {}
        for line in open(path, encoding="utf-8", errors="replace"):
            m = FN.match(line)
            if m:
                cur = m.group(1)
                fn_file[cur] = os.path.basename(path)
                pending = {}
                continue
            m = INSN.search(line)
            if not m or not cur:
                continue
            a, text = m.group(1), m.group(2)
            ma = re.match(r"adrp (x\d+), #(0x[0-9a-f]+)", text)
            if ma:
                pending[ma.group(1)] = int(ma.group(2), 16)
                continue
            ml = re.match(r"ldr x17, \[(x\d+), #(0x[0-9a-f]+)\]", text)
            if ml and ml.group(1) in pending and int(cur, 16) >= 0x19bd000 and int(cur, 16) < 0x19c8000:
                slot = pending[ml.group(1)] + int(ml.group(2), 16)
                if slot in got:
                    plt[cur] = got[slot]
    cache = {"plt": plt, "fn_file": fn_file}
    json.dump(cache, open(CACHE, "w"))
    return cache


_cache = None


def cache():
    global _cache
    if _cache is None:
        _cache = json.load(open(CACHE)) if os.path.exists(CACHE) else build_cache()
    return _cache


def names():
    out = {}
    if os.path.exists(NAMES):
        for line in open(NAMES, encoding="utf-8"):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            a, _, n = line.partition(" ")
            out[a.lower().replace("0x", "")] = n.strip()
    return out


def label(addr_hex):
    a = addr_hex.lower().replace("0x", "")
    c = cache()
    if a in c["plt"]:
        return "import " + c["plt"][a]
    n = names().get(a)
    return n


def fn_lines(addr):
    a = format(addr, "x")
    c = cache()
    start = None
    if a in c["fn_file"]:
        start = a
    else:
        # the function containing addr: the nearest start below it
        starts = sorted(int(k, 16) for k in c["fn_file"])
        import bisect
        i = bisect.bisect_right(starts, addr) - 1
        if i >= 0:
            start = format(starts[i], "x")
    if not start:
        return None, []
    path = os.path.join(GEN, c["fn_file"][start])
    out, inside = [], False
    for line in open(path, encoding="utf-8", errors="replace"):
        if line.startswith("void fn0_%s(" % start):
            inside = True
            continue
        if inside:
            if line.startswith("}"):
                break
            m = INSN.search(line)
            if m:
                out.append((m.group(1), m.group(2)))
    return start, out


def annotate(insns):
    regs = {}
    rel = elf()["rel"]
    got = elf()["got"]
    res = []
    for a, text in insns:
        note = ""
        m = re.match(r"(?:bl|b) #0x([0-9a-f]+)$", text)
        if m:
            n = label(m.group(1))
            if n:
                note = n
        ma = re.match(r"adrp (x\d+), #(0x[0-9a-f]+)", text)
        if ma:
            regs[ma.group(1)] = int(ma.group(2), 16)
        madd = re.match(r"add (x\d+), (x\d+), #(0x[0-9a-f]+)$", text)
        if madd and madd.group(2) in regs:
            v = regs[madd.group(2)] + int(madd.group(3), 16)
            regs[madd.group(1)] = v
            t = text_at(v)
            note = "= %#x" % v + (' "%s"' % t if t else "")
        mld = re.match(r"ldr (x\d+), \[(x\d+), #(0x[0-9a-f]+)\]$", text)
        if mld and mld.group(2) in regs:
            v = regs[mld.group(2)] + int(mld.group(3), 16)
            if v in rel:
                p = rel[v]
                t = text_at(p)
                note = "slot %#x -> %#x" % (v, p) + (' "%s"' % t if t else "")
            elif v in got:
                note = "slot %#x -> import %s" % (v, got[v])
            else:
                note = "load from %#x" % v
            regs.pop(mld.group(1), None)
        res.append((a, text, note))
    return res


def cmd_fn(arg):
    addr = int(arg, 16)
    start, insns = fn_lines(addr)
    if not start:
        print("no function at", arg)
        return
    n = label(start)
    print("fn %s%s  (%d instructions)" % (start, "  [" + n + "]" if n else "", len(insns)))
    for a, text, note in annotate(insns):
        print("  %s%s %-44s %s" % (">" if int(a, 16) == addr and addr != int(start, 16) else " ", a, text,
                                   ("; " + note) if note else ""))


def scan_direct(target_hex):
    t = target_hex.lower().replace("0x", "")
    pat = re.compile(r"/\* ([0-9a-f]+): (bl|b|b\.[a-z]+|cbn?z [wx]\d+,|tbn?z [wx]\d+, #\d+,) #0x%s \*/" % t)
    hits = []
    for path in lifted_files():
        cur = None
        for line in open(path, encoding="utf-8", errors="replace"):
            m = FN.match(line)
            if m:
                cur = m.group(1)
                continue
            m = pat.search(line)
            if m and cur != t:
                hits.append((m.group(1), cur, m.group(2)))
    return hits


def cmd_callers(arg):
    hits = scan_direct(arg)
    for a, f, how in hits:
        n = label(f)
        print("  %s in fn %s%s  (%s)" % (a, f, "  [" + n + "]" if n else "", how))
    print(len(hits), "direct references")


def cmd_refs(arg):
    want = int(arg, 16)
    page, off = want & ~0xfff, want & 0xfff
    hits = 0
    for path in lifted_files():
        cur, regs = None, {}
        for line in open(path, encoding="utf-8", errors="replace"):
            m = FN.match(line)
            if m:
                cur, regs = m.group(1), {}
                continue
            m = INSN.search(line)
            if not m:
                continue
            a, text = m.group(1), m.group(2)
            ma = re.match(r"adrp (x\d+), #(0x[0-9a-f]+)", text)
            if ma:
                regs[ma.group(1)] = int(ma.group(2), 16)
                continue
            mm = re.match(r"(add|ldr|ldrb|ldrh|ldrsw|str|strb|strh|ldp|stp|ldur) ([xwsdq]\d+|[xw]zr)(?:, [xwsd]\d+)?, \[?(x\d+)(?:\])?, #(0x[0-9a-f]+)", text)
            if mm and regs.get(mm.group(3)) == page and int(mm.group(4), 16) == off:
                print("  %s in fn %s: %s" % (a, cur, text))
                hits += 1
    # data slots pointing at it
    for slot, p in elf()["rel"].items():
        if p == want:
            print("  data slot %#x points here (find its users with: refs %#x)" % (slot, slot))
    print(hits, "code references")


def cmd_str(arg):
    print(repr(text_at(int(arg, 16), 400)))


def cmd_find(arg):
    d = elf()["d"]
    needle = arg.encode() + b"\0"
    i = d.find(needle)
    found = 0
    while i >= 0:
        # back up to the start of the string
        s = i
        while s > 0 and 32 <= d[s - 1] < 127:
            s -= 1
        if s == i:
            # file offset == vaddr in this image's read-only segment (checked by v2o below)
            print("string %#x %r" % (i, arg))
            cmd_refs(hex(i))
            found += 1
        i = d.find(needle, i + 1)
    if not found:
        print("not found as a whole string")


def cmd_slot(arg):
    v = int(arg, 16)
    rel, got = elf()["rel"], elf()["got"]
    if v in rel:
        t = text_at(rel[v])
        print("slot %#x -> %#x%s" % (v, rel[v], ' "%s"' % t if t else ""))
    elif v in got:
        print("slot %#x -> import %s" % (v, got[v]))
    else:
        print("no relocation at", arg)


def cmd_class(arg):
    """The C++ class whose vtable holds a slot: walk back to the vtable header (offset-to-top, typeinfo), and
    read the typeinfo's mangled name (_ZTS...). Prints the slot's index too, which is the virtual method number."""
    slot = int(arg, 16)
    rel = elf()["rel"]
    for back in range(0, 0x800, 8):
        hdr = slot - back - 8          # candidate typeinfo pointer, just before the first method
        ti = rel.get(hdr)
        if ti is None:
            continue
        name_ptr = rel.get(ti + 8)
        name = text_at(name_ptr, 200) if name_ptr else None
        if name and name[:1].isdigit():
            idx = back // 8
            fn = rel.get(slot)
            print("slot %#x = method %d (byte offset %#x) of class %s -> fn %s%s" %
                  (slot, idx, back, name, format(fn, "x") if fn else "?",
                   "  [" + label(format(fn, "x")) + "]" if fn and label(format(fn, "x")) else ""))
            return
    print("no vtable header found within 0x800 bytes before", arg)


def cmd_import(arg):
    stubs = [a for a, n in cache()["plt"].items() if n == arg]
    if not stubs:
        print("no PLT stub for", arg)
        return
    for s in stubs:
        print("stub", s)
        cmd_callers(s)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return
    {"fn": cmd_fn, "callers": cmd_callers, "refs": cmd_refs, "str": cmd_str, "find": cmd_find,
     "slot": cmd_slot, "import": cmd_import, "class": cmd_class}[sys.argv[1]](sys.argv[2])


if __name__ == "__main__":
    main()
