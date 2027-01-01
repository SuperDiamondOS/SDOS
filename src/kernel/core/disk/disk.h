#ifndef DISK_H
#define DISK_H

#include "types.h"
#include "storage_api.h"

#define DISK_MAX_DEVICES 16U
#define DISK_NAME_MAX 24U
#define DISK_SECTOR_SIZE 512U
#define DISK_ID_INVALID 0xFFFFFFFFU
struct DiskMedia {
    u32 disk_class, medium, flags, native_sector_bytes;
    unsigned long long sectors;
};
/* Optional driver extension; DiskMedia and the public KernelApi stay ABI-stable.
   check(rescan=0) must not initialize replacement media. An epoch changes on
   removal/replacement even when capacity and flags are identical. */
struct DiskMediaState { u32 size, epoch; struct DiskMedia media; };
typedef int (*disk_media_state_fn)(u32 location,struct DiskMediaState* state,int rescan);
int disk_set_media_state(u32 disk_id,disk_media_state_fn state);
/* Optional pinned driver export: cached/MMIO-only, no USB transactions or
   delays. Positive means present, zero absent, negative unsafe/unknown. */
typedef int (*disk_media_present_fn)(u32 location);
int disk_set_media_present(u32 disk_id,disk_media_present_fn present);
int disk_check_media(u32 disk_id);
int disk_media_hotplug(u32 disk_id);
int disk_io_busy(void);
void disk_quarantine_media(u32 disk_id);
int disk_set_media(u32 disk_id,const struct DiskMedia* media);
int disk_get_media(u32 disk_id,struct DiskMedia* media);
void disk_forbid_writes(u32 disk_id);
int disk_get_info(u32 disk_id,struct StorageDiskInfo* info);
typedef int (*disk_media_fn)(u32 location,struct DiskMedia* media);
int disk_set_media_refresh(u32 disk_id,disk_media_fn refresh);
int disk_refresh_media(u32 disk_id);
u32 disk_media_generation(u32 disk_id);

typedef int (*disk_read_fn)(void* context, u32 lba, void* out_sector);
typedef int (*disk_write_fn)(void* context, u32 lba, const void* in_sector);
typedef int (*disk_read_many_fn)(void* context, u32 lba, u32 count, void* out);
typedef int (*disk_write_many_fn)(void* context, u32 lba, u32 count, const void* in);
#ifndef DISK_BATCH_SECTORS
#define DISK_BATCH_SECTORS 64U
#endif
#if DISK_BATCH_SECTORS < 1 || DISK_BATCH_SECTORS > 64 || (DISK_BATCH_SECTORS & (DISK_BATCH_SECTORS - 1))
#error DISK_BATCH_SECTORS must be a power of two from 1 through 64
#endif

void disk_reset(void);
u32 disk_register(const char* name, disk_read_fn read_sector,
                  disk_write_fn write_sector, void* context);
usize disk_get_count(void);
u32 disk_get_id(usize index);
const char* disk_get_name(u32 disk_id);
/* Sector transfers make up to 4 attempts (1 + 3 retries) while the medium is
   unchanged, present and in range; only the final failure is reported. */
int disk_read_sector(u32 disk_id, u32 lba, void* out_sector);
int disk_write_sector(u32 disk_id, u32 lba, const void* in_sector);
int disk_set_bulk(u32 disk_id, disk_read_many_fn read, disk_write_many_fn write);
int disk_read_sectors(u32 disk_id, u32 lba, u32 count, void* out);
int disk_write_sectors(u32 disk_id, u32 lba, u32 count, const void* in);

/* Memory for the read cache (kernel only: it can hold any file). Not in BOOT2. */
void disk_cache_start(void* memory, usize size);
/* Collected writes, see lazy_writes.h (not in BOOT2). disk_lazy(1): for the next 10 s
   disk_write_lazily() may keep sectors in memory for about a minute; disk_lazy(0): no longer, and
   everything kept is written now. 0, or -1: not possible, or a write failed. */
void disk_lazy_start(void* memory, usize size);
int disk_lazy(int on);
int disk_write_lazily(u32 disk_id, u32 lba, const void* in_sector);
int disk_write_piece(u32 disk_id, u32 lba, u32 count, const void* in_sectors);   /* the same for 1 or more */

/* Optional pinned driver callback. Return exactly 1 only after all preceding
   writes reach nonvolatile storage; never implement this as a successful no-op.
   Like disk_media_state, the callback receives the bus-specific location. */
typedef int (*disk_flush_fn)(u32 location);
int disk_set_flush(u32 disk_id, disk_flush_fn flush);
/* Cached capability/availability query, not a durability guarantee. */
int disk_flush_supported(u32 disk_id);
/* True only after a transport explicitly rejected all verified barrier methods. */
int disk_flush_unavailable(u32 disk_id);
/* Synchronous barrier: 1 on confirmed completion on unchanged writable media,
   0 on unsupported/read-only/absent/busy/failure. Does not replay failed I/O.
   Call outside another disk operation; an unproven I/O failure quarantines
   the disk. Initially unsupported barriers remain unsuccessful but do not
   make the medium read-only; the filesystem must choose and report its policy.
   Loss of a previously working barrier is a failure, not this fallback. */
int disk_flush(u32 disk_id);

#endif
