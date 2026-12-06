#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../../../../../../.." && pwd)
cd "$ROOT"
UNIT=src/files/SDOS/GUI/APPS/MEDIAVIEW.BIN
OUT=build/tests/mediaview
mkdir -p "$OUT"
INCLUDES="-Isrc/files/SDOS/LIBS/KERNEL.LIB -Isrc/files/SDOS/GUI/CORE/GUI.BIN
-Isrc/files/SDOS/GUI/APPS/BROWSER.BIN -Isrc/files/SDOS/LIBS/MEDIA/VIDEO/MP4.LIB
-Isrc/kernel/core/fat32 -Isrc/kernel/core/kernel_api -Isrc/kernel/core/types
-Isrc/kernel/arch_specific/x86_64"
if [ "${MV_HOST_ONLY:-0}" != 1 ]; then
if [ "${MV_SKIP_FIXTURES:-0}" != 1 ]; then
    python3 "$UNIT/tests/fixtures.py" "$OUT/fixtures"
fi
for mode in 32 64; do
    define=; [ "$mode" = 32 ] || define=-DSDOS_X86_64
    for source in main media image movie; do
        gcc -m"$mode" $define -Os -ffreestanding -fno-pie -fno-stack-protector -fno-builtin \
            -Wall -Wextra -Werror $INCLUDES -c "$UNIT/$source.c" -o "$OUT/$source-$mode.o"
    done
    ld -m "$( [ "$mode" = 32 ] && echo elf_i386 || echo elf_x86_64 )" -r \
        "$OUT/main-$mode.o" "$OUT/media-$mode.o" "$OUT/image-$mode.o" "$OUT/movie-$mode.o" -o "$OUT/viewer-$mode.o"
    test -z "$(nm -u "$OUT/viewer-$mode.o")"
    if [ "$mode" = 32 ]; then
        nasm -f elf32 src/runtime/bin_entry.asm -o "$OUT/entry-32.o"
        ld -m elf_i386 -T "$UNIT/user_bin.ld" "$OUT/entry-32.o" \
            "$OUT/viewer-32.o" -o "$OUT/viewer-32.elf"
        test -z "$(nm -u "$OUT/viewer-32.elf")"
    fi
    echo "PASS viewer compile/link: x86 $mode-bit (no undefined symbols)"
done
if command -v clang-19 >/dev/null 2>&1; then
    for cpu in cortex-a15 arm1176jzf-s; do
        for source in main media image movie; do
            clang-19 --target=arm-none-eabi -mcpu="$cpu" -marm -mfloat-abi=soft -mno-unaligned-access \
                -DSDOS_ARM32 -Os -ffreestanding -fno-builtin -fno-stack-protector \
                -Wall -Wextra -Werror $INCLUDES -c "$UNIT/$source.c" -o "$OUT/$source-$cpu.o"
        done
        echo "PASS viewer compile: ARM32 $cpu"
    done
else
    echo "SKIP ARM32 compile: local clang-19 unavailable (no download attempted)"
fi
fi
if [ "${MV_COMPILE_ONLY:-0}" = 1 ]; then exit 0; fi
H264=${H264_LIB:-build/dist/x86_64/SDOS/LIBS/MEDIA/VIDEO/CODEC/H264.LIB}
WEBP=${WEBP_LIB:-build/dist/x86_64/SDOS/LIBS/MEDIA/IMAGE/WEBP.LIB}
test -f "$H264"
if [ ! -f "$WEBP" ]; then
    if [ -n "${WEBP_LIB:-}" ]; then echo "Requested WEBP_LIB does not exist: $WEBP" >&2; exit 1; fi
    WEBP=
fi
gcc -m64 -DSDOS_X86_64 -O1 -g -fno-pie -Wall -Wextra \
    -fsanitize=address,undefined -fno-sanitize=alignment -fno-omit-frame-pointer $INCLUDES \
    -c src/kernel/arch_specific/x86_64/elf.c -o "$OUT/elf-test.o"
gcc -m64 -DSDOS_X86_64 -O1 -g -fno-pie -no-pie -Wall -Wextra \
    -fsanitize=address,undefined -fno-omit-frame-pointer $INCLUDES \
    "$UNIT/tests/test.c" "$UNIT/main.c" "$UNIT/media.c" "$UNIT/image.c" "$UNIT/movie.c" \
    src/files/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB/png.c \
    src/files/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB/decoder.c \
    src/files/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB/jpg.c \
    src/files/SDOS/LIBS/MEDIA/VIDEO/MP4.LIB/mp4.c "$OUT/elf-test.o" -o "$OUT/test"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 "$OUT/test" "$OUT/fixtures" "$H264" "$WEBP"
