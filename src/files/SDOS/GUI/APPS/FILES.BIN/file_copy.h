#ifndef SDOS_FILES_COPY_H
#define SDOS_FILES_COPY_H
#include "clipboard_api.h"
#include "fs_metadata.h"
#include "storage_api.h"

#define FILES_COPY_CHUNK 65536U
#define FILES_COPY_MIN_CHUNK 4096U
#define FILES_COPY_DEPTH (CLIPBOARD_PATH_CAPACITY/2U)
enum FilesCopyResult {
    FILES_COPY_OK, FILES_COPY_INVALID, FILES_COPY_DIRECTORY, FILES_COPY_EXISTS,
    FILES_COPY_SAME, FILES_COPY_READ, FILES_COPY_WRITE, FILES_COPY_MEMORY,
    FILES_COPY_TOO_LARGE, FILES_COPY_UNAVAILABLE, FILES_COPY_CLEANUP,
    FILES_COPY_METADATA, FILES_COPY_CANCELLED, FILES_COPY_DEPTH_LIMIT,
    FILES_COPY_NO_SPACE, FILES_COPY_READ_ONLY
};

/* Absolute lexical canonicalization, matching the kernel's path restrictions.
   Actual mount/link resolution and permissions remain the kernel's job. */
static int files_normalize(const char* path,char* out,usize cap) {
    if(!path||path[0]!='/'||cap<2)return -1;
    usize n=1;out[0]='/';
    while(*path) {
        while(*path=='/')path++;
        const char* part=path;while(*path&&*path!='/')path++;
        usize len=(usize)(path-part);
        if(!len||(len==1&&part[0]=='.'))continue;
        if(len==2&&part[0]=='.'&&part[1]=='.') {
            while(n>1&&out[n-1]!='/')n--;
            if(n>1)n--;
            continue;
        }
        if(part[len-1]==' '||part[len-1]=='.')return -1;
        if(n>1){if(n+1>=cap)return -1;out[n++]='/';}
        for(usize i=0;i<len;i++) {
            if(n+1>=cap||part[i]=='\\'||part[i]==':'||(u8)part[i]<32)return -1;
            out[n++]=part[i];
        }
    }
    out[n]=0;return 0;
}

static int files_join(char* out,usize cap,const char* base,const char* name) {
    usize n=0;
    if(!name||!name[0])return -1;
    for(usize i=0;name[i];i++)if(name[i]=='/'||name[i]=='\\')return -1;
    if((name[0]=='.'&&!name[1])||(name[0]=='.'&&name[1]=='.'&&!name[2]))return -1;
    while(base[n]){if(n+1>=cap)return -1;out[n]=base[n];n++;}
    if(n&&out[n-1]!='/'){if(n+1>=cap)return -1;out[n++]='/';}
    while(*name){if(n+1>=cap)return -1;out[n++]=*name++;}
    out[n]=0;return 0;
}

static int files_same_path(const char* a,const char* b) {
    while(*a&&*b) {
        char x=*a++,y=*b++;
        if(x>='a'&&x<='z')x-=32;
        if(y>='a'&&y<='z')y-=32;
        if(x!=y)return 0;
    }
    return *a==*b;
}

static int files_exists(const struct KernelApi* api,const char* path) {
    char link[CLIPBOARD_PATH_CAPACITY];
    return api->fs_is_file(path)||api->fs_is_dir(path)||
        (api->fs_readlink&&api->fs_readlink(path,link,sizeof(link))==0);
}

static void files_hex(char* out,u32 value) {
    static const char digits[]="0123456789ABCDEF";
    for(int i=7;i>=0;i--){out[i]=digits[value&15U];value>>=4;}
}

static int files_beneath(const char* path,const char* parent) {
    usize n=0;while(parent[n])n++;
    for(usize i=0;i<n;i++) {
        char a=path[i],b=parent[i];if(!a)return 0;
        if(a>='a'&&a<='z')a-=32;if(b>='a'&&b<='z')b-=32;
        if(a!=b)return 0;
    }
    return !path[n]||path[n]=='/'||(n==1&&parent[0]=='/');
}

/* Kernel resolution is mandatory: lexical checks miss mount aliases and
   short names. Leaf links are deliberately never followed during copying. */
static int files_resolve_path(const struct KernelApi* api,const char* path,char* out,int follow_leaf) {
    struct FsCanonicalRequest q={.size=sizeof(q)};
    usize n=0;while(path&&path[n]&&n<sizeof(q.path))n++;
    if(!path||n>=sizeof(q.path)||!api->storage_control||!api->fs_readlink)return -1;
    char link[512];
    if(!follow_leaf&&api->fs_readlink(path,link,sizeof(link))==0)return -1;
    for(usize i=0;i<=n;i++)q.path[i]=path[i];
    if(api->storage_control(STORAGE_FS_CANONICAL,&q,sizeof(q)))return -1;
    return files_normalize(q.resolved,out,CLIPBOARD_PATH_CAPACITY);
}
static int files_resolve(const struct KernelApi* api,const char* path,char* out) {
    return files_resolve_path(api,path,out,0);
}

