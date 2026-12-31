#include "mp4.h"
#include "aacenc.h"

#define PIECE_BYTES (1U<<20)      /* a piece is written when it has this much, or a second of pictures */
struct List {u32* v;u32 count,room;};
struct Buffer {u8* data;u32 size,room;int failed;};
struct Track {struct List sizes,offsets,counts;struct Buffer waiting;u32 pending;};
struct Mp4 {
    struct EncMemory memory;struct Mp4Options o;struct Track track[2];struct List keys;
    unsigned long long written;int ended;u8 sps[64],pps[16];
};
static int grow(const struct EncMemory* m,void** data,u32* room,u32 used,u32 need,u32 unit) {
    if(need<=*room)return 0;
    u32 more=*room?*room:1024;
    while(more<need){if(more>0x3fffffffU/unit)return -1;more+=more/2;}
    u8* fresh=m->get((usize)more*unit);if(!fresh)return -1;
    u8* old=*data;for(usize i=0;i<(usize)used*unit;i++)fresh[i]=old[i];
    if(old)m->free(old);
    *data=fresh;*room=more;return 0;
}
static int add(struct Mp4* m,struct List* l,u32 value) {
    void* p=l->v;if(grow(&m->memory,&p,&l->room,l->count,l->count+1,4))return -1;
    l->v=p;l->v[l->count++]=value;return 0;
}
static void bytes(struct Mp4* m,struct Buffer* b,const void* data,u32 size) {
    void* p=b->data;
    if(b->failed||grow(&m->memory,&p,&b->room,b->size,b->size+size,1)){b->failed=1;return;}
    b->data=p;for(u32 i=0;i<size;i++)b->data[b->size+i]=((const u8*)data)[i];
    b->size+=size;
}
static void n32(struct Mp4* m,struct Buffer* b,u32 v){u8 t[4]={(u8)(v>>24),(u8)(v>>16),(u8)(v>>8),(u8)v};bytes(m,b,t,4);}
static void n16(struct Mp4* m,struct Buffer* b,u32 v){u8 t[2]={(u8)(v>>8),(u8)v};bytes(m,b,t,2);}
static void n8(struct Mp4* m,struct Buffer* b,u32 v){u8 t=(u8)v;bytes(m,b,&t,1);}
static void zeros(struct Mp4* m,struct Buffer* b,int n){while(n-->0)n8(m,b,0);}
static u32 box(struct Mp4* m,struct Buffer* b,const char* name){u32 at=b->size;n32(m,b,0);bytes(m,b,name,4);return at;}
static void end(struct Buffer* b,u32 at) {
    if(b->failed)return;
    u32 n=b->size-at;u8* p=b->data+at;p[0]=(u8)(n>>24);p[1]=(u8)(n>>16);p[2]=(u8)(n>>8);p[3]=(u8)n;
}
static int save(struct Mp4* m,const void* data,u32 size) {
    if(size&&m->o.append(m->o.context,data,size))return -1;
    m->written+=size;return 0;
}
struct Mp4* mp4_open(const struct EncMemory* memory,const struct Mp4Options* options) {
    static const u8 head[32]={0,0,0,32,'f','t','y','p','i','s','o','m',0,0,2,0,'i','s','o','m','i','s','o','2','a','v','c','1','m','p','4','1'};
    if(options->sps_size>(int)sizeof(((struct Mp4*)0)->sps)||options->pps_size>(int)sizeof(((struct Mp4*)0)->pps))return 0;
    struct Mp4* m=memory->get(sizeof(*m));if(!m)return 0;
    for(usize i=0;i<sizeof(*m);i++)((u8*)m)[i]=0;
    m->memory=*memory;m->o=*options;
    for(int i=0;i<options->sps_size;i++)m->sps[i]=options->sps[i];
    for(int i=0;i<options->pps_size;i++)m->pps[i]=options->pps[i];
    if(save(m,head,sizeof(head))){mp4_close(m);return 0;}
    return m;
}
void mp4_close(struct Mp4* m) {
    if(!m)return;
    void (*release)(void*)=m->memory.free;
    for(int t=0;t<2;t++) {
        struct Track* k=&m->track[t];
        if(k->sizes.v)release(k->sizes.v);
        if(k->offsets.v)release(k->offsets.v);
        if(k->counts.v)release(k->counts.v);
        if(k->waiting.data)release(k->waiting.data);
    }
    if(m->keys.v)release(m->keys.v);
    release(m);
}
static int flush(struct Mp4* m) {
    u32 size=m->track[0].waiting.size+m->track[1].waiting.size;if(!size)return 0;
    u8 head[8]={(u8)((size+8)>>24),(u8)((size+8)>>16),(u8)((size+8)>>8),(u8)(size+8),'m','d','a','t'};
    if(save(m,head,8))return -1;
    for(int t=0;t<2;t++) {
        struct Track* k=&m->track[t];if(!k->pending)continue;
        if(add(m,&k->offsets,(u32)m->written)||add(m,&k->counts,k->pending)||save(m,k->waiting.data,k->waiting.size))return -1;
        k->waiting.size=0;k->pending=0;
    }
    return 0;
}
static int sample(struct Mp4* m,struct Track* k,const u8* data,u32 size) {
    bytes(m,&k->waiting,data,size);
    if(k->waiting.failed||add(m,&k->sizes,size))return -1;
    k->pending++;return 0;
}
int mp4_picture(struct Mp4* m,const u8* data,u32 size,int key) {
    struct Track* k=&m->track[0];
    if((k->pending>=(u32)m->o.fps||k->waiting.size>=PIECE_BYTES)&&flush(m))return -1;
    if(sample(m,k,data,size))return -1;
    return key?add(m,&m->keys,k->sizes.count):0;
}
int mp4_sound(struct Mp4* m,const u8* data,u32 size){return sample(m,&m->track[1],data,size);}
unsigned long long mp4_size(const struct Mp4* m) {
    const struct Track* t=m->track;if(m->ended)return m->written;
    return m->written+t[0].waiting.size+t[1].waiting.size+2048U+4ULL*(t[0].sizes.count+t[1].sizes.count+m->keys.count)+
        16ULL*(t[0].offsets.count+t[1].offsets.count+2);
}
static void list(struct Mp4* m,struct Buffer* b,const char* name,const struct List* l,int sizes) {
    u32 at=box(m,b,name);n32(m,b,0);if(sizes)n32(m,b,0);
    n32(m,b,l->count);for(u32 i=0;i<l->count;i++)n32(m,b,l->v[i]);
    end(b,at);
}
static void matrix(struct Mp4* m,struct Buffer* b) {
    static const u32 v[9]={0x10000,0,0,0,0x10000,0,0,0,0x40000000};
    for(int i=0;i<9;i++)n32(m,b,v[i]);
}
static void write_track(struct Mp4* m,struct Buffer* b,int sound,u32 length_ms,u32 samples) {
    struct Track* k=&m->track[sound];u32 scale=sound?48000U:(u32)m->o.fps,step=sound?AAC_FRAME:1U;
    u32 trak=box(m,b,"trak"),at=box(m,b,"tkhd");
    n32(m,b,3);n32(m,b,0);n32(m,b,0);n32(m,b,(u32)sound+1);n32(m,b,0);n32(m,b,length_ms);zeros(m,b,12);
    n16(m,b,sound?0x100:0);n16(m,b,0);matrix(m,b);
    n32(m,b,sound?0:(u32)m->o.width<<16);n32(m,b,sound?0:(u32)m->o.height<<16);end(b,at);
    if(sound) {             /* the first samples of the decoder are not sound yet */
        at=box(m,b,"edts");u32 list_at=box(m,b,"elst");
        n32(m,b,0);n32(m,b,1);n32(m,b,samples/48U);n32(m,b,AAC_DELAY);n32(m,b,0x10000);
        end(b,list_at);end(b,at);
    }
    u32 mdia=box(m,b,"mdia");
    at=box(m,b,"mdhd");zeros(m,b,12);n32(m,b,scale);n32(m,b,k->sizes.count*step);n16(m,b,0x55C4);n16(m,b,0);end(b,at);
    at=box(m,b,"hdlr");zeros(m,b,8);bytes(m,b,sound?"soun":"vide",4);zeros(m,b,12);bytes(m,b,sound?"Sound":"Video",6);end(b,at);
    u32 minf=box(m,b,"minf");
    if(sound){at=box(m,b,"smhd");zeros(m,b,8);end(b,at);}
    else{at=box(m,b,"vmhd");n32(m,b,1);zeros(m,b,8);end(b,at);}
    at=box(m,b,"dinf");u32 dref=box(m,b,"dref");n32(m,b,0);n32(m,b,1);u32 url=box(m,b,"url ");n32(m,b,1);end(b,url);end(b,dref);end(b,at);
    u32 stbl=box(m,b,"stbl"),stsd=box(m,b,"stsd");n32(m,b,0);n32(m,b,1);
    if(sound) {
        static const u8 es[]={3,25,0,2,0,4,17,0x40,0x15,0,6,0,0,3,0xE8,0,0,2,0xEE,0,5,2,0x11,0x90,6,1,2};
        at=box(m,b,"mp4a");zeros(m,b,6);n16(m,b,1);zeros(m,b,8);n16(m,b,2);n16(m,b,16);n32(m,b,0);n32(m,b,48000U<<16);
        u32 esds=box(m,b,"esds");n32(m,b,0);bytes(m,b,es,sizeof(es));end(b,esds);end(b,at);
    } else {
        at=box(m,b,"avc1");zeros(m,b,6);n16(m,b,1);zeros(m,b,16);n16(m,b,(u32)m->o.width);n16(m,b,(u32)m->o.height);
        n32(m,b,0x480000);n32(m,b,0x480000);n32(m,b,0);n16(m,b,1);zeros(m,b,32);n16(m,b,24);n16(m,b,0xffff);
        u32 c=box(m,b,"avcC");n8(m,b,1);bytes(m,b,m->sps+1,3);n8(m,b,0xff);n8(m,b,0xe1);
        n16(m,b,(u32)m->o.sps_size);bytes(m,b,m->sps,(u32)m->o.sps_size);n8(m,b,1);
        n16(m,b,(u32)m->o.pps_size);bytes(m,b,m->pps,(u32)m->o.pps_size);end(b,c);end(b,at);
    }
    end(b,stsd);
    at=box(m,b,"stts");n32(m,b,0);n32(m,b,1);n32(m,b,k->sizes.count);n32(m,b,step);end(b,at);
    if(!sound)list(m,b,"stss",&m->keys,0);
    at=box(m,b,"stsc");n32(m,b,0);u32 runs=0;
    for(u32 i=0;i<k->counts.count;i++)if(!i||k->counts.v[i]!=k->counts.v[i-1])runs++;
    n32(m,b,runs);
    for(u32 i=0;i<k->counts.count;i++)if(!i||k->counts.v[i]!=k->counts.v[i-1]){n32(m,b,i+1);n32(m,b,k->counts.v[i]);n32(m,b,1);}
    end(b,at);
    list(m,b,"stsz",&k->sizes,1);list(m,b,"stco",&k->offsets,0);
    end(b,stbl);end(b,minf);end(b,mdia);end(b,trak);
}
int mp4_end(struct Mp4* m,u32 samples) {
    if(!m->track[0].sizes.count||flush(m))return -1;
    struct Buffer b={0,0,0,0};
    u32 fps=(u32)m->o.fps,count=m->track[0].sizes.count,length=count/fps*1000U+count%fps*1000U/fps;
    int sound=m->o.sound&&m->track[1].sizes.count;
    u32 moov=box(m,&b,"moov"),at=box(m,&b,"mvhd");
    zeros(m,&b,12);n32(m,&b,1000);n32(m,&b,length);n32(m,&b,0x10000);n16(m,&b,0x100);zeros(m,&b,10);matrix(m,&b);zeros(m,&b,24);
    n32(m,&b,sound?3:2);end(&b,at);
    write_track(m,&b,0,length,0);if(sound)write_track(m,&b,1,samples/48U,samples);
    end(&b,moov);
    int r=b.failed?-1:save(m,b.data,b.size);
    if(b.data)m->memory.free(b.data);
    m->ended=1;return r;
}
