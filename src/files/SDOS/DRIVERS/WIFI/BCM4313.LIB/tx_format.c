/* SPDX-License-Identifier: GPL-2.0-or-later
 * D11 rev24 legacy TX header, based on brcmsmac d11.h/main.c.
 */
#include "tx_format.h"
static void put16(u8* p,u16 v){p[0]=(u8)v;p[1]=(u8)(v>>8);}
/* Legacy rates in 500 kbit/s units, or 0x80 | MCS for single-stream HT20.
   Keep these ordered by bitrate so failed probes fall back, never upward. */
static const u8 rate_codes[]={2,4,11,12,0x80,18,22,24,0x81,36,0x82,48,0x83,72,0x84,96,0x85,108,0x86,0x87};
static const u8 ofdm_rates[]={12,18,24,36,48,72,96,108};
static const u8 ofdm_signal[]={11,15,10,14,9,13,8,12};
static const u8 ofdm_phy[]={0,2,8,10,16,18,25,26};
static const u8 ht_phy[]={0,8,10,16,18,25,26,28};
static const u16 ht_ndbps[]={26,52,78,104,156,208,234,260};
#define RATE_COUNT (sizeof(rate_codes)/sizeof(rate_codes[0]))
static int rate_index(u8 rate) {
    for(usize i=0;i<RATE_COUNT;i++)if(rate_codes[i]==rate)return (int)i;
    return -1;
}
u32 wifi_rate_kbps(u8 rate) {
    if(rate&0x80)return rate<=0x87?(u32)ht_ndbps[rate&7]*250U:0;
    return rate_index(rate)<0?0:rate*500U;
}
u32 wifi_tx_max_kbps(const struct WifiTxRates* rates) {
    for(int i=(int)RATE_COUNT-1;i>=0;i--)if(rates->supported&(1U<<i))return wifi_rate_kbps(rate_codes[i]);
    return 0;
}
void wifi_tx_rates_init(struct WifiTxRates* rates,const u8* advertised,usize n) {
    *rates=(struct WifiTxRates){1,0,0,16};
    for(usize i=0;i<n;i++) {
        int index=rate_index(advertised[i]&127);
        if(index>=0)rates->supported|=1U<<index;
    }
}
void wifi_tx_rates_ht(struct WifiTxRates* rates,u8 mcs) {
    for(u8 i=0;i<8;i++)if(mcs&(1U<<i))rates->supported|=1U<<rate_index(0x80U|i);
}
u8 wifi_tx_rate(const struct WifiTxRates* rates){return rate_codes[rates->current];}
void wifi_tx_feedback(struct WifiTxRates* rates,u8 sent,u16 status,u16 phy_error) {
    /* DMA consumption is not delivery. Only final hardware TX status for
       a matching data frame can change the rate, never an intermediate one. */
    if(!(status&1) || (status&0x60) || sent!=wifi_tx_rate(rates))return;
    if(phy_error || !(status&2) || (status&0x1c) || (status>>12)>2) {
        for(int i=(int)rates->current-1;i>=0;i--)if(rates->supported&(1U<<i)) {
            rates->current=(u8)i;break;
        }
        rates->good=0;rates->threshold=128;return;
    }
    /* The first two attempts use the primary rate. A second-attempt ACK is
       still evidence for that rate, not firmware fallback. Requiring an
       unbroken run of first-attempt ACKs can pin a contended link at 1 Mbps. */
    if(!(status>>12))return;
    if(++rates->good<rates->threshold)return;
    rates->good=0;
    for(u8 i=rates->current+1;i<RATE_COUNT;i++)if(rates->supported&(1U<<i)) {
        rates->current=i;break;
    }
}
static void cck_plcp(u8* plcp,u8 rate,u16 bytes) {
    /* brcms_c_cck_plcp_set: round length up in microseconds; at 11 Mbps
       the length-extension bit disambiguates the final symbol. */
    u32 bits=(u32)bytes*16U, usec=(bits+rate-1U)/rate;
    plcp[0]=rate*5U;plcp[1]=4;
    if(rate==22 && usec*11U-(u32)bytes*8U>=8U)plcp[1]|=0x80;
    put16(plcp+2,(u16)usec);plcp[4]=plcp[5]=0;
}
void wifi_ap_tx_rates_init(struct WifiApTxRates* r,const u8* rates,usize n,u8 mcs) {
    *r=(struct WifiApTxRates){0};
    wifi_tx_rates_init(&r->base,rates,n);wifi_tx_rates_ht(&r->base,mcs);
    r->proven=1; /* Basic 1 Mbps remains the bootstrap/control fallback. */
}
u8 wifi_ap_tx_rate(const struct WifiApTxRates* r){return wifi_tx_rate(&r->base);}
u8 wifi_ap_tx_fallback(const struct WifiApTxRates* r) {
    for(int i=(int)r->base.current-1;i>=0;i--)
        if((r->base.supported&r->proven)&(1U<<i))return rate_codes[i];
    return 2;
}
void wifi_ap_tx_feedback(struct WifiApTxRates* r,u8 sent,u16 status,u16 phy) {
    /* Suppression is a firmware/queue event, not an over-air rate sample. */
    if(!(status&1)||(status&0x7c)||!(status>>12))return;
    int good=!phy&&(status&2)&&(status>>12)<=2;
    int index=rate_index(sent);
    if(good&&index>=0&&(r->base.supported&(1U<<index)))r->proven|=1U<<index;
    if(sent!=wifi_ap_tx_rate(r))return;
    r->samples++;r->good+=(u8)good;r->failed=good?0:(u8)(r->failed+1);
    /* A bounded window tolerates isolated retries without requiring an
       arbitrarily long perfect streak. Persistent failure still backs off
       promptly, and fallback ACKs never count as primary-rate success. */
    int direction=0;
    if(r->failed>=4)direction=-1;
    else if(r->samples<16)return;
    else if(r->good>=12)direction=1;
    else if(r->good<=8)direction=-1;
    if(direction<0) {
        r->proven&=~(1U<<r->base.current);
        for(int i=(int)r->base.current-1;i>=0;i--)if(r->base.supported&(1U<<i)) {
            r->base.current=(u8)i;break;
        }
    }else if(direction>0) {
        for(u8 i=r->base.current+1;i<RATE_COUNT;i++)if(r->base.supported&(1U<<i)) {
            r->base.current=i;break;
        }
    }
    r->samples=r->good=r->failed=0;
}
static u32 frame_time(u8 rate,usize bytes) {
    if(rate==2||rate==4||rate==11||rate==22)return 192U+((u32)bytes*16U+rate-1U)/rate;
    u32 ndbps=rate&0x80?ht_ndbps[rate&7]:(u32)rate*2U;
    return (rate&0x80?42U:26U)+4U*((22U+(u32)bytes*8U+ndbps-1U)/ndbps);
}
u32 wifi_tx_airtime_us(u8 rate,usize n) {
    if(rate_index(rate)<0||n<24||n>2304)return 0;
    int cck=rate==2||rate==4||rate==11||rate==22;
    /* Existing long-preamble 1 Mbps ACK and CTS-to-self protection. This
       estimates a single exchange, excluding contention/additional retries. */
    return frame_time(rate,n+4)+314U+(cck?0:314U);
}
int wifi_d11_tx_packet_rates(u8* out,usize cap,const u8* frame,usize n,u8 channel,u16 id,u8 rate,u8 fallback,usize* size) {
    if(!out||!frame||!size||n<24||n>2304||cap<n+118||!channel||channel>11)return -1;
    if(rate_index(rate)<0||rate_index(fallback)<0||wifi_rate_kbps(fallback)>wifi_rate_kbps(rate))return -1;
    int ofdm=-1,cck=-1,ht=!!(rate&0x80);
    const u8 cck_rates[]={2,4,11,22};
    for(int i=0;i<4;i++)if(rate==cck_rates[i])cck=i;
    for(int i=0;i<8;i++)if(rate==ofdm_rates[i])ofdm=i;
    if(ht && (n<26 || (frame[0]&0xfc)!=0x88))return -1; /* HT data uses negotiated QoS. */
    for(usize i=0;i<118;i++)out[i]=0;
    for(usize i=0;i<n;i++)out[118+i]=frame[i];
    put16(out,0x28U|((frame[4]&1)?0:1)); /* STARTMSDU, IGNOREPMQ, immediate ACK */
    put16(out+4,(u16)(frame[0]|((u16)frame[1]<<8)));
    u8 type=ht?2:ofdm>=0?1:0;
    u8 phy=ht?ht_phy[rate&7]:ofdm>=0?ofdm_phy[ofdm]:(u8)(cck*8);
    put16(out+8,0x40U|type);put16(out+10,(u16)(2U|((u32)phy<<8)));put16(out+12,2);
    put16(out+18,ht?(rate&7):ofdm>=0?ofdm_signal[ofdm]:rate*5U);put16(out+20,(u16)channel<<8);
    for(u32 i=0;i<6;i++)out[38+i]=frame[4+i];
    put16(out+76,(u16)((id<<5)&0x7fe0U)); /* FIFO 0; bits 3-4 are rate epoch, not sequence. */
    u16 phylen=(u16)(n+4),duration=(frame[4]&1)?0:314;
    if(ht) {
        out[112]=rate&7;put16(out+113,phylen);out[115]=7; /* HT mixed, long GI, no aggregation */
        u32 ndbps=ht_ndbps[rate&7],symbols=(22U+phylen*8U+ndbps-1U)/ndbps;
        put16(out+62,(u16)(3U*(symbols+4U)-3U)); /* legacy L-SIG duration */
    } else if(ofdm>=0) {
        u32 signal=ofdm_signal[ofdm]|((u32)phylen<<5);
        out[112]=(u8)signal;out[113]=(u8)(signal>>8);out[114]=(u8)(signal>>16);
    } else cck_plcp(out+112,rate,phylen);
    u8 fb_type=0,fb_phy=0;
    if(fallback&0x80) {
        if(n<26||(frame[0]&0xfc)!=0x88)return -1;
        fb_type=2;fb_phy=ht_phy[fallback&7];
        out[54]=fallback&7;put16(out+55,phylen);out[57]=7;
        u32 ndbps=ht_ndbps[fallback&7],s=(22U+phylen*8U+ndbps-1U)/ndbps;
        put16(out+64,(u16)(3U*(s+4U)-3U));
    }else {
        for(int i=0;i<8;i++)if(fallback==ofdm_rates[i]) {
            fb_type=1;fb_phy=ofdm_phy[i];
            u32 signal=ofdm_signal[i]|((u32)phylen<<5);
            out[54]=(u8)signal;out[55]=(u8)(signal>>8);out[56]=(u8)(signal>>16);break;
        }
        if(!fb_type) {
            for(int i=0;i<4;i++)if(fallback==cck_rates[i])fb_phy=(u8)(i*8);
            cck_plcp(out+54,fallback,phylen);put16(out+58,phylen);
        }
    }
    put16(out+12,(u16)(2U|((u32)fb_phy<<8)));
    put16(out+20,(u16)(((u16)channel<<8)|fb_type));
    put16(out+60,duration);put16(out+120,duration);
    if((type||fb_type) && !(frame[4]&1)) {
        /* Protect faster transmissions from legacy 2.4 GHz stations. The
           firmware sends CTS-to-self at 1 Mbps before either attempt. */
        put16(out,(u16)(0x829));put16(out+18,(u16)((out[18])|(10U<<8)));
        put16(out+14,2);put16(out+16,2);
        cck_plcp(out+88,2,14);cck_plcp(out+46,2,14);
        put16(out+94,0x00c4);
        put16(out+96,(u16)(10U+frame_time(rate,phylen)+duration));
        put16(out+52,(u16)(10U+frame_time(fallback,phylen)+duration));
        for(u32 i=0;i<6;i++)out[98+i]=frame[10+i];
    }
    *size=n+118;return 0;
}
int wifi_d11_tx_packet_rate(u8* out,usize cap,const u8* frame,usize n,u8 channel,u16 id,u8 rate,usize* size) {
    return wifi_d11_tx_packet_rates(out,cap,frame,n,channel,id,rate,2,size);
}
int wifi_d11_tx_packet(u8* out,usize cap,const u8* frame,usize n,u8 channel,u16 id,usize* size) {
    return wifi_d11_tx_packet_rate(out,cap,frame,n,channel,id,2,size);
}
