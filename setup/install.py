"""install.py APK DEST -- builds the game from the player's own APK into the folder DEST.

    DEST\\Tapped Out.exe, Tapped Out Settings.exe, README.txt    what the player uses
    DEST\\app\\                                                  the game, its settings, the town's state and the logs
    DEST\\build\\                                                tools, converted code and compiled parts (about 1.5 GB);
                                                               only needed to build again faster
    DEST\\build\\setup.log                                       everything this script and its tools said
    DEST\\build\\progress.txt                                    "STEP STEPS PERCENT TEXT", for the setup window

It can be run again at any time, after a stop or for an update: finished steps are skipped, and the player's own files
(settings.ini, the login, the town, the downloaded content) are never touched. Nothing is written outside DEST, except
shortcuts where --shortcuts says so.

The tools come from the addresses in TOOLS, each file checked against the checksum written here. --downloads names a
folder that may already hold them; --offline refuses to download anything.

Two versions (--server):
    springfield  Project Springfield's APK (4.70.5) and their online server. The 4 GB of game content is not fetched
                 here: the game downloads it from them at its first start.
    local        EA's own APK (4.69.5) and a server on this PC, fully offline. The server is sp00nznet's tsto-springfield
                 at the commit in server_files.json, downloaded from GitHub and checked file by file (it has no licence,
                 so it is never part of this project). Its libraries come from PyPI like the others. The game's content,
                 3.4 GB, comes from EA's own content server (ea_content.py) into app\\content, which the local server
                 serves. The town is app\\towns\\mytown; --town FILE starts from that file (a town backup) instead of a
                 new town.

Exit code 0 done, 1 a problem the player can read (the last line, "PROBLEM: ..."), 2 a fault in this script.
"""
import argparse
import ctypes
import hashlib
import json
import os
import re
import secrets
import shutil
import socket
import ssl
import subprocess
import sys
import threading
import time
import traceback
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE = os.path.dirname(HERE)
sys.path.insert(0, HERE)  # Python's embeddable package leaves the script's folder out
sys.dont_write_bytecode = True
import build_game  # noqa: E402
from build_game import patiently  # noqa: E402

