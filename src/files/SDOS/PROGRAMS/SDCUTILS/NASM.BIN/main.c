/* NASM: the Netwide Assembler 2.16.03 on SDOS (x86_64).

   NASM -f elf64 ~/HELLO.ASM -o ~/HELLO.BIN   assemble an SDOS app; run ~/HELLO.BIN
   NASM -f bin boot.asm -o ~/BOOT.IMG         flat binary
   NASM -h                                    all options

   An SDOS app made by NASM is an ELF64 relocatable object with a global
   _start; the kernel links it at load time and runs it at ring 3 with
   struct KernelApi* in rdi. /SDOS/PROGRAMS/SDCUTILS/NASM/INCLUDE/SDOSAPI.INC
   (on the include path) has %define API_<name> offsets for every KernelApi
   function. Relative paths and ~ are the home folder. */
#include "user_api.h"
#include "../TCC.BIN/sdos_libc.h"

int nasm_main(int argc, char** argv);

#define NASMDIR "/SDOS/PROGRAMS/SDCUTILS/NASM"

static int driver(int argc, char** argv) {
    static char* args[160];
    int n = 0;
    args[n++] = argv[0];
    args[n++] = "-I" NASMDIR "/INCLUDE/";
    for (int i = 1; i < argc && n < 158; i++) args[n++] = argv[i];
    args[n] = 0;
    return nasm_main(n, args);
}

void app_main(const struct KernelApi* api) {
    const char* args = api->get_command_line ? api->get_command_line() : "";
    while (*args == ' ') args++;
    if (!*args) {
        api->print("NASM 2.16.03 for SDOS (x86_64).\n"
                   "  NASM -f elf64 ~/HELLO.ASM -o ~/HELLO.BIN    then run ~/HELLO.BIN\n"
                   "  NASM -f bin X.ASM -o ~/X.IMG               flat binary\n"
                   "  NASM -h                                    all options\n"
                   "%include \"SDOSAPI.INC\" gives API_<function> offsets into KernelApi.\n"
                   "Examples: " NASMDIR "/EXAMPLES\n");
        return;
    }
    (void)sdos_run_main(api, driver, "nasm");
}