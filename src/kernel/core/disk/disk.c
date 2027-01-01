#include "disk.h"
#include "disk_driver.h"
#include "disk_recovery.h"

struct DiskDevice {
    int present;
    char name[DISK_NAME_MAX];
    disk_read_fn read_sector;
    disk_write_fn write_sector;
    disk_read_many_fn read_many;
    disk_write_many_fn write_many;
    void* context;
    u32 bus, location;
    const char* driver;
    struct DiskMedia media;
    disk_media_fn refresh;
    u32 media_generation;
    disk_media_state_fn state;
    disk_media_present_fn media_present;
    disk_flush_fn flush;
    disk_reader_info_fn reader_info;
    u32 driver_epoch;
    int checking, quarantined, flush_unsupported, flush_verified;
    const struct DiskRecoveryOps* recovery;
    struct DiskRecoveryInfo original, candidate;
    int original_valid, candidate_valid;
    u32 seen;                   /* the tick in which it was last seen there, or 0 */
};

static struct DiskDevice g_disks[DISK_MAX_DEVICES];
static usize g_disk_count;
static u32 io_depth;
static void io_leave(int* unused){(void)unused;io_depth--;}
extern void task_storage_enter(void) __attribute__((weak));
#define DISK_IO_SCOPE int io_scope __attribute__((cleanup(io_leave),unused))=\
    ((task_storage_enter?task_storage_enter():(void)0),io_depth++,0)
int disk_io_busy(void){return io_depth!=0;}
/* Asking a USB port costs as much as copying some sectors, and every sector that comes from a cache
   asked. Within a tick of 10 ms the answer stays; a transfer to a drive that is gone fails by itself. */
extern u32 task_millis(void) __attribute__((weak));
static int still_there(u32 id) {
    struct DiskDevice* d=&g_disks[id];
    u32 now=task_millis?task_millis():0;
    if(now&&d->seen==now)return 1;
    d->seen=0;
    if(d->recovery->present(d->location)<=0)return 0;
    d->seen=now;return 1;
}
extern void fat32_disk_changed(u32 id) __attribute__((weak));
extern void storage_media_changed(u32 id) __attribute__((weak));
static void changed(u32 id) {
    if(!++g_disks[id].media_generation)g_disks[id].media_generation=1;
    if(fat32_disk_changed)fat32_disk_changed(id);
    if((g_disks[id].state||g_disks[id].recovery)&&storage_media_changed)storage_media_changed(id);
}
static u8 g_read_bounce[DISK_SECTOR_SIZE] __attribute__((aligned(4096)));
static u8 g_write_bounce[DISK_SECTOR_SIZE] __attribute__((aligned(4096)));
/* A power-of-two batch alignment keeps DMA inside a 64 KiB boundary. */
static u8 g_bulk_bounce[DISK_BATCH_SECTORS * DISK_SECTOR_SIZE]
    __attribute__((section(".bss.disk_bulk"), aligned(DISK_BATCH_SECTORS * DISK_SECTOR_SIZE)));

/* BOOT2 has no audio subsystem. In the full kernel keep DMA serviced during
   long, sector-at-a-time filesystem reads, not just between decoded frames. */
extern void kernel_api_audio_poll(void) __attribute__((weak));
static void service_audio(void) {
    if (kernel_api_audio_poll) kernel_api_audio_poll();
}

static void memory_copy(void* destination, const void* source, usize size) {
    u8* out = (u8*)destination;
    const u8* in = (const u8*)source;
    usize i;

    for (i = 0; i < size; i++) {
        out[i] = in[i];
    }
}

static void copy_name(char* destination, const char* source) {
    usize i = 0;

    while (source && source[i] && i + 1U < DISK_NAME_MAX) {
        destination[i] = source[i];
        i++;
    }
    destination[i] = 0;
}

#if DISK_BATCH_SECTORS >= 32
#include "read_cache.h"
#else       /* BOOT2 is small and reads little */
#define cache_forget(id) ((void)(id))
#define cache_drop(id,lba,count) ((void)0)
#define lazy_check() ((void)0)
#define lazy_forget(id,lba,count) ((void)0)
#define lazy_overlay(id,lba,count,data) ((void)0)
#endif

