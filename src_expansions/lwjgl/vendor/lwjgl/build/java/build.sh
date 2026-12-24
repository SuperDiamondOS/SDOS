#!/bin/bash
# build.sh JDK OUTPUT-FOLDER: LWJGL 2.9.3 for SDOS. The OpenJDK build calls it and links
# liblwjgl.a into its one program.
#   CC          compiler, with the flags for jni.h
#   SDOS_FILES  the folder src/files of SDOS
# OUTPUT-FOLDER gets liblwjgl.a, names (native functions Java or LWJGL looks up),
# lwjgl.jar and lwjgl_util.jar.
#
# The Java and C sources of the OpenGL and OpenAL functions are made from templates by
# LWJGL's own generator. The platform is Linux as far as LWJGL's Java code can tell;
# three classes and sdos.c, gl.c, glforms.c, nop.c and al.c take the place of the X11, GLX and libopenal
# parts. OpenCL, OpenGL ES and pbuffers have no native side.
set -e
jdk=$1; out=$(realpath -m "$2"); here=$(cd "$(dirname "$0")" && pwd); W=${SDOS_LWJGL_WORK:-$HOME/.cache/sdos-lwjgl}
version=2.9.3; sha=9a4ffd8aed04209cb7ee0450902fbd177106128d2d5e3ab65632942df9dacc17
mkdir -p "$W" "$out"; tar=$W/lwjgl$version.tar.gz
ok() { echo "$sha  $tar" | sha256sum -c --status 2>/dev/null; }
ok || curl -fsSL -o "$tar" "https://github.com/LWJGL/lwjgl/archive/refs/tags/lwjgl$version.tar.gz" || true
ok || { echo "LWJGL: cannot download $tar with the expected checksum; put it there yourself" >&2; exit 1; }

