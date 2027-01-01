"""A QEMU virtual machine: start, keyboard, mouse, screen. Controlled through QMP, QEMU's own protocol."""
import fcntl
import json
import os
import re
import shutil
import socket
import subprocess
import time
from pathlib import Path

import screen

# Any of these on the screen is a failure, whatever is being tested at that moment.
CRASHES = [re.compile(p) for p in (
    r'\*\*\* .*crashed', r'App crashed', r'SDOS_CPU_EXCEPTION', r'kernel halted', r'Boot stage halted',
    r'KERNEL PANIC', r'login remains locked', r'SDOS_BOOT_ERROR', r'System halted')]

KEYS = {' ': 'spc', '-': 'minus', '=': 'equal', '/': 'slash', '.': 'dot', ',': 'comma', ';': 'semicolon',
        "'": 'apostrophe', '[': 'bracket_left', ']': 'bracket_right', '\\': 'backslash', '`': 'grave_accent',
        '\n': 'ret', '\t': 'tab'}
SHIFTED = {'_': 'minus', '+': 'equal', '?': 'slash', '>': 'dot', '<': 'comma', ':': 'semicolon', '"': 'apostrophe',
           '{': 'bracket_left', '}': 'bracket_right', '|': 'backslash', '~': 'grave_accent', '!': '1', '@': '2',
           '#': '3', '$': '4', '%': '5', '^': '6', '&': '7', '*': '8', '(': '9', ')': '0'}


def crash_name(line):
    """The same for every view of one crash. While the screen scrolls, a line can be there twice, once cut off."""
    found = re.search(r'\*\*\* .*\(pid \d+\) crashed', line)
    return found[0] if found else line


class Failure(Exception):
    """A test did not get what it expected."""


class Crash(Failure):
    """A crash report or a kernel exception is on the screen."""


class Ended(Failure):
    """The machine is not running any more."""


KVM = '/dev/kvm'
KVM_GET_API_VERSION, KVM_CREATE_VM = 0xAE00, 0xAE01


def kvm_problem():
    """Why KVM cannot be used, or None. Makes an empty virtual machine: the device alone proves nothing."""
    if not os.path.exists(KVM):
        return 'there is no ' + KVM
    try:
        device = os.open(KVM, os.O_RDWR | os.O_CLOEXEC)
    except OSError as error:
        return '%s cannot be opened: %s' % (KVM, error.strerror)
    try:
        version = fcntl.ioctl(device, KVM_GET_API_VERSION, 0)
        if version != 12:
            return 'KVM has the unknown version %d' % version
        os.close(fcntl.ioctl(device, KVM_CREATE_VM, 0))
    except OSError as error:
        return 'KVM cannot make a virtual machine: ' + error.strerror
    finally:
        os.close(device)
    return None


def processor():
    with open('/proc/cpuinfo') as info:
        return next((line.split(':', 1)[1].strip() for line in info if line.startswith('model name')), 'unknown')


chosen = None


