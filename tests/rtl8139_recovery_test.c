#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "types.h"
#define SDOS_RTL8139_TEST 1
#define SDOS_DRIVER_PCI_H
static void drv_delay_us(u32 us) { (void)us; }
#include "../src/kernel/core/net/net.c"

#define MOCK_IO_BASE 0xC000U
#define TX_HOST_OWNS (1U << 13)

static struct {
    u8 cr, cfg9346, config1;
    u16 imr, isr, capr;
    u32 rbstart, rcr, tcr, tsad[4], tsd[4], rx_read, rx_write;
    unsigned current_tx, frames, resets, reset_reads, reset_delay;
    unsigned tsad_writes, config_writes, enables, reads, writes;
    int resetting, stuck_reset, clear_tsad;
    u8 last_frame[TX_BUFFER_SIZE];
    usize last_size;
} nic;

static unsigned reg_offset(u16 port) {
    assert(port >= MOCK_IO_BASE && port < MOCK_IO_BASE + 0x100U);
    return port - MOCK_IO_BASE;
}

static u8 inb(u16 port) {
    nic.reads++;
    switch (reg_offset(port)) {
    case REG_CR:
        if (nic.resetting) {
            nic.reset_reads++;
            if (!nic.stuck_reset && nic.reset_reads > nic.reset_delay) {
                nic.resetting = 0;
                nic.cr = 0;
            }
        }
        return nic.cr | (nic.rx_read == nic.rx_write ? CR_BUFE : 0);
    case REG_CONFIG1: return nic.config1;
    default: assert(0); return 0;
    }
}

static u16 inw(u16 port) {
    nic.reads++;
    assert(reg_offset(port) == REG_ISR);
    return nic.isr;
}

static u32 inl(u16 port) {
    nic.reads++;
    unsigned reg = reg_offset(port);
    if (reg == REG_TCR) return nic.tcr;
    assert(reg >= REG_TSD0 && reg < REG_TSD0 + 16U && !(reg & 3U));
    return nic.tsd[(reg - REG_TSD0) / 4U];
}

static void outb(u16 port, u8 value) {
    nic.writes++;
    switch (reg_offset(port)) {
    case REG_CR:
        if (value & CR_RESET) {
            assert(!nic.imr);
            nic.resets++;
            nic.resetting = 1;
            nic.reset_reads = nic.current_tx = 0;
            nic.cr = CR_RESET;
            nic.config1 = 0x0CU;
            nic.cfg9346 = 0;
            nic.rbstart = nic.tcr = nic.rcr = 0;
            nic.isr = nic.imr = 0;
            nic.capr = 0xFFF0U;
            nic.rx_read = nic.rx_write = 0;
            nic.tsad_writes = nic.config_writes = 0;
            for (unsigned i = 0; i < 4U; i++) {
                nic.tsd[i] = TX_HOST_OWNS;
                if (nic.clear_tsad) nic.tsad[i] = 0;
            }
        } else {
            if (value & (CR_RE | CR_TE)) {
                assert(!nic.resetting);
                nic.enables++;
            }
            nic.cr = value | (nic.resetting ? CR_RESET : 0);
        }
        break;
    case REG_CFG9346:
        assert(!nic.resetting);
        nic.cfg9346 = value;
        break;
    case REG_CONFIG1:
        assert(!nic.resetting && (nic.cfg9346 & 0xC0U) == 0xC0U);
        nic.config1 = (value & ~0x0CU) | (nic.config1 & 0x0CU);
        nic.config_writes++;
        break;
    default: assert(0);
    }
}

static void outw(u16 port, u16 value) {
    nic.writes++;
    switch (reg_offset(port)) {
    case REG_IMR: nic.imr = value; break;
    case REG_ISR: nic.isr &= (u16)~value; break;
    case REG_CAPR:
        assert(!nic.resetting);
        nic.capr = value;
        nic.rx_read = ((u32)value + 16U) % RX_BUFFER_SIZE;
        break;
    default: assert(0);
    }
}

