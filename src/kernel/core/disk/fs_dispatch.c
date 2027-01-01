#include "fs_dispatch.h"
#include "fs_driver.h"
#include "disk_driver.h"
#include "fat32.h"
#include "users.h"
#include "../users/rights.h"
#include "kernel_api.h"
#include "fs_metadata.h"
#include "storage_space.h"
#include "partition_manage.h"
#include "partition_table.h"
#include "fat32_format.h"
#include "partition_place.h"
#include "storage_crypto.h"
/* Tests link this file without SDFS and without tasks. */
extern int sdfs_set_size(const struct SdfsIo*,sdfs_u64,void*,void (*)(void*,sdfs_u64,sdfs_u64)) __attribute__((weak));
extern int kernel_module_load(const char* name,void (*print)(const char*)) __attribute__((weak));
extern int sdfs_used_pages(const struct SdfsIo*,sdfs_u8*,sdfs_u64*) __attribute__((weak));
extern void task_yield(void) __attribute__((weak));
extern u32 task_millis(void) __attribute__((weak));
extern int sdfs_data_security(unsigned,void*,usize) __attribute__((weak));
extern int storage_crypto_control(unsigned,void*,usize) __attribute__((weak));
extern int fat32_metadata(const char*,struct FsMetadata*,u32,int) __attribute__((weak));
extern int fat32_user_canonical(const char*,char*,usize,int) __attribute__((weak));
extern int fat32_list_dir_status(const char*,usize,struct FsDirEntry*) __attribute__((weak));
extern int fat32_volume_space(struct StorageSpaceRequest*) __attribute__((weak));
extern int fat32_create_file(const char*) __attribute__((weak));
extern int fat32_set_volume_label(usize,const char*) __attribute__((weak));
extern const char* fat32_mount_filesystem(usize) __attribute__((weak));
extern int fat32_forget_volume(usize) __attribute__((weak));

