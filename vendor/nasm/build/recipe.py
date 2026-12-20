"""NASM 2.16.03 for SDOS (/SDOS/PROGRAMS/SDCUTILS/NASM.BIN, x86_64).

Like TinyCC: NASM's C sources are compiled against the host's glibc headers
(declarations only) with a hand-written config.h (build/sdos/config.h, no
./configure run), linked into one relocatable object, and NASM.BIN supplies
the libc (TCC.BIN/sdos_libc.c). nasm.c's main() is renamed nasm_main.

Installed next to it under /SDOS/PROGRAMS/SDCUTILS/NASM:
  INCLUDE/SDOSAPI.INC   %define API_<field> <byte offset> for every
                        struct KernelApi field, generated from user_api.h
Examples (shared with SDCASM) are in /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/ASM.
"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import subprocess

ROOT = Path('vendor/nasm')
NASMDIR = 'SDOS/PROGRAMS/SDCUTILS/NASM'
DIRECTORIES = ['asm', 'nasmlib', 'common', 'output', 'x86', 'stdlib', 'macros']
# Disassembler tables (ndisasm only) and errfile.c (ndisasm's error_file).
EXCLUDE = {'x86/insnsd.c', 'x86/regdis.c', 'nasmlib/errfile.c'}
FLAGS = ['-m64', '-mno-red-zone', '-mno-avx', '-mno-mmx', '-msse', '-msse2', '-mfpmath=sse',
         '-Os', '-ffreestanding', '-fno-pie', '-fno-stack-protector', '-fno-builtin', '-fno-strict-aliasing',
         '-ffunction-sections', '-fdata-sections', '-U_FORTIFY_SOURCE', '-D_FORTIFY_SOURCE=0',
         '-D__SDOS__', '-DHAVE_CONFIG_H', '-Dmain=nasm_main',
         '-Ivendor/nasm', '-Ivendor/nasm/include', '-Ivendor/nasm/asm', '-Ivendor/nasm/x86',
         '-Ivendor/nasm/output', '-Ivendor/nasm/config']


def api_offsets(b):
    """%define API_<name> <offset> for struct KernelApi, via the host compiler."""
    header = Path('src/files/SDOS/LIBS/KERNEL.LIB/user_api.h')
    text = header.read_text()
    body = text[text.index('struct KernelApi {'):]
    body = body[:body.index('\n};')]
    names = re.findall(r'\(\s*\*\s*(\w+)\s*\)\s*\(', body)
    work = Path('build/vendor/nasm/x86_64')
    work.mkdir(parents=True, exist_ok=True)
    probe = work / 'api_offsets.c'
    lines = ['#include <stddef.h>', '#include <stdio.h>', '#include "user_api.h"', 'int main(void) {']
    lines += [f'    printf("%%define API_{n} %lu\\n", (unsigned long)offsetof(struct KernelApi, {n}));' for n in names]
    lines += ['    return 0;', '}']
    source = '\n'.join(lines) + '\n'
    if not probe.is_file() or probe.read_text() != source:
        probe.write_text(source)
    program = work / 'api_offsets'
    b.cached_command(program, [probe, header, *header.parent.glob('*.h')],
                     ['gcc', '-m64', '-DSDOS_X86_64', '-I' + str(header.parent), str(probe), '-o', str(program)],
                     'Generating NASM KernelApi offsets')
    output = work / 'SDOSAPI.INC'
    generated = ('; SDOS KernelApi field offsets (generated from user_api.h).\n'
                 '; _start receives struct KernelApi* in rdi: call [rdi + API_print] etc.\n'
                 + subprocess.check_output([str(program)], text=True))
    if not output.is_file() or output.read_text() != generated:
        output.write_text(generated)
    return output


def prepare(b):
    if b.arch != 'x86_64':
        raise ValueError('NASM is built for x86_64 only (SDOS_ARCHS="x86_64")')
    # config/config.h is a copy of build/sdos/config.h (vendored, not generated).
    headers = sorted(ROOT.glob('**/*.h')) + [Path(__file__)]
    sources = [p for d in DIRECTORIES for p in sorted((ROOT / d).glob('*.c'))
               if p.relative_to(ROOT).as_posix() not in EXCLUDE]
    cache = Path('build/vendor/nasm/x86_64')

    def compile_one(source):
        output = cache / (source.relative_to(ROOT).as_posix().replace('/', '_') + '.o')
        return b.cached_command(output, [source, *headers], ['gcc', *FLAGS, '-c', str(source), '-o', str(output)],
                                'Compiling NASM ' + source.relative_to(ROOT).as_posix())
    with ThreadPoolExecutor(max_workers=4) as workers:
        objects = list(workers.map(compile_one, sources))
    combined = cache / 'nasm.o'
    b.cached_command(combined, objects, ['ld', '-r', *map(str, objects), '-o', str(combined)], 'Linking NASM')
    b.installed[f'{NASMDIR}/INCLUDE/SDOSAPI.INC'] = api_offsets(b)
    # Examples are shared by all SDOS assemblers: src/static_files/SDOS/PROGRAMS/SDCUTILS/EXAMPLES/ASM.
    return [], [str(combined)]
