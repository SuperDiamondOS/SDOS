#ifndef SDOS_PTY_H
#define SDOS_PTY_H
#include "types.h"
/* Kernel module PTY. Until it is loaded these return the values in brackets,
   which mean "this task uses the computer's own console". */
int pty_control(u32 operation,void* request,usize size);
int pty_active(void);                    /* the task runs in a console [0] */
int pty_print(const char* text);         /* 1: written to the console [0] */
int pty_put_char(char c);
int pty_clear(void);
int pty_set_color(u8 color);
int pty_get_color(void);                 /* [-1] */
int pty_read_key(void);                  /* key, 0 none [-1: no console] */
void pty_inherit(int child,int parent);
void pty_release_owner(int task);        /* the task ended */
int pty_same_console(int a,int b);       /* [1] */
#endif
