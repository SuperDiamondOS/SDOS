#ifndef SDOS_TCP_WINDOW_H
#define SDOS_TCP_WINDOW_H
#include "types.h"
#define TCP_RECEIVE_FALLBACK 4096U
#define TCP_RECEIVE_WINDOW_MAX (256U * 1024U)
#define TCP_RECEIVE_POOL (1024U * 1024U)
#define TCP_RECEIVE_HEAP_MAX (5U * 1024U * 1024U)
#define TCP_RECEIVE_INITIAL 1024U
#define TCP_RECEIVE_SCALE 3U
#define TCP_RECEIVE_GRANT 8192U
#define TCP_RECEIVE_POLL_GRANT 16384U
static inline u32 tcp_receive_window(usize capacity,usize used) {
    if(!capacity||used>=capacity-1)return 0;
    usize free=capacity-1-used;
    /* Physical per-flow space. The engine separately limits outstanding wire
       credit across all sockets to TCP_RECEIVE_POOL. */
    return (u32)(free>TCP_RECEIVE_WINDOW_MAX?TCP_RECEIVE_WINDOW_MAX:free);
}
static inline int tcp_window_needs_update(u32 previous,u32 available) {
    /* Reopen zero windows immediately; otherwise batch 512-byte increases. */
    return available>previous && (!previous || (unsigned)(available-previous)>=512U);
}
#endif
