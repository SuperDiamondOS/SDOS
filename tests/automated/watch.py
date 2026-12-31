"""Watching the tests: a live page while they run, and a video with the log for afterwards.

Both only look. The pictures come over a connection to QEMU of their own, so the tests do not notice, and nothing that
goes wrong here makes a test fail.

replay/replay.mp4    the screen, in real time
replay/log.log       the log, each line with the time of day and the seconds since the start (the time in the video)
replay/replay.html   shows both together, with a time slider; opens from the folder without a server
"""
import http.server
import json
import os
import re
import shutil
import socket
import subprocess
import tempfile
import threading
import time
import traceback
import zipfile
from pathlib import Path

import numpy

import screen

PAGES = Path(__file__).resolve().parent / 'pages'
RATE = 10                       # pictures a second, in the video and at most live
WIDTH, HEIGHT = 800, 600        # of the video: SDOS changes between 720x400 and 640x480, a video cannot
VIEWERS = 40                    # requests answered at the same time
LINES = 2000                    # lines of the log in one answer
TUNNEL_WAIT = 40


class Eyes:
    """The screen of whatever machine runs at the moment."""
    def __init__(self, folder):
        self.path = Path(folder) / 'screen.ppm'
        self.machine = self.channel = self.stream = None

    def close(self):
        for thing in (self.stream, self.channel):
            if thing:
                thing.close()
        self.machine = self.channel = self.stream = None

    def command(self, name, **arguments):
        self.channel.sendall(json.dumps({'execute': name, 'arguments': arguments}).encode() + b'\n')
        while True:
            line = self.stream.readline()
            if not line:
                raise OSError('QEMU has ended')
            answer = json.loads(line)
            if 'error' in answer:
                raise OSError(str(answer['error'].get('desc')))
            if 'return' in answer:
                return

    def look(self, machine):
        """An RGB picture, or None while no machine runs."""
        try:
            if machine is None or not machine.running():
                self.close()
                return None
            if self.machine is not machine:
                self.close()
                self.channel = socket.socket(socket.AF_UNIX)
                self.channel.settimeout(10)
                self.channel.connect(str(machine.folder / 'watch'))
                self.stream = self.channel.makefile('rb')
                self.stream.readline()
                self.command('qmp_capabilities')
                self.machine = machine
            self.command('screendump', filename=str(self.path))
            return screen.read_ppm(self.path)
        except (OSError, ValueError, AttributeError):       # it was switched off in between
            self.close()
            return None


