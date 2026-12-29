"""SDC tools for SDOS: SDCASM.BIN (SDC_ASM_COMPILER) and SDCC.BIN
(SDC_C_COMPILER) under /SDOS/PROGRAMS/SDCUTILS, for x86_64, i686 and arm32.
Each build of the tools compiles for its own architecture by default and for
the others with --target=.

The shared, freestanding tool code (vendor/sdcutils/src) and the SDOS host
layer (hosts/sdos: KernelApi files, memory, console, argv) are compiled into
one relocatable object. Each wrapper app is just an app_main that hands its
command line to sdc_asm_main or sdc_cc_main, so the code in the SDOS apps is
exactly what ./sdcutils_build.sh builds for Linux.

sdc_api_table.h (KernelApi function names, offsets, return kinds) is
generated from user_api.h by tools/gen_api_table.py.
"""
from pathlib import Path
import sys

from vendor_support import libgcc

ROOT = Path('vendor/sdcutils')
KERNEL_LIB = Path('src/files/SDOS/LIBS/KERNEL.LIB')
TARGETS = {
    'x86_64': ['-m64', '-mno-red-zone', '-DSDOS_X86_64'],
    'i686': ['-m32'],
}
FLAGS = ['-mno-sse', '-mno-sse2', '-mno-mmx', '-Os', '-ffreestanding', '-fno-pie',
         '-fno-stack-protector', '-fno-builtin', '-fno-tree-loop-distribute-patterns', '-fno-strict-aliasing',
         '-ffunction-sections', '-fdata-sections', '-U_FORTIFY_SOURCE', '-D_FORTIFY_SOURCE=0',
         '-D__SDOS__', '-I' + str(ROOT / 'include'), '-I' + str(KERNEL_LIB)]
SOURCES = ['src/sdc_util.c', 'src/sdc_asm.c', 'src/sdc_cpp.c', 'src/sdc_cc.c', 'src/sdc_tools.c', 'hosts/sdos/host_sdos.c']


def prepare(b):
    work = Path('build/vendor/sdcutils') / b.arch / (b.board or '')
    work.mkdir(parents=True, exist_ok=True)
    generator = ROOT / 'tools/gen_api_table.py'
    table = work / 'sdc_api_table.h'
    b.cached_command(table, [generator, *sorted(KERNEL_LIB.glob('*.h'))],
                     [sys.executable, str(generator), str(KERNEL_LIB / 'user_api.h'), str(work), str(table)],
                     'Generating SDC KernelApi table')
    headers = [table, *sorted((ROOT / 'include').glob('*.h')), *sorted((ROOT / 'src').glob('*.h')), *sorted(KERNEL_LIB.glob('*.h')), Path(__file__)]
    if b.arch == 'arm32':   # the board's own CPU flags; memcpy and friends come from src/runtime/arm32
        compiler, flags = b.cc, [*b.flags, '-fpie', '-mno-movt', '-fno-strict-aliasing', '-D__SDOS__',
                                 '-I' + str(ROOT / 'include'), '-I' + str(KERNEL_LIB)]
    else:
        compiler, flags = 'gcc', [*TARGETS[b.arch], *FLAGS]
    objects = []
    for source in SOURCES:
        path = ROOT / source
        output = work / (Path(source).stem + '.o')
        objects.append(b.cached_command(output, [path, *headers],
                                        [compiler, *flags, '-I' + str(work), '-c', str(path), '-o', str(output)],
                                        'Compiling sdcutils ' + source))
    combined = work / 'sdcutils.o'
    b.cached_command(combined, objects, [b.ld, *(['-m', 'elf_i386'] if b.arch == 'i686' else []), '-r', *map(str, objects), '-o', str(combined)], 'Linking sdcutils')
    libraries = [str(combined)]
    if b.arch == 'i686':   # 64-bit division; build.py adds libgcc on the other targets
        libraries.append(libgcc(b))
    return ['-I' + str(ROOT / 'include')], libraries
