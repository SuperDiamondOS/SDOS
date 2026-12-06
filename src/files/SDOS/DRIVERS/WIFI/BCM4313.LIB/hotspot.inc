/* SPDX-License-Identifier: GPL-2.0-or-later
 * D11 AP mode shares only radio/DMA setup with the station implementation.
 * Authentication, association, replay windows and queues are per station.
 */
#include "ap_auth.h"
#include "ap_frames.h"
#define AP_PS_QUEUE 4U
#define AP_RX_QUEUE 64U
#define AP_FEATURES (WIFI_AP_CAP_HT20|WIFI_AP_CAP_RX_SGI20)
#define AP_MAC ((MAC_SCAN & ~0x01100000U) | 0x00440000U)
struct ApPacket {usize size;u32 generation;u8 bytes[1514];};
struct ApStation {
    struct WifiApClient auth;
    u8 mac[6],used,authenticated,associated,sleeping;
    struct WifiApPeerCaps caps;
    u16 sequence[17],assoc_sequence;
    u32 seq_valid;
    u32 seen,rx,tx,head,count,generation;
    u32 tx_acked,tx_retries,tx_failed;
    struct WifiApTxRates rates;
    u64 tx_pn,rx_pn[17];
    struct ApPacket pending[AP_PS_QUEUE];
};
struct WifiAp {
    struct WifiApCredentials credentials;
    struct WifiHotspotConfig config;
    struct ApStation stations[WIFI_HOTSPOT_MAX_CLIENTS];
    struct ApPacket received[AP_RX_QUEUE];
    u32 head,count,rx,tx,dropped,rx_dropped,rx_rejected,tx_busy,template_update,probe_time,probe_count,generation;
    u16 sequence;
    int polling;
};
static u32 ap_now(struct ScanContext* c){return c->api->uptime_ms();}
static void ap_copy(void* out,const void* in,usize n){u8* d=out;const u8* s=in;while(n--)*d++=*s++;}
static void ap_put16(u8* p,u16 v){p[0]=(u8)v;p[1]=(u8)(v>>8);}
static void ap_header(struct ScanContext* c,u8* f,u8 type,const u8 mac[6]){
    zero(f,24);f[0]=type;
    ap_copy(f+4,mac,6);ap_copy(f+10,c->link.mac,6);ap_copy(f+16,c->link.mac,6);
    ap_put16(f+22,(u16)(c->ap->sequence++<<4));
}
static struct ApStation* ap_find(struct WifiAp* a,const u8 mac[6]){
    for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++)if(a->stations[i].used&&wifi_constant_equal(a->stations[i].mac,mac,6))return &a->stations[i];
    return 0;
}
static u32 ap_tx_generation(struct ScanContext* c,const u8* mac){
    struct ApStation* s=c->ap?ap_find(c->ap,mac):0;
    return s?s->generation:0;
}
static u8 ap_tx_rate(struct ScanContext* c,const u8* mac,u32 generation){
    struct ApStation* s=c->ap?ap_find(c->ap,mac):0;
    return s&&s->generation==generation?wifi_ap_tx_rate(&s->rates):2;
}
static u8 ap_tx_fallback(struct ScanContext* c,const u8* mac,u32 generation){
    struct ApStation* s=c->ap?ap_find(c->ap,mac):0;
    return s&&s->generation==generation?wifi_ap_tx_fallback(&s->rates):2;
}
static void ap_tx_feedback(struct ScanContext* c,const u8* mac,u32 generation,u8 rate,u16 status,u16 phy){
    struct ApStation* s=c->ap?ap_find(c->ap,mac):0;
    if(!s||s->generation!=generation)return;
    u32 attempts=(status>>12)&15U;
    if(attempts>1)s->tx_retries+=attempts-1;
    if((status&2)&&!(status&0x1c)&&!phy)s->tx_acked++;else s->tx_failed++;
    wifi_ap_tx_feedback(&s->rates,rate,status,phy);
}
static void ap_drop(struct ScanContext* c,struct ApStation* s,int notify){
    if(!s->used)return;
    if(notify){u8 f[26];ap_header(c,f,0xc0,s->mac);ap_put16(f+24,3);(void)transmit_deferred(c,f,sizeof(f));}
    wifi_ap_client_reset(&c->ap->credentials,&s->auth);
    wifi_wipe(s,sizeof(*s));
}
static void ap_kick_all(struct ScanContext* c){
    for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++)ap_drop(c,&c->ap->stations[i],1);
    c->ap->head=c->ap->count=0;
}
static int ap_eapol(struct ScanContext* c,struct ApStation* s,const u8* p,usize n){
    u8 f[400];if(n>sizeof(f)-32)return -1;
    ap_header(c,f,8,s->mac);f[1]=2;
    f[24]=f[25]=0xaa;f[26]=3;f[27]=f[28]=f[29]=0;f[30]=0x88;f[31]=0x8e;
    ap_copy(f+32,p,n);return transmit_deferred(c,f,32+n);
}
static void ap_templates(struct ScanContext* c,int initial){
    u8 image[256],pending[WIFI_AP_TIM_BYTES]={0};
    for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++)if(c->ap->stations[i].count)
        pending[(i+1)/8]|=(u8)(1U<<((i+1)%8));
    zero(image,sizeof(image));
    usize n=wifi_ap_beacon_ex(image+6,sizeof(image)-6,&c->ap->config,c->link.mac,0,
                            pending,sizeof(pending),AP_FEATURES,0,0,0,0);
    if(!n)return;
    /* Template starts with a six-byte long-preamble 1 Mbps PLCP. D11 PSM
       supplies the beacon timestamp/sequence at TBTT, not the polling loop. */
    image[0]=10;image[1]=4;ap_put16(image+2,(u16)((n+4)*8));
    u32 cmd=read32(c,0x124);int which=initial?0:!(cmd&1)?0:!(cmd&2)?1:-1;
    if(which<0)return;
    wr(c,0x130,which?0x468:0x68);
    usize size=(n+6+3)&~(usize)3;
    for(usize i=0;i<size;i+=4)write32(c,0x134,le32(image+i));
    shm(c,which?0x1a:0x18,(u16)(n+6));
    for(usize i=36;i+2<n;){u8 tag=image[6+i],len=image[7+i];
        if(tag==5){shm(c,0x1e,(u16)(i+6));break;}i+=2+len;}
    shm(c,0x12,1);shm(c,0x54,0x40);shm(c,0xb0,2);
    wr(c,0x124,cmd|(1U<<which));c->ap->template_update=ap_now(c);
}
static int ap_send_station(struct ScanContext* c,struct ApStation* s,const u8* e,usize n,int force){
    if(!s->associated||!wifi_ap_client_authorized(&s->auth))return -1;
    if(s->sleeping&&!force){
        if(s->count==AP_PS_QUEUE){c->ap->tx_busy++;return 1;}
        struct ApPacket* q=&s->pending[(s->head+s->count)%AP_PS_QUEUE];
        q->size=n;ap_copy(q->bytes,e,n);s->count++;return 0;
    }
    /* Reclaim first, then reject congestion before copying/encrypting or
       consuming a sequence/CCMP PN. No callback below yields before enqueue. */
    int rc=tx_prepare(c,0);
    if(rc){if(rc==2)c->ap->tx_busy++;else c->ap->dropped++;return rc;}
    u8 frame[1600];usize size=wifi_ap_from_ethernet_peer(e,n,c->link.mac,s->mac,c->ap->sequence++,
                                                       &s->caps,1,frame,sizeof(frame));
    if(!size)return -1;
    if(s->count>1)frame[1]|=0x20;
    if(c->ap->config.mode!=WIFI_HOTSPOT_OPEN){
        if(s->tx_pn>=0xffffffffffffULL){ap_drop(c,s,1);return -1;}
        if(wifi_ccmp_encrypt(s->auth.ptk+32,frame,&size,sizeof(frame),++s->tx_pn))return -1;
    }
    /* A separate ACK-driven rate controller belongs to each association. */
    rc=tx_enqueue(c,frame,size,2,0);
    if(!rc){s->tx++;c->ap->tx++;}
    else if(rc==2)c->ap->tx_busy++;
    else c->ap->dropped++;
    return rc;
}
static void ap_ps_release(struct ScanContext* c,struct ApStation* s){
    if(!s->count)return;
    struct ApPacket* p=&s->pending[s->head];
    if(!ap_send_station(c,s,p->bytes,p->size,1)){s->head=(s->head+1)%AP_PS_QUEUE;s->count--;}
}
static void ap_assoc_reply(struct ScanContext* c,struct ApStation* s,const u8 mac[6],u8 type,u16 status){
    u8 f[128];ap_header(c,f,type,mac);
    ap_put16(f+24,(u16)(1|(c->ap->config.mode==WIFI_HOTSPOT_OPEN?0:16)));
    ap_put16(f+26,status);ap_put16(f+28,status?0:(u16)(0xc001U+(u32)(s-c->ap->stations)));
    usize n=wifi_ap_capability_ies(f+30,sizeof(f)-30,(u8)c->link.channel,status?0:AP_FEATURES,
                                  s&&!status?&s->caps:0);
    if(n)(void)transmit_deferred(c,f,30+n);
}
static void ap_management(struct ScanContext* c,u8* f,usize n){
    struct WifiAp* a=c->ap;
    if(n<24||(f[1]&0xc7)||(f[22]&15)||(f[10]&1))return;
    int broadcast=1;for(int i=0;i<6;i++)if(f[4+i]!=255)broadcast=0;
    if(!broadcast&&!wifi_constant_equal(f+4,c->link.mac,6))return;
    if(f[0]==0x40){
        if(!wifi_ap_probe_matches_ex(f+24,n-24,a->config.ssid,a->config.flags))return;
        u32 now=ap_now(c);if((u32)(now-a->probe_time)>=1000){a->probe_time=now;a->probe_count=0;}
        if(a->probe_count++>=20)return;
        u8 reply[256];usize bytes=wifi_ap_beacon_ex(reply,sizeof(reply),&a->config,c->link.mac,a->sequence++,0,0,
            AP_FEATURES,read32(c,0x180),read32(c,0x184),1,f+10);
        if(bytes)(void)transmit_deferred(c,reply,bytes);
        return;
    }
    if(broadcast||!wifi_constant_equal(f+16,c->link.mac,6))return;
    struct ApStation* s=ap_find(a,f+10);
    if(f[0]==0xb0&&n>=30){
        u16 status=le16(f+24)?13:le16(f+26)!=1?14:0;
        if(!status&&!s)for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++)if(!a->stations[i].used){s=&a->stations[i];break;}
        if(!s&&!status)status=17;
        /* A retried auth request must not reinstall an already negotiated key. */
        if(!status&&!(s->used&&s->authenticated&&(f[1]&8))){
            ap_drop(c,s,0);s->used=s->authenticated=1;ap_copy(s->mac,f+10,6);s->seen=ap_now(c);
        }
        u8 reply[30];ap_header(c,reply,0xb0,f+10);ap_put16(reply+24,0);ap_put16(reply+26,2);ap_put16(reply+28,status);
        (void)transmit_deferred(c,reply,sizeof(reply));return;
    }
    if((f[0]==0||f[0]==0x20)&&n>=(f[0]?34U:28U)){
        usize h=f[0]?34:28;u16 status=!s||!s->authenticated?9:0;
        struct WifiApPeerCaps caps;
        if(!status)status=(u16)wifi_ap_association_caps(f+h,n-h,a->config.ssid,
                                  a->config.mode!=WIFI_HOTSPOT_OPEN,AP_FEATURES,&caps);
        if(status){ap_assoc_reply(c,s,f+10,f[0]?0x30:0x10,status);return;}
        u16 sequence=le16(f+22);
        if(s->associated&&(f[1]&8)&&s->assoc_sequence==sequence){
            ap_assoc_reply(c,s,f+10,f[0]?0x30:0x10,0);return;}
        wifi_ap_client_reset(&a->credentials,&s->auth);s->associated=1;s->assoc_sequence=sequence;
        s->sleeping=0;s->tx_pn=0;zero(s->rx_pn,sizeof(s->rx_pn));
        s->seq_valid=0;s->count=s->head=0;s->seen=ap_now(c);
        s->caps=caps;s->tx_acked=s->tx_retries=s->tx_failed=0;
        wifi_ap_tx_rates_init(&s->rates,caps.rates,caps.rate_count,caps.ht20?caps.ht_mcs:0);
        if(!++a->generation){a->generation=1;a->count=a->head=0;}
        s->generation=a->generation;
        ap_assoc_reply(c,s,f+10,f[0]?0x30:0x10,0);
        const u8* rsn=0;usize rn=0;
        for(usize i=h;i+2<=n;i+=2+f[i+1])if(f[i]==48){rsn=f+i;rn=(usize)f[i+1]+2;break;}
        u8 out[WIFI_AP_AUTH_OUTPUT];usize bytes=0;
        int rc=wifi_ap_client_begin(&a->credentials,&s->auth,s->mac,rsn,rn,ap_now(c),out,sizeof(out),&bytes);
        if(rc<0){ap_drop(c,s,1);return;}if(bytes)(void)ap_eapol(c,s,out,bytes);
        return;
    }
    if(s&&s->associated&&s->caps.ht20&&f[0]==0xd0&&n>=33&&f[24]==3&&f[25]==0){
        /* Single HT MPDUs/A-MSDUs work without a Block ACK reorder engine. */
        u8 reply[33]={0};ap_header(c,reply,0xd0,s->mac);
        reply[24]=3;reply[25]=1;reply[26]=f[26];reply[27]=37;reply[29]=f[27]&0x3e;
        (void)transmit_deferred(c,reply,sizeof(reply));return;
    }
    if(s&&(f[0]==0xc0||f[0]==0xa0)&&n>=26)ap_drop(c,s,0);
}
static void ap_queue_ethernet(struct WifiAp* a,struct ApStation* s,const u8* ethernet,usize bytes){
    struct ApPacket* p=&a->received[(a->head+a->count)%AP_RX_QUEUE];
    p->size=bytes;p->generation=s->generation;
    ap_copy(p->bytes,ethernet,bytes);a->count++;a->rx++;s->rx++;
}
static void ap_receive_frame(struct ScanContext* c,u8* f,usize n){
    struct WifiAp* a=c->ap;
    if(n==16&&f[0]==0xa4&&wifi_constant_equal(f+4,c->link.mac,6)){
        struct ApStation* s=ap_find(a,f+10);
        if(s&&s->associated&&wifi_ap_client_authorized(&s->auth)&&(le16(f+2)&0x3fff)==1U+(u32)(s-a->stations)){
            if(s->count)ap_ps_release(c,s);
            else{u8 reply[24];ap_header(c,reply,0x48,s->mac);reply[1]=2;(void)transmit_deferred(c,reply,sizeof(reply));}
        }
        return;
    }
    if(n<24)return;
    if(!(f[0]&0x0c)){ap_management(c,f,n);return;}
    if((f[0]&0x0f)!=8||(f[1]&0x87)!=1||(f[22]&15)||!wifi_constant_equal(f+4,c->link.mac,6))return;
    struct ApStation* s=ap_find(a,f+10);if(!s||!s->associated)return;
    int qos=!!(f[0]&0x80),null_data=f[0]==0x48||f[0]==0xc8;
    if(f[0]!=8&&f[0]!=0x88&&!null_data)return;
    usize h=qos?26:24;
    if(n<h||(qos&&(!s->caps.wmm||(f[24]&0x6f)>7)))return;
    u32 tid=qos?f[24]&15:16;
    int amsdu=qos&&!!(f[24]&0x80);
    if(amsdu&&(null_data||!s->caps.ht20))return;
    int encrypted=!!(f[1]&0x40);
    if(encrypted){
        if(!wifi_ap_client_authorized(&s->auth)||a->config.mode==WIFI_HOTSPOT_OPEN||n<h+16||
           (f[h+3]&0xc0)||wifi_ccmp_decrypt(s->auth.ptk+32,f,&n,&s->rx_pn[tid])){a->dropped++;a->rx_rejected++;return;}
    }
    if(null_data){
        if(!wifi_ap_client_authorized(&s->auth))return;
        /* Legacy power-save null frames/PS-Poll are unprotected even on WPA2.
           They can signal sleep, but cannot keep a secured association alive
           or move any plaintext payload through its controlled port. */
        if(encrypted||a->config.mode==WIFI_HOTSPOT_OPEN)s->seen=ap_now(c);
        s->sleeping=!!(f[1]&0x10);
        if(!s->sleeping)ap_ps_release(c,s);
        return;
    }
    u8 ethernet[1514];int bytes=0;
    if(!amsdu){bytes=wifi_ap_to_ethernet_peer(f,n,&s->caps,ethernet,sizeof(ethernet));if(bytes<=0)return;}
    if(!amsdu&&ethernet[12]==0x88&&ethernet[13]==0x8e){
        if(!wifi_constant_equal(ethernet,c->link.mac,6))return;
        u8 reply[WIFI_AP_AUTH_OUTPUT];usize written=0;
        int rc=wifi_ap_client_input(&a->credentials,&s->auth,ethernet+14,(usize)bytes-14,ap_now(c),reply,sizeof(reply),&written);
        if(rc<0){ap_drop(c,s,1);return;}
        if(rc>0)s->seen=ap_now(c);
        if(written)(void)ap_eapol(c,s,reply,written);
        return;
    }
    if(!wifi_ap_client_authorized(&s->auth)||(a->config.mode!=WIFI_HOTSPOT_OPEN&&!encrypted)){a->dropped++;a->rx_rejected++;return;}
    u16 sequence=le16(f+22);if((f[1]&8)&&(s->seq_valid&(1U<<tid))&&sequence==s->sequence[tid])return;
    if(amsdu){
        /* Validate every subframe, including address binding, before releasing
           any data. Reserve capacity for the whole authenticated aggregate. */
        if(wifi_ap_amsdu_validate(f,n,&s->caps)){a->dropped++;a->rx_rejected++;return;}
        usize cursor=0;u32 count=0;
        while((bytes=wifi_ap_amsdu_next(f,n,&s->caps,&cursor,ethernet,sizeof(ethernet)))>0)count++;
        if(bytes<0||!count){a->dropped++;a->rx_rejected++;return;}
        if(count>AP_RX_QUEUE-a->count){a->dropped+=count;a->rx_dropped+=count;return;}
        cursor=0;
        while((bytes=wifi_ap_amsdu_next(f,n,&s->caps,&cursor,ethernet,sizeof(ethernet)))>0)
            ap_queue_ethernet(a,s,ethernet,(usize)bytes);
    }else{
        /* Address 1 is our BSSID, but the Ethernet destination may be the
           NODE uplink gateway or management MAC. The kernel owns bridging
           versus routed-client isolation; the radio only authenticates RX. */
        if(a->count==AP_RX_QUEUE){a->dropped++;a->rx_dropped++;return;}
        ap_queue_ethernet(a,s,ethernet,(usize)bytes);
    }
    s->seen=ap_now(c);s->sleeping=!!(f[1]&0x10);
    s->seq_valid|=1U<<tid;s->sequence[tid]=sequence;
}
static int start_hotspot(struct ScanContext* c,const struct WifiHotspotConfig* config){
    if(config->mode!=WIFI_HOTSPOT_OPEN){u8 seed[16];int rc=wifi_random(seed,sizeof(seed));wifi_wipe(seed,sizeof(seed));
        if(rc)return stage(c,"Secure hotspot requires hardware random-number support",WIFI_HOTSPOT_NO_ENTROPY);}
    c->ap=c->api->mem_alloc(sizeof(*c->ap));if(!c->ap)return stage(c,"No memory for hotspot",-3);
    zero(c->ap,sizeof(*c->ap));c->ap->config=*config;
    usize len=0;while(len<sizeof(config->ssid)&&config->ssid[len])len++;
    int rc=wifi_ap_credentials_init(&c->ap->credentials,(const u8*)config->ssid,len,c->info.mac,config->mode,config->password);
    wifi_wipe(c->ap->config.password,sizeof(c->ap->config.password));
    if(rc)return stage(c,"Invalid hotspot credentials or secure entropy unavailable",rc);
    c->link.channel=config->channel?config->channel:6;c->ap->config.channel=c->link.channel;
    ap_copy(c->link.mac,c->info.mac,6);ap_copy(c->link.bssid,c->info.mac,6);
    ap_copy(c->link.ssid,config->ssid,sizeof(c->link.ssid));
    progress(c,"Starting access point (2.4 GHz, per-client adaptive rates)...");
    if(channel(c,(u8)c->link.channel))return stage(c,"Hotspot channel setup failed",-55);
    wr(c,0x120,MAC_SCAN);if(wait_bits(c,0x128,1,1,10000))return stage(c,"Hotspot MAC suspend failed",-55);
    if(wifi_lcn_tx_prepare(&c->info))return stage(c,"Hotspot radio TX calibration failed",-55);
    tx_mac_setup(c);
    /* Host handles probe requests. Do not emit the unused firmware probe
       template; Linux uses a one-microsecond expiry to disable that path. */
    shm(c,0x74,1);shm(c,0x48,(u16)len);
    for(u32 i=0;i<32;i+=2){u16 v=i<len?(u8)config->ssid[i]:0;
        if(i+1<len)v|=(u16)(u8)config->ssid[i+1]<<8;
        shm(c,0x160+i,v);}
    write16(c,0x420,0x20);for(u32 i=0;i<3;i++)write16(c,0x422,le16(c->info.mac+i*2));
    write16(c,0x420,0x23);for(u32 i=0;i<3;i++)write16(c,0x422,le16(c->info.mac+i*2));
    if(tx_start(c))return c->result->error;
    wr(c,0x120,AP_MAC|0x10000000U); /* hold TBTT while programming timers/templates */
    wr(c,0x124,read32(c,0x124)&~3U);wr(c,0x180,0);wr(c,0x184,0);
    wr(c,0x188,(100U<<10)<<6);wr(c,0x18c,100U<<10);
    ap_templates(c,1);wr(c,0x120,AP_MAC|1U);
    c->link.connected=1;connection_message(c,"Hotspot active; waiting for clients",0);stage(c,c->link.stage,0);return 0;
}
static void release_hotspot(struct ScanContext* c){
    if(!c->ap)return;
    wifi_ap_credentials_clear(&c->ap->credentials);
    wifi_wipe(c->ap,sizeof(*c->ap));c->api->mem_free(c->ap);c->ap=0;
}
static void bcm4313_hotspot_poll(void){
    struct ScanContext* c=connected;if(!c||!c->ap||!c->link.connected||c->tx_stopping||c->ap->polling)return;
    c->ap->polling=1;
    if(!map(c,D11)||tx_service(c)){c->ap->polling=0;return;}
    u32 started=ap_now(c);
    for(u32 i=0;i<64&&c->ap->count<AP_RX_QUEUE;i++){
        u32 before=c->consumer;usize n=0;int rc=receive(c,c->station_frame,RX_BYTES,&n);
        if(rc<0){c->link.connected=0;connection_message(c,"Hotspot receive DMA failed",rc);break;}
        if(rc>0)ap_receive_frame(c,c->station_frame,n);
        /* A discarded descriptor is progress, not an empty RX ring. Count it
           against both budgets, then service valid traffic behind it. */
        else if(c->consumer==before)break;
        if((u32)(ap_now(c)-started)>=2)break;}
    u32 now=ap_now(c);
    for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++){
        struct ApStation* s=&c->ap->stations[i];if(!s->used)continue;
        if((u32)(now-s->seen)>(s->associated?300000U:10000U)){ap_drop(c,s,1);continue;}
        if(s->associated&&!wifi_ap_client_authorized(&s->auth)){u8 out[WIFI_AP_AUTH_OUTPUT];usize n=0;
            int rc=wifi_ap_client_poll(&c->ap->credentials,&s->auth,now,out,sizeof(out),&n);
            if(rc<0){ap_drop(c,s,1);continue;}if(n)(void)ap_eapol(c,s,out,n);}
        if(!s->sleeping)ap_ps_release(c,s);
    }
    if((u32)(now-c->ap->template_update)>=50)ap_templates(c,0);
    c->ap->polling=0;
}
static int bcm4313_hotspot_status(struct WifiHotspotStatus* out,usize size){
    if(!out||size<sizeof(*out))return WIFI_HOTSPOT_INVALID;
    zero(out,sizeof(*out));out->size=sizeof(*out);
    struct ScanContext* c=connected;if(!c||!c->ap)return 0;
    struct WifiAp* a=c->ap;out->active=c->link.connected;out->mode=a->config.mode;out->channel=c->link.channel;
    out->error=c->link.error;ap_copy(out->ssid,a->config.ssid,sizeof(out->ssid));ap_copy(out->mac,c->link.mac,6);
    ap_copy(out->stage,c->link.stage,sizeof(out->stage));out->rx_packets=a->rx;out->tx_packets=a->tx;out->dropped=a->dropped;
    out->driver_dropped=a->dropped+c->result->rejected;out->dropped=out->driver_dropped;
    out->rx_dropped=a->rx_rejected+a->rx_dropped+c->result->rejected;
    out->rx_queue_dropped=a->rx_dropped;out->tx_busy=a->tx_busy;
    out->tx_acked=c->link.tx_acked;out->tx_retries=c->link.tx_retries;out->tx_failed=c->link.tx_failed;
    out->tx_pending=tx_used(c)+c->tx_backlog_count;out->rx_pending=a->count;
    wifi_ap_otp_status(&a->credentials,ap_now(c),&out->otp_available,&out->otp_seconds_left);
    for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++)if(a->stations[i].used){
        struct ApStation* s=&a->stations[i];struct WifiHotspotClient* d=&out->stations[i];
        ap_copy(d->mac,s->mac,6);d->associated=s->associated;d->authorized=wifi_ap_client_authorized(&s->auth);
        d->used_otp=wifi_ap_client_used_otp(&s->auth);d->rx_packets=s->rx;d->tx_packets=s->tx;d->session_id=s->generation;if(s->associated)out->clients++;
        d->tx_rate_kbps=wifi_rate_kbps(wifi_ap_tx_rate(&s->rates));d->tx_max_kbps=wifi_tx_max_kbps(&s->rates.base);
        d->tx_acked=s->tx_acked;d->tx_retries=s->tx_retries;d->tx_failed=s->tx_failed;d->ht20=s->caps.ht20;
        out->tx_pending+=s->count;
    }return 0;
}
static int bcm4313_hotspot_start(const struct KernelApi* api,const struct WifiHotspotConfig* config,struct WifiHotspotStatus* out,usize size){
    if(!api||!api->uptime_ms||!api->mem_alloc||!api->mem_free||!config||config->size!=sizeof(*config)||
       (config->flags&~WIFI_HOTSPOT_KNOWN_FLAGS)||config->channel>11||
       config->mode>WIFI_HOTSPOT_OTP_ONLY||!out||size<sizeof(*out))return WIFI_HOTSPOT_INVALID;
    if(busy)return WIFI_HOTSPOT_BUSY;
    struct WifiScanResult* result=api->mem_alloc(sizeof(*result));if(!result)return -3;
    struct WifiConnectionStatus link={0};int rc=radio_run(api,result,sizeof(*result),0,&link,config);
    if(!rc)return bcm4313_hotspot_status(out,size);
    zero(out,sizeof(*out));out->size=sizeof(*out);out->error=rc;ap_copy(out->stage,link.stage,sizeof(out->stage));
    api->mem_free(result);return rc;
}
static int bcm4313_hotspot_stop(void){return connected&&!connected->ap?WIFI_HOTSPOT_BUSY:bcm4313_disconnect();}
static int bcm4313_hotspot_control(u32 op,const void* request,void* result,usize size){
    struct ScanContext* c=connected;if(!c||!c->ap)return WIFI_HOTSPOT_NOT_RUNNING;
    if(op==WIFI_HOTSPOT_OTP){
        const struct WifiHotspotOtpRequest* r=request;struct WifiHotspotOtp* out=result;
        if(!r||r->size!=sizeof(*r)||!out||size<sizeof(*out))return WIFI_HOTSPOT_INVALID;
        zero(out,sizeof(*out));int rc=wifi_ap_generate_otp(&c->ap->credentials,r->timeout_seconds,ap_now(c),out->password);
        if(!rc){out->size=sizeof(*out);out->timeout_seconds=r->timeout_seconds?r->timeout_seconds:WIFI_HOTSPOT_DEFAULT_OTP_SECONDS;}return rc;
    }
    int rc=WIFI_HOTSPOT_INVALID;
    if(op==WIFI_HOTSPOT_MODE){const struct WifiHotspotMode* r=request;
        if(r&&r->size==sizeof(*r)){
            if(r->mode!=WIFI_HOTSPOT_OPEN){u8 seed[16];int random=wifi_random(seed,sizeof(seed));wifi_wipe(seed,sizeof(seed));
                if(random)return WIFI_HOTSPOT_NO_ENTROPY;}
            rc=wifi_ap_set_mode(&c->ap->credentials,r->mode);if(!rc)c->ap->config.mode=r->mode;}}
    if(op==WIFI_HOTSPOT_SETPASSWD){const struct WifiHotspotPassword* r=request;
        if(r&&r->size==sizeof(*r))rc=wifi_ap_set_password(&c->ap->credentials,r->password);}
    if(!rc){ap_kick_all(c);wr(c,0x120,AP_MAC);if(wait_bits(c,0x128,1,1,10000))return tx_fail(c,"Hotspot beacon reconfiguration failed",-55);
        wr(c,0x124,read32(c,0x124)&~3U);ap_templates(c,1);wr(c,0x120,AP_MAC|1U);}
    return rc;
}
static int bcm4313_hotspot_send(const u8* f,usize n){
    struct ScanContext* c=connected;if(!c||!c->ap||!c->link.connected||!f||n<14||n>1514)return -1;
    int sent=0,failed=0;
    for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++){
        struct ApStation* s=&c->ap->stations[i];if(!s->used||!wifi_ap_client_authorized(&s->auth))continue;
        if((f[0]&1)||wifi_constant_equal(f,s->mac,6)){if(ap_send_station(c,s,f,n,0))failed=1;else sent++;}
    }return failed?1:sent?0:-1;
}
static int bcm4313_hotspot_receive(u8* f,usize cap){
    struct ScanContext* c=connected;if(!c||!c->ap||!f||!c->link.connected||!c->ap->count)return 0;
    struct WifiAp* a=c->ap;
    /* A credential change or deauthentication may precede queue drainage. */
    for(u32 i=0;i<AP_RX_QUEUE&&a->count;i++){
        struct ApPacket* p=&a->received[a->head];
        struct ApStation* s=ap_find(a,p->bytes+6);int n=0;
        if(s&&s->generation==p->generation&&wifi_ap_client_authorized(&s->auth)&&p->size<=cap){
            ap_copy(f,p->bytes,p->size);n=(int)p->size;
        }else{a->dropped++;a->rx_rejected++;}
        a->head=(a->head+1)%AP_RX_QUEUE;a->count--;
        if(n)return n;
    }
    return 0;
}
const struct WifiHotspotDriverApi* bcm4313_hotspot_api(void){
    static const struct WifiHotspotDriverApi api={WIFI_HOTSPOT_DRIVER_VERSION,sizeof(api),bcm4313_hotspot_start,bcm4313_hotspot_stop,
        bcm4313_hotspot_control,bcm4313_hotspot_status,bcm4313_hotspot_poll,bcm4313_hotspot_send,bcm4313_hotspot_receive};
    return &api;
}
