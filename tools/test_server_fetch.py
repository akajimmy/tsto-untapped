"""test_server_fetch.py -- checks tools\\tsto_server_fetch.py without the network and without starting a server.

Run in the server's folder with the server's Python:
    cd server
    ..\\.venv-server\\Scripts\\python.exe -I ..\\tools\\test_server_fetch.py
The server object is made as usual (it reads its config), its content folder is pointed at an empty temporary folder,
and a stand-in takes the place of the download from EA. Requests go through the web framework's test client.
Exit code 0 = all passed.
"""
import importlib.util
import os
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("tsto_server_fetch", os.path.join(HERE, "tsto_server_fetch.py"))
fetcher = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fetcher)


class StandIn:
    """Has what EA 'has'; counts the downloads asked of it."""

    def __init__(self, root, has, broken=()):
        self.root, self.has, self.broken, self.asked = root, set(has), set(broken), []

    def fetch(self, conn, rel, path):
        self.asked.append(rel)
        if rel in self.broken:
            raise OSError("damaged on the way")
        if rel not in self.has:
            return False
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with zipfile.ZipFile(path, "w") as z:
            z.writestr("0", "from the stand-in: " + rel)
        return True


def main():
    failed = []

    def check(what, ok, detail=""):
        print("%s  %s%s" % ("ok  " if ok else "FAIL", what, ("  (" + detail + ")") if detail and not ok else ""))
        if not ok:
            failed.append(what)

    with tempfile.TemporaryDirectory() as root:
        server = fetcher.tsto_server.TheSimpsonsTappedOutLocalServer()
        server.dlc_dir = root
        os.makedirs(os.path.join(root, "Main"))
        with zipfile.ZipFile(os.path.join(root, "Main", "there.zip"), "w") as z:
            z.writestr("0", "installed")
        ea = StandIn(root, has={"Main/textpools-de-r1-AAAA.zip", "Group_1/pic-de-ipad3-r2-BBBB.zip"},
                     broken={"Main/damaged.zip"})
        fetcher.add_fetch(server, ea)
        client = server.app.test_client()

        r = client.get("/gameassets/Main/there.zip")
        check("an installed package is sent, nothing is asked of EA", r.status_code == 200 and not ea.asked,
              "%d, asked %r" % (r.status_code, ea.asked))
        r.close()

        r = client.get("/gameassets/Main/textpools-de-r1-AAAA.zip")
        check("a missing package is fetched and sent", r.status_code == 200 and b"PK" == r.data[:2]
              and os.path.isfile(os.path.join(root, "Main", "textpools-de-r1-AAAA.zip")), str(r.status_code))
        r.close()
        n = len(ea.asked)
        r = client.get("/gameassets/Main/textpools-de-r1-AAAA.zip")
        check("the second request for it is served from the folder", r.status_code == 200 and len(ea.asked) == n)
        r.close()

        r = client.get("/netstorage/gameasset/direct/simpsons/Group_1/pic-de-ipad3-r2-BBBB.zip")
        check("the other spelling of the content address works too", r.status_code == 200, str(r.status_code))
        r.close()

        n = len(ea.asked)
        r1 = client.get("/gameassets/Main/nowhere.zip")
        r2 = client.get("/gameassets/Main/nowhere.zip")
        check("a package EA does not have gives not found, and is asked for once",
              r1.status_code == 404 and r2.status_code == 404 and len(ea.asked) == n + 1,
              "%d %d, asked %d" % (r1.status_code, r2.status_code, len(ea.asked) - n))

        n = len(ea.asked)
        r1 = client.get("/gameassets/Main/damaged.zip")
        r2 = client.get("/gameassets/Main/damaged.zip")
        check("a failed download gives not found and is tried again at the next request",
              r1.status_code == 404 and r2.status_code == 404 and len(ea.asked) == n + 2,
              "%d %d, asked %d" % (r1.status_code, r2.status_code, len(ea.asked) - n))

        n = len(ea.asked)
        r = client.get("/gameassets/Main/notes.txt")
        check("a name that is not a package is never asked of EA", r.status_code == 404 and len(ea.asked) == n)
        r = client.get("/probe")
        check("other routes are untouched", r.status_code == 200 and len(ea.asked) == n, str(r.status_code))
        r = client.get("/gameassets/Main/..%2F..%2Fconfig.zip")
        inside = all(os.path.abspath(os.path.join(root, *a.split("/"))).startswith(os.path.abspath(root))
                     for a in ea.asked)
        check("no request reaches outside the content folder", inside, repr(ea.asked[-1:]))

    print("%d failed" % len(failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
