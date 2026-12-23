#ifndef SDOS_REMOTE_DBG_H
#define SDOS_REMOTE_DBG_H
#include "types.h"
#define RDBG_RING_SIZE (128U*1024U)
/* Shared by the kernel (console side) and the RDBG module (network side). */
struct RemoteDbg {
    char ring[RDBG_RING_SIZE];
    volatile u32 ring_head;               /* total characters ever written */
    char keys[1024];
    volatile u32 key_head,key_tail;
    char host[128];                       /* empty: disabled */
    u16 port;
    unsigned char scans[256];             /* raw set-1 key bytes */
    volatile u32 scan_head,scan_tail;
    struct RemoteMouse {int absolute,x,y;unsigned char buttons;} mouse[64];
    volatile u32 mouse_head,mouse_tail;
};
void remote_dbg_session(void* state);     /* thread entry, struct RemoteDbg* */
/* Remote debugging over TCP (KERNEL.INI: remote_debug=HOST[:PORT]).
   A kernel thread connects to HOST (default port 7777) once the network
   is up, streams all console text (from boot on) and accepts commands from
   the SDOS_REMOTE_DBG server (tools/sdos_remote_dbg.py). Protocol: see
   remote_dbg_session.c. */
void remote_dbg_configure(const char* host, usize length);
void remote_dbg_start(void);              /* after the scheduler runs */
void remote_dbg_tap(char c);              /* every console character */
char remote_dbg_take_key(void);           /* injected keystroke, 0 if none */
int remote_dbg_take_scan(void);           /* injected set-1 byte, -1 if none */
int remote_dbg_take_mouse(struct RemoteMouse* out); /* 1: out is the next one */
#endif
