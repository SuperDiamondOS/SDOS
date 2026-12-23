CPython 3.13 for SDOS

PYTHON3 file.py [arguments]     run a script
PYTHON3 -c "print(1 + 1)"       run a line
PYTHON3                         interactive

The standard library is lib/python313.zip. Put your own pure Python packages into
lib/python3.13/site-packages, or next to your script.

SDOS modules: sdos (system information, console, keys), serial (USB serial ports,
like pyserial), native (example). Read them inside python313.zip.

Not available: compiled extension files (.so), ssl, zlib/bz2/lzma compression,
ctypes, sqlite3, curses, tkinter, pygame and multiprocessing. Threads, asyncio,
sockets (IPv4), subprocess and files work. PYTHON (SDPython) has tkinter and
pygame subsets.