#if DISK_BATCH_SECTORS >= 32
/* The last commands to a drive that took SLOW_IO_MS or more, and how many there were in all, to
   find out over the remote debugger (PEEK) what a slow drive is slow at. */
extern u32 task_millis(void) __attribute__((weak));
enum { SLOW_IOS = 256, SLOW_IO_MS = 50 };
struct SlowIo { u32 end, ms, lba, count; };     /* count: bit 31 for writes, disk in bits 24-30 */
struct SlowIo disk_slow_ios[SLOW_IOS]; u32 disk_slow_count, disk_io_total[2], disk_io_ms[2];
static u32 io_clock(void) {return task_millis?task_millis():0;}
static void io_done(u32 id,u32 lba,u32 count,int write,u32 begin) {
    u32 now=io_clock(),ms=now-begin;disk_io_total[write]++;disk_io_ms[write]+=ms;
    if(ms>=SLOW_IO_MS)disk_slow_ios[disk_slow_count++%SLOW_IOS]=(struct SlowIo){now,ms,lba,count|(id&127U)<<24|(write?1U<<31:0)};
}
#else
#define io_clock() 0U
#define io_done(id,lba,count,write,begin) ((void)(begin))
#endif

void disk_reset(void) {
    usize i;

    for (i = 0; i < DISK_MAX_DEVICES; i++) {
        g_disks[i].present = 0;
        g_disks[i].name[0] = 0;
        g_disks[i].read_sector = 0;
        g_disks[i].write_sector = 0;
        g_disks[i].read_many = 0;
        g_disks[i].write_many = 0;
        g_disks[i].flush = 0;
        g_disks[i].reader_info = 0;
        g_disks[i].context = 0;
        g_disks[i].bus = g_disks[i].location = 0;
        g_disks[i].driver = "bootstrap";
        cache_forget((u32)i);
    }
    g_disk_count = 0;
}

u32 disk_register(const char* name, disk_read_fn read_sector,
                  disk_write_fn write_sector, void* context) {
    struct DiskDevice* disk;
    u32 id;

    if (!read_sector || g_disk_count >= DISK_MAX_DEVICES) {
        return DISK_ID_INVALID;
    }
    id = (u32)g_disk_count;
    disk = &g_disks[g_disk_count++];
    disk->present = 1;
    copy_name(disk->name, name ? name : "DISK");
    disk->read_sector = read_sector;
    disk->write_sector = write_sector;
    disk->context = context;
    disk->read_many = 0;
    disk->write_many = 0;
    disk->bus = disk->location = 0;
    disk->driver = "bootstrap";
    disk->media = (struct DiskMedia){STORAGE_BLOCK,STORAGE_MEDIUM_UNKNOWN,
        write_sector?0:STORAGE_READ_ONLY,512,0};
    disk->refresh=0;disk->media_generation=1;
    disk->state=0;disk->media_present=0;disk->driver_epoch=0;disk->checking=0;disk->quarantined=0;
    disk->flush=0;
    disk->reader_info=0;
    disk->flush_unsupported=0;disk->flush_verified=0;
    disk->recovery=0;disk->original_valid=disk->candidate_valid=0;disk->seen=0;
    return id;
}

int disk_set_media(u32 id,const struct DiskMedia* media) {
    if(id>=g_disk_count||!media||
       (media->disk_class!=STORAGE_BLOCK&&media->disk_class!=STORAGE_REMOVABLE)||
       media->medium>STORAGE_MEDIUM_USB||media->native_sector_bytes<512||
       (media->native_sector_bytes&(media->native_sector_bytes-1))||
       ((media->flags&STORAGE_CAPACITY_KNOWN)&&!media->sectors))return 0;
    struct DiskMedia normalized=*media;
    if(!g_disks[id].write_sector)normalized.flags|=STORAGE_READ_ONLY;
    if(g_disks[id].quarantined)normalized.flags|=STORAGE_NO_MEDIA;
    media=&normalized;
    const struct DiskMedia* old=&g_disks[id].media;
    int different=0,removable=old->disk_class==STORAGE_REMOVABLE;
    if(old->flags!=media->flags||old->sectors!=media->sectors||old->medium!=media->medium||old->native_sector_bytes!=media->native_sector_bytes){
        different=1;
    }
    /* Only the size of a fixed disk became known: it is still the same medium. */
    if(!removable&&media->flags==(old->flags|STORAGE_CAPACITY_KNOWN)&&!(old->flags&STORAGE_CAPACITY_KNOWN)&&
       old->medium==media->medium&&old->native_sector_bytes==media->native_sector_bytes)different=0;
    g_disks[id].media=*media;
    if(different){
        if(removable)changed(id);
        else if(!++g_disks[id].media_generation)g_disks[id].media_generation=1;
    }
    return 1;
}
int disk_set_media_state(u32 id,disk_media_state_fn state){
    if(id>=g_disk_count)return 0;
    g_disks[id].state=state;g_disks[id].driver_epoch=0;return 1;
}
int disk_set_media_present(u32 id,disk_media_present_fn present){
    if(id>=g_disk_count)return 0;
    g_disks[id].media_present=present;return 1;
}
int disk_media_hotplug(u32 id){return id<g_disk_count&&(g_disks[id].state||g_disks[id].recovery);}
void disk_quarantine_media(u32 id){
    if(id>=g_disk_count)return;
    g_disks[id].quarantined=1;g_disks[id].media.flags|=STORAGE_NO_MEDIA;
}
static int state_refresh(u32 id,int rescan){
    DISK_IO_SCOPE;
    struct DiskDevice* d=&g_disks[id];
    if(d->quarantined||d->checking)return 0;
    if(d->recovery&&!still_there(id)){disk_media_lost(id);return 0;}
    if(!d->state)return !(d->media.flags&STORAGE_NO_MEDIA);
    struct DiskMediaState s={sizeof(s),0,{0}};
    d->checking=1;
    int ok=d->state(d->location,&s,rescan)==1&&s.size==sizeof(s)&&s.epoch;
    u32 before=d->media_generation;
    if(ok){
        ok=disk_set_media(id,&s.media);
        if(ok&&d->driver_epoch&&d->driver_epoch!=s.epoch&&before==d->media_generation)changed(id);
        if(ok)d->driver_epoch=s.epoch;
    }
    if(!ok){
        struct DiskMedia media=d->media;
        media.flags=(media.flags&~STORAGE_CAPACITY_KNOWN)|STORAGE_NO_MEDIA;media.sectors=0;
        (void)disk_set_media(id,&media);
    }
    d->checking=0;
    return ok&&!d->quarantined&&!(d->media.flags&STORAGE_NO_MEDIA);
}
int disk_check_media(u32 id){
    if(id>=g_disk_count)return 0;
    return state_refresh(id,0);
}
void disk_media_lost(u32 id){
    if(id>=g_disk_count)return;
    struct DiskDevice* d=&g_disks[id];d->candidate_valid=0;d->seen=0;
    if(!(d->media.flags&STORAGE_NO_MEDIA)){
        d->media.flags|=STORAGE_NO_MEDIA;changed(id);
    }
}
static int recovery_info_valid(const struct DiskRecoveryInfo* i){
    return i->identity_size<=sizeof(i->identity)&&
        (i->media.flags&STORAGE_CAPACITY_KNOWN)&&!(i->media.flags&STORAGE_NO_MEDIA)&&
        i->media.sectors&&i->media.native_sector_bytes>=512;
}
int disk_set_recovery(u32 id,const struct DiskRecoveryOps* ops){
    DISK_IO_SCOPE;
    if(id>=g_disk_count||!ops||ops->version!=DISK_RECOVERY_ABI||ops->size!=sizeof(*ops)||
       !ops->present||!ops->probe||!ops->read||!ops->commit||g_disks[id].recovery)return 0;
    struct DiskDevice* d=&g_disks[id];d->recovery=ops;
    struct DiskRecoveryInfo info={0};
    if(ops->present(d->location)>0&&ops->probe(d->location,&info)==1&&recovery_info_valid(&info)){
        d->original=info;d->original_valid=1;
        /* USB boot disks are registered before their size is known here. */
        if(!(d->media.flags&STORAGE_CAPACITY_KNOWN)&&d->media.native_sector_bytes==info.media.native_sector_bytes){
            d->media.sectors=info.media.sectors;d->media.flags|=STORAGE_CAPACITY_KNOWN;
        }
    }
    return 1;
}
int disk_recovery_presence(u32 id){
    DISK_IO_SCOPE;
    if(id>=g_disk_count)return -1;
    struct DiskDevice* d=&g_disks[id];
    if(!d->recovery&&!d->media_present)return -1;
    int p=d->recovery?d->recovery->present(d->location):d->media_present(d->location);
    if(p<=0)disk_media_lost(id);
    return p>0?1:0;
}
int disk_recovery_probe(u32 id){
    DISK_IO_SCOPE;
    if(id>=g_disk_count)return 0;
    struct DiskDevice* d=&g_disks[id];
    if(!d->recovery||!d->original_valid)return 0;
    d->candidate_valid=0;
    struct DiskRecoveryInfo info={0};
    if(d->recovery->probe(d->location,&info)!=1||!recovery_info_valid(&info))return 0;
    if(info.media.sectors!=d->original.media.sectors||info.media.native_sector_bytes!=d->original.media.native_sector_bytes||
       info.media.medium!=d->original.media.medium||info.identity_size!=d->original.identity_size)return 0;
    for(u32 i=0;i<info.identity_size;i++)if(info.identity[i]!=d->original.identity[i])return 0;
    d->candidate=info;d->candidate_valid=1;return 1;
}
static u8 recovery_buffer[512] __attribute__((aligned(4096)));
int disk_recovery_read(u32 id,u32 lba,void* out){
    DISK_IO_SCOPE;
    if(id>=g_disk_count||!out)return 0;
    struct DiskDevice* d=&g_disks[id];
    if(!d->candidate_valid||(unsigned long long)lba>=d->candidate.media.sectors)return 0;
    if(!d->recovery->read(d->location,lba,recovery_buffer)){d->candidate_valid=0;return 0;}
    memory_copy(out,recovery_buffer,512);return 1;
}
int disk_recovery_accept(u32 id){
    DISK_IO_SCOPE;
    if(id>=g_disk_count)return 0;
    struct DiskDevice* d=&g_disks[id];
    if(!d->candidate_valid||!d->quarantined)return 0;
    if(d->state){
        struct DiskMediaState state={sizeof(state),0,{0}};
        if(d->state(d->location,&state,0)!=1||!state.epoch||(state.media.flags&STORAGE_NO_MEDIA))return 0;
        d->driver_epoch=state.epoch;
    }
    if(!d->recovery->commit(d->location))return 0;
    d->media=d->candidate.media;
    if(!d->write_sector)d->media.flags|=STORAGE_READ_ONLY;
    d->quarantined=0;d->candidate_valid=0;return 1;
}
int disk_set_media_refresh(u32 id,disk_media_fn refresh){
    if(id>=g_disk_count)return 0;
    g_disks[id].refresh=refresh;return 1;
}
u32 disk_media_generation(u32 id){return id<g_disk_count?g_disks[id].media_generation:0;}
int disk_refresh_media(u32 id){
    DISK_IO_SCOPE;
    if(id>=g_disk_count)return 0;
    if(g_disks[id].quarantined)return 0;
    if(g_disks[id].state)return state_refresh(id,1);
    struct DiskDevice* d=&g_disks[id];if(!d->refresh)return 1;
    struct DiskMedia media=d->media;
    if(!d->refresh(d->location,&media)){
        media=d->media;media.flags|=STORAGE_NO_MEDIA;disk_set_media(id,&media);return 0;
    }
    return disk_set_media(id,&media);
}
int disk_get_media(u32 id,struct DiskMedia* media) {
    if(id>=g_disk_count||!media||!g_disks[id].present)return 0;
    *media=g_disks[id].media;return 1;
}
int disk_get_info(u32 id,struct StorageDiskInfo* out) {
    if(id>=g_disk_count||!out)return 0;
    const struct DiskDevice* d=&g_disks[id];
    *out=(struct StorageDiskInfo){0};out->id=id;
    out->disk_class=d->media.disk_class;out->medium=d->media.medium;
    out->flags=d->media.flags;out->sectors=d->media.sectors;
    out->native_sector_bytes=d->media.native_sector_bytes;
    out->bus=d->bus;out->location=d->location;
    copy_name(out->name,d->name);copy_name(out->driver,d->driver);return 1;
}
static int media_range(u32 id,u32 lba,u32 count,int write) {
    if(id>=g_disk_count||!g_disks[id].present||!count||count-1U>0xffffffffU-lba)return 0;
    if(!disk_check_media(id))return 0;
    const struct DiskMedia* m=&g_disks[id].media;
    if((m->flags&STORAGE_NO_MEDIA)||(write&&(m->flags&STORAGE_READ_ONLY)))return 0;
    return !(m->flags&STORAGE_CAPACITY_KNOWN)||((unsigned long long)lba+count<=m->sectors);
}
static void io_failed(u32 id){
    /* A timed-out removable transfer must not leave cached filesystem state
       writable merely because the port's connected bit is still set. */
    if(g_disks[id].recovery)disk_media_lost(id);
    else (void)disk_check_media(id);
}

