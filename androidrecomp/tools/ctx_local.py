"""ctx_local.py SRC DST [--no-flags] [--no-own] -- faster C from the lifted C (2026-12-17).

The lifter keeps every guest register in the Arm64Ctx the functions share. Two things then cost time in every function:
the compiler must assume that a store to the game's memory may change a register, so nothing stays in a host register;
and each compare works out all four flags, though nearly always one branch right after it is all that reads them.

This writes SRC's files to DST with
  - the context parameter marked as the function's own (ARC_OWN, restrict): no other pointer used in the function
    reaches it. True of lifted code: guest addresses never name the context. Functions with a setjmp are left alone.
  - the flags in a local copy (arc_fl_), so a flag nobody reads is not worked out. The ABI says flags do not survive a
    call or a return; a function that still reads flags it was given is found here, and it and everything that calls it
    keep the shared ones.
  - exclusive loads and stores (ldaxr, stlxr: every reference count) in place instead of through a call.
  - a compiler barrier where the guest orders its memory (ldar, stlr, dmb). The lifter emits a plain load or store, or
    nothing, for those; that was safe while the compiler could move hardly anything.
Run on the folder that has the direct hooks in it (apply_direct_hooks.py); scripts\\_build_opt.cmd and the setup do.
"""
import os
import re
import sys

FN = re.compile(r"^void (fn\d+_[0-9a-f]+)\(Arm64Ctx\* (?:ARC_OWN )?c\) \{$")
SETTERS = ("arc_add64(c,", "arc_add32(c,", "arc_sub64(c,", "arc_sub32(c,", "arc_flags_logical32(c,",
           "arc_flags_logical64(c,", "arc_fcmp(c,")
READ = re.compile(r"ARC_COND\(c,|\(c\)->[nzcv]f(?!\s*=[^=])|[^(]\bc->[nzcv]f(?!\s*=[^=])")
WRITE = re.compile(r"\(c\)->[nzcv]f\s*=[^=]")
GOTO = re.compile(r"\bgoto (L_[0-9a-f]+);")
LABEL = re.compile(r"^(L_[0-9a-f]+):;")
CALL = re.compile(r"\b(fn\d+_[0-9a-f]+)\(c\)")


def reads_given_flags(lines):
    """True if some path from the entry reads a flag before any is set."""
    at = {}
    for i, l in enumerate(lines):
        m = LABEL.match(l)
        if m:
            at[m.group(1)] = i
    seen, todo = set(), [0]
    while todo:
        i = todo.pop()
        while i < len(lines) and i not in seen:
            seen.add(i)
            l = lines[i]
            if "/*" in l:
                l = re.sub(r"/\*.*?\*/", "", l)
            if READ.search(l):
                return True
            if WRITE.search(l) or any(s in l for s in SETTERS):
                break
            g = GOTO.findall(l)
            for x in g:
                if x in at:
                    todo.append(at[x])
            s = l.strip()
            if s.startswith("goto ") or s == "return;":
                break
            i += 1
    return False


ORDER = re.compile(r"^  /\* [0-9a-f]+: (ldar|ldapr|stlr|dmb|dsb|clrex)")
INSN = re.compile(r"^  /\* [0-9a-f]+: |^L_[0-9a-f]+:;")


def with_barriers(lines):
    out, due = [], False
    for l in lines:
        if due and INSN.match(l):
            out.append("  ARC_BARRIER();")
            due = False
        m = ORDER.match(l)
        if m and m.group(1).startswith("ld"):
            due = True
        elif m:
            out.append("  ARC_BARRIER();")
        out.append(l)
    if due:
        out.append("  ARC_BARRIER();")
    return out


def with_waits(lines):
    """A barrier in each loop that only reads memory again at an address that stays the same: it waits for another
    thread (0xfe629c waits for a state number), and without one the compiler may read once and never leave it."""
    at, put_at = {}, set()
    for i, l in enumerate(lines):
        m = LABEL.match(l)
        if m:
            at[m.group(1)] = i
            continue
        for g in GOTO.findall(l):
            if g not in at or i - at[g] > 80:
                continue
            body = [x.strip() for x in lines[at[g]:i + 1] if not x.lstrip().startswith("/*")]
            if any(x == "return;" or x.startswith("goto ") for x in body[:-1]):
                continue
            t = "\n".join(body)
            if CALL.search(t) or re.search(r"arc_dispatch|arc_st|ARC_BARRIER|arc_load_ex|arc_trap", t):
                continue
            written = set(re.findall(r"ARC_[XW]_W\(c, (\d+),", t))
            if any(m.group(1) in written for m in re.finditer(r"ARC_[XW]_W\(c, (\d+), (?!arc_ld)", t)):
                continue  # it counts, or walks a list
            loads = re.findall(r"arc_ld\d+\(([^;]*)\)", t)
            if loads and not any(set(re.findall(r"ARC_[XW]_R\(c, (\d+)\)", x)) & written for x in loads):
                put_at.add(i)
    if not put_at:
        return lines
    return [x for i, l in enumerate(lines) for x in (("  ARC_BARRIER();", l) if i in put_at else (l,))]


