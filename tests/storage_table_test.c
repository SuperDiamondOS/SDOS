/* New partition tables and GPT partitions through storage_control: who may, which disks are refused,
   and what is on the disk afterwards. The disks are memory. */
#define main storage_fixture_main
#include "storage_test.c"
#undef main
#include "../src/kernel/core/disk/fs_dispatch.c"
#define SECTORS 204800U
static unsigned char image[SECTORS*512U];
static int writes,installer;
int disk_installer(void){return installer;}
void kernel_api_random(void* out,usize size){static u8 n;for(usize i=0;i<size;i++)((u8*)out)[i]=(u8)(++n*37U);}
static int memory_read(void* ctx,u32 lba,void* out){
    if((usize)ctx!=1)return media_read(ctx,lba,out);
    if(lba>=SECTORS)return 0;
    memcpy(out,image+lba*512U,512);return 1;
}
static int memory_write(void* ctx,u32 lba,const void* in){assert((usize)ctx==1&&lba<SECTORS);writes++;memcpy(image+lba*512U,in,512);return 1;}
static u32 epoch(u32 disk){
    struct StorageRequest r={.size=sizeof(r),.index=disk};return storage_control(STORAGE_DISKS,&r,sizeof(r))?1:r.flags;
}
static int table(u32 disk,const char* kind){
    struct StorageRequest r={.size=sizeof(r),.id=disk,.index=epoch(disk),.flags=STORAGE_CONFIRM_WRITE};
    strcpy(r.info.disk.table,kind);return storage_control(STORAGE_DISK_TABLE,&r,sizeof(r));
}
static int create(u32 first,u32 sectors,struct StoragePartitionInfo* out){
    struct StorageRequest r={.size=sizeof(r),.id=1,.index=epoch(1),.flags=STORAGE_CONFIRM_WRITE};
    r.info.partition.first_sector=first;r.info.partition.sectors=sectors;strcpy(r.info.partition.type,"0C");
    int rc=storage_control(STORAGE_PARTITION_CREATE,&r,sizeof(r));*out=r.info.partition;return rc;
}
static int change(u32 operation,u32 id,const char* label){
    struct StorageRequest r={.size=sizeof(r),.id=id,.index=epoch(1),.flags=STORAGE_CONFIRM_WRITE};
    strcpy(r.info.partition.label,label);return storage_control(operation,&r,sizeof(r));
}
static struct StorageDiskInfo info(void){struct StorageRequest r={.size=sizeof(r),.index=1};assert(!storage_control(STORAGE_DISKS,&r,sizeof(r)));return r.info.disk;}
static u32 parts_on(u32 disk){u32 n=0;for(u32 i=0;i<part_count;i++)if(partitions[i].disk_id==disk)n++;return n;}

