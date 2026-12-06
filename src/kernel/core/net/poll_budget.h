#ifndef SDOS_NET_POLL_BUDGET_H
#define SDOS_NET_POLL_BUDGET_H
/* Checked only between complete packets/flows, never inside DMA ownership.
   The clock can be 100 Hz; count limits remain necessary when it is absent. */
#define NET_POLL_SLICE_MS 10U
static int net_poll_slice_expired(u32 started,u32 now) {
    return (u32)(now-started)>=NET_POLL_SLICE_MS;
}
#endif
