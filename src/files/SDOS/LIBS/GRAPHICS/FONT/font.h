#ifndef SDOS_UNICODE_FONT_H
#define SDOS_UNICODE_FONT_H

#include "font_utf8.h"
#include "../FONT.LIB/font_api.h"

/* Zero-initialize clients. Failed opens are sticky until close; drawing never
   opens libraries or reads files. Destroy the cache before unloading code. */
struct SdosFontClient {
    const struct KernelApi* host;
    const struct SdosFontApi* api;
    void* context;
    int handle, attempted;
};
static inline void sdos_font_close(struct SdosFontClient* c) {
    if(!c)return;
    if(c->context&&c->api)c->api->destroy(c->context);
    if(c->handle>0&&c->host&&c->host->lib_close)c->host->lib_close(c->handle);
    c->context=0;c->api=0;c->host=0;c->handle=0;c->attempted=0;
}
static inline int sdos_font_open(struct SdosFontClient* c,const struct KernelApi* host) {
    if(!c)return -1;
    if(c->attempted)return c->context?0:-1;
    c->attempted=1;c->host=host;
    if(!host||!host->lib_open||!host->lib_get_export||!host->lib_close)return -1;
    int h=host->lib_open(SDOS_FONT_LIBRARY_PATH);if(h<=0)return -1;
    const struct SdosFontApi* (*get)(void)=host->lib_get_export(h,"sdos_font_api");
    const struct SdosFontApi* api=get?get():0;
    if(api&&api->version==SDOS_FONT_ABI&&api->size>=sizeof(*api)&&
       api->create&&api->destroy&&api->mask&&api->contains){
        void* context=api->create(host);
        if(context){c->handle=h;c->api=api;c->context=context;return 0;}
    }
    host->lib_close(h);return -1;
}

static inline const struct SdosFontMask* sdos_font_mask(const struct SdosFontClient* client,unsigned cp,
        const unsigned char* legacy, unsigned legacy_size, unsigned pixels,
        struct SdosFontMask* scratch) {
    int ascii=cp>=32&&cp<=126;
    if(!sdos_font_ignorable(cp)&&!(ascii&&legacy&&legacy_size==2048)&&
       client&&client->api&&client->context&&
       !client->api->mask(client->context,cp,pixels,scratch))return scratch;
    /* Live GUI.FNT ASCII works without FONT.LIB. This box is a missing-glyph
       indicator only, not a claim of Unicode coverage in fallback mode. */
    static const unsigned char missing[8]={0x7E,0x42,0x5A,0x5A,0x42,0x5A,0x42,0x7E};
    scratch->size=8;
    for(unsigned y=0;y<16;y++){
        unsigned row=0;
        if(y<8&&!sdos_font_ignorable(cp)){
            unsigned bits=legacy&&legacy_size==2048?legacy[(ascii?cp:'?')*8+y]:missing[y];
            for(unsigned x=0;x<8;x++)if(bits&(128U>>x))row|=1U<<x;
        }
        scratch->rows[y]=row;
    }
    return scratch;
}

#endif
