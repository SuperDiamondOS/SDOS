#!/usr/bin/env sh
# Makes a medium that installs SDOS on a disk inside a computer, from a finished build:
#   ARCH=x86_64 ./build.sh && ARCH=x86_64 ./package_installer.sh MEDIA_TYPE=iso
# MEDIA_TYPE=img (without it, too): dist/<arch>/installer.img, for a USB stick.
# MEDIA_TYPE=iso: dist/<arch>/installer.iso, for a CD, DVD or USB stick.
# This script itself writes only that file. What is on the medium: src/installer (keep_list.txt, static_files, src).
set -eu
usage() { sed -n '2,6s/^# \{0,1\}//p' "$0" >&2; exit 1; }
for argument in "$@"; do
    case "$argument" in MEDIA_TYPE=*) MEDIA_TYPE=${argument#*=} ;; *) usage ;; esac
done
case "${MEDIA_TYPE:=img}" in img|iso) export MEDIA_TYPE ;; *) usage ;; esac
exec sh "$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)/package.sh" --installer-img
