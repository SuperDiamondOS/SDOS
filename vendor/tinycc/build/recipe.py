"""TinyCC for SDOS (/SDOS/PROGRAMS/SDCUTILS/TCC.BIN, x86_64).

The compiler (tcc.c, ONE_SOURCE) is compiled against the host's glibc headers
for declarations only; every libc function it calls is implemented by the app
itself (TCC.BIN/sdos_libc.c) on top of KernelApi. tcc's main() is renamed to
tcc_main and called from the app's app_main.

Besides the object, the recipe installs what TCC needs at run time under
CONFIG_TCCDIR (/SDOS/PROGRAMS/SDCUTILS/TCC, see build/sdos/config.h):
  include/        TinyCC's own headers (stdarg.h, stddef.h, tccdefs.h, ...)
  include/sdos/   SDOS headers: KernelApi (user_api.h and its includes) and a
                  small C library (stdio.h, stdlib.h, string.h) for programs
  lib/            sdcrt.c (program entry, mini libc, setjmp), va_list.c and
                  libtcc1.c (TinyCC's arithmetic helpers)
"""
from pathlib import Path

ROOT = Path('vendor/tinycc')
TCCDIR = 'SDOS/PROGRAMS/SDCUTILS/TCC'
FLAGS = ['-m64', '-mno-red-zone', '-mno-avx', '-mno-mmx', '-msse', '-msse2', '-mfpmath=sse',
         '-Os', '-ffreestanding', '-fno-pie', '-fno-stack-protector', '-fno-builtin', '-fwrapv',
         '-fno-strict-aliasing', '-ffunction-sections', '-fdata-sections',
         '-U_FORTIFY_SOURCE', '-D_FORTIFY_SOURCE=0', '-D__SDOS__', '-DONE_SOURCE=1',
         '-DTCC_TARGET_X86_64', '-Dmain=tcc_main', '-Ivendor/tinycc/build/sdos', '-Ivendor/tinycc']


def prepare(b):
    if b.arch != 'x86_64':
        raise ValueError('TinyCC is built for x86_64 only (SDOS_ARCHS="x86_64")')
    inputs = sorted(ROOT.glob('*.c')) + sorted(ROOT.glob('*.h')) + [ROOT / 'build/sdos/config.h', Path(__file__)]
    output = Path('build/vendor/tinycc/x86_64/tcc.o')
    b.cached_command(output, inputs, ['gcc', *FLAGS, '-c', str(ROOT / 'tcc.c'), '-o', str(output)],
                     'Building vendor tinycc')
    for header in sorted((ROOT / 'include').glob('*.h')):
        b.installed[f'{TCCDIR}/include/{header.name}'] = header
    for header in sorted(Path('src/files/SDOS/LIBS/KERNEL.LIB').glob('*.h')):
        b.installed[f'{TCCDIR}/include/sdos/{header.name}'] = header
    for header in sorted((ROOT / 'build/sdos/include').glob('*.h')):
        b.installed[f'{TCCDIR}/include/sdos/{header.name}'] = header
    b.installed[f'{TCCDIR}/lib/sdcrt.c'] = ROOT / 'build/sdos/sdcrt.c'
    b.installed[f'{TCCDIR}/lib/va_list.c'] = ROOT / 'lib/va_list.c'
    b.installed[f'{TCCDIR}/lib/libtcc1.c'] = ROOT / 'lib/libtcc1.c'
    # Examples are shared by all SDOS compilers: src/static_files/SDOS/PROGRAMS/SDCUTILS/EXAMPLES/C.
    return [], [str(output)]
