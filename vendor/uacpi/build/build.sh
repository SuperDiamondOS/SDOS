#!/bin/sh
set -eu
cd "$(dirname "$0")/../../.."
cache=build/vendor/uacpi
flags='-m32 -Os -ffreestanding -fno-pie -fno-stack-protector -fno-builtin -ffunction-sections -fdata-sections -mno-sse -mno-sse2 -mno-mmx -msoft-float -DUACPI_REDUCED_HARDWARE -DUACPI_USE_BUILTIN_STRING -DUACPI_DEFAULT_LOOP_TIMEOUT_SECONDS=2 -DUACPI_DEFAULT_MAX_CALL_STACK_DEPTH=64 -DUACPI_DEFAULT_LOG_LEVEL=1'
if [ "${ARCH:-i686}" = x86_64 ]; then
    cache="$cache/x86_64"
    flags="$flags -m64 -mno-red-zone -DSDOS_X86_64"
fi
mkdir -p "$cache"
digest=$({ printf '%s\n' "$flags"; find vendor/uacpi/source vendor/uacpi/include -type f -print0 | sort -z | xargs -0 sha256sum; } | sha256sum | cut -d' ' -f1)
if [ -f "$cache/libuacpi.a" ] && [ "$(cat "$cache/hash" 2>/dev/null || :)" = "$digest" ]; then
    echo 'uACPI: cached.'
    exit 0
fi
objects=''
for source in vendor/uacpi/source/*.c; do
    object="$cache/$(basename "$source" .c).o"
    gcc $flags -Ivendor/uacpi/include -c "$source" -o "$object"
    objects="$objects $object"
done
ar rcs "$cache/libuacpi.a" $objects
printf '%s\n' "$digest" > "$cache/hash"