PYPI = "https://files.pythonhosted.org/packages/"
GITHUB = "https://github.com/"
# name: (address, size, SHA-256). The file name is the address's last part.
TOOLS = {
    "compiler": (GITHUB + "mstorsjo/llvm-mingw/releases/download/20261202/llvm-mingw-20261202-ucrt-x86_64.zip",
                 190692164, "89853ceeae5863c9e69b13576d0da910b586aff5b250a3a4c2951cd71b497158"),
    "sdl": (GITHUB + "libsdl-org/SDL/releases/download/release-2.32.10/SDL2-devel-2.32.10-mingw.zip",
            14260563, "f15cff5fca62ec9381a016ef1d42a95c638cd72d2f226ba5781c76fe43dbd1ac"),
    "zlib": (GITHUB + "madler/zlib/releases/download/v1.4/zlib14.zip",
             1622749, "38bc7ed1c8ac3c870a159623deacf74a46c393ae1ad23f1dca1ed8e272deb058"),
    "python": ("https://www.python.org/ftp/python/3.13.17/python-3.13.17-embed-amd64.zip",
               11441267, "9e35319bffedab8b36ad44d8f377cb4f1733bcec257a0b6d04d94f01486ddb38"),
    "pyelftools": (PYPI + "46/2a/f9697576603dae937727827505a6126a066affb227034e77e6f9068910da/"
                   "pyelftools-0.33-py3-none-any.whl",
                   201178, "f215ad5f47d3f1373a21496a6c9e0707c622840d0622f23ff7ce08678b020036"),
    "capstone": (PYPI + "50/e6/6f06fdb6a9ed32b2f7cd9c036b92d5324112c3ef7080f2c71efc367d40dd/"
                 "capstone-5.0.9-py3-none-win_amd64.whl",
                 1273459, "732cedbbb56d42e723f14d7af6387f1454194a820b4b96b56d1e53f865ef85d0"),
    "pillow": (PYPI + "d7/ed/1b16fb66a37e1b9e41370b93b2c614c7da761a5b2a41dc333f7af4639962/"
               "pillow-13.0.0-cp313-cp313-win_amd64.whl",
               7284777, "9dda0788a9932776a75d8bcc020076edc308ce2508b51f6739a45e3158b3fc42"),
    "certifi": (PYPI + "6d/39/5eec3296860b94ac20bb8ed807725b88f6adfab3f343df592afd975f5f86/"
                "certifi-2026.11.20-py3-none-any.whl",
                127913, "7422df25243767b9877031a2248cb14d09ddac9beee846f4cef3d5c9191d488f"),
}
# The local server's libraries: the versions its tests ran with (2026-12-09/10).
SERVER_TOOLS = {
    "blinker": (PYPI + "10/cb/f2ad4230dc2eb1a74edf38f1a38b9b52277f75bef262d8908e60d957e13c/blinker-1.9.0-py3-none-any.whl",
                8458, "ba0efaa9080b619ff2f3459d1d500c57bddea4a6b424b60a91141db6fd2f08bc"),
    "click": (PYPI + "31/7d/164b7ffc8624fe9efb4221bf9af485d5c1e41b9ae118045d2b6dc5457d8b/click-8.5.1-py3-none-any.whl",
              126163, "8bb5376d2006950386f8c6427613334a2acadc5f559cb80e638d00b4df957e37"),
    "flask": (PYPI + "7f/9c/34f6962f9b9e9c71f6e5ed806e0d0ff03c9d1b0b2340088a0cf4bce09b18/flask-3.1.3-py3-none-any.whl",
              103424, "f4bcbefc124291925f1a26446da31a5178f9483862233b23c0c96a20701f670c"),
    "flask-inflate": (PYPI + "a3/1c/197d7c92a64e202f65fd641e366b961ab2079aa90a68b2a88208d1280114/"
                      "Flask_Inflate-0.3-py3-none-any.whl",
                      2860, "18543cf2b65a96f1479a90e7017a57555e36b14e9f08f1f632df04e83d791313"),
    "itsdangerous": (PYPI + "04/96/92447566d16df59b2a776c0fb82dbc4d9e07cd95062562af01e408583fc4/"
                     "itsdangerous-2.2.0-py3-none-any.whl",
                     16234, "c6242fc49e35958c8b15141343aa660db5fc54d4f13a1db01a3f5891b98700ef"),
    "jinja2": (PYPI + "62/a1/3d680cbfd5f4b8f15abc1d571870c5fc3e594bb582bc3b64ea099db13e56/jinja2-3.1.6-py3-none-any.whl",
               134899, "85ece4451f492d0c13c5dd7c13a64681a86afae63a5f347908daf103ce6d2f67"),
    "markupsafe": (PYPI + "6f/36/163da64de88a13db79214ef75fa041be7fa13bdb42261cf5b7484de14bfb/"
                   "markupsafe-3.0.4-cp313-cp313-win_amd64.whl",
                   14313, "1f1f9477e174582b0a1b583d60b66e1f2cf5d3fe12cee985e4aedf44766600e5"),
    "protobuf": (PYPI + "8a/55/b77bda4e5e5f5971fb51b07663694690e9afdb9402136c16a522bd621cad/"
                 "protobuf-7.36.2-cp310-abi3-win_amd64.whl",
                 456514, "a300819d441e078a5608c0d3c709796bb548136058fda017ae51d425b44fd353"),
    "pyjwt": (PYPI + "50/ca/44de4e75f8aadc457f0634be3b542815078ded46dca30efb960edeecad6e/pyjwt-2.15.1-py3-none-any.whl",
              33860, "42d59d631f7768a1028a64c7ff581a9bf7519804daf91fc5b6c56e30eec5e193"),
    "werkzeug": (PYPI + "a1/38/df03f564f43cec2684823f3cccae1a652ee7face1cbaa76fb223096e64d7/werkzeug-3.1.9-py3-none-any.whl",
                 228700, "6392e50c78460ba618e5b21f08a71f59c99ce99cdc6cf6e3dd7e6ccca8754fab"),
}
with open(os.path.join(HERE, "server_files.json"), encoding="utf-8") as _f:
    SERVER_FILES = json.load(_f)
SERVER_ARCHIVE = ("https://codeload.github.com/%s/zip/%s" % (SERVER_FILES["repository"], SERVER_FILES["commit"]), 80520)
WHEELS = ("pyelftools", "capstone", "pillow", "certifi")
STEPS = ["Checking this PC and the APK", "Getting the tools", "Taking the game out of the APK",
         "Converting the game's code", "Building the game", "Putting the game together"]
LOCAL_STEPS = STEPS[:5] + ["Setting up the server on this PC", STEPS[5], "Downloading the game's content from EA"]
TOWN = "mytown"
LIFT_LIBRARIES = ("libscorpio.so", "libc++_shared.so", "libopenal.so", "libNimble.so")
LIFTED_MB = 498        # what the converter writes, for its progress
BUILD_MB, CONTENT_MB = 2000, 4500
EA_CONTENT_MB = 3500  # the packages, beside the 4500 the game unpacks them into
QUIET = build_game.QUIET


