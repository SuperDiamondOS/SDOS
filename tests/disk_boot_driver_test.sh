#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
inc="-Isrc/kernel/core/disk -Isrc/kernel/core/task -Isrc/kernel/core/types -Isrc/kernel/core/fat32 -Isrc/kernel/core/kernel_api -Isrc/files/SDOS/LIBS/KERNEL.LIB"
for bits in 64 32; do
    flags="-m$bits -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined"
    if [ "$bits" = 64 ]; then flags="$flags -DSDOS_X86_64"; fi
    gcc $flags $inc tests/disk_boot_driver_test.c tests/disk_loader_stubs.c \
        src/kernel/core/disk/disk.c src/kernel/core/disk/drivers.c -o "$out/test$bits"
    "$out/test$bits"
    "$out/test$bits" write
done