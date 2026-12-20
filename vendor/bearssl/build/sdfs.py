"""Minimal BearSSL dependency set for freestanding SDFS authenticated storage."""
from pathlib import Path

SOURCES = (
    'symcipher/aes_ct.c', 'symcipher/aes_ct_enc.c', 'symcipher/aes_ct_ctr.c',
    'aead/gcm.c', 'hash/ghash_ctmul32.c', 'hash/sha2small.c',
    'mac/hmac.c', 'kdf/hkdf.c', 'codec/dec32be.c', 'codec/enc32be.c',
)


def kernel_objects(builder):
    root = Path('vendor/bearssl')
    flags = builder.flags + [
        '-Os', '-ffunction-sections', '-fdata-sections', '-fno-builtin',
        '-I' + str(root / 'inc'), '-I' + str(root / 'src'),
        '-DBR_AES_X86NI=0', '-DBR_SSE2=0', '-DBR_RDRAND=0',
        '-U_FORTIFY_SOURCE', '-D_FORTIFY_SOURCE=0',
    ]
    dependencies = [Path(__file__), *sorted(root.glob('inc/*.h')),
                    root / 'src/inner.h', root / 'src/config.h']
    return [builder.compile(root / 'src' / name,
                            builder.out / 'kernel/vendor/bearssl' / (name + '.o'),
                            flags, dependencies=dependencies)
            for name in SOURCES]