/* Transfer retry policy: one attempt plus at most three retries (4 total)
   for sector reads/writes. Only the final failure reaches io_failed, so media
   loss/quarantine and filesystem error reporting happen once, after retries.
   Retries stop early on anything definitive the core can observe: media
   generation change, removal, quarantine, read-only media or a range that no
   longer fits (media_range re-validates through the driver's media check).
   Drivers that retire their transport after an ambiguous transfer (xHCI BOT,
   RTS5129) report the medium absent/offline here, so no retry is issued.
   A rewrite of the same caller buffer to the same LBAs is idempotent and
   finishes before the call returns, so write ordering against later flush
   barriers is unchanged. Flush is deliberately NOT retried: per ATA/SCSI a
   failed cache flush may already have dropped the failing cached sectors, and
   a second flush would then report a durability that does not exist.
   The disk layer is single-threaded with shared bounce buffers and may run
   inside task-0 disk callbacks, so the backoff never yields or sleeps; it is
   a short bounded spin that keeps audio DMA serviced. */
#define DISK_IO_ATTEMPTS 4U
static void retry_backoff(u32 retry) {
    service_audio();
    for (volatile u32 spin = 0; spin < (retry << 19); spin++) {
#if defined(__i386__) || defined(__x86_64__)
        __asm__ volatile ("pause");
#else
        __asm__ volatile ("" ::: "memory");
#endif
    }
    service_audio();
}
static int retry_allowed(u32 id,u32 generation,u32 lba,u32 count,int write,u32* attempt) {
    if(++*attempt>=DISK_IO_ATTEMPTS)return 0;
    g_disks[id].seen=0;
    if(g_disks[id].quarantined||g_disks[id].media_generation!=generation)return 0;
    retry_backoff(*attempt);
    return media_range(id,lba,count,write)&&g_disks[id].media_generation==generation&&
        !g_disks[id].quarantined;
}

