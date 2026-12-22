/* Loads the SDFS module when the system disk has an SDFS data partition. */
#include "kernel_boot.h"
#include "fat32.h"
#include "disk.h"
#include "modules.h"

int sdfs_module_prepare(void (*print)(const char*)){
    struct FsMountInfo root;u8 mbr[512];
    if(fat32_get_mount_info(0,&root)&&disk_read_sector(root.disk_id,0,mbr)&&mbr[510]==0x55&&mbr[511]==0xaa){
        int found=0;
        for(u32 i=0;i<4;i++)if(mbr[446+16*i+4]==0x7f)found=1;
        if(!found)return 0;
    }
    /* Unreadable partition table: the module reports that itself. */
    return kernel_module_load("SDFS",print);
}
