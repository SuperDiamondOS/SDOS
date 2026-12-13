#ifndef SDOS_TCP_ENGINE_H
#define SDOS_TCP_ENGINE_H
#include "tcp_driver.h"
#include "poll_budget.h"

#define TCP_RX_CAPACITY (TCP_RECEIVE_FALLBACK + 1U)
#define TCP_PORT_COUNT 16384U
#define TCP_PORT_GROUPS (TCP_PORT_COUNT / 8U)
#define TCP_REUSE_DELAY 60000U
#define TCP_TX_TIMEOUT 15000U
enum { TCP_FREE, TCP_CONFIGURING, TCP_RESOLVING, TCP_ROUTING, TCP_SYN_SENT, TCP_ESTABLISHED, TCP_FAILED };
struct TcpContext {
    int id, state, error, eof, active, dns_token, ack_pending, syn_sent, fin_pending;
    u8 peer[4], local[4], mac[6];
    char host[256];
    u8 receive_scale, peer_scale;
    u16 local_port, peer_port, mss;
    u32 advertised, advertised_edge, last_ack, peer_window, credit, window_seq, window_ack;
    u32 isn, una, seq, ack, started, timeout, last_tx, rto, tx_started;
    u32 route_retry, fin_seq;
    usize rx_head, rx_used, rx_pending, rx_capacity, heap_bytes, tx_len, flight;
    u8 *rx_data, *rx_map;
    void (*release)(void*);
    u8 rx[TCP_RX_CAPACITY], tx[NET_TCP_SEND_MAX];
};
struct TcpClosed {
    int used, acknowledged, aborted, ack_pending;
    u8 peer[4], local[4], mac[6];
    u16 local_port, peer_port;
    u32 seq, ack, closed, last_tx;
};
static struct TcpContext tcp_contexts[NET_TCP_SOCKETS];
static struct TcpClosed tcp_closed[NET_TCP_SOCKETS];
/* Quarantine groups of eight ports: bounded 8.25 KiB instead of an 80 KiB
   per-port table. A recently closed port also delays its seven neighbours. */