void disk_set_identity(u32 id,u32 bus,u32 location) {
    if(id>=g_disk_count)return;
    if(g_disks[id].bus!=bus||g_disks[id].location!=location){
        cache_forget(id);
        g_disks[id].flush=0;
        g_disks[id].reader_info=0;
    }
    g_disks[id].bus=bus;g_disks[id].location=location;
    if(bus==DISK_BUS_USB)g_disks[id].media.medium=STORAGE_MEDIUM_USB;
    if(bus==DISK_BUS_BCM2835_SD)g_disks[id].media.medium=STORAGE_MEDIUM_SD;
}
int disk_get_binding(u32 id,struct DiskBinding* out) {
    if(id>=g_disk_count||!out||!g_disks[id].present)return 0;
    const struct DiskDevice* d=&g_disks[id];
    *out=(struct DiskBinding){id,d->bus,d->location,
        {d->read_sector,d->write_sector,d->read_many,d->write_many,d->context}};
    return 1;
}
int disk_replace(u32 id,const struct DiskOps* ops,const char* driver) {
    if(id>=g_disk_count||!ops||!ops->read||!driver)return 0;
    cache_forget(id);
    struct DiskDevice* d=&g_disks[id];
    d->read_sector=ops->read;d->write_sector=ops->write;
    d->read_many=ops->read_many;d->write_many=ops->write_many;
    d->context=ops->context;d->driver=driver;
    /* A replacement transport must supply its own durability contract. */
    d->flush=0;
    d->reader_info=0;
    return 1;
}
void disk_forbid_writes(u32 id) {
    if(id>=g_disk_count)return;
    g_disks[id].write_sector=0;g_disks[id].write_many=0;g_disks[id].media.flags|=STORAGE_READ_ONLY;
}
int disk_set_reader_info(u32 id,disk_reader_info_fn info) {
    if(id>=g_disk_count||!g_disks[id].present)return 0;
    g_disks[id].reader_info=info;return 1;
}
int disk_reader_info(struct StorageReaderRequest* r) {
    if(!r||r->size!=sizeof(*r))return STORAGE_INVALID;
    u32 index=r->index;
    *r=(struct StorageReaderRequest){.size=sizeof(*r),.index=index};
    if(index>=g_disk_count)return STORAGE_END;
    const struct DiskDevice* d=&g_disks[index];
    r->disk_id=index;r->bus=d->bus;r->location=d->location;
    for(u32 i=0;d->driver&&d->driver[i]&&i+1<sizeof(r->driver);i++)r->driver[i]=d->driver[i];
    if(!d->reader_info)return STORAGE_UNSUPPORTED;
    struct RtsxInfo info={.size=sizeof(info)};
    if(d->reader_info(d->location,&info)!=1)return STORAGE_BUSY;
    if(info.size<RTSX_INFO_V1_SIZE||info.size>sizeof(info)||
       info.version!=RTSX_INFO_VERSION||info.location!=d->location)return STORAGE_IO;
    r->info=info;return STORAGE_OK;
}
int disk_replace_wrapped(const struct DiskBinding* previous,u32 generation,
                         const struct DiskOps* ops,const char* driver) {
    if(io_depth||!previous||previous->id>=g_disk_count)return 0;
    DISK_IO_SCOPE;
    struct DiskDevice* d=&g_disks[previous->id];
    const struct DiskOps* old=&previous->ops;
    if(!d->present||d->media_generation!=generation||
       d->bus!=previous->bus||d->location!=previous->location||
       d->read_sector!=old->read||d->write_sector!=old->write||
       d->read_many!=old->read_many||d->write_many!=old->write_many||
       d->context!=old->context)return 0;
    /* Preserve only the current pinned leaf callbacks, never a callback indexed through
       the mutable registry or a copied callback supplied by the wrapper. */
    disk_flush_fn flush=d->flush;
    disk_reader_info_fn reader_info=d->reader_info;
    if(!disk_replace(previous->id,ops,driver))return 0;
    d->flush=flush;
    d->reader_info=reader_info;
    return 1;
}
const char* disk_get_driver(u32 id) {
    return id<g_disk_count?g_disks[id].driver:"unknown";
}

