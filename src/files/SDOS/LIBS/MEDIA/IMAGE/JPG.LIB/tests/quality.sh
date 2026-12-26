#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../../../../../../../.." && pwd)
cd "$ROOT"
OUT=research/media-jpeg
mkdir -p "$OUT"
FLAGS="-DSDOS_X86_64 -O2 -g -Wall -Wextra -Werror -I. -Isrc/files/SDOS/GUI/APPS/BROWSER.BIN -Isrc/files/SDOS/LIBS/KERNEL.LIB -Isrc/files/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB"
TEST=src/files/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB/tests/quality.c
gcc $FLAGS "$TEST" -o "$OUT/quality"
"$OUT/quality" research/media-samples/DSC_0001.JPG "$OUT/after.ppm" 1920 1080
"$OUT/quality" research/media-samples/DSC_0001.JPG "$OUT/viewport.ppm" 600 344
if [ -f "$OUT/before-jpg.c" ]; then
    gcc $FLAGS -DJPG_BASELINE "$TEST" -o "$OUT/before"
    "$OUT/before" research/media-samples/DSC_0001.JPG "$OUT/before.ppm" 1920 1080
fi
gcc $FLAGS -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie "$TEST" -o "$OUT/quality-asan"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 "$OUT/quality-asan" \
    research/media-samples/DSC_0001.JPG "$OUT/asan.ppm" 1920 1080
