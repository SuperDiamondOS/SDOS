#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$root"
scratch=$(mktemp -d /tmp/sdos-partition.XXXXXX)
trap 'case "$scratch" in /tmp/sdos-partition.*) rm -rf -- "$scratch";; esac' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM HUP
inc="-Isrc/kernel/core/disk -Isrc/kernel/core/types -Isrc/kernel/core/fat32 -Isrc/kernel/core/users -Isrc/kernel/core/kernel_api -Isrc/files/SDOS/LIBS/KERNEL.LIB -Isrc/files/SDOS/GUI/CORE/GUI.BIN"
one_width() {
    bits=$1
    arch="-m$bits"; if [ "$bits" = 64 ]; then arch="$arch -DSDOS_X86_64"; fi
    flags="$arch -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie"
    gcc $flags $inc tests/partition_manage_test.c src/kernel/core/disk/disk.c -o "$scratch/partition$bits"
    "$scratch/partition$bits"
    gcc $flags $inc -Dpartition_driver=mbr_driver -c src/files/SDOS/DRIVERS/PARTITION/MBR.LIB/mbr.c -o "$scratch/mbr$bits.o"
    gcc $flags $inc -Dpartition_driver=gpt_driver -c src/files/SDOS/DRIVERS/PARTITION/GPT.LIB/gpt.c -o "$scratch/gpt$bits.o"
    gcc $flags $inc tests/storage_mutation_test.c src/kernel/core/disk/disk.c "$scratch/mbr$bits.o" "$scratch/gpt$bits.o" -o "$scratch/mutations$bits"
    "$scratch/mutations$bits"
    gcc $flags $inc tests/storage_table_test.c src/kernel/core/disk/disk.c "$scratch/mbr$bits.o" "$scratch/gpt$bits.o" -o "$scratch/tables$bits"
    "$scratch/tables$bits"
    gcc $flags $inc tests/storage_test.c src/kernel/core/disk/disk.c src/kernel/core/disk/fs_dispatch.c "$scratch/mbr$bits.o" "$scratch/gpt$bits.o" -o "$scratch/storage$bits"
    "$scratch/storage$bits"
    "$scratch/storage$bits" missing-drivers
    for test in diskmgr_partition disk_tools diskmgr_render; do
        gcc $flags $inc "tests/${test}_test.c" -o "$scratch/$test$bits"
        "$scratch/$test$bits" "${2:-$scratch/layout$bits.ppm}"
    done
    gcc $arch -Os -ffreestanding -fno-builtin -fno-pie -fno-stack-protector -ffunction-sections -fdata-sections -Wall -Wextra -Werror $inc \
        -c src/files/SDOS/GUI/APPS/DISKMGR.BIN/main.c -o "$scratch/diskmgr$bits.o"
    if [ "$bits" = 64 ]; then
        nasm -f elf64 src/kernel/arch_specific/x86_64/bin_entry.asm -o "$scratch/entry$bits.o"
        ld -m elf_x86_64 --gc-sections -T src/kernel/arch_specific/x86_64/module64.ld "$scratch/entry$bits.o" "$scratch/diskmgr$bits.o" -o "$scratch/diskmgr$bits.elf"
    else
        nasm -f elf32 src/runtime/bin_entry.asm -o "$scratch/entry$bits.o"
        ld -m elf_i386 -T src/files/SDOS/GUI/APPS/DISKMGR.BIN/user_bin.ld "$scratch/entry$bits.o" "$scratch/diskmgr$bits.o" -o "$scratch/diskmgr$bits.elf"
    fi
}
# Both at the same time; each has its own files.
one_width 64 "$@" & first=$!
one_width 32 "$@"
wait "$first"
echo 'PASS isolated memory-only storage + DISKMGR tests and freestanding 32/64-bit links'