usize disk_get_count(void) {
    return g_disk_count;
}

u32 disk_get_id(usize index) {
    if (index >= g_disk_count || !g_disks[index].present) {
        return DISK_ID_INVALID;
    }
    return (u32)index;
}

const char* disk_get_name(u32 disk_id) {
    if (disk_id >= g_disk_count || !g_disks[disk_id].present) {
        return "UNKNOWN";
    }
    return g_disks[disk_id].name;
}

#if DISK_BATCH_SECTORS >= 32
#include "lazy_writes.h"
#endif

int disk_read_sector(u32 disk_id, u32 lba, void* out_sector) {
    DISK_IO_SCOPE;
    struct DiskDevice* disk;
    service_audio();
    lazy_check();

    if (!media_range(disk_id,lba,1,0) || !out_sector) {
        return 0;
    }
    disk = &g_disks[disk_id];
    if (!disk->present || !disk->read_sector) {
        io_failed(disk_id);
        return 0;
    }
#if DISK_BATCH_SECTORS >= 32
    const u8* cached = cache_read(disk_id, lba);
    if (cached) {
        memory_copy(out_sector, cached, DISK_SECTOR_SIZE);
        service_audio();
        return 1;
    }
    if (!media_range(disk_id,lba,1,0)) return 0;
#endif
    u32 generation = disk->media_generation, attempt = 0;
    u32 begin = io_clock();
    while (!disk->read_sector(disk->context, lba, g_read_bounce)) {
        if (!retry_allowed(disk_id, generation, lba, 1, 0, &attempt)) {
            io_failed(disk_id);
            return 0;
        }
    }
    io_done(disk_id, lba, 1, 0, begin);
    memory_copy(out_sector, g_read_bounce, DISK_SECTOR_SIZE);
    lazy_overlay(disk_id, lba, 1, out_sector);
    service_audio();
    return 1;
}

