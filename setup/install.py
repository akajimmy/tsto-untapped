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
folder that may already hold them; --offline refuses to download anything. The 4 GB of game content is not fetched
here: the game downloads it at its first start.

Exit code 0 done, 1 a problem the player can read (the last line, "PROBLEM: ..."), 2 a fault in this script.
"""
import argparse
import ctypes
import hashlib
import json
import os
import re
import shutil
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
WHEELS = ("pyelftools", "capstone", "pillow", "certifi")
STEPS = ["Checking this PC and the APK", "Getting the tools", "Taking the game out of the APK",
         "Converting the game's code", "Building the game", "Putting the game together"]
LIFT_LIBRARIES = ("libscorpio.so", "libc++_shared.so", "libopenal.so", "libNimble.so")
LIFTED_MB = 498        # what the converter writes, for its progress
BUILD_MB, CONTENT_MB = 2000, 4500
QUIET = build_game.QUIET


class Problem(Exception):
    """Something the player has to know about, in a sentence."""


class Report:
    def __init__(self, folder, lines=False):
        os.makedirs(folder, exist_ok=True)
        self.lines = lines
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
        self.log("--- step %d: %s" % (number, STEPS[number - 1]))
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
        line = "%d %d %d %s" % (self.step, len(STEPS), percent, STEPS[self.step - 1])
        if self.lines:
            print("@" + line, flush=True)
        elif percent % 10 == 0:
            print("[%d/%d] %s: %d%%" % (self.step, len(STEPS), STEPS[self.step - 1], percent), flush=True)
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
        need += 0 if os.path.isdir(os.path.join(self.app, "work-springfield", "assets", "dlc")) else CONTENT_MB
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
        run(self.report, [sys.executable, os.path.join(HERE, "from_apk.py"), self.a.apk, "--check"],
            "the APK could not be read")

    # Tools

    def fetch(self, name, done, total):
        url, size, want = TOOLS[name]
        path = os.path.join(self.downloads, url.rsplit("/", 1)[1])
        if os.path.exists(path):
            if sha256(path) == want:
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
                with urllib.request.urlopen(request, timeout=60) as r, open(part, "wb") as f:
                    while got <= size:
                        block = r.read(1 << 18)
                        if not block:
                            break
                        f.write(block)
                        got += len(block)
                        self.report.progress(0.7 * (done + got) / total)
                if sha256(part) == want:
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
        names = [n for n in TOOLS if not (self.a.python and n in ("python",) + WHEELS)]
        total, done, got = sum(TOOLS[n][1] for n in names), 0, {}
        for n in names:
            got[n] = self.fetch(n, done, total)
            done += TOOLS[n][1]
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
        what = "\n".join(os.path.basename(got[n]) for n in ("python",) + WHEELS)
        try:
            with open(stamp, encoding="utf-8") as f:
                if f.read() == what:
                    return
        except OSError:
            pass
        new = folder + ".new"
        remove_tree(new, self.app)
        for n in ("python",) + WHEELS:
            with zipfile.ZipFile(got[n]) as z:
                z.extractall(new if n == "python" else os.path.join(new, "packages"))
        pth = [n for n in os.listdir(new) if n.endswith("._pth")]
        if len(pth) != 1:
            raise Problem("the Python package is not the one this setup knows")
        with open(os.path.join(new, pth[0]), "a", encoding="ascii") as f:
            f.write("\npackages\n")
        with open(os.path.join(new, "setup-made.txt"), "w", encoding="utf-8") as f:
            f.write(what)
        remove_tree(folder, self.app)
        patiently(os.replace, new, folder)
        self.report.log("made %s" % folder)

    # The game

    def from_apk(self):
        run(self.report, [self.python, os.path.join(HERE, "from_apk.py"), self.a.apk, "--root", self.app,
                          "--content", "work-springfield", "--lift", self.lift_libs, "--replace"],
            "the game could not be taken out of the APK")

    def convert(self):
        tools = os.path.join(SOURCE, "androidrecomp", "tools")
        inputs = [os.path.join(self.lift_libs, n) for n in LIFT_LIBRARIES]
        inputs += [os.path.join(tools, n) for n in ("lifter.py", "direct_hooks.txt")]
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
        self.put(src("profiles", "springfield.ini"), "app", "profiles", "springfield.ini")
        self.put(src("tools", "mod_scripts.py"), "app", "tools", "mod_scripts.py")
        for n in os.listdir(src("mods", "art")):
            if n.endswith(".png"):
                self.put(src("mods", "art", n), "app", "mods", "art", n)
        for n in ("0", "1"):  # the same pictures as a package the game opens (mods\pictures.cpp)
            self.put(src("mods", "art", "pictures", n), "app", "mods", "art", "pictures", n)
        self.put(src("setup", "README.txt"), "README.txt")
        current = os.path.join(self.app, "profiles", "current.txt")
        if not os.path.exists(current):
            with open(current, "w", encoding="ascii") as f:
                f.write("springfield\n")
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

    def all(self):
        for number, step in enumerate((self.check, self.get_tools, self.from_apk, self.convert, self.compile,
                                       self.assemble), 1):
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
    a = ap.parse_args()
    a.apk = os.path.abspath(a.apk)
    dest = os.path.abspath(a.dest)
    if os.path.isdir(dest) and os.listdir(dest) and not os.path.isdir(os.path.join(dest, "build")):
        print("PROBLEM: %s already holds other files; choose an empty folder" % dest)
        return 1
    report = Report(os.path.join(dest, "build"), a.lines)
    ctypes.windll.kernel32.SetThreadExecutionState(0x80000001)  # the PC does not go to sleep meanwhile
    if a.stop_file:
        watch(report, a.stop_file)
    if not build_game.stop_children_with_us():
        report.log("the tools could not be tied to the setup; after a stop they may run on for a moment")
    try:
        Install(a, report).all()
        report.write_status("%d %d 100 Done" % (len(STEPS), len(STEPS)))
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
    report.write_status("%d %d -1 %s" % (report.step, len(STEPS), text))
    print("PROBLEM: %s\nDetails: %s" % (text, report.file.name), flush=True)
    return code


if __name__ == "__main__":
    sys.exit(main())
