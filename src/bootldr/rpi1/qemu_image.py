"""Wrap the unmodified Pi loader for QEMU's Linux/uImage boot handoff.

QEMU -kernel loads a raw ARM blob at 0x10000, unlike Pi firmware's 0x8000.
The uImage load/entry fields fix that without changing the physical SD image.
"""
from pathlib import Path
import struct
import sys
import zlib
payload = Path(sys.argv[1]).read_bytes()
header = struct.pack('>7I4B32s', 0x27051956, 0, 0, len(payload), 0x8000, 0x8000,
                     zlib.crc32(payload), 5, 2, 2, 0, b'SDOS Pi 1 loader')
header = header[:4] + struct.pack('>I', zlib.crc32(header)) + header[8:]
Path(sys.argv[2]).write_bytes(header + payload)
