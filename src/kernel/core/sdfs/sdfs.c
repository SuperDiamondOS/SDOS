#include "sdfs.h"
#include "sdfs_rle.h"

#define PAGE SDFS_BLOCK_SIZE
#define CRC_OFF 4092U
#define MAX64 (~(sdfs_u64)0)
#define MAX_DATA_INDEX ((MAX64-1)/SDFS_DATA_BYTES)
#define EXTENT_PAGES 4U
#define EXTENT_BYTES (EXTENT_PAGES*SDFS_DATA_BYTES)
#define TRY(x) do { int e_ = (x); if (e_) return e_; } while (0)

struct Inode {
    sdfs_u64 type, parent, prev, next, child, attrs;
    sdfs_u64 name_len, name_head, size, head, tail, orphan;
};
struct TxPage { sdfs_u64 id; sdfs_u8 bytes[PAGE]; };
struct Sdfs {
    struct SdfsIo io;
    struct SdfsInfo info;
    sdfs_u64 bitmap_start, bitmap_count, control, first, hint, sequence;
    sdfs_u64 tx_allocated, tx_freed;
    sdfs_u64 bitmap_cache_index;
    sdfs_u32 bitmap_cache_valid;
    sdfs_u32 count, busy, faulted, policy_read_only;
    struct TxPage pages[SDFS_JOURNAL_IMAGES];
    sdfs_u8 scratch[PAGE], bitmap_scratch[PAGE], journal[512];
    sdfs_u32 data_span;
    sdfs_u8 data[EXTENT_BYTES], work[EXTENT_BYTES], encoded[SDFS_DATA_BYTES];
    /* In-memory only. "changes" moves on every page edit, commit or dropped
       transaction, so a cached chain position is never used across any
       modification. The cursor turns sequential stream reads from O(n) per
       call (walk from the head) into O(1) amortized. */
    sdfs_u64 changes, cursor_changes, cursor_head, cursor_page, cursor_prev, cursor_index;
    sdfs_u32 cursor_valid;
};

static void zero(void *p, sdfs_size n) {
    sdfs_u8 *d = p; while (n--) *d++ = 0;
}
/* Volatile so decrypted names/pages are not left in the heap after free. */
static void wipe_free(struct SdfsIo io, void *p, sdfs_size n) {
    volatile sdfs_u8 *d = p; while (n--) *d++ = 0;
    io.free(io.context, p);
}
static void copy(void *d, const void *s, sdfs_size n) {
    sdfs_u8 *a = d; const sdfs_u8 *b = s; while (n--) *a++ = *b++;
}
static int equal(const void *a, const void *b, sdfs_size n) {
    const sdfs_u8 *x = a, *y = b;
    while (n--) if (*x++ != *y++) return 0;
    return 1;
}
static sdfs_size length(const char *s) {
    sdfs_size n = 0; if (s) while (s[n]) ++n; return n;
}
static sdfs_u32 rd32(const sdfs_u8 *p) {
    return (sdfs_u32)p[0] | (sdfs_u32)p[1]<<8 |
           (sdfs_u32)p[2]<<16 | (sdfs_u32)p[3]<<24;
}
static sdfs_u64 rd64(const sdfs_u8 *p) {
    return rd32(p) | (sdfs_u64)rd32(p+4)<<32;
}
static void wr32(sdfs_u8 *p, sdfs_u32 v) {
    unsigned i; for (i=0;i<4;i++) { p[i]=(sdfs_u8)v; v>>=8; }
}
static void wr64(sdfs_u8 *p, sdfs_u64 v) {
    wr32(p,(sdfs_u32)v); wr32(p+4,(sdfs_u32)(v>>32));
}
/* No compiler 64-bit division runtime is needed on freestanding i686/ARM. */
static sdfs_u64 divsmall(sdfs_u64 v, sdfs_u32 d, sdfs_u32 *rem) {
    sdfs_u64 q=0; sdfs_u32 r=0; int i;
    for (i=63;i>=0;i--) {
        r=(r<<1)|(sdfs_u32)((v>>i)&1U);
        if (r>=d) { r-=d; q|=(sdfs_u64)1<<i; }
    }
    if (rem) *rem=r;
    return q;
}
/* Four bytes per step. The tables are filled at the first use; filling them
   twice writes the same values. */
