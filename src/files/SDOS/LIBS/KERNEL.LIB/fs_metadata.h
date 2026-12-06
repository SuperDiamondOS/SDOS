#ifndef SDOS_FS_METADATA_H
#define SDOS_FS_METADATA_H
#include "user_api.h"

/* Path-scoped storage_control requests; no KernelApi or FsDirEntry ABI change.
   GET requires read access, SET requires write access. All reserved bytes must
   be zero. Timestamps use the filesystem/RTC local civil time, not Unix time.
   FAT stores creation to 10ms, modification to 2s, access as a date only.
   GET uses fields=0 and returns info.valid. SET uses fields as its update mask.
   Attributes use FAT bits: read-only=1, hidden=2, system=4, directory=16,
   archive=32. SET cannot change directory type. Unknown dates remain invalid.
   A successful GET with valid=0 means an external driver has no metadata API. */
#define STORAGE_FS_METADATA_GET 16U
#define STORAGE_FS_METADATA_SET 17U
#define STORAGE_FS_CANONICAL 18U
#define STORAGE_FS_READ_DIR 19U
#define STORAGE_FS_CREATE 21U
#define FS_META_CREATED 1U
#define FS_META_MODIFIED 2U
#define FS_META_ACCESSED 4U
#define FS_META_ATTRIBUTES 8U
#define FS_META_ALL 15U
#define FS_META_PATH_MAX 512U
struct FsTimestamp {
    u16 year;
    u8 month, day, hour, minute, second, centisecond;
};
struct FsMetadata {
    u32 valid, attributes, is_directory, byte_size;
    struct FsTimestamp created, modified, accessed;
};
struct FsMetadataRequest {
    u32 size, fields;
    char path[FS_META_PATH_MAX];
    struct FsMetadata info;
};
/* Resolve links, mount aliases and FAT short names before comparing paths.
   write_access selects read (0) or write (1) permission checking. The final
   path may be absent, for example a proposed copy destination. */
struct FsCanonicalRequest {
    u32 size, write_access;
    char path[FS_META_PATH_MAX], resolved[FS_META_PATH_MAX];
};
/* READ_DIR distinguishes STORAGE_OK (entry), STORAGE_END and negative errors.
   This is required for copy traversal; the old bool fs_list_dir cannot do so.
   Includes FAT hidden/system files, but never SDOS private volume metadata. */
struct FsReadDirRequest {
    u32 size, index;
    char path[FS_META_PATH_MAX];
    struct FsDirEntry entry;
};
/* Exclusive empty-file creation. Existing files, directories and leaf links
   are never replaced. Applies normal path/mount write permissions; no file
   data cluster is allocated. A directory may grow to hold its new entry. */
struct FsCreateRequest {
    u32 size;
    char path[FS_META_PATH_MAX];
};
#endif
