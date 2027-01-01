#include "net.h"
#include "../net_dispatch/net_route.h"
#include "../net_dispatch/net_port_driver.h"
#include "tcp_window.h"
#include "tcp_ring.h"
#ifdef SDOS_ARM32
#include "virtio_mmio.h"
static void drv_delay_us(u32 us) {
    while(us) {
        u32 part=us>10000?10000:us,start=virt_ticks();
        u32 ticks=(virt_frequency()/1000000U)*part;
        while((u32)(virt_ticks()-start)<ticks)__asm__ volatile("yield");
        us-=part;
    }
}
#else
#include "driver_pci.h"
#endif
#ifdef SDOS_EXTERNAL_NIC
#include "net_device.h"
static int net_dhcp(void);
static void dhcp_service(void);
static void dhcp_begin(void);
static void process_dhcp(const u8* ipv4,usize size);
static int dhcp_state,dhcp_failed;
static int dhcp_active,dhcp_last_state;
static u32 dhcp_last,dhcp_started,dhcp_attempts;
#endif
static int net_ensure_ipv4(void);
/* IPv6 (net6.h): its addresses look like 240.x.x.x here. */
#define SDOS_IPV6 1
static int ip6_is(const u8 address[4]);
static u16 ip6_checksum(const u8 from[4],const u8 to[4],u8 proto,const u8* data,usize size);
static int ip6_resolve(const u8 to[4],u8 mac[6],u32 timeout);
static int ip6_send(const u8 to[4],u8 proto,const u8* data,usize size,u8 hops);
static int ip6_usable(void);
static int net_without_ipv4(void);

#define RTL8139_VENDOR_ID 0x10ECU
#define RTL8139_DEVICE_ID 0x8139U

#define PCI_CONFIG_ADDRESS 0xCF8
#define PCI_CONFIG_DATA 0xCFC

#define REG_IDR0 0x00
#define REG_MAR0 0x08
#define REG_TSD0 0x10
#define REG_TSAD0 0x20
#define REG_RBSTART 0x30
#define REG_CR 0x37
#define REG_CAPR 0x38
#define REG_IMR 0x3C
#define REG_ISR 0x3E
#define REG_TCR 0x40
#define REG_RCR 0x44
#define REG_CFG9346 0x50
#define REG_CONFIG1 0x52

#define CR_RE 0x08
#define CR_TE 0x04
#define CR_RESET 0x10
#define CR_BUFE 0x01

#define ISR_ROK 0x0001U
#define ISR_RER 0x0002U
#define ISR_RXOVW 0x0010U

#define RCR_AAP 0x00000001U
#define RCR_APM 0x00000002U
#define RCR_AM 0x00000004U
#define RCR_AB 0x00000008U
#define RCR_RBLEN_32K 0x00001000U

#define RX_BUFFER_SIZE 32768U
#define RX_BUFFER_TOTAL (RX_BUFFER_SIZE + 16U)
#define RX_FRAME_MAX 1536U
#define TX_BUFFER_SIZE 2048U

#define ETH_TYPE_ARP 0x0806U
#define ETH_TYPE_IPV4 0x0800U
#define ARP_OP_REQUEST 1U
#define ARP_OP_REPLY 2U
#define IP_PROTO_ICMP 1U
#define IP_PROTO_TCP 6U
#define IP_PROTO_UDP 17U
#define ICMP_ECHO_REQUEST 8U
#define ICMP_ECHO_REPLY 0U
#define TCP_FLAG_FIN 0x01U
#define TCP_FLAG_SYN 0x02U
#define TCP_FLAG_RST 0x04U
#define TCP_FLAG_PSH 0x08U
#define TCP_FLAG_ACK 0x10U

#define POLL_SPINS_PER_MS 4U
#define DNS_TIMEOUT_MS 5000U
#define HTTP_TIMEOUT_MS 8000U

struct NetState {
    int ready;
    u16 io_base;
    u8 mac[6];
    u8 ip[4];
    u8 subnet[4];
    u8 gateway[4];
    u8 dns[4];
    u32 rx_packets;
    u32 tx_packets;
    u32 rx_offset;
    u32 tx_slot;
    u16 ping_seq;
    int ping_waiting;
    int ping_done;
    int ping_ok;
    u16 ping_id;
    u16 ping_expect_seq;
    u8 ping_expect_ip[4];
    u8 ping_reply_ttl;
    int arp_valid;
    u8 arp_ip[4];
    u8 arp_mac[6];
    u16 last_isr;
    u16 last_rx_status;
    u16 last_rx_length;
    u32 rx_errors;
    u32 rx_overflows;

};

static struct NetState g_net;
static int net_in_poll;
static unsigned port_mode = NET_PORT_WAN;
static int port_host_mode(void) { return port_mode==NET_PORT_WAN||port_mode==NET_PORT_BRIDGE; }
static NetRawReceive port_receive;
static void* port_context;
static NetRouteReceive route_receive;
static void* route_context;
static int route_in_callback;
static int route_arp_pending;
static u32 route_arp_last;
static u32 tcp_now(void);
static struct {int valid;u8 ip[4],mac[6];u32 learned;} arp_cache[8];
static u32 arp_learned;
/* Replies are learned only for addresses we asked about, once per request. */
static struct {int valid;u8 ip[4];u32 sent;} arp_pending[8];
#define ARP_PENDING_MS 5000U
static u8 g_rx_buffer[RX_BUFFER_TOTAL];
static u8 g_rx_frame[RX_FRAME_MAX];
static u8 g_tx_buffers[4][TX_BUFFER_SIZE];


#ifndef SDOS_EXTERNAL_NIC
#ifdef SDOS_RTL8139_TEST
static void outb(u16 port, u8 value);
static void outw(u16 port, u16 value);
static void outl(u16 port, u32 value);
static u8 inb(u16 port);
static u16 inw(u16 port);
static u32 inl(u16 port);
#else
static inline void outb(u16 port, u8 value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline void outw(u16 port, u16 value) {
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline void outl(u16 port, u32 value) {
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(port));
}

static inline u8 inb(u16 port) {
    u8 value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline u16 inw(u16 port) {
    u16 value;
    __asm__ volatile ("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline u32 inl(u16 port) {
    u32 value;
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}
#endif
#endif
static void memory_copy(void* dst_ptr, const void* src_ptr, usize size) {
    u8* dst = (u8*)dst_ptr;
    const u8* src = (const u8*)src_ptr;
    usize i;
    for (i = 0; i < size; i++) {
        dst[i] = src[i];
    }
}

static void memory_move(void* dst_ptr, const void* src_ptr, usize size) {
    u8* dst = (u8*)dst_ptr;
    const u8* src = (const u8*)src_ptr;
    usize i;

    if (dst == src || size == 0U) {
        return;
    }
    if (dst < src) {
        for (i = 0; i < size; i++) {
            dst[i] = src[i];
        }
    } else {
        for (i = size; i > 0U; i--) {
            dst[i - 1U] = src[i - 1U];
        }
    }
}

static void memory_set(void* dst_ptr, u8 value, usize size) {
    u8* dst = (u8*)dst_ptr;
    usize i;
    for (i = 0; i < size; i++) {
        dst[i] = value;
    }
}

#ifndef SDOS_EXTERNAL_NIC
static void rx_ring_copy(u32 ring_offset, void* dst_ptr, usize size) {
    u8* dst = (u8*)dst_ptr;
    u32 offset = ring_offset % RX_BUFFER_SIZE;

    while (size > 0U) {
        usize contiguous = RX_BUFFER_SIZE - offset;
        if (contiguous > size) {
            contiguous = size;
        }
        memory_copy(dst, g_rx_buffer + offset, contiguous);
        dst += contiguous;
        size -= contiguous;
        offset = 0;
    }
}

/* IPv6 asks for neighbours and routers by multicast. */
static void accept_multicast(u16 io_base) {
    outl((u16)(io_base + REG_MAR0), 0xFFFFFFFFU);
    outl((u16)(io_base + REG_MAR0 + 4U), 0xFFFFFFFFU);
}

static void recover_rx_ring(void) {
    u16 io_base = g_net.io_base;
    u8 config1 = inb((u16)(io_base + REG_CONFIG1));
    u32 tx_config = inl((u16)(io_base + REG_TCR));
    u32 wait = 0;

    /* CR_RESET resets both engines, including the hardware TX descriptor index. */
    g_net.ready = 0;
    outw((u16)(io_base + REG_IMR), 0);
    outb((u16)(io_base + REG_CR), CR_RESET);
    while (wait < 100000U && (inb((u16)(io_base + REG_CR)) & CR_RESET) != 0U) {
        wait++;
    }
    if (wait == 100000U) {
        outw((u16)(io_base + REG_IMR), 0);
        outb((u16)(io_base + REG_CR), 0);
        return;
    }
    outb((u16)(io_base + REG_CFG9346), 0xC0U);
    outb((u16)(io_base + REG_CONFIG1), config1);
    outb((u16)(io_base + REG_CFG9346), 0);
    g_net.rx_offset = 0;
    g_net.tx_slot = 0;
    outl((u16)(io_base + REG_RBSTART), (u32)(usize)g_rx_buffer);
    for (u16 i = 0; i < 4U; i++) {
        outl((u16)(io_base + REG_TSAD0 + i * 4U), (u32)(usize)g_tx_buffers[i]);
    }
    outb((u16)(io_base + REG_CR), CR_RE | CR_TE);
    /* TCR writes require TX enabled. Restore the working configuration. */
    outl((u16)(io_base + REG_TCR), tx_config);
    accept_multicast(io_base);
    /* Keep WRAP/RxNoWrap clear. rx_ring_copy() expects packets crossing the
       32 KiB boundary to continue at offset zero, not past the allocation. */
    outl((u16)(io_base + REG_RCR),
         RCR_APM | RCR_AM | RCR_AB | RCR_RBLEN_32K |
         (port_mode == NET_PORT_LAN || port_mode == NET_PORT_BRIDGE ? RCR_AAP : 0U));
    outw((u16)(io_base + REG_CAPR), 0xFFF0U);
    outw((u16)(io_base + REG_ISR), 0xFFFFU);
    outw((u16)(io_base + REG_IMR), 0x0005U);
    g_net.ready = 1;
}

#endif
static int strings_equal(const char* a, const char* b) {
    usize i = 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i]) {
            return 0;
        }
        i++;
    }
    return a[i] == 0 && b[i] == 0;
}

