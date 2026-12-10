"""from_apk.py APK [--root DIR] [--content FOLDER] [--lift DIR] -- everything the port takes out of the player's own APK.

Checks that the APK holds the one game build the port is made for (SHA-256 of its libscorpio.so), then writes into
DIR (default: this repository's folder). That build is EA's last version, 4.69.5. Two APKs have it: Project
Springfield's, which calls itself 4.70.5, and EA's own, taken only with --vanilla (for the local server; see vanilla()).

    lib-shipped\\arm64-v8a\\       the three libraries the game loads
    work\\lib\\arm64-v8a\\         the libraries the lifter reads; libopenal.so in openal\\ below it, because the port loads
                                 any library it finds beside the game's and has its own sound instead of that one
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
# The library the hooks and mods belong to (androidrecomp\mods\mods.cpp KnownLibrary), arm64.
LIBRARY = "libscorpio.so"
LIBRARY_SHA256 = "162772cd6ec9d6e9ac1bc55995c357888d918d21e80541b0ecde470b4132cf64"  # Project Springfield's APK
EA_SHA256 = "8137faf7a4349043e6e0b0516249c673eb402cf96012c87d805c969cdccae3c2"       # EA's APK, 4.69.5
LOCAL_SHA256 = "ae7c33fa363f0ca4fa85fd6cc60560f2b1a46386dce2492d3fa8a0da713c648e"    # what vanilla() makes of it
EA_CONTENT = b"http://oct2018-4-35-0-uam5h44a.tstodlc.eamobile.com/netstorage/gameasset/direct/simpsons/"
LOCAL_CONTENT = b"http://127.0.0.1:".ljust(73, b"0") + b"9000/gameassets/"
LIB_DIR = "lib/arm64-v8a/"
SHIPPED = (LIBRARY, "libNimble.so", "libc++_shared.so")
LIFTED = SHIPPED + ("libopenal.so",)
CONTENT = ("core", "audio", "dexopt")
ATTR_ICON, ATTR_NAME, ATTR_VALUE = 0x01010002, 0x01010003, 0x01010024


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


def default_strings(arsc, variants=None):
    """Resource number -> text, for the string and whole-number resources in the default language. variants (a dict)
    gets every text of every resource, whatever its language or screen: the files of a picture."""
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
                default = not any(arsc[a2 + 24:a2 + 20 + config])  # else a language, screen or version variant
                if not default and variants is None:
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
                    number = package << 24 | type_id << 16 | index
                    if vtype == 3 and variants is not None:
                        variants.setdefault(number, []).append(pool[data])
                    if default and vtype == 3:
                        out[number] = pool[data]
                    elif default and vtype == 0x10:
                        out[number] = str(data)
    return out


def manifest_meta(axml, strings):
    """(name, value) of each <meta-data> directly under <application> that has a value, in file order; and the
    resource number of the application's icon."""
    pool, ids, path, out, icon = [], [], [], [], 0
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
            if path not in (["manifest", "application"], ["manifest", "application", "meta-data"]):
                continue
            got = {}
            for i in range(acount):
                _, aname, _, vtype, data = struct.unpack_from("<III3xBI", axml, at + head + astart + asize * i)
                attr = ids[aname] if aname < len(ids) else 0
                if len(path) == 2:
                    icon = data if attr == ATTR_ICON and vtype == 1 else icon
                    continue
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
    return out, icon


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


def vanilla(lib):
    """EA's library as the port runs it: byte for byte the copy its tests use. Two places change. The content address
    becomes the local server's (EA's is gone), and at 0x72bce8, where the download list is made, a package is no longer
    queued again because its check failed (tbnz w19, #0 becomes b, to the same place)."""
    if lib.count(EA_CONTENT + b"\0") != 1 or lib[0x72BCE8:0x72BCEC] != bytes.fromhex("f3130037"):
        raise Problem("the game library in this APK is not the expected one")
    lib = bytearray(lib.replace(EA_CONTENT, LOCAL_CONTENT))
    lib[0x72BCE8:0x72BCEC] = bytes.fromhex("9f000014")
    if hashlib.sha256(lib).hexdigest() != LOCAL_SHA256:
        raise Problem("the game library could not be prepared")
    return bytes(lib)


def open_apk(path, want_vanilla):
    """(the APK, its game library as the port uses it)"""
    try:
        z = zipfile.ZipFile(path)
    except (OSError, zipfile.BadZipFile):
        raise Problem("%s is not an APK file that can be read" % path)
    names = set(z.namelist())
    if LIB_DIR + LIBRARY not in names:
        raise Problem("this APK does not hold the 64-bit version of The Simpsons: Tapped Out")
    lib = z.read(LIB_DIR + LIBRARY)
    sha = hashlib.sha256(lib).hexdigest()
    if want_vanilla:
        if sha == EA_SHA256:
            return z, vanilla(lib)
        if sha == LIBRARY_SHA256:
            raise Problem("this is Project Springfield's APK; the offline version needs EA's own, version 4.69.5")
        raise Problem("this is another version of the game. The offline version needs EA's version 4.69.5; this APK's "
                      "game library is %s..." % sha[:12])
    if sha == EA_SHA256:
        raise Problem("this is EA's original APK. To play on Project Springfield, use the APK from their site "
                      "(teamtsto.org), version 4.70.5")
    if sha != LIBRARY_SHA256:
        raise Problem("this is another version of the game. The port needs version 4.70.5 from Project Springfield "
                      "(teamtsto.org); this APK's game library is %s..." % sha[:12])
    return z, lib


def icon_bytes(z, files):
    """The .ico from the largest of the app icon's pictures (their names in the APK can be shortened ones)."""
    from PIL import Image
    images = [Image.open(io.BytesIO(z.read(n))) for n in files if n.endswith(".png") and n in z.namelist()]
    if not images:
        raise Problem("the game's icon was not found in the APK")
    img = max(images, key=lambda i: i.size[0]).convert("RGBA")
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
    ap.add_argument("--vanilla", action="store_true", help="take EA's own APK, for the local server")
    a = ap.parse_args()
    z, library = open_apk(a.apk, a.vanilla)
    read_lib = lambda n: library if n == LIBRARY else z.read(LIB_DIR + n)  # noqa: E731
    print("the APK holds the right game version", flush=True)
    if a.check:
        return 0
    w = Writer(a.root, a.replace)
    for lib in SHIPPED:
        w.put("lib-shipped/arm64-v8a/" + lib, read_lib(lib))
    lift = Writer(a.lift, a.replace) if a.lift else w
    for lib in LIFTED:
        place = "" if a.lift else "work/lib/arm64-v8a/" + ("openal/" if lib not in SHIPPED else "")
        lift.put(place + lib, read_lib(lib))
    print("libraries done", flush=True)
    for n in z.namelist():
        parts = n.split("/")
        if len(parts) > 2 and parts[0] == "assets" and parts[1] in CONTENT and parts[-1] and ".." not in parts:
            w.put(a.content + "/" + n, z.read(n))
    print("content done", flush=True)
    files = {}
    meta, icon = manifest_meta(z.read("AndroidManifest.xml"), default_strings(z.read("resources.arsc"), files))
    if not any(k == "MayhemServerURL" for k, _ in meta):
        raise Problem("the APK's settings could not be read")
    if not a.vanilla:  # only the Project Springfield profile hands these to the game (ARC_INIT_META)
        w.put("work-springfield/init-meta.txt", "".join("%s=%s\n" % e for e in meta).encode("utf-8"))
    w.put("tsto.ico", icon_bytes(z, files.get(icon, [])))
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