def functions(text):
    """(start, end, name, lines) of each function body, the lines between the braces."""
    lines = text.split("\n")
    i = 0
    while i < len(lines):
        m = FN.match(lines[i])
        if m:
            j = i + 1
            while lines[j] != "}":
                j += 1
            yield i, j, m.group(1), lines
            i = j
        i += 1


def put(path, data):
    """Written only when it differs, so a build compiles only what changed."""
    try:
        with open(path, "rb") as f:
            if f.read() == data:
                return
    except OSError:
        pass
    with open(path, "wb") as f:
        f.write(data)


def main():
    src, dst = sys.argv[1], sys.argv[2]
    flags, own = "--no-flags" not in sys.argv, "--no-own" not in sys.argv
    if os.path.abspath(src) == os.path.abspath(dst):
        sys.exit("SRC and DST must differ")
    os.makedirs(dst, exist_ok=True)
    names = sorted(n for n in os.listdir(src) if os.path.isfile(os.path.join(src, n)))
    lifted = [n for n in names if re.fullmatch(r"lifted_\d+\.c", n)]
    given, callers, total, with_jump = set(), {}, 0, 0
    for n in lifted:
        text = open(os.path.join(src, n), encoding="utf-8", newline="").read().replace("\r\n", "\n")
        for i, j, name, lines in functions(text):
            total += 1
            body = lines[i + 1:j]
            if reads_given_flags(body):
                given.add(name)
            for x in set(CALL.findall("\n".join(body))):
                callers.setdefault(x, set()).add(name)
    shared = set(given)
    for g in given:
        shared |= callers.get(g, set())
    print(f"{total} functions; {len(given)} read flags they were given, {len(shared)} with their callers keep shared flags")
    print("  " + " ".join(sorted(given)[:40]))
    changed = atomics = 0
    for n in names:
        if n not in lifted:
            put(os.path.join(dst, n), open(os.path.join(src, n), "rb").read())
            continue
        text = open(os.path.join(src, n), encoding="utf-8", newline="").read()
        crlf = "\r\n" in text
        text = text.replace("\r\n", "\n")
        out, last = [], 0
        for i, j, name, lines in functions(text):
            out += lines[last:i]
            body = "\n".join(with_waits(with_barriers(lines[i + 1:j])))
            head = lines[i]
            if "setjmp(" in body:
                with_jump += 1
            else:
                if own:
                    head = f"void {name}(Arm64Ctx* ARC_OWN c) {{"
                if flags and name not in shared and (READ.search(body) or any(s in body for s in SETTERS)):
                    for s in SETTERS:
                        body = body.replace(s, s.replace("(c,", "(&arc_fl_,"))
                    body = body.replace("ARC_COND(c,", "ARC_COND(&arc_fl_,")
                    body = re.sub(r"\(c\)->([nzcv]f)\b", r"(&arc_fl_)->\1", body)
                    head += "\n  ARC_LOCAL_FLAGS(c);"
                    changed += 1
            lx, sx = body.count("arc_load_exclusive(c,"), body.count("arc_store_exclusive(c,")
            if sx and not lx:
                sys.exit(f"{name}: an exclusive store with no load in the same function")
            if lx and sx:
                body = body.replace("arc_load_exclusive(c,", "arc_ldx(&arc_rs_,")
                body = body.replace("arc_store_exclusive(c,", "arc_stx(&arc_rs_,")
                head += "\n  ARC_LOCAL_RESERVED();"
                atomics += 1
            out += [head, body, "}"]
            last = j + 1
        out += lines[last:]
        text = "\n".join(out)
        put(os.path.join(dst, n), (text.replace("\n", "\r\n") if crlf else text).encode("utf-8"))
    print(f"{changed} functions with flags of their own; {atomics} with atomics in place; "
          f"{with_jump} with a setjmp left alone")


if __name__ == "__main__":
    main()
