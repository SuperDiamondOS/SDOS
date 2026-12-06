#include "virtio_mmio.h"
#include "net_dispatch.h"
#include "net_device.h"
#define FRAME_BYTES 2048
/* VERSION_1 uses the 12-byte header even without mergeable receive buffers. */
struct Packet {u8 header[12],frame[FRAME_BYTES];};
static struct VirtQueue rx,tx;
static struct Packet receive[VQ_SIZE],transmit;
static u32 mmio,errors;
static int ready,tx_pending;
int net_device_bind(u32 base) {mmio=base;return 0;}
int ethernet_init(u8 mac[6]) {
    ready=0;tx_pending=0;
    volatile u32* r=(volatile u32*)(usize)mmio;
    if(!mmio||r[0]!=0x74726976||r[1]!=2||r[2]!=1||virt_reset(r))return 0;
    r[0x70/4]=1;r[0x70/4]=3;
    r[0x14/4]=0;if(!(r[0x10/4]&(1U<<5)))return 0;
    r[0x14/4]=1;if(!(r[0x10/4]&1))return 0;
    r[0x24/4]=0;r[0x20/4]=1U<<5;
    r[0x24/4]=1;r[0x20/4]=1;
    r[0x70/4]=11;virt_barrier();if(!(r[0x70/4]&8))return 0;
    volatile u8* config=(volatile u8*)(usize)(mmio+0x100);
    for(int i=0;i<6;i++)mac[i]=config[i];
    if(virt_queue(&rx,mmio,0)||virt_queue(&tx,mmio,1))return 0;
    for(u16 i=0;i<VQ_SIZE;i++){virt_desc(&rx,i,&receive[i],sizeof(receive[i]),2,0);virt_offer(&rx,i);}
    r[0x70/4]=15;virt_barrier();virt_notify(&rx);ready=1;return 1;
}
int ethernet_send(const u8* data,usize size) {
    if(!ready||!data||size>FRAME_BYTES)return 0;
    if(tx_pending) {
        u32 id,length;int rc=virt_pop(&tx,&id,&length);
        if(rc<=0){if(rc<0){ready=0;errors++;}return 0;}
        tx_pending=0;
    }
    for(int i=0;i<12;i++)transmit.header[i]=0;
    for(usize i=0;i<size;i++)transmit.frame[i]=data[i];
    virt_desc(&tx,0,&transmit,size+12,0,0);virt_offer(&tx,0);virt_notify(&tx);
    tx_pending=1;return 1;
}
int ethernet_receive(u8* data,usize capacity) {
    u32 id,length;
    if(!ready)return 0;
    int result=virt_pop(&rx,&id,&length);
    if(result<=0){if(result<0){ready=0;errors++;}return 0;}
    int size=0;
    if(length>=12+14&&length<=sizeof(receive[0])&&length-12<=capacity) {
        size=(int)length-12;
        for(int i=0;i<size;i++)data[i]=receive[id].frame[i];
    } else errors++;
    virt_offer(&rx,(u16)id);virt_notify(&rx);return size;
}
int ethernet_link(void) {return ready;}
void ethernet_debug(struct NetDebugInfo* out) {
    const char name[]="VIRTIO-NET";
    for(usize i=0;i<sizeof(name);i++)out->driver[i]=name[i];
    out->rx_errors=errors;out->mmio_base=mmio;
}
#define SDOS_EXTERNAL_NIC 1
#include "../../../../../kernel/core/net/net.c"
const struct NetDriverApi* net_driver(void) {
    static const struct NetDriverApi api={net_init,net_poll,net_is_ready,net_get_mac,
        net_get_rx_count,net_get_tx_count,net_send_test_frame,net_resolve_host,
        net_ping_host,net_get_debug,net_http_get,net_tcp_connect,net_tcp_send,net_tcp_recv,net_tcp_close};
    return &api;
}
const struct NetUdpDriverApi* net_udp_driver(void) {
    static const struct NetUdpDriverApi api={1,sizeof(api),net_udp_open,net_udp_send,net_udp_recv,net_udp_close};
    return &api;
}
