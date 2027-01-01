"""The installer: from a USB stick onto a disk that held something else, and then SDOS from that disk alone."""
import os
import re
import shutil
import struct
import subprocess
import sys
import time
import uuid
import zlib

import build_image
import screen
import test_hardware
import test_setup
from session import Failure
from settings import ROOT

MIB = 1 << 20
OLD = 2048          # MiB of the disk that gets SDOS
QUESTION = 'Number of the disk for SDOS'
SYSTEM = 300        # MiB for the system partition


def used_disk(path):
    """A disk with an old system: a FAT32 volume, rubbish everywhere and the copy of a GPT at the end."""
    with open(path, 'wb') as disk:
        disk.truncate(OLD * MIB)
        for place in (*range(1, 130), 600, 1100, OLD - 1):
            disk.seek(place * MIB)
            disk.write(os.urandom(MIB))
        disk.seek(-512, 2)
        disk.write(b'EFI PART')
    volume = path.with_name('old-volume.img')
    with open(volume, 'wb') as part:
        part.truncate(64 * MIB)
    subprocess.run(['mkfs.fat', '-F', '32', '-n', 'OLDSYSTEM', '-h', '2048', str(volume)], check=True, stdout=subprocess.DEVNULL)
    table = bytearray(512)
    struct.pack_into('<B3xB3xII', table, 446, 0x80, 0x0c, 2048, 64 * 2048)
    table[510:] = b'\x55\xaa'
    with open(path, 'r+b') as disk:
        disk.write(table)
        disk.seek(MIB)
        disk.write(volume.read_bytes())
    volume.unlink()
    return path


def prepare(s):
    s.installer, s.target = s.folder / 'installer.img', s.folder / 'target.img'
    build_image.package_installer(s.installer, s.report.log)
    used_disk(s.target)


def medium(s):
    s.image = s.installer
    m = s.on(extra=['-device', 'ich9-ahci,id=ahci', '-drive', 'if=none,id=target,format=raw,cache=unsafe,file=%s' % s.target,
                    '-device', 'ide-hd,bus=ahci.0,drive=target,model=OLD DISK'])
    text_installer(m)
    m.wait('OLDSYSTEM')


def text_installer(m):
    m.wait('Text installer', seconds=120)
    m.type('c')
    m.wait(QUESTION, seconds=120)


def asked(m, text, seconds=30):
    """Waits until this is the last line: the same question can still be further up, from before."""
    end = time.time() + seconds
    while True:
        lines = [line for line in m.look() if line.strip()]
        if lines and text in lines[-1]:
            return
        if time.time() > end:
            raise Failure('"%s" is not the last line, but "%s".' % (text, lines[-1] if lines else ''))
        time.sleep(.2)


def choose(m, number, size='', data='\n', table='\n'):
    asked(m, QUESTION)
    m.type(number + '\n')
    asked(m, 'Where on this disk')
    m.type(table)
    asked(m, 'MiB for the system partition')
    m.type(size + '\n')
    asked(m, 'O changes it')
    m.type(data)
    asked(m, 'anything else to go back')
    m.wait('WILL BE ERASED')


def number_of(m, pattern):
    for line in m.look():
        found = re.match(r'\s*(\d+)\)\s+' + pattern, line)
        if found:
            return found[1]
    raise Failure('The list has no disk like ' + pattern)


def careful(s):
    """Nothing happens to the medium itself, or without the word ERASE."""
    m = s.machine
    before = head(s.target)
    m.type(number_of(m, r'.*the installer itself') + '\n')
    m.wait('cannot be installed there')
    m.wait(QUESTION)
    choose(m, number_of(m, 'OLD DISK'))
    m.type('erase\n')
    m.wait('Nothing was changed')
    if head(s.target) != before:
        raise Failure('The disk was changed without the word ERASE.')


EFI, SDFS = 'c12a7328-f81f-11d2-ba4b-00a0c93ec93b', '5d053f5a-7c1e-4d8b-9e52-53444f534446'


def gpt(path):
    """Kind, first sector and sectors of each partition. Both copies of the table have to be right."""
    with open(path, 'rb') as disk:
        size = disk.seek(0, 2) // 512
        copies = []
        for at in (1, size - 1):
            disk.seek(at * 512)
            header = bytearray(disk.read(512))
            disk.seek(struct.unpack_from('<Q', header, 72)[0] * 512)
            entries = disk.read(128 * 128)
            crc, header[16:20] = struct.unpack_from('<I', header, 16)[0], bytes(4)
            if header[:8] != b'EFI PART' or zlib.crc32(header[:92]) != crc or zlib.crc32(entries) != struct.unpack_from('<I', header, 88)[0]:
                raise Failure('A copy of the GPT is damaged.')
            copies.append(entries)
    if copies[0] != copies[1]:
        raise Failure('The two copies of the GPT are different.')
    used = [copies[0][at:at + 128] for at in range(0, 128 * 128, 128) if any(copies[0][at:at + 16])]
    return [(str(uuid.UUID(bytes_le=e[:16])), struct.unpack_from('<Q', e, 32)[0], struct.unpack_from('<Q', e, 40)[0] - struct.unpack_from('<Q', e, 32)[0] + 1) for e in used]


def head(path):
    with open(path, 'rb') as disk:
        return disk.read(MIB)


def install(s):
    m = s.machine
    m.wait(QUESTION)
    choose(m, number_of(m, 'OLD DISK'), str(SYSTEM))
    m.type('ERASE')
    time.sleep(.3)
    asked(m, 'go back: ERASE', 1)          # all keys have arrived
    m.type('\n')
    m.wait('SDOS is installed', seconds=900, unwanted=('NOT INSTALLED',))
    m.save('installed')
    m.key('ret')
    if not m.wait_end(60):
        raise Failure('The computer did not restart.')
    parts = gpt(s.target)
    s.report.log('    partitions: %s' % parts)
    if parts != [(EFI, 2048, SYSTEM * 2048), (SDFS, 2048 + SYSTEM * 2048, (OLD - 2 - SYSTEM) * 2048)]:
        raise Failure('The partition table is not as planned: %s' % parts)


def complete(s):
    """The system partition has all files of SYSTEM.PAK, and other systems can read it too."""
    folder = s.folder / 'compare'
    folder.mkdir()
    part, pak = folder / 'system.img', folder / 'SYSTEM.PAK'
    with open(s.target, 'rb') as disk, open(part, 'wb') as copy:
        disk.seek(MIB)
        for _ in range(SYSTEM):
            copy.write(disk.read(MIB))
    steps = [['fsck.fat', '-n', part],
             ['mcopy', '-i', '%s@@1M' % s.installer, '::/SDOS/INSTALLER/SYSTEM.PAK', pak],
             [sys.executable, ROOT / 'src/build/pak.py', 'extract', pak, folder / 'pak'],
             ['mkdir', folder / 'disk'],
             ['mcopy', '-s', '-i', part, '::/*', folder / 'disk'],
             ['diff', '-r', folder / 'pak', folder / 'disk']]
    for step in steps:
        if step[0] == 'diff':           # this one knows the place of its partition: the boot sector of the volume
            loaders = [folder / name / 'SDOS/BOOTLDR.BIN' for name in ('pak', 'disk')]
            if loaders[1].read_bytes() != part.read_bytes()[:512]:
                raise Failure('BOOTLDR.BIN is not the boot sector of the partition.')
            for loader in loaders:
                loader.unlink()
        result = subprocess.run(step, capture_output=True, text=True, errors='replace')
        if result.returncode:
            raise Failure('%s: %s' % (step[0], (result.stdout + result.stderr)[-500:]))
    s.report.log('    ' + result.args[0] + ': %d files are the same' % sum(1 for p in (folder / 'disk').rglob('*') if p.is_file()))
    shutil.rmtree(folder)


def first_start(s):
    s.image = s.target
    s.on(disk='sata')
    s.wait_start('Make yourself at home')


def use(s):
    s.machine.key('ret')            # the account that was made last is selected: to the sign-in in text mode
    s.sign_in_text('automated')
    s.command('NODE -e "const f=require(\'fs\');f.writeFileSync(\'/home/automated/a.txt\',\'x\'.repeat(3000000));console.log(\'WRITTEN\')"',
              'WRITTEN', seconds=120)
    s.command('DISKCLI VOLUMES', 'SDOS_DATA')
    test_hardware.shutdown(s)


def again(s):
    """The same disk in another computer: NVMe and UEFI. The accounts and files are there."""
    s.on(disk='nvme', uefi=True)
    s.wait_start('ACCOUNTS')
    s.sign_in_text('automated')
    s.command('NODE -e "console.log(require(\'fs\').statSync(\'/home/automated/a.txt\').size/1000)"', '3000', seconds=60)


SECRET = 'only for 1 test'


def click(m, text):
    """The mouse to a text on the screen, and a click. Then it goes away: it would cover the text."""
    m.wait(text)
    y, x = next((y, x + 8 * line.index(text)) for y, x, line in m.places if text in line)
    m.mouse(-1500, -1500)
    m.mouse(x + 8, y + 4)
    m.mouse(click=True)
    m.mouse(-1500, -1500)


def same_on_second_screen(m):
    m.look()
    path = m.folder / 'second.ppm'
    for _ in range(5):
        m.command('screendump', filename=str(path), device='second')
        try:
            second = screen.read_ppm(path)
            break
        except ValueError:
            time.sleep(.3)
    path.unlink()
    if second.shape != m.picture.shape:
        raise Failure('The second screen has another size: %s, not %s.' % (second.shape, m.picture.shape))
    # The first card has only 6 bits for each color of its palette.
    different = float((abs(second.astype(int) - m.picture.astype(int)) > 4).any(axis=2).mean())
    if different > .01:
        screen.write_png(m.folder / 'second.png', second)
        raise Failure('%.1f %% of the second screen is different.' % (different * 100))


