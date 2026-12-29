#!/usr/bin/env python3
"""SDOS_REMOTE_DBG: server for the SDOS remote debugging client.

SDOS connects here when KERNEL.INI contains  remote_debug=HOST[:PORT]
(default port 7777). Standard library only; works with Python 3.6+.

Server (run on the machine named in remote_debug, e.g. my-computer.lan):
    python tools/sdos_remote_dbg.py serve [--port 7777] [--control 7778] [--dir sdos_rdbg]
  - Prints the device console live and appends it to <dir>/console.log.
  - Answers the UDP discovery broadcast (used when HOST does not resolve).
  - Type commands at the prompt (see below), or drive it from another
    terminal with the client commands, which talk to 127.0.0.1:<control>.
  - Serves one device. A second one from another address (such as a virtual
    machine with the same KERNEL.INI) is refused while the first one answers.

Client commands (to a running server):
    python tools/sdos_remote_dbg.py keys "MOUNT DISKS\\n"   type on the device
    python tools/sdos_remote_dbg.py screen                 text console (80x25)
    python tools/sdos_remote_dbg.py shot [file.png]        framebuffer screenshot
    python tools/sdos_remote_dbg.py peek ADDR LEN          hex dump of memory
    python tools/sdos_remote_dbg.py log [--all]            console output since last call
    python tools/sdos_remote_dbg.py run "MOUNT DISKS" [--wait 5]   keys + Enter, then the new output
    python tools/sdos_remote_dbg.py raw "PING"             any protocol line
    python tools/sdos_remote_dbg.py status

Key escapes in KEYS: \\n Enter, \\e Escape, \\b Backspace, \\t Tab, \\xHH.
Firewall: allow inbound TCP and UDP on the port (Windows asks on first run).
"""
import argparse, json, os, re, shutil, socket, struct, sys, threading, time, zlib
from http.server import BaseHTTPRequestHandler, HTTPServer
from socketserver import ThreadingMixIn
from urllib.request import urlopen, Request
from urllib.parse import quote

# ---------------------------------------------------------------- server ---
class Device:
    def __init__(self, out_dir):
        self.out_dir = out_dir
        self.lock = threading.Lock()
        self.sock = None
        self.peer = None
        self.heard = 0                       # when the device last sent something
        self.refused = set()                 # addresses already reported
        self.hello = ""
        self.console = bytearray()           # all console text this run
        self.replies = []                    # (kind, header, payload)
        self.reply_cv = threading.Condition(self.lock)
        self.log_file = open(os.path.join(out_dir, "console.log"), "ab")

    def answers(self, wait=3):
        """Whether the device of now is still there."""
        with self.lock:
            sock, since = self.sock, time.time()
            if not sock:
                return False
        try: self.send("PING")
        except OSError: return False
        while time.time() - since < wait:
            if self.sock is not sock:
                return self.sock is not None
            if self.heard >= since:
                return True
            time.sleep(0.05)
        return False

    def attach(self, sock, peer):
        with self.lock:
            if self.sock:
                try: self.sock.shutdown(socket.SHUT_RDWR); self.sock.close()   # its reader still holds it
                except OSError: pass
            self.sock, self.peer, self.hello = sock, peer, ""
            self.replies = []
            self.heard = time.time()
            self.refused.discard(peer[0])
        say("[rdbg] device connected from %s:%d" % peer)

    def detach(self, sock):
        with self.lock:
            if self.sock is sock:
                self.sock = None
                say("[rdbg] device disconnected")

    def send(self, line):
        with self.lock:
            if not self.sock:
                raise IOError("no device connected")
            self.sock.sendall(line.encode("latin-1") + b"\n")

    def add_console(self, data):
        with self.lock:
            self.console += data
        self.log_file.write(data); self.log_file.flush()
        show(CONTROL.sub("", data.decode("latin-1")))      # nothing that moves or renames this console

    def add_reply(self, kind, header, payload):
        with self.reply_cv:
            self.replies.append((kind, header, payload))
            self.reply_cv.notify_all()

    def request(self, line, kinds, timeout):
        """Send a command and wait for the first reply of one of kinds."""
        with self.reply_cv:
            self.replies = [r for r in self.replies if r[0] not in kinds]
        self.send(line)
        end = time.time() + timeout
        with self.reply_cv:
            while True:
                for i, r in enumerate(self.replies):
                    if r[0] in kinds:
                        return self.replies.pop(i)
                left = end - time.time()
                if left <= 0:
                    raise IOError("timed out waiting for %s" % "/".join(kinds))
                self.reply_cv.wait(left)