S=$W/tree
generated=2 # count up when the next part changes
if [ "$(cat "$W/generated" 2>/dev/null)" != $generated ]; then
  rm -rf "$S" "$W/generated" "$W/classes"; mkdir "$S"; tar -xzf "$tar" -C "$S" --strip-components=1; cd "$S"
  one() { grep -q "$2" "src/java/org/lwjgl/$1" || { echo "LWJGL: $1 has changed" >&2; exit 1; }; sed -i "s/$2/$3/" "src/java/org/lwjgl/$1"; }
  one Sys.java 'new LinuxSysImplementation()' 'new SdosSys()'
  one opengl/Display.java 'new LinuxDisplay()' 'new SdosDisplay()'
  one opengl/ContextGL.java 'new LinuxContextImplementation()' 'new SdosContext()'
  one LWJGLUtil.java 'osName.startsWith("Linux")' 'osName.startsWith("Linux") || osName.startsWith("SDOS")'
  # This way to the address of a buffer uses a class that Java no longer has; another one works.
  sed -i -e '/^import sun.reflect.FieldAccessor;/d' -e '/Implementation using reflection on ByteBuffer, FieldAccessor is used directly/,$d' src/java/org/lwjgl/MemoryUtilSun.java; echo '}' >> src/java/org/lwjgl/MemoryUtilSun.java
  # ---- generated sources ----
  J="$jdk/bin/javac -nowarn -Xlint:none -encoding UTF-8 -proc:none"; mkdir -p bin src/generated src/native/generated/{openal,opengl,opengles,opencl}
  # A processor may no longer make a class with the name of its template: write the file directly.
  v=src/java/org/lwjgl/util/generator/GeneratorVisitor.java; grep -q 'env.getFiler().createSourceFile(' $v || { echo "LWJGL: $v has changed" >&2; exit 1; }
  sed -i 's/java_writer = new PrintWriter(env.getFiler().createSourceFile(.*$/outputJava.getParentFile().mkdirs(); java_writer = new PrintWriter(outputJava, "UTF-8");/' $v
  $J -d bin -sourcepath src/java $(find src/java/org/lwjgl/util/generator -name '*.java') src/java/org/lwjgl/PointerWrapper.java src/java/org/lwjgl/PointerBuffer.java src/java/org/lwjgl/opengl/{GLSync,AMDDebugOutputCallback,ARBDebugOutputCallback,KHRDebugCallback}.java \
    src/java/org/lwjgl/opengles/{EGLImageOES,KHRDebugCallback}.java src/java/org/lwjgl/opencl/{CLPlatform,CLDevice,CLContext,CLCommandQueue,CLMem,CLNativeKernel,CLFunctionAddress}.java src/java/org/lwjgl/opencl/CL*Callback.java 2> generator.log || { cat generator.log; exit 1; }
  al=$(ls src/templates/org/lwjgl/openal/{AL,EFX}*.java); gl=$(cd src/templates/org/lwjgl/opengl && ls {GL,ARB,EXT,KHR,AMD,APPLE,ATI,NV,HP,IBM,SUN,SGIS,GREMEDY,INTEL}*.java | sort -u | sed 's#^#src/templates/org/lwjgl/opengl/#')
  gen() { log=$1; shift; "$jdk/bin/javac" -nowarn -proc:only -encoding UTF-8 -cp src/java:src/templates:bin -s src/generated -Abinpath=bin "$@" > "$log.log" 2>&1 || { cat "$log.log" >&2; exit 1; }; }
  # They only read the templates, so they can run side by side.
  pids=; bg() { gen "$@" & pids="$pids $!"; }
  bg al -processor org.lwjgl.util.generator.GeneratorProcessor -d src/native/generated/openal -Atypemap=org.lwjgl.util.generator.openal.ALTypeMap $al
  bg gl -processor org.lwjgl.util.generator.GeneratorProcessor -d src/native/generated/opengl -Acontextspecific -Atypemap=org.lwjgl.util.generator.opengl.GLTypeMap $gl
  bg caps -processor org.lwjgl.util.generator.opengl.GLGeneratorProcessor -Acontextspecific $gl
  bg refs -processor org.lwjgl.util.generator.opengl.GLReferencesGeneratorProcessor $gl
  # Classes of OpenCL and OpenGL ES that the others mention.
  cl=$(ls src/templates/org/lwjgl/opencl/{CL,KHR,EXT,APPLE,AMD,INTEL,NV}*.java); es=$(cd src/templates/org/lwjgl/opengles && ls {GLES,ARB,EXT,KHR,AMD,ANGLE,APPLE,ARM,DMP,IMG,NV,OES,QCOM,VIV}*.java 2>/dev/null | sort -u | sed 's#^#src/templates/org/lwjgl/opengles/#')
  bg cl -processor org.lwjgl.util.generator.GeneratorProcessor -d src/native/generated/opencl -Acontextspecific -Atypemap=org.lwjgl.util.generator.opencl.CLTypeMap $cl
  bg clcaps -processor org.lwjgl.util.generator.opencl.CLGeneratorProcessor -Acontextspecific $cl
  bg es -processor org.lwjgl.util.generator.GeneratorProcessor -d src/native/generated/opengles -Atypemap=org.lwjgl.util.generator.opengl.GLESTypeMap $es
  bg escaps -processor org.lwjgl.util.generator.opengl.GLESGeneratorProcessor $es
  for p in $pids; do wait "$p" || exit 1; done
  # Two uses of classes that Java hides or that only macOS has.
  sed -i -e "s/^import com.sun.media.sound.WaveFileReader;//" -e "s/WaveFileReader wfr = new WaveFileReader();//" -e "s/wfr\.getAudioInputStream/AudioSystem.getAudioInputStream/" src/java/org/lwjgl/util/WaveData.java
  sed -i -e "/^import com.apple.eio.FileManager;/d" -e "s/FileManager.openURL(url);/if (true) throw new UnsupportedOperationException();/" src/java/org/lwjgl/MacOSXSysImplementation.java
  echo $generated > "$W/generated"
fi
cd "$S"

