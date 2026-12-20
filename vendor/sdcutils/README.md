# sdcutils: SDC_ASM_COMPILER and SDC_C_COMPILER

SDOS's own assembler and C compiler. They are written in freestanding C, so
the same code runs on SDOS (`SDCASM.BIN`, `SDCC.BIN` in
`/SDOS/PROGRAMS/SDCUTILS`) and on Linux (`sdcasm`, `sdcc`). Both always
produce **SDOS x86_64 apps**: ELF64 relocatable objects with a global
`_start`, which the SDOS loader links at load time and runs at ring 3 with
`struct KernelApi*` in `rdi`.

```
vendor/sdcutils/
  include/sdc.h          the interface: host layer, buffers, tool entry points
  src/sdc_util.c         freestanding helpers (strings, growable buffers, printf subset)
  src/sdc_asm.c          SDC_ASM_COMPILER: NASM-style x86_64 assembler, ELF64 writer
  src/sdc_cc.c           SDC_C_COMPILER: C subset -> assembly for sdc_asm.c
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
./sdcutils_build.sh test     # build, then run the tests and examples with sdcrun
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

## SDC_ASM_COMPILER

NASM-style Intel syntax. Code and data go into one image (`.text`, then
`.data`/`.rodata`), `.bss` after it, so all label references are resolved by
the assembler itself (RIP-relative); only absolute addresses (`dq label`,
`mov r64, label`) become `R_X86_64_64` relocations. Labels are resolved by
repeating passes until no address changes. Jumps and calls to labels always
use 32-bit displacements (`loop`/`jrcxz` use 8-bit ones). Integer
instructions only (no SSE/AVX/x87).
