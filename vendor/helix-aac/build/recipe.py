from pathlib import Path
from vendor_support import decoder

def prepare(b):
    names = 'aacdec aactabs bitstream buffers dct4 decelmnt dequant fft filefmt huffmanaac hufftabs imdct noiseless pns stproc tns trigtabs'.split()
    return decoder(b, 'helix-aac', [Path('vendor/helix-aac') / (n + '.c') for n in names],
                   ['-Ivendor/helix-aac', '-DSDOS_FREESTANDING', '-DAAC_MAX_NCHANS=2'])
