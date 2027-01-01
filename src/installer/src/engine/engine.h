/* What every installer does, without a screen: the text installer and the graphical one only ask
   and show. README.md in src/installer has the order of things and the format of the files. */
#ifndef SDOS_INSTALLER_ENGINE_H
#define SDOS_INSTALLER_ENGINE_H
#include "user_api.h"
#include "storage_api.h"
#include "pak.h"
#include "fat_volume.h"

#define INSTALL_FOLDER "/SDOS/INSTALLER/"
#define MIB 2048U                           /* sectors */
#define INSTALL_PASSWORD_LEAST 8U           /* characters; SDOS asks for it at every start */
#define INSTALL_PASSWORD_MOST 127U
#define BOOT2_MOST 65024U                   /* 127 sectors, up to the first partition */

struct Installer {
    const struct KernelApi* api;
    /* percent never goes down while "what" stays the same */
    void (*progress)(void* context, const char* what, u32 percent);
    void* context;
    const char* trouble;                    /* why it stopped */
    int touched;                            /* something was written to the disk */
    u32 system_least, system_usual, data_least;     /* MiB */
    /* for the engine only */
    struct Pak pak;
    struct PakEntry entry;
    struct FatVolume system, files;         /* files: the data partition, if it is FAT32 */
    u32 gathered, gather_all;               /* sectors in system.buffer that are not written yet; gather_all 0: off */
    unsigned long long gather_at;
    u8 *work, *boot2, mbr[512];
    u32 boot2_size, disk, generation, base, shown;
    const char* last;
    unsigned long long done, all;
};
/* How the data partition is made. journal, compress and encrypt are for SDFS only. */
struct InstallData { int fat32, journal, compress, encrypt; char password[INSTALL_PASSWORD_MOST + 1U]; };
/* Sectors of the disk. The whole disk is erased. */
struct InstallPlan { u32 disk, generation, system_first, system_sectors, data_first, data_sectors; struct InstallData data; };

/* Zero is success; otherwise trouble says why. install_open reads and checks the whole medium. */
int install_open(struct Installer* in, const struct KernelApi* api, void (*progress)(void*, const char*, u32), void* context);
void install_close(struct Installer* in);
/* Why SDOS cannot be on this disk, or 0. */
const char* install_refused(const struct Installer* in, const struct StorageDiskInfo* disk);
/* The most MiB that the system partition can have on this disk. */
u32 install_system_most(const struct Installer* in, const struct StorageDiskInfo* disk);
/* Why this processor cannot encrypt, or 0: SDOS takes its keys from the random numbers of the processor. */
const char* install_no_encryption(void);
/* What is wrong with a password for the data partition, or 0. */
const char* install_bad_password(const char* password);
/* Two partitions that fill the disk, the data partition as SDFS with a journal. */
void install_whole_disk(const struct StorageDiskInfo* disk, u32 generation, u32 system_mib, struct InstallPlan* plan);
int install_run(struct Installer* in, const struct InstallPlan* plan);
#endif
