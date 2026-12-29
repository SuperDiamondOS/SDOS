#!/usr/bin/env sh
# Builds this expansion with those it needs:
#   ./build.sh            -> dist/x86_64/expansions/{cpython,openjdk,lwjgl,mclaunch}/filesystem
# Results are cached in build/ and shared with the full build. TOOLCHAIN and BUILD_CACHE
# work as they do there.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
export ARCH="${ARCH:-x86_64}" EXPANSIONS='cpython;openjdk;lwjgl;mclaunch'
exec sh "$HERE/../../build.sh" --expansion-only "$@"
