#include "radeon.h"
static unsigned read_config(unsigned bus,unsigned slot,unsigned fn,unsigned reg) {
    unsigned address=0x80000000U|(bus<<16)|(slot<<11)|(fn<<8)|(reg&252U),value;
    __asm__ volatile("outl %0,%1"::"a"(address),"Nd"((unsigned short)0xcf8));
    __asm__ volatile("inl %1,%0":"=a"(value):"Nd"((unsigned short)0xcfc));
    return value;
}
int radeon_inspect(struct RadeonInfo* out,unsigned size,RadeonPciRead read) {
    if(!out || size<sizeof(*out) || !read)return -1;
    unsigned char* bytes=(unsigned char*)out;
    for(unsigned i=0;i<sizeof(*out);i++)bytes[i]=0;
    out->version=1;out->power_state=0xffffffffU;
    for(unsigned bus=0;bus<256;bus++)for(unsigned slot=0;slot<32;slot++) {
        if((read(bus,slot,0,0)&65535U)==65535U)continue;
        unsigned functions=(read(bus,slot,0,12)&0x800000U)?8:1;
        for(unsigned fn=0;fn<functions;fn++) {
            unsigned id=read(bus,slot,fn,0),classrev=read(bus,slot,fn,8);
            if((id&65535U)!=0x1002 || classrev>>24!=3)continue;
            /* Prefer the exact G510 Hainan device over another AMD display. */
            if(out->found && id!=0x66631002U)continue;
            out->found=1;out->supported_chip=id==0x66631002U;
            out->bus=bus;out->slot=slot;out->function=fn;out->vendor_device=id;
            out->subsystem=read(bus,slot,fn,0x2c);out->revision=classrev&255;
            out->command=read(bus,slot,fn,4)&65535;
            for(unsigned i=0;i<6;i++)out->bars[i]=read(bus,slot,fn,0x10+i*4);
            out->rom=read(bus,slot,fn,0x30);out->power_state=0xffffffffU;out->pcie_link=0;
            unsigned cap=(read(bus,slot,fn,4)&0x100000U)?read(bus,slot,fn,0x34)&252U:0;
            for(unsigned guard=0;cap>=0x40 && guard<48;guard++) {
                unsigned header=read(bus,slot,fn,cap);
                if((header&255)==1 && cap<=0xf8)out->power_state=read(bus,slot,fn,cap+4)&3;
                if((header&255)==16 && cap<=0xec)out->pcie_link=read(bus,slot,fn,cap+16)>>16;
                cap=(header>>8)&252U;
            }
            if(out->supported_chip)return 0;
        }
    }
    return 0;
}
int radeon_api(void){return 2;}
int radeon_query(struct RadeonInfo* out,unsigned size){return radeon_inspect(out,size,read_config);}
int radeon_probe(void){struct RadeonInfo info;return !radeon_query(&info,sizeof(info)) && info.found?1:0;}
