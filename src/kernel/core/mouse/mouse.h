#ifndef SDOS_MOUSE_H
#define SDOS_MOUSE_H

#include "user_api.h"

/* mouse_driver_read_input() results. */
#define MOUSE_INPUT_NONE (-1)
#define MOUSE_INPUT_MOUSE 0
#define MOUSE_INPUT_KEYBOARD 1

int mouse_driver_init(void);
int mouse_driver_read_input(u8* out_status, u8* out_data);
int mouse_driver_input_waiting(int poll);
int mouse_driver_get_state(struct MouseState* out_state);
void mouse_driver_set_bounds(int max_x, int max_y);
void mouse_driver_reset_parser(void);

#endif
