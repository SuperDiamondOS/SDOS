#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "partition_manage.h"
static unsigned char mbr[512],primary[512],backup[512];
static int writes,reads,fail_write,fail_verify,change_before,change_epoch,fail_read;
static unsigned long long capacity=1000;
static int rd(void* context,u32 lba,void* out){
    (void)context;reads++;
    if(fail_read)return 0;
    if(lba==0&&reads>=4&&change_before)mbr[440]^=1;
    if(change_epoch&&reads==4){struct DiskMedia m;assert(disk_get_media(0,&m));m.flags|=STORAGE_READ_ONLY;assert(disk_set_media(0,&m));}
    memcpy(out,lba==0?mbr:lba==1?primary:backup,512);
    if(fail_verify&&writes)((unsigned char*)out)[0]^=1;
    return 1;
}
static int wr(void* context,u32 lba,const void* in){
    (void)context;assert(lba==0);writes++;
    if(fail_write)return 0;
    memcpy(mbr,in,512);return 1;
}
static void reset(void){
    memset(mbr,0,512);memset(primary,0,512);memset(backup,0,512);
    writes=reads=fail_write=fail_verify=change_before=change_epoch=fail_read=0;capacity=1000;
    disk_reset();assert(disk_register("MEMORY ONLY",rd,wr,0)==0);
    struct DiskMedia m={STORAGE_BLOCK,STORAGE_MEDIUM_UNKNOWN,STORAGE_CAPACITY_KNOWN,512,capacity};
    assert(disk_set_media(0,&m));
}
static void put32(unsigned char* p,u32 n){for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(n>>(8*i));}
static void entry(unsigned slot,u32 first,u32 count,unsigned type){
    unsigned char* p=mbr+446+16*slot;p[4]=(unsigned char)type;put32(p+8,first);put32(p+12,count);
    mbr[510]=0x55;mbr[511]=0xaa;
}
static int create(unsigned long long first,unsigned long long count){
    return partition_create_mbr(0,disk_media_generation(0),first,count,0);
}
static void reject(unsigned long long first,unsigned long long count,int expected){
    unsigned char original[512];memcpy(original,mbr,512);int before=writes;
    assert(create(first,count)==expected);assert(writes==before&&!memcmp(mbr,original,512));
}
int main(void){
    reset();u32 number=0;
    assert(!partition_create_mbr(0,disk_media_generation(0),300,100,&number)&&number==1&&writes==1);
    unsigned char preserved[16];memcpy(preserved,mbr+446,16);
    assert(!create(50,100)&&writes==2&&!memcmp(preserved,mbr+446,16)); /* Before, not append. */
    assert(!create(200,20)&&writes==3); /* Interior gap. */
    reject(350,1,STORAGE_INVALID);reject(49,2,STORAGE_INVALID);reject(0,1,STORAGE_INVALID);
    reject(999,2,STORAGE_INVALID);reject(500,0,STORAGE_INVALID);reject(~0ULL,2,STORAGE_INVALID);
    assert(!create(999,1));reject(700,20,STORAGE_LIMIT);
    reset();entry(1,100,100,0x83);mbr[10]=0x42;mbr[440]=0x99;
    assert(!create(300,100)&&mbr[10]==0x42&&mbr[440]==0x99&&mbr[462+4]==0x83);
    reset();entry(0,100,200,0x83);entry(1,200,100,0x83);reject(500,10,STORAGE_INVALID);
    const unsigned unsupported[]={5,15,0x85,0xee,0xef};
    for(unsigned i=0;i<sizeof(unsupported)/sizeof(*unsupported);i++){reset();entry(0,100,20,unsupported[i]);reject(500,10,STORAGE_UNSUPPORTED);}
    reset();memcpy(primary,"EFI PART",8);reject(500,10,STORAGE_UNSUPPORTED);
    reset();memcpy(backup,"EFI PART",8);reject(500,10,STORAGE_UNSUPPORTED);
    reset();mbr[0]=0xeb;mbr[12]=2;mbr[510]=0x55;mbr[511]=0xaa;reject(500,10,STORAGE_UNSUPPORTED);
    reset();mbr[80]=1;reject(500,10,STORAGE_UNSUPPORTED);
    reset();mbr[446]=1;mbr[510]=0x55;mbr[511]=0xaa;reject(500,10,STORAGE_INVALID);
    reset();struct DiskMedia m;assert(disk_get_media(0,&m));m.flags|=STORAGE_READ_ONLY;assert(disk_set_media(0,&m));reject(500,10,STORAGE_MEDIA_READ_ONLY);
    reset();assert(disk_get_media(0,&m));m.native_sector_bytes=4096;assert(disk_set_media(0,&m));reject(500,10,STORAGE_UNSUPPORTED);
    reset();assert(disk_get_media(0,&m));m.flags=0;assert(disk_set_media(0,&m));reject(500,10,STORAGE_UNSUPPORTED);
    reset();assert(disk_get_media(0,&m));m.sectors=0x100000001ULL;assert(disk_set_media(0,&m));reject(500,10,STORAGE_UNSUPPORTED);
    reset();assert(disk_get_media(0,&m));m.sectors=0x100000000ULL;assert(disk_set_media(0,&m));
    assert(!create(0xffffffffULL,1));reject(0xffffffffULL,2,STORAGE_INVALID);
    reset();assert(disk_get_media(0,&m));m.sectors=0x100000000ULL;assert(disk_set_media(0,&m));
    assert(!create(1,0xffffffffULL));
    reset();assert(partition_create_mbr(0,disk_media_generation(0)+1,500,10,0)==STORAGE_BUSY&&!writes);
    reset();change_before=1;assert(create(500,10)==STORAGE_BUSY&&!writes);
    reset();change_epoch=1;assert(create(500,10)==STORAGE_BUSY&&!writes);
    reset();fail_read=1;reject(500,10,STORAGE_IO);
    reset();fail_write=1;assert(create(500,10)==STORAGE_IO&&writes==4);assert(!disk_check_media(0)); /* disk.c tries 4 times */
    reset();fail_verify=1;assert(create(500,10)==STORAGE_IO&&writes==1);assert(!disk_check_media(0));
    reset();assert(!create(10,10)&&!create(30,10)&&!create(50,10));memcpy(preserved,mbr+478,16);
    u32 epoch=disk_media_generation(0);
    assert(partition_delete_mbr(0,epoch,2,31,10,0)==STORAGE_BUSY&&partition_delete_mbr(0,epoch,2,30,9,0)==STORAGE_BUSY);
    assert(partition_delete_mbr(0,epoch,5,30,10,0)==STORAGE_UNSUPPORTED&&partition_delete_mbr(0,epoch,4,0,0,0)==STORAGE_BUSY&&writes==3);
    assert(!partition_delete_mbr(0,epoch,2,30,10,0)&&writes==4&&pm_zero(mbr+462,16)&&!memcmp(preserved,mbr+478,16)&&mbr[446+4]==0x0c);
    assert(!create(25,20)&&mbr[462+4]==0x0c); /* The slot and the space are free again. */
    puts("PASS memory-only MBR: interior/before/end insertion, preservation, overlap/range/table/media guards, failure quarantine");
    return 0;
}
