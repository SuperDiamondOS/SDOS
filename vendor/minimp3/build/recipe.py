from pathlib import Path
from vendor_support import decoder

def prepare(b):
    return decoder(b, 'minimp3', [Path('vendor/minimp3/sdos_minimp3.c')],
                   ['-Ivendor/minimp3', '-DMINIMP3_NO_SIMD'], no_simd=False)
