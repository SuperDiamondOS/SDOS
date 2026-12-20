/* Calling the KernelApi from C. Builds with TCC and SDCC:
     TCC /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/C/API.C    or    SDCC ...same path...
     API
   sdos_api is the running program's struct KernelApi* (TCC: <sdos.h>;
   SDCC has it built in, also as "api"). Every SDOS service is a function in
   it: see user_api.h. */
#include <stdio.h>
#include <sdos.h>

int main(void) {
    sdos_api->print("KernelApi from a C app\n");
    unsigned int ms = sdos_api->uptime_ms();
    printf("uptime: %u.%03u s\n", ms / 1000, ms % 1000);
    printf("process id: %d\n", sdos_api->proc_getpid());
    sdos_api->print(sdos_api->fs_is_file("/SDOS/KERNEXT.BIN") ? "kernel file found\n" : "kernel file missing\n");
    return 0;
}
