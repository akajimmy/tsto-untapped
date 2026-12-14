"""patch_dlc_host.py [--undo] -- point the DLC content host compiled into work\\lib\\arm64-v8a\\libscorpio.so at the
local server (plain HTTP), same length. Our APK (the Project Springfield 4.70.5 build) carries
https://cdn.projectspringfield.com:<zero-padded 443>/static/ ; the port redirects every connection to the local
server but does not terminate TLS, so the DLC index download failed ("Error Giveup", Cannot Connect screen).
The lifted code reads this string from the mapped library at run time: no re-lift or rebuild needed.
A copy of the unpatched file is kept beside it as libscorpio.so.orig (checked before writing)."""
# This folder has its own re.py (the reverse-engineering helper). Started as a script, Python would put this
# folder first on its search path and that file would hide the standard re module, so the folder is taken off.
import os as _os, sys as _sys
_sys.path[:] = [p for p in _sys.path if _os.path.abspath(p or '.') != _os.path.dirname(_os.path.abspath(__file__))]
import hashlib, os, shutil, sys

LIB = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'work', 'lib', 'arm64-v8a', 'libscorpio.so')
ORIG_SHA = '162772cd6ec9d6e9ac1bc55995c357888d918d21e80541b0ecde470b4132cf64'
OLD = b'https://cdn.projectspringfield.com:' + b'0' * 43 + b'443/static/'
HEAD, TAIL = b'http://127.0.0.1:', b'9000/gameassets/'
NEW = HEAD + b'0' * (len(OLD) - len(HEAD) - len(TAIL)) + TAIL
assert len(NEW) == len(OLD) == 89, (len(NEW), len(OLD))

backup = LIB + '.orig'
if '--undo' in sys.argv:
    shutil.copyfile(backup, LIB)
    print('restored from', backup)
    sys.exit()
data = bytearray(open(LIB, 'rb').read())
if not os.path.exists(backup):
    assert hashlib.sha256(data).hexdigest() == ORIG_SHA, 'library is not the original; not making a backup of it'
    shutil.copyfile(LIB, backup)
assert hashlib.sha256(open(backup, 'rb').read()).hexdigest() == ORIG_SHA, 'backup is not the original'
if NEW in data:
    print('already patched')
    sys.exit()
assert data.count(OLD) == 1, 'expected exactly one content-host string'
i = data.find(OLD)
assert data[i + len(OLD)] == 0
data[i:i + len(OLD)] = NEW
open(LIB, 'wb').write(data)
print(f'patched at {i:#x}: {OLD.decode()} -> {NEW.decode()}')
