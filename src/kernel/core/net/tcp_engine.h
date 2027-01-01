#ifndef SDOS_TCP_ENGINE_H
#define SDOS_TCP_ENGINE_H
#include "tcp_driver.h"
#include "poll_budget.h"

#define TCP_RX_CAPACITY (TCP_RECEIVE_FALLBACK + 1U)
#define TCP_PORT_COUNT 16384U
#define TCP_PORT_GROUPS (TCP_PORT_COUNT / 8U)
#define TCP_REUSE_DELAY 60000U
#define TCP_TX_TIMEOUT 15000U
#define TCP_TX_RING 65536U                    /* allocated when a sender gets ahead */
#define TCP_TX_HEAP_MAX (4U * 1024U * 1024U)
#define TCP_TX_BURST 16U                      /* segments per connection per service */
#define TCP_SERVER_WINDOW 65536U
#define TCP_HALF_OPEN_MAX 32U                 /* unanswered SYNs, all listeners */
#define TCP_BACKLOG_MAX 32U                   /* connections waiting for accept */
#define TCP_HANDSHAKE_TIMEOUT 15000U
#define TCP_KEEPALIVE_IDLE 60000U
#define TCP_IDLE_CREDIT 1000U                 /* then a window no longer counts against the pool */
#define TCP_KEEPALIVE_EVERY 15000U
#define TCP_KEEPALIVE_LIMIT 180000U
enum { TCP_FREE, TCP_CONFIGURING, TCP_RESOLVING, TCP_ROUTING, TCP_SYN_SENT, TCP_ESTABLISHED, TCP_FAILED,
       TCP_LISTENING, TCP_SYN_RECEIVED };
/* Half-close: a FIN is wanted once the queue is empty, was sent (seq is past it), was acknowledged. */
enum { TCP_FIN_NONE, TCP_FIN_WANTED, TCP_FIN_SENT, TCP_FIN_ACKNOWLEDGED };
struct TcpContext {
    struct TcpContext *next, *port_next, *id_next;   /* next: heap contexts only */
    int id, state, error, eof, active, dns_token, ack_pending, syn_sent, fin_pending;
    u8 peer[4], local[4], mac[6];
    char host[256];
    u8 receive_scale, peer_scale;
    u16 local_port, peer_port, mss;
    u32 advertised, advertised_edge, last_ack, peer_window, credit, window_seq, window_ack;
    u32 isn, una, seq, ack, started, timeout, last_tx, rto, tx_started;
    u32 route_retry, fin_seq;
    int finish; /* our own FIN: see enum below */
    /* Server side: parent is the listener. An orphan has no user any more: it
       sends what is still queued, then its FIN, or is only waiting to be freed. */
    int server, accepted, orphan, parent;
    u32 heard;
    /* Sender: tx_len bytes are queued from una on; flight of them were sent at
       least once and sent (<= flight) since the last timeout. */
    u32 cwnd, ssthresh, recover, rtt_seq, rtt_at, srtt, rttvar;
    unsigned duplicates; int recovering, rtt_timing;
    usize rx_head, rx_used, rx_pending, rx_capacity, heap_bytes, tx_len, flight;
    usize sent, tx_head, tx_capacity, tx_heap;
    u8 *rx_data, *rx_map, *tx_data;
    void (*release)(void*);
    u8 rx[TCP_RX_CAPACITY], tx[NET_TCP_SEND_MAX];
};
struct TcpClosed {
    int used, acknowledged, aborted, ack_pending;
    u8 peer[4], local[4], mac[6];
    u16 local_port, peer_port;
    u32 seq, ack, closed, last_tx;
    struct TcpClosed* next;
};
/* The first NET_TCP_SOCKETS connections use these built-in contexts, which
   need no allocator. Further ones come from the kernel heap, so the number of
   connections is limited only by memory and by TCP's own port space: 16384
   local ports for each remote address and port. */
static struct TcpContext tcp_contexts[NET_TCP_SOCKETS];
static struct TcpClosed tcp_closed[NET_TCP_SOCKETS];
#define TCP_HASH 256U
#define TCP_CLOSED_EXTRA_MAX 4096U /* TIME-WAIT memory, not a connection limit */
static struct TcpContext *tcp_extra,*tcp_cursor,*tcp_by_port[TCP_HASH],*tcp_by_id[TCP_HASH];
static struct TcpClosed *tcp_closed_extra;static u32 tcp_closed_extras;
/* Quarantine groups of eight ports: bounded 8.25 KiB instead of an 80 KiB
   per-port table. A recently closed port also delays its seven neighbours. */
static u32 tcp_port_closed[TCP_PORT_GROUPS];
static u8 tcp_port_used[TCP_PORT_GROUPS / 8U];
static u32 tcp_generation, tcp_closed_cursor, tcp_closed_service, tcp_fallback_ms;
static u32 tcp_challenge_start, tcp_challenge_count;
static net_u64 tcp_isn_key[2];
static int tcp_isn_keyed;
static u32 (*tcp_clock)(void);
static void* (*tcp_allocate)(usize);
static void (*tcp_release)(void*);
static usize tcp_heap_bytes, tcp_tx_heap_bytes;
static int tcp_reap;                          /* some context is an orphan */
static u8 tcp_scratch[NET_TCP_SEND_MAX];
static const u8* tcp_frame_mac;               /* sender of the frame in process_tcp */
static u32 tcp_grant_budget;
static int tcp_legacy_socket;
static u32 tcp_now(void) { return tcp_clock ? tcp_clock() : tcp_fallback_ms; }
static void tcp_delay(void) { drv_delay_us(1000); tcp_fallback_ms++; }
static int tcp_before(u32 a,u32 b) { return (int)(a-b)<0; }
/* Elapsed time that never wraps: a timestamp newer than now counts as 0 ms,
   not 49 days, which would time out a healthy connection at once. */
