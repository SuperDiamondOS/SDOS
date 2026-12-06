/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ap_frames.h"
static u16 le16(const u8* p){return (u16)(p[0]|((u16)p[1]<<8));}
static void put16(u8* p,u16 v){p[0]=(u8)v;p[1]=(u8)(v>>8);}
static int same(const u8* a,const u8* b,usize n){while(n--)if(*a++!=*b++)return 0;return 1;}
static void copy(void* dst,const void* src,usize n){u8* d=dst;const u8* s=src;while(n--)*d++=*s++;}
static void zero(void* dst,usize n){u8* d=dst;while(n--)*d++=0;}
static usize length(const char* s){usize n=0;while(n<33&&s[n])n++;return n;}
static const u8 rates[]={1,8,0x82,0x84,11,22,12,24,48,108,50,4,18,36,72,96};
static const u8 rsn[]={48,20,1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,2,0,0};

static int features_valid(u32 features){
    return !(features&~3U) && (!(features&WIFI_AP_CAP_RX_SGI20) || (features&WIFI_AP_CAP_HT20));
}
usize wifi_ap_capability_ies(u8* out,usize cap,u8 channel,u32 features,const struct WifiApPeerCaps* peer){
    if(!out || !channel || channel>11 || !features_valid(features))return 0;
    u8 data[96];usize n=sizeof(rates);copy(data,rates,n);
    int wmm=(features&WIFI_AP_CAP_HT20) && (!peer || peer->wmm);
    int ht=wmm && (!peer || peer->ht20);
    if(ht){
        data[n++]=45;data[n++]=26;zero(data+n,26);
        /* Same one-stream HT20 RX contract as management.c's STA path. */
        put16(data+n,(u16)(0x000c|((features&WIFI_AP_CAP_RX_SGI20)?0x20:0)));
        data[n+2]=0x1c;data[n+3]=0xff;
        put16(data+n+13,(features&WIFI_AP_CAP_RX_SGI20)?72:65);data[n+15]=1;n+=26;
        data[n++]=61;data[n++]=22;zero(data+n,22);
        data[n]=channel;data[n+2]=3;data[n+6]=1;n+=22;
        /* No secondary channel/RIFS; mixed-mode protection, basic MCS0. */
    }
    if(wmm){
        static const u8 parameters[]={221,24,0,0x50,0xf2,2,1,1,0,0,
            7,0xa5,0,0,0x27,0xa5,0,0,0x47,0xa5,0,0,0x67,0xa5,0,0};
        copy(data+n,parameters,sizeof(parameters));n+=sizeof(parameters);
    }
    if(cap<n)return 0;
    copy(out,data,n);return n;
}
usize wifi_ap_beacon_ex(u8* out,usize cap,const struct WifiHotspotConfig* c,const u8 mac[6],
                        u16 seq,const u8* pending,usize pending_bytes,u32 features,
                        u32 tsf_low,u32 tsf_high,int probe,const u8* dest){
    if(!out||!c||!mac||pending_bytes>WIFI_AP_TIM_BYTES||(!pending&&pending_bytes)||
       (c->flags&~WIFI_HOTSPOT_KNOWN_FLAGS)||c->mode>WIFI_HOTSPOT_OTP_ONLY||
       !c->channel||c->channel>11||!features_valid(features))return 0;
    usize ssid=length(c->ssid);if(!ssid||ssid>32)return 0;
    if(!probe&&(c->flags&WIFI_HOTSPOT_HIDDEN_SSID))ssid=0;
    u8 f[256];zero(f,sizeof(f));
    f[0]=probe?0x50:0x80;
    for(int i=0;i<6;i++){f[4+i]=probe&&dest?dest[i]:255;f[10+i]=f[16+i]=mac[i];}
    put16(f+22,(u16)(seq<<4));
    for(int i=0;i<4;i++){f[24+i]=(u8)(tsf_low>>(8*i));f[28+i]=(u8)(tsf_high>>(8*i));}
    put16(f+32,100);put16(f+34,(u16)(1|(c->mode==WIFI_HOTSPOT_OPEN?0:16)));
    usize n=36;f[n++]=0;f[n++]=(u8)ssid;
    for(usize i=0;i<ssid;i++)f[n++]=(u8)c->ssid[i];
    copy(f+n,rates,sizeof(rates));n+=sizeof(rates);
    f[n++]=3;f[n++]=1;f[n++]=(u8)c->channel;
    if(!probe){
        usize bytes=pending_bytes?pending_bytes:1;
        f[n++]=5;f[n++]=(u8)(3+bytes);f[n++]=0;f[n++]=1;f[n++]=0;
        for(usize i=0;i<bytes;i++)f[n++]=pending_bytes?pending[i]:0;
        f[n-bytes]&=0xfe;if(bytes==WIFI_AP_TIM_BYTES)f[n-1]&=1;
    }
    f[n++]=42;f[n++]=1;f[n++]=(features&WIFI_AP_CAP_HT20)?3:0;
    if(c->mode!=WIFI_HOTSPOT_OPEN)for(usize i=0;i<sizeof(rsn);i++)f[n++]=rsn[i];
    u8 extensions[96];usize extra=wifi_ap_capability_ies(extensions,sizeof(extensions),(u8)c->channel,features,0);
    if(!extra)return 0;
    extra-=sizeof(rates);if(cap<n+extra)return 0;
    copy(f+n,extensions+sizeof(rates),extra);n+=extra;copy(out,f,n);return n;
}
usize wifi_ap_beacon(u8* f,usize cap,const struct WifiHotspotConfig* c,const u8 mac[6],
                     u16 seq,u16 pending,u32 tsf_low,u32 tsf_high,int probe,const u8* dest){
    u8 bits[2]={(u8)pending,(u8)(pending>>8)};
    if(cap<192)return 0;
    return wifi_ap_beacon_ex(f,cap,c,mac,seq,bits,sizeof(bits),0,tsf_low,tsf_high,probe,dest);
}

