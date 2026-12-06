#include "gif.h"
static int flush(struct GifWriter* g) {
    if(!g->error && g->used) {
        g->error=g->write(g->context,g->buffer,g->used);
        if(!g->error)g->bytes+=g->used;
        g->used=0;
    }
    return g->error;
}
static void byte(struct GifWriter* g,unsigned n) {
    if(g->error)return;
    g->buffer[g->used++]=(unsigned char)n;
    if(g->used==REC_WRITE_BUFFER)flush(g);
}
static void word(struct GifWriter* g,unsigned n){byte(g,n);byte(g,n>>8);}
int gif_begin(struct GifWriter* g,GifWrite write,void* context,unsigned w,unsigned h) {
    if(!g || !write || !w || !h || w>1280U || h>1024U)return -1;
    g->write=write;g->context=context;g->used=g->bytes=0;g->error=0;
    g->width=w;g->height=h;
    const char* signature="GIF89a";while(*signature)byte(g,(unsigned)*signature++);
    word(g,w);word(g,h);byte(g,0x70);byte(g,0);byte(g,0);
    return flush(g);
}
unsigned gif_frame_bytes(unsigned n) {
    unsigned codes=n+(n+253U)/254U+1U;
    unsigned bytes=(codes*9U+7U)/8U;
    return 8U+10U+768U+1U+bytes+(bytes+254U)/255U+1U;
}
struct Bits {unsigned value,count,used;unsigned char block[255];};
static void block_byte(struct GifWriter* g,struct Bits* b,unsigned n) {
    b->block[b->used++]=(unsigned char)n;
    if(b->used==255U){byte(g,255);for(unsigned i=0;i<255;i++)byte(g,b->block[i]);b->used=0;}
}
static void code(struct GifWriter* g,struct Bits* b,unsigned n) {
    b->value|=n<<b->count;b->count+=9U;
    while(b->count>=8U){block_byte(g,b,b->value);b->value>>=8;b->count-=8U;}
}
int gif_frame(struct GifWriter* g,const unsigned char* pixels,const unsigned char* palette,unsigned delay) {
    if(!g || !pixels || !palette || !delay || delay>65535U)return -1;
    if(g->error)return g->error;
    byte(g,0x21);byte(g,0xf9);byte(g,4);byte(g,4);word(g,delay);byte(g,0);byte(g,0);
    byte(g,0x2c);word(g,0);word(g,0);word(g,g->width);word(g,g->height);byte(g,0x87);
    for(unsigned i=0;i<768;i++)byte(g,palette[i]);
    byte(g,8);
    struct Bits bits={0};unsigned count=g->width*g->height;
    /* Reset before 9-bit dictionary growth. No dictionary or frame-size output buffer. */
    for(unsigned i=0;i<count && !g->error;i++) {
        if(i%254U==0)code(g,&bits,256);
        code(g,&bits,pixels[i]);
    }
    code(g,&bits,257);
    if(bits.count)block_byte(g,&bits,bits.value);
    if(bits.used){byte(g,bits.used);for(unsigned i=0;i<bits.used;i++)byte(g,bits.block[i]);}
    byte(g,0);return flush(g);
}
int gif_end(struct GifWriter* g){byte(g,0x3b);return flush(g);}
