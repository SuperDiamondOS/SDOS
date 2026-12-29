/* Only private RAM images. Include implementation for corruption injection. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/kernel/core/sdfs/sdfs.c"

#define CHECK(x) do { int e=(x); if(e) { fprintf(stderr,"line %u: %s = %d\n",__LINE__,#x,e); abort(); } } while(0)
struct Disk {
    unsigned char *live,*stable;
    size_t bytes;
    unsigned events,fail_event,fail_mode,reads,writes,flushes;
    unsigned allocs,alloc_calls,alloc_fail;
};
static int dread(void *ctx,sdfs_u64 sector,sdfs_u32 count,void *out) {
    struct Disk *d=ctx; ++d->reads;
    assert(sector<=d->bytes/512 && count<=d->bytes/512-sector);
    memcpy(out,d->live+(size_t)sector*512,(size_t)count*512); return 0;
}
static int dwrite(void *ctx,sdfs_u64 sector,sdfs_u32 count,const void *in) {
    struct Disk *d=ctx; size_t len=(size_t)count*512; int fail;
    ++d->writes; fail=++d->events==d->fail_event;
    assert(sector<=d->bytes/512 && count<=d->bytes/512-sector);
    if(!fail || d->fail_mode==1)memcpy(d->live+(size_t)sector*512,in,len);
    else if(d->fail_mode==2)memcpy(d->live+(size_t)sector*512,in,len/2);
    return fail?-1:0;
}
static int dflush(void *ctx) {
    struct Disk *d=ctx; int fail=++d->events==d->fail_event; ++d->flushes;
    if(!fail || d->fail_mode==1)memcpy(d->stable,d->live,d->bytes);
    return fail?-1:0;
}
static void *dalloc(void *ctx,sdfs_size bytes) {
    struct Disk *d=ctx; void *p;
    if(++d->alloc_calls==d->alloc_fail)return 0;
    p=malloc(bytes); if(p)++d->allocs; return p;
}
static void dfree(void *ctx,void *p) {
    struct Disk *d=ctx; if(p) { assert(d->allocs); --d->allocs; free(p); }
}
static struct SdfsIo io_for(struct Disk *d,int flush) {
    struct SdfsIo io={0};
    io.context=d; io.sector_count=d->bytes/512; io.read=dread; io.write=dwrite;
    io.flush=flush?dflush:0; io.alloc=dalloc; io.free=dfree; return io;
}
static void init_disk(struct Disk *d,unsigned blocks) {
    memset(d,0,sizeof(*d)); d->bytes=(size_t)blocks*4096;
    d->live=calloc(1,d->bytes); d->stable=calloc(1,d->bytes);
    assert(d->live && d->stable);
}
static void destroy(struct Disk *d) {
    assert(d->allocs==0); free(d->live); free(d->stable);
}
static sdfs_u32 test_compression;
static struct Sdfs *fresh(struct Disk *d,int journal) {
    struct SdfsFormat fmt={0}; struct Sdfs *f=0; struct SdfsIo io=io_for(d,1);
    fmt.features=journal?SDFS_FEATURE_JOURNAL:0; fmt.uuid[0]=42; fmt.label="SDOS_DATA";
    fmt.compression=test_compression;
    CHECK(sdfs_format(&io,&fmt)); CHECK(sdfs_mount(&io,&f)); return f;
}
static void remount(struct Disk *d,struct Sdfs **f) {
    struct SdfsIo io=io_for(d,1); sdfs_unmount(*f); *f=0; CHECK(sdfs_mount(&io,f));
}
static void reset_events(struct Disk *d) { d->events=d->reads=d->writes=d->flushes=0; }
static void check_bytes(struct Sdfs *f,const char *path,sdfs_u64 offset,const void *expect,size_t n) {
    unsigned char *out=malloc(n?n:1); sdfs_size got=0;
    CHECK(sdfs_read(f,path,offset,out,n,&got)); assert(got==n); assert(!memcmp(out,expect,n)); free(out);
}
static sdfs_u64 free_blocks(struct Sdfs *f) { struct SdfsInfo i; CHECK(sdfs_info(f,&i)); return i.free_blocks; }
struct Listing { unsigned count; struct Sdfs *fs; int stop; };
static int listed(void *ctx,const char *name,sdfs_size len,const struct SdfsStat *st) {
    struct Listing *l=ctx; struct SdfsStat x;
    assert(len && strlen(name)==len && st->id); ++l->count;
    if(l->fs)assert(sdfs_stat(l->fs,"/",&x)==SDFS_BUSY);
    return l->stop?SDFS_END:0;
}
static void varints(void) {
    sdfs_u64 values[]={0,1,127,128,16383,16384,0xffffffffULL,0x100000000ULL,MAX64};
    unsigned i; sdfs_u8 buf[12]; sdfs_size used,n; sdfs_u64 v;
    for(i=0;i<sizeof(values)/sizeof(values[0]);i++) {
        n=sdfs_varint_put(buf,values[i]); CHECK(sdfs_varint_get(buf,n,&v,&used));
        assert(v==values[i] && used==n);
        assert(sdfs_varint_get(buf,n-1,&v,&used)==SDFS_CORRUPT);
    }
    memset(buf,0x80,sizeof(buf)); assert(sdfs_varint_get(buf,sizeof(buf),&v,&used)==SDFS_CORRUPT);
    buf[0]=0x80; buf[1]=0; assert(sdfs_varint_get(buf,2,&v,&used)==SDFS_CORRUPT);
    memset(buf,0xff,10); buf[9]=2; assert(sdfs_varint_get(buf,10,&v,&used)==SDFS_CORRUPT);
    assert(sdfs_crc32("123456789",9)==0xcbf43926U);
}
static void functional(int journal) {
    struct Disk d; struct Sdfs *f; struct SdfsInfo info; struct SdfsStat st;
    struct Listing l={0}; sdfs_size got; sdfs_u64 baseline,attrsize;
    unsigned char data[15000],out[15000]; unsigned i;
    char *longname=malloc(6002), *attrname=malloc(5001);
    init_disk(&d,1024); f=fresh(&d,journal); baseline=free_blocks(f);
    CHECK(sdfs_info(f,&info)); assert(info.journal_durable==(unsigned)journal);
    assert(!strcmp(info.label,"SDOS_DATA") && info.uuid[0]==42);
    for(i=0;i<sizeof(data);i++)data[i]=(unsigned char)(i*17+3);
    CHECK(sdfs_mkdir(f,"/a")); CHECK(sdfs_mkdir(f,"/b")); CHECK(sdfs_create(f,"/a/f"));
    CHECK(sdfs_write(f,"/a/f",0,data,sizeof(data),&got)); assert(got==sizeof(data));
    check_bytes(f,"/a/f",0,data,sizeof(data));
    CHECK(sdfs_write(f,"/a/f",4000,"new",3,&got)); memcpy(data+4000,"new",3);
    check_bytes(f,"/a/f",0,data,sizeof(data));
    CHECK(sdfs_append(f,"/a/f","tail",4,&got)); check_bytes(f,"/a/f",sizeof(data),"tail",4);
    assert(sdfs_delete(f,"/a")==SDFS_IS_DIR); assert(sdfs_rmdir(f,"/a")==SDFS_NOT_EMPTY);
    assert(sdfs_mkdir(f,"/a/f/x")==SDFS_NOT_DIR);
    CHECK(sdfs_setattr(f,"/a/f","mtime",data,8));
    memset(attrname,'q',5000); attrname[4]='/'; attrname[9]=':'; attrname[5000]=0;
    CHECK(sdfs_setattr(f,"/a/f",attrname,data,sizeof(data)));
    CHECK(sdfs_getattr(f,"/a/f",attrname,0,0,&attrsize)); assert(attrsize==sizeof(data));
    assert(sdfs_getattr(f,"/a/f",attrname,out,1,&attrsize)==SDFS_BUFFER_SMALL);
    CHECK(sdfs_getattr(f,"/a/f",attrname,out,sizeof(out),&attrsize)); assert(!memcmp(out,data,sizeof(out)));
    CHECK(sdfs_setattr(f,"/a/f",attrname,"\0\1\0\377",4));
    CHECK(sdfs_getattr(f,"/a/f",attrname,out,sizeof(out),&attrsize)); assert(attrsize==4 && out[3]==255);
    CHECK(sdfs_delattr(f,"/a/f",attrname));
    assert(sdfs_getattr(f,"/a/f",attrname,0,0,&attrsize)==SDFS_NOT_FOUND);
    CHECK(sdfs_setattr(f,"/a","owner custom",0,0));
    l.fs=f; CHECK(sdfs_listattrs(f,"/a/f",listed,&l)); assert(l.count==1);
    l.count=0; CHECK(sdfs_list(f,"/",listed,&l)); assert(l.count==2);
    l.stop=1; assert(sdfs_list(f,"/",listed,&l)==SDFS_END); l.stop=0;
    CHECK(sdfs_rename(f,"/a/f","/b/moved")); assert(sdfs_stat(f,"/a/f",&st)==SDFS_NOT_FOUND);
    check_bytes(f,"/b/moved",0,data,sizeof(data));
    CHECK(sdfs_rename(f,"/b/moved","/b/moved"));
    CHECK(sdfs_mkdir(f,"/a/sub")); assert(sdfs_rename(f,"/a","/a/sub/cycle")==SDFS_INVALID);
    CHECK(sdfs_rmdir(f,"/a/sub"));
    CHECK(sdfs_resize(f,"/b/moved",4100)); CHECK(sdfs_resize(f,"/b/moved",12000));
    memset(out,0,sizeof(out)); check_bytes(f,"/b/moved",4100,out,7900);
    CHECK(sdfs_resize(f,"/b/moved",0)); CHECK(sdfs_resize(f,"/b/moved",6ULL<<30));
    CHECK(sdfs_write(f,"/b/moved",(5ULL<<30)+31,"BIG",3,&got));
    CHECK(sdfs_stat(f,"/b/moved",&st)); assert(st.size==(6ULL<<30));
    check_bytes(f,"/b/moved",(5ULL<<30)+31,"BIG",3);
    check_bytes(f,"/b/moved",(4ULL<<30),out,sizeof(out));
    assert(sdfs_write(f,"/b/moved",MAX64-1,"bad",3,&got)==SDFS_RANGE && !got);
    remount(&d,&f); CHECK(sdfs_stat(f,"/b/moved",&st)); assert(st.size==(6ULL<<30));
    CHECK(sdfs_resize(f,"/b/moved",MAX64)); CHECK(sdfs_write(f,"/b/moved",MAX64-3,"END",3,&got));
    check_bytes(f,"/b/moved",MAX64-3,"END",3); remount(&d,&f);
    CHECK(sdfs_delete(f,"/b/moved")); CHECK(sdfs_rmdir(f,"/a")); CHECK(sdfs_rmdir(f,"/b"));
    longname[0]='/'; memset(longname+1,'z',6000); longname[6001]=0;
    CHECK(sdfs_create(f,longname)); CHECK(sdfs_stat(f,longname,&st));
    remount(&d,&f); CHECK(sdfs_delete(f,longname));
    /* No 128/256 preallocated inode table: grow directory allocations. */
    for(i=0;i<270;i++) { char p[32]; snprintf(p,sizeof(p),"/file-%u",i); CHECK(sdfs_create(f,p)); }
    l.count=0; l.fs=f; CHECK(sdfs_list(f,"/",listed,&l)); assert(l.count==270);
    remount(&d,&f);
    for(i=0;i<270;i++) { char p[32]; snprintf(p,sizeof(p),"/file-%u",i); CHECK(sdfs_delete(f,p)); }
    assert(free_blocks(f)==baseline);
    CHECK(sdfs_create(f,"/full"));
    for(;;) { int r=sdfs_append(f,"/full",data,sizeof(data),&got); if(r) { assert(r==SDFS_NO_SPACE); break; } }
    CHECK(sdfs_stat(f,"/full",&st)); assert(st.size>sizeof(data));
    CHECK(sdfs_delete(f,"/full")); assert(free_blocks(f)==baseline);
    remount(&d,&f); assert(free_blocks(f)==baseline);
    sdfs_unmount(f); destroy(&d); free(longname); free(attrname);
    printf("PASS functionality/journal=%d, 270 dynamic files, >4GiB sparse, arbitrary attrs, reclamation\n",journal);
}

