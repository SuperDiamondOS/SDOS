"""Portable, decoder-only libwebp. No host C library or SIMD dependencies."""
from pathlib import Path
from vendor_support import OPT, libgcc


def prepare(b):
    root = Path('vendor/libwebp')
    sources = [root / n for n in (root / 'build/sources.txt').read_text().split()]
    sources.append(root / 'build/random.c')
    headers = sorted(root.rglob('*.h'))
    common = ['-I' + str(root / 'build/config'),
              '-I' + str(root / 'build/include'), '-I' + str(root),
              '-DHAVE_CONFIG_H', '-DNDEBUG',
              '-DWEBP_MAX_ALLOCABLE_MEMORY=67108864',
              '-include', str(root / 'build/freestanding.h')]
    flags = [*b.flags, *OPT, '-fno-strict-aliasing', *common]
    if b.arch == 'arm32':
        flags += ['-fpie', '-mno-movt']
    else:
        flags += ['-mno-sse', '-mno-sse2', '-mno-mmx', '-mno-avx',
                  '-msoft-float', '-fno-tree-vectorize']
    cache = Path('build/vendor/libwebp') / b.arch
    if b.arch == 'arm32':
        cache /= b.board
    objects = []
    for source in sources:
        output = cache / (source.parent.name + '-' + source.stem + '.o')
        objects.append(b.cached_command(output, [source, *headers],
            [b.cc, *flags, '-c', str(source), '-o', str(output)],
            'Compiling libwebp [' + b.arch + '] ' + str(source)))
    # Keep objects separate so the unit's --gc-sections removes encoder-only
    # helpers sharing upstream utility translation units.
    libraries = [str(p) for p in objects]
    if b.arch == 'i686':
        libraries.append(libgcc(b))
    return common, libraries