static void outl(u16 port, u32 value) {
    nic.writes++;
    unsigned reg = reg_offset(port);
    assert(!nic.resetting);
    if (reg == REG_MAR0 || reg == REG_MAR0 + 4U) { assert(value == 0xFFFFFFFFU); return; }   /* every multicast: IPv6 */
    if (reg == REG_RBSTART) { nic.rbstart = value; return; }
    if (reg == REG_RCR) {
        nic.rcr = value;
        nic.rx_read = nic.rx_write = 0;
        return;
    }
    if (reg == REG_TCR) {
        assert(nic.cr & CR_TE);
        nic.tcr = value;
        return;
    }
    if (reg >= REG_TSAD0 && reg < REG_TSAD0 + 16U && !(reg & 3U)) {
        unsigned slot = (reg - REG_TSAD0) / 4U;
        nic.tsad[slot] = value;
        nic.tsad_writes |= 1U << slot;
        return;
    }
    assert(reg >= REG_TSD0 && reg < REG_TSD0 + 16U && !(reg & 3U));
    nic.tsd[(reg - REG_TSD0) / 4U] = value;
    /* QEMU attempts only currTxDesc on each TSD write, NOT the written slot.
       https://raw.githubusercontent.com/qemu/qemu/master/hw/net/rtl8139.c
       See rtl8139_reset(), rtl8139_transmit() and rtl8139_TxStatus_write(). */
    unsigned slot = nic.current_tx;
    if (!(nic.cr & CR_TE) || (nic.tsd[slot] & TX_HOST_OWNS)) return;
    assert(nic.tsad[slot] == (u32)(usize)g_tx_buffers[slot]);
    nic.last_size = nic.tsd[slot] & 0x1FFFU;
    assert(nic.last_size >= 60U && nic.last_size <= TX_BUFFER_SIZE);
    memcpy(nic.last_frame, g_tx_buffers[slot], nic.last_size);
    nic.tsd[slot] |= TX_HOST_OWNS | (1U << 15);
    nic.current_tx = (slot + 1U) & 3U;
    nic.frames++;
}

static int send_probe(unsigned value) {
    const u8 peer[6] = {2, 2, 2, 2, 2, 2};
    u8 payload[64];
    memset(payload, (int)value, sizeof(payload));
    return send_ethernet_frame(peer, ETH_TYPE_IPV4, payload, sizeof(payload));
}

static void setup(unsigned slot, int clear_tsad) {
    tcp_reset();
    memset(dns_queries, 0, sizeof(dns_queries));
    memset(&g_net, 0, sizeof(g_net));
    memset(&nic, 0, sizeof(nic));
    memset(g_rx_buffer, 0, sizeof(g_rx_buffer));
    net_in_poll = 0;
    g_net.ready = 1;
    g_net.io_base = MOCK_IO_BASE;
    memset(g_net.mac, 1, sizeof(g_net.mac));
    memcpy(g_net.ip, "\x0a\0\x02\x0f", 4);
    nic.cr = CR_RE | CR_TE;
    nic.config1 = 0x6CU;
    nic.tcr = 0x03000700U;
    nic.imr = 5;
    nic.clear_tsad = clear_tsad;
    nic.reset_delay = 3;
    for (unsigned i = 0; i < 4U; i++) {
        nic.tsad[i] = (u32)(usize)g_tx_buffers[i];
        nic.tsd[i] = TX_HOST_OWNS;
    }
    for (unsigned i = 0; i < slot; i++) assert(send_probe(i));
    assert((g_net.tx_slot & 3U) == slot && nic.current_tx == slot);
}

static void assert_rx_resumed(void) {
    /* An ARP request exercises ring consumption and an actual reply after reset. */
    u8 *eth = g_rx_buffer + 4, *arp = eth + 14;
    memset(g_rx_buffer, 0, 68);
    g_rx_buffer[0] = 1;
    g_rx_buffer[2] = 64; /* 60-byte Ethernet frame plus CRC. */
    memcpy(eth, g_net.mac, 6);
    memset(eth + 6, 2, 6);
    write_be16(eth + 12, ETH_TYPE_ARP);
    write_be16(arp, 1);
    write_be16(arp + 2, ETH_TYPE_IPV4);
    arp[4] = 6; arp[5] = 4;
    write_be16(arp + 6, ARP_OP_REQUEST);
    memcpy(arp + 8, eth + 6, 6);
    memcpy(arp + 14, "\x0a\0\x02\x02", 4);
    memcpy(arp + 24, g_net.ip, 4);
    nic.rx_write = 68;
    nic.isr = ISR_ROK;
    unsigned before = nic.frames;
    net_poll();
    assert(g_net.rx_packets == 1 && g_net.rx_offset == 68 && nic.rx_read == 68);
    assert(nic.frames == before + 1 && nic.last_size == 60);
    assert(read_be16(nic.last_frame + 12) == ETH_TYPE_ARP);
    assert(read_be16(nic.last_frame + 14 + 6) == ARP_OP_REPLY);
    assert(!memcmp(nic.last_frame + 6, g_net.mac, 6));
    assert(!net_in_poll);
}

