/* Hello world in C. Builds with every SDOS C compiler:
     TCC  /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/C/HELLO.C      (TinyCC)
     SDCC /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/C/HELLO.C      (SDC_C_COMPILER)
   Both write HELLO.BIN to the current folder; run it with: HELLO world */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Point { int x, y; };

static void sort(int* values, int count) {
    for (int i = 0; i < count; i++)
        for (int j = i + 1; j < count; j++)
            if (values[j] < values[i]) { int t = values[i]; values[i] = values[j]; values[j] = t; }
}

int main(int argc, char** argv) {
    int values[] = {42, 7, 19, 3, 88};
    struct Point p = {3, 4}, q = p;
    printf("Hello from C on SDOS! argc=%d\n", argc);
    for (int i = 1; i < argc; i++) printf("  argv[%d] = %s\n", i, argv[i]);
    sort(values, 5);
    printf("sorted: %d %d %d %d %d\n", values[0], values[1], values[2], values[3], values[4]);
    printf("point %d,%d  hex %x\n", q.x, q.y, 48879);
    char* text = malloc(32);
    strcpy(text, "heap works");
    puts(text);
    free(text);
    return 0;
}
