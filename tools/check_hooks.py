"""check_hooks.py -- can every hook actually be reached? (static check, 2026-12-04; CODE-MAP "Version pin")

A hook (mods: Hook(0x...), host: HostOverride(..., 0x..., ...)) is an override in the dispatcher. The generated code
reaches a function in two ways:
  * through the dispatcher (a call through a pointer or vtable, or a direct call that tools\\direct_hooks.txt
    rerouted): the hook sees it;
  * a direct C call fn0_ADDR(c): the hook does NOT see it.
For each hooked address this prints how many of each there are, and flags:
  BYPASSED   direct calls remain and the address is not in direct_hooks.txt (the hook misses those calls)
  NOT LIFTED the address is not a function in the generated code (the hook can never run)
  UNUSED     a direct_hooks.txt entry with no rerouted call site, or with no hook in the source
Addresses listed in tools\\check_hooks_accepted.txt are reported as accepted (a hook that is only meant to see the
calls through pointers). Exit code: the number of flags that are not accepted.

    py tools\\check_hooks.py
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
AR = os.path.join(ROOT, "androidrecomp")
GEN = os.path.join(AR, "generated")


def read(path):
    return open(path, encoding="utf-8", errors="replace").read()


def listed(path):
    out = {}
    if os.path.exists(path):
        for line in read(path).splitlines():
            word, _, note = line.partition("#")
            if word.strip():
                out[int(word.strip(), 16)] = note.strip()
    return out


def main():
    hooks = {}  # address -> where it is hooked
    unread = []  # Hook calls whose address this script could not read (each counts as a flag)
    mods = os.path.join(AR, "mods")
    for name in sorted(os.listdir(mods)):
        if name.endswith(".cpp"):
            text = read(os.path.join(mods, name))
            # Hook(0x..., Fn); Hook(kName, Fn) with "kName = 0x..." in the file; and Hook(at, Fn) in a loop over a
            # brace list of addresses just before it.
            for m in re.finditer(r"(?<![\w:])Hook\(\s*(\w+)\s*,\s*(\w+)\s*\)", text):
                arg, where = m.group(1), "mods\\%s %s" % (name, m.group(2))
                found = []
                if arg.lower().startswith("0x"):
                    found = [arg]
                else:
                    c = re.search(r"\b%s\s*=\s*(0x[0-9a-fA-F]+)" % re.escape(arg), text)
                    if c:
                        found = [c.group(1)]
                    else:
                        lst = re.findall(r"\{([^{}]*)\}\s*\)\s*$", text[max(0, m.start() - 300):m.start()].rstrip())
                        if lst:
                            found = re.findall(r"0x[0-9a-fA-F]+", lst[-1])
                if not found:
                    print("could not read the address of Hook(%s, ...) in mods\\%s" % (arg, name))
                    unread.append(arg)
                for a in found:
                    hooks.setdefault(int(a, 16), where)
    for m in re.finditer(r"HostOverride\(\s*ctx\.image_base\s*,\s*(0x[0-9a-fA-F]+)\s*,\s*(\w+)",
                         read(os.path.join(AR, "tools", "arc_boot.cpp"))):
        hooks.setdefault(int(m.group(1), 16), "arc_boot.cpp %s" % m.group(2))
    direct = listed(os.path.join(AR, "tools", "direct_hooks.txt"))
    accepted = listed(os.path.join(HERE, "check_hooks_accepted.txt"))

    want = set(hooks) | set(direct)
    calls = dict.fromkeys(want, 0)     # direct C calls left
    routed = dict.fromkeys(want, 0)    # call sites that go through the dispatcher by address
    defined = set()
    by_dec = {str(a): a for a in want}
    call_re = re.compile(r"(void\s+)?fn0_([0-9a-f]+)\(c\)|\(Arm64Ctx\* c\)")
    def_re = re.compile(r"^void fn0_([0-9a-f]+)\(Arm64Ctx\* c\) \{", re.M)
    route_re = re.compile(r"arc_dispatch\(c, arc_image_bases\[0\] \+ UINT64_C\((\d+)\)\)")
    files = [f for f in sorted(os.listdir(GEN)) if f.startswith("lifted_") and f.endswith(".c")]
    for i, name in enumerate(files):
        text = read(os.path.join(GEN, name))
        for m in def_re.finditer(text):
            a = int(m.group(1), 16)
            if a in want:
                defined.add(a)
        for m in re.finditer(r"(?<![\w])fn0_([0-9a-f]+)\(c\)", text):
            a = int(m.group(1), 16)
            if a in want:
                calls[a] += 1
        for m in route_re.finditer(text):
            a = by_dec.get(m.group(1))
            if a is not None:
                routed[a] += 1
        print("\r  read %d of %d generated files" % (i + 1, len(files)), end="", file=sys.stderr, flush=True)
    print(file=sys.stderr)

    flags = len(unread)
    print("%-10s %7s %7s  %-6s %s" % ("address", "direct", "routed", "listed", "hook"))
    for a in sorted(want):
        notes = []
        if a in hooks and a not in defined:
            notes.append("NOT LIFTED")
        if a in hooks and calls[a] and a not in direct:
            notes.append("BYPASSED by %d direct call(s)" % calls[a])
        if a in direct and routed[a] == 0:
            notes.append("UNUSED: no rerouted call site")
        if a in direct and a not in hooks:
            notes.append("UNUSED: listed in direct_hooks.txt, no hook in the source")
        ok = ""
        if notes:
            if a in accepted:
                ok = "  (accepted: %s)" % accepted[a]
            else:
                flags += 1
        print("%-10s %7d %7d  %-6s %s%s%s" % ("0x%x" % a, calls[a], routed[a], "yes" if a in direct else "",
                                              hooks.get(a, "-"), "".join("  ** " + n for n in notes), ok))
    print("%d hooks, %d direct-hook entries, %d flagged" % (len(hooks), len(direct), flags))
    return flags


if __name__ == "__main__":
    sys.exit(main())
