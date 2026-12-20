from pathlib import Path
from vendor_support import archive

def prepare(b):
    if b.arch != 'arm32':
        b.run(['sh', 'vendor/openlibm/build/build.sh'])
        return [], [f'build/vendor/openlibm/{b.arch}/libopenlibm.a']
    names = '''common e_acos e_acosh e_asin e_atan2 e_atanh e_cosh e_exp e_fmod e_hypot e_log e_log10 e_log2 e_pow e_rem_pio2 e_sinh e_sqrt k_cos k_exp k_rem_pio2 k_sin k_tan s_asinh s_atan s_cbrt s_ceil s_copysign s_cos s_exp2 s_expm1 s_fabs s_floor s_fmax s_fmin s_log1p s_scalbn s_sin s_tan s_tanh s_trunc s_round s_rint s_frexp s_modf s_erf'''.split()
    flags = ['-D__BSD_VISIBLE', '-Ivendor/openlibm', '-Ivendor/openlibm/include', '-Ivendor/openlibm/src']
    return [], [archive(b, 'openlibm', [Path('vendor/openlibm/src') / (n + '.c') for n in names], flags)]