static void readonly_features(void) {
    struct Disk d; struct Sdfs *f=0; struct SdfsIo io; struct SdfsFormat opts={0}; struct SdfsInfo info;
    init_disk(&d,128); f=fresh(&d,1); sdfs_unmount(f); io=io_for(&d,0);
    CHECK(sdfs_mount(&io,&f)); CHECK(sdfs_info(f,&info)); assert(info.read_only && !info.journal_durable);
    assert(sdfs_create(f,"/no")==SDFS_READ_ONLY); assert(sdfs_sync(f)==SDFS_UNSUPPORTED); sdfs_unmount(f);
    opts.uuid[0]=1; opts.label="x"; opts.features=SDFS_FEATURE_JOURNAL;
    reset_events(&d); assert(sdfs_format(&io,&opts)==SDFS_UNSUPPORTED && !d.writes);
    io=io_for(&d,1); opts.encryption=1; assert(sdfs_format(&io,&opts)==SDFS_UNSUPPORTED && !d.writes);
    opts.encryption=0; opts.compression=2; assert(sdfs_format(&io,&opts)==SDFS_UNSUPPORTED && !d.writes);
    opts.compression=0; opts.features=2; assert(sdfs_format(&io,&opts)==SDFS_UNSUPPORTED && !d.writes);
    io.flags=SDFS_IO_READ_ONLY; assert(sdfs_format(&io,&opts)==SDFS_READ_ONLY && !d.writes);
    CHECK(sdfs_mount(&io,&f)); assert(sdfs_create(f,"/no")==SDFS_READ_ONLY); sdfs_unmount(f); destroy(&d);
    puts("PASS missing-flush/read-only/unknown-feature fail-closed");
}

