#!/usr/bin/env sh
# Builds only this expansion, against the SDOS sources this folder lies in:
#   ./build.sh            -> dist/x86_64/expansions/steam_UNOFFICIAL/filesystem
# It needs the expansion linux to run: EXPANSIONS='linux;steam_UNOFFICIAL' ./build.sh in the project folder.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
export ARCH="${ARCH:-x86_64}" EXPANSIONS=steam_UNOFFICIAL
exec sh "$HERE/../../build.sh" --expansion-only "$@"
