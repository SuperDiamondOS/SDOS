#!/bin/bash
# build.sh JDK OUTPUT-FOLDER: mcstart.jar, which starts Minecraft: McStart.java before 1.6, McRun.java since then.
# The OpenJDK build calls it. There is no native code: an empty library and no names.
set -e
out=$(realpath -m "$2"); here=$(cd "$(dirname "$0")" && pwd); work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
mkdir -p "$out"; rm -f "$out"/*
"$1/bin/javac" -nowarn -Xlint:none -encoding UTF-8 --add-exports java.base/jdk.internal.org.objectweb.asm=ALL-UNNAMED -d "$work" "$here/McStart.java" "$here/sdos/McRun.java" "$here/sdos/McSound.java"
"$1/bin/jar" --create --file "$out/mcstart.jar" --date=2026-01-01T00:00:00Z -C "$work" .
ar rcs "$out/libmcstart.a"; : > "$out/names"