static void test_recovery(unsigned slot, int clear_tsad, unsigned cause) {
    setup(slot, clear_tsad);
    if (cause) {
        nic.isr = (u16)cause;
        g_net.rx_offset = 1024;
    } else {
        nic.rx_write = 4; /* Invalid header takes the other recovery call site. */
    }
    net_poll();
    assert(g_net.ready && !net_in_poll && nic.resets == 1);
    assert(g_net.tx_slot == 0 && nic.current_tx == 0 && g_net.rx_offset == 0);
    assert(nic.reset_reads == 4 && nic.enables == 1);
    assert(nic.tsad_writes == 15 && nic.config_writes == 1);
    assert(nic.config1 == 0x6CU && nic.cfg9346 == 0 && nic.tcr == 0x03000700U);
    assert(nic.rbstart == (u32)(usize)g_rx_buffer && nic.capr == 0xFFF0U);
    assert(nic.rcr == (RCR_APM | RCR_AM | RCR_AB | RCR_RBLEN_32K));
    assert(nic.imr == 5 && nic.isr == 0 && nic.cr == (CR_RE | CR_TE));
    assert(g_net.rx_overflows == !!(cause & ISR_RXOVW));
    assert(g_net.rx_errors == (!cause || !!(cause & ISR_RER)));
    for (unsigned i = 0; i < 4U; i++) {
        assert(nic.tsad[i] == (u32)(usize)g_tx_buffers[i]);
    }
    for (unsigned i = 0; i < 12U; i++) {
        unsigned before = nic.frames;
        assert(send_probe(i + 0x40U));
        assert(nic.frames == before + 1 && nic.last_frame[14] == i + 0x40U);
        assert((g_net.tx_slot & 3U) == nic.current_tx);
    }
    assert_rx_resumed();
}

static void test_original_desync(unsigned slot) {
    setup(slot, 0);
    recover_rx_ring();
    g_net.tx_slot = slot; /* Reproduce the old recovery omission. */
    unsigned before = nic.frames;
    for (unsigned i = 0; i < 4U; i++) assert(send_probe(i));
    assert(nic.frames - before == slot);
    for (unsigned i = 0; i < 16U; i++) assert(!send_probe(i));
    assert(nic.frames - before == slot);
}

static void test_stuck_reset(void) {
    setup(3, 1);
    nic.stuck_reset = 1;
    nic.isr = ISR_RXOVW;
    net_poll();
    assert(!g_net.ready && !net_is_ready() && !net_in_poll);
    assert(nic.resets == 1 && nic.reset_reads == 100000U && !nic.enables);
    assert(!nic.imr && !(nic.cr & (CR_RE | CR_TE)));
    assert(!nic.rbstart && !nic.tsad_writes && !nic.config_writes);
    unsigned reads = nic.reads, writes = nic.writes, frames = nic.frames;
    for (unsigned i = 0; i < 16U; i++) {
        assert(!send_probe(i));
        net_poll();
    }
    assert(nic.reads == reads && nic.writes == writes && nic.frames == frames);
}

int main(void) {
    for (unsigned slot = 1; slot < 4U; slot++) test_original_desync(slot);
    for (unsigned slot = 0; slot < 4U; slot++) {
        test_recovery(slot, 0, ISR_RXOVW);
        test_recovery(slot, 1, ISR_RXOVW);
    }
    test_recovery(2, 1, ISR_RER);
    test_recovery(3, 1, 0);
    test_stuck_reset();
    printf("PASS: RTL8139 %u-bit overflow at all TX slots, original desync reproduction, "
           "register restore, TX/RX resume, bad-header/error recovery and stuck-reset fail-closed\n",
           (unsigned)(sizeof(usize) * 8U));
    return 0;
}
