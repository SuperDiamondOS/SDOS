#!/bin/sh
set -eu
cd "$(dirname "$0")/../../.."
src=vendor/openlibm
ARCH=${ARCH:-i686}
case "$ARCH" in
    i686) machine='-m32 -mno-sse -mno-sse2 -mno-mmx -mfpmath=387'; asm=i387 ;;
    x86_64) machine='-m64 -mno-red-zone -mno-avx -mno-mmx'; asm=amd64 ;;
    *) echo 'unsupported OpenLibm architecture' >&2; exit 1 ;;
esac
out=build/vendor/openlibm/$ARCH
mkdir -p "$out"
flags="$machine -Os -ffreestanding -fno-pie -fno-stack-protector -fno-builtin -fno-strict-aliasing -ffunction-sections -fdata-sections -D__BSD_VISIBLE -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0"
digest=$({ printf '%s\n' "$flags"; sha256sum vendor/openlibm/build/build.sh; find "$src" -name '*.h' -print0 | sort -z | xargs -0 sha256sum; } | sha256sum | cut -d' ' -f1)
names='common e_acos e_acosh e_asin e_atan2 e_atanh e_cosh e_exp e_fmod e_hypot e_log e_log10 e_log2 e_pow e_rem_pio2 e_sinh k_cos k_exp k_rem_pio2 k_sin k_tan s_asinh s_atan s_cbrt s_ceil s_copysign s_cos s_exp2 s_expm1 s_fabs s_floor s_fmax s_fmin s_log1p s_scalbn s_sin s_tan s_tanh s_trunc s_round s_rint s_lrint s_frexp s_modf'
objects=''
for name in $names sqrt; do
    file="$src/src/$name.c"
    [ "$name" != sqrt ] || file="$src/$asm/e_sqrt.S"
    [ "$name" != s_lrint ] || file="$src/$asm/s_lrint.S"
    stamp=$(printf '%s\n%s\n' "$digest" "$(sha256sum "$file")" | sha256sum | cut -d' ' -f1)
    objects="$objects $out/$name.o"
    if [ -f "$out/$name.o" ] && [ -f "$out/$name.sha256" ] && [ "$(cat "$out/$name.sha256")" = "$stamp" ]; then continue; fi
    echo "Compiling OpenLibm $name..."
    gcc $flags -I"$src" -I"$src/include" -I"$src/$asm" -I"$src/src" -c "$file" -o "$out/$name.o"
    printf '%s\n' "$stamp" > "$out/$name.sha256"
done
ar rcs "$out/libopenlibm.a" $objects
