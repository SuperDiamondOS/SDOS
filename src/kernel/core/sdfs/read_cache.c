#include "read_cache.h"
/* Whole pages of 4096 bytes: folders, names, inodes and bitmaps are read again and
   again. Larger requests are file data on its way elsewhere and pass by. */
#define PAGE_SECTORS 8U
#define PAGES 256U
#define PAGES_SMALL 16U
struct Slot { sdfs_u64 page; unsigned valid; sdfs_u8 bytes[PAGE_SECTORS*512U]; };
struct SdfsReadCache {
    struct SdfsIo source;
    int (*guard)(void*);
    void* guard_context;
    unsigned count;
    struct Slot slots[];
};
static void copy(void* out,const void* in,sdfs_size n) {
    sdfs_u8* d=out;const sdfs_u8* s=in;while(n--)*d++=*s++;
}
static void clear(struct SdfsReadCache* c) {
    for(unsigned i=0;i<c->count;i++)c->slots[i].valid=0;
}
static int ready(struct SdfsReadCache* c,sdfs_u64 sector,sdfs_u32 count) {
    if(sector>c->source.sector_count||count>c->source.sector_count-sector)return SDFS_RANGE;
    if(c->guard&&!c->guard(c->guard_context)){clear(c);return SDFS_IO;}
    return 0;
}
static struct Slot* slot_of(struct SdfsReadCache* c,sdfs_u64 page) { return &c->slots[(unsigned)page&(c->count-1)]; }
static int whole_page(sdfs_u64 sector,sdfs_u32 count) { return count==PAGE_SECTORS&&!(sector&(PAGE_SECTORS-1)); }
static int read_cached(void* context,sdfs_u64 sector,sdfs_u32 count,void* out) {
    struct SdfsReadCache* c=context;
    int rc=ready(c,sector,count);if(rc)return rc;
    if(count&&!out)return SDFS_INVALID;
    struct Slot* slot=slot_of(c,sector/PAGE_SECTORS);int whole=whole_page(sector,count);
    if(whole&&slot->valid&&slot->page==sector/PAGE_SECTORS){copy(out,slot->bytes,sizeof(slot->bytes));return 0;}
    if(count)rc=c->source.read(c->source.context,sector,count,out);
    if(!rc)rc=ready(c,sector,count);
    if(rc){clear(c);return rc;}
    if(whole){slot->page=sector/PAGE_SECTORS;copy(slot->bytes,out,sizeof(slot->bytes));slot->valid=1;}
    return 0;
}
static int write_through(void* context,sdfs_u64 sector,sdfs_u32 count,const void* data) {
    struct SdfsReadCache* c=context;
    int rc=ready(c,sector,count);if(rc)return rc;
    if(!c->source.write||(c->source.flags&SDFS_IO_READ_ONLY))return SDFS_READ_ONLY;
    if(count&&!data)return SDFS_INVALID;
    if(!count)return c->source.write(c->source.context,sector,count,data);
    sdfs_u64 first=sector/PAGE_SECTORS,last=(sector+count-1)/PAGE_SECTORS;
    if(last-first>=c->count)clear(c);
    else for(sdfs_u64 page=first;page<=last;page++){struct Slot* slot=slot_of(c,page);if(slot->page==page)slot->valid=0;}
    rc=c->source.write(c->source.context,sector,count,data);
    if(!rc)rc=ready(c,sector,count);
    if(rc)clear(c);
    else if(whole_page(sector,count)){       /* what is on the drive now */
        struct Slot* slot=slot_of(c,first);
        slot->page=first;copy(slot->bytes,data,sizeof(slot->bytes));slot->valid=1;
    }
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
    *out=0;unsigned pages=PAGES;struct SdfsReadCache* c=io->alloc(io->context,sizeof(*c)+PAGES*sizeof(struct Slot));
    if(!c){pages=PAGES_SMALL;c=io->alloc(io->context,sizeof(*c)+PAGES_SMALL*sizeof(struct Slot));}
    if(!c)return SDFS_NO_MEMORY;
    c->count=pages;c->source=*io;c->guard=guard;c->guard_context=guard_context;clear(c);
    *cached=(struct SdfsIo){c,io->sector_count,io->flags,read_cached,
        io->write?write_through:0,io->flush?flush:0,alloc,release};
    *out=c;return 0;
}
void sdfs_read_cache_close(struct SdfsReadCache* c) {
    if(!c)return;
    struct SdfsIo io=c->source;volatile sdfs_u8* p=(volatile sdfs_u8*)c;
    for(sdfs_size n=0,size=sizeof(*c)+c->count*sizeof(struct Slot);n<size;n++)p[n]=0;
    io.free(io.context,c);
}
