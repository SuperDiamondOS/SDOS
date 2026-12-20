SDCUTILS - compilers that run on SDOS (x86_64 images)
=====================================================

TCC   TinyCC 0.9.28rc, a C99 compiler        /SDOS/PROGRAMS/SDCUTILS/TCC.BIN
NASM  the Netwide Assembler 2.16.03          /SDOS/PROGRAMS/SDCUTILS/NASM.BIN

Both are ring 3 apps; the terminal finds them as TCC and NASM. They are not on
i686 images: the i686 app slot (256 KiB) is smaller than either program.

Paths: relative names ("X.C", "SUB/X.C") start in the current folder (the
terminal's CD, shown in the prompt; it starts in your home, /home/<user>).
"~/X" is always the home folder. The system volume (/) needs root.


Building C programs with TCC
----------------------------
  TCC /SDOS/PROGRAMS/SDCUTILS/TCC/EXAMPLES/HELLO.C      -> HELLO.BIN in the current folder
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


Assembling with NASM
--------------------
  NASM /SDOS/PROGRAMS/SDCUTILS/NASM/EXAMPLES/HELLO.ASM  -> HELLO.BIN in the current folder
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


How the programs run
--------------------
TCC (with its -r) and NASM -f elf64 produce ELF64 relocatable objects. The
x86_64 kernel loads such an object directly: it lays out the sections,
resolves the relocations (PC32, PLT32, 64, 32, 32S, GOTPCREL), finds _start,
and always runs it at ring 3. A crash prints a report with the fault, the
offset inside the program and the registers (see the developer docs,
"Crash reports"); a missing function is reported as "undefined symbol".
