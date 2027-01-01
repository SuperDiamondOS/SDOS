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


def use_disk(s, name, label):
    """An empty disk: partition, format, write, read. Returns the number of the volume and its folder."""
    disk = s.number(r'(?s).*Disk (\d+) ' + name, s.command('DISKCLI DISKS'))       # the last one of that name
    made = s.number(r'Created partition (\d+)', s.command('DISKCLI CREATE %s MAX %s' % (disk, label), seconds=180))
    s.report.log('    partition ' + made)
    volumes = s.command('DISKCLI VOLUMES', label).replace('\n', ' ')
    volume = s.number(r'Volume (\d+) \| disk %s \|' % disk, volumes)
    if '/mnt/' not in volumes[volumes.index(label):][:80]:
        s.command('DISKCLI MOUNT %s /mnt/%s' % (volume, label), 'Mounted at', seconds=60)
        volumes = s.command('DISKCLI VOLUMES').replace('\n', ' ')
    place = s.number(r'(/mnt/[\w-]+)', volumes[volumes.index(label):])
    s.command('NODE /home/automated/DATA.JS write %s/t' % place, 'DATA WRITTEN', seconds=300)
    s.command('NODE /home/automated/DATA.JS check %s/t' % place, 'DATA GOOD', seconds=300)
    return volume, place


def second_disk(s):
    """The empty IDE disk beside the USB stick."""
    s.become_root()
    volume, _ = use_disk(s, 'ATA0', 'TESTDISK')
    s.command('CD /')
    s.command('DISKCLI UNMOUNT ' + volume, seconds=60)
    s.command('PWD')


def blank_disk(path):
    with open(path, 'wb') as output:
        output.truncate(128 << 20)
    return path


def plug_in(s):
    s.machine.command('device_add', driver='usb-storage', bus='stick.0', drive='later', id='later')
    time.sleep(2)


def usb_sticks(s):
    """Two more USB sticks beside the one SDOS runs from: one there from the start, one plugged in now."""
    s.become_root()
    s.stick = use_disk(s, 'USB disk', 'STICKONE')[1]
    s.machine.command('blockdev-add', **{'driver': 'raw', 'node-name': 'later', 'file': {
        'driver': 'file', 'filename': str(blank_disk(s.folder / 'later.img'))}})
    plug_in(s)
    place = use_disk(s, 'USB disk', 'STICKTWO')[1]
    s.command('NODE /home/automated/DATA.JS check %s/t' % s.stick, 'DATA GOOD', seconds=300)
    s.report.log('    sticks at %s and %s' % (s.stick, place))


def pull_out(s):
    """Without unmounting: the volume disappears, the others stay, and it is back when the stick is."""
    s.machine.command('device_del', id='later')
    time.sleep(2)
    if 'STICKTWO' in s.command('DISKCLI VOLUMES', 'STICKONE'):
        raise Failure('The volume of a stick that was pulled out is still there.')
    s.command('NODE /home/automated/DATA.JS check %s/t' % s.stick, 'DATA GOOD', seconds=300)
    plug_in(s)
    volumes = s.command('DISKCLI VOLUMES', 'STICKTWO').replace('\n', ' ')
    place = s.number(r'(/mnt/[\w-]+)', volumes[volumes.index('STICKTWO'):])
    s.command('NODE /home/automated/DATA.JS check %s/t' % place, 'DATA GOOD', seconds=300)


INTERNAL = (('SATA TEST', 'SATATEST'), ('QEMU NVMe', 'NVMETEST'))


def internal_read_only(s):
    """Disks inside the computer usually hold another system: nothing may write to them unless KERNEL.INI says so."""
    s.become_root()
    disks = s.command('DISKCLI DISKS')
    for name, label in INTERNAL:
        disk = s.number(r'(?s).*Disk (\d+) ' + name, disks)
        if 'Created partition' in s.command('DISKCLI CREATE %s MAX %s' % (disk, label), seconds=60):
            raise Failure('A partition was made on %s, which must be read-only.' % name)


def internal_allow(s):
    s.command("NODE -e \"const f=require('fs'),p='/SDOS/CONFIG/KERNEL.INI';f.writeFileSync(p,f.readFileSync(p,'utf8')"
              ".replace('INTERNAL_DISKS=read','INTERNAL_DISKS=write'));console.log(f.readFileSync(p,'utf8').match(/INTERNAL_DISKS=w.*/)[0])\"",
              'INTERNAL_DISKS=write', seconds=60)
    shutdown(s)


