/* MCLAUNCH [arguments]: the Minecraft launcher, a program for PYTHON3. */
#include "user_api.h"

void app_main(const struct KernelApi* api) {
    static char line[1024] = "/SDOS/PROGRAMS/MCLAUNCH/MCLAUNCH.PY ";
    const char* p = api->get_command_line(); usize n = 0;
    while (line[n]) n++;
    while (p && *p && n + 1 < sizeof(line)) line[n++] = *p++;
    line[n] = 0;
    if (p && *p) api->print("MCLAUNCH: the arguments are too long\n");
    else if (api->run_bin_with_args("/SDOS/TERM/TOOLS/PYTHON3.BIN", line) < 0)
        api->print("MCLAUNCH: cannot start PYTHON3 (src_expansions/cpython)\n");
}
