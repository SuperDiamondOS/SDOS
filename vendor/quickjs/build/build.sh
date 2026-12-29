#!/bin/sh
set -eu
cd "$(dirname "$0")/../../.."
src=vendor/quickjs
ARCH=${ARCH:-i686}
case "$ARCH" in
    i686) machine='-m32 -mno-sse -mno-sse2 -mno-mmx -mfpmath=387' ;;
    x86_64) machine='-m64 -mno-red-zone -mno-avx -mno-mmx' ;;
    *) echo 'unsupported QuickJS architecture' >&2; exit 1 ;;
esac
out=build/vendor/quickjs/$ARCH
mkdir -p "$out"
# -O2: the interpreter loop dominates page scripts (Turnstile's VM runs for
# tens of seconds at -Os). QUICKJS.LIB is a heap-loaded library, so its size
# does not count against an app slot.
flags="$machine -O2 -ffreestanding -fno-pie -fno-stack-protector -fno-builtin -fwrapv -fno-strict-aliasing -ffunction-sections -fdata-sections -fno-tree-vectorize -D_GNU_SOURCE -D__SDOS__ -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0"
digest=$({ printf '%s\n' "$flags"; sha256sum vendor/quickjs/build/build.sh "$src"/*.h; } | sha256sum | cut -d' ' -f1)
for name in quickjs dtoa libregexp libunicode cutils; do
    stamp=$(printf '%s\n%s\n' "$digest" "$(sha256sum "$src/$name.c")" | sha256sum | cut -d' ' -f1)
    if [ -f "$out/$name.o" ] && [ -f "$out/$name.sha256" ] && [ "$(cat "$out/$name.sha256")" = "$stamp" ]; then
        echo "QuickJS $name: cached."
        continue
    fi
    echo "Compiling QuickJS $name..."
    gcc $flags '-DCONFIG_VERSION="2026-06-04"' -I"$src" -c "$src/$name.c" -o "$out/$name.o"
    printf '%s\n' "$stamp" > "$out/$name.sha256"
done
ar rcs "$out/libquickjs.a" "$out/quickjs.o" "$out/dtoa.o" "$out/libregexp.o" "$out/libunicode.o" "$out/cutils.o"
