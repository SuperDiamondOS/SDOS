SDCUTILS - compilers that run on SDOS
=====================================

C compilers
  TCC     TinyCC 0.9.28rc, a C99 compiler                 TCC.BIN
  SDCC    SDC_C_COMPILER, SDOS's own small C compiler     SDCC.BIN
Assemblers
  NASM    the Netwide Assembler 2.16.03                   NASM.BIN
  SDCASM  SDC_ASM_COMPILER, SDOS's own assembler          SDCASM.BIN

All are ring 3 apps on x86_64 and i686; the terminal finds them by name (TCC,
SDCC, NASM, SDCASM). TCC and NASM are on x86_64 images only, SDCC and SDCASM
on x86_64, i686 and arm32 images. SDCC and SDCASM make apps for the machine
they run on; --target=x86_64, --target=i686 or --target=arm32 selects another.
arm32 has no current folder: give the output's full path there (-o /SDOS/TERM/X.BIN).

Examples are shared by all compilers of a language:
  EXAMPLES/C/     HELLO.C, API.C, CRASH.C     (TCC and SDCC)
  EXAMPLES/ASM/   HELLO.ASM                   (x86_64: NASM and SDCASM)
                  HELLO32.ASM                 (i686: SDCASM)
                  HELLOARM.S                  (arm32: SDCASM)

Paths: relative names ("X.C", "SUB/X.C") start in the current folder (the
terminal's CD, shown in the prompt; it starts in your home, /home/<user>).
"~/X" is always the home folder. The system volume (/) needs root.


Building C programs with TCC
----------------------------
  TCC /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/C/HELLO.C        -> HELLO.BIN in the current folder
  HELLO one two                                          run it (from the current folder)
  TCC -o ~/APP.BIN main.c util.c                         choose the output file
  TCC -c util.c -o UTIL.O                                object only
  TCC -E file.c                                          preprocess
  TCC -h                                                 all options

A program is either a normal C program

  #include <stdio.h>
  int main(int argc, char** argv) { printf("hi %s\n", argv[1]); return 0; }

or uses the KernelApi directly (everything SDOS offers: files, windows,
network, USB serial, threads):

  #include <user_api.h>
  void app_main(const struct KernelApi* api) { api->print("hi\n"); }

The small C library (TCC/lib/sdcrt.c) has <stdio.h> (printf family, puts,
putchar, getchar, whole-file FILE I/O), <stdlib.h> (malloc family, strtol,
atoi, qsort, exit), <string.h> and <setjmp.h>. <sdos.h> gives the running
program's KernelApi pointer as sdos_api.

Headers live in TCC/include (TinyCC's) and TCC/include/sdos (SDOS's).


Building C programs with SDCC (SDC_C_COMPILER)
----------------------------------------------
  SDCC /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/C/HELLO.C       -> HELLO.BIN in the current folder
  SDCC A.C -o ~/A.BIN                                    choose the output file
  SDCC -S A.C                                            write the generated assembly (A.ASM)

SDCC is small and written for SDOS (vendor/sdcutils in the source tree). It
compiles one file into assembly and assembles it with the SDCASM code. The
language is a subset of C:
  - char, short, int, long, signed/unsigned, pointers, arrays, struct,
    union, enum, typedef; all statements except goto; all operators
  - no floating point, no function pointers, no struct values passed to or
    returned from functions (use pointers)
  - #define NAME value, #ifdef/#ifndef/#else/#endif; #include is ignored
Built in, no headers needed: printf (%d %i %u %x %X %c %s %p, width, -, 0,
l), puts, putchar, getchar, malloc, calloc, realloc, free, strlen, strcmp,
strncmp, strcpy, strcat, memset, memcpy, memcmp, atoi, abs, exit.
The KernelApi is the built-in pointer "api" (also "sdos_api", TCC's name),
so api->print("hi\n") calls any KernelApi function by name.

  int main(int argc, char** argv) {
      printf("hello %s\n", argc > 1 ? argv[1] : "world");
      api->print(api->fs_is_file("/SDOS/KERNEXT.BIN") ? "found\n" : "missing\n");
      return 0;
  }


Assembling with NASM
--------------------
  NASM /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/ASM/HELLO.ASM   -> HELLO.BIN in the current folder
  HELLO
  NASM A.ASM -o ~/A.BIN                                  choose the output file
  NASM -f bin BOOT.ASM                                   flat binary BOOT.IMG

The output format defaults to elf64 (an SDOS app; stock NASM defaults to
bin). Without -o the output goes to the current folder: NAME.BIN (elf64),
NAME.IMG (bin) or NAME.O (other formats).

An assembly program defines "global _start"; it is called with
struct KernelApi* in rdi, and returning from _start ends the program.
%include "SDOSAPI.INC" (always on NASM's include path) defines
API_<function> byte offsets for every KernelApi member:

  mov rbx, rdi
  lea rdi, [message]
  call [rbx + API_print]


Assembling with SDCASM (SDC_ASM_COMPILER)
-----------------------------------------
  SDCASM /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/ASM/HELLO.ASM -> HELLO.BIN in the current folder
  SDCASM A.ASM -o ~/A.BIN                                choose the output file

For i686 apps _start gets struct KernelApi* at [esp+4]; for arm32 apps in r0,
and the source is GNU syntax (A32 instructions of ARMv6, with -mcpu=cortex-a15
of ARMv7; no VFP or NEON). See HELLO32.ASM and HELLOARM.S.

SDCASM reads the same NASM-style syntax for SDOS apps: sections .text,
.data, .rodata, .bss; db/dw/dd/dq (numbers, strings, `escapes`, labels),
resb..resq, times, align, equ, %define, %include, local .labels, $ and $$,
default rel / [rel x], and the common integer instructions (mov, lea,
movzx/movsx/movsxd, add..cmp, test, inc/dec/neg/not, mul/imul/div/idiv,
shifts and rotates, push/pop, call/jmp/jcc/loop, setcc, cmovcc, xchg,
string instructions with rep, syscall, cpuid, ...). API_<function> offsets
are built in, so %include "SDOSAPI.INC" works without the file. Not
supported: SSE/AVX/x87 instructions, macros with parameters, extern symbols,
output formats other than an SDOS app.


How the programs run
--------------------
On i686 and arm32 SDCC and SDCASM produce an ELF32 image linked at address 0
with its relocations; the kernel loads it like every other app there.
On x86_64 TCC (with its -r), NASM -f elf64, SDCC and SDCASM produce ELF64
relocatable objects. The x86_64 kernel loads such an object directly: it lays out the
sections, resolves the relocations (PC32, PLT32, 64, 32, 32S, GOTPCREL),
finds _start, and always runs it at ring 3. A crash prints a report with the
fault, the offset inside the program and the registers (see the developer
docs, "Crash reports"); a missing function is reported as "undefined symbol".


SDCC and SDCASM on Linux
------------------------
The SDC tools are portable C (vendor/sdcutils). In the source tree,
./sdcutils_build.sh builds them as Linux programs in
dist/x86_64/sdcutils/linux: sdcasm, sdcc, and sdcrun, which runs an SDOS app
object on Linux with a stand-in KernelApi (console, files, memory, time,
command line). ./sdcutils_build.sh test also runs the test suite.
