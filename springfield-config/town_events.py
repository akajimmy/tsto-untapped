"""town_events.py [TOWN [PRISTINE]] -- what the event systems did to a town save: character counts by type (EscapedConvict is
248003), and the quests from a few events with their states, against a pristine copy. Read-only."""
import os
import sys
from collections import Counter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "server"))
from proto import LandData_pb2  # noqa: E402

TOWN = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "server", "towns", "nicktown")
PRISTINE = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "_town-from-mumu-20261130", "nicktown")


def load(path):
    m = LandData_pb2.LandMessage()
    d = open(path, "rb").read()
    try:
        m.ParseFromString(d)
    except Exception:
        m.ParseFromString(d[12:])
    return m


a, b = load(PRISTINE), load(TOWN)
ca, cb = Counter(c.character for c in a.characterData), Counter(c.character for c in b.characterData)
print(f"characters {len(a.characterData)} -> {len(b.characterData)}; convicts (248003) {ca[248003]} -> {cb[248003]}")
qa = {q.questID: (q.questState, q.timesCompleted) for q in a.questData}
qb = {q.questID: (q.questState, q.timesCompleted) for q in b.questData}
new = sorted(set(qb) - set(qa))
gone = sorted(set(qa) - set(qb))
changed = sorted(k for k in qa if k in qb and qa[k] != qb[k])
print(f"quests {len(qa)} -> {len(qb)}; new {new[:40]}; gone {gone[:40]}; changed {changed[:40]}")
