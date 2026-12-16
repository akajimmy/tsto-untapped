"""apply_direct_hooks.py -- make the direct calls listed in tools\\direct_hooks.txt overridable in the already
generated C (androidrecomp\\generated\\lifted_*.c), without re-lifting.

Rewrites every call "fn0_ADDR(c)" that is not the function's own definition into
"arc_dispatch(c, arc_image_bases[0] + UINT64_C(<decimal ADDR>))" -- exactly what tools\\lifter.py now emits for a
listed address (Lifter.call_expr), so a later full re-lift gives the same text. Idempotent. Prints what changed.
Only the files it touches are rebuilt by _build_opt.cmd.
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
GEN = os.path.join(os.path.dirname(HERE), "generated")
sys.path.insert(0, HERE)

# a call, not the definition "void fn0_ADDR(Arm64Ctx* c)" nor a prototype
CALL = re.compile(r"\bfn0_([0-9a-f]+)\(c\)")


def load_hooks():
    hooks = set()
    for line in open(os.path.join(HERE, "direct_hooks.txt"), encoding="utf-8"):
        word = line.split("#", 1)[0].strip()
        if word:
            hooks.add(int(word, 16))
    return hooks


def main():
    hooks = load_hooks()
    total = 0
    for name in sorted(os.listdir(GEN)):
        if not (name.startswith("lifted_") and name.endswith(".c")):
            continue
        path = os.path.join(GEN, name)
        text = open(path, encoding="utf-8", newline="").read()  # keep the file's own line endings
        counts = {}

        def sub(m):
            a = int(m.group(1), 16)
            if a not in hooks:
                return m.group(0)
            counts[a] = counts.get(a, 0) + 1
            return "arc_dispatch(c, arc_image_bases[0] + UINT64_C(%d))" % a

        # one pass for every hook (2026-12-16: one pass per hook took over ten minutes)
        new = CALL.sub(sub, text)
        for a, n in counts.items():
            print(f"{name}: {n} call(s) to {a:#x} made overridable", flush=True)
            total += n
        if new != text:
            with open(path, "w", encoding="utf-8", newline="") as f:
                f.write(new)
    print(f"{total} call site(s) changed")


if __name__ == "__main__":
    main()