struct FilesCopyProgress {
    const char* source;
    const char* temporary;
    usize offset,size;
    unsigned long long bytes_done;
    u32 files,directories,metadata_unknown,metadata_failed;
    int partial;
};
/* Return nonzero to cancel. Called between chunks/entries, never inside FS IO. */
typedef int (*FilesCopyTick)(void*,const struct FilesCopyProgress*);
struct FilesCopyFrame {
    struct FilesCopyFrame* parent;
    char source[512],target[512];
    struct FsMetadata metadata;
    usize index;
    int directory;
};
struct FilesCopyState {
    const struct KernelApi* api;
    struct FilesCopyProgress progress;
    struct FilesCopyFrame* top;
    u8* buffer;
    FilesCopyTick tick;
    void* opaque;
    char source[512],directory[512],target[512],temporary[512];
    u32 depth;
};

static int files_copy_tick(struct FilesCopyState* s) {
    if(s->api->yield)s->api->yield();
    return s->tick&&s->tick(s->opaque,&s->progress);
}
static usize files_copy_budget(usize budget,u32 elapsed) {
    if(elapsed>25U&&budget>FILES_COPY_MIN_CHUNK)budget/=2;
    else if(elapsed<8U&&budget<FILES_COPY_CHUNK)budget*=2;
    return budget;
}
static void files_copy_metadata_get(struct FilesCopyState* s,struct FilesCopyFrame* f) {
    struct FsMetadataRequest r={.size=sizeof(r)};
    for(usize i=0;f->source[i];i++)r.path[i]=f->source[i];
    if(!s->api->storage_control||s->api->storage_control(STORAGE_FS_METADATA_GET,&r,sizeof(r))||!r.info.valid) {
        s->progress.metadata_unknown++;return;
    }
    f->metadata=r.info;f->metadata.valid&=FS_META_ALL;
    if(f->metadata.valid!=FS_META_ALL)s->progress.metadata_unknown++;
    /* Preserve readonly/hidden/system/archive, but never manufacture a volume
       label, LFN, or a different object type. */
    f->metadata.attributes=(r.info.attributes&0x27U)|(f->directory?0x10U:0U);
}
static void files_copy_metadata_set(struct FilesCopyState* s,const struct FilesCopyFrame* f,const char* path) {
    if(!f->metadata.valid)return;
    struct FsMetadataRequest r={.size=sizeof(r),.fields=f->metadata.valid,.info=f->metadata};
    for(usize i=0;path[i];i++)r.path[i]=path[i];
    if(!s->api->storage_control||s->api->storage_control(STORAGE_FS_METADATA_SET,&r,sizeof(r)))
        s->progress.metadata_failed++;
}
static enum FilesCopyResult files_copy_push(struct FilesCopyState* s,const char* source,const char* target) {
    if(s->depth>=FILES_COPY_DEPTH)return FILES_COPY_DEPTH_LIMIT;
    struct FilesCopyFrame* f=s->api->mem_alloc(sizeof(*f));
    if(!f)return FILES_COPY_MEMORY;
    *f=(struct FilesCopyFrame){.parent=s->top};
    if(files_resolve(s->api,source,f->source)||!files_same_path(f->source,source)) {
        s->api->mem_free(f);return FILES_COPY_INVALID;
    }
    for(usize i=0;target[i];i++)f->target[i]=target[i];
    f->directory=s->api->fs_is_dir(source);
    if(!f->directory&&!s->api->fs_is_file(source)) {
        s->api->mem_free(f);return FILES_COPY_READ;
    }
    files_copy_metadata_get(s,f);
    if(files_exists(s->api,target)) {s->api->mem_free(f);return FILES_COPY_EXISTS;}
    if(f->directory) {
        int rc=s->api->fs_mkdir(target);
        if(rc){s->api->mem_free(f);return rc==STORAGE_NO_SPACE?FILES_COPY_NO_SPACE:
            rc==STORAGE_MEDIA_READ_ONLY?FILES_COPY_READ_ONLY:FILES_COPY_WRITE;}
    }
    if(f->directory){s->progress.directories++;s->progress.partial=1;}
    s->top=f;s->depth++;return FILES_COPY_OK;
}
static enum FilesCopyResult files_copy_file(struct FilesCopyState* s,struct FilesCopyFrame* f) {
    usize size=0,offset=0;
    usize budget=s->api->uptime_ms?16384U:FILES_COPY_CHUNK;
    if(s->api->fs_get_file_size(f->source,&size))return FILES_COPY_READ;
#if defined(SDOS_X86_64)
    if(size>0xFFFFFFFFULL)return FILES_COPY_TOO_LARGE;
#endif
    s->progress.source=f->source;s->progress.size=size;s->progress.offset=0;
    do {
        char resolved[512];
        if(files_copy_tick(s))return FILES_COPY_CANCELLED;
        if(files_resolve(s->api,f->source,resolved)||!files_same_path(resolved,f->source))return FILES_COPY_READ;
        if(files_resolve(s->api,f->target,resolved)||!files_same_path(resolved,f->target))return FILES_COPY_WRITE;
        usize chunk=size-offset,got=0;
        if(chunk>budget)chunk=budget;
        u32 started=s->api->uptime_ms?s->api->uptime_ms():0;
        if(chunk&&(s->api->fs_read_area(f->source,offset,s->buffer,chunk,&got)||got!=chunk))return FILES_COPY_READ;
        u32 read_ms=s->api->uptime_ms?s->api->uptime_ms()-started:0;
        /* Schedule only after the filesystem has returned, never while a FAT
           cache or a USB DMA bounce buffer belongs to an in-flight call. */
        if(files_copy_tick(s))return FILES_COPY_CANCELLED;
        if(!offset&&files_exists(s->api,f->target))return FILES_COPY_EXISTS;
        /* There is no exclusive-create file API yet. Staging names are private
           to this PID/sequence; final commit always uses no-clobber rename. */
        s->progress.partial=1;
        started=s->api->uptime_ms?s->api->uptime_ms():0;
        int rc=offset?s->api->fs_append_file(f->target,s->buffer,chunk):s->api->fs_write_file(f->target,s->buffer,chunk);
        if(rc)return rc==STORAGE_NO_SPACE?FILES_COPY_NO_SPACE:rc==STORAGE_MEDIA_READ_ONLY?FILES_COPY_READ_ONLY:FILES_COPY_WRITE;
        offset+=chunk;s->progress.offset=offset;s->progress.bytes_done+=chunk;
        if(s->api->uptime_ms) {
            /* UI/scheduler time between read and write is not disk latency.
               Including it drives busy desktops down to tiny I/O requests. */
            u32 write_ms=s->api->uptime_ms()-started;
            u32 io_ms=write_ms>0xffffffffU-read_ms?0xffffffffU:read_ms+write_ms;
            budget=files_copy_budget(budget,io_ms);
        }
    } while(offset<size);
    usize after=0;
    if(s->api->fs_get_file_size(f->source,&after)||after!=size)return FILES_COPY_READ;
    s->progress.files++;return FILES_COPY_OK;
}

static enum FilesCopyResult files_copy_to_ex(const struct KernelApi* api,const char* source,
                  const char* directory,FilesCopyTick tick,void* opaque,struct FilesCopyProgress* report) {
    static u32 sequence;
    if(report)*report=(struct FilesCopyProgress){0};
    if(!api->fs_is_dir||!api->fs_is_file||!api->fs_get_file_size||!api->fs_read_area||
       !api->fs_write_file||!api->fs_append_file||!api->fs_mkdir||
       !api->fs_rename||!api->mem_alloc||!api->mem_free||!api->proc_getpid||!api->storage_control||!api->fs_readlink)
        return FILES_COPY_UNAVAILABLE;
    struct FilesCopyState* s=api->mem_alloc(sizeof(*s));
    if(!s)return FILES_COPY_MEMORY;
    *s=(struct FilesCopyState){.api=api,.tick=tick,.opaque=opaque};
    enum FilesCopyResult result=FILES_COPY_INVALID;
    if(files_resolve(api,source,s->source)||files_resolve_path(api,directory,s->directory,1))goto done;
    if(!s->source[1])goto done;
    if(!api->fs_is_dir(s->directory)){result=FILES_COPY_WRITE;goto done;}
    const char* name=s->source;for(const char* p=name;*p;p++)if(*p=='/')name=p+1;
    if(files_join(s->target,sizeof(s->target),s->directory,name))goto done;
    if(files_same_path(s->source,s->target)||
       (api->fs_is_dir(s->source)&&files_beneath(s->directory,s->source))) {result=FILES_COPY_SAME;goto done;}
    if(files_exists(api,s->target)){result=FILES_COPY_EXISTS;goto done;}
    int found=0;
    for(int attempt=0;attempt<64;attempt++) {
        char scratch[]="SDCP0000000000000000.TMP";
        files_hex(scratch+4,(u32)api->proc_getpid());files_hex(scratch+12,++sequence);
        if(files_join(s->temporary,sizeof(s->temporary),s->directory,scratch))goto done;
        if(!files_exists(api,s->temporary)&&!files_same_path(s->temporary,s->target)){found=1;break;}
    }
    if(!found){result=FILES_COPY_EXISTS;goto done;}
    s->buffer=api->mem_alloc(FILES_COPY_CHUNK);
    if(!s->buffer){result=FILES_COPY_MEMORY;goto done;}
    s->progress.temporary=s->temporary;
    result=files_copy_push(s,s->source,s->temporary);
    while(result==FILES_COPY_OK&&s->top) {
        struct FilesCopyFrame* f=s->top;
        s->progress.source=f->source;
        if(files_copy_tick(s)){result=FILES_COPY_CANCELLED;break;}
        char canonical[512];
        if(files_resolve(api,s->directory,canonical)||!files_same_path(canonical,s->directory)) {result=FILES_COPY_WRITE;break;}
        if(f->directory) {
            if(files_resolve(api,f->source,canonical)||!files_same_path(canonical,f->source)||!api->fs_is_dir(f->source)) {result=FILES_COPY_READ;break;}
            if(files_resolve(api,f->target,canonical)||!files_same_path(canonical,f->target)||!api->fs_is_dir(f->target)) {result=FILES_COPY_WRITE;break;}
            struct FsReadDirRequest listing={.size=sizeof(listing),.index=(u32)f->index};
            for(usize i=0;f->source[i];i++)listing.path[i]=f->source[i];
            int listed=api->storage_control(STORAGE_FS_READ_DIR,&listing,sizeof(listing));
            if(listed==STORAGE_OK) {
                struct FsDirEntry e=listing.entry;f->index++;
                if((e.name[0]=='.'&&!e.name[1])||(e.name[0]=='.'&&e.name[1]=='.'&&!e.name[2]))continue;
                char child[512],dest[512];
                if(files_join(child,sizeof(child),f->source,e.name)||files_join(dest,sizeof(dest),f->target,e.name)) {result=FILES_COPY_INVALID;break;}
                result=files_copy_push(s,child,dest);continue;
            }
            if(listed!=STORAGE_END){result=FILES_COPY_READ;break;}
            if(!api->fs_is_dir(f->source)){result=FILES_COPY_READ;break;}
        } else {result=files_copy_file(s,f);if(result!=FILES_COPY_OK)break;}
        if(!f->parent) {
            int rc=api->fs_rename(s->temporary,s->target);
            if(rc) {result=rc==STORAGE_NO_SPACE?FILES_COPY_NO_SPACE:rc==STORAGE_MEDIA_READ_ONLY?FILES_COPY_READ_ONLY:
                (files_exists(api,s->target)?FILES_COPY_EXISTS:FILES_COPY_WRITE);break;}
            s->progress.partial=0;
            files_copy_metadata_set(s,f,s->target);
        } else files_copy_metadata_set(s,f,f->target);
        s->top=f->parent;s->depth--;api->mem_free(f);
    }
    if(result==FILES_COPY_OK&&(s->progress.metadata_unknown||s->progress.metadata_failed))result=FILES_COPY_METADATA;
done:
    if(report){*report=s->progress;report->source=0;report->temporary=0;}
    /* Never recursively delete a partial staging tree: it could now contain
       another process's file or reside on replaced media. Leave it recoverable. */
    while(s->top){struct FilesCopyFrame* f=s->top;s->top=f->parent;api->mem_free(f);}
    if(s->buffer)api->mem_free(s->buffer);
    api->mem_free(s);return result;
}

static const char* files_copy_message(enum FilesCopyResult result) {
    switch(result) {
    case FILES_COPY_OK:return "Pasted; dates and attributes preserved.";
    case FILES_COPY_DIRECTORY:return "Cannot copy this directory.";
    case FILES_COPY_EXISTS:return "Destination exists. Nothing replaced.";
    case FILES_COPY_SAME:return "Cannot copy into itself or a descendant.";
    case FILES_COPY_READ:return "Cannot read source, or source changed.";
    case FILES_COPY_WRITE:return "Paste failed: permission denied or I/O error.";
    case FILES_COPY_READ_ONLY:return "This media is read only.";
    case FILES_COPY_NO_SPACE:return "Destination is full. Free space or choose another drive.";
    case FILES_COPY_MEMORY:return "Not enough memory to paste.";
    case FILES_COPY_TOO_LARGE:return "File exceeds the FAT32 4 GiB minus 1 byte limit.";
    case FILES_COPY_UNAVAILABLE:return "File copy APIs unavailable.";
    case FILES_COPY_CLEANUP:return "Paste failed; a SDCP*.TMP file could not be removed.";
    case FILES_COPY_METADATA:return "Pasted; some dates/attributes were not preserved.";
    case FILES_COPY_CANCELLED:return "Copy cancelled.";
    case FILES_COPY_DEPTH_LIMIT:return "Folder nesting exceeds the safe traversal depth.";
    default:return "Invalid/too-long path or unsupported symbolic link.";
    }
}
#endif
