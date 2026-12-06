#ifndef TERMINAL_H
#define TERMINAL_H

#include "types.h"

void terminal_init(void);
void terminal_media_wait(u32 missing_mask);
void terminal_clear(void);
void terminal_set_color(u8 color);
u8 terminal_get_color(void);
void terminal_put_char(char c);
void terminal_print(const char* s);

#endif
