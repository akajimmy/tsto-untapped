"""from_apk.py APK [--root DIR] [--content FOLDER] [--lift DIR] -- everything the port takes out of the player's own APK.

Checks that the APK holds the one game build the port is made for (SHA-256 of its libscorpio.so), then writes into
DIR (default: this repository's folder):

    lib-shipped\\arm64-v8a\\       the three libraries the game loads
    work\\lib\\arm64-v8a\\         the libraries the lifter reads
    work\\assets\\                 core, audio and dexopt, the content the APK carries
    work-springfield\\init-meta.txt  the settings Android hands the game (the manifest's meta-data)
    tsto.ico                     the window icon, from the APK's launcher icon
    cacerts-android\\             certificate authorities under the file names the game's OpenSSL looks for

--content names another folder than work for the content, --lift another place for the lifter's libraries (install.py
uses both).

Files that are already there and equal are left alone; one that differs is an error unless --replace is given. Needs
Pillow for the icon, otherwise only Python itself. All of the output is game data or made on this PC: never commit it.
"""
import argparse
import base64
import hashlib
import io
import os
import re
import ssl
import struct
import sys
import time
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# The library the hooks and mods belong to (androidrecomp\mods\mods.cpp KnownLibrary): Tapped Out 4.70.5, arm64.
LIBRARY = "libscorpio.so"
LIBRARY_SHA256 = "162772cd6ec9d6e9ac1bc55995c357888d918d21e80541b0ecde470b4132cf64"
LIB_DIR = "lib/arm64-v8a/"
SHIPPED = (LIBRARY, "libNimble.so", "libc++_shared.so")
LIFTED = SHIPPED + ("libopenal.so",)
CONTENT = ("core", "audio", "dexopt")
ICON = "res/drawable-xxxhdpi/ic_launcher.png"
ATTR_NAME, ATTR_VALUE = 0x01010003, 0x01010024


class Problem(Exception):
    """Something the player has to know about, in a sentence."""


# --- Android's binary XML and resource table -------------------------------------------------------------------------

def string_pool(b, at):
    _, head, _, count, _, flags, start, _ = struct.unpack_from("<HHIIIIII", b, at)
    out = []
    for i in range(count):
        p = at + start + struct.unpack_from("<I", b, at + head + 4 * i)[0]
        if flags & 0x100:  # UTF-8: length in characters, then in bytes, each one or two bytes long
            p += 2 if b[p] & 0x80 else 1
            n = b[p]
            p += 1
            if n & 0x80:
                n = (n & 0x7F) << 8 | b[p]
                p += 1
            out.append(b[p:p + n].decode("utf-8", "replace"))
        else:
            n = struct.unpack_from("<H", b, p)[0]
            p += 2
            if n & 0x8000:
                n = (n & 0x7FFF) << 16 | struct.unpack_from("<H", b, p)[0]
                p += 2
            out.append(b[p:p + 2 * n].decode("utf-16-le", "replace"))
    return out


def chunks(b, at, end):
    while at + 8 <= end:
        kind, head, size = struct.unpack_from("<HHI", b, at)
        if size < 8:
            raise Problem("a resource file in the APK is damaged")
        yield kind, head, at, size
        at += size


def default_strings(arsc):
    """Resource number -> text, for the string and whole-number resources in the default language."""
    out = {}
    head = struct.unpack_from("<H", arsc, 2)[0]
    pool = []
    for kind, _, at, size in chunks(arsc, head, len(arsc)):
        if kind == 0x0001:
            pool = string_pool(arsc, at)
        elif kind == 0x0200:
            phead = struct.unpack_from("<H", arsc, at + 2)[0]
            package = struct.unpack_from("<I", arsc, at + 8)[0]
            for k2, h2, a2, _ in chunks(arsc, at + phead, at + size):
                if k2 != 0x0201:
                    continue
                type_id, flags = arsc[a2 + 8], arsc[a2 + 9]
                count, start, config = struct.unpack_from("<III", arsc, a2 + 12)
                if any(arsc[a2 + 24:a2 + 20 + config]):  # a language, screen or version variant
                    continue
                for i in range(count):
                    if flags & 1:
                        index, off = struct.unpack_from("<HH", arsc, a2 + h2 + 4 * i)
                        off *= 4
                    else:
                        index, off = i, struct.unpack_from("<I", arsc, a2 + h2 + 4 * i)[0]
                        if off == 0xFFFFFFFF:
                            continue
                    e = a2 + start + off
                    esize, eflags = struct.unpack_from("<HH", arsc, e)
                    if eflags & 1:  # a style or an array
                        continue
                    vtype, data = struct.unpack_from("<xxxBI", arsc, e + esize)
                    if vtype == 3:
                        out[package << 24 | type_id << 16 | index] = pool[data]
                    elif vtype == 0x10:
                        out[package << 24 | type_id << 16 | index] = str(data)
    return out


