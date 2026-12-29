#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d "${TMPDIR:-/tmp}/disk-lazy.XXXXXX")
trap 'rm -rf "$out"' EXIT
for bits in 64 32; do
    wide=; [ $bits = 64 ] && wide=-DSDOS_X86_64
    gcc -m$bits $wide -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-address -Isrc/kernel/core/disk -Isrc/kernel/core/types \
        -Isrc/files/SDOS/LIBS/KERNEL.LIB -fsanitize=address,undefined -fno-sanitize-recover=all \
        tests/disk_lazy_test.c -o "$out/test$bits"
    "$out/test$bits"
done
