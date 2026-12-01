"""uirelayout_show.py LOG MENU -- one menu's elements from two ARC_UI_DUMP dumps side by side: depth, class,
drawable, old position, new position and the shift, to see where in the tree a relayout moves things."""
import importlib.util
import os
import sys

# Loaded by path: putting tools\ on sys.path would let tools\re.py shadow Python's own re module.
_spec = importlib.util.spec_from_file_location(
    "uirelayout_check", os.path.join(os.path.dirname(os.path.abspath(__file__)), "uirelayout_check.py"))
_mod = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_mod)
parse = _mod.parse

NAMES = {0x1a51a80: "graphic", 0x1a51b78: "rect", 0x1a51d50: "slider", 0x1a51310: "text",
         0x1a518b0: "button", 0x1a51c48: "container"}


def main():
    dumps = parse(sys.argv[1])
    menu = int(sys.argv[2])
    a, b = dumps[0]["menus"][menu], dumps[1]["menus"][menu]
    for i, (e0, e1) in enumerate(zip(a, b)):
        cls = NAMES.get(e0["vt"], f"+{e0['vt']:#x}")
        print(f"#{i:<3} {'  ' * e0['depth']}{cls:<10} draw {e0['draw']}  {e0['x']:>5},{e0['y']:<5} -> "
              f"{e1['x']:>5},{e1['y']:<5}  shift {e1['x'] - e0['x']:>4},{e1['y'] - e0['y']:<4}")


if __name__ == "__main__":
    main()
