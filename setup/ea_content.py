"""ea_content.py OUT [--from DIR] [--list] -- the game's content for the offline version, from EA's own content server.

    OUT\\dlc\\DLCIndex.zip and the 4.69 indexes    what the game asks for first
    OUT\\GROUP\\FILE.zip                           the packages, as the server has them (the local server serves OUT)

English (and language-free) packages at the port's picture size (ipad3 menus, 100 art) with its sound: about 1,250 files,
3.4 GB. Every file is checked against the MD5 EA's server gives and opened as a zip; good files already there are kept,
so a stopped run goes on where it was. --from DIR takes good files from another such folder first (linked when it is
on the same drive), for tests and reinstalls.

EA's content is never part of this project or its setup; this fetches it on the player's PC, from EA.
"""
import argparse
import base64
import hashlib
import http.client
import os
import queue
import re
import shutil
import sys
import threading
import time
import zipfile

HOST = "oct2018-4-35-0-uam5h44a.tstodlc.eamobile.com"
BASE = "/netstorage/gameasset/direct/simpsons/"
TIERS = ("all", "ipad3", "100", "wav", "mp3")
VERSION = (4, 69, 5)
WORKERS = 4
LIMIT = 5_000_000_000  # far above the 3.4 GB of 2026-12-09; more means the index changed and a person should look


class Gone(Exception):
    """EA's server does not answer or no longer has the content."""


def good_zip(path):
    try:
        with zipfile.ZipFile(path) as z:
            return z.testzip() is None
    except (zipfile.BadZipFile, OSError, zipfile.LargeZipFile, NotImplementedError):
        return False


def version(text):
    return tuple(int(x) for x in re.findall(r"\d+", text)[:3])


