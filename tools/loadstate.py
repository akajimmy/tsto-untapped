"""loadstate.py -- what a town load is waiting for, read from a running game.

    py tools\\loadstate.py PID LOG

Read only: the process is opened for reading memory and nothing else, so the game is not changed or paused.
LOG is the log of that same run; its "image libscorpio.so at ADDRESS" line gives the image address.

Printed: the ReadLand task's flags, the download manager's flags and stage, and every content package that is not
in state 3 (counted as present by 0x72de18). Names and numbers only, nothing from the town or the login.
"""
import collections
import ctypes
import re
import struct
import sys
from ctypes import wintypes

PROCESS_VM_READ = 0x10
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = wintypes.HANDLE
k32.ReadProcessMemory.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t,
                                  ctypes.POINTER(ctypes.c_size_t)]


class Game:
    def __init__(self, pid, base):
        self.base = base
        self.h = k32.OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
        if not self.h:
            raise SystemExit(f"cannot open process {pid}: error {ctypes.get_last_error()}")

    def read(self, at, n):
        buf = ctypes.create_string_buffer(n)
        got = ctypes.c_size_t()
        if not at or not k32.ReadProcessMemory(self.h, at, buf, n, ctypes.byref(got)) or got.value != n:
            return None
        return buf.raw

    def num(self, at, fmt):
        b = self.read(at, struct.calcsize(fmt))
        return struct.unpack(fmt, b)[0] if b else None

    def u8(self, at):
        return self.num(at, "<B")

    def u32(self, at):
        return self.num(at, "<I")

    def u64(self, at):
        return self.num(at, "<Q") or 0

    def text(self, at):
        """The game's string: begin pointer at +0; short ones live inside the object at +9."""
        p = self.u64(at)
        out = b""
        while p and len(out) < 200:
            b = self.read(p + len(out), 1)
            if not b or b == b"\0":
                break
            out += b
        return out.decode("latin1")


def bits(v):
    return "none" if not v else " ".join(str(i) for i in range(32) if v >> i & 1)


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    log = open(sys.argv[2], encoding="latin1").read()
    m = re.search(r"image\s+libscorpio\.so at ([0-9A-Fa-f]+)", log)
    if not m:
        raise SystemExit("no image address in the log")
    g = Game(int(sys.argv[1]), int(m.group(1), 16))
    b = g.base

    state = g.u64(b + 0x1AEA620)
    print("game state flags (+0xe4):", bits(g.u32(state + 0xE4)), "| +0xfa", g.u8(state + 0xFA), "+0xfb", g.u8(state + 0xFB))

    handler = g.u64(b + 0x1AE10D0)
    task = g.u64(handler + 0x38) if handler else 0
    if task:
        f = g.read(task + 0x90, 0x10)
        print(f"ReadLand task: error {f[0]}, town accepted {f[1]}, waiting for settings {f[2]}, skip {f[3]}, "
              f"loader started {f[4]}, +0x98 {struct.unpack('<I', f[8:12])[0]}, +0x9c {struct.unpack('<I', f[12:16])[0]}")
    else:
        print("ReadLand task: none active")

    loader = g.u64(b + 0x1ADF8B0)
    if loader:
        print(f"loader: done {g.u8(loader + 0x138)}, task list {'yes' if g.u64(loader + 0x140) else 'no'}")

    dlc = g.u64(b + 0x1ADF010)
    if not dlc:
        print("download manager: not made yet")
        return
    print(f"download manager: flags {bits(g.u32(dlc + 0x6C))} | stage (+0x78) {g.u32(dlc + 0x78)}, +0x68 {g.u32(dlc + 0x68)}, "
          f"+0x70 {g.u32(dlc + 0x70)}")
    q0, q1 = g.u64(dlc + 0x130), g.u64(dlc + 0x138)
    print(f"download queue: {q1 - q0} bytes")
    for at in (0x188, 0x1D0, 0x1E8, 0x200):
        first, last = g.u64(dlc + at), g.u64(dlc + at + 8)
        n = (last - first) // 0x98 if last >= first else -1
        print(f"packages at +{at:#x}: {n}")
        if n <= 0 or n > 20000:
            continue
        states = collections.Counter()
        for i in range(n):
            e = first + i * 0x98
            s = g.u32(e + 0x90)
            states[s] += 1
            if s != 3 and states[s] <= 25:
                print(f"   state {s}: {g.text(e)} | {g.text(e + 0x18)} | size {g.u32(e + 0x78)}")
        print("   states:", dict(states))


if __name__ == "__main__":
    main()
