/* Loads the SDFS module when the system disk has an SDFS data partition. */
#include "kernel_boot.h"
#include "fat32.h"
#include "disk.h"
#include "boot_table.h"
#include "modules.h"

int sdfs_module_prepare(void (*print)(const char*)){
    struct FsMountInfo root;u8 sector[512];struct BootPart parts[BOOT_PARTS];int count=-1;
    if(fat32_get_mount_info(0,&root))count=boot_table(disk_read_sector,root.disk_id,sector,parts);
    if(count>=0){
        int found=0;
        for(int i=0;i<count;i++)if(parts[i].type==BOOT_PART_SDFS)found=1;
        if(!found)return 0;
    }
    /* Unreadable partition table: the module reports that itself. */
    return kernel_module_load("SDFS",print);
}
