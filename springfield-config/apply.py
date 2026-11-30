"""apply.py -- make the local server's gameplayconfig exactly Project Springfield's (springfield-config\\
gameplayconfig.json, fetched once 2026-11-30). Copies server\\config.json to config.json.bak-<stamp>-presf first
and checks the copy; every other part of config.json is left as it is."""
import filecmp
import json
import os
import shutil
import time

HERE = os.path.dirname(os.path.abspath(__file__))
CONFIG = os.path.join(HERE, "..", "server", "config.json")
backup = CONFIG + time.strftime(".bak-%Y%m%d-%H%M%S-presf")
shutil.copyfile(CONFIG, backup)
assert filecmp.cmp(CONFIG, backup, shallow=False), "backup differs"
print(f"backup: {backup}")
cfg = json.load(open(CONFIG, encoding="utf-8"))
before = len(cfg["gameplayconfig"])
cfg["gameplayconfig"] = json.load(open(os.path.join(HERE, "gameplayconfig.json"), encoding="utf-8"))
with open(CONFIG, "w", encoding="utf-8") as f:
    json.dump(cfg, f, indent=2)
json.load(open(CONFIG, encoding="utf-8"))
print(f"gameplayconfig: {before} -> {len(cfg['gameplayconfig'])} items (Springfield's)")