int wifi_ap_probe_matches_ex(const u8* ies,usize n,const char* ssid,u32 flags){
    if(!ies||!ssid||(flags&~WIFI_HOTSPOT_KNOWN_FLAGS))return 0;
    usize ssid_len=length(ssid);if(!ssid_len||ssid_len>32)return 0;
    int found=0;
    for(usize at=0;at<n;){
        if(n-at<2||ies[at+1]>n-at-2)return 0;
        u8 tag=ies[at],size=ies[at+1];at+=2;
        if(!tag){
            if(found++||(!size&&(flags&WIFI_HOTSPOT_HIDDEN_SSID)))return 0;
            if(size&&(size!=ssid_len||!same(ies+at,(const u8*)ssid,size)))return 0;
        }
        at+=size;
    }
    return found;
}
int wifi_ap_probe_matches(const u8* ies,usize n,const char* ssid){
    return wifi_ap_probe_matches_ex(ies,n,ssid,0);
}

static int valid_rsn(const u8* p,usize n){
    static const u8 ccmp[]={0,15,172,4},psk[]={0,15,172,2};
    if(n<18||le16(p)!=1||!same(p+2,ccmp,4))return 0;
    usize at=8;u16 count=le16(p+6);int cipher=0,akm=0;
    if(!count||count>(n-at)/4)return 0;
    for(u16 i=0;i<count;i++,at+=4)if(same(p+at,ccmp,4))cipher=1;
    if(n-at<2)return 0;
    count=le16(p+at);at+=2;if(!count||count>(n-at)/4)return 0;
    for(u16 i=0;i<count;i++,at+=4)if(same(p+at,psk,4))akm=1;
    if(at<n){if(n-at<2||(le16(p+at)&0x40))return 0;at+=2;} /* PMF required is unsupported. */
    if(at<n){if(n-at<2)return 0;count=le16(p+at);at+=2;
        if(count>(n-at)/16)return 0;
        at+=(usize)count*16;}
    if(at<n){if(n-at!=4)return 0;at+=4;}
    return cipher&&akm&&at==n;
}
static void peer_rate(struct WifiApPeerCaps* peer,u8 code){
    static const u8 supported[]={2,4,11,12,18,22,24,36,48,72,96,108};
    code&=127;
    for(usize i=0;i<peer->rate_count;i++)if(peer->rates[i]==code)return;
    for(usize i=0;i<sizeof(supported);i++)if(code==supported[i]){
        if(peer->rate_count<sizeof(peer->rates))peer->rates[peer->rate_count++]=code;
        return;
    }
}
int wifi_ap_association_caps(const u8* ies,usize n,const char* ssid,int secure,u32 features,
                              struct WifiApPeerCaps* out){
    if(!out)return 40;
    zero(out,sizeof(*out));
    if(!ies||!ssid||!length(ssid)||length(ssid)>32||!features_valid(features))return 40;
    struct WifiApPeerCaps peer;zero(&peer,sizeof(peer));
    int name=0,security=0,one=0,two=0,ht=0,wmm=0,supported=0,extended=0;
    for(usize at=0;at<n;){
        if(n-at<2||ies[at+1]>n-at-2)return 40;
        u8 tag=ies[at],size=ies[at+1];at+=2;
        if(tag==0){if(name++||size!=length(ssid)||!same(ies+at,(const u8*)ssid,size))return 1;}
        if(tag==1||tag==50){
            if(!size || (tag==1 && (size>8 || supported++)) || (tag==50 && extended++))return 40;
            for(u8 i=0;i<size;i++){
                u8 rate=ies[at+i]&127;if(rate==2)one=1;if(rate==4)two=1;
                peer_rate(&peer,rate);
            }
        }
        if(tag==48){if(security++||!secure||!valid_rsn(ies+at,size))return 43;}
        if(tag==45){
            if(size!=26 || ht++)return 40;
            peer.ht_cap=le16(ies+at);peer.ht_mcs=ies[at+3];
        }
        if(tag==221 && size>=4 && !ies[at] && ies[at+1]==0x50 && ies[at+2]==0xf2 && ies[at+3]==2){
            const u8* p=ies+at;
            if(size<7 || wmm++ || p[5]!=1 || (p[4]!=0 && p[4]!=1) ||
               (p[4]==0 && size!=7) || (p[4]==1 && size!=24))return 40;
            if(p[4]==1){
                u32 seen=0;
                for(u32 i=0;i<4;i++){
                    const u8* ac=p+8+i*4;u32 bit=1U<<((ac[0]>>5)&3);
                    if((seen&bit) || !(ac[0]&15) || (ac[1]&15)>(ac[1]>>4))return 40;
                    seen|=bit;
                }
            }
        }
        at+=size;
    }
    if(!name)return 1;
    if(!supported||!one||!two)return 18;
    if(secure&&!security)return 43;
    peer.wmm=(u8)(wmm && (features&WIFI_AP_CAP_HT20));
    peer.ht20=(u8)(ht && peer.wmm && (peer.ht_mcs&1));
    if(!peer.ht20)peer.ht_mcs=0;
    peer.sgi20=(u8)(peer.ht20 && (features&WIFI_AP_CAP_RX_SGI20) && (peer.ht_cap&0x20));
    *out=peer;return 0;
}
int wifi_ap_association(const u8* ies,usize n,const char* ssid,int secure,u8 out_rsn[22]){
    struct WifiApPeerCaps peer;int status=wifi_ap_association_caps(ies,n,ssid,secure,0,&peer);
    if(status)return status;
    if(out_rsn)for(usize i=0;i<sizeof(rsn);i++)out_rsn[i]=rsn[i];
    return 0;
}