static u32 tcp_port_closed[TCP_PORT_GROUPS];
static u8 tcp_port_used[TCP_PORT_GROUPS / 8U];
static u32 tcp_generation, tcp_closed_cursor, tcp_fallback_ms;
static u32 tcp_challenge_start, tcp_challenge_count;
static net_u64 tcp_isn_key[2];
static int tcp_isn_keyed;
static u32 (*tcp_clock)(void);
static void* (*tcp_allocate)(usize);
static void (*tcp_release)(void*);
static usize tcp_heap_bytes;
static u32 tcp_grant_budget,tcp_service_cursor;
static int tcp_legacy_socket;
static u32 tcp_now(void) { return tcp_clock ? tcp_clock() : tcp_fallback_ms; }
static void tcp_delay(void) { drv_delay_us(1000); tcp_fallback_ms++; }
static int tcp_before(u32 a,u32 b) { return (int)(a-b)<0; }
/* RFC 6528: 4 us clock plus a keyed hash of the tuple under a boot secret. */
static u32 tcp_isn(const u8 local[4],u16 local_port,const u8 peer[4],u16 peer_port,u32 now) {
    if(!tcp_isn_keyed){tcp_isn_key[0]=net_random64();tcp_isn_key[1]=net_random64();tcp_isn_keyed=1;}
    net_u64 m[2]={((net_u64)read_be32(local)<<32)|read_be32(peer),((net_u64)local_port<<16)|peer_port};
    return (u32)net_sip(tcp_isn_key,m,2)+now*250U;
}
static struct TcpContext* tcp_lookup(int id) {
    for(unsigned i=0;i<NET_TCP_SOCKETS;i++)
        if(id>0&&tcp_contexts[i].id==id&&tcp_contexts[i].state)return &tcp_contexts[i];
    return 0;
}
static void tcp_release_dns(struct TcpContext* c) {
    if(c->dns_token>0){dns_release(c->dns_token);c->dns_token=0;}
}
static void tcp_release_buffer(struct TcpContext* c) {
    if(c->heap_bytes) {
        c->release(c->rx_data);tcp_heap_bytes-=c->heap_bytes;c->heap_bytes=0;
    }
    c->rx_data=c->rx;c->rx_map=0;c->rx_capacity=sizeof(c->rx);
}
static void tcp_prepare_buffer(struct TcpContext* c) {
    c->rx_data=c->rx;c->rx_capacity=sizeof(c->rx);
    if(!tcp_allocate||!tcp_release)return;
    for(usize window=TCP_RECEIVE_WINDOW_MAX;window>=16384U;window/=4U) {
        usize capacity=window+8U,bytes=capacity+(capacity+7U)/8U;
        if(bytes>TCP_RECEIVE_HEAP_MAX-tcp_heap_bytes)continue;
        u8* data=tcp_allocate(bytes);if(!data)continue;
        c->rx_data=data;c->rx_capacity=capacity;c->rx_map=data+capacity;
        memory_set(c->rx_map,0,(capacity+7U)/8U);
        c->heap_bytes=bytes;c->release=tcp_release;tcp_heap_bytes+=bytes;
        c->receive_scale=TCP_RECEIVE_SCALE;return;
    }
}
static void tcp_replenish(struct TcpContext* c) {
    if(c->state!=TCP_SYN_SENT&&c->state!=TCP_ESTABLISHED)return;
    unsigned live=0,used=0,fallback_used=0;
    for(unsigned i=0;i<NET_TCP_SOCKETS;i++)if(tcp_contexts[i].state) {
        live++;used+=tcp_contexts[i].credit;
        if(!tcp_contexts[i].heap_bytes)fallback_used+=tcp_contexts[i].credit;
    }
    unsigned pool=c->heap_bytes?TCP_RECEIVE_POOL:16384U;
    unsigned target=live?pool/live:0;
    if(target>TCP_RECEIVE_WINDOW_MAX)target=TCP_RECEIVE_WINDOW_MAX;
    if((!c->active||c->state==TCP_SYN_SENT)&&target>TCP_RECEIVE_INITIAL)target=TCP_RECEIVE_INITIAL;
    if(c->state==TCP_ESTABLISHED&&!c->receive_scale&&target>65535U)target=65535U;
    unsigned free=tcp_receive_window(c->rx_capacity-(c->heap_bytes?7U:0U),c->rx_used);
    /* Leave a scale quantum of physical slack for monotonic wire rounding. */
    if(target>free)target=free;
    /* Never revoke already advertised bytes: ACK advancement consumes credit,
       keeping the promised right edge fixed until this function extends it. */
    unsigned limit=TCP_RECEIVE_POOL-NET_TCP_SOCKETS*7U;
    if(target>c->credit&&used<limit) {
        unsigned grant=target-c->credit;
        if(grant>limit-used)grant=limit-used;
        if(!c->heap_bytes&&grant>16384U-fallback_used)grant=16384U-fallback_used;
        if(grant>TCP_RECEIVE_GRANT)grant=TCP_RECEIVE_GRANT;
        if(grant>tcp_grant_budget)grant=tcp_grant_budget;
        c->credit+=grant;tcp_grant_budget-=grant;
    }
}
static int tcp_emit(const u8 peer[4],const u8 local[4],const u8 mac[6],
                    u16 source,u16 destination,u32 seq,u32 ack,u8 flags,u16 window,
                    const u8* payload,usize length,int scale) {
    u8 packet[1500];
    usize header=(flags&TCP_FLAG_SYN)?(scale>=0?28U:24U):20U;
    usize size=20U+header+length;
    if(!g_net.ready||size>sizeof(packet))return 0;
    memory_set(packet,0,20U+header);
    packet[0]=0x45;write_be16(packet+2,(u16)size);
    packet[8]=64;packet[9]=IP_PROTO_TCP;
    memory_copy(packet+12,local,4);memory_copy(packet+16,peer,4);
    write_be16(packet+10,checksum16(packet,20));
    u8* tcp=packet+20;
    write_be16(tcp,source);write_be16(tcp+2,destination);
    write_be32(tcp+4,seq);write_be32(tcp+8,ack);
    tcp[12]=(u8)((header/4U)<<4);tcp[13]=flags;write_be16(tcp+14,window);
    if(flags&TCP_FLAG_SYN){tcp[20]=2;tcp[21]=4;write_be16(tcp+22,NET_TCP_SEND_MAX);}
    if(header==28){tcp[24]=1;tcp[25]=3;tcp[26]=3;tcp[27]=(u8)scale;}
    if(length)memory_copy(tcp+header,payload,length);
    write_be16(tcp+16,tcp_checksum_ipv4(local,peer,tcp,header+length));
    /* The route was resolved once at start. Never enter blocking ARP here. */
    return send_ethernet_frame(mac,ETH_TYPE_IPV4,packet,size);
}
static int tcp_segment(struct TcpContext* c,u32 seq,u8 flags,const u8* data,usize size) {
    u32 ack=c->ack,window=c->credit;
    unsigned shift=(flags&TCP_FLAG_SYN)?0:c->receive_scale;
    u32 quantum=1U<<shift;
    if(!(flags&TCP_FLAG_SYN)&&tcp_before(ack,c->advertised_edge)) {
        u32 promised=c->advertised_edge-ack;
        u32 minimum=(promised+quantum-1U)&~(quantum-1U);
        u32 free=(u32)(c->rx_capacity-1U-c->rx_used);
        if(minimum>free) {
            /* With a full buffer a scaled ACK may need to lag by <8 bytes.
               Releasing application data immediately makes the exact ACK safe.
               This avoids both revoking wire credit and promising absent RAM. */
            ack-=((ack-c->last_ack)&(quantum-1U));
            window=c->advertised_edge-ack;
        } else if(window<minimum)window=minimum;
    }
    window>>=shift;if(window>65535U)window=65535U;
    if(flags&TCP_FLAG_ACK)c->ack_pending=1;
    int sent=tcp_emit(c->peer,c->local,c->mac,c->local_port,c->peer_port,
                     seq,ack,flags,(u16)window,data,size,
                     c->heap_bytes?(int)TCP_RECEIVE_SCALE:-1);
    if(sent) {
        c->advertised=window<<shift;
        if(flags&TCP_FLAG_ACK) {
            c->last_ack=ack;c->advertised_edge=ack+c->advertised;
            u32 remaining=tcp_before(c->ack,c->advertised_edge)?c->advertised_edge-c->ack:0;
            if(c->credit<remaining)c->credit=remaining;
            c->ack_pending=ack!=c->ack;
        }
    }
    return sent;
}
static void tcp_fail(struct TcpContext* c) {
    tcp_release_dns(c);c->state=TCP_FAILED;c->error=NET_TRANSPORT_IO;
}
/* RFC 5961 section 7: bound challenge/duplicate ACKs to 10 per second globally. */
static void tcp_challenge(struct TcpContext* c) {
    u32 now=tcp_now();
    if((u32)(now-tcp_challenge_start)>=1000U){tcp_challenge_start=now;tcp_challenge_count=0;}
    if(tcp_challenge_count<10U&&tcp_segment(c,c->seq,TCP_FLAG_ACK,0,0))tcp_challenge_count++;
}
static void tcp_setup(struct TcpContext* c,u32 now) {
    if((u32)(now-c->started)>=c->timeout){tcp_fail(c);return;}
    if(c->state==TCP_CONFIGURING) {
        int ready=net_ensure_ipv4();if(!ready)return;
        if(ready<0){tcp_fail(c);return;}
        memory_copy(c->local,g_net.ip,4);
        c->state=TCP_ROUTING;c->route_retry=now-250U;
        if(!parse_ipv4_string(c->host,c->peer)) {
            c->dns_token=dns_begin(c->host);
            if(c->dns_token<0) {
                int error=c->dns_token==-2?NET_TRANSPORT_BUSY:NET_TRANSPORT_INVALID;
                tcp_fail(c);c->error=error;return;
            }
            c->state=TCP_RESOLVING;
        }
        c->host[0]=0;
    }
    if(c->state==TCP_RESOLVING) {
        int rc=dns_poll(c->dns_token,c->peer);if(rc==2)return;
        tcp_release_dns(c);if(rc){tcp_fail(c);return;}
        c->state=TCP_ROUTING;c->route_retry=now-250U;
    }
    if(c->state!=TCP_ROUTING||(u32)(now-c->route_retry)<250U)return;
    c->route_retry=now;
    if(!resolve_arp(c->peer,c->mac,0))return;
    c->isn=tcp_isn(c->local,c->local_port,c->peer,c->peer_port,now);
    c->una=c->isn;c->seq=c->isn+1U;c->state=TCP_SYN_SENT;c->rto=500;
    tcp_replenish(c);
    if(tcp_segment(c,c->isn,TCP_FLAG_SYN,0,0)){c->syn_sent=1;c->last_tx=now;}
}
static void tcp_service(void) {
    u32 now=tcp_now();
    tcp_grant_budget=TCP_RECEIVE_POLL_GRANT;
    unsigned first=tcp_service_cursor%NET_TCP_SOCKETS;
    unsigned turn;
    for(turn=0;turn<NET_TCP_SOCKETS;turn++) {
        if(turn&&net_poll_slice_expired(now,tcp_now()))break;
        unsigned i=(first+turn)%NET_TCP_SOCKETS;
        tcp_service_cursor=(i+1U)%NET_TCP_SOCKETS;
        struct TcpContext* c=&tcp_contexts[i];
        if(c->state==TCP_CONFIGURING||c->state==TCP_RESOLVING||c->state==TCP_ROUTING)tcp_setup(c,now);
        tcp_replenish(c);
        u32 remaining=tcp_before(c->ack,c->advertised_edge)?c->advertised_edge-c->ack:0;
        if(c->state==TCP_ESTABLISHED&&(c->ack_pending||
           (!c->eof&&tcp_window_needs_update(remaining,c->credit))))
            tcp_segment(c,c->seq,TCP_FLAG_ACK,0,0);
        if(c->state==TCP_SYN_SENT) {
            if((u32)(now-c->started)>=c->timeout){tcp_fail(c);continue;}
            if(!c->syn_sent||(u32)(now-c->last_tx)>=c->rto) {
                if(tcp_segment(c,c->isn,TCP_FLAG_SYN,0,0)) {
                    if(c->syn_sent&&c->rto<4000)c->rto*=2;
                    c->syn_sent=1;c->last_tx=now;
                }
            }
        } else if(c->state==TCP_ESTABLISHED&&c->tx_len) {
            if((u32)(now-c->tx_started)>=TCP_TX_TIMEOUT){tcp_fail(c);continue;}
            if(c->flight) {
                if((u32)(now-c->last_tx)>=c->rto) {
                    if(tcp_segment(c,c->una,TCP_FLAG_ACK|TCP_FLAG_PSH,c->tx,c->flight)) {
                        c->last_tx=now;if(c->rto<4000)c->rto*=2;
                    }
                }
            } else if(c->peer_window) {
                usize n=c->tx_len;if(n>c->mss)n=c->mss;if(n>c->peer_window)n=c->peer_window;
                if(tcp_segment(c,c->seq,TCP_FLAG_ACK|TCP_FLAG_PSH,c->tx,n)) {
                    c->flight=n;c->seq+=(u32)n;c->last_tx=now;c->rto=500;
                }
            } else if((u32)(now-c->last_tx)>=1000U) {
                if(tcp_segment(c,c->seq-1U,TCP_FLAG_ACK,0,0))c->last_tx=now;
            }
        }
        struct TcpClosed* t=&tcp_closed[i];
        if(t->used) {
            if((u32)(now-t->closed)>=TCP_REUSE_DELAY)t->used=0;
            else if(t->ack_pending) {
                if(tcp_emit(t->peer,t->local,t->mac,t->local_port,t->peer_port,
                    t->seq,t->ack,TCP_FLAG_ACK,0,0,0,-1))t->ack_pending=0;
            }
            if(t->used&&!t->aborted&&!t->acknowledged&&(u32)(now-t->closed)<TCP_TX_TIMEOUT&&(u32)(now-t->last_tx)>=1000U) {
                if(tcp_emit(t->peer,t->local,t->mac,t->local_port,t->peer_port,
                         t->seq-1U,t->ack,TCP_FLAG_FIN|TCP_FLAG_ACK,0,0,0,-1))t->last_tx=now;
            }
        }
    }
    if(turn==NET_TCP_SOCKETS)tcp_service_cursor=(first+1U)%NET_TCP_SOCKETS;
}
static void tcp_receive_data(struct TcpContext* c,u32 seq,const u8* data,usize bytes) {
    if(tcp_before(seq,c->ack)) {
        u32 skip=c->ack-seq;if(skip>bytes)skip=(u32)bytes;
        data+=skip;bytes-=skip;seq+=skip;
    }
    if(!bytes||tcp_before(seq,c->ack))return;
    u32 offset=seq-c->ack;
    u32 window=tcp_before(c->ack,c->advertised_edge)?c->advertised_edge-c->ack:0;
    if(offset>=window)return;
    if(bytes>window-offset)bytes=window-offset;
    if(c->fin_pending) {
        if(!tcp_before(seq,c->fin_seq))return;
        if(bytes>c->fin_seq-seq)bytes=c->fin_seq-seq;
    }
    /* Ordered traffic needs only a ring copy. Keep bitmap handling for gaps
       and overlaps so retransmissions cannot overwrite first-arriving bytes. */
    if(!c->rx_map||(!offset&&!c->rx_pending)) {
        if(!offset&&!tcp_ring_write(c->rx_data,c->rx_capacity,c->rx_head,c->rx_used,data,bytes)) {
            c->rx_used+=bytes;c->ack+=(u32)bytes;c->credit-=(u32)bytes;
        }
        return;
    }
    /* Bitmap positions share the data ring: gaps cost no second payload copy,
       overlapping retransmissions retain the first received byte. */
    usize tail=c->rx_head+c->rx_used;if(tail>=c->rx_capacity)tail-=c->rx_capacity;
    usize at=tail+offset;if(at>=c->rx_capacity)at-=c->rx_capacity;
    for(usize n=0;n<bytes;n++) {
        u8 mask=(u8)(1U<<(at&7U));
        if(!(c->rx_map[at>>3]&mask)){c->rx_data[at]=data[n];c->rx_map[at>>3]|=mask;c->rx_pending++;}
        if(++at==c->rx_capacity)at=0;
    }
    while(c->rx_map[tail>>3]&(1U<<(tail&7U))) {
        c->rx_map[tail>>3]&=(u8)~(1U<<(tail&7U));
        c->rx_pending--;c->rx_used++;c->ack++;c->credit--;
        if(++tail==c->rx_capacity)tail=0;
        if(c->fin_pending&&c->ack==c->fin_seq)break;
    }
}
static void process_tcp(const u8* ipv4,usize ip_len,const u8 src[4],const u8 dst[4]) {
    usize ihl=(ipv4[0]&15U)*4U;
    if(ihl<20U||ip_len<ihl+20U||(read_be16(ipv4+6)&0x3fffU))return;
    const u8* p=ipv4+ihl;usize length=ip_len-ihl,header=(p[12]>>4)*4U;
    if(header<20U||header>length)return;
    if(tcp_checksum_ipv4(src,dst,p,length)){g_net.rx_errors++;return;}
    u16 source=read_be16(p),destination=read_be16(p+2);
    u32 seq=read_be32(p+4),ack=read_be32(p+8);u8 flags=p[13];
    usize bytes=length-header;const u8* data=p+header;
    struct TcpContext* c=0;
    for(unsigned i=0;i<NET_TCP_SOCKETS;i++) {
        struct TcpContext* candidate=&tcp_contexts[i];
        if(candidate->state&&candidate->local_port==destination&&candidate->peer_port==source&&
           bytes_equal(candidate->peer,src,4)&&bytes_equal(candidate->local,dst,4)){c=candidate;break;}
    }
    if(!c) {
        for(unsigned i=0;i<NET_TCP_SOCKETS;i++) {
            struct TcpClosed* t=&tcp_closed[i];
            if(!t->used||t->local_port!=destination||t->peer_port!=source||
               !bytes_equal(t->peer,src,4)||!bytes_equal(t->local,dst,4))continue;
            /* Only an exact RST ends quarantine early (RFC 5961 section 3). */
            if(flags&TCP_FLAG_RST) {
                if((seq==t->ack&&(!t->aborted||t->ack))||
                   (t->aborted&&(flags&TCP_FLAG_ACK)&&ack==t->seq))t->used=0;
                return;
            }
            if(t->aborted) {
                if((flags&(TCP_FLAG_SYN|TCP_FLAG_ACK))==(TCP_FLAG_SYN|TCP_FLAG_ACK)&&ack==t->seq)
                    tcp_emit(t->peer,t->local,t->mac,t->local_port,t->peer_port,ack,0,TCP_FLAG_RST,0,0,0,-1);
                return;
            }
            if((flags&TCP_FLAG_FIN)&&seq+(u32)bytes==t->ack)t->ack++;
            if(flags&TCP_FLAG_FIN)
                t->ack_pending=!tcp_emit(t->peer,t->local,t->mac,t->local_port,t->peer_port,t->seq,t->ack,TCP_FLAG_ACK,0,0,0,-1);
            if((flags&TCP_FLAG_ACK)&&ack==t->seq)t->acknowledged=1;
            return;
        }
        return;
    }
    if(c->state!=TCP_SYN_SENT&&c->state!=TCP_ESTABLISHED)return;
    if(c->state==TCP_SYN_SENT) {
        if(!c->syn_sent)return;
        if((flags&TCP_FLAG_RST)&&(flags&TCP_FLAG_ACK)&&ack==c->seq){tcp_fail(c);return;}
        if((flags&(TCP_FLAG_SYN|TCP_FLAG_ACK|TCP_FLAG_RST))!=(TCP_FLAG_SYN|TCP_FLAG_ACK)||ack!=c->seq)return;
        c->ack=seq+1U;c->una=ack;c->peer_window=read_be16(p+14);c->mss=536;
        int scaling=0;
        for(usize n=20;n<header;) {
            u8 kind=p[n];if(!kind)break;if(kind==1){n++;continue;}
            if(n+1>=header||p[n+1]<2||n+p[n+1]>header)break;
            if(kind==2&&p[n+1]==4){u16 mss=read_be16(p+n+2);if(mss)c->mss=mss>NET_TCP_SEND_MAX?NET_TCP_SEND_MAX:mss;}
            if(kind==3&&p[n+1]==3&&c->heap_bytes){scaling=1;c->peer_scale=p[n+2]>14?14:p[n+2];}
            n+=p[n+1];
        }
        if(!scaling)c->receive_scale=c->peer_scale=0;
        c->advertised_edge=c->ack+c->advertised;c->last_ack=c->ack;
        c->window_seq=seq;c->window_ack=ack;
        c->state=TCP_ESTABLISHED;c->rto=500;
        tcp_segment(c,c->seq,TCP_FLAG_ACK,0,0);return;
    }
    if(flags&TCP_FLAG_RST) {
        if(seq==c->ack)tcp_fail(c);else tcp_challenge(c);
        return;
    }
    /* A retransmitted SYN-ACK means our final handshake ACK was lost. */
    if(flags&TCP_FLAG_SYN){tcp_challenge(c);return;}
    if(!(flags&TCP_FLAG_ACK))return;
    u32 window=tcp_before(c->ack,c->advertised_edge)?c->advertised_edge-c->ack:0;
    u32 segment_length=(u32)bytes+!!(flags&TCP_FLAG_FIN);
    int acceptable=!segment_length?
        (window?(!tcp_before(seq,c->ack)&&tcp_before(seq,c->ack+window)):seq==c->ack):
        (window&&((!tcp_before(seq,c->ack)&&tcp_before(seq,c->ack+window))||
         (!tcp_before(seq+segment_length-1U,c->ack)&&tcp_before(seq+segment_length-1U,c->ack+window))));
    if(!acceptable){tcp_challenge(c);return;}
    if(tcp_before(c->seq,ack)){tcp_challenge(c);return;}
    if(!tcp_before(ack,c->una)&&(tcp_before(c->window_seq,seq)||
       (c->window_seq==seq&&!tcp_before(ack,c->window_ack)))) {
        c->peer_window=(u32)read_be16(p+14)<<c->peer_scale;c->window_seq=seq;c->window_ack=ack;
    }
    if(tcp_before(c->una,ack)&&!tcp_before(c->seq,ack)) {
        usize n=(u32)(ack-c->una);
        if(n<=c->flight&&n<=c->tx_len) {
            memory_move(c->tx,c->tx+n,c->tx_len-n);c->tx_len-=n;c->flight-=n;c->una=ack;
            c->tx_started=tcp_now();c->last_tx=tcp_now();c->rto=500;
        }
    }
    if(c->eof){if(bytes||(flags&TCP_FLAG_FIN))tcp_segment(c,c->seq,TCP_FLAG_ACK,0,0);return;}
    u32 end=seq+(u32)bytes;
    if((flags&TCP_FLAG_FIN)&&!tcp_before(end,c->ack)&&tcp_before(end,c->ack+window)) {
        if(!c->fin_pending||tcp_before(end,c->fin_seq)){c->fin_seq=end;c->fin_pending=1;}
    }
    if(bytes)tcp_receive_data(c,seq,data,bytes);
    if(c->fin_pending&&c->fin_seq==c->ack) {
        c->ack++;if(c->credit)c->credit--;c->eof=1;c->fin_pending=0;
    }
    if(bytes||(flags&TCP_FLAG_FIN))tcp_segment(c,c->seq,TCP_FLAG_ACK,0,0);
}
static int tcp_allocate_port(u32 now) {
    /* RFC 6056 algorithm 1: random start, then probe past busy/quarantined ports. */
    unsigned start=(unsigned)net_random32();
    for(unsigned n=0;n<TCP_PORT_COUNT;n++) {
        unsigned p=(start+n)&(TCP_PORT_COUNT-1U);int busy=0;
        unsigned group=p/8U;
        for(unsigned i=0;i<NET_TCP_SOCKETS;i++)
            if(tcp_contexts[i].state&&tcp_contexts[i].local_port==49152U+p)busy=1;
        if(!busy&&(!(tcp_port_used[group/8U]&(1U<<(group%8U)))||
           (u32)(now-tcp_port_closed[group])>=TCP_REUSE_DELAY))return (int)(49152U+p);
    }
    return NET_TRANSPORT_LIMIT;
}
static int tcp_socket_start(const char* host,u16 port,u32 timeout) {
    if(!port_host_mode()||!g_net.ready||!host||!*host||!port)return NET_TRANSPORT_INVALID;
    usize host_length=0;while(host_length<256U&&host[host_length])host_length++;
    if(host_length==256U)return NET_TRANSPORT_INVALID;
    struct TcpContext* c=0;
    for(unsigned i=0;i<NET_TCP_SOCKETS;i++)if(!tcp_contexts[i].state){c=&tcp_contexts[i];break;}
    if(!c)return NET_TRANSPORT_LIMIT;
    u32 now=tcp_now();int source=tcp_allocate_port(now);if(source<0)return source;
    memory_set(c,0,sizeof(*c));
    tcp_generation=(tcp_generation+1U)&0x7fffffffU;if(!tcp_generation)tcp_generation=1;
    c->id=(int)tcp_generation;c->state=TCP_CONFIGURING;c->local_port=(u16)source;c->peer_port=port;
    memory_copy(c->host,host,host_length+1U);c->started=now;
    c->timeout=timeout?timeout:8000U;if(c->timeout>60000U)c->timeout=60000U;
    tcp_prepare_buffer(c);tcp_grant_budget=TCP_RECEIVE_INITIAL;
    tcp_setup(c,now);
    if(c->state==TCP_FAILED&&(c->error==NET_TRANSPORT_BUSY||c->error==NET_TRANSPORT_INVALID)) {
        int error=c->error;tcp_release_buffer(c);memory_set(c,0,sizeof(*c));return error;
    }
    return c->id;
}
static int tcp_socket_poll(int id) {
    net_poll();struct TcpContext* c=tcp_lookup(id);if(!c)return NET_TRANSPORT_OWNER;
    return c->state==TCP_ESTABLISHED?0:c->state==TCP_FAILED?c->error:2;
}
static int tcp_socket_send(int id,const void* data,usize size) {
    if(!data||!size||size>NET_TCP_SEND_MAX)return NET_TRANSPORT_INVALID;
    net_poll();struct TcpContext* c=tcp_lookup(id);if(!c)return NET_TRANSPORT_OWNER;
    if(c->state==TCP_FAILED)return c->error;
    if(c->state!=TCP_ESTABLISHED||c->tx_len)return 2;
    if(c->eof)return NET_TRANSPORT_IO;
    memory_copy(c->tx,data,size);c->tx_len=size;c->tx_started=tcp_now();c->active=1;
    tcp_service();return 0;
}
static int tcp_socket_recv(int id,void* data,usize capacity,usize* size,u32 timeout) {
    if(size)*size=0;
    if(!data||!capacity||!size)return NET_TRANSPORT_INVALID;
    if(timeout>60000U)timeout=60000U;
    struct TcpContext* selected=tcp_lookup(id);
    if(selected)selected->active=1;
    for(u32 waited=0;;waited++) {
        net_poll();struct TcpContext* c=tcp_lookup(id);if(!c)return NET_TRANSPORT_OWNER;
        if(c->rx_used) {
            *size=tcp_ring_read(c->rx_data,c->rx_capacity,&c->rx_head,c->rx_used,data,capacity);
            c->rx_used-=*size;
            tcp_replenish(c);
            u32 remaining=tcp_before(c->ack,c->advertised_edge)?c->advertised_edge-c->ack:0;
            if(c->ack_pending||(!c->eof&&tcp_window_needs_update(remaining,c->credit)))
                tcp_segment(c,c->seq,TCP_FLAG_ACK,0,0);
            return 0;
        }
        if(c->state==TCP_FAILED)return c->error;
        if(c->eof)return 1;
        if(waited>=timeout)return 2;
        tcp_delay();
    }
}
static int tcp_socket_close(int id) {
    struct TcpContext* c=tcp_lookup(id);if(!c)return NET_TRANSPORT_OWNER;
    tcp_release_dns(c);
    u32 now=tcp_now();unsigned group=(c->local_port-49152U)/8U;
    tcp_port_used[group/8U]|=(u8)(1U<<(group%8U));tcp_port_closed[group]=now;
    if(c->state==TCP_ESTABLISHED&&!c->tx_len&&!c->rx_used) {
        struct TcpClosed* t=&tcp_closed[tcp_closed_cursor++%NET_TCP_SOCKETS];
        memory_set(t,0,sizeof(*t));t->used=1;
        memory_copy(t->peer,c->peer,4);memory_copy(t->local,c->local,4);memory_copy(t->mac,c->mac,6);
        t->local_port=c->local_port;t->peer_port=c->peer_port;t->seq=c->seq+1U;t->ack=c->ack;
        t->closed=t->last_tx=now;
        if(!tcp_emit(t->peer,t->local,t->mac,t->local_port,t->peer_port,c->seq,t->ack,TCP_FLAG_FIN|TCP_FLAG_ACK,0,0,0,-1))
            t->last_tx=now-1000U;
    } else if(c->state==TCP_ESTABLISHED||c->syn_sent) {
        if(c->state==TCP_ESTABLISHED)tcp_segment(c,c->seq,TCP_FLAG_RST|TCP_FLAG_ACK,0,0);
        struct TcpClosed* t=&tcp_closed[tcp_closed_cursor++%NET_TCP_SOCKETS];
        memory_set(t,0,sizeof(*t));t->used=t->aborted=1;
        memory_copy(t->peer,c->peer,4);memory_copy(t->local,c->local,4);memory_copy(t->mac,c->mac,6);
        t->local_port=c->local_port;t->peer_port=c->peer_port;t->seq=c->seq;t->ack=c->ack;t->closed=now;
    }
    /* Cancelled SYNs need no wait. Their port is quarantined against late SYN-ACKs. */
    tcp_release_buffer(c);memory_set(c,0,sizeof(*c));return 0;
}
static void tcp_set_clock(u32 (*clock)(void)){tcp_clock=clock;}
static void tcp_set_memory(void* (*allocate)(usize),void (*release)(void*)) {
    tcp_allocate=allocate;tcp_release=release;
}
static void tcp_reset(void) {
    for(unsigned i=0;i<NET_TCP_SOCKETS;i++) {
        tcp_release_dns(&tcp_contexts[i]);tcp_release_buffer(&tcp_contexts[i]);
    }
    memory_set(tcp_contexts,0,sizeof(tcp_contexts));
    memory_set(tcp_closed,0,sizeof(tcp_closed));tcp_legacy_socket=0;
}
static int tcp_socket_drain(int id) {
    int rc=tcp_socket_poll(id);if(rc)return rc;
    struct TcpContext* c=tcp_lookup(id);return c->tx_len?2:0;
}
const struct NetTcpDriverApi* net_tcp_api(void) {
    static const struct NetTcpDriverApi api={3,sizeof(api),tcp_set_clock,tcp_socket_start,
        tcp_socket_poll,tcp_socket_send,tcp_socket_recv,tcp_socket_close,tcp_socket_drain,tcp_set_memory,dns_config};
    return &api;
}
#endif
