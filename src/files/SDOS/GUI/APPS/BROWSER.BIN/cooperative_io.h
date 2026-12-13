#ifndef BROWSER_COOPERATIVE_IO_H
#define BROWSER_COOPERATIVE_IO_H
#include "user_api.h"

/* A request-local API copy also covers BearSSL's TCP reads. The service
   callback must not start another network request or destroy the page. */
struct BrowserCooperativeIo {
    struct KernelApi api;
    const struct KernelApi* real;
    void (*service)(const struct KernelApi*);
    u32 last_service;
    int serviced, servicing, cancelled;
};
/* BROWSVC.LIB maps this name onto BROWSER.BIN's variable instead. */
#ifndef BROWSER_COOPERATIVE_IO_EXTERNAL
static struct BrowserCooperativeIo* browser_active_io;
#endif

static void browser_cooperative_service(struct BrowserCooperativeIo* io) {
    if(!io || !io->service || io->servicing)return;
    u32 now=io->real->uptime_ms?io->real->uptime_ms():0;
    if(io->real->uptime_ms && io->serviced && (u32)(now-io->last_service)<8U)return;
    io->serviced=1;io->last_service=now;io->servicing=1;
    io->service(io->real);
    /* A slow paint must not make the next buffered packet repaint again. */
    if(io->real->uptime_ms)io->last_service=io->real->uptime_ms();
    io->servicing=0;
}
static void browser_cooperative_yield(void) {
    browser_cooperative_service(browser_active_io);
}

static int browser_cooperative_recv(void* data,usize size,usize* got,u32 timeout) {
    struct BrowserCooperativeIo* io=browser_active_io;
    if(!io || !io->real->net_tcp_recv || !got) return -1;
    if(!timeout) timeout=1;
    if(timeout>60000U) timeout=60000U;
    while(timeout) {
        u32 slice=timeout>8U?8U:timeout;
        browser_cooperative_service(io);
        if(io->cancelled){*got=0;return -2;}
        int rc=io->real->net_tcp_recv(data,size,got,slice);
        if(rc!=-1) return rc;
        timeout-=slice;
    }
    return -1;
}
#endif
