#!/bin/sh
set -eu
cd "$(dirname "$0")/../../../.."
out=build/vendor/bearssl/x86_64
mkdir -p "$out"
flags='-m64 -DSDOS_X86_64 -Os -ffreestanding -fno-pie -fno-stack-protector -fno-builtin -fno-strict-aliasing -ffunction-sections -fdata-sections -fno-tree-vectorize -mno-red-zone -mno-sse -mno-sse2 -mno-mmx -DBR_USE_UNIX_TIME=0 -DBR_AES_X86NI=0 -DBR_SSE2=0 -DBR_RDRAND=0 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0'
stamp=$(printf '%s\n%s\n' "$flags" "$(gcc -dumpversion)" | sha256sum | cut -d' ' -f1)
if [ -f "$out/libbearssl.a" ] && [ -f "$out/complete.sha256" ] && [ "$(cat "$out/complete.sha256")" = "$stamp" ]; then
    echo 'BearSSL x86_64: cached.'
    exit 0
fi
find vendor/bearssl/src -type f -name '*.c' ! -path '*/rand/sysrng.c' | sort > "$out/sources.list"
objects=''
while IFS= read -r source; do
    rel=${source#vendor/bearssl/src/}
    object="$out/${rel%.c}.o"
    mkdir -p "$(dirname "$object")"
    echo "BearSSL x86_64: $rel"
    gcc $flags -Ivendor/bearssl/inc -Ivendor/bearssl/src -c "$source" -o "$object"
    objects="$objects $object"
done < "$out/sources.list"
ar rcs "$out/libbearssl.a.tmp" $objects
mv "$out/libbearssl.a.tmp" "$out/libbearssl.a"
printf '%s\n' "$stamp" > "$out/complete.sha256"
