#include <stdio.h>
#include "abi.h"
void out(const char* name, u64 value) { printf("%s %016llx\n", name, value); }
int main(void) { run(); return 0; }
