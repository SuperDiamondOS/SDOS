#!/bin/sh
# Builds the SDC tools (vendor/sdcutils) as Linux programs, so the compilers
# can be tested without rebuilding SDOS:
#
#   ./sdcutils_build.sh          -> dist/x86_64/sdcutils/linux/{sdcasm,sdcc,sdcrun}
#   ./sdcutils_build.sh test     build, then compile vendor/sdcutils/tests and
#                                the SDCUTILS examples and run them with sdcrun
#   ARCH=i686 ./sdcutils_build.sh   32-bit Linux tools (sdcasm, sdcc; needs gcc-multilib)
#
# sdcasm/sdcc are the same SDC_ASM_COMPILER/SDC_C_COMPILER code that the
# SDOS SDCASM.BIN/SDCC.BIN wrappers embed; both always produce SDOS x86_64
# apps. sdcrun runs such an app on Linux with a stand-in KernelApi.
set -eu
cd "$(dirname "$0")"
ARCH=${ARCH:-x86_64}
case "$ARCH" in
    x86_64) MACHINE=-m64 ;;
    i686) MACHINE=-m32 ;;
    *) echo "sdcutils_build.sh: ARCH must be x86_64 or i686" >&2; exit 2 ;;
esac
CC=${CC:-gcc}
SRC=vendor/sdcutils
WORK=build/sdcutils/linux-$ARCH
OUT=dist/$ARCH/sdcutils/linux
KERNEL_LIB=src/files/SDOS/LIBS/KERNEL.LIB
mkdir -p "$WORK" "$OUT"

python3 "$SRC/tools/gen_api_table.py" "$KERNEL_LIB/user_api.h" "$WORK" "$WORK/sdc_api_table.h"
CFLAGS="$MACHINE -O2 -g -Wall -Wextra -Wno-unused-parameter -I$SRC/include -I$WORK"
CORE="$SRC/src/sdc_util.c $SRC/src/sdc_asm.c $SRC/src/sdc_cpp.c $SRC/src/sdc_cc.c $SRC/src/sdc_tools.c $SRC/hosts/linux/host_linux.c"
echo "[sdcutils] $ARCH: sdcasm"
$CC $CFLAGS $CORE "$SRC/hosts/linux/main_asm.c" -o "$OUT/sdcasm"
echo "[sdcutils] $ARCH: sdcc"
$CC $CFLAGS $CORE "$SRC/hosts/linux/main_cc.c" -o "$OUT/sdcc"
if [ "$ARCH" = x86_64 ]; then
    echo "[sdcutils] $ARCH: sdcrun"
    $CC $CFLAGS -DSDOS_X86_64 -I"$KERNEL_LIB" "$SRC/hosts/linux/sdcrun.c" -o "$OUT/sdcrun"
fi
echo "[sdcutils] built $OUT"

[ "${1:-}" = test ] || exit 0
[ "$ARCH" = x86_64 ] || { echo "sdcutils_build.sh: tests need ARCH=x86_64 (sdcrun)" >&2; exit 2; }
T=$WORK/tests
rm -rf "$T"; mkdir -p "$T"
fail=0
check() {   # name expected actual
    if cmp -s "$2" "$3"; then echo "PASS $1"; else echo "FAIL $1"; diff "$2" "$3" | head -20 || true; fail=1; fi
}
# C tests: the same program built by gcc (natively) and by sdcc (run by sdcrun).
for c in "$SRC"/tests/*.c; do
    name=$(basename "$c" .c)
    $CC -w -O0 -include "$SRC/tests/gcc_shim.h" "$c" -o "$T/$name.gcc"
    "$T/$name.gcc" one two > "$T/$name.expected"
    "$OUT/sdcc" "$c" -o "$T/$name.bin" > /dev/null
    "$OUT/sdcrun" "$T/$name.bin" one two > "$T/$name.out"
    check "sdcc $name" "$T/$name.expected" "$T/$name.out"
done
# Assembler tests: expected output in <name>.expected next to <name>.asm.
for a in "$SRC"/tests/*.asm; do
    name=$(basename "$a" .asm)
    "$OUT/sdcasm" "$a" -o "$T/$name.bin" > /dev/null
    "$OUT/sdcrun" "$T/$name.bin" > "$T/$name.out"
    check "sdcasm $name" "${a%.asm}.expected" "$T/$name.out"
done
# The SDCUTILS examples (also built by TCC and NASM on SDOS).
EXAMPLES=src/static_files/SDOS/PROGRAMS/SDCUTILS/EXAMPLES
for c in "$EXAMPLES"/C/HELLO.C "$EXAMPLES"/C/API.C; do
    name=$(basename "$c" .C)
    "$OUT/sdcc" "$c" -o "$T/EX_$name.bin" > /dev/null && "$OUT/sdcrun" "$T/EX_$name.bin" world > "$T/EX_$name.out" &&
        echo "PASS example C/$name.C" || { echo "FAIL example C/$name.C"; fail=1; }
done
"$OUT/sdcasm" "$EXAMPLES/ASM/HELLO.ASM" -o "$T/EX_HELLO_ASM.bin" > /dev/null && "$OUT/sdcrun" "$T/EX_HELLO_ASM.bin" > "$T/EX_HELLO_ASM.out" &&
    echo "PASS example ASM/HELLO.ASM" || { echo "FAIL example ASM/HELLO.ASM"; fail=1; }
exit $fail