CONTROL = re.compile(r"[\x00-\x08\x0b\x0c\x0e-\x1f\x7f-\x9f]")


def show(text):
    """A character that the console cannot show, or a console that is gone, must not end a connection."""
    try:
        code = sys.stdout.encoding or "ascii"
        sys.stdout.write(text.encode(code, "replace").decode(code)); sys.stdout.flush()
    except (OSError, ValueError):
        pass


def say(text):
    show("\n" + text + "\n")


def read_line(f):
    line = f.readline()
    if not line:
        raise EOFError
    return line.rstrip(b"\r\n").decode("latin-1")


BLOCK_MAX = 256 << 20


def read_exact(f, n):
    if not 0 <= n <= BLOCK_MAX:
        raise ValueError("bad block size")
    data = f.read(n)
    if len(data) != n:
        raise EOFError
    return data


def device_reader(dev, sock):
    f = sock.makefile("rb")
    try:
        while True:
            line = read_line(f)
            dev.heard = time.time()
            parts = line.split(" ")
            kind = parts[0]
            if kind == "HELLO":
                dev.hello = line
                say("[rdbg] " + line)
            elif kind == "OUT":
                dev.add_console(read_exact(f, int(parts[1])))
            elif kind in ("TXT", "MEM", "SHOT", "SHOT8"):
                dev.add_reply(kind, parts, read_exact(f, int(parts[-1])))
            elif kind in ("MSG", "ERR"):
                say("[device] " + line)
                dev.add_reply(kind, parts, line[4:].encode("latin-1"))
            else:
                say("[rdbg] unknown message: " + line)
    except (EOFError, OSError, ValueError):
        pass
    finally:
        dev.detach(sock)
        try: sock.close()
        except OSError: pass


def welcome(dev, sock, peer):
    """The same address: it restarted. Another one: only if the first does not answer."""
    if dev.sock is not None and dev.peer[0] != peer[0] and dev.answers():
        if peer[0] not in dev.refused:
            dev.refused.add(peer[0])
            say("[rdbg] refused %s: %s is connected" % (peer[0], dev.peer[0]))
        sock.close()
        return
    dev.attach(sock, peer)
    device_reader(dev, sock)


def png_bytes(width, height, rgb):
    raw = b"".join(b"\x00" + rgb[y * width * 3:(y + 1) * width * 3] for y in range(height))
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def shot_to_png(header, data, path):
    if header[0] == "SHOT8":
        width, height = int(header[1]), int(header[2])
        palette, pixels = data[:768], data[768:]
        lut = [palette[i * 3:i * 3 + 3] for i in range(256)]
        rgb = b"".join(lut[p] for p in pixels)
        with open(path, "wb") as f:
            f.write(png_bytes(width, height, rgb))
        return
    width, height, rs, gs, bs = [int(v) for v in header[1:6]]
    out = bytearray(width * height * 3)
    for i in range(width * height):
        px = struct.unpack_from("<I", data, i * 4)[0]
        out[i * 3] = (px >> rs) & 255
        out[i * 3 + 1] = (px >> gs) & 255
        out[i * 3 + 2] = (px >> bs) & 255
    with open(path, "wb") as f:
        f.write(png_bytes(width, height, bytes(out)))


def hexdump(address, data):
    lines = []
    for o in range(0, len(data), 16):
        row = data[o:o + 16]
        text = "".join(chr(b) if 32 <= b < 127 else "." for b in row)
        lines.append("%016x  %-48s %s" % (address + o, " ".join("%02x" % b for b in row), text))
    return "\n".join(lines)