int disk_write_sector(u32 disk_id, u32 lba, const void* in_sector) {
    DISK_IO_SCOPE;
    struct DiskDevice* disk;
    service_audio();

    if (!media_range(disk_id,lba,1,1) || !in_sector) {
        return 0;
    }
    disk = &g_disks[disk_id];
    if (!disk->present || !disk->write_sector) {
        return 0;
    }

    lazy_forget(disk_id, lba, 1);
    cache_drop(disk_id, lba, 1);
    /* Hardware drivers only receive an identity-mapped, DMA-safe buffer.
       Refill it on every attempt: a failed driver may have touched it. */
    u32 generation = disk->media_generation, attempt = 0;
    int result;
    u32 begin = io_clock();
    for (;;) {
        memory_copy(g_write_bounce, in_sector, DISK_SECTOR_SIZE);
        result = disk->write_sector(disk->context, lba, g_write_bounce) ? 1 : 0;
        if (result || !retry_allowed(disk_id, generation, lba, 1, 1, &attempt)) break;
    }
    io_done(disk_id, lba, 1, 1, begin);
    if(!result)io_failed(disk_id);
    service_audio();
    return result;
}

int disk_set_bulk(u32 id, disk_read_many_fn read, disk_write_many_fn write) {
    if (id >= g_disk_count || !g_disks[id].present) return 0;
    if(g_disks[id].read_many!=read||g_disks[id].write_many!=write)g_disks[id].flush=0;
    g_disks[id].read_many = read;
    g_disks[id].write_many = write;
    return 1;
}

int disk_read_sectors(u32 id, u32 lba, u32 count, void* out) {
    DISK_IO_SCOPE;
    lazy_check();
    if (!media_range(id,lba,count,0) || !out) return 0;
    u8* p = out;
    while (count) {
#if DISK_BATCH_SECTORS >= 32
        /* Large reads go straight to the drive. */
        u32 part = CACHE_SECTORS - lba % CACHE_SECTORS;
        if (part > count) part = count;
        const u8* cached = count < CACHE_SECTORS && media_range(id,lba,count,0) ? cache_read(id, lba) : 0;
        if (cached) {
            memory_copy(p, cached, part * DISK_SECTOR_SIZE);
            service_audio();
            p += part * DISK_SECTOR_SIZE; lba += part; count -= part;
            continue;
        }
#endif
        u32 n = count > DISK_BATCH_SECTORS ? DISK_BATCH_SECTORS : count;
        service_audio();
        if (g_disks[id].read_many) {
            if (!media_range(id,lba,n,0))return 0;
            u32 generation = g_disks[id].media_generation, attempt = 0, begin = io_clock();
            while (!g_disks[id].read_many(g_disks[id].context, lba, n, g_bulk_bounce))
                if (!retry_allowed(id, generation, lba, n, 0, &attempt)) {io_failed(id);return 0;}
            io_done(id, lba, n, 0, begin);
            memory_copy(p, g_bulk_bounce, n * DISK_SECTOR_SIZE);
            lazy_overlay(id, lba, n, p);
        } else {
            for (u32 i=0; i<n; i++) if (!disk_read_sector(id,lba+i,p+i*512U)) return 0;
        }
        service_audio();
        p += n * DISK_SECTOR_SIZE; lba += n; count -= n;
    }
    return 1;
}

