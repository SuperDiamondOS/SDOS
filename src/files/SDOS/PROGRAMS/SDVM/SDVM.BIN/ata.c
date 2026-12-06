#include "sdvm.h"
static void be32(u8* p,u32 n){p[0]=n>>24;p[1]=n>>16;p[2]=n>>8;p[3]=n;}
static u32 getbe32(const u8* p){return (u32)p[0]<<24|(u32)p[1]<<16|(u32)p[2]<<8|p[3];}
static void irq(struct Vm* v){if(!(v->dev.ata.control&2))vm_irq_raise(v,14);}
void vm_ata_reset(struct Vm* v){struct VmAta* a=&v->dev.ata;vm_zero(a,sizeof(*a));a->regs[7]=0x50;a->regs[1]=1;a->regs[2]=1;a->regs[3]=1;if(v->cdrom_size){a->regs[4]=0x14;a->regs[5]=0xeb;}}
static void complete(struct Vm* v,int error){struct VmAta* a=&v->dev.ata;a->regs[7]=error?0x51:0x50;a->regs[1]=error?0x50:0;a->regs[2]=3;a->length=a->at=0;a->packet_mode=0;irq(v);}
static void transfer(struct Vm* v,unsigned length){if(!length){complete(v,0);return;}struct VmAta* a=&v->dev.ata;a->length=length;a->at=0;a->regs[2]=2;a->regs[4]=length;a->regs[5]=length>>8;a->regs[7]=0x58;irq(v);}
static void sector(struct Vm* v){struct VmAta* a=&v->dev.ata;
    if(!a->blocks){complete(v,0);return;}
    if(!v->cdrom_size){
        if(a->lba>=v->disk_size/512){complete(v,1);return;}
        if(!a->writing){vm_copy(a->data,v->disk+(usize)a->lba*512,512);a->lba++;a->blocks--;}
        a->length=512;a->at=0;a->regs[7]=0x58;irq(v);return;
    }
    if(a->lba>=v->cdrom_size/2048||!vm_cd_read(v,(vm_u64)a->lba*2048,a->data,2048)){a->sense=3;complete(v,1);return;}
    a->lba++;a->blocks--;transfer(v,2048);
}
static void packet(struct Vm* v){struct VmAta* a=&v->dev.ata;u8* p=a->packet;a->packet_mode=0;vm_zero(a->data,sizeof(a->data));
    switch(p[0]) {
    case 0:case 0x1b:case 0x1e:complete(v,0);return;
    case 3:a->data[0]=0x70;a->data[2]=a->sense;a->data[7]=10;a->data[12]=a->sense?0x20:0;a->sense=0;transfer(v,p[4]<18?p[4]:18);return;
    case 0x12:a->data[0]=5;a->data[1]=0x80;a->data[2]=0;a->data[3]=0x21;a->data[4]=31;vm_copy(a->data+8,"SDOS    VIRTUAL CD-ROM  0.2 ",28);transfer(v,p[4]<36?p[4]:36);return;
    case 0x25:be32(a->data,(u32)(v->cdrom_size/2048)-1);be32(a->data+4,2048);transfer(v,8);return;
    case 0x28:case 0xa8:a->lba=getbe32(p+2);a->blocks=p[0]==0xa8?getbe32(p+6):((u32)p[7]<<8)|p[8];
        if(a->lba>v->cdrom_size/2048||a->blocks>v->cdrom_size/2048-a->lba){a->blocks=0;a->sense=5;complete(v,1);return;}sector(v);return;
    case 0x43: /* one data track and lead-out */
        a->data[1]=18;a->data[2]=a->data[3]=1;a->data[5]=0x14;a->data[6]=1;a->data[13]=0x14;a->data[14]=0xaa;be32(a->data+16,v->cdrom_size/2048);
        if(p[1]&2){a->data[10]=2;u32 frames=v->cdrom_size/2048+150;a->data[16]=0;a->data[17]=frames/(60*75);a->data[18]=frames/75%60;a->data[19]=frames%75;}
        {unsigned n=((unsigned)p[7]<<8)|p[8];transfer(v,n<20?n:20);}return;
    case 0x5a: /* MODE SENSE(10), read-only capabilities page */
        a->data[1]=26;a->data[2]=0x70;a->data[3]=0x80;a->data[8]=0x2a;a->data[9]=18;a->data[10]=1;a->data[12]=0x71;a->data[14]=0x29;
        {unsigned n=((unsigned)p[7]<<8)|p[8];transfer(v,n<28?n:28);}return;
    case 0x46:a->data[3]=8;a->data[7]=8;{unsigned n=((unsigned)p[7]<<8)|p[8];transfer(v,n<12?n:12);}return;
    default:a->sense=5;complete(v,1);return;
    }
}
u32 vm_ata_io(struct Vm* v,u16 port,unsigned size,int input,u32 value) {
    struct VmAta* a=&v->dev.ata;
    if(port==0x3f6){if(input)return (a->regs[6]&16)?0:a->regs[7];if(value&4){vm_ata_reset(v);a->regs[7]=0x80;}else if(a->control&4)vm_ata_reset(v);a->control=value;return 0;}
    unsigned r=port-0x1f0;
    if(input){
        if(r==7)v->dev.pic[1].irr&=~(1U<<6);
        if(a->regs[6]&16)return 0;
        if(r==0){u32 data=0;for(unsigned i=0;i<size;i++){if(a->at<a->length)data|=(u32)a->data[a->at++]<<(i*8);}
            if(a->length&&a->at>=a->length){if(a->blocks)sector(v);else complete(v,0);}return data;}
        return a->regs[r];
    }
    if(r==0){if(a->writing&&a->blocks){
            for(unsigned i=0;i<size&&a->at<512;i++)a->data[a->at++]=value>>(i*8);
            if(a->at==512){if(a->lba>=v->disk_size/512){complete(v,1);return 0;}vm_copy(v->disk+(usize)a->lba*512,a->data,512);v->dirty=1;a->lba++;a->blocks--;sector(v);}
        }else if(a->packet_mode){for(unsigned i=0;i<size&&a->packet_at<12;i++)a->packet[a->packet_at++]=value>>(i*8);if(a->packet_at==12)packet(v);}return 0;}
    if(r!=7){a->regs[r]=value;return 0;}
    a->length=a->at=a->blocks=0;a->writing=0;
    if(!v->cdrom_size){
        if(value==0x20||value==0x30){
            if(a->regs[6]&0x40)a->lba=((u32)(a->regs[6]&15)<<24)|((u32)a->regs[5]<<16)|((u32)a->regs[4]<<8)|a->regs[3];
            else {if(!a->regs[3]||a->regs[3]>63){complete(v,1);return 0;}a->lba=(((u32)a->regs[5]*256+a->regs[4])*16+(a->regs[6]&15))*63+a->regs[3]-1;}
            a->blocks=a->regs[2]?a->regs[2]:256;a->writing=value==0x30;
            if(a->lba>v->disk_size/512||a->blocks>v->disk_size/512-a->lba){a->blocks=0;complete(v,1);}else sector(v);return 0;
        }
        if(value==0xec){vm_zero(a->data,512);u16* id=(u16*)a->data;id[0]=0x40;id[1]=(u16)(v->disk_size/(512*16*63));id[3]=16;id[6]=63;id[49]=0x200;id[60]=(u16)(v->disk_size/512);id[61]=(u16)(v->disk_size/512>>16);
            const char* model="SDOS VIRTUAL RAM DISK                   ";for(unsigned i=0;i<40;i++)a->data[54+(i^1)]=model[i];a->length=512;a->regs[7]=0x58;irq(v);return 0;}
        if(value==0xe7||value==0xef||value==0x91){complete(v,0);return 0;}
        complete(v,1);return 0;
    }
    if(value==0xa0){a->packet_mode=1;a->packet_at=0;a->regs[2]=1;a->regs[7]=0x58;return 0;}
    if(value==0xa1){vm_zero(a->data,512);*(u16*)a->data=0x85c0;*(u16*)(a->data+98)=0x0200;*(u16*)(a->data+160)=0x001e;
        const char* model="SDOS VIRTUAL CD-ROM                      ";for(unsigned i=0;i<40;i++)a->data[54+(i^1)]=model[i];transfer(v,512);return 0;}
    if(value==8){vm_ata_reset(v);return 0;}
    if(value==0xef){complete(v,0);return 0;}
    a->regs[4]=0x14;a->regs[5]=0xeb;complete(v,1);return 0;
}
