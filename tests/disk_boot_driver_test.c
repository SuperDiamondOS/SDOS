/* SDOS on a SATA or NVMe disk: the driver of that disk is loaded before anything is mounted. It must
   not be loaded a second time, and only the disk with the system may be written to. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "disk_driver.h"
#include "fat32.h"
static int opened[3],attached_writes;
static const char* setting="";
static int read_sector(void* context,u32 lba,void* out){(void)lba;memset(out,(int)(usize)context,512);return 1;}
static int write_sector(void* c,u32 l,const void* p){(void)c;(void)l;(void)p;attached_writes++;return 1;}
static const struct DiskDriver* ahci(void){static const struct DiskDriver d={DISK_DRIVER_ABI,DISK_BUS_AHCI,"AHCI.LIB",0};return &d;}
static const struct DiskDriver* nvme(void){static const struct DiskDriver d={DISK_DRIVER_ABI,DISK_BUS_NVME,"NVME.LIB",0};return &d;}
static int disks(u32 index,struct DiskBinding* out,struct DiskMedia* m,char* name,u32 bus,u32 count){
    if(index>=count)return 0;
    *out=(struct DiskBinding){.id=DISK_ID_INVALID,.bus=bus,.location=index};
    out->ops=(struct DiskOps){read_sector,write_sector,0,0,(void*)(usize)(bus*16+index)};
    *m=(struct DiskMedia){STORAGE_BLOCK,STORAGE_MEDIUM_UNKNOWN,STORAGE_CAPACITY_KNOWN,512,4096};
    strcpy(name,"INTERNAL");return 1;
}
static int ahci_disks(u32 i,struct DiskBinding* o,struct DiskMedia* m,char n[DISK_NAME_MAX]){return disks(i,o,m,n,DISK_BUS_AHCI,2);}
static int nvme_disks(u32 i,struct DiskBinding* o,struct DiskMedia* m,char n[DISK_NAME_MAX]){return disks(i,o,m,n,DISK_BUS_NVME,1);}
int fat32_list_dir(const char* path,usize index,struct FsDirEntry* out){
    static const char* names[]={"ahci.lib","NVME.LIB"};     /* the case of a name on the disk does not matter */
    (void)path;if(index>=2)return 0;
    memset(out,0,sizeof(*out));strcpy(out->name,names[index]);return 1;
}
int fat32_read_file(const char* path,void* out,usize capacity,usize* size){
    (void)path;(void)capacity;*size=strlen(setting);memcpy(out,setting,*size);return 0;
}
int fat32_get_mount_info(usize index,struct FsMountInfo* out){memset(out,0,sizeof(*out));out->disk_id=1;return index==0;}
int kernel_api_lib_open(const char* path){int n=strstr(path,"NVME")?2:1;opened[n]++;return n;}
int kernel_api_lib_close(int handle){(void)handle;assert(0);return 0;}
void* kernel_api_lib_get_export(int handle,const char* name){
    if(!strcmp(name,"disk_driver"))return handle==1?(void*)ahci:(void*)nvme;
    if(!strcmp(name,"disk_enumerate"))return handle==1?(void*)ahci_disks:(void*)nvme_disks;
    return 0;
}
int main(int argc,char** argv){
    int allow=argc>1&&!strcmp(argv[1],"write");u8 data[512]={0};
    if(allow)setting="internal_disks=write\n";
    disk_reset();
    disk_drivers_boot("/SDOS/DRIVERS/DISK/AHCI.LIB",0);
    assert(disk_get_count()==2&&opened[1]==1&&!opened[2]);
    assert(disk_read_sector(1,0,data)&&data[0]==DISK_BUS_AHCI*16+1);
    disk_drivers_load(0);                                       /* the system is on disk 1 */
    assert(opened[1]==1&&opened[2]==1&&disk_get_count()==3);
    struct DiskMedia m;
    assert(disk_write_sector(1,0,data)==1&&attached_writes==1);
    assert(disk_get_media(1,&m)&&!(m.flags&STORAGE_READ_ONLY));
    for(u32 id=0;id<3;id+=2){
        assert(!!disk_write_sector(id,0,data)==allow);
        assert(disk_get_media(id,&m)&&(m.flags&STORAGE_READ_ONLY?0:1)==allow);
        assert(disk_read_sector(id,0,data));
    }
    assert(attached_writes==(allow?3:1));
    disk_drivers_load(0);disk_drivers_boot("/SDOS/DRIVERS/DISK/NVME.LIB",0);
    assert(opened[1]==1&&opened[2]==1&&disk_get_count()==3);
    printf("PASS start from an internal disk%s\n",allow?", INTERNAL_DISKS=write":"");return 0;
}