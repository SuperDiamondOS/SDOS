#include "sdfs_mount.h"
#include "sdfs.h"
#include "fat32.h"
#include "types.h"
#include "boot_table.h"
#include "disk.h"
#include "kernel_api.h"
#include "read_cache.h"
#include "secure_mount.h"
extern int sdfs_secure_prepare(const struct SdfsIo*,struct SdfsIo*,void**,void (*)(const char*)) __attribute__((weak));
extern int sdfs_secure_flush(void*,int) __attribute__((weak));
extern void sdfs_secure_weak_flush(void*) __attribute__((weak));
extern int sdfs_secure_identity(void*,const struct SdfsInfo*) __attribute__((weak));
extern int sdfs_secure_recover(void*,struct SdfsIo*,void (*)(const char*)) __attribute__((weak));
extern int sdfs_secure_bind(void*,struct Sdfs*,const char*,void (*)(void*,int),void*) __attribute__((weak));
extern void sdfs_secure_close(void*) __attribute__((weak));
extern int sdfs_read_cache_open(const struct SdfsIo*,int (*)(void*),void*,struct SdfsReadCache**,struct SdfsIo*) __attribute__((weak));
extern void sdfs_read_cache_close(struct SdfsReadCache*) __attribute__((weak));

/* No backend code is linked into BOOT2. The system filesystem stays FAT32. */
extern int disk_flush_supported(u32) __attribute__((weak));
extern int disk_flush_unavailable(u32) __attribute__((weak));
extern int disk_flush(u32) __attribute__((weak));
extern int kernel_api_rtc_get_time(struct RtcDateTime*) __attribute__((weak));
extern u32 task_millis(void) __attribute__((weak));

struct ListCache;
/* stamp: bumped before every namespace/attribute mutation through this backend.
   names: bumped when a name may have come, gone or changed. */
struct KnownPath { char asked[256],real[256]; u32 names,used; };
#define KNOWN_PATHS 8U
struct MountedSdfs { struct Sdfs* fs; u32 disk,lba,sectors,generation,stamp; const char* io_error; struct SdfsReadCache* cache; void* encrypted; struct ListCache* list; int read_only,no_flush; void (*print)(const char*); u32 names,known_clock; int held; u32 held_since,held_asked; struct KnownPath known[KNOWN_PATHS]; };
static void list_free(struct MountedSdfs* m);
static struct MountedSdfs* boot_data;
const char* sdfs_mount_io_error(void){return boot_data?boot_data->io_error:0;}
static int failed_io(struct MountedSdfs* m,const char* reason){
    /* A failed flush can quarantine media; preserve it rather than replacing
       the original cause with subsequent read/presence failures. */
    if(!m->io_error)m->io_error=reason;
    return SDFS_IO;
}
static int equal(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static char lower(char c){return c>='A'&&c<='Z'?(char)(c+32):c;}
static int equal_ci(const char* a,const char* b){while(*a&&lower(*a)==lower(*b)){a++;b++;}return lower(*a)==lower(*b);}
static usize length(const char* s){usize n=0;while(s[n])n++;return n;}
static int copy(char* d,const char* s,usize cap){usize n=length(s);if(n>=cap)return -1;for(usize i=0;i<=n;i++)d[i]=s[i];return 0;}
static u32 get32(const u8* b){return (u32)b[0]|((u32)b[1]<<8)|((u32)b[2]<<16)|((u32)b[3]<<24);}
static void put32(u8* b,u32 v){for(u32 i=0;i<4;i++)b[i]=(u8)(v>>(i*8));}
static int result(int rc){
    switch(rc){
    case SDFS_OK:return STORAGE_OK;
    case SDFS_END:case SDFS_NOT_FOUND:return STORAGE_END;
    case SDFS_READ_ONLY:return STORAGE_MEDIA_READ_ONLY;
    case SDFS_NO_SPACE:return STORAGE_NO_SPACE;
    case SDFS_EXISTS:return STORAGE_EXISTS;
    case SDFS_NO_MEMORY:case SDFS_RANGE:case SDFS_BUFFER_SMALL:return STORAGE_LIMIT;
    case SDFS_UNSUPPORTED:case SDFS_NEEDS_REPLAY:return STORAGE_UNSUPPORTED;
    case SDFS_BUSY:return STORAGE_BUSY;
    case SDFS_INVALID:case SDFS_NOT_DIR:case SDFS_IS_DIR:case SDFS_NOT_EMPTY:return STORAGE_INVALID;
    default:return STORAGE_IO;
    }
}
static int live(struct MountedSdfs* m){
    return disk_check_media(m->disk)&&disk_media_generation(m->disk)==m->generation;
}
static int cache_live(void* p){return live(p);}
/* One failed write or flush faults the engine and latches io_error, which
   blocks every later barrier. Left that way, a single transient error made
   /data fail every call until reboot, and with it every path check that has
   to resolve a home there (non-admins could no longer even launch SYS apps).
   While the media is still live, retry the engine's recovery on the next
   call; it stays failed (and closed) while the device keeps failing. */
static void recover(struct MountedSdfs* m){
    if(!m->io_error||!live(m))return;
    m->io_error=0;m->stamp++;m->names++;
    (void)sdfs_recover(m->fs);
}
/* Changes are kept for at most HOLD_MS, and only while somebody asks for it every HOLD_ASK_MS. */
enum { HOLD_MS=30000, HOLD_ASK_MS=10000 };
static u32 clock_ms(void){return task_millis?task_millis():0;}
static int hold(void* p,int on){
    struct MountedSdfs* m=p;u32 now=clock_ms();
    if(!on&&!m->held)return STORAGE_OK;
    if(!live(m))return STORAGE_IO;
    if(on&&(!task_millis||m->read_only))return STORAGE_UNSUPPORTED;
    m->held_asked=now;
    if(on&&m->held&&now-m->held_since<HOLD_MS)return STORAGE_OK;
    int rc=sdfs_hold(m->fs,on);
    if(rc==SDFS_BUSY)return STORAGE_BUSY;
    m->held=on&&!rc;m->held_since=now;return result(rc);
}
static void hold_check(struct MountedSdfs* m){
    if(m->held&&clock_ms()-m->held_asked>HOLD_ASK_MS)(void)hold(m,0);
}
static void backend_read_only(void* p,int enabled){((struct MountedSdfs*)p)->read_only=!!enabled;}
static int io_read(void* p,sdfs_u64 sector,sdfs_u32 count,void* out){
    struct MountedSdfs* m=p;
    if(!live(m)||sector>=m->sectors||count>m->sectors-sector||sector>0xffffffffU-m->lba||
       !disk_read_sectors(m->disk,m->lba+(u32)sector,count,out)||!live(m))
        return failed_io(m,"SDOS_DATA read failed or media changed.");
    return SDFS_OK;
}
static int io_write(void* p,sdfs_u64 sector,sdfs_u32 count,const void* in){
    struct MountedSdfs* m=p;struct DiskMedia media;
    if(!live(m)||!disk_get_media(m->disk,&media)||(media.flags&STORAGE_READ_ONLY)||
       sector>=m->sectors||count>m->sectors-sector||sector>0xffffffffU-m->lba||
       !disk_write_sectors(m->disk,m->lba+(u32)sector,count,in)||!live(m))
        return failed_io(m,"SDOS_DATA write failed or media changed.");
    return SDFS_OK;
}
static int io_flush(void* p){
    struct MountedSdfs* m=p;
    if(!m->io_error&&live(m)){
        /* SDFS best-effort ordering is NOT successful disk_flush durability.
           The disk layer still reports unsupported, never a fake barrier. */
        if(m->no_flush){__asm__ volatile("":::"memory");return SDFS_OK;}
        if(disk_flush&&disk_flush(m->disk)==1&&live(m))return SDFS_OK;
        if(disk_flush_unavailable&&disk_flush_unavailable(m->disk)&&live(m)){
            m->no_flush=1;
            if(m->encrypted&&sdfs_secure_weak_flush)sdfs_secure_weak_flush(m->encrypted);
            if(m->print){
                m->print("SDFS WARNING: drive does not support verified cache flush.\n");
                m->print("Continuing without flush; journal power-loss safety is NOT guaranteed.\n");
                m->print("Power loss or unplugging may corrupt data, including during key reset.\n");
            }
            return SDFS_OK;
        }
    }
    return failed_io(m,"SDOS_DATA disk cache flush failed. Journal writes stopped.");
}
static void* io_alloc(void* p,sdfs_size n){(void)p;return kernel_api_mem_alloc((usize)n);}
static void io_free(void* p,void* v){(void)p;kernel_api_mem_free(v);}
static void close_mount(void* p){
    struct MountedSdfs* m=p;if(boot_data==m)boot_data=0;
    list_free(m);
    sdfs_unmount(m->fs);
    if(m->cache&&sdfs_read_cache_close)sdfs_read_cache_close(m->cache);
    if(m->encrypted&&sdfs_secure_close)sdfs_secure_close(m->encrypted);
    kernel_api_mem_free(m);
}

struct Lookup { const char* wanted;char* name;usize cap;int found,ambiguous; };
static int lookup_entry(void* p,const char* name,sdfs_size len,const struct SdfsStat* st){
    (void)st;struct Lookup* q=p;usize wanted=length(q->wanted);
    if(wanted!=len)return 0;
    for(usize i=0;i<wanted;i++)if(lower(name[i])!=lower(q->wanted[i]))return 0;
    if(len>=q->cap)return SDFS_RANGE;
    if(q->found){q->ambiguous=1;return SDFS_CORRUPT;}
    for(usize i=0;i<len;i++)q->name[i]=name[i];
    q->name[len]=0;q->found=1;
    return 0;
}
/* SDOS permissions and mount paths are case-insensitive. Resolve actual engine
 * spelling component by component, rejecting ambiguous case-folded siblings.
 * Missing suffixes remain canonical so create/ACL checks use the same path. */
static int canonical(void* p,const char* path,char* out,usize cap){
    struct MountedSdfs* m=p;
    if(!path||*path!='/'||!out||cap<2)return STORAGE_INVALID;
    if(!live(m))return STORAGE_IO;
    recover(m);hold_check(m);
    /* Programs use the same few paths again and again; looking one up reads its folders. */
    const char* asked=path;struct KnownPath* oldest=&m->known[0];
    for(u32 i=0;i<KNOWN_PATHS;i++){struct KnownPath* known=&m->known[i];
        if(known->used&&known->names==m->names&&equal(known->asked,path)){known->used=++m->known_clock;return copy(out,known->real,cap)?STORAGE_LIMIT:STORAGE_OK;}
        if(known->used<oldest->used)oldest=known;}
    char work[1024]="/";usize used=1;int missing=0;
    while(*path){
        while(*path=='/')path++;
        if(!*path)break;
        char component[1024],actual[1024];usize n=0;
        while(*path&&*path!='/'){if(n+1>=sizeof(component))return STORAGE_LIMIT;component[n++]=*path++;}
        component[n]=0;
        if(equal(component,"."))continue;
        if(equal(component,"..")){
            if(used>1){while(used>1&&work[used-1]!='/')used--;if(used>1)used--;work[used]=0;}
            missing=0;continue;
        }
        const char* name=component;
        if(!missing){
            struct Lookup q={component,actual,sizeof(actual),0,0};
            int rc=sdfs_list(m->fs,work,lookup_entry,&q);
            if(rc==SDFS_NOT_FOUND||rc==SDFS_NOT_DIR)missing=1;
            else if(rc||q.ambiguous)return result(rc?rc:SDFS_CORRUPT);
            if(q.found)name=actual;else missing=1;
        }
        usize len=length(name);
        if(used+(used>1)+len>=sizeof(work))return STORAGE_LIMIT;
        if(used>1)work[used++]='/';
        for(usize i=0;i<len;i++)work[used++]=name[i];
        work[used]=0;
    }
    if(copy(out,work,cap))return STORAGE_LIMIT;
    if(length(asked)<sizeof(oldest->asked)&&length(work)<sizeof(oldest->real)){
        copy(oldest->asked,asked,sizeof(oldest->asked));copy(oldest->real,work,sizeof(oldest->real));
        oldest->names=m->names;oldest->used=++m->known_clock;}
    return STORAGE_OK;
}
/* The engine accepts any component length, but FsDirEntry holds at most
   FS_NAME_MAX-1 bytes: a longer name would make its whole directory fail to
   list (STORAGE_LIMIT at that entry). Refuse to create such names. */
static int new_name_ok(const char* local){
    usize end=length(local),start;
    while(end>1&&local[end-1]=='/')end--;
    start=end;while(start&&local[start-1]!='/')start--;
    return end-start<FS_NAME_MAX;
}
static int stat_file(void* p,const char* path,usize* size,int* directory){
    struct MountedSdfs* m=p;char local[1024];int rc=canonical(p,path,local,sizeof(local));if(rc)return rc;
    /* "/file/x" does not exist; as on FAT32 that is END, not an I/O-class
       error (negative results are counted as read errors by callers). */
    struct SdfsStat st;rc=sdfs_stat(m->fs,local,&st);if(rc)return rc==SDFS_NOT_DIR?STORAGE_END:result(rc);
    if(st.size>(sdfs_u64)(usize)-1)return STORAGE_LIMIT;
    if(size)*size=(usize)st.size;
    if(directory)*directory=st.type==SDFS_DIRECTORY;
    return STORAGE_OK;
}
static int read_file(void* p,const char* path,usize offset,void* out,usize count,usize* received){
    if(received)*received=0;
    struct MountedSdfs* m=p;char local[1024];int rc=canonical(p,path,local,sizeof(local));if(rc)return rc;
    sdfs_size got=0;rc=sdfs_read(m->fs,local,offset,out,count,&got);
    if(got>count)return STORAGE_IO;
    if(received)*received=(usize)got;
    return result(rc);
}
static int attribute(struct MountedSdfs* m,const char* path,const char* name,void* out,usize n,int* found){
    sdfs_u64 bytes=0;int rc=sdfs_getattr(m->fs,path,name,out,n,&bytes);
    *found=0;if(rc==SDFS_NOT_FOUND)return STORAGE_OK;
    if(rc==SDFS_BUFFER_SMALL||(!rc&&bytes!=n))return STORAGE_IO;
    if(rc)return result(rc);
    *found=1;return STORAGE_OK;
}
static int set_attribute(struct MountedSdfs* m,const char* path,const char* name,const u8* data,usize n){
    u8 old[8];int found=0;
    if(n>sizeof(old))return STORAGE_INVALID;
    int rc=attribute(m,path,name,old,n,&found);if(rc)return rc;
    if(found){usize i=0;while(i<n&&old[i]==data[i])i++;if(i==n)return STORAGE_OK;}
    return result(sdfs_setattr(m->fs,path,name,data,n));
}
static int attributes(struct MountedSdfs* m,const char* path,u32 type,u32* value){
    u8 raw[4];int found=0,rc=attribute(m,path,"sdos.attributes",raw,sizeof(raw),&found);if(rc)return rc;
    *value=found?get32(raw):(type==SDFS_DIRECTORY?16U:32U);
    if((*value&~0x37U)||!!(*value&16U)!=(type==SDFS_DIRECTORY))return STORAGE_IO;
    return STORAGE_OK;
}
static int valid_time(const struct FsTimestamp* t){
    static const u8 days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    if(!t->year||!t->month||t->month>12||!t->day||t->hour>23||t->minute>59||t->second>59||t->centisecond>99)return 0;
    u32 max=days[t->month-1];if(t->month==2&&t->year%4==0&&(t->year%100!=0||t->year%400==0))max++;
    return t->day<=max;
}
static void encode_time(u8 raw[8],const struct FsTimestamp* t){
    raw[0]=(u8)t->year;raw[1]=(u8)(t->year>>8);raw[2]=t->month;raw[3]=t->day;
    raw[4]=t->hour;raw[5]=t->minute;raw[6]=t->second;raw[7]=t->centisecond;
}
static int decode_time(const u8 raw[8],struct FsTimestamp* t){
    *t=(struct FsTimestamp){(u16)(raw[0]|((u16)raw[1]<<8)),raw[2],raw[3],raw[4],raw[5],raw[6],raw[7]};
    return valid_time(t);
}
static int timestamp(struct MountedSdfs* m,const char* path,const char* name,const struct FsTimestamp* t){
    u8 raw[8];encode_time(raw,t);return set_attribute(m,path,name,raw,sizeof(raw));
}
/* A new file or folder with its attributes and times, in one step of the engine. */
static int make_new(struct MountedSdfs* m,const char* path,u32 type){
    struct RtcDateTime rtc;struct FsTimestamp t={0};u8 flags[4],time[8];m->names++;
    put32(flags,type==SDFS_DIRECTORY?16U:32U);
    struct SdfsAttr list[4]={{"sdos.attributes",flags,sizeof(flags)},{"ctime",time,sizeof(time)},{"atime",time,sizeof(time)},{"mtime",time,sizeof(time)}};
    if(kernel_api_rtc_get_time&&!kernel_api_rtc_get_time(&rtc))
        t=(struct FsTimestamp){(u16)(2000+rtc.year),rtc.month,rtc.day,rtc.hour,rtc.minute,rtc.second,0};
    int timed=valid_time(&t);encode_time(time,&t);
    return result(sdfs_create_attrs(m->fs,path,type==SDFS_DIRECTORY,list,timed?4U:1U));
}
static int touch(struct MountedSdfs* m,const char* path,u32 type){
    struct RtcDateTime rtc;u32 flags=0;int rc=attributes(m,path,type,&flags);if(rc)return rc;
    if(type==SDFS_FILE)flags|=32U;
    u8 raw[4];put32(raw,flags);rc=set_attribute(m,path,"sdos.attributes",raw,sizeof(raw));if(rc)return rc;
    if(!kernel_api_rtc_get_time||kernel_api_rtc_get_time(&rtc))return STORAGE_OK;
    struct FsTimestamp t={(u16)(2000+rtc.year),rtc.month,rtc.day,rtc.hour,rtc.minute,rtc.second,0};
    if(!valid_time(&t))return STORAGE_OK;
    return timestamp(m,path,"mtime",&t);
}
static int writable_file(struct MountedSdfs* m,const char* path,u32 type){
    u32 flags=0;int rc=attributes(m,path,type,&flags);return rc?rc:(flags&1U)?STORAGE_DENIED:STORAGE_OK;
}
static int write_file(void* p,const char* path,const void* data,usize count,int append){
    if(((struct MountedSdfs*)p)->read_only)return STORAGE_MEDIA_READ_ONLY;
    struct MountedSdfs* m=p;m->stamp++;char local[1024];int rc=canonical(p,path,local,sizeof(local));if(rc)return rc;
    struct SdfsStat st;rc=sdfs_stat(m->fs,local,&st);int created=rc==SDFS_NOT_FOUND;
    if(created){if(!new_name_ok(local))return STORAGE_LIMIT;rc=make_new(m,local,SDFS_FILE);if(rc)return rc;st=(struct SdfsStat){0,0,SDFS_FILE};}
    else if(rc)return result(rc);
    if(st.type!=SDFS_FILE)return STORAGE_INVALID;
    rc=writable_file(m,local,st.type);if(rc)return rc;
    if((sdfs_u64)count>~(sdfs_u64)0-(append?st.size:0))return STORAGE_LIMIT;
    sdfs_size written=0;
    if(append||!st.size)rc=sdfs_append(m->fs,local,data,count,&written);
    else {rc=sdfs_replace(m->fs,local,data,count);written=count;}
    if(rc)return result(rc);
    if(written!=count)return STORAGE_IO;
    return !created&&(count||(!append&&st.size))?touch(m,local,st.type):STORAGE_OK;
}
static int create_file(void* p,const char* path,int directory){
    if(((struct MountedSdfs*)p)->read_only)return STORAGE_MEDIA_READ_ONLY;
    struct MountedSdfs* m=p;m->stamp++;char local[1024];int rc=canonical(p,path,local,sizeof(local));if(rc)return rc;
    if(!new_name_ok(local))return STORAGE_LIMIT;
    return make_new(m,local,directory?SDFS_DIRECTORY:SDFS_FILE);
}
static int remove_file(void* p,const char* path,int directory){
    if(((struct MountedSdfs*)p)->read_only)return STORAGE_MEDIA_READ_ONLY;
    struct MountedSdfs* m=p;m->stamp++;char local[1024];int rc=canonical(p,path,local,sizeof(local));if(rc)return rc;
    struct SdfsStat st;rc=sdfs_stat(m->fs,local,&st);if(rc)return result(rc);
    rc=writable_file(m,local,st.type);if(rc)return rc;
    m->names++;
    return result(directory?sdfs_rmdir(m->fs,local):sdfs_delete(m->fs,local));
}
static int rename_file(void* p,const char* from,const char* to){
    if(((struct MountedSdfs*)p)->read_only)return STORAGE_MEDIA_READ_ONLY;
    struct MountedSdfs* m=p;m->stamp++;char a[1024],b[1024];int rc=canonical(p,from,a,sizeof(a));if(rc)return rc;
    rc=canonical(p,to,b,sizeof(b));if(rc)return rc;
    /* canonical() folds "/A" onto the existing "/a"; for a case-only rename of
       the same object keep the typed final component so the engine renames it. */
    if(equal(a,b)){
        usize end=length(to),start,n=length(b),k=n,same=1;
        while(end&&to[end-1]=='/')end--;
        start=end;while(start&&to[start-1]!='/')start--;
        while(k&&b[k-1]!='/')k--;
        if(n-k!=end-start)same=0;
        for(usize i=0;same&&i<n-k;i++)if(lower(b[k+i])!=lower(to[start+i]))same=0;
        if(same)for(usize i=0;i<n-k;i++)b[k+i]=to[start+i];
    }
    if(!new_name_ok(b))return STORAGE_LIMIT;
    m->names++;
    return result(sdfs_rename(m->fs,a,b));
}
/* Index-based listing over a singly linked directory. The VFS asks for raw
   index 0..i on every list_dir(i) call, so rescanning from the head (and
   resolving each child's hidden attribute by path) made a full listing
   O(n^4). Remember the ordered child ids and visibility of the directory
   being listed; every mutation through this backend bumps m->stamp and
   drops the memo. Each served entry is refetched by id in O(1). */
struct ListCache {
    char path[1024];
    u32 stamp; int hidden,valid,complete;
    sdfs_u64* ids; u32* visible; u32 raw_count,visible_count,capacity;
};
#define LIST_CACHE_MAX 0x100000U
struct FetchEntry {struct FsDirEntry* out;sdfs_u64 id;int found,error;};
static int fetch_entry(void* p,const char* name,sdfs_size n,const struct SdfsStat* st){
    struct FetchEntry* q=p;
    if(n>=sizeof(q->out->name)){q->error=STORAGE_LIMIT;return SDFS_RANGE;}
    *q->out=(struct FsDirEntry){0};
    for(usize i=0;i<n;i++)q->out->name[i]=name[i];
    /* FsDirEntry.size is 32-bit; report >4 GiB files as 4 GiB-1 instead of
       failing the whole directory listing at that entry. */
    q->out->size=st->size>0xffffffffU?0xffffffffU:(u32)st->size;
    q->out->is_directory=st->type==SDFS_DIRECTORY;q->id=st->id;q->found=1;
    return SDFS_END;
}
static int fetch_after(struct MountedSdfs* m,const char* local,sdfs_u64 after,struct FsDirEntry* out,sdfs_u64* id){
    struct FetchEntry q={out,0,0,0};int rc=sdfs_list_after(m->fs,local,after,fetch_entry,&q);
    if(q.error)return q.error;
    if(rc!=SDFS_OK&&rc!=SDFS_END)return rc==SDFS_NOT_FOUND&&after?STORAGE_BUSY:result(rc);
    *id=q.found?q.id:0;return STORAGE_OK;
}
static void list_reset(struct ListCache* c){c->valid=0;c->raw_count=c->visible_count=0;c->complete=0;}
static int list_grow(struct ListCache* c){
    if(c->raw_count<c->capacity)return 1;
    if(c->capacity>=LIST_CACHE_MAX)return 0;
    u32 cap=c->capacity?c->capacity*2:64;
    sdfs_u64* ids=kernel_api_mem_alloc(cap*sizeof(*ids));u32* vis=kernel_api_mem_alloc(cap*sizeof(*vis));
    if(!ids||!vis){if(ids)kernel_api_mem_free(ids);if(vis)kernel_api_mem_free(vis);return 0;}
    for(u32 i=0;i<c->raw_count;i++)ids[i]=c->ids[i];
    for(u32 i=0;i<c->visible_count;i++)vis[i]=c->visible[i];
    if(c->ids)kernel_api_mem_free(c->ids);
    if(c->visible)kernel_api_mem_free(c->visible);
    c->ids=ids;c->visible=vis;c->capacity=cap;return 1;
}
static void list_free(struct MountedSdfs* m){
    struct ListCache* c=m->list;if(!c)return;
    if(c->ids)kernel_api_mem_free(c->ids);
    if(c->visible)kernel_api_mem_free(c->visible);
    kernel_api_mem_free(c);m->list=0;
}
static int attributes_at(struct MountedSdfs* m,sdfs_u64 id,u32 type,u32* value){
    u8 raw[4];sdfs_u64 bytes=0;int rc=sdfs_getattr_at(m->fs,id,"sdos.attributes",raw,sizeof(raw),&bytes);
    if(rc==SDFS_NOT_FOUND){*value=type==SDFS_DIRECTORY?16U:32U;return STORAGE_OK;}
    if(rc==SDFS_BUFFER_SMALL||(!rc&&bytes!=sizeof(raw)))return STORAGE_IO;
    if(rc)return result(rc);
    *value=get32(raw);
    if((*value&~0x37U)||!!(*value&16U)!=(type==SDFS_DIRECTORY))return STORAGE_IO;
    return STORAGE_OK;
}
static int list_file(void* p,const char* path,usize index,struct FsDirEntry* out,int hidden){
    struct MountedSdfs* m=p;char local[1024];int rc=canonical(p,path,local,sizeof(local));if(rc)return rc;
    if(!m->list){
        m->list=kernel_api_mem_alloc(sizeof(*m->list));if(!m->list)return STORAGE_LIMIT;
        *m->list=(struct ListCache){0};
    }
    struct ListCache* c=m->list;hidden=!!hidden;
    for(int attempt=0;attempt<2;attempt++){
        if(!c->valid||c->stamp!=m->stamp||c->hidden!=hidden||!equal(c->path,local)){
            list_reset(c);if(copy(c->path,local,sizeof(c->path)))return STORAGE_LIMIT;
            c->stamp=m->stamp;c->hidden=hidden;c->valid=1;
        }
        while(index>=c->visible_count&&!c->complete){
            sdfs_u64 id=0;
            rc=fetch_after(m,local,c->raw_count?c->ids[c->raw_count-1]:0,out,&id);
            if(rc){list_reset(c);if(rc==STORAGE_BUSY&&!attempt)break;return rc;}
            if(!id){c->complete=1;break;}
            if(!list_grow(c)){list_reset(c);return STORAGE_LIMIT;}
            int shown=1;
            if(!hidden){
                u32 flags=0;rc=attributes_at(m,id,out->is_directory?SDFS_DIRECTORY:SDFS_FILE,&flags);
                if(rc){list_reset(c);return rc;}
                shown=!(flags&6U);
            }
            c->ids[c->raw_count++]=id;
            if(shown){
                c->visible[c->visible_count++]=c->raw_count-1;
                if(c->visible_count-1==index)return STORAGE_OK; /* out already holds it. */
            }
        }
        if(!c->valid)continue; /* Stale resume point: rebuild once from the top. */
        if(index>=c->visible_count)return STORAGE_END;
        u32 pos=c->visible[index];sdfs_u64 id=0;
        rc=fetch_after(m,local,pos?c->ids[pos-1]:0,out,&id);
        if(!rc&&id==c->ids[pos])return STORAGE_OK;
        list_reset(c);
        if(rc&&rc!=STORAGE_BUSY)return rc;
    }
    return STORAGE_BUSY;
}
static int metadata_file(void* p,const char* path,struct FsMetadata* info,u32 fields,int write){
    if(write&&((struct MountedSdfs*)p)->read_only)return STORAGE_MEDIA_READ_ONLY;
    struct MountedSdfs* m=p;if(write)m->stamp++;
    char local[1024];int rc=canonical(p,path,local,sizeof(local));if(rc)return rc;
    struct SdfsStat st;rc=sdfs_stat(m->fs,local,&st);if(rc)return result(rc);
    const char* names[]={"ctime","mtime","atime"};
    struct FsTimestamp* times[]={&info->created,&info->modified,&info->accessed};
    if(write){
        if((fields&FS_META_ATTRIBUTES)&&((info->attributes&~0x37U)||!!(info->attributes&16U)!=(st.type==SDFS_DIRECTORY)))return STORAGE_INVALID;
        for(u32 i=0;i<3;i++)if((fields&(1U<<i))&&!valid_time(times[i]))return STORAGE_INVALID;
        for(u32 i=0;i<3;i++)if(fields&(1U<<i)){rc=timestamp(m,local,names[i],times[i]);if(rc)return rc;}
        if(fields&FS_META_ATTRIBUTES){u8 b[4];put32(b,info->attributes);rc=set_attribute(m,local,"sdos.attributes",b,sizeof(b));}
        return rc;
    }
    /* 32-bit legacy field: clamp >4 GiB files rather than failing metadata. */
    *info=(struct FsMetadata){.valid=FS_META_ATTRIBUTES,.is_directory=st.type==SDFS_DIRECTORY,
        .byte_size=st.size>0xffffffffU?0xffffffffU:(u32)st.size};
    rc=attributes(m,local,st.type,&info->attributes);if(rc)return rc;
    for(u32 i=0;i<3;i++){
        int found=0;u8 b[8];rc=attribute(m,local,names[i],b,sizeof(b),&found);if(rc)return rc;
        if(found){if(!decode_time(b,times[i]))return STORAGE_IO;info->valid|=1U<<i;}
    }
    return STORAGE_OK;
}
static int space_file(void* p,struct StorageSpaceRequest* r){
    struct MountedSdfs* m=p;recover(m);struct SdfsInfo info;int rc=sdfs_info(m->fs,&info);if(rc)return result(rc);
    if(info.free_blocks>info.total_blocks||info.total_blocks>~(sdfs_u64)0/SDFS_BLOCK_SIZE)return STORAGE_IO;
    r->total_bytes=info.total_blocks*SDFS_BLOCK_SIZE;r->free_bytes=info.free_blocks*SDFS_BLOCK_SIZE;
    r->used_bytes=r->total_bytes-r->free_bytes;
    if(info.read_only||m->read_only)r->flags|=STORAGE_READ_ONLY;
    return STORAGE_OK;
}
static const struct FsMountedBackend backend={
    "SDFS",stat_file,canonical,list_file,read_file,write_file,create_file,
    remove_file,rename_file,metadata_file,space_file,close_mount,hold
};
static int fail(void (*print)(const char*),const char* reason,int code){
    if(print){print("SDFS /data: ");print(reason);print("\n");}return code;
}
static int data_identity(const struct SdfsIo* io,u32* features,void* encrypted){
    /* Check the immutable superblock before a writable engine mount can replay
       its journal or reclaim orphans. A wrong-label partition stays untouched. */
    u8* super=kernel_api_mem_alloc(SDFS_BLOCK_SIZE);if(!super)return STORAGE_LIMIT;
    int rc=STORAGE_IO;
    if(!io->read(io->context,0,SDFS_BLOCK_SIZE/512,super)){
        int magic=1;for(u32 i=0;i<8;i++)if(super[i]!=(u8)SDFS_MAGIC[i])magic=0;
        if(magic&&get32(super+4092)==sdfs_crc32(super,4092)){
            if(get32(super+8)!=SDFS_VERSION||get32(super+12)!=SDFS_BLOCK_SIZE||
               (get32(super+16)&~SDFS_KNOWN_FEATURES)||get32(super+20)>SDFS_COMPRESSION_RLE||get32(super+24))rc=STORAGE_UNSUPPORTED;
            else{
                sdfs_u64 n=0;sdfs_size used=0;
                if(!sdfs_varint_get(super+88,4092-88,&n,&used)&&n==9){
                    int label=1;for(u32 i=0;i<9;i++)if(super[88+used+i]!=(u8)"SDOS_DATA"[i])label=0;
                    rc=label?STORAGE_OK:STORAGE_INVALID;
                    if(!rc&&encrypted){
                        struct SdfsInfo identity={0};
                        for(u32 i=0;i<16;i++)identity.uuid[i]=super[72+i];
                        copy(identity.label,"SDOS_DATA",sizeof(identity.label));
                        rc=sdfs_secure_identity?result(sdfs_secure_identity(encrypted,&identity)):STORAGE_UNSUPPORTED;
                    }
                    if(!rc)*features=get32(super+16);
                }else rc=STORAGE_INVALID;
            }
        }
    }
    kernel_api_mem_free(super);return rc;
}
int sdfs_mount_boot(void (*print)(const char*)){
    struct FsMountInfo root;if(!fat32_get_mount_info(0,&root))return STORAGE_IO;
    usize root_index=0;const char* root_inner;
    if(fat32_path_volume("/",&root_index,&root_inner)||root_index)return STORAGE_IO;
    u32 epoch=disk_media_generation(root.disk_id);
    u8 sector[512];struct BootPart parts[BOOT_PARTS];
    int count=boot_table(disk_read_sector,root.disk_id,sector,parts);
    if(count<0)
        return fail(print,"cannot read system disk partition table",STORAGE_IO);
    u32 lba=0,sectors=0,found=0;
    for(int i=0;i<count;i++){
        if(parts[i].type!=BOOT_PART_SDFS)continue;
        found++;lba=parts[i].first;sectors=parts[i].sectors;
    }
    if(!found)return STORAGE_OK;
    if(found!=1||!lba||!sectors||sectors-1U>0xffffffffU-lba)
        return fail(print,"ambiguous or invalid experimental partition",STORAGE_INVALID);
    for(int i=0;i<count;i++){
        if(parts[i].type==BOOT_PART_SDFS)continue;
        sdfs_u64 first=parts[i].first;
        if(first<(sdfs_u64)lba+sectors&&(sdfs_u64)lba<first+parts[i].sectors)
            return fail(print,"data partition overlaps another partition",STORAGE_INVALID);
    }
    for(usize i=0;i<fat32_get_mount_count();i++){
        struct FsMountInfo info;
        if(fat32_get_mount_info(i,&info)&&equal_ci(info.mount_path,"/data")){
            if(fat32_mount_filesystem(i)&&equal(fat32_mount_filesystem(i),"SDFS")){
                u32 flags=0;fat32_mount_details(i,0,&flags);
                return !(flags&STORAGE_NO_MEDIA)&&info.disk_id==root.disk_id&&info.partition_start_lba==lba?STORAGE_OK:STORAGE_IO;
            }
            return fail(print,"both FAT32 and SDFS data partitions are present",STORAGE_INVALID);
        }
    }
    struct DiskMedia media;
    if(!disk_get_media(root.disk_id,&media)||(media.flags&STORAGE_NO_MEDIA)||
       ((media.flags&STORAGE_CAPACITY_KNOWN)&&((sdfs_u64)lba+sectors>media.sectors)))
        return fail(print,"partition exceeds available media",STORAGE_INVALID);
    struct MountedSdfs* m=kernel_api_mem_alloc(sizeof(*m));if(!m)return STORAGE_LIMIT;
    *m=(struct MountedSdfs){.disk=root.disk_id,.lba=lba,.sectors=sectors,.generation=epoch,.print=print};
    struct SdfsIo io={m,sectors,(media.flags&STORAGE_READ_ONLY)?SDFS_IO_READ_ONLY:0,
        io_read,io_write,0,io_alloc,io_free};
    if(disk_flush&&((disk_flush_supported&&disk_flush_supported(root.disk_id))||
       (disk_flush_unavailable&&disk_flush_unavailable(root.disk_id))))io.flush=io_flush;
    int rc=0;
    if(sdfs_secure_prepare){
        struct SdfsIo logical;
        rc=sdfs_secure_prepare(&io,&logical,&m->encrypted,print);
        if(rc){close_mount(m);return fail(print,"encrypted volume unlock failed; no plaintext fallback",STORAGE_IO);}
        io=logical;
    }
    u32 features=0;
    rc=data_identity(&io,&features,m->encrypted);
    if(rc){close_mount(m);return fail(print,rc==STORAGE_UNSUPPORTED?
        "unsupported filesystem version, compression or encryption":"invalid SDOS_DATA identity (label, checksum or media)",rc);}
    if(m->encrypted){
        rc=sdfs_secure_recover?sdfs_secure_recover(m->encrypted,&io,print):SDFS_UNSUPPORTED;
        if(rc){close_mount(m);return fail(print,"encrypted recovery/reset failed; reboot required before retry",result(rc));}
    }
    /* Explicit non-journal builds accept weaker crash safety; do not attach
       an unverified USB barrier and quarantine the disk on their first write. */
    if(!(features&SDFS_FEATURE_JOURNAL)){
        if(m->encrypted&&sdfs_secure_flush&&sdfs_secure_flush(m->encrypted,0)){
            close_mount(m);return fail(print,"cannot configure encrypted data barrier",STORAGE_IO);
        }
        io.flush=0;
    }
    /* Test before replay/reclaim. A definitive initial unsupported response
       permits warning-only compatibility; ambiguous I/O errors never do. */
    if(features&SDFS_FEATURE_JOURNAL){
        if(!io.flush){
            close_mount(m);
            return fail(print,"journaled data requires a real disk flush barrier; this driver has none",STORAGE_UNSUPPORTED);
        }
        if(io_flush(m)){
            close_mount(m);
            return fail(print,"disk cache flush preflight failed (USB/device I/O error); journaled data was not mounted",STORAGE_IO);
        }
    }
    if(sdfs_read_cache_open){
        struct SdfsIo cached;
        rc=sdfs_read_cache_open(&io,cache_live,m,&m->cache,&cached);
        if(rc){close_mount(m);return fail(print,"cannot allocate data read cache",result(rc));}
        io=cached;
    }
    rc=sdfs_mount(&io,&m->fs);
    if(rc){
        const char* reason=m->io_error?m->io_error:rc==SDFS_NEEDS_REPLAY?"journal replay requires a supported disk flush barrier":
            rc==SDFS_UNSUPPORTED?"unsupported filesystem version, compression or encryption":"mount failed (invalid filesystem or I/O error)";
        close_mount(m);return fail(print,reason,result(rc));
    }
    struct SdfsInfo info;rc=sdfs_info(m->fs,&info);
    if(!rc&&m->encrypted&&sdfs_secure_identity)rc=sdfs_secure_identity(m->encrypted,&info);
    if(rc||!equal(info.label,"SDOS_DATA")){
        close_mount(m);return fail(print,"partition label must be SDOS_DATA",rc?result(rc):STORAGE_INVALID);
    }
    if((info.features&SDFS_FEATURE_JOURNAL)&&!io.flush){
        close_mount(m);return fail(print,"journaled data requires a real disk flush barrier; this driver has none",STORAGE_UNSUPPORTED);
    }
    if(info.read_only){close_mount(m);return fail(print,"data volume is read-only",STORAGE_MEDIA_READ_ONLY);}
    /* Legacy FsMountInfo has a 16-byte mount token, not a full UUID field.
       Never mistake this presentation token for recovery/authentication. */
    char uuid[FS_PART_UUID_MAX];static const char hex[]="0123456789abcdef";
    for(u32 i=0;i<sizeof(uuid)-1;i++)uuid[i]=hex[(info.uuid[i/2]>>((i&1)?0:4))&15];
    uuid[sizeof(uuid)-1]=0;
    u32 signature,root_lba;fat32_root_identity(&signature,&root_lba);
    struct FsDataBackendMount description={root.disk_id,lba,sectors,signature,get32(info.uuid),0,
        info.label,uuid,&backend,m};
    if(m->encrypted){
        rc=sdfs_secure_bind?sdfs_secure_bind(m->encrypted,m->fs,"/data",backend_read_only,m):STORAGE_UNSUPPORTED;
        if(rc){close_mount(m);return fail(print,"could not register encryption provider",rc);}
    }
    rc=fat32_register_data_backend(&description);
    if(rc<0){close_mount(m);return fail(print,"could not register data mount",rc);}
    boot_data=m;
    if(print)print("SDFS: experimental SDOS_DATA mounted at /data.\n");
    if(print&&!(features&SDFS_FEATURE_JOURNAL))
        print("SDFS WARNING: no journal or cache flush; power-loss durability is NOT guaranteed.\n");
    return STORAGE_OK;
}