class Content:
    def __init__(self, out, source=None, log=print, progress=lambda part: None):
        self.out, self.source, self.log, self.progress = out, source, log, progress
        self.lock = threading.Lock()
        self.bytes = 0

    def local(self, rel, root=None):
        parts = rel.split("/")
        if any(p in ("", ".", "..") or re.search(r'[:\\<>|?*"]', p) for p in parts):
            raise Gone("a name in EA's index is not allowed: %r" % rel)
        return os.path.join(root or self.out, *parts)

    def fetch(self, conn, rel, path):
        """Saves one file; False when the server does not have it."""
        conn.request("GET", BASE + rel, headers={"User-Agent": "Mozilla/5.0"})
        r = conn.getresponse()
        if r.status != 200:
            r.read()
            if r.status in (403, 404, 410):
                return False
            raise OSError("status %d" % r.status)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        h, n = hashlib.md5(), 0
        with open(path + ".part", "wb") as f:
            while True:
                b = r.read(1 << 18)
                if not b:
                    break
                f.write(b)
                h.update(b)
                n += len(b)
                with self.lock:
                    self.bytes += len(b)
        want = r.getheader("Content-MD5")
        if n != int(r.getheader("Content-Length", n)) or (want and base64.b64decode(want) != h.digest()):
            raise OSError("damaged on the way (%d bytes)" % n)
        if not good_zip(path + ".part"):
            raise OSError("not a sound zip")
        for _ in range(60):
            try:
                os.replace(path + ".part", path)
                return True
            except PermissionError:
                time.sleep(0.5)
        raise OSError("could not be renamed")

    def take(self, rel, path):
        """A good copy from --from, linked or copied; True when there was one."""
        if not self.source:
            return False
        there = self.local(rel, self.source)
        if not (os.path.isfile(there) and good_zip(there)):
            return False
        os.makedirs(os.path.dirname(path), exist_ok=True)
        try:
            os.link(there, path + ".part")
        except OSError:
            shutil.copyfile(there, path + ".part")
        os.replace(path + ".part", path)
        return True

    def get(self, conn, rel):
        path = self.local(rel)
        if os.path.isfile(path) and good_zip(path):
            return True
        if self.take(rel, path):
            return True
        for attempt in range(4):
            try:
                return self.fetch(conn, rel, path)
            except (OSError, http.client.HTTPException) as e:
                self.log("%s: attempt %d: %s" % (rel, attempt + 1, e))
                conn.close()
                time.sleep(2 * attempt + 1)
        return None

    def packages(self, conn):
        """{package: size in bytes} for this game version, from EA's indexes."""
        top = "dlc/DLCIndex.zip"
        if not self.get(conn, top):
            raise Gone("EA's content server does not have the game's content index any more")
        with zipfile.ZipFile(self.local(top)) as z:
            text = z.read(z.namelist()[0]).decode("utf-8", "replace")
        names = re.findall(r'(dlc:DLCIndex[^"<]*\.zip)', text) or re.findall(r'(DLCIndex[^"<]*\.zip)', text)
        wanted = [n for n in names if "v4_69" in n]
        if not wanted:
            raise Gone("EA's content index no longer lists this game version")
        packs = {}
        for name in wanted:
            rel = name.replace(":", "/")
            rel = rel if rel.startswith("dlc/") else "dlc/" + rel
            if not self.get(conn, rel):
                raise Gone("EA's content server does not have %s any more" % rel)
            with zipfile.ZipFile(self.local(rel)) as z:
                x = z.read(z.namelist()[0]).decode("utf-8", "replace")
            for attrs, body in re.findall(r"<Package ([^>]*)>(.*?)</Package>", x, re.S):
                a = dict(re.findall(r'(\w+)="([^"]*)"', attrs))
                lang = re.search(r'<Language val="([^"]*)"', body)
                lang = lang.group(1) if lang else "all"
                file = re.search(r'<FileName val="([^"]*)"', body).group(1).replace(":", "/")
                size = int(re.search(r'<FileSize val="(\d+)"', body).group(1))
                if (a.get("platform") in ("all", "android") and a.get("tier") in TIERS and lang in ("en", "all", "")
                        and version(a.get("minVersion", "0")) <= VERSION):
                    packs[file] = size * 1024
        return packs

    def all(self):
        """Fetches everything; raises Gone, or OSError when some files could not be fetched."""
        try:
            conn = http.client.HTTPConnection(HOST, timeout=60)
            packs = self.packages(conn)
        except (OSError, http.client.HTTPException) as e:
            raise Gone("EA's content server could not be reached (%s)" % e)
        total = sum(packs.values())
        self.log("EA's index: %d packages, about %.2f GB" % (len(packs), total / 1e9))
        if total > LIMIT:
            raise Gone("EA's content index has changed (%.1f GB); this setup does not know it" % (total / 1e9))
        work = queue.Queue()
        for p in sorted(packs, key=lambda p: -packs[p]):
            work.put(p)
        done, missing, failed = [0], [], []

        def run():
            c = http.client.HTTPConnection(HOST, timeout=60)
            while True:
                try:
                    rel = work.get_nowait()
                except queue.Empty:
                    return
                got = self.get(c, rel)
                with self.lock:
                    if got:
                        done[0] += packs[rel]
                    elif got is False:
                        missing.append(rel)
                    else:
                        failed.append(rel)
        threads = [threading.Thread(target=run, daemon=True) for _ in range(WORKERS)]
        for t in threads:
            t.start()
        start, last = time.monotonic(), 0
        while any(t.is_alive() for t in threads):
            time.sleep(0.5)
            self.progress(done[0] / (total or 1))
            if time.monotonic() - last > 30:
                last = time.monotonic()
                self.log("content: %.2f of %.2f GB there, %.1f MB/s downloading" % (
                    done[0] / 1e9, total / 1e9, self.bytes / 1e6 / max(1, last - start)))
        for rel in missing:
            self.log("not on EA's server: " + rel)
        for rel in failed:
            self.log("could not be fetched: " + rel)
        if failed:
            raise OSError("%d of %d files could not be fetched" % (len(failed), len(packs)))
        if len(missing) > len(packs) // 20:
            raise Gone("EA's content server no longer has %d of the %d files" % (len(missing), len(packs)))
        self.log("content complete: %d files, %d not on the server" % (len(packs) - len(missing), len(missing)))
        return len(packs) - len(missing)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--from", dest="source")
    ap.add_argument("--list", action="store_true", help="only read the indexes and say what would be fetched")
    a = ap.parse_args()
    c = Content(os.path.abspath(a.out), a.source)
    try:
        if a.list:
            packs = c.packages(http.client.HTTPConnection(HOST, timeout=60))
            print("%d packages, %.2f GB" % (len(packs), sum(packs.values()) / 1e9))
            return 0
        c.all()
        return 0
    except (Gone, OSError) as e:
        print("PROBLEM: %s" % e, flush=True)
        return 1


if __name__ == "__main__":
    sys.exit(main())
