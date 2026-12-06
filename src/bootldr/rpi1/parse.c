#include "boot.h"
static u32 le16(const u8* p){return p[0]|((u32)p[1]<<8);}
static u32 le32(const u8* p){return le16(p)|(le16(p+2)<<16);}
static u32 be32(const u8* p){return ((u32)p[0]<<24)|((u32)p[1]<<16)|((u32)p[2]<<8)|p[3];}
static int within(u32 at,u32 len,u32 size){return at<=size&&len<=size-at;}
static int equal(const u8* p,u32 n,const char* s){u32 i=0;while(i<n&&s[i]&&p[i]==(u8)s[i])i++;return i<n&&!p[i]&&!s[i];}
static int overlap(u32 a,u32 n,u32 b,u32 m){return n&&m&&a<b+m&&b<a+n;}

int rpi_payload(const u8* data,u32 size,u32* start,u32* length) {
    *start=*length=0;
    if(size<8)return -1;
    if(be32(data)==0xd00dfeed) {
        if(size<40)return -1;
        u32 total=be32(data+4),pos=be32(data+8),strings=be32(data+12);
        u32 sn=be32(data+32),st=be32(data+36),end;
        if(total>size||!within(pos,st,total)||!within(strings,sn,total))return -1;
        end=pos+st;int depth=0,chosen=0;u32 first=0,last=0;int have_first=0,have_last=0;
        while(within(pos,4,end)) {
            u32 token=be32(data+pos);pos+=4;
            if(token==1) {
                if(++depth>32)return -1;
                if(depth==2&&equal(data+pos,end-pos,"chosen"))chosen=depth;
                while(pos<end&&data[pos])pos++;
                if(pos==end)return -1;pos++;
            } else if(token==2) {if(chosen==depth)chosen=0;if(--depth<0)return -1;}
            else if(token==3) {
                if(!within(pos,8,end))return -1;
                u32 n=be32(data+pos),name=be32(data+pos+4);pos+=8;
                if(!within(pos,n,end)||name>=sn)return -1;
                const u8* key=data+strings+name;
                if(chosen==depth&&(n==4||n==8)) {
                    if(n==8&&be32(data+pos))return -1;
                    u32 value=be32(data+pos+n-4);
                    if(equal(key,sn-name,"linux,initrd-start")){first=value;have_first=1;}
                    if(equal(key,sn-name,"linux,initrd-end")){last=value;have_last=1;}
                }
                pos+=n;
            } else if(token==9) {
                if(depth)return -1;
                if(!have_first&&!have_last)return 0;
                if(!have_first||!have_last||last<=first)return -1;
                *start=first;*length=last-first;return 1;
            } else if(token!=4)return -1;
            if(pos>end-3)return -1;pos=(pos+3)&~3U;
        }
        return -1;
    }
    /* Legacy firmware ATAG list: sizes are 32-bit words. */
    for(u32 pos=0;within(pos,8,size);) {
        u32 words=le32(data+pos),tag=le32(data+pos+4);
        if(!words&&!tag)return *length?1:0;
        if(words<2||words>(size-pos)/4)return -1;
        if(tag==0x54420005) {
            if(words!=4||*length)return -1;
            *start=le32(data+pos+8);*length=le32(data+pos+12);
            if(!*length||*start>0xffffffffU-*length)return -1;
        }
        pos+=words*4;
    }
    return -1;
}

