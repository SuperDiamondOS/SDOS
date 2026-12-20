/* A crashing app: shows the kernel's crash report. Builds with TCC and SDCC:
     TCC /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/C/CRASH.C    or    SDCC ...same path...
     CRASH */
#include <stdio.h>

int main(void) {
    int* volatile nowhere = 0;
    printf("about to write through a null pointer\n");
    *nowhere = 1;
    return 0;
}
