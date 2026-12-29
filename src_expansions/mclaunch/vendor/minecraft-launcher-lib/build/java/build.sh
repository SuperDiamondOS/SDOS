#!/bin/bash
# build.sh JDK OUTPUT-FOLDER: mcstart.jar, which starts Minecraft: McStart.java before 1.6, McRun.java since then.
# The OpenJDK build calls it. There is no native code: an empty library and no names.
set -e
out=$(realpath -m "$2"); here=$(cd "$(dirname "$0")" && pwd); work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
mkdir -p "$out"; rm -f "$out"/*
# Java 25 is only for Minecraft 26: no old versions, whose fixes need a class writer that it no longer has; and JNA without native code.
if grep -q '^JAVA_VERSION="21' "$1/release"; then set -- "$1" "$2" --add-exports java.base/jdk.internal.org.objectweb.asm=ALL-UNNAMED "$here/McStart.java" "$here/sdos/McRun.java" "$here/sdos/McSound.java"
else set -- "$1" "$2" "$here/sdos/McRun.java" "$here/jna/com/sun/jna/Native.java" "$here/jna/com/sun/jna/Library.java"; fi
jdk=$1; shift 2; "$jdk/bin/javac" -nowarn -Xlint:none -encoding UTF-8 -d "$work" "$@"; rm -f "$work/com/sun/jna/Library.class"
"$jdk/bin/jar" --create --file "$out/mcstart.jar" --date=2026-01-01T00:00:00Z -C "$work" .
ar rcs "$out/libmcstart.a"; : > "$out/names"
