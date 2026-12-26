#!/bin/bash
# build.sh JDK OUTPUT-FOLDER: the native side of LWJGL 3.4 for SDOS, for Minecraft 26 and
# Java 25. The OpenJDK 25 build calls it and links the libraries into its one program.
#   CC          compiler, with the flags for jni.h
#   SDOS_FILES  the folder src/files of SDOS
#   SDOS_LIBS   the static libraries of OpenJDK (its FreeType is used)
# OUTPUT-FOLDER gets liblwjgl34.a, names (functions Java or LWJGL looks up) and libraries (file
# names that LWJGL loads). There are no classes: the game brings its own, they only have to be
# of the version below. The launcher starts Java with -Djdk.util.jar.enableMultiRelease=false: then
# these classes use the C functions here, not the ones of Java 25.
#
# There are the parts core, SDL, OpenGL, Vulkan, VMA, OpenAL, stb, FreeType, shaderc and SPIRV-Cross. sdl.c takes the
# place of SDL; OpenGL, Vulkan, OpenAL and the window are those of ../../../lwjgl/build/java.
# The shader compilers are C++: they come with a C++ library of their own (Alpine's, for musl).
set -e
jdk=$1; out=$(realpath -m "$2"); here=$(cd "$(dirname "$0")" && pwd); old=$here/../../../lwjgl/build/java; W=${SDOS_LWJGL34_WORK:-$HOME/.cache/sdos-lwjgl34}
mkdir -p "$W/dl" "$out"; rm -f "$out"/*
get() { # NAME SHA256 URL: into $W/NAME
  local tar=$W/dl/$1.tar.gz
  ok() { echo "$1  $2" | sha256sum -c --status 2>/dev/null; }
  ok "$2" "$tar" || curl -fsSL --retry 2 -o "$tar" "$3" || true
  ok "$2" "$tar" || { echo "LWJGL 3.4: cannot download $tar with the expected checksum; put it there yourself" >&2; exit 1; }
  [ "$(cat "$W/$1.sha" 2>/dev/null)" = "$2" ] || { rm -rf "$W/${1:?}"; mkdir "$W/$1"; tar -xzf "$tar" -C "$W/$1" ${4-"--strip-components=1"} 2>/dev/null; echo "$2" > "$W/$1.sha"; }
}
hub=https://github.com
get lwjgl3 039b5c4b9ef1927d56f6e63909ef3cbfba130d9f0294af37440d831048d2e724 $hub/LWJGL/lwjgl3/archive/refs/tags/3.4.3.tar.gz
M=$W/lwjgl3/modules/lwjgl; O=$W/obj; mkdir -p "$O"; rm -f "$O"/*

# ---- shader compilers: one object that shows only its C functions -----------------------
asked() { grep -rhoE "apiGetFunctionAddress(Optional)?\([A-Z]+(\.getLibrary\(\))?, *\"[A-Za-z_0-9]+\"" "$M/$1/src/generated/java" | sed 's/.*"\(.*\)"/\1/' | LC_ALL=C sort -u; }
{ asked shaderc; asked spvc; } > "$W/ask.shaders"
now=$({ cat "$W/ask.shaders"; sed -n "/^# ---- shader/,/^# ---- native/p" "$0"; cat "$SDOS_SYSROOT/lib/libc.a"; } | sha256sum)
if [ "$(cat "$W/shaders.sha" 2>/dev/null)" != "$now" ]; then
  command -v cmake > /dev/null && command -v ninja > /dev/null || { echo "LWJGL 3.4: needs cmake and ninja (Debian packages cmake and ninja-build)" >&2; exit 1; }
  get cross 21057934ede32fe90a63dc304fdce0f2a6cb4f0ca685a72ed36a73aac6f72ad5 $hub/KhronosGroup/SPIRV-Cross/archive/refs/tags/vulkan-sdk-1.4.350.1.tar.gz
  get shaderc f924178e75e3293082481b25ed64d5e48a795b479dac3bd3c83d23070855df42 $hub/google/shaderc/archive/refs/tags/v2026.2.tar.gz
  get glslang 66ada8e61f1bd59faaddeff2f047d139fb6cb60ac17d7fcecaebe27a169ecb2f $hub/KhronosGroup/glslang/archive/5ed4003a18a10a9d1bd7e43aaf1664499abffa83.tar.gz
  get tools 469f0e1221354803d7c81deb334c172a681826adb11471b36ada5a77cf53ad45 $hub/KhronosGroup/SPIRV-Tools/archive/c1cb30bb04e2bf911755a40df1242cc6e3d83e26.tar.gz
  get headers b5b7eba62453eb8c6f6a5fbf7155b71cde693bafe9cd5f03b79ed8c714816afe $hub/KhronosGroup/SPIRV-Headers/archive/ad9184e76a66b1001c29db9b0a3e87f646c64de0.tar.gz
  get cxx 13e2169b46a24f03c87caf91387312724b01951c222bd061d6d87c48903836a9 https://dl-cdn.alpinelinux.org/alpine/v3.22/main/x86_64/libstdc%2B%2B-dev-14.2.0-r6.apk ""
  for p in glslang:glslang spirv-tools:tools spirv-headers:headers; do ln -sfn "$W/${p#*:}" "$W/shaderc/third_party/${p%:*}"; done
  # The C++ compiler of SDOS, but with the headers of this C++ library.
  I=$W/cxx/usr/include/c++/14.2.0; tool=$(dirname "$(command -v "${CC%% *}")")/..; mkdir -p "$W/bin"; cp "$tool/posix64.ld" "$W/bin/"
  sed "s|^    gcc=g++; v=.*|    gcc=g++|; s|^    plus=.*|    plus=\"-nostdinc++ -isystem $I -isystem $I/x86_64-alpine-linux-musl\";;|" "$tool/sdos-gcc" > "$W/bin/sdos-gcc"
  grep -q "isystem $I " "$W/bin/sdos-gcc" || { echo "LWJGL 3.4: sdos-gcc has changed" >&2; exit 1; }
  printf '#!/bin/sh\nexport SDOS_SYSROOT=%s SDOS_DRIVER=sdos-g++\nexec sh %s/sdos-gcc "$@"\n' "$SDOS_SYSROOT" "$W/bin" > "$W/bin/g++"; chmod +x "$W/bin/g++"
  cd "$W"; rm -rf b1 b2
  common="-G Ninja -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_BUILD_TYPE=None -DCMAKE_C_COMPILER=${CC%% *} -DCMAKE_CXX_COMPILER=$W/bin/g++ -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY -DCMAKE_POSITION_INDEPENDENT_CODE=OFF"
  run() { "$@" >> "$W/shaders.log" 2>&1 || { grep -A5 -E 'error|FAILED|Error' "$W/shaders.log" | head -40 >&2; exit 1; }; }; : > "$W/shaders.log"
  run cmake -S shaderc -B b1 $common "-DCMAKE_C_FLAGS=-O2 -w" "-DCMAKE_CXX_FLAGS=-O2 -w -fno-exceptions -fno-rtti" -DSHADERC_SKIP_TESTS=ON -DSHADERC_SKIP_EXAMPLES=ON -DSHADERC_SKIP_INSTALL=OFF -DSHADERC_SKIP_COPYRIGHT_CHECK=ON -DSPIRV_SKIP_EXECUTABLES=ON -DSPIRV_WERROR=OFF -DENABLE_GLSLANG_BINARIES=OFF -DENABLE_HLSL=OFF
  run cmake -S cross -B b2 $common "-DCMAKE_C_FLAGS=-O2 -w" "-DCMAKE_CXX_FLAGS=-O2 -w -fno-exceptions -fno-rtti" -DSPIRV_CROSS_CLI=OFF -DSPIRV_CROSS_ENABLE_TESTS=OFF -DSPIRV_CROSS_EXCEPTIONS_TO_ASSERTIONS=ON -DSPIRV_CROSS_ENABLE_HLSL=OFF -DSPIRV_CROSS_ENABLE_MSL=OFF -DSPIRV_CROSS_ENABLE_CPP=OFF
  run ninja -C b2 -j "${SDOS_JOBS:-4}" spirv-cross-c; run ninja -C b1 -j "${SDOS_JOBS:-4}" shaderc
  archives=$(find b1 b2 -name '*.a' | sort)
  # What nobody has (parts of the compilers that were left out) becomes a function that returns 0.
  nm -g --defined-only $archives 2>/dev/null | awk 'NF==3{print $3}' | LC_ALL=C sort -u > have; LC_ALL=C comm -12 ask.shaders have > show
  # The C++ library's own record of exceptions is made for shared libraries, which the last step for SDOS cannot read.
  printf 'static __thread struct { void* caught; unsigned uncaught; } g;\nvoid* __cxa_get_globals(void) { return &g; }\nvoid* __cxa_get_globals_fast(void) { return &g; }\n' > globals.c; $CC -O2 -c globals.c -o globals.o
  ld -r --force-group-allocation -o shaders.o $(sed 's/^/-u /' show) globals.o --start-group $archives "$W/cxx/usr/lib/libstdc++.a" "$W/cxx/usr/lib/libsupc++.a" "$(gcc -print-file-name=libgcc_eh.a)" --end-group
  objcopy --keep-global-symbols=show --strip-debug shaders.o
  echo "$now" > shaders.sha
fi
cp "$W/shaders.o" "$O/"
# ---- native side, the part in C++ ----------------------------------------------------------
# The Vulkan Memory Allocator is C++ too: another such object.
c=$M/core/src; for f in Vma LibVma; do "$W/bin/g++" -std=c++17 -O2 -w -fno-exceptions -fno-rtti -fno-strict-aliasing -DNDEBUG -DLWJGL_LINUX -DLWJGL_x64 -include string.h -I"$jdk/include" -I"$jdk/include/linux" -I"$c/main/c" -I"$c/main/c/linux" -I"$M/vulkan/src/main/c" -I"$M/vma/src/main/c" -c "$M/vma/src/generated/c/org_lwjgl_util_vma_$f.cpp" -o "$W/vma_$f.o"; done
cd "$W"; printf 'static __thread struct { void* caught; unsigned uncaught; } g;\nvoid* __cxa_get_globals(void) { return &g; }\nvoid* __cxa_get_globals_fast(void) { return &g; }\n' > vma_globals.c; $CC -O2 -c vma_globals.c -o vma_globals.o # the library's own leaves relocations that objcopy does not know
ld -r --force-group-allocation -o "$O/vma.o" vma_Vma.o vma_LibVma.o vma_globals.o --start-group "$W/cxx/usr/lib/libstdc++.a" "$W/cxx/usr/lib/libsupc++.a" "$(gcc -print-file-name=libgcc_eh.a)" --end-group
nm -g --defined-only "$O/vma.o" | awk 'NF==3{print $3}' | grep '^Java_' > vma.show; objcopy --keep-global-symbols=vma.show --strip-debug "$O/vma.o"

# ---- native side ------------------------------------------------------------------------
c=$M/core/src; cd "$W"
if [ ! -e "$W/gl/ready" ]; then # the public headers of OpenGL (Mesa and Khronos), from Debian; not installed
  mkdir -p "$W/debs" "$W/gl"; ( cd "$W/debs"; ls libgl-dev_*.deb > /dev/null 2>&1 || apt-get -qq download libgl-dev ) || { echo "LWJGL 3.4: cannot download the package libgl-dev" >&2; exit 1; }
  dpkg-deb -x "$W"/debs/libgl-dev_*.deb "$W/gl"; touch "$W/gl/ready"
fi
sed -e 's/return JNI_VERSION_1_[0-9]*;/return JNI_VERSION_1_8;/' -e 's/JNICALL JNI_OnLoad(/JNICALL lwjgl3_load(/' -e 's/JNICALL JNI_OnUnload(/JNICALL lwjgl3_unload(/' "$c/main/c/common_tools.c" > "$W/common_tools.c"
grep -q 'lwjgl3_load(' "$W/common_tools.c" || { echo "LWJGL 3.4: common_tools.c has changed" >&2; exit 1; }
{ echo "$W/common_tools.c"; ls "$here/sdl.c" "$old"/{sdos,gl,glforms,glsl,nop,al,spirv,vulkan}.c "$c"/main/c/org_*.c "$c"/generated/c/org_*.c "$c"/generated/c/linux/org_lwjgl_system_linux_{DynamicLinkLoader,FCNTL,MMAN,PThread,Stat,UNISTD}.c "$M"/stb/src/generated/c/*.c
  grep -LE 'Windows|macos|MacOS|GLX|WGL|CGL' "$M"/opengl/src/generated/c/*.c; } > "$W/sources"
flags="${LWJGL_FLAGS:-} -O2 -w -fno-strict-aliasing -DLWJGL_LINUX -DLWJGL_x64 -DX86_64 -include string.h -I$c/main/c -I$c/main/c/linux -I$c/main/c/libffi -I$c/main/c/libffi/x86 -I$M/opengl/src/main/c -I$M/stb/src/main/c"
sdos="${LWJGL_FLAGS:-} -O2 -w -fno-strict-aliasing -I$old -I$SDOS_FILES -I$SDOS_FILES/SDOS/LIBS/KERNEL.LIB -idirafter $SDOS_FILES/../kernel/core/types -idirafter $W/gl/usr/include -idirafter $M/vulkan/src/main/c"
export CC flags sdos O old here; xargs -P "${SDOS_JOBS:-6}" -I{} sh -c 'case $1 in "$old"/*|"$here"/*) f=$sdos;; *) f=$flags;; esac; $CC $f -c "$1" -o "$O/$(basename "$1" .c).o"' _ {} < "$W/sources"
# Functions that LWJGL looks up when its classes load, but nobody has here: they return 0 (SDL,
# the shader compilers) or "unimplemented" (FreeType).
{ asked sdl; asked freetype; cat "$W/ask.shaders"; } | LC_ALL=C sort -u > "$W/ask"
{ nm -g --defined-only "$O"/*.o; for l in $SDOS_LIBS; do case $l in *freetype*) nm -g --defined-only "$l" 2>/dev/null;; esac; done; } | awk 'NF==3{print $3}' | LC_ALL=C sort -u > "$W/have"
LC_ALL=C comm -23 "$W/ask" "$W/have" | sed -E 's/^FT_Error_String$/char* &(void) { return 0; }/;t;s/^(FT_|FTC_)(.*)$/long \1\2(void) { return 7; }/;t;s/^(.*)$/long \1(void) { return 0; }/' > "$W/missing.c"; $CC -O2 -w -c "$W/missing.c" -o "$O/missing.o"
# One object: only what is looked up stays visible, and the functions of the classes get "L3_" in front (see sdl.c).
ld -r --force-group-allocation -o "$W/all.o" "$O"/*.o
nm -g --defined-only "$W/all.o" | awk 'NF==3{print $3}' > "$W/defined"
{ grep -E '^(Java_|JNI_|FT|gl[A-Z]|al[A-Z]|alc[A-Z]|ffi_|vkGetInstanceProcAddr$)' "$W/defined"; LC_ALL=C comm -12 <(LC_ALL=C sort -u "$W/defined") "$W/ask"; } | LC_ALL=C sort -u > "$W/keep"
grep '^Java_' "$W/keep" | sed 's/.*/& L3_&/' > "$W/rename"
objcopy --keep-global-symbols="$W/keep" "$W/all.o"; objcopy --redefine-syms="$W/rename" "$W/all.o"
rm -f "$out/liblwjgl34.a"; ar rcs "$out/liblwjgl34.a" "$W/all.o"
{ sed 's/.* //' "$W/rename"; grep -E '^(JNI_|gl[A-Z]|al[A-Z]|alc[A-Z]|vkGetInstanceProcAddr$)' "$W/keep"; cat "$W/ask"; } | LC_ALL=C sort -u > "$out/names"
printf '%s\n' liblwjgl.so liblwjgl_opengl.so liblwjgl_stb.so libSDL3.so libshaderc.so libspirv-cross.so libfreetype.so libGLX.so.0 libGL.so.1 libGL.so libopenal.so libvulkan.so.1 liblwjgl_vma.so > "$out/libraries"
