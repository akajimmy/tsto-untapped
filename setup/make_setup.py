"""make_setup.py VERSION --iscc ISCC.exe [--label beta] [--python-zip FILE] [--out DIR] -- builds the setup .exe.

--label WORD: what a player reads becomes "1.0 WORD" (the file name, the wizard, Windows' app list); VERSION stays the
number in the .exe's own version field.

The port's files come from the last commit (git archive), never from the working folder, so nothing uncommitted and no
game data can get in. Python's embeddable package is the one install.py names, checked against its checksum.
"""
import argparse
import io
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import install  # noqa: E402

# What install.py reads from the source folder.
FILES = ["LICENSE", "play.ps1", "run-tsto.bat.example", "settings-default.ini", "launcher", "mods/art",
         "profiles/profiles.ps1", "profiles/springfield.ini", "tools/mod_scripts.py", "tools/sharp_splash.py", "tools/tsto_server_fetch.py", "setup",
         "androidrecomp/LICENSE", "androidrecomp/mods", "androidrecomp/runtime", "androidrecomp/third_party", "androidrecomp/tools/arc_boot.cpp",
         "androidrecomp/tools/lifter.py", "androidrecomp/tools/direct_hooks.txt", "androidrecomp/tools/ctx_local.py"]
ALLOWED = re.compile(r"(\.(py|ps1|cs|cmd|cpp|c|h|inc|txt|ini|png|iss|example|json)|/LICENSE|^LICENSE|^mods/art/pictures/[01])$")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("version")
    ap.add_argument("--iscc", required=True)
    ap.add_argument("--label", help="a word after the version a player reads, e.g. beta")
    ap.add_argument("--python-zip")
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "setup"))
    a = ap.parse_args()
    if not re.fullmatch(r"\d+\.\d+\.\d+", a.version):
        sys.exit("the version has to look like 1.0.0")
    if a.label and not re.fullmatch(r"[a-z]+( [0-9]+)?", a.label):
        sys.exit("the label has to be a word, e.g. beta or beta 2")
    display = a.version
    if a.label:
        display = (a.version[:-2] if a.version.endswith(".0") else a.version) + " " + a.label
    changed = subprocess.run(["git", "status", "--porcelain", "--"] + FILES, cwd=ROOT, capture_output=True, text=True,
                             check=True).stdout
    if changed:
        sys.exit("commit these first:\n" + changed)
    stage = tempfile.mkdtemp(prefix="tsto-setup-")
    try:
        data = subprocess.run(["git", "archive", "--format=zip", "HEAD", "--"] + FILES, cwd=ROOT, capture_output=True,
                              check=True).stdout
        names = [n for n in zipfile.ZipFile(io.BytesIO(data)).namelist() if not n.endswith("/")]
        odd = [n for n in names if not ALLOWED.search(n)]
        if odd:
            sys.exit("files of an unexpected kind: " + ", ".join(odd))
        with open(os.path.join(stage, "source.zip"), "wb") as f:
            f.write(data)
        url, _, want = install.TOOLS["python"]
        name = url.rsplit("/", 1)[1]
        python = os.path.join(stage, name)
        if a.python_zip:
            shutil.copyfile(a.python_zip, python)
        else:
            import urllib.request
            urllib.request.urlretrieve(url, python)
        if install.sha256(python) != want:
            sys.exit("the Python package does not have the right checksum")
        # certifi's certificates, for the setup's own downloads (see install.https_context).
        url, _, want = install.TOOLS["certifi"]
        wheel = os.path.join(os.path.dirname(a.python_zip), url.rsplit("/", 1)[1]) if a.python_zip else ""
        if not os.path.exists(wheel):
            import urllib.request
            wheel = os.path.join(stage, url.rsplit("/", 1)[1])
            urllib.request.urlretrieve(url, wheel)
        if install.sha256(wheel) != want:
            sys.exit("the certifi package does not have the right checksum")
        with zipfile.ZipFile(wheel) as z, open(os.path.join(stage, "cacert.pem"), "wb") as f:
            f.write(z.read("certifi/cacert.pem"))
        os.makedirs(a.out, exist_ok=True)
        subprocess.run([a.iscc, "/Qp", "/DVersion=" + a.version, "/DDisplay=" + display, "/DStage=" + stage, "/DPythonZip=" + name,
                        "/DOut=" + os.path.abspath(a.out), os.path.join(HERE, "setup.iss")], check=True)
        made = os.path.join(os.path.abspath(a.out), "Tapped Out Untapped Setup %s.exe" % display)
        print("%s\n%d files of the port, %.1f MB, SHA-256 %s" % (made, len(names), os.path.getsize(made) / 1e6,
                                                               install.sha256(made)))
    finally:
        shutil.rmtree(stage, ignore_errors=True)


if __name__ == "__main__":
    main()
