#!/bin/sh
# Files and volumes made by somebody who wants to break in: programs, pictures, videos, SDFS, FAT32.
# Also an SSH client that goes on after the end.
# usage: hostile_files_test.sh [ROUNDS] [SEED]
set -u
cd "$(dirname "$0")/.."
rounds=${1:-3000}; seed=${2:-7}
out=build/tests/hostile; mkdir -p "$out/tmp"; export TMPDIR="$PWD/$out/tmp"
fat="-Isrc/kernel/core/types -Isrc/kernel/core/disk -Isrc/kernel/core/fat32 -Isrc/kernel/core/users -Isrc/kernel/core/kernel_api -Isrc/files/SDOS/LIBS/KERNEL.LIB"
image=src/files/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB/decoder.c
browser=src/files/SDOS/GUI/APPS/BROWSER.BIN
check="-g -O1 -w -fsanitize=address,undefined -fno-sanitize=alignment -fno-sanitize-recover=undefined -fno-omit-frame-pointer -fno-pie -no-pie"
export ASAN_OPTIONS=detect_leaks=0:allocator_may_return_null=1
rm -f "$out/failed"
bad() { echo "FAIL $*"; echo x >>"$out/failed"; }
# The whole report of a failure stays in a file; what matters of it is shown.
run() {
    log="$out/log-$(basename "$1")-$2"
    if nice "$@" >"$log" 2>&1; then cat "$log"; else
        grep -E 'FAIL|ERROR|runtime error|SUMMARY|^    #[0-5] ' "$log"; bad "$* (all of it: $log)"
    fi
}
build() { nice gcc $check "$@" || { bad "cannot compile"; }; }
build -m64 -DSDOS_X86_64 $fat -Isrc/kernel/arch_specific/x86_64 -Isrc/kernel/core/terminal tests/hostile_elf_test.c src/kernel/arch_specific/x86_64/elf.c -o "$out/elf" &
build -m64 -DSDOS_X86_64 $fat -Ivendor/bearssl/inc -Isrc/files/SDOS/TERM/TOOLS/SSHD.BIN -Isrc/files/SDOS/LIBS/NET/TCP.LIB -Isrc/kernel/core/pty \
    -Wl,--unresolved-symbols=ignore-all tests/hostile_ssh_test.c -o "$out/ssh" &
for bits in 64 32; do
    flags="-m$bits"; [ $bits = 64 ] && flags="$flags -DSDOS_X86_64"
    build $flags -I$browser -Isrc/files/SDOS/LIBS/KERNEL.LIB -Isrc/files/SDOS/LIBS/MEDIA/VIDEO/MP4.LIB tests/hostile_media_test.c $image -o "$out/media$bits" &
    build $flags -I$browser -Isrc/files/SDOS/LIBS/KERNEL.LIB -Isrc/files/SDOS/LIBS/MEDIA/VIDEO/MP4.LIB tests/hostile_media_test.c $browser/browser_image.c -o "$out/browser$bits" &
    build $flags tests/hostile_disk_test.c -o "$out/sdfs$bits" &
    build $flags $fat tests/hostile_fat_test.c src/kernel/core/fat32/fat32.c src/kernel/core/disk/disk.c src/kernel/core/disk/fs_dispatch.c -o "$out/fat$bits" &
    wait
done
python3 - "$out" <<'EOF'
import struct, sys, zlib
out = sys.argv[1]
def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
raw = b''.join(b'\0' + bytes((x * 9 + y) & 255 for x in range(48)) for y in range(16))
open(out + '/a.png', 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 16, 16, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))
raw = b''.join(b'\0' + bytes(y & 3 for _ in range(16)) for y in range(16))
open(out + '/p.png', 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 16, 16, 8, 3, 0, 0, 0)) + chunk(b'PLTE', bytes(range(12))) + chunk(b'tRNS', b'\0\1') + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))
open(out + '/a.bmp', 'wb').write(b'BM' + struct.pack('<IIIIiiHHIIiiII', 54 + 48 * 16, 0, 54, 40, 16, 16, 1, 24, 0, 48 * 16, 0, 0, 0, 0) + bytes(48 * 16))
open(out + '/a.gif', 'wb').write(bytes.fromhex('47494638396101000100800000000000ffffff21f90401000000002c000000000100010000020244010021f90401000000002c00000000010001000002024401003b'))
EOF
for i in 0 1 2 3; do run "$out/elf" $i; done
run "$out/ssh" 0
for bits in 64 32; do
    for i in 0 1 2 3 4 5 6 7 8; do run "$out/media$bits" $i; done
    for i in 0 1 2; do run "$out/browser$bits" $i; done
done
printf 'void _start(void);static int a[9];int b=5;extern int c;int c;int f(int x){return a[x]+b+c;}int* g=&b;void _start(void){a[1]=f(2);}' >"$out/sample.c"
gcc -c -O1 -fPIC "$out/sample.c" -o "$out/sample.o"
pictures="$out/a.png $out/p.png $out/a.bmp $out/a.gif"
run "$out/elf" 4 $((rounds * 10)) "$seed" "$out/sample.o" &
run "$out/media64" 9 "$rounds" "$seed" $pictures &
run "$out/media32" 9 "$rounds" "$seed" $pictures &
wait
run "$out/browser32" 9 "$rounds" "$seed" $pictures &
run "$out/sdfs64" $((rounds / 4)) "$seed" &
run "$out/sdfs32" $((rounds / 4)) "$seed" &
wait
run "$out/fat64" $((rounds / 4)) "$seed" &
run "$out/fat32" $((rounds / 4)) "$seed" &
wait
[ ! -e "$out/failed" ]
