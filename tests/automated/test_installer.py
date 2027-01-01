"""The installer: from a USB stick onto a disk that held something else, and then SDOS from that disk alone."""
import os
import re
import shutil
import struct
import subprocess
import sys
import time

import build_image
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


def choose(m, number, size=''):
    asked(m, QUESTION)
    m.type(number + '\n')
    asked(m, 'MiB for the system partition')
    m.type(size + '\n')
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
    table = head(s.target)[446:510]
    kinds, last = [table[at + 4] for at in range(0, 64, 16)], struct.unpack_from('<II', table, 24)
    first = struct.unpack_from('<II', table, 8)
    s.report.log('    partitions: %s, data volume of %d MiB' % (kinds, last[1] // 2048))
    if kinds != [0x0c, 0x7f, 0, 0] or first != (2048, SYSTEM * 2048) or last[0] != sum(first) or sum(last) != (OLD - 1) * 2048:
        raise Failure('The partition table is not as planned: %s %s %s' % (kinds, first, last))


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
    finally:
        s.off()
        s.image = image
        time.sleep(1)