static sdfs_u32 crc_table[4][256];
static volatile sdfs_u32 crc_ready;
static void crc_init(void) {
    sdfs_u32 i,k,c;
    for(i=0;i<256;i++) {
        c=i; for(k=0;k<8;k++)c=(c>>1)^((c&1U)?0xEDB88320U:0U);
        crc_table[0][i]=c;
    }
    for(i=0;i<256;i++)for(k=1;k<4;k++) {
        c=crc_table[k-1][i]; crc_table[k][i]=(c>>8)^crc_table[0][c&255U];
    }
    crc_ready=1;
}
sdfs_u32 sdfs_crc32(const void *data, sdfs_size n) {
    const sdfs_u8 *p=data; sdfs_u32 c=~0U;
    if(!crc_ready)crc_init();
    for(;n>=4;n-=4,p+=4) {
        c^=rd32(p);
        c=crc_table[3][c&255U]^crc_table[2][(c>>8)&255U]^
          crc_table[1][(c>>16)&255U]^crc_table[0][c>>24];
    }
    while(n--)c=(c>>8)^crc_table[0][(c^*p++)&255U];
    return ~c;
}
sdfs_size sdfs_varint_put(sdfs_u8 *p, sdfs_u64 v) {
    sdfs_size n=0;
    do { p[n]=(sdfs_u8)(v&127U); v>>=7; if(v)p[n]|=128U; ++n; } while(v);
    return n;
}
int sdfs_varint_get(const sdfs_u8 *p, sdfs_size n, sdfs_u64 *v, sdfs_size *used) {
    unsigned i; sdfs_u64 x=0;
    if (!p || !v || !used) return SDFS_INVALID;
    for(i=0;i<10 && i<n;i++) {
        sdfs_u8 b=p[i];
        if(i==9 && (b&254U))return SDFS_CORRUPT;
        x|=(sdfs_u64)(b&127U)<<(i*7);
        if(!(b&128U)) {
            if(i && !(b&127U))return SDFS_CORRUPT;
            *v=x; *used=i+1; return 0;
        }
    }
    return SDFS_CORRUPT;
}
static void seal(sdfs_u8 *p) { wr32(p+CRC_OFF,sdfs_crc32(p,CRC_OFF)); }
static int valid(const sdfs_u8 *p, const char *tag) {
    return equal(p,tag,4) && rd32(p+CRC_OFF)==sdfs_crc32(p,CRC_OFF);
}
static int io_valid(const struct SdfsIo *io) {
    return io && io->read && io->alloc && io->free && io->sector_count>=64 &&
           !(io->flags & ~SDFS_IO_READ_ONLY);
}
static int raw_read(struct Sdfs *f,sdfs_u64 id,void *out) {
    if(id>=f->info.total_blocks)return SDFS_CORRUPT;
    return f->io.read(f->io.context,id<<3,8,out)<0 ? SDFS_IO : 0;
}
static int raw_write(struct Sdfs *f,sdfs_u64 id,const void *in) {
    if(id>=f->info.total_blocks || !f->io.write)return SDFS_IO;
    return f->io.write(f->io.context,id<<3,8,in)<0 ? SDFS_IO : 0;
}
static int barrier(struct Sdfs *f) {
    return f->io.flush && f->io.flush(f->io.context)<0 ? SDFS_IO : 0;
}
static int read_page(struct Sdfs *f,sdfs_u64 id,sdfs_u8 *out) {
    sdfs_u32 i;
    for(i=0;i<f->count;i++) if(f->pages[i].id==id) {
        copy(out,f->pages[i].bytes,PAGE); return 0;
    }
    return raw_read(f,id,out);
}
static int edit(struct Sdfs *f,sdfs_u64 id,sdfs_u8 **out,int fresh) {
    sdfs_u32 i;
    ++f->changes;
    if(id<f->bitmap_start || id>=f->info.total_blocks)return SDFS_CORRUPT;
    if(id<f->bitmap_start+f->bitmap_count)f->bitmap_cache_valid=0;
    for(i=0;i<f->count;i++) if(f->pages[i].id==id) {
        *out=f->pages[i].bytes; return 0;
    }
    if(f->count==SDFS_JOURNAL_IMAGES)return SDFS_RANGE;
    *out=f->pages[f->count].bytes;
    if(fresh)zero(*out,PAGE); else TRY(raw_read(f,id,*out));
    f->pages[f->count++].id=id;
    return 0;
}
static void tx_begin(struct Sdfs *f) {
    if(f->count)++f->changes;
    f->count=0; f->tx_allocated=0; f->tx_freed=0; f->bitmap_cache_valid=0;
}
static void journal_header(struct Sdfs *f,int dirty) {
    sdfs_u32 i; zero(f->journal,512);
    copy(f->journal,dirty ? "SDJCOM1\0" : "SDJCLEAN",8);
    wr64(f->journal+8,f->sequence);
    wr32(f->journal+16,dirty ? f->count : 0);
    if(dirty) for(i=0;i<f->count;i++) {
        wr64(f->journal+24+i*12,f->pages[i].id);
        wr32(f->journal+32+i*12,sdfs_crc32(f->pages[i].bytes,PAGE));
    }
    wr32(f->journal+508,sdfs_crc32(f->journal,508));
}
static int header_write(struct Sdfs *f) {
    return f->io.write(f->io.context,8,1,f->journal)<0 ? SDFS_IO : 0;
}
static int commit_inner(struct Sdfs *f) {
    sdfs_u32 i;
    if(f->info.features&SDFS_FEATURE_JOURNAL) {
        for(i=0;i<f->count;i++)TRY(raw_write(f,2+i,f->pages[i].bytes));
        TRY(barrier(f)); ++f->sequence;
        journal_header(f,1); TRY(header_write(f)); TRY(barrier(f));
    }
    for(i=0;i<f->count;i++)TRY(raw_write(f,f->pages[i].id,f->pages[i].bytes));
    TRY(barrier(f));
    if(f->info.features&SDFS_FEATURE_JOURNAL) {
        journal_header(f,0); TRY(header_write(f)); TRY(barrier(f));
    }
    return 0;
}
static int commit(struct Sdfs *f) {
    int r;
    if(!f->count)return 0;
    r=commit_inner(f);
    if(r)f->faulted=1;
    else f->info.free_blocks=f->info.free_blocks-f->tx_allocated+f->tx_freed;
    tx_begin(f); return r;
}
static int journal_replay(struct Sdfs *f) {
    sdfs_u32 i,j,n;
    if(!(f->info.features&SDFS_FEATURE_JOURNAL))return 0;
    if(f->io.read(f->io.context,8,1,f->journal)<0)return SDFS_IO;
    if(rd32(f->journal+508)!=sdfs_crc32(f->journal,508)) {
        /* A torn header write (power loss mid-sector). Both header writes in
           commit_inner are bracketed by barriers: a torn COMMIT header means no
           home block was written yet, a torn CLEAN header means all home blocks
           were already durable. Either way the home state is consistent, so
           this is a clean journal (the full graph check still runs after).
           Refusing to mount here would strand the volume after one bad cut. */
        if(f->info.read_only)return 0;
        f->sequence=0; journal_header(f,0); TRY(header_write(f));
        return barrier(f);
    }
    f->sequence=rd64(f->journal+8); n=rd32(f->journal+16);
    if(equal(f->journal,"SDJCLEAN",8))return n ? SDFS_CORRUPT : 0;
    if(!equal(f->journal,"SDJCOM1\0",8) || !n || n>SDFS_JOURNAL_IMAGES)
        return SDFS_CORRUPT;
    if(f->info.read_only)return SDFS_NEEDS_REPLAY;
    for(i=0;i<n;i++) {
        sdfs_u64 id=rd64(f->journal+24+i*12);
        if(id<f->bitmap_start || id>=f->info.total_blocks)return SDFS_CORRUPT;
        for(j=0;j<i;j++)if(f->pages[j].id==id)return SDFS_CORRUPT;
        f->pages[i].id=id;
        TRY(raw_read(f,2+i,f->pages[i].bytes));
        if(sdfs_crc32(f->pages[i].bytes,PAGE)!=rd32(f->journal+32+i*12))
            return SDFS_CORRUPT;
    }
    for(i=0;i<n;i++)TRY(raw_write(f,f->pages[i].id,f->pages[i].bytes));
    TRY(barrier(f)); journal_header(f,0); TRY(header_write(f)); TRY(barrier(f));
    return 0;
}
static int pointer(struct Sdfs *f,sdfs_u64 id) {
    return !id || id==f->info.root_id || (id>=f->first && id<f->info.total_blocks);
}
static int map_read(struct Sdfs *f,sdfs_u64 index,sdfs_u8 *out) {
    if(index>=f->bitmap_count)return SDFS_CORRUPT;
    if(out==f->bitmap_scratch && f->bitmap_cache_valid && f->bitmap_cache_index==index)return 0;
    TRY(read_page(f,f->bitmap_start+index,out));
    if(!valid(out,"SDBM") || rd64(out+8)!=index)return SDFS_CORRUPT;
    if(out==f->bitmap_scratch) { f->bitmap_cache_valid=1; f->bitmap_cache_index=index; }
    return 0;
}
static int is_allocated(struct Sdfs *f,sdfs_u64 id) {
    sdfs_u32 bit;
    if(id>=f->info.total_blocks)return SDFS_CORRUPT;
    TRY(map_read(f,id>>14,f->bitmap_scratch)); bit=(sdfs_u32)(id&16383U);
    return (f->bitmap_scratch[32+(bit>>3)]&(1U<<(bit&7))) ? 0 : SDFS_CORRUPT;
}
static int alloc_page(struct Sdfs *f,sdfs_u64 *id) {
    sdfs_u64 n=f->hint, scanned=0, loaded=MAX64; sdfs_u32 bit; sdfs_u8 *p;
    if(f->info.free_blocks+f->tx_freed<=f->tx_allocated)return SDFS_NO_SPACE;
    while(scanned<f->info.total_blocks-f->first) {
        if(n<f->first || n>=f->info.total_blocks)n=f->first;
        if((n>>14)!=loaded) { loaded=n>>14; TRY(map_read(f,loaded,f->bitmap_scratch)); }
        bit=(sdfs_u32)(n&16383U);
        if(!(f->bitmap_scratch[32+(bit>>3)]&(1U<<(bit&7)))) {
            TRY(edit(f,f->bitmap_start+loaded,&p,0));
            p[32+(bit>>3)]|=(sdfs_u8)(1U<<(bit&7)); seal(p);
            *id=n; f->hint=n+1; ++f->tx_allocated; return 0;
        }
        ++n; ++scanned;
    }
    return SDFS_CORRUPT;
}
static int free_page(struct Sdfs *f,sdfs_u64 id) {
    sdfs_u8 *p; sdfs_u32 bit;
    if(id<f->first || id>=f->info.total_blocks)return SDFS_CORRUPT;
    TRY(is_allocated(f,id)); TRY(edit(f,f->bitmap_start+(id>>14),&p,0));
    bit=(sdfs_u32)(id&16383U); p[32+(bit>>3)]&=(sdfs_u8)~(1U<<(bit&7));
    seal(p); ++f->tx_freed; if(id<f->hint)f->hint=id; return 0;
}
static int inode_get(struct Sdfs *f,sdfs_u64 id,struct Inode *n) {
    sdfs_u64 v[12]; sdfs_size pos=8,used; unsigned i;
    if(!id || !pointer(f,id))return SDFS_CORRUPT;
    TRY(is_allocated(f,id)); TRY(read_page(f,id,f->scratch));
    if(!valid(f->scratch,"SDIN"))return SDFS_CORRUPT;
    for(i=0;i<12;i++) {
        TRY(sdfs_varint_get(f->scratch+pos,CRC_OFF-pos,&v[i],&used)); pos+=used;
    }
    n->type=v[0]; n->parent=v[1]; n->prev=v[2]; n->next=v[3];
    n->child=v[4]; n->attrs=v[5]; n->name_len=v[6]; n->name_head=v[7];
    n->size=v[8]; n->head=v[9]; n->tail=v[10]; n->orphan=v[11];
    if(n->type<1 || n->type>3 || !pointer(f,n->parent) || !pointer(f,n->prev) ||
       !pointer(f,n->next) || !pointer(f,n->child) || !pointer(f,n->attrs) ||
       !pointer(f,n->name_head) || !pointer(f,n->head) || !pointer(f,n->tail) ||
       !pointer(f,n->orphan) || (!!n->head != !!n->tail) ||
       (!!n->name_len != !!n->name_head) || (n->child && n->type!=SDFS_DIRECTORY) ||
       (n->type==SDFS_DIRECTORY && (n->size || n->head)) ||
       (n->type==SDFS_ATTRIBUTE && n->attrs))return SDFS_CORRUPT;
    return 0;
}
static int inode_put(struct Sdfs *f,sdfs_u64 id,const struct Inode *n) {
    sdfs_u8 *p; sdfs_size pos=8; unsigned i;
    sdfs_u64 v[12]={n->type,n->parent,n->prev,n->next,n->child,n->attrs,
                   n->name_len,n->name_head,n->size,n->head,n->tail,n->orphan};
    TRY(edit(f,id,&p,1)); zero(p,PAGE); copy(p,"SDIN",4);
    for(i=0;i<12;i++)pos+=sdfs_varint_put(p+pos,v[i]);
    seal(p); return 0;
}
static int data_get(struct Sdfs *f,sdfs_u64 id,sdfs_u64 *next,sdfs_u64 *index) {
    if(id<f->first || id>=f->info.total_blocks)return SDFS_CORRUPT;
    TRY(is_allocated(f,id)); TRY(read_page(f,id,f->scratch));
    *next=rd64(f->scratch+8); *index=rd64(f->scratch+16);
    if((*next && (*next<f->first || *next>=f->info.total_blocks)) || *next==id)
        return SDFS_CORRUPT;
    f->data_span=1;
    if(valid(f->scratch,"SDDA"))copy(f->data,f->scratch+32,SDFS_DATA_BYTES);
    else {
        sdfs_u32 span=rd32(f->scratch+24), packed=rd32(f->scratch+28);
        if(f->info.compression!=SDFS_COMPRESSION_RLE || !valid(f->scratch,"SDR1") ||
           span<2 || span>EXTENT_PAGES || (*index&(EXTENT_PAGES-1)) ||
           !packed || packed>SDFS_DATA_BYTES)return SDFS_CORRUPT;
        TRY(sdfs_rle_decode(f->scratch+32,packed,f->data,span*SDFS_DATA_BYTES));
        f->data_span=span;
    }
    if(*index>MAX_DATA_INDEX || f->data_span-1>MAX_DATA_INDEX-*index)return SDFS_CORRUPT;
    return 0;
}
static int control_get(struct Sdfs *f,sdfs_u64 *head) {
    TRY(read_page(f,f->control,f->scratch));
    if(!valid(f->scratch,"SDCT"))return SDFS_CORRUPT;
    *head=rd64(f->scratch+8);
    return pointer(f,*head) && *head!=f->info.root_id ? 0 : SDFS_CORRUPT;
}
static int control_put(struct Sdfs *f,sdfs_u64 head) {
    sdfs_u8 *p; TRY(edit(f,f->control,&p,1)); zero(p,PAGE);
    copy(p,"SDCT",4); wr64(p+8,head); seal(p); return 0;
}
static int orphan_push(struct Sdfs *f,sdfs_u64 id,struct Inode *n) {
    TRY(control_get(f,&n->orphan)); n->parent=n->prev=n->next=0;
    TRY(inode_put(f,id,n)); return control_put(f,id);
}
static int reclaim_inner(struct Sdfs *f,sdfs_u32 budget) {
    sdfs_u64 id,steps=0,maximum=f->info.total_blocks*3;
    while(!budget || steps<budget) {
        struct Inode n; sdfs_u64 next,index;
        tx_begin(f); TRY(control_get(f,&id)); if(!id)return 0;
        if(++steps>maximum)return SDFS_CORRUPT;
        TRY(inode_get(f,id,&n));
        if(n.parent || n.prev || n.next || n.child)return SDFS_CORRUPT;
        if(n.attrs) {
            struct Inode a; sdfs_u64 aid=n.attrs;
            TRY(inode_get(f,aid,&a)); n.attrs=a.next;
            if(n.attrs) { struct Inode b; TRY(inode_get(f,n.attrs,&b)); b.prev=0; TRY(inode_put(f,n.attrs,&b)); }
            TRY(inode_put(f,id,&n)); TRY(orphan_push(f,aid,&a));
        } else if(n.name_head) {
            sdfs_u64 old=n.name_head; TRY(data_get(f,old,&next,&index));
            n.name_head=next;
            /* Reclamation consumes a prefix; the remaining name is opaque. */
            if(!next)n.name_len=0;
            TRY(inode_put(f,id,&n)); TRY(free_page(f,old));
        } else if(n.head) {
            sdfs_u64 old=n.head; TRY(data_get(f,old,&next,&index));
            n.head=next; if(!next) { n.tail=0; n.size=0; }
            TRY(inode_put(f,id,&n)); TRY(free_page(f,old));
        } else {
            TRY(control_put(f,n.orphan)); TRY(free_page(f,id));
        }
        TRY(commit(f));
    }
    return 0;
}
static int enter(struct Sdfs *f,int write) {
    if(!f)return SDFS_INVALID;
    if(f->busy)return SDFS_BUSY;
    if(f->faulted)return SDFS_IO;
    if(write && f->info.read_only)return SDFS_READ_ONLY;
    f->busy=1; tx_begin(f); return 0;
}
static int leave(struct Sdfs *f,int r) { tx_begin(f); f->busy=0; return r; }

