#!/bin/sh
# build.sh OUTPUT.tar: the C library for SDOS as a sysroot (include/, lib/).
# Runs in the repository root; works in a temporary folder.
set -e
root=$PWD; output=$1; here=$root/vendor/musl/build/sdos
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT INT TERM
mkdir "$work/src" "$work/sys"
(cd vendor/musl; tar -cf - Makefile configure VERSION arch crt include ldso src tools) | tar -xf - -C "$work/src"
cd "$work/src"
cp "$here/syscall_arch.h" arch/x86_64/syscall_arch.h
rm -f src/thread/x86_64/clone.s src/thread/x86_64/__unmapself.s src/thread/x86_64/__set_thread_area.s \
  src/thread/x86_64/syscall_cp.s src/process/x86_64/vfork.s src/signal/x86_64/restore.s
# posix.c has these.
rm -f src/thread/clone.c src/thread/__unmapself.c src/thread/__set_thread_area.c
cp "$here/syscall_cp.c" src/thread/syscall_cp.c
flags="-O2 -fPIE -mno-red-zone -mno-avx -fno-stack-protector -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -ftls-model=local-exec"
{ CFLAGS=$flags sh ./configure --prefix="$work/sys" --disable-shared --target=x86_64 CC=gcc AR=ar RANLIB=ranlib &&
  make -j"$(nproc)" && make install; } > "$work/log" 2>&1 || { grep -E ': error:|undefined|No rule|Error [0-9]' "$work/log" >&2; exit 1; }
gcc $flags -nostdinc -isystem "$work/sys/include" -I"$root/src/files/SDOS/LIBS/KERNEL.LIB" -I"$root/src/files/SDOS/LIBS/NET/TCP.LIB" -Iarch/x86_64 -DSDOS_X86_64 \
  -Wall -Wextra -Wno-misleading-indentation -c "$here/posix.c" -o "$work/sys/lib/posix.o"
nasm -f elf64 "$root/src/kernel/arch_specific/x86_64/bin_entry.asm" -o "$work/sys/lib/entry.o"
cd "$root"; tar -C "$work/sys" --sort=name --mtime=@0 --owner=0 --group=0 -cf "$output" include lib
