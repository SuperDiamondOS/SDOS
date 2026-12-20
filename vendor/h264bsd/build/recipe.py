from pathlib import Path
from vendor_support import decoder

def prepare(b):
    return decoder(b, 'h264bsd', sorted(Path('vendor/h264bsd').glob('*.c')), ['-Ivendor/h264bsd'])