def https_context():
    """Windows' own certificates plus certifi's from beside python.exe (the setup puts it there). A new Windows has
    only a few root certificates until something asks Windows for one, and Python's downloads do not: GitHub was
    refused in Windows Sandbox, 2026-12-10. Windows' own stay in, for certificates a company adds."""
    context = ssl.create_default_context()
    pem = os.path.join(os.path.dirname(sys.executable), "cacert.pem")
    if os.path.exists(pem):
        context.load_verify_locations(cafile=pem)
    return context


class Problem(Exception):
    """Something the player has to know about, in a sentence."""


class Report:
    def __init__(self, folder, lines=False, steps=STEPS):
        os.makedirs(folder, exist_ok=True)
        self.lines, self.steps = lines, steps
        self.file = open(os.path.join(folder, "setup.log"), "a", encoding="utf-8", errors="replace")
        self.status = os.path.join(folder, "progress.txt")
        self.step, self.shown, self.lock = 0, None, threading.Lock()
        self.start = self.step_start = time.monotonic()

    def log(self, text):
        with self.lock:
            for line in str(text).splitlines():
                self.file.write(time.strftime("%Y-%m-%d %H:%M:%S ") + line + "\n")
            self.file.flush()

    def begin(self, number):
        self.end()
        self.step, self.shown, self.step_start = number, None, time.monotonic()
        self.log("--- step %d: %s" % (number, self.steps[number - 1]))
        self.progress(0)

    def end(self):
        if self.step:
            self.progress(1)
            self.log("--- step %d took %.0f s" % (self.step, time.monotonic() - self.step_start))

    def progress(self, part):
        percent = int(100 * min(1, max(0, part)))
        if percent == self.shown:
            return
        self.shown = percent
        line = "%d %d %d %s" % (self.step, len(self.steps), percent, self.steps[self.step - 1])
        if self.lines:
            print("@" + line, flush=True)
        elif percent % 10 == 0:
            print("[%d/%d] %s: %d%%" % (self.step, len(self.steps), self.steps[self.step - 1], percent), flush=True)
        self.write_status(line)

    def write_status(self, line):
        try:
            with open(self.status + ".new", "w", encoding="utf-8") as f:
                f.write(line + "\n")
            os.replace(self.status + ".new", self.status)
        except OSError:
            pass  # the setup window is reading it; the next one gets through


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def run(report, command, problem, watch=None):
    """Runs a tool with its output in the log; watch() gives its progress while it runs."""
    report.log("run: " + subprocess.list2cmdline(command))
    proc = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            creationflags=QUIET, env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1", PYTHONUTF8="1"))
    last = []

    def read():
        for raw in proc.stdout:
            line = raw.decode("utf-8", "replace").rstrip()
            if line:
                last.append(line)
                report.log("  " + line)
    reader = threading.Thread(target=read, daemon=True)
    reader.start()
    try:
        while proc.poll() is None:
            time.sleep(0.5)
            if watch:
                report.progress(watch())
    except BaseException:
        proc.kill()
        raise
    reader.join()
    if proc.returncode:
        said = [x for x in last if x.startswith("PROBLEM: ")]
        raise Problem(said[-1][9:] if said else problem)


# --- The steps -------------------------------------------------------------------------------------------------------

