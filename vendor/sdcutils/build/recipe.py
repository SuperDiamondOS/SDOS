"""SDC tools for SDOS: SDCASM.BIN (SDC_ASM_COMPILER) and SDCC.BIN
(SDC_C_COMPILER) under /SDOS/PROGRAMS/SDCUTILS, x86_64.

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

ROOT = Path('vendor/sdcutils')
KERNEL_LIB = Path('src/files/SDOS/LIBS/KERNEL.LIB')
FLAGS = ['-m64', '-mno-red-zone', '-mno-sse', '-mno-sse2', '-mno-mmx', '-Os', '-ffreestanding', '-fno-pie',
         '-fno-stack-protector', '-fno-builtin', '-fno-tree-loop-distribute-patterns', '-fno-strict-aliasing',
         '-ffunction-sections', '-fdata-sections', '-U_FORTIFY_SOURCE', '-D_FORTIFY_SOURCE=0',
         '-DSDOS_X86_64', '-D__SDOS__', '-I' + str(ROOT / 'include'), '-I' + str(KERNEL_LIB)]
SOURCES = ['src/sdc_util.c', 'src/sdc_asm.c', 'src/sdc_cpp.c', 'src/sdc_cc.c', 'src/sdc_tools.c', 'hosts/sdos/host_sdos.c']


def prepare(b):
    if b.arch != 'x86_64':
        raise ValueError('sdcutils is built for x86_64 only (SDOS_ARCHS="x86_64")')
    work = Path('build/vendor/sdcutils/x86_64')
    work.mkdir(parents=True, exist_ok=True)
    generator = ROOT / 'tools/gen_api_table.py'
    table = work / 'sdc_api_table.h'
    b.cached_command(table, [generator, *sorted(KERNEL_LIB.glob('*.h'))],
                     [sys.executable, str(generator), str(KERNEL_LIB / 'user_api.h'), str(work), str(table)],
                     'Generating SDC KernelApi table')
    headers = [table, *sorted((ROOT / 'include').glob('*.h')), *sorted(KERNEL_LIB.glob('*.h')), Path(__file__)]
    objects = []
    for source in SOURCES:
        path = ROOT / source
        output = work / (Path(source).stem + '.o')
        objects.append(b.cached_command(output, [path, *headers],
                                        ['gcc', *FLAGS, '-I' + str(work), '-c', str(path), '-o', str(output)],
                                        'Compiling sdcutils ' + source))
    combined = work / 'sdcutils.o'
    b.cached_command(combined, objects, ['ld', '-r', *map(str, objects), '-o', str(combined)], 'Linking sdcutils')
    return ['-I' + str(ROOT / 'include')], [str(combined)]