# ---- classes, and headers of their native functions ----
now=$({ sed -n "/^# ---- classes/,/^# ---- native/p" "$0"; cat "$here"/java/org/lwjgl/*.java "$here"/java/org/lwjgl/opengl/*.java; } | sha256sum)
if [ "$(cat "$W/classes" 2>/dev/null)" != "$now" ]; then
  cp -r "$here/java/." src/java/; rm -rf classes src/native/headers; mkdir -p classes src/native/headers
  "$jdk/bin/javac" -nowarn -Xlint:none -encoding UTF-8 -proc:none -cp libs/jinput.jar:libs/asm-debug-all.jar -d classes -h src/native/headers -sourcepath src/java:src/generated \
    $(find src/java/org/lwjgl src/generated/org/lwjgl -name '*.java' | grep -vE '/(test|examples|generator|applet|opengles|opencl|d3d)/|References') src/generated/org/lwjgl/opengl/References*.java > classes.log 2>&1 || { cat classes.log >&2; exit 1; }
  echo "$now" > "$W/classes"
fi
"$jdk/bin/jar" --create --file "$out/lwjgl_util.jar" --date=2015-01-18T00:00:00Z -C classes org/lwjgl/util
rm -rf jar; mkdir jar; cp -r classes/org jar/; rm -rf jar/org/lwjgl/util; "$jdk/bin/jar" --create --file "$out/lwjgl.jar" --date=2015-01-18T00:00:00Z -C jar org

# ---- native side -----------------------------------------------------------------------
N=src/native; mkdir -p obj; rm -f obj/*.o
if [ ! -e "$W/gl/ready" ]; then # the public headers of OpenGL (Mesa and Khronos), from Debian; not installed
  mkdir -p "$W/debs" "$W/gl"; ( cd "$W/debs"; ls libgl-dev_*.deb libegl-dev_*.deb > /dev/null 2>&1 || apt-get -qq download libgl-dev libegl-dev ) || { echo "LWJGL: cannot download the packages libgl-dev and libegl-dev" >&2; exit 1; }
  for p in "$W"/debs/lib{gl,egl}-dev_*.deb; do dpkg-deb -x "$p" "$W/gl"; done; touch "$W/gl/ready"
fi
sed -e 's/JNI_VERSION_1_4;/JNI_VERSION_1_8;/' $N/common/common_tools.c > $N/common/common_tools_sdos.c # what a linked-in library has to answer
{ echo '#include "extal.h"'; sed -n '/^void extal_InitializeClass/,$p' $N/common/extal.c; } > $N/common/extal_sdos.c
{ ls $N/common/common_tools_sdos.c $N/common/extal_sdos.c $N/common/org_lwjgl_BufferUtils.c $N/common/org_lwjgl_openal_*.c $N/common/opengl/extgl.c $N/common/opengl/org_lwjgl_opengl_{CallbackUtil,GLContext}.c \
    $N/generated/openal/*.c $N/generated/opengl/*.c; ls "$here"/{sdos,gl,glforms,glsl,nop,al}.c; } > sources
flags="${LWJGL_FLAGS:-} -O2 -w -fno-strict-aliasing -DJNI_OnLoad=JNI_OnLoad_lwjgl64 -DJNI_OnUnload=JNI_OnUnload_lwjgl64 -I$N/headers -I$N/common -I$N/common/opengl -I$here -I$SDOS_FILES -I$SDOS_FILES/SDOS/LIBS/KERNEL.LIB -idirafter $SDOS_FILES/../kernel/core/types -idirafter $W/gl/usr/include"
export CC flags; xargs -P "${SDOS_JOBS:-6}" -I{} sh -c '$CC $flags -c "$1" -o "obj/$(basename "$1" .c).o"' _ {} < sources
rm -f "$out/liblwjgl.a"; ar rcs "$out/liblwjgl.a" obj/*.o
nm -g --defined-only "$out/liblwjgl.a" | awk 'NF==3 && $2=="T"{print $3}' | grep -E '^(Java_|JNI_|gl[A-Z]|al[A-Z]|alc[A-Z])' | LC_ALL=C sort -u > "$out/names"
