#!/usr/bin/env sh
# Makes dist/<arch>/installer.img from a finished build: a medium (USB stick) that installs SDOS
# on a disk inside a computer. This script itself writes only that file.
#   ARCH=x86_64 ./build.sh && ARCH=x86_64 ./package_installer.sh
# What is on the medium: src/installer (keep_list.txt, static_files, src).
set -eu
[ "$#" -eq 0 ] || { sed -n '2,5s/^# \{0,1\}//p' "$0" >&2; exit 1; }
exec sh "$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)/package.sh" --installer-img