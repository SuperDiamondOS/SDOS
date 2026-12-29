#include "fat32.h"
#include "disk.h"
#include "disk_recovery.h"
#include "user_home.h"
#include "fs_dispatch.h"
/* BOOT2 and small host tests do not link the full filesystem dispatcher. */
__attribute__((weak)) int fs_dispatch_path(const char* p){(void)p;return 0;}
__attribute__((weak)) int fs_dispatch_metadata(const char* p){(void)p;return 0;}
__attribute__((weak)) int fs_dispatch_access(const char* p,u32 u,u32 g,int w){(void)p;(void)u;(void)g;(void)w;return 1;}
__attribute__((weak)) int fs_dispatch_stat(const char* p,usize* n,int* d){(void)p;(void)n;(void)d;return -1;}
__attribute__((weak)) int fs_dispatch_list(const char* p,usize i,struct FsDirEntry* e){(void)p;(void)i;(void)e;return -1;}
__attribute__((weak)) int fs_dispatch_read(const char* p,usize o,void* d,usize n,usize* r){(void)p;(void)o;(void)d;(void)n;(void)r;return -1;}
/* Directory APIs use zero for both EOF and failure. Security metadata readers
   use this counter to reject a partial scan after an underlying I/O failure. */
static u32 read_errors;
/* Where a write was refused last: count, line, cluster or sector. For a debugger. */
volatile u32 fat32_write_refused[3];
static int refused(u32 line,u32 what){fat32_write_refused[0]++;fat32_write_refused[1]=line;fat32_write_refused[2]=what;return 0;}
u32 fat32_read_errors(void){return read_errors;}
static int tracked_read_sector(u32 disk,u32 lba,void* out){
    int ok=disk_read_sector(disk,lba,out);if(!ok)read_errors++;return ok;
}
static int tracked_read_sectors(u32 disk,u32 lba,u32 count,void* out){
    int ok=disk_read_sectors(disk,lba,count,out);if(!ok)read_errors++;return ok;
}
#define disk_read_sector tracked_read_sector
#define disk_read_sectors tracked_read_sectors
/* BOOT2 links this filesystem without the full kernel's account subsystem. */
__attribute__((weak)) int users_fs_is_internal(void){return 0;}
__attribute__((weak)) int users_fs_prepare(const char* path,char* out,usize cap,int write){
    (void)write;return sdos_expand_home(path,out,cap);
}
__attribute__((weak)) int volume_delete_link(const char* path){(void)path;return 0;}
__attribute__((weak)) int volume_readlink(const char* path,char* out,usize cap){(void)path;(void)out;(void)cap;return -1;}
__attribute__((weak)) int volume_refuse_link_mutation(const char* path){(void)path;return 0;}
__attribute__((weak)) int volume_list_extra(const char* path,usize index,struct FsDirEntry* out,usize* physical){(void)path;(void)out;*physical=index;return 0;}

#define FAT_PARTITION_TYPE_CHS 0x0B
#define FAT_PARTITION_TYPE_LBA 0x0C
#define FAT_ATTR_HIDDEN 0x02
#define FAT_ATTR_SYSTEM 0x04
#define FAT_ATTR_DIRECTORY 0x10
#define FAT_ATTR_VOLUME_ID 0x08
#define FAT_ATTR_LFN 0x0F
#define FAT32_EOC 0x0FFFFFF8U

struct Fat32Mount {
    const struct FsMountedBackend* backend;
    void* backend_context;
    int ready;
    u32 generation;
    int required_fault;
    u8 boot_identity[90];
    u32 total_sectors, flags;
    u32 disk_id;
    u32 partition_start_lba;
    u32 disk_signature;
    u32 fat_start_lba;
    u32 data_start_lba;
    u32 sectors_per_fat;
    u32 data_clusters;
    u32 root_cluster;
    u32 volume_id;
    u8 sectors_per_cluster;
    u8 num_fats;
    char mount_path[FS_MOUNT_PATH_MAX];
    char part_uuid[FS_PART_UUID_MAX];
    char label[12];
};

struct DirEntryInfo {
    u32 cluster;
    u32 size;
    u8 attributes;
    u32 dir_entry_lba;
    u16 dir_entry_offset;
    u32 parent_cluster;
    usize first_dir_index;
    usize dir_entry_index;
    usize lfn_count;
    char name[FS_NAME_MAX];
    char short_name[11];
};

static void fat32_space_reset(void);
static void fat32_space_invalidate_disk(u32 disk);
static void fat32_space_invalidate_mount(const struct Fat32Mount* mount);
static void fat32_space_fat_changed(const struct Fat32Mount* mount,u32 cluster,u32 old_value,u32 new_value);
static int fat32_space_prepare_write(const struct Fat32Mount* mount);

static int resolve_mount_from_path(const char* path, const struct Fat32Mount** out_mount, const char** out_inner_path);
static int find_in_directory(const struct Fat32Mount* mount, u32 directory_cluster, const char* wanted_name, struct DirEntryInfo* out_entry);

static struct Fat32Mount g_mounts[FS_MAX_MOUNTS];
static usize g_mount_count = 0;
static int g_data_mount = -1;
static int g_initialized = 0;
static u8 sector_buffer[512];
static u32 g_boot_hint_disk_signature = 0;
static u32 g_boot_hint_partition_lba = 0;

/* Read-through FAT metadata, with write-through updates to every FAT copy. */
static struct {
    int valid, dirty;
    u32 disk, lba, generation;
    u8 data[512];
} fat_cache[8];
static u32 fat_cache_replace;
static int fat_batch;
static u32 fat_io_depth;
static void fat_io_leave(int* unused){(void)unused;fat_io_depth--;}
/* Guard every public operation, including early exits and nested metadata I/O.
   A task-0 disk callback can yield; recovery must never enter beneath it. */
extern void task_storage_enter(void) __attribute__((weak));
#define FAT_IO_SCOPE int fat_scope __attribute__((cleanup(fat_io_leave),unused))=\
    ((task_storage_enter?task_storage_enter():(void)0),fat_io_depth++,0)
extern int disk_io_busy(void) __attribute__((weak));
int fat32_required_busy(void){return fat_io_depth||fat_batch||(disk_io_busy&&disk_io_busy());}
static u32 next_free[FS_MAX_MOUNTS];
static struct {
    const struct Fat32Mount* mount;
    u32 first, index, cluster;
} read_cursors[8];
static u32 read_cursor_replace;
static struct {
    const struct Fat32Mount* mount;
    u32 first, count, last;
} chain_hints[8];
/* Small boot/test link targets may not supply the optional media extension. */
extern int disk_check_media(u32) __attribute__((weak));
extern u32 disk_media_generation(u32) __attribute__((weak));
extern void disk_quarantine_media(u32) __attribute__((weak));
extern void volume_mount_changed(usize) __attribute__((weak));
extern int disk_recovery_presence(u32) __attribute__((weak));
extern int disk_recovery_probe(u32) __attribute__((weak));
extern int disk_recovery_read(u32,u32,void*) __attribute__((weak));
extern int disk_recovery_accept(u32) __attribute__((weak));
extern void storage_required_restored(u32) __attribute__((weak));
static u8 recovery_stage[DISK_MAX_DEVICES];
static usize recovery_mount[DISK_MAX_DEVICES];
/* Counts what is written, so that places remembered in folders (list_place) end with any change. */
static u32 writes_done;
/* May stay in memory for some seconds while a program asked for that: disk/lazy_writes.h. */
extern int disk_write_lazily(u32,u32,const void*) __attribute__((weak));
extern int disk_write_piece(u32,u32,u32,const void*) __attribute__((weak));
static int write_counted(u32 disk,u32 lba,const void* data){
    writes_done++;
    return disk_write_lazily?disk_write_lazily(disk,lba,data):disk_write_sector(disk,lba,data);
}
static u32 generation(u32 disk){return disk_media_generation?disk_media_generation(disk):1;}
static int media_available(u32 disk){return !disk_check_media||disk_check_media(disk);}
u32 fat32_required_disk_mask(u32 disk){
    u32 mask=0;
    if(g_mount_count&&g_mounts[0].disk_id==disk)mask|=FAT32_REQUIRED_SYS;
    if(g_data_mount>=0&&g_mounts[g_data_mount].disk_id==disk)mask|=FAT32_REQUIRED_DATA;
    return mask;
}
u32 fat32_required_missing_mask(void){
    u32 mask=0;
    if(g_mount_count&&g_mounts[0].required_fault)mask|=FAT32_REQUIRED_SYS;
    if(g_data_mount>=0&&g_mounts[g_data_mount].required_fault)mask|=FAT32_REQUIRED_DATA;
    return mask;
}
void fat32_disk_changed(u32 disk){
    fat32_space_invalidate_disk(disk);
    /* No flushing here: dirty sectors belong to the previous media epoch. */
    for(u32 i=0;i<8;i++){
        if(fat_cache[i].disk==disk)fat_cache[i].valid=fat_cache[i].dirty=0;
        if(read_cursors[i].mount&&read_cursors[i].mount->disk_id==disk)read_cursors[i].mount=0;
        if(chain_hints[i].mount&&chain_hints[i].mount->disk_id==disk)chain_hints[i].mount=0;
    }
    for(usize i=0;i<g_mount_count;i++)if(g_mounts[i].disk_id==disk){
        struct Fat32Mount* m=&g_mounts[i];
        m->ready=0;next_free[i]=0;
        if(i==0||(int)i==g_data_mount){
            m->required_fault=1;
            if(disk_quarantine_media)disk_quarantine_media(disk);
        }else m->mount_path[0]=0;
        if(volume_mount_changed)volume_mount_changed(i);
    }
}
static int mount_live(const struct Fat32Mount* m){
    if(!m->ready||m->required_fault||!media_available(m->disk_id))return 0;
    if(m->generation!=generation(m->disk_id)){fat32_disk_changed(m->disk_id);return 0;}
    return m->ready;
}
/* Legacy bool directory APIs cannot distinguish EOF from a backend's failed
 * scan. Permission readers watch this counter, including bounds/corruption
 * failures, so they never accept only the successfully enumerated ACLs. */
static int backend_result(int rc){if(rc<0)read_errors++;return rc;}

static void invalidate_chain_hints(void) {
    for (u32 i = 0; i < 8; i++) chain_hints[i].mount = 0;
}

static int flush_fat_cache(void) {
    int ok=1;
    for (u32 i=0;i<8;i++) if(fat_cache[i].valid && fat_cache[i].dirty) {
        u32 disk=fat_cache[i].disk;
        if(!media_available(disk)||!fat_cache[i].valid||fat_cache[i].generation!=generation(disk)){
            fat_cache[i].valid=fat_cache[i].dirty=0;ok=0;continue;
        }
        if(!write_counted(fat_cache[i].disk,fat_cache[i].lba,fat_cache[i].data)) ok=0;
        fat_cache[i].dirty=0;
    }
    if(!ok) {
        for(u32 i=0;i<8;i++) fat_cache[i].valid=0;
        fat32_space_reset();
    }
    return ok;
}

static u8* cached_fat_sector(u32 disk, u32 lba) {
    if(!media_available(disk))return 0;
    for (u32 i=0; i<8; i++) {
        if(fat_cache[i].valid&&fat_cache[i].disk==disk&&fat_cache[i].generation!=generation(disk))
            fat_cache[i].valid=fat_cache[i].dirty=0;
        if (fat_cache[i].valid && fat_cache[i].disk==disk && fat_cache[i].lba==lba)
            return fat_cache[i].data;
    }
    u32 i=fat_cache_replace++ % 8;
    if(fat_cache[i].valid && fat_cache[i].dirty && !flush_fat_cache()) return 0;
    fat_cache[i].valid=0;
    fat_cache[i].dirty=0;
    if (!disk_read_sector(disk,lba,fat_cache[i].data)) return 0;
    fat_cache[i].disk=disk; fat_cache[i].lba=lba; fat_cache[i].generation=generation(disk);fat_cache[i].valid=1;
    return fat_cache[i].data;
}

static char to_upper(char c);

static void memory_copy(void* dst_ptr, const void* src_ptr, usize size) {
    u8* dst = (u8*)dst_ptr;
    const u8* src = (const u8*)src_ptr;
    usize i;

    for (i = 0; i < size; i++) {
        dst[i] = src[i];
    }
}

static int memory_equal(const void* a_ptr, const void* b_ptr, usize size) {
    const u8* a=a_ptr;
    const u8* b=b_ptr;
    for(usize i=0;i<size;i++)if(a[i]!=b[i])return 0;
    return 1;
}

static void string_copy(char* dst, const char* src, usize max_len) {
    usize i = 0;

    if (max_len == 0) {
        return;
    }

    while (src[i] && i + 1 < max_len) {
        dst[i] = src[i];
        i++;
    }

    dst[i] = 0;
}

static int strings_equal(const char* a, const char* b) {
    usize i = 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i]) {
            return 0;
        }
        i++;
    }
    return a[i] == 0 && b[i] == 0;
}

static int strings_equal_ci(const char* a, const char* b) {
    usize i = 0U;
    while (a && b && a[i] && b[i]) {
        if (to_upper(a[i]) != to_upper(b[i])) return 0;
        i++;
    }
    return a && b && a[i] == 0 && b[i] == 0;
}

static void append_char(char* dst, usize* len, usize max_len, char c) {
    if (*len + 1 >= max_len) {
        return;
    }
    dst[*len] = c;
    (*len)++;
    dst[*len] = 0;
}

static int is_printable_ascii(u8 c) {
    return c >= 32 && c <= 126;
}

static u16 read_u16(const u8* p) {
    return (u16)(p[0] | ((u16)p[1] << 8));
}

