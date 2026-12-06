#include "font_api.h"
#include "../FONT/font_utf8.h"
#include "../../../../../../vendor/unifont/font_data.h"

#define FONT_CACHE_COUNT 128U
struct FontCacheEntry { unsigned codepoint; struct SdosFontMask mask; };
struct FontContext {
    void (*free)(void*);
    unsigned misses;
    struct FontCacheEntry entries[FONT_CACHE_COUNT];
};
static const struct SdosFontRecord* font_lookup(unsigned cp) {
    unsigned lo=0,hi=SDOS_FONT_RECORD_COUNT;
    while(lo<hi){unsigned mid=lo+(hi-lo)/2;if(sdos_font_records[mid].codepoint<cp)lo=mid+1;else hi=mid;}
    return lo<SDOS_FONT_RECORD_COUNT&&sdos_font_records[lo].codepoint==cp?&sdos_font_records[lo]:0;
}
static int font_contains(unsigned cp) {return font_lookup(cp)!=0;}
static void* font_create(const struct KernelApi* host) {
    if(!host||!host->mem_alloc||!host->mem_free)return 0;
    struct FontContext* c=host->mem_alloc(sizeof(*c));if(!c)return 0;
    c->free=host->mem_free;c->misses=0;
    for(unsigned i=0;i<FONT_CACHE_COUNT;i++)c->entries[i].mask.size=0;
    return c;
}
static void font_destroy(void* context) {
    struct FontContext* c=context;if(c)c->free(c);
}
static int font_mask(void* context,unsigned cp,unsigned pixels,struct SdosFontMask* out) {
    struct FontContext* c=context;if(!c||!out)return -1;
    unsigned size=pixels>=16?16:8;
    struct FontCacheEntry* e=&c->entries[(cp^(cp>>7)^size)&(FONT_CACHE_COUNT-1)];
    if(e->mask.size!=size||e->codepoint!=cp){
        const struct SdosFontRecord* g=font_lookup(cp);
        if(!g)g=font_lookup(0xFFFD);
        e->codepoint=cp;e->mask.size=size;c->misses++;
        for(unsigned y=0;y<16;y++){
            unsigned row=0;
            if(y<size&&!sdos_font_ignorable(cp))for(unsigned x=0;x<size;x++){
                unsigned x0=x*g->width/size,x1=(x+1)*g->width/size;
                unsigned y0=y*16/size,y1=(y+1)*16/size;
                if(x1<=x0)x1=x0+1;
                for(unsigned sy=y0;sy<y1;sy++)for(unsigned sx=x0;sx<x1;sx++)
                    if(g->bits[sy*(g->width/8)+sx/8]&(128U>>(sx&7)))row|=1U<<x;
            }
            e->mask.rows[y]=row;
        }
    }
    out->size=size;for(unsigned y=0;y<16;y++)out->rows[y]=e->mask.rows[y];
    return 0;
}
const struct SdosFontApi* sdos_font_api(void) {
    static const struct SdosFontApi api={SDOS_FONT_ABI,sizeof(struct SdosFontApi),
        font_create,font_destroy,font_contains,font_mask};
    return &api;
}
