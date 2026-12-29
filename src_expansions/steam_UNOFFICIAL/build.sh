#!/usr/bin/env sh
# Builds only this expansion, against the SDOS sources this folder lies in:
#   ./build.sh            -> dist/x86_64/expansions/steam_UNOFFICIAL/filesystem
# It needs the expansion linux to run: EXPANSIONS='linux;steam_UNOFFICIAL' ./build.sh in the project folder.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
export ARCH="${ARCH:-x86_64}" EXPANSIONS=steam_UNOFFICIAL
sh "$HERE/../../build.sh" --expansion-only "$@"
# Steam as an app for SDOSAppBox, from the program that was just built
OUT="$HERE/../../dist/$ARCH/expansions/steam_UNOFFICIAL"
exec python3 "$HERE/tools/make_app.py" "$OUT/filesystem/SDOS/PROGRAMS/STEAM/STEAM.BIN" "$OUT/STEAMAPP.ZIP"
