#ifndef SDOS_OPTICAL_H
#define SDOS_OPTICAL_H
#include "disk_driver.h"

/* Public disk reads remain 512-byte units. Optical commands use 2048 bytes. */
#define OPTICAL_BUS_ATAPI DISK_BUS_ATAPI
#define OPTICAL_NATIVE_SECTOR 2048U
struct OpticalInfo {
    u32 size;
    u32 native_sector_size;
    u32 sector_count;
    u32 media_present;
    u32 read_only;
    u32 sense_key, asc, ascq;
    u32 medium, profile;
    char model[41];
};
int optical_info(u32 location, struct OpticalInfo* out);
int disk_enumerate(u32 index,struct DiskBinding* out,struct DiskMedia* media,char name[DISK_NAME_MAX]);
#endif
