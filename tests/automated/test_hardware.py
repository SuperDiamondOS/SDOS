"""Starts the same image on other hardware and uses it: disks, USB, network cards, sound, keyboard and mouse."""
import array
import time
import wave

import test_desktop
import test_network
from session import Failure


def start(s, **hardware):
    s.on(**hardware)
    s.wait_start('ACCOUNTS')
    s.sign_in_text('automated')
    s.command('DRIVER LIST')
    s.command('DISKCLI DISKS')


def network(s):
    test_network.patient(s, test_network.dns)
    test_network.patient(s, test_network.web)


def files(s):
    s.command('NODE /home/automated/DATA.JS check-changed /home/automated/data', 'DATA GOOD', seconds=300)


def tone(s):
    s.command('AUDIO DRIVERS', seconds=30)
    s.command('AUDIO TEST', 'Audio test completed', seconds=60)
    time.sleep(1)


def recorded(s, path):
    """The sound card of QEMU writes a WAV file: it must not be silent."""
    s.machine.end()
    s.off()
    with wave.open(str(path)) as sound:
        samples = array.array('h', sound.readframes(sound.getnframes()))
    peak = max(map(abs, samples), default=0)
    s.report.log('    %d samples, loudest %d' % (len(samples), peak))
    if peak < 100:
        raise Failure('The sound card got only silence.')


def usb_keyboard(s):
    """All keys of this test go through the USB keyboard, because QEMU uses the newest keyboard."""
    output = s.command('USBMNGR LIST', seconds=60)
    if 'PORT' not in output:
        raise Failure('No list of USB devices: ' + output)
    s.command('PWD', '/home/automated')


def usb_mouse(s):
    m = s.terminal()
    m.type('/SDOS/GUI/CORE/GUI.BIN\n')
    m.wait(test_desktop.TASKBAR, seconds=90)
    time.sleep(2)
    test_desktop.start_menu(s)
    m.key('9')
    m.wait('Text mode active.', seconds=60)
    m.key('ret')                # the terminal shows its prompt again after a key
    m.wait_prompt(30)


def second_disk(s):
    """The empty IDE disk beside the USB stick: partition, format, write, read, unmount."""
    s.become_root()
    disk = s.number(r'Disk (\d+) ATA0', s.command('DISKCLI DISKS'))
    made = s.number(r'Created partition (\d+)', s.command('DISKCLI CREATE %s MAX TESTDISK' % disk, seconds=180))
    s.report.log('    partition ' + made)
    volumes = s.command('DISKCLI VOLUMES', 'TESTDISK').replace('\n', ' ')
    volume = s.number(r'Volume (\d+) \| disk %s \|' % disk, volumes)
    if '/mnt/' not in volumes[volumes.index('TESTDISK'):][:80]:
        s.command('DISKCLI MOUNT %s /mnt/second' % volume, 'Mounted at', seconds=60)
        volumes = s.command('DISKCLI VOLUMES').replace('\n', ' ')
    place = s.number(r'(/mnt/[\w-]+)', volumes[volumes.index('TESTDISK'):])
    s.command('NODE /home/automated/DATA.JS write %s/t' % place, 'DATA WRITTEN', seconds=300)
    s.command('NODE /home/automated/DATA.JS check %s/t' % place, 'DATA GOOD', seconds=300)
    s.command('CD /')
    s.command('DISKCLI UNMOUNT ' + volume, seconds=60)
    s.command('PWD')


def shutdown(s):
    s.terminal().type('POWER SHUTDOWN\n')
    if not s.machine.wait_end(90):
        raise Failure('POWER SHUTDOWN did not switch the machine off.')


def soft_restart(s):
    """SEMIREBOOT starts SDOS again without a reset of the hardware."""
    s.become_root()
    s.machine.type('POWER SEMIREBOOT\n')
    s.machine.wait_gone('SEMIREBOOT', 60)
    s.wait_start('ACCOUNTS')
    s.sign_in_text('automated')
    test_network.patient(s, test_network.dns)


def run(s, r):
    sound = s.folder / 'hda.wav'
    r.section('Hardware: USB 3, RTL8139, HD Audio')
    r.check('Soft restart (SEMIREBOOT)', soft_restart, s)
    r.check('Shut down through ACPI', shutdown, s)
    wav = ['-audiodev', 'wav,id=file,path=%s' % sound, '-device', 'intel-hda,id=second', '-device',
           'hda-duplex,bus=second.0,audiodev=file']
    if r.check('Start', start, s, sound=None, extra=wav):
        if r.check('Test tone', tone, s):
            r.check('The tone was heard', recorded, s, sound)

    sound = s.folder / 'sb16.wav'
    r.section('Hardware: IDE disk, Sound Blaster 16')
    wav = ['-audiodev', 'wav,id=file,path=%s' % sound, '-device', 'sb16,audiodev=file']
    if r.check('Start', start, s, disk='ide', sound=None, extra=wav):
        r.check('Internet', network, s)
        r.check('Files', files, s)
        if r.check('Test tone', tone, s):
            r.check('The tone was heard', recorded, s, sound)

    r.section('Hardware: USB keyboard, USB mouse, second disk')
    blank = s.folder / 'blank.img'
    with open(blank, 'wb') as output:
        output.truncate(128 << 20)
    more = ['-device', 'usb-kbd,bus=stick.0', '-device', 'usb-mouse,bus=stick.0',
            '-drive', 'if=ide,format=raw,cache=unsafe,file=%s' % blank]
    if r.check('Start', start, s, extra=more):
        r.check('USB keyboard', usb_keyboard, s)
        r.check('USB mouse on the desktop', usb_mouse, s)
        r.check('Partition and use a second disk', second_disk, s)


def run_old_usb(s, r):
    """Sticks on USB 2 and USB 1.1 controllers. Without a journal: these two drivers cannot flush the disk, and SDOS
    then rightly refuses a data partition with a journal."""
    for name, disk in (('USB 2', 'usb2'), ('USB 1.1', 'usb1')):
        r.section('Hardware: %s stick' % name)
        if r.check('Start', start, s, disk=disk):
            r.check('Files', files, s)
            r.check('Internet', network, s)
