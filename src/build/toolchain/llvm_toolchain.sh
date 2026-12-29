#!/bin/sh
set -eu
cd "$(dirname "$0")/../../.."
root=$PWD
dir=$root/build/toolchains/llvm19
toolroot=/tmp/sdos-llvm19-$(id -u)
mkdir -p "$dir/packages" "$toolroot"
cd "$dir/packages"
if [ ! -f "$toolroot/complete" ]; then
    if [ ! -f ./llvm-19_*.deb ]; then
        apt-get download llvm-19 libllvm19 clang-19 libclang-cpp19 libclang-common-19-dev libclang1-19
    fi
    for deb in ./*.deb; do dpkg-deb -x "$deb" "$toolroot"; done
    touch "$toolroot/complete"
fi
export LD_LIBRARY_PATH="$toolroot/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
"$toolroot/usr/lib/llvm-19/bin/llc" --version