def fit(picture):
    """The picture in the middle of one of the size of the video. A larger one loses rows and columns."""
    canvas = numpy.zeros((HEIGHT, WIDTH, 3), dtype=numpy.uint8)
    if picture is not None:
        step = max(1, -(-picture.shape[0] // HEIGHT), -(-picture.shape[1] // WIDTH))
        picture = picture[::step, ::step]
        top, left = (HEIGHT - picture.shape[0]) // 2, (WIDTH - picture.shape[1]) // 2
        canvas[top:top + picture.shape[0], left:left + picture.shape[1]] = picture
    return canvas.tobytes()


class Handler(http.server.BaseHTTPRequestHandler):
    """Four fixed addresses, GET only. Nothing a viewer sends goes anywhere: not to the machine, not to a file."""
    server_version, sys_version = 'SDOS', ''
    protocol_version = 'HTTP/1.1'
    timeout = 20

    def log_message(self, *_):
        pass

    def answer(self, code, kind, body):
        self.send_response(code)
        for name, value in (('Content-Type', kind), ('Content-Length', str(len(body))), ('Cache-Control', 'no-store'),
                            ('X-Content-Type-Options', 'nosniff'), ('Referrer-Policy', 'no-referrer'),
                            ('X-Robots-Tag', 'noindex'),
                            ('Content-Security-Policy', "default-src 'none'; img-src 'self'; connect-src 'self'; "
                             "style-src 'unsafe-inline'; script-src 'unsafe-inline'; frame-ancestors 'none'")):
            self.send_header(name, value)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        watch, (path, _, query) = self.server.watch, self.path.partition('?')
        if not self.server.places.acquire(blocking=False):
            return self.answer(503, 'text/plain', b'Too many viewers')
        try:
            if path == '/':
                self.answer(200, 'text/html; charset=utf-8', watch.live_page)
            elif path == '/state':
                after = re.fullmatch(r'after=(\d{1,9})', query)
                self.answer(200, 'application/json', json.dumps(watch.state(int(after[1]) if after else 0)).encode())
            elif path == '/screen.png':
                self.answer(200, 'image/png', watch.png())
            elif path == '/log.log':
                self.answer(200, 'text/plain; charset=utf-8', watch.text().encode(errors='replace'))
            else:
                self.answer(404, 'text/plain', b'Not found')
        except OSError:                     # the viewer has left
            self.close_connection = True
        finally:
            self.server.places.release()


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, port, watch):
        super().__init__(('127.0.0.1', port), Handler)
        self.watch, self.places = watch, threading.BoundedSemaphore(VIEWERS)

    def handle_error(self, *_):
        pass


class Watch:
    def __init__(self, report, title, *, replay=False, live=None, tunnel=False):
        """live is the port of the live page (0 picks one), tunnel makes it public."""
        self.report, self.title = report, title
        self.start, self.day = time.monotonic(), time.time()
        self.lock, self.stopped = threading.Lock(), threading.Event()
        self.lines, self.checks, self.running = [], [], None
        self.picture, self.number = None, 0
        self.drawn = -1, b''
        self.server = self.tunnel = self.address = self.encoder = self.problems = self.raw = None
        self.home = str(Path.home())
        self.folder = Path(report.folder) / 'replay' if replay else None
        report.watch = self
        if replay:
            self.folder.mkdir(parents=True, exist_ok=True)
            self.raw = open(self.folder / 'log.log', 'w', encoding='utf-8', errors='replace', buffering=1)
            self.start_encoder()
        if live is not None or tunnel:
            self.live_page = (PAGES / 'live.html').read_bytes()
            self.server = Server(live or 0, self)
            threading.Thread(target=self.server.serve_forever, daemon=True).start()
            report.log('Live view on this computer: http://127.0.0.1:%d/' % self.server.server_port)
        self.thread = threading.Thread(target=self.follow, daemon=True)
        self.thread.start()
        if tunnel:
            self.start_tunnel()

    def now(self):
        return time.monotonic() - self.start

    # --- what the report tells

    def log(self, text):
        """The name of the user of this computer is nobody's business: the home folder becomes ~."""
        text = str(text)
        if len(self.home) > 1:
            text = text.replace(self.home, '~')
        now = self.now()
        clock = time.strftime('%H:%M:%S', time.localtime(self.day + now)) + '.%03d' % ((self.day + now) % 1 * 1000)
        with self.lock:
            for line in text.split('\n'):
                self.lines.append((round(now, 2), line))
                if self.raw:
                    self.raw.write('%s %9.3f  %s\n' % (clock, now, line))

    def check_starts(self, group, name):
        self.running = {'at': round(self.now(), 2), 'group': group, 'name': name}

    def check_ends(self, ok):
        with self.lock:
            if self.running:
                self.checks.append({**self.running, 'end': round(self.now(), 2), 'ok': ok})
            self.running = None

    # --- the picture

    def follow(self):
        shared = '/dev/shm' if os.access('/dev/shm', os.W_OK) else None
        try:
            with tempfile.TemporaryDirectory(prefix='sdos-watch-', dir=shared) as folder:
                self.look_until_stopped(Eyes(folder))
        except Exception:
            self.report.log('The live view and the video end here:\n' + traceback.format_exc())

    def look_until_stopped(self, eyes):
        frame, frames, last = fit(None), 0, None
        while not self.stopped.is_set():
            began = self.now()
            picture = eyes.look(self.report.machine)
            content = None if picture is None else (picture.shape, picture.tobytes())
            if content != last:
                last, frame = content, fit(picture)
                with self.lock:
                    self.picture, self.number = picture, self.number + 1
            # As many as the time asks for: after a pause the newest picture fills the gap.
            while self.encoder and frames < began * RATE:
                frames += 1
                self.encode(frame)
            # At most a quarter of the time is spent on looking.
            spent = self.now() - began
            self.stopped.wait(max(1 / RATE - spent, 3 * spent if spent > .025 else 0))
        eyes.close()

    # --- the video

    def start_encoder(self):
        program = shutil.which('ffmpeg')
        if not program:
            self.report.log('No video: ffmpeg is not installed.')
            return
        self.problems = open(self.folder / 'ffmpeg.txt', 'wb')
        # Matroska can be read even if the end is missing; finish_video() makes an MP4 of it.
        self.encoder = subprocess.Popen(
            ['nice', '-n', '10', program, '-hide_banner', '-loglevel', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgb24',
             '-s', '%dx%d' % (WIDTH, HEIGHT), '-r', str(RATE), '-i', '-', '-an', '-c:v', 'libx264', '-preset', 'veryfast',
             '-threads', '1', '-crf', '26', '-pix_fmt', 'yuv420p', '-g', str(RATE * 5), str(self.folder / 'replay.mkv')],
            stdin=subprocess.PIPE, stdout=self.problems, stderr=self.problems)

    def encode(self, frame):
        try:
            self.encoder.stdin.write(frame)
        except OSError:
            self.encoder.kill()
            self.encoder.wait()
            self.encoder = None
            self.report.log('The video ended too early: ' + self.encoder_problem())

    def encoder_problem(self):
        self.problems.flush()
        return (self.folder / 'ffmpeg.txt').read_text(errors='replace').strip()[-500:] or 'ffmpeg gave no reason'

    def finish_video(self):
        if self.encoder:
            try:
                self.encoder.stdin.close()
            except OSError:
                pass
            self.encoder.wait(120)
        source, target = self.folder / 'replay.mkv', self.folder / 'replay.mp4'
        if source.exists():
            done = subprocess.run([shutil.which('ffmpeg'), '-hide_banner', '-loglevel', 'error', '-y', '-i', str(source),
                                   '-c', 'copy', '-movflags', '+faststart', str(target)], stdin=subprocess.DEVNULL,
                                  stdout=self.problems, stderr=self.problems, timeout=300)
            if done.returncode == 0:
                source.unlink()
            else:
                self.report.log('No MP4: ' + self.encoder_problem())
        self.problems.close()
        if not (self.folder / 'ffmpeg.txt').stat().st_size:
            (self.folder / 'ffmpeg.txt').unlink()

    def write_page(self):
        data = {'title': self.title, 'day': self.day, 'seconds': round(self.now(), 2), 'lines': self.lines, 'checks': self.checks}
        # Inside a script element only "<" can end it; as \u003c it is the same to JSON.
        text = json.dumps(data, ensure_ascii=True).replace('<', '\\u003c')
        page = (PAGES / 'replay.html').read_text(encoding='utf-8')
        (self.folder / 'replay.html').write_text(page.replace('"REPLAY DATA"', text), encoding='utf-8')

    # --- the live page

    def state(self, after):
        with self.lock:
            lines = self.lines[after:]
            if len(lines) > LINES:              # someone who comes late gets the end
                after, lines = len(self.lines) - LINES, lines[-LINES:]
            running = self.running
            return {'title': self.title, 'seconds': round(self.now(), 1), 'picture': self.number if self.picture is not None else 0,
                    'next': after + len(lines), 'lines': lines, 'check': running and [running['group'], running['name']],
                    'passed': sum(c['ok'] for c in self.checks), 'failed': sum(not c['ok'] for c in self.checks)}

    def png(self):
        """Made only when somebody looks, and once for all of them."""
        with self.lock:
            picture, number = self.picture, self.number
            if self.drawn[0] == number:
                return self.drawn[1]
        data = screen.png(picture if picture is not None else numpy.zeros((400, 720, 3), dtype=numpy.uint8), 1)
        with self.lock:
            self.drawn = number, data
        return data

    def text(self):
        with self.lock:
            return ''.join('%9.2f  %s\n' % line for line in self.lines)

    # --- the way out: a "quick tunnel" of Cloudflare, without an account; it ends with the tests

    def start_tunnel(self):
        program = os.environ.get('CLOUDFLARED') or shutil.which('cloudflared')
        if not program or not os.path.isfile(program):
            self.report.log('No public live view: cloudflared is not installed.')
            return
        found, last = threading.Event(), []

        def read(stream):                       # to the end, or cloudflared would wait for us
            for line in stream:
                address = re.search(r'https://[a-z0-9]+(?:-[a-z0-9]+)+\.trycloudflare\.com\b', line)
                last[:] = last[-4:] + [line.strip()]
                if address and not found.is_set():
                    self.address = address[0]
                    found.set()
            stream.close()
        try:
            # --config: a tunnel of your own on this computer is not touched.
            self.tunnel = subprocess.Popen(
                [program, 'tunnel', '--config', os.devnull, '--no-autoupdate', '--protocol', 'http2', '--url',
                 'http://127.0.0.1:%d' % self.server.server_port], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT, text=True, errors='replace',
                env={k: v for k, v in os.environ.items() if k in ('PATH', 'HOME', 'LANG', 'TMPDIR')})
        except OSError as error:
            self.report.log('No public live view: %s' % error)
            return
        threading.Thread(target=read, args=(self.tunnel.stdout,), daemon=True).start()
        end = time.time() + TUNNEL_WAIT
        while not found.wait(.2) and self.tunnel.poll() is None and time.time() < end:
            pass
        if found.is_set():
            line = '=' * 70
            self.report.log('%s\nLIVE VIEW (anyone with this address can watch, nobody can type; it ends with the tests):\n%s\n%s' % (
                line, self.address, line))
        else:
            self.report.log('No public live view: ' + (' | '.join(last) or 'cloudflared gave no address'))
            self.stop_tunnel()

    def stop_tunnel(self):
        if self.tunnel:
            self.tunnel.terminate()
            try:
                self.tunnel.wait(10)
            except subprocess.TimeoutExpired:
                self.tunnel.kill()
                self.tunnel.wait()
            self.tunnel = None

    # --- the end

    def close(self):
        self.stopped.set()
        self.thread.join(30)
        self.stop_tunnel()
        if self.server:
            self.server.shutdown()
            self.server.server_close()
        if self.folder:
            try:
                if self.problems:
                    self.finish_video()
                self.write_page()
            except (OSError, subprocess.SubprocessError) as error:
                self.report.log('The replay is not complete: %s' % error)
            with self.lock:
                self.raw.close()
                self.raw = None
            if os.environ.get('GITHUB_ACTIONS') != 'true':          # GitHub packs the folder itself
                with zipfile.ZipFile(self.folder.with_suffix('.zip'), 'w', zipfile.ZIP_DEFLATED) as pack:
                    for path in sorted(self.folder.iterdir()):
                        pack.write(path, path.name)
        self.report.watch = None
        if self.folder:
            self.report.log('Replay: %s' % (self.folder / 'replay.html'))
