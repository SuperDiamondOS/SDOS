from pathlib import Path
from vendor_support import archive, libgcc

def prepare(b):
    flags = ['-Ivendor/quickjs', '-Ivendor/stb']
    if b.arch == 'arm32':
        flags += ['-D__SDOS__', '-D_GNU_SOURCE', '-DCONFIG_VERSION="2026-06-04"', '-fwrapv']
        sources = [Path('vendor/quickjs') / (n + '.c') for n in ['quickjs','dtoa','libregexp','libunicode','cutils']]
        objects = [archive(b, 'quickjs', sources, flags)]
    else:
        b.run(['sh', 'vendor/quickjs/build/build.sh'])
        objects = [f'build/vendor/quickjs/{b.arch}/libquickjs.a']
    objects += b.vendor('openlibm')[1]
    return flags, ['--start-group', *objects, '--end-group', *([] if b.arch == 'arm32' else [libgcc(b)])]