enum Mutation { REWRITE, REPLACE_ATTR, RENAME, DELETE, CREATE, TRUNCATE };
static int mutation(struct Sdfs *f,enum Mutation op) {
    sdfs_size done;
    switch(op) {
    case REWRITE:return sdfs_write(f,"/file",7,"NEW",3,&done);
    case REPLACE_ATTR:return sdfs_setattr(f,"/file","test","new value",9);
    case RENAME:return sdfs_rename(f,"/file","/renamed");
    case DELETE:return sdfs_delete(f,"/file");
    case CREATE:return sdfs_create(f,"/created");
    case TRUNCATE:return sdfs_resize(f,"/file",2);
    }
    abort();
}
static void validate_mutation(struct Sdfs *f,enum Mutation op) {
    struct SdfsStat st,other; unsigned char data[16]; sdfs_size got; sdfs_u64 size;
    int a=sdfs_stat(f,"/file",&st),b=sdfs_stat(f,"/renamed",&other);
    if(op==RENAME) { assert((!a && b==SDFS_NOT_FOUND) || (a==SDFS_NOT_FOUND && !b)); }
    else assert(b==SDFS_NOT_FOUND);
    if(op==DELETE && a==SDFS_NOT_FOUND)return;
    if(op==RENAME && a==SDFS_NOT_FOUND)CHECK(sdfs_read(f,"/renamed",0,data,sizeof(data),&got));
    else { assert(!a); CHECK(sdfs_read(f,"/file",0,data,sizeof(data),&got)); }
    if(op==REWRITE)assert(got==16 && (!memcmp(data,"abcdefghijklmno!",16) || !memcmp(data,"abcdefgNEWklmno!",16)));
    else if(op==TRUNCATE)assert((got==2 && !memcmp(data,"ab",2)) || (got==16 && !memcmp(data,"abcdefghijklmno!",16)));
    else assert(got==16 && !memcmp(data,"abcdefghijklmno!",16));
    if(op==REPLACE_ATTR) {
        CHECK(sdfs_getattr(f,"/file","test",data,sizeof(data),&size));
        assert((size==3 && !memcmp(data,"old",3)) || (size==9 && !memcmp(data,"new value",9)));
    }
}
static void fault_sweep(void) {
    struct Disk d; struct Sdfs *f; struct SdfsIo io; unsigned char *base;
    unsigned op,events,fail,mode,total=0; sdfs_size got;
    init_disk(&d,128); f=fresh(&d,1); CHECK(sdfs_create(f,"/file"));
    CHECK(sdfs_write(f,"/file",0,"abcdefghijklmno!",16,&got));
    CHECK(sdfs_setattr(f,"/file","test","old",3)); sdfs_unmount(f);
    base=malloc(d.bytes); assert(base); memcpy(base,d.stable,d.bytes); io=io_for(&d,1);
    for(op=REWRITE;op<=TRUNCATE;op++) {
        memcpy(d.live,base,d.bytes); memcpy(d.stable,base,d.bytes);
        CHECK(sdfs_mount(&io,&f)); reset_events(&d); CHECK(mutation(f,(enum Mutation)op));
        events=d.events; sdfs_unmount(f);
        for(mode=0;mode<3;mode++)for(fail=1;fail<=events;fail++) {
            int r;
            memcpy(d.live,base,d.bytes); memcpy(d.stable,base,d.bytes);
            d.fail_event=0; CHECK(sdfs_mount(&io,&f)); reset_events(&d);
            d.fail_event=fail; d.fail_mode=mode;
            r=mutation(f,(enum Mutation)op); assert(r==SDFS_IO);
            assert(sdfs_create(f,"/after-fault")==SDFS_IO);
            sdfs_unmount(f); d.fail_event=0;
            /* Power cut discards volatile writes; a completed flush survives. */
            memcpy(d.live,d.stable,d.bytes); CHECK(sdfs_mount(&io,&f));
            validate_mutation(f,(enum Mutation)op); CHECK(sdfs_reclaim(f,0));
            sdfs_unmount(f); CHECK(sdfs_mount(&io,&f)); validate_mutation(f,(enum Mutation)op);
            sdfs_unmount(f); ++total;
        }
    }
    free(base); destroy(&d); printf("PASS %u crash cuts (each write/flush, failed/full/torn writes), replay/reclamation\n",total);
}

