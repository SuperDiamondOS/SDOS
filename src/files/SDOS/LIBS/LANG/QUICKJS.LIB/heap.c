#include "node_host.h"
#include "heap.h"
#include <string.h>

/* QuickJS heap.

   Small objects (<= 2 KiB, the vast majority of JS objects, shapes, atoms and
   strings) are carved from 64 KiB runs, each run holding one size class.
   QUICKJS.LIB runs in ring 3, where every kernel heap call is a syscall, and
   a page like Cloudflare Turnstile allocates millions of objects: one kernel
   call per object (and, with the old kernel allocator, a scan of every live
   block per free) froze the browser for seconds at every GC. Up to EMPTY_KEEP
   bytes of empty runs are kept for the next GC cycle; emptier runs beyond
   that go back to the kernel, so memory comes back after a heavy page.
   Larger blocks go to the kernel directly.

   Live bytes and reservations are capped: each runtime enforces
   its own JS_SetMemoryLimit; this is only the shared ceiling, sized from the
   kernel heap on first use. */
#define HEAP_FLOOR (64U*1024U*1024U)
#define HEAP_CEILING (1536U*1024U*1024U)
#define RUN_BYTES (64U*1024U)
#define EMPTY_KEEP (4U*1024U*1024U)
#define HEAD_MAGIC 0x4A534850U
#define SMALL_CLASSES 14U
#define LARGE_BUCKET 0xffffU
static const unsigned class_size[SMALL_CLASSES]={16,32,48,64,96,128,192,256,384,512,768,1024,1536,2048};

struct Head {void* owner;unsigned magic;unsigned bucket;} __attribute__((aligned(16)));
struct Run {
    struct Run* next;struct Run* prev;          /* class list of runs with space */
    struct Run* all_next;struct Run* all_prev;  /* every run, for cleanup */
    struct Head* free;                          /* freed slots (link in owner) */
    unsigned live,capacity,carved,bucket,listed;
} __attribute__((aligned(16)));
struct Large {struct Large* next;struct Large* prev;size_t size;} __attribute__((aligned(16)));

static struct Run* partial[SMALL_CLASSES];
static struct Run* runs;
static struct Large* larges;
static size_t reserved,live_bytes,empty_bytes,heap_limit;

static size_t limit(void) {
    if(heap_limit)return heap_limit;
    struct SystemUsage usage;size_t value=HEAP_FLOOR;
    if(node_api&&node_api->system_usage&&!node_api->system_usage(&usage,sizeof(usage))) {
        size_t half=usage.heap_total/2U;
        if(half>value)value=half;
        if(value>HEAP_CEILING)value=HEAP_CEILING;
    }
    return heap_limit=value;
}
static unsigned class_for(size_t size) {
    for(unsigned i=0;i<SMALL_CLASSES;i++)if(size<=class_size[i])return i;
    return LARGE_BUCKET;
}
static size_t stride(unsigned bucket){return sizeof(struct Head)+class_size[bucket];}
static struct Head* slot_at(struct Run* r,unsigned index) {
    return (struct Head*)((char*)(r+1)+(size_t)index*stride(r->bucket));
}
static void partial_add(struct Run* r) {
    r->prev=0;r->next=partial[r->bucket];
    if(r->next)r->next->prev=r;
    partial[r->bucket]=r;r->listed=1;
}
static void partial_remove(struct Run* r) {
    if(r->prev)r->prev->next=r->next;else partial[r->bucket]=r->next;
    if(r->next)r->next->prev=r->prev;
    r->next=r->prev=0;r->listed=0;
}
static void run_release(struct Run* r) {
    if(r->listed)partial_remove(r);
    if(r->all_prev)r->all_prev->all_next=r->all_next;else runs=r->all_next;
    if(r->all_next)r->all_next->all_prev=r->all_prev;
    reserved-=RUN_BYTES;node_api->mem_free(r);
}
/* Gives kept empty runs back before refusing a reservation. */
static void release_empty(void) {
    struct Run* r=runs;
    while(r){struct Run* next=r->all_next;if(!r->live){empty_bytes-=r->carved?RUN_BYTES:0;run_release(r);}r=next;}
}
static int may_reserve(size_t bytes) {
    if(bytes<=limit()-reserved)return 1;
    if(empty_bytes||reserved)release_empty();
    return bytes<=limit()-reserved;
}
static struct Run* run_new(unsigned bucket) {
    if(!may_reserve(RUN_BYTES))return 0;
    struct Run* r=node_api->mem_alloc(RUN_BYTES);
    if(!r)return 0;
    memset(r,0,sizeof(*r));
    r->bucket=bucket;
    r->capacity=(unsigned)((RUN_BYTES-sizeof(*r))/stride(bucket));
    r->all_prev=0;r->all_next=runs;if(runs)runs->all_prev=r;runs=r;
    reserved+=RUN_BYTES;partial_add(r);return r;
}
static void* small_alloc(unsigned bucket) {
    struct Run* r=partial[bucket];
    if(!r&&!(r=run_new(bucket)))return 0;
    struct Head* h;
    if(!r->live&&r->carved)empty_bytes-=RUN_BYTES;
    if(r->free){h=r->free;r->free=(struct Head*)h->owner;}
    else h=slot_at(r,r->carved++);
    r->live++;
    if(!r->free&&r->carved==r->capacity)partial_remove(r);
    h->owner=r;h->magic=HEAD_MAGIC;h->bucket=bucket;
    return h+1;
}
static void small_free(struct Head* h) {
    struct Run* r=h->owner;
    h->magic=0;h->owner=r->free;r->free=h;r->live--;
    if(!r->listed)partial_add(r);
    if(!r->live) {
        if(empty_bytes+RUN_BYTES<=EMPTY_KEEP)empty_bytes+=RUN_BYTES;
        else run_release(r);
    }
}
static void* large_alloc(size_t size) {
    size_t total=sizeof(struct Large)+sizeof(struct Head)+size;
    if(size>limit()||!may_reserve(size))return 0;
    struct Large* l=node_api->mem_alloc(total);
    if(!l)return 0;
    l->size=size;l->prev=0;l->next=larges;if(larges)larges->prev=l;larges=l;
    reserved+=size;
    struct Head* h=(struct Head*)(l+1);
    h->owner=l;h->magic=HEAD_MAGIC;h->bucket=LARGE_BUCKET;
    return h+1;
}
static void large_unlink(struct Large* l) {
    if(l->prev)l->prev->next=l->next;else larges=l->next;
    if(l->next)l->next->prev=l->prev;
    reserved-=l->size;
}
static struct Head* head_of(void* pointer) {
    struct Head* h=(struct Head*)pointer-1;
    return h->magic==HEAD_MAGIC?h:0;
}

