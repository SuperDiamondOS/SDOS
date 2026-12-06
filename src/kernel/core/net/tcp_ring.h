#ifndef SDOS_TCP_RING_H
#define SDOS_TCP_RING_H
#include "types.h"
/* The caller maintains occupancy; all bytes in the ring are binary payload. */
static inline int tcp_ring_write(u8* buffer,usize capacity,usize head,usize used,
                                  const u8* source,usize length) {
    if(!capacity||head>=capacity||used>capacity||length>capacity-used)return -1;
    usize tail=head+used;if(tail>=capacity)tail-=capacity;
    usize first=capacity-tail;if(first>length)first=length;
    for(usize i=0;i<first;i++)buffer[tail+i]=source[i];
    for(usize i=first;i<length;i++)buffer[i-first]=source[i];
    return 0;
}
static inline usize tcp_ring_read(const u8* buffer,usize capacity,usize* head,
                                   usize used,u8* output,usize length) {
    if(!capacity||*head>=capacity||used>capacity)return 0;
    if(length>used)length=used;
    usize first=capacity-*head;if(first>length)first=length;
    for(usize i=0;i<first;i++)output[i]=buffer[*head+i];
    for(usize i=first;i<length;i++)output[i]=buffer[i-first];
    *head+=length;if(*head>=capacity)*head-=capacity;
    return length;
}
#endif