static int stream_read(struct Sdfs *f,sdfs_u64 head,sdfs_u64 size,sdfs_u64 offset,
                       void *out,sdfs_size length,sdfs_size *done,int name) {
    sdfs_u64 id=head,next,index,prev=MAX64,wanted; sdfs_u32 within;
    sdfs_u64 visited=0; sdfs_u8 *dst=out;
    *done=0;
    if(offset>=size || !length)return 0;
    if((sdfs_u64)length>size-offset)length=(sdfs_size)(size-offset);
    wanted=divsmall(offset,SDFS_DATA_BYTES,&within);
    /* Resume a sequential read where the previous call stopped. Valid only
       while no page changed: then the chain behind this head is identical. */
    /* Name streams (path lookups) never touch the cursor, so lookups between
       two reads of the same file do not evict it. */
    if(!name && f->cursor_valid && f->cursor_changes==f->changes && f->cursor_head==head &&
       head && f->cursor_index<=wanted) {
        id=f->cursor_page; prev=f->cursor_prev;
    }
    if(!name)f->cursor_valid=0;
    while(length) {
        sdfs_size amount=SDFS_DATA_BYTES-within;
        if(amount>length)amount=length;
        while(id) {
            TRY(data_get(f,id,&next,&index));
            if(prev!=MAX64 && index<prev)return SDFS_CORRUPT;
            if(index+f->data_span>wanted)break;
            if(++visited>f->info.total_blocks)return SDFS_CORRUPT;
            prev=index+f->data_span; id=next;
        }
        if(id && !name) {
            f->cursor_head=head; f->cursor_page=id; f->cursor_prev=prev;
            f->cursor_index=index; f->cursor_changes=f->changes; f->cursor_valid=1;
        }
        if(id && index<=wanted) {
            sdfs_size at=(sdfs_size)(wanted-index)*SDFS_DATA_BYTES+within;
            amount=f->data_span*SDFS_DATA_BYTES-at;
            if(amount>length)amount=length;
            copy(dst,f->data+at,amount);
        }
        else { if(name)return SDFS_CORRUPT; zero(dst,amount); }
        dst+=amount; length-=amount; *done+=amount;
        within+=(sdfs_u32)amount; wanted+=within/SDFS_DATA_BYTES; within%=SDFS_DATA_BYTES;
    }
    return 0;
}
static int name_match(struct Sdfs *f,const struct Inode *n,const char *s,sdfs_size len,int *match) {
    sdfs_u8 chunk[128]; sdfs_size at=0,got;
    *match=0; if(n->name_len!=(sdfs_u64)len)return 0;
    while(at<len) {
        sdfs_size take=len-at; if(take>sizeof(chunk))take=sizeof(chunk);
        TRY(stream_read(f,n->name_head,n->name_len,at,chunk,take,&got,1));
        if(got!=take)return SDFS_CORRUPT;
        if(!equal(chunk,s+at,take))return 0;
        at+=take;
    }
    *match=1; return 0;
}
static int find(struct Sdfs *f,sdfs_u64 parent,const struct Inode *p,
                const char *name,sdfs_size len,int attrs,sdfs_u64 *id,struct Inode *n) {
    sdfs_u64 current=attrs?p->attrs:p->child,prev=0,seen=0;
    while(current) {
        int match;
        if(++seen>f->info.total_blocks)return SDFS_CORRUPT;
        TRY(inode_get(f,current,n));
        if(n->parent!=parent || n->prev!=prev ||
           (attrs ? n->type!=SDFS_ATTRIBUTE : n->type==SDFS_ATTRIBUTE))return SDFS_CORRUPT;
        TRY(name_match(f,n,name,len,&match));
        if(match) { *id=current; return 0; }
        prev=current; current=n->next;
    }
    return SDFS_NOT_FOUND;
}
static int resolve_span(struct Sdfs *f,const char *path,sdfs_size len,sdfs_u64 *id,struct Inode *n) {
    sdfs_size at=0;
    if(!path || !len || path[0]!='/')return SDFS_INVALID;
    *id=f->info.root_id; TRY(inode_get(f,*id,n));
    while(at<len) {
        sdfs_size begin;
        while(at<len && path[at]=='/')++at;
        if(at==len)break;
        begin=at; while(at<len && path[at]!='/')++at;
        if(n->type!=SDFS_DIRECTORY)return SDFS_NOT_DIR;
        if(at-begin==1 && path[begin]=='.')continue;
        if(at-begin==2 && path[begin]=='.' && path[begin+1]=='.') {
            if(n->parent) { *id=n->parent; TRY(inode_get(f,*id,n)); }
        } else {
            struct Inode child; sdfs_u64 childid;
            TRY(find(f,*id,n,path+begin,at-begin,0,&childid,&child));
            *id=childid; copy(n,&child,sizeof(*n));
        }
    }
    return 0;
}
static int resolve(struct Sdfs *f,const char *path,sdfs_u64 *id,struct Inode *n) {
    return resolve_span(f,path,length(path),id,n);
}
static int parent_path(struct Sdfs *f,const char *path,sdfs_u64 *id,struct Inode *n,
                       const char **name,sdfs_size *len) {
    sdfs_size end=length(path),start;
    if(!end || path[0]!='/')return SDFS_INVALID;
    while(end>1 && path[end-1]=='/')--end;
    start=end; while(start && path[start-1]!='/')--start;
    *name=path+start; *len=end-start;
    if(!*len || (*len==1 && **name=='.') ||
       (*len==2 && (*name)[0]=='.' && (*name)[1]=='.'))return SDFS_INVALID;
    TRY(resolve_span(f,path,start?start:1,id,n));
    return n->type==SDFS_DIRECTORY ? 0 : SDFS_NOT_DIR;
}

