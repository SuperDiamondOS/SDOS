#ifndef SDOS_FAT32_SPACE_IMPL_H
#define SDOS_FAT32_SPACE_IMPL_H

#include "storage_space.h"

/* Include at the end of fat32.c. Forward-declare the five hooks after
   Fat32Mount. Call reset on filesystem reset/uncertain FAT flush; invalidate
   disk on media change; invalidate mount before slot reuse and on FAT errors.
   Call fat_changed once per accepted first-FAT edit (also in a dirty batch),
   passing the masked previous entry and new value. Failed later copies must
   invalidate. A mount-slot swap after queries likewise requires reset.
   prepare_write must succeed BEFORE any changed FAT cache entry is accepted;
   equal entries need no preflight or change hook. It invalidates stale
   persisted FSInfo hints. Queries themselves remain strictly read-only. */
struct Fat32SpaceCache {
    u32 next, free_clusters, generation, epoch;
};
static struct Fat32SpaceCache fat_space[FS_MAX_MOUNTS];
static u8 fat_space_hints_unknown[FS_MAX_MOUNTS];

static void fat32_space_invalidate_mount(const struct Fat32Mount* mount) {
    struct Fat32SpaceCache* s=&fat_space[mount-g_mounts];
    s->next=0;s->free_clusters=0;s->generation=0;s->epoch++;
    fat_space_hints_unknown[mount-g_mounts]=0;
}

static void fat32_space_reset(void) {
    for(usize i=0;i<FS_MAX_MOUNTS;i++)fat32_space_invalidate_mount(&g_mounts[i]);
}

static void fat32_space_invalidate_disk(u32 disk) {
    for(usize i=0;i<g_mount_count;i++)
        if(g_mounts[i].disk_id==disk)fat32_space_invalidate_mount(&g_mounts[i]);
}

static void fat32_space_fat_changed(const struct Fat32Mount* mount,u32 cluster,
                                   u32 old_value,u32 new_value) {
    struct Fat32SpaceCache* s=&fat_space[mount-g_mounts];
    s->epoch++;
    if(!s->next||s->generation!=mount->generation||cluster<2||cluster>=s->next)return;
    int was_free=!(old_value&0x0fffffffU),is_free=!(new_value&0x0fffffffU);
    if(was_free==is_free)return;
    if(is_free) {
        if(s->free_clusters>=s->next-2U){fat32_space_invalidate_mount(mount);return;}
        s->free_clusters++;
    } else {
        if(!s->free_clusters){fat32_space_invalidate_mount(mount);return;}
        s->free_clusters--;
    }
}

/* Invalidate advisory counts before accepting any allocation change, not
   afterwards: a power loss must not leave a formerly exact count advertised
   as current. Never rewrite a boot sector or unrecognized reserved sector. */
static int fat32_space_prepare_write(const struct Fat32Mount* mount) {
    usize slot=(usize)(mount-g_mounts);
    if(slot>=g_mount_count||!mount_live(mount)||(mount->flags&STORAGE_READ_ONLY))return 0;
    if(fat_space_hints_unknown[slot])return 1;
    u32 reserved=read_u16(mount->boot_identity+14),primary=read_u16(mount->boot_identity+48);
    u32 backup_boot=read_u16(mount->boot_identity+50);
    if(!primary||primary==0xffffU||primary>=reserved){fat_space_hints_unknown[slot]=1;return 1;}
    u32 locations[2]={primary,0};
    if(backup_boot&&backup_boot!=0xffffU&&backup_boot<reserved&&primary<reserved-backup_boot)
        locations[1]=backup_boot+primary;
    u8 info[512];
    u32 epoch=generation(mount->disk_id);
    for(u32 i=0;i<2;i++){
        if(!locations[i])continue;
        u32 lba=mount->partition_start_lba+locations[i];
        if(!disk_read_sector(mount->disk_id,lba,info)||!mount_live(mount)||generation(mount->disk_id)!=epoch)return 0;
        if(read_u32(info)!=0x41615252U||read_u32(info+484)!=0x61417272U||read_u32(info+508)!=0xaa550000U)continue;
        if(read_u32(info+488)==0xffffffffU&&read_u32(info+492)==0xffffffffU)continue;
        write_u32(info+488,0xffffffffU);write_u32(info+492,0xffffffffU);
        if(!disk_write_sector(mount->disk_id,lba,info)||!mount_live(mount)||generation(mount->disk_id)!=epoch)return 0;
    }
    fat_space_hints_unknown[slot]=1;
    return 1;
}

/* Never evict the shared FAT cache: eviction could flush a dirty batch.
   Resident entries include accepted writes. Bulk reads stop at cached sectors
   rather than overwriting them or counting their older on-disk contents. */