static u32 tcp_since(u32 now,u32 then) { return tcp_before(now,then)?0:now-then; }
static struct TcpContext* tcp_after(struct TcpContext* c) {
    if(c>=tcp_contexts&&c<tcp_contexts+NET_TCP_SOCKETS-1)return c+1;
    return c==tcp_contexts+NET_TCP_SOCKETS-1?tcp_extra:c->next;
}
#define TCP_EACH(c) for(struct TcpContext* c=tcp_contexts;c;c=tcp_after(c))
static struct TcpContext* tcp_port_first(u16 port) {
    struct TcpContext* c=tcp_by_port[port%TCP_HASH];while(c&&c->local_port!=port)c=c->port_next;return c;
}
static struct TcpContext* tcp_port_more(struct TcpContext* c) {
    u16 port=c->local_port;do c=c->port_next;while(c&&c->local_port!=port);return c;
}
static void tcp_link_port(struct TcpContext* c) {
    struct TcpContext** p=&tcp_by_port[c->local_port%TCP_HASH];c->port_next=*p;*p=c;
}
static void tcp_unlink_port(struct TcpContext* c) {
    struct TcpContext** p=&tcp_by_port[c->local_port%TCP_HASH];
    while(*p&&*p!=c)p=&(*p)->port_next;
    if(*p)*p=c->port_next;
    c->port_next=0;
}
static void tcp_link(struct TcpContext* c) {
    tcp_link_port(c);struct TcpContext** p=&tcp_by_id[(u32)c->id%TCP_HASH];c->id_next=*p;*p=c;
}
static struct TcpContext* tcp_new_context(void) {
    for(unsigned i=0;i<NET_TCP_SOCKETS;i++)if(!tcp_contexts[i].state)return &tcp_contexts[i];
    return tcp_allocate&&tcp_release?tcp_allocate(sizeof(struct TcpContext)):0;
}
/* After this c is invalid (heap) or free for reuse (built in). */
static void tcp_free_context(struct TcpContext* c) {
    tcp_unlink_port(c);
    struct TcpContext** p=&tcp_by_id[(u32)c->id%TCP_HASH];while(*p&&*p!=c)p=&(*p)->id_next;if(*p)*p=c->id_next;
    if(c>=tcp_contexts&&c<tcp_contexts+NET_TCP_SOCKETS){memory_set(c,0,sizeof(*c));return;}
    if(tcp_cursor==c)tcp_cursor=tcp_after(c);
    for(p=&tcp_extra;*p&&*p!=c;)p=&(*p)->next;
    if(*p)*p=c->next;
    tcp_release(c);
}
static struct TcpClosed* tcp_new_closed(void) {
    for(unsigned i=0;i<NET_TCP_SOCKETS;i++) {
        struct TcpClosed* t=&tcp_closed[tcp_closed_cursor++%NET_TCP_SOCKETS];if(!t->used)return t;
    }
    struct TcpClosed* t=tcp_allocate&&tcp_release&&tcp_closed_extras<TCP_CLOSED_EXTRA_MAX?tcp_allocate(sizeof(*t)):0;
    if(!t)return &tcp_closed[tcp_closed_cursor++%NET_TCP_SOCKETS]; /* oldest */
    memory_set(t,0,sizeof(*t));t->next=tcp_closed_extra;tcp_closed_extra=t;tcp_closed_extras++;return t;
}
static void tcp_clear_closed(struct TcpClosed* t) {struct TcpClosed* next=t->next;memory_set(t,0,sizeof(*t));t->next=next;}
static struct TcpClosed* tcp_closed_after(struct TcpClosed* t) {
    if(t>=tcp_closed&&t<tcp_closed+NET_TCP_SOCKETS-1)return t+1;
    return t==tcp_closed+NET_TCP_SOCKETS-1?tcp_closed_extra:t->next;
}
static int tcp_host_port(u16 port) {
    if(tcp_port_first(port))return 1;
    for(struct TcpClosed* t=tcp_closed;t;t=tcp_closed_after(t))if(t->used&&t->local_port==port)return 1;
    return 0;
}
static int tcp_any(void) {TCP_EACH(c)if(c->state&&c->state!=TCP_LISTENING)return 1;return 0;}
/* RFC 6528: 4 us clock plus a keyed hash of the tuple under a boot secret. */
static u32 tcp_isn(const u8 local[4],u16 local_port,const u8 peer[4],u16 peer_port,u32 now) {
    if(!tcp_isn_keyed){tcp_isn_key[0]=net_random64();tcp_isn_key[1]=net_random64();tcp_isn_keyed=1;}
    net_u64 m[2]={((net_u64)read_be32(local)<<32)|read_be32(peer),((net_u64)local_port<<16)|peer_port};
    return (u32)net_sip(tcp_isn_key,m,2)+now*250U;
}
static struct TcpContext* tcp_lookup(int id) {
    if(id>0)for(struct TcpContext* c=tcp_by_id[(u32)id%TCP_HASH];c;c=c->id_next)
        if(c->id==id&&c->state&&!c->orphan)return c;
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
    if(c->tx_heap){tcp_release(c->tx_data);tcp_tx_heap_bytes-=c->tx_heap;c->tx_heap=0;}
    c->tx_data=c->tx;c->tx_capacity=sizeof(c->tx);c->tx_head=0;
}
static void tcp_prepare_buffer(struct TcpContext* c,usize largest) {
    c->tx_data=c->tx;c->tx_capacity=sizeof(c->tx);
    c->rx_data=c->rx;c->rx_capacity=sizeof(c->rx);
    if(!tcp_allocate||!tcp_release)return;
    for(usize window=largest;window>=16384U;window/=4U) {
        usize capacity=window+8U,bytes=capacity+(capacity+7U)/8U;
        /* The budget only limits the generous sizes: every connection may
           have a 16 KiB buffer while there is memory. */
        if(window>16384U&&(tcp_heap_bytes>TCP_RECEIVE_HEAP_MAX||bytes>TCP_RECEIVE_HEAP_MAX-tcp_heap_bytes))continue;
        u8* data=tcp_allocate(bytes);if(!data)continue;
        c->rx_data=data;c->rx_capacity=capacity;c->rx_map=data+capacity;
        memory_set(c->rx_map,0,(capacity+7U)/8U);
        c->heap_bytes=bytes;c->release=tcp_release;tcp_heap_bytes+=bytes;
        c->receive_scale=TCP_RECEIVE_SCALE;return;
    }
}
struct TcpTotals {unsigned live,used,fallback_used;};
static struct TcpTotals tcp_totals(void) {
    struct TcpTotals t={0,0,0};
    u32 now=tcp_now();
    TCP_EACH(c)if(c->state&&c->state!=TCP_LISTENING) {
        t.live++;
        /* A promise is never taken back, so four finished keep-alive connections
           could hold the whole pool for good. Idle ones do not count: their own
           buffer covers what they were promised. */
        if(!c->heap_bytes)t.fallback_used+=c->credit;
        else if(c->state==TCP_ESTABLISHED&&tcp_since(now,c->heard)>=TCP_IDLE_CREDIT)continue;
        t.used+=c->credit;
    }
    return t;
}
/* t is computed once per service pass, so a pass stays linear. */
static void tcp_replenish_from(struct TcpContext* c,struct TcpTotals* t) {
    if(c->state!=TCP_SYN_SENT&&c->state!=TCP_ESTABLISHED&&c->state!=TCP_SYN_RECEIVED)return;
    unsigned live=t->live,used=t->used,fallback_used=t->fallback_used,before=c->credit;
    /* 1 MiB shared up to 256 connections, then at least 4 KiB each. */
    unsigned total=live>TCP_RECEIVE_POOL/4096U?live*4096U:TCP_RECEIVE_POOL;
    unsigned pool=c->heap_bytes?total:16384U;
    unsigned target=live?pool/live:0;
    if(target>TCP_RECEIVE_WINDOW_MAX)target=TCP_RECEIVE_WINDOW_MAX;
    if((!c->active||c->state!=TCP_ESTABLISHED)&&target>TCP_RECEIVE_INITIAL)target=TCP_RECEIVE_INITIAL;
    if(c->state==TCP_ESTABLISHED&&!c->receive_scale&&target>65535U)target=65535U;
    unsigned free=tcp_receive_window(c->rx_capacity-(c->heap_bytes?7U:0U),c->rx_used);
    /* Leave a scale quantum of physical slack for monotonic wire rounding. */
    if(target>free)target=free;
    /* Never revoke already advertised bytes: ACK advancement consumes credit,
       keeping the promised right edge fixed until this function extends it. */
    unsigned limit=total-(live>NET_TCP_SOCKETS?live:NET_TCP_SOCKETS)*7U;
    if(target>c->credit&&used<limit) {
        unsigned grant=target-c->credit;
        if(grant>limit-used)grant=limit-used;
        if(!c->heap_bytes&&grant>16384U-fallback_used)grant=fallback_used<16384U?16384U-fallback_used:0;
        if(grant>TCP_RECEIVE_GRANT)grant=TCP_RECEIVE_GRANT;
        if(grant>tcp_grant_budget)grant=tcp_grant_budget;
        c->credit+=grant;tcp_grant_budget-=grant;
    }
    t->used+=c->credit-before;if(!c->heap_bytes)t->fallback_used+=c->credit-before;
}
static void tcp_replenish(struct TcpContext* c) {struct TcpTotals t=tcp_totals();tcp_replenish_from(c,&t);}
static int tcp_emit(const u8 peer[4],const u8 local[4],const u8 mac[6],
                    u16 source,u16 destination,u32 seq,u32 ack,u8 flags,u16 window,
                    const u8* payload,usize length,int scale) {
    u8 packet[1500];
    usize header=(flags&TCP_FLAG_SYN)?(scale>=0?28U:24U):20U;
    usize net=ip6_is(peer)?40U:20U,size=net+header+length;
    if(!g_net.ready||size>sizeof(packet))return 0;
    memory_set(packet,0,net+header);
    packet[0]=0x45;write_be16(packet+2,(u16)size);
    packet[8]=64;packet[9]=IP_PROTO_TCP;
    memory_copy(packet+12,local,4);memory_copy(packet+16,peer,4);
    write_be16(packet+10,checksum16(packet,20));
    u8* tcp=packet+net;
    write_be16(tcp,source);write_be16(tcp+2,destination);
    write_be32(tcp+4,seq);write_be32(tcp+8,ack);
    tcp[12]=(u8)((header/4U)<<4);tcp[13]=flags;write_be16(tcp+14,window);
    if(flags&TCP_FLAG_SYN){tcp[20]=2;tcp[21]=4;write_be16(tcp+22,net==40U?IP6_TCP_MAX:NET_TCP_SEND_MAX);}
    if(header==28){tcp[24]=1;tcp[25]=3;tcp[26]=3;tcp[27]=(u8)scale;}
    if(length)memory_copy(tcp+header,payload,length);
    write_be16(tcp+16,tcp_checksum_ipv4(local,peer,tcp,header+length));
    if(net==40U)return ip6_frame_handles(packet,local,peer,mac,IP_PROTO_TCP,header+length);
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
                     c->heap_bytes&&(!c->server||c->receive_scale)?(int)TCP_RECEIVE_SCALE:-1);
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
    if(c->server&&!c->accepted)c->orphan=1;
    if(c->orphan)tcp_reap=1;
}
/* RFC 5961 section 7: bound challenge/duplicate ACKs to 10 per second globally. */
static void tcp_challenge(struct TcpContext* c) {
    u32 now=tcp_now();
    if((u32)(now-tcp_challenge_start)>=1000U){tcp_challenge_start=now;tcp_challenge_count=0;}
    if(tcp_challenge_count<10U&&tcp_segment(c,c->seq,TCP_FLAG_ACK,0,0))tcp_challenge_count++;
}
static int tcp_free_port(struct TcpContext* c,u32 now);
static void tcp_setup(struct TcpContext* c,u32 now) {
    if(tcp_since(now,c->started)>=c->timeout){tcp_fail(c);return;}
    if(c->state==TCP_CONFIGURING) {
        int ready=net_ensure_ipv4();
        if(ready<=0&&(net_without_ipv4()||(parse_address(c->host,c->peer)&&ip6_is(c->peer))))ready=1;
        if(!ready)return;
        if(ready<0){tcp_fail(c);return;}
        memory_copy(c->local,g_net.ip,4);
        c->state=TCP_ROUTING;c->route_retry=now-250U;
        if(!parse_address(c->host,c->peer)) {
            c->dns_token=dns_begin(c->host);
            /* All lookup slots busy: wait for one, up to the timeout. */
            if(c->dns_token==-2){c->dns_token=0;c->state=TCP_CONFIGURING;return;}
            if(c->dns_token<0){tcp_fail(c);c->error=NET_TRANSPORT_INVALID;return;}
            c->state=TCP_RESOLVING;
        }
        c->host[0]=0;
    }
    if(c->state==TCP_RESOLVING) {
        int rc=dns_poll(c->dns_token,c->peer);if(rc==2)return;
        tcp_release_dns(c);if(rc){tcp_fail(c);return;}
        c->state=TCP_ROUTING;c->route_retry=now-250U;
    }
    if(c->state!=TCP_ROUTING||tcp_since(now,c->route_retry)<250U)return;
    c->route_retry=now;
    if(!resolve_arp(c->peer,c->mac,0))return;
    if(ip6_is(c->peer)&&!ip6_source_handle(c->peer,c->local))return;
    if(!tcp_free_port(c,now)){tcp_fail(c);c->error=NET_TRANSPORT_LIMIT;return;}
    c->isn=tcp_isn(c->local,c->local_port,c->peer,c->peer_port,now);
    c->una=c->isn;c->seq=c->isn+1U;c->state=TCP_SYN_SENT;c->rto=500;
    tcp_replenish(c);
    if(tcp_segment(c,c->isn,TCP_FLAG_SYN,0,0)){c->syn_sent=1;c->last_tx=now;}
}
static void tcp_opened(struct TcpContext* c) {
    c->state=TCP_ESTABLISHED;c->rto=500;c->heard=tcp_now();
    c->cwnd=10U*c->mss;c->ssthresh=TCP_TX_RING;
}
/* Sends queued bytes from offset on; the ring may wrap inside a segment. */
static int tcp_send_at(struct TcpContext* c,usize offset,usize size) {
    usize head=c->tx_head+offset;if(head>=c->tx_capacity)head-=c->tx_capacity;
    tcp_ring_read(c->tx_data,c->tx_capacity,&head,c->tx_len-offset,tcp_scratch,size);
    return tcp_segment(c,c->una+(u32)offset,
        offset+size==c->tx_len?TCP_FLAG_ACK|TCP_FLAG_PSH:TCP_FLAG_ACK,tcp_scratch,size);
}
static int tcp_resend_first(struct TcpContext* c) {
    c->rtt_timing=0; /* Karn: an ACK of resent data measures nothing */
    return tcp_send_at(c,0,c->flight<c->mss?c->flight:c->mss);
}
static void tcp_lost(struct TcpContext* c) {
    c->ssthresh=(u32)c->flight/2U;if(c->ssthresh<2U*c->mss)c->ssthresh=2U*c->mss;
    c->recover=c->seq;c->recovering=1;c->duplicates=0;
}
static void tcp_output(struct TcpContext* c,u32 now) {
    for(unsigned burst=0;burst<TCP_TX_BURST&&c->sent<c->tx_len;burst++) {
        usize window=c->peer_window<c->cwnd?c->peer_window:c->cwnd;
        if(window<=c->sent)return;
        usize left=c->tx_len-c->sent,n=left<c->mss?left:c->mss;
        if(n>window-c->sent) {
            /* No tiny segments while earlier data will reopen the window. */
            n=window-c->sent;if(c->sent)return;
        }
        if(!tcp_send_at(c,c->sent,n))return;
        if(!c->sent)c->last_tx=now;
        c->sent+=n;
        if(c->sent>c->flight) {
            c->seq+=(u32)(c->sent-c->flight);c->flight=c->sent;
            if(!c->rtt_timing){c->rtt_timing=1;c->rtt_seq=c->seq;c->rtt_at=now;}
        }
    }
}
/* The peer acknowledged n more bytes. */
static void tcp_acknowledged(struct TcpContext* c,usize n,u32 now) {
    c->tx_head+=n;if(c->tx_head>=c->tx_capacity)c->tx_head-=c->tx_capacity;
    c->tx_len-=n;c->flight-=n;c->sent=c->sent>n?c->sent-n:0;c->una+=(u32)n;
    if(!c->tx_len)c->tx_head=0;
    c->tx_started=now;c->last_tx=now;c->duplicates=0;
    if(c->rtt_timing&&!tcp_before(c->una,c->rtt_seq)) {
        u32 sample=tcp_since(now,c->rtt_at);c->rtt_timing=0;
        if(!c->srtt){c->srtt=sample+1U;c->rttvar=sample/2U;}
        else {
            u32 error=sample>c->srtt?sample-c->srtt:c->srtt-sample;
            c->rttvar=(3U*c->rttvar+error)/4U;c->srtt=(7U*c->srtt+sample)/8U+1U;
        }
    }
    c->rto=c->srtt+4U*c->rttvar;if(c->rto<500U)c->rto=500U;if(c->rto>4000U)c->rto=4000U;
    if(c->recovering&&!tcp_before(c->una,c->recover)) {
        c->recovering=0;if(c->cwnd>c->ssthresh)c->cwnd=c->ssthresh;
    }
    if(c->recovering&&c->flight&&c->sent==c->flight) {
        if(tcp_resend_first(c))c->last_tx=now; /* the next hole */
    } else if(c->cwnd<c->ssthresh)c->cwnd+=n<2U*c->mss?(u32)n:2U*c->mss;
    else if(c->cwnd<TCP_TX_RING)c->cwnd+=(u32)c->mss*c->mss/c->cwnd+1U;
}
/* Sends or repeats the FIN of a half-closed connection. All data was acknowledged before. */
static void tcp_send_fin(struct TcpContext* c,u32 now) {
    if(c->finish==TCP_FIN_WANTED) {
        if(!tcp_segment(c,c->seq,TCP_FLAG_FIN|TCP_FLAG_ACK,0,0))return;
        c->seq++;c->finish=TCP_FIN_SENT;c->tx_started=c->last_tx=now;return;
    }
    if(tcp_since(now,c->tx_started)>=TCP_TX_TIMEOUT) {
        tcp_segment(c,c->seq,TCP_FLAG_RST|TCP_FLAG_ACK,0,0);tcp_fail(c);return;
    }
    if(tcp_since(now,c->last_tx)>=c->rto&&tcp_segment(c,c->seq-1U,TCP_FLAG_FIN|TCP_FLAG_ACK,0,0)) {
        c->last_tx=now;if(c->rto<4000)c->rto*=2;
    }
}
static void tcp_service_one(struct TcpContext* c,u32 now,struct TcpTotals* totals) {
    if(!c->state)return;
    if(c->state==TCP_LISTENING){(void)net_ensure_ipv4();return;} /* keeps DHCP going */
    if(c->state==TCP_SYN_RECEIVED) {
        if(tcp_since(now,c->started)>=TCP_HANDSHAKE_TIMEOUT){tcp_fail(c);return;}
        if(tcp_since(now,c->last_tx)<c->rto)return;
        if(tcp_segment(c,c->isn,TCP_FLAG_SYN|TCP_FLAG_ACK,0,0)){c->last_tx=now;if(c->rto<4000)c->rto*=2;}
        return;
    }
    if(c->state==TCP_CONFIGURING||c->state==TCP_RESOLVING||c->state==TCP_ROUTING)tcp_setup(c,now);
    tcp_replenish_from(c,totals);
    u32 remaining=tcp_before(c->ack,c->advertised_edge)?c->advertised_edge-c->ack:0;
    if(c->state==TCP_ESTABLISHED&&(c->ack_pending||
       (!c->eof&&tcp_window_needs_update(remaining,c->credit))))
        tcp_segment(c,c->seq,TCP_FLAG_ACK,0,0);
    if(c->state==TCP_SYN_SENT) {
        if(tcp_since(now,c->started)>=c->timeout){tcp_fail(c);return;}
        if(!c->syn_sent||tcp_since(now,c->last_tx)>=c->rto) {
            if(tcp_segment(c,c->isn,TCP_FLAG_SYN,0,0)) {
                if(c->syn_sent&&c->rto<4000)c->rto*=2;
                c->syn_sent=1;c->last_tx=now;
            }
        }
    } else if(c->state==TCP_ESTABLISHED&&c->tx_len) {
        if(tcp_since(now,c->tx_started)>=TCP_TX_TIMEOUT) {
            /* Tell the peer; otherwise it waits on a connection we dropped. */
            tcp_segment(c,c->seq,TCP_FLAG_RST|TCP_FLAG_ACK,0,0);tcp_fail(c);return;
        }
        if(c->flight&&tcp_since(now,c->last_tx)>=c->rto) {
            /* Timeout: resend the oldest segment, then the rest as ACKs come. */
            if(tcp_resend_first(c)) {
                tcp_lost(c);c->cwnd=c->mss;c->sent=c->flight<c->mss?c->flight:c->mss;
                c->last_tx=now;if(c->rto<4000)c->rto*=2;
            }
        } else if(!c->peer_window&&!c->flight) {
            if(tcp_since(now,c->last_tx)>=1000U&&tcp_segment(c,c->seq-1U,TCP_FLAG_ACK,0,0))c->last_tx=now;
        } else tcp_output(c,now);
    } else if(c->state==TCP_ESTABLISHED&&(c->finish==TCP_FIN_WANTED||c->finish==TCP_FIN_SENT)) {
        tcp_send_fin(c,now);
    } else if(c->state==TCP_ESTABLISHED&&c->server) {
        /* A server must notice clients that vanished without a FIN. */
        u32 idle=tcp_since(now,c->heard);
        if(idle>=TCP_KEEPALIVE_LIMIT){tcp_segment(c,c->seq,TCP_FLAG_RST|TCP_FLAG_ACK,0,0);tcp_fail(c);return;}
        if(idle>=TCP_KEEPALIVE_IDLE&&tcp_since(now,c->last_tx)>=TCP_KEEPALIVE_EVERY&&
           tcp_segment(c,c->seq-1U,TCP_FLAG_ACK,0,0))c->last_tx=now;
    }
    if(c->orphan)tcp_reap=1;
}
static void tcp_finish(struct TcpContext* c,u32 now);
static void tcp_reap_orphans(u32 now) {
    tcp_reap=0;
    for(struct TcpContext *c=tcp_contexts,*next;c;c=next) {
        next=tcp_after(c);
        if(!c->state||!c->orphan)continue;
        if(c->state!=TCP_ESTABLISHED||!c->tx_len)tcp_finish(c,now);
        else tcp_reap=1;
    }
}
/* Retransmits FINs and expires TIME-WAIT entries. Returns 0 when t is done. */
static int tcp_service_closed(struct TcpClosed* t,u32 now) {
    if(!t->used)return 0;
    if(tcp_since(now,t->closed)>=TCP_REUSE_DELAY){t->used=0;return 0;}
    if(t->ack_pending&&tcp_emit(t->peer,t->local,t->mac,t->local_port,t->peer_port,
        t->seq,t->ack,TCP_FLAG_ACK,0,0,0,-1))t->ack_pending=0;
    if(!t->aborted&&!t->acknowledged&&tcp_since(now,t->closed)<TCP_TX_TIMEOUT&&tcp_since(now,t->last_tx)>=1000U) {
        if(tcp_emit(t->peer,t->local,t->mac,t->local_port,t->peer_port,
            t->seq-1U,t->ack,TCP_FLAG_FIN|TCP_FLAG_ACK,0,0,0,-1))t->last_tx=now;
    }
    return 1;
}
static void tcp_service(void) {
    u32 now=tcp_now();
    tcp_grant_budget=TCP_RECEIVE_POLL_GRANT;
    struct TcpTotals totals=tcp_totals();
    struct TcpContext* first=tcp_cursor?tcp_cursor:tcp_contexts;
    struct TcpContext* c=first;
    /* Round robin; a pass that runs out of its time slice resumes next poll. */
    for(unsigned turn=0;;turn++) {
        if(turn&&net_poll_slice_expired(now,tcp_now()))break;
        struct TcpContext* next=tcp_after(c);if(!next)next=tcp_contexts;
        tcp_cursor=next;
        tcp_service_one(c,now,&totals);
        c=next;
        if(c==first){tcp_cursor=tcp_after(c);break;}
    }
    if(tcp_reap)tcp_reap_orphans(now);
    /* Built-in entries every poll, heap entries at least every 100 ms. */
    for(unsigned i=0;i<NET_TCP_SOCKETS;i++)(void)tcp_service_closed(&tcp_closed[i],now);
    if(tcp_closed_extra&&tcp_since(now,tcp_closed_service)>=100U) {
        tcp_closed_service=now;
        for(struct TcpClosed** p=&tcp_closed_extra;*p;) {
            struct TcpClosed* t=*p;
            if(tcp_service_closed(t,now)){p=&t->next;continue;}
            *p=t->next;tcp_closed_extras--;tcp_release(t);
        }
    }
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
static struct TcpContext* tcp_listener(u16 port) {
    for(struct TcpContext* c=tcp_port_first(port);c;c=tcp_port_more(c))if(c->state==TCP_LISTENING)return c;
    return 0;
}
static void tcp_options(struct TcpContext* c,const u8* p,usize header) {
    int scaling=0;c->mss=536;
    for(usize n=20;n<header;) {
        u8 kind=p[n];if(!kind)break;if(kind==1){n++;continue;}
        if(n+1>=header||p[n+1]<2||n+p[n+1]>header)break;
        if(kind==2&&p[n+1]==4){u16 mss=read_be16(p+n+2);if(mss)c->mss=mss>NET_TCP_SEND_MAX?NET_TCP_SEND_MAX:mss;}
        if(kind==3&&p[n+1]==3&&c->heap_bytes){scaling=1;c->peer_scale=p[n+2]>14?14:p[n+2];}
        n+=p[n+1];
    }
    if(!scaling)c->receive_scale=c->peer_scale=0;
    if(ip6_is(c->peer)&&c->mss>IP6_TCP_MAX)c->mss=IP6_TCP_MAX;
}
static void tcp_adopt(struct TcpContext* c) {
    if(c<tcp_contexts||c>=tcp_contexts+NET_TCP_SOCKETS){c->next=tcp_extra;tcp_extra=c;}
    tcp_generation=(tcp_generation+1U)&0x7fffffffU;if(!tcp_generation)tcp_generation=1;
    c->id=(int)tcp_generation;tcp_link(c);
}
static void tcp_incoming(struct TcpContext* listener,const u8 src[4],const u8 dst[4],const u8* p,usize header) {
    u32 now=tcp_now();unsigned half=0,waiting=0;struct TcpContext* oldest=0;int parent=listener->id;
    if(!tcp_frame_mac||(!ip6_is(dst)&&(!bytes_equal(dst,g_net.ip,4)||!src[0]||src[0]>=224)))return;
    TCP_EACH(c) {
        if(c->state==TCP_SYN_RECEIVED) {
            half++;if(!oldest||tcp_before(c->started,oldest->started))oldest=c;
        } else if(c->server&&!c->accepted&&c->parent==parent)waiting++;
    }
    if(waiting>=TCP_BACKLOG_MAX)return;
    /* A flood of fake SYNs only displaces other unanswered ones. */
    if(half>=TCP_HALF_OPEN_MAX){tcp_release_buffer(oldest);tcp_free_context(oldest);}
    struct TcpContext* c=tcp_new_context();if(!c)return;
    memory_set(c,0,sizeof(*c));
    c->state=TCP_SYN_RECEIVED;c->server=1;c->parent=parent;
    c->local_port=read_be16(p+2);c->peer_port=read_be16(p);
    memory_copy(c->peer,src,4);memory_copy(c->local,dst,4);memory_copy(c->mac,tcp_frame_mac,6);
    tcp_adopt(c);tcp_prepare_buffer(c,TCP_SERVER_WINDOW);tcp_options(c,p,header);
    c->started=c->last_tx=now;c->rto=1000;
    c->isn=tcp_isn(c->local,c->local_port,c->peer,c->peer_port,now);
    c->una=c->seq=c->isn+1U;
    c->window_seq=read_be32(p+4);c->ack=c->last_ack=c->window_seq+1U;c->window_ack=c->seq;
    c->peer_window=read_be16(p+14);
    tcp_grant_budget=TCP_RECEIVE_INITIAL;tcp_replenish(c);
    if(!tcp_segment(c,c->isn,TCP_FLAG_SYN|TCP_FLAG_ACK,0,0))c->last_tx=now-c->rto;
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
    for(struct TcpContext* candidate=tcp_port_first(destination);candidate;candidate=tcp_port_more(candidate)) {
        if(candidate->state&&candidate->peer_port==source&&
           bytes_equal(candidate->peer,src,4)&&bytes_equal(candidate->local,dst,4)){c=candidate;break;}
    }
    if(!c) {
        int opening=(flags&(TCP_FLAG_SYN|TCP_FLAG_ACK|TCP_FLAG_RST|TCP_FLAG_FIN))==TCP_FLAG_SYN;
        struct TcpContext* listener=opening?tcp_listener(destination):0;
        for(struct TcpClosed* t=tcp_closed;t;t=tcp_closed_after(t)) {
            if(!t->used||t->local_port!=destination||t->peer_port!=source||
               !bytes_equal(t->peer,src,4)||!bytes_equal(t->local,dst,4))continue;
            /* A client may reuse its port: its new sequence is past the old one. */
            if(listener&&(t->aborted||tcp_before(t->ack-1U,seq))){t->used=0;break;}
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
        if(listener)tcp_incoming(listener,src,dst,p,header);
        return;
    }
    if(c->state==TCP_SYN_RECEIVED) {
        if(flags&TCP_FLAG_RST){if(seq==c->ack)tcp_fail(c);return;}
        if(flags&TCP_FLAG_SYN) { /* our SYN-ACK was lost */
            if(seq+1U==c->ack&&tcp_segment(c,c->isn,TCP_FLAG_SYN|TCP_FLAG_ACK,0,0))c->last_tx=tcp_now();
            return;
        }
        if(!(flags&TCP_FLAG_ACK)||ack!=c->seq||seq!=c->ack)return;
        tcp_opened(c);
    }
    if(c->state!=TCP_SYN_SENT&&c->state!=TCP_ESTABLISHED)return;
    if(c->state==TCP_SYN_SENT) {
        if(!c->syn_sent)return;
        if((flags&TCP_FLAG_RST)&&(flags&TCP_FLAG_ACK)&&ack==c->seq){tcp_fail(c);return;}
        if((flags&(TCP_FLAG_SYN|TCP_FLAG_ACK|TCP_FLAG_RST))!=(TCP_FLAG_SYN|TCP_FLAG_ACK)||ack!=c->seq)return;
        c->ack=seq+1U;c->una=ack;c->peer_window=read_be16(p+14);
        tcp_options(c,p,header);
        c->advertised_edge=c->ack+c->advertised;c->last_ack=c->ack;
        c->window_seq=seq;c->window_ack=ack;
        tcp_opened(c);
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
    u32 now=tcp_now(),old_window=c->peer_window;c->heard=now;
    if(!tcp_before(ack,c->una)&&(tcp_before(c->window_seq,seq)||
       (c->window_seq==seq&&!tcp_before(ack,c->window_ack)))) {
        c->peer_window=(u32)read_be16(p+14)<<c->peer_scale;c->window_seq=seq;c->window_ack=ack;
    }
    if(tcp_before(c->una,ack)) {
        usize n=(u32)(ack-c->una);
        if(c->finish==TCP_FIN_SENT) {
            if(ack==c->seq){c->una=ack;c->finish=TCP_FIN_ACKNOWLEDGED;c->last_tx=now;}
        } else if(n<=c->flight)tcp_acknowledged(c,n,now);
    } else if(ack==c->una&&c->tx_len) {
        /* A peer that answers while its window is closed is only busy. */
        if(!c->peer_window)c->tx_started=now;
        else if(c->flight&&!segment_length&&c->peer_window==old_window&&
                ++c->duplicates==3U&&!c->recovering) {
            tcp_lost(c);c->cwnd=c->ssthresh;
            if(tcp_resend_first(c))c->last_tx=now;
        }
    }
    if(c->eof){if(bytes||(flags&TCP_FLAG_FIN))tcp_segment(c,c->seq,TCP_FLAG_ACK,0,0);return;}
    u32 end=seq+(u32)bytes;
    if((flags&TCP_FLAG_FIN)&&!tcp_before(end,c->ack)&&tcp_before(end,c->ack+window)) {
        if(!c->fin_pending||tcp_before(end,c->fin_seq)){c->fin_seq=end;c->fin_pending=1;}
    }
    if(bytes)tcp_receive_data(c,seq,data,bytes);
    if(c->orphan&&c->rx_used) { /* nobody will read it */
        c->rx_head+=c->rx_used;if(c->rx_head>=c->rx_capacity)c->rx_head-=c->rx_capacity;
        c->rx_used=0;tcp_replenish(c);
    }
    if(c->fin_pending&&c->fin_seq==c->ack) {
        c->ack++;if(c->credit)c->credit--;c->eof=1;c->fin_pending=0;
    }
    if(bytes||(flags&TCP_FLAG_FIN))tcp_segment(c,c->seq,TCP_FLAG_ACK,0,0);
}
static int tcp_allocate_port(u32 now) {
    /* RFC 6056 algorithm 1: random start, then probe past busy/quarantined ports. */
    unsigned start=(unsigned)net_random32();
    for(unsigned n=0;n<TCP_PORT_COUNT;n++) {
        unsigned p=(start+n)&(TCP_PORT_COUNT-1U),group=p/8U;
        if((!(tcp_port_used[group/8U]&(1U<<(group%8U)))||
            (u32)(now-tcp_port_closed[group])>=TCP_REUSE_DELAY)&&!tcp_port_first((u16)(49152U+p)))return (int)(49152U+p);
    }
    /* Everything is in use or recently closed: tcp_free_port() makes sure that
       this connection's address/port combination is unique. */
    return (int)(49152U+(start&(TCP_PORT_COUNT-1U)));
}
/* Called when the peer is known. Ports are unique while any are free, but TCP
   identifies a connection by both ends: when all 16384 are in use, one may be
   shared by connections to different peers. */
static int tcp_port_taken(const struct TcpContext* c,u16 port) {
    for(struct TcpContext* o=tcp_port_first(port);o;o=tcp_port_more(o))
        if(o!=c&&o->peer_port==c->peer_port&&bytes_equal(o->peer,c->peer,4))return 1;
    for(struct TcpClosed* t=tcp_closed;t;t=tcp_closed_after(t))
        if(t->used&&t->local_port==port&&t->peer_port==c->peer_port&&bytes_equal(t->peer,c->peer,4))return 1;
    return 0;
}
static int tcp_free_port(struct TcpContext* c,u32 now) {
    (void)now;
    if(!tcp_port_taken(c,c->local_port))return 1;
    unsigned start=(unsigned)net_random32();
    for(unsigned n=0;n<TCP_PORT_COUNT;n++) {
        u16 port=(u16)(49152U+((start+n)&(TCP_PORT_COUNT-1U)));
        if(tcp_port_taken(c,port))continue;
        tcp_unlink_port(c);c->local_port=port;tcp_link_port(c);return 1;
    }
    return 0;
}
static int tcp_socket_start(const char* host,u16 port,u32 timeout) {
    if(!port_host_mode()||!g_net.ready||!host||!*host||!port)return NET_TRANSPORT_INVALID;
    usize host_length=0;while(host_length<256U&&host[host_length])host_length++;
    if(host_length==256U)return NET_TRANSPORT_INVALID;
    struct TcpContext* c=tcp_new_context();
    if(!c)return NET_TRANSPORT_LIMIT; /* out of memory */
    u32 now=tcp_now();int source=tcp_allocate_port(now);
    memory_set(c,0,sizeof(*c));
    c->state=TCP_CONFIGURING;c->local_port=(u16)source;c->peer_port=port;
    memory_copy(c->host,host,host_length+1U);c->started=now;
    c->timeout=timeout?timeout:8000U;if(c->timeout>60000U)c->timeout=60000U;
    tcp_adopt(c);
    tcp_prepare_buffer(c,TCP_RECEIVE_WINDOW_MAX);tcp_grant_budget=TCP_RECEIVE_INITIAL;
    tcp_setup(c,now);
    if(c->state==TCP_FAILED&&(c->error==NET_TRANSPORT_BUSY||c->error==NET_TRANSPORT_INVALID)) {
        int error=c->error;tcp_release_buffer(c);tcp_free_context(c);return error;
    }
    return c->id;
}
static int tcp_socket_poll(int id) {
    net_poll();struct TcpContext* c=tcp_lookup(id);if(!c)return NET_TRANSPORT_OWNER;
    return c->state==TCP_ESTABLISHED||c->state==TCP_LISTENING?0:c->state==TCP_FAILED?c->error:2;
}
static int tcp_socket_send(int id,const void* data,usize size) {
    if(!data||!size||size>NET_TCP_SEND_MAX)return NET_TRANSPORT_INVALID;
    net_poll();struct TcpContext* c=tcp_lookup(id);if(!c)return NET_TRANSPORT_OWNER;
    if(c->state==TCP_FAILED)return c->error;
    if(c->state==TCP_LISTENING)return NET_TRANSPORT_INVALID;
    if(c->state!=TCP_ESTABLISHED)return 2;
    if(c->finish||(c->eof&&!c->server))return NET_TRANSPORT_IO;
    if(c->tx_len&&!c->tx_heap) {
        /* The built-in buffer holds one segment; streams get a ring. */
        u8* ring=tcp_allocate&&tcp_release&&tcp_tx_heap_bytes+TCP_TX_RING<=TCP_TX_HEAP_MAX?
            tcp_allocate(TCP_TX_RING):0;
        if(!ring)return 2;
        memory_copy(ring,c->tx+c->tx_head,c->tx_len);
        c->tx_data=ring;c->tx_head=0;c->tx_capacity=c->tx_heap=TCP_TX_RING;tcp_tx_heap_bytes+=TCP_TX_RING;
    }
    if(size>c->tx_capacity-c->tx_len)return 2;
    u32 now=tcp_now();if(!c->tx_len)c->tx_started=now;
    tcp_ring_write(c->tx_data,c->tx_capacity,c->tx_head,c->tx_len,data,size);
    c->tx_len+=size;c->active=1;
    if(c->peer_window)tcp_output(c,now);
    return 0;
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
static void tcp_remember(const struct TcpContext* c,u32 now,int aborted) {
    struct TcpClosed* t=tcp_new_closed();
    tcp_clear_closed(t);t->used=1;t->aborted=aborted;
    memory_copy(t->peer,c->peer,4);memory_copy(t->local,c->local,4);memory_copy(t->mac,c->mac,6);
    t->local_port=c->local_port;t->peer_port=c->peer_port;t->seq=c->seq+(aborted||c->finish>=TCP_FIN_SENT?0U:1U);t->ack=c->ack;
    t->closed=t->last_tx=now;t->acknowledged=c->finish==TCP_FIN_ACKNOWLEDGED;
    if(!aborted&&!t->acknowledged&&!tcp_emit(t->peer,t->local,t->mac,t->local_port,t->peer_port,t->seq-1U,t->ack,TCP_FLAG_FIN|TCP_FLAG_ACK,0,0,0,-1))
        t->last_tx=now-1000U;
}
/* Ends a connection and frees c: FIN when everything was sent and read. */
static void tcp_finish(struct TcpContext* c,u32 now) {
    if(c->local_port>=49152U) {
        unsigned group=(c->local_port-49152U)/8U;
        tcp_port_used[group/8U]|=(u8)(1U<<(group%8U));tcp_port_closed[group]=now;
    }
    if(c->state==TCP_ESTABLISHED&&!c->tx_len&&!c->rx_used)tcp_remember(c,now,0);
    else if(c->state==TCP_ESTABLISHED||c->syn_sent) {
        if(c->state==TCP_ESTABLISHED)tcp_segment(c,c->seq,TCP_FLAG_RST|TCP_FLAG_ACK,0,0);
        tcp_remember(c,now,1);
    }
    /* Cancelled SYNs need no wait. Their port is quarantined against late SYN-ACKs. */
    tcp_release_buffer(c);tcp_free_context(c);
}
static int tcp_socket_close(int id) {
    struct TcpContext* c=tcp_lookup(id);if(!c)return NET_TRANSPORT_OWNER;
    tcp_release_dns(c);
    u32 now=tcp_now();
    if(c->state==TCP_LISTENING) {
        /* Reset the clients that were never accepted. */
        TCP_EACH(o)if(o->server&&!o->accepted&&o->parent==id) {
            if(o->state==TCP_ESTABLISHED)tcp_segment(o,o->seq,TCP_FLAG_RST|TCP_FLAG_ACK,0,0);
            tcp_fail(o);
        }
        tcp_free_context(c);tcp_reap_orphans(now);return 0;
    }
    if(c->server&&c->state==TCP_ESTABLISHED) {
        c->rx_used=0;c->rx_pending=0;
        if(c->rx_map)memory_set(c->rx_map,0,(c->rx_capacity+7U)/8U);
        if(c->tx_len){c->orphan=1;tcp_reap=1;return 0;} /* delivered in the background */
    }
    tcp_finish(c,now);return 0;
}
/* port 0 picks a free port. *port returns the port that was bound. */
static int tcp_socket_listen(u16* port) {
    if(!port_host_mode()||!g_net.ready||!port)return NET_TRANSPORT_INVALID;
    if(*port&&(tcp_listener(*port)||(*port>=49152U&&tcp_port_first(*port))))return NET_TRANSPORT_BUSY;
    struct TcpContext* c=tcp_new_context();if(!c)return NET_TRANSPORT_LIMIT;
    if(!*port)*port=(u16)tcp_allocate_port(tcp_now());
    memory_set(c,0,sizeof(*c));c->state=TCP_LISTENING;c->local_port=*port;c->accepted=1;
    tcp_adopt(c);tcp_release_buffer(c);(void)net_ensure_ipv4();return c->id;
}
static int tcp_socket_accept(int id,int* socket,u8 address[4],u16* port) {
    net_poll();struct TcpContext *l=tcp_lookup(id),*first=0;
    if(!l)return NET_TRANSPORT_OWNER;
    if(l->state!=TCP_LISTENING||!socket||!address||!port)return NET_TRANSPORT_INVALID;
    TCP_EACH(c)if(c->server&&!c->accepted&&c->parent==id&&c->state==TCP_ESTABLISHED&&
        (!first||tcp_before(c->started,first->started)))first=c;
    if(!first)return 2;
    first->accepted=1;*socket=first->id;memory_copy(address,first->peer,4);*port=first->peer_port;return 0;
}
static void tcp_set_clock(u32 (*clock)(void)){tcp_clock=clock;}
static void tcp_set_memory(void* (*allocate)(usize),void (*release)(void*)) {
    tcp_allocate=allocate;tcp_release=release;
}
static void tcp_reset(void) {
    TCP_EACH(c){tcp_release_dns(c);tcp_release_buffer(c);}
    while(tcp_extra){struct TcpContext* c=tcp_extra;tcp_extra=c->next;tcp_release(c);}
    while(tcp_closed_extra){struct TcpClosed* t=tcp_closed_extra;tcp_closed_extra=t->next;tcp_release(t);}
    tcp_closed_extras=0;tcp_cursor=0;tcp_reap=0;
    memory_set(tcp_by_port,0,sizeof(tcp_by_port));memory_set(tcp_by_id,0,sizeof(tcp_by_id));
    memory_set(tcp_contexts,0,sizeof(tcp_contexts));
    memory_set(tcp_closed,0,sizeof(tcp_closed));tcp_legacy_socket=0;
}
static int tcp_socket_drain(int id) {
    int rc=tcp_socket_poll(id);if(rc)return rc;
    struct TcpContext* c=tcp_lookup(id);return c->tx_len?2:0;
}
/* No more data from us, but we still receive: shutdown(SHUT_WR). */
static int tcp_socket_finish(int id) {
    net_poll();struct TcpContext* c=tcp_lookup(id);if(!c)return NET_TRANSPORT_OWNER;
    if(c->state==TCP_FAILED)return c->error;
    if(c->state==TCP_LISTENING)return NET_TRANSPORT_INVALID;
    if(c->state!=TCP_ESTABLISHED)return 2;
    if(!c->finish) {
        c->finish=TCP_FIN_WANTED;
        if(!c->tx_len)tcp_send_fin(c,tcp_now());
    }
    return 0;
}
const struct NetTcpDriverApi* net_tcp_api(void) {
    static const struct NetTcpDriverApi api={3,sizeof(api),tcp_set_clock,tcp_socket_start,
        tcp_socket_poll,tcp_socket_send,tcp_socket_recv,tcp_socket_close,tcp_socket_drain,tcp_set_memory,dns_config,
        tcp_socket_listen,tcp_socket_accept,tcp_socket_finish,ip6_describe};
    return &api;
}
#endif
