#include "node_host.h"
#include "heap.h"
#include <string.h>

#define HEAP_LIMIT (64U*1024U*1024U)
#define CACHE_LIMIT (2U*1024U*1024U)
#define CLASS_COUNT 10
struct Block {struct Block* next;struct Block* prev;size_t size;unsigned bucket;};
static struct Block* blocks;
static struct Block* cached[CLASS_COUNT];
static size_t heap_used,cache_used;

static void flush_cache(void) {
    for(unsigned i=0;i<CLASS_COUNT;i++)while(cached[i]) {
        struct Block* b=cached[i];cached[i]=b->next;
        cache_used-=b->size;node_api->mem_free(b);
    }
}
void* node_malloc(size_t size) {
    if(!size)size=1;
    if(!node_api||size>HEAP_LIMIT)return 0;
    unsigned bucket=0;size_t capacity=16;
    while(capacity<size&&bucket<CLASS_COUNT){capacity*=2;bucket++;}
    if(bucket==CLASS_COUNT)capacity=size;
    if(capacity>HEAP_LIMIT-heap_used)return 0;
    struct Block* b=bucket<CLASS_COUNT?cached[bucket]:0;
    if(b){cached[bucket]=b->next;cache_used-=b->size;}
    else {
        if(capacity>HEAP_LIMIT-heap_used-cache_used)flush_cache();
        b=node_api->mem_alloc(capacity+sizeof(*b));if(!b)return 0;
        b->size=capacity;b->bucket=bucket;
    }
    b->prev=0;b->next=blocks;if(blocks)blocks->prev=b;blocks=b;
    heap_used+=b->size;return b+1;
}
void node_free(void* pointer) {
    if(!pointer)return;
    struct Block* b=(struct Block*)pointer-1;
    if(b->prev)b->prev->next=b->next;else blocks=b->next;
    if(b->next)b->next->prev=b->prev;heap_used-=b->size;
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
    void* p=node_malloc(size);
    if(p&&pointer){memcpy(p,pointer,old<size?old:size);node_free(pointer);}
    return p;
}
void node_heap_cleanup(void) {
    while(blocks){struct Block* b=blocks;blocks=b->next;node_api->mem_free(b);}
    flush_cache();heap_used=0;
}
