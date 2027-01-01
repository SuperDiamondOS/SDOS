#!/bin/sh
# Partitions for BOOT2 and the kernel, and the two boot sectors.
set -e
cd "$(dirname "$0")/.."
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
for bits in 64 32; do
    gcc -m$bits -g -Wall -Wextra -Wno-unused-function -fsanitize=undefined -fno-sanitize-recover=all -Isrc/files/SDOS/LIBS/KERNEL.LIB -Isrc/kernel/core/types tests/boot_table_test.c -o "$out/t$bits" && "$out/t$bits" &
    jobs="$jobs $!"
done
nasm -f bin -DKERNEL_SECTORS=100 src/bootldr/mbr/mbr_boot_rec.asm -o "$out/mbr"
nasm -f bin -DKERNEL_SECTORS=100 -DVOLUME src/bootldr/mbr/mbr_boot_rec.asm -o "$out/volume"
python3 - "$out" <<'END'
import struct, sys
mbr, volume = (open(sys.argv[1] + '/' + name, 'rb').read() for name in ('mbr', 'volume'))
assert len(mbr) == len(volume) == 512 and mbr[510:] == volume[510:] == b'\x55\xaa'
assert struct.unpack('<HHI', mbr[424:432]) == (0x1000, 100, 1) and mbr[432:438] == b'SDR1' + struct.pack('<H', 100) and not any(mbr[440:510])
assert struct.unpack('<HHI', volume[496:504]) == (0x1000, 100, 1) and volume[504:508] == b'SDV1' and volume[0] == 0xeb and not any(volume[3:90])
print('PASS boot sectors')
END
for job in $jobs; do wait "$job"; done
