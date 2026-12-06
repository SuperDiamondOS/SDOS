#include "ezboot.h"

void ez_services(const struct KernelApi* a) {
    if (!a->user_control ||
        ez_launch(a, 0, "/SDOS/EZBOOT/SVCMNGR.BIN", "--boot") <= 0)
        a->print("EZBOOT: service manager could not start.\n");
}
