#!/bin/bash
# The allocator for the memory of programs, 32 and 64 bit, with the compiler's checks for undefined behaviour
# user_pages_test.sh [STEPS]
set -e
cd "$(dirname "$0")/.."
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
flags="-std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-function -Isrc/kernel/core/kernel_api -Isrc/kernel/core/types"
run() {
  gcc -m$1 $3 $flags -fsanitize=undefined -fno-sanitize-recover=all tests/user_pages_test.c -o "$out/t$1" && "$out/t$1" $2
}
run 64 "$1" -DSDOS_X86_64 & a=$!
run 32 "$1" & b=$!
bad=0; wait $a || bad=1; wait $b || bad=1
exit $bad
