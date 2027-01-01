/* Another size for a volume that is not mounted. Part of sdfs.c.

   The bitmaps at the start grow with the volume, and the root directory lies behind them. So pages
   have to leave the place of new bitmaps, or the end that is cut off, and everything that refers to
   them or to the root has to change.

   First every page that moves is written to its new, free place, already with its new references:
   until then the old volume is whole. Then the pages that stay are corrected, and the bitmaps, the
   root and the superblock are written. A power cut in that second, short part destroys the volume. */
struct NewSize {
    sdfs_u64 blocks, bitmaps, root, first, done, all;
    sdfs_u32 *from, *to, moved;             /* ascending in "from" */
    sdfs_u32 *later, later_count, later_room;
    sdfs_u8 *bits;                          /* the bitmap of the old size */
    struct Inode root_inode;
    void *context; void (*progress)(void *,sdfs_u64 done,sdfs_u64 all);
};
static int size_used(struct Sdfs *f,const struct NewSize *s,sdfs_u64 id) {
    return id>=f->first && id<f->info.total_blocks && (s->bits[(sdfs_size)(id>>3)]&(1U<<(id&7)));
}
static int size_load(struct Sdfs *f,sdfs_u8 *bits) {
    sdfs_u64 i,b,id;
    for(i=0;i<f->bitmap_count;i++) {
        TRY(map_read(f,i,f->bitmap_scratch));
        for(b=0;b<SDFS_BITMAP_BITS/8U;b++) { id=(i<<11)+b; if(id<(f->info.total_blocks+7)>>3)bits[(sdfs_size)id]=f->bitmap_scratch[32+(sdfs_size)b]; }
    }
    return 0;
}
static sdfs_u64 size_map(struct Sdfs *f,const struct NewSize *s,sdfs_u64 id) {
    sdfs_u32 low=0,high=s->moved;
    if(id==f->info.root_id)return s->root;
    while(low<high) { sdfs_u32 mid=(low+high)/2; if(s->from[mid]<id)low=mid+1; else high=mid; }
    return low<s->moved && s->from[low]==id ? s->to[low] : id;
}
static int size_put(struct Sdfs *f,sdfs_u64 id,const void *page) {
    return f->io.write(f->io.context,id<<3,8,page)<0 ? SDFS_IO : 0;
}
static int size_later(struct Sdfs *f,struct NewSize *s,sdfs_u64 id) {
    if(s->later_count==s->later_room) {
        sdfs_u32 room=s->later_room?s->later_room*2:1024,*list=f->io.alloc(f->io.context,(sdfs_size)room*4);
        if(!list)return SDFS_NO_MEMORY;
        if(s->later) { copy(list,s->later,(sdfs_size)s->later_count*4); f->io.free(f->io.context,s->later); }
        s->later=list; s->later_room=room;
    }
    s->later[s->later_count++]=(sdfs_u32)id; return 0;
}
static void size_step(struct NewSize *s) {
    ++s->done; if(s->progress && !(s->done&255U))s->progress(s->context,s->done,s->all);
}
static int size_inode(struct Sdfs *f,const struct NewSize *s,struct Inode *n) {
    sdfs_u64 *field[8]={&n->parent,&n->prev,&n->next,&n->child,&n->attrs,&n->name_head,&n->head,&n->tail}; int i,changed=0;
    for(i=0;i<8;i++) { sdfs_u64 to=*field[i]?size_map(f,s,*field[i]):0; if(to!=*field[i]) { *field[i]=to; changed=1; } }
    return changed;
}
static int size_chain(struct Sdfs *f,struct NewSize *s,sdfs_u64 id) {
    while(id) {
        sdfs_u64 next,index,to=size_map(f,s,id),after;
        TRY(data_get(f,id,&next,&index));
        after=next?size_map(f,s,next):0;
        if(to!=id) { wr64(f->scratch+8,after); seal(f->scratch); TRY(size_put(f,to,f->scratch)); }
        else if(after!=next)TRY(size_later(f,s,id));
        size_step(s); id=next;
    }
    return 0;
}
static int size_walk(struct Sdfs *f,struct NewSize *s,struct CheckNode **stack) {
    TRY(check_push(f,stack,f->info.root_id,0,0,0,0));
    while(*stack) {
        struct CheckNode *item=*stack; sdfs_u64 id=item->id,to; struct Inode n; int changed;
        *stack=item->next; f->io.free(f->io.context,item);
        TRY(inode_get(f,id,&n));
        TRY(check_push(f,stack,n.next,0,0,0,0)); TRY(check_push(f,stack,n.child,0,0,0,0)); TRY(check_push(f,stack,n.attrs,0,0,0,0));
        TRY(size_chain(f,s,n.name_head)); TRY(size_chain(f,s,n.head));
        to=size_map(f,s,id); changed=size_inode(f,s,&n); size_step(s);
        if(id==f->info.root_id)copy(&s->root_inode,&n,sizeof(n));
        else if(to!=id) { inode_page(f->scratch,&n); TRY(size_put(f,to,f->scratch)); }
        else if(changed)TRY(size_later(f,s,id));
    }
    return 0;
}
/* Where everything goes. Nothing is written yet. */
static int size_plan(struct Sdfs *f,struct NewSize *s) {
    sdfs_u64 id,at=s->first>f->first?s->first:f->first; sdfs_u32 pass,n;
    for(pass=0;pass<2;pass++) {
        for(n=0,id=f->first;id<f->info.total_blocks;id++) {
            if(id==s->first && id<s->blocks)id=s->blocks;
            if(id<s->first || id>=s->blocks) {
                if(!size_used(f,s,id))continue;
                if(pass) {
                    while(at<s->blocks && size_used(f,s,at))++at;
                    if(at>=s->blocks)return SDFS_NO_SPACE;
                    s->from[n]=(sdfs_u32)id; s->to[n]=(sdfs_u32)at++;
                }
                ++n;
            }
        }
        if(pass)break;
        s->moved=n; if(!n)break;
        s->from=f->io.alloc(f->io.context,(sdfs_size)n*4); s->to=f->io.alloc(f->io.context,(sdfs_size)n*4);
        if(!s->from || !s->to)return SDFS_NO_MEMORY;
    }
    return 0;
}
static int size_finish(struct Sdfs *f,struct NewSize *s) {
    sdfs_u64 i,b,id,next,index; sdfs_u32 k; struct Inode n; sdfs_u8 *p=f->scratch;
    for(k=0;k<s->later_count;k++) {
        id=s->later[k]; TRY(raw_read(f,id,p));
        if(equal(p,"SDIN",4)) { TRY(inode_get(f,id,&n)); (void)size_inode(f,s,&n); inode_page(p,&n); }
        else { TRY(data_get(f,id,&next,&index)); wr64(p+8,size_map(f,s,next)); seal(p); }
        TRY(size_put(f,id,p));
    }
    for(i=0;i<s->bitmaps;i++) {
        zero(p,PAGE); copy(p,"SDBM",4); wr64(p+8,i);
        for(b=0;b<SDFS_BITMAP_BITS;b++) {
            id=(i<<14)+b;
            if(id<s->first || id>=s->blocks || size_used(f,s,id))p[32+(sdfs_size)(b>>3)]|=(sdfs_u8)(1U<<(b&7));
        }
        for(k=0;k<s->moved;k++)if(s->to[k]>>14==i)p[32+((s->to[k]&16383U)>>3)]|=(sdfs_u8)(1U<<(s->to[k]&7U));
        seal(p); TRY(size_put(f,f->bitmap_start+i,p));
    }
    inode_page(p,&s->root_inode); TRY(size_put(f,s->root,p));
    zero(p,PAGE); copy(p,"SDCT",4); seal(p); TRY(size_put(f,s->root+1,p)); TRY(barrier(f));
    TRY(raw_read(f,0,p));
    wr64(p+32,s->blocks); wr64(p+48,s->bitmaps); wr64(p+56,s->root); wr64(p+64,s->root+1); seal(p);
    TRY(size_put(f,0,p)); return barrier(f);
}
int sdfs_set_size(const struct SdfsIo *io,sdfs_u64 sectors,void *context,void (*progress)(void *,sdfs_u64,sdfs_u64)) {
    struct Sdfs *f; struct NewSize s; struct CheckNode *stack=0; sdfs_u64 orphans; int r;
    if(!io || sectors>io->sector_count || sectors>>32>1U)return SDFS_INVALID;
    TRY(sdfs_mount(io,&f)); zero(&s,sizeof(s));
    s.context=context; s.progress=progress; s.blocks=sectors>>3; s.bitmaps=(s.blocks+16383U)>>14;
    s.root=f->bitmap_start+s.bitmaps; s.first=s.root+2; s.all=f->info.total_blocks-f->first-f->info.free_blocks+1;
    r=f->info.read_only ? SDFS_READ_ONLY : s.blocks<64U || s.first>=s.blocks-1 ? SDFS_NO_SPACE : control_get(f,&orphans);
    if(!r && orphans)r=SDFS_CORRUPT;
    if(!r && s.blocks!=f->info.total_blocks) {
        s.bits=io->alloc(io->context,(sdfs_size)((f->info.total_blocks+7)>>3));
        r=s.bits?size_load(f,s.bits):SDFS_NO_MEMORY;
        if(!r)r=size_plan(f,&s);
        if(!r)r=size_walk(f,&s,&stack);
        if(!r)r=barrier(f);
        if(!r)r=size_finish(f,&s);
        if(!r && progress)progress(context,s.all,s.all);
    }
    while(stack) { struct CheckNode *n=stack; stack=n->next; io->free(io->context,n); }
    if(s.bits)io->free(io->context,s.bits);
    if(s.from)io->free(io->context,s.from);
    if(s.to)io->free(io->context,s.to);
    if(s.later)io->free(io->context,s.later);
    release(f); return r;
}
int sdfs_used_pages(const struct SdfsIo *io,sdfs_u8 *bits,sdfs_u64 *pages) {
    struct Sdfs *f; int r;
    TRY(sdfs_mount(io,&f)); *pages=f->info.total_blocks; r=bits?size_load(f,bits):0;
    release(f); return r;
}
