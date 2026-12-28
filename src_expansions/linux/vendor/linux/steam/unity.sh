#!/bin/sh
# unity.sh OUT: builds unity.c, with any Linux gcc
set -e
here=$(dirname "$0"); out=${1:-unity-player}; tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
echo 'int PlayerMain(int n, char** v) __asm__("_Z10PlayerMainiPPc"); int PlayerMain(int n, char** v) { (void)n; (void)v; return 0; }' > "$tmp/u.c"
gcc -shared -fPIC -Wl,-soname,UnityPlayer.so -o "$tmp/UnityPlayer.so" "$tmp/u.c"
gcc -O2 -Wall -Wextra -fPIE -pie -fno-stack-protector -nostartfiles -Wl,-rpath,'$ORIGIN' -o "$out" "$here/unity.c" "$tmp/UnityPlayer.so"
strip "$out"