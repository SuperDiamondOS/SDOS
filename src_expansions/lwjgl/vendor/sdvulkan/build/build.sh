#!/bin/bash
# build.sh SYSROOT.tar OUTPUT: the Vulkan test program. Runs in the repository root (or a copy of it).
# The shaders are in demo_*.h and check_*.h, made with
#   glslc --target-env=vulkan1.1 -O demo.vert -o -
set -e
root=$PWD; here=$root/vendor/sdvulkan/build; gl=$root/vendor/lwjgl/build/java; tools=$root/vendor/musl/build/sdos; W=${SDOS_SDVULKAN_WORK:-$HOME/.cache/sdos-sdvulkan}
mkdir -p "$W/dl" "$(dirname "$2")"
get() { # NAME SHA256 URL: the public headers of Vulkan and OpenGL
  local tar=$W/dl/$1.tar.gz; [ "$(cat "$W/$1.sha" 2>/dev/null)" = "$2" ] && return
  ok() { echo "$2  $tar" | sha256sum -c --status 2>/dev/null; }; ok "$@" || curl -fsSL --retry 2 -o "$tar" "$3" || true
  ok "$@" || { echo "Vulkan test: cannot download $tar with the expected checksum; put it there yourself" >&2; exit 1; }
  rm -rf "$W/${1:?}"; mkdir "$W/$1"; tar -xzf "$tar" -C "$W/$1" --strip-components=1 --wildcards '*/modules/lwjgl/vulkan/src/main/c/*'; echo "$2" > "$W/$1.sha"
}
# The same archive as for LWJGL 3.4, which has these headers; taken from there if it is there.
old=$HOME/.cache/sdos-lwjgl34/dl/lwjgl3.tar.gz; [ -e "$W/dl/lwjgl3.tar.gz" ] || [ ! -e "$old" ] || cp "$old" "$W/dl/"
get lwjgl3 039b5c4b9ef1927d56f6e63909ef3cbfba130d9f0294af37440d831048d2e724 https://github.com/LWJGL/lwjgl3/archive/refs/tags/3.4.3.tar.gz
if [ ! -e "$W/gl/ready" ]; then # from Debian; not installed
  mkdir -p "$W/debs" "$W/gl"; ( cd "$W/debs"; ls libgl-dev_*.deb > /dev/null 2>&1 || apt-get -qq download libgl-dev ) || { echo "Vulkan test: cannot download the package libgl-dev" >&2; exit 1; }
  dpkg-deb -x "$W"/debs/libgl-dev_*.deb "$W/gl"; touch "$W/gl/ready"
fi
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT INT TERM; mkdir "$work/sys"; tar -xf "$1" -C "$work/sys"; export SDOS_SYSROOT=$work/sys
flags="${SDVULKAN_FLAGS:-} -O2 -w -fno-strict-aliasing -ffunction-sections -DSDWIN_ONLY -I$here -I$gl -I$root/src/files -I$root/src/files/SDOS/LIBS/KERNEL.LIB -idirafter $root/src/kernel/core/types -idirafter $W/gl/usr/include -idirafter $W/lwjgl3/modules/lwjgl/vulkan/src/main/c"
export tools flags work; printf '%s\n' "$here"/{demo,check}.c "$gl"/{sdos,gl,glsl,spirv,vulkan}.c | xargs -P "${SDOS_JOBS:-4}" -I{} sh -c 'sh "$tools/sdos-gcc" $flags -c "$1" -o "$work/$(basename "$1" .c).o"' _ {}
sh "$tools/sdos-gcc" -o "$work/vulkan" "$work"/*.o -lm -lpthread
python3 "$tools/postlink.py" "$work/vulkan" "$2"
