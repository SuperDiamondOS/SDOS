/* SPDX-License-Identifier: GPL-2.0-or-later
 * BCMA register/firmware formats: Linux v6.11 bcma and brcmsmac.
 * All input parsers are bounded and independent of PCI I/O for host testing.
 */
#include "wifi_driver.h"
static u16 le16(const u8* p) { return (u16)(p[0]|((u16)p[1]<<8)); }
static u32 le32(const u8* p) { return (u32)le16(p)|((u32)le16(p+2)<<16); }
static void clear(void* p,usize n) {u8* b=p;while(n--)*b++=0;}

int wifi_erom_parse(const u32* data,usize words,struct WifiCore* cores,usize capacity) {
    usize pos=0,count=0;
    if(!data || !cores || !capacity)return -1;
    while(pos<words) {
        u32 cia=data[pos++];
        if(cia==15)return (int)count;
        if(!(cia&1))continue;
        if((cia&14)!=0 || pos==words)return -1;
        u32 cib=data[pos++];
        if((cib&15)!=1)return -1;
        struct WifiCore core={ (cia>>8)&0xfff, cib>>24, 0, 0 };
        while(pos<words) {
            u32 ent=data[pos];
            if(ent==15 || ((ent&15)==1))break;
            pos++;
            if(!(ent&1) || (ent&6)!=4)continue;
            u32 address=ent&0xfffff000U,high=0;
            if(ent&8) {if(pos==words)return -1;high=data[pos++];}
            if((ent&48)==48) {
                if(pos==words)return -1;
                if(data[pos++]&8) {if(pos==words)return -1;pos++;}
            }
            if(high || (ent&0xf00))continue;
            if((ent&0xc0)==0 && !core.address)core.address=address;
            if(((ent&0xc0)==0xc0 || (ent&0xc0)==0x80) && !core.wrapper)core.wrapper=address;
        }
        if(core.address) {
            if(count==capacity)return -2;
            cores[count++]=core;
        }
    }
    return -1; /* Missing EROM terminator, not a successful empty scan. */
}

int wifi_sprom_parse(const u8* data,usize length,u8 mac[6],u32* revision) {
    if(!data || !mac || !revision || length!=440)return -1;
    u8 crc=0xff;
    for(usize i=0;i<length-1;i++) {
        crc^=data[i];
        for(u32 bit=0;bit<8;bit++)crc=(u8)((crc>>1)^((crc&1)?0xab:0));
    }
    if((u8)(crc^0xff)!=data[length-1])return -2;
    if(data[length-2]!=8 && data[length-2]!=9)return -3;
    for(u32 i=0;i<6;i++)mac[i]=data[0x8c+(i^1U)];
    u8 any=0;for(u32 i=0;i<6;i++)any|=mac[i];
    if(!any || (mac[0]&1))return -4;
    *revision=data[length-2];return 0;
}

/* BCM4313's OTP HW region is a read-only SPROM shadow. No OTP programming
   command or guessed MAC/calibration data is used. See BCMA sprom.c. */
u32 wifi_nvm_offset(u32 chip_status,u32 capabilities,u32 otp_status,u32 otp_layout) {
    if(chip_status&1U)return 0x800U;
    if(!(chip_status&2U) || !(capabilities&0x00380000U) || !(otp_status&0x100U))return 0U;
    u32 bits=otp_layout&0xfffU;
    if(bits&15U)return 0U;
    u32 offset=0x800U+(bits>>3);
    return offset<=0x1000U-440U?offset:0U;
}

/* SoftMAC receive path for a future associated station. Reject encrypted,
   fragmented, A-MSDU and WDS frames rather than feeding ciphertext/aggregates
   into the IPv4 stack. FCS must already be removed by the D11 RX driver. */
