#!/bin/sh
# app_users_test.sh IMAGE: an image with a system and a data volume (as for volume_test.sh)
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/tests/volume
includes="-Isrc/kernel/core/volume -Isrc/kernel/core/users -Isrc/kernel/core/fat32 -Isrc/kernel/core/disk -Isrc/kernel/core/types -Isrc/kernel/core/task -Isrc/kernel/core/kernel_api -Isrc/files/SDOS/LIBS/KERNEL.LIB"
gcc -O1 -g -DSDOS_X86_64 -fsanitize=address,undefined $includes tests/app_users_test.c \
    src/kernel/core/fat32/fat32.c src/kernel/core/users/users.c \
    src/kernel/core/users/password.c src/kernel/core/volume/volume.c \
    -o build/tests/volume/app-users-test
ASAN_OPTIONS=detect_leaks=0 build/tests/volume/app-users-test "$1"