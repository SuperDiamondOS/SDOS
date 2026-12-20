#!/usr/bin/env sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
CACHE="$ROOT/build/vendor/ffmpeg"
if [ "${ARCH:-i686}" = arm32 ]; then
    exec sh "$ROOT/vendor/ffmpeg/build/arm/build.sh"
fi
case "${ARCH:-i686}" in
    i686) cpu=i686; cc='gcc -m32'; archflags='-mno-sse -mno-sse2 -mno-mmx'; ldflags='-m32 -no-pie' ;;
    x86_64) CACHE="$CACHE/x86_64"; cpu=x86-64; cc='gcc -m64'; archflags='-mno-red-zone -mno-avx -mno-mmx'; ldflags='-m64 -no-pie' ;;
    *) echo 'Unsupported FFmpeg target' >&2; exit 1 ;;
esac
export FFMPEG_CACHE="$CACHE"
mkdir -p "$CACHE/src"
cd "$CACHE"
if [ -f libavcodec/libavcodec.a ] && [ -f libavutil/libavutil.a ] && [ -f inputs.sha256 ]; then
    digest=$(sh "$ROOT/vendor/ffmpeg/build/inputs.sh" --refresh)
    if [ "$(cat inputs.sha256)" = "$digest" ]; then
        echo 'FFmpeg H.264 vendor objects: cached.'
        exit 0
    fi
fi
if [ ! -f .sdos-config-v1 ]; then
    "$ROOT/vendor/ffmpeg/configure" --arch=x86 --cpu="$cpu" --cc="$cc" \
        --disable-autodetect --disable-everything --enable-decoder=h264 \
        --enable-parser=h264 --disable-avdevice --disable-avformat \
        --disable-swscale --disable-swresample --disable-avfilter \
        --disable-network --disable-programs --disable-doc --disable-asm \
        --disable-x86asm --disable-pthreads --disable-w32threads \
        --disable-os2threads --disable-debug --disable-shared --enable-static \
        --enable-small --disable-runtime-cpudetect \
        --extra-cflags="-ffreestanding -fno-builtin -fno-pie -fno-stack-protector -ffunction-sections -fdata-sections -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 $archflags" \
        --extra-ldflags="$ldflags"
    touch .sdos-config-v1
fi
make -j2 libavcodec/libavcodec.a libavutil/libavutil.a
# The shared H264/H265 SEI reset references this helper even with AV1 disabled.
make -j2 libavcodec/aom_film_grain.o
ar r libavcodec/libavcodec.a libavcodec/aom_film_grain.o
sh "$ROOT/vendor/ffmpeg/build/inputs.sh" --refresh > inputs.sha256
