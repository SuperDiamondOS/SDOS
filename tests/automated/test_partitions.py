"""Moving partitions and changing their size, with the files in them: in both installers and in SDOS.

Other programs check the result: fsck.fat and mcopy for FAT32, a start of SDOS for SDFS."""
import os
import re
import shutil
import time

import test_installer as installer
import test_setup
from session import Failure
from test_grub import last_line, part_of, tool

MIB = 1 << 20
DISK, FILES, OTHER, OTHER_AT = 1300, 400, 50, 1200      # MiB
CHANGED = 'The partition was changed.'
REFUSED = ('Nothing was changed', 'There is no room', 'The volume may be damaged', 'Only FAT32 and SDFS', 'needs this partition')


def make_disk(s):
    """A GPT with a FAT32 volume that is half full, and a partition of another system behind free space."""
    folder = s.folder / 'move'
    shutil.rmtree(folder, ignore_errors=True)
    files, volume = folder / 'files', folder / 'volume.img'
    files.mkdir(parents=True)
    for n in range(40):
        place = files / ('folder %d' % (n % 7)) / ('deeper' if n % 3 else '.')
        place.mkdir(parents=True, exist_ok=True)
        (place / ('a file with a long name %d.bin' % n)).write_bytes(os.urandom(n * n * 1700 + n))
    # Small clusters: FAT32 needs 65525 of them, which is 256 MiB with the usual 4 KiB.
    tool('mkfs.fat', '-C', '-F', '32', '-s', '1', '-n', 'FILES', volume, FILES * 1024)
    # What is deleted again leaves holes, so that the files lie in all parts of the volume.
    hole = folder / 'hole.bin'
    hole.write_bytes(bytes(180 * MIB))
    tool('mcopy', '-i', volume, hole, '::/')
    tool('mcopy', '-s', '-i', volume, *sorted(files.iterdir()), '::/')
    tool('mdel', '-i', volume, '::/hole.bin')
    hole.unlink()
    s.other = os.urandom(OTHER * MIB)
    with open(s.target, 'wb') as disk:
        disk.truncate(DISK * MIB)
    tool('sfdisk', s.target, input='label: gpt\nstart=1MiB, size=%dMiB, type=EBD0A0A2-B9E5-4433-87C0-68B6B72699C7\nstart=%dMiB, size=%dMiB, type=linux\n' % (FILES, OTHER_AT, OTHER))
    with open(s.target, 'r+b') as disk:
        disk.seek(MIB)
        disk.write(volume.read_bytes())
        disk.seek(OTHER_AT * MIB)
        disk.write(s.other)
    volume.unlink()
    s.files = files


def check_files(s, first, size):
    """The FAT32 volume is there, other programs can read it, and nothing else has changed."""
    parts = installer.gpt(s.target)
    if (first * 2048, size * 2048) not in [p[1:] for p in parts]:
        raise Failure('The partition is not from MiB %d on with %d MiB: %s' % (first, size, parts))
    folder = s.folder / 'move'
    volume, copy = part_of(s.target, first, size, folder / 'after.img'), folder / 'copy'
    with open(volume, 'rb') as part:
        boot = part.read(512)
    sectors = int.from_bytes(boot[32:36], 'little')
    if not (size - 1) * 2048 < sectors <= size * 2048 or int.from_bytes(boot[28:32], 'little') != first * 2048:
        raise Failure('The boot sector has another size or place: %d sectors' % sectors)
    tool('fsck.fat', '-n', volume)
    shutil.rmtree(copy, ignore_errors=True)
    copy.mkdir()
    tool('mcopy', '-s', '-i', volume, '::/*', copy)
    tool('diff', '-r', s.files, copy)
    volume.unlink()
    if part_of(s.target, OTHER_AT, OTHER, folder / 'other.img').read_bytes() != s.other:
        raise Failure('The partition of the other system has changed.')


def medium(s):
    s.image = s.installer
    return s.on(extra=['-drive', 'if=none,id=target,format=raw,cache=unsafe,file=%s' % s.target, '-device', 'nvme,serial=target,drive=target'])


def partitions(m):
    """To the list of partitions of the text installer."""
    installer.text_installer(m)
    installer.asked(m, installer.QUESTION)
    m.type(installer.number_of(m, 'QEMU NVMe') + '\n')
    installer.asked(m, 'Where on this disk')
    m.type('p\n')


def line(m, text, before='or Q to go back:'):
    last_line(m, before)
    m.type(text)
    last_line(m, before + ' ' + text)
    m.type('\n')


def move(m, number, start, size, word='MOVE'):
    line(m, 'c %d' % number)
    installer.asked(m, 'New start in MiB')
    m.type('%s\n' % start)
    installer.asked(m, 'New size in MiB')
    m.type('%s\n' % size)
    installer.asked(m, 'anything else to go back')
    m.wait('EVERYTHING ON THIS PARTITION CAN BE LOST')
    m.type(word + '\n')