void* node_malloc(size_t size) {
    if(!node_api)return 0;
    if(!size)size=1;
    if(size>limit())return 0;
    unsigned bucket=class_for(size);
    size_t bytes=bucket==LARGE_BUCKET?size:class_size[bucket];
    if(bytes>limit()-live_bytes)return 0;
    void* p=bucket==LARGE_BUCKET?large_alloc(size):small_alloc(bucket);
    if(p)live_bytes+=bytes;
    return p;
}
void node_free(void* pointer) {
    if(!pointer)return;
    struct Head* h=head_of(pointer);
    if(!h)return;
    if(h->bucket!=LARGE_BUCKET){live_bytes-=class_size[h->bucket];small_free(h);return;}
    struct Large* l=h->owner;
    live_bytes-=l->size;h->magic=0;large_unlink(l);node_api->mem_free(l);
}
size_t node_usable_size(void* pointer) {
    struct Head* h=pointer?head_of(pointer):0;
    if(!h)return 0;
    return h->bucket==LARGE_BUCKET?((struct Large*)h->owner)->size:class_size[h->bucket];
}
void* node_realloc(void* pointer,size_t size) {
    if(!size){node_free(pointer);return 0;}
    if(!pointer)return node_malloc(size);
    struct Head* h=head_of(pointer);
    if(!h)return 0;
    size_t old=node_usable_size(pointer);
    if(size<=old&&(size>old/2||h->bucket==0))return pointer;
    /* Large blocks (strings, arrays, the regexp backtrack stack) grow through
       the kernel's realloc, which extends in place when the next block is
       free, instead of holding the old and new copies at once. */
    if(h->bucket==LARGE_BUCKET&&size>old&&node_api->mem_realloc) {
        struct Large* l=h->owner;
        size_t grow=size-old;
        if(size>limit()||grow>limit()-live_bytes||!may_reserve(grow))return 0;
        large_unlink(l);
        struct Large* moved=node_api->mem_realloc(l,sizeof(struct Large)+sizeof(struct Head)+size);
        if(!moved){l->prev=0;l->next=larges;if(larges)larges->prev=l;larges=l;
            reserved+=l->size;return 0;}
        moved->size=size;moved->prev=0;moved->next=larges;if(larges)larges->prev=moved;larges=moved;
        reserved+=size;live_bytes+=grow;
        struct Head* mh=(struct Head*)(moved+1);mh->owner=moved;
        return mh+1;
    }
    void* p=node_malloc(size);
    if(p){memcpy(p,pointer,old<size?old:size);node_free(pointer);}
    return p;
}
void node_heap_cleanup(void) {
    while(larges){struct Large* l=larges;larges=l->next;node_api->mem_free(l);}
    while(runs){struct Run* r=runs;runs=r->all_next;node_api->mem_free(r);}
    for(unsigned i=0;i<SMALL_CLASSES;i++)partial[i]=0;
    reserved=live_bytes=empty_bytes=0;
}
