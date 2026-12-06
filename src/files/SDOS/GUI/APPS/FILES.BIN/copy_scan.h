#ifndef SDOS_FILES_COPY_SCAN_H
#define SDOS_FILES_COPY_SCAN_H
struct FilesCopyTotals {unsigned long long bytes;u32 files,directories;};
struct FilesScanFrame {struct FilesScanFrame* parent;char path[512];u32 index;};
typedef int (*FilesScanTick)(void*,const char*,const struct FilesCopyTotals*);

/* A read-only, cancellable preflight. Symlinks and changing canonical paths
   fail closed, matching the copy engine. Heap frames keep deep trees off the
   small application stack. No media content is read into a whole-file buffer. */
static enum FilesCopyResult files_scan_one(const struct KernelApi* api,const char* path,
            struct FilesCopyTotals* totals,FilesScanTick tick,void* opaque) {
    if(!api->mem_alloc||!api->mem_free||!api->storage_control||!api->fs_is_dir||!api->fs_get_file_size)return FILES_COPY_UNAVAILABLE;
    struct FilesScanFrame* top=0;u32 depth=0;
    char pending[512];enum FilesCopyResult result=FILES_COPY_OK;
    if(files_resolve(api,path,pending))return FILES_COPY_INVALID;
    int have_pending=1;
    while(have_pending||top) {
        if(api->yield)api->yield();
        if(tick&&tick(opaque,have_pending?pending:top->path,totals)){result=FILES_COPY_CANCELLED;break;}
        if(have_pending) {
            char canonical[512];
            if(files_resolve(api,pending,canonical)||!files_same_path(canonical,pending)){result=FILES_COPY_INVALID;break;}
            if(api->fs_is_dir(pending)) {
                if(depth>=FILES_COPY_DEPTH){result=FILES_COPY_DEPTH_LIMIT;break;}
                struct FilesScanFrame* frame=api->mem_alloc(sizeof(*frame));
                if(!frame){result=FILES_COPY_MEMORY;break;}
                *frame=(struct FilesScanFrame){.parent=top};
                for(usize i=0;pending[i];i++)frame->path[i]=pending[i];
                top=frame;depth++;totals->directories++;
            }else{
                usize size=0;
                if(api->fs_get_file_size(pending,&size)){result=FILES_COPY_READ;break;}
                if(totals->bytes>~0ULL-size||totals->files==0xFFFFFFFFU){result=FILES_COPY_TOO_LARGE;break;}
                totals->bytes+=size;totals->files++;
            }
            have_pending=0;continue;
        }
        struct FsReadDirRequest listing={.size=sizeof(listing),.index=top->index};
        for(usize i=0;top->path[i];i++)listing.path[i]=top->path[i];
        int rc=api->storage_control(STORAGE_FS_READ_DIR,&listing,sizeof(listing));
        if(rc==STORAGE_END){struct FilesScanFrame* old=top;top=old->parent;depth--;api->mem_free(old);continue;}
        if(rc!=STORAGE_OK){result=FILES_COPY_READ;break;}
        if(top->index==0xFFFFFFFFU){result=FILES_COPY_TOO_LARGE;break;}top->index++;
        const char* name=listing.entry.name;
        if((name[0]=='.'&&!name[1])||(name[0]=='.'&&name[1]=='.'&&!name[2]))continue;
        if(files_join(pending,sizeof(pending),top->path,name)){result=FILES_COPY_INVALID;break;}
        have_pending=1;
    }
    while(top){struct FilesScanFrame* old=top;top=old->parent;api->mem_free(old);}
    return result;
}
static enum FilesCopyResult files_scan_clipboard(const struct KernelApi* api,const struct ClipboardData* clip,
            struct FilesCopyTotals* totals,FilesScanTick tick,void* opaque) {
    *totals=(struct FilesCopyTotals){0};
    if((clip->format!=CLIPBOARD_FILE&&clip->format!=CLIPBOARD_FILES)||!clip->length||
       clip->length>=sizeof(clip->data)||clip->data[clip->length])return FILES_COPY_INVALID;
    u32 pos=0;
    while(pos<clip->length) {
        u32 end=pos;while(end<clip->length&&clip->data[end])end++;
        if(end==pos||end-pos>=512U||(clip->format==CLIPBOARD_FILES&&end==clip->length))return FILES_COPY_INVALID;
        enum FilesCopyResult rc=files_scan_one(api,clip->data+pos,totals,tick,opaque);
        if(rc!=FILES_COPY_OK)return rc;
        pos=end+1;
    }
    return FILES_COPY_OK;
}
#endif