def perform(dev, command, args):
    """Shared by the prompt and the HTTP control port. Returns text."""
    if command == "keys":
        dev.send("KEYS " + args.get("text", ""))
        return "ok"
    if command == "run":
        start = len(dev.console)
        dev.send("KEYS " + args.get("text", "") + "\\n")
        time.sleep(float(args.get("wait", 3)))
        return dev.console[start:].decode("latin-1")
    if command == "screen":
        return dev.request("SCREEN", ("TXT", "ERR"), 15)[2].decode("latin-1")
    if command == "shot":
        kind, header, data = dev.request("SHOT", ("SHOT", "SHOT8", "ERR"), 120)
        if kind == "ERR":
            return "error: " + data.decode("latin-1")
        # Only into the server's own folder, whoever asks; save_shot() moves it.
        now = time.time()
        path = os.path.join(dev.out_dir, time.strftime("shot-%Y%m%d-%H%M%S", time.localtime(now)) + "-%03d.png" % (now % 1 * 1000))
        shot_to_png(header, data, path)
        return os.path.abspath(path)
    if command == "peek":
        kind, header, data = dev.request("PEEK %s %s" % (args["addr"], args["len"]), ("MEM", "ERR"), 15)
        if kind == "ERR":
            return "error: " + data.decode("latin-1")
        return hexdump(int(header[1], 16), data)
    if command == "raw":
        dev.send(args.get("text", ""))
        return "sent"
    if command == "log":
        since = int(args.get("since", 0))
        return dev.console[since:].decode("latin-1")
    if command == "status":
        return json.dumps({"connected": dev.sock is not None, "peer": dev.peer, "hello": dev.hello,
                           "console_bytes": len(dev.console)})
    raise IOError("unknown command " + command)


def save_shot(result, wanted):
    """Moves a new screenshot to where the person at this end wants it."""
    if not wanted or result.startswith("error:"):
        return result
    return os.path.abspath(shutil.move(result, wanted))


class Threading(ThreadingMixIn, HTTPServer):
    daemon_threads = True


def control_server(dev, port):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass
        def do_POST(self):
            # Pages in a browser can send here too: they cannot set this type without asking first (CORS),
            # and a name that leads to 127.0.0.1 shows in Host.
            host = (self.headers.get("Host") or "").rsplit(":", 1)[0]
            if (self.headers.get("Origin") or host not in ("127.0.0.1", "localhost") or
                    self.headers.get("Content-Type") != "application/json"):
                self.send_response(403); self.send_header("Content-Length", "0"); self.end_headers(); return
            body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
            try:
                req = json.loads(body.decode("utf-8"))
                text = perform(dev, req.pop("command"), req)
                code = 200
            except Exception as e:      # report every failure to the client
                text, code = "error: %s" % e, 500
            data = text.encode("utf-8", "replace")
            self.send_response(code)
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
    Threading(("127.0.0.1", port), Handler).serve_forever()


def discovery_responder(port):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("0.0.0.0", port))
    while True:
        data, addr = s.recvfrom(256)
        if data.startswith(b"SDOS_RDBG?"):
            mine = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            try:
                mine.connect((addr[0], port)); ip = mine.getsockname()[0]
            finally:
                mine.close()
            s.sendto(("SDOS_RDBG " + ip).encode(), addr)
            say("[rdbg] answered discovery from %s" % addr[0])


