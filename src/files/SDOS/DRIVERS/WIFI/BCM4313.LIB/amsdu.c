/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "amsdu.h"
static int same(const u8* a,const u8* b,usize n){while(n--)if(*a++!=*b++)return 0;return 1;}
static usize sub_length(const u8* p){return ((usize)p[12]<<8)|p[13];}
int wifi_amsdu_validate(const u8* f,usize n) {
    if(!f || n<26+22 || n>26+3839 || f[0]!=0x88 || (f[1]&0xc7)!=2 ||
       (f[22]&15) || !(f[24]&0x80) || (f[4]&1))return -1;
    /* Validate the WHOLE aggregate before delivering any subframe. Binding
       inner destinations and rejecting an RFC1042 header as a destination
       also prevents the non-SPP CCMP A-MSDU-bit injection attack. */
    static const u8 snap[]={0xaa,0xaa,3,0,0,0};
    for(usize at=26;;) {
        if(n-at<22)return -1;
        const u8* p=f+at;usize length=sub_length(p);
        if(length<8 || length>1508 || length>n-at-14 || (p[6]&1) ||
           !same(p,f+4,6) || same(p,snap,6) || !same(p+14,snap,5) ||
           (p[19]!=0 && p[19]!=0xf8))return -1;
        u16 type=((u16)p[20]<<8)|p[21];
        if(type<0x600 || type==0x888e)return -1; /* key frames must not be aggregated */
        at+=14+length;if(at==n)return 0;
        usize padding=(4-((14+length)&3))&3;
        if(padding>=n-at)return -1;
        at+=padding;
    }
}
int wifi_amsdu_next(const u8* f,usize n,usize* offset,u8* out,usize cap) {
    if(!offset || !out || wifi_amsdu_validate(f,n))return -1;
    usize at=*offset;if(!at)at=26;
    if(at==n)return 0;
    /* Do not trust a caller-provided cursor into the middle of a subframe. */
    usize check=26;
    while(check<at && check<n) {
        usize length=14+sub_length(f+check);check+=length;
        if(check<n)check+=(4-(length&3))&3;
    }
    if(check!=at || at>n)return -1;
    const u8* p=f+at;usize length=sub_length(p),bytes=length+6;
    if(cap<bytes)return -1;
    for(usize i=0;i<12;i++)out[i]=p[i];
    out[12]=p[20];out[13]=p[21];
    for(usize i=8;i<length;i++)out[i+6]=p[i+14];
    at+=14+length;if(at<n)at+=(4-((14+length)&3))&3;
    *offset=at;return (int)bytes;
}
