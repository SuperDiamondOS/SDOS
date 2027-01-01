"""The installer: from a USB stick onto a disk that held something else, and then SDOS from that disk alone."""
import os
import re
import struct
import subprocess
import time

import build_image
import test_hardware
import test_setup
from session import Failure

MIB = 1 << 20
OLD = 2048          # MiB of the disk that gets SDOS
QUESTION = 'Number of the disk for SDOS'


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
    m.wait(QUESTION, seconds=120)
    m.wait('OLDSYSTEM')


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
    m.type(number_of(m, 'OLD DISK') + '\n')
    m.wait('Type ERASE')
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
    m.type(number_of(m, 'OLD DISK') + '\n')
    m.wait('Type ERASE')
    m.type('ERASE\n')
    m.wait('SDOS is installed', seconds=900, unwanted=('NOT INSTALLED',))
    m.save('installed')
    m.key('ret')
    if not m.wait_end(60):
        raise Failure('The computer did not restart.')
    table = head(s.target)[446:510]
    kinds, last = [table[at + 4] for at in range(0, 64, 16)], struct.unpack_from('<II', table, 24)
    s.report.log('    partitions: %s, data volume of %d MiB' % (kinds, last[1] // 2048))
    if kinds != [0x0c, 0x7f, 0, 0] or sum(last) != (OLD - 1) * 2048:
        raise Failure('The partition table is not as planned: %s %s' % (kinds, last))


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
                if r.check('Start from that disk', first_start, s) and r.check('Create accounts', test_setup.twice, s, test_setup.accounts):
                    r.check('Use it', use, s)
                    r.check('The same disk as NVMe with UEFI', again, s)
    finally:
        s.off()
        s.image = image
        time.sleep(1)
