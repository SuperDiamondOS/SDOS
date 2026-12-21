#ifndef SDOS_REMOTE_DBG_H
#define SDOS_REMOTE_DBG_H
#include "types.h"
/* Remote debugging over TCP (KERNEL.INI: remote_debug=HOST[:PORT]).
   A kernel thread connects to HOST (default port 7777) once the network
   is up, streams all console text (from boot on) and accepts commands from
   the SDOS_REMOTE_DBG server (tools/sdos_remote_dbg.py). Protocol: see
   remote_dbg.c. */
void remote_dbg_configure(const char* host, usize length);
void remote_dbg_start(void);              /* after the scheduler runs */
void remote_dbg_tap(char c);              /* every console character */
char remote_dbg_take_key(void);           /* injected keystroke, 0 if none */
#endif
