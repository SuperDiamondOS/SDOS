#!/bin/sh
# volume_links_test.sh [IMAGE] [VOLUME.C]
set -eu
cd "$(dirname "$0")/.."
fixture=${1:-build/tests/volume-v2-fixture/dist/os.img}
test -f "$fixture"
out=$(mktemp -d "${TMPDIR:-/tmp}/volume-links.XXXXXX")
trap 'rm -rf "$out"' EXIT
includes="-Isrc/kernel/core/volume -Isrc/kernel/core/users -Isrc/kernel/core/fat32 -Isrc/kernel/core/disk -Isrc/kernel/core/types -Isrc/kernel/core/task -Isrc/kernel/core/kernel_api -Isrc/files/SDOS/LIBS/KERNEL.LIB"
gcc -O1 -g -DSDOS_X86_64 -fno-pie -no-pie -fsanitize=address,undefined -fno-sanitize-recover=all $includes \
    tests/volume_links_test.c src/kernel/core/fat32/fat32.c src/kernel/core/users/users.c \
    src/kernel/core/users/password.c "${2:-src/kernel/core/volume/volume.c}" -o "$out/test"
ASAN_OPTIONS=detect_leaks=0 "$out/test" "$fixture"