def prompt_loop(dev):
    help_text = ("commands: keys TEXT | run TEXT | screen | shot [file] | peek ADDR LEN | "
                 "raw LINE | status | quit   (plain text without a command = run)")
    say(help_text)
    for line in sys.stdin:
        line = line.rstrip("\n")
        if not line:
            continue
        word, _, rest = line.partition(" ")
        try:
            if word == "quit":
                os._exit(0)
            elif word == "keys": print(perform(dev, "keys", {"text": rest}))
            elif word == "screen": print(perform(dev, "screen", {}))
            elif word == "shot": print(save_shot(perform(dev, "shot", {}), rest))
            elif word == "peek":
                a, n = rest.split(); print(perform(dev, "peek", {"addr": a, "len": n}))
            elif word == "raw": print(perform(dev, "raw", {"text": rest}))
            elif word == "status": print(perform(dev, "status", {}))
            elif word == "run": dev.send("KEYS " + rest + "\\n")
            elif word == "help": print(help_text)
            else: dev.send("KEYS " + line + "\\n")
        except Exception as e:
            print("error:", e)


def serve(args):
    os.makedirs(args.dir, exist_ok=True)
    dev = Device(args.dir)
    threading.Thread(target=control_server, args=(dev, args.control), daemon=True).start()
    try:
        threading.Thread(target=discovery_responder, args=(args.port,), daemon=True).start()
    except OSError as e:
        say("[rdbg] UDP discovery unavailable: %s" % e)
    listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind(("0.0.0.0", args.port))
    listener.listen(4)
    say("[rdbg] listening on TCP/UDP %d, control on 127.0.0.1:%d, logs in %s" %
        (args.port, args.control, os.path.abspath(args.dir)))
    if sys.stdin and sys.stdin.isatty():
        threading.Thread(target=prompt_loop, args=(dev,), daemon=True).start()
    while True:
        sock, peer = listener.accept()
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        threading.Thread(target=welcome, args=(dev, sock, peer), daemon=True).start()

# ---------------------------------------------------------------- client ---
def call(port, **req):
    data = json.dumps(req).encode()
    r = Request("http://127.0.0.1:%d/" % port, data=data, method="POST", headers={"Content-Type": "application/json"})
    try:
        with urlopen(r, timeout=180) as resp:
            return resp.read().decode("utf-8", "replace")
    except Exception as e:
        body = getattr(e, "read", None)
        return body().decode("utf-8", "replace") if body else "error: %s" % e


def main():
    p = argparse.ArgumentParser(description="SDOS remote debugging server and client")
    p.add_argument("--control", type=int, default=7778, help="local control port")
    sub = p.add_subparsers(dest="cmd")
    s = sub.add_parser("serve"); s.add_argument("--port", type=int, default=7777); s.add_argument("--dir", default="sdos_rdbg")
    k = sub.add_parser("keys"); k.add_argument("text")
    r = sub.add_parser("run"); r.add_argument("text"); r.add_argument("--wait", type=float, default=3)
    sub.add_parser("screen")
    sh = sub.add_parser("shot"); sh.add_argument("file", nargs="?")
    pk = sub.add_parser("peek"); pk.add_argument("addr"); pk.add_argument("len")
    lg = sub.add_parser("log"); lg.add_argument("--all", action="store_true")
    rw = sub.add_parser("raw"); rw.add_argument("text")
    sub.add_parser("status")
    a = p.parse_args()
    if a.cmd == "serve" or a.cmd is None:
        if a.cmd is None:
            a.port, a.dir = 7777, "sdos_rdbg"
        serve(a); return
    if a.cmd == "log":
        mark = os.path.join(os.path.expanduser("~"), ".sdos_rdbg_logpos")
        since = 0
        if not a.all and os.path.exists(mark):
            since = int(open(mark).read() or 0)
        text = call(a.control, command="log", since=since)
        st = json.loads(call(a.control, command="status") or "{}")
        if st.get("console_bytes", 0) < since:      # server restarted
            text = call(a.control, command="log", since=0)
        open(mark, "w").write(str(st.get("console_bytes", 0)))
        sys.stdout.write(text); return
    req = {"command": a.cmd}
    if a.cmd in ("keys", "raw"): req["text"] = a.text
    if a.cmd == "run": req["text"], req["wait"] = a.text, a.wait
    if a.cmd == "peek": req["addr"], req["len"] = a.addr, a.len
    result = call(a.control, **req)
    print(save_shot(result, a.file) if a.cmd == "shot" else result)


if __name__ == "__main__":
    main()