class Install:
    def __init__(self, a, report):
        self.a, self.report = a, report
        self.dest = os.path.abspath(a.dest)
        self.app = os.path.join(self.dest, "app")
        self.build = os.path.join(self.dest, "build")
        self.tools = os.path.join(self.build, "tools")
        self.downloads = os.path.abspath(a.downloads) if a.downloads else os.path.join(self.build, "downloads")
        self.generated = os.path.join(self.build, "generated")
        self.lift_libs = os.path.join(self.build, "libraries")
        self.python = os.path.join(self.app, "python", "python.exe")
        self.local = a.server == "local"
        self.tools_list = dict(TOOLS, **(SERVER_TOOLS if self.local else {}))
        self.wheels = WHEELS + (tuple(SERVER_TOOLS) if self.local else ())
        self.content = "work" if self.local else "work-springfield"

    def check(self):
        if sys.platform != "win32" or sys.getwindowsversion().build < 17763:
            raise Problem("the game needs Windows 10 (version 1809 or later) or Windows 11")
        if os.environ.get("PROCESSOR_ARCHITEW6432", os.environ.get("PROCESSOR_ARCHITECTURE")) != "AMD64":
            raise Problem("the game needs a PC with a 64-bit Intel or AMD processor")
        total, free = build_game.memory_mb()
        disk = shutil.disk_usage(self.dest).free >> 20
        self.report.log("Windows %d, %d processors, memory %d MB (%d free), disk %d MB free" % (
            sys.getwindowsversion().build, os.cpu_count() or 0, total, free, disk))
        need = (0 if os.path.exists(os.path.join(self.build, "game", "arc_boot.exe")) else BUILD_MB)
        need += 0 if os.path.isdir(os.path.join(self.app, self.content, "assets", "dlc")) else CONTENT_MB
        if self.local and not os.path.exists(os.path.join(self.app, "content", "complete.txt")):
            need += EA_CONTENT_MB
        if disk < need:
            raise Problem("there is not enough room on this drive: the game needs %.1f GB and %.1f GB is free" % (
                need / 1024, disk / 1024))
        exe = os.path.join(self.app, "stable", "arc_boot.exe")
        if os.path.exists(exe):
            for left in range(20, -1, -1):  # Windows can hold the file for a few seconds after the game has closed
                try:
                    open(exe, "r+b").close()
                    break
                except PermissionError:
                    if not left:
                        raise Problem("the game is running; close it and start the setup again")
                    time.sleep(0.5)
        run(self.report, [sys.executable, os.path.join(HERE, "from_apk.py"), self.a.apk, "--check"]
            + (["--vanilla"] if self.local else []), "the APK could not be read")
        if self.a.town and not os.path.isfile(self.a.town):
            raise Problem("the town file %s is not there" % self.a.town)

    # Tools

    def fetch(self, name, done, total, url=None, size=None, good=None, file=None):
        """A tool from TOOLS, or (url, size, good(path), file name) for one that is checked another way."""
        if url is None:
            url, size, want = self.tools_list[name]
            good = lambda p: sha256(p) == want  # noqa: E731
        path = os.path.join(self.downloads, file or url.rsplit("/", 1)[1])
        if os.path.exists(path):
            if good(path):
                self.report.log("%s: already downloaded" % name)
                return path
            self.report.log("%s: the file there is not the right one, downloading it again" % name)
        if self.a.offline:
            raise Problem("%s is missing and downloads are switched off" % os.path.basename(path))
        os.makedirs(self.downloads, exist_ok=True)
        self.report.log("%s: downloading %s (%.1f MB)" % (name, url, size / 1e6))
        part = path + ".part"
        for attempt in range(1, 4):
            try:
                request = urllib.request.Request(url, headers={"User-Agent": "tsto-untapped-setup"})
                got = 0
                with urllib.request.urlopen(request, timeout=60, context=https_context()) as r, open(part, "wb") as f:
                    while got <= size:
                        block = r.read(1 << 18)
                        if not block:
                            break
                        f.write(block)
                        got += len(block)
                        self.report.progress(0.7 * (done + got) / total)
                if good(part):
                    patiently(os.replace, part, path)
                    return path
                self.report.log("%s: the download does not have the right checksum (%d bytes)" % (name, got))
            except OSError as e:
                self.report.log("%s: attempt %d failed: %s" % (name, attempt, e))
            if attempt < 3:
                time.sleep(3 * attempt)
        raise Problem("%s could not be downloaded; check the internet connection and start the setup again"
                      % os.path.basename(path))

    def unpack(self, archive, folder, keep=None, strip=0):
        """Unpacks into folder, whole or not at all. keep picks names; strip drops leading folders."""
        stamp = os.path.join(folder, ".from")
        what = os.path.basename(archive)
        try:
            with open(stamp, encoding="utf-8") as f:
                if f.read() == what:
                    return
        except OSError:
            pass
        new = folder + ".new"
        remove_tree(new, self.build)
        with zipfile.ZipFile(archive) as z:
            for i in z.infolist():
                parts = i.filename.split("/")[strip:]
                if i.is_dir() or not parts or (keep and not keep("/".join(parts))):
                    continue
                if any(p in ("", ".", "..") or ":" in p or "\\" in p for p in parts):
                    raise Problem("%s holds a file name that is not allowed" % what)
                path = os.path.join(new, *parts)
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with z.open(i) as src, open(path, "wb") as dst:
                    shutil.copyfileobj(src, dst, 1 << 20)
        with open(os.path.join(new, ".from"), "w", encoding="utf-8") as f:
            f.write(what)
        remove_tree(folder, self.build)
        patiently(os.replace, new, folder)
        self.report.log("unpacked %s" % what)

    def get_tools(self):
        names = [n for n in self.tools_list if not (self.a.python and n in ("python",) + self.wheels)]
        total, done, got = sum(self.tools_list[n][1] for n in names), 0, {}
        for n in names:
            got[n] = self.fetch(n, done, total)
            done += self.tools_list[n][1]
            self.report.progress(0.7 * done / total)
        # The compiler also holds the parts for other processors; only the ones for this game are unpacked.
        others = re.compile(r"^(aarch64|arm64ec|armv7|i686)-w64-mingw32/|^python/|^share/")
        self.compiler = os.path.join(self.tools, "compiler")
        self.unpack(got["compiler"], self.compiler, keep=lambda n: not others.match(n), strip=1)
        self.report.progress(0.9)
        self.sdl = os.path.join(self.tools, "sdl")
        self.unpack(got["sdl"], self.sdl, strip=2,
                    keep=lambda n: n in ("bin/SDL2.dll", "lib/libSDL2.dll.a") or n.startswith("include/"))
        self.zlib = os.path.join(self.tools, "zlib")
        self.unpack(got["zlib"], self.zlib, strip=1, keep=lambda n: "/" not in n and n.endswith((".c", ".h")))
        if self.a.python:
            self.python = self.a.python
            return
        self.make_python(got)

    def make_python(self, got):
        """app\\python: Python with the four packages, for the converter here and the game's script mods later."""
        folder = os.path.dirname(self.python)
        stamp = os.path.join(folder, "setup-made.txt")
        what = "\n".join(os.path.basename(got[n]) for n in ("python",) + self.wheels) + ("\nserver" if self.local else "")
        try:
            with open(stamp, encoding="utf-8") as f:
                if f.read() == what:
                    return
        except OSError:
            pass
        new = folder + ".new"
        remove_tree(new, self.app)
        for n in ("python",) + self.wheels:
            with zipfile.ZipFile(got[n]) as z:
                z.extractall(new if n == "python" else os.path.join(new, "packages"))
        pth = [n for n in os.listdir(new) if n.endswith("._pth")]
        if len(pth) != 1:
            raise Problem("the Python package is not the one this setup knows")
        with open(os.path.join(new, pth[0]), "a", encoding="ascii") as f:
            # This Python leaves out the folder of the script it runs, and the server imports its own files from there.
            f.write("\npackages\n" + ("..\\server\n" if self.local else ""))
        with open(os.path.join(new, "setup-made.txt"), "w", encoding="utf-8") as f:
            f.write(what)
        remove_tree(folder, self.app)
        patiently(os.replace, new, folder)
        self.report.log("made %s" % folder)

    # The game

    def from_apk(self):
        run(self.report, [self.python, os.path.join(HERE, "from_apk.py"), self.a.apk, "--root", self.app,
                          "--content", self.content, "--lift", self.lift_libs, "--replace"]
            + (["--vanilla"] if self.local else []), "the game could not be taken out of the APK")

    def convert(self):
        tools = os.path.join(SOURCE, "androidrecomp", "tools")
        inputs = [os.path.join(self.lift_libs, n) for n in LIFT_LIBRARIES]
        inputs += [os.path.join(tools, n) for n in ("lifter.py", "direct_hooks.txt", "ctx_local.py")]
        key = json.dumps({os.path.basename(p): sha256(p) for p in inputs}, indent=1)
        stamp = os.path.join(self.generated, "made-from.json")
        try:
            with open(stamp, encoding="utf-8") as f:
                if f.read() == key:
                    self.report.log("already converted")
                    return
        except OSError:
            pass
        new = self.generated + ".new"
        remove_tree(new, self.build)

        def written():
            try:
                # os.stat, not the folder listing's sizes: those stay 0 while a file is open
                return 0.99 * sum(os.stat(e.path).st_size for e in os.scandir(new)) / (LIFTED_MB * 1e6)
            except OSError:
                return 0
        run(self.report, [self.python, "-u", inputs[4]] + inputs[:4] + ["--out", new, "--shards", "64"],
            "the game's code could not be converted", written)
        # registers and flags the compiler can keep (ctx_local.py's own words say what and why)
        own = self.generated + ".own"
        remove_tree(own, self.build)
        run(self.report, [self.python, "-u", inputs[6], new, own], "the game's code could not be prepared")
        remove_tree(new, self.build)
        new = own
        with open(os.path.join(new, "made-from.json"), "w", encoding="utf-8") as f:
            f.write(key)
        remove_tree(self.generated, self.build)
        patiently(os.replace, new, self.generated)

    def compile(self):
        self.exe = build_game.build(
            os.path.join(SOURCE, "androidrecomp"), self.generated, os.path.join(self.build, "game"), self.compiler,
            self.sdl, self.zlib, os.path.join(self.app, "tsto.ico"), self.a.jobs, self.report.log,
            lambda part: self.report.progress(0.97 * part))

    def put(self, source, *rel):
        path = os.path.join(self.dest, *rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        shutil.copyfile(source, path + ".new")
        patiently(os.replace, path + ".new", path)

    def assemble(self):
        src = lambda *p: os.path.join(SOURCE, *p)  # noqa: E731
        self.put(src("play.ps1"), "app", "play.ps1")
        self.put(src("run-tsto.bat.example"), "app", "run-tsto.bat")
        self.put(src("settings-default.ini"), "app", "settings-default.ini")
        self.put(src("profiles", "profiles.ps1"), "app", "profiles", "profiles.ps1")
        if self.local:
            self.local_profile()
        else:
            self.put(src("profiles", "springfield.ini"), "app", "profiles", "springfield.ini")
        self.put(src("tools", "mod_scripts.py"), "app", "tools", "mod_scripts.py")
        self.put(src("tools", "sharp_splash.py"), "app", "tools", "sharp_splash.py")
        # The local server's start (play.ps1): content not installed is fetched from EA when the game asks for it.
        self.put(src("tools", "tsto_server_fetch.py"), "app", "tools", "tsto_server_fetch.py")
        self.put(src("setup", "ea_content.py"), "app", "tools", "ea_content.py")
        for n in os.listdir(src("mods", "art")):
            if n.endswith(".png"):
                self.put(src("mods", "art", n), "app", "mods", "art", n)
        for n in ("0", "1"):  # the same pictures as a package the game opens (mods\pictures.cpp)
            self.put(src("mods", "art", "pictures", n), "app", "mods", "art", "pictures", n)
        self.put(src("setup", "README.txt"), "README.txt")
        current = os.path.join(self.app, "profiles", "current.txt")
        if not os.path.exists(current):
            with open(current, "w", encoding="ascii") as f:
                f.write("local\n" if self.local else "springfield\n")
        # The game's scripts are not here yet. With this folder there, play.ps1 and the game add the mods to them
        # as they arrive.
        os.makedirs(os.path.join(self.app, "mods", "overlay", "dlc"), exist_ok=True)
        self.report.progress(0.3)
        csc = os.path.join(os.environ["WINDIR"], "Microsoft.NET", "Framework64", "v4.0.30319", "csc.exe")
        if not os.path.exists(csc):
            raise Problem("Windows' .NET Framework 4 is missing; switch it on under Windows Features")
        for name, code in (("Tapped Out", "Play.cs"), ("Tapped Out Settings", "Settings.cs")):
            made = os.path.join(self.build, name + ".exe")
            run(self.report, [csc, "/nologo", "/target:winexe", "/optimize+",
                              "/win32icon:" + os.path.join(self.app, "tsto.ico"), "/r:System.Windows.Forms.dll",
                              "/r:System.Drawing.dll", "/out:" + made, src("launcher", code),
                              src("launcher", "Common.cs")], "%s.exe could not be built" % name)
            self.put(made, name + ".exe")
            self.report.progress(0.3 + 0.2 * (1 + (code != "Play.cs")))
        # The game itself last: until here an older one still works.
        note = os.path.join(self.build, "BUILD.txt")
        with open(note, "w", encoding="ascii") as f:
            f.write("built by the setup, %s\n" % time.strftime("%Y-%m-%d %H:%M"))
        self.put(os.path.join(self.sdl, "bin", "SDL2.dll"), "app", "stable", "SDL2.dll")
        self.put(os.path.join(self.build, "game", "arc_boot.map"), "app", "stable", "arc_boot.map")
        self.put(note, "app", "stable", "BUILD.txt")
        self.put(self.exe, "app", "stable", "arc_boot.exe")
        for folder in self.a.shortcuts:
            self.shortcuts(folder)

    def shortcuts(self, folder):
        os.makedirs(folder, exist_ok=True)
        quote = lambda s: "'" + s.replace("'", "''") + "'"  # noqa: E731
        for name in ("Tapped Out", "Tapped Out Settings"):
            script = ("$s = (New-Object -ComObject WScript.Shell).CreateShortcut(%s); $s.TargetPath = %s; "
                      "$s.WorkingDirectory = %s; $s.Save()" % (
                          quote(os.path.join(os.path.abspath(folder), name + ".lnk")),
                          quote(os.path.join(self.dest, name + ".exe")), quote(self.dest)))
            run(self.report, ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", script],
                "the shortcuts could not be made")

    # The local version

    def server_config(self, new):
        """The server's settings: the player's own when there are some (their port and town), else the server's
        defaults from new, set up for this PC."""
        path = os.path.join(self.app, "server", "config.json")
        if os.path.exists(path):
            with open(path, encoding="utf-8") as f:
                return json.load(f)
        with open(os.path.join(new, "config.json"), encoding="utf-8") as f:
            config = json.load(f)
        port = free_port()
        config.update({
            "listening_ip": "127.0.0.1",  # only this PC
            "listening_port": port,
            "server_url": "http://127.0.0.1:%d" % port,
            "dlc_dir": os.path.join("..", "content"),
            "towns_dir": os.path.join("..", "towns"),
            "active_town": TOWN,
            "secret_key": secrets.token_hex(32),  # its own, never the one in the server's repository
        })
        # The game's own font draws its labels wrong in the port; the local tests ran with it off (2026-12-09).
        for entry in config.get("protoClientConfig", []):
            if str(entry[1]).startswith("CustomFontEnabled."):
                entry[2] = "0"
        return config

    def server(self):
        url, size = SERVER_ARCHIVE
        commit, files = SERVER_FILES["commit"], SERVER_FILES["files"]
        top = "tsto-springfield-%s/" % commit

        def good(path):
            try:
                with zipfile.ZipFile(path) as z:
                    return all(hashlib.sha256(z.read(top + n)).hexdigest() == h for n, h in files.items())
            except (OSError, KeyError, zipfile.BadZipFile):
                return False
        archive = self.fetch("server", 0, size, url, size, good, "tsto-springfield-%s.zip" % commit[:12])
        self.report.progress(0.5)
        folder, new = os.path.join(self.app, "server"), os.path.join(self.app, "server.new")
        remove_tree(new, self.app)
        with zipfile.ZipFile(archive) as z:
            for n in files:
                path = os.path.join(new, *n.split("/"))
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "wb") as f:
                    f.write(z.read(top + n))
        config = self.server_config(new)
        with open(os.path.join(new, "config.json"), "w", encoding="utf-8") as f:
            json.dump(config, f, indent=2)
        with open(os.path.join(new, "FROM.txt"), "w", encoding="utf-8") as f:
            f.write("https://github.com/%s at %s, set up by the Tapped Out Untapped setup. Its own README says whose "
                    "it is.\n" % (SERVER_FILES["repository"], commit))
        remove_tree(folder, self.app)
        patiently(os.replace, new, folder)
        towns = os.path.join(self.app, "towns")
        os.makedirs(towns, exist_ok=True)
        town = os.path.join(towns, config.get("active_town") or TOWN)
        if self.a.town:
            if not os.path.exists(town):
                shutil.copyfile(self.a.town, town)
                self.report.log("the town starts from %s" % self.a.town)
            elif sha256(town) != sha256(self.a.town):
                raise Problem("this game already has a town; the setup does not replace it with %s"
                              % os.path.basename(self.a.town))
        self.report.log("local server: port %s, town %s" % (config["listening_port"], "there" if os.path.exists(town)
                                                           else "new at the first start"))

    def local_profile(self):
        with open(os.path.join(self.app, "server", "config.json"), encoding="utf-8") as f:
            port = json.load(f)["listening_port"]
        address = "127.0.0.1:%d" % port
        path = os.path.join(self.app, "profiles", "local.ini")
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path + ".new", "w", encoding="utf-8") as f:
            f.write("# Made by the setup. The server on this PC (app\\server), with your town in app\\towns.\n"
                    "Name = On this PC\nDescription = Your own town on this PC, fully offline.\n"
                    "Server = http://%s\nContent = http://%s/gameassets/\nLocalServer = yes\nRedirect = %s\n"
                    "Allow =\nWork = work\nLog = _play.log\nTraceNet = no\n" % (address, address, address))
        patiently(os.replace, path + ".new", path)

    def get_content(self):
        folder = os.path.join(self.app, "content")
        done = os.path.join(folder, "complete.txt")
        if os.path.exists(done):
            self.report.log("the content is already there")
            return
        import ea_content
        c = ea_content.Content(folder, self.a.content_from, self.report.log, self.report.progress)
        try:
            count = c.all()
        except ea_content.Gone as e:
            raise Problem("%s. The offline version cannot get the game's content without it" % e)
        except OSError as e:
            raise Problem("the game's content could not be downloaded completely (%s); start the setup again to go on"
                          % e)
        with open(done, "w", encoding="utf-8") as f:
            f.write("%d files from EA's content server, %s\n" % (count, time.strftime("%Y-%m-%d %H:%M")))

    def all(self):
        steps = [self.check, self.get_tools, self.from_apk, self.convert, self.compile, self.assemble]
        if self.local:
            steps[5:5] = [self.server]  # before assemble, which writes the profile
            steps.append(self.get_content)
        for number, step in enumerate(steps, 1):
            self.report.begin(number)
            step()
        self.report.end()


