#include "routerspot.h"
#define FIN 1U
#define SYN 2U
#define RST 4U
#define ACK 16U
static u16 get16(const u8* p){return (u16)((u16)p[0]<<8|p[1]);}
static u32 get32(const u8* p){return (u32)p[0]<<24|(u32)p[1]<<16|(u32)p[2]<<8|p[3];}
static void put16(u8* p,u16 n){p[0]=(u8)(n>>8);p[1]=(u8)n;}
static void put32(u8* p,u32 n){p[0]=(u8)(n>>24);p[1]=(u8)(n>>16);p[2]=(u8)(n>>8);p[3]=(u8)n;}
u16 rs_checksum(const u8* p,u32 n,u32 sum){while(n>=2){sum+=get16(p);p+=2;n-=2;}if(n)sum+=(u32)*p<<8;while(sum>>16)sum=(sum&65535)+(sum>>16);return (u16)~sum;}
u32 rs_tcp_sum(const u8* ip,u32 n){u32 sum=6+n;for(u32 i=12;i<20;i+=2)sum+=get16(ip+i);return sum;}
static int transmit(struct RsApp* a,struct RsClient* c,u32 seq,u8 flags,const u8* data,u32 n){
    struct WifiVirtualPacket packet;
    u32 header=(flags&SYN)?24:20,total=20+header+n;
    rs_zero(&packet,sizeof(packet));packet.size=sizeof(packet);packet.handle=a->handle;packet.peer=c->peer;packet.length=total;
    u8* ip=packet.data;u8* t=ip+20;
    ip[0]=0x45;put16(ip+2,(u16)total);ip[6]=0x40;ip[8]=64;ip[9]=6;
    rs_copy(ip+12,a->address,4);rs_copy(ip+16,c->ip,4);put16(ip+10,rs_checksum(ip,20,0));
    put16(t,c->local_port?c->local_port:80);put16(t+2,c->port);put32(t+4,seq);put32(t+8,c->rx_next);
    t[12]=(u8)(header<<2);t[13]=flags;
    u16 window=(u16)((c->answered||c->auth_wait)?RS_REQUEST:RS_REQUEST-c->rx_length);
    if(c->tls)window=rs_tls_capacity(a,c)?RS_REQUEST:0;
    put16(t+14,window);
    if(flags&SYN){t[20]=2;t[21]=4;put16(t+22,RS_MSS);}
    if(n)rs_copy(t+header,data,n);
    put16(t+16,rs_checksum(t,header+n,rs_tcp_sum(ip,header+n)));
    int rc=a->wifi.send(a->api,&packet);if(!rc)c->advertised_window=window;rs_zero(&packet,sizeof(packet));return rc;
}
static void ack_only(struct RsApp* a,struct RsClient* c){
    u32 sent=c->flight_flags&&!c->flight_sent?c->tx_una:c->tx_next;
    (void)transmit(a,c,sent,ACK,0,0);
}
static void retry(struct RsApp* a,struct RsClient* c,int network_retry){
    int rc=transmit(a,c,c->tx_una,c->flight_flags,c->flight,c->flight_length);
    if(rc==WIFI_HOTSPOT_BUSY){c->tx_pending=1;c->busy_at=a->now;return;}
    if(rc){
        if(a->api&&a->api->print){
            char message[96];struct RsText text={message,0,sizeof(message),0};
            rs_text(&text,"ROUTERSPOT: TCP reply failed, code ");
            if(rc<0)rs_text(&text,"-");rs_number(&text,rc<0?0U-(u32)rc:(u32)rc);
            rs_text(&text,"; client must reconnect.\n");a->api->print(message);
        }
        rs_client_reset(a,c);return;
    }
    if(network_retry&&c->flight_sent)c->retries++;
    c->flight_at=a->now;c->flight_sent=1;c->tx_pending=0;
}
static void queue(struct RsApp* a,struct RsClient* c,u8 flags,const u8* data,u32 n){
    c->flight_flags=flags;c->flight_length=(u16)n;c->retries=0;c->flight_sent=0;c->tx_pending=0;
    if(n)rs_copy(c->flight,data,n);
    c->tx_next+=n+((flags&(SYN|FIN))?1U:0U);retry(a,c,0);
}
static void acknowledge(struct RsApp* a,struct RsClient* c,u32 ack){
    if(!c->flight_flags||(int)(ack-c->tx_una)<=0)return;
    u32 take=ack-c->tx_una;
    u32 bytes=take<c->flight_length?take:c->flight_length;
    if(bytes){rs_move(c->flight,c->flight+bytes,c->flight_length-bytes);c->flight_length-=(u16)bytes;}
    if(take>bytes)c->flight_flags&=(u8)~(SYN|FIN);
    c->tx_una=ack;c->retries=0;c->flight_at=a->now;
    if(!c->flight_length&&!(c->flight_flags&(SYN|FIN))){c->flight_flags=0;c->tx_pending=0;rs_zero(c->flight,sizeof(c->flight));}
    if(c->state==3&&!c->flight_flags&&c->peer_fin){c->state=4;c->wait_at=a->now;}
}
static int options(const u8* t,u32 header,u16* mss){
    *mss=RS_MSS;
    for(u32 i=20;i<header;){
        u8 kind=t[i++];if(!kind)break;if(kind==1)continue;
        if(i>=header)return -1;u32 size=t[i++];if(size<2||size-2>header-i)return -1;
        if(kind==2){if(size!=4)return -1;u16 n=get16(t+i);if(!n)return -1;if(n<*mss)*mss=n;}
        i+=size-2;
    }
    return 0;
}
void rs_tcp_input(struct RsApp* a,const struct WifiVirtualPacket* packet){
    if(packet->size!=sizeof(*packet)||packet->handle!=a->handle||!packet->peer||packet->length<40||packet->length>1500)return;
    const u8* ip=packet->data;const u8* t=ip+20;u32 size=packet->length;
    if(ip[0]!=0x45||ip[9]!=6||get16(ip+2)!=size||(get16(ip+6)&0xbfff)||rs_checksum(ip,20,0)||!rs_constant(ip+16,a->address,4))return;
    u16 local=get16(t+2);
    u32 header=(u32)(t[12]>>4)*4;if(header<20||header>size-20||(local!=80&&local!=443)||!get16(t)||rs_checksum(t,size-20,rs_tcp_sum(ip,size-20)))return;
    if(local==443&&!a->tls)return;
    u8 flags=t[13];if(flags&32)return;u32 length=size-20-header,seq=get32(t+4),ack=get32(t+8);u16 mss;
    if(options(t,header,&mss))return;
    struct RsClient* c=0;struct RsClient* free_slot=0;u32 same=0;
    for(int i=0;i<RS_CLIENTS;i++){
        struct RsClient* p=&a->clients[i];
        if(!p->state){if(!free_slot)free_slot=p;continue;}
        if(p->peer==packet->peer&&rs_constant(p->ip,ip+12,4)){same++;if(p->port==get16(t)&&(p->local_port?p->local_port:80)==local)c=p;}
    }
    if(!c){
        if((flags&(SYN|ACK|RST|FIN))!=SYN||length||!free_slot||same>=2)return;
        u8 random[4];if(rs_random(random,4))return;
        c=free_slot;rs_zero(c,sizeof(*c));c->state=1;c->generation=++a->generation;
        if(!c->generation)c->generation=++a->generation;
        c->peer=packet->peer;rs_copy(c->ip,ip+12,4);c->port=get16(t);c->local_port=local;c->mss=mss;c->window=get16(t+14);
        c->rx_next=seq+1;c->tx_una=c->tx_next=get32(random);rs_zero(random,sizeof(random));
        c->created=c->last=a->now;queue(a,c,SYN|ACK,0,0);return;
    }
    if(flags&RST){if(seq==c->rx_next)rs_client_reset(a,c);else ack_only(a,c);return;}
    if(c->state==1){
        if((flags&(SYN|ACK|FIN))==SYN&&!length&&seq+1==c->rx_next){retry(a,c,0);return;}
        if(!(flags&ACK)||(flags&SYN)||seq!=c->rx_next||ack!=c->tx_next||!c->flight_sent)return;
        acknowledge(a,c,ack);c->state=2;
        if(rs_secure(c)&&rs_tls_accept(a,c)){(void)transmit(a,c,c->tx_next,RST|ACK,0,0);rs_client_reset(a,c);return;}
    }
    if((flags&SYN)||!(flags&ACK)||(int)(ack-c->tx_next)>0){ack_only(a,c);return;}
    if(c->flight_flags&&!c->flight_sent&&(int)(ack-c->tx_una)>0){ack_only(a,c);return;}
    if((int)(seq-c->rx_next)>0){ack_only(a,c);return;}
    u32 skip=c->rx_next-seq;
    if(skip>length){ack_only(a,c);return;}
    c->window=get16(t+14);acknowledge(a,c,ack);c->last=a->now;
    const u8* data=t+header+skip;u32 received=length-skip;
    if(received){
        if(c->peer_fin){ack_only(a,c);return;}
        if(c->tls){
            u32 used=rs_tls_receive(a,c,data,received);c->rx_next+=used;
            if(used<received){ack_only(a,c);return;}
        }else if(!c->answered&&!c->auth_wait){
            if(received>RS_REQUEST-c->rx_length){rs_reply(c,413,"text/plain","Request too large.\n",0);}
            else{rs_copy(c->request+c->rx_length,data,received);c->rx_length+=received;c->request[c->rx_length]=0;}
        }
        if(!c->tls){c->rx_next+=received;if(!c->answered&&!c->auth_wait)rs_http(a,c);}
    }
    if((flags&FIN)&&!c->peer_fin){c->rx_next++;c->peer_fin=1;}
    if(received||(flags&FIN))ack_only(a,c);
    if(!c->tls&&c->peer_fin&&!c->answered&&!c->auth_wait)rs_reply(c,400,"text/plain","Incomplete request.\n",0);
    if(c->state==3&&c->peer_fin&&!c->flight_flags){c->state=4;c->wait_at=a->now;}
}
void rs_tcp_poll(struct RsApp* a){
    for(int i=0;i<RS_CLIENTS;i++){
        struct RsClient* c=&a->clients[i];if(!c->state)continue;
        if((!c->auth_wait&&(u32)(a->now-c->created)>=30000)||(c->state==4&&(u32)(a->now-c->wait_at)>=2000)){
            rs_client_reset(a,c);continue;
        }
        int tls_done=0;
        if(c->tls&&c->state==2){
            tls_done=rs_tls_poll(a,c);
            if(tls_done<0){(void)transmit(a,c,c->tx_next,RST|ACK,0,0);rs_client_reset(a,c);continue;}
            if(!c->advertised_window&&rs_tls_capacity(a,c))ack_only(a,c);
        }
        if(c->flight_flags){
            if(c->tx_pending){if((u32)(a->now-c->busy_at)>=50)retry(a,c,1);continue;}
            u32 delay=1000U<<(c->retries<3?c->retries:3);
            if((u32)(a->now-c->flight_at)>=delay){if(c->retries>=4){rs_client_reset(a,c);continue;}retry(a,c,1);}
            continue;
        }
        if(c->state!=2)continue;
        if(c->tls){
            u32 n=c->mss;if(n>c->window)n=c->window;
            if(n)n=rs_tls_send(a,c,c->flight,n);
            if(n)queue(a,c,ACK|8,c->flight,n);
            else if(tls_done&&!c->fin_sent){c->fin_sent=1;c->state=3;queue(a,c,ACK|FIN,0,0);}
            continue;
        }
        if(!c->answered)continue;
        if(c->response_offset<c->response_length){
            u32 n=c->response_length-c->response_offset;if(n>c->mss)n=c->mss;if(n>c->window)n=c->window;
            if(n){queue(a,c,ACK|8,(const u8*)c->response+c->response_offset,n);if(c->state)c->response_offset+=n;}
        }else if(!c->fin_sent){c->fin_sent=1;c->state=3;queue(a,c,ACK|FIN,0,0);}
    }
}
int rs_poll(struct RsApp* a){
    a->now=a->api->uptime_ms();
    /* Rebind a changed NODE management lease before checking the old endpoint. */
    rs_backend_poll(a);
    if(a->fatal)return -1;
    if(!a->handle&&a->restart_pending)return 0;
    if((u32)(a->now-a->last_check)>=1000){
        struct WifiVirtualDevice d;rs_zero(&d,sizeof(d));
        int rc=a->wifi.vstatus(a->api,a->handle,&d,sizeof(d));a->last_check=a->now;
        if(rc==WIFI_HOTSPOT_BUSY)a->last_check=a->now-900;
        else if(rc||d.size!=sizeof(d)||d.handle!=a->handle||!rs_constant(d.address,a->address,4)){a->fatal=1;return -1;}
    }
    for(int i=0;i<16;i++){
        struct WifiVirtualPacket p;rs_zero(&p,sizeof(p));
        int rc=a->wifi.recv(a->api,a->handle,&p,sizeof(p));
        if(rc==WIFI_VDEV_EMPTY||rc==WIFI_HOTSPOT_BUSY)break;
        if(rc){a->fatal=1;return -1;}
        rs_tcp_input(a,&p);rs_zero(&p,sizeof(p));
    }
    rs_auth_poll(a);rs_tcp_poll(a);rs_inventory_poll(a);return a->fatal?-1:0;
}
void rs_cleanup(struct RsApp* a){
    rs_device_checkpoint(a,1);
    if(a->handle&&a->wifi.close){
        u32 start=a->api->uptime_ms();
        for(u32 i=0;i<2000;i++){
            if(a->wifi.close(a->api,a->handle)!=WIFI_HOTSPOT_BUSY)break;
            if((u32)(a->api->uptime_ms()-start)>=2000)break;
            a->api->yield();
        }
        /* Kernel PID/generation teardown also revokes handles on return. */
    }
    rs_tls_cleanup(a);rs_kdf_clear();rs_zero(a,sizeof(*a));
}