static void corruptions(void) {
    struct Disk d; struct Sdfs *f; struct SdfsIo io; unsigned char *base; sdfs_size got;
    struct Inode n,other; sdfs_u64 id,otherid; unsigned i; sdfs_u8 *p;
    init_disk(&d,128); f=fresh(&d,1); CHECK(sdfs_create(f,"/a")); CHECK(sdfs_create(f,"/b"));
    CHECK(sdfs_write(f,"/a",0,"one",3,&got)); CHECK(sdfs_write(f,"/b",0,"two",3,&got));
    CHECK(resolve(f,"/a",&id,&n)); CHECK(resolve(f,"/b",&otherid,&other));
    sdfs_unmount(f); base=malloc(d.bytes); assert(base); memcpy(base,d.live,d.bytes); io=io_for(&d,1);
    for(i=0;i<7;i++) {
        memcpy(d.live,base,d.bytes); reset_events(&d);
        switch(i) {
        case 0:d.live[100]^=1; break;
        case 1:p=d.live+4096; p[100]^=1; break; /* torn commit CRC */
        case 2:p=d.live+(size_t)n.head*4096; wr64(p+8,n.head); seal(p); break;
        case 3:p=d.live+(size_t)n.head*4096; wr64(p+8,MAX64); seal(p); break;
        case 4:p=d.live+(size_t)id*4096; memset(p+8,0x80,11); seal(p); break;
        case 5: /* CRC-valid cross-link must not allow reclamation to free /b. */
            CHECK(sdfs_mount(&io,&f)); n.head=other.head; n.tail=other.tail;
            tx_begin(f); CHECK(inode_put(f,id,&n));
            memcpy(d.live+(size_t)id*4096,f->pages[0].bytes,4096); sdfs_unmount(f); break;
        case 6:p=d.live+34*4096; p[32+15]|=128; seal(p); break; /* leaked allocation */
        }
        if(i==1) {
            /* An interrupted header write: both states around it are complete,
               so the journal is reset and the files are intact. */
            CHECK(sdfs_mount(&io,&f)); check_bytes(f,"/a",0,"one",3); check_bytes(f,"/b",0,"two",3);
            sdfs_unmount(f); f=0; continue;
        }
        assert(sdfs_mount(&io,&f)==SDFS_CORRUPT && !f && !d.writes);
    }
    /* A valid pending record cannot replay without a real flush. */
    memcpy(d.live,base,d.bytes); CHECK(sdfs_mount(&io,&f)); tx_begin(f);
    CHECK(edit(f,f->control,&p,0)); seal(p); journal_header(f,1);
    memcpy(d.live+2*4096,f->pages[0].bytes,4096); memcpy(d.live+4096,f->journal,512);
    sdfs_unmount(f); io.flush=0; reset_events(&d);
    assert(sdfs_mount(&io,&f)==SDFS_NEEDS_REPLAY && !d.writes);
    io.flush=dflush; d.live[2*4096+77]^=1;
    assert(sdfs_mount(&io,&f)==SDFS_CORRUPT && !d.writes);
    /* Mount allocation failures never leave allocations behind. */
    memcpy(d.live,base,d.bytes);
    for(i=1;i<=8;i++) {
        int r; d.alloc_calls=0; d.alloc_fail=i;
        r=sdfs_mount(&io,&f); assert(r==SDFS_NO_MEMORY || !r);
        if(!r)sdfs_unmount(f);
        assert(!d.allocs);
    }
    d.alloc_fail=0; free(base); destroy(&d);
    puts("PASS checksums, torn journal, pointers/cycles/cross-links, varints, ownership, allocation failures");
}
/* Long writes put many pages in one transaction. After a power cut the file
   holds a correct prefix that is at least as long as the write reported. */
