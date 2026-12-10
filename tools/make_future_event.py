"""py -I tools\\make_future_event.py SRC_OVERLAY OUT_OVERLAY -- a made-up future event for the store's test (regression case
store-future, 2026-12-10).

Nick: "we need to make sure the port is prepared for these kinds of changes in the future. i don't want to have to patch
the port every time a new event starts". This takes a test overlay with a scripts package (only read), and writes a copy
whose store has what no event has had yet:
  * ten more categories, after Krustyland: names far too long for their row, a title with no text in the game, an icon
    that does not exist;
  * four currencies the port has never seen, two of them with pictures the game has, one with a picture that does not
    exist, all with prices on Krustyland's decorations (one of them above any amount the sort used to allow for).
Test overlays only (under testruns): generated from game data, never committed, never played.
"""
import os
import re
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.append(HERE)  # (last: tools\re.py must not stand in for the re module; run with py -I)
import mod_scripts  # noqa: E402

CATEGORIES = 10
# Titles: text ids the game has (a short and a long one), and one it does not have.
TITLES = ["UI_PS2026XmasStore_title", "UI_FutureEvent_TitleWithNoTextInTheGame", "UI_Krustyland"]
CURRENCIES = [("FutureShells", "ICO_GENR_KrustyTicket", 12, 7), ("FutureFeathers", "ICO_GENR_NoSuchPicture", 13, 25),
              ("FutureStones", "ICO_GENR_KrustyTicket", 14, 99999999), ("FutureGlass", "ICO_GENR_KrustyTicket", 15, 3)]


def main(src, out):
    src, out = os.path.abspath(src), os.path.abspath(out)
    main_dir = os.path.join(src, "dlc", "Main")
    packs = [p for p in os.listdir(main_dir) if p.startswith("gamescripts-")]
    assert len(packs) == 1, packs
    pack = os.path.join(main_dir, packs[0])
    changed = {}
    with zipfile.ZipFile(os.path.join(pack, "1")) as z:
        def text(name):
            return (changed[name] if name in changed else z.read(name)).decode("utf-8")

        # The categories: copies of Krustyland's, wherever a store file defines it.
        places = 0
        for name in z.namelist():
            if not name.endswith(".xml") or b'<Category name="Krustyland"' not in z.read(name):
                continue
            t = text(name)
            m = re.search(r'[ \t]*<Category name="Krustyland"[^>]*title=[^>]*[^/]>.*?</Category>\r?\n', t, re.S)
            if not m:
                continue
            extra = ""
            for i in range(CATEGORIES):
                c = m.group(0).replace('name="Krustyland"', 'name="FutureEvent%d"' % i, 1)
                c = re.sub(r'title="[^"]*"', 'title="%s"' % TITLES[i % len(TITLES)], c, count=1)
                if i == 4:
                    c = re.sub(r'icon="[^"]*"', 'icon="ICO_STOR_NoSuchIcon"', c, count=1)
                extra += c
            changed[name] = (t[:m.end()] + extra + t[m.end():]).encode("utf-8")
            places += 1
        assert places, "Krustyland's category not found"

        # The currencies: defined beside Krustyland's tickets, with ids from the rest of that package's range.
        name = "krustyland_spendables.xml"
        t = text(name)
        m = re.search(r"[ \t]*<SpendableCurrency [^>]*/>\r?\n", t)
        add = ""
        for cur, icon, num, _ in CURRENCIES:
            c = m.group(0).replace('name="Krustyland_Tickets"', 'name="%s"' % cur).replace('Type="11"', 'Type="%d"' % num)
            add += re.sub(r'Icons="[^"]*"', 'Icons="%s"' % icon, c)
        changed[name] = (t[:m.end()] + add + t[m.end():]).encode("utf-8")
        name = "spendablemasterlist.xml"
        t = text(name)
        tag = '<DataID id="11" name="Krustyland_Tickets" />'
        assert t.count(tag) == 1
        changed[name] = t.replace(tag, tag + "".join('<DataID id="%d" name="%s" />' % (num, cur)
                                                     for cur, _, num, _ in CURRENCIES)).encode("utf-8")
        # Their prices: every other ticket price in turn.
        name = "krustyland_decorations.xml"
        n = [0]

        def price(m):
            n[0] += 1
            if n[0] % 2:
                return m.group(0)
            cur, _, _, amount = CURRENCIES[n[0] // 2 % len(CURRENCIES)]
            return '<Cost %s="%d" />' % (cur, amount + n[0])
        changed[name] = re.sub(r'<Cost Krustyland_Tickets="\d+" />', price, text(name)).encode("utf-8")
    print("categories added in %d files, %d prices changed" % (places, n[0] // 2))
    mod_scripts.ASSETS = src
    mod_scripts.write_package(pack, out, changed, {})
    # the other packages of the overlay as they are
    for p in os.listdir(main_dir):
        if p == packs[0]:
            continue
        to = os.path.join(out, "dlc", "Main", p)
        os.makedirs(to, exist_ok=True)
        for f in os.listdir(os.path.join(main_dir, p)):
            with open(os.path.join(main_dir, p, f), "rb") as a, open(os.path.join(to, f), "wb") as b:
                b.write(a.read())


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
