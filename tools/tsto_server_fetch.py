"""tsto_server_fetch.py -- the local server, with content it does not have fetched from EA when the game asks for it.

Run in the server's folder in place of tsto_server.py (play.ps1 and the test scripts do). The server is used as it is,
unchanged: this only adds a step before its own content route. When the game asks for a package that is not in the
server's content folder, the package is fetched from EA's content server (the same host, checks and file layout as
the setup's download, setup\\ea_content.py), saved there, and the server then sends it as it would any other.

Why (2026-12-15, a player's report from 1.0.1 beta): the setup installs the English packages only, and the game's own
Options menu can change the language. A German game asked for the German text and pictures, got "not found" three
times and stopped at its error popup. With this the other 16 languages arrive when they are first asked for (one
language is 16 packages, about 53 MB), and so does any other package a later index names that is not installed.

One try per request: the game repeats a failed download itself. A package EA's server does not have is not asked for
again for ten minutes. With no network the try fails at once and the game gets the same "not found" as before.
The file's name contains tsto_server so that the scripts that stop the server by its command line still find it.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
# Before any other import: this file's folder is taken OFF the module path, because the project's tools\re.py there
# would be taken for Python's own re (the first start failed inside http.client for that). The server imports its own
# files from its folder, the current one, so that one is put first.
sys.path[:] = [os.getcwd()] + [p for p in sys.path if os.path.abspath(p or os.getcwd()) != HERE]

import http.client  # noqa: E402
import importlib.util  # noqa: E402
import threading  # noqa: E402
import time  # noqa: E402


def load(name, *folders):
    """A module by its file, from the first folder that has it (not through the module path, see above)."""
    for folder in folders:
        path = os.path.join(folder, name + ".py")
        if os.path.isfile(path):
            spec = importlib.util.spec_from_file_location(name, path)
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            return module
    raise ImportError("%s.py is not in %s" % (name, " or ".join(folders)))


# ea_content.py is beside this file in an installed game and in setup\ in the project.
ea_content = load("ea_content", HERE, os.path.join(os.path.dirname(HERE), "setup"))
import tsto_server  # noqa: E402
from flask import request  # noqa: E402
from werkzeug.utils import secure_filename  # noqa: E402

NOT_THERE_SECONDS = 600


def say(text):
    print("[fetch] " + text, flush=True)


def add_fetch(server, content=None):
    """Adds the fetch step to a server object. content: the downloader (tests give their own)."""
    root = os.path.abspath(server.dlc_dir)
    content = content or ea_content.Content(root, log=say)
    guard = threading.Lock()
    locks, not_there = {}, {}

    def fetch_missing():
        if server.app.view_functions.get(request.endpoint) != server.dlc_download:
            return None
        args = request.view_args or {}
        directory = secure_filename(args.get("directory", ""))
        filename = secure_filename(args.get("filename", ""))
        if not directory or not filename.lower().endswith(".zip"):
            return None
        path = os.path.join(root, directory, filename)
        if os.path.isfile(path):
            return None
        rel = directory + "/" + filename
        with guard:
            if time.monotonic() < not_there.get(rel, 0):
                return None
            lock = locks.setdefault(rel, threading.Lock())
        with lock:  # two requests for one package: the second waits and finds the file
            if os.path.isfile(path):
                return None
            start = time.monotonic()
            conn = http.client.HTTPConnection(ea_content.HOST, timeout=20)
            try:
                got = content.fetch(conn, rel, path)
            except (ea_content.Gone, OSError, http.client.HTTPException) as e:
                say("%s: could not be fetched from EA (%s)" % (rel, e))
                return None
            finally:
                conn.close()
            if got:
                say("%s: fetched from EA, %d KB in %.1f s" % (rel, os.path.getsize(path) // 1024,
                                                             time.monotonic() - start))
            else:
                say("%s: EA's server does not have it" % rel)
                with guard:
                    not_there[rel] = time.monotonic() + NOT_THERE_SECONDS
        return None

    server.app.before_request(fetch_missing)
    return fetch_missing


def main():
    server = tsto_server.TheSimpsonsTappedOutLocalServer()
    add_fetch(server)
    say("content not in %s is fetched from %s when the game asks for it" % (os.path.abspath(server.dlc_dir),
                                                                           ea_content.HOST))
    server.run()


if __name__ == "__main__":
    main()
