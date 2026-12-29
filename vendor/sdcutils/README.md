# sdcutils: SDC_ASM_COMPILER and SDC_C_COMPILER

SDOS's own assembler and C compiler. They are written in freestanding C, so
the same code runs on SDOS (`SDCASM.BIN`, `SDCC.BIN` in
`/SDOS/PROGRAMS/SDCUTILS`) and on Linux (`sdcasm`, `sdcc`). They make SDOS
apps, or ELF objects with `-c`, for three targets:

| `--target=` | app format | `struct KernelApi*` |
|---|---|---|
| `x86_64` | ELF64 relocatable object with a global `_start`, linked by the SDOS loader, ring 3 | `rdi` |
| `i686` | ELF32 image at address 0 with relocations, ring 3 (`SDR3` tag, added by sdcc) | `[esp+4]` |
| `arm32` | ELF32 image at address 0 with relocations, A32 code, soft float | `r0` |

The default is the machine the tool runs on under SDOS, and x86_64 on Linux.
`-m32` and `-m64` work as in gcc. For arm32, `-mcpu=cortex-a...` allows ARMv7
instructions; otherwise the code runs on ARMv6 (Raspberry Pi 1).

```
vendor/sdcutils/
  include/sdc.h          the interface: host layer, buffers, tool entry points
  src/sdc_util.c         freestanding helpers (strings, growable buffers, printf subset)
  src/sdc_asm.c          SDC_ASM_COMPILER: NASM-style x86 assembler, ELF writers
  src/sdc_arm.h          part of sdc_asm.c: GNU-style A32 assembler
  src/sdc_cc.c           SDC_C_COMPILER: C subset -> assembly for sdc_asm.c
  src/sdc_cc32.h         part of sdc_cc.c: code generator for i686 and arm32
  src/sdc_tools.c        command lines of both tools (shared by every host)
  hosts/linux/           stdio host layer, main() of sdcasm/sdcc, sdcrun
  hosts/sdos/            KernelApi host layer, linked into the SDOS wrappers
  tools/gen_api_table.py KernelApi names/offsets/return kinds from user_api.h
  build/recipe.py        SDOS build: one object linked by SDCASM.BIN and SDCC.BIN
  tests/                 sdcutils_build.sh test: features.c (compared with gcc), asm_features.asm
```

## Building and testing on Linux

```sh
./sdcutils_build.sh          # dist/x86_64/sdcutils/linux/{sdcasm,sdcc,sdcrun}
./sdcutils_build.sh test     # build, then run the tests and examples; also for i686
                             # (gcc -m32) and arm32 (qemu-arm, clang, lld) if possible
```

`sdcrun APP.bin args...` loads an SDOS app object the way the SDOS loader
does and calls `_start` with a stand-in KernelApi (console, files, memory,
time, command line; other functions stop the program). So a compiler change
can be checked in seconds:

```sh
dist/x86_64/sdcutils/linux/sdcc hello.c -o hello.bin
dist/x86_64/sdcutils/linux/sdcrun hello.bin world
dist/x86_64/sdcutils/linux/sdcc -S hello.c       # look at the generated assembly
```

## SDC_C_COMPILER

One file at a time, single pass to an AST per expression, stack-machine code
(`rax` accumulator, temporaries pushed), System V calling convention (6
register arguments, the rest on the stack), `rbp` frames. A small runtime is
compiled in front of every program (see `prelude` in `sdc_cc.c`): `printf`,
`malloc`, string functions, `exit`, argv parsing. `api->name(...)` (or
`sdos_api->name(...)`) calls any KernelApi function; argument values are
passed as-is and the result is sign/zero-extended according to the
function's return type in `user_api.h`.

Not supported: floating point, function pointers, struct values as
arguments/results, bit fields, goto, macros with parameters, `#include`
(ignored), multiple source files.

The i686 and arm32 code generator (`sdc_cc32.h`) has the same structure:
`eax` or `r0` accumulator, 64-bit values in `edx:eax` or `r1:r0`, `ebp` or
`r11` frames. Objects follow the i386 System V ABI and the AAPCS, so they link
with gcc's and clang's, including 64-bit and struct arguments and results
(`tests/abi`). 64-bit division is a function: own helpers on i686 and in arm32
apps, `__aeabi_*` from libgcc in arm32 objects. arm32 code makes no unaligned
access; packed members are read byte by byte.

## SDC_ASM_COMPILER

NASM-style Intel syntax. Code and data go into one image (`.text`, then
`.data`/`.rodata`), `.bss` after it, so all label references are resolved by
the assembler itself (RIP-relative); only absolute addresses (`dq label`,
`mov r64, label`) become `R_X86_64_64` relocations. Labels are resolved by
repeating passes until no address changes. Jumps and calls to labels always
use 32-bit displacements (`loop`/`jrcxz` use 8-bit ones). Integer
instructions only (no SSE/AVX/x87).

For arm32 the syntax is GNU as (`.text`, `.word`, `ldr r0, =value`, `.macro`,
numeric labels, `@` comments); a `.S` file goes through the C preprocessor
first. A32 instructions of ARMv6 and ARMv7 without VFP and NEON; no Thumb.