int main(void){
    struct StoragePartitionInfo a,b,c;
    disk_reset();
    for(u32 i=0;i<4;i++){
        assert(disk_register("MEMORY ONLY",memory_read,i<2?memory_write:0,(void*)(usize)i)==i);
        struct DiskMedia m={STORAGE_BLOCK,STORAGE_MEDIUM_UNKNOWN,STORAGE_CAPACITY_KNOWN,512,i==1?SECTORS:100};assert(disk_set_media(i,&m));
    }
    storage_init(0);
    memset(image+10*512,0xaa,sizeof(image)-10*512);
    /* Never the disk of the running system, not for others, not without the flag, not a mounted one. */
    assert(table(0,"GPT")==STORAGE_DENIED&&table(0,"MBR")==STORAGE_DENIED);
    groups=0;assert(table(1,"GPT")==STORAGE_DENIED);groups=1;
    assert(table(1,"APM")==STORAGE_INVALID&&table(1,"")==STORAGE_INVALID&&table(9,"GPT")==STORAGE_INVALID);
    struct StorageRequest r={.size=sizeof(r),.id=1,.index=epoch(1)};strcpy(r.info.disk.table,"GPT");assert(storage_control(STORAGE_DISK_TABLE,&r,sizeof(r))==STORAGE_INVALID);
    r.flags=STORAGE_CONFIRM_WRITE;r.index++;assert(storage_control(STORAGE_DISK_TABLE,&r,sizeof(r))==STORAGE_BUSY);
    struct Volume* v=&volumes[volume_count++];*v=(struct Volume){.fat_index=-1,.generation=disk_media_generation(1)};
    v->info=(struct StorageVolumeInfo){.id=99,.disk_id=1,.first_sector=5000,.sectors=10};strcpy(v->info.mount_path,"/mnt/live");
    assert(table(1,"GPT")==STORAGE_BUSY&&!writes);
    v->info.flags=STORAGE_PROTECTED;v->info.mount_path[0]=0;assert(table(1,"GPT")==STORAGE_DENIED&&!writes);v->info.flags=0;
    /* GPT: old contents at both ends are gone, what is between stays. */
    assert(!table(1,"GPT")&&v->retired&&!strcmp(info().table,"GPT")&&!info().table_status&&!parts_on(1));
    assert(!memcmp(image+512,"EFI PART",8)&&!memcmp(image+(SECTORS-1)*512,"EFI PART",8));
    for(u32 i=34;i<2048;i++)assert(pm_zero(image+i*512,512));
    for(u32 i=SECTORS-2048;i<SECTORS-33;i++)assert(pm_zero(image+i*512,512));
    assert(image[2048*512]==0xaa&&image[(SECTORS-2200)*512]==0xaa);
    assert(!create(2048,70000,&a)&&a.number==1&&a.id&&!strcmp(a.table,"GPT")&&a.uuid[0]&&a.sectors==70000);
    assert(!create(72048,2048,&b)&&b.number==2&&b.id!=a.id&&strcmp(a.uuid,b.uuid));
    assert(create(71000,10,&c)==STORAGE_INVALID&&create(10,10,&c)==STORAGE_INVALID&&create(SECTORS-20,10,&c)==STORAGE_INVALID&&parts_on(1)==2);
    assert(change(STORAGE_PARTITION_FORMAT,b.id,"SMALL")==STORAGE_NO_SPACE&&!change(STORAGE_PARTITION_FORMAT,a.id,"GPT FAT"));
    assert(!memcmp(image+2048*512+82,"FAT32",5)&&!memcmp(image+2048*512+71,"GPT FAT",7));
    /* What computers start from and the data of an SDOS stay, like in an MBR. */
    unsigned char* e=image+2*512;unsigned char type[16];memcpy(type,e,16);
    static struct Table t;struct TableDisk d={1,disk_media_generation(1)};struct TableIo io={&d,SECTORS,table_disk_read,table_disk_write,table_disk_flush};
    static const u8 kinds[]={PART_EFI,PART_SDFS};
    for(u32 i=0;i<2;i++){
        assert(!table_read(&io,&t));for(u32 k=0;k<TABLE_KINDS;k++)if(table_kinds[k].type==kinds[i])memcpy(t.entries,table_kinds[k].guid,16);
        assert(!table_write(&io,&t));int before=writes;
        assert(change(STORAGE_PARTITION_DELETE,a.id,"")==STORAGE_DENIED&&change(STORAGE_PARTITION_FORMAT,a.id,"X")==STORAGE_DENIED&&writes==before);
    }
    assert(!table_read(&io,&t));memcpy(t.entries,type,16);t.entries[48]=4;assert(!table_write(&io,&t));
    assert(change(STORAGE_PARTITION_DELETE,a.id,"")==STORAGE_DENIED);t.entries[48]=0;
    assert(!table_place(&t,1,4096,60000)&&!table_write(&io,&t)&&change(STORAGE_PARTITION_DELETE,a.id,"")==STORAGE_BUSY);     /* another program moved it */
    assert(!table_place(&t,1,2048,70000)&&!table_write(&io,&t));
    assert(!change(STORAGE_PARTITION_DELETE,a.id,"")&&parts_on(1)==1&&change(STORAGE_PARTITION_DELETE,a.id,"")==STORAGE_INVALID);
    assert(!create(2048,100,&a)&&a.number==1);
    /* And back to an MBR: nothing of the GPT is left. */
    assert(!table(1,"MBR")&&!parts_on(1)&&!strcmp(info().table,"MBR"));
    for(u32 i=1;i<2048;i++)assert(pm_zero(image+i*512,512));
    for(u32 i=SECTORS-2048;i<SECTORS;i++)assert(pm_zero(image+i*512,512));
    assert(!create(2048,100,&a)&&!strcmp(a.table,"MBR")&&image[446+4]==0x0c);
    struct DiskMedia media;assert(disk_get_media(1,&media));media.flags|=STORAGE_READ_ONLY;assert(disk_set_media(1,&media));assert(table(1,"GPT")==STORAGE_MEDIA_READ_ONLY);
    media.flags&=~STORAGE_READ_ONLY;assert(disk_set_media(1,&media)&&!storage_control(STORAGE_RESCAN,&(struct StorageRequest){.size=sizeof(struct StorageRequest)},sizeof(struct StorageRequest)));
    /* Only the installer may take away what computers start from, and never on its own disk. */
    for(u32 gpt=0;gpt<2;gpt++){
        installer=0;assert(!table(1,gpt?"GPT":"MBR")&&!create(2048,70000,&a));
        if(gpt){d.generation=disk_media_generation(1);assert(!table_read(&io,&t));memcpy(t.entries,table_kinds[1].guid,16);assert(!table_write(&io,&t));}
        else image[446]=0x80;
        assert(change(STORAGE_PARTITION_DELETE,a.id,"")==STORAGE_DENIED&&change(STORAGE_PARTITION_FORMAT,a.id,"X")==STORAGE_DENIED);
        installer=1;assert(!change(STORAGE_PARTITION_FORMAT,a.id,"X")&&!change(STORAGE_PARTITION_DELETE,a.id,"")&&!parts_on(1));
        assert(table(0,"GPT")==STORAGE_DENIED);
    }
    puts("PASS new partition tables, GPT create/delete/format");return 0;
}
