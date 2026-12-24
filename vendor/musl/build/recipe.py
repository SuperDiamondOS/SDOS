"""musl as the C library of programs ported to SDOS (x86_64).

sysroot(b) builds it and returns the archive (include/ and lib/) that recipes of
ported programs unpack; tools() lists the files those recipes depend on.
"""
import os
from pathlib import Path

ROOT = Path('vendor/musl')
SDOS = ROOT / 'build/sdos'


def files(folder, skip=()):
    found = []
    for base, folders, names in os.walk(folder):   # no extra file access per entry (slow on WSL)
        folders[:] = [f for f in folders if f not in skip]
        found += [Path(base) / n for n in names if n not in skip]
    return sorted(found)


def tools():
    return [SDOS / name for name in ('sdos-gcc', 'posix64.ld', 'postlink.py')]


def sysroot(b):
    if b.arch != 'x86_64':
        raise ValueError('The SDOS C library is built for x86_64 only (SDOS_ARCHS="x86_64")')
    output = Path('build/vendor/musl/x86_64/sysroot.tar')
    inputs = [ROOT / 'Makefile', ROOT / 'configure', ROOT / 'VERSION', *files(ROOT / 'arch'), *files(ROOT / 'crt'),
              *files(ROOT / 'include'), *files(ROOT / 'ldso'), *files(ROOT / 'src'), *files(ROOT / 'tools'),
              SDOS / 'build.sh', SDOS / 'posix.c', SDOS / 'filecache.h', SDOS / 'syscall_arch.h', SDOS / 'syscall_cp.c',
              *sorted(Path('src/files/SDOS/LIBS/KERNEL.LIB').glob('*.h')), Path('src/files/SDOS/LIBS/NET/TCP.LIB/transport.h'), Path('src/kernel/arch_specific/x86_64/bin_entry.asm')]
    b.license_inputs.add(ROOT / 'Makefile')
    return b.cached_command(output, inputs, ['sh', str(SDOS / 'build.sh'), str(output)], 'Building vendor musl')


def prepare(b):
    return [], [str(sysroot(b))]
