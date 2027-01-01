#ifndef FAT32_H
#define FAT32_H

#include "user_api.h"
#include "fs_metadata.h"
#include "storage_space.h"

#define FS_MAX_MOUNTS 32
/* Internal mounted-filesystem facade. Paths passed to these callbacks are
 * volume-local and have already passed users/volume permissions. Canonical
 * and stat are also used internally while resolving those permissions.
 * Return STORAGE_* statuses (stat/list use STORAGE_END for missing/EOF).
 * No callback may silently truncate sizes or names to the legacy app ABI. */
struct FsMountedBackend {
    const char* name;
    int (*stat)(void*,const char*,usize*,int*);
    int (*canonical)(void*,const char*,char*,usize);
    int (*list)(void*,const char*,usize,struct FsDirEntry*,int);
    int (*read)(void*,const char*,usize,void*,usize,usize*);
    int (*write)(void*,const char*,const void*,usize,int);
    int (*create)(void*,const char*,int);
    int (*remove)(void*,const char*,int);
    int (*rename)(void*,const char*,const char*);
    int (*metadata)(void*,const char*,struct FsMetadata*,u32,int);
    int (*space)(void*,struct StorageSpaceRequest*);
    void (*close)(void*);
    int (*hold)(void*,int);     /* may be 0: see fat32_data_hold */
};
struct FsDataBackendMount {
    u32 disk_id,partition_start_lba,sectors,disk_signature,volume_id,flags;
    const char* label;
    const char* uuid;
    const struct FsMountedBackend* backend;
    void* context;
};
/* Registers only /data on the selected FAT32 system disk. No BOOT2 dependency
 * on any backend implementation: the full kernel explicitly registers it. */
int fat32_register_data_backend(const struct FsDataBackendMount* mount);
/* on: /data may keep finished changes in memory for up to half a minute and write them together, if it
 * can; ask again at least every 10 s. 0: writes them now. 0, or STORAGE_*. */
int fat32_data_hold(int on);
const char* fat32_mount_filesystem(usize index);
void fat32_disk_changed(u32 disk);
#define FAT32_REQUIRED_SYS 1U
#define FAT32_REQUIRED_DATA 2U
u32 fat32_required_disk_mask(u32 disk);
/* Cached, nonblocking status for the desktop/scheduler disconnect overlay. */
u32 fat32_required_missing_mask(void);
/* Supervisor only: at most one bounded reconnect/read step per call. Call
 * outside a filesystem syscall, with ordinary apps suspended while missing. */
u32 fat32_required_poll(void);
int fat32_required_busy(void);
int fat32_discover_partition(u32 disk,u32 lba,u32 sectors,u32 flags);
int fat32_set_mount_path(usize index,const char* path,u32 flags);
/* The extent of an unmounted volume is about to change: forget everything cached
   of it. 0, or -1 for the system/data volume, a mounted one or a write error. */
int fat32_forget_volume(usize index);
int fat32_mount_details(usize index,u32* sectors,u32* flags);
int fat32_path_readonly(const char* path);

int fat32_init(void);
void fat32_reset(void);
void fat32_set_boot_hint(u32 disk_signature, u32 partition_lba);
/* The same two numbers of the system volume (boot_table.h). */
void fat32_root_identity(u32* signature, u32* lba);
usize fat32_get_mount_count(void);
int fat32_get_mount_info(usize index, struct FsMountInfo* out_info);
int fat32_get_volume_label(usize index, char out_label[12]);
int fat32_set_volume_label(usize index, const char* label);
int fat32_path_volume(const char* path, usize* index, const char** inner);
int fat32_canonical_path(const char* path, char* out, usize capacity);
int fat32_canonical_root(const char* path, char* out, usize capacity);
int fat32_has_directory_entry(const char* directory, const char* name);
u32 fat32_read_errors(void);
int fat32_list_dir(const char* path, usize index, struct FsDirEntry* out_entry);
int fat32_load_file(const char* path, void* destination, usize max_size, usize* out_size);
int fat32_read_file(const char* path, void* destination, usize max_size, usize* out_size);
int fat32_read_area(const char* path, usize offset, void* destination,
                    usize length, usize* out_read);
int fat32_write_file(const char* path, const void* data, usize size);
int fat32_append_file(const char* path, const void* data, usize size);
/* Replaces bytes inside a file; its size stays. -1 also where only whole files can be written. */
int fat32_write_area(const char* path, usize offset, const void* data, usize size);
int fat32_delete_file(const char* path);
int fat32_create_file(const char* path);
int fat32_mkdir(const char* path);
int fat32_rmdir(const char* path);
int fat32_rename(const char* old_path, const char* new_path);
int fat32_is_dir(const char* path);
int fat32_is_file(const char* path);
int fat32_get_file_size(const char* path, usize* out_size);
int fat32_metadata(const char* path,struct FsMetadata* info,u32 fields,int write);
int fat32_user_canonical(const char* path,char* out,usize cap,int write);
int fat32_list_dir_status(const char* path,usize index,struct FsDirEntry* out);
int fat32_volume_space(struct StorageSpaceRequest* request);

#endif
