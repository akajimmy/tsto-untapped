"""add_event_dates.py DATE [--dry-run] -- give the local server every event date the game asks it for.

The DLC's *_dates.xml files leave most event dates as placeholders, __EVENT_GameConfig:Dates:NAME__, which the
server fills from its gameplayconfig list. The local server supplied 115 of 8,484; an event whose dates are missing
is treated as running, so every event the game ever had was on at once (Breakout Bounty convicts spawning without
end, Christmas blizzards over the snow). This adds each missing key to server\\config.json with DATE (for example
"2000-01-01 0:00", which makes them all long finished). Keys already in the config are left alone.

Reads the DLC from work\\assets; writes server\\config.json after copying it to config.json.bak-<stamp>-dates.
"""
import json
import os
import re
import shutil
import sys
import time
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.join(HERE, "work", "assets")
CONFIG = os.path.join(HERE, "server", "config.json")


def placeholder_keys():
    keys = set()
    for root, _dirs, files in os.walk(ASSETS, followlinks=True):
        for f in files:
            p = os.path.join(root, f)
            try:
                with open(p, "rb") as h:
                    if h.read(2) != b"PK":
                        continue
                z = zipfile.ZipFile(p)
            except Exception:
                continue
            for n in z.namelist():
                if n.endswith(".xml") and "dates" in n.lower():
                    for m in re.finditer(rb"__([A-Za-z0-9_]+_GameConfig:Dates:[A-Za-z0-9_]+)__", z.read(n)):
                        keys.add(m.group(1).decode())
    return keys


def main():
    date = sys.argv[1]
    dry = "--dry-run" in sys.argv
    cfg = json.load(open(CONFIG, encoding="utf-8"))
    have = {item[0] for item in cfg["gameplayconfig"]}
    missing = sorted(placeholder_keys() - have)
    print(f"{len(missing)} event dates missing; adding them as {date!r}")
    if dry:
        return
    backup = CONFIG + time.strftime(".bak-%Y%m%d-%H%M%S-dates")
    shutil.copyfile(CONFIG, backup)
    print(f"backup: {backup}")
    cfg["gameplayconfig"].extend([k, date] for k in missing)
    with open(CONFIG, "w", encoding="utf-8") as f:
        json.dump(cfg, f, indent=2)
    json.load(open(CONFIG, encoding="utf-8"))
    print("written and re-read OK")


if __name__ == "__main__":
    main()
