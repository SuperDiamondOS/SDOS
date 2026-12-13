#!/bin/sh
set -eu
cd "$(dirname "$0")/../../.."
# Extract only build dependencies, without changing the host installation.
cache="$PWD/build/toolchains/arm"
root="/tmp/sdos-arm-toolchain-$(id -u)"
mkdir -p "$cache/packages" "$root"
for package in gcc-arm-none-eabi libnewlib-dev; do
    marker="$root/.$package"
    [ ! -f "$marker" ] || continue
    if ! ls "$cache/packages/${package}_"*.deb >/dev/null 2>&1; then
        (cd "$cache/packages" && apt-get download "$package")
    fi
    for deb in "$cache/packages/${package}_"*.deb; do
        dpkg-deb -x "$deb" "$root"
    done
    touch "$marker"
done
