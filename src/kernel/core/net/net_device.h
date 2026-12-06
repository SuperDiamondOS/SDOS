#ifndef SDOS_NET_DEVICE_H
#define SDOS_NET_DEVICE_H
#include "net.h"
int ethernet_init(u8 mac[6]);
int ethernet_send(const u8* data,usize size);
int ethernet_receive(u8* data,usize capacity);
int ethernet_link(void);
void ethernet_debug(struct NetDebugInfo* out);
#ifdef SDOS_ETHERNET_RAW_FILTER
int ethernet_set_raw_mode(int enabled);
#endif
#endif
