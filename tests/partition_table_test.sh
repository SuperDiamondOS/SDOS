#!/bin/sh
# partition_table.h in memory, with the readers of SDOS, and sfdisk of Linux on the result.
set -eu
cd "$(dirname -- "$0")/.."
work=$(mktemp -d); trap 'rm -rf -- "$work"' EXIT
inc="-Isrc/kernel/core/disk -Isrc/kernel/core/types -Isrc/files/SDOS/LIBS/KERNEL.LIB"
for bits in 64 32; do
    flags="-m$bits -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined"
    if [ "$bits" = 64 ]; then flags="$flags -DSDOS_X86_64"; fi
    gcc $flags $inc -Dpartition_driver=mbr_driver -c src/files/SDOS/DRIVERS/PARTITION/MBR.LIB/mbr.c -o "$work/mbr.o"
    gcc $flags $inc -Dpartition_driver=gpt_driver -c src/files/SDOS/DRIVERS/PARTITION/GPT.LIB/gpt.c -o "$work/gpt.o"
    gcc $flags $inc tests/partition_table_test.c "$work/mbr.o" "$work/gpt.o" -o "$work/test"
    "$work/test" "$work"
done
PATH=$PATH:/sbin:/usr/sbin
for image in gpt gpt2 mbr; do
    sfdisk --verify "$work/$image.img" > "$work/$image.txt" 2>&1 || { cat "$work/$image.txt"; exit 1; }
    if grep -iE 'corrupt|invalid|mismatch|damaged' "$work/$image.txt"; then exit 1; fi
    sfdisk -d "$work/$image.img" | grep 'start='
done
