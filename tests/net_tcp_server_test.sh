#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/tests/net-tcp-v2
includes='-Isrc/kernel/core/types -Isrc/kernel/core/net -Isrc/kernel/core/ata_disk -Isrc/kernel/core/terminal -Isrc/kernel/core/textdisp -Isrc/kernel/arch_specific/x86 -Isrc/files/SDOS/LIBS/KERNEL.LIB'
flags='-O1 -g -ffunction-sections -fdata-sections -fsanitize=address,undefined -fno-omit-frame-pointer'
for bits in 32 64; do
    arch="-m$bits"; [ "$bits" != 64 ] || arch="$arch -DSDOS_X86_64"
    gcc $arch $flags $includes tests/net_tcp_server_test.c -Wl,--gc-sections -o build/tests/net-tcp-v2/server$bits
    ASAN_OPTIONS=detect_leaks=1 build/tests/net-tcp-v2/server$bits
done