static int bytes_equal(const u8* a, const u8* b, usize n) {
    usize i;
    for (i = 0; i < n; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
    }
    return 1;
}

static u16 read_be16(const u8* p) {
    return (u16)(((u16)p[0] << 8) | p[1]);
}

static u32 read_be32(const u8* p) {
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}

static void write_be16(u8* p, u16 value) {
    p[0] = (u8)((value >> 8) & 0xFFU);
    p[1] = (u8)(value & 0xFFU);
}

static void write_be32(u8* p, u32 value) {
    p[0] = (u8)((value >> 24) & 0xFFU);
    p[1] = (u8)((value >> 16) & 0xFFU);
    p[2] = (u8)((value >> 8) & 0xFFU);
    p[3] = (u8)(value & 0xFFU);
}

static u16 checksum16(const u8* data, usize len) {
    u32 sum = 0;
    usize i;

    for (i = 0; i + 1 < len; i += 2) {
        sum += ((u32)data[i] << 8) | data[i + 1];
    }
    if (len & 1U) {
        sum += ((u32)data[len - 1] << 8);
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return (u16)(~sum);
}

static u16 udp_checksum_ipv4(const u8 src_ip[4], const u8 dst_ip[4], const u8* udp, usize udp_len) {
    u32 sum = 0;
    usize i;

    if (ip6_is(dst_ip) || ip6_is(src_ip)) return ip6_checksum(src_ip, dst_ip, IP_PROTO_UDP, udp, udp_len);
    sum += ((u32)src_ip[0] << 8) | src_ip[1];
    sum += ((u32)src_ip[2] << 8) | src_ip[3];
    sum += ((u32)dst_ip[0] << 8) | dst_ip[1];
    sum += ((u32)dst_ip[2] << 8) | dst_ip[3];
    sum += (u32)IP_PROTO_UDP;
    sum += (u32)udp_len;

    for (i = 0; i + 1 < udp_len; i += 2) {
        sum += ((u32)udp[i] << 8) | udp[i + 1];
    }
    if (udp_len & 1U) {
        sum += ((u32)udp[udp_len - 1] << 8);
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return (u16)(~sum);
}

static u16 tcp_checksum_ipv4(const u8 src_ip[4], const u8 dst_ip[4], const u8* tcp, usize tcp_len) {
    u32 sum = 0;
    usize i;

    if (ip6_is(dst_ip) || ip6_is(src_ip)) return ip6_checksum(src_ip, dst_ip, IP_PROTO_TCP, tcp, tcp_len);
    sum += ((u32)src_ip[0] << 8) | src_ip[1];
    sum += ((u32)src_ip[2] << 8) | src_ip[3];
    sum += ((u32)dst_ip[0] << 8) | dst_ip[1];
    sum += ((u32)dst_ip[2] << 8) | dst_ip[3];
    sum += (u32)IP_PROTO_TCP;
    sum += (u32)tcp_len;

    for (i = 0; i + 1 < tcp_len; i += 2) {
        sum += ((u32)tcp[i] << 8) | tcp[i + 1];
    }
    if (tcp_len & 1U) {
        sum += ((u32)tcp[tcp_len - 1] << 8);
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return (u16)(~sum);
}

#ifndef SDOS_EXTERNAL_NIC
static u32 pci_config_read_dword(u8 bus, u8 slot, u8 func, u8 offset) {
    u32 address = 0x80000000U |
                  ((u32)bus << 16) |
                  ((u32)slot << 11) |
                  ((u32)func << 8) |
                  (offset & 0xFCU);
    outl(PCI_CONFIG_ADDRESS, address);
    return inl(PCI_CONFIG_DATA);
}

static void pci_config_write_dword(u8 bus, u8 slot, u8 func, u8 offset, u32 value) {
    u32 address = 0x80000000U |
                  ((u32)bus << 16) |
                  ((u32)slot << 11) |
                  ((u32)func << 8) |
                  (offset & 0xFCU);
    outl(PCI_CONFIG_ADDRESS, address);
    outl(PCI_CONFIG_DATA, value);
}

static int pci_find_rtl8139(u8* out_bus, u8* out_slot, u8* out_func) {
    u16 bus;
    u8 slot;
    for (bus = 0; bus < 256; bus++) {
        for (slot = 0; slot < 32; slot++) {
            u32 id = pci_config_read_dword((u8)bus, slot, 0, 0x00);
            u16 vendor = (u16)(id & 0xFFFFU);
            u16 device = (u16)((id >> 16) & 0xFFFFU);
            if (vendor == RTL8139_VENDOR_ID && device == RTL8139_DEVICE_ID) {
                *out_bus = (u8)bus;
                *out_slot = slot;
                *out_func = 0;
                return 1;
            }
        }
    }
    return 0;
}

#endif
static int send_raw_frame(const u8* frame, usize len) {
    u8 padded[60];
    if (!g_net.ready || !frame || len < 14 || len > 1514) return 0;
    if (len < sizeof(padded)) {
        memory_set(padded, 0, sizeof(padded));
        memory_copy(padded, frame, len); frame = padded; len = sizeof(padded);
    }
#ifdef SDOS_EXTERNAL_NIC
    if (!ethernet_send(frame,len)) return 0;
#else
    u32 slot = g_net.tx_slot & 3U;
    if (!(inl((u16)(g_net.io_base + REG_TSD0 + (u16)(slot * 4U))) & (1U << 13))) return 0;
    g_net.tx_slot++;
    memory_copy(g_tx_buffers[slot], frame, len);
    __asm__ volatile("":::"memory");
    outl((u16)(g_net.io_base + REG_TSD0 + (u16)(slot * 4U)), (u32)len);
#endif
    g_net.tx_packets++;
    return 1;
}

static int send_ethernet_frame(const u8 dst_mac[6], u16 eth_type, const u8* payload, usize payload_len) {
    u8 frame[TX_BUFFER_SIZE];
    usize i;
    usize len = 14U + payload_len;

    if (!g_net.ready || !port_host_mode() || len > TX_BUFFER_SIZE) {
        return 0;
    }

    for (i = 0; i < 6; i++) {
        frame[i] = dst_mac[i];
        frame[6 + i] = g_net.mac[i];
    }
    write_be16(frame + 12, eth_type);
    memory_copy(frame + 14, payload, payload_len);

    if (len < 60U) {
        memory_set(frame + len, 0, 60U - len);
        len = 60U;
    }

    return send_raw_frame(frame, len);
}

static int same_subnet(const u8 a[4], const u8 b[4], const u8 mask[4]) {
    return ((a[0] & mask[0]) == (b[0] & mask[0])) &&
           ((a[1] & mask[1]) == (b[1] & mask[1])) &&
           ((a[2] & mask[2]) == (b[2] & mask[2])) &&
           ((a[3] & mask[3]) == (b[3] & mask[3]));
}

static void arp_send_request(const u8 target_ip[4]) {
    u8 pkt[28];
    u8 bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    usize i;

    write_be16(pkt + 0, 1);
    write_be16(pkt + 2, ETH_TYPE_IPV4);
    pkt[4] = 6;
    pkt[5] = 4;
    write_be16(pkt + 6, ARP_OP_REQUEST);
    for (i = 0; i < 6; i++) {
        pkt[8 + i] = g_net.mac[i];
        pkt[18 + i] = 0;
    }
    for (i = 0; i < 4; i++) {
        pkt[14 + i] = g_net.ip[i];
        pkt[24 + i] = target_ip[i];
    }
    unsigned slot=0;u32 now=tcp_now();
    for(unsigned n=0;n<8;n++) {
        if(!arp_pending[n].valid||bytes_equal(arp_pending[n].ip,target_ip,4)){slot=n;break;}
        if((u32)(now-arp_pending[n].sent)>(u32)(now-arp_pending[slot].sent))slot=n;
    }
    arp_pending[slot].valid=1;arp_pending[slot].sent=now;memory_copy(arp_pending[slot].ip,target_ip,4);
    send_ethernet_frame(bcast, ETH_TYPE_ARP, pkt, sizeof(pkt));
}

static void arp_send_reply(const u8 dst_mac[6], const u8 dst_ip[4]) {
    u8 pkt[28];
    usize i;

    write_be16(pkt + 0, 1);
    write_be16(pkt + 2, ETH_TYPE_IPV4);
    pkt[4] = 6;
    pkt[5] = 4;
    write_be16(pkt + 6, ARP_OP_REPLY);
    for (i = 0; i < 6; i++) {
        pkt[8 + i] = g_net.mac[i];
        pkt[18 + i] = dst_mac[i];
    }
    for (i = 0; i < 4; i++) {
        pkt[14 + i] = g_net.ip[i];
        pkt[24 + i] = dst_ip[i];
    }
    send_ethernet_frame(dst_mac, ETH_TYPE_ARP, pkt, sizeof(pkt));
}

static int resolve_arp(const u8 dst_ip[4], u8 out_mac[6], u32 timeout_ms) {
    u8 query_ip[4];
    u32 i;

    if (ip6_is(dst_ip)) return ip6_resolve(dst_ip, out_mac, timeout_ms);
    if (!same_subnet(g_net.ip, dst_ip, g_net.subnet)) {
        query_ip[0] = g_net.gateway[0];
        query_ip[1] = g_net.gateway[1];
        query_ip[2] = g_net.gateway[2];
        query_ip[3] = g_net.gateway[3];
    } else {
        query_ip[0] = dst_ip[0];
        query_ip[1] = dst_ip[1];
        query_ip[2] = dst_ip[2];
        query_ip[3] = dst_ip[3];
    }

    if (g_net.arp_valid && (u32)(tcp_now()-arp_learned)<60000U && bytes_equal(g_net.arp_ip, query_ip, 4)) {
        memory_copy(out_mac, g_net.arp_mac, 6);
        return 1;
    }
    for(unsigned n=0;n<8;n++)if(arp_cache[n].valid&&
        (u32)(tcp_now()-arp_cache[n].learned)<60000U&&bytes_equal(arp_cache[n].ip,query_ip,4)){
        memory_copy(out_mac,arp_cache[n].mac,6);return 1;
    }
    /* Do not invalidate another neighbour while an asynchronous route waits. */
    arp_send_request(query_ip);
    for (i = 0; i < timeout_ms; i++) {
        net_poll();
        if (g_net.arp_valid && (u32)(tcp_now()-arp_learned)<60000U && bytes_equal(g_net.arp_ip, query_ip, 4)) {
            memory_copy(out_mac, g_net.arp_mac, 6);
            return 1;
        }
        drv_delay_us(1000);
        if ((i % 1000U) == 999U) {
            arp_send_request(query_ip);
        }
    }
    return 0;
}

static int send_ipv4_packet(const u8 dst_ip[4], u8 proto, const u8* l4, usize l4_len, u8 ttl) {
    u8 pkt[1500];
    u8 dst_mac[6];
    usize total_len = 20U + l4_len;
    static u16 ip_ident = 0x0100;

    if (ip6_is(dst_ip)) return ip6_send(dst_ip, proto, l4, l4_len, ttl);
    if (total_len > sizeof(pkt)) {
        return 0;
    }
    if (!resolve_arp(dst_ip, dst_mac, net_in_poll?0U:3000U)) {
        return 0;
    }

    pkt[0] = 0x45;
    pkt[1] = 0;
    write_be16(pkt + 2, (u16)total_len);
    write_be16(pkt + 4, ip_ident++);
    write_be16(pkt + 6, 0);
    pkt[8] = ttl;
    pkt[9] = proto;
    write_be16(pkt + 10, 0);
    pkt[12] = g_net.ip[0];
    pkt[13] = g_net.ip[1];
    pkt[14] = g_net.ip[2];
    pkt[15] = g_net.ip[3];
    pkt[16] = dst_ip[0];
    pkt[17] = dst_ip[1];
    pkt[18] = dst_ip[2];
    pkt[19] = dst_ip[3];
    write_be16(pkt + 10, checksum16(pkt, 20));
    memory_copy(pkt + 20, l4, l4_len);

    return send_ethernet_frame(dst_mac, ETH_TYPE_IPV4, pkt, total_len);
}

static int parse_ipv4_string(const char* text, u8 out_ip[4]) {
    int part = 0;
    int value = 0;
    int has_digit = 0;
    char c;

    while ((c = *text++) != 0) {
        if (c >= '0' && c <= '9') {
            has_digit = 1;
            value = value * 10 + (c - '0');
            if (value > 255) {
                return 0;
            }
        } else if (c == '.') {
            if (!has_digit || part >= 3) {
                return 0;
            }
            out_ip[part++] = (u8)value;
            value = 0;
            has_digit = 0;
        } else {
            return 0;
        }
    }

    if (!has_digit || part != 3) {
        return 0;
    }
    out_ip[3] = (u8)value;
    return 1;
}

static void process_arp(const u8* eth, const u8* arp, usize arp_len) {
    u16 op;

    if (arp_len < 28U) {
        return;
    }
    if (read_be16(arp + 0) != 1 || read_be16(arp + 2) != ETH_TYPE_IPV4 || arp[4] != 6 || arp[5] != 4) {
        return;
    }

    op = read_be16(arp + 6);
    if (op == ARP_OP_REPLY) {
        if(!bytes_equal(arp+24,g_net.ip,4)||!bytes_equal(eth+6,arp+8,6))return;
        /* Unsolicited or duplicate replies cannot redirect a neighbour (or the
           gateway): the first reply consumes the outstanding request. */
        unsigned slot=0;u32 now=tcp_now();
        for(slot=0;slot<8;slot++)if(arp_pending[slot].valid&&bytes_equal(arp_pending[slot].ip,arp+14,4))break;
        if(slot==8)return;
        arp_pending[slot].valid=0;
        if((u32)(now-arp_pending[slot].sent)>=ARP_PENDING_MS)return;
        memory_copy(g_net.arp_mac, arp + 8, 6);
        memory_copy(g_net.arp_ip, arp + 14, 4);
        g_net.arp_valid = 1;
        slot=0;arp_learned=now;
        for(unsigned n=0;n<8;n++) {
            if(!arp_cache[n].valid||bytes_equal(arp_cache[n].ip,arp+14,4)){slot=n;break;}
            if((u32)(now-arp_cache[n].learned)>(u32)(now-arp_cache[slot].learned))slot=n;
        }
        arp_cache[slot].valid=1;arp_cache[slot].learned=now;
        memory_copy(arp_cache[slot].ip,arp+14,4);memory_copy(arp_cache[slot].mac,arp+8,6);
    } else if (op == ARP_OP_REQUEST) {
        if (bytes_equal(arp + 24, g_net.ip, 4)) {
            arp_send_reply(eth + 6, arp + 14);
        }
    }
}

static void process_icmp(const u8* ipv4, usize ip_len, const u8 src_ip[4], const u8 dst_ip[4], u8 ttl) {
    u8 ihl = (u8)((ipv4[0] & 0x0FU) * 4U);
    const u8* icmp;
    usize icmp_len;

    if (ip_len < ihl + 8U || ihl < 20U) {
        return;
    }
    icmp = ipv4 + ihl;
    icmp_len = ip_len - ihl;

    if (icmp[0] == ICMP_ECHO_REQUEST && bytes_equal(dst_ip, g_net.ip, 4)) {
        u8 reply[1500];
        if (icmp_len > sizeof(reply)) {
            return;
        }
        memory_copy(reply, icmp, icmp_len);
        reply[0] = ICMP_ECHO_REPLY;
        reply[2] = 0;
        reply[3] = 0;
        write_be16(reply + 2, checksum16(reply, icmp_len));
        (void)send_ipv4_packet(src_ip, IP_PROTO_ICMP, reply, icmp_len, 64);
        return;
    }

    if (icmp[0] == ICMP_ECHO_REPLY && g_net.ping_waiting) {
        u16 ident = read_be16(icmp + 4);
        u16 seq = read_be16(icmp + 6);
        if (ident == g_net.ping_id &&
            seq == g_net.ping_expect_seq &&
            bytes_equal(src_ip, g_net.ping_expect_ip, 4)) {
            g_net.ping_done = 1;
            g_net.ping_ok = 1;
            g_net.ping_reply_ttl = ttl;
        }
    }
}

static usize string_length(const char* s);
#include "net_random.h"
static int parse_address(const char* text,u8 out[4]);
static void ip6_handle(const u8 address[16],u8 handle[4]);
static int ip6_describe(const u8 address[4],char* out,usize size);
static int ip6_dns_handle(u8 handle[4]);
static int ip6_source_handle(const u8 to[4],u8 handle[4]);
static int ip6_frame_handles(u8* packet,const u8 from[4],const u8 to[4],const u8 mac[6],u8 proto,usize size);
#define IP6_TCP_MAX 1220U
#include "dns_engine.h"

static int dns_manual;
static u8 dns_manual_address[4],dns_automatic_address[4];
static void dns_apply(void) {
    const u8* address=dns_manual?dns_manual_address:dns_automatic_address;
    u8 six[4];          /* the router's IPv6 resolver, if DHCP gave none */
    if(!dns_manual&&!(address[0]|address[1]|address[2]|address[3])&&ip6_dns_handle(six))address=six;
    if(!bytes_equal(g_net.dns,address,4)) {
        memory_copy(g_net.dns,address,4);
        dns_invalidate();
    }
}
static int dns_config(u32 operation,u8 address[4]) {
    if(!address)return NET_TRANSPORT_INVALID;
    if(operation==NET_DNS_SET) {
        if(!net_dns_address_valid(address))return NET_TRANSPORT_INVALID;
        if(!dns_manual)dns_invalidate();
        memory_copy(dns_manual_address,address,4);dns_manual=1;
    } else if(operation==NET_DNS_AUTO) {
        if(dns_manual)dns_invalidate();
        dns_manual=0;
    } else if(operation!=NET_DNS_GET)return NET_TRANSPORT_INVALID;
    dns_apply();
    memory_copy(address,g_net.dns,4);
    return dns_manual?NET_DNS_MANUAL:NET_DNS_AUTOMATIC;
}

#include "tcp_engine.h"

static int net_udp_open_unrouted(u16* port);
#define net_udp_open net_udp_open_unrouted
#include "udp_engine.h"
#undef net_udp_open

#include "net6.h"

int net_udp_open(u16* port) {
    if (!port_host_mode()) return NET_TRANSPORT_IO;
    if (port && route_context && *port >= NET_ROUTE_NAT_PORT_FIRST &&
        *port <= NET_ROUTE_NAT_PORT_LAST) return NET_TRANSPORT_BUSY;
    return net_udp_open_unrouted(port);
}

static int route_get_config(struct NetRouteConfig* out) {
    if (!out) return NET_ROUTE_INVALID;
#ifdef SDOS_EXTERNAL_NIC
    /* Routing has no host TCP/PING request to restart a failed boot-time
       DHCP attempt. Arm the bounded state machine; never wait here. */
    (void)net_ensure_ipv4();
#endif
    memory_set(out, 0, sizeof(*out));
    out->version = NET_ROUTE_VERSION;
    out->size = sizeof(*out);
    out->mtu = 1500;
    out->ready = port_host_mode() && g_net.ready && (g_net.ip[0] | g_net.ip[1] | g_net.ip[2] | g_net.ip[3]);
#ifdef SDOS_EXTERNAL_NIC
    out->ready = out->ready && dhcp_state == 3;
#endif
    memory_copy(out->ip, g_net.ip, 4);
    memory_copy(out->subnet, g_net.subnet, 4);
    memory_copy(out->gateway, g_net.gateway, 4);
    memory_copy(out->dns, g_net.dns, 4);
    memory_copy(out->mac, g_net.mac, 6);
    return NET_ROUTE_OK;
}

static int route_set_receive(NetRouteReceive callback, void* context) {
    if (!port_host_mode()) return NET_ROUTE_DOWN;
    if (!callback || !context) return NET_ROUTE_INVALID;
    if (route_receive || route_in_callback || route_context) return NET_ROUTE_BUSY;
    if (udp_any(NET_ROUTE_NAT_PORT_FIRST, NET_ROUTE_NAT_PORT_LAST)) return NET_ROUTE_BUSY;
    route_context = context;
    __asm__ volatile("" ::: "memory");
    route_receive = callback;
    return NET_ROUTE_OK;
}

static int route_unset_receive(void* context) {
    if (route_context && context != route_context) return NET_ROUTE_INVALID;
    route_receive = 0;
    __asm__ volatile("" ::: "memory");
    if (route_in_callback) return NET_ROUTE_BUSY;
    route_context = 0;
    route_arp_pending = 0;
    return NET_ROUTE_OK;
}

static int route_send_ipv4(const u8* ip, unsigned int length) {
    u8 next[4], mac[6];
    struct NetRouteConfig config;
    if (!ip || length < 20 || length > 1500 || ip[0] != 0x45 ||
        read_be16(ip + 2) != length || (read_be16(ip + 6) & 0xbfffU) ||
        checksum16(ip, 20) || !ip[8]) return NET_ROUTE_INVALID;
    route_get_config(&config);
    if (!config.ready) return NET_ROUTE_DOWN;
    if (!bytes_equal(ip + 12, g_net.ip, 4) || !ip[16] || ip[16] == 127 ||
        ip[16] >= 224 || bytes_equal(ip + 16, g_net.ip, 4)) return NET_ROUTE_INVALID;
    int directed_broadcast = 1;
    for (unsigned i = 0; i < 4; i++)
        if (ip[16+i] != (u8)(g_net.ip[i] | (u8)~g_net.subnet[i])) directed_broadcast = 0;
    if (directed_broadcast) return NET_ROUTE_INVALID;
    memory_copy(next, same_subnet(ip + 16, g_net.ip, g_net.subnet) ? ip + 16 : g_net.gateway, 4);
    if (!(next[0] | next[1] | next[2] | next[3])) return NET_ROUTE_DOWN;
    u32 now = tcp_now();
    if (g_net.arp_valid && (u32)(now - arp_learned) < 60000U &&
        bytes_equal(next, g_net.arp_ip, 4)) {
        memory_copy(mac, g_net.arp_mac, 6);
    } else {
        unsigned i;
        for (i = 0; i < 8; i++) {
            if (arp_cache[i].valid && (u32)(now - arp_cache[i].learned) < 60000U &&
                bytes_equal(next, arp_cache[i].ip, 4)) {
                memory_copy(mac, arp_cache[i].mac, 6);
                break;
            }
        }
        if (i == 8) {
            if (!route_arp_pending || (u32)(now - route_arp_last) >= 250U) {
                route_arp_pending = 1;
                route_arp_last = now;
                arp_send_request(next);
            }
            return NET_ROUTE_AGAIN;
        }
    }
    return send_ethernet_frame(mac, ETH_TYPE_IPV4, ip, length) ? NET_ROUTE_OK : NET_ROUTE_AGAIN;
}

const struct NetRouteApi* net_route_api(void) {
    static const struct NetRouteApi api = { NET_ROUTE_VERSION, sizeof(struct NetRouteApi),
        route_get_config, route_set_receive, route_send_ipv4, route_unset_receive };
    return &api;
}

static int route_host_packet(const u8* ip, unsigned length) {
    unsigned ihl = (ip[0] & 15U) * 4U;
    if (ihl + 8U > length || !bytes_equal(ip + 16, g_net.ip, 4)) return 1;
    const u8* l4 = ip + ihl;
    u16 destination = read_be16(l4 + 2);
    if (ip[9] == IP_PROTO_TCP) {
        if (tcp_host_port(destination)) return 1;
    } else if (ip[9] == IP_PROTO_UDP) {
        if (destination == 68 || (destination >= 40000 && destination < 44096)) return 1;
        if (udp_at_port(destination)) return 1;
    } else if (ip[9] == IP_PROTO_ICMP) {
        if (g_net.ping_waiting && read_be16(l4 + 4) == g_net.ping_id) return 1;
    }
    return 0;
}

static void process_ipv4(const u8* eth, const u8* ipv4, usize ip_len) {
    u16 total_len;
    u16 hdr_ck;
    u8 src_ip[4];
    u8 dst_ip[4];
    u8 proto;
    u8 ttl;

    if (ip_len < 20U || (ipv4[0] >> 4) != 4U) {
        return;
    }
    total_len = read_be16(ipv4 + 2);
    if (total_len < 20U || total_len > ip_len) {
        return;
    }

    hdr_ck = read_be16(ipv4 + 10);
    {
        u8 hdr[60];
        u8 ihl = (u8)((ipv4[0] & 0x0FU) * 4U);
        if (ihl < 20U || ihl > 60U || ihl > total_len) {
            return;
        }
        memory_copy(hdr, ipv4, ihl);
        hdr[10] = 0;
        hdr[11] = 0;
        if (checksum16(hdr, ihl) != hdr_ck) {
            return;
        }
    }

    if (ipv4[12] >= 240U) return;   /* no such sender: these numbers stand for IPv6 */

    if (route_receive && !route_in_callback && !route_host_packet(ipv4, total_len)) {
        NetRouteReceive callback = route_receive;
        route_in_callback = 1;
        int consumed = callback(route_context, ipv4, total_len, tcp_now());
        route_in_callback = 0;
        if (consumed == 1) return;
    }

    src_ip[0] = ipv4[12]; src_ip[1] = ipv4[13]; src_ip[2] = ipv4[14]; src_ip[3] = ipv4[15];
    dst_ip[0] = ipv4[16]; dst_ip[1] = ipv4[17]; dst_ip[2] = ipv4[18]; dst_ip[3] = ipv4[19];
    proto = ipv4[9];
    ttl = ipv4[8];

    if (proto == IP_PROTO_ICMP) {
        process_icmp(ipv4, total_len, src_ip, dst_ip, ttl);
    } else if (proto == IP_PROTO_TCP) {
        tcp_frame_mac = eth + 6;
        process_tcp(ipv4, total_len, src_ip, dst_ip);
    } else if (proto == IP_PROTO_UDP) {
#ifdef SDOS_EXTERNAL_NIC
        process_dhcp(ipv4,total_len);
#endif
        process_dns_udp(ipv4, total_len, src_ip, dst_ip);
        process_user_udp(ipv4, total_len, src_ip, dst_ip);
    }
}

static void receive_port_frame(const u8* frame, u32 length) {
    if (length < 14 || length > 1514) return;
    net_random_stir(length ^ ((u32)frame[length - 1] << 16) ^ ((u32)frame[13] << 24));
    if (port_mode == NET_PORT_LAN) {
        if (port_receive) port_receive(port_context, frame, length, tcp_now());
        return;
    }
    if (!port_host_mode()) return;
    if (port_mode == NET_PORT_BRIDGE) {
        if (port_receive) port_receive(port_context,frame,length,tcp_now());
        /* Promiscuous station frames must not enter the host TCP/ARP stack.
           The bridge's virtual HTTP endpoint, not host TCP, owns port 80. */
        if (!(frame[0]&1U) && !bytes_equal(frame,g_net.mac,6)) return;
        if (length>=54 && read_be16(frame+12)==ETH_TYPE_IPV4 && frame[14]==0x45 &&
            frame[23]==IP_PROTO_TCP && read_be16(frame+36)==80) return;
    }
    u16 type = read_be16(frame + 12);
    if (type == ETH_TYPE_ARP) process_arp(frame, frame + 14, length - 14);
    else if (type == ETH_TYPE_IPV4) process_ipv4(frame, frame + 14, length - 14);
    else if (type == ETH_TYPE_IPV6 && frame == g_rx_frame) process_ipv6(frame, g_rx_frame + 14, length - 14);
}

void net_poll(void) {
    if(!g_net.ready||net_in_poll)return;
    net_in_poll=1;
    u32 started=tcp_now();
#ifdef SDOS_EXTERNAL_NIC
    for(u32 i=0;i<32;i++) {
        if(i&&net_poll_slice_expired(started,tcp_now()))break;
        int length=ethernet_receive(g_rx_frame,sizeof(g_rx_frame));
        if(length==0) break;
        if(length<14) continue;
        g_net.rx_packets++;
        receive_port_frame(g_rx_frame,(u32)length);

    }
#else
    u16 io_base = g_net.io_base;
    u32 handled = 0;
    u16 isr;

    if (!g_net.ready) {
        net_in_poll=0;
        return;
    }

    isr = inw((u16)(io_base + REG_ISR));
    g_net.last_isr = isr;
    if ((isr & (ISR_RXOVW | ISR_RER)) != 0U) {
        if ((isr & ISR_RER) != 0U) {
            g_net.rx_errors++;
        }
        if ((isr & ISR_RXOVW) != 0U) {
            g_net.rx_overflows++;
        }
        recover_rx_ring();
        net_in_poll=0;
        return;
    }
    if (isr != 0U) {
        outw((u16)(io_base + REG_ISR), isr);
    }

    while ((inb((u16)(io_base + REG_CR)) & CR_BUFE) == 0) {
        if(handled&&net_poll_slice_expired(started,tcp_now()))break;
        u8 header[4];
        u16 status;
        u16 length;
        const u8* frame = g_rx_frame;
        u32 advance;

        rx_ring_copy(g_net.rx_offset, header, sizeof(header));
        status = (u16)(header[0] | ((u16)header[1] << 8));
        length = (u16)(header[2] | ((u16)header[3] << 8));
        g_net.last_rx_status = status;
        g_net.last_rx_length = length;
        if ((status & 0x0001U) != 0 && length >= 14U && length <= RX_FRAME_MAX) {
            rx_ring_copy(g_net.rx_offset + 4U, g_rx_frame, length);
            g_net.rx_packets++;
            /* RTL8139's ring length includes the four-byte Ethernet FCS. */
            if (length >= 18U) receive_port_frame(frame, (u32)length - 4U);
        } else {
            g_net.rx_errors++;
            recover_rx_ring();
            net_in_poll=0;
            return;
        }

        advance = (u32)((length + 4U + 3U) & ~3U);
        g_net.rx_offset = (g_net.rx_offset + advance) % RX_BUFFER_SIZE;
        outw((u16)(io_base + REG_CAPR), (u16)(g_net.rx_offset - 16U));
        outw((u16)(io_base + REG_ISR), ISR_ROK);

        handled++;
        if (handled >= 32U) {
            break;
        }
    }
#endif
    if (!port_host_mode()) { net_in_poll=0; return; }
#ifdef SDOS_EXTERNAL_NIC
    dhcp_service();
#endif
    ip6_service();
    dns_service();
    tcp_service();
    net_in_poll=0;
}


int net_resolve_host(const char* host, u8 out_ip[4]) {
    if (!port_host_mode()) return -1;
    if (!g_net.ready || !host || !out_ip) {
        return -1;
    }
    if (parse_address(host, out_ip) && ip6_is(out_ip)) {
        return 0;
    }
#ifdef SDOS_EXTERNAL_NIC
    if (dhcp_state!=3 && !net_without_ipv4() && !net_dhcp() && !net_without_ipv4()) return -1;
#endif
    if (parse_ipv4_string(host, out_ip)) {
        return 0;
    }
    return dns_resolve_a(host, out_ip) ? 0 : -1;
}

void net_init(void) {
    if (net_in_poll || route_context) return;
    route_receive = 0;
    route_context = 0;
    route_in_callback = 0;
    route_arp_pending = 0;
    tcp_reset();
    dns_invalidate();
    ip6_reset();
    memory_set(arp_cache,0,sizeof(arp_cache));memory_set(arp_pending,0,sizeof(arp_pending));
    udp_reset();
#ifdef SDOS_EXTERNAL_NIC
    memory_set(&g_net,0,sizeof(g_net));
    memory_set(dns_automatic_address,0,sizeof(dns_automatic_address));
    dns_apply();
    dhcp_state=0;dhcp_failed=0;
    dhcp_active=0;dhcp_attempts=0;
    g_net.ready=ethernet_init(g_net.mac);
    g_net.ping_seq=1;
    if(g_net.ready && port_host_mode()) (void)net_dhcp();
#else
    u8 bus;
    u8 slot;
    u8 func;
    u32 bar0;
    u32 command_reg;
    u16 io_base;
    u8 i;

    g_net.ready = 0;
    g_net.rx_packets = 0;
    g_net.tx_packets = 0;
    g_net.rx_offset = 0;
    g_net.tx_slot = 0;
    g_net.ping_seq = 1;
    g_net.ping_waiting = 0;
    g_net.ping_done = 0;
    g_net.ping_ok = 0;
    g_net.arp_valid = 0;
    g_net.last_isr = 0;
    g_net.last_rx_status = 0;
    g_net.last_rx_length = 0;
    g_net.rx_errors = 0;
    g_net.rx_overflows = 0;

    g_net.ip[0] = 10; g_net.ip[1] = 0; g_net.ip[2] = 2; g_net.ip[3] = 15;
    g_net.subnet[0] = 255; g_net.subnet[1] = 255; g_net.subnet[2] = 255; g_net.subnet[3] = 0;
    g_net.gateway[0] = 10; g_net.gateway[1] = 0; g_net.gateway[2] = 2; g_net.gateway[3] = 2;
    dns_automatic_address[0]=10;dns_automatic_address[1]=0;
    dns_automatic_address[2]=2;dns_automatic_address[3]=3;
    dns_apply();
    for (i = 0; i < 6; i++) {
        g_net.mac[i] = 0;
    }
    memory_set(g_rx_buffer, 0, sizeof(g_rx_buffer));
    memory_set(g_tx_buffers, 0, sizeof(g_tx_buffers));


    if (!pci_find_rtl8139(&bus, &slot, &func)) {
        return;
    }

    bar0 = pci_config_read_dword(bus, slot, func, 0x10);
    if ((bar0 & 0x1U) == 0) {
        return;
    }
    io_base = (u16)(bar0 & 0xFFFCU);
    if (io_base == 0) {
        return;
    }
    g_net.io_base = io_base;

    command_reg = pci_config_read_dword(bus, slot, func, 0x04);
    /* No DMA before the reset: after a SEMIREBOOT the card still receives into
       the previous kernel's ring. */
    command_reg = (command_reg & 0x0000FFFFU & ~0x4U) | 0x1U;
    pci_config_write_dword(bus, slot, func, 0x04, command_reg);

    outb((u16)(io_base + REG_CONFIG1), 0x00);
    outb((u16)(io_base + REG_CR), CR_RESET);
    while (inb((u16)(io_base + REG_CR)) & CR_RESET) {
    }
    pci_config_write_dword(bus, slot, func, 0x04, command_reg | 0x4U);

    outl((u16)(io_base + REG_RBSTART), (u32)(usize)g_rx_buffer);
    for (i = 0; i < 4; i++) {
        outl((u16)(io_base + REG_TSAD0 + (u16)(i * 4U)), (u32)(usize)g_tx_buffers[i]);
    }

    outw((u16)(io_base + REG_IMR), 0x0005);
    outw((u16)(io_base + REG_ISR), 0xFFFF);
    outl((u16)(io_base + REG_RCR),
         RCR_APM | RCR_AM | RCR_AB | RCR_RBLEN_32K |
         (port_mode == NET_PORT_LAN || port_mode == NET_PORT_BRIDGE ? RCR_AAP : 0U));
    outb((u16)(io_base + REG_CR), CR_RE | CR_TE);
    accept_multicast(io_base);

    for (i = 0; i < 6; i++) {
        g_net.mac[i] = inb((u16)(io_base + REG_IDR0 + i));
    }
    g_net.ready = 1;
#endif
}

#ifndef SDOS_EXTERNAL_NIC
/* RTL8139: receiver, transmitter, interrupts and DMA off. */
int driver_shutdown(void) {
    u8 bus, slot, func;
    u32 wait = 0;
    if (!g_net.io_base || !pci_find_rtl8139(&bus, &slot, &func)) return 0;
    g_net.ready = 0;
    outw((u16)(g_net.io_base + REG_IMR), 0);
    outb((u16)(g_net.io_base + REG_CR), 0);
    outb((u16)(g_net.io_base + REG_CR), CR_RESET);
    while ((inb((u16)(g_net.io_base + REG_CR)) & CR_RESET) && ++wait < 1000U) drv_delay_us(10);
    pci_config_write_dword(bus, slot, func, 0x04, pci_config_read_dword(bus, slot, func, 0x04) & 0xFFFBU);
    return wait < 1000U ? 0 : -1;
}
#endif

int net_is_ready(void) {
    return g_net.ready;
}

static int port_probe(void) {
    if (g_net.ready) return NET_ROUTE_BUSY;
    port_mode = NET_PORT_DISABLED;
    port_receive = 0; port_context = 0;
    net_init();
    return g_net.ready ? 0 : NET_ROUTE_DOWN;
}
static int port_set_mode(unsigned mode, NetRawReceive receive, void* context) {
    int raw=mode==NET_PORT_LAN||mode==NET_PORT_BRIDGE;
    if (mode > NET_PORT_BRIDGE || (raw && (!receive || !context)) ||
        (!raw && (receive || context))) return NET_ROUTE_INVALID;
    if (net_in_poll || route_context || route_in_callback) return NET_ROUTE_BUSY;
    if (!g_net.ready) {
        if (mode != NET_PORT_DISABLED) return NET_ROUTE_DOWN;
        port_receive=0;port_context=0;port_mode=NET_PORT_DISABLED;
        return 0;
    }
    if (tcp_any()) return NET_ROUTE_BUSY;
    if (udp_any(1,65535)) return NET_ROUTE_BUSY;
#ifdef SDOS_ETHERNET_RAW_FILTER
    if (ethernet_set_raw_mode(raw)) return NET_ROUTE_DOWN;
#elif defined(SDOS_EXTERNAL_NIC)
    if (raw) return NET_ROUTE_INVALID;
#else
    outl((u16)(g_net.io_base + REG_RCR), RCR_APM | RCR_AM | RCR_AB | RCR_RBLEN_32K |
         (raw ? RCR_AAP : 0U));
#endif
    port_receive = receive; port_context = context;
    port_mode = mode;
#ifdef SDOS_EXTERNAL_NIC
    if (!port_host_mode()) dhcp_active = 0;
    /* WAN configuration is progressed by normal bounded polling, never by a
       six-second blocking DHCP acquisition while atomically changing roles. */
    else if (dhcp_state != 3) dhcp_begin();
#endif
    return 0;
}
static int port_send(const u8* frame, unsigned length) {
    if (!frame || length < 14 || length > 1514) return NET_ROUTE_INVALID;
    if ((port_mode != NET_PORT_LAN && port_mode != NET_PORT_BRIDGE) || !g_net.ready) return NET_ROUTE_DOWN;
    return send_raw_frame(frame, length) ? 0 : NET_ROUTE_AGAIN;
}
const struct NetPortDriverApi* net_port_api(void) {
    static const struct NetPortDriverApi api = { NET_PORT_DRIVER_VERSION,
        sizeof(struct NetPortDriverApi),
#if !defined(SDOS_EXTERNAL_NIC) || defined(SDOS_ETHERNET_RAW_FILTER)
        NET_PORT_RAW_CAPABLE | NET_PORT_BRIDGE_CAPABLE,
#else
        0,
#endif
        port_probe, port_set_mode, port_send };
    return &api;
}

void net_get_mac(u8 out_mac[6]) {
    u8 i;
    if (!out_mac) {
        return;
    }
    for (i = 0; i < 6; i++) {
        out_mac[i] = g_net.mac[i];
    }
}

u32 net_get_rx_count(void) {
    return g_net.rx_packets;
}

u32 net_get_tx_count(void) {
    return g_net.tx_packets;
}

int net_send_test_frame(void) {
    u8 frame[64];
    u8 bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    u8 i;

    if (!g_net.ready) {
        return -1;
    }

    for (i = 0; i < 64; i++) {
        frame[i] = 0;
    }
    frame[0] = 'S'; frame[1] = 'D'; frame[2] = 'O'; frame[3] = 'S';
    send_ethernet_frame(bcast, 0x88B5U, frame, sizeof(frame));
    return 0;
}

int net_ping_host(const char* host, u32 timeout_ms, u32* out_rtt_ms, u8 out_ip[4], u8* out_ttl) {
    u8 dst_ip[4];
    u8 icmp[40];
    u16 seq;
    u32 ms;
    u32 spin;

    if (!g_net.ready) {
        return NET_PING_NO_NIC;
    }
    if (!host || !out_rtt_ms || !out_ip || !out_ttl) {
        return NET_PING_RESOLVE_FAILED;
    }
    out_ip[0] = 0;
    out_ip[1] = 0;
    out_ip[2] = 0;
    out_ip[3] = 0;
    *out_ttl = 0;
    *out_rtt_ms = 0;

    if (net_resolve_host(host, dst_ip) != 0) {
        return NET_PING_RESOLVE_FAILED;
    }

    seq = g_net.ping_seq++;
    g_net.ping_waiting = 1;
    g_net.ping_done = 0;
    g_net.ping_ok = 0;
    g_net.ping_id = 0x5344U;
    g_net.ping_expect_seq = seq;
    g_net.ping_reply_ttl = 0;
    memory_copy(g_net.ping_expect_ip, dst_ip, 4);

    icmp[0] = ICMP_ECHO_REQUEST;
    icmp[1] = 0;
    write_be16(icmp + 2, 0);
    write_be16(icmp + 4, g_net.ping_id);
    write_be16(icmp + 6, seq);
    memory_copy(icmp + 8, "SDOS-PING-REQUEST-123456", 24);
    write_be16(icmp + 2, checksum16(icmp, sizeof(icmp)));

    if (!send_ipv4_packet(dst_ip, IP_PROTO_ICMP, icmp, sizeof(icmp), 64)) {
        g_net.ping_waiting = 0;
        return NET_PING_TIMEOUT;
    }

    if (timeout_ms == 0U) {
        timeout_ms = 1U;
    }
    if (timeout_ms > 60000U) {
        timeout_ms = 60000U;
    }

    for (ms = 0; ms < timeout_ms; ms++) {
        for (spin = 0; spin < POLL_SPINS_PER_MS; spin++) {
            net_poll();
            if (g_net.ping_done) {
                g_net.ping_waiting = 0;
                out_ip[0] = dst_ip[0];
                out_ip[1] = dst_ip[1];
                out_ip[2] = dst_ip[2];
                out_ip[3] = dst_ip[3];
                *out_ttl = g_net.ping_reply_ttl;
                *out_rtt_ms = ms + 1U;
                return NET_PING_OK;
            }
        }
        drv_delay_us(1000);
    }

    g_net.ping_waiting = 0;
    return NET_PING_TIMEOUT;
}

static usize string_length(const char* s) {
    usize n = 0;
    if (!s) {
        return 0;
    }
    while (s[n]) {
        n++;
    }
    return n;
}

static int parse_u16_dec(const char* s, u16* out_port) {
    u32 value = 0;
    int has_digit = 0;
    while (*s >= '0' && *s <= '9') {
        has_digit = 1;
        value = value * 10U + (u32)(*s - '0');
        if (value > 65535U) {
            return 0;
        }
        s++;
    }
    if (!has_digit || *s != 0) {
        return 0;
    }
    *out_port = (u16)value;
    return 1;
}

static int parse_http_url(const char* url, char* out_host, usize host_size, char* out_path, usize path_size, u16* out_port) {
    const char* p = url;
    const char* host_begin;
    const char* host_end;
    const char* path_begin;
    const char* colon = 0;
    usize host_len;
    usize i;

    if (!url || !out_host || !out_path || !out_port || host_size < 2U || path_size < 2U) {
        return 0;
    }

    if ((p[0] == 'h' || p[0] == 'H') &&
        (p[1] == 't' || p[1] == 'T') &&
        (p[2] == 't' || p[2] == 'T') &&
        (p[3] == 'p' || p[3] == 'P') &&
        p[4] == ':' && p[5] == '/' && p[6] == '/') {
        p += 7;
    } else if ((p[0] == 'h' || p[0] == 'H') &&
               (p[1] == 't' || p[1] == 'T') &&
               (p[2] == 't' || p[2] == 'T') &&
               (p[3] == 'p' || p[3] == 'P') &&
               (p[4] == 's' || p[4] == 'S') &&
               p[5] == ':' && p[6] == '/' && p[7] == '/') {
        return 0;
    }

    host_begin = p;
    while (*p && *p != '/' && *p != '?' && *p != '#' &&
           *p != ' ' && *p != '\t') {
        if (*p == ':' && !colon) {
            colon = p;
        }
        p++;
    }
    host_end = p;
    path_begin = (*p == '/' || *p == '?') ? p : 0;

    if (host_end <= host_begin) {
        return 0;
    }

    if (!path_begin) {
        out_path[0] = '/';
        out_path[1] = 0;
    } else {
        usize path_len = 0;
        while (path_begin[path_len] && path_begin[path_len] != '#' &&
               path_begin[path_len] != ' ' && path_begin[path_len] != '\t') {
            path_len++;
        }
        if (path_len + 1U > path_size) {
            return 0;
        }
        if (path_begin[0] == '?') {
            if (path_len + 2U > path_size) {
                return 0;
            }
            out_path[0] = '/';
            for (i = 0; i < path_len; i++) {
                out_path[i + 1U] = path_begin[i];
            }
            out_path[path_len + 1U] = 0;
        } else {
            for (i = 0; i < path_len; i++) {
                out_path[i] = path_begin[i];
            }
            out_path[path_len] = 0;
        }
    }

    if (colon && colon < host_end) {
        char port_buf[8];
        usize port_len = (usize)(host_end - colon - 1);
        if (port_len == 0U || port_len + 1U > sizeof(port_buf)) {
            return 0;
        }
        for (i = 0; i < port_len; i++) {
            port_buf[i] = colon[1 + i];
        }
        port_buf[port_len] = 0;
        if (!parse_u16_dec(port_buf, out_port)) {
            return 0;
        }
        host_end = colon;
    } else {
        *out_port = 80U;
    }

    host_len = (usize)(host_end - host_begin);
    if (host_len == 0U || host_len + 1U > host_size) {
        return 0;
    }
    for (i = 0; i < host_len; i++) {
        out_host[i] = host_begin[i];
    }
    out_host[host_len] = 0;
    return 1;
}

int net_tcp_connect(const char* host,u16 port,u32 timeout) {
    if(tcp_legacy_socket)return NET_TRANSPORT_BUSY;
    int id=tcp_socket_start(host,port,timeout);if(id<0)return id;
    tcp_legacy_socket=id;
    for(;;) {
        int rc=tcp_socket_poll(id);if(rc!=2) {
            if(rc<0){tcp_socket_close(id);tcp_legacy_socket=0;}return rc;
        }
        tcp_delay();
    }
}
int net_tcp_send(const void* data,usize size) {
    if(!tcp_legacy_socket)return NET_TRANSPORT_OWNER;
    if(!data&&size)return NET_TRANSPORT_INVALID;
    const u8* p=data;
    while(size) {
        usize n=size>NET_TCP_SEND_MAX?NET_TCP_SEND_MAX:size;
        int rc=tcp_socket_send(tcp_legacy_socket,p,n);
        if(rc<0)return rc;
        if(rc==2){tcp_delay();continue;}
        p+=n;size-=n;
    }
    /* Compatibility sends complete only after ACK, not merely queueing. */
    for(;;) {
        int rc=tcp_socket_poll(tcp_legacy_socket);if(rc<0)return rc;
        struct TcpContext* c=tcp_lookup(tcp_legacy_socket);
        if(!c||!c->tx_len)return c?0:NET_TRANSPORT_OWNER;
        tcp_delay();
    }
}
int net_tcp_recv(void* data,usize size,usize* got,u32 timeout) {
    return tcp_socket_recv(tcp_legacy_socket,data,size,got,timeout);
}
int net_tcp_close(void) {
    int rc=tcp_socket_close(tcp_legacy_socket);tcp_legacy_socket=0;return rc;
}

int net_http_get(const char* url, char* out_data, usize out_size, usize* out_len) {
    char host[256];
    char path[896];
    char request[1536];
    usize host_len;
    usize path_len;
    usize req_len = 0;
    u16 port = 80U;
    u8 chunk[1024];
    usize total_len = 0;
    int done = 0;
    usize i;

    if (!out_data || !out_len || out_size < 2U || !url) {
        return -1;
    }
    out_data[0] = 0;
    *out_len = 0;

    if (!g_net.ready) {
        return -1;
    }
    if (!parse_http_url(url, host, sizeof(host), path, sizeof(path), &port)) {
        return -1;
    }
    if (net_tcp_connect(host, port, HTTP_TIMEOUT_MS) != 0) {
        return -1;
    }

    host_len = string_length(host);
    path_len = string_length(path);
    if (host_len == 0U || path_len == 0U) {
        return -1;
    }

    {
        static const char req_a[] = "GET ";
        static const char req_b[] = " HTTP/1.0\r\nHost: ";
        static const char req_c[] = "\r\nUser-Agent: SDOS-CURL/0.1\r\nConnection: close\r\n\r\n";
        usize req_a_len = string_length(req_a);
        usize req_b_len = string_length(req_b);
        usize req_c_len = string_length(req_c);

        if (path_len + host_len + req_a_len + req_b_len + req_c_len + 1U >= sizeof(request)) {
            return -1;
        }

        memory_copy(request + req_len, req_a, req_a_len); req_len += req_a_len;
        memory_copy(request + req_len, path, path_len); req_len += path_len;
        memory_copy(request + req_len, req_b, req_b_len); req_len += req_b_len;
        memory_copy(request + req_len, host, host_len); req_len += host_len;
        memory_copy(request + req_len, req_c, req_c_len); req_len += req_c_len;
        request[req_len] = 0;
    }

    if (net_tcp_send(request, req_len) != 0) {
        (void)net_tcp_close();
        return -1;
    }

    while (!done && total_len + 1U < out_size) {
        usize got = 0;
        int rc = net_tcp_recv(chunk, sizeof(chunk), &got, HTTP_TIMEOUT_MS);
        if (rc == 1) {
            break;
        }
        if (rc != 0) {
            (void)net_tcp_close();
            return -1;
        }
        if (got == 0U) {
            continue;
        }
        if (total_len + got + 1U > out_size) {
            got = out_size - total_len - 1U;
            done = 1;
        }
        memory_copy(out_data + total_len, chunk, got);
        total_len += got;
    }

    (void)net_tcp_close();
    out_data[total_len] = 0;
    *out_len = total_len;

    for (i = 0; i + 3 < total_len; i++) {
        if (out_data[i] == '\r' && out_data[i + 1] == '\n' && out_data[i + 2] == '\r' && out_data[i + 3] == '\n') {
            usize body_off = i + 4U;
            usize body_len = total_len - body_off;
            if (body_len > 0U) {
                memory_copy(out_data, out_data + body_off, body_len);
            }
            out_data[body_len] = 0;
            *out_len = body_len;
            return 0;
        }
    }

    return (total_len > 0U) ? 0 : -1;
}

int net_get_debug(struct NetDebugInfo* out_debug) {
    if (!out_debug) {
        return -1;
    }

    memory_set(out_debug,0,sizeof(*out_debug));
    out_debug->available = g_net.ready;
#ifdef SDOS_EXTERNAL_NIC
    ethernet_debug(out_debug);
    out_debug->dhcp_state=(u32)dhcp_state;
    out_debug->ipv4_configuration=dhcp_state==3?2U:0U;
#else
    out_debug->io_base = g_net.io_base;
    out_debug->isr = g_net.last_isr;
    out_debug->cr = g_net.ready ? inb((u16)(g_net.io_base + REG_CR)) : 0;
    out_debug->capr = g_net.ready ? inw((u16)(g_net.io_base + REG_CAPR)) : 0;
    out_debug->rx_offset = g_net.rx_offset;
    out_debug->last_rx_status = g_net.last_rx_status;
    out_debug->last_rx_length = g_net.last_rx_length;
    out_debug->rx_errors = g_net.rx_errors;
    out_debug->rx_overflows = g_net.rx_overflows;
    memory_copy(out_debug->driver,"RTL8139",8);
    out_debug->ipv4_configuration=g_net.ready?1U:0U;
#endif
    memory_copy(out_debug->ip,g_net.ip,4);
    memory_copy(out_debug->subnet,g_net.subnet,4);
    memory_copy(out_debug->gateway,g_net.gateway,4);
    memory_copy(out_debug->dns,g_net.dns,4);
    return 0;
}

#ifdef SDOS_EXTERNAL_NIC
static u32 dhcp_id;
static u8 dhcp_server[4],dhcp_offer[4],dhcp_mask[4],dhcp_router[4],dhcp_dns[4];
static void process_dhcp(const u8* ip,usize length) {
    u32 h=(ip[0]&15U)*4U;
    if(h<20 || h+8+240>length || (read_be16(ip+6)&0x3fffU)) return;
    const u8* udp=ip+h; u32 size=read_be16(udp+4);
    if(read_be16(udp)!=67 || read_be16(udp+2)!=68 || size<248 || h+size>length) return;
    if(read_be16(udp+6) && udp_checksum_ipv4(ip+12,ip+16,udp,size)!=0) return;
    const u8* p=udp+8; size-=8;
    if(p[0]!=2 || p[1]!=1 || p[2]!=6 || read_be32(p+4)!=dhcp_id ||
       !bytes_equal(p+28,g_net.mac,6) || read_be32(p+236)!=0x63825363U) return;
    u8 type=0,server[4]={0},mask[4]={0},router[4]={0},dns[4]={0};
    for(u32 i=240;i<size;) {
        u8 code=p[i++]; if(code==255) break; if(code==0) continue;
        if(i>=size) return;
        u32 n=p[i++]; if(n>size-i) return;
        if(code==53 && n==1) type=p[i];
        if(code==54 && n==4) memory_copy(server,p+i,4);
        if(code==1 && n==4) memory_copy(mask,p+i,4);
        if(code==3 && n>=4 && n%4==0) memory_copy(router,p+i,4);
        if(code==6 && n>=4 && n%4==0) memory_copy(dns,p+i,4);
        i+=n;
    }
    if(type==2 && dhcp_state==1 && p[16] && server[0]) {
        memory_copy(dhcp_offer,p+16,4); memory_copy(dhcp_server,server,4);
        memory_copy(dhcp_mask,mask,4); memory_copy(dhcp_router,router,4); memory_copy(dhcp_dns,dns,4);
        dhcp_state=2;
    } else if(type==5 && dhcp_state==2 && bytes_equal(server,dhcp_server,4) && bytes_equal(p+16,dhcp_offer,4)) {
        if(mask[0]) memory_copy(dhcp_mask,mask,4);
        if(router[0]) memory_copy(dhcp_router,router,4);
        if(dns[0]) memory_copy(dhcp_dns,dns,4);
        if(!dhcp_mask[0]) return;
        memory_copy(g_net.ip,dhcp_offer,4); memory_copy(g_net.subnet,dhcp_mask,4);
        memory_copy(g_net.gateway,dhcp_router,4);
        memory_copy(dns_automatic_address,dhcp_dns,4);dns_apply();
        g_net.arp_valid=0;memory_set(arp_cache,0,sizeof(arp_cache));
        dns_invalidate();dhcp_state=3;
    } else if(type==6 && dhcp_state==2 && bytes_equal(server,dhcp_server,4)) dhcp_state=0;
}
static void dhcp_send(u8 type) {
    u8 packet[348],bcast[6]={255,255,255,255,255,255};
    memory_set(packet,0,sizeof(packet));
    u8* udp=packet+20; u8* p=udp+8; u32 i=240;
    packet[0]=0x45; packet[8]=64; packet[9]=17;
    memory_set(packet+16,255,4);
    p[0]=1;p[1]=1;p[2]=6; write_be32(p+4,dhcp_id); write_be16(p+10,0x8000);
    memory_copy(p+28,g_net.mac,6); write_be32(p+236,0x63825363);
    p[i++]=53;p[i++]=1;p[i++]=type;
    p[i++]=61;p[i++]=7;p[i++]=1;memory_copy(p+i,g_net.mac,6);i+=6;
    if(type==3) {
        p[i++]=50;p[i++]=4;memory_copy(p+i,dhcp_offer,4);i+=4;
        p[i++]=54;p[i++]=4;memory_copy(p+i,dhcp_server,4);i+=4;
    }
    p[i++]=55;p[i++]=4;p[i++]=1;p[i++]=3;p[i++]=6;p[i++]=51;p[i++]=255;
    if(i<300) i=300;
    write_be16(udp,68);write_be16(udp+2,67);write_be16(udp+4,(u16)(i+8));
    write_be16(packet+2,(u16)(i+28));write_be16(packet+10,checksum16(packet,20));
    send_ethernet_frame(bcast,ETH_TYPE_IPV4,packet,i+28);
}
static void dhcp_begin(void) {
    static u32 sequence=0;
    dhcp_id=0x53440000U^read_be32(g_net.mac+2)^++sequence;
    dhcp_state=1;dhcp_active=1;dhcp_last_state=0;dhcp_attempts=0;
    dhcp_started=tcp_now();dhcp_last=dhcp_started-1000U;
}
static void dhcp_service(void) {
    if(!dhcp_active)return;
    if(dhcp_state==3){dhcp_active=0;return;}
    u32 now=tcp_now();
    if(dhcp_state!=1&&dhcp_state!=2){dhcp_active=0;return;}
    if(dhcp_last_state!=dhcp_state){dhcp_last_state=dhcp_state;dhcp_attempts=0;dhcp_last=now-1000U;}
    if((u32)(now-dhcp_last)<1000U)return;
    if(dhcp_attempts>=3||(u32)(now-dhcp_started)>=6000U){dhcp_state=0;dhcp_active=0;dhcp_failed=1;return;}
    dhcp_send(dhcp_state==1?1:3);dhcp_attempts++;dhcp_last=now;
}
static int net_dhcp(void) {
    if(dhcp_state==3)return 1;
    if(!ethernet_link())return 0;
    if(!dhcp_active)dhcp_begin();
    for(u32 waited=0;waited<6001U&&dhcp_active;waited++) {
        net_poll();if(dhcp_active)tcp_delay();
    }
    if(dhcp_state!=3){dhcp_state=0;dhcp_active=0;}
    return dhcp_state==3;
}
#endif
/* DHCP was asked in vain, but IPv6 leads to the Internet. */
static int net_without_ipv4(void) {
#ifdef SDOS_EXTERNAL_NIC
    return dhcp_state!=3&&dhcp_failed&&ip6_usable();
#else
    return 0;
#endif
}
static int net_ensure_ipv4(void) {
    if(!g_net.ready || !port_host_mode())return -1;
#ifdef SDOS_EXTERNAL_NIC
    if(dhcp_state==3)return 1;
    if(!dhcp_active) {
        if(dhcp_attempts&&(u32)(tcp_now()-dhcp_last)<2000U)return -1;
        dhcp_begin();
    }
    return 0;
#else
    return 1;
#endif
}