static int uleb(const u8* p,u32 end,u32* at,u32* value) {
    *value=0;
    for(u32 shift=0;shift<35;shift+=7) {
        if(*at>=end)return 0;u32 b=p[(*at)++];
        if(shift==28&&(b&0xf0))return 0;
        *value|=(b&127)<<shift;if(!(b&128))return 1;
    }
    return 0;
}
static int armv6_attributes(const u8* p,u32 size) {
    if(!size||p[0]!='A')return 0;
    for(u32 at=1;within(at,4,size);) {
        u32 n=le32(p+at),end=at+n,name=at+4;
        if(n<5||!within(at,n,size))return 0;
        int aeabi=equal(p+name,end-name,"aeabi");
        while(name<end&&p[name])name++;
        if(name==end)return 0;u32 sub=name+1;
        if(aeabi)while(sub<end) {
            u32 begin=sub,tag;
            if(!uleb(p,end,&sub,&tag)||!within(sub,4,end))return 0;
            u32 length=le32(p+sub);sub+=4;
            if(length<sub-begin||!within(begin,length,end))return 0;
            u32 stop=begin+length;
            if(tag==1)while(sub<stop) {
                u32 attr,value;if(!uleb(p,stop,&sub,&attr))return 0;
                if(attr==4||attr==5||(attr>=32&&(attr&1))) {
                    while(sub<stop&&p[sub])sub++;
                    if(sub==stop)return 0;sub++;
                } else {
                    if(!uleb(p,stop,&sub,&value))return 0;
                    if(attr==6)return value<=7||value==9;
                    if(attr==32){while(sub<stop&&p[sub])sub++;if(sub==stop)return 0;sub++;}
                }
            }
            sub=stop;
        }
        at=end;
    }
    return 0;
}
const char* rpi_elf_validate(const u8* p,u32 size,const struct RpiBootInfo* b,struct RpiElf* e) {
    e->count=0;
    if(size<52||le32(p)!=0x464c457f||p[4]!=1||p[5]!=1||p[6]!=1||le16(p+16)!=2||le16(p+18)!=40||le32(p+20)!=1||le16(p+40)!=52)
        return "Expected a little-endian ARM32 executable ELF.";
    if((le32(p+36)&0xff000000)!=0x05000000||(le32(p+36)&0x400))return "Expected ARM EABI5 soft-float code.";
    u32 ph=le32(p+28),pn=le16(p+44),sh=le32(p+32),sn=le16(p+48);
    if(le16(p+42)!=32||!pn||pn>32||!within(ph,pn*32,size))return "Invalid ELF program headers.";
    if(le16(p+46)!=40||!sn||sn>128||!within(sh,sn*40,size))return "ELF must retain ARM CPU attributes.";
    int cpu=0;
    for(u32 i=0;i<sn;i++) {
        const u8* s=p+sh+i*40;
        if(le32(s+4)==0x70000003) {
            u32 at=le32(s+16),n=le32(s+20);
            if(!within(at,n,size))return "Truncated ARM CPU attributes.";
            cpu=armv6_attributes(p+at,n);
        }
    }
    if(!cpu)return "Kernel requires a newer CPU than Pi 1 ARMv6.";
    if(b->ram_base||b->ram_size<RPI_KERNEL_MIN||b->ram_size>RPI_PERIPHERALS)return "Invalid ARM memory map.";
    u32 limit=b->ram_size<RPI_KERNEL_MAX?b->ram_size:RPI_KERNEL_MAX;
    e->entry=le32(p+24);int executable=0;
    if(e->entry&3)return "Kernel entry must use aligned ARM instructions.";
    for(u32 i=0;i<pn;i++) {
        const u8* h=p+ph+i*32;u32 type=le32(h);
        if(type==2||type==3)return "Dynamic ELF executables are not boot kernels.";
        if(type!=1)continue;
        u32 src=le32(h+4),va=le32(h+8),dst=le32(h+12),fs=le32(h+16),ms=le32(h+20),align=le32(h+28);
        if(!ms)continue;
        if(fs>ms||!within(src,fs,size)||dst<RPI_KERNEL_MIN||!within(dst,ms,limit)||va!=dst)
            return "Kernel load address is outside Pi RAM (QEMU virt kernels cannot boot here).";
        if(align>1&&((align&(align-1))||((dst-src)&(align-1))))return "Invalid ELF segment alignment.";
        if(overlap(dst,ms,b->payload,b->payload_size)||overlap(dst,ms,b->firmware_args,0x100000))return "Kernel overlaps boot metadata or its source image.";
        for(u32 n=0;n<e->count;n++)if(overlap(dst,ms,e->segments[n].destination,e->segments[n].memory_size))return "Overlapping ELF load segments.";
        if(e->count==RPI_MAX_SEGMENTS)return "Too many kernel load segments.";
        e->segments[e->count++]=(struct RpiSegment){src,dst,fs,ms};
        if((le32(h+24)&1)&&e->entry>=dst&&e->entry-dst<fs)executable=1;
    }
    if(!executable)return "Kernel entry is not in executable file data.";
    return 0;
}
