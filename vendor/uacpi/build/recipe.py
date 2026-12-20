from vendor_support import libgcc

def prepare(b):
    if b.arch == 'arm32':
        raise ValueError('uACPI is not configured for ARM')
    b.run(['sh', 'vendor/uacpi/build/build.sh'])
    folder = 'build/vendor/uacpi' + ('/x86_64' if b.arch == 'x86_64' else '')
    return ['-Ivendor/uacpi/include', '-DUACPI_REDUCED_HARDWARE', '-DUACPI_USE_BUILTIN_STRING'], [folder + '/libuacpi.a', libgcc(b)]
