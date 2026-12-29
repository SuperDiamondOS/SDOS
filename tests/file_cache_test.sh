#!/bin/sh
# The file cache of the C library, on the host: with memory checks, with thread checks, much and little memory, a drive that refuses writes.
set -e; R=$(cd "$(dirname "$0")/.." && pwd); W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; cd "$R"
F="-g -O1 -w -Wno-incompatible-pointer-types -DSDOS_X86_64 -Ivendor/musl/build/sdos -Isrc/files/SDOS/LIBS/KERNEL.LIB -Isrc/files/SDOS/LIBS/NET/TCP.LIB tests/file_cache_test.c -lpthread"
gcc -fsanitize=address,undefined -fno-sanitize-recover=undefined $F -o "$W/a"; gcc -O2 $F -o "$W/f"
export MS=${MS:-15000}; for n in 32 40 1000; do for x in a f; do ( BLOCKS=$n "$W/$x" > "$W/$x$n.txt" 2>&1; echo "exit $?" >> "$W/$x$n.txt" ) & done; done
for x in a f; do ( REFUSE=40 BLOCKS=100 "$W/$x" > "$W/refuse-$x.txt" 2>&1; echo "exit $?" >> "$W/refuse-$x.txt" ) & done       # a drive that refuses some writes
wait
rc=0; for i in "$W"/*.txt; do echo "== $(basename "$i" .txt)"; head -30 "$i"; grep -q "^exit 0" "$i" || rc=1; done; exit $rc