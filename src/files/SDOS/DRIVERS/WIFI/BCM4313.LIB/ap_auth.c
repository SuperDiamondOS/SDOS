/* SPDX-License-Identifier: ISC */
#include "ap_auth.h"
#include "wpa2.h"

const u8 wifi_ap_rsn[22]={48,20,1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,2,0,0};
static void cp(void* dst,const void* src,usize n) {
    u8* d=dst;const u8* s=src;while(n--)*d++=*s++;
}
static u16 be16(const u8* p){return (u16)(((u16)p[0]<<8)|p[1]);}
static u64 be64(const u8* p){u64 v=0;for(u32 i=0;i<8;i++)v=(v<<8)|p[i];return v;}
static void put16(u8* p,u16 v){p[0]=(u8)(v>>8);p[1]=(u8)v;}
static void put64(u8* p,u64 v){for(u32 i=0;i<8;i++)p[7-i]=(u8)(v>>(8*i));}
static int zero(const u8* p,usize n){u8 v=0;while(n--)v|=*p++;return !v;}
static int mac_valid(const u8* p){return p && !(p[0]&1) && !zero(p,6);}
static int valid(const struct WifiApCredentials* a){return a && a->initialized==1;}
static int registered(const struct WifiApCredentials* a,const struct WifiApClient* c) {
    if(!valid(a)||!c||c->owner!=a)return 0;
    for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++)if(a->clients[i]==c)return 1;
    return 0;
}
static int ignored(struct WifiApClient* c,u32 reason){c->last_reject=reason;return 0;}
static int fail(struct WifiApCredentials* a,struct WifiApClient* c,int error) {
    if(a->otp_owner==c)a->otp_owner=0;
    wifi_wipe(c->ptk,sizeof(c->ptk));wifi_wipe(c->gtk,sizeof(c->gtk));
    wifi_wipe(c->anonce,sizeof(c->anonce));wifi_wipe(c->snonce,sizeof(c->snonce));
    wifi_wipe(c->packet,sizeof(c->packet));c->packet_len=0;
    c->state=WIFI_AP_AUTH_FAILED;c->error=error;return error;
}
static void invalidate(struct WifiApCredentials* a) {
    for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++)
        if(a->clients[i])fail(a,a->clients[i],WIFI_HOTSPOT_PERMISSION);
}
static void drop_otp(struct WifiApCredentials* a) {
    if(a->otp_owner)fail(a,a->otp_owner,WIFI_HOTSPOT_PERMISSION);
    wifi_wipe(a->otp_pmk,sizeof(a->otp_pmk));a->otp_active=0;
    a->otp_start=a->otp_duration_ms=0;
}
static void expire(struct WifiApCredentials* a,u32 now) {
    if(a->otp_active && (u32)(now-a->otp_start)>=a->otp_duration_ms)drop_otp(a);
    /* Release an abandoned claim even when only other stations/status poll. */
    if(a->otp_owner && (u32)(now-a->otp_owner->phase_start)>=WIFI_AP_AUTH_PHASE_MS)
        fail(a,a->otp_owner,WIFI_HOTSPOT_PERMISSION);
}
static int password_pmk(const char* password,const u8* ssid,usize sn,u8 out[32]) {
    if(!password || !*password)return 0;
    usize n=0;while(n<65 && password[n])n++;
    if(n<8 || n>64)return WIFI_HOTSPOT_INVALID;
    for(usize i=0;i<n;i++)if((u8)password[i]<32 || (u8)password[i]>126)return WIFI_HOTSPOT_INVALID;
    return wifi_pmk(password,ssid,sn,out)?WIFI_HOTSPOT_INVALID:1;
}
int wifi_ap_credentials_init(struct WifiApCredentials* a,const u8* ssid,usize sn,
                             const u8 aa[6],u32 mode,const char* password) {
    if(!a)return WIFI_HOTSPOT_INVALID;
    wifi_wipe(a,sizeof(*a));
    if(!ssid || !sn || sn>32 || !mac_valid(aa) || mode>WIFI_HOTSPOT_OTP_ONLY)
        return WIFI_HOTSPOT_INVALID;
    int result=password_pmk(password,ssid,sn,a->pmk);
    if(result<0 || (!result && mode==WIFI_HOTSPOT_PASSWORD)) {
        wifi_wipe(a,sizeof(*a));return result<0?result:WIFI_HOTSPOT_NO_PASSWORD;
    }
    cp(a->ssid,ssid,sn);a->ssid_len=sn;cp(a->aa,aa,6);
    a->password_valid=(u32)result;a->mode=mode;a->initialized=1;return 0;
}
void wifi_ap_client_reset(struct WifiApCredentials* a,struct WifiApClient* c) {
    if(!c || (c->owner && c->owner!=a))return;
    if(valid(a)) {
        if(a->otp_owner==c)a->otp_owner=0;
        for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++)if(a->clients[i]==c)a->clients[i]=0;
    }
    wifi_wipe(c,sizeof(*c));
}
void wifi_ap_credentials_clear(struct WifiApCredentials* a) {
    if(!a)return;
    if(valid(a))for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++)
        if(a->clients[i])wifi_ap_client_reset(a,a->clients[i]);
    wifi_wipe(a,sizeof(*a));
}
int wifi_ap_set_mode(struct WifiApCredentials* a,u32 mode) {
    if(!valid(a) || mode>WIFI_HOTSPOT_OTP_ONLY)return WIFI_HOTSPOT_INVALID;
    if(mode==WIFI_HOTSPOT_PASSWORD && !a->password_valid)return WIFI_HOTSPOT_NO_PASSWORD;
    if(a->mode!=mode){invalidate(a);a->mode=mode;}return 0;
}
int wifi_ap_set_password(struct WifiApCredentials* a,const char* password) {
    if(!valid(a))return WIFI_HOTSPOT_INVALID;
    u8 pmk[32]={0};int result=password_pmk(password,a->ssid,a->ssid_len,pmk);
    if(result<0 || (!result && a->mode==WIFI_HOTSPOT_PASSWORD)) {
        wifi_wipe(pmk,sizeof(pmk));return result<0?result:WIFI_HOTSPOT_NO_PASSWORD;
    }
    invalidate(a);wifi_wipe(a->pmk,sizeof(a->pmk));cp(a->pmk,pmk,sizeof(pmk));
    a->password_valid=(u32)result;wifi_wipe(pmk,sizeof(pmk));return 0;
}
int wifi_ap_generate_otp(struct WifiApCredentials* a,u32 seconds,u32 now,char password[33]) {
    if(!password)return WIFI_HOTSPOT_INVALID;
    wifi_wipe(password,33);
    if(!valid(a) || seconds>WIFI_HOTSPOT_MAX_OTP_SECONDS)return WIFI_HOTSPOT_INVALID;
    if(!seconds)seconds=WIFI_HOTSPOT_DEFAULT_OTP_SECONDS;
    u8 random[16]={0},pmk[32]={0};char text[33]={0};int result=0;
    if(wifi_random(random,sizeof(random)))result=WIFI_HOTSPOT_NO_ENTROPY;
    else {
        static const char hex[]="0123456789abcdef";
        for(u32 i=0;i<16;i++){text[2*i]=hex[random[i]>>4];text[2*i+1]=hex[random[i]&15];}
        if(wifi_pmk(text,a->ssid,a->ssid_len,pmk))result=WIFI_HOTSPOT_INVALID;
    }
    if(!result) {
        drop_otp(a);cp(a->otp_pmk,pmk,32);a->otp_active=1;
        a->otp_start=now;a->otp_duration_ms=seconds*1000;cp(password,text,33);
    }
    wifi_wipe(random,sizeof(random));wifi_wipe(pmk,sizeof(pmk));wifi_wipe(text,sizeof(text));return result;
}
void wifi_ap_otp_status(struct WifiApCredentials* a,u32 now,u32* available,u32* left) {
    if(available)*available=0;
    if(left)*left=0;
    if(!valid(a))return;
    expire(a,now);
    if(a->otp_active) {
        if(available)*available=!a->otp_owner;
        if(left)*left=(a->otp_duration_ms-(u32)(now-a->otp_start)+999)/1000;
    }
}
int wifi_ap_client_authorized(const struct WifiApClient* c){return c && c->state==WIFI_AP_AUTH_DONE;}
int wifi_ap_client_used_otp(const struct WifiApClient* c){return wifi_ap_client_authorized(c) && c->used_otp;}
static int output_ok(u8* out,usize capacity,usize* written) {
    if(!written)return 0;
    *written=0;return out && capacity>=WIFI_AP_AUTH_OUTPUT;
}
static int emit(struct WifiApClient* c,u32 now,u8* out,usize* written) {
    cp(out,c->packet,c->packet_len);*written=c->packet_len;c->last_send=now;c->sends++;
    return WIFI_AP_AUTH_TX;
}
static void packet(struct WifiApClient* c,u16 flags,usize extra) {
    u8* p=c->packet;wifi_wipe(p,sizeof(c->packet));c->packet_len=99+extra;
    p[0]=2;p[1]=3;put16(p+2,(u16)(95+extra));p[4]=2;put16(p+5,flags);
    put16(p+7,16);put64(p+9,c->replay);cp(p+17,c->anonce,32);put16(p+97,(u16)extra);
}
int wifi_ap_client_begin(struct WifiApCredentials* a,struct WifiApClient* c,const u8 mac[6],
                         const u8* rsn,usize rn,u32 now,u8* out,usize cap,usize* written) {
    if(!output_ok(out,cap,written) || !valid(a) || !c || !mac_valid(mac) ||
       wifi_constant_equal(mac,a->aa,6))return WIFI_HOTSPOT_INVALID;
    if(c->owner || c->state!=WIFI_AP_AUTH_IDLE)return WIFI_HOTSPOT_BUSY;
    expire(a,now);
    if(a->mode!=WIFI_HOTSPOT_OPEN && (!rsn || rn>WIFI_AP_AUTH_RSN_MAX ||
       !wifi_rsn_supported(rsn,rn)))return WIFI_HOTSPOT_UNSUPPORTED;
    if(a->mode==WIFI_HOTSPOT_OTP_ONLY && !a->otp_active)return WIFI_HOTSPOT_NO_PASSWORD;
    u32 slot=WIFI_HOTSPOT_MAX_CLIENTS;
    for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++) {
        if(!a->clients[i])slot=i;
        else if(wifi_constant_equal(a->clients[i]->mac,mac,6))return WIFI_HOTSPOT_BUSY;
    }
    if(slot==WIFI_HOTSPOT_MAX_CLIENTS)return WIFI_HOTSPOT_BUSY;
    if(a->mode!=WIFI_HOTSPOT_OPEN && a->replay>~(u64)0-2)return WIFI_HOTSPOT_BUSY;
    wifi_wipe(c,sizeof(*c));c->owner=a;cp(c->mac,mac,6);a->clients[slot]=c;
    if(a->mode==WIFI_HOTSPOT_OPEN){c->state=WIFI_AP_AUTH_DONE;return WIFI_AP_AUTH_AUTHORIZED;}
    cp(c->assoc_rsn,rsn,rn);c->assoc_rsn_len=rn;
    if(wifi_random(c->anonce,sizeof(c->anonce)) || wifi_random(c->gtk,sizeof(c->gtk)))
        return fail(a,c,WIFI_HOTSPOT_NO_ENTROPY);
    a->replay+=2;c->replay=a->replay-1;c->state=WIFI_AP_AUTH_M1;c->phase_start=now;
    packet(c,0x008a,0);return emit(c,now,out,written);
}
static int live(struct WifiApCredentials* a,struct WifiApClient* c,u32 now) {
    expire(a,now);
    if(c->state==WIFI_AP_AUTH_FAILED)return c->error;
    if((c->state==WIFI_AP_AUTH_M1 || c->state==WIFI_AP_AUTH_M3) &&
       (u32)(now-c->phase_start)>=WIFI_AP_AUTH_PHASE_MS)return fail(a,c,WIFI_HOTSPOT_PERMISSION);
    return 0;
}
int wifi_ap_client_poll(struct WifiApCredentials* a,struct WifiApClient* c,u32 now,
                        u8* out,usize cap,usize* written) {
    if(!output_ok(out,cap,written) || !registered(a,c))return WIFI_HOTSPOT_INVALID;
    int result=live(a,c,now);if(result)return result;
    if((c->state==WIFI_AP_AUTH_M1 || c->state==WIFI_AP_AUTH_M3) &&
       c->sends<WIFI_AP_AUTH_MAX_SENDS && (u32)(now-c->last_send)>=WIFI_AP_AUTH_RETRY_MS)
        return emit(c,now,out,written);
    return 0;
}
static int mic_ok(const u8 ptk[48],const u8* in,usize n) {
    u8 data[99+WIFI_AP_AUTH_RSN_MAX],mic[20];cp(data,in,n);wifi_wipe(data+81,16);
    wifi_hmac_sha1(ptk,16,data,n,mic);int ok=wifi_constant_equal(mic,in+81,16);
    wifi_wipe(data,sizeof(data));wifi_wipe(mic,sizeof(mic));return ok;
}
static int match(const u8 pmk[32],const struct WifiApCredentials* a,
                  struct WifiApClient* c,const u8* in,usize n,u8 ptk[48]) {
    wifi_ptk(pmk,a->aa,c->mac,c->anonce,in+17,ptk);return mic_ok(ptk,in,n);
}
static int message3(struct WifiApClient* c) {
    u8 data[48]={0},mic[20];usize wrapped=0;
    cp(data,wifi_ap_rsn,sizeof(wifi_ap_rsn));
    data[22]=221;data[23]=22;data[25]=15;data[26]=172;data[27]=1;data[28]=1;
    cp(data+30,c->gtk,16);data[46]=221;
    c->replay++;packet(c,0x13ca,56);
    int result=wifi_key_wrap(c->ptk+16,data,sizeof(data),c->packet+99,&wrapped);
    if(!result && wrapped==56) {
        wifi_hmac_sha1(c->ptk,16,c->packet,c->packet_len,mic);cp(c->packet+81,mic,16);
    } else result=-1;
    wifi_wipe(data,sizeof(data));wifi_wipe(mic,sizeof(mic));return result;
}
int wifi_ap_client_input(struct WifiApCredentials* a,struct WifiApClient* c,
                         const u8* in,usize n,u32 now,u8* out,usize cap,usize* written) {
    if(!output_ok(out,cap,written) || !registered(a,c) || (!in && n))return WIFI_HOTSPOT_INVALID;
    int result=live(a,c,now);if(result)return result;
    c->last_reject=WIFI_EAPOL_OK;
    if(c->state==WIFI_AP_AUTH_DONE)return ignored(c,WIFI_EAPOL_STATE);
    if(n<4)return ignored(c,WIFI_EAPOL_LENGTH);
    usize bytes=(usize)be16(in+2)+4;
    if(bytes<99 || bytes>99+WIFI_AP_AUTH_RSN_MAX || bytes>n)return ignored(c,WIFI_EAPOL_LENGTH);
    n=bytes;
    if(in[0]<1 || in[0]>3)return ignored(c,WIFI_EAPOL_VERSION);
    if(in[1]!=3)return ignored(c,WIFI_EAPOL_TYPE);
    if(in[4]!=2)return ignored(c,WIFI_EAPOL_DESCRIPTOR);
    if(be16(in+97)!=n-99)return ignored(c,WIFI_EAPOL_KEY_DATA);
    u16 flags=be16(in+5);
    if(flags!=(c->state==WIFI_AP_AUTH_M1?0x010a:0x030a))return ignored(c,WIFI_EAPOL_FLAGS);
    if(be16(in+7)!=0 && be16(in+7)!=16)return ignored(c,WIFI_EAPOL_KEY_LENGTH);
    if(be64(in+9)!=c->replay)return ignored(c,WIFI_EAPOL_REPLAY);
    if(!zero(in+49,32))return ignored(c,WIFI_EAPOL_KEY_DATA);
    if(c->state==WIFI_AP_AUTH_M1) {
        if(n!=99+c->assoc_rsn_len || !wifi_constant_equal(in+99,c->assoc_rsn,c->assoc_rsn_len))
            return ignored(c,WIFI_EAPOL_RSN);
        if(zero(in+17,32) || wifi_constant_equal(in+17,c->anonce,32))return ignored(c,WIFI_EAPOL_NONCE);
        u8 normal[48]={0},otp[48]={0};int normal_ok=0,otp_ok=0;
        if(a->mode==WIFI_HOTSPOT_PASSWORD && a->password_valid)
            normal_ok=match(a->pmk,a,c,in,n,normal);
        if(a->mode!=WIFI_HOTSPOT_OPEN && a->otp_active)
            otp_ok=match(a->otp_pmk,a,c,in,n,otp);
        /* Prefer the ordinary credential if both happen to identify it. */
        if(normal_ok)cp(c->ptk,normal,48);
        else if(otp_ok && !a->otp_owner){cp(c->ptk,otp,48);c->used_otp=1;a->otp_owner=c;}
        wifi_wipe(normal,sizeof(normal));wifi_wipe(otp,sizeof(otp));
        if(!normal_ok && (!otp_ok || a->otp_owner!=c))return ignored(c,WIFI_EAPOL_MIC);
        cp(c->snonce,in+17,32);
        if(message3(c))return fail(a,c,WIFI_HOTSPOT_PERMISSION);
        c->state=WIFI_AP_AUTH_M3;c->phase_start=now;c->sends=0;return emit(c,now,out,written);
    }
    if(c->state!=WIFI_AP_AUTH_M3)return ignored(c,WIFI_EAPOL_STATE);
    if(n!=99)return ignored(c,WIFI_EAPOL_KEY_DATA);
    if(!zero(in+17,32))return ignored(c,WIFI_EAPOL_NONCE);
    if(!mic_ok(c->ptk,in,n))return ignored(c,WIFI_EAPOL_MIC);
    if(c->used_otp) {
        if(!a->otp_active || a->otp_owner!=c)return fail(a,c,WIFI_HOTSPOT_PERMISSION);
        a->otp_owner=0;drop_otp(a);
    }
    c->state=WIFI_AP_AUTH_DONE;wifi_wipe(c->packet,sizeof(c->packet));c->packet_len=0;
    wifi_wipe(c->anonce,sizeof(c->anonce));wifi_wipe(c->snonce,sizeof(c->snonce));
    return WIFI_AP_AUTH_AUTHORIZED;
}
