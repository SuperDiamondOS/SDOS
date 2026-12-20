/* SDCASM: SDC_ASM_COMPILER, the SDOS x86_64 assembler (vendor/sdcutils).

   SDCASM HELLO.ASM            HELLO.BIN in the current folder
   SDCASM A.ASM -o ~/A.BIN     choose the output

   This wrapper only passes the command line on: the assembler itself is the
   shared sdcutils code, the same that ./sdcutils_build.sh builds for Linux. */
#include "user_api.h"

int sdc_sdos_run(const struct KernelApi* api, int (*tool)(int, char**), char* name);
int sdc_asm_main(int argc, char** argv);

void app_main(const struct KernelApi* api) { (void)sdc_sdos_run(api, sdc_asm_main, "sdcasm"); }
