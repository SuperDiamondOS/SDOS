#!/bin/bash
# build.sh JDK OUTPUT-FOLDER: LWJGL 3 for SDOS, next to LWJGL 2 (../lwjgl), whose OpenGL,
# OpenAL and window it uses. The OpenJDK build calls it and links liblwjgl3.a into its one
# program.
#   CC          compiler, with the flags for jni.h
#   SDOS_LIBS   the static libraries of OpenJDK (its FreeType is used)
# OUTPUT-FOLDER gets liblwjgl3.a, names (functions Java or LWJGL looks up), libraries (file
# names that LWJGL loads) and lwjgl3.jar.
#
# There are the parts core, GLFW, OpenGL, OpenAL, stb, FreeType and tinyfd. The platform is
# Linux as far as the Java code can tell. glfw.c takes the place of GLFW.
set -e
jdk=$1; out=$(realpath -m "$2"); here=$(cd "$(dirname "$0")" && pwd); W=${SDOS_LWJGL3_WORK:-$HOME/.cache/sdos-lwjgl3}
version=3.3.3; sha=381a386688a5f5109a0edf2395adfee3cc62031929bf0ddbbd39fd356f647447
mkdir -p "$W" "$out"; tar=$W/lwjgl3.tar.gz
ok() { echo "$sha  $tar" | sha256sum -c --status 2>/dev/null; }
ok || curl -fsSL -o "$tar" "https://github.com/LWJGL/lwjgl3/archive/refs/tags/$version.tar.gz" || true
ok || { echo "LWJGL 3: cannot download $tar with the expected checksum; put it there yourself" >&2; exit 1; }
S=$W/tree; M=$S/modules/lwjgl; parts="core glfw opengl openal stb freetype tinyfd"
[ -e "$S/ready" ] || { rm -rf "$S"; mkdir "$S"; tar -xzf "$tar" -C "$S" --strip-components=1; touch "$S/ready"; }

# ---- classes --------------------------------------------------------------------------
now=$(sed -n "/^# ---- classes/,/^# ---- native/p" "$0" | sha256sum)
if [ "$(cat "$W/classes.sha" 2>/dev/null)" != "$now" ]; then
  rm -rf "$W/java" "$W/classes"; mkdir -p "$W/java" "$W/classes" "$W/notes/javax/annotation/meta" "$W/notes/javax/annotation/concurrent"
  for p in $parts; do for d in generated/java main/java; do [ ! -d "$M/$p/src/$d" ] || cp -r "$M/$p/src/$d/." "$W/java/"; done; done
  for v in 9 10 16; do cp -r "$M/core/src/main/java$v/." "$W/java/"; done # the newer versions of a few classes
  rm "$W/java/org/lwjgl/glfw/GLFWVulkan.java" "$W/java/org/lwjgl/glfw/GLFWNativeEGL.java" # need parts that are not here
  f=$W/java/org/lwjgl/system/Platform.java; grep -q 'osName.startsWith("Linux")' "$f" || { echo "LWJGL 3: Platform.java has changed" >&2; exit 1; }
  sed -i 's/osName.startsWith("Linux")/osName.startsWith("Linux") || osName.startsWith("SDOS")/' "$f"
  # Notes for tools that check programs. They are only needed to compile.
  n=$W/notes/javax/annotation
  for a in Nullable Nonnull; do echo "package javax.annotation; import javax.annotation.meta.When; public @interface $a { When when() default When.ALWAYS; }" > "$n/$a.java"; done
  echo 'package javax.annotation.meta; public enum When { ALWAYS, UNKNOWN, MAYBE, NEVER }' > "$n/meta/When.java"
  for a in TypeQualifierNickname TypeQualifier; do echo "package javax.annotation.meta; public @interface $a { }" > "$n/meta/$a.java"; done
  echo 'package javax.annotation.concurrent; public @interface GuardedBy { String value(); }' > "$n/concurrent/GuardedBy.java"
  echo 'package javax.annotation.meta; public @interface TypeQualifierDefault { java.lang.annotation.ElementType[] value(); }' > "$n/meta/TypeQualifierDefault.java"
  find "$W/java" -name '*.java' | grep -v module-info > "$W/java.list"
  "$jdk/bin/javac" -nowarn -Xlint:none -encoding UTF-8 -proc:none -d "$W/classes" -sourcepath "$W/notes" @"$W/java.list" > "$W/classes.log" 2>&1 || { grep -A3 error "$W/classes.log" >&2; exit 1; }
  rm -rf "$W/classes/javax"; echo "$now" > "$W/classes.sha"
fi
"$jdk/bin/jar" --create --file "$out/lwjgl3.jar" --date=2023-08-01T00:00:00Z -C "$W/classes" org

# ---- native side -----------------------------------------------------------------------
c=$M/core/src; O=$W/obj; mkdir -p "$O"; rm -f "$O"/*
sed -e 's/return JNI_VERSION_1_6;/return JNI_VERSION_1_8;/' -e 's/JNICALL JNI_OnLoad(/JNICALL lwjgl3_load(/' -e 's/JNICALL JNI_OnUnload(/JNICALL lwjgl3_unload(/' "$c/main/c/common_tools.c" > "$W/common_tools.c"
grep -q 'lwjgl3_load(' "$W/common_tools.c" || { echo "LWJGL 3: common_tools.c has changed" >&2; exit 1; }
{ echo "$W/common_tools.c"; echo "$here/glfw.c"; ls "$c"/main/c/org_*.c "$c"/generated/c/org_*.c "$c"/generated/c/linux/org_lwjgl_system_linux_DynamicLinkLoader.c "$M"/stb/src/generated/c/*.c
  grep -LE 'Windows|macos|MacOS|GLX|WGL|CGL' "$M"/opengl/src/generated/c/*.c; } > "$W/sources"
flags="${LWJGL_FLAGS:-} -O2 -w -fno-strict-aliasing -DLWJGL_LINUX -DLWJGL_x64 -DX86_64 -include string.h -I$c/main/c -I$c/main/c/linux -I$c/main/c/libffi -I$c/main/c/libffi/x86 -I$M/opengl/src/main/c -I$M/stb/src/main/c -I$here/../../../lwjgl/build/java"
export CC flags O; xargs -P "${SDOS_JOBS:-6}" -I{} sh -c '$CC $flags -c "$1" -o "$O/$(basename "$1" .c).o"' _ {} < "$W/sources"
# Functions that LWJGL looks up when its classes load, but nobody has here: they return 0
# (GLFW) or "unimplemented" (FreeType).
asked() { grep -hoE "apiGetFunctionAddress(Optional)?\($1, \"[A-Za-z_0-9]+\"" "$W/java/$2" | sed 's/.*"\(.*\)"/\1/' | LC_ALL=C sort -u; }
{ nm -g --defined-only "$O"/*.o; for l in $SDOS_LIBS; do case $l in *freetype*) nm -g --defined-only "$l" 2>/dev/null;; esac; done; } | awk 'NF==3{print $3}' | LC_ALL=C sort -u > "$W/have"
asked GLFW org/lwjgl/glfw/GLFW.java > "$W/ask"; asked FREETYPE org/lwjgl/util/freetype/FreeType.java >> "$W/ask"; LC_ALL=C sort -u -o "$W/ask" "$W/ask"
LC_ALL=C comm -23 "$W/ask" "$W/have" | sed -E 's/^FT_Error_String$/char* &(void) { return 0; }/;t;s/^(FT_|FTC_)(.*)$/long \1\2(void) { return 7; }/;t;s/^(.*)$/long \1(void) { return 0; }/' > "$W/missing.c"; $CC -O2 -w -c "$W/missing.c" -o "$O/missing.o"
# One object: names that LWJGL 2 also has stay inside or get "L3_" in front (see glfw.c).
ld -r -o "$W/all.o" "$O"/*.o
nm -g --defined-only "$W/all.o" | awk 'NF==3{print $3}' > "$W/defined"
grep -E '^(Java_|JNI_|glfw|FT|al[A-Z]|alc[A-Z]|ffi_)' "$W/defined" | LC_ALL=C sort -u > "$W/keep"
grep '^Java_' "$W/keep" | sed 's/.*/& L3_&/' > "$W/rename"
objcopy --keep-global-symbols="$W/keep" "$W/all.o"; objcopy --redefine-syms="$W/rename" "$W/all.o"
rm -f "$out/liblwjgl3.a"; ar rcs "$out/liblwjgl3.a" "$W/all.o"
{ sed 's/.* //' "$W/rename"; grep -E '^(JNI_|al)' "$W/keep"; cat "$W/ask"; } | LC_ALL=C sort -u > "$out/names"
printf '%s\n' libglfw.so libfreetype.so libGLX.so.0 libGL.so.1 libopenal.so > "$out/libraries"