static const u8* fat32_space_cached(const struct Fat32Mount* mount,u32 sector) {
    u32 lba=mount->fat_start_lba+sector;
    for(u32 i=0;i<8;i++)
        if(fat_cache[i].valid&&fat_cache[i].disk==mount->disk_id&&
           fat_cache[i].generation==mount->generation&&fat_cache[i].lba==lba)
            return fat_cache[i].data;
    return 0;
}

int fat32_volume_space(struct StorageSpaceRequest* r) {
    FAT_IO_SCOPE;
    if(!r)return STORAGE_INVALID;
    r->flags=0;r->total_bytes=r->used_bytes=r->free_bytes=0;
    usize n=0;while(n<sizeof(r->mount_path)&&r->mount_path[n])n++;
    if(r->size!=sizeof(*r)||!n||n==sizeof(r->mount_path))return STORAGE_INVALID;
    if(!g_initialized||fat_batch||fat_io_depth>1)return STORAGE_BUSY;
    const struct Fat32Mount* mount=0;
    for(usize i=0;i<g_mount_count;i++)
        if(g_mounts[i].mount_path[0]&&strings_equal_ci(r->mount_path,g_mounts[i].mount_path)){
            mount=&g_mounts[i];break;
        }
    if(!mount)return STORAGE_INVALID;
    r->flags=mount->flags&STORAGE_READ_ONLY;
    if(!mount_live(mount)) {
        fat32_space_invalidate_mount(mount);r->flags|=STORAGE_NO_MEDIA;return STORAGE_IO;
    }
    char normalized[1024];
    if(users_fs_prepare(r->mount_path,normalized,sizeof(normalized),0))return STORAGE_DENIED;
    if(!strings_equal_ci(normalized,mount->mount_path))return STORAGE_INVALID;
    struct DiskMedia media;
    if(disk_get_media(mount->disk_id,&media))r->flags|=media.flags&STORAGE_READ_ONLY;
    if(mount->backend)return backend_result(mount->backend->space(mount->backend_context,r));
    struct Fat32SpaceCache* s=&fat_space[mount-g_mounts];
    if(s->generation!=mount->generation)fat32_space_invalidate_mount(mount);
    if(!s->next){s->next=2;s->free_clusters=0;s->generation=mount->generation;}
    u32 end=max_data_clusters(mount);
    if(end<2||!mount->sectors_per_cluster||
       (unsigned long long)end>(unsigned long long)mount->sectors_per_fat*128U){
        fat32_space_invalidate_mount(mount);return STORAGE_IO;
    }
    /* FSInfo is advisory and this driver does not maintain its clean-shutdown
       protocol. Scan allocation entries, not files; never publish that hint
       as an actual count. The existing write hooks keep verified counts hot. */
    u8 scratch[8U*512U];
    for(u32 step=0;step<8&&s->next<end;step++) {
        u32 first=s->next,epoch=s->epoch,sector=first/128U;
        u32 count=1,last_sector=(end-1U)/128U;
        const u8* data=fat32_space_cached(mount,sector);
        if(data) {
            /* A media callback may yield to another reader and recycle the
               shared cache entry without changing this volume's epoch. */
            memory_copy(scratch,data,512);data=scratch;
        }else {
            while(count<8&&sector+count<=last_sector&&
                  !fat32_space_cached(mount,sector+count))count++;
            if(disk_read_sectors(mount->disk_id,mount->fat_start_lba+sector,count,scratch))data=scratch;
        }
        if(!data){
            fat32_space_invalidate_mount(mount);
            if(!mount->ready||mount->generation!=generation(mount->disk_id))r->flags|=STORAGE_NO_MEDIA;
            return STORAGE_IO;
        }
        if(!mount_live(mount)) {
            fat32_space_invalidate_mount(mount);r->flags|=STORAGE_NO_MEDIA;return STORAGE_IO;
        }
        /* Disk callbacks can notify media/reset or mutate a counted cluster.
           Do not commit the stale read over the hook's updated state. */
        if(s->epoch!=epoch)return STORAGE_BUSY;
        u32 limit=(sector+count)*128U,free_count=0;
        if(limit>end)limit=end;
        for(u32 cluster=first;cluster<limit;cluster++)
            if(!(read_u32(data+(cluster-sector*128U)*4U)&0x0fffffffU))free_count++;
        s->free_clusters+=free_count;s->next=limit;
    }
    if(s->next!=end)return STORAGE_BUSY;
    if(s->free_clusters>mount->data_clusters){fat32_space_invalidate_mount(mount);return STORAGE_IO;}
    unsigned long long cluster_bytes=(unsigned long long)mount->sectors_per_cluster*512U;
    r->total_bytes=(unsigned long long)mount->data_clusters*cluster_bytes;
    r->free_bytes=(unsigned long long)s->free_clusters*cluster_bytes;
    r->used_bytes=r->total_bytes-r->free_bytes;
    return STORAGE_OK;
}

#endif