int wifi_rx_ethernet(const void* frame,usize length,void* ethernet,usize capacity,usize* written) {
    const u8* p=frame;u8* out=ethernet;if(written)*written=0;
    if(!p || !out || !written || length<32)return -1;
    u16 fc=le16(p);u32 header=(fc&0x80)?26:24;
    if((fc&0xf)!=8 || (fc&0x4000) || (fc&0x0400) || (le16(p+22)&15) ||
       (fc&0x0300)!=0x0200 || (fc&0x0040))return -2;
    if((fc&0x80) && (p[24]&0x80))return -2;
    if((fc&0x8080)==0x8080)header+=4;
    if(length<header+8 || p[header]!=0xaa || p[header+1]!=0xaa || p[header+2]!=3 ||
       p[header+3] || p[header+4] || (p[header+5]!=0 && p[header+5]!=0xf8))return -3;
    usize bytes=length-header-8;
    if(bytes>1500 || capacity<14 || bytes>capacity-14)return -4;
    for(u32 i=0;i<6;i++){out[i]=p[4+i];out[6+i]=p[16+i];}
    out[12]=p[header+6];out[13]=p[header+7];
    for(usize i=0;i<bytes;i++)out[14+i]=p[header+8+i];
    *written=14+bytes;return 0;
}

int wifi_firmware_parse(const u8* header,usize header_size,const u8* data,usize data_size,
                        struct WifiFirmwareInfo* info) {
    if(!header || !data || !info || !header_size || header_size%12 || header_size>4096)return -1;
    clear(info,sizeof(*info));u32 seen=0;
    for(usize p=0;p<header_size;p+=12) {
        u32 offset=le32(header+p),length=le32(header+p+4),tag=le32(header+p+8);
        if(offset>data_size || length>data_size-offset || !length || tag<1 || tag>15)return -2;
        if(seen&(1U<<tag))return -3;
        seen|=1U<<tag;
        if(tag==12) {info->lcn_offset=offset;info->lcn_bytes=length;}
        if(tag==14 || tag==15) {
            if(length!=4)return -2;
            if(tag==14)info->major=le32(data+offset);else info->minor=le32(data+offset);
        }
        info->entries++;
    }
    if((seen&0xfffeU)!=0xfffeU || !info->lcn_bytes || info->lcn_bytes%4)return -4;
    /* The companion size tag describes exactly the LCN microcode region. */
    for(usize p=0;p<header_size;p+=12)if(le32(header+p+8)==13) {
        if(le32(header+p+4)!=4 || le32(data+le32(header+p))!=info->lcn_bytes)return -5;
    }
    info->bytes=data_size;return 0;
}

int wifi_parse_beacon(const void* frame,usize length,struct WifiNetwork* out) {
    const u8* p=frame;
    if(!p || !out || length<36)return -1;
    u16 fc=le16(p);
    if((fc&0x00ff)!=0x80 && (fc&0x00ff)!=0x50)return -2;
    if(fc&0x4700)return -2; /* No protected, fragmented, or DS management frame. */
    clear(out,sizeof(*out));
    for(u32 i=0;i<6;i++)out->bssid[i]=p[16+i];
    out->beacon_interval=le16(p+32);
    out->security=(le16(p+34)&16)?1:0;
    int ssid_seen=0;
    for(usize offset=36;offset<length;) {
        if(length-offset<2)return -3;
        u8 tag=p[offset++],size=p[offset++];
        if(size>length-offset)return -3;
        const u8* value=p+offset;
        if(tag==0) {
            if(ssid_seen || size>32)return -3;
            ssid_seen=1;out->ssid_length=size;
            for(u32 i=0;i<size;i++)out->ssid[i]=(char)value[i];
        } else if(tag==3 && size==1)out->channel=value[0];
        else if(tag==48 && size>=2 && le16(value)==1)out->security=3;
        else if(tag==221 && size>=6 && value[0]==0 && value[1]==0x50 && value[2]==0xf2 && value[3]==1 && out->security<2)out->security=2;
        offset+=size;
    }
    return ssid_seen?0:-3;
}