/* A rewrite replaces one aligned four-page logical window. At most four old
   and four new data pages plus their bitmaps fit the 32-image transaction. */
struct Window {
    sdfs_u64 base, previous, next, old[EXTENT_PAGES];
    sdfs_u32 count;
};
/* start: optional linked page known to end at or before base (the last page
   the caller stored for the preceding window), so overwrites do not rewalk. */
static int window_load(struct Sdfs *f,const struct Inode *n,sdfs_u64 base,struct Window *w,
                       sdfs_u64 start) {
    sdfs_u64 id=n->head,next,index,end=0,seen=0;
    zero(w,sizeof(*w)); w->base=base; zero(f->work,EXTENT_BYTES);
    if(n->tail) {
        TRY(data_get(f,n->tail,&next,&index));
        if(next)return SDFS_CORRUPT;
        if(index+f->data_span<=base) { w->previous=n->tail; return 0; }
    }
    if(start) {
        TRY(data_get(f,start,&next,&index));
        if(index+f->data_span<=base) { w->previous=start; end=index+f->data_span; id=next; }
    }
    while(id) {
        if(++seen>f->info.total_blocks)return SDFS_CORRUPT;
        TRY(data_get(f,id,&next,&index));
        if(index<end)return SDFS_CORRUPT;
        end=index+f->data_span;
        if(index>=base+EXTENT_PAGES) { w->next=id; break; }
        if(index<base) {
            if(end>base)return SDFS_CORRUPT;
            w->previous=id;
        } else {
            if(end>base+EXTENT_PAGES || w->count==EXTENT_PAGES)return SDFS_CORRUPT;
            w->old[w->count++]=id;
            copy(f->work+(sdfs_size)(index-base)*SDFS_DATA_BYTES,
                 f->data,f->data_span*SDFS_DATA_BYTES);
        }
        id=next;
    }
    return 0;
}
static int window_store(struct Sdfs *f,sdfs_u64 nid,struct Inode *n,const struct Window *w,
                        sdfs_u64 *last) {
    sdfs_u64 ids[EXTENT_PAGES],head;
    sdfs_u32 slots[EXTENT_PAGES],count=0,span=0,i,j;
    sdfs_size packed=0; sdfs_u8 *p;
    for(i=0;i<EXTENT_PAGES;i++) {
        for(j=0;j<SDFS_DATA_BYTES;j++)if(f->work[i*SDFS_DATA_BYTES+j])break;
        if(j<SDFS_DATA_BYTES) { slots[count++]=i; span=i+1; }
    }
    if(count>1)packed=sdfs_rle_encode(f->work,span*SDFS_DATA_BYTES,f->encoded,SDFS_DATA_BYTES);
    if(packed)count=1;
    for(i=0;i<w->count;i++)TRY(free_page(f,w->old[i]));
    for(i=0;i<count;i++)TRY(alloc_page(f,&ids[i]));
    for(i=0;i<count;i++) {
        TRY(edit(f,ids[i],&p,1)); zero(p,PAGE);
        copy(p,packed?"SDR1":"SDDA",4);
        wr64(p+8,i+1<count?ids[i+1]:w->next);
        wr64(p+16,w->base+(packed?0:slots[i]));
        if(packed) {
            wr32(p+24,span); wr32(p+28,(sdfs_u32)packed);
            copy(p+32,f->encoded,packed);
        } else copy(p+32,f->work+slots[i]*SDFS_DATA_BYTES,SDFS_DATA_BYTES);
        seal(p);
    }
    head=count?ids[0]:w->next;
    if(w->previous) { TRY(edit(f,w->previous,&p,0)); wr64(p+8,head); seal(p); }
    else n->head=head;
    if(!w->next)n->tail=count?ids[count-1]:w->previous;
    if(last)*last=count?ids[count-1]:w->previous;
    return inode_put(f,nid,n);
}
/* File writes collect several pages in one journal transaction. A step may
   add "need" more images. The batch also ends when space gets short, so a full
   volume keeps everything written before the page that did not fit. Without a
   journal every step is written on its own. */
static int batch_full(struct Sdfs *f,sdfs_u32 need) {
    return f->count && (!(f->info.features&SDFS_FEATURE_JOURNAL) ||
        f->count+need>SDFS_JOURNAL_IMAGES ||
        f->info.free_blocks+f->tx_freed<f->tx_allocated+EXTENT_PAGES);
}
/* Most images one window or one page can add, bitmaps and inode included. */
#define WINDOW_IMAGES (4U*EXTENT_PAGES+2U)
#define PAGE_IMAGES 6U
static int write_compressed(struct Sdfs *f,sdfs_u64 nid,struct Inode *n,sdfs_u64 offset,
                            const void *data,sdfs_size length,sdfs_size *done) {
    const sdfs_u8 *src=data; sdfs_u64 hint=0; sdfs_size staged=0;
    *done=0;
    if((sdfs_u64)length>MAX64-offset)return SDFS_RANGE;
    tx_begin(f);
    while(length) {
        struct Window w; sdfs_u32 within;
        sdfs_u64 logical=divsmall(offset,SDFS_DATA_BYTES,&within);
        sdfs_size at=(sdfs_size)(logical&(EXTENT_PAGES-1))*SDFS_DATA_BYTES+within;
        sdfs_size take=EXTENT_BYTES-at;
        if(take>length)take=length;
        if(batch_full(f,WINDOW_IMAGES)) { TRY(commit(f)); *done+=staged; staged=0; }
        TRY(window_load(f,n,logical&~(sdfs_u64)(EXTENT_PAGES-1),&w,hint));
        copy(f->work+at,src,take);
        if(offset+take>n->size)n->size=offset+take;
        TRY(window_store(f,nid,n,&w,&hint));
        offset+=take; src+=take; length-=take; staged+=take;
    }
    TRY(commit(f)); *done+=staged;
    return 0;
}
/* Each public write commits small bounded chunks. No whole-file allocation. */
static int write_inode(struct Sdfs *f,sdfs_u64 nid,struct Inode *n,sdfs_u64 offset,
                       const void *data,sdfs_size length,sdfs_size *done) {
    const sdfs_u8 *src=data; sdfs_u64 logical,hint=0; sdfs_u32 within; sdfs_size staged=0;
    if(f->info.compression==SDFS_COMPRESSION_RLE)
        return write_compressed(f,nid,n,offset,data,length,done);
    *done=0;
    if((sdfs_u64)length>MAX64-offset)return SDFS_RANGE;
    logical=divsmall(offset,SDFS_DATA_BYTES,&within);
    tx_begin(f);
    while(length) {
        sdfs_u64 id=n->head,previous=0,next=0,index=0,seen=0,previndex=MAX64;
        sdfs_u8 *p; sdfs_size take=SDFS_DATA_BYTES-within; int located=0;
        if(take>length)take=length;
        if(batch_full(f,PAGE_IMAGES)) {
            TRY(inode_put(f,nid,n)); TRY(commit(f)); *done+=staged; staged=0;
        }
        if(n->tail) {
            TRY(data_get(f,n->tail,&next,&index));
            if(next)return SDFS_CORRUPT;
            if(index<=logical) { located=1; id=n->tail; if(index<logical) { previous=id; id=0; } }
        }
        /* An overwrite continues after the page this call wrote last (it holds
           logical-1 and stays linked), instead of rewalking from the head:
           rewriting an existing n-page file is O(n), not O(n^2). */
        if(!located && hint) {
            TRY(data_get(f,hint,&next,&index));
            if(index<logical) { previous=hint; previndex=index; id=next; }
        }
        while(id) {
            if(++seen>f->info.total_blocks)return SDFS_CORRUPT;
            TRY(data_get(f,id,&next,&index));
            if(previndex!=MAX64 && index<=previndex)return SDFS_CORRUPT;
            if(index>=logical)break;
            previndex=index; previous=id; id=next;
        }
        if(!id || index!=logical) {
            sdfs_u64 fresh;
            TRY(alloc_page(f,&fresh)); TRY(edit(f,fresh,&p,1));
            copy(p,"SDDA",4); wr64(p+8,id); wr64(p+16,logical); seal(p);
            if(previous) {
                TRY(edit(f,previous,&p,0)); wr64(p+8,fresh); seal(p);
            } else n->head=fresh;
            if(!id)n->tail=fresh;
            id=fresh;
        }
        TRY(edit(f,id,&p,0)); copy(p+32+within,src,take); seal(p);
        if(offset+take>n->size)n->size=offset+take;
        hint=id;
        offset+=take; src+=take; length-=take; staged+=take; within=0; ++logical;
    }
    if(staged) { TRY(inode_put(f,nid,n)); TRY(commit(f)); *done+=staged; }
    return 0;
}
static int draft(struct Sdfs *f,sdfs_u64 type,const char *name,sdfs_size len,
                 sdfs_u64 *id,struct Inode *n) {
    sdfs_size done;
    tx_begin(f); zero(n,sizeof(*n)); n->type=SDFS_FILE;
    TRY(alloc_page(f,id)); TRY(orphan_push(f,*id,n)); TRY(commit(f));
    /* Build the name as the staging object's content, then swap to its name. */
    TRY(write_inode(f,*id,n,0,name,len,&done));
    tx_begin(f); n->name_len=n->size; n->name_head=n->head;
    n->size=n->head=n->tail=0; n->type=type;
    TRY(inode_put(f,*id,n)); return commit(f);
}
static int attach(struct Sdfs *f,sdfs_u64 parent,struct Inode *p,sdfs_u64 id,
                  struct Inode *n,int attrs) {
    sdfs_u64 head;
    TRY(control_get(f,&head)); if(head!=id)return SDFS_CORRUPT;
    TRY(control_put(f,n->orphan)); n->orphan=0; n->parent=parent; n->prev=0;
    n->next=attrs?p->attrs:p->child;
    if(n->next) {
        struct Inode old; TRY(inode_get(f,n->next,&old)); old.prev=id;
        TRY(inode_put(f,n->next,&old));
    }
    if(attrs)p->attrs=id; else p->child=id;
    TRY(inode_put(f,parent,p)); return inode_put(f,id,n);
}
static int detach(struct Sdfs *f,sdfs_u64 id,struct Inode *n,int attrs) {
    struct Inode p;
    TRY(inode_get(f,n->parent,&p));
    if(n->prev) {
        struct Inode before; TRY(inode_get(f,n->prev,&before));
        if(before.next!=id || before.parent!=n->parent)return SDFS_CORRUPT;
        before.next=n->next; TRY(inode_put(f,n->prev,&before));
    } else {
        if((attrs?p.attrs:p.child)!=id)return SDFS_CORRUPT;
        if(attrs)p.attrs=n->next; else p.child=n->next;
        TRY(inode_put(f,n->parent,&p));
    }
    if(n->next) {
        struct Inode after; TRY(inode_get(f,n->next,&after));
        if(after.prev!=id || after.parent!=n->parent)return SDFS_CORRUPT;
        after.prev=n->prev; TRY(inode_put(f,n->next,&after));
    }
    return 0;
}
static int create_inner(struct Sdfs *f,const char *path,int dir) {
    struct Inode p,n,found; sdfs_u64 parent,id,other; const char *name; sdfs_size len; int r;
    TRY(reclaim_inner(f,0)); TRY(parent_path(f,path,&parent,&p,&name,&len));
    r=find(f,parent,&p,name,len,0,&other,&found);
    if(!r)return SDFS_EXISTS;
    if(r!=SDFS_NOT_FOUND)return r;
    TRY(draft(f,dir?SDFS_DIRECTORY:SDFS_FILE,name,len,&id,&n));
    tx_begin(f); TRY(attach(f,parent,&p,id,&n,0)); return commit(f);
}
static int delete_inner(struct Sdfs *f,const char *path,int dir) {
    struct Inode n; sdfs_u64 id;
    TRY(reclaim_inner(f,0)); TRY(resolve(f,path,&id,&n));
    if(id==f->info.root_id)return SDFS_INVALID;
    if(dir && n.type!=SDFS_DIRECTORY)return SDFS_NOT_DIR;
    if(!dir && n.type==SDFS_DIRECTORY)return SDFS_IS_DIR;
    if(n.child)return SDFS_NOT_EMPTY;
    tx_begin(f); TRY(detach(f,id,&n,0)); TRY(orphan_push(f,id,&n));
    TRY(commit(f)); return reclaim_inner(f,0);
}

int sdfs_create(struct Sdfs *f,const char *p) { int r; TRY(enter(f,1)); r=create_inner(f,p,0); return leave(f,r); }
int sdfs_mkdir(struct Sdfs *f,const char *p) { int r; TRY(enter(f,1)); r=create_inner(f,p,1); return leave(f,r); }
int sdfs_delete(struct Sdfs *f,const char *p) { int r; TRY(enter(f,1)); r=delete_inner(f,p,0); return leave(f,r); }
int sdfs_rmdir(struct Sdfs *f,const char *p) { int r; TRY(enter(f,1)); r=delete_inner(f,p,1); return leave(f,r); }
int sdfs_reclaim(struct Sdfs *f,sdfs_u32 budget) { int r; TRY(enter(f,1)); r=reclaim_inner(f,budget); return leave(f,r); }
int sdfs_info(struct Sdfs *f,struct SdfsInfo *out) {
    if(!out)return SDFS_INVALID;
    TRY(enter(f,0)); copy(out,&f->info,sizeof(*out)); return leave(f,0);
}
int sdfs_stat(struct Sdfs *f,const char *path,struct SdfsStat *out) {
    struct Inode n; sdfs_u64 id; int r;
    if(!out)return SDFS_INVALID;
    TRY(enter(f,0));
    r=resolve(f,path,&id,&n);
    if(!r) { out->id=id; out->size=n.size; out->type=(sdfs_u32)n.type; }
    return leave(f,r);
}
int sdfs_read(struct Sdfs *f,const char *path,sdfs_u64 offset,void *out,
              sdfs_size length,sdfs_size *done) {
    struct Inode n; sdfs_u64 id; int r;
    if(!done || (length && !out))return SDFS_INVALID;
    *done=0;
    TRY(enter(f,0)); r=resolve(f,path,&id,&n);
    if(!r)r=n.type==SDFS_DIRECTORY?SDFS_IS_DIR:stream_read(f,n.head,n.size,offset,out,length,done,0);
    return leave(f,r);
}
static int write_path(struct Sdfs *f,const char *path,sdfs_u64 offset,const void *data,
                      sdfs_size length,sdfs_size *done,int append) {
    struct Inode n; sdfs_u64 id; int r;
    if(!done || (length && !data))return SDFS_INVALID;
    *done=0;
    TRY(enter(f,1)); r=reclaim_inner(f,0);
    if(!r)r=resolve(f,path,&id,&n);
    if(!r && n.type==SDFS_DIRECTORY)r=SDFS_IS_DIR;
    if(!r)r=write_inode(f,id,&n,append?n.size:offset,data,length,done);
    return leave(f,r);
}
int sdfs_write(struct Sdfs *f,const char *p,sdfs_u64 offset,const void *data,sdfs_size len,sdfs_size *done) {
    return write_path(f,p,offset,data,len,done,0);
}
int sdfs_append(struct Sdfs *f,const char *p,const void *data,sdfs_size len,sdfs_size *done) {
    return write_path(f,p,0,data,len,done,1);
}

