/* SDCC: SDC_C_COMPILER, the SDOS C compiler (vendor/sdcutils).

   SDCC HELLO.C                HELLO.BIN in the current folder
   SDCC A.C -o ~/A.BIN         choose the output
   SDCC -S A.C                 write the generated assembly (A.ASM)

   This wrapper only passes the command line on: the compiler (and the
   assembler it feeds) is the shared sdcutils code, the same that
   ./sdcutils_build.sh builds for Linux. */
#include "user_api.h"

int sdc_sdos_run(const struct KernelApi* api, int (*tool)(int, char**), char* name);
int sdc_cc_main(int argc, char** argv);

void app_main(const struct KernelApi* api) { (void)sdc_sdos_run(api, sdc_cc_main, "sdcc"); }
