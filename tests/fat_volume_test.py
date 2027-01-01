#!/usr/bin/env python3
"""The volumes that the installer makes, without SDOS: fsck.fat and mtools have to agree with the PAK."""
import filecmp
import os
from pathlib import Path
import random
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'src/build'))
import pak
import volume_layout

ENGINE = ROOT / 'src/installer/src/engine'
SIZES = (67000, 67200, 262144, 532480, 540672, 1048576, 20000000, 70000000)     # sectors; the files are sparse


def sample(folder):
    """Names and sizes that are easy to get wrong."""
    numbers = random.Random(5)
    for name in ('SDOS/KERNEL.BIN', 'SDOS/lower.txt', 'SDOS/A name with spaces.json', 'SDOS/.hidden', 'SDOS/two.dots.txt',
                 'SDOS/UPPER_~1.TXT', 'SDOS/upper_long_name.txt', 'SDOS/Grüße 日本.txt', 'SDOS/😀.txt', 'SDOS/' + 'x' * 200 + '.long',
                 'SDOS/thirteen_char', 'SDOS/NOEXT', 'EFI/BOOT/BOOTX64.EFI', 'readme', 'deep/a/b/c/d/e/f/g.txt'):
        path = folder / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(numbers.randbytes(numbers.choice((1, 511, 512, 513, 4096, 70000))))
    (folder / 'SDOS/empty').write_bytes(b'')
    (folder / 'SDOS/zeros.bin').write_bytes(bytes(3000001))
    (folder / 'SDOS/large.bin').write_bytes(numbers.randbytes(5 << 20))
    (folder / 'empty folder').mkdir()
    (folder / 'many').mkdir()
    for i in range(700):
        (folder / 'many' / ('file number %d.txt' % i)).write_bytes(b'%d' % i)
    os.utime(folder / 'readme', (1e9, 1e9))


def main():
    with tempfile.TemporaryDirectory() as name:
        place = Path(name)
        source, program, packed, image = place / 'files', place / 'program', place / 'test.pak', place / 'test.img'
        sample(source)
        volume = volume_layout.Volume()
        for path in source.rglob('*'):
            volume.directory(path.relative_to(source).as_posix()) if path.is_dir() else volume.add(path.relative_to(source).as_posix(), path)
        pak.write(packed, volume, 'TEST', {'readme': {'note': b'hello'}})
        content = pak.read(packed)
        next(content)
        assert [e[5] for e in content if e[1] == 'readme'] == [{'note': b'hello'}]
        subprocess.run(['cc', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-o', program, '-I', ENGINE,
                        '-I', ROOT / 'src/files/SDOS/LIBS/KERNEL.LIB', ROOT / 'tests/fat_volume_test.c', ENGINE / 'pak.c',
                        ENGINE / 'fat_volume.c', ROOT / 'src/kernel/core/sdfs/sdfs.c'], check=True)

        def make(sectors, broken=0):
            image.unlink(missing_ok=True)
            with image.open('wb') as file:
                file.truncate(sectors * 512)
                file.write(b'\xaa' * (40 << 20 if sectors > 100000 else 1 << 20))     # an old system
            return subprocess.run([program, packed, image, str(sectors), str(broken)], capture_output=True, text=True)
        for sectors in SIZES:
            result = make(sectors)
            assert not result.returncode, result.stdout + result.stderr
            subprocess.run(['fsck.fat', '-n', '-v', image], check=True, stdout=subprocess.DEVNULL)
            output = place / 'out'
            output.mkdir()
            subprocess.run(['mcopy', '-s', '-m', '-i', image, '::/*', output], check=True, env={**os.environ, 'LC_ALL': 'C.UTF-8'})
            # mtools shows __ for characters beyond 16 bits; they are right on the disk.
            assert '😀.tx'.encode('utf-16le') in image.open('rb').read(8 << 20 if sectors < 10000000 else 48 << 20)
            (output / 'SDOS/__.txt').rename(output / 'SDOS/😀.txt')
            names = sorted(p.relative_to(source).as_posix() for p in source.rglob('*'))
            found = sorted(p.relative_to(output).as_posix() for p in output.rglob('*'))
            assert names == found, set(names) ^ set(found)
            assert all(filecmp.cmp(source / n, output / n, shallow=False) for n in names if (source / n).is_file())
            assert abs((output / 'readme').stat().st_mtime - 1e9) < 3
            subprocess.run(['rm', '-r', output], check=True)
            print('%10d sectors: %s' % (sectors, result.stdout.strip()))
        assert make(40000).stdout.startswith('fat_plan'), 'a volume that is too small'
        for place_of_fault in (9, 40, 200, 20000):
            assert '-5' in make(262144, place_of_fault).stdout, 'a changed sector was not noticed'
        damaged = bytearray(packed.read_bytes())
        damaged[len(damaged) // 2] ^= 1
        packed.write_bytes(damaged)
        assert '-2' in make(262144).stdout, 'a damaged PAK was not noticed'
    print('The volumes are right.')


if __name__ == '__main__':
    main()
