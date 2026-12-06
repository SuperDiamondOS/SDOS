#include "types.h"
#include "bcm2835.h"
static u32 uart;
int input_init(u32 base){if(base!=0x20201000)return -1;uart=base;return 0;}
char input_read_char(void) {
    if(!uart||(bcm_read(uart+0x18)&0x10))return 0;
    u32 data=bcm_read(uart);if(data&0xf00){bcm_write(uart+4,0);return 0;}
    char c=(char)data;return c=='\r'?'\n':c==127?'\b':c;
}
