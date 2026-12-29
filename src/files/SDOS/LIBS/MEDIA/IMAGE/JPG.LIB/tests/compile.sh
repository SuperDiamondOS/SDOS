#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../../../../../../../.." && pwd)
cd "$ROOT"
OUT=research/media-jpeg
mkdir -p "$OUT"
INCLUDES="-Isrc/files/SDOS/GUI/APPS/BROWSER.BIN -Isrc/files/SDOS/LIBS/KERNEL.LIB"
FLAGS="-Os -ffreestanding -fno-builtin -fno-stack-protector -Wall -Wextra -Werror"
SRC=src/files/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB/jpg.c
for bits in 32 64; do
    define=; [ "$bits" = 32 ] || define=-DSDOS_X86_64
    gcc -m"$bits" $define $FLAGS $INCLUDES -fno-pie -c "$SRC" -o "$OUT/jpg-$bits.o"
    test -z "$(nm -u "$OUT/jpg-$bits.o")"
    echo "PASS JPG compile: x86 $bits-bit, no undefined symbols"
done
for cpu in cortex-a15 arm1176jzf-s; do
    clang-19 --target=arm-none-eabi -mcpu="$cpu" -marm -mfloat-abi=soft -mno-unaligned-access \
        -DSDOS_ARM32 $FLAGS $INCLUDES -c "$SRC" -o "$OUT/jpg-$cpu.o"
    echo "PASS JPG compile: ARM32 $cpu"
done