def text(s):
    """To a place that overlaps the old one, and smaller. Not without the word MOVE."""
    s.off()
    make_disk(s)
    m = medium(s)
    partitions(m)
    before = installer.head(s.target)
    move(m, 1, 301, 150, 'move')
    m.wait('Nothing was changed')
    if installer.head(s.target) != before:
        raise Failure('The disk was changed without the word MOVE.')
    move(m, 1, 301, 20)
    m.wait('Too small for its files')
    if installer.head(s.target) != before:
        raise Failure('The disk was changed although it did not fit.')
    move(m, 1, 301, 150)
    m.save('warning')
    m.wait(CHANGED, seconds=300, unwanted=REFUSED)
    m.save('moved')
    check_files(s, 301, 150)


def graphical(s):
    """Back to the front, and larger."""
    m = medium(s)
    m.wait('Graphical installer', seconds=120)
    m.type('g')
    m.wait('On which disk?', seconds=120)
    installer.click(m, 'QEMU NVMe')
    time.sleep(.5)
    m.key('ret')
    installer.click(m, 'FAT32 FILES')
    installer.click(m, 'Move, resize')
    m.wait('Make a backup of it first')
    m.key('up')
    for value in ('1', '500'):
        for _ in range(4):
            m.key('backspace')
        m.type(value)
        m.key('tab')
    installer.click(m, 'Yes, I have a backup')
    time.sleep(.5)
    m.save('warning')
    installer.click(m, 'Change it')
    m.wait(CHANGED, seconds=300, unwanted=REFUSED)
    m.save('moved')
    check_files(s, 1, 500)


def data(s):
    """SDOS beside it; then its data partition moves and grows, and SDOS still starts."""
    m = medium(s)
    partitions(m)
    for text in ('n 300', 'n 300', 's 3', 'd 4'):
        line(m, text)
    last_line(m, 'or Q to go back:')
    m.key('ret')
    installer.asked(m, 'O changes it')
    m.key('ret')
    installer.asked(m, 'anything else to go back')
    m.type('ERASE\n')
    m.wait('SDOS is installed', seconds=900, unwanted=('NOT INSTALLED',))
    m = medium(s)
    partitions(m)
    move(m, 4, 851, 349)
    m.wait(CHANGED, seconds=300, unwanted=REFUSED)
    check_files(s, 1, 500)
    if (installer.SDFS, 851 * 2048, 349 * 2048) not in installer.gpt(s.target):
        raise Failure('The data partition is not where it should be: %s' % installer.gpt(s.target))
    s.off()
    s.image = s.target
    s.on(disk='nvme')
    s.wait_start('Make yourself at home')


def ids(s, place):
    """The numbers of a partition and of its volume."""
    shown = s.command('DISKCLI PARTITIONS', 'start sector=%d ' % (place * 2048))
    partition = s.number(r'Partition (\d+) \|[^\n]*\n\s*start sector=%d ' % (place * 2048), shown)
    return partition


def diskcli(s):
    """In SDOS itself: only with YES, only when it is not mounted, and never its own partitions."""
    installer.test_setup.twice(s, test_setup.accounts)
    s.machine.key('ret')
    s.sign_in_text(s.accounts.first)
    s.become_root()
    files, own = ids(s, 1), ids(s, 851)
    s.command('DISKCLI RESIZE %s 200' % files, 'Nothing was changed', seconds=60)
    s.command('DISKCLI RESIZE %s 200 YES' % files, 'Unmount it first', seconds=60)
    volume = s.number(r'Volume (\d+) \|[^\n]*FILES', s.command('DISKCLI VOLUMES', 'FILES', seconds=60))
    s.command('DISKCLI UNMOUNT ' + volume, 'Complete')
    s.command('DISKCLI RESIZE %s 200 YES' % files, CHANGED, seconds=300)
    s.machine.save('diskcli')
    s.command('DIR /mnt/FILES', 'folder 3', seconds=60)
    s.command('DISKCLI RESIZE %s 100 YES' % own, 'needs this partition where it is', seconds=60)
    s.command('DISKCLI MOVE %s 900 YES' % files, 'There is no room for that', seconds=60)
    import test_hardware
    test_hardware.shutdown(s)
    check_files(s, 1, 200)


def run(s, r):
    """After test_installer: with its medium."""
    image = s.image
    r.section('Move and resize partitions')
    try:
        if getattr(s, 'installer', None) and s.installer.exists() and r.check('FAT32 in the text installer', text, s):
            if r.check('FAT32 in the graphical installer', graphical, s) and r.check('SDFS, and SDOS starts from it', data, s):
                r.check('DISKCLI', diskcli, s)
    finally:
        s.off()
        s.image = image
        time.sleep(1)
