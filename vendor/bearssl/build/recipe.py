from pathlib import Path
import shlex
from vendor_support import OPT, NOSIMD, archive

def prepare(b):
    flags = shlex.split('-Ivendor/bearssl/inc -Ivendor/bearssl/src -DBR_USE_UNIX_TIME=0 -DBR_AES_X86NI=0 -DBR_SSE2=0 -DBR_RDRAND=0 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0')
    if b.arch == 'x86_64':
        b.run(['sh', 'vendor/bearssl/build/x86_64/build.sh'])
        return flags, ['build/vendor/bearssl/x86_64/libbearssl.a']
    if b.arch == 'arm32':
        output = Path('build/vendor/bearssl/arm32') / b.board / 'libbearssl.a'
        if output.is_file():
            return flags, [str(output)]
        sources = [p for p in sorted(Path('vendor/bearssl/src').rglob('*.c')) if p.name != 'sysrng.c']
        return flags, [archive(b, 'bearssl', sources, flags)]
    cache = Path('build/vendor/bearssl')
    objects = sorted(p for p in cache.rglob('*.o') if 'x86_64' not in p.parts and 'arm32' not in p.parts)
    if not objects:
        for source in sorted(Path('vendor/bearssl/src').rglob('*.c')):
            if source.as_posix().endswith('/rand/sysrng.c'):
                continue
            obj = cache / source.relative_to('vendor/bearssl/src').with_suffix('.o')
            objects.append(b.compile(source, obj, ['-m32', *OPT, *NOSIMD, *flags]))
    else:
        print('BearSSL i686 vendor objects: cached.', flush=True)
    return flags, list(map(str, objects))