def graphical(s):
    """With mouse and keyboard, on two screens, to an encrypted and compressed data partition."""
    s.off()
    s.target.unlink()
    with open(s.target, 'wb') as disk:
        disk.truncate(700 * MIB)
    s.image = s.installer
    m = s.on(extra=['-drive', 'if=none,id=target,format=raw,cache=unsafe,file=%s' % s.target, '-device', 'nvme,serial=target,drive=target',
                    '-device', 'secondary-vga,id=second'])
    m.wait('Graphical installer', seconds=120)
    m.type('g')
    m.wait('On which disk?', seconds=120)
    m.wait('Not possible: the installer itself')
    m.save('disks')
    same_on_second_screen(m)
    click(m, 'QEMU NVMe')
    time.sleep(.5)
    m.key('ret')
    m.wait('Size of SYSTEM')
    m.save('sizes')
    m.key('ret')
    m.wait('SDFS (recommended)')
    click(m, 'FAT32 (not')
    m.wait('FAT32 HAS NO JOURNAL')
    click(m, 'SDFS (rec')
    m.wait('Journaled')
    click(m, 'Journaled')
    m.wait('WITHOUT A JOURNAL')
    click(m, 'Journaled')
    m.wait_gone('WITHOUT A JOURNAL')
    click(m, 'Compressed')
    click(m, 'Encrypted')
    m.wait('At least 8 characters')
    m.type(SECRET + '\t' + SECRET)
    m.wait('nobody can read DATA again')
    m.save('data')
    m.type('\t\t\n')
    m.wait('There is no GRUB on the disks')
    m.save('loader')
    m.key('ret')
    m.wait('Yes, erase this disk')
    m.wait('journaled, compressed, encrypted')
    if head(s.target).strip(b'\0'):
        raise Failure('The disk was written before the last question.')
    click(m, 'Yes, erase')
    time.sleep(.5)
    m.save('ready')
    m.type('\t\t\n')
    m.wait('Installing...')
    m.save('installing')
    m.wait('Take the installer medium out', seconds=900, unwanted=('Not installed', 'Nothing was changed on', 'is erased and cannot'))
    m.save('installed')
    same_on_second_screen(m)
    m.key('ret')
    if not m.wait_end(60):
        raise Failure('The computer did not restart.')


def unlock(s):
    """The installed SDOS asks for the password of the data partition."""
    before, s.data_password, s.image = s.data_password, SECRET, s.target
    try:
        s.on(disk='nvme')
        s.machine.wait('SDOS_DATA unlock password', seconds=240)
        s.wait_start('Make yourself at home')
    finally:
        s.data_password = before


def compact_disc(s):
    """The same as an .iso: it starts from a CD and from a USB stick, with BIOS and with UEFI."""
    s.off()
    s.image = s.folder / 'installer.iso'
    build_image.package_installer(s.image, s.report.log, 'iso')
    with open(s.target, 'wb') as disk:
        disk.truncate(700 * MIB)
    target = ['-drive', 'if=none,id=target,format=raw,cache=unsafe,file=%s' % s.target, '-device', 'nvme,serial=target,drive=target']
    for drive, uefi in (('usb3', False), ('usb3', True), ('cd', True), ('cd', False)):
        s.report.log('    %s, %s' % (drive, 'UEFI' if uefi else 'BIOS'))
        m = s.on(disk=drive, uefi=uefi, extra=target)
        text_installer(m)
        m.wait('QEMU NVMe')
        m.wait('the installer itself')
        m.save('disks')
    choose(m, number_of(m, 'QEMU NVMe'))
    m.type('ERASE\n')
    m.wait('SDOS is installed', seconds=900, unwanted=('NOT INSTALLED',))
    s.off()
    s.image = s.target
    s.on(disk='nvme', uefi=True)
    s.wait_start('Make yourself at home')


def run(s, r):
    image = s.image
    r.section('Installer')
    try:
        if r.check('Make the installer', prepare, s) and r.check('Start from the installer stick', medium, s):
            if r.check('It asks before it erases', careful, s) and r.check('Install on a used disk', install, s):
                r.check('All files are there', complete, s)
                if r.check('Start from that disk', first_start, s) and r.check('Create accounts', test_setup.twice, s, test_setup.accounts):
                    r.check('Use it', use, s)
                    r.check('The same disk as NVMe with UEFI', again, s)
            if r.check('Graphical installer on two screens', graphical, s):
                r.check('Start from the encrypted disk', unlock, s)
            r.check('From a CD, and from its image on a USB stick', compact_disc, s)
    finally:
        s.off()
        s.image = image
        time.sleep(1)
