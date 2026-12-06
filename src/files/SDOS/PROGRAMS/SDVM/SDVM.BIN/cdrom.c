#include "sdvm.h"
static u32 le32(const u8* p){return p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
static int equal(const u8* a,const char* b,unsigned n){while(n--)if(*a++!=(u8)*b++)return 0;return 1;}
int vm_cd_read(struct Vm* v,vm_u64 offset,void* data,usize count) {
    if(offset>v->cdrom_size||count>v->cdrom_size-offset)return 0;
    u8* p=data;
    while(count){usize n=count>FS_IO_MAX?FS_IO_MAX:count,got=0;
        int rc=v->api->fs_read_area(v->cdrom,(usize)offset,p,n,&got);
        if(rc<0||got!=n){
            /* Retry failed bulk transfers as one disk sector at a time. Never
               consume partial data from a failed filesystem call. */
            n=count>512?512:count;
            for(unsigned attempt=0;attempt<3;attempt++){
                v->read_retries++;if(v->api->yield)v->api->yield();got=0;
                rc=v->api->fs_read_area(v->cdrom,(usize)offset,p,n,&got);
                if(rc>=0&&got==n)break;
            }
            if(rc<0||got!=n){v->read_error_offset=offset;v->read_error_size=n;
                v->read_error_got=got;v->read_error_code=rc;return 0;}
        }
        offset+=n;p+=n;count-=n;if(v->api->yield)v->api->yield();
    }return 1;
}
void vm_read_report(struct Vm* v){
    const struct KernelApi* a=v->api;
    if(!v->read_error_size)return;
    a->print("ISO read failed BEFORE guest execution / in virtual CD I/O.\nFile: ");a->print(v->cdrom);
    a->print("\nOffset: ");vm_hex(a,v->read_error_offset);a->print(" requested: ");vm_hex(a,v->read_error_size);
    a->print(" returned: ");vm_hex(a,v->read_error_got);a->print(" API code: ");vm_hex(a,(vm_u64)(long long)v->read_error_code);
    a->print("\nThis is a host filesystem/disk read failure, not a VT-x capability error.\n");
}
int vm_cd_boot(struct Vm* v) {
    u8 block[2048];u32 catalog=0;
    for(unsigned lba=16;lba<64;lba++) {
        if(!vm_cd_read(v,(vm_u64)lba*2048,block,sizeof(block)))break;
        if(!equal(block+1,"CD001",5)||block[6]!=1)break;
        if(block[0]==0&&equal(block+7,"EL TORITO SPECIFICATION",22)){catalog=le32(block+71);break;}
        if(block[0]==255)break;
    }
    if(!catalog||!vm_cd_read(v,(vm_u64)catalog*2048,block,sizeof(block))){v->failure="No readable El Torito boot catalog.";return 0;}
    unsigned checksum=0;for(unsigned i=0;i<32;i+=2)checksum+=block[i]|((unsigned)block[i+1]<<8);
    if(block[0]!=1||block[1]!=0||(checksum&65535)||block[30]!=0x55||block[31]!=0xaa||block[32]!=0x88||block[33]!=0) {
        v->failure="ISO needs a BIOS x86 no-emulation El Torito default entry.";return 0;
    }
    unsigned segment=block[34]|((unsigned)block[35]<<8),count=block[38]|((unsigned)block[39]<<8);
    if(!segment)segment=0x7c0;
    vm_u64 base=(vm_u64)segment*16,length=(vm_u64)count*512;
    v->cd_boot_lba=le32(block+40);
    if(!count||base<0x500||base>=0xa0000||length>0xa0000-base||!vm_cd_read(v,(vm_u64)v->cd_boot_lba*2048,v->ram+base,(usize)length)) {
        v->failure="El Torito boot image is outside conventional RAM or unreadable.";return 0;
    }
    v->regs.dx=0xe0;v->rip=base;v->rsp=0x7c00;return 1;
}
