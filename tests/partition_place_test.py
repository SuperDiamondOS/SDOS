#!/usr/bin/env python3
"""Moves and resizes partitions with real FAT32 volumes (mkfs.fat, mtools, fsck.fat) and with SDFS. Image files only."""
import hashlib
import os
from pathlib import Path
import random
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

ROOT = Path(__file__).resolve().parents[1]
MIB = 2048
DISK = 700
OK, UNKNOWN, SMALL, DAMAGED, LOCKED = 0, -2, -3, -4, -6


def run(*command, good=(0,)):
    result = subprocess.run([str(c) for c in command], capture_output=True, text=True, env={**os.environ, 'MTOOLS_SKIP_CHECK': '1', 'LC_ALL': 'C.UTF-8'})
    assert result.returncode in good, '%s: %d %s' % (command, result.returncode, (result.stdout + result.stderr)[-1500:])
    return result.stdout


def place(tool, disk, old, new, expect=OK, cut=None):
    out = run(tool, 'place', disk, *(n * MIB for n in (*old, *new)), *([cut] if cut is not None else []), good=(0, 1, 77))
    if cut is None:
        assert 'result %d ' % expect in out, (old, new, out)
        if expect:
            assert 'writes 0 0\n' in out and 'table' not in out, out
    return out


def files_of(folder):
    return {str(p.relative_to(folder)): hashlib.sha256(p.read_bytes()).hexdigest() if p.is_file() else None for p in folder.rglob('*')}


def fat(tool, work, seed, cluster, tables=2):
    """One volume goes through several changes. After each one fsck.fat has nothing to say, and every file is the same."""
    rng, source, disk = random.Random(seed), work / 'source', work / 'disk.img'
    source.mkdir(parents=True)
    for n in range(260):
        folder = source / ('folder %d' % rng.randrange(6)) / ('deep %d' % rng.randrange(4)) / ('deeper' if n % 3 else '')
        folder.mkdir(parents=True, exist_ok=True)
        (folder / ('A longer name %d.txt' % n)).write_bytes(rng.randbytes(rng.randrange(0, 200000 if n % 5 else 900000)))
    (source / 'many').mkdir()
    for n in range(700):
        (source / 'many' / ('entry number %d' % n)).write_bytes(b'%d' % n if n % 2 else b'')
    wanted = files_of(source)
    start, size = 10, 300
    with open(disk, 'wb') as out:
        out.truncate(DISK << 20)
    run('mkfs.fat', '-F', '32', '-s', cluster, '-f', tables, '-h', start * MIB, '--offset', start * MIB, disk, size * 1024)
    volume = lambda: '%s@@%d' % (disk, start << 20)
    # Most of the files lie behind a large one that goes away: they are at the end.
    (work / 'large').write_bytes(bytes(130 << 20))
    run('mcopy', '-i', volume(), work / 'large', '::large')
    run('mcopy', '-s', '-i', volume(), *sorted(source.iterdir()), '::')
    run('mdel', '-i', volume(), '::large')
    steps = [(10, 120), (10, 420), (200, 420), (150, 420), (100, 200), (400, 200), (40, 600)] if cluster < 4 else [(10, 290), (10, 420), (200, 420), (150, 420), (100, 300), (400, 300), (40, 600)]
    for step in steps:
        place(tool, disk, (start, size), step)
        start, size = step
        run('dd', 'if=%s' % disk, 'of=%s' % (work / 'volume'), 'bs=1M', 'skip=%d' % start, 'count=%d' % size, 'conv=sparse', 'status=none')
        run('fsck.fat', '-n', work / 'volume')
        with open(work / 'volume', 'rb') as image:
            boot = image.read(512)
        assert int.from_bytes(boot[28:32], 'little') == start * MIB and int.from_bytes(boot[32:36], 'little') <= size * MIB
        out = work / ('out%d-%d' % step)
        out.mkdir()
        run('mcopy', '-s', '-m', '-i', volume(), '::*', out)
        assert files_of(out) == wanted, step
        subprocess.run(['rm', '-rf', str(out)], check=True)
    assert int.from_bytes(boot[32:36], 'little') == size * MIB
    place(tool, disk, (start, size), (start, 34), SMALL)
    return 'FAT32, clusters of %d sectors, %d tables' % (cluster, tables)