def internal_disks(s):
    s.become_root()
    s.places = [use_disk(s, name, label)[1] for name, label in INTERNAL]


def internal_restart(s):
    """NVMe controllers write to memory by themselves: SEMIREBOOT has to stop them first."""
    soft_restart(s)
    s.become_root()      # the files are root's
    s.command('DISKCLI DISKS', 'ATAPI')      # the CD drive on the same controller is still there
    for place in s.places:
        s.command('NODE /home/automated/DATA.JS check %s/t' % place, 'DATA GOOD', seconds=300)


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


def uefi_desktop(s):
    """The desktop in the picture the firmware has chosen, and back to text."""
    m = s.terminal()
    m.type('/SDOS/GUI/CORE/GUI.BIN\n')
    m.wait(test_desktop.TASKBAR, 'Type here to search', seconds=90)     # the second one on wide screens
    time.sleep(2)
    m.save('uefi-desktop')
    m.key('9')
    m.wait('Text mode active.', seconds=60)
    m.key('ret')
    m.wait_prompt(30)


def uefi_restart(s):
    """Without a BIOS there is nothing SEMIREBOOT could start again: it has to say so and go on."""
    s.become_root()
    s.command('POWER SEMIREBOOT', 'only possible after a BIOS start', seconds=60)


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
    blank = blank_disk(s.folder / 'blank.img')
    more = ['-device', 'usb-kbd,bus=stick.0', '-device', 'usb-mouse,bus=stick.0',
            '-drive', 'if=ide,format=raw,cache=unsafe,file=%s' % blank]
    if r.check('Start', start, s, extra=more):
        r.check('USB keyboard', usb_keyboard, s)
        r.check('USB mouse on the desktop', usb_mouse, s)
        r.check('Partition and use a second disk', second_disk, s)

    r.section('Hardware: SATA (AHCI) and NVMe disks')
    more = ['-device', 'ich9-ahci,id=ahci',
            '-drive', 'if=none,id=sata,format=raw,cache=unsafe,file=%s' % blank_disk(s.folder / 'sata.img'),
            '-device', 'ide-hd,bus=ahci.0,drive=sata,model=SATA TEST', '-device', 'ide-cd,bus=ahci.1',
            '-drive', 'if=none,id=nvme,format=raw,cache=unsafe,file=%s' % blank_disk(s.folder / 'nvme.img'),
            '-device', 'nvme,drive=nvme,serial=1']
    if r.check('Start', start, s, extra=more):
        if r.check('They are read-only', internal_read_only, s) and r.check('Allow writing', internal_allow, s):
            if r.check('Start again', start, s, extra=more) and r.check('Partition and use both', internal_disks, s):
                r.check('Files are there after SEMIREBOOT', internal_restart, s)

    for name, disk, uefi in (('SATA disk', 'sata', False), ('NVMe disk with UEFI', 'nvme', True)):
        r.section('Hardware: SDOS on a ' + name)
        if r.check('Start', start, s, disk=disk, uefi=uefi):
            r.check('Files', files, s)
            if not uefi:
                r.check('SEMIREBOOT', soft_restart, s)
            r.check('Shut down', shutdown, s)

    r.section('Hardware: 64-bit UEFI')
    if r.check('Start', start, s, uefi=True):
        r.check('Internet', network, s)
        r.check('Files', files, s)
        r.check('Desktop', uefi_desktop, s)
        r.check('SEMIREBOOT is refused', uefi_restart, s)
        r.check('Shut down', shutdown, s)

    r.section('Hardware: three USB sticks')
    more = ['-drive', 'if=none,id=first,format=raw,cache=unsafe,file=%s' % blank_disk(s.folder / 'first.img'),
            '-device', 'usb-storage,bus=stick.0,drive=first']
    if r.check('Start', start, s, extra=more):
        if r.check('Partition and use two more sticks', usb_sticks, s):
            r.check('Pull one out and plug it in again', pull_out, s)


def run_old_usb(s, r):
    """Sticks on USB 2 and USB 1.1 controllers. Without a journal: these two drivers cannot flush the disk, and SDOS
    then rightly refuses a data partition with a journal."""
    for name, disk in (('USB 2', 'usb2'), ('USB 1.1', 'usb1')):
        r.section('Hardware: %s stick' % name)
        if r.check('Start', start, s, disk=disk):
            r.check('Files', files, s)
            r.check('Internet', network, s)