def watch(report, stop_file):
    """Ends the setup when the wizard asks for it (stop_file appears) or is gone. Every step stands a hard stop, and the
    tools end with this process (stop_children_with_us)."""
    k = ctypes.WinDLL("kernel32")
    k.OpenProcess.restype = ctypes.c_void_p
    k.WaitForSingleObject.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
    parent = k.OpenProcess(0x00100000, False, os.getppid())  # SYNCHRONIZE

    def look():
        while True:
            time.sleep(0.5)
            gone = parent and k.WaitForSingleObject(parent, 0) == 0
            if gone or os.path.exists(stop_file):
                report.log("stopped: " + ("the setup window is gone" if gone else "asked by the player"))
                print("PROBLEM: the setup was stopped", flush=True) if not gone else None
                os._exit(1)
    threading.Thread(target=look, daemon=True).start()


def free_port():
    """The first free port from 9000 on, for the local server."""
    for port in range(9000, 9100):
        with socket.socket() as s:
            try:
                s.bind(("127.0.0.1", port))
                return port
            except OSError:
                pass
    raise Problem("no free network port was found for the local server (9000 to 9099 are all in use)")


def remove_tree(path, inside):
    """Deletes a folder this script made, and only inside the folder it belongs to."""
    path, inside = os.path.abspath(path), os.path.abspath(inside)
    if os.path.commonpath([path, inside]) != inside or path == inside:
        raise RuntimeError("refusing to delete %s" % path)
    if os.path.isdir(path):
        patiently(shutil.rmtree, path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("apk")
    ap.add_argument("dest")
    ap.add_argument("--downloads", help="folder for the downloaded tools (default DEST\\build\\downloads)")
    ap.add_argument("--offline", action="store_true", help="never download; the tools have to be there")
    ap.add_argument("--python", help="use this Python, which has the packages, instead of making app\\python")
    ap.add_argument("--jobs", type=int, default=0, help="files compiled at a time (default: by processors and memory)")
    ap.add_argument("--shortcuts", action="append", default=[], metavar="FOLDER", help="also put shortcuts there")
    ap.add_argument("--stop-file", help="stop when this file appears, or when the program that started this ends")
    ap.add_argument("--lines", action="store_true", help="print each progress line, with an @ in front (for the wizard)")
    ap.add_argument("--server", choices=("springfield", "local"), default="springfield",
                    help="springfield: Project Springfield's APK and server; local: EA's APK and a server on this PC")
    ap.add_argument("--town", help="local: start from this town file (a backup) instead of a new town")
    ap.add_argument("--content-from", help="local: take the game's content from this folder where it is already")
    a = ap.parse_args()
    a.apk = os.path.abspath(a.apk)
    if (a.town or a.content_from) and a.server != "local":
        ap.error("--town and --content-from are for --server local")
    a.town = a.town and os.path.abspath(a.town)
    a.content_from = a.content_from and os.path.abspath(a.content_from)
    dest = os.path.abspath(a.dest)
    if os.path.isdir(dest) and os.listdir(dest) and not os.path.isdir(os.path.join(dest, "build")):
        print("PROBLEM: %s already holds other files; choose an empty folder" % dest)
        return 1
    steps = LOCAL_STEPS if a.server == "local" else STEPS
    report = Report(os.path.join(dest, "build"), a.lines, steps)
    ctypes.windll.kernel32.SetThreadExecutionState(0x80000001)  # the PC does not go to sleep meanwhile
    if a.stop_file:
        watch(report, a.stop_file)
    if not build_game.stop_children_with_us():
        report.log("the tools could not be tied to the setup; after a stop they may run on for a moment")
    try:
        Install(a, report).all()
        report.write_status("%d %d 100 Done" % (len(steps), len(steps)))
        report.log("done in %.0f s" % (time.monotonic() - report.start))
        print("done: %s" % os.path.join(dest, "Tapped Out.exe"))
        return 0
    except (Problem, build_game.BuildError) as e:
        text, code = str(e), 1
    except KeyboardInterrupt:
        text, code = "the setup was stopped", 1
    except Exception as e:
        report.log(traceback.format_exc())
        text, code = "the setup failed (%s: %s)" % (type(e).__name__, e), 2
    report.log("PROBLEM: " + text)
    report.write_status("%d %d -1 %s" % (report.step, len(steps), text))
    print("PROBLEM: %s\nDetails: %s" % (text, report.file.name), flush=True)
    return code


if __name__ == "__main__":
    sys.exit(main())
