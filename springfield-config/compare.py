"""compare.py -- decode springfield-config\\gameplayconfig.bin (Project Springfield's /mh/gameplayconfig reply,
fetched once 2026-11-30) and compare it with the local server's gameplayconfig list. Writes gameplayconfig.json."""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "server"))
from proto import GameplayConfigData_pb2 as G  # noqa: E402

m = G.GameplayConfigResponse()
m.ParseFromString(open(os.path.join(HERE, "gameplayconfig.bin"), "rb").read())
spring = [[i.name, i.value] for i in m.item]
json.dump(spring, open(os.path.join(HERE, "gameplayconfig.json"), "w"), indent=1)
print(f"Springfield: {len(spring)} items")

local = json.load(open(os.path.join(HERE, "..", "server", "config.json.bak-20261130-104659-dates"),
                       encoding="utf-8"))["gameplayconfig"]
lv = {k: v for k, v in local}
sv = {k: v for k, v in spring}
only_s = [k for k in sv if k not in lv]
only_l = [k for k in lv if k not in sv]
diff = [k for k in sv if k in lv and sv[k] != lv[k]]
print(f"local (before the date fill): {len(lv)} items; only Springfield {len(only_s)}, only local {len(only_l)}, "
      f"different {len(diff)}")
for title, keys in (("only Springfield", only_s), ("different", diff), ("only local", only_l)):
    print(f"== {title}")
    for k in keys[:60]:
        print(f"  {k} = {sv.get(k)!r}" + (f"  (local {lv.get(k)!r})" if k in lv else ""))