static int list_inner(struct Sdfs *f,const char *path,sdfs_list_fn fn,void *ctx,int attrs,
                      sdfs_u64 after) {
    struct Inode p,n; sdfs_u64 pid,id,prev=0,seen=0;
    TRY(resolve(f,path,&pid,&p));
    if(!attrs && p.type!=SDFS_DIRECTORY)return SDFS_NOT_DIR;
    id=attrs?p.attrs:p.child;
    if(after) {
        /* Resume after an entry returned earlier. A stale cursor (entry gone
           or moved) is reported as NOT_FOUND; callers restart from the top. */
        int r;
        if(!pointer(f,after))return SDFS_NOT_FOUND;
        r=inode_get(f,after,&n);
        if(r)return r==SDFS_CORRUPT ? SDFS_NOT_FOUND : r;
        if(n.parent!=pid || n.orphan || (attrs?n.type!=SDFS_ATTRIBUTE:n.type==SDFS_ATTRIBUTE))
            return SDFS_NOT_FOUND;
        prev=after; id=n.next;
    }
    while(id) {
        struct SdfsStat st; char *name; sdfs_size got; int r;
        if(++seen>f->info.total_blocks)return SDFS_CORRUPT;
        TRY(inode_get(f,id,&n));
        if(n.parent!=pid || n.prev!=prev || !n.name_len ||
           (attrs?n.type!=SDFS_ATTRIBUTE:n.type==SDFS_ATTRIBUTE))return SDFS_CORRUPT;
        if(n.name_len>=(sdfs_u64)(sdfs_size)-1)return SDFS_RANGE;
        name=f->io.alloc(f->io.context,(sdfs_size)n.name_len+1);
        if(!name)return SDFS_NO_MEMORY;
        r=stream_read(f,n.name_head,n.name_len,0,name,(sdfs_size)n.name_len,&got,1);
        if(!r && got!=(sdfs_size)n.name_len)r=SDFS_CORRUPT;
        if(!r) {
            name[got]=0; st.id=id; st.size=n.size; st.type=(sdfs_u32)n.type;
            r=fn(ctx,name,got,&st);
        }
        wipe_free(f->io,name,(sdfs_size)n.name_len+1);
        if(r)return r;
        prev=id; id=n.next;
    }
    return 0;
}
int sdfs_list(struct Sdfs *f,const char *path,sdfs_list_fn fn,void *ctx) {
    int r; if(!fn)return SDFS_INVALID;
    TRY(enter(f,0)); r=list_inner(f,path,fn,ctx,0,0); return leave(f,r);
}
int sdfs_list_after(struct Sdfs *f,const char *path,sdfs_u64 after,sdfs_list_fn fn,void *ctx) {
    int r; if(!fn)return SDFS_INVALID;
    TRY(enter(f,0)); r=list_inner(f,path,fn,ctx,0,after); return leave(f,r);
}
int sdfs_listattrs(struct Sdfs *f,const char *path,sdfs_list_fn fn,void *ctx) {
    int r; if(!fn)return SDFS_INVALID;
    TRY(enter(f,0)); r=list_inner(f,path,fn,ctx,1,0); return leave(f,r);
}
static int attr_find(struct Sdfs *f,const char *path,const char *name,
                     sdfs_u64 *pid,struct Inode *p,sdfs_u64 *id,struct Inode *n) {
    if(!name || !*name)return SDFS_INVALID;
    TRY(resolve(f,path,pid,p));
    return find(f,*pid,p,name,length(name),1,id,n);
}
static int getattr_inner(struct Sdfs *f,const char *path,sdfs_u64 owner,const char *name,
                         void *out,sdfs_size capacity,sdfs_u64 *size) {
    struct Inode p,n; sdfs_u64 pid,id; sdfs_size got; int r;
    if(path)r=attr_find(f,path,name,&pid,&p,&id,&n);
    else if(!name || !*name)r=SDFS_INVALID;
    else if(!pointer(f,owner))r=SDFS_NOT_FOUND;
    else {
        /* Owner from a listing of this mount; reject stale/non-owner ids. */
        r=inode_get(f,owner,&p);
        if(r==SDFS_CORRUPT || (!r && (p.type==SDFS_ATTRIBUTE || p.orphan ||
           (!p.parent && owner!=f->info.root_id))))r=SDFS_NOT_FOUND;
        if(!r)r=find(f,owner,&p,name,length(name),1,&id,&n);
    }
    if(!r) {
        *size=n.size;
        if(out) {
            if((sdfs_u64)capacity<n.size)r=SDFS_BUFFER_SMALL;
            else r=stream_read(f,n.head,n.size,0,out,(sdfs_size)n.size,&got,0);
        }
    }
    return r;
}
int sdfs_getattr(struct Sdfs *f,const char *path,const char *name,void *out,
                 sdfs_size capacity,sdfs_u64 *size) {
    int r;
    if(!size || (!out && capacity) || !path)return SDFS_INVALID;
    *size=0; TRY(enter(f,0)); r=getattr_inner(f,path,0,name,out,capacity,size);
    return leave(f,r);
}
int sdfs_getattr_at(struct Sdfs *f,sdfs_u64 owner,const char *name,void *out,
                    sdfs_size capacity,sdfs_u64 *size) {
    int r;
    if(!size || (!out && capacity))return SDFS_INVALID;
    *size=0; TRY(enter(f,0)); r=getattr_inner(f,0,owner,name,out,capacity,size);
    return leave(f,r);
}
static int setattr_inner(struct Sdfs *f,const char *path,const char *name,
                         const void *value,sdfs_size len) {
    struct Inode p,n,old; sdfs_u64 pid,id,oldid=0; sdfs_size done; int r;
    if(!name || !*name || (len && !value))return SDFS_INVALID;
    TRY(reclaim_inner(f,0));
    /* Resolve the owner first: a missing path must fail, not attach the
       attribute to the deepest existing ancestor left behind by resolve. */
    TRY(resolve(f,path,&pid,&p));
    r=find(f,pid,&p,name,length(name),1,&oldid,&old);
    if(r!=0 && r!=SDFS_NOT_FOUND)return r;
    if(r)oldid=0;
    TRY(draft(f,SDFS_ATTRIBUTE,name,length(name),&id,&n));
    TRY(write_inode(f,id,&n,0,value,len,&done));
    tx_begin(f); TRY(attach(f,pid,&p,id,&n,1));
    if(oldid) {
        TRY(inode_get(f,oldid,&old)); TRY(detach(f,oldid,&old,1));
        TRY(orphan_push(f,oldid,&old));
    }
    TRY(commit(f)); return reclaim_inner(f,0);
}
int sdfs_setattr(struct Sdfs *f,const char *path,const char *name,const void *v,sdfs_size len) {
    int r; TRY(enter(f,1)); r=setattr_inner(f,path,name,v,len); return leave(f,r);
}
static int delattr_inner(struct Sdfs *f,const char *path,const char *name) {
    struct Inode p,n; sdfs_u64 pid,id;
    TRY(reclaim_inner(f,0)); TRY(attr_find(f,path,name,&pid,&p,&id,&n));
    tx_begin(f); TRY(detach(f,id,&n,1)); TRY(orphan_push(f,id,&n));
    TRY(commit(f)); return reclaim_inner(f,0);
}
int sdfs_delattr(struct Sdfs *f,const char *path,const char *name) {
    int r; TRY(enter(f,1)); r=delattr_inner(f,path,name); return leave(f,r);
}
static int rename_inner(struct Sdfs *f,const char *from,const char *to) {
    struct Inode n,p,other,tmp; sdfs_u64 id,parent,oid,tid,ancestor,seen=0;
    const char *name; sdfs_size len; int r;
    TRY(reclaim_inner(f,0)); TRY(resolve(f,from,&id,&n));
    if(id==f->info.root_id)return SDFS_INVALID;
    TRY(parent_path(f,to,&parent,&p,&name,&len));
    r=find(f,parent,&p,name,len,0,&oid,&other);
    if(!r)return oid==id?0:SDFS_EXISTS;
    if(r!=SDFS_NOT_FOUND)return r;
    ancestor=parent;
    while(ancestor) {
        if(ancestor==id)return SDFS_INVALID;
        if(++seen>f->info.total_blocks)return SDFS_CORRUPT;
        TRY(inode_get(f,ancestor,&other)); ancestor=other.parent;
    }
    TRY(draft(f,SDFS_FILE,name,len,&tid,&tmp));
    tx_begin(f); TRY(detach(f,id,&n,0));
    TRY(inode_get(f,parent,&p));
    n.parent=parent; n.prev=0; n.next=p.child;
    if(n.next) {
        TRY(inode_get(f,n.next,&other)); other.prev=id;
        TRY(inode_put(f,n.next,&other));
    }
    p.child=id;
    { sdfs_u64 v=n.name_head; n.name_head=tmp.name_head; tmp.name_head=v;
      v=n.name_len; n.name_len=tmp.name_len; tmp.name_len=v; }
    TRY(inode_put(f,tid,&tmp)); TRY(inode_put(f,parent,&p)); TRY(inode_put(f,id,&n));
    TRY(commit(f)); return reclaim_inner(f,0);
}
int sdfs_rename(struct Sdfs *f,const char *from,const char *to) {
    int r; TRY(enter(f,1)); r=rename_inner(f,from,to); return leave(f,r);
}
static int resize_compressed(struct Sdfs *f,sdfs_u64 nid,struct Inode *n,sdfs_u64 size) {
    struct Window w; struct Inode tmp; sdfs_u64 tid,cut,detached,oldtail=n->tail,oldsize=n->size;
    sdfs_u32 within; sdfs_size at;
    cut=divsmall(size,SDFS_DATA_BYTES,&within);
    at=(sdfs_size)(cut&(EXTENT_PAGES-1))*SDFS_DATA_BYTES+within;
    tx_begin(f); TRY(window_load(f,n,cut&~(sdfs_u64)(EXTENT_PAGES-1),&w,0));
    zero(f->work+at,EXTENT_BYTES-at);
    detached=w.next; w.next=0; n->size=size;
    TRY(window_store(f,nid,n,&w,0));
    if(detached) {
        zero(&tmp,sizeof(tmp)); tmp.type=SDFS_FILE; tmp.head=detached;
        tmp.tail=oldtail; tmp.size=oldsize;
        TRY(alloc_page(f,&tid)); TRY(orphan_push(f,tid,&tmp));
    }
    TRY(commit(f)); return reclaim_inner(f,0);
}
static int resize_inner(struct Sdfs *f,const char *path,sdfs_u64 size) {
    struct Inode n,tmp; sdfs_u64 nid,id,prev=0,next,index,cut,tid=0,seen=0;
    sdfs_u32 within; sdfs_u8 *p;
    TRY(reclaim_inner(f,0)); TRY(resolve(f,path,&nid,&n));
    if(n.type==SDFS_DIRECTORY)return SDFS_IS_DIR;
    if(size==n.size)return 0;
    if(size>n.size) { tx_begin(f); n.size=size; TRY(inode_put(f,nid,&n)); return commit(f); }
    if(f->info.compression==SDFS_COMPRESSION_RLE)return resize_compressed(f,nid,&n,size);
    cut=divsmall(size,SDFS_DATA_BYTES,&within);
    id=n.head;
    while(id) {
        if(++seen>f->info.total_blocks)return SDFS_CORRUPT;
        TRY(data_get(f,id,&next,&index));
        if(index>cut || (index==cut && !within))break;
        prev=id; id=next;
    }
    tx_begin(f);
    if(id) {
        zero(&tmp,sizeof(tmp)); tmp.type=SDFS_FILE; tmp.head=id;
        tmp.tail=n.tail; tmp.size=n.size;
        TRY(alloc_page(f,&tid)); TRY(orphan_push(f,tid,&tmp));
        if(prev) { TRY(edit(f,prev,&p,0)); wr64(p+8,0); seal(p); }
        else n.head=0;
        n.tail=prev;
    }
    if(prev && within) {
        TRY(data_get(f,prev,&next,&index));
        if(index==cut) { TRY(edit(f,prev,&p,0)); zero(p+32+within,SDFS_DATA_BYTES-within); seal(p); }
    }
    n.size=size; TRY(inode_put(f,nid,&n)); TRY(commit(f));
    return reclaim_inner(f,0);
}
int sdfs_resize(struct Sdfs *f,const char *path,sdfs_u64 size) {
    int r; TRY(enter(f,1)); r=resize_inner(f,path,size); return leave(f,r);
}
int sdfs_sync(struct Sdfs *f) {
    int r; TRY(enter(f,0)); r=f->io.flush?barrier(f):SDFS_UNSUPPORTED;
    if(r==SDFS_IO)f->faulted=1;
    return leave(f,r);
}
int sdfs_set_read_only(struct Sdfs *f,int enabled) {
    if(!f)return SDFS_INVALID;
    if(f->busy)return SDFS_BUSY;
    if(!enabled&&f->faulted)return SDFS_IO;
    f->info.read_only=f->policy_read_only||!!enabled;
    return SDFS_OK;
}
void sdfs_unmount(struct Sdfs *f) {
    if(f && !f->busy)wipe_free(f->io,f,sizeof(*f));
}

