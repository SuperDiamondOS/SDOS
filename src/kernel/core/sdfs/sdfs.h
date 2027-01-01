#ifndef SDOS_SDFS_H
#define SDOS_SDFS_H

/* Experimental SDFS v1. Independent of kernel types, libc and disk drivers.
   All callbacks return zero on success, negative on failure. Sector offsets
   are relative to the volume, not the containing physical disk. */
typedef unsigned char sdfs_u8;
typedef unsigned int sdfs_u32;
typedef unsigned long long sdfs_u64;
typedef __SIZE_TYPE__ sdfs_size;

#define SDFS_BLOCK_SIZE 4096U
#define SDFS_SECTOR_SIZE 512U
#define SDFS_DATA_BYTES 4032U
#define SDFS_BITMAP_BITS 16384U
#define SDFS_JOURNAL_IMAGES 32U
#define SDFS_VERSION 1U
#define SDFS_FEATURE_JOURNAL 1U
#define SDFS_KNOWN_FEATURES SDFS_FEATURE_JOURNAL
#define SDFS_COMPRESSION_NONE 0U
/* SDFS bounded RLE extents: up to four logical pages per physical page.
   Raw fallback is part of this format, not a settings downgrade. */
#define SDFS_COMPRESSION_RLE 1U
#define SDFS_ENCRYPTION_NONE 0U
#define SDFS_IO_READ_ONLY 1U
#define SDFS_MAGIC "SDFS\r\n\032\n"

enum SdfsResult {
    SDFS_OK = 0, SDFS_END = 1,
    SDFS_INVALID = -1, SDFS_NOT_FOUND = -2, SDFS_IO = -3,
    SDFS_CORRUPT = -4, SDFS_UNSUPPORTED = -5, SDFS_NO_MEMORY = -6,
    SDFS_NO_SPACE = -7, SDFS_EXISTS = -8, SDFS_READ_ONLY = -9,
    SDFS_BUFFER_SMALL = -10, SDFS_NOT_DIR = -11, SDFS_IS_DIR = -12,
    SDFS_NOT_EMPTY = -13, SDFS_BUSY = -14, SDFS_RANGE = -15,
    SDFS_NEEDS_REPLAY = -16
};
enum SdfsType { SDFS_FILE = 1, SDFS_DIRECTORY = 2, SDFS_ATTRIBUTE = 3 };

struct SdfsIo {
    void *context;
    sdfs_u64 sector_count;
    sdfs_u32 flags;
    int (*read)(void *, sdfs_u64 sector, sdfs_u32 count, void *out);
    int (*write)(void *, sdfs_u64 sector, sdfs_u32 count, const void *in);
    int (*flush)(void *); /* Stable-media ordering barrier, NOT readback. */
    void *(*alloc)(void *, sdfs_size);
    void (*free)(void *, void *);
};
struct SdfsFormat {
    sdfs_u32 features, compression, encryption;
    sdfs_u8 uuid[16]; /* Caller supplies a unique, nonzero volume identity. */
    const char *label; /* UTF-8 bytes, at most 255 in the v1 superblock. */
};
struct SdfsInfo {
    sdfs_u64 total_blocks, free_blocks, root_id;
    sdfs_u32 features, compression, encryption, read_only;
    sdfs_u32 flush_available, journal_durable;
    sdfs_u8 uuid[16];
    char label[256];
};
struct SdfsStat { sdfs_u64 id, size; sdfs_u32 type; };
struct Sdfs;
typedef int (*sdfs_list_fn)(void *, const char *name, sdfs_size name_length,
                            const struct SdfsStat *);
/* List callbacks borrow the name only until return. Return 0 to continue,
   SDFS_END to stop, or an error; result propagates unchanged. No reentrant
   engine calls inside callbacks (BUSY); collect names before querying attrs. */

/* Formatting destroys only the callback volume. It never formats physical
   devices implicitly. Unsupported compression/encryption MUST be rejected.
   Journal format requires flush. Journal mount without flush is read-only;
   pending replay then returns NEEDS_REPLAY. */
int sdfs_format(const struct SdfsIo *, const struct SdfsFormat *);
int sdfs_mount(const struct SdfsIo *, struct Sdfs **out);
/* Gives a volume that is not mounted another size. sector_count is the larger of
   both sizes. NO_SPACE, and every other refusal, comes before the first write; a
   power cut at the end of the work destroys the volume, see sdfs_size.h. */
int sdfs_set_size(const struct SdfsIo *, sdfs_u64 sectors, void *context,
                  void (*progress)(void *, sdfs_u64 done, sdfs_u64 all));
