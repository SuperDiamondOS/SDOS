#!/usr/bin/env python3
"""make_app.py STEAM.BIN OUT.ZIP: Steam as an app for SDOSAppBox (APPBOX INSTALL OUT.ZIP).

The ZIP has the program STEAM.BIN of this expansion and a drawn icon, nothing of Valve's.
The app asks for the permissions, then for the PC that has the client (serve.py)."""
import struct, sys, zipfile, zlib

INI = """ID=org.sdos.steam
NAME=Steam (unofficial)
VERSION=1.1
MAIN_X86_64=STEAM.BIN
ICON=icon.png
TERMINAL=1
"""

def icon(size=64):
    """A game controller, as a PNG. Steam's own picture takes its place once Steam is there."""
    def colour(x, y):
        x, y = (x + .5) * 64 / size, (y + .5) * 64 / size
        near = lambda cx, cy, r: (x - cx) ** 2 + (y - cy) ** 2 <= r * r
        if near(44, 27, 3): return 230, 80, 80
        if near(50, 33, 3): return 90, 200, 120
        if (15 <= x < 27 and 28 <= y < 32) or (19 <= x < 23 and 24 <= y < 36): return 40, 60, 90
        if (14 <= x < 50 and 18 <= y < 42) or near(16, 32, 13) or near(48, 32, 13) or near(12, 43, 7) or near(52, 43, 7): return 225, 232, 240
        return 40, 60, 90
    rows = b"".join(b"\0" + bytes(c for x in range(size) for c in colour(x, y)) for y in range(size))
    part = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0)) + part(b"IDAT", zlib.compress(rows, 9)) + part(b"IEND", b"")

if __name__ == "__main__":
    if len(sys.argv) != 3: sys.exit(__doc__)
    program = open(sys.argv[1], "rb").read()
    with zipfile.ZipFile(sys.argv[2], "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in (("APPBOX.INI", INI.encode()), ("icon.png", icon()), ("STEAM.BIN", program)):
            z.writestr(zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0)), data, zipfile.ZIP_DEFLATED)
    print(sys.argv[2])