static int super_read(struct Sdfs *f) {
    sdfs_u8 *p=f->scratch; sdfs_u64 label; sdfs_size used; unsigned i,nonzero=0;
    TRY(raw_read(f,0,p));
    if(!equal(p,SDFS_MAGIC,8))return SDFS_INVALID;
    if(rd32(p+CRC_OFF)!=sdfs_crc32(p,CRC_OFF))return SDFS_CORRUPT;
    if(rd32(p+8)!=SDFS_VERSION || rd32(p+12)!=PAGE ||
       (rd32(p+16)&~SDFS_KNOWN_FEATURES) || rd32(p+20)>SDFS_COMPRESSION_RLE || rd32(p+24))return SDFS_UNSUPPORTED;
    if(rd32(p+28))return SDFS_CORRUPT;
    f->info.features=rd32(p+16); f->info.total_blocks=rd64(p+32);
    f->info.compression=rd32(p+20); f->info.encryption=SDFS_ENCRYPTION_NONE;
    f->bitmap_start=rd64(p+40); f->bitmap_count=rd64(p+48);
    f->info.root_id=rd64(p+56); f->control=rd64(p+64);
    if(f->info.total_blocks!=(f->io.sector_count>>3) ||
       f->bitmap_start!=((f->info.features&SDFS_FEATURE_JOURNAL)?34U:1U) ||
       f->bitmap_count!=((f->info.total_blocks+16383U)>>14) ||
       f->info.root_id!=f->bitmap_start+f->bitmap_count ||
       f->control!=f->info.root_id+1 || f->control>=f->info.total_blocks-1)return SDFS_CORRUPT;
    copy(f->info.uuid,p+72,16);
    for(i=0;i<16;i++)nonzero|=f->info.uuid[i];
    if(!nonzero)return SDFS_CORRUPT;
    TRY(sdfs_varint_get(p+88,CRC_OFF-88,&label,&used));
    if(label>255)return SDFS_CORRUPT;
    for(i=0;i<label;i++)if(!p[88+used+i])return SDFS_CORRUPT;
    copy(f->info.label,p+88+used,(sdfs_size)label); f->info.label[label]=0;
    f->first=f->control+1; f->hint=f->first;
    f->info.flush_available=!!f->io.flush;
    f->info.read_only=!!(f->io.flags&SDFS_IO_READ_ONLY) || !f->io.write ||
        ((f->info.features&SDFS_FEATURE_JOURNAL) && !f->io.flush);
    f->policy_read_only=f->info.read_only;
    f->info.journal_durable=!!(f->info.features&SDFS_FEATURE_JOURNAL) && !!f->io.flush;
    return 0;
}
static int bitmap_scan(struct Sdfs *f) {
    sdfs_u64 i,b,id; sdfs_u8 *p=f->bitmap_scratch;
    f->info.free_blocks=0;
    for(i=0;i<f->bitmap_count;i++) {
        TRY(map_read(f,i,p));
        for(b=0;b<SDFS_BITMAP_BITS;b++) {
            int allocated=!!(p[32+(sdfs_size)(b>>3)]&(1U<<(b&7)));
            id=(i<<14)+b;
            if(id<f->first || id>=f->info.total_blocks) { if(!allocated)return SDFS_CORRUPT; }
            else if(!allocated)++f->info.free_blocks;
        }
    }
    return 0;
}

/* A full ownership walk at mount rejects cycles, cross-linked blocks and
   allocated-but-unreachable blocks before any reclamation can write. */
