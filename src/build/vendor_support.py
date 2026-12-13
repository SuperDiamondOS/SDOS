"""Architecture-neutral build primitives shared by vendor-owned recipes."""
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import shlex
import subprocess

OPT = shlex.split('-Os -ffreestanding -fno-pie -fno-stack-protector -fno-builtin -ffunction-sections -fdata-sections')
NOSIMD = shlex.split('-mno-sse -mno-sse2 -mno-mmx -msoft-float -fno-tree-vectorize -DBR_AES_X86NI=0 -DBR_SSE2=0 -DBR_RDRAND=0')


def libgcc(b):
    return subprocess.check_output(['gcc', '-m64' if b.arch == 'x86_64' else '-m32',
                                    '-print-libgcc-file-name'], text=True).strip()


def archive(b, name, sources, extra=()):
    cache = Path('build/vendor') / name / 'arm32' / b.board
    flags = b.flags + ['-fpie', '-mno-movt', '-ffunction-sections', '-fdata-sections', '-fno-strict-aliasing', *extra]
    def compile_one(item):
        i, source = item
        output = cache / (str(i) + '-' + source.stem + '.o')
        return b.cached_command(output, [source], [b.cc, *flags, '-c', str(source), '-o', str(output)], 'Compiling [arm32] ' + str(source))
    with ThreadPoolExecutor(max_workers=2) as workers:
        objects = list(workers.map(compile_one, enumerate(sources)))
    result = cache / ('lib' + name + '.a')
    b.cached_command(result, objects, [str(Path(b.cc).with_name('llvm-ar')), 'rcs', str(result), *map(str, objects)], 'Archiving ARM ' + name)
    return str(result)


def decoder(b, name, sources, flags, no_simd=True):
    if b.arch == 'arm32':
        return flags, [archive(b, name, sources, flags)]
    native = b.arch == 'x86_64'
    output = Path('build/vendor') / name / ('x86_64/decoder.o' if native else name + '.o')
    machine = ['-m64', '-mno-red-zone', '-mno-avx', '-mno-mmx'] if native else ['-m32']
    cflags = [*machine, *OPT, *flags, '-U_FORTIFY_SOURCE', '-D_FORTIFY_SOURCE=0',
              *(NOSIMD if no_simd and not native else [])]
    b.cached_command(output, [*sources, *Path('vendor', name).glob('*.h')],
                     ['gcc', *cflags, '-r', *map(str, sources), '-o', str(output)], 'Building vendor ' + name)
    return flags + (['-msse2', '-mfpmath=sse'] if native else []), [str(output)]
