"""build_game.py -- compiles the port and the converted game code into arc_boot.exe with llvm-mingw.

Used by install.py. It stands in for androidrecomp\\CMakeLists.txt, so a player's PC needs neither CMake nor Ninja; the
settings below are that file's MINGW ones and have to follow it. Every source in runtime\\ and mods\\ belongs to the
game, so there is no second list of files here.

A file is compiled again only when its source, a header it uses, the compiler or the settings changed: beside each
object is a .json naming those files with their checksums. A build that was stopped goes on where it was.
"""
import ctypes
import glob
import hashlib
import json
import os
import re
import subprocess
import time

DEFINES = ["-DARC_FRAMES", "-DARC_HAVE_SDL2", "-DARC_HAVE_ZLIB", "-DARC_LIFTED", "-DNOMINMAX",
           "-DWIN32_LEAN_AND_MEAN", "-D_CRT_SECURE_NO_WARNINGS"]
COMMON = ["-DNDEBUG", "-fms-extensions", "-w"]
ZLIB_DEFINES = ["-DZLIB_COMPAT", "-DWITHOUT_CHORBA", "-DWITHOUT_CHORBA_SSE", "-DWITH_OPTIM", "-DHAVE_CPUID_GNU",
                "-DHAVE_ATTRIBUTE_ALIGNED", "-DHAVE_BUILTIN_ASSUME_ALIGNED", "-DHAVE_BUILTIN_CTZ",
                "-DHAVE_BUILTIN_CTZLL", "-DX86_FEATURES", "-DX86_HAVE_XSAVE_INTRIN", "-DX86_SSE2", "-DX86_SSSE3",
                "-DX86_SSE41", "-DX86_SSE42", "-DX86_PCLMULQDQ_CRC", "-DX86_AVX2"]
ZLIB_FLAGS = {"_ssse3.c": ["-mssse3"], "_sse42.c": ["-msse4.2"], "_pclmulqdq.c": ["-msse4.2", "-mpclmul"],
              "_avx2.c": ["-mavx2", "-mbmi2"], "x86_features.c": ["-mxsave"]}  # by the end of the file's name
SYSTEM_LIBS = ["ws2_32", "dbghelp", "xaudio2_9", "ole32", "bcrypt", "mfplat", "mfreadwrite", "mfuuid", "gdiplus",
               "shell32", "user32", "gdi32", "oleaut32", "uuid", "advapi32"]
MB_PER_JOB = 600       # measured: at most 485 MB for one file
QUIET = 0x08000000 | 0x00004000  # no console window, below normal priority, so the PC stays usable


class BuildError(Exception):
    pass


def memory_mb():
    """(installed, free) memory in MB."""
    class Status(ctypes.Structure):
        _fields_ = [("length", ctypes.c_uint32), ("load", ctypes.c_uint32)] + [
            (n, ctypes.c_uint64) for n in ("total", "free", "tpage", "fpage", "tvirt", "fvirt", "ext")]
    s = Status()
    s.length = ctypes.sizeof(s)
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(s))
    return s.total >> 20, s.free >> 20


def stop_children_with_us():
    """Puts this process in a job that ends with it, so closing or stopping the setup also stops every tool it started
    (clang.exe only starts the real compiler, which would go on alone)."""
    class Limits(ctypes.Structure):
        _fields_ = [("process_time", ctypes.c_int64), ("job_time", ctypes.c_int64), ("flags", ctypes.c_uint32),
                    ("min_set", ctypes.c_size_t), ("max_set", ctypes.c_size_t), ("active", ctypes.c_uint32),
                    ("affinity", ctypes.c_size_t), ("priority", ctypes.c_uint32), ("scheduling", ctypes.c_uint32),
                    ("io", ctypes.c_uint64 * 6), ("memory", ctypes.c_size_t * 4)]
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateJobObjectW.restype = k.GetCurrentProcess.restype = ctypes.c_void_p
    k.SetInformationJobObject.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, ctypes.c_uint32]
    k.AssignProcessToJobObject.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    job = k.CreateJobObjectW(None, None)
    limits = Limits()
    limits.flags = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE; the handle is never closed, Windows does it at the end
    return bool(job and k.SetInformationJobObject(job, 9, ctypes.byref(limits), ctypes.sizeof(limits))
                and k.AssignProcessToJobObject(job, k.GetCurrentProcess()))


