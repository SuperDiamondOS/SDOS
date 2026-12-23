#!/bin/sh
# build.sh SYSROOT.tar OUTPUT: bash for SDOS. Runs in the repository root.
set -e
root=$PWD; sysroot=$1; output=$2; tools=$root/vendor/musl/build/sdos
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT INT TERM
mkdir "$work/src" "$work/sys" "$work/obj"
tar -xf "$sysroot" -C "$work/sys"
(cd vendor/bash; tar --exclude=./build --exclude=./licenses -cf - .) | tar -xmf - -C "$work/src"
# Files made by autoconf and bison are newer than what they are made from.
find "$work/src" -type f -exec touch -d @1000000000 {} +
touch "$work/src/aclocal.m4"; touch "$work/src/configure" "$work/src/config.h.in" "$work/src/y.tab.c" "$work/src/y.tab.h"
export SDOS_SYSROOT=$work/sys
printf '#!/bin/sh\nexec sh "%s" "$@"\n' "$tools/sdos-gcc" > "$work/cc"; chmod +x "$work/cc"
cd "$work/obj"; cp "$root/vendor/bash/build/sdos/config.cache" .
{ sh ../src/configure --cache-file=config.cache --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu \
    CC="$work/cc" CC_FOR_BUILD="gcc -std=gnu17" AR=ar RANLIB=ranlib CFLAGS="-O2 -std=gnu17 -w" \
    --without-bash-malloc --disable-nls --disable-job-control --disable-net-redirections &&
  make -j"$(nproc)" bash; } > "$work/log" 2>&1 || { grep -E 'error:|undefined reference|\*\*\*|ld: ' "$work/log" >&2; exit 1; }
cd "$root"; python3 "$tools/postlink.py" "$work/obj/bash" "$output"
