/* CRASHBSOD (CRASHBSD.BIN): ring 0 crash-test app built with
   SDOS_I_LOVE_BSODS=1, so a fault halts the machine with the kernel
   exception screen; see ../CRASHAPP.BIN/crashtest.h. */
#define CRASH_RING 0
#define CRASH_BSOD 1
#define CRASH_NAME "CRASHBSOD"
#include "../CRASHAPP.BIN/crashtest.h"
