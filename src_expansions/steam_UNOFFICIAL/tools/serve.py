#!/usr/bin/env python3
"""serve.py FOLDER [PORT]: offers a folder made by mkroot.sh to "STEAM INSTALL http://THIS-PC:PORT" (default 8000).
Everybody in your network can read it while this runs: do not use a folder in which somebody signed in to Steam."""
import http.server, os, re, sys, urllib.parse

root = os.path.realpath(sys.argv[1]) if len(sys.argv) > 1 else sys.exit(__doc__)
port = int(sys.argv[2]) if len(sys.argv) > 2 else 8000
if not os.path.isfile(root + "/steam/steamrt64/steam"): sys.exit("this is not a folder from mkroot.sh")
if os.path.exists(root + "/steam/config/loginusers.vdf"): sys.exit("somebody signed in to Steam in this folder: make a new one")

try:
    import ctypes, subprocess, tempfile
    with tempfile.TemporaryDirectory() as d:
        open(d + "/f.c", "w").write("unsigned fnv(const unsigned char* b, unsigned long n) { unsigned h = 2166136261u; while (n--) h = (h ^ *b++) * 16777619u; return h; }")
        subprocess.run(["gcc", "-O2", "-shared", "-fPIC", "-o", d + "/f.so", d + "/f.c"], check=True)
        lib = ctypes.CDLL(d + "/f.so")
    lib.fnv.argtypes = [ctypes.c_char_p, ctypes.c_ulong]; lib.fnv.restype = ctypes.c_uint
    def fnv(b): return lib.fnv(b, len(b))
except Exception:
    print("no gcc: the checksums take some minutes")
    def fnv(b):
        h = 2166136261
        for x in b: h = (h ^ x) * 16777619 & 0xffffffff
        return h

lines = []; total = 0
for folder, _, names in sorted(os.walk(root)):
    for n in sorted(names):
        p = os.path.join(folder, n); b = open(p, "rb").read(); total += len(b)
        lines.append("%08x %d /%s\n" % (fnv(b), len(b), os.path.relpath(p, root)))
manifest = "".join(lines).encode()


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        name = urllib.parse.unquote(self.path)
        if name == "/MANIFEST": return self.answer(200, manifest)
        p = os.path.realpath(root + name)
        if not p.startswith(root + os.sep) or not os.path.isfile(p): return self.answer(404, b"")
        size = os.path.getsize(p); m = re.fullmatch(r"bytes=(\d+)-(\d+)", self.headers.get("Range", ""))
        with open(p, "rb") as f:
            if not m: return self.answer(200, f.read())
            first, last = int(m.group(1)), min(int(m.group(2)), size - 1); f.seek(first)
            self.answer(206, f.read(max(0, last - first + 1)), "bytes %d-%d/%d" % (first, last, size))

    def answer(self, code, body, area=None):
        self.send_response(code); self.send_header("Content-Length", str(len(body)))
        if area: self.send_header("Content-Range", area)
        self.end_headers(); self.wfile.write(body)

    def log_message(self, *a): pass


print("%d files, %d MiB. In SDOS: STEAM INSTALL http://THIS-PC:%d" % (len(lines), total >> 20, port), flush=True)
http.server.ThreadingHTTPServer(("", port), Handler).serve_forever()