struct CheckNode { sdfs_u64 id,parent,prev; unsigned attr,orphan; struct CheckNode *next; };
static int check_push(struct Sdfs *f,struct CheckNode **stack,sdfs_u64 id,
                      sdfs_u64 parent,sdfs_u64 prev,unsigned attr,unsigned orphan) {
    struct CheckNode *n;
    if(!id)return 0;
    n=f->io.alloc(f->io.context,sizeof(*n)); if(!n)return SDFS_NO_MEMORY;
    n->id=id; n->parent=parent; n->prev=prev; n->attr=attr; n->orphan=orphan;
    n->next=*stack; *stack=n; return 0;
}
static int mark(struct Sdfs *f,sdfs_u8 *bits,sdfs_u64 id) {
    sdfs_size pos; sdfs_u8 flag;
    if(!pointer(f,id) || !id)return SDFS_CORRUPT;
    pos=(sdfs_size)(id>>3); flag=(sdfs_u8)(1U<<(id&7));
    if(bits[pos]&flag)return SDFS_CORRUPT;
    TRY(is_allocated(f,id)); bits[pos]|=flag; return 0;
}
static int check_chain(struct Sdfs *f,sdfs_u8 *bits,sdfs_u64 head,sdfs_u64 tail,
                       sdfs_u64 size,int name,int orphan) {
    sdfs_u64 id=head,next,index,last=0,previous=MAX64,expected=0,maxindex;
    sdfs_u32 rem;
    maxindex=divsmall(size?size-1:0,SDFS_DATA_BYTES,&rem);
    while(id) {
        TRY(mark(f,bits,id)); TRY(data_get(f,id,&next,&index));
        if((previous!=MAX64 && index<previous) ||
           (!orphan && (!size || index>maxindex || f->data_span-1>maxindex-index)))return SDFS_CORRUPT;
        if(name && !orphan && index!=expected)return SDFS_CORRUPT;
        expected=index+f->data_span;
        if(name && !orphan) {
            sdfs_u32 take=f->data_span*SDFS_DATA_BYTES,i;
            if(maxindex<expected)take=(sdfs_u32)(maxindex-index)*SDFS_DATA_BYTES+rem+1;
            for(i=0;i<take;i++)if(!f->data[i])return SDFS_CORRUPT;
        }
        previous=index+f->data_span; last=id; id=next;
    }
    if(!name && last!=tail)return SDFS_CORRUPT;
    if(name && !orphan && size && expected!=maxindex+1)return SDFS_CORRUPT;
    return 0;
}
static int check_walk(struct Sdfs *f,sdfs_u8 *bits,struct CheckNode **stack) {
    while(*stack) {
        struct CheckNode *item=*stack,task; struct Inode n;
        copy(&task,item,sizeof(task));
        *stack=item->next; f->io.free(f->io.context,item);
        TRY(mark(f,bits,task.id)); TRY(inode_get(f,task.id,&n));
        if(n.parent!=task.parent || n.prev!=task.prev)return SDFS_CORRUPT;
        if(task.orphan) {
            if(n.next || n.child)return SDFS_CORRUPT;
            TRY(check_push(f,stack,n.orphan,0,0,0,1));
        } else {
            if(n.orphan || (task.attr?n.type!=SDFS_ATTRIBUTE:n.type==SDFS_ATTRIBUTE))return SDFS_CORRUPT;
            if(task.id==f->info.root_id) {
                if(n.type!=SDFS_DIRECTORY || n.name_len || n.next)return SDFS_CORRUPT;
            } else if(!n.name_len)return SDFS_CORRUPT;
            TRY(check_push(f,stack,n.next,n.parent,task.id,task.attr,0));
        }
        TRY(check_chain(f,bits,n.name_head,0,n.name_len,1,task.orphan));
        TRY(check_chain(f,bits,n.head,n.tail,n.size,0,task.orphan));
        TRY(check_push(f,stack,n.child,task.id,0,0,0));
        TRY(check_push(f,stack,n.attrs,task.id,0,1,0));
    }
    return 0;
}
static int check_graph(struct Sdfs *f) {
    sdfs_u64 bytes=(f->info.total_blocks+7)>>3,i,b,id,orphans;
    sdfs_u8 *bits; struct CheckNode *stack=0; int r;
    if(bytes>(sdfs_u64)(sdfs_size)-1)return SDFS_NO_MEMORY;
    bits=f->io.alloc(f->io.context,(sdfs_size)bytes); if(!bits)return SDFS_NO_MEMORY;
    zero(bits,(sdfs_size)bytes);
    for(i=0;i<f->first;i++)if(i!=f->info.root_id)bits[(sdfs_size)(i>>3)]|=(sdfs_u8)(1U<<(i&7));
    r=control_get(f,&orphans);
    if(!r)r=check_push(f,&stack,f->info.root_id,0,0,0,0);
    if(!r)r=check_push(f,&stack,orphans,0,0,0,1);
    if(!r)r=check_walk(f,bits,&stack);
    if(!r) for(i=0;i<f->bitmap_count && !r;i++) {
        r=map_read(f,i,f->bitmap_scratch);
        for(b=0;b<SDFS_BITMAP_BITS && !r;b++) {
            id=(i<<14)+b; if(id>=f->info.total_blocks)break;
            if(!!(bits[(sdfs_size)(id>>3)]&(1U<<(id&7))) !=
               !!(f->bitmap_scratch[32+(sdfs_size)(b>>3)]&(1U<<(b&7))))r=SDFS_CORRUPT;
        }
    }
    while(stack) { struct CheckNode *n=stack; stack=n->next; f->io.free(f->io.context,n); }
    f->io.free(f->io.context,bits); return r;
}
int sdfs_mount(const struct SdfsIo *io,struct Sdfs **out) {
    struct Sdfs *f; int r;
    if(!out)return SDFS_INVALID;
    *out=0; if(!io_valid(io))return SDFS_INVALID;
    f=io->alloc(io->context,sizeof(*f)); if(!f)return SDFS_NO_MEMORY;
    zero(f,sizeof(*f)); copy(&f->io,io,sizeof(f->io)); f->info.total_blocks=io->sector_count>>3;
    r=super_read(f);
    if(!r)r=journal_replay(f);
    if(!r)r=bitmap_scan(f);
    if(!r)r=check_graph(f);
    if(!r && !f->info.read_only)r=reclaim_inner(f,0);
    if(r) { wipe_free(*io,f,sizeof(*f)); return r; }
    *out=f; return 0;
}
/* With a journal, a failed commit leaves the media at the last committed state
   or with a complete COMMIT image the replay finishes; only the in-memory
   sequence, free count and allocation hint may be stale. Rebuild those as
   mount does. Without a journal a commit may be torn: re-run the full check. */
int sdfs_recover(struct Sdfs *f) {
    int r;
    if(!f)return SDFS_INVALID;
    if(f->busy)return SDFS_BUSY;
    if(!f->faulted)return 0;
    f->busy=1; tx_begin(f); ++f->changes;
    r=journal_replay(f);
    if(!r)r=bitmap_scan(f);
    if(!r && !(f->info.features&SDFS_FEATURE_JOURNAL))r=check_graph(f);
    if(!r) { f->faulted=0; f->hint=f->first; }
    return leave(f,r);
}
static int format_inner(struct Sdfs *f,const struct SdfsFormat *opts) {
    sdfs_u64 i,b,id; sdfs_u8 *p=f->scratch; struct Inode root; sdfs_size len=length(opts->label),used;
    /* Invalidate the old superblock before publishing any new geometry. */
    zero(p,PAGE); TRY(raw_write(f,0,p)); TRY(barrier(f));
    for(i=0;i<f->bitmap_count;i++) {
        zero(p,PAGE); copy(p,"SDBM",4); wr64(p+8,i);
        for(b=0;b<SDFS_BITMAP_BITS;b++) {
            id=(i<<14)+b;
            if(id<f->first || id>=f->info.total_blocks)p[32+(sdfs_size)(b>>3)]|=(sdfs_u8)(1U<<(b&7));
        }
        seal(p); TRY(raw_write(f,f->bitmap_start+i,p));
    }
    zero(&root,sizeof(root)); root.type=SDFS_DIRECTORY;
    tx_begin(f); TRY(inode_put(f,f->info.root_id,&root)); TRY(control_put(f,0));
    for(i=0;i<f->count;i++)TRY(raw_write(f,f->pages[i].id,f->pages[i].bytes));
    tx_begin(f);
    if(f->info.features&SDFS_FEATURE_JOURNAL) { journal_header(f,0); TRY(header_write(f)); }
    TRY(barrier(f)); zero(p,PAGE); copy(p,SDFS_MAGIC,8);
    wr32(p+8,SDFS_VERSION); wr32(p+12,PAGE); wr32(p+16,opts->features);
    wr32(p+20,opts->compression);
    wr64(p+32,f->info.total_blocks); wr64(p+40,f->bitmap_start); wr64(p+48,f->bitmap_count);
    wr64(p+56,f->info.root_id); wr64(p+64,f->control); copy(p+72,opts->uuid,16);
    used=sdfs_varint_put(p+88,len); copy(p+88+used,opts->label,len); seal(p);
    TRY(raw_write(f,0,p)); return barrier(f);
}
int sdfs_format(const struct SdfsIo *io,const struct SdfsFormat *opts) {
    struct Sdfs *f; unsigned i,nonzero=0; int r;
    if(!io_valid(io) || !opts || !io->write || !opts->label || length(opts->label)>255)
        return SDFS_INVALID;
    if(io->flags&SDFS_IO_READ_ONLY)return SDFS_READ_ONLY;
    if((opts->features&~SDFS_KNOWN_FEATURES) || opts->compression>SDFS_COMPRESSION_RLE || opts->encryption ||
       ((opts->features&SDFS_FEATURE_JOURNAL) && !io->flush))return SDFS_UNSUPPORTED;
    for(i=0;i<16;i++)nonzero|=opts->uuid[i];
    if(!nonzero)return SDFS_INVALID;
    f=io->alloc(io->context,sizeof(*f)); if(!f)return SDFS_NO_MEMORY;
    zero(f,sizeof(*f)); copy(&f->io,io,sizeof(f->io)); f->info.total_blocks=io->sector_count>>3;
    f->info.features=opts->features;
    f->info.compression=opts->compression;
    f->bitmap_start=(opts->features&SDFS_FEATURE_JOURNAL)?34:1;
    f->bitmap_count=(f->info.total_blocks+16383U)>>14;
    f->info.root_id=f->bitmap_start+f->bitmap_count; f->control=f->info.root_id+1;
    f->first=f->control+1;
    r=f->first>=f->info.total_blocks-1 ? SDFS_NO_SPACE : format_inner(f,opts);
    wipe_free(*io,f,sizeof(*f)); return r;
}