static void batches(void) {
    enum { OLD=5000, ADD=SDFS_DATA_BYTES*70+123, OVER=SDFS_DATA_BYTES*40 };
    struct Disk d; struct Sdfs *f; struct SdfsIo io; struct SdfsStat st;
    unsigned char *base,*data=malloc(OLD+ADD),*next=malloc(OLD+ADD),*out=malloc(OLD+ADD);
    unsigned i,events,fail,mode,total=0,over; sdfs_size got,back,k; sdfs_u64 empty;
    for(i=0;i<OLD+ADD;i++) { data[i]=(unsigned char)(i*31+(i>>8)*7+(i>>13)); next[i]=(unsigned char)~data[i]; }
    init_disk(&d,256); f=fresh(&d,1); CHECK(sdfs_create(f,"/f"));
    CHECK(sdfs_append(f,"/f",data,OLD,&got)); base=malloc(d.bytes); assert(base); io=io_for(&d,1);
    for(over=0;over<2;over++) {
        if(over)CHECK(sdfs_append(f,"/f",data+OLD,ADD,&got));
        sdfs_unmount(f); memcpy(base,d.stable,d.bytes);
        CHECK(sdfs_mount(&io,&f)); reset_events(&d);
        if(over)CHECK(sdfs_write(f,"/f",100,next+100,OVER,&got)); else CHECK(sdfs_append(f,"/f",data+OLD,ADD,&got));
        events=d.events; if(!over)assert(d.flushes<=4*(70/16+2));
        assert(got==(over?OVER:ADD)); sdfs_unmount(f);
        for(mode=0;mode<3;mode++)for(fail=1;fail<=events;fail++) {
            memcpy(d.live,base,d.bytes); memcpy(d.stable,base,d.bytes); d.fail_event=0;
            CHECK(sdfs_mount(&io,&f)); reset_events(&d); d.fail_event=fail; d.fail_mode=mode;
            assert((over?sdfs_write(f,"/f",100,next+100,OVER,&got):sdfs_append(f,"/f",data+OLD,ADD,&got))==SDFS_IO);
            sdfs_unmount(f); d.fail_event=0; memcpy(d.live,d.stable,d.bytes);
            CHECK(sdfs_mount(&io,&f)); CHECK(sdfs_stat(f,"/f",&st));
            CHECK(sdfs_read(f,"/f",0,out,OLD+ADD,&back)); assert(back==st.size);
            if(!over)assert(st.size>=OLD+got && st.size<=OLD+ADD && !memcmp(out,data,back));
            else {
                assert(st.size==OLD+ADD && !memcmp(out,data,100));
                for(k=0;k<OVER && out[100+k]==next[100+k];k++) {}
                assert(k>=got && !memcmp(out+100+k,data+100+k,OLD+ADD-100-k));
            }
            CHECK(sdfs_append(f,"/f","Z",1,&back)); sdfs_unmount(f); ++total;
        }
        memcpy(d.live,base,d.bytes); memcpy(d.stable,base,d.bytes); CHECK(sdfs_mount(&io,&f));
    }
    /* A full volume keeps what fitted, and says how much that was. */
    CHECK(sdfs_delete(f,"/f")); CHECK(sdfs_create(f,"/g")); empty=free_blocks(f);
    for(back=0;;back+=got) { int r=sdfs_append(f,"/g",data,OLD+ADD,&got); if(r) { assert(r==SDFS_NO_SPACE); break; } }
    CHECK(sdfs_stat(f,"/g",&st)); assert(st.size==back+got);
    assert(free_blocks(f)<EXTENT_PAGES); check_bytes(f,"/g",back,data,got);
    CHECK(sdfs_delete(f,"/g")); remount(&d,&f); assert(free_blocks(f)>empty);
    sdfs_unmount(f); free(base); free(data); free(next); free(out); destroy(&d);
    printf("PASS %u power cuts inside batched writes, full disk keeps the written part\n",total);
}
/* Long writes go past the journal, whole files are replaced in one step, and
   files are read from the middle: compared with a copy in memory. */