/* Which pages are in use, a bit for each. bits has room for sector_count/8
   pages, or is 0. Checks the volume like a mount. */
int sdfs_used_pages(const struct SdfsIo *, sdfs_u8 *bits, sdfs_u64 *pages);
void sdfs_unmount(struct Sdfs *);
int sdfs_sync(struct Sdfs *);
/* on: finished changes may stay in memory and go to the drive together, in one
   transaction: after a power cut some of the last ones are missing, in the order
   they were made. Calling it again writes them and goes on. 0: writes them and
   ends it. Only with a journal. */
int sdfs_hold(struct Sdfs *,int on);
/* Software mutation barrier only. Clearing restores original mount policy;
   it never overrides physical read-only media or a faulted engine. No I/O. */
int sdfs_set_read_only(struct Sdfs *,int enabled);
/* Clear a fault left by a failed commit/flush: replay the journal and recount
   free space exactly as mount does. OK if not faulted; on any failure the
   engine stays faulted (every call keeps returning IO) and may be retried. */
int sdfs_recover(struct Sdfs *);
int sdfs_info(struct Sdfs *, struct SdfsInfo *);
int sdfs_stat(struct Sdfs *, const char *path, struct SdfsStat *);
int sdfs_list(struct Sdfs *, const char *path, sdfs_list_fn, void *);
/* Like sdfs_list, but resumes after the child whose SdfsStat.id was "after"
   (0 = from the start). NOT_FOUND if that id is no longer a child of path. */
int sdfs_list_after(struct Sdfs *, const char *path, sdfs_u64 after, sdfs_list_fn, void *);
int sdfs_create(struct Sdfs *, const char *path);
int sdfs_mkdir(struct Sdfs *, const char *path);
/* Creates a file or folder together with up to SDFS_NEW_ATTRS attributes, in
   one transaction where the volume has a journal. */
#define SDFS_NEW_ATTRS 4U
struct SdfsAttr { const char *name; const void *value; sdfs_size length; };
int sdfs_create_attrs(struct Sdfs *, const char *path, int directory,
                      const struct SdfsAttr *, sdfs_u32 count);
int sdfs_delete(struct Sdfs *, const char *path);
int sdfs_rmdir(struct Sdfs *, const char *path);
/* Rename is no-clobber, same-volume, including moving directories. */
int sdfs_rename(struct Sdfs *, const char *old_path, const char *new_path);
int sdfs_read(struct Sdfs *, const char *path, sdfs_u64 offset, void *out,
              sdfs_size length, sdfs_size *read_bytes);
int sdfs_write(struct Sdfs *, const char *path, sdfs_u64 offset, const void *,
               sdfs_size length, sdfs_size *written_bytes);
int sdfs_append(struct Sdfs *, const char *path, const void *, sdfs_size,
                sdfs_size *written_bytes);
/* The whole new content of an existing file. */
int sdfs_replace(struct Sdfs *, const char *path, const void *, sdfs_size);
/* Growing creates zero-filled sparse ranges. Shrinking reclaims blocks. */
int sdfs_resize(struct Sdfs *, const char *path, sdfs_u64 size);
int sdfs_getattr(struct Sdfs *, const char *path, const char *name, void *out,
                 sdfs_size capacity, sdfs_u64 *value_size);
/* getattr for an object id from a listing; NOT_FOUND if the id is stale. */
int sdfs_getattr_at(struct Sdfs *, sdfs_u64 id, const char *name, void *out,
                    sdfs_size capacity, sdfs_u64 *value_size);
int sdfs_setattr(struct Sdfs *, const char *path, const char *name,
                 const void *value, sdfs_size length);
int sdfs_delattr(struct Sdfs *, const char *path, const char *name);
int sdfs_listattrs(struct Sdfs *, const char *path, sdfs_list_fn, void *);
/* Explicit incremental orphan reclamation; normally also run on mount and
   after mutations. budget==0 drains all. No append-only allocation leak. */
int sdfs_reclaim(struct Sdfs *, sdfs_u32 budget);
/* Public canonical ULEB128 helpers for format readers. Rejects overflow and
   nonminimal encodings; ten bytes maximum for the current u64 API. */
int sdfs_varint_get(const sdfs_u8 *, sdfs_size, sdfs_u64 *, sdfs_size *used);
sdfs_size sdfs_varint_put(sdfs_u8 *, sdfs_u64);
sdfs_u32 sdfs_crc32(const void *, sdfs_size);

#endif
