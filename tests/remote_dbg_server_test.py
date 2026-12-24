"""tools/sdos_remote_dbg.py: one device at a time, and nobody pushes out one that answers."""
import os, socket, subprocess, sys, tempfile, threading, time
TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "sdos_remote_dbg.py")


def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


class Fake:
    """An SDOS that connects from an address of its own."""
    def __init__(self, port, address, answering=True, text=b""):
        self.s = socket.socket(); self.s.bind((address, 0)); self.s.connect(("127.0.0.1", port))
        self.open, self.answering = True, answering
        self.s.sendall(b"HELLO SDOS-RDBG 1 " + address.encode() + b"\n" + (b"OUT %d\n" % len(text) + text if text else b""))
        threading.Thread(target=self.read, daemon=True).start()
    def read(self):
        try:
            f = self.s.makefile("rb")
            for line in f:
                if self.answering and line.strip() == b"PING": self.s.sendall(b"MSG PONG\n")
        except OSError: pass
        self.open = False


def main():
    port, control = free_port(), free_port()
    env = dict(os.environ, PYTHONIOENCODING="cp1252:strict")
    with tempfile.TemporaryDirectory() as folder:
        server = subprocess.Popen([sys.executable, TOOL, "--control", str(control), "serve", "--port", str(port), "--dir", folder],
                                  env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE)
        output = []; threading.Thread(target=lambda: output.extend(server.stdout), daemon=True).start()
        def status(): return subprocess.run([sys.executable, TOOL, "--control", str(control), "status"], stdout=subprocess.PIPE).stdout.decode()
        failed = 0
        def check(name, good):
            nonlocal failed; failed += not good; print("ok  " if good else "FAIL", name)
        try:
            for _ in range(50):
                if '"connected"' in status(): break
                time.sleep(.1)
            first = Fake(port, "127.0.0.1", text=bytes(range(128, 256))); time.sleep(.5)
            check("text that the console cannot show", first.open and '"console_bytes": 128' in status())
            for _ in range(3):
                second = Fake(port, "127.0.0.2"); time.sleep(.6)
                check("another address is refused", first.open and not second.open and "127.0.0.1" in status())
            check("reported once", sum(b"refused 127.0.0.2" in l for l in output) == 1)
            again = Fake(port, "127.0.0.1"); time.sleep(.6)
            check("the same address replaces", again.open and not first.open)
            again.answering = False
            other = Fake(port, "127.0.0.2"); time.sleep(4)
            check("another address replaces one that is silent", other.open and not again.open and "127.0.0.2" in status())
            other.s.shutdown(socket.SHUT_RDWR); time.sleep(.5)
            last = Fake(port, "127.0.0.1"); time.sleep(.5)
            check("free after a disconnect", last.open and "127.0.0.1" in status())
        finally:
            server.terminate(); server.wait()
    print("failed:", failed); return failed != 0


if __name__ == "__main__": sys.exit(main())