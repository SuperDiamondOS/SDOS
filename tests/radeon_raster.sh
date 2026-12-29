#!/bin/sh
# shaders/raster.cl -> raster_shader.h, for Hainan. Needs the unpacked LLVM of llvm_toolchain.sh.
set -eu
cd "$(dirname "$0")/.."
sh src/build/toolchain/llvm_toolchain.sh > /dev/null
root=/tmp/sdos-llvm19-$(id -u); export LD_LIBRARY_PATH="$root/usr/lib/x86_64-linux-gnu"; bin=$root/usr/lib/llvm-19/bin
dir=src/files/SDOS/DRIVERS/GPU/RADEON.LIB; out=build/tests/radeon/shaders; mkdir -p "$out"
"$bin/clang" -target amdgcn-- -mcpu=hainan -nogpulib -x c -O2 -ffreestanding -fno-builtin -ffp-contract=off -Xclang -fdenormal-fp-math-f32=preserve-sign -Wall -S -emit-llvm "$dir/shaders/raster.cl" -o "$out/raster-input.ll"
python3 tests/radeon_raster.py "$out" "$bin" "$dir/raster_shader.h"
