#!/usr/bin/env sh
# Makes dist/<arch>/installer.img from a finished build: a medium (USB stick) that installs SDOS
# on a disk inside a computer, and erases that disk. This script itself writes only that file.
#   ARCH=x86_64 ./build.sh && ARCH=x86_64 ./package_installer.sh
# SDOS_FS_SIZE_MB: size of the system volume on the installed disk (default: 512 or more).
set -eu
[ "$#" -eq 0 ] || { sed -n '2,5s/^# \{0,1\}//p' "$0" >&2; exit 1; }
exec sh "$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)/package.sh" --installer-img