"""musl as the C library of programs ported to SDOS (x86_64).

sysroot(b) builds it and returns the archive (include/ and lib/) that recipes of
ported programs unpack; tools() lists the files those recipes depend on.
"""
from pathlib import Path

ROOT = Path('vendor/musl')
SDOS = ROOT / 'build/sdos'


def files(folder, skip=()):
    return [p for p in sorted(Path(folder).rglob('*')) if p.is_file() and not set(p.relative_to(folder).parts) & set(skip)]


def tools():
    return [SDOS / name for name in ('sdos-gcc', 'posix64.ld', 'postlink.py')]


def sysroot(b):
    if b.arch != 'x86_64':
        raise ValueError('The SDOS C library is built for x86_64 only (SDOS_ARCHS="x86_64")')
    output = Path('build/vendor/musl/x86_64/sysroot.tar')
    inputs = [ROOT / 'Makefile', ROOT / 'configure', ROOT / 'VERSION', *files(ROOT / 'arch'), *files(ROOT / 'crt'),
              *files(ROOT / 'include'), *files(ROOT / 'ldso'), *files(ROOT / 'src'), *files(ROOT / 'tools'),
              SDOS / 'build.sh', SDOS / 'posix.c', SDOS / 'syscall_arch.h', SDOS / 'syscall_cp.c',
              *sorted(Path('src/files/SDOS/LIBS/KERNEL.LIB').glob('*.h')), Path('src/files/SDOS/LIBS/NET/TCP.LIB/transport.h'), Path('src/kernel/arch_specific/x86_64/bin_entry.asm')]
    b.license_inputs.add(ROOT / 'Makefile')
    return b.cached_command(output, inputs, ['sh', str(SDOS / 'build.sh'), str(output)], 'Building vendor musl')


def prepare(b):
    return [], [str(sysroot(b))]
