#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
output=${1:-"$root/build/tools/sdfs-mount"}
if ! pkg-config --exists fuse3; then
    echo 'Missing FUSE 3 headers. Debian/Ubuntu: sudo apt-get install build-essential pkg-config libfuse3-dev fuse3' >&2
    exit 1
fi
exec python3 "$root/tools/sdfs_mount/build.py" "$output"
