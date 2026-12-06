#include "sdvm.h"
static u32 le32(const u8* p){return p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
static int match(const u8* name,unsigned n,const char* wanted,unsigned length){
    unsigned i=0;while(i<n&&name[i]!=';')i++;if(i&&name[i-1]=='.')i--;if(i!=length)return 0;
    for(i=0;i<length;i++){u8 a=name[i],b=wanted[i];if(a>='a'&&a<='z')a-=32;if(b>='a'&&b<='z')b-=32;if(a!=b)return 0;}return 1;
}
static int iso_file(struct Vm* v,const char* path,vm_u64* offset,usize* length) {
    u8 block[2048];if(!vm_cd_read(v,16*2048,block,2048)||block[0]!=1)return 0;
    u32 lba=le32(block+158),bytes=le32(block+166);unsigned type=2;
    while(*path) {
        if(*path=='/'){path++;continue;}unsigned n=0;while(path[n]&&path[n]!='/')n++;
        if(!(type&2)||!n||n>255)return 0;
        int found=0;u32 next_lba=0,next_size=0;
        if(bytes>16*1048576)return 0;
        for(u32 at=0;at<bytes&&!found;at+=2048) {
            if(!vm_cd_read(v,(vm_u64)lba*2048+at,block,2048))return 0;
            for(unsigned pos=0;pos<2048;) {
                unsigned size=block[pos];if(!size)break;if(size<34||size>2048-pos||block[pos+32]>size-33)return 0;
                if(match(block+pos+33,block[pos+32],path,n)){
                    type=block[pos+25];if(type&0x80)return 0;next_lba=le32(block+pos+2);next_size=le32(block+pos+10);found=1;break;
                }pos+=size;
            }
        }
        if(!found)return 0;
        lba=next_lba;bytes=next_size;path+=n;
    }
    *offset=(vm_u64)lba*2048;*length=bytes;return !(type&2)&&*offset<=v->cdrom_size&&bytes<=v->cdrom_size-*offset;
}
int vm_linux_boot(struct Vm* v,const char* command,int rescue) {
    vm_u64 kernel,initrd;usize kernel_size,initrd_size;u8 header[4096];
    if(!iso_file(v,"/slax/boot/vmlinuz",&kernel,&kernel_size)||!iso_file(v,"/slax/boot/initrfs.img",&initrd,&initrd_size)) {
        v->failure="Linux boot needs /slax/boot/vmlinuz and initrfs.img in the ISO.";return 0;
    }
    if(kernel_size<4096||!vm_cd_read(v,kernel,header,sizeof(header))||le32(header+0x202)!=0x53726448||header[0x206]<6||header[0x207]!=2||(header[0x236]&1)) {
        v->failure="Linux boot needs a 32-bit Linux bzImage (boot protocol >= 2.06).";return 0;
    }
    usize setup=((header[0x1f1]?header[0x1f1]:4)+1)*512;
    usize protected_size=kernel_size-setup,limit=le32(header+0x22c);
    if(v->ram_size<64*1048576||setup>=kernel_size||setup>0x8000||protected_size>v->ram_size-0x100000||initrd_size>v->ram_size/2) {
        v->failure="Insufficient RAM / invalid Linux image sizes (use -m 256 or 512).";return 0;
    }
    usize top=vm_usable_ram(v)-1048576;if(limit&&top>limit+1)top=limit+1;
    if(initrd_size>top){v->failure="Initramfs does not fit guest RAM.";return 0;}
    usize ramdisk=(top-initrd_size)&~4095UL;
    usize reserve=le32(header+0x260);if(reserve<protected_size)reserve=protected_size;
    if(ramdisk<0x100000+reserve){v->failure="Kernel decompression and initramfs overlap; increase -m.";return 0;}
    v->api->print(rescue?"SDVM: loading Slax kernel/initramfs (explicit rescue shell)...\n":
        "SDVM: loading Slax kernel/initramfs (normal live-system text boot)...\n");
    if(!vm_cd_read(v,kernel,v->ram+0x90000,setup)||!vm_cd_read(v,kernel+setup,v->ram+0x100000,protected_size)||!vm_cd_read(v,initrd,v->ram+ramdisk,initrd_size)) {
        v->failure="Could not read Linux kernel/initramfs from ISO.";return 0;
    }
    u8* setup_data=v->ram+0x90000;
    setup_data[0x210]=0xff;setup_data[0x211]|=0x80;
    *(u16*)(setup_data+0x224)=0x7e00;*(u32*)(setup_data+0x228)=0x98000;
    *(u32*)(setup_data+0x218)=ramdisk;*(u32*)(setup_data+0x21c)=initrd_size;
    *(u16*)(setup_data+0x1fa)=v->video.base?0x340:0xffff;
    const char* text=command&&*command?command:rescue?"console=ttyS0,115200n8 rdinit=/bin/sh":
        v->video.base?"vga=0x340 load_ramdisk=1 prompt_ramdisk=0 rw printk.time=0 consoleblank=0 automount text console=tty0":
        "vga=normal load_ramdisk=1 prompt_ramdisk=0 rw printk.time=0 consoleblank=0 automount text console=tty0";
    usize n=0;while(text[n]&&n<1023){v->ram[0x98000+n]=text[n];n++;}v->ram[0x98000+n]=0;
    v->cs=0x90200;v->ds=v->es=v->ss=0x90000;v->rip=0;v->rsp=0x7ff0;v->flags=2;
    return 1;
}
