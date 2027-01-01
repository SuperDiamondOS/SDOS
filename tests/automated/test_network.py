"""Network: the computer that runs the tests, then the real internet."""
import http.server
import socket
import threading
import time

from session import Crash, Ended, Failure


def patient(s, action):
    """The internet has short gaps. SDOS has failed only if three tries in a minute fail; the log shows each of them."""
    for wait in (10, 30):
        try:
            return action(s)
        except (Crash, Ended):
            raise
        except Failure as error:
            s.report.log('    %s' % error)
            s.report.log('    (next try in %d s)' % wait)
            time.sleep(wait)
    return action(s)


def ping(s):
    s.command('NET PING -n 2 10.0.2.2', seconds=60)
    output = '\n'.join(s.machine.text).lower()
    if 'reply' not in output and 'ms' not in output:
        raise Failure('No answer to the ping.')


def dns(s):
    output = s.command('NET DNS example.com', seconds=60)
    s.number(r'(\d+\.\d+\.\d+\.\d+)', output)


def web(s):
    s.command('CURL -L http://example.com', 'Example Domain', seconds=90)


def secure_web(s):
    s.command('CURL -L https://example.com', 'Example Domain', seconds=180)


def download(s):
    s.command('CURL -o /home/automated/DATA.JS %s/DATA.JS' % s.address, seconds=60)
    s.command('DIR ~', 'DATA.JS')


class Server6(http.server.ThreadingHTTPServer):
    address_family = socket.AF_INET6


class Page(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        text = b'Hello over IPv6\n'
        self.send_response(200)
        self.send_header('Content-Length', str(len(text)))
        self.end_headers()
        self.wfile.write(text)

    def log_message(self, *_):
        pass


def ipv6(s):
    """In QEMU's network this computer is fec0::2, which leads to ::1 here."""
    s.command('NET PING -n 2 fec0::2', 'Reply from fec0::2', seconds=60)
    server = Server6(('::1', 0), Page)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        s.command('CURL http://[fec0::2]:%d/' % server.server_port, 'Hello over IPv6', seconds=60)
    finally:
        server.shutdown()
        server.server_close()
    s.command('NET DEBUG', 'IPv6 gateway: fe80::2', seconds=30)


def missing_page(s):
    s.command('CURL %s/not-there -v' % s.address, '404', seconds=60)


def run(s, r):
    r.section('Network')
    r.check('Ping', ping, s)
    r.check('IPv6: ping and web', ipv6, s)
    r.check('DNS', patient, s, dns)
    r.check('http://example.com', patient, s, web)
    r.check('https://example.com', patient, s, secure_web)
    r.check('Download a file', download, s)
    r.check('Missing page gives 404', missing_page, s)
