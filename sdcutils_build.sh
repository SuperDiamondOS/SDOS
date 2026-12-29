#!/bin/sh
# Builds the SDC tools (vendor/sdcutils) as Linux programs, so the compilers
# can be tested without rebuilding SDOS:
#
#   ./sdcutils_build.sh          -> dist/x86_64/sdcutils/linux/{sdcasm,sdcc,sdcrun}
#   ./sdcutils_build.sh test     build, then compile vendor/sdcutils/tests and
#                                the SDCUTILS examples and run them with sdcrun:
#                                x86_64; i686 when gcc -m32 works; arm32 when
#                                qemu-arm, clang and lld are there
#   ARCH=i686 ./sdcutils_build.sh   32-bit Linux tools (sdcasm, sdcc; needs gcc-multilib)
#
# sdcasm/sdcc are the same SDC_ASM_COMPILER/SDC_C_COMPILER code that the
# SDOS SDCASM.BIN/SDCC.BIN wrappers embed. The Linux tools make x86_64 apps by
# default, i686 and arm32 ones with --target=. sdcrun (sdcrun32, sdcrun-arm)
# runs such an app on Linux with a stand-in KernelApi.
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
check() {   # name expected actual; no output at all is a failure too
    if [ -s "$2" ] && cmp -s "$2" "$3"; then echo "PASS $1"; else echo "FAIL $1"; diff "$2" "$3" | head -20 || true; fail=1; fi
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

# The 32-bit targets: programs against gcc -m32, then the objects of tests/abi
# mixed with the reference compiler's in both directions (calling convention).
programs() {   # target, runner, sdcc option, assembler example, gcc option
    target=$1; run=$2; cpu=$3; example=$4; plain=$5
    for name in features wide; do
        $CC -m32 $plain -w -O0 -include "$SRC/tests/gcc_shim.h" "$SRC/tests/$name.c" -o "$T/$name.gcc32"
        "$T/$name.gcc32" one two > "$T/$name.expected32"
        "$OUT/sdcc" --target=$target $cpu "$SRC/tests/$name.c" -o "$T/$name.$target.bin" > /dev/null || true
        timeout 60 $run "$T/$name.$target.bin" one two > "$T/$name.$target.out" || true
        check "sdcc $target $cpu $name" "$T/$name.expected32" "$T/$name.$target.out"
    done
    for c in HELLO API; do
        "$OUT/sdcc" --target=$target $cpu "$EXAMPLES/C/$c.C" -o "$T/EX_$c.$target.bin" > /dev/null && $run "$T/EX_$c.$target.bin" world > "$T/EX_$c.$target.out" &&
            echo "PASS example $target C/$c.C" || { echo "FAIL example $target C/$c.C"; fail=1; }
    done
    "$OUT/sdcasm" --target=$target "$EXAMPLES/ASM/$example" -o "$T/EX_ASM.$target.bin" > /dev/null || true
    $run "$T/EX_ASM.$target.bin" > "$T/EX_ASM.$target.out" || true
    check "example $target ASM/$example" "$T/EX_HELLO_ASM.out" "$T/EX_ASM.$target.out"
}
abi() {   # target, runner; $T/side_[ab].ref.o are the reference compiler's
    for side in side_a side_b; do "$OUT/sdcc" --target=$1 -c "$SRC/tests/abi/$side.c" -o "$T/$side.sdc.o" || true; done
    link_abi "$T/side_a.ref.o" "$T/side_b.ref.o" "$T/abi.ref"
    $2 "$T/abi.ref" > "$T/abi.expected"
    for pair in "sdc ref" "ref sdc" "sdc sdc"; do
        rm -f "$T/abi.out" "$T/abi.mix"
        link_abi "$T/side_a.${pair% *}.o" "$T/side_b.${pair#* }.o" "$T/abi.mix" && timeout 60 $2 "$T/abi.mix" > "$T/abi.out" || true
        check "abi $1: $pair" "$T/abi.expected" "$T/abi.out"
    done
}
if echo 'int main(void){return 0;}' | $CC -m32 -x c - -o "$T/m32" 2> /dev/null && "$T/m32"; then
    $CC -m32 -O2 -g -Wall -Wextra -Wno-unused-parameter -I$SRC/include -I$WORK -I"$KERNEL_LIB" "$SRC/hosts/linux/sdcrun.c" -o "$OUT/sdcrun32"
    programs i686 "$OUT/sdcrun32" "" HELLO32.ASM ""
    for side in side_a side_b; do $CC -m32 -O2 -w -c "$SRC/tests/abi/$side.c" -o "$T/$side.ref.o"; done
    link_abi() { $CC -m32 -O2 "$SRC/tests/abi/abi_host.c" "$1" "$2" -no-pie -z noexecstack -o "$3"; }
    abi i686 env
else echo "SKIP i686 (gcc -m32 does not work)"; fi
# clang, lld and libgcc: the arm32 build's own copies (src/build/toolchain; other
# folders with SDC_LLVM_ROOT and SDC_ARM_ROOT), else clang and lld from PATH
LLVM_ROOT=${SDC_LLVM_ROOT:-/tmp/sdos-llvm19-$(id -u)}
ARM_ROOT=${SDC_ARM_ROOT:-/tmp/sdos-arm-toolchain-$(id -u)}
LLVM=$LLVM_ROOT/usr/lib/llvm-19/bin
if [ -x "$LLVM/clang" ] && [ -x "$LLVM/ld.lld" ]; then
    export LD_LIBRARY_PATH="${LLVM%/bin}/lib:$LLVM_ROOT/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    CLANG=$LLVM/clang; LLD=$LLVM/ld.lld
else CLANG=$(command -v clang || true); LLD=$(command -v ld.lld || true); fi
LIBGCC=$(ls "$ARM_ROOT"/usr/lib/gcc/arm-none-eabi/*/libgcc.a 2> /dev/null | head -1)
if [ -x "$T/m32" ] && command -v qemu-arm > /dev/null && [ -n "$CLANG" ] && [ -n "$LLD" ] && [ -n "$LIBGCC" ]; then
    ARM="--target=arm-none-eabi -mcpu=arm1176jzf-s -marm -mfloat-abi=soft -ffreestanding -fno-pic -O2 -Wall -Wextra -Wno-unused-function -DSDOS_ARM32 -I$KERNEL_LIB -I$SRC/tests/abi"
    $CLANG $ARM -c "$SRC/hosts/linux/sdcrun_arm.c" -o "$T/sdcrun_arm.o" && $LLD -Ttext=0x100000 "$T/sdcrun_arm.o" "$LIBGCC" -o "$OUT/sdcrun-arm"
    for cpu in arm1176jzf-s cortex-a15; do programs arm32 "qemu-arm $OUT/sdcrun-arm" -mcpu=$cpu HELLOARM.S -funsigned-char; done
    $CLANG $ARM -DSDC_ABI_HOST -c "$SRC/hosts/linux/sdcrun_arm.c" -o "$T/abi_host.o"
    for side in side_a side_b; do $CLANG $ARM -c "$SRC/tests/abi/$side.c" -o "$T/$side.ref.o"; done
    link_abi() { $LLD -Ttext=0x100000 "$T/abi_host.o" "$1" "$2" "$LIBGCC" -o "$3"; }
    abi arm32 qemu-arm
else echo "SKIP arm32 (needs gcc -m32, qemu-arm, and the build's clang, lld and libgcc)"; fi
exit $fail
