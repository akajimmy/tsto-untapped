"""town_from_device.py SRC DST -- turn the client's on-device save (files/save/<id>) into a server town file.

The device file is a 12-byte header -- 4 bytes the client checks, 4 zero bytes, then the length of what
follows as a little-endian 32-bit number -- and then a LandMessage protobuf, which is exactly what the server
keeps in towns/. This strips the header, checks the length, parses the message to prove it is a town, prints a
summary and writes the bare protobuf. SRC is only read; DST must not exist yet.
"""
# This folder has its own re.py (the reverse-engineering helper). Started as a script, Python would put this
# folder first on its search path and that file would hide the standard re module, so the folder is taken off.
import os as _os, sys as _sys
_sys.path[:] = [p for p in _sys.path if _os.path.abspath(p or '.') != _os.path.dirname(_os.path.abspath(__file__))]
import os
import struct
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # the project folder (this file is in tools)
SERVER = os.path.join(HERE, "server")
sys.path.insert(0, SERVER)
sys.path.insert(0, os.path.join(SERVER, "proto"))
from proto import LandData_pb2  # noqa: E402


def main(src, dst):
    data = open(src, "rb").read()
    (n,) = struct.unpack_from("<I", data, 8)
    body = data[12:]
    assert n == len(body), f"header length {n} != body length {len(body)}"
    land = LandData_pb2.LandMessage()
    land.ParseFromString(body)
    ud = land.userData
    print(f"town: id={land.id!r}")
    for f in ("level", "money", "numDonuts", "tutorialComplete"):
        if hasattr(ud, f):
            print(f"  userData.{f} = {getattr(ud, f)}")
    for f in ("buildingData", "characterData", "questData", "roadsData", "riversData", "innerLandData"):
        if hasattr(land, f):
            v = getattr(land, f)
            try:
                print(f"  {f}: {len(v)} entries")
            except TypeError:
                print(f"  {f}: present={land.HasField(f)}")
    if os.path.exists(dst):
        sys.exit(f"{dst} exists; not overwriting")
    open(dst, "wb").write(body)
    print(f"wrote {dst} ({len(body)} bytes)")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
