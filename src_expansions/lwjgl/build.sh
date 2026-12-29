#!/usr/bin/env sh
# Builds this expansion with src_expansions/openjdk, which it becomes a part of:
#   ./build.sh            -> dist/x86_64/expansions/openjdk/filesystem and .../lwjgl/filesystem
# Results are cached in build/ and shared with the full build (EXPANSIONS='openjdk;lwjgl'
# ./build.sh in the project folder). TOOLCHAIN and BUILD_CACHE work as they do there.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
export ARCH="${ARCH:-x86_64}" EXPANSIONS='openjdk;lwjgl'
exec sh "$HERE/../../build.sh" --expansion-only "$@"
