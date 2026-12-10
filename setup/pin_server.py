"""pin_server.py COMMIT -- writes server_files.json: the local server's files at COMMIT, from the server submodule's git,
with their SHA-256. install.py downloads that commit from GitHub and checks each file it keeps against this list; the
server's code itself is never part of this project (it has no licence; see server\\README.md).
"""
import hashlib
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SERVER = os.path.join(os.path.dirname(HERE), "server")
# What the server needs to run, and its README (which says whose it is). Docker files and tests are left out.
KEEP = ("tsto_server.py", "auth_manager.py", "tsto_admin.py", "config.json", "requirements.txt", "README.md", "proto/", "templates/")


def main():
    commit = subprocess.run(["git", "-C", SERVER, "rev-parse", sys.argv[1] + "^{commit}"], capture_output=True,
                            text=True, check=True).stdout.strip()
    names = subprocess.run(["git", "-C", SERVER, "ls-tree", "-r", "--name-only", commit], capture_output=True,
                           text=True, check=True).stdout.split()
    files = {}
    for n in names:
        if n in KEEP or any(k.endswith("/") and n.startswith(k) for k in KEEP):
            data = subprocess.run(["git", "-C", SERVER, "show", "%s:%s" % (commit, n)], capture_output=True,
                                  check=True).stdout
            files[n] = hashlib.sha256(data).hexdigest()
    out = {"repository": "sp00nznet/tsto-springfield", "commit": commit, "files": files}
    with open(os.path.join(HERE, "server_files.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(out, f, indent=1, sort_keys=True)
        f.write("\n")
    print("%s: %d files" % (commit, len(files)))


if __name__ == "__main__":
    main()