def default_jobs():
    return max(1, min(os.cpu_count() or 1, memory_mb()[1] // MB_PER_JOB))


def patiently(action, *args):
    """Renames and deletions right after writing: a virus scanner can still hold the new files open, and Windows then
    refuses (seen with the unpacked compiler). Tries again for up to a minute."""
    end = time.monotonic() + 60
    while True:
        try:
            return action(*args)
        except PermissionError:
            if time.monotonic() > end:
                raise
            time.sleep(0.5)


class Hashes:
    def __init__(self):
        self.seen = {}

    def of(self, path):
        if path not in self.seen:
            try:
                with open(path, "rb") as f:
                    self.seen[path] = hashlib.sha256(f.read()).hexdigest()
            except OSError:
                self.seen[path] = None
        return self.seen[path]


def read_deps(path):
    """The files named in a compiler's dependency file."""
    with open(path, encoding="utf-8", errors="surrogateescape") as f:
        text = re.sub(r"\\\r?\n", " ", f.read())
    text = text.split(": ", 1)[1]
    return [w.replace("\\ ", " ").replace("$$", "$").replace("\\#", "#") for w in re.findall(r"(?:\\ |\S)+", text)]


class Unit:
    def __init__(self, source, obj, command):
        self.source, self.obj, self.command = source, obj, command

    def current(self, key, hashes):
        try:
            with open(self.obj + ".json", encoding="utf-8") as f:
                was = json.load(f)
        except (OSError, ValueError):
            return False
        return (os.path.exists(self.obj) and was["key"] == key and was["command"] == self.command
                and all(hashes.of(p) == h for p, h in was["files"].items()))

    def done(self, key, hashes, toolchain):
        files = {os.path.normpath(p) for p in read_deps(self.obj + ".d")}
        inside = os.path.normcase(os.path.normpath(toolchain)) + os.sep
        record = {p: hashes.of(p) for p in sorted(files) if not os.path.normcase(p).startswith(inside)}
        with open(self.obj + ".json", "w", encoding="utf-8") as f:
            json.dump({"key": key, "command": self.command, "files": record}, f)


def compile_all(units, key, toolchain, jobs, log, progress):
    hashes = Hashes()
    todo = [u for u in units if not u.current(key, hashes)]
    log("%d files, %d to compile, %d at a time" % (len(units), len(todo), jobs))
    size = {u: os.path.getsize(u.source) for u in todo}
    total, finished = sum(size.values()) or 1, 0
    todo.sort(key=lambda u: -size[u])
    running = []
    failed = None
    try:
        while (todo and not failed) or running:
            while todo and not failed and len(running) < jobs:
                u = todo.pop(0)
                os.makedirs(os.path.dirname(u.obj), exist_ok=True)
                if os.path.exists(u.obj + ".json"):  # a stop from here on must not look finished
                    os.remove(u.obj + ".json")
                out = open(u.obj + ".txt", "w+b")
                running.append((u, subprocess.Popen(u.command, stdin=subprocess.DEVNULL, stdout=out,
                                                    stderr=subprocess.STDOUT, creationflags=QUIET), out))
            time.sleep(0.05)
            for item in list(running):
                u, proc, out = item
                code = proc.poll()
                if code is None:
                    continue
                running.remove(item)
                out.seek(0)
                text = out.read().decode("utf-8", "replace").strip()
                out.close()
                patiently(os.remove, u.obj + ".txt")
                if text:
                    log("%s:\n%s" % (u.source, text))
                if code:
                    failed = failed or "%s could not be compiled" % os.path.basename(u.source)
                    continue
                u.done(key, hashes, toolchain)
                finished += size[u]
                progress(finished / total)
    finally:
        for _, proc, out in running:
            proc.kill()
            proc.wait()
            out.close()
    if failed:
        raise BuildError(failed)


def build(source, generated, out, toolchain, sdl, icon, jobs=0, log=print, progress=lambda part: None):
    """Builds out\\arc_boot.exe and out\\arc_boot.map. sdl is the x86_64-w64-mingw32 folder of SDL2's development
    files."""
    bin_dir = os.path.join(toolchain, "bin")
    cc, cxx = os.path.join(bin_dir, "clang.exe"), os.path.join(bin_dir, "clang++.exe")
    key = subprocess.run([cc, "--version"], capture_output=True, text=True, check=True,
                         creationflags=QUIET).stdout.splitlines()[0]
    runtime, mods = os.path.join(source, "runtime"), os.path.join(source, "mods")
    zlib = os.path.join(source, "third_party", "zlib-ng")
    outside = ["-isystem", zlib, "-isystem", os.path.join(sdl, "include"), "-isystem",
               os.path.join(sdl, "include", "SDL2")]
    units = []

    def add(files, group, flags):
        files = sorted(files)
        if not files:
            raise BuildError("no source files for %s" % group)
        for f in files:
            obj = os.path.join(out, "obj", group, os.path.basename(f) + ".obj")
            tool = [cxx, "-std=gnu++17"] if f.endswith(".cpp") else [cc]
            units.append(Unit(f, obj, tool + flags + ["-MD", "-MF", obj + ".d", "-c", f, "-o", obj]))

    add(glob.glob(os.path.join(glob.escape(runtime), "*.c*")), "runtime",
        DEFINES + COMMON + ["-O3", "-I", runtime] + outside)
    boot = DEFINES + COMMON + ["-O2", "-I", runtime, "-I", generated] + outside
    add(glob.glob(os.path.join(glob.escape(mods), "*.cpp")), "mods", boot)
    add([os.path.join(source, "tools", "arc_boot.cpp")], "boot", boot)
    add(glob.glob(os.path.join(glob.escape(generated), "*.c")), "game", boot)
    for sub in ((), ("arch", "x86"), ("arch", "generic")):
        for f in glob.glob(os.path.join(glob.escape(zlib), *sub, "*.c")):
            own = [flags for end, flags in ZLIB_FLAGS.items() if f.endswith(end)]
            add([f], "zlib", COMMON + ZLIB_DEFINES + ["-O2", "-I", zlib] + (own[0] if own else []))
    compile_all(units, key, toolchain, jobs or default_jobs(), log, progress)

    log("linking")
    rc, res = os.path.join(out, "icon.rc"), os.path.join(out, "icon.res.obj")
    with open(rc, "w", encoding="utf-8") as f:
        f.write('1 ICON "%s"\n' % icon.replace("\\", "/"))
    run([os.path.join(bin_dir, "windres.exe"), "--codepage=65001", "-O", "coff", rc, res], log,
        "the icon could not be added")
    exe = os.path.join(out, "arc_boot.exe")
    response = os.path.join(out, "link.rsp")
    args = [u.obj for u in units] + [res, os.path.join(sdl, "lib", "libSDL2.dll.a")]
    with open(response, "w", encoding="utf-8") as f:
        f.writelines('"%s"\n' % a.replace("\\", "/") for a in args)
    run([cxx, "-static", "-Wl,-Map=" + os.path.join(out, "arc_boot.map"), "@" + response, "-o", exe + ".new"]
        + ["-l" + n for n in SYSTEM_LIBS], log, "the game could not be linked")
    patiently(os.replace, exe + ".new", exe)
    return exe


def run(command, log, problem):
    r = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       creationflags=QUIET)
    text = r.stdout.decode("utf-8", "replace").strip()
    if text:
        log(text)
    if r.returncode:
        raise BuildError(problem)
