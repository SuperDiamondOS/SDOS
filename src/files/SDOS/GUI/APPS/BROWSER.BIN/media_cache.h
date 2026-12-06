#ifndef SDOS_BROWSER_MEDIA_CACHE_H
#define SDOS_BROWSER_MEDIA_CACHE_H

#include "video_lib.h"

#define MEDIA_PAGE_SIZE (1024U*1024U)
#define MEDIA_PAGE_COUNT 4096U /* 32-bit file offsets, not a resident RAM budget. */

struct MediaCache {
    const struct KernelApi* api;
    const struct Mp4StreamApi* mp4;
    void* index;
    u32 base, end, scan, limit;
    u8** pages;
    u32 page_count;
    u8* scratch;
    usize scratch_size;
    int ready;
};

static void media_cache_clear(struct MediaCache* c,u32 start) {
    for(u32 i=0;i<c->page_count;i++) {
        if(c->pages[i])c->api->mem_free(c->pages[i]);
        c->pages[i]=0;
    }
    c->base=c->end=start;
}
static void media_cache_destroy(struct MediaCache* c) {
    if(!c)return;
    media_cache_clear(c,0U);
    if(c->pages)c->api->mem_free(c->pages);
    if(c->scratch)c->api->mem_free(c->scratch);
    c->mp4->destroy(c->index);
    c->api->mem_free(c);
}
static struct MediaCache* media_cache_create(const struct KernelApi* api,
                                             const struct Mp4StreamApi* mp4) {
    struct MediaCache* c=api->mem_alloc(sizeof(*c));
    if(!c)return 0;
    *c=(struct MediaCache){0};c->api=api;c->mp4=mp4;
    c->limit=0xffffffffU;
    c->index=mp4->create(api);
    if(!c->index){api->mem_free(c);return 0;}
    return c;
}
static int media_cache_has(const struct MediaCache* c,u32 offset,u32 size) {
    return offset>=c->base && offset<=c->end && size<=c->end-offset;
}
static int media_cache_copy(const struct MediaCache* c,u32 offset,u8* out,u32 size) {
    if(!media_cache_has(c,offset,size))return 0;
    while(size) {
        u32 at=offset%MEDIA_PAGE_SIZE, n=MEDIA_PAGE_SIZE-at;
        u32 slot=offset/MEDIA_PAGE_SIZE;
        const u8* p=slot<c->page_count?c->pages[slot]:0;
        if(!p)return 0;
        if(n>size)n=size;
        for(u32 i=0;i<n;i++)out[i]=p[at+i];
        size-=n;offset+=n;out+=n;
    }
    return 1;
}
static const u8* media_cache_data(struct MediaCache* c,u32 offset,u32 size) {
    if(!media_cache_has(c,offset,size))return 0;
    if(!size)return 0;
    if(size<=MEDIA_PAGE_SIZE-offset%MEDIA_PAGE_SIZE) {
        u32 slot=offset/MEDIA_PAGE_SIZE;
        return slot<c->page_count && c->pages[slot]?
            c->pages[slot]+offset%MEDIA_PAGE_SIZE:0;
    }
    if(size>c->scratch_size) {
        u8* p=c->api->mem_alloc(size);
        if(!p)return 0;
        if(c->scratch)c->api->mem_free(c->scratch);
        c->scratch=p;c->scratch_size=size;
    }
    return media_cache_copy(c,offset,c->scratch,size)?c->scratch:0;
}
static u32 media_cache_room(const struct MediaCache* c) {
    /* Optional caller budget; normal playback is limited only by allocation
       failures and the 32-bit file-offset API. */
    u32 span=c->end-(c->base-c->base%MEDIA_PAGE_SIZE);
    return span<c->limit?c->limit-span:0U;
}
static void media_cache_discard(struct MediaCache* c,u32 before) {
    if(before>c->end)before=c->end;
    before-=before%MEDIA_PAGE_SIZE;
    while(c->base<before) {
        u32 slot=c->base/MEDIA_PAGE_SIZE;
        if(slot<c->page_count) {
            if(c->pages[slot])c->api->mem_free(c->pages[slot]);
            c->pages[slot]=0;
        }
        c->base=(c->base-c->base%MEDIA_PAGE_SIZE)+MEDIA_PAGE_SIZE;
    }
}
static int media_cache_append(struct MediaCache* c,const u8* data,u32 size) {
    if(size>media_cache_room(c) || size>0xffffffffU-c->end)return 0;
    if(!size)return 1;
    u32 needed=(c->end+size-1U)/MEDIA_PAGE_SIZE+1U;
    if(needed>c->page_count) {
        u32 count=c->page_count?c->page_count:16U;
        while(count<needed)count*=2U;
        if(count>MEDIA_PAGE_COUNT)return 0;
        u8** pages=c->api->mem_alloc(count*sizeof(*pages));
        if(!pages)return 0;
        for(u32 i=0;i<count;i++)pages[i]=i<c->page_count?c->pages[i]:0;
        if(c->pages)c->api->mem_free(c->pages);
        c->pages=pages;c->page_count=count;
    }
    /* Allocate before committing, so allocation failure can retry the range. */
    for(u32 at=c->end, left=size;left;) {
        u32 n=MEDIA_PAGE_SIZE-at%MEDIA_PAGE_SIZE;
        u32 slot=at/MEDIA_PAGE_SIZE;
        if(!c->pages[slot])c->pages[slot]=c->api->mem_alloc(MEDIA_PAGE_SIZE);
        if(!c->pages[slot])return 0;
        if(n>left)n=left;
        at+=n;left-=n;
    }
    while(size) {
        u32 at=c->end%MEDIA_PAGE_SIZE,n=MEDIA_PAGE_SIZE-at;
        u8* p=c->pages[c->end/MEDIA_PAGE_SIZE];
        if(n>size)n=size;
        for(u32 i=0;i<n;i++)p[at+i]=data[i];
        data+=n;size-=n;c->end+=n;
    }
    return 1;
}
static u32 media_be32(const u8* p) {
    return ((u32)p[0]<<24)|((u32)p[1]<<16)|((u32)p[2]<<8)|p[3];
}
static int media_cache_parse(struct MediaCache* c,u32 total) {
    u8 h[16];
    while(media_cache_copy(c,c->scan,h,8U)) {
        u32 size=media_be32(h),header=8U;
        if(size==1U) {
            if(!media_cache_copy(c,c->scan,h,16U))return 1;
            if(media_be32(h+8U))return 0;
            size=media_be32(h+12U);header=16U;
        } else if(!size) {
            if(!total)return 1;
            size=total-c->scan;
        }
        if(size<header || size>0xffffffffU-c->scan ||
           (total && size>total-c->scan))return 0;
        int metadata=h[4]=='m' && h[5]=='o' &&
            ((h[6]=='o' && h[7]=='v') || (h[6]=='o' && h[7]=='f'));
        if(metadata) {
            if(size>8U*1024U*1024U)return 0;
            if(!media_cache_has(c,c->scan,size))return 1;
            u32 normalized=size-header+8U;
            u8* box=c->api->mem_alloc(normalized);
            if(!box)return 0;
            for(u32 i=0;i<8U;i++)box[i]=h[i];
            box[0]=(u8)(normalized>>24);box[1]=(u8)(normalized>>16);
            box[2]=(u8)(normalized>>8);box[3]=(u8)normalized;
            int ok=media_cache_copy(c,c->scan+header,box+8U,size-header) &&
                c->mp4->box(c->index,c->scan,box,normalized)==0;
            c->api->mem_free(box);
            if(!ok)return 0;
            struct Mp4VideoInfo info;
            c->ready=c->mp4->video_info(c->index,&info)==0;
        }
        c->scan+=size;
    }
    return 1;
}
#endif