static unsigned dice(void) { static unsigned v=12345; v=v*1103515245U+12345U; return v>>8; }
static void directs(void) {
    enum { FILES=6, MOST=700000, OLD=90000, NEW=150000 };
    struct Disk d; struct Sdfs *f; struct SdfsStat st; struct SdfsIo io; sdfs_size got;
    unsigned char *copy_of[FILES],*data=malloc(MOST),*base,*old=malloc(OLD),*next=malloc(NEW); size_t size[FILES]={0};
    unsigned i,k,round,fail,mode,events,total=0; char path[8]="/0"; sdfs_u64 empty; int journal,held,r;
    struct SdfsAttr attrs[4]={{"a",data,8},{"b",data+8,4},{"c",0,0},{"d",data,900}},twice[2]={{"a","1",1},{"a","2",1}};
    assert(data && old && next);
    for(i=0;i<FILES;i++) { copy_of[i]=calloc(1,MOST); assert(copy_of[i]); }
    for(held=0;held<2;held++)for(journal=held;journal<2;journal++) {
        init_disk(&d,1100); f=fresh(&d,journal); empty=free_blocks(f);
        for(i=0;i<MOST;i++)data[i]=(unsigned char)(dice()&((i>>14)%3?255:0));
        for(i=0;i<FILES;i++) {
            path[1]=(char)('0'+i); CHECK(sdfs_create_attrs(f,path,0,attrs,4)); size[i]=0;
            assert(sdfs_create_attrs(f,path,0,attrs,4)==SDFS_EXISTS);
            CHECK(sdfs_getattr(f,path,"d",old,OLD,&empty)); assert(empty==900 && !memcmp(old,data,900));
            CHECK(sdfs_getattr(f,path,"c",old,OLD,&empty)); assert(!empty);
        }
        assert(sdfs_create_attrs(f,"/no",0,twice,2)==SDFS_INVALID);
        for(round=0;round<900;round++) {
            size_t at,len=dice()%3?dice()%9000:dice()%240000; i=dice()%FILES; path[1]=(char)('0'+i);
            if(held && !(dice()%40)) { r=sdfs_hold(f,dice()%3!=0); assert(!r || !journal); }
            switch(dice()%8) {
            case 0:case 1:case 2:
                at=size[i]; if(at+len>MOST)break;
                r=sdfs_append(f,path,data+dice()%100,0,&got); assert(!r && !got);
                r=sdfs_append(f,path,data+round,len>MOST-round?0:len,&got); assert(!r || r==SDFS_NO_SPACE);
                memcpy(copy_of[i]+at,data+round,got); size[i]+=got; break;
            case 3:
                if(!size[i])break;
                at=dice()%size[i]; if(at+len>MOST || round+len>MOST)break;
                r=sdfs_write(f,path,at,data+round,len,&got); assert(!r || r==SDFS_NO_SPACE);
                memcpy(copy_of[i]+at,data+round,got); if(at+got>size[i])size[i]=at+got; break;
            case 4:
                if(round+len>MOST)break;
                r=sdfs_replace(f,path,data+round,len);
                if(r) { assert(r==SDFS_NO_SPACE); CHECK(sdfs_stat(f,path,&st)); memset(copy_of[i],0,MOST);
                    CHECK(sdfs_read(f,path,0,copy_of[i],MOST,&got)); size[i]=got; break; }
                memset(copy_of[i],0,MOST); memcpy(copy_of[i],data+round,len); size[i]=len; break;
            case 5:
                at=dice()%(size[i]+20000); if(at>MOST)at=MOST;
                CHECK(sdfs_resize(f,path,at)); if(at<size[i])memset(copy_of[i]+at,0,size[i]-at);
                size[i]=at; break;
            case 6:
                CHECK(sdfs_delete(f,path)); CHECK(sdfs_create(f,path)); memset(copy_of[i],0,MOST); size[i]=0; break;
            }
            for(k=0;k<6;k++) {
                i=dice()%FILES; path[1]=(char)('0'+i); if(!size[i])continue;
                at=dice()%size[i]; len=dice()%3?dice()%5000:dice()%100000; if(len>size[i]-at)len=size[i]-at;
                check_bytes(f,path,at,copy_of[i]+at,len);
            }
            if(round%50==49) {
                remount(&d,&f);
                for(i=0;i<FILES;i++) { path[1]=(char)('0'+i); CHECK(sdfs_stat(f,path,&st)); assert(st.size==size[i]); check_bytes(f,path,0,copy_of[i],size[i]); }
            }
        }
        sdfs_unmount(f); destroy(&d);
    }
    /* A power cut while a file is replaced leaves the old or the new one. */
    for(i=0;i<OLD;i++)old[i]=(unsigned char)(i*7+(i>>9)+1);
    for(i=0;i<NEW;i++)next[i]=(unsigned char)(i*13+(i>>7)+5);
    init_disk(&d,256); f=fresh(&d,1); empty=free_blocks(f); CHECK(sdfs_create(f,"/f")); CHECK(sdfs_append(f,"/f",old,OLD,&got));
    sdfs_unmount(f); base=malloc(d.bytes); assert(base); memcpy(base,d.stable,d.bytes); io=io_for(&d,1);
    CHECK(sdfs_mount(&io,&f)); reset_events(&d); CHECK(sdfs_replace(f,"/f",next,NEW)); events=d.events;
    check_bytes(f,"/f",0,next,NEW); CHECK(sdfs_delete(f,"/f")); assert(free_blocks(f)==empty); sdfs_unmount(f);
    for(mode=0;mode<3;mode++)for(fail=1;fail<=events;fail++) {
        memcpy(d.live,base,d.bytes); memcpy(d.stable,base,d.bytes); d.fail_event=0;
        CHECK(sdfs_mount(&io,&f)); reset_events(&d); d.fail_event=fail; d.fail_mode=mode;
        assert(sdfs_replace(f,"/f",next,NEW)==SDFS_IO); sdfs_unmount(f); d.fail_event=0;
        memcpy(d.live,d.stable,d.bytes); CHECK(sdfs_mount(&io,&f)); CHECK(sdfs_stat(f,"/f",&st));
        assert(st.size==OLD || st.size==NEW); check_bytes(f,"/f",0,st.size==OLD?old:next,(size_t)st.size);
        CHECK(sdfs_delete(f,"/f")); assert(free_blocks(f)==empty); sdfs_unmount(f); ++total;
    }
    /* 24 MB: few requests, and none of them twice. */
    destroy(&d); init_disk(&d,8192); f=fresh(&d,1); CHECK(sdfs_create(f,"/f")); reset_events(&d);
    for(i=0;i<36;i++)CHECK(sdfs_append(f,"/f",data,MOST,&got));
    printf("25 MB in 36 pieces: %u writes, %u flushes, %u reads; ",d.writes,d.flushes,d.reads); assert(d.writes<1200 && d.reads<800);
    remount(&d,&f); reset_events(&d); for(i=0;i<36;i++)check_bytes(f,"/f",(sdfs_u64)i*MOST,data,MOST);
    printf("read: %u; ",d.reads); assert(d.reads<700); reset_events(&d);
    for(i=0;i<200;i++) { k=dice()%MOST; got=k+3000>MOST?MOST-k:3000; check_bytes(f,"/f",(sdfs_u64)(dice()%36)*MOST+k,data+k,got); CHECK(sdfs_setattr(f,"/f","mtime",data+i,8)); }
    printf("200 random reads: %u; ",d.reads); assert(d.reads<200*70); reset_events(&d);
    CHECK(sdfs_delete(f,"/f")); printf("deleted with %u writes, %u reads\n",d.writes,d.reads); assert(d.writes<200);
    sdfs_unmount(f); destroy(&d); free(base); free(data); free(old); free(next); for(i=0;i<FILES;i++)free(copy_of[i]);
    printf("PASS long writes past the journal, replaced files (%u power cuts), reading from the middle\n",total);
}
/* Held steps: after a power cut the first ones are there, complete, and no later
   one. What was reported as written before sdfs_hold() returned is never lost. */