def accelerator(log=print):
    """KVM if it works, otherwise TCG, the emulator of QEMU. ACCEL=tcg or ACCEL=kvm decides it by hand."""
    global chosen
    if chosen is None:
        problem, wanted = kvm_problem(), os.environ.get('ACCEL', '')
        log('    /dev/kvm: ' + ('available and usable' if problem is None else 'not usable, ' + problem))
        # On the computers of GitHub the user may use sudo, but not KVM. On your own computer this changes nothing.
        if problem and os.path.exists(KVM) and os.environ.get('GITHUB_ACTIONS') == 'true' and shutil.which('sudo'):
            result = subprocess.run(['sudo', '-n', 'chmod', 'a+rw', KVM], stdin=subprocess.DEVNULL,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            problem = kvm_problem()
            log('    /dev/kvm after sudo chmod a+rw: ' + ('usable' if problem is None else
                                                          'not usable, %s %s' % (problem, result.stdout.strip())))
        if wanted not in ('', 'kvm', 'tcg'):
            raise Failure('ACCEL must be kvm or tcg, not ' + wanted)
        if wanted == 'kvm' and problem:
            raise Failure('ACCEL=kvm, but ' + problem)
        chosen = wanted or ('tcg' if problem else 'kvm')
        log('    Processor: ' + processor())
        log('    QEMU uses ' + ('KVM: the real processor' if chosen == 'kvm' else 'TCG: an emulated processor, slower'))
    return chosen


class Machine:
    def __init__(self, image, folder, *, disk='usb3', network='rtl8139', sound='hda', memory='1G', processors=4, uefi=False, extra=(), log=print):
        self.image, self.folder, self.log = Path(image), Path(folder), log
        self.disk, self.network, self.sound = disk, network, sound
        self.memory, self.processors, self.extra = memory, processors, list(extra)
        self.uefi = uefi
        self.reader = screen.Reader()
        self.process = self.channel = None
        self.allow_crash = False
        self.reported = set()
        self.picture = None
        self.folder.mkdir(parents=True, exist_ok=True)

    # --- start and stop

    def arguments(self):
        drive = 'if=none,id=system,format=raw,cache=unsafe,file=' + str(self.image)
        stick = ['-drive', drive, '-device', 'usb-storage,bus=stick.0,drive=system,bootindex=1']
        disks = {
            'usb3': ['-device', 'qemu-xhci,id=stick', *stick],
            'usb2': ['-device', 'usb-ehci,id=stick', *stick],
            'usb1': ['-device', 'piix3-usb-uhci,id=stick', *stick],
            'sata': ['-drive', drive, '-device', 'ich9-ahci,id=inside', '-device', 'ide-hd,bus=inside.0,drive=system,bootindex=1'],
            'nvme': ['-drive', drive, '-device', 'nvme,serial=system,drive=system,bootindex=1'],
            'cd': ['-drive', drive + ',media=cdrom,readonly=on', '-device', 'ich9-ahci,id=drive', '-device', 'ide-cd,bus=drive.0,drive=system,bootindex=1'],
            'ide': ['-drive', 'if=ide,index=0,media=disk,format=raw,cache=unsafe,file=' + str(self.image)],
        }
        sounds = {
            'hda': ['-device', 'intel-hda', '-device', 'hda-duplex,audiodev=sound'],
            'sb16': ['-device', 'sb16,audiodev=sound'],
            None: [],
        }
        accel = accelerator(self.log)
        firmware = []
        if self.uefi:
            code, variables = Path('/usr/share/OVMF/OVMF_CODE_4M.fd'), self.folder / 'uefi.fd'
            if not code.is_file():
                raise Failure('No UEFI firmware at %s: install the package ovmf.' % code)
            shutil.copyfile(code.with_name('OVMF_VARS_4M.fd'), variables)
            firmware = ['-drive', 'if=pflash,format=raw,unit=0,readonly=on,file=%s' % code,
                        '-drive', 'if=pflash,format=raw,unit=1,file=%s' % variables]
        return ['qemu-system-x86_64', '-name', 'sdos-test', '-M', 'pc,vmport=off,accel=' + accel,
                '-cpu', 'host' if accel == 'kvm' else 'max', '-smp', str(self.processors), '-m', self.memory, '-display', 'none', '-vga', 'std',
                *(['-no-reboot'] if self.stop_on_reset else []), *firmware,
                '-audiodev', 'none,id=sound', *sounds[self.sound],
                '-netdev', 'user,id=net', '-device', self.network + ',netdev=net',
                *disks[self.disk], *self.extra,
                '-qmp', 'unix:%s,server=on,wait=off' % (self.folder / 'qmp'),
                '-qmp', 'unix:%s,server=on,wait=off' % (self.folder / 'watch')]        # for watch.py

    def start(self, stop_on_reset=True):
        """With stop_on_reset a reset nobody asked for (a triple fault) ends QEMU and is noticed."""
        self.stop_on_reset = stop_on_reset
        for name in ('qmp', 'watch'):
            (self.folder / name).unlink(missing_ok=True)
        arguments = self.arguments()
        self.log('    ' + ' '.join(arguments))
        self.errors = open(self.folder / 'qemu.txt', 'ab')
        self.process = subprocess.Popen(arguments, stdin=subprocess.DEVNULL, stdout=self.errors, stderr=self.errors)
        end = time.time() + 30
        while True:
            try:
                self.channel = socket.socket(socket.AF_UNIX)
                self.channel.connect(str(self.folder / 'qmp'))
                break
            except OSError:
                self.channel.close()
                if self.process.poll() is not None or time.time() > end:
                    raise Ended('QEMU did not start: ' + (self.folder / 'qemu.txt').read_text(errors='replace')[-1500:])
                time.sleep(.1)
        self.channel.settimeout(60)
        self.stream = self.channel.makefile('rb')
        self.stream.readline()
        self.command('qmp_capabilities')
        return self

    def end(self):
        """Lets QEMU finish its files, such as recorded sound, instead of killing it."""
        self.command('quit')
        self.wait_end(20)
        self.stop()

    def stop(self):
        if self.channel:
            self.channel.close()
            self.channel = None
        if self.process:
            if self.process.poll() is None:
                self.process.kill()
            self.process.wait()
            self.process = None
            self.errors.close()

    def running(self):
        return self.process is not None and self.process.poll() is None

    def command(self, name, **arguments):
        try:
            self.channel.sendall(json.dumps({'execute': name, 'arguments': arguments}).encode() + b'\n')
            while True:
                line = self.stream.readline()
                if not line:
                    raise Ended('The machine stopped or restarted by itself.')
                answer = json.loads(line)
                if 'error' in answer:
                    raise RuntimeError('%s: %s' % (name, answer['error'].get('desc')))
                if 'return' in answer:
                    return answer['return']
        except (OSError, AttributeError) as error:
            raise Ended('The machine is not running any more (%s).' % error)

    def wait_end(self, seconds=60):
        """Waits until QEMU has ended, after a shutdown or a restart that was asked for."""
        try:
            self.process.wait(seconds)
            return True
        except subprocess.TimeoutExpired:
            return False

    # --- keyboard and mouse

    def key(self, *names, pause=.05):
        self.command('send-key', keys=[{'type': 'qcode', 'data': n} for n in names], **{'hold-time': 20})
        time.sleep(pause)

    def type(self, text):
        for c in text:
            if c in SHIFTED:
                self.key('shift', SHIFTED[c])
            elif c in KEYS:
                self.key(KEYS[c])
            elif c.isupper():
                self.key('shift', c.lower())
            else:
                self.key(c)

    def mouse(self, dx=0, dy=0, click=False):
        """Moves the mouse by small steps, as a hand does."""
        while dx or dy:
            x, y = max(-20, min(20, dx)), max(-20, min(20, dy))
            self.command('input-send-event', events=[
                {'type': 'rel', 'data': {'axis': 'x', 'value': x}}, {'type': 'rel', 'data': {'axis': 'y', 'value': y}}])
            dx, dy = dx - x, dy - y
            time.sleep(.02)
        if click:
            for down in (True, False):
                self.command('input-send-event', events=[{'type': 'btn', 'data': {'button': 'left', 'down': down}}])
                time.sleep(.15)

    # --- screen

    def look(self):
        """The lines on the screen now. Raises Crash if one of them reports a crash."""
        path = self.folder / 'screen.ppm'
        for attempt in range(5):
            self.command('screendump', filename=str(path))
            try:
                self.picture = screen.read_ppm(path)
                break
            except ValueError:
                time.sleep(.2)
        height, width, _ = self.picture.shape
        self.graphics = (width, height) != screen.TEXT_SIZE
        if self.graphics:
            self.places = self.reader.lines(self.picture)
            # After a start through UEFI text mode is a picture too, in another font: nothing is recognised there.
            self.graphics = bool(self.places) or not self.uefi
        if self.graphics:
            lines = [text for _, _, text in self.places]
        else:
            memory = self.folder / 'text.bin'
            self.command('pmemsave', val=0x3000 if self.uefi else 0xb8000, size=4000, filename=str(memory))
            lines = screen.vga_text(memory.read_bytes())
        self.text = lines
        if not self.allow_crash:
            for line in lines:
                if any(p.search(line) for p in CRASHES) and crash_name(line) not in self.reported:
                    self.reported.add(crash_name(line))
                    raise Crash('Exception on the screen: ' + line.strip())
        return lines

    def colors(self):
        rgb = self.picture.astype('uint32')
        return (rgb[:, :, 0] << 16) | (rgb[:, :, 1] << 8) | rgb[:, :, 2]

    def wait(self, *wanted, seconds=60, unwanted=()):
        """Waits until one of the texts is on the screen and returns it."""
        end = time.time() + seconds
        while True:
            lines = '\n'.join(self.look())
            for text in unwanted:
                if text in lines:
                    raise Failure('The screen shows "%s".' % text)
            for text in wanted:
                if text in lines:
                    return text
            if time.time() > end:
                raise Failure('Waited %d s for "%s".' % (seconds, '" or "'.join(wanted)))
            time.sleep(.5)

    def wait_gone(self, text, seconds=60):
        end = time.time() + seconds
        while text in '\n'.join(self.look()):
            if time.time() > end:
                raise Failure('"%s" was still on the screen after %d s.' % (text, seconds))
            time.sleep(.5)

    def save(self, name):
        """Screen as a picture and as text; returns the name of the picture."""
        if self.picture is not None:
            screen.write_png(self.folder / (name + '.png'), self.picture)
            (self.folder / (name + '.txt')).write_text('\n'.join(self.text) + '\n')
        return name + '.png'

    # --- terminal in text mode

    PROMPT = re.compile(r'^(?:RECOVERY|\S*)> ?$')

    def at_prompt(self, lines):
        return bool(lines) and bool(self.PROMPT.match(lines[-1]))

    def wait_prompt(self, seconds=60):
        end = time.time() + seconds
        while True:
            lines = self.look()
            if not self.graphics and self.at_prompt(lines):
                return lines
            if time.time() > end:
                raise Failure('No terminal prompt after %d s.' % seconds)
            time.sleep(.3)

    def run(self, command, *wanted, seconds=60, crash=False, hidden=False):
        """Runs a command in the terminal and returns its output (at most what fits on the screen)."""
        self.allow_crash = crash
        try:
            self.wait_prompt(20)
            self.type(command + '\n')
            time.sleep(.3)
            lines = self.wait_prompt(seconds)
            # Everything after the command itself; a long command goes over several lines of the screen.
            joined = '\n'.join(lines[:-1])
            flat = joined.replace('\n', '')
            at = flat.rfind('> ' + command)
            output = joined
            if at >= 0:
                skip = at + 2 + len(command)
                position = 0
                for skip_index, c in enumerate(joined):
                    if position == skip:
                        output = joined[skip_index:]
                        break
                    position += c != '\n'
                else:
                    output = ''
            output = output.strip('\n')
        finally:
            self.allow_crash = False
        if crash:
            self.reported.update(crash_name(l) for l in lines if any(p.search(l) for p in CRASHES))
        self.log('    > %s\n%s' % (command, '\n'.join('      ' + l for l in output.split('\n'))))
        if 'Unknown command or application failed' in output:
            raise Failure('%s: this command does not exist or did not start.' % command)
        for text in wanted:
            if text not in output and text not in output.replace('\n', ''):
                raise Failure('%s: "%s" is missing. The last lines are: %s' % (
                    command, text, ' | '.join(output.strip().split('\n')[-4:])))
        return output


def tools_missing(names):
    return [t for t in names if not shutil.which(t)]