def manifest_meta(axml, strings):
    """(name, value) of each <meta-data> directly under <application> that has a value, in file order."""
    pool, ids, path, out = [], [], [], []
    for kind, head, at, size in chunks(axml, struct.unpack_from("<H", axml, 2)[0], len(axml)):
        if kind == 0x0001:
            pool = string_pool(axml, at)
        elif kind == 0x0180:
            ids = struct.unpack_from("<%dI" % ((size - head) // 4), axml, at + head)
        elif kind == 0x0103:
            path.pop()
        elif kind == 0x0102:
            name, astart, asize, acount = struct.unpack_from("<4xIHHH", axml, at + head)
            path.append(pool[name])
            if path != ["manifest", "application", "meta-data"]:
                continue
            got = {}
            for i in range(acount):
                _, aname, _, vtype, data = struct.unpack_from("<III3xBI", axml, at + head + astart + asize * i)
                attr = ids[aname] if aname < len(ids) else 0
                if vtype == 3:
                    text = pool[data]
                elif vtype == 1:
                    text = strings.get(data, "@%08x" % data)
                elif vtype == 0x12:
                    text = "true" if data else "false"
                elif vtype == 4:
                    text = "%g" % struct.unpack("<f", struct.pack("<I", data))[0]
                elif vtype == 0x11:
                    text = "0x%x" % data
                else:
                    text = str(data - (1 << 32) if data >> 31 else data)
                got[attr] = text
            if ATTR_VALUE in got:
                out.append((got[ATTR_NAME], got[ATTR_VALUE]))
    return out


# --- Certificates ----------------------------------------------------------------------------------------------------

def der_step(b, at):
    """(start of the content, end) of the DER element at at."""
    n = b[at + 1]
    at += 2
    if n & 0x80:
        k = n & 0x7F
        n = int.from_bytes(b[at:at + k], "big")
        at += k
    return at, at + n


def subject_hash_old(der):
    """OpenSSL's X509_NAME_hash_old, the file name Android's certificate folder uses: MD5 of the subject."""
    at, _ = der_step(der, 0)          # Certificate
    at, _ = der_step(der, at)         # TBSCertificate
    if der[at] == 0xA0:               # version
        at = der_step(der, at)[1]
    for _ in range(4):                # serial number, signature, issuer, validity
        at = der_step(der, at)[1]
    end = der_step(der, at)[1]
    return "%08x" % struct.unpack("<I", hashlib.md5(der[at:end]).digest()[:4])


def root_certificates():
    """Mozilla's list (the certifi package, or the copy in pip), plus the roots Windows trusts for web servers."""
    ders = {}
    try:
        try:
            import certifi  # the setup's own Python has it as a package
        except ImportError:
            from pip._vendor import certifi
        text = open(certifi.where(), encoding="ascii", errors="ignore").read()
        for body in re.findall(r"-----BEGIN CERTIFICATE-----(.*?)-----END CERTIFICATE-----", text, re.S):
            ders[base64.b64decode(body)] = 1
    except ImportError:
        pass
    if hasattr(ssl, "enum_certificates"):
        for der, encoding, trust in ssl.enum_certificates("ROOT"):
            if encoding == "x509_asn" and (trust is True or "1.3.6.1.5.5.7.3.1" in trust):
                ders[der] = 1
    return list(ders)


# --- The steps -------------------------------------------------------------------------------------------------------

def patiently(action, *args):
    """A virus scanner can still hold a new file open, and Windows then refuses to rename it: try for a minute."""
    for _ in range(120):
        try:
            return action(*args)
        except PermissionError:
            time.sleep(0.5)
    return action(*args)


class Writer:
    def __init__(self, root, replace):
        self.root, self.replace, self.wrote, self.same = root, replace, 0, 0

    def put(self, rel, data):
        path = os.path.join(self.root, *rel.split("/"))
        if os.path.exists(path):
            with open(path, "rb") as f:
                if f.read() == data:
                    self.same += 1
                    return
            if not self.replace:
                raise Problem("%s is already there and differs from the APK's (--replace overwrites it)" % path)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path + ".part", "wb") as f:
            f.write(data)
        patiently(os.replace, path + ".part", path)
        self.wrote += 1


def open_apk(path):
    try:
        z = zipfile.ZipFile(path)
    except (OSError, zipfile.BadZipFile):
        raise Problem("%s is not an APK file that can be read" % path)
    names = set(z.namelist())
    if LIB_DIR + LIBRARY not in names:
        raise Problem("this APK does not hold the 64-bit version of The Simpsons: Tapped Out")
    sha = hashlib.sha256(z.read(LIB_DIR + LIBRARY)).hexdigest()
    if sha != LIBRARY_SHA256:
        raise Problem("this is another version of the game. The port needs version 4.70.5 from Project Springfield "
                      "(teamtsto.org); this APK's game library is %s..." % sha[:12])
    return z


def icon_bytes(png):
    from PIL import Image
    img = Image.open(io.BytesIO(png)).convert("RGBA")
    if max(img.size) < 256:
        img = img.resize((256, 256), Image.LANCZOS)
    out = io.BytesIO()
    img.save(out, format="ICO", sizes=[(s, s) for s in (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)])
    return out.getvalue()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("apk")
    ap.add_argument("--root", default=ROOT)
    ap.add_argument("--content", default="work")
    ap.add_argument("--lift")
    ap.add_argument("--replace", action="store_true")
    ap.add_argument("--check", action="store_true", help="only say whether this APK is the right one")
    a = ap.parse_args()
    z = open_apk(a.apk)
    print("the APK holds the right game version", flush=True)
    if a.check:
        return 0
    w = Writer(a.root, a.replace)
    for lib in SHIPPED:
        w.put("lib-shipped/arm64-v8a/" + lib, z.read(LIB_DIR + lib))
    lift = Writer(a.lift, a.replace) if a.lift else w
    for lib in LIFTED:
        lift.put(("" if a.lift else "work/lib/arm64-v8a/") + lib, z.read(LIB_DIR + lib))
    print("libraries done", flush=True)
    for n in z.namelist():
        parts = n.split("/")
        if len(parts) > 2 and parts[0] == "assets" and parts[1] in CONTENT and parts[-1] and ".." not in parts:
            w.put(a.content + "/" + n, z.read(n))
    print("content done", flush=True)
    meta = manifest_meta(z.read("AndroidManifest.xml"), default_strings(z.read("resources.arsc")))
    if not any(k == "MayhemServerURL" for k, _ in meta):
        raise Problem("the APK's settings could not be read")
    w.put("work-springfield/init-meta.txt", "".join("%s=%s\n" % e for e in meta).encode("utf-8"))
    w.put("tsto.ico", icon_bytes(z.read(ICON)))
    if not os.path.isdir(os.path.join(a.root, "cacerts-android")):
        count = {}
        for der in root_certificates():
            h = subject_hash_old(der)
            count[h] = count.get(h, -1) + 1
            w.put("cacerts-android.new/%s.%d" % (h, count[h]), ssl.DER_cert_to_PEM_cert(der).encode("ascii"))
        patiently(os.replace, os.path.join(a.root, "cacerts-android.new"), os.path.join(a.root, "cacerts-android"))
        print("certificates done (%d)" % sum(n + 1 for n in count.values()), flush=True)
    print("from the APK: %d files written, %d already there" % (w.wrote, w.same), flush=True)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Problem as e:
        print("PROBLEM: %s" % e, flush=True)
        sys.exit(1)