static void held_step(struct Sdfs *f,unsigned i,const unsigned char *data,int *r) {
    char path[8]={'/','d','/',(char)('a'+i%26),(char)('a'+i/26),0},to[8]="/d/ZZ"; sdfs_size got;
    struct SdfsAttr attrs[4]={{"a",data,8},{"b",data+8,8},{"c",data+16,8},{"d",data+24,4}};
    if(!*r)*r=sdfs_create_attrs(f,path,0,attrs,4);
    if(!*r)*r=sdfs_append(f,path,data+i,i%9==4?60000:500+i*7,&got);
    if(!*r && i%10==9)*r=sdfs_rename(f,path,to);        /* frees the page of the old name */
    if(!*r && i%10==9)*r=sdfs_rename(f,to,path);
    if(!*r && i%17==16)*r=sdfs_hold(f,1);
}
static unsigned held_look(struct Sdfs *f,unsigned n,const unsigned char *data) {
    unsigned i,k,there=0; struct SdfsStat st; char path[8]="/d/"; unsigned char eight[8]; sdfs_u64 size; int gone=0;
    for(i=0;i<n;i++) {
        sdfs_size want=i%9==4?60000:500+i*7;
        path[3]=(char)('a'+i%26); path[4]=(char)('a'+i/26);
        k=sdfs_stat(f,path,&st)!=0;
        if(k && i%10==9 && !gone && !sdfs_stat(f,"/d/ZZ",&st)) { ++there; gone=1; continue; }
        if(k) { gone=1; continue; }
        assert(!gone); ++there; CHECK(sdfs_getattr(f,path,"a",eight,8,&size)); assert(!memcmp(eight,data,8));
        if(st.size!=want) { assert(!st.size); gone=1; }
        else check_bytes(f,path,0,data+i,want);
    }
    return there;
}
static void holding(void) {
    enum { N=36 };
    struct Disk d; struct Sdfs *f; struct SdfsIo io; unsigned char *base,*data=malloc(70000); sdfs_u64 full,empty;
    unsigned i,plain=0,events=0,fail,mode,total=0,most=0; int r=0; sdfs_size got; struct SdfsInfo info;
    for(i=0;i<70000;i++)data[i]=(unsigned char)(i*11+(i>>8)*3+1);
    init_disk(&d,860); f=fresh(&d,1); empty=free_blocks(f); CHECK(sdfs_mkdir(f,"/d")); sdfs_unmount(f);
    base=malloc(d.bytes); assert(base); memcpy(base,d.stable,d.bytes); io=io_for(&d,1);
    for(mode=0;mode<2;mode++) {
        memcpy(d.live,base,d.bytes); memcpy(d.stable,base,d.bytes); CHECK(sdfs_mount(&io,&f)); reset_events(&d);
        if(mode)CHECK(sdfs_hold(f,1));
        for(i=0;i<N;i++) { held_step(f,i,data,&r); CHECK(r); assert(held_look(f,i+1,data)==i+1); }
        CHECK(sdfs_info(f,&info)); full=info.free_blocks; CHECK(sdfs_hold(f,0)); if(mode)events=d.events; else plain=d.events;
        assert(free_blocks(f)==full); CHECK(sdfs_set_read_only(f,1)); CHECK(sdfs_set_read_only(f,0));
        remount(&d,&f); assert(free_blocks(f)==full && held_look(f,N,data)==N); sdfs_unmount(f);
    }
    /* A failed step leaves nothing behind and keeps the ones before it; unmounting writes them. */
    memcpy(d.live,base,d.bytes); memcpy(d.stable,base,d.bytes); CHECK(sdfs_mount(&io,&f)); CHECK(sdfs_hold(f,1));
    for(i=0;i<3;i++) { held_step(f,i,data,&r); CHECK(r); }
    assert(sdfs_rename(f,"/d/aa","/d/ba")==SDFS_EXISTS); assert(sdfs_create(f,"/x/y")==SDFS_NOT_FOUND);
    assert(sdfs_rmdir(f,"/d")==SDFS_NOT_EMPTY); full=free_blocks(f); CHECK(sdfs_create(f,"/big"));
    while(!(r=sdfs_append(f,"/big",data,70000,&got))) {}
    assert(r==SDFS_NO_SPACE); r=0; assert(held_look(f,3,data)==3); CHECK(sdfs_delete(f,"/big")); assert(held_look(f,3,data)==3 && free_blocks(f)==full);
    remount(&d,&f); assert(held_look(f,3,data)==3 && free_blocks(f)==full);
    CHECK(sdfs_hold(f,1)); for(i=0;i<3;i++) { char path[8]="/d/aa"; path[3]=(char)('a'+i); CHECK(sdfs_delete(f,path)); }
    CHECK(sdfs_rmdir(f,"/d")); assert(free_blocks(f)==empty); remount(&d,&f); assert(free_blocks(f)==empty); sdfs_unmount(f);
    for(mode=0;mode<3;mode++)for(fail=1;fail<=events;fail++) {
        memcpy(d.live,base,d.bytes); memcpy(d.stable,base,d.bytes); d.fail_event=0; r=0;
        CHECK(sdfs_mount(&io,&f)); reset_events(&d); d.fail_event=fail; d.fail_mode=mode;
        r=sdfs_hold(f,1); most=0;
        for(i=0;i<N && !r;i++) { held_step(f,i,data,&r); if(!r && i%17==16)most=i+1; }
        if(!r)r=sdfs_hold(f,0);
        assert(r==SDFS_IO); release(f); d.fail_event=0; memcpy(d.live,d.stable,d.bytes);
        CHECK(sdfs_mount(&io,&f)); assert(held_look(f,N,data)>=most);
        CHECK(sdfs_create(f,"/after")); remount(&d,&f); sdfs_unmount(f); ++total;
    }
    assert(events*2<plain); free(base); free(data); destroy(&d);
    printf("PASS held steps: %u writes and flushes for 36 files instead of %u, %u power cuts\n",events,plain,total);
}
int main(void) {
    setvbuf(stdout,0,_IOLBF,0);
    varints(); functional(0); functional(1); readonly_features(); fault_sweep(); batches(); directs(); holding(); corruptions();
    puts("PASS all SDFS private RAM engine tests"); return 0;
}
