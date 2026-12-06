#ifndef SDOS_KEYBOARD_H
#define SDOS_KEYBOARD_H
#include "keyboard_event.h"
struct KeyboardParser {
    unsigned char held[SD_KEY_COUNT];
    struct KeyboardEvent queue[128];
    unsigned head, count, lost, extended, pause_bytes, caps;
};
void keyboard_reset(struct KeyboardParser* k);
void keyboard_feed(struct KeyboardParser* k, unsigned char byte);
int keyboard_pop(struct KeyboardParser* k, struct KeyboardEvent* e);
unsigned keyboard_modifiers(const struct KeyboardParser* k);
#endif
