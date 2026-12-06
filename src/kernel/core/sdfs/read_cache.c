#include "read_cache.h"
#define SLOTS 128U
struct Slot { sdfs_u64 sector; unsigned valid; sdfs_u8 bytes[512]; };
struct SdfsReadCache {
    struct SdfsIo source;
    int (*guard)(void*);
    void* guard_context;
    struct Slot slots[SLOTS];
};
static void copy(void* out,const void* in,sdfs_size n) {
    sdfs_u8* d=out;const sdfs_u8* s=in;while(n--)*d++=*s++;
}
static void clear(struct SdfsReadCache* c) {
    for(unsigned i=0;i<SLOTS;i++)c->slots[i].valid=0;
}
static int ready(struct SdfsReadCache* c,sdfs_u64 sector,sdfs_u32 count) {
    if(sector>c->source.sector_count||count>c->source.sector_count-sector)return SDFS_RANGE;
    if(c->guard&&!c->guard(c->guard_context)){clear(c);return SDFS_IO;}
    return 0;
}
static int read_cached(void* context,sdfs_u64 sector,sdfs_u32 count,void* out) {
    struct SdfsReadCache* c=context;sdfs_u8* bytes=out;
    int rc=ready(c,sector,count);if(rc)return rc;
    if(count&&!out)return SDFS_INVALID;
    while(count) {
        struct Slot* slot=&c->slots[(unsigned)sector&(SLOTS-1)];
        if(slot->valid&&slot->sector==sector) {
            copy(bytes,slot->bytes,512);bytes+=512;sector++;count--;continue;
        }
        /* Keep contiguous misses batched; never turn one USB read into 8. */
        sdfs_u32 take=1;
        while(take<count&&take<SLOTS) {
            slot=&c->slots[(unsigned)(sector+take)&(SLOTS-1)];
            if(slot->valid&&slot->sector==sector+take)break;
            take++;
        }
        rc=c->source.read(c->source.context,sector,take,bytes);
        if(!rc)rc=ready(c,sector,take);
        if(rc){clear(c);return rc;}
        for(sdfs_u32 i=0;i<take;i++) {
            slot=&c->slots[(unsigned)(sector+i)&(SLOTS-1)];
            slot->sector=sector+i;copy(slot->bytes,bytes+(sdfs_size)i*512,512);slot->valid=1;
        }
        bytes+=(sdfs_size)take*512;sector+=take;count-=take;
    }
    return 0;
}
static int write_through(void* context,sdfs_u64 sector,sdfs_u32 count,const void* data) {
    struct SdfsReadCache* c=context;
    int rc=ready(c,sector,count);if(rc)return rc;
    if(!c->source.write||(c->source.flags&SDFS_IO_READ_ONLY))return SDFS_READ_ONLY;
    if(count&&!data)return SDFS_INVALID;
    for(unsigned i=0;i<SLOTS;i++) {
        struct Slot* slot=&c->slots[i];
        if(slot->valid&&slot->sector>=sector&&slot->sector-sector<count)slot->valid=0;
    }
    rc=c->source.write(c->source.context,sector,count,data);
    if(!rc)rc=ready(c,sector,count);
    if(rc)clear(c);
    return rc;
}
static int flush(void* context) {
    struct SdfsReadCache* c=context;int rc=ready(c,0,0);
    if(!rc)rc=c->source.flush(c->source.context);
    if(rc)clear(c);
    return rc;
}
static void* alloc(void* context,sdfs_size n) {
    struct SdfsReadCache* c=context;return c->source.alloc(c->source.context,n);
}
static void release(void* context,void* p) {
    struct SdfsReadCache* c=context;c->source.free(c->source.context,p);
}
int sdfs_read_cache_open(const struct SdfsIo* io,int (*guard)(void*),void* guard_context,
                         struct SdfsReadCache** out,struct SdfsIo* cached) {
    if(!io||!io->read||!io->alloc||!io->free||!out||!cached)return SDFS_INVALID;
    *out=0;struct SdfsReadCache* c=io->alloc(io->context,sizeof(*c));
    if(!c)return SDFS_NO_MEMORY;
    c->source=*io;c->guard=guard;c->guard_context=guard_context;clear(c);
    *cached=(struct SdfsIo){c,io->sector_count,io->flags,read_cached,
        io->write?write_through:0,io->flush?flush:0,alloc,release};
    *out=c;return 0;
}
void sdfs_read_cache_close(struct SdfsReadCache* c) {
    if(!c)return;
    struct SdfsIo io=c->source;volatile sdfs_u8* p=(volatile sdfs_u8*)c;
    for(sdfs_size n=0;n<sizeof(*c);n++)p[n]=0;
    io.free(io.context,c);
}
