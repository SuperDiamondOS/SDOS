#ifndef SDOS_MOUSE_CURSOR_H
#define SDOS_MOUSE_CURSOR_H

#define SDOS_MOUSE_CURSOR_WIDTH 8
#define SDOS_MOUSE_CURSOR_HEIGHT 12

/* The compact arrow used by the original working GUI cursor. */
static const u8 sdos_mouse_cursor_bitmap[SDOS_MOUSE_CURSOR_HEIGHT] = {
    0x80, 0xC0, 0xE0, 0xF0, 0xF8, 0xFC,
    0xF0, 0xD8, 0x8C, 0x04, 0x00, 0x00
};

#endif
