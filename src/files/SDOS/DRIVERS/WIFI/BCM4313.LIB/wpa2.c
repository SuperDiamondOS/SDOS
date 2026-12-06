/* SPDX-License-Identifier: ISC */
#include "wpa2.h"
static void cp(void* d,const void* s,usize n){u8* a=d;const u8* b=s;while(n--)*a++=*b++;}
static u16 le16(const u8* p){return p[0]|((u16)p[1]<<8);}
static u16 be16(const u8* p){return ((u16)p[0]<<8)|p[1];}
static u64 be64(const u8* p){u64 v=0;for(u32 i=0;i<8;i++)v=(v<<8)|p[i];return v;}
static void put16(u8* p,u16 v){p[0]=(u8)(v>>8);p[1]=(u8)v;}
static int suite(const u8* p,u8 type){return p[0]==0&&p[1]==15&&p[2]==172&&p[3]==type;}
int wifi_rsn_supported(const u8* p,usize n) {
    if(n<20 || p[0]!=48 || (usize)p[1]+2!=n || le16(p+2)!=1 || !suite(p+4,4))return 0;
    usize at=8;u32 count=le16(p+at);at+=2;int pair=0,psk=0;
    if(!count || count>(n-at)/4)return 0;
    while(count--){if(suite(p+at,4))pair=1;at+=4;}
    if(n-at<2)return 0;
    count=le16(p+at);at+=2;
    if(!count || count>(n-at)/4)return 0;
    while(count--){if(suite(p+at,2))psk=1;at+=4;}
    if(n==at)return pair&&psk;
    if(n-at<2 || (le16(p+at)&0x40))return 0;
    at+=2; /* PMF required is not supported. */
    if(n==at)return pair&&psk;
    if(n-at<2)return 0;
    count=le16(p+at);at+=2;
    if(count>(n-at)/16)return 0;
    at+=count*16;
    return pair&&psk&&(n==at || n-at==4);
}
usize wifi_rsn_request(u8* p) {
    static const u8 ie[]={48,20,1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,2,0,0};
    cp(p,ie,sizeof(ie));return sizeof(ie);
}
int wifi_wpa_init(struct WifiWpa* w,const char* password,const u8* ssid,usize sn,
                  const u8 aa[6],const u8 sa[6],const u8* rsn,usize rn,const u8 nonce[32]) {
    wifi_wipe(w,sizeof(*w));
    if(rn>sizeof(w->rsn)||!wifi_rsn_supported(rsn,rn)||wifi_pmk(password,ssid,sn,w->pmk))return -1;
    cp(w->aa,aa,6);cp(w->sa,sa,6);cp(w->rsn,rsn,rn);w->rsn_len=(u8)rn;cp(w->snonce,nonce,32);return 0;
}
static void reply(struct WifiWpa* w,const u8* in,u8* out,usize* n,u16 flags) {
    wifi_wipe(out,256);out[0]=in[0];out[1]=3;out[4]=2;put16(out+5,flags);cp(out+9,in+9,8);
    usize extra=0;if(flags==0x10a){cp(out+17,w->snonce,32);extra=wifi_rsn_request(out+99);}
    put16(out+2,(u16)(95+extra));put16(out+97,(u16)extra);*n=99+extra;
    u8 mic[20];wifi_hmac_sha1(w->ptk,16,out,*n,mic);cp(out+81,mic,16);wifi_wipe(mic,20);
}
static int mic_ok(struct WifiWpa* w,const u8* in,usize n) {
    u8 data[640],mic[20];cp(data,in,n);wifi_wipe(data+81,16);wifi_hmac_sha1(w->ptk,16,data,n,mic);
    int ok=wifi_constant_equal(mic,in+81,16);wifi_wipe(data,sizeof(data));wifi_wipe(mic,20);return ok;
}
static int ignored(struct WifiWpa* w,u32 reason) {w->last_reject=reason;return 0;}
int wifi_wpa_receive(struct WifiWpa* w,const u8* in,usize n,u8* out,usize* written) {
    *written=0;w->last_reject=WIFI_EAPOL_OK;
    if(n<4)return ignored(w,WIFI_EAPOL_LENGTH);
    /* 802.1X length, not the enclosing 802.11 frame size, defines both
       parsing and MIC coverage. APs may retain link-layer padding. */
    usize message_bytes=(usize)be16(in+2)+4;
    if(message_bytes<99 || message_bytes>611 || message_bytes>n)return ignored(w,WIFI_EAPOL_LENGTH);
    n=message_bytes;
    if(in[0]<1 || in[0]>3)return ignored(w,WIFI_EAPOL_VERSION);
    if(in[1]!=3)return ignored(w,WIFI_EAPOL_TYPE);
    if(in[4]!=2)return ignored(w,WIFI_EAPOL_DESCRIPTOR);
    usize key_bytes=be16(in+97);
    if(key_bytes>n-99)return ignored(w,WIFI_EAPOL_KEY_DATA);
    u16 flags=be16(in+5);u64 replay=be64(in+9);
    if((flags&7)!=2 || (flags&0xec00) || !(flags&0x80))return ignored(w,WIFI_EAPOL_FLAGS);
    if(flags==0x8a) {
        if(be16(in+7)!=16)return ignored(w,WIFI_EAPOL_KEY_LENGTH);
        /* Once installed, an unauthenticated M1 cannot replace live keys. */
        if(w->state==2)return ignored(w,WIFI_EAPOL_STATE);
        if(w->state && replay<w->replay)return ignored(w,WIFI_EAPOL_REPLAY);
        if(w->state && replay==w->replay && !wifi_constant_equal(w->anonce,in+17,32))return ignored(w,WIFI_EAPOL_NONCE);
        cp(w->anonce,in+17,32);w->replay=replay;
        wifi_ptk(w->pmk,w->aa,w->sa,w->anonce,w->snonce,w->ptk);w->state=1;
        reply(w,in,out,written,0x10a);return 1;
    }
    int pair=(flags&8)!=0;
    if(!w->state)return ignored(w,WIFI_EAPOL_STATE);
    if(!(flags&0x100))return ignored(w,WIFI_EAPOL_FLAGS);
    if(!mic_ok(w,in,n)){w->mic_failures++;return ignored(w,WIFI_EAPOL_MIC);}
    if(pair && w->state==2 && replay==w->m3_replay && wifi_constant_equal(in+81,w->m3_mic,16)) {
        /* KRACK protection: retransmit M4, never reinstall/reset PN counters. */
        reply(w,in,out,written,0x30a);return 1;
    }
    if(replay<w->replay || (pair&&replay==w->replay))return ignored(w,WIFI_EAPOL_REPLAY);
    if(!(flags&0x1000) || !(flags&0x200))return ignored(w,WIFI_EAPOL_FLAGS);
    if(pair && (w->state!=1 || !(flags&0x40)))return ignored(w,WIFI_EAPOL_STATE);
    if(pair && be16(in+7)!=16)return ignored(w,WIFI_EAPOL_KEY_LENGTH);
    if(pair && !wifi_constant_equal(in+17,w->anonce,32))return ignored(w,WIFI_EAPOL_NONCE);
    if(!pair && (w->state!=2 || (flags&0x40)))return ignored(w,WIFI_EAPOL_STATE);
    u8 data[512];usize dn=0;
    if(wifi_key_unwrap(w->ptk+16,in+99,key_bytes,data,&dn)){w->last_reject=WIFI_EAPOL_UNWRAP;return -2;}
    w->last_reject=WIFI_EAPOL_KEY_DATA;
    int rsn_ok=0,gtk_id=-1;u8 gtk[16];
    for(usize at=0;at+2<=dn;) {
        u8 id=data[at],len=data[at+1];
        if(id==221 && !len)break; /* AES key-wrap padding. */
        if((usize)len+2>dn-at){wifi_wipe(data,sizeof(data));return -2;}
        if(id==48) {
            if(rsn_ok || len+2!=w->rsn_len || !wifi_constant_equal(data+at,w->rsn,len+2)){w->last_reject=WIFI_EAPOL_RSN;wifi_wipe(data,sizeof(data));return -3;}
            rsn_ok=1;
        }
        if(id==221 && len>=4 && suite(data+at+2,1)) {
            if(len!=22 || gtk_id>=0 || (data[at+6]&0xf8) || data[at+7]){wifi_wipe(data,sizeof(data));return -2;}
            gtk_id=data[at+6]&3;cp(gtk,data+at+8,16);
        }
        at+=len+2;
    }
    if((pair&&!rsn_ok)||(!pair&&gtk_id<0)){w->last_reject=WIFI_EAPOL_RSN;wifi_wipe(data,sizeof(data));return -3;}
    if(!pair && replay==w->replay &&
       (!w->gtk_valid[gtk_id] || !wifi_constant_equal(w->gtk[gtk_id],gtk,16))) {
        wifi_wipe(data,sizeof(data));wifi_wipe(gtk,16);return ignored(w,WIFI_EAPOL_REPLAY);
    }
    if(gtk_id>=0) {
        if(!w->gtk_valid[gtk_id] || !wifi_constant_equal(w->gtk[gtk_id],gtk,16)) {
            cp(w->gtk[gtk_id],gtk,16);w->gtk_valid[gtk_id]=1;
            u64 rsc=0;for(u32 i=0;i<6;i++)rsc|=(u64)in[65+i]<<(8*i);
            for(u32 i=0;i<17;i++)w->group_pn[gtk_id][i]=rsc;
        }
    }
    w->replay=replay;
    if(pair){w->m3_replay=replay;cp(w->m3_mic,in+81,16);w->state=2;wifi_wipe(w->pmk,32);}
    reply(w,in,out,written,pair?0x30a:0x302);wifi_wipe(data,sizeof(data));wifi_wipe(gtk,16);w->last_reject=WIFI_EAPOL_OK;return 1;
}
