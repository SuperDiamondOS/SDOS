/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "management.h"
#include "wpa2.h"

static void zero(void* p,usize n){u8* b=p;while(n--)*b++=0;}
static void copy(void* d,const void* s,usize n){u8* a=d;const u8* b=s;while(n--)*a++=*b++;}
static int same(const u8* a,const u8* b,usize n){while(n--)if(*a++!=*b++)return 0;return 1;}
static u16 le16(const u8* p){return (u16)(p[0]|((u16)p[1]<<8));}
static void put16(u8* p,u16 value){p[0]=(u8)value;p[1]=(u8)(value>>8);}
static int fail(struct WifiManagement* m,int error){m->state=WIFI_MGMT_FAILED;m->error=error;return error;}
static int capabilities(struct WifiScanEntry* e,const u8* ies,usize bytes) {
    e->qos_aifs=7;e->qos_cwmin=5;e->qos_cwmax=10;
    for(usize at=0;at<bytes;) {
        if(bytes-at<2)return -1;
        u8 id=ies[at++],n=ies[at++];if(n>bytes-at)return -1;
        const u8* v=ies+at;
        if(id==45) {
            if(n!=26 || e->ht_present)return -1;
            e->ht_present=1;e->ht_cap=le16(v);e->ht_mcs=v[3];
        } else if(id==61) {
            if(n!=22 || e->ht_operation)return -1;
            e->ht_operation=1;e->ht_primary=v[0];
        } else if(id==221 && n>=4 && !v[0] && v[1]==0x50 && v[2]==0xf2 && v[3]==2) {
            if(n<7 || v[5]!=1 || (v[4]!=0 && v[4]!=1))return -1;
            if(v[4]==1 && n!=24)return -1;
            if(v[4]==0 && n!=7)return -1;
            e->wmm=1;
            if(v[4]==1)for(u32 i=0;i<4;i++) {
                const u8* ac=v+8+i*4;u8 aci=(ac[0]>>5)&3;
                if((ac[1]&15)>(ac[1]>>4) || !(ac[0]&15))return -1;
                /* FIFO 0 is background/TID 1. Be at least as conservative as
                   both BK and BE, with no TXOP bursting or admission claim. */
                if(aci<2) {
                    if((ac[0]&15)>e->qos_aifs)e->qos_aifs=ac[0]&15;
                    if((ac[1]&15)>e->qos_cwmin)e->qos_cwmin=ac[1]&15;
                    if((ac[1]>>4)>e->qos_cwmax)e->qos_cwmax=ac[1]>>4;
                }
            }
        }
        at+=n;
    }
    return 0;
}
static int valid_radio(const struct WifiRadioIo* r){
    return r && r->channel && r->receive && r->transmit &&
        (r->allowed_channels&0x7ffeU) && !(r->mac[0]&1U) &&
        (r->mac[0]|r->mac[1]|r->mac[2]|r->mac[3]|r->mac[4]|r->mac[5]);
}
static int next_channel(struct WifiManagement* m,u32 now) {
    while(++m->channel<=14U) {
        if(!(m->radio.allowed_channels&(1U<<m->channel)))continue;
        if(m->radio.channel(m->radio.context,m->channel))return fail(m,WIFI_ERROR_RADIO);
        m->deadline=now+200U;return 0;
    }
    m->state=WIFI_MGMT_COMPLETE;return 1;
}
int wifi_scan_begin(struct WifiManagement* m,const struct WifiRadioIo* r,u32 now) {
    if(!m)return -1;
    struct WifiRadioIo radio;if(r)radio=*r;
    zero(m,sizeof(*m));
    if(!r || !valid_radio(&radio))return fail(m,WIFI_ERROR_RADIO);
    m->radio=radio;m->state=WIFI_MGMT_SCAN;
    return next_channel(m,now);
}
static void collect(struct WifiManagement* m,const u8* frame,usize size) {
    struct WifiScanEntry entry;zero(&entry,sizeof(entry));
    if(wifi_parse_beacon(frame,size,&entry.network))return;
    if(!entry.network.channel)entry.network.channel=m->channel;
    if(entry.network.channel!=m->channel)return;
    entry.capability=le16(frame+34U);
    if(capabilities(&entry,frame+36,size-36))return;
    for(usize at=36U;at+2U<=size;) {
        u8 id=frame[at++],n=frame[at++];if(n>size-at)return;
        if(id==1U || id==50U)for(u8 i=0;i<n && entry.rate_count<sizeof(entry.rates);i++)
            entry.rates[entry.rate_count++]=frame[at+i];
        if(id==48U && n+2U<=sizeof(entry.rsn)) {
            copy(entry.rsn,frame+at-2U,n+2U);entry.rsn_length=n+2U;
        }
        at+=n;
    }
    for(u32 i=0;i<m->count;i++)if(same(entry.network.bssid,m->networks[i].network.bssid,6U)) {
        if(entry.network.ssid_length || !m->networks[i].network.ssid_length)m->networks[i]=entry;
        return;
    }
    if(m->count<WIFI_SCAN_MAX)m->networks[m->count++]=entry;
}
static usize header(struct WifiManagement* m,u8* frame,u8 type) {
    zero(frame,24U);frame[0]=type;
    copy(frame+4,m->selected.network.bssid,6U);copy(frame+10,m->radio.mac,6U);
    copy(frame+16,m->selected.network.bssid,6U);
    put16(frame+22,(u16)((m->sequence++&4095U)<<4));return 24U;
}
static int send_auth(struct WifiManagement* m,u32 now) {
    u8 frame[30];header(m,frame,0xb0U);
    put16(frame+24,0U);put16(frame+26,1U);put16(frame+28,0U);
    if(m->radio.transmit(m->radio.context,frame,sizeof(frame)))return fail(m,WIFI_ERROR_RADIO);
    m->state=WIFI_MGMT_AUTH;m->deadline=now+1000U;return 0;
}
static int send_assoc(struct WifiManagement* m,u32 now) {
    u8 frame[256];usize n=header(m,frame,0U);
    put16(frame+n,(u16)(m->selected.capability&0x0431U));n+=2U;
    put16(frame+n,10U);n+=2U;
    frame[n++]=0U;frame[n++]=m->selected.network.ssid_length;
    copy(frame+n,m->selected.network.ssid,m->selected.network.ssid_length);n+=m->selected.network.ssid_length;
    u8 first=m->selected.rate_count>8U?8U:m->selected.rate_count;
    frame[n++]=1U;frame[n++]=first;copy(frame+n,m->selected.rates,first);n+=first;
    if(m->selected.rate_count>first) {
        frame[n++]=50U;frame[n++]=m->selected.rate_count-first;
        copy(frame+n,m->selected.rates+first,m->selected.rate_count-first);n+=m->selected.rate_count-first;
    }
    if(m->selected.network.security==3U)n+=wifi_rsn_request(frame+n);
    if(m->ht_requested) {
        static const u8 wmm[]={221,7,0,0x50,0xf2,2,0,1,0};
        copy(frame+n,wmm,sizeof(wmm));n+=sizeof(wmm);
        frame[n++]=45;frame[n++]=26;zero(frame+n,26);
        /* LCN is one stream, HT20 only. SGI receive, long-GI transmit like
           brcmsmac. No LDPC, STBC, greenfield, HT40, PS or delayed BA. */
        put16(frame+n,0x002c);frame[n+2]=0x1c; /* smallest AMPDU, 16 us spacing */
        frame[n+3]=0xff;put16(frame+n+13,72);frame[n+15]=1;n+=26;
    }
    if(m->radio.transmit(m->radio.context,frame,n))return fail(m,WIFI_ERROR_RADIO);
    m->state=WIFI_MGMT_ASSOC;m->deadline=now+1000U;return 0;
}
int wifi_connect_begin(struct WifiManagement* m,const struct WifiRadioIo* r,
                        const struct WifiScanEntry* selected,const char* password,u32 now) {
    if(!m)return -1;
    /* Permit selecting a result in this state's own scan table. */
    struct WifiScanEntry entry;if(selected)entry=*selected;
    struct WifiRadioIo radio;if(r)radio=*r;
    zero(m,sizeof(*m));
    if(!r || !valid_radio(&radio) || !selected)return fail(m,WIFI_ERROR_RADIO);
    r=&radio;m->radio=radio;m->selected=entry;
    m->ht_requested=entry.ht_present && entry.ht_operation && entry.wmm && entry.ht_mcs &&
        entry.ht_primary==entry.network.channel;
    if(!entry.network.ssid_length || entry.network.ssid_length>32U ||
       !entry.rate_count || entry.rate_count>16U || !entry.network.channel || entry.network.channel>14U ||
       !(r->allowed_channels&(1U<<entry.network.channel)) || (entry.network.bssid[0]&1U))return fail(m,-1);
    /* Association is not WPA2 authorization. Never silently downgrade a
       protected network or transmit the user's password in an 802.11 frame. */
    if(entry.network.security==3U) {
        if(!password || !*password || !wifi_rsn_supported(entry.rsn,entry.rsn_length))return fail(m,WIFI_ERROR_SECURITY);
    } else if(entry.network.security || (entry.capability&16U) || (password && *password))return fail(m,WIFI_ERROR_SECURITY);
    if(r->channel(r->context,entry.network.channel))return fail(m,WIFI_ERROR_RADIO);
    return send_auth(m,now);
}
int wifi_management_poll(struct WifiManagement* m,u32 now) {
    if(!m)return -1;
    if(m->state==WIFI_MGMT_FAILED)return m->error;
    if(m->state!=WIFI_MGMT_SCAN && m->state!=WIFI_MGMT_AUTH && m->state!=WIFI_MGMT_ASSOC)return 1;
    for(u32 work=0;work<32U;work++) {
        u8 frame[2304];usize size=0;
        int rc=m->radio.receive(m->radio.context,frame,sizeof(frame),&size);
        if(rc<0)return fail(m,WIFI_ERROR_RADIO);
        if(!rc)break;
        if(size<24U || size>sizeof(frame))continue;
        if(m->state==WIFI_MGMT_SCAN){collect(m,frame,size);continue;}
        if(!same(frame+4,m->radio.mac,6U) || !same(frame+10,m->selected.network.bssid,6U) ||
           !same(frame+16,m->selected.network.bssid,6U) || (frame[1]&0xc7U) || (frame[22]&15U))continue;
        if(frame[0]==0xc0U || frame[0]==0xa0U)return fail(m,WIFI_ERROR_REJECTED);
        if(m->state==WIFI_MGMT_AUTH && frame[0]==0xb0U && size>=30U &&
           le16(frame+24)==0U && le16(frame+26)==2U) {
            m->peer_status=le16(frame+28);
            if(m->peer_status)return fail(m,WIFI_ERROR_REJECTED);
            if(send_assoc(m,now)<0)return m->error;
        } else if(m->state==WIFI_MGMT_ASSOC && frame[0]==0x10U && size>=30U) {
            m->peer_status=le16(frame+26);m->aid=le16(frame+28)&0x3fffU;
            if(m->peer_status && m->ht_requested) {
                m->ht_requested=0;m->ht_fallback=1;
                return send_assoc(m,now);
            }
            if(m->peer_status || !m->aid || m->aid>2007U)return fail(m,WIFI_ERROR_REJECTED);
            struct WifiScanEntry peer;zero(&peer,sizeof(peer));
            if(capabilities(&peer,frame+30,size-30))return fail(m,WIFI_ERROR_REJECTED);
            m->ht_enabled=m->ht_requested && peer.ht_present && peer.wmm &&
                (peer.ht_mcs&m->selected.ht_mcs);
            if(m->ht_enabled) {
                m->selected.ht_mcs&=peer.ht_mcs;m->selected.ht_cap&=peer.ht_cap;
                m->selected.qos_aifs=peer.qos_aifs;m->selected.qos_cwmin=peer.qos_cwmin;
                m->selected.qos_cwmax=peer.qos_cwmax;
            }
            m->state=WIFI_MGMT_ASSOCIATED;return 1;
        }
    }
    if((int)(now-m->deadline)>=0) {
        if(m->state==WIFI_MGMT_SCAN)return next_channel(m,now);
        if(m->state==WIFI_MGMT_ASSOC && m->ht_requested) {
            m->ht_requested=0;m->ht_fallback=1;return send_assoc(m,now);
        }
        return fail(m,WIFI_ERROR_TIMEOUT);
    }
    return 0;
}
void wifi_management_cancel(struct WifiManagement* m){if(m)zero(m,sizeof(*m));}
static const struct WifiManagementApi api={3U,sizeof(struct WifiManagement),
    wifi_scan_begin,wifi_connect_begin,wifi_management_poll,wifi_management_cancel};
const struct WifiManagementApi* wifi_management_api(void){return &api;}