int disk_write_sectors(u32 id, u32 lba, u32 count, const void* in) {
    DISK_IO_SCOPE;
    if (!media_range(id,lba,count,1) || !in) return 0;
    lazy_forget(id, lba, count);
    cache_drop(id, lba, count);
    const u8* p = in;
    while (count) {
        u32 n = count > DISK_BATCH_SECTORS ? DISK_BATCH_SECTORS : count;
        service_audio();
        if (g_disks[id].write_many) {
            if (!media_range(id,lba,n,1))return 0;
            u32 generation = g_disks[id].media_generation, attempt = 0, begin = io_clock();
            for (;;) {
                memory_copy(g_bulk_bounce,p,n*DISK_SECTOR_SIZE);
                if (g_disks[id].write_many(g_disks[id].context,lba,n,g_bulk_bounce)) break;
                if (!retry_allowed(id, generation, lba, n, 1, &attempt)) {io_failed(id);return 0;}
            }
            io_done(id, lba, n, 1, begin);
        } else {
            for (u32 i=0; i<n; i++) if (!disk_write_sector(id,lba+i,p+i*512U)) return 0;
        }
        service_audio();
        p += n * DISK_SECTOR_SIZE; lba += n; count -= n;
    }
    return 1;
}

int disk_set_flush(u32 id, disk_flush_fn flush) {
    if(id>=g_disk_count||!g_disks[id].present||io_depth)return 0;
    g_disks[id].flush=flush;
    return 1;
}

int disk_flush_supported(u32 id) {
    if(id>=g_disk_count)return 0;
    const struct DiskDevice* d=&g_disks[id];
    return d->present&&d->flush&&d->write_sector&&!d->quarantined&&!d->flush_unsupported&&
        !(d->media.flags&(STORAGE_READ_ONLY|STORAGE_NO_MEDIA));
}

int disk_flush_unavailable(u32 id) {
    return id<g_disk_count&&g_disks[id].present&&g_disks[id].flush_unsupported;
}

int disk_flush(u32 id) {
    /* Disk operations are synchronous. Hold the existing scheduler I/O guard
       across the command and both media checks; never interleave a barrier
       into a shared bounce-buffer transfer or call back recursively. */
    if(io_depth||!disk_flush_supported(id))return 0;
    DISK_IO_SCOPE;
    struct DiskDevice* d=&g_disks[id];
    u32 generation=d->media_generation;
    if(!disk_check_media(id)||!disk_flush_supported(id)||
       generation!=d->media_generation)return 0;
    __asm__ volatile ("" ::: "memory");
    int result=d->flush(d->location);
    __asm__ volatile ("" ::: "memory");
    if(result==DISK_FLUSH_UNSUPPORTED&&!d->flush_verified&&disk_check_media(id)&&disk_flush_supported(id)&&
       generation==d->media_generation){
        /* Missing durability support is not hardware write protection. Keep
           the result unsuccessful so filesystems choose their warning policy.
           A formerly working barrier disappearing is never this fallback. */
        d->flush_unsupported=1;
        return 0;
    }
    int ok=result==1;
    if(ok)ok=disk_check_media(id)&&disk_flush_supported(id)&&
        generation==d->media_generation;
    if(!ok){
        disk_media_lost(id);
        disk_quarantine_media(id);
    }else d->flush_verified=1;
    return ok;
}
