#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/tests/net-ipv6
includes='-Isrc/kernel/core/types -Isrc/kernel/core/net -Isrc/kernel/core/ata_disk -Isrc/kernel/core/terminal -Isrc/kernel/core/textdisp -Isrc/kernel/arch_specific/x86 -Isrc/files/SDOS/LIBS/KERNEL.LIB'
for bits in 32 64; do
    arch="-m$bits"; [ "$bits" != 64 ] || arch="$arch -DSDOS_X86_64"
    gcc $arch -O1 -g -Wall -Wextra -Wno-misleading-indentation -Wno-unused-function -ffunction-sections -fdata-sections -fsanitize=address,undefined -fno-omit-frame-pointer $includes tests/net_ipv6_test.c -Wl,--gc-sections -o build/tests/net-ipv6/test$bits
    ASAN_OPTIONS=detect_leaks=0 build/tests/net-ipv6/test$bits
done
