/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "radio.h"
static u16 le16(const u8* p){return (u16)(p[0]|((u16)p[1]<<8));}
int wifi_d11_rssi(const u8* data,usize capacity){
    /* BCM4313 LCN gain correction, from brcmsmac phy_cmn.c. */
    static const u8 gain[]={8,8,8,8,8,8,8,9,10,8,8,7,7,1,2,2,2,2,2,2,
                            2,2,2,2,2,2,2,2,2,2,2,2,1,1,0,0,0,0};
    if(!data||capacity<20||!(le16(data+18)&0x100))return -128;
    u32 index=le16(data+8)>>10;if(index>=sizeof(gain))return -128;
    int dbm=data[6];if(dbm>127)dbm-=256;
    dbm+=gain[index];if(dbm>-46&&index>18)dbm+=7;
    dbm+=2;return dbm<0&&dbm>=-127?dbm:-128;
}
u32 wifi_d11_rx_rate(const u8* data,usize capacity) {
    const u8* frame;usize bytes;
    if(wifi_d11_frame(data,capacity,&frame,&bytes))return 0;
    const u8* plcp=frame-6;u16 phy=le16(data+4);
    if(phy&0x310)return 0;
    switch(phy&3) {
    case 0:
        return plcp[0]==10?1000:plcp[0]==20?2000:plcp[0]==55?5500:plcp[0]==110?11000:0;
    case 1: {
        static const u8 signal[]={11,15,10,14,9,13,8,12};
        static const u8 mbps[]={6,9,12,18,24,36,48,54};
        for(u32 i=0;i<8;i++)if((plcp[0]&15)==signal[i])return mbps[i]*1000U;
        return 0;
    }
    case 2: {
        static const u32 kbps[]={6500,13000,19500,26000,39000,52000,58500,65000};
        if(plcp[0]>7)return 0; /* no HT40 or additional spatial streams */
        u32 rate=kbps[plcp[0]];
        return plcp[3]&0x80?(rate*10U+8U)/9U:rate;
    }
    default:return 0;
    }
}
int wifi_d11_frame(const u8* data,usize capacity,const u8** frame,usize* bytes) {
    if(!frame || !bytes)return -1;
    *frame=0;*bytes=0;
    if(!data || capacity<38U)return -1;
    usize length=le16(data),padding=(le16(data+16)&4U)?2U:0U;
    if(length>capacity-38U)return -2;
    /* Drop FCS errors and aggregate fragments, never parse DMA tail bytes. */
    if((le16(data+16)&1U) || (le16(data+18)&1U) || length<6U+padding+4U+16U)return -1;
    const u8* p=data+38U+padding+6U;usize n=length-padding-6U-4U;
    /* AP power-save polling uses a 16-byte control frame. All other short
       frames remain rejected, preserving the station parser's contract. */
    if(n<24U && (n!=16U || p[0]!=0xa4U))return -1;
    *frame=p;*bytes=n;return 0;
}
int wifi_initvals_validate(const u8* data,usize length) {
    if(!data || length<8U || (length&7U))return -1;
    for(usize at=0;at<length;at+=8U) {
        u16 offset=le16(data+at),size=le16(data+at+2U);
        if(offset==0xffffU)return at+8U==length?0:-1;
        if((size!=2U && size!=4U) || offset>=0x1000U || (offset&(size-1U)) || size>0x1000U-offset)return -1;
        /* Vendor initvals configure MAC/SHM/PHY, never DMA engines. */
        if(offset>=0x200U && offset<0x380U)return -1;
    }
    return -1;
}
