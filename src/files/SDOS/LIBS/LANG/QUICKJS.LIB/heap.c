#include "node_host.h"
#include "heap.h"
#include <string.h>

/* Total bytes QuickJS (all runtimes: pages, frames, workers, SDNODE) may hold.
   This used to be a fixed 64 MiB, far below the browser's own per-page budget
   (web_memory_budget, up to 256 MiB): heavy pages such as Cloudflare Turnstile
   hit "out of memory in regexp execution" with gigabytes of RAM still free.
   Each runtime enforces its own JS_SetMemoryLimit; this is only the shared
   ceiling, sized from the kernel heap on first use. */
#define HEAP_FLOOR (64U*1024U*1024U)
#define HEAP_CEILING (1536U*1024U*1024U)
#define CACHE_LIMIT (2U*1024U*1024U)
#define CLASS_COUNT 10
struct Block {struct Block* next;struct Block* prev;size_t size;unsigned bucket;};
static struct Block* blocks;
static struct Block* cached[CLASS_COUNT];
static size_t heap_used,cache_used,heap_limit;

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
static void flush_cache(void) {
    for(unsigned i=0;i<CLASS_COUNT;i++)while(cached[i]) {
        struct Block* b=cached[i];cached[i]=b->next;
        cache_used-=b->size;node_api->mem_free(b);
    }
}
static void link_block(struct Block* b) {
    b->prev=0;b->next=blocks;if(blocks)blocks->prev=b;blocks=b;
}
static void unlink_block(struct Block* b) {
    if(b->prev)b->prev->next=b->next;else blocks=b->next;
    if(b->next)b->next->prev=b->prev;
}
void* node_malloc(size_t size) {
    if(!size)size=1;
    size_t max=limit();
    if(!node_api||size>max)return 0;
    unsigned bucket=0;size_t capacity=16;
    while(capacity<size&&bucket<CLASS_COUNT){capacity*=2;bucket++;}
    if(bucket==CLASS_COUNT)capacity=size;
    if(capacity>max-heap_used)return 0;
    struct Block* b=bucket<CLASS_COUNT?cached[bucket]:0;
    if(b){cached[bucket]=b->next;cache_used-=b->size;}
    else {
        if(capacity>max-heap_used-cache_used)flush_cache();
        b=node_api->mem_alloc(capacity+sizeof(*b));
        if(!b&&cache_used){flush_cache();b=node_api->mem_alloc(capacity+sizeof(*b));}
        if(!b)return 0;
        b->size=capacity;b->bucket=bucket;
    }
    link_block(b);heap_used+=b->size;return b+1;
}
void node_free(void* pointer) {
    if(!pointer)return;
    struct Block* b=(struct Block*)pointer-1;
    unlink_block(b);heap_used-=b->size;
    /* Canvas paths and JS temporaries recur each frame. Reuse their blocks
       instead of linearly searching the kernel heap for every tiny free. */
    if(b->bucket<CLASS_COUNT&&b->size<=CACHE_LIMIT-cache_used) {
        b->next=cached[b->bucket];cached[b->bucket]=b;cache_used+=b->size;
    }else node_api->mem_free(b);
}
size_t node_usable_size(void* pointer){return pointer?((struct Block*)pointer-1)->size:0;}
void* node_realloc(void* pointer,size_t size) {
    if(!size){node_free(pointer);return 0;}
    size_t old=node_usable_size(pointer);
    if(pointer&&size<=old&&size>old/2)return pointer;
    /* Large blocks (strings, arrays, the regexp backtrack stack) grow through
       the kernel's realloc, which extends in place when the next block is free,
       instead of holding the old and new copies at once. */
    struct Block* b=pointer?(struct Block*)pointer-1:0;
    if(b&&b->bucket==CLASS_COUNT&&size>old&&node_api->mem_realloc) {
        size_t max=limit();
        if(size>max||size-old>max-heap_used)return 0;
        unlink_block(b);
        struct Block* moved=node_api->mem_realloc(b,size+sizeof(*b));
        if(!moved){link_block(b);return 0;}
        heap_used+=size-moved->size;moved->size=size;link_block(moved);
        return moved+1;
    }
    void* p=node_malloc(size);
    if(p&&pointer){memcpy(p,pointer,old<size?old:size);node_free(pointer);}
    return p;
}
void node_heap_cleanup(void) {
    while(blocks){struct Block* b=blocks;blocks=b->next;node_api->mem_free(b);}
    flush_cache();heap_used=0;
}
