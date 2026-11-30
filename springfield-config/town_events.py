"""town_events.py [TOWN] -- what the event systems did to a town save: character counts by type (EscapedConvict is
248003), and the quests from a few events with their states, against the pristine MuMu copy. Read-only."""
import sys
from collections import Counter

sys.path.insert(0, r"D:\GAMES\_MODDING\tstorecomp\server")
from proto import LandData_pb2  # noqa: E402

PRISTINE = r"D:\GAMES\_MODDING\tstorecomp\_town-from-mumu-20261130\nicktown"
TOWN = sys.argv[1] if len(sys.argv) > 1 else r"D:\GAMES\_MODDING\tstorecomp\server\towns\nicktown"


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
