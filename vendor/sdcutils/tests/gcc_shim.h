/* Lets the SDCC test programs build with the host gcc, to produce the
   expected output: SDCC's runtime functions come from glibc here. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define __va(n) (__builtin_trap(), 0L)