static usize data_header(const u8* f,usize n,const struct WifiApPeerCaps* peer){
    if(!f || n<24 || (f[0]!=8 && f[0]!=0x88) || (f[1]&0xc7)!=1 || (f[22]&15))return 0;
    if(f[0]==8)return 24;
    if(!peer || !peer->wmm || n<26 || (f[24]&15)>7 || (f[24]&0x60))return 0;
    return 26;
}
static int snap(const u8* p){return p[0]==0xaa && p[1]==0xaa && p[2]==3 &&
    !p[3] && !p[4] && (!p[5] || p[5]==0xf8);}
int wifi_ap_to_ethernet_peer(const u8* f,usize n,const struct WifiApPeerCaps* peer,u8* out,usize cap){
    usize h=data_header(f,n,peer);
    if(!out || !h || n<h+8 || (h==26 && (f[24]&0x80)) || !snap(f+h))return 0;
    usize bytes=n-h-8;if(bytes>1500||cap<14+bytes)return 0;
    for(int i=0;i<6;i++){out[i]=f[16+i];out[6+i]=f[10+i];}
    out[12]=f[h+6];out[13]=f[h+7];
    for(usize i=0;i<bytes;i++)out[14+i]=f[h+8+i];
    return (int)(14+bytes);
}
usize wifi_ap_from_ethernet_peer(const u8* e,usize n,const u8 mac[6],const u8 client[6],u16 seq,
                                const struct WifiApPeerCaps* peer,u8 tid,u8* f,usize cap){
    int qos=peer && peer->wmm;usize h=qos?26:24;
    if(!e||!mac||!client||!f||n<14||n>1514||cap<n+h-6||(qos&&tid>7))return 0;
    zero(f,h+8);f[0]=qos?0x88:8;f[1]=2;put16(f+22,(u16)(seq<<4));
    if(qos)f[24]=tid;
    for(int i=0;i<6;i++){f[4+i]=client[i];f[10+i]=mac[i];f[16+i]=e[6+i];}
    f[h]=f[h+1]=0xaa;f[h+2]=3;f[h+6]=e[12];f[h+7]=e[13];
    for(usize i=14;i<n;i++)f[i+h-6]=e[i];
    return n+h-6;
}
int wifi_ap_to_ethernet(const u8* f,usize n,u8* out,usize cap){return wifi_ap_to_ethernet_peer(f,n,0,out,cap);}
usize wifi_ap_from_ethernet(const u8* e,usize n,const u8 mac[6],const u8 client[6],u16 seq,u8* f,usize cap){
    return wifi_ap_from_ethernet_peer(e,n,mac,client,seq,0,0,f,cap);
}
static usize sub_length(const u8* p){return ((usize)p[12]<<8)|p[13];}
int wifi_ap_amsdu_validate(const u8* f,usize n,const struct WifiApPeerCaps* peer){
    if(!peer || !peer->ht20 || data_header(f,n,peer)!=26 || n<48 || n>26+WIFI_AP_AMSDU_MAX ||
       !(f[24]&0x80) || (f[4]&1) || (f[10]&1))return -1;
    static const u8 injected[]={0xaa,0xaa,3,0,0,0};
    for(usize at=26;;){
        if(n-at<22)return -1;
        const u8* p=f+at;usize len=sub_length(p);
        /* ToDS binds each source to the transmitting station, not each
           destination to the receiving AP. NODE policy runs after decoding. */
        if(len<8 || len>1508 || len>n-at-14 || !same(p+6,f+10,6) ||
           same(p,injected,6) || !snap(p+14))return -1;
        u16 type=(u16)(((u16)p[20]<<8)|p[21]);
        if(type<0x600 || type==0x888e)return -1;
        at+=14+len;if(at==n)return 0;
        usize padding=(4-((14+len)&3))&3;
        if(padding>=n-at)return -1;
        at+=padding;
    }
}
int wifi_ap_amsdu_next(const u8* f,usize n,const struct WifiApPeerCaps* peer,usize* offset,u8* out,usize cap){
    if(!offset || !out || wifi_ap_amsdu_validate(f,n,peer))return -1;
    usize at=*offset?*offset:26;if(at==n)return 0;
    usize check=26;
    while(check<at && check<n){usize bytes=14+sub_length(f+check);check+=bytes;if(check<n)check+=(4-(bytes&3))&3;}
    if(check!=at || at>n)return -1;
    const u8* p=f+at;usize len=sub_length(p);if(cap<len+6)return -1;
    copy(out,p,12);out[12]=p[20];out[13]=p[21];copy(out+14,p+22,len-8);
    at+=14+len;if(at<n)at+=(4-((14+len)&3))&3;
    *offset=at;return (int)(len+6);
}
