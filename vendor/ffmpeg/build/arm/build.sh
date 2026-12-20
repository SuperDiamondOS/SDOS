#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/../../../.." && pwd)
case "${BOARD:-virt}" in
    virt) cpu=cortex-a15 ;;
    rpi1b+) cpu=arm1176jzf-s ;;
    *) echo 'Unsupported ARM BOARD' >&2; exit 1 ;;
esac
out="$root/build/vendor/ffmpeg/arm32/${BOARD:-virt}"
mkdir -p "$out/src"
cd "$out"
llvm=${SDOS_LLVM_BIN:?}
headers=${SDOS_ARM_HEADERS:?}
if [ ! -f .configured ]; then
    "$root/vendor/ffmpeg/configure" --enable-cross-compile --target-os=none \
        --arch=arm --cpu="$cpu" --cc="$llvm/clang --target=arm-none-eabi -isystem $headers" \
        --ar="$llvm/llvm-ar" --ranlib="$llvm/llvm-ranlib" --nm="$llvm/llvm-nm" \
        --disable-autodetect --disable-everything --enable-decoder=h264 --enable-parser=h264 \
        --disable-avdevice --disable-avformat --disable-swscale --disable-swresample --disable-avfilter \
        --disable-network --disable-programs --disable-doc --disable-asm --disable-x86asm \
        --disable-pthreads --disable-w32threads --disable-os2threads --disable-debug \
        --disable-shared --enable-static --enable-small --disable-runtime-cpudetect --disable-iconv \
        --extra-cflags="-marm -mcpu=$cpu -mfloat-abi=soft -mno-unaligned-access -mno-movt -fpie -ffreestanding -fno-builtin -fno-stack-protector -ffunction-sections -fdata-sections" \
        --extra-ldflags='-nostdlib -fuse-ld=lld -Wl,-e,main'
    touch .configured
fi
python3 "$root/vendor/ffmpeg/build/arm/config.py" config.h
make -j2 SRC_LINK="$root/vendor/ffmpeg" libavcodec/libavcodec.a libavutil/libavutil.a libavcodec/aom_film_grain.o
"$llvm/llvm-ar" r libavcodec/libavcodec.a libavcodec/aom_film_grain.o