def refused(tool, work):
    disk = work / 'disk.img'
    work.mkdir()
    with open(disk, 'wb') as out:
        out.truncate(DISK << 20)
    place(tool, disk, (10, 100), (10, 90), UNKNOWN)
    run('mkfs.fat', '-F', '32', '-s', 1, '--offset', 10 * MIB, disk, 100 * 1024)
    (work / 'file').write_bytes(bytes(70 << 20))
    run('mcopy', '-i', '%s@@%d' % (disk, 10 << 20), work / 'file', '::file')
    place(tool, disk, (10, 100), (10, 60), SMALL)
    with open(disk, 'r+b') as image:                    # a lost cluster at the end
        image.seek((10 << 20) + 32 * 512 + 190000 * 4)
        image.write(b'\xff\xff\xff\x0f')
    place(tool, disk, (10, 100), (10, 90), DAMAGED)
    with open(disk, 'r+b') as image:
        image.seek(10 << 20)
        image.write(b'SDFSE1\r\n')
    place(tool, disk, (10, 100), (10, 90), LOCKED)
    place(tool, disk, (10, 100), (30, 100))             # moving needs no password
    return 'what is refused is not written'


def sdfs(tool, work, seed, journal):
    disk, count = work / 'disk.img', 260
    work.mkdir()
    with open(disk, 'wb') as out:
        out.truncate(DISK << 20)
    start, size = 10, 90
    run(tool, 'sdfs-make', disk, start * MIB, size * MIB, seed, count, journal)
    for step in ((10, 40), (10, 200), (10, 130), (60, 130), (20, 600), (90, 64), (400, 65), (10, 690)):
        place(tool, disk, (start, size), step)
        start, size = step
        out = run(tool, 'sdfs-check', disk, start * MIB, size * MIB, seed, count)
        assert 'blocks %d ' % (size * 256) in out, (step, out)
    place(tool, disk, (start, size), (start, 8), SMALL)
    run(tool, 'sdfs-check', disk, start * MIB, size * MIB, seed, count)
    return 'SDFS %s journal' % ('with' if journal else 'without')


def power(tool, work):
    """Where the comment in partition_place.h says that the old or the new volume is whole, it is."""
    disk, count, seed = work / 'disk.img', 120, 5
    work.mkdir()
    with open(disk, 'wb') as out:
        out.truncate(DISK << 20)
    run(tool, 'sdfs-make', disk, 10 * MIB, 90 * MIB, seed, count, 1)
    good = work / 'good.img'
    again = lambda: run('cp', '--sparse=always', good, disk)
    run('cp', '--sparse=always', disk, good)
    for old, new in (((10, 90), (300, 90)), ((10, 90), (10, 300))):
        first, total = (int(n) for n in place(tool, disk, old, new).split()[-2:])
        if old[0] == new[0]:                            # larger: up to the corrections
            total = first
        again()
        assert total > 2, total
        for part in range(11):
            out = place(tool, disk, old, new, cut=total * part // 10)
            where = old
            for line in out.splitlines():
                if line.startswith('table'):
                    where = tuple(int(n) // MIB for n in line.split()[1:])
            run(tool, 'sdfs-check', disk, where[0] * MIB, where[1] * MIB, seed, count)
            again()
    return 'power cuts'


def main():
    with tempfile.TemporaryDirectory(prefix='sdos-place.') as name:
        work = Path(name)
        flags = ['-Wall', '-Wextra', '-Wno-unused-function', '-Wno-misleading-indentation', '-Isrc/kernel/core/types', '-Isrc/kernel/core/sdfs', '-Isrc/kernel/core/disk', '-Isrc/files/SDOS/LIBS/KERNEL.LIB']
        for bits, more in ((64, ['-DSDOS_X86_64', '-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=all']), (32, ['-m32', '-O2'])):
            subprocess.run(['gcc', '-g', *flags, *more, 'tests/partition_place_test.c', 'src/kernel/core/sdfs/sdfs.c', '-o', str(work / ('t%d' % bits))], check=True, cwd=ROOT)
        t64, t32 = work / 't64', work / 't32'
        jobs = [(fat, t64, work / 'a', 1, 1), (fat, t32, work / 'b', 2, 8), (fat, t32, work / 'c', 3, 2, 1), (refused, t64, work / 'd'),
                (sdfs, t64, work / 'e', 1, 1), (sdfs, t32, work / 'f', 2, 0), (power, t32, work / 'g')]
        with ThreadPoolExecutor(3) as pool:
            for task in [pool.submit(job[0], *job[1:]) for job in jobs]:
                print('PASS', task.result(), flush=True)


if __name__ == '__main__':
    sys.exit(main())
