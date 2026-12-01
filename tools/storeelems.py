"""storeelems.py LOG -- put names on a run's [storeelems] lines (test action storeelems, arc_boot).

Names are the store's main-page objects from StoreMenusNameList.txt (menuoffsets package, "Objects: 146"), in index
order; the element for index i is at [store menu +0x1f8] + 8 x i.
"""
import glob
import os
import re
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def names():
    pkg = glob.glob(os.path.join(ROOT, "work", "assets", "dlc", "*", "menuoffsets-*", "1"))
    for p in sorted(pkg, reverse=True):
        z = zipfile.ZipFile(p)
        if "storemenusnamelist.txt" in z.namelist():
            out = {}
            lines = z.read("storemenusnamelist.txt").decode("latin-1").splitlines()
            for l in lines[2:]:
                if not l.strip():
                    break
                m = re.match(r"(\d+), (\w+)", l)
                if m:
                    out[int(m.group(1))] = m.group(2)
            return out
    return {}


def main():
    n = names()
    for line in open(sys.argv[1], encoding="utf-8", errors="replace"):
        m = re.match(r"\[storeelems\]\s+(\d+) (.*)", line)
        if m:
            print(f"{int(m.group(1)):3d} {n.get(int(m.group(1)), '?'):34s} {m.group(2)}")


if __name__ == "__main__":
    main()