static u32 read_u32(const u8* p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static void write_u32(u8* p, u32 value) {
    p[0] = (u8)(value & 0xFF);
    p[1] = (u8)((value >> 8) & 0xFF);
    p[2] = (u8)((value >> 16) & 0xFF);
    p[3] = (u8)((value >> 24) & 0xFF);
}

static void write_u16(u8* p, u16 value) {
    p[0] = (u8)(value & 0xFF);
    p[1] = (u8)((value >> 8) & 0xFF);
}

static char to_upper(char c) {
    if (c >= 'a' && c <= 'z') {
        return (char)(c - ('a' - 'A'));
    }
    return c;
}

static int is_space(char c) {
    return c == ' ' || c == '\t';
}

static void hex32_to_string(u32 value, char out[9]) {
    static const char hex[] = "0123456789ABCDEF";
    int i;

    for (i = 0; i < 8; i++) {
        out[7 - i] = hex[value & 0x0F];
        value >>= 4;
    }
    out[8] = 0;
}

/* Data clusters are 2..data_clusters+1. Mount caps data_clusters at
   0x0FFFFFF5, so the bad marker 0x0FFFFFF7 and EOC are never valid. */
static int cluster_valid(const struct Fat32Mount* mount, u32 cluster) {
    return cluster >= 2U && cluster - 2U < mount->data_clusters;
}

/* Callers pass only cluster_valid() clusters; never wraps for those. */
static u32 cluster_to_lba(const struct Fat32Mount* mount, u32 cluster) {
    return mount->data_start_lba + (cluster - 2U) * (u32)mount->sectors_per_cluster;
}

static int valid_short_char(char c);

static int pack_component_83(const char* component, char out_name[11]) {
    usize index = 0;
    int seen_dot = 0;
    usize out_index = 0;
    usize ext_index = 8;

    for (index = 0; index < 11; index++) {
        out_name[index] = ' ';
    }

    index = 0;
    while (component[index] && component[index] != '/' && component[index] != '\\') {
        char c = component[index];

        if (is_space(c)) {
            return 0;
        }

        if (c == '.') {
            if (seen_dot || out_index == 0) {
                return 0;
            }
            seen_dot = 1;
            index++;
            continue;
        }

        /* `+ , ; = [ ]` etc. are illegal in short names: use LFN + alias. */
        if (!valid_short_char(c)) {
            return 0;
        }
        c = to_upper(c);

        if (!seen_dot) {
            if (out_index >= 8) {
                return 0;
            }
            out_name[out_index++] = c;
        } else {
            if (ext_index >= 11) {
                return 0;
            }
            out_name[ext_index++] = c;
        }

        index++;
    }

    return out_name[0] != ' ';
}

static const char* next_component(const char* path,
                                  char out_name[FS_NAME_MAX]) {
    const char* p = path;
    usize length = 0U;

    while (*p == '/' || *p == '\\') {
        p++;
    }

    if (*p == 0) {
        return 0;
    }

    while (p[length] && p[length] != '/' && p[length] != '\\') {
        if (length + 1U >= FS_NAME_MAX) return 0;
        out_name[length] = p[length];
        length++;
    }
    out_name[length] = 0;
    p += length;

    while (*p == '/' || *p == '\\') {
        p++;
    }

    return length != 0U ? p : 0;
}

static int names_match_83(const u8* entry, const char name[11]) {
    usize i;
    for (i = 0; i < 11; i++) {
        if ((char)entry[i] != name[i]) {
            return 0;
        }
    }
    return 1;
}

static void entry_name_to_string(const u8* entry, char out_name[FS_NAME_MAX]) {
    usize len = 0;
    usize i;
    int has_ext = 0;

    out_name[0] = 0;

    for (i = 8; i < 11; i++) {
        if (entry[i] != ' ') {
            has_ext = 1;
            break;
        }
    }

    for (i = 0; i < 8; i++) {
        if (entry[i] == ' ') {
            break;
        }
        append_char(out_name, &len, FS_NAME_MAX, is_printable_ascii(entry[i]) ? (char)entry[i] : '?');
    }

    if (has_ext) {
        append_char(out_name, &len, FS_NAME_MAX, '.');
        for (i = 8; i < 11; i++) {
            if (entry[i] == ' ') {
                break;
            }
            append_char(out_name, &len, FS_NAME_MAX, is_printable_ascii(entry[i]) ? (char)entry[i] : '?');
        }
    }
}

static int should_skip_lookup_entry(u8 first, u8 attr) {
    if (first == 0x00 || first == 0xE5) {
        return 1;
    }

    if (attr == FAT_ATTR_LFN) {
        return 1;
    }

    if ((attr & FAT_ATTR_VOLUME_ID) != 0) {
        return 1;
    }

    return 0;
}

static int should_skip_list_entry(u8 first, u8 attr) {
    if (should_skip_lookup_entry(first, attr)) {
        return 1;
    }

    if ((attr & FAT_ATTR_HIDDEN) != 0) {
        return 1;
    }

    if ((attr & FAT_ATTR_SYSTEM) != 0) {
        return 1;
    }

    return 0;
}

static u32 read_next_cluster(const struct Fat32Mount* mount, u32 cluster) {
    /* An out-of-range FAT index is corruption: report it like an I/O error. */
    if (!cluster_valid(mount, cluster)) {
        read_errors++;
        return 0;
    }
    u32 fat_offset = cluster * 4U;
    u32 sector_lba = mount->fat_start_lba + (fat_offset / 512U);
    u32 sector_offset = fat_offset % 512U;

    const u8* data=cached_fat_sector(mount->disk_id, sector_lba);
    if (!data) {
        return 0;
    }

    return read_u32(data + sector_offset) & 0x0FFFFFFFU;
}

/* Advance along a chain: 1 = moved to a valid cluster, 0 = end of chain,
   -1 = I/O error or a link to a free/reserved/bad/out-of-range cluster. */
/* FAT32 directories end at 65536 entries (2 MiB); one that goes on is a loop. */
static u32 directory_clusters(const struct Fat32Mount* mount) {
    return 4096U / (mount->sectors_per_cluster ? mount->sectors_per_cluster : 1U) + 1U;
}
static int next_link(const struct Fat32Mount* mount, u32* cluster) {
    u32 next = read_next_cluster(mount, *cluster);
    if (next >= FAT32_EOC) return 0;
    if (!cluster_valid(mount, next)) {
        read_errors++;
        return -1;
    }
    *cluster = next;
    return 1;
}

static int write_fat_entry(const struct Fat32Mount* mount, u32 cluster, u32 value) {
    if(!mount_live(mount)||(mount->flags&STORAGE_READ_ONLY)||!cluster_valid(mount,cluster))return 0;
    value &= 0x0FFFFFFFU;
    u32 fat_offset = cluster * 4U;
    u32 sector_index = fat_offset / 512U;
    u32 sector_offset = fat_offset % 512U;
    u8 fat_i;
    int changed=0;

    for (fat_i = 0; fat_i < mount->num_fats; fat_i++) {
        u32 lba = mount->fat_start_lba + (u32)fat_i * mount->sectors_per_fat + sector_index;
        u8* data=cached_fat_sector(mount->disk_id,lba);
        if (!data) {
            if(changed)fat32_space_invalidate_mount(mount);
            return 0;
        }
        u32 old = read_u32(data + sector_offset) & 0x0FFFFFFFU;
        /* Compare every mirror independently, preserving its reserved nibble.
           An actual change still invalidates FSInfo before any cache edit. */
        if(old==value)continue;
        if(!fat32_space_prepare_write(mount))return 0;
        data=cached_fat_sector(mount->disk_id,lba);
        if(!data){if(changed)fat32_space_invalidate_mount(mount);return 0;}
        old=read_u32(data+sector_offset)&0x0FFFFFFFU;
        if(old==value)continue;
        /* Appending after EOC preserves existing read positions, but not the
           cached chain length. Growth installs a fresh hint after commit. */
        invalidate_chain_hints();
        if (!value || (old >= 2U && old < FAT32_EOC))
            for (u32 i=0; i<8; i++) read_cursors[i].mount=0;
        write_u32(data + sector_offset, (read_u32(data + sector_offset) & 0xF0000000U) |
                                       (value & 0x0FFFFFFFU));
        changed=1;
        if(!fat_i)fat32_space_fat_changed(mount,cluster,old,value);
        if (fat_batch) {
            for(u32 i=0;i<8;i++) if(data==fat_cache[i].data) fat_cache[i].dirty=1;
        } else if (!write_counted(mount->disk_id, lba, data)) {
            for (u32 i=0; i<8; i++) {fat_cache[i].valid=0; read_cursors[i].mount=0;}
            fat32_space_invalidate_mount(mount);
            return 0;
        }
    }

    return 1;
}

static u32 max_data_clusters(const struct Fat32Mount* mount) {
    return mount->data_clusters + 2U;
}

static int alloc_free_cluster(const struct Fat32Mount* mount, u32* out_cluster) {
    u32 c;
    u32 max = max_data_clusters(mount);

    u32* hint=&next_free[mount-g_mounts];
    c=(*hint>=2U && *hint<max)?*hint:2U;
    for (u32 scanned=0; scanned<max-2U; scanned++, c=(c+1U<max?c+1U:2U)) {
        const u8* data=cached_fat_sector(mount->disk_id,mount->fat_start_lba+c/128U);
        if (!data) return 0;
        if ((read_u32(data+(c%128U)*4U)&0x0FFFFFFFU) == 0U) {
            if (!write_fat_entry(mount, c, 0x0FFFFFFFU)) {
                return 0;
            }
            *out_cluster = c;
            *hint=c+1U;
            return 1;
        }
    }

    return STORAGE_NO_SPACE;
}

static int clear_cluster(const struct Fat32Mount* mount, u32 cluster) {
    u32 i;
    if (!cluster_valid(mount, cluster)) return 0;
    for (i = 0; i < 512U; i++) {
        sector_buffer[i] = 0;
    }
    for (i = 0; i < (u32)mount->sectors_per_cluster; i++) {
        if (!write_counted(mount->disk_id, cluster_to_lba(mount, cluster) + i, sector_buffer)) {
            return 0;
        }
    }
    return 1;
}

static int free_cluster_chain(const struct Fat32Mount* mount, u32 first_cluster) {
    u32 cluster = first_cluster;
    usize guard = 0;
    int was_batch=fat_batch,ok=1;
    if (!cluster_valid(mount, first_cluster)) return 0;
    /* Reuse the bounded FAT cache, but finish this batch before returning.
       Capacity-growth rollback already owns a batch and flushes it itself. */
    fat_batch=1;

    while (cluster_valid(mount, cluster)) {
        u32 next = read_next_cluster(mount, cluster);
        /* A corrupt link ends the walk before this cluster is freed: never
           release, or zero, entries beyond it that may belong to another file. */
        if ((next < FAT32_EOC && !cluster_valid(mount, next)) ||
            !write_fat_entry(mount, cluster, 0U)) {
            ok=0;break;
        }
        cluster = next;
        guard++;
        if (guard > 1024U * 1024U) {
            ok=0;break;
        }
    }

    fat_batch=was_batch;
    if(!was_batch&&!flush_fat_cache())ok=0;
    return ok;
}

static int resolve_parent_and_name(const char* path,
                                   const struct Fat32Mount** out_mount,
                                   u32* out_parent_cluster,
                                   char out_name[FS_NAME_MAX]) {
    const struct Fat32Mount* mount;
    const char* inner;
    const char* next;
    u32 current;
    char component[FS_NAME_MAX];

    if (!resolve_mount_from_path(path, &mount, &inner)) {
        return 0;
    }

    next = inner;
    current = mount->root_cluster;

    while ((next = next_component(next, component)) != 0) {
        if (*next == 0) {
            string_copy(out_name, component, FS_NAME_MAX);
            *out_mount = mount;
            *out_parent_cluster = current;
            return 1;
        }

        {
            struct DirEntryInfo entry;
            if (!find_in_directory(mount, current, component, &entry)) {
                return 0;
            }
            if ((entry.attributes & FAT_ATTR_DIRECTORY) == 0) {
                return 0;
            }
            current = entry.cluster;
        }
    }

    return 0;
}

static int directory_entry_location(const struct Fat32Mount* mount,
                                    u32 dir_cluster, usize logical_index,
                                    u32* out_lba, u16* out_offset) {
    usize entries_per_cluster = (usize)mount->sectors_per_cluster * 16U;
    u32 cluster = dir_cluster;
    usize guard = 0U;

    if (!cluster_valid(mount, cluster)) {
        read_errors++;
        return 0;
    }
    for (;;) {
        if (logical_index < entries_per_cluster) {
            *out_lba = cluster_to_lba(mount, cluster) +
                       (u32)(logical_index / 16U);
            *out_offset = (u16)((logical_index % 16U) * 32U);
            return 1;
        }
        logical_index -= entries_per_cluster;
        if (next_link(mount, &cluster) <= 0) return 0;
        if (++guard > 1024U * 1024U) {
            read_errors++;
            return 0;
        }
    }
}

static int write_directory_entry(const struct Fat32Mount* mount,
                                 u32 dir_cluster, usize logical_index,
                                 const u8 entry[32]) {
    u32 lba;
    u16 offset;
    if (!directory_entry_location(mount, dir_cluster, logical_index,
                                  &lba, &offset) ||
        !disk_read_sector(mount->disk_id, lba, sector_buffer)) return 0;
    if(memory_equal(sector_buffer+offset,entry,32U))return 1;
    memory_copy(sector_buffer + offset, entry, 32U);
    return write_counted(mount->disk_id, lba, sector_buffer);
}

static int find_free_dir_slots(const struct Fat32Mount* mount, u32 dir_cluster,
                               usize needed, usize* out_first_index) {
    u32 cluster = dir_cluster;
    u32 last_cluster = dir_cluster;
    usize logical_index = 0U;
    usize run_start = 0U;
    usize run_length = 0U;
    usize guard = 0U;

    if (!cluster_valid(mount, cluster)) {
        read_errors++;
        return 0;
    }
    for (;;) {
        u32 s;
        int more;
        for (s = 0; s < (u32)mount->sectors_per_cluster; s++) {
            u32 lba = cluster_to_lba(mount, cluster) + s;
            usize e;
            if (!disk_read_sector(mount->disk_id, lba, sector_buffer)) {
                return 0;
            }
            for (e = 0; e < 16; e++) {
                u8 first = sector_buffer[e * 32U];
                if (first == 0x00 || first == 0xE5) {
                    if (run_length == 0U) run_start = logical_index;
                    run_length++;
                    if (run_length >= needed) {
                        *out_first_index = run_start;
                        return 1;
                    }
                } else {
                    run_length = 0U;
                }
                logical_index++;
            }
        }
        last_cluster = cluster;
        /* Extend only after a real end of chain: a FAT read error or corrupt
           link must never get last_cluster's entry overwritten. */
        more = next_link(mount, &cluster);
        if (more < 0) return 0;
        if (!more) break;
        if (++guard > 1024U * 1024U) {
            read_errors++;
            return 0;
        }
    }

    {
        usize entries_per_cluster = (usize)mount->sectors_per_cluster * 16U;
        if (run_length == 0U) run_start = logical_index;
        while (run_length < needed) {
            u32 new_cluster;
            int allocated=alloc_free_cluster(mount,&new_cluster);
            if(allocated<=0)return allocated;
            if(!clear_cluster(mount,new_cluster)) {
                (void)free_cluster_chain(mount,new_cluster);return 0;
            }
            if(!write_fat_entry(mount,last_cluster,new_cluster)) {
                /* FAT#1 may already link it while a mirror write failed:
                   leak the cluster rather than free a still-linked one. */
                if(read_next_cluster(mount,last_cluster)>=FAT32_EOC)
                    (void)free_cluster_chain(mount,new_cluster);
                return 0;
            }
            last_cluster = new_cluster;
            run_length += entries_per_cluster;
        }
        *out_first_index = run_start;
        return 1;
    }
}

#include "fat_time.h"

static void build_dir_entry(u8* entry, const char name83[11], u8 attr, u32 cluster, u32 size) {
    usize i;
    for (i = 0; i < 32U; i++) {
        entry[i] = 0;
    }
    memory_copy(entry, name83, 11);
    entry[11] = attr;
    fat_time_created(entry);
    write_u16(entry + 20, (u16)((cluster >> 16) & 0xFFFFU));
    write_u16(entry + 26, (u16)(cluster & 0xFFFFU));
    write_u32(entry + 28, size);
}

/* 1 = empty, 0 = not empty, -1 = I/O error or corrupt chain (never "empty"). */
static int directory_is_empty(const struct Fat32Mount* mount, u32 dir_cluster) {
    u32 cluster = dir_cluster;
    usize guard = 0U;

    if (!cluster_valid(mount, cluster)) return -1;
    for (;;) {
        u32 s;
        int more;
        for (s = 0; s < (u32)mount->sectors_per_cluster; s++) {
            u32 lba = cluster_to_lba(mount, cluster) + s;
            usize e;
            if (!disk_read_sector(mount->disk_id, lba, sector_buffer)) {
                return -1;
            }
            for (e = 0; e < 16; e++) {
                const u8* entry = sector_buffer + e * 32U;
                u8 first = entry[0];
                u8 attr = entry[11];

                if (first == 0x00) {
                    return 1;
                }
                if (first == 0xE5 || attr == FAT_ATTR_LFN || (attr & FAT_ATTR_VOLUME_ID) != 0) {
                    continue;
                }
                if (entry[0] == '.' && entry[1] == ' ') {
                    continue;
                }
                if (entry[0] == '.' && entry[1] == '.' && entry[2] == ' ') {
                    continue;
                }
                return 0;
            }
        }
        more = next_link(mount, &cluster);
        if (more < 0) return -1;
        if (!more) return 1;
        if (++guard > 1024U * 1024U) return -1;
    }
}

static u8 short_name_checksum(const u8 name[11]) {
    u8 sum = 0U;
    usize i;
    for (i = 0U; i < 11U; i++) {
        sum = (u8)(((sum & 1U) ? 0x80U : 0U) + (sum >> 1U) + name[i]);
    }
    return sum;
}

static void reset_lfn(char name[FS_NAME_MAX], int* valid,
                      u8* expected, usize* count) {
    usize i;
    for (i = 0U; i < FS_NAME_MAX; i++) name[i] = 0;
    *valid = 0;
    *expected = 0U;
    *count = 0U;
}

static int decode_lfn_entry(const u8* entry, char name[FS_NAME_MAX],
                            int* valid, u8* expected, u8* checksum,
                            usize* count) {
    static const u8 offsets[13] = {
        1U, 3U, 5U, 7U, 9U, 14U, 16U, 18U, 20U, 22U, 24U, 28U, 30U
    };
    u8 order = (u8)(entry[0] & 0x1FU);
    usize i;
    if ((entry[0] & 0x40U) != 0U) {
        reset_lfn(name, valid, expected, count);
        if (order == 0U || order > 20U) return 0;
        *valid = 1;
        *expected = order;
        *checksum = entry[13];
        *count = order;
    }
    if (!*valid || order == 0U || order != *expected ||
        entry[13] != *checksum) {
        reset_lfn(name, valid, expected, count);
        return 0;
    }
    for (i = 0U; i < 13U; i++) {
        u16 value = read_u16(entry + offsets[i]);
        usize at = ((usize)order - 1U) * 13U + i;
        if (at + 1U >= FS_NAME_MAX) continue;
        if (value == 0U) {
            name[at] = 0;
            break;
        }
        if (value == 0xFFFFU) continue;
        name[at] = value >= 32U && value <= 126U ? (char)value : '?';
    }
    (*expected)--;
    return 1;
}

static void fill_entry_info(const u8* entry, u32 lba, u16 offset,
                            u32 parent_cluster, usize logical_index,
                            usize lfn_first, usize lfn_count,
                            const char* display_name,
                            struct DirEntryInfo* out_entry) {
    u32 high = (u32)read_u16(entry + 20U);
    u32 low = (u32)read_u16(entry + 26U);
    out_entry->cluster = (high << 16U) | low;
    out_entry->size = read_u32(entry + 28U);
    out_entry->attributes = entry[11];
    out_entry->dir_entry_lba = lba;
    out_entry->dir_entry_offset = offset;
    out_entry->parent_cluster = parent_cluster;
    out_entry->first_dir_index = lfn_count ? lfn_first : logical_index;
    out_entry->dir_entry_index = logical_index;
    out_entry->lfn_count = lfn_count;
    string_copy(out_entry->name, display_name, FS_NAME_MAX);
    memory_copy(out_entry->short_name, entry, 11U);
}

static int is_dot_entry(const struct DirEntryInfo* e) {
    return e->short_name[0] == '.' && (e->short_name[1] == ' ' ||
           (e->short_name[1] == '.' && e->short_name[2] == ' '));
}

/* FAT stores `..` of a root child as cluster 0 (older SDOS builds stored
   root_cluster); both mean the root directory. */
static void resolve_dotdot(const struct Fat32Mount* mount, struct DirEntryInfo* e) {
    if ((e->attributes & FAT_ATTR_DIRECTORY) && e->cluster == 0U &&
        e->short_name[0] == '.' && e->short_name[1] == '.' && e->short_name[2] == ' ')
        e->cluster = mount->root_cluster;
}

/* fs_list_dir() asks for entry 0, 1, 2 ... of a folder. Where the last one of a listing lay, so
   that the next is not counted from the beginning; a few, as several programs list at a time. */
struct ListPlace {
    const struct Fat32Mount* mount;
    u32 directory, cluster, sector, generation, writes;
    usize index, entry, logical;
    int mode;
};
static struct ListPlace list_place[4];
static usize list_place_next;

static int scan_directory(const struct Fat32Mount* mount,
                          u32 directory_cluster, const char* wanted_name,
                          usize wanted_index, int by_index,
                          struct DirEntryInfo* out_entry) {
    u32 cluster = directory_cluster;
    usize logical_index = 0U;
    usize visible_index = 0U;
    char lfn_name[FS_NAME_MAX];
    int lfn_valid = 0;
    u8 lfn_expected = 0U;
    u8 lfn_checksum = 0U;
    usize lfn_count = 0U;
    usize lfn_first = 0U;

    usize guard = 0U;
    u32 sector_start = 0U;
    usize entry_start = 0U;
    struct ListPlace* place = 0;
    int list_mode = by_index | (users_fs_is_internal() ? 4 : 0);

    reset_lfn(lfn_name, &lfn_valid, &lfn_expected, &lfn_count);

    /* A directory start cluster comes from disk: reject it before any LBA math. */
    if (!cluster_valid(mount, cluster)) {
        read_errors++;
        return 0;
    }
    if (by_index && wanted_index) {
        usize i;
        for (i = 0; i < 4U; i++) {
            struct ListPlace* p = &list_place[i];
            if (p->mount == mount && p->directory == directory_cluster && p->index == wanted_index &&
                p->mode == list_mode && p->writes == writes_done && p->generation == mount->generation) {
                place = p;
                cluster = p->cluster; sector_start = p->sector; entry_start = p->entry;
                logical_index = p->logical; visible_index = wanted_index;
                break;
            }
        }
    }
    for (;;) {
        u32 sector_index;
        int more;

        for (sector_index = sector_start;sector_index < (u32)mount->sectors_per_cluster; sector_index++) {
            u32 lba = cluster_to_lba(mount, cluster) + sector_index;
            usize entry_index;

            if (!disk_read_sector(mount->disk_id, lba, sector_buffer)) {
                return 0;
            }

            for (entry_index = entry_start; entry_index < 16; entry_index++) {
                const u8* entry = sector_buffer + entry_index * 32U;
                u8 first = entry[0];
                u8 attr = entry[11];

                if (first == 0x00) {
                    return 0;
                }
                if (first == 0xE5U) {
                    reset_lfn(lfn_name, &lfn_valid, &lfn_expected, &lfn_count);
                    logical_index++;
                    continue;
                }
                if (attr == FAT_ATTR_LFN) {
                    if ((entry[0] & 0x40U) != 0U) lfn_first = logical_index;
                    (void)decode_lfn_entry(entry, lfn_name, &lfn_valid,
                                           &lfn_expected, &lfn_checksum,
                                           &lfn_count);
                    logical_index++;
                    continue;
                }
                if ((attr & FAT_ATTR_VOLUME_ID) != 0U) {
                    reset_lfn(lfn_name, &lfn_valid, &lfn_expected, &lfn_count);
                    logical_index++;
                    continue;
                }
                {
                    char short_text[FS_NAME_MAX];
                    const char* display_name;
                    usize active_lfn_count = 0U;
                    entry_name_to_string(entry, short_text);
                    if (lfn_valid && lfn_expected == 0U &&
                        short_name_checksum(entry) == lfn_checksum &&
                        lfn_name[0]) {
                        display_name = lfn_name;
                        active_lfn_count = lfn_count;
                    } else {
                        display_name = short_text;
                    }
                    if (by_index) {
                        int metadata = directory_cluster == mount->root_cluster &&
                            !users_fs_is_internal() &&
                            (strings_equal_ci(display_name,"__sdos_vol__") ||
                             strings_equal_ci(display_name,"sdos_vol"));
                        if (!metadata && !((by_index==2||users_fs_is_internal()) ?
                            should_skip_lookup_entry(first,attr) : should_skip_list_entry(first,attr))) {
                            if (visible_index == wanted_index) {
                                fill_entry_info(entry, lba,
                                    (u16)(entry_index * 32U), directory_cluster,
                                    logical_index, lfn_first, active_lfn_count,
                                    display_name, out_entry);
                                resolve_dotdot(mount, out_entry);
                                if (!place) place = &list_place[list_place_next++ & 3U];
                                place->mount = mount; place->directory = directory_cluster;
                                place->cluster = cluster; place->sector = sector_index;
                                place->entry = entry_index + 1U; place->logical = logical_index + 1U;
                                place->index = wanted_index + 1U; place->mode = list_mode;
                                place->writes = writes_done; place->generation = mount->generation;
                                return 1;
                            }
                            visible_index++;
                        }
                    } else if (wanted_name &&
                               (strings_equal_ci(display_name, wanted_name) ||
                                strings_equal_ci(short_text, wanted_name))) {
                        fill_entry_info(entry, lba,
                            (u16)(entry_index * 32U), directory_cluster,
                            logical_index, lfn_first, active_lfn_count,
                            display_name, out_entry);
                        resolve_dotdot(mount, out_entry);
                        return 1;
                    }
                }
                reset_lfn(lfn_name, &lfn_valid, &lfn_expected, &lfn_count);
                logical_index++;
            }
            entry_start = 0U;
        }
        sector_start = 0U;

        more = next_link(mount, &cluster);
        if (more <= 0) return 0;
        if (++guard > directory_clusters(mount)) {
            read_errors++;
            return 0;
        }
    }
}

static int find_in_directory(const struct Fat32Mount* mount,
                             u32 directory_cluster, const char* wanted_name,
                             struct DirEntryInfo* out_entry) {
    return scan_directory(mount, directory_cluster, wanted_name, 0U, 0,
                          out_entry);
}

static int find_path_in_mount(const struct Fat32Mount* mount, const char* path, struct DirEntryInfo* out_entry) {
    char component[FS_NAME_MAX];
    const char* next = path;
    u32 current_cluster = mount->root_cluster;

    while ((next = next_component(next, component)) != 0) {
        struct DirEntryInfo entry;
        int has_more = *next != 0;

        if (!find_in_directory(mount, current_cluster, component, &entry)) {
            return 0;
        }

        if (has_more) {
            if ((entry.attributes & FAT_ATTR_DIRECTORY) == 0) {
                return 0;
            }
            current_cluster = entry.cluster;
        } else {
            *out_entry = entry;
            return 1;
        }
    }

    return 0;
}

static usize component_length(const char* name) {
    usize length = 0U;
    while (name && name[length]) length++;
    return length;
}

static int valid_vfat_component(const char* name) {
    usize length = component_length(name);
    usize i;
    if (length == 0U || length >= FS_NAME_MAX ||
        (length == 1U && name[0] == '.') ||
        (length == 2U && name[0] == '.' && name[1] == '.') ||
        name[length - 1U] == ' ' || name[length - 1U] == '.') return 0;
    for (i = 0U; i < length; i++) {
        u8 c = (u8)name[i];
        if (c < 32U || c >= 127U || c == '"' || c == '*' || c == '/' ||
            c == ':' || c == '<' || c == '>' || c == '?' || c == '\\' ||
            c == '|') return 0;
    }
    return 1;
}

static int short_name_exists(const struct Fat32Mount* mount,
                             u32 directory_cluster, const char name[11]) {
    u32 cluster = directory_cluster;
    usize guard = 0U;
    /* Any failure answers "exists", so callers never reuse an unseen alias. */
    if (!cluster_valid(mount, cluster)) return 1;
    for (;;) {
        u32 sector_index;
        int more;
        for (sector_index = 0U;
             sector_index < (u32)mount->sectors_per_cluster; sector_index++) {
            u32 lba = cluster_to_lba(mount, cluster) + sector_index;
            usize entry_index;
            if (!disk_read_sector(mount->disk_id, lba, sector_buffer)) return 1;
            for (entry_index = 0U; entry_index < 16U; entry_index++) {
                const u8* entry = sector_buffer + entry_index * 32U;
                if (entry[0] == 0U) return 0;
                if (entry[0] != 0xE5U && entry[11] != FAT_ATTR_LFN &&
                    names_match_83(entry, name)) return 1;
            }
        }
        more = next_link(mount, &cluster);
        if (more < 0 || ++guard > directory_clusters(mount)) return 1;
        if (!more) return 0;
    }
}

static int valid_short_char(char c) {
    c = to_upper(c);
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '$' || c == '%' || c == '\'' || c == '-' || c == '_' ||
           c == '@' || c == '~' || c == '`' || c == '!' || c == '(' ||
           c == ')' || c == '{' || c == '}' || c == '^' || c == '#' ||
           c == '&';
}

static void decimal_suffix(u32 value, char* out, usize* out_length) {
    char reverse[10];
    usize count = 0U;
    do {
        reverse[count++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value && count < sizeof(reverse));
    *out_length = count;
    while (count) *out++ = reverse[--count];
}

static int make_short_alias(const struct Fat32Mount* mount,
                            u32 directory_cluster, const char* long_name,
                            char out_name[11]) {
    char base[FS_NAME_MAX];
    char ext[4];
    usize length = component_length(long_name);
    usize dot = length;
    usize base_length = 0U;
    usize ext_length = 0U;
    usize i;
    u32 number;
    u32 errors = read_errors;
    for (i = 0U; i < length; i++) {
        if (long_name[i] == '.' && i != 0U && i + 1U < length) dot = i;
    }
    for (i = 0U; i < dot && base_length + 1U < sizeof(base); i++) {
        char c = to_upper(long_name[i]);
        if (valid_short_char(c)) base[base_length++] = c;
    }
    if (base_length == 0U) base[base_length++] = '_';
    if (dot < length) {
        for (i = dot + 1U; i < length && ext_length < 3U; i++) {
            char c = to_upper(long_name[i]);
            if (valid_short_char(c)) ext[ext_length++] = c;
        }
    }
    for (number = 1U; number <= 999999U; number++) {
        char suffix[10];
        usize suffix_length;
        usize prefix_length;
        for (i = 0U; i < 11U; i++) out_name[i] = ' ';
        decimal_suffix(number, suffix, &suffix_length);
        if (suffix_length + 1U >= 8U) continue;
        prefix_length = 8U - suffix_length - 1U;
        if (prefix_length > base_length) prefix_length = base_length;
        for (i = 0U; i < prefix_length; i++) out_name[i] = base[i];
        out_name[prefix_length] = '~';
        for (i = 0U; i < suffix_length; i++) {
            out_name[prefix_length + 1U + i] = suffix[i];
        }
        for (i = 0U; i < ext_length; i++) out_name[8U + i] = ext[i];
        if (!short_name_exists(mount, directory_cluster, out_name)) return 1;
        /* Do not retry a corrupt or unreadable directory 999999 times. */
        if (read_errors != errors) return 0;
    }
    return 0;
}

static void build_lfn_entry(u8 entry[32], const char* name, usize name_length,
                            u8 sequence, u8 checksum) {
    static const u8 offsets[13] = {
        1U, 3U, 5U, 7U, 9U, 14U, 16U, 18U, 20U, 22U, 24U, 28U, 30U
    };
    usize order = (usize)(sequence & 0x1FU);
    usize i;
    for (i = 0U; i < 32U; i++) entry[i] = 0U;
    entry[0] = sequence;
    entry[11] = FAT_ATTR_LFN;
    entry[12] = 0U;
    entry[13] = checksum;
    write_u16(entry + 26U, 0U);
    for (i = 0U; i < 13U; i++) {
        usize source = (order - 1U) * 13U + i;
        u16 value = source < name_length ? (u8)name[source] :
                    source == name_length ? 0U : 0xFFFFU;
        write_u16(entry + offsets[i], value);
    }
}

static int create_directory_record(const struct Fat32Mount* mount,
                                   u32 parent_cluster, const char* name,
                                   u8 attributes, u32 cluster, u32 size,
                                   struct DirEntryInfo* out_entry, const u8* original) {
    u32 errors_before=read_errors;
    char short_name[11];
    char short_text[FS_NAME_MAX];
    usize name_length;
    usize lfn_count = 0U;
    usize first_index;
    usize i;
    u8 entry[32];
    int packed;
    if (!valid_vfat_component(name)) return 0;
    {
        struct DirEntryInfo collision;
        if (find_in_directory(mount, parent_cluster, name, &collision)) return 0;
        if (read_errors != errors_before) return 0;
    }
    packed = pack_component_83(name, short_name);
    if (!packed || short_name_exists(mount, parent_cluster, short_name)) {
        if (!make_short_alias(mount, parent_cluster, name, short_name)) return 0;
        lfn_count = (component_length(name) + 12U) / 13U;
    } else {
        entry_name_to_string((const u8*)short_name, short_text);
        if (!strings_equal(short_text, name)) {
            lfn_count = (component_length(name) + 12U) / 13U;
        }
    }
    name_length = component_length(name);
    int slots=find_free_dir_slots(mount,parent_cluster,lfn_count+1U,&first_index);
    if(slots<=0)return slots;
    /* A failed lookup is not evidence that a name or short alias is unused. */
    if(read_errors!=errors_before)return 0;
    for (i = 0U; i < lfn_count; i++) {
        u8 order = (u8)(lfn_count - i);
        if (i == 0U) order |= 0x40U;
        build_lfn_entry(entry, name, name_length, order,
                        short_name_checksum((const u8*)short_name));
        if (!write_directory_entry(mount, parent_cluster, first_index + i,
                                   entry)) return 0;
    }
    build_dir_entry(entry, short_name, attributes, cluster, size);
    if(original) {
        /* Renaming changes the name, not creation/access/content timestamps. */
        entry[11]=attributes;
        memory_copy(entry+13,original+13,7);
        memory_copy(entry+22,original+22,4);
    }
    if (!write_directory_entry(mount, parent_cluster,
                               first_index + lfn_count, entry)) return 0;
    if (out_entry) {
        u32 lba;
        u16 offset;
        if (!directory_entry_location(mount, parent_cluster,
                                      first_index + lfn_count,
                                      &lba, &offset)) return 0;
        fill_entry_info(entry, lba, offset, parent_cluster,
                        first_index + lfn_count, first_index, lfn_count,
                        name, out_entry);
    }
    return 1;
}

static int mark_directory_record_deleted(const struct Fat32Mount* mount,
                                         const struct DirEntryInfo* entry) {
    usize count = entry->lfn_count + 1U;
    usize i;
    for (i = 0U; i < count; i++) {
        u32 lba;
        u16 offset;
        if (!directory_entry_location(mount, entry->parent_cluster,
                                      entry->first_dir_index + i,
                                      &lba, &offset) ||
            !disk_read_sector(mount->disk_id, lba, sector_buffer)) return 0;
        sector_buffer[offset] = 0xE5U;
        if (!write_counted(mount->disk_id, lba, sector_buffer)) return 0;
    }
    return 1;
}

static int resolve_mount_from_path(const char* path, const struct Fat32Mount** out_mount, const char** out_inner_path) {
    if (!path || path[0] != '/') {
        return 0;
    }
    usize best=0,slot=0;
    for(usize i=1;i<g_mount_count;i++){
        const char* root=g_mounts[i].mount_path;usize n=0;
        if(!*root)continue;
        while(root[n]&&path[n]&&to_upper(root[n])==to_upper(path[n]))n++;
        if(!root[n]&&(!path[n]||path[n]=='/')&&n>best){best=n;slot=i;}
    }
    if(best){if(!mount_live(&g_mounts[slot]))return 0;*out_mount=&g_mounts[slot];*out_inner_path=path[best]?path+best:"/";return 1;}
    /* Unknown /mnt children must not alias files on the system partition. */
    const char* prefix="/mnt/";usize n=0;
    while(prefix[n]&&path[n]&&to_upper(prefix[n])==to_upper(path[n]))n++;
    if(!prefix[n])return 0;
    if (g_mount_count == 0 || !mount_live(&g_mounts[0])) {
        return 0;
    }

    *out_mount = &g_mounts[0];
    *out_inner_path = path;
    return 1;
}

int fat32_path_volume(const char* path, usize* index, const char** inner) {
    FAT_IO_SCOPE;
    const struct Fat32Mount* mount;
    if (!resolve_mount_from_path(path, &mount, inner)) return -1;
    *index = (usize)(mount - g_mounts);
    return 0;
}

static int backend_canonical(const struct Fat32Mount* mount,const char* inner,char* out,usize cap){
    char local[1024];
    int rc=backend_result(mount->backend->canonical(mount->backend_context,inner,local,sizeof(local)));
    if(rc||local[0]!='/')return -1;
    usize n=0;const char* root=mount->mount_path;
    while(*root){if(n+1>=cap)return -1;out[n++]=*root++;}
    if(local[1])for(usize i=0;local[i];i++){if(n+1>=cap)return -1;out[n++]=local[i];}
    if(n>=cap)return -1;
    out[n]=0;return 0;
}

/* Even unrestricted callers must not reach metadata through a FAT short alias.
   Only the volume-root component needs a lookup for this visibility check. */
int fat32_canonical_root(const char* path, char* out, usize capacity) {
    FAT_IO_SCOPE;
    const struct Fat32Mount* mount;const char* inner;
    if(!resolve_mount_from_path(path,&mount,&inner))return -1;
    if(mount->backend)return backend_canonical(mount,inner,out,capacity);
    while(*inner=='/')inner++;
    const char* tail=inner;while(*tail&&*tail!='/')tail++;
    usize first=(usize)(tail-inner),n=0;char component[FS_NAME_MAX];
    if(first>=sizeof(component))return -1;
    for(usize i=0;i<first;i++)component[i]=inner[i];
    component[first]=0;
    struct DirEntryInfo entry;const char* name=component;u32 errors=read_errors;
    if(first&&find_in_directory(mount,mount->root_cluster,component,&entry))name=entry.name;
    if(errors!=read_errors)return -1;
    const char* root=mount->mount_path;
    if(!strings_equal(root,"/"))while(*root){if(n+1>=capacity)return -1;out[n++]=*root++;}
    if(first){if(n+1>=capacity)return -1;out[n++]='/';while(*name){if(n+1>=capacity)return -1;out[n++]=*name++;}}
    while(*tail){if(n+1>=capacity)return -1;out[n++]=*tail++;}
    if(!n){if(capacity<2)return -1;out[n++]='/';}
    if(n>1&&out[n-1]=='/')n--;
    out[n]=0;return 0;
}

/* Resolve 8.3 aliases to their long names before applying path-based ACLs. */
int fat32_canonical_path(const char* path, char* out, usize capacity) {
    FAT_IO_SCOPE;
    u32 errors=read_errors;
    const struct Fat32Mount* mount;
    const char* inner;
    if (!resolve_mount_from_path(path, &mount, &inner)) return -1;
    if(mount->backend)return backend_canonical(mount,inner,out,capacity);
    usize n = 0;
    const char* root = mount->mount_path;
    while (*root && !(root[0] == '/' && !root[1])) {
        if (n + 1 >= capacity) return -1;
        out[n++] = *root++;
    }
    u32 cluster = mount->root_cluster;
    int missing = 0;
    while (*inner) {
        while (*inner == '/') inner++;
        if (!*inner) break;
        char name[FS_NAME_MAX]; usize len = 0;
        while (*inner && *inner != '/') {
            if (len + 1 >= sizeof(name)) return -1;
            name[len++] = *inner++;
        }
        name[len] = 0;
        struct DirEntryInfo entry;
        const char* resolved = name;
        if (!missing && find_in_directory(mount, cluster, name, &entry)) {
            resolved = entry.name;
            cluster = entry.cluster;
            if (!(entry.attributes & FAT_ATTR_DIRECTORY)) missing = 1;
        } else missing = 1;
        if(read_errors!=errors)return -1;
        if (n + 1 >= capacity) return -1;
        out[n++] = '/';
        while (*resolved) {
            if (n + 1 >= capacity) return -1;
            out[n++] = *resolved++;
        }
    }
    if (!n) { if (capacity < 2) return -1; out[n++] = '/'; }
    out[n] = 0;
    return 0;
}

static int resolve_directory(const char* path, const struct Fat32Mount** out_mount, u32* out_cluster) {
    const struct Fat32Mount* mount;
    const char* inner_path;
    struct DirEntryInfo entry;

    if (!resolve_mount_from_path(path, &mount, &inner_path)) {
        return 0;
    }

    if (inner_path[0] == '/' && inner_path[1] == 0) {
        *out_mount = mount;
        *out_cluster = mount->root_cluster;
        return 1;
    }

    if (!find_path_in_mount(mount, inner_path, &entry)) {
        return 0;
    }

    if ((entry.attributes & FAT_ATTR_DIRECTORY) == 0) {
        return 0;
    }

    *out_mount = mount;
    *out_cluster = entry.cluster;
    return 1;
}

int fat32_has_directory_entry(const char* path, const char* name) {
    FAT_IO_SCOPE;
    const struct Fat32Mount* mount;u32 cluster;struct DirEntryInfo entry;
    const char* inner;
    if(resolve_mount_from_path(path,&mount,&inner)&&mount->backend){
        char local[1024];usize n=0;
        while(inner[n]){if(n+1>=sizeof(local))return 0;local[n]=inner[n];n++;}
        if(n&&local[n-1]!='/'){if(n+1>=sizeof(local))return 0;local[n++]='/';}
        for(usize i=0;name[i];i++){if(n+1>=sizeof(local))return 0;local[n++]=name[i];}
        local[n]=0;usize size=0;int directory=0;
        return backend_result(mount->backend->stat(mount->backend_context,local,&size,&directory))==STORAGE_OK;
    }
    return resolve_directory(path,&mount,&cluster)&&find_in_directory(mount,cluster,name,&entry);
}

static int mount_contains_terminal(const struct Fat32Mount* mount) {
    struct DirEntryInfo entry;
    return find_path_in_mount(mount, "/SDOS/TERM/CORE/TERMINAL.BIN", &entry) ||
           find_path_in_mount(mount, "/SDOS/TERM/TERMINAL.BIN", &entry) ||
           find_path_in_mount(mount, "/SDOS/TERMINAL.BIN", &entry);
}

static int mount_contains_file(const struct Fat32Mount* mount, const char* path) {
    struct DirEntryInfo entry;

    if (!find_path_in_mount(mount, path, &entry)) {
        return 0;
    }

    return (entry.attributes & FAT_ATTR_DIRECTORY) == 0;
}

static int mount_system_score(const struct Fat32Mount* mount) {
    int score = 0;
    if (strings_equal(mount->label,"SDOS_SYS")) score += 64;
    if (g_boot_hint_disk_signature && g_boot_hint_partition_lba &&
        mount->disk_signature == g_boot_hint_disk_signature &&
        mount->partition_start_lba == g_boot_hint_partition_lba) score += 1024;

    if (mount_contains_file(mount, "/SDOS/TERM/CORE/TERMINAL.BIN")) {
        score += 7;
    } else if (mount_contains_file(mount, "/SDOS/TERM/TERMINAL.BIN")) {
        score += 6;
    } else if (mount_contains_file(mount, "/SDOS/TERMINAL.BIN")) {
        score += 5;
    }
    if (mount_contains_file(mount, "/SDOS/KERNEXT.BIN")) {
        score += 4;
    }
    if (mount_contains_file(mount, "/SDOS/TERM/TOOLS/FILES.BIN")) {
        score += 4;
    } else if (mount_contains_file(mount, "/SDOS/TERM/FILES.BIN")) {
        score += 3;
    } else if (mount_contains_file(mount, "/SDOS/FILES.BIN")) {
        score += 2;
    }
    if (mount_contains_file(mount, "/SDOS/LIBS/KERNEL.LIB")) {
        score += 1;
    }

    return score;
}

static void swap_mounts(usize a, usize b) {
    fat32_space_reset();
    struct Fat32Mount temp = g_mounts[a];
    g_mounts[a] = g_mounts[b];
    g_mounts[b] = temp;
}

static void finalize_mount_paths(void) {
    usize i;
    usize best_index = 0;
    int best_score = -1;
    int data_matches = 0;

    if (g_mount_count == 0) {
        return;
    }

    for (i = 0; i < g_mount_count; i++) {
        int score = mount_system_score(&g_mounts[i]);
        if (score > best_score) {
            best_score = score;
            best_index = i;
        }
    }

    if (best_score > 0 && best_index != 0) {
        swap_mounts(0, best_index);
    } else if (best_score <= 0) {
        for (i = 0; i < g_mount_count; i++) {
            if (mount_contains_terminal(&g_mounts[i])) {
                if (i != 0) {
                    swap_mounts(0, i);
                }
                break;
            }
        }
    }

    string_copy(g_mounts[0].mount_path, "/", FS_MOUNT_PATH_MAX);
    g_data_mount = -1;

    for (i = 1; i < g_mount_count; i++) {
        char mount_path[FS_MOUNT_PATH_MAX];
        string_copy(mount_path, "/mnt/", FS_MOUNT_PATH_MAX);
        string_copy(mount_path + 5, g_mounts[i].part_uuid, FS_MOUNT_PATH_MAX - 5);
        string_copy(g_mounts[i].mount_path, mount_path, FS_MOUNT_PATH_MAX);
        if (g_mounts[i].disk_id == g_mounts[0].disk_id &&
            strings_equal(g_mounts[i].label, "SDOS_DATA")) {
            /* Never silently attach another drive's identically labeled data. */
            data_matches++;
            g_data_mount = (int)i;
        }
    }
    if (data_matches != 1) g_data_mount = -1;
    if (g_data_mount >= 0)
        string_copy(g_mounts[g_data_mount].mount_path, "/data", FS_MOUNT_PATH_MAX);
}

/* partition_sectors: the partition table's length, or 0 when unknown. */
static int try_add_mount_with_sig(u32 disk_id, u32 partition_lba,
                                  u32 disk_signature, u32 partition_sectors) {
    struct Fat32Mount* mount;
    u16 bytes_per_sector;
    u16 reserved_sectors;
    u8 num_fats;
    u32 sectors_per_fat;

    usize slot=g_mount_count;
    for(usize i=1;i<g_mount_count;i++)if(!g_mounts[i].ready&&!g_mounts[i].required_fault&&(int)i!=g_data_mount){slot=i;break;}
    if (slot >= FS_MAX_MOUNTS) {
        return 0;
    }

    if (!disk_read_sector(disk_id, partition_lba, sector_buffer)) {
        return 0;
    }

    bytes_per_sector = read_u16(sector_buffer + 11);
    if (bytes_per_sector != DISK_SECTOR_SIZE) {
        return 0;
    }

    struct Fat32Mount candidate={0};
    mount = &candidate;
    mount->ready = 1;
    mount->disk_id = disk_id;
    mount->partition_start_lba = partition_lba;
    mount->disk_signature = disk_signature;
    mount->sectors_per_cluster = sector_buffer[13];
    reserved_sectors = read_u16(sector_buffer + 14);
    num_fats = sector_buffer[16];
    sectors_per_fat = read_u32(sector_buffer + 36);
    u32 total=read_u32(sector_buffer+32);
    mount->total_sectors=total;mount->flags=0;
    u32 overhead=(u32)reserved_sectors+(u32)num_fats*sectors_per_fat;
    if (!mount->sectors_per_cluster ||
        (mount->sectors_per_cluster & (mount->sectors_per_cluster-1U)) ||
        !reserved_sectors || num_fats>2 || !num_fats || !sectors_per_fat || total<=overhead ||
        sectors_per_fat>0x01FFFFFFU || total-1U>0xffffffffU-partition_lba ||
        (partition_sectors && total>partition_sectors) ||
        sector_buffer[510]!=0x55||sector_buffer[511]!=0xaa||read_u16(sector_buffer+17)||read_u16(sector_buffer+22)) return 0;
    mount->data_clusters=(total-overhead)/mount->sectors_per_cluster;
    /* FAT32 addresses at most 0x0FFFFFF5 data clusters (2..0x0FFFFFF6);
       sectors past that are unusable, so clamp rather than reject. */
    if (mount->data_clusters>0x0FFFFFF5U) mount->data_clusters=0x0FFFFFF5U;
    if (mount->data_clusters>sectors_per_fat*128U-2U) return 0;
    mount->root_cluster = read_u32(sector_buffer + 44);
    if(mount->root_cluster<2||mount->root_cluster>=mount->data_clusters+2)return 0;
    mount->volume_id = read_u32(sector_buffer + 67);
    for (usize j=0;j<11;j++) mount->label[j]=(char)sector_buffer[71+j];
    mount->label[11]=0;
    for (int j=10;j>=0 && mount->label[j]==' ';j--) mount->label[j]=0;
    mount->fat_start_lba = partition_lba + (u32)reserved_sectors;
    mount->sectors_per_fat = sectors_per_fat;
    mount->num_fats = num_fats;
    mount->data_start_lba = partition_lba + (u32)reserved_sectors + (u32)num_fats * sectors_per_fat;
    hex32_to_string(mount->volume_id, mount->part_uuid);
    mount->mount_path[0] = 0;
    memory_copy(mount->boot_identity,sector_buffer,sizeof(mount->boot_identity));
    mount->generation=generation(disk_id);
    fat32_space_invalidate_mount(&g_mounts[slot]);
    g_mounts[slot]=candidate;next_free[slot]=0;
    if(volume_mount_changed)volume_mount_changed(slot);
    if(slot==g_mount_count)g_mount_count++;
    return (int)slot+1;
}

int fat32_discover_partition(u32 disk,u32 lba,u32 sectors,u32 flags){
    FAT_IO_SCOPE;
    for(usize i=0;i<g_mount_count;i++)if(g_mounts[i].disk_id==disk&&g_mounts[i].required_fault)return -1;
    for(usize i=0;i<g_mount_count;i++)if(g_mounts[i].disk_id==disk&&g_mounts[i].partition_start_lba==lba){
        if(!mount_live(&g_mounts[i]))continue;
        if(sectors&&g_mounts[i].total_sectors>sectors)return -1;
        g_mounts[i].flags|=flags&STORAGE_READ_ONLY;return (int)i;
    }
    /* Reject an oversized BPB before the slot is published. */
    int added=try_add_mount_with_sig(disk,lba,0,sectors);if(!added)return -1;
    usize i=(usize)added-1;
    g_mounts[i].flags=flags&STORAGE_READ_ONLY;return (int)i;
}
extern void volume_mount_changed(usize index) __attribute__((weak));
int fat32_set_mount_path(usize index,const char* path,u32 flags){
    FAT_IO_SCOPE;
    if(!index||index>=g_mount_count||(int)index==g_data_mount||!path||component_length(path)>=FS_MOUNT_PATH_MAX)return -1;
    if(*path){
        if(!mount_live(&g_mounts[index]))return -1;
        if(path[0]!='/')return -1;
        for(usize i=0;i<g_mount_count;i++)if(i!=index&&strings_equal(g_mounts[i].mount_path,path))return -1;
    }
    if(!flush_fat_cache())return -1;
    string_copy(g_mounts[index].mount_path,path,FS_MOUNT_PATH_MAX);
    g_mounts[index].flags=(g_mounts[index].flags&~STORAGE_READ_ONLY)|(flags&STORAGE_READ_ONLY);
    if(volume_mount_changed)volume_mount_changed(index);
    return 0;
}
int fat32_forget_volume(usize index){
    FAT_IO_SCOPE;
    if(!index||index>=g_mount_count||(int)index==g_data_mount||g_mounts[index].backend||
       g_mounts[index].required_fault||g_mounts[index].mount_path[0])return -1;
    if(!g_mounts[index].ready)return 0;
    if(!flush_fat_cache())return -1;
    u32 disk=g_mounts[index].disk_id;
    for(u32 i=0;i<8;i++){
        if(fat_cache[i].disk==disk)fat_cache[i].valid=0;
        if(read_cursors[i].mount==&g_mounts[index])read_cursors[i].mount=0;
    }
    invalidate_chain_hints();fat32_space_invalidate_mount(&g_mounts[index]);
    g_mounts[index].ready=0;next_free[index]=0;
    if(volume_mount_changed)volume_mount_changed(index);
    return 0;
}
int fat32_mount_details(usize index,u32* sectors,u32* flags){
    if(index>=g_mount_count)return -1;
    if(sectors)*sectors=g_mounts[index].total_sectors;
    if(flags)*flags=g_mounts[index].flags|(!g_mounts[index].ready?STORAGE_NO_MEDIA:0);
    return 0;
}
const char* fat32_mount_filesystem(usize index){
    if(index>=g_mount_count)return 0;
    return g_mounts[index].backend?g_mounts[index].backend->name:"FAT32";
}
int fat32_data_hold(int on){
    FAT_IO_SCOPE;
    if(g_data_mount<0)return STORAGE_OK;
    const struct Fat32Mount* m=&g_mounts[g_data_mount];
    return m->backend&&m->backend->hold?m->backend->hold(m->backend_context,on):STORAGE_OK;
}
int fat32_register_data_backend(const struct FsDataBackendMount* d){
    FAT_IO_SCOPE;
    if(!d||!d->backend||!d->backend->name||!d->backend->stat||!d->backend->canonical||
       !d->backend->list||!d->backend->read||!d->backend->write||!d->backend->create||
       !d->backend->remove||!d->backend->rename||!d->backend->metadata||!d->backend->space||
       !d->label||!strings_equal(d->label,"SDOS_DATA")||!d->uuid||
       component_length(d->uuid)>=FS_PART_UUID_MAX||!d->partition_start_lba||!d->sectors||
       d->sectors-1U>0xffffffffU-d->partition_start_lba)return STORAGE_INVALID;
    if(!g_initialized||!g_mount_count||g_mounts[0].backend||g_data_mount>=0)return STORAGE_BUSY;
    if(d->disk_id!=g_mounts[0].disk_id||d->disk_signature!=g_mounts[0].disk_signature||
       !mount_live(&g_mounts[0]))return STORAGE_IO;
    for(usize i=0;i<g_mount_count;i++)if(g_mounts[i].disk_id==d->disk_id&&
        g_mounts[i].partition_start_lba==d->partition_start_lba)return STORAGE_EXISTS;
    if(g_mount_count>=FS_MAX_MOUNTS)return STORAGE_LIMIT;
    usize slot=g_mount_count;
    struct Fat32Mount m={0};
    m.backend=d->backend;m.backend_context=d->context;m.ready=1;m.generation=generation(d->disk_id);
    m.disk_id=d->disk_id;m.partition_start_lba=d->partition_start_lba;m.total_sectors=d->sectors;
    m.disk_signature=d->disk_signature;m.volume_id=d->volume_id;m.flags=d->flags&STORAGE_READ_ONLY;
    string_copy(m.label,d->label,sizeof(m.label));string_copy(m.part_uuid,d->uuid,sizeof(m.part_uuid));
    string_copy(m.mount_path,"/data",sizeof(m.mount_path));
    fat32_space_invalidate_mount(&g_mounts[slot]);g_mounts[slot]=m;g_data_mount=(int)slot;g_mount_count++;
    if(volume_mount_changed)volume_mount_changed(slot);
    return (int)slot;
}
static int mount_write_status(const struct Fat32Mount* mount){
    struct DiskMedia media;
    if(mount->flags&STORAGE_READ_ONLY)return STORAGE_MEDIA_READ_ONLY;
    if(!disk_get_media(mount->disk_id,&media)||(media.flags&STORAGE_NO_MEDIA))return STORAGE_IO;
    return media.flags&STORAGE_READ_ONLY?STORAGE_MEDIA_READ_ONLY:STORAGE_OK;
}
static int prepare_write_path(const char* path,char* out,usize cap){
    int rc=users_fs_prepare(path,out,cap,1);
    return rc==STORAGE_MEDIA_READ_ONLY?rc:rc?STORAGE_DENIED:STORAGE_OK;
}
int fat32_path_readonly(const char* path){
    FAT_IO_SCOPE;
    const struct Fat32Mount* m;const char* inner;
    return resolve_mount_from_path(path,&m,&inner)&&mount_write_status(m)==STORAGE_MEDIA_READ_ONLY;
}

void fat32_set_boot_hint(u32 disk_signature, u32 partition_lba) {
    g_boot_hint_disk_signature = disk_signature;
    g_boot_hint_partition_lba = partition_lba;
}

void fat32_reset(void) {
    for(usize i=0;i<g_mount_count;i++)if(g_mounts[i].backend&&g_mounts[i].backend->close)
        g_mounts[i].backend->close(g_mounts[i].backend_context);
    fat32_space_reset();
    fat_batch=0;
    g_initialized = 0;
    g_mount_count = 0;
    g_data_mount = -1;
    for(u32 i=0;i<DISK_MAX_DEVICES;i++)recovery_stage[i]=0;
    for (u32 i=0; i<8; i++) {fat_cache[i].valid=0; read_cursors[i].mount=0;}
    invalidate_chain_hints();
    for (u32 i=0; i<FS_MAX_MOUNTS; i++) next_free[i]=2U;
}

int fat32_init(void) {
    FAT_IO_SCOPE;
    usize disk_index;
    usize part_index;
    u32 preferred_sig = g_boot_hint_disk_signature;
    u32 preferred_lba = g_boot_hint_partition_lba;

    if (g_initialized) {
        return g_mount_count > 0;
    }

    fat32_space_reset();
    g_initialized = 1;
    g_mount_count = 0;

    for (disk_index = 0; disk_index < disk_get_count(); disk_index++) {
        u32 disk_id = disk_get_id(disk_index);
        u32 disk_sig;

        if (disk_id == DISK_ID_INVALID ||
            !disk_read_sector(disk_id, 0, sector_buffer) ||
            sector_buffer[510] != 0x55 || sector_buffer[511] != 0xAA) {
            continue;
        }

        disk_sig = read_u32(sector_buffer + 440);
        u8 partition_table[64];
        for (usize j=0;j<sizeof(partition_table);j++) partition_table[j]=sector_buffer[446+j];
        for (part_index = 0; part_index < 4; part_index++) {
            const u8* entry = partition_table + part_index * 16U;
            u8 partition_type = entry[4];
            u32 partition_lba;

            if (partition_type != FAT_PARTITION_TYPE_CHS &&
                partition_type != FAT_PARTITION_TYPE_LBA) {
                continue;
            }
            partition_lba = read_u32(entry + 8);
            /* The BPB may not claim sectors beyond its MBR entry (a zero
               length entry can hold no volume). */
            if (partition_lba != 0U && read_u32(entry + 12) != 0U) {
                (void)try_add_mount_with_sig(disk_id, partition_lba,
                                             disk_sig, read_u32(entry + 12));
            }
        }
    }

    if (preferred_sig != 0U && preferred_lba != 0U) {
        usize i;
        for (i = 0; i < g_mount_count; i++) {
            if (g_mounts[i].disk_signature == preferred_sig &&
                g_mounts[i].partition_start_lba == preferred_lba) {
                if (i != 0) {
                    swap_mounts(0, i);
                }
                break;
            }
        }
    }

    finalize_mount_paths();
    return g_mount_count > 0;
}

usize fat32_get_mount_count(void) {
    return g_mount_count;
}

int fat32_get_volume_label(usize index, char out_label[12]) {
    if (index >= g_mount_count || !out_label) return -1;
    string_copy(out_label,g_mounts[index].label,12);
    return 0;
}

#include "fat32_label.h"

int fat32_get_mount_info(usize index, struct FsMountInfo* out_info) {
    if (index >= g_mount_count || !out_info || (!g_mounts[index].ready&&!g_mounts[index].required_fault)) {
        return 0;
    }

    string_copy(out_info->mount_path, g_mounts[index].mount_path, FS_MOUNT_PATH_MAX);
    string_copy(out_info->part_uuid, g_mounts[index].part_uuid, FS_PART_UUID_MAX);
    string_copy(out_info->disk_name, disk_get_name(g_mounts[index].disk_id),
                FS_DISK_NAME_MAX);
    out_info->disk_id = g_mounts[index].disk_id;
    out_info->volume_id = g_mounts[index].volume_id;
    out_info->partition_start_lba = g_mounts[index].partition_start_lba;
    return 1;
}

/* The folders of the last listings, while nothing is written. */
struct ListFolder {
    char path[256];
    const struct Fat32Mount* mount;
    u32 cluster, generation, writes;
};
static struct ListFolder list_folder[4];
static usize list_folder_next;
static int listed_directory(const char* path, const struct Fat32Mount** mount, u32* cluster) {
    struct ListFolder* f;
    usize i, n = 0;
    for (i = 0; i < 4U; i++) {
        f = &list_folder[i];
        if (f->mount == *mount && f->writes == writes_done && f->generation == f->mount->generation &&
            f->mount->ready) {
            for (n = 0; f->path[n] && f->path[n] == path[n]; n++);
            if (f->path[n] == path[n]) { *mount = f->mount; *cluster = f->cluster; return 1; }
        }
    }
    if (!resolve_directory(path, mount, cluster)) return 0;
    for (n = 0; path[n]; n++) if (n + 1U >= sizeof(list_folder[0].path)) return 1;
    f = &list_folder[list_folder_next++ & 3U];
    for (i = 0; i <= n; i++) f->path[i] = path[i];
    f->mount = *mount; f->cluster = *cluster;
    f->generation = (*mount)->generation; f->writes = writes_done;
    return 1;
}

static int list_dir_result(const char* path, usize index, struct FsDirEntry* out_entry,int include_hidden) {
    FAT_IO_SCOPE;
    char home_path[1024];
    if(users_fs_prepare(path,home_path,sizeof(home_path),0))return STORAGE_DENIED;
    path=home_path;
    if(fs_dispatch_path(path)) {
        int rc=fs_dispatch_list(path,index,out_entry);
        return rc>0?STORAGE_OK:rc<0?STORAGE_IO:STORAGE_END;
    }
    const struct Fat32Mount* mount;
    u32 directory_cluster;
    struct DirEntryInfo entry;

    if (!out_entry) {
        return STORAGE_INVALID;
    }

    if (!g_initialized && !fat32_init()) {
        return STORAGE_IO;
    }

    usize physical_index;
    int extra=volume_list_extra(path,index,out_entry,&physical_index);
    if(extra)return extra>0?STORAGE_OK:STORAGE_IO;
    index=physical_index;

    const char* inner;
    if(!resolve_mount_from_path(path,&mount,&inner))return STORAGE_IO;
    if(mount->backend){
        /* Volume metadata is never exposed, including to superadmins. Internal
           permission/link readers explicitly opt into the hidden namespace. */
        usize visible=0;
        for(usize raw=0;;raw++){
            int rc=backend_result(mount->backend->list(mount->backend_context,inner,raw,out_entry,include_hidden||users_fs_is_internal()));
            if(rc)return rc;
            if(inner[0]=='/'&&!inner[1]&&!users_fs_is_internal()&&
               (strings_equal_ci(out_entry->name,"__sdos_vol__")||strings_equal_ci(out_entry->name,"sdos_vol")))continue;
            if(visible++==index)return STORAGE_OK;
            if(raw==(usize)-1)return STORAGE_LIMIT;
        }
    }
    if (!listed_directory(path, &mount, &directory_cluster))return STORAGE_IO;

    u32 errors=read_errors;
    if (!scan_directory(mount, directory_cluster, 0, index, include_hidden?2:1, &entry)) {
        return errors==read_errors?STORAGE_END:STORAGE_IO;
    }
    string_copy(out_entry->name, entry.name, FS_NAME_MAX);
    out_entry->is_directory =
        (u8)(((entry.attributes & FAT_ATTR_DIRECTORY) != 0U) ? 1U : 0U);
    out_entry->size = entry.size;
    return STORAGE_OK;
}

int fat32_list_dir(const char* path,usize index,struct FsDirEntry* out_entry) {
    return list_dir_result(path,index,out_entry,0)==STORAGE_OK;
}

int fat32_list_dir_status(const char* path,usize index,struct FsDirEntry* out_entry) {
    return list_dir_result(path,index,out_entry,1);
}

static int ensure_file_chain_capacity(const struct Fat32Mount* mount,
                                      u32 first_cluster, usize size) {
    usize cluster_bytes;
    usize required_clusters;
    usize current_clusters = 0;
    u32 last_cluster = first_cluster;
    usize guard = 0;

    if (!mount || !cluster_valid(mount, first_cluster)) {
        return 0;
    }

    cluster_bytes = (usize)mount->sectors_per_cluster * 512U;
    if (cluster_bytes == 0U) {
        return 0;
    }
    required_clusters = size / cluster_bytes + (size % cluster_bytes != 0U);
    if (required_clusters == 0U) {
        required_clusters = 1U;
    }

    u32 slot = first_cluster % 8U;
    if (chain_hints[slot].mount == mount && chain_hints[slot].first == first_cluster) {
        if (chain_hints[slot].count >= required_clusters) return 1;
        last_cluster = chain_hints[slot].last;
        current_clusters = chain_hints[slot].count - 1U;
    }

    for (;;) {
        int more;

        current_clusters++;
        if (current_clusters >= required_clusters) {
            chain_hints[slot].mount = mount;
            chain_hints[slot].first = first_cluster;
            chain_hints[slot].count = current_clusters;
            chain_hints[slot].last = last_cluster;
            return 1;
        }
        /* Only a real EOC may be extended; errors/corrupt links fail. */
        more = next_link(mount, &last_cluster);
        if (more < 0) {
            return 0;
        }
        if (!more) {
            break;
        }
        if (++guard > 1024U * 1024U) {
            return 0;
        }
    }

    /* Coalesce link updates per FAT sector; commit both copies before any
       file size is published. Regular-file tails need no pre-zero pass. */
    fat_batch=1;
    int ok=1;
    u32 original_tail=last_cluster,added_first=0;
    while (current_clusters < required_clusters) {
        u32 new_cluster;

        int allocated=alloc_free_cluster(mount,&new_cluster);
        if(allocated<=0){ok=allocated;break;}
        if (!write_fat_entry(mount, last_cluster, new_cluster)) {
            /* FAT#1 may already link it while a mirror failed. Release it
               only when FAT#1 still ends the chain; if linked, the rollback
               below frees it with the rest; if unknown, leak it. */
            u32 link=read_next_cluster(mount,last_cluster);
            if(link>=FAT32_EOC)(void)write_fat_entry(mount, new_cluster, 0U);
            else if(link==new_cluster&&!added_first)added_first=new_cluster;
            ok=0; break;
        }
        last_cluster = new_cluster;
        if(!added_first)added_first=new_cluster;
        current_clusters++;
    }

    /* A failed growth (no space or I/O) must not consume free clusters
       without publishing them in the file size. Restore the old EOC first,
       then free; if either step fails the added clusters are only leaked. */
    if(ok<=0&&added_first) {
        if(!write_fat_entry(mount,original_tail,0x0FFFFFFFU)||
           !free_cluster_chain(mount,added_first))ok=0;
    }
    fat_batch=0;
    int committed=flush_fat_cache();
    if (!committed || ok<=0) {
        invalidate_chain_hints();
        return committed?ok:0;
    }
    chain_hints[slot].mount = mount;
    chain_hints[slot].first = first_cluster;
    chain_hints[slot].count = current_clusters;
    chain_hints[slot].last = last_cluster;
    return 1;
}

/* Transfer adjacent clusters as one bounded disk request, stopping at every
   fragmented extent. Partial-sector updates remain read/modify/write. */
static int file_io(const struct Fat32Mount* mount,u32 first,usize offset,
                   void* buffer,usize size,int writing) {
    u32 cluster=first,index=0,slot=8;
    usize cb=(usize)mount->sectors_per_cluster*512U;
    u8* p=buffer;
    if(!size) return 1;
    /* Source/destination clusters often share the same number on two volumes.
       Associative lookup avoids evicting their sequential positions each chunk. */
    for(u32 i=0;i<8;i++)if(read_cursors[i].mount==mount&&read_cursors[i].first==first){slot=i;break;}
    if(slot==8) {
        for(u32 i=0;i<8;i++)if(!read_cursors[i].mount){slot=i;break;}
        if(slot==8)slot=(read_cursor_replace++)%8U;
        read_cursors[slot].mount=0;
    }
    if(read_cursors[slot].mount==mount && read_cursors[slot].first==first &&
       read_cursors[slot].index<=offset/cb) {
        index=read_cursors[slot].index; cluster=read_cursors[slot].cluster;
        offset-=index*cb;
    }
    while(offset>=cb) {
        cluster=read_next_cluster(mount,cluster); index++; offset-=cb;
        if(cluster<2U || cluster>=max_data_clusters(mount)) return refused(__LINE__,cluster);
    }
    while(size) {
        if(cluster<2U || cluster>=max_data_clusters(mount)) return refused(__LINE__,cluster);
        u32 sector=(u32)(offset/512U), lba=cluster_to_lba(mount,cluster)+sector;
        usize part=offset%512U, bytes;
        if(!part && size>=512U) {
            u32 n=(u32)(size/512U), span=mount->sectors_per_cluster-sector;
            u32 last=cluster;
            if(n>DISK_BATCH_SECTORS) n=DISK_BATCH_SECTORS;
            while(span<n) {
                u32 next=read_next_cluster(mount,last);
                if(next!=last+1U || next>=max_data_clusters(mount)) break;
                last=next; span+=mount->sectors_per_cluster;
            }
            if(n>span) n=span;
            bytes=n*512U;
            if(writing ? !(n==1U?write_counted(mount->disk_id,lba,p):disk_write_piece?disk_write_piece(mount->disk_id,lba,n,p):disk_write_sectors(mount->disk_id,lba,n,p)) :
                         !disk_read_sectors(mount->disk_id,lba,n,p)) return refused(__LINE__,lba);
        } else {
            bytes=512U-part; if(bytes>size) bytes=size;
            if(!disk_read_sector(mount->disk_id,lba,sector_buffer)) return refused(__LINE__,lba);
            if(writing) {
                /* This sector was already read for RMW; full-sector writes
                   stay streaming and never read payload just to compare it. */
                if(!memory_equal(sector_buffer+part,p,bytes)) {
                    memory_copy(sector_buffer+part,p,bytes);
                    if(!write_counted(mount->disk_id,lba,sector_buffer)) return refused(__LINE__,lba);
                }
            } else memory_copy(p,sector_buffer+part,bytes);
        }
        size-=bytes; p+=bytes; offset+=bytes;
        while(offset>=cb && (size || offset>cb)) {
            cluster=read_next_cluster(mount,cluster); index++; offset-=cb;
            if(cluster<2U || cluster>=max_data_clusters(mount)) return refused(__LINE__,cluster);
        }
    }
    read_cursors[slot].mount=mount; read_cursors[slot].first=first;
    read_cursors[slot].index=index; read_cursors[slot].cluster=cluster;
    return 1;
}

int fat32_load_file(const char* path, void* destination, usize max_size, usize* out_size) {
    FAT_IO_SCOPE;
    char home_path[1024];
    if(users_fs_prepare(path,home_path,sizeof(home_path),0))return 0;
    path=home_path;
    if(fs_dispatch_path(path)){
        usize size=0,got=0;int directory=0;
        if(fs_dispatch_stat(path,&size,&directory)||directory||size>max_size||
           fs_dispatch_read(path,0,destination,size,&got)||got!=size)return 0;
        if(out_size)*out_size=got;
        return 1;
    }
    const struct Fat32Mount* mount;
    const char* inner_path;
    struct DirEntryInfo file;

    if (!g_initialized && !fat32_init()) {
        return 0;
    }

    if (!resolve_mount_from_path(path, &mount, &inner_path)) {
        return 0;
    }

    if(mount->backend){
        usize size=0,got=0;int directory=0;
        if(backend_result(mount->backend->stat(mount->backend_context,inner_path,&size,&directory))||
           directory||size>max_size||(size&&!destination)||
           backend_result(mount->backend->read(mount->backend_context,inner_path,0,destination,size,&got))||got!=size)return 0;
        if(out_size)*out_size=got;
        return 1;
    }

    if (!find_path_in_mount(mount, inner_path, &file)) {
        return 0;
    }

    if ((file.attributes & FAT_ATTR_DIRECTORY) != 0) {
        return 0;
    }

    if ((usize)file.size > max_size) {
        return 0;
    }

    if(!file_io(mount,file.cluster,0U,destination,file.size,0)) return 0;

    if (out_size) {
        *out_size = file.size;
    }

    return 1;
}

int fat32_read_file(const char* path, void* destination, usize max_size, usize* out_size) {
    FAT_IO_SCOPE;
    return fat32_load_file(path, destination, max_size, out_size) ? 0 : -1;
}

int fat32_read_area(const char* path, usize offset, void* destination,
                    usize length, usize* out_read) {
    FAT_IO_SCOPE;
    char home_path[1024];
    if(users_fs_prepare(path,home_path,sizeof(home_path),0))return -1;
    path=home_path;
    if(fs_dispatch_path(path))return fs_dispatch_read(path,offset,destination,length,out_read);
    const struct Fat32Mount* mount;
    const char* inner_path;
    struct DirEntryInfo file;
    usize remaining;

    if (!path || (length > 0U && !destination)) return -1;
    if (out_read) *out_read = 0U;
    if (!g_initialized && !fat32_init()) return -1;
    if (!resolve_mount_from_path(path, &mount, &inner_path))return -1;
    if(mount->backend)return backend_result(mount->backend->read(mount->backend_context,inner_path,offset,destination,length,out_read));
    if (!find_path_in_mount(mount, inner_path, &file) ||
        (file.attributes & FAT_ATTR_DIRECTORY) != 0) return -1;
    if (length == 0U || offset >= (usize)file.size) return 0;

    remaining = (usize)file.size - offset;
    if (remaining > length) remaining = length;
    if(!file_io(mount,file.cluster,offset,destination,remaining,0)) return -1;
    if (out_read) *out_read = remaining;
    return 0;
}

static int prepare_file_capacity(const struct Fat32Mount* mount,struct DirEntryInfo* file,usize size) {
    if(!size)return 1;
    if(file->cluster>=2U)return ensure_file_chain_capacity(mount,file->cluster,size);
    if(file->cluster!=0U)return 0;
    u32 first=0;
    int rc=alloc_free_cluster(mount,&first);
    if(rc<=0)return rc;
    /* A full first cluster is overwritten before its directory size/cluster
       is published. Keep zeroing for short first writes and for directories. */
    if(size<(usize)mount->sectors_per_cluster*512U&&!clear_cluster(mount,first))rc=0;
    else rc=ensure_file_chain_capacity(mount,first,size);
    if(rc<=0){if(!free_cluster_chain(mount,first))return 0;return rc;}
    file->cluster=first;
    return 1;
}

static int publish_file_size(const struct Fat32Mount* mount,struct DirEntryInfo* file,usize size) {
    if((size<file->size||(!size&&file->cluster>=2U))&&!fat32_space_prepare_write(mount))return 0;
    u32 tail=0,discard=0;
    if(size&&size<file->size) {
        usize bytes=(usize)mount->sectors_per_cluster*512U;
        usize needed=size/bytes+(size%bytes!=0U);
        tail=file->cluster;
        for(usize i=1;i<needed;i++) {
            tail=read_next_cluster(mount,tail);
            if(tail<2U||tail>=max_data_clusters(mount))return 0;
        }
        discard=read_next_cluster(mount,tail);
        /* Check before publishing: a corrupt tail link must not be freed. */
        if(discard<FAT32_EOC&&!cluster_valid(mount,discard))return 0;
    }
    if(!disk_read_sector(mount->disk_id,file->dir_entry_lba,sector_buffer))return 0;
    u8* entry=sector_buffer+file->dir_entry_offset;
    u8 original[32];memory_copy(original,entry,sizeof(original));
    u32 first=size?file->cluster:0;
    write_u16(entry+20,(u16)(first>>16));write_u16(entry+26,(u16)first);
    write_u32(entry+28,(u32)size);fat_time_modified(entry);
    if(!memory_equal(original,entry,sizeof(original))&&
       !write_counted(mount->disk_id,file->dir_entry_lba,sector_buffer))return 0;
    /* Publish the shorter size before releasing clusters, so an interrupted
       shrink cannot leave a directory referencing already-reused storage. */
    if(!size&&file->cluster>=2U)return free_cluster_chain(mount,file->cluster);
    if(tail&&discard<FAT32_EOC) {
        if(!write_fat_entry(mount,tail,0x0FFFFFFFU))return 0;
        return free_cluster_chain(mount,discard);
    }
    return 1;
}

int fat32_write_file(const char* path, const void* data, usize size) {
    FAT_IO_SCOPE;
    char home_path[1024];
    int access=prepare_write_path(path,home_path,sizeof(home_path));if(access)return access;
    path=home_path;
    const struct Fat32Mount* mount;
    const char* inner_path;
    struct DirEntryInfo file;

    if (!path || (!data&&size)) {
        return -1;
    }

    if (!g_initialized && !fat32_init()) {
        return -1;
    }

    if (!resolve_mount_from_path(path, &mount, &inner_path)) {
        return -1;
    }

    access=mount_write_status(mount);if(access)return access;

    if(mount->backend)return backend_result(mount->backend->write(mount->backend_context,inner_path,data,size,0));
    if(size>0xffffffffU)return STORAGE_LIMIT;

    if (!find_path_in_mount(mount, inner_path, &file)) {
        const struct Fat32Mount* parent_mount;
        u32 parent_cluster;
        char name[FS_NAME_MAX];

        if (!resolve_parent_and_name(path, &parent_mount, &parent_cluster, name)) {
            return -1;
        }
        if (parent_mount != mount) {
            return -1;
        }
        if (find_in_directory(mount, parent_cluster, name, &file)) {
            return -1;
        }
        int created=create_directory_record(mount,parent_cluster,name,0x00U,0U,0U,&file,0);
        if(created<=0)return created<0?created:-1;
    }

    if ((file.attributes & (FAT_ATTR_DIRECTORY | 0x01U)) != 0) {
        return -1;
    }

    u32 original_cluster=file.cluster;
    int capacity=prepare_file_capacity(mount,&file,size);
    if(capacity<=0)return capacity<0?capacity:-1;

    if(!file_io(mount,file.cluster,0U,(void*)data,size,1)) {
        if(!original_cluster&&file.cluster)(void)free_cluster_chain(mount,file.cluster);
        return -1;
    }
    return publish_file_size(mount,&file,size)?0:-1;
}

int fat32_append_file(const char* path, const void* data, usize size) {
    FAT_IO_SCOPE;
    char home_path[1024];
    int access=prepare_write_path(path,home_path,sizeof(home_path));if(access)return access;
    path=home_path;
    const struct Fat32Mount* mount;
    const char* inner_path;
    struct DirEntryInfo file;
    static const u8 empty_data = 0;
    usize old_size;
    usize new_size;

    if (!path || (!data && size > 0U)) {
        return -1;
    }
    if (!g_initialized && !fat32_init()) {
        return -1;
    }
    if (!resolve_mount_from_path(path, &mount, &inner_path)) {
        return -1;
    }
    access=mount_write_status(mount);if(access)return access;

    if(mount->backend)return backend_result(mount->backend->write(mount->backend_context,inner_path,data,size,1));

    if (!find_path_in_mount(mount, inner_path, &file)) {
        int created=fat32_write_file(path,&empty_data,0U);
        if(created)return created;
        if (!find_path_in_mount(mount, inner_path, &file)) {
            return -1;
        }
    }

    if ((file.attributes & (FAT_ATTR_DIRECTORY | 0x01U)) != 0) {
        return -1;
    }
    if (size > 0xFFFFFFFFU - file.size) {
        return -1;
    }
    if(!size)return 0;

    old_size = (usize)file.size;
    new_size = old_size + size;
    u32 original_cluster=file.cluster;
    int capacity=prepare_file_capacity(mount,&file,new_size);
    if(capacity<=0)return capacity<0?capacity:-1;

    if(!file_io(mount,file.cluster,old_size,(void*)data,size,1)) {
        if(!original_cluster&&file.cluster)(void)free_cluster_chain(mount,file.cluster);
        return -1;
    }
    return publish_file_size(mount,&file,new_size)?0:-1;
}

int fat32_write_area(const char* path, usize offset, const void* data, usize size) {
    FAT_IO_SCOPE;
    char home_path[1024];
    int access=prepare_write_path(path,home_path,sizeof(home_path));if(access)return access;
    path=home_path;
    const struct Fat32Mount* mount;
    const char* inner_path;
    struct DirEntryInfo file;

    if (!path || (!data && size)) return -1;
    if (!g_initialized && !fat32_init()) return -1;
    if (!resolve_mount_from_path(path, &mount, &inner_path)) return -1;
    access=mount_write_status(mount);if(access)return access;
    if (mount->backend || !find_path_in_mount(mount, inner_path, &file) ||
        (file.attributes & (FAT_ATTR_DIRECTORY | 0x01U)) != 0) return refused(__LINE__,0)-1;
    if (offset > file.size || size > (usize)file.size - offset) return refused(__LINE__,file.size)-1;
    if (!size) return 0;
    if (!file_io(mount,file.cluster,offset,(void*)data,size,1)) return -1;
    return publish_file_size(mount,&file,file.size)?0:refused(__LINE__,file.dir_entry_lba)-1;      /* the time of the change */
}

int fat32_delete_file(const char* path) {
    FAT_IO_SCOPE;
    int link=volume_delete_link(path);if(link)return link>0?0:link==STORAGE_MEDIA_READ_ONLY?link:-1;
    char home_path[1024];
    int access=prepare_write_path(path,home_path,sizeof(home_path));if(access)return access;
    path=home_path;
    const struct Fat32Mount* mount;
    const char* inner_path;
    struct DirEntryInfo entry;

    if (!path) {
        return -1;
    }
    if (!g_initialized && !fat32_init()) {
        return -1;
    }
    if (!resolve_mount_from_path(path, &mount, &inner_path)) {
        return -1;
    }
    access=mount_write_status(mount);if(access)return access;
    if(mount->backend)return backend_result(mount->backend->remove(mount->backend_context,inner_path,0));
    if (!find_path_in_mount(mount, inner_path, &entry)) {
        return -1;
    }
    if ((entry.attributes & FAT_ATTR_DIRECTORY) != 0) {
        return -1;
    }

    if (entry.cluster>=2U&&!fat32_space_prepare_write(mount))return -1;
    if (!mark_directory_record_deleted(mount, &entry)) {
        return -1;
    }

    if (entry.cluster >= 2U) {
        if (!free_cluster_chain(mount, entry.cluster)) {
            return -1;
        }
    }
    return 0;
}

int fat32_create_file(const char* path) {
    /* API thunks serialize application calls; also reject a nested create
       from a disk callback before it can share FAT's working buffers. */
    if(task_storage_enter)task_storage_enter();
    if(fat_io_depth)return STORAGE_BUSY;
    FAT_IO_SCOPE;
    if(!path||!path[0])return STORAGE_INVALID;
    char prepared[1024];
    int access=prepare_write_path(path,prepared,sizeof(prepared));if(access)return access;
    if(volume_refuse_link_mutation(path))return STORAGE_DENIED;
    if(fs_dispatch_path(prepared))return STORAGE_UNSUPPORTED;
    if(!g_initialized&&!fat32_init())return STORAGE_IO;
    const struct Fat32Mount* mount;
    u32 parent_cluster;
    char name[FS_NAME_MAX];
    const char* inner;
    if(!resolve_mount_from_path(prepared,&mount,&inner))return STORAGE_IO;
    if(mount->backend){
        access=mount_write_status(mount);if(access)return access;
        return backend_result(mount->backend->create(mount->backend_context,inner,0));
    }
    if(!resolve_parent_and_name(prepared,&mount,&parent_cluster,name))return STORAGE_IO;
    if(!valid_vfat_component(name))return STORAGE_INVALID;
    access=mount_write_status(mount);if(access)return access;
    struct DirEntryInfo exists;
    u32 errors_before=read_errors;
    if(find_in_directory(mount,parent_cluster,name,&exists))return STORAGE_EXISTS;
    if(read_errors!=errors_before)return STORAGE_IO;
    int created=create_directory_record(mount,parent_cluster,name,0x20U,0U,0U,0,0);
    return created>0?STORAGE_OK:created<0?created:STORAGE_IO;
}

int fat32_mkdir(const char* path) {
    FAT_IO_SCOPE;
    char home_path[1024];
    int access=prepare_write_path(path,home_path,sizeof(home_path));if(access)return access;
    path=home_path;
    const struct Fat32Mount* mount;
    u32 parent_cluster;
    char name[FS_NAME_MAX];
    u32 new_cluster;
    char dot[11] = {'.',' ',' ',' ',' ',' ',' ',' ',' ',' ',' '};
    char dotdot[11] = {'.','.',' ',' ',' ',' ',' ',' ',' ',' ',' '};
    u32 first_lba;
    struct DirEntryInfo exists;

    if (!path) {
        return -1;
    }
    if (!g_initialized && !fat32_init()) {
        return -1;
    }
    const char* inner;
    if(!resolve_mount_from_path(path,&mount,&inner))return STORAGE_IO;
    if(mount->backend){
        access=mount_write_status(mount);if(access)return access;
        return backend_result(mount->backend->create(mount->backend_context,inner,1));
    }
    if (!resolve_parent_and_name(path, &mount, &parent_cluster, name)) {
        return -1;
    }
    access=mount_write_status(mount);if(access)return access;
    if (find_in_directory(mount, parent_cluster, name, &exists)) {
        return -1;
    }
    int allocated=alloc_free_cluster(mount,&new_cluster);
    if(allocated<=0)return allocated<0?allocated:-1;
    if (!clear_cluster(mount, new_cluster)) {
        (void)free_cluster_chain(mount, new_cluster);
        return -1;
    }
    int created=create_directory_record(mount,parent_cluster,name,FAT_ATTR_DIRECTORY,new_cluster,0U,0,0);
    if (created<=0) {
        if(!free_cluster_chain(mount,new_cluster))return -1;
        return created<0?created:-1;
    }

    first_lba = cluster_to_lba(mount, new_cluster);
    if (!disk_read_sector(mount->disk_id, first_lba, sector_buffer)) {
        return -1;
    }
    build_dir_entry(sector_buffer + 0, dot, FAT_ATTR_DIRECTORY, new_cluster, 0);
    /* The FAT spec stores `..` of a root child as 0; resolve_dotdot maps it. */
    build_dir_entry(sector_buffer + 32, dotdot, FAT_ATTR_DIRECTORY,
                    parent_cluster == mount->root_cluster ? 0U : parent_cluster, 0);
    if (!write_counted(mount->disk_id, first_lba, sector_buffer)) {
        return -1;
    }
    return 0;
}

int fat32_rmdir(const char* path) {
    FAT_IO_SCOPE;
    char home_path[1024];
    int access=prepare_write_path(path,home_path,sizeof(home_path));if(access)return access;
    if(volume_refuse_link_mutation(path))return -1;
    path=home_path;
    const struct Fat32Mount* mount;
    const char* inner_path;
    struct DirEntryInfo entry;

    if (!path) {
        return -1;
    }
    if (!g_initialized && !fat32_init()) {
        return -1;
    }
    if (!resolve_mount_from_path(path, &mount, &inner_path)) {
        return -1;
    }
    access=mount_write_status(mount);if(access)return access;
    if (inner_path[0] == '/' && inner_path[1] == 0) {
        return -1;
    }
    if(mount->backend)return backend_result(mount->backend->remove(mount->backend_context,inner_path,1));
    if (!find_path_in_mount(mount, inner_path, &entry)) {
        return -1;
    }
    if ((entry.attributes & FAT_ATTR_DIRECTORY) == 0 || is_dot_entry(&entry) ||
        entry.cluster == mount->root_cluster) {
        return -1;
    }
    /* Only a fully read, verified-empty directory may be removed. */
    if (directory_is_empty(mount, entry.cluster) != 1) {
        return -1;
    }

    if (entry.cluster>=2U&&!fat32_space_prepare_write(mount))return -1;
    if (!mark_directory_record_deleted(mount, &entry)) {
        return -1;
    }

    if (entry.cluster >= 2U) {
        if (!free_cluster_chain(mount, entry.cluster)) {
            return -1;
        }
    }
    return 0;
}

/* 1: directory is not folder and not below it; 0 also if that cannot be read. */
static int outside_of(const struct Fat32Mount* mount,u32 directory,u32 folder) {
    for(int depth=0;depth<256;depth++) {
        struct DirEntryInfo up;
        if(directory==folder)return 0;
        if(directory==mount->root_cluster)return 1;
        if(!find_in_directory(mount,directory,"..",&up))return 0;
        resolve_dotdot(mount,&up);directory=up.cluster;
    }
    return 0;
}
/* The `..` of a folder that moved. */
static int set_dotdot(const struct Fat32Mount* mount,u32 folder,u32 parent) {
    u32 lba=cluster_to_lba(mount,folder);
    if(parent==mount->root_cluster)parent=0;
    if(!disk_read_sector(mount->disk_id,lba,sector_buffer))return 0;
    u8* up=sector_buffer+32;
    if(up[0]!='.'||up[1]!='.'||up[2]!=' '||!(up[11]&FAT_ATTR_DIRECTORY))return 0;
    write_u16(up+20,(u16)(parent>>16));write_u16(up+26,(u16)parent);
    return write_counted(mount->disk_id,lba,sector_buffer);
}
int fat32_rename(const char* old_path, const char* new_path) {
    FAT_IO_SCOPE;
    char old_home[1024],new_home[1024];
    int access=prepare_write_path(old_path,old_home,sizeof(old_home));if(access)return access;
    access=prepare_write_path(new_path,new_home,sizeof(new_home));if(access)return access;
    if(volume_refuse_link_mutation(old_path)||volume_refuse_link_mutation(new_path))return -1;
    old_path=old_home;new_path=new_home;
    const struct Fat32Mount* old_mount;
    const struct Fat32Mount* new_mount;
    u32 old_parent;
    u32 new_parent;
    char old_name[FS_NAME_MAX];
    char new_name[FS_NAME_MAX];
    struct DirEntryInfo old_entry;
    struct DirEntryInfo collision;
    u8 original[32];

    if (!old_path || !new_path) {
        return -1;
    }
    if (!g_initialized && !fat32_init()) {
        return -1;
    }
    const char* old_inner;const char* new_inner;
    if(!resolve_mount_from_path(old_path,&old_mount,&old_inner)||
       !resolve_mount_from_path(new_path,&new_mount,&new_inner))return STORAGE_IO;
    if(old_mount->backend||new_mount->backend){
        if(old_mount!=new_mount)return STORAGE_UNSUPPORTED;
        access=mount_write_status(old_mount);if(access)return access;
        return backend_result(old_mount->backend->rename(old_mount->backend_context,old_inner,new_inner));
    }
    if (!resolve_parent_and_name(old_path, &old_mount, &old_parent, old_name) ||
        !resolve_parent_and_name(new_path, &new_mount, &new_parent, new_name)) {
        return -1;
    }
    if (old_mount != new_mount) {
        return -1;
    }
    access=mount_write_status(old_mount);if(access)return access;
    if (!find_in_directory(old_mount, old_parent, old_name, &old_entry) ||
        is_dot_entry(&old_entry)) {
        return -1;
    }
    if (find_in_directory(old_mount, new_parent, new_name, &collision)) {
        return -1;
    }
    int folder_moves=old_parent!=new_parent&&(old_entry.attributes&FAT_ATTR_DIRECTORY);
    if(folder_moves&&!outside_of(old_mount,new_parent,old_entry.cluster))return -1;
    if(!disk_read_sector(old_mount->disk_id,old_entry.dir_entry_lba,sector_buffer))return -1;
    memory_copy(original,sector_buffer+old_entry.dir_entry_offset,sizeof(original));
    struct DirEntryInfo made;
    int created=create_directory_record(old_mount,new_parent,new_name,old_entry.attributes,
                                       old_entry.cluster,old_entry.size,&made,original);
    if(created<=0)return created<0?created:-1;
    if(folder_moves&&!set_dotdot(old_mount,old_entry.cluster,new_parent)) {
        (void)mark_directory_record_deleted(old_mount,&made);
        return -1;
    }
    if (!mark_directory_record_deleted(old_mount, &old_entry)) {
        return -1;
    }
    return 0;
}

int fat32_is_dir(const char* path) {
    FAT_IO_SCOPE;
    char home_path[1024];
    if(users_fs_prepare(path,home_path,sizeof(home_path),0))return 0;
    path=home_path;
    if(fs_dispatch_path(path)){usize size=0;int directory=0;return !fs_dispatch_stat(path,&size,&directory)&&directory;}
    const struct Fat32Mount* mount;
    const char* inner_path;
    struct DirEntryInfo entry;

    if (!path) {
        return 0;
    }

    if (!g_initialized && !fat32_init()) {
        return 0;
    }

    if (!resolve_mount_from_path(path, &mount, &inner_path)) {
        return 0;
    }
    if(mount->backend){
        usize size=0;int directory=0;
        return backend_result(mount->backend->stat(mount->backend_context,inner_path,&size,&directory))==STORAGE_OK&&directory;
    }

    if (inner_path[0] == '/' && inner_path[1] == 0) {
        return 1;
    }

    if (!find_path_in_mount(mount, inner_path, &entry)) {
        return 0;
    }

    return ((entry.attributes & FAT_ATTR_DIRECTORY) != 0) ? 1 : 0;
}

int fat32_is_file(const char* path) {
    FAT_IO_SCOPE;
    char home_path[1024];
    if(users_fs_prepare(path,home_path,sizeof(home_path),0))return 0;
    path=home_path;
    if(fs_dispatch_path(path)){usize size=0;int directory=0;return !fs_dispatch_stat(path,&size,&directory)&&!directory;}
    const struct Fat32Mount* mount;
    const char* inner_path;
    struct DirEntryInfo entry;

    if (!path) {
        return 0;
    }

    if (!g_initialized && !fat32_init()) {
        return 0;
    }

    if (!resolve_mount_from_path(path, &mount, &inner_path)) {
        return 0;
    }
    if(mount->backend){
        usize size=0;int directory=0;
        return backend_result(mount->backend->stat(mount->backend_context,inner_path,&size,&directory))==STORAGE_OK&&!directory;
    }

    if (!find_path_in_mount(mount, inner_path, &entry)) {
        return 0;
    }

    return ((entry.attributes & FAT_ATTR_DIRECTORY) == 0) ? 1 : 0;
}

int fat32_get_file_size(const char* path, usize* out_size) {
    FAT_IO_SCOPE;
    char home_path[1024];
    if(users_fs_prepare(path,home_path,sizeof(home_path),0))return -1;
    path=home_path;
    if(fs_dispatch_path(path)){int directory=0;return !out_size||fs_dispatch_stat(path,out_size,&directory)||directory?-1:0;}
    const struct Fat32Mount* mount;
    const char* inner_path;
    struct DirEntryInfo entry;

    if (!path || !out_size) {
        return -1;
    }

    if (!g_initialized && !fat32_init()) {
        return -1;
    }

    if (!resolve_mount_from_path(path, &mount, &inner_path))return -1;
    if(mount->backend){
        int directory=0;
        int rc=backend_result(mount->backend->stat(mount->backend_context,inner_path,out_size,&directory));
        return rc?rc:directory?STORAGE_INVALID:STORAGE_OK;
    }
    if (!find_path_in_mount(mount, inner_path, &entry) ||
        (entry.attributes & FAT_ATTR_DIRECTORY) != 0) {
        return -1;
    }

    *out_size = (usize)entry.size;
    return 0;
}

int fat32_user_canonical(const char* path,char* out,usize cap,int write) {
    FAT_IO_SCOPE;
    char prepared[1024];
    int access=write?prepare_write_path(path,prepared,sizeof(prepared)):users_fs_prepare(path,prepared,sizeof(prepared),0);
    if(access)return access==STORAGE_MEDIA_READ_ONLY?access:STORAGE_DENIED;
    if(fs_dispatch_path(prepared)) {
        usize n=0;while(prepared[n])n++;
        if(n>=cap)return STORAGE_INVALID;
        for(usize i=0;i<=n;i++)out[i]=prepared[i];
        return STORAGE_OK;
    }
    if(!g_initialized&&!fat32_init())return STORAGE_IO;
    if(write&&fat32_path_readonly(prepared))return STORAGE_MEDIA_READ_ONLY;
    return fat32_canonical_path(prepared,out,cap)?STORAGE_IO:STORAGE_OK;
}

int fat32_metadata(const char* path,struct FsMetadata* info,u32 fields,int write) {
    FAT_IO_SCOPE;
    char normalized[1024];
    const struct Fat32Mount* mount;
    const char* inner;
    struct DirEntryInfo file;
    if(!path||!info||fields&~FS_META_ALL||(!write&&fields)|| (write&&!fields))return STORAGE_INVALID;
    int access=write?prepare_write_path(path,normalized,sizeof(normalized)):users_fs_prepare(path,normalized,sizeof(normalized),0);
    if(access)return access==STORAGE_MEDIA_READ_ONLY?access:STORAGE_DENIED;
    if(fs_dispatch_path(normalized)) {
        usize bytes=0;int directory=0;
        if(write)return STORAGE_UNSUPPORTED;
        if(fs_dispatch_stat(normalized,&bytes,&directory))return STORAGE_IO;
        if(bytes>0xffffffffU)return STORAGE_LIMIT;
        *info=(struct FsMetadata){.is_directory=(u32)directory,.byte_size=(u32)bytes};
        return STORAGE_OK; /* This external driver's ABI has no timestamps. */
    }
    if(!g_initialized&&!fat32_init())return STORAGE_IO;
    if(!resolve_mount_from_path(normalized,&mount,&inner))return STORAGE_IO;
    if(write){access=mount_write_status(mount);if(access)return access;}
    if(mount->backend)return backend_result(mount->backend->metadata(mount->backend_context,inner,info,fields,write));
    if(inner[0]=='/'&&!inner[1]) {
        if(write)return STORAGE_UNSUPPORTED; /* FAT32 roots have no directory entry. */
        *info=(struct FsMetadata){.valid=FS_META_ATTRIBUTES,.attributes=FAT_ATTR_DIRECTORY,.is_directory=1};
        return STORAGE_OK;
    }
    if(!find_path_in_mount(mount,inner,&file))return STORAGE_IO;
    if(!disk_read_sector(mount->disk_id,file.dir_entry_lba,sector_buffer))return STORAGE_IO;
    u8* entry=sector_buffer+file.dir_entry_offset;
    if(!write) {
        struct FsMetadata result={.valid=FS_META_ATTRIBUTES,.attributes=entry[11]&0x37U,
            .is_directory=(entry[11]&FAT_ATTR_DIRECTORY)?1U:0U,.byte_size=read_u32(entry+28)};
        if(fat_time_decode(read_u16(entry+16),read_u16(entry+14),entry[13],&result.created))result.valid|=FS_META_CREATED;
        if(fat_time_decode(read_u16(entry+24),read_u16(entry+22),0,&result.modified))result.valid|=FS_META_MODIFIED;
        if(fat_time_decode(read_u16(entry+18),0,0,&result.accessed))result.valid|=FS_META_ACCESSED;
        *info=result;return STORAGE_OK;
    }
    if(((fields&FS_META_CREATED)&&!fat_time_valid(&info->created))||
       ((fields&FS_META_MODIFIED)&&!fat_time_valid(&info->modified))||
       ((fields&FS_META_ACCESSED)&&!fat_time_valid(&info->accessed)))return STORAGE_INVALID;
    u8 original[32];memory_copy(original,entry,sizeof(original));
    if(fields&FS_META_ATTRIBUTES) {
        if((info->attributes&~0x37U)||((info->attributes^entry[11])&FAT_ATTR_DIRECTORY))return STORAGE_INVALID;
        entry[11]=(u8)((entry[11]&~0x27U)|(info->attributes&0x27U));
    }
    if(fields&FS_META_CREATED) {
        entry[13]=(u8)((info->created.second&1U)*100U+info->created.centisecond);
        write_u16(entry+14,fat_time_clock(&info->created));
        write_u16(entry+16,fat_time_date(&info->created));
    }
    if(fields&FS_META_MODIFIED) {
        write_u16(entry+22,fat_time_clock(&info->modified));
        write_u16(entry+24,fat_time_date(&info->modified));
    }
    if(fields&FS_META_ACCESSED)write_u16(entry+18,fat_time_date(&info->accessed));
    if(memory_equal(original,entry,sizeof(original)))return STORAGE_OK;
    return write_counted(mount->disk_id,file.dir_entry_lba,sector_buffer)?STORAGE_OK:STORAGE_IO;
}

u32 fat32_required_poll(void){
    if(fat32_required_busy())return fat32_required_missing_mask();
    FAT_IO_SCOPE;
    /* Healthy polling is presence-only: no LBA reads, CID commands or waits. */
    if(disk_recovery_presence)for(u32 disk=0;disk<disk_get_count();disk++)if(fat32_required_disk_mask(disk))
        (void)disk_recovery_presence(disk);
    if(!disk_recovery_probe||!disk_recovery_read||!disk_recovery_accept)
        return fat32_required_missing_mask();
    for(u32 disk=0;disk<disk_get_count();disk++){
        int missing=0,backend_missing=0;
        for(usize i=0;i<g_mount_count;i++)if(g_mounts[i].disk_id==disk&&g_mounts[i].required_fault){
            missing=1;if(g_mounts[i].backend)backend_missing=1;
        }
        if(!missing){recovery_stage[disk]=0;continue;}
        /* SDFS identity/journal recovery is not a FAT BPB comparison. Keep the
           entire required disk quarantined until that backend has an explicit
           verified-recovery protocol; never resume using stale engine state. */
        if(backend_missing){recovery_stage[disk]=0;continue;}
        if(!recovery_stage[disk]){
            if(disk_recovery_probe(disk)){recovery_stage[disk]=1;recovery_mount[disk]=0;}
            break;
        }
        u8 sector[512];
        if(recovery_stage[disk]==1){
            int ok=disk_recovery_read(disk,0,sector)&&sector[510]==0x55&&sector[511]==0xaa;
            for(usize i=0;ok&&i<g_mount_count;i++){
                const struct Fat32Mount* m=&g_mounts[i];
                if(m->disk_id!=disk||!m->required_fault)continue;
                if(read_u32(sector+440)!=m->disk_signature){ok=0;break;}
                int found=0;
                for(u32 p=0;p<4;p++){
                    const u8* e=sector+446+16*p;
                    if((e[4]==0x0b||e[4]==0x0c)&&read_u32(e+8)==m->partition_start_lba&&read_u32(e+12)>=m->total_sectors)found=1;
                }
                if(!found)ok=0;
            }
            recovery_stage[disk]=ok?2:0;
            break;
        }
        usize i=recovery_mount[disk];
        while(i<g_mount_count&&(g_mounts[i].disk_id!=disk||!g_mounts[i].required_fault))i++;
        if(i<g_mount_count){
            const struct Fat32Mount* m=&g_mounts[i];
            int ok=disk_recovery_read(disk,m->partition_start_lba,sector)&&sector[510]==0x55&&sector[511]==0xaa;
            for(usize b=0;ok&&b<sizeof(m->boot_identity);b++)if(sector[b]!=m->boot_identity[b])ok=0;
            if(ok)recovery_mount[disk]=i+1;else recovery_stage[disk]=0;
            break;
        }
        if(disk_recovery_accept(disk)){
            for(i=0;i<g_mount_count;i++)if(g_mounts[i].disk_id==disk&&g_mounts[i].required_fault){
                g_mounts[i].generation=generation(disk);g_mounts[i].required_fault=0;g_mounts[i].ready=1;
                next_free[i]=2;
                if(volume_mount_changed)volume_mount_changed(i);
            }
            if(storage_required_restored)storage_required_restored(disk);
        }
        recovery_stage[disk]=0;
        break;
    }
    return fat32_required_missing_mask();
}

#include "fat32_space.h"
