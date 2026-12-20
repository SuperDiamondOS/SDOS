from pathlib import Path
from vendor_support import libgcc

def prepare(b):
    if b.arch == 'arm32':
        b.env['SDOS_LLVM_BIN'] = str(Path(b.cc).parent)
        b.env['SDOS_ARM_HEADERS'] = str(b.arm_root / 'usr/include/newlib')
        folder = 'build/vendor/ffmpeg/arm32/' + b.board
        tail = b.vendor('openlibm')[1]
    else:
        folder = 'build/vendor/ffmpeg' + ('/x86_64' if b.arch == 'x86_64' else '')
        tail = [libgcc(b)]
    b.run(['sh', 'vendor/ffmpeg/build/build.sh'])
    return ['-Ivendor/ffmpeg', '-I' + folder, '-Ivendor/stb'], ['--start-group',
            folder + '/libavcodec/libavcodec.a', folder + '/libavutil/libavutil.a', *tail, '--end-group']