#define VOLUMES 64U
#define TABLES 16U
#define FILESYSTEMS 16U
struct Volume {
    struct StorageVolumeInfo info;
    int fat_index;
    const struct StorageFsDriver* driver;
    void* context;
    u32 generation;
    int retired;
};
static struct Volume volumes[VOLUMES];
static u32 volume_count,part_count,table_count,fs_count;
static u32 next_volume_id=1,next_partition_id=1;
static struct StoragePartitionInfo partitions[PARTITION_MAX_ENTRIES];
static const struct PartitionDriver* tables[TABLES];
static const struct StorageFsDriver* filesystems[FILESYSTEMS];
static int table_handles[TABLES],fs_handles[FILESYSTEMS];
static char disk_tables[DISK_MAX_DEVICES][16];
static int disk_table_status[DISK_MAX_DEVICES];
static u32 partition_generation[DISK_MAX_DEVICES];
static int initialized;
static volatile int storage_mutating;
static void mutation_leave(int* held){if(*held)__sync_lock_release(&storage_mutating);}
void storage_media_changed(u32 disk){
    for(u32 i=0;i<volume_count;i++){
        struct Volume* v=&volumes[i];
        if(v->retired||v->info.disk_id!=disk)continue;
        v->info.flags|=STORAGE_NO_MEDIA;
        if(v->info.flags&STORAGE_PROTECTED)continue;
        /* Defer driver->close until rescan: notification may be inside read(). */
        v->retired=1;v->info.mount_path[0]=0;
    }
}
void storage_required_restored(u32 disk){
    for(u32 i=0;i<volume_count;i++)if(!volumes[i].retired&&volumes[i].info.disk_id==disk&&
        (volumes[i].info.flags&STORAGE_PROTECTED)){
        volumes[i].generation=disk_media_generation(disk);
        volumes[i].info.flags&=~STORAGE_NO_MEDIA;
    }
}
static usize length(const char* s){usize n=0;while(s&&s[n])n++;return n;}
static char lower(char c){return c>='A'&&c<='Z'?c+32:c;}
static int equal(const char* a,const char* b){while(*a&&lower(*a)==lower(*b)){a++;b++;}return lower(*a)==lower(*b);}
static void copy(char* d,const char* s,usize cap){usize n=0;while(s&&s[n]&&n+1<cap){d[n]=s[n];n++;}d[n]=0;}
static int prefix(const char* p,const char* root){while(*root){if(lower(*p++)!=lower(*root++))return 0;}return !*p||*p=='/';}
static void number(char* p,u32 n){char b[12];u32 k=0;do{b[k++]=(char)('0'+n%10);n/=10;}while(n);while(k)*p++=b[--k];*p=0;}
static int metadata(const char* p){return prefix(p,"/__sdos_vol__")||prefix(p,"/sdos_vol");}
static struct Volume* find_path(const char* path,const char** local){
    if(!path)return 0;
    for(u32 i=0;i<volume_count;i++){
        struct Volume* v=&volumes[i];const char* m=v->info.mount_path;
        if(!v->retired&&v->driver&&*m&&prefix(path,m)){
            if(!disk_check_media(v->info.disk_id)||v->retired)return 0;
            usize n=length(m);*local=path[n]?path+n:"/";return v;
        }
    }return 0;
}
/* /dev: allow/NAME (rights, users_api.h), and zero and urandom, which kernel_api.c reads. */
int fs_dispatch_path(const char* path){const char* local;return path&&(equal(path,"/mnt")||right_device(path)||find_path(path,&local));}
static int device_stat(const char* path,int* directory){
    *directory=equal(path,"/dev")||equal(path,"/dev/allow");
    return *directory||right_bit(path)||equal(path,"/dev/zero")||equal(path,"/dev/urandom")?0:-1;
}
static const char right_text[]="allowed\n";
int fs_dispatch_metadata(const char* path){const char* local;return find_path(path,&local)&&metadata(local);}
int fs_dispatch_access(const char* path,u32 uid,u32 groups,int write){
    if(equal(path,"/mnt"))return write?-1:0;
    if(right_device(path)){u32 bit=right_bit(path);return write||(bit&&users_refused(bit))?STORAGE_DENIED:0;}
    const char* local;struct Volume* v=find_path(path,&local);if(!v)return 1;
    if(metadata(local)||v->generation!=disk_media_generation(v->info.disk_id))return STORAGE_DENIED;
    struct DiskMedia m;if(!disk_get_media(v->info.disk_id,&m)||(m.flags&STORAGE_NO_MEDIA))return -1;
    if(v->info.owner_uid!=0xffffffffU&&v->info.owner_uid!=uid&&!(groups&1U))return STORAGE_DENIED;
    if(write)return (v->info.flags|m.flags)&STORAGE_READ_ONLY?STORAGE_MEDIA_READ_ONLY:STORAGE_DENIED;
    return 0;
}
int fs_dispatch_stat(const char* path,usize* size,int* directory){
    if(equal(path,"/mnt")){if(size)*size=0;if(directory)*directory=1;return 0;}
    if(right_device(path)){int folder;if(device_stat(path,&folder))return -1;if(size)*size=right_bit(path)?sizeof(right_text)-1:0;if(directory)*directory=folder;return 0;}
    const char* local;struct Volume* v=find_path(path,&local);
    if(!v||metadata(local)||v->generation!=disk_media_generation(v->info.disk_id))return -1;
    struct DiskMedia media;if(!disk_get_media(v->info.disk_id,&media)||(media.flags&STORAGE_NO_MEDIA))return -1;
    return v->driver->stat(v->context,local,size,directory);
}
int fs_dispatch_list(const char* path,usize index,struct FsDirEntry* out){
    if(!out)return -1;
    if(equal(path,"/mnt")){
        for(u32 i=0;i<volume_count;i++){const char* m=volumes[i].info.mount_path;if(!prefix(m,"/mnt")||!m[4])continue;
            const char* name=m+5;if(!*name)continue;int nested=0;for(const char* p=name;*p;p++)if(*p=='/')nested=1;if(nested)continue;
            if(index--==0){*out=(struct FsDirEntry){0};copy(out->name,name,sizeof(out->name));out->is_directory=1;return 1;}
        }return 0;
    }
    if(right_device(path)){
        static const char* const names[]={"allow","zero","urandom"};int root=equal(path,"/dev");
        if(!root&&!equal(path,"/dev/allow"))return -1;
        if(index>=(root?3U:RIGHT_COUNT))return 0;
        *out=(struct FsDirEntry){0};copy(out->name,root?names[index]:right_table[index].name,sizeof(out->name));
        out->is_directory=(u8)(root&&!index);out->size=root?0:sizeof(right_text)-1;return 1;
    }
    const char* local;struct Volume* v=find_path(path,&local);if(!v||metadata(local))return -1;
    usize bytes=0;int directory=0;
    if(fs_dispatch_stat(path,&bytes,&directory)||!directory)return -1;
    for(usize raw=0;raw<1000000U;raw++){
        int rc=v->driver->list(v->context,local,raw,out);if(rc<=0)return rc;
        out->name[sizeof(out->name)-1]=0;
        if(equal(out->name,"__sdos_vol__")||equal(out->name,"sdos_vol"))continue;
        if(index--==0)return 1;
    }return -1;
}
int fs_dispatch_read(const char* path,usize offset,void* data,usize count,usize* read){
    if(read)*read=0;
    usize bytes=0;int directory=0;
    if((count&&!data)||fs_dispatch_stat(path,&bytes,&directory)||directory)return -1;
    if(offset>=bytes)return 0;
    if(count>bytes-offset)count=bytes-offset;
    if(right_device(path)){for(usize i=0;i<count;i++)((char*)data)[i]=right_text[offset+i];if(read)*read=count;return 0;}
    const char* local;struct Volume* v=find_path(path,&local);
    if(!v)return -1;
    usize received=0;int rc=v->driver->read(v->context,local,offset,data,count,&received);
    if(rc||received>count)return -1;
    if(read)*read=received;
    return 0;
}
static int occupied(const char* path,u32 except){
    if(equal(path,"/")||equal(path,"/data"))return 1;
    for(u32 i=0;i<volume_count;i++)if(i!=except&&*volumes[i].info.mount_path&&equal(path,volumes[i].info.mount_path))return 1;
    /* Do not hide a pre-existing real file or directory. */
    users_fs_internal(1);int exists=fat32_has_directory_entry("/mnt",path+5);users_fs_internal(-1);
    return exists;
}
static int default_path(u32 slot,char out[32]){
    char base[19];usize n=0;const char* s=volumes[slot].info.label;
    for(;*s&&n<sizeof(base)-1;s++){char c=*s;base[n++]=(char)((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'?c:'_');}
    if(!n){copy(base,"volume",sizeof(base));n=6;}base[n]=0;
    for(u32 suffix=1;suffix<10000;suffix++){
        copy(out,"/mnt/",32);copy(out+5,base,27);
        if(suffix>1){usize k=length(out);out[k++]='(';number(out+k,suffix);k=length(out);out[k++]=')';out[k]=0;}
        if(!occupied(out,slot))return 0;
    }return -1;
}
static int set_mount(u32 slot,const char* path,u32 uid,u32 flags){
    struct Volume* v=&volumes[slot];if(v->info.flags&STORAGE_PROTECTED)return STORAGE_DENIED;
    if(v->fat_index>=0){
        int rc=fat32_set_mount_path((usize)v->fat_index,path,flags);
        if(rc)return rc==STORAGE_MEDIA_READ_ONLY?rc:STORAGE_IO;
        v->info.flags&=~STORAGE_READ_ONLY;
    }
    copy(v->info.mount_path,path,sizeof(v->info.mount_path));v->info.owner_uid=uid;
    v->info.flags|=flags&STORAGE_READ_ONLY;return 0;
}
static void add_volume(const struct StoragePartitionInfo* p,int fat,const struct StorageFsDriver* fs,const struct StorageFsVolume* found){
    for(u32 i=0;i<volume_count;i++)if(!volumes[i].retired&&volumes[i].info.disk_id==p->disk_id&&volumes[i].info.first_sector==p->first_sector){
        volumes[i].info.partition_id=p->id;
        if(fs&&fs->close)fs->close(found->context);
        return;
    }
    u32 slot=volume_count;
    for(u32 i=0;i<volume_count;i++)if(volumes[i].retired&&!volumes[i].context){slot=i;break;}
    if(slot>=VOLUMES||!next_volume_id){if(fs&&fs->close)fs->close(found->context);return;}
    if(slot==volume_count)volume_count++;
    struct Volume* v=&volumes[slot];*v=(struct Volume){0};v->fat_index=fat;v->driver=fs;
    v->generation=disk_media_generation(p->disk_id);
    v->info.id=next_volume_id++;v->info.disk_id=p->disk_id;v->info.partition_id=p->id;
    v->info.first_sector=p->first_sector;v->info.sectors=p->sectors;v->info.flags=p->flags;v->info.owner_uid=0xffffffffU;
    struct DiskMedia m;if(disk_get_media(p->disk_id,&m))v->info.flags|=m.flags&(STORAGE_READ_ONLY|STORAGE_NO_MEDIA);
    copy(v->info.uuid,p->uuid,sizeof(v->info.uuid));
    if(fs){v->context=found->context;v->info.flags|=STORAGE_READ_ONLY|found->flags;copy(v->info.filesystem,fs->name,16);copy(v->info.label,found->label,80);if(*found->uuid)copy(v->info.uuid,found->uuid,40);}
    else {
        struct FsMountInfo info;char label[12];u32 sectors=0,flags=0;
        fat32_get_mount_info((usize)fat,&info);fat32_get_volume_label((usize)fat,label);fat32_mount_details((usize)fat,&sectors,&flags);
        if(!v->info.sectors)v->info.sectors=sectors;
        v->info.flags|=flags;
        const char* filesystem=fat32_mount_filesystem?fat32_mount_filesystem((usize)fat):"FAT32";
        copy(v->info.filesystem,filesystem?filesystem:"FAT32",16);copy(v->info.label,label,80);if(!*v->info.uuid)copy(v->info.uuid,info.part_uuid,40);
        if(equal(info.mount_path,"/")||equal(info.mount_path,"/data")){v->info.flags|=STORAGE_PROTECTED;copy(v->info.mount_path,info.mount_path,32);return;}
    }
    char path[32];if(!default_path(slot,path))(void)set_mount(slot,path,0xffffffffU,v->info.flags);
}
static void probe_volume(const struct StoragePartitionInfo* p){
    if(p->first_sector>0xffffffffULL||p->sectors>0xffffffffULL||p->first_sector+p->sectors>0x100000000ULL)return;
    for(u32 i=0;i<volume_count;i++)if(!volumes[i].retired&&volumes[i].info.disk_id==p->disk_id&&volumes[i].info.first_sector==p->first_sector){volumes[i].info.partition_id=p->id;return;}
    int fat=fat32_discover_partition(p->disk_id,(u32)p->first_sector,(u32)p->sectors,p->flags);
    if(fat>=0){add_volume(p,fat,0,0);return;}
    struct DiskMedia m;disk_get_media(p->disk_id,&m);
    struct PartitionProbe probe={sizeof(probe),p->disk_id,(m.flags&STORAGE_CAPACITY_KNOWN)?m.sectors:0,disk_read_sector};
    for(u32 i=0;i<fs_count;i++){
        struct StorageFsVolume found={0};int rc=filesystems[i]->probe(&probe,p->first_sector,p->sectors,&found);
        if(!rc){found.label[79]=found.uuid[39]=0;add_volume(p,-1,filesystems[i],&found);return;}
    }
}
static void load_drivers(const char* dir,int fs){
    struct FsDirEntry e;u32* count=fs?&fs_count:&table_count;
    for(usize n=0;*count<16&&fat32_list_dir(dir,n,&e)>0;n++){
        if(e.is_directory)continue;
        usize len=length(e.name);if(len<4||!equal(e.name+len-4,".LIB"))continue;
        char path[320];copy(path,dir,sizeof(path));usize at=length(path);path[at++]='/';copy(path+at,e.name,sizeof(path)-at);
        int handle=kernel_api_lib_open(path);if(handle<=0)continue;
        if(fs){
            const struct StorageFsDriver* (*get)(void)=kernel_api_lib_get_export(handle,"storage_fs_driver");
            const struct StorageFsDriver* d=get?get():0;
            if(d&&d->version==STORAGE_FS_ABI&&d->name&&d->probe&&d->stat&&d->list&&d->read){filesystems[*count]=d;fs_handles[(*count)++]=handle;continue;}
        }else{
            const struct PartitionDriver* (*get)(void)=kernel_api_lib_get_export(handle,"partition_driver");
            const struct PartitionDriver* d=get?get():0;
            if(d&&d->version==PARTITION_DRIVER_ABI&&d->name&&d->probe){tables[*count]=d;table_handles[(*count)++]=handle;continue;}
        }
        kernel_api_lib_close(handle);
    }
}
extern int disk_hotplug_pending(void) __attribute__((weak));
extern void disk_drivers_rescan(void) __attribute__((weak));
static int discover(void){
    struct PartitionResult* result=kernel_api_mem_alloc(sizeof(*result));if(!result)return STORAGE_LIMIT;
    int busy=0;
    for(u32 disk=0;disk<disk_get_count();disk++){
        (void)disk_refresh_media(disk);
        struct DiskMedia media;if(!disk_get_media(disk,&media))continue;
        int stale_mounted=0;
        int invalidate_partitions=partition_generation[disk]&&partition_generation[disk]!=disk_media_generation(disk);
        for(u32 v=0;v<volume_count;v++){
            struct Volume* old=&volumes[v];
            if(old->info.disk_id!=disk)continue;
            if(old->generation!=disk_media_generation(disk)){
                if(old->info.flags&STORAGE_PROTECTED){stale_mounted=1;continue;}
                if(old->fat_index>=0||disk_media_hotplug(disk)){old->retired=1;old->info.mount_path[0]=0;}
            }
            if(old->retired){
                if(old->context&&old->driver&&old->driver->close)old->driver->close(old->context);
                old->context=0;continue;
            }
            if(!old->driver)continue;
            if(*old->info.mount_path){if(old->generation!=disk_media_generation(disk))stale_mounted=1;continue;}
            if(old->driver->close)old->driver->close(old->context);
            old->context=0;old->retired=1;
        }
        if(stale_mounted){busy=1;continue;}
        if(invalidate_partitions){
            u32 n=0;for(u32 i=0;i<part_count;i++)if(partitions[i].disk_id!=disk)partitions[n++]=partitions[i];
            part_count=n;disk_tables[disk][0]=0;
        }
        partition_generation[disk]=disk_media_generation(disk);
        if(media.flags&STORAGE_NO_MEDIA){disk_table_status[disk]=STORAGE_IO;continue;}
        struct PartitionProbe probe={sizeof(probe),disk,(media.flags&STORAGE_CAPACITY_KNOWN)?media.sectors:0,disk_read_sector};
        int matched=0;disk_table_status[disk]=1;
        for(u32 t=0;t<table_count;t++){
            result->size=sizeof(*result);result->count=result->flags=0;
            int rc=tables[t]->probe(&probe,result);if(rc==1)continue;
            matched=1;copy(disk_tables[disk],tables[t]->name,16);disk_table_status[disk]=rc;
            if(rc||result->count>PARTITION_MAX_ENTRIES)break;
            for(u32 i=0;i<result->count;i++){
                struct StoragePartitionInfo p=result->entries[i];int duplicate=0;
                if(!p.sectors||p.first_sector+p.sectors<p.first_sector||(probe.sectors&&p.first_sector+p.sectors>probe.sectors)){disk_table_status[disk]=STORAGE_INVALID;continue;}
                p.disk_id=disk;p.table[15]=p.uuid[39]=p.type[39]=p.label[79]=0;
                for(u32 j=0;j<part_count;j++)if(partitions[j].disk_id==disk&&partitions[j].number==p.number){duplicate=1;break;}
                if(duplicate)continue;
                if(part_count>=PARTITION_MAX_ENTRIES){disk_table_status[disk]=STORAGE_LIMIT;break;}
                if(!next_partition_id){disk_table_status[disk]=STORAGE_LIMIT;break;}
                p.id=next_partition_id++;p.flags|=media.flags&(STORAGE_READ_ONLY|STORAGE_NO_MEDIA);
                if(p.first_sector>0xffffffffULL||p.sectors>0xffffffffULL||p.first_sector+p.sectors>0x100000000ULL)p.flags|=STORAGE_UNSUPPORTED_LBA;
                partitions[part_count++]=p;probe_volume(&p);
            }break;
        }
        if(!matched){struct StoragePartitionInfo whole={0};whole.disk_id=disk;whole.sectors=probe.sectors;whole.flags=media.flags;probe_volume(&whole);}
    }
    kernel_api_mem_free(result);return busy?STORAGE_BUSY:0;
}
static int rescan(void){
    if(disk_drivers_rescan)disk_drivers_rescan();
    return discover();
}
/* A USB disk that was plugged in appears by itself as soon as a program lists the disks. */
static void look_for_new_disks(void){
    if(!initialized||!disk_hotplug_pending||__sync_lock_test_and_set(&storage_mutating,1))return;
    if(disk_hotplug_pending())(void)rescan();
    __sync_lock_release(&storage_mutating);
}
void storage_init(void (*print)(const char*)){
    if(initialized)return;
    initialized=1;
    /* Keep boot-selected system/data identities; never reselect by labels here. */
    for(usize i=0;i<fat32_get_mount_count();i++){
        struct FsMountInfo info;if(!fat32_get_mount_info(i,&info))continue;
        struct StoragePartitionInfo p={0};p.disk_id=info.disk_id;p.first_sector=info.partition_start_lba;
        copy(p.uuid,info.part_uuid,sizeof(p.uuid));add_volume(&p,(int)i,0,0);
    }
    load_drivers("/SDOS/DRIVERS/PARTITION",0);load_drivers("/SDOS/DRIVERS/FS",1);
    int rc=discover();if(print)print(rc?"STORAGE: discovery incomplete.\n":"STORAGE: partition/volume discovery ready.\n");
}
static u32 disk_usage(u32 disk){
    u32 flags=0;
    for(u32 i=0;i<volume_count;i++){
        const struct Volume* v=&volumes[i];
        if(v->info.disk_id!=disk)continue;
        /* A retired required volume still protects its original disk. */
        flags|=v->info.flags&STORAGE_PROTECTED;
        if(!v->retired&&*v->info.mount_path)flags|=STORAGE_IN_USE;
    }
    /* Include boot/filesystem mounts not published in the bounded registry. */
    for(usize i=0;i<fat32_get_mount_count();i++){
        struct FsMountInfo m;
        if(!fat32_get_mount_info(i,&m)||m.disk_id!=disk)continue;
        if(equal(m.mount_path,"/")||equal(m.mount_path,"/data"))flags|=STORAGE_PROTECTED;
        if(*m.mount_path)flags|=STORAGE_IN_USE;
    }
    return flags;
}
/* A length of 0 means unknown: up to the end of the disk. */
static int extents_meet(unsigned long long a,unsigned long long an,unsigned long long b,unsigned long long bn){
    return (!an||b<a||b-a<an)&&(!bn||a<b||a-b<bn);
}
/* Like disk_usage, for what lies in one range of the disk. Partitions next to the
   system and data partitions may change; those two never. */
static u32 extent_usage(u32 disk,unsigned long long first,unsigned long long count){
    u32 flags=0;
    for(u32 i=0;i<volume_count;i++){
        const struct Volume* v=&volumes[i];
        if(v->info.disk_id!=disk||!extents_meet(first,count,v->info.first_sector,v->info.sectors))continue;
        flags|=v->info.flags&STORAGE_PROTECTED;
        if(!v->retired&&*v->info.mount_path)flags|=STORAGE_IN_USE;
    }
    for(usize i=0;i<fat32_get_mount_count();i++){
        struct FsMountInfo m;u32 sectors=0,ignored=0;
        if(!fat32_get_mount_info(i,&m)||m.disk_id!=disk)continue;
        fat32_mount_details(i,&sectors,&ignored);
        if(!extents_meet(first,count,m.partition_start_lba,sectors))continue;
        if(equal(m.mount_path,"/")||equal(m.mount_path,"/data"))flags|=STORAGE_PROTECTED;
        if(*m.mount_path)flags|=STORAGE_IN_USE;
    }
    return flags;
}
static int mutation_extent(u32 disk,u32 generation,unsigned long long first,unsigned long long count){
    if(disk>=disk_get_count())return STORAGE_INVALID;
    u32 usage=extent_usage(disk,first,count);
    if(usage&STORAGE_PROTECTED)return STORAGE_DENIED;
    if(usage&STORAGE_IN_USE)return STORAGE_BUSY;
    struct DiskMedia media;
    if(!disk_check_media(disk)||!disk_get_media(disk,&media)||(media.flags&STORAGE_NO_MEDIA))return STORAGE_IO;
    if(generation!=disk_media_generation(disk))return STORAGE_BUSY;
    if(media.flags&STORAGE_PROTECTED)return STORAGE_DENIED;
    if(media.flags&STORAGE_READ_ONLY)return STORAGE_MEDIA_READ_ONLY;
    return STORAGE_OK;
}
extern int disk_installer(void) __attribute__((weak));
/* Only an installer (INSTALLER=1) may also delete and format what computers start from and the data
   of an SDOS. The disk it runs from is protected like every other system disk. */
static int installing(void){return disk_installer&&disk_installer();}
extern void kernel_api_random(void* out,usize size) __attribute__((weak));
/* A partition table as partition_table.h wants it; the caller has checked the disk. */
struct TableDisk {u32 disk,generation;};
static int table_ready(const struct TableDisk* d){return d->generation==disk_media_generation(d->disk);}
static int table_disk_read(void* c,u32 at,u32 count,void* data){const struct TableDisk* d=c;return table_ready(d)&&disk_read_sectors(d->disk,at,count,data);}
static int table_disk_write(void* c,u32 at,u32 count,const void* data){const struct TableDisk* d=c;return table_ready(d)&&disk_write_sectors(d->disk,at,count,data);}
static int table_disk_flush(void* c){const struct TableDisk* d=c;return !disk_flush_supported(d->disk)||disk_flush(d->disk);}
static int table_result(int rc){
    return rc==TABLE_OK?STORAGE_OK:rc==TABLE_IO?STORAGE_IO:rc==TABLE_FULL?STORAGE_LIMIT:rc==TABLE_TAKEN?STORAGE_INVALID:STORAGE_UNSUPPORTED;
}
static int table_open(struct TableDisk* d,struct TableIo* io,struct Table** t){
    struct DiskMedia media;
    if(!disk_get_media(d->disk,&media)||!(media.flags&STORAGE_CAPACITY_KNOWN)||media.native_sector_bytes!=512)return STORAGE_UNSUPPORTED;
    *io=(struct TableIo){d,media.sectors,table_disk_read,table_disk_write,table_disk_flush};
    *t=kernel_api_mem_alloc(sizeof(**t));return *t?STORAGE_OK:STORAGE_LIMIT;
}
/* The entry as the reader of this kind of table shows it. */
static int read_entry(u32 disk,const char* table,u32 number,struct StoragePartitionInfo* out){
    struct PartitionResult* result=kernel_api_mem_alloc(sizeof(*result));if(!result)return 0;
    struct DiskMedia media;int found=0;
    if(disk_get_media(disk,&media))for(u32 t=0;t<table_count;t++){
        struct PartitionProbe probe={sizeof(probe),disk,media.sectors,disk_read_sector};
        if(!equal(tables[t]->name,table))continue;
        result->size=sizeof(*result);result->count=result->flags=0;
        if(!tables[t]->probe(&probe,result)&&result->count<=PARTITION_MAX_ENTRIES)
            for(u32 i=0;i<result->count;i++)if(result->entries[i].number==number){*out=result->entries[i];found=1;}
    }
    kernel_api_mem_free(result);if(!found)return 0;
    out->disk_id=disk;out->table[15]=out->uuid[39]=out->type[39]=out->label[79]=0;return 1;
}
static int create_gpt(struct StorageRequest* r){
    struct TableDisk d={r->id,r->index};struct TableIo io;struct Table* t;u8 random[16];u32 number=0;
    if(!kernel_api_random)return STORAGE_UNSUPPORTED;
    kernel_api_random(random,sizeof(random));
    int rc=table_open(&d,&io,&t);if(rc)return rc;
    rc=table_read(&io,t);
    if(!rc&&t->kind!=TABLE_GPT)rc=TABLE_UNSUPPORTED;
    if(!rc)rc=table_add(t,r->info.partition.first_sector,r->info.partition.sectors,PART_FAT32,0,random,&number);
    if(!rc)rc=table_write(&io,t);
    kernel_api_mem_free(t);if(rc)return table_result(rc);
    struct StoragePartitionInfo added={0};
    if(!read_entry(r->id,"GPT",number,&added))return STORAGE_IO;
    added.id=next_partition_id++;partitions[part_count++]=added;r->info.partition=added;
    return STORAGE_OK;
}
/* The entry must still be the partition the caller means, and neither one that computers start
   from nor the data of an SDOS. */
static int check_gpt(const struct StoragePartitionInfo* p,struct TableDisk* d,struct TableIo* io,struct Table** t){
    struct TablePart part;int rc=table_open(d,io,t);if(rc)return rc;
    rc=table_result(table_read(io,*t));
    if(!rc&&((*t)->kind!=TABLE_GPT||!table_part(*t,p->number,&part)||part.first!=p->first_sector||part.sectors!=p->sectors))rc=STORAGE_BUSY;
    if(!rc&&!installing()&&(part.active||part.type==PART_EFI||part.type==PART_SDFS))rc=STORAGE_DENIED;
    return rc;
}
static int create_partition(struct StorageRequest* r){
    if(r->flags!=STORAGE_CONFIRM_WRITE||r->id>=disk_get_count())return STORAGE_INVALID;
    const struct StoragePartitionInfo* p=&r->info.partition;
    if(p->type[0]!='0'||lower(p->type[1])!='c'||p->type[2])return STORAGE_UNSUPPORTED;
    u32 generation=r->index,number=0;
    if(!generation)return STORAGE_INVALID;
    if(!p->sectors)return STORAGE_INVALID;
    int rc=mutation_extent(r->id,generation,p->first_sector,p->sectors);if(rc)return rc;
    if(partition_generation[r->id]!=generation)return STORAGE_BUSY;
    if(part_count>=PARTITION_MAX_ENTRIES||!next_partition_id)return STORAGE_LIMIT;
    if(disk_table_status[r->id]<0)return STORAGE_UNSUPPORTED;
    if(equal(disk_tables[r->id],"GPT"))return create_gpt(r);
    if(*disk_tables[r->id]&&!equal(disk_tables[r->id],"MBR"))return STORAGE_UNSUPPORTED;
    /* Require the table reader before committing a layout we cannot expose. */
    int have_mbr=0;for(u32 t=0;t<table_count;t++)if(equal(tables[t]->name,"MBR"))have_mbr=1;
    if(!have_mbr)return STORAGE_UNSUPPORTED;
    rc=partition_create_mbr(r->id,generation,p->first_sector,p->sectors,&number);
    if(rc)return rc;
    /* Add only the new entry. Do not rescan/probe/automount old filesystem data
       inside the unformatted extent, or alter existing partition identities. */
    struct StoragePartitionInfo added={0};
    added.id=next_partition_id++;added.disk_id=r->id;added.number=number;
    added.first_sector=p->first_sector;added.sectors=p->sectors;
    copy(added.table,"MBR",sizeof(added.table));copy(added.type,"0c",sizeof(added.type));
    partitions[part_count++]=added;
    copy(disk_tables[r->id],"MBR",16);disk_table_status[r->id]=STORAGE_OK;
    partition_generation[r->id]=generation;r->info.partition=added;
    return STORAGE_OK;
}
/* STORAGE_DISK_CLEAR, _READ and _WRITE: see storage_api.h. */
static int clear_disk(u32 disk){
    for(u32 i=0;i<volume_count;i++){
        struct Volume* v=&volumes[i];
        if(v->retired||v->info.disk_id!=disk)continue;
        if(v->fat_index>=0){
            (void)fat32_set_mount_path((usize)v->fat_index,"",0);
            if(!fat32_forget_volume||fat32_forget_volume((usize)v->fat_index))return STORAGE_BUSY;
        }else if(v->context&&v->driver&&v->driver->close)v->driver->close(v->context);
        v->context=0;v->info.mount_path[0]=0;v->retired=1;
    }
    u32 n=0;for(u32 i=0;i<part_count;i++)if(partitions[i].disk_id!=disk)partitions[n++]=partitions[i];
    part_count=n;disk_tables[disk][0]=0;disk_table_status[disk]=1;
    return STORAGE_OK;
}
/* Everything before the first partition and the last MiB become zero first: old tables and boot
   sectors must not come back. */
static int new_table(struct StorageRequest* r){
    u32 disk=r->id,generation=r->index;int gpt=equal(r->info.disk.table,"GPT");u8 random[16];
    if(r->flags!=STORAGE_CONFIRM_WRITE||disk>=disk_get_count()||!generation||(!gpt&&!equal(r->info.disk.table,"MBR")))return STORAGE_INVALID;
    if(!kernel_api_random)return STORAGE_UNSUPPORTED;
    int rc=mutation_extent(disk,generation,0,0);if(rc)return rc;
    if(partition_generation[disk]!=generation)return STORAGE_BUSY;
    struct TableDisk d={disk,generation};struct TableIo io;struct Table* t;
    rc=table_open(&d,&io,&t);if(rc)return rc;
    kernel_api_random(random,sizeof(random));
    rc=table_result(table_new(t,gpt?TABLE_GPT:TABLE_MBR,io.sectors,random));
    u8* zeros=rc?0:kernel_api_mem_alloc(DISK_BATCH_SECTORS*512U);if(!rc&&!zeros)rc=STORAGE_LIMIT;
    if(!rc)rc=clear_disk(disk);
    if(!rc){
        for(u32 i=0;i<DISK_BATCH_SECTORS*512U;i++)zeros[i]=0;
        unsigned long long end=t->sectors,at=0;
        while(at<end&&!rc){
            u32 part=end-at<DISK_BATCH_SECTORS?(u32)(end-at):DISK_BATCH_SECTORS;
            if(!table_disk_write(&d,(u32)at,part,zeros))rc=STORAGE_IO;
            at+=part;if(at==2048U&&end>4096U)at=(end-2048U)&~(unsigned long long)(DISK_BATCH_SECTORS-1U);
        }
        if(!rc)rc=table_result(table_write(&io,t));
        if(!rc){copy(disk_tables[disk],gpt?"GPT":"MBR",16);disk_table_status[disk]=STORAGE_OK;}
    }
    if(zeros)kernel_api_mem_free(zeros);
    kernel_api_mem_free(t);return rc;
}
static int raw_disk(unsigned operation,const struct StorageRawRequest* request){
    const struct StorageRawRequest r=*request;
    if(!installing())return STORAGE_UNSUPPORTED;
    u32 uid=0,groups=0;if(!users_identity(&uid,&groups)||!(groups&1U))return STORAGE_DENIED;
    if(r.size!=sizeof(r)||r.reserved||r.disk>=disk_get_count()||
       r.flags!=(operation==STORAGE_DISK_READ?0:STORAGE_CONFIRM_WRITE))return STORAGE_INVALID;
    int held __attribute__((cleanup(mutation_leave)))=0;
    if(__sync_lock_test_and_set(&storage_mutating,1))return STORAGE_BUSY;
    held=1;
    if(disk_usage(r.disk)&STORAGE_PROTECTED)return STORAGE_DENIED;
    if(operation==STORAGE_DISK_CLEAR){int rc=clear_disk(r.disk);if(rc)return rc;}
    int rc=mutation_extent(r.disk,r.generation,0,0);
    /* Reading harms nobody. */
    if(rc==STORAGE_BUSY&&operation==STORAGE_DISK_READ&&r.generation==disk_media_generation(r.disk))rc=STORAGE_OK;
    if(rc&&!(rc==STORAGE_MEDIA_READ_ONLY&&operation==STORAGE_DISK_READ))return rc;
    struct DiskMedia media;
    if(!disk_get_media(r.disk,&media)||!(media.flags&STORAGE_CAPACITY_KNOWN)||media.native_sector_bytes!=512)return STORAGE_UNSUPPORTED;
    if(operation==STORAGE_DISK_CLEAR)return STORAGE_OK;
    if(!r.count){
        if(operation!=STORAGE_DISK_WRITE)return STORAGE_OK;
        return !disk_flush_supported(r.disk)?STORAGE_UNSUPPORTED:disk_flush(r.disk)?STORAGE_OK:STORAGE_IO;
    }
    if(!r.data||r.count>65536U||r.sector>=media.sectors||r.count>media.sectors-r.sector||r.sector+r.count>0x100000000ULL)return STORAGE_INVALID;
    for(u32 done=0;done<r.count;){
        u32 part=r.count-done<DISK_BATCH_SECTORS?r.count-done:DISK_BATCH_SECTORS,at=(u32)r.sector+done;
        u8* data=(u8*)r.data+(usize)done*512U;
        if(!(operation==STORAGE_DISK_READ?disk_read_sectors(r.disk,at,part,data):disk_write_sectors(r.disk,at,part,data)))return STORAGE_IO;
        done+=part;
    }
    return STORAGE_OK;
}
static int fat_label(const char* s,usize cap){
    usize n=0;while(n<cap&&s[n])n++;
    if(!n||n>11||s[0]==' '||s[n-1]==' ')return 0;
    for(usize i=0;i<n;i++){
        if((u8)s[i]<32||(u8)s[i]>=127)return 0;
        for(const char* bad="\"*+,./:;<=>?[\\]|";*bad;bad++)if(s[i]==*bad)return 0;
    }
    return 1;
}
/* The volumes there are gone for SDOS, not from the disk. */
static int forget_volumes(u32 disk,unsigned long long first,unsigned long long count){
    for(u32 i=0;i<volume_count;i++){
        struct Volume* v=&volumes[i];
        if(v->retired||v->info.disk_id!=disk||!extents_meet(first,count,v->info.first_sector,v->info.sectors))continue;
        if(v->fat_index>=0&&(!fat32_forget_volume||fat32_forget_volume((usize)v->fat_index)))return STORAGE_IO;
        if(v->context&&v->driver&&v->driver->close)v->driver->close(v->context);
        v->context=0;v->retired=1;
    }
    return STORAGE_OK;
}
/* STORAGE_PARTITION_PLACE. A task inside a kernel call is not ended, so this finishes even if its
   program is closed; it gives way to the others every few ms. */
static struct {const char* what;u32 percent,partition;} placing;
int storage_placing(void){return placing.partition!=0;}
struct PlaceDisk {struct TableDisk disk;struct TableIo io;struct Table* table;struct StoragePartitionInfo* p;u32 rested;int written;};
static void place_rest(struct PlaceDisk* d){
    if(!task_yield||!task_millis||task_millis()-d->rested<20U)return;
    task_yield();d->rested=task_millis();
}
static int place_disk_read(void* c,u32 at,u32 count,void* data){struct PlaceDisk* d=c;place_rest(d);return table_disk_read(&d->disk,at,count,data);}
static int place_disk_write(void* c,u32 at,u32 count,const void* data){struct PlaceDisk* d=c;place_rest(d);d->written=1;return table_disk_write(&d->disk,at,count,data);}
static int place_disk_flush(void* c){return table_disk_flush(&((struct PlaceDisk*)c)->disk);}
static void* place_alloc(void* c,usize size){(void)c;return kernel_api_mem_alloc(size);}
static void place_free(void* c,void* data){(void)c;kernel_api_mem_free(data);}
static int place_table(void* c,u32 first,u32 sectors){
    struct PlaceDisk* d=c;d->written=1;
    if(table_place(d->table,d->p->number,first,sectors)||table_write(&d->io,d->table))return 0;
    d->p->first_sector=first;d->p->sectors=sectors;return 1;
}
static void place_progress(void* c,const char* what,u32 percent){(void)c;placing.what=what;placing.percent=percent;}
static int place_partition(struct StorageRequest* r){
    unsigned long long first=r->info.partition.first_sector,sectors=r->info.partition.sectors;
    if(r->flags!=STORAGE_CONFIRM_WRITE||!r->id||!first||!sectors||first>0xffffffffULL||sectors>0xffffffffULL||first+sectors>0x100000000ULL)return STORAGE_INVALID;
    u32 at=0;while(at<part_count&&partitions[at].id!=r->id)at++;
    if(at==part_count)return STORAGE_INVALID;
    struct StoragePartitionInfo* p=&partitions[at];u32 disk=p->disk_id,generation=r->index;
    if(!generation||partition_generation[disk]!=generation)return STORAGE_BUSY;
    if((p->flags&STORAGE_UNSUPPORTED_LBA)||!sdfs_set_size||!sdfs_used_pages)return STORAGE_UNSUPPORTED;
    int rc=mutation_extent(disk,generation,p->first_sector,p->sectors);if(!rc)rc=mutation_extent(disk,generation,first,sectors);
    if(rc)return rc;
    /* SDOS without an SDFS volume of its own runs without the module. If it is missing, its functions
       say that SDFS is not supported, and FAT32 can still be moved. */
    if(kernel_module_load)(void)kernel_module_load("SDFS",0);
    struct PlaceDisk d={.disk={disk,generation},.p=p};struct TablePart part;
    rc=table_open(&d.disk,&d.io,&d.table);if(rc)return rc;
    rc=table_result(table_read(&d.io,d.table));
    if(!rc&&!table_part(d.table,p->number,&part))rc=STORAGE_UNSUPPORTED;      /* logical ones of an MBR too */
    if(!rc&&(part.first!=p->first_sector||part.sectors!=p->sectors||!equal(p->table,d.table->kind==TABLE_GPT?"GPT":"MBR")))rc=STORAGE_BUSY;
    if(!rc&&(part.active||part.type==PART_EFI)&&(!installing()||first!=part.first))rc=STORAGE_DENIED;
    if(!rc&&((first==part.first&&sectors==part.sectors)||!table_free(d.table,first,sectors,p->number)))rc=STORAGE_INVALID;
    if(!rc)rc=forget_volumes(disk,p->first_sector,p->sectors);
    if(!rc){
        const struct PlaceIo io={&d,place_disk_read,place_disk_write,place_disk_flush,place_alloc,place_free,place_table,place_progress};
        place_progress(0,"Checking the files",0);placing.partition=p->id;
        rc=partition_place(&io,(u32)part.first,(u32)part.sectors,(u32)first,(u32)sectors);
        placing.partition=0;
        rc=rc==PLACE_OK?STORAGE_OK:rc==PLACE_IO?STORAGE_IO:rc==PLACE_SMALL?STORAGE_NO_SPACE:rc==PLACE_DAMAGED?STORAGE_DAMAGED:rc==PLACE_MEMORY?STORAGE_LIMIT:STORAGE_UNSUPPORTED;
        /* Half of a volume is not mounted: writing to it would make it worse. */
        if(!rc||!d.written){struct StoragePartitionInfo now=*p;probe_volume(&now);}
        r->info.partition=*p;
    }
    kernel_api_mem_free(d.table);return rc;
}
/* Delete or format one partition that is neither mounted, bootable nor data. */
static int change_partition(struct StorageRequest* r,int format){
    if(r->flags!=STORAGE_CONFIRM_WRITE||!r->id)return STORAGE_INVALID;
    if(format&&!fat_label(r->info.partition.label,sizeof(r->info.partition.label)))return STORAGE_INVALID;
    u32 at=0;while(at<part_count&&partitions[at].id!=r->id)at++;
    if(at==part_count)return STORAGE_INVALID;
    struct StoragePartitionInfo p=partitions[at];u32 disk=p.disk_id,generation=r->index;
    if(!generation||partition_generation[disk]!=generation)return STORAGE_BUSY;
    int rc=mutation_extent(disk,generation,p.first_sector,p.sectors);if(rc)return rc;
    int gpt=equal(p.table,"GPT");struct TableDisk d={disk,generation};struct TableIo io;struct Table* t=0;
    if((!gpt&&!equal(p.table,"MBR"))||(p.flags&STORAGE_UNSUPPORTED_LBA))return STORAGE_UNSUPPORTED;
    if(gpt){
        rc=check_gpt(&p,&d,&io,&t);struct TablePart part;
        if(!rc&&format&&(!table_part(t,p.number,&part)||(part.type!=PART_FAT32&&part.type!=PART_EFI)))rc=STORAGE_UNSUPPORTED;
        if(rc){if(t)kernel_api_mem_free(t);return rc;}
    }else{
        u8 mbr[512];rc=partition_check_mbr(disk,generation,p.number,p.first_sector,p.sectors,mbr,installing());if(rc)return rc;
        if(format&&!equal(p.type,"0c")&&!equal(p.type,"0b"))return STORAGE_UNSUPPORTED;
    }
    u8* work=format?kernel_api_mem_alloc(DISK_BATCH_SECTORS*512U):0;if(format&&!work){if(t)kernel_api_mem_free(t);return STORAGE_LIMIT;}
    /* The volumes in it are gone from here on, whatever happens next. */
    rc=forget_volumes(disk,p.first_sector,p.sectors);
    if(!rc&&!format){
        if(gpt){table_remove(t,p.number);rc=table_result(table_write(&io,t));}
        else rc=partition_delete_mbr(disk,generation,p.number,p.first_sector,p.sectors,installing());
        if(!rc){part_count--;for(u32 i=at;i<part_count;i++)partitions[i]=partitions[i+1];}
    }else if(!rc)rc=fat32_format_extent(disk,generation,(u32)p.first_sector,(u32)p.sectors,r->info.partition.label,work);
    if(work)kernel_api_mem_free(work);
    if(t)kernel_api_mem_free(t);
    if(!rc&&format)probe_volume(&p); /* Mounts it under /mnt. */
    if(!rc)r->info.partition=p;
    return rc;
}
static int rename_volume(struct StorageRequest* r,struct Volume* v){
    if(r->flags!=STORAGE_CONFIRM_WRITE)return STORAGE_INVALID;
    if(!fat_label(r->info.volume.label,sizeof(r->info.volume.label)))return STORAGE_INVALID;
    int rc=mutation_extent(v->info.disk_id,v->generation,v->info.first_sector,v->info.sectors);if(rc)return rc;
    if(v->info.flags&STORAGE_PROTECTED)return STORAGE_DENIED;
    if(v->info.flags&STORAGE_READ_ONLY)return STORAGE_MEDIA_READ_ONLY;
    if(v->fat_index<0||!fat32_set_volume_label)return STORAGE_UNSUPPORTED;
    rc=fat32_set_volume_label((usize)v->fat_index,r->info.volume.label);
    if(rc)return rc;
    char label[12]={0};
    if(fat32_get_volume_label((usize)v->fat_index,label))return STORAGE_IO;
    label[11]=0;copy(v->info.label,label,sizeof(v->info.label));r->info.volume=v->info;
    return STORAGE_OK;
}
int storage_control(u32 operation,void* data,usize size){
    if(operation>=STORAGE_CRYPTO_INFO&&operation<=STORAGE_CRYPTO_GET_PROGRESS)
        return storage_crypto_control?storage_crypto_control(operation,data,size):STORAGE_UNSUPPORTED;
    if(operation==STORAGE_DATA_SECURITY||operation==STORAGE_DATA_REKEY)
        return sdfs_data_security?sdfs_data_security(operation,data,size):STORAGE_UNSUPPORTED;
    if(operation==STORAGE_READER) {
        if(!data||size!=sizeof(struct StorageReaderRequest))return STORAGE_INVALID;
        return disk_reader_info(data);
    }
    if(operation==STORAGE_FS_CREATE) {
        if(!data||size!=sizeof(struct FsCreateRequest))return STORAGE_INVALID;
        struct FsCreateRequest* r=data;
        if(r->size!=sizeof(*r))return STORAGE_INVALID;
        usize n=0;while(n<sizeof(r->path)&&r->path[n])n++;
        if(!n||n==sizeof(r->path))return STORAGE_INVALID;
        return fat32_create_file?fat32_create_file(r->path):STORAGE_UNSUPPORTED;
    }
    if(operation==STORAGE_VOLUME_SPACE) {
        if(!data||size!=sizeof(struct StorageSpaceRequest))return STORAGE_INVALID;
        struct StorageSpaceRequest* r=data;
        r->flags=0;r->total_bytes=r->used_bytes=r->free_bytes=0;
        usize n=0;while(n<sizeof(r->mount_path)&&r->mount_path[n])n++;
        if(r->size!=sizeof(*r)||!n||n==sizeof(r->mount_path)||r->mount_path[0]!='/')return STORAGE_INVALID;
        for(u32 i=0;i<volume_count;i++) {
            struct Volume* v=&volumes[i];
            if(v->retired||!v->driver||!*v->info.mount_path||!equal(r->mount_path,v->info.mount_path))continue;
            u32 uid=0,groups=0;
            if(!users_identity(&uid,&groups)||
               (v->info.owner_uid!=0xffffffffU&&v->info.owner_uid!=uid&&!(groups&1U)))return STORAGE_DENIED;
            r->flags=v->info.flags&STORAGE_READ_ONLY;
            struct DiskMedia media;
            if(!disk_check_media(v->info.disk_id)||v->retired||
               v->generation!=disk_media_generation(v->info.disk_id)||
               !disk_get_media(v->info.disk_id,&media)||(media.flags&STORAGE_NO_MEDIA)){
                r->flags|=STORAGE_NO_MEDIA;return STORAGE_IO;
            }
            r->flags|=media.flags&STORAGE_READ_ONLY;
            /* The external-driver ABI has no allocation counts. Partition
               size and read-only status do not establish used/free space. */
            return STORAGE_UNSUPPORTED;
        }
        return fat32_volume_space?fat32_volume_space(r):STORAGE_UNSUPPORTED;
    }
    if(operation==STORAGE_FS_READ_DIR) {
        if(!data||size!=sizeof(struct FsReadDirRequest))return STORAGE_INVALID;
        struct FsReadDirRequest* r=data;
        if(r->size!=sizeof(*r))return STORAGE_INVALID;
        usize n=0;while(n<sizeof(r->path)&&r->path[n])n++;
        if(!n||n==sizeof(r->path))return STORAGE_INVALID;
        r->entry=(struct FsDirEntry){0};
        return fat32_list_dir_status?fat32_list_dir_status(r->path,r->index,&r->entry):STORAGE_UNSUPPORTED;
    }
    if(operation==STORAGE_FS_CANONICAL) {
        if(!data||size!=sizeof(struct FsCanonicalRequest))return STORAGE_INVALID;
        struct FsCanonicalRequest* r=data;
        if(r->size!=sizeof(*r)||r->write_access>1)return STORAGE_INVALID;
        usize n=0;while(n<sizeof(r->path)&&r->path[n])n++;
        if(!n||n==sizeof(r->path))return STORAGE_INVALID;
        r->resolved[0]=0;
        if(!fat32_user_canonical)return STORAGE_UNSUPPORTED;
        return fat32_user_canonical(r->path,r->resolved,sizeof(r->resolved),r->write_access);
    }
    if(operation==STORAGE_FS_METADATA_GET||operation==STORAGE_FS_METADATA_SET) {
        if(!data||size!=sizeof(struct FsMetadataRequest))return STORAGE_INVALID;
        struct FsMetadataRequest* request=data;
        if(request->size!=sizeof(*request)||request->fields&~FS_META_ALL)return STORAGE_INVALID;
        usize n=0;while(n<sizeof(request->path)&&request->path[n])n++;
        if(!n||n==sizeof(request->path))return STORAGE_INVALID;
        if(!fat32_metadata)return STORAGE_UNSUPPORTED;
        /* Path permissions are checked inside FAT, not the superadmin-only
           disk/partition-management branch below. */
        return fat32_metadata(request->path,&request->info,request->fields,operation==STORAGE_FS_METADATA_SET);
    }
    if(operation>=STORAGE_DISK_CLEAR&&operation<=STORAGE_DISK_WRITE)
        return data&&size==sizeof(struct StorageRawRequest)?raw_disk(operation,data):STORAGE_INVALID;
    if(!data||size!=sizeof(struct StorageRequest))return STORAGE_INVALID;
    struct StorageRequest* r=data;if(r->size!=sizeof(*r))return STORAGE_INVALID;
    if(operation==STORAGE_DISKS){
        if(!r->index)look_for_new_disks();
        if(r->index>=disk_get_count())return STORAGE_END;
        (void)disk_check_media(r->index);
        if(!disk_get_info(r->index,&r->info.disk))return STORAGE_IO;
        r->info.disk.flags|=disk_usage(r->index);
        r->flags=disk_media_generation(r->index);
        copy(r->info.disk.table,disk_tables[r->index],16);r->info.disk.table_status=disk_table_status[r->index];return 0;
    }
    if(operation==STORAGE_PARTITIONS){if(r->index>=part_count)return STORAGE_END;r->info.partition=partitions[r->index];return 0;}
    if(operation==STORAGE_VOLUMES){
        if(!r->index)look_for_new_disks();
        for(u32 disk=0;disk<disk_get_count();disk++)if(disk_media_hotplug(disk))(void)disk_check_media(disk);
        u32 index=0,slot=volume_count;
        for(u32 i=0;i<volume_count;i++)if(!volumes[i].retired&&index++==r->index){slot=i;break;}
        if(slot==volume_count)return STORAGE_END;
        r->info.volume=volumes[slot].info;
        struct DiskMedia media;if(disk_get_media(r->info.volume.disk_id,&media))r->info.volume.flags|=media.flags;
        if(volumes[slot].generation!=disk_media_generation(r->info.volume.disk_id))r->info.volume.flags|=STORAGE_NO_MEDIA;
        return 0;
    }
    u32 uid=0,groups=0;if(!users_identity(&uid,&groups)||!(groups&1U))return STORAGE_DENIED;
    if(operation==STORAGE_PLACE_PROGRESS){
        if(!placing.partition)return STORAGE_END;
        r->id=placing.partition;r->index=placing.percent;copy(r->info.partition.label,placing.what,sizeof(r->info.partition.label));return STORAGE_OK;
    }
    int held __attribute__((cleanup(mutation_leave)))=0;
    if(__sync_lock_test_and_set(&storage_mutating,1))return STORAGE_BUSY;
    held=1;
    /* I/O may yield: never continue validating a caller-owned mutable request. */
    struct StorageRequest snapshot=*r;struct StorageRequest* output=r;r=&snapshot;
    if(operation==STORAGE_RESCAN)return rescan();
    if(operation==STORAGE_PARTITION_CREATE){
        int rc=create_partition(r);if(!rc)output->info=r->info;return rc;
    }
    if(operation==STORAGE_PARTITION_DELETE||operation==STORAGE_PARTITION_FORMAT){
        int rc=change_partition(r,operation==STORAGE_PARTITION_FORMAT);if(!rc)output->info=r->info;return rc;
    }
    if(operation==STORAGE_DISK_TABLE)return new_table(r);
    if(operation==STORAGE_PARTITION_PLACE){int rc=place_partition(r);if(!rc)output->info=r->info;return rc;}
    u32 slot=volume_count;
    for(u32 i=0;i<volume_count;i++)if(!volumes[i].retired&&volumes[i].info.id==r->id){slot=i;break;}
    if(!r->id||slot==volume_count)return STORAGE_INVALID;
    if(operation==STORAGE_VOLUME_RENAME){
        int rc=rename_volume(r,&volumes[slot]);if(!rc)output->info=r->info;return rc;
    }
    if(operation==STORAGE_UNMOUNT)return set_mount(slot,"",uid,0);
    if(operation!=STORAGE_MOUNT)return STORAGE_INVALID;
    if(!disk_check_media(volumes[slot].info.disk_id)||volumes[slot].retired)return STORAGE_IO;
    if(volumes[slot].generation!=disk_media_generation(volumes[slot].info.disk_id))return STORAGE_BUSY;
    struct DiskMedia media;if(!disk_get_media(volumes[slot].info.disk_id,&media)||(media.flags&STORAGE_NO_MEDIA))return STORAGE_IO;
    if(r->path[31]||r->flags&~STORAGE_READ_ONLY)return STORAGE_INVALID;
    char path[32];copy(path,r->path,sizeof(path));if(!*path&&default_path(slot,path))return STORAGE_LIMIT;
    /* A flat /mnt namespace prevents mounting over account/system metadata. */
    if(!prefix(path,"/mnt")||path[4]!='/'||!path[5])return STORAGE_INVALID;
    for(usize i=5;path[i];i++)if(path[i]=='/'||path[i]=='\\'||path[i]==':'||path[i]=='.'||(u8)path[i]<32)return STORAGE_INVALID;
    if(occupied(path,slot))return STORAGE_BUSY;
    return set_mount(slot,path,uid,r->flags);
}
