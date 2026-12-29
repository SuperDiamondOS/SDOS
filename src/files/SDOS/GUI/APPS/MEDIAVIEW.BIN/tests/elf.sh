#!/bin/sh
# Exercise the exact packaged code through SDOS's own relocation/export loaders.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../../../../../../.." && pwd)
cd "$ROOT"
UNIT=src/files/SDOS/GUI/APPS/MEDIAVIEW.BIN
OUT=build/tests/mediaview
INCLUDES="-Isrc/files/SDOS/LIBS/KERNEL.LIB -Isrc/files/SDOS/GUI/CORE/GUI.BIN
-Isrc/files/SDOS/GUI/APPS/BROWSER.BIN -Isrc/files/SDOS/LIBS/MEDIA/VIDEO/MP4.LIB
-Isrc/kernel/core/fat32 -Isrc/kernel/core/kernel_api -Isrc/kernel/core/types
-Isrc/kernel/arch_specific/x86_64"
for mode in 32 64; do
    arch=i686; define=; loader=src/kernel/core/library/library.c
    if [ "$mode" = 64 ]; then
        arch=x86_64; define=-DSDOS_X86_64; loader=src/kernel/arch_specific/x86_64/elf.c
    fi
    base=build/dist/$arch/SDOS/LIBS/MEDIA
    for lib in IMAGE/JPG.LIB IMAGE/WEBP.LIB VIDEO/MP4.LIB VIDEO/CODEC/H264.LIB; do test -f "$base/$lib"; done
    gcc -m"$mode" $define -O1 -g -fno-pie -Wall -Wextra -Wno-misleading-indentation \
        -fsanitize=address,undefined -fno-sanitize=alignment -fno-omit-frame-pointer $INCLUDES \
        -c "$loader" -o "$OUT/loader-$mode.o"
    gcc -m"$mode" $define -O1 -g -fno-pie -no-pie -Wall -Wextra -Wno-misleading-indentation \
        -fsanitize=address,undefined -fno-omit-frame-pointer $INCLUDES \
        "$UNIT/tests/test.c" "$UNIT/main.c" "$UNIT/media.c" "$UNIT/image.c" "$UNIT/movie.c" \
        src/files/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB/png.c \
        src/files/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB/decoder.c \
        src/files/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB/jpg.c \
        src/files/SDOS/LIBS/MEDIA/VIDEO/MP4.LIB/mp4.c "$OUT/loader-$mode.o" -o "$OUT/test-elf-$mode"
    ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 "$OUT/test-elf-$mode" "$OUT/fixtures" \
        "$base/VIDEO/CODEC/H264.LIB" "$base/IMAGE/WEBP.LIB" "$base/IMAGE/JPG.LIB" "$base/VIDEO/MP4.LIB"
    echo "PASS production $arch ELF loader and JPEG/MP4/H264/WebP exports"
done
