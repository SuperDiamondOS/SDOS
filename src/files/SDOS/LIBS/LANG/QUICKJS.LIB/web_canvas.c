#include "web_canvas.h"
#include "node_host.h"
#include "../../GRAPHICS/FONT/font.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#if defined(SDOS_X86_64) && defined(__SSE2__) && !defined(SDOS_CANVAS_SCALAR)
#include <emmintrin.h>
#define CANVAS_SSE2 1
#endif
#define LIMIT 160
#define CANVAS_MAX_BYTES (512U*1024U*1024U)
#define CANVAS_RESERVE_BYTES (96U*1024U*1024U)
#define CANVAS_MIN_RESERVE_BYTES (16U*1024U*1024U)
#define CANVAS_FALLBACK_BYTES (64U*1024U*1024U)
#define CANVAS_WORK_SLICE 4096U
#define CANVAS_COPY_SLICE (16U*1024U)
static unsigned canvas_work;
/* Charge bounded rows/edges, not just scanline counts: wide strokes and
   complex paths can do much more work per row than a sprite copy. */
static void canvas_checkpoint(unsigned work) {
    canvas_work+=work;
    if(canvas_work>=CANVAS_WORK_SLICE){canvas_work=0;web_service_pump();}
}
static void canvas_copy(void* dst,const void* src,usize size) {
    u8* out=dst;const u8* in=src;
    while(size){
        usize chunk=size>CANVAS_COPY_SLICE?CANVAS_COPY_SLICE:size;
        if(in){memcpy(out,in,chunk);in+=chunk;}else memset(out,0,chunk);
        out+=chunk;size-=chunk;canvas_checkpoint((unsigned)chunk/4+1);
    }
}
struct CanvasBlock {struct CanvasBlock* next;struct CanvasBlock* prev;usize size;};
static struct CanvasBlock* canvas_blocks;
static usize canvas_used,canvas_limit,canvas_reserve;
static int canvas_budget_ready;
/* Surfaces must not consume the node heap reserved for JavaScript control. */
static void* canvas_alloc(usize size,int clear) {
    if(!node_api||!node_api->mem_alloc||!node_api->mem_free)return 0;
    struct SystemUsage usage;
    int measured=node_api->system_usage&&!node_api->system_usage(&usage,sizeof(usage));
    if(!canvas_budget_ready) {
        canvas_limit=CANVAS_FALLBACK_BYTES;
        canvas_reserve=CANVAS_MIN_RESERVE_BYTES;
        if(measured) {
            canvas_reserve=usage.heap_free/4;
            if(canvas_reserve<CANVAS_MIN_RESERVE_BYTES)canvas_reserve=CANVAS_MIN_RESERVE_BYTES;
            if(canvas_reserve>CANVAS_RESERVE_BYTES)canvas_reserve=CANVAS_RESERVE_BYTES;
            canvas_limit=usage.heap_free/2;
            usize spare=usage.heap_free>canvas_reserve?usage.heap_free-canvas_reserve:0;
            if(canvas_limit>spare)canvas_limit=spare;
            if(canvas_limit>CANVAS_MAX_BYTES)canvas_limit=CANVAS_MAX_BYTES;
        }
        canvas_budget_ready=1;
    }
    if(size>canvas_limit-canvas_used)return 0;
    usize total=size+sizeof(struct CanvasBlock);
    if(measured&&(usage.heap_free<canvas_reserve||total>usage.heap_free-canvas_reserve))return 0;
    struct CanvasBlock* b=node_api->mem_alloc(total);if(!b)return 0;
    b->size=size;b->prev=0;b->next=canvas_blocks;
    if(canvas_blocks)canvas_blocks->prev=b;canvas_blocks=b;canvas_used+=size;
    if(clear)canvas_copy(b+1,0,size);return b+1;
}
static void canvas_free(void* pointer) {
    if(!pointer)return;struct CanvasBlock* b=(struct CanvasBlock*)pointer-1;
    if(b->prev)b->prev->next=b->next;else canvas_blocks=b->next;
    if(b->next)b->next->prev=b->prev;canvas_used-=b->size;node_api->mem_free(b);
}
struct Surface {int id,w,h;u32* pixels;u8* clip;u8* clips[32];int depth;};
static struct Surface surfaces[LIMIT];
static struct SdosFontClient canvas_font;
/* Commands cannot re-enter Canvas: the service callback only pumps native
   I/O/cursor work. Keep these large scratch tables off the JavaScript stack. */
static double path_intersections[2048];
static int image_columns[2048];
static struct Surface* find(int id) {for(int i=0;i<LIMIT;i++)if(surfaces[i].pixels&&surfaces[i].id==id)return &surfaces[i];return 0;}
const u32* web_canvas_pixels(int id,int* w,int* h) {struct Surface* s=find(id);if(!s)return 0;*w=s->w;*h=s->h;return s->pixels;}
static void release(struct Surface* s){canvas_free(s->pixels);canvas_free(s->clip);for(int i=0;i<s->depth;i++)canvas_free(s->clips[i]);memset(s,0,sizeof(*s));}
void web_canvas_close(void){while(canvas_blocks)canvas_free(canvas_blocks+1);memset(surfaces,0,sizeof(surfaces));sdos_font_close(&canvas_font);canvas_limit=canvas_used=canvas_reserve=0;canvas_budget_ready=0;canvas_work=0;}
static int integer(double n){return n< -1000000?-1000000:n>1000000?1000000:(int)n;}
static inline u32 blend_opaque(u32 old,u32 rb,unsigned g,unsigned inv) {
    rb+=(old&0xff00ff)*inv;
    g+=((old>>8)&255)*inv;
    /* Exact division by 255 in two independent 16-bit lanes. */
    rb=(rb+0x10001+((rb>>8)&0xff00ff))>>8;
    g=(g+1+(g>>8))>>8;
    return 0xff000000|(rb&0xff00ff)|(g<<8);
}
static void pixel(struct Surface* s,int x,int y,u32 color,int erase) {
    if(x<0||y<0||x>=s->w||y>=s->h)return;
    usize at=(usize)y*s->w+x;if(s->clip&&!s->clip[at])return;
    if(erase){s->pixels[at]=0;return;}
    unsigned a=color>>24;if(!a)return;
    if(a==255){s->pixels[at]=color;return;}
    u32 old=s->pixels[at];unsigned oa=old>>24;
    if(!oa){s->pixels[at]=color;return;}
    /* Game frames are normally opaque. Avoid three variable divisions for
       translucent sprites/effects over that common destination. */
    if(oa==255) {
        s->pixels[at]=blend_opaque(old,(color&0xff00ff)*a,((color>>8)&255)*a,255-a);
        return;
    }
    unsigned outa=a+oa*(255-a)/255;
    unsigned r=(((color>>16)&255)*a+((old>>16)&255)*oa*(255-a)/255)/outa;
    unsigned g=(((color>>8)&255)*a+((old>>8)&255)*oa*(255-a)/255)/outa;
    unsigned b=((color&255)*a+(old&255)*oa*(255-a)/255)/outa;
    s->pixels[at]=(outa<<24)|(r<<16)|(g<<8)|b;
}
static void fill_span(u32* row,int a,int b,u32 color) {
#ifdef CANVAS_SSE2
    __m128i value=_mm_set1_epi32((int)color);
    for(;a+4<=b;a+=4)_mm_storeu_si128((__m128i*)(row+a),value);
#endif
    for(;a<b;a++)row[a]=color;
}
static void blend_span(struct Surface* s,int y,int a,int b,u32 color) {
    unsigned alpha=color>>24;if(!alpha)return;
    u32 rb=(color&0xff00ff)*alpha;
    unsigned g=((color>>8)&255)*alpha,inv=255-alpha;
    u32* row=s->pixels+y*s->w;
#ifdef CANVAS_SSE2
    /* x86_64 preserves XMM state across task switches. Four opaque destination
       pixels can use exact 16-bit channel arithmetic; mixed alpha falls back. */
    __m128i zero=_mm_setzero_si128(),one=_mm_set1_epi16(1),factor=_mm_set1_epi16((short)inv);
    __m128i mask=_mm_set1_epi32((int)0xff000000),source=_mm_set1_epi32((int)(color|0xff000000));
    __m128i premul=_mm_mullo_epi16(_mm_unpacklo_epi8(source,zero),_mm_set1_epi16((short)alpha));
    for(;a+4<=b;a+=4) {
        __m128i old=_mm_loadu_si128((const __m128i*)(row+a));
        if(_mm_movemask_epi8(_mm_cmpeq_epi32(_mm_and_si128(old,mask),mask))==65535) {
            __m128i lo=_mm_add_epi16(premul,_mm_mullo_epi16(_mm_unpacklo_epi8(old,zero),factor));
            __m128i hi=_mm_add_epi16(premul,_mm_mullo_epi16(_mm_unpackhi_epi8(old,zero),factor));
            lo=_mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(lo,one),_mm_srli_epi16(lo,8)),8);
            hi=_mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(hi,one),_mm_srli_epi16(hi,8)),8);
            _mm_storeu_si128((__m128i*)(row+a),_mm_packus_epi16(lo,hi));
        }else for(int i=a;i<a+4;i++) {
            if((row[i]>>24)==255)row[i]=blend_opaque(row[i],rb,g,inv);
            else pixel(s,i,y,color,0);
        }
    }
#endif
    for(;a<b;a++) {
        if((row[a]>>24)==255)row[a]=blend_opaque(row[a],rb,g,inv);
        else pixel(s,a,y,color,0);
    }
}
/* Paint: id, mode (fill/stroke/clear/clip), width, kind, six gradient
   coordinates, stop count, (offset, ARGB) pairs, then flattened xy path. */
static u32 gradient_color(const double* n,double t) {
    int count=(int)n[10];
    int i=0;while(i+1<count&&n[11+(i+1)*2]<t)i++;
    u32 a=(u32)n[12+i*2];if(i+1==count||t<=n[11+i*2])return a;
    u32 b=(u32)n[14+i*2];double span=n[13+i*2]-n[11+i*2],f=span?(t-n[11+i*2])/span:1;
    if(f<0)f=0;if(f>1)f=1;u32 out=0;
    for(int shift=0;shift<32;shift+=8)out|=(u32)(((a>>shift)&255)*(1-f)+((b>>shift)&255)*f)<<shift;
    return out;
}
struct Paint {int kind;u32 color,colors[256];double x,y,dx,dy,scale,r;};
static void prepare_paint(struct Paint* p,const double* n) {
    p->kind=(int)n[3];p->color=(u32)n[12];p->x=n[4];p->y=n[5];p->dx=n[6]-n[4];p->dy=n[7]-n[5];
    double den=p->dx*p->dx+p->dy*p->dy;p->scale=den?1/den:0;p->r=0;
    if(p->kind==2){p->x=n[7];p->y=n[8];p->r=n[6];p->scale=n[9]!=n[6]?1/(n[9]-n[6]):0;}
    if(p->kind)for(int i=0;i<256;i++)p->colors[i]=gradient_color(n,(double)i/255);
}
static u32 paint_color(const struct Paint* p,int x,int y) {
    if(!p->kind)return p->color;
    double dx=x-p->x,dy=y-p->y;
    double t=p->kind==1?(dx*p->dx+dy*p->dy)*p->scale:(sqrt(dx*dx+dy*dy)-p->r)*p->scale;
    int i=t<=0?0:t>=1?255:(int)(t*255);return p->colors[i];
}
static int path(struct Surface* s,const double* n,usize count) {
    if(count<15||n[10]<1||n[10]>32)return -1;
    int base=11+2*(int)n[10],points=((int)count-base)/2,mode=(int)n[1];
    if(points<2||points>2048||base+2*points!=(int)count)return -1;
    struct Paint paint;prepare_paint(&paint,n);
    const double* xy=n+base;int ymin=s->h,ymax=0;
    for(int i=0;i<points;i++){int y=integer(xy[i*2+1]);if(y<ymin)ymin=y;if(y>ymax)ymax=y;}
    if(ymin<0)ymin=0;if(ymax>=s->h)ymax=s->h-1;
    u8* mask=0;
    if(mode==3){mask=canvas_alloc((usize)s->w*s->h,1);if(!mask)return -1;}
    if(mode==1) {
        int radius=integer(n[2]/2);if(radius<0)radius=0;if(radius>64)radius=64;
        for(int i=1;i<points;i++) {
            canvas_checkpoint(1);
            double ax=xy[(i-1)*2],ay=xy[(i-1)*2+1],bx=xy[i*2],by=xy[i*2+1];
            double len=fmax(fabs(bx-ax),fabs(by-ay));if(len>1000000)continue;
            int steps=(int)ceil(len);if(!steps)steps=1;
            /* Clip the sample interval, not the endpoints: retaining the
               original j/steps preserves rounding and translucent overlap. */
            double lo=0,hi=1;
            for(int axis=0;axis<2;axis++) {
                double start=axis?ay:ax,delta=axis?by-ay:bx-ax;
                double low=-radius-1,high=(axis?s->h:s->w)+radius;
                if(delta==0){if(start<low||start>high)hi=-1;}
                else {double a=(low-start)/delta,b=(high-start)/delta;
                    if(a>b){double swap=a;a=b;b=swap;}
                    if(a>lo)lo=a;if(b<hi)hi=b;
                }
            }
            if(lo>hi)continue;
            int first=(int)floor(lo*steps)-1,last=(int)ceil(hi*steps)+1;
            if(first<0)first=0;if(last>steps)last=steps;
            for(int j=first;j<=last;j++) {
                int x=integer(ax+(bx-ax)*j/steps),y=integer(ay+(by-ay)*j/steps);
                if(x< -radius||y< -radius||x>=s->w+radius||y>=s->h+radius)continue;
                u32 color=paint_color(&paint,x,y);
                for(int dy=-radius;dy<=radius;dy++){
                    canvas_checkpoint((unsigned)(2*radius+1));
                    for(int dx=-radius;dx<=radius;dx++)if(dx*dx+dy*dy<=radius*radius||!radius)pixel(s,x+dx,y+dy,color,0);
                }
            }
        }
        return 0;
    }
    double* intersections=path_intersections;
    for(int y=ymin;y<=ymax;y++) {
        int hits=0;double row=y+.5;
        for(int i=0,j=points-1;i<points;j=i++) {
            canvas_checkpoint(1);
            double ax=xy[i*2],ay=xy[i*2+1],bx=xy[j*2],by=xy[j*2+1];
            if((ay<=row&&by>row)||(by<=row&&ay>row)) {
                double x=ax+(row-ay)*(bx-ax)/(by-ay);int at=hits++;
                canvas_checkpoint((unsigned)at);
                while(at&&intersections[at-1]>x){intersections[at]=intersections[at-1];at--;}intersections[at]=x;
            }
        }
        for(int i=0;i+1<hits;i+=2) {
            int a=integer(ceil(intersections[i]-.5)),b=integer(ceil(intersections[i+1]-.5));
            if(a<0)a=0;if(b>s->w)b=s->w;
            if(a>=b)continue;
            canvas_checkpoint((unsigned)(b-a));
            /* Solid/vertical-gradient spans need one color calculation per row,
               not four-channel interpolation for every framebuffer pixel. */
            int flat=!paint.kind||(paint.kind==1&&paint.dx==0);
            u32 color=flat?paint_color(&paint,a,y):0;
            if(!mask&&!s->clip&&(mode==2||(flat&&(color>>24)==255))) {
                fill_span(s->pixels+y*s->w,a,b,mode==2?0:color);
            }else if(!mask&&!s->clip&&flat) {
                blend_span(s,y,a,b,color);
            }else for(int x=a;x<b;x++)if(mask)mask[y*s->w+x]=1;else pixel(s,x,y,flat?color:paint_color(&paint,x,y),mode==2);
        }
    }
    if(mask){
        if(s->clip)for(int y=0;y<s->h;y++){
            canvas_checkpoint((unsigned)s->w);
            for(int x=0;x<s->w;x++){int i=y*s->w+x;mask[i]&=s->clip[i];}
        }
        canvas_free(s->clip);s->clip=mask;
    }
    return 0;
}
int web_canvas_command(const char* op,const char* text,const double* n,usize count,const u8* bytes,usize size) {
    if(!count)return -1;int id=integer(n[0]);struct Surface* s=find(id);
    if(!strcmp(op,"canvas-create")) {
        if(count!=3||n[1]<1||n[2]<1||n[1]>2048||n[2]>2048)return -1;
        if(!s)for(int i=0;i<LIMIT;i++)if(!surfaces[i].pixels){s=&surfaces[i];break;}
        if(!s)return -1;
        int w=(int)n[1],h=(int)n[2];u32* p=canvas_alloc((usize)w*h*4,1);if(!p)return -1;
        release(s);s->id=id;s->w=w;s->h=h;s->pixels=p;
        (void)sdos_font_open(&canvas_font,node_api);return 0;
    }
    if(!s)return -1;
    if(!strcmp(op,"canvas-release")){release(s);return 0;}
    if(!strcmp(op,"canvas-path"))return path(s,n,count);
    if(!strcmp(op,"canvas-save")) {
        if(s->depth==32)return -1;
        u8* p=0;if(s->clip){p=canvas_alloc((usize)s->w*s->h,0);if(!p)return -1;canvas_copy(p,s->clip,(usize)s->w*s->h);}s->clips[s->depth++]=p;return 0;
    }
    if(!strcmp(op,"canvas-restore")){if(s->depth){canvas_free(s->clip);s->clip=s->clips[--s->depth];s->clips[s->depth]=0;}return 0;}
    if(!strcmp(op,"canvas-upload")) {if(size!=(usize)s->w*s->h*4)return -1;canvas_copy(s->pixels,bytes,size);return 0;}
    if(!strcmp(op,"canvas-text")) {
        if(count!=7||!text)return -1;usize len=0;const u8* font=node_api->font_get_data?node_api->font_get_data(FONT_KIND_GUI,&len):0;
        int x=integer(n[1]),y=integer(n[2]),scale=integer(n[3]);if(scale<1)scale=1;if(scale>16)scale=16;
        /* Bound work by input bytes, but count scalar cells for alignment. */
        const char* end=text;while(end-text<16384&&*end)end++;
        u32 color=(u32)n[4];int pixels=8*scale;
        int width=(int)sdos_utf8_cells(text,end)*pixels;
        long long left=x,top=y;
        if(n[5]==1)left-=width/2;if(n[5]==2)left-=width;
        if(n[6]==0)top-=pixels;else if(n[6]==1)top-=pixels/2;
        while(text<end){
            canvas_checkpoint(1);
            unsigned cp=sdos_utf8_next(&text,end);
            if(sdos_font_ignorable(cp))continue;
            if(left<s->w&&left+pixels>0&&top<s->h&&top+pixels>0){
                struct SdosFontMask scratch;
                const struct SdosFontMask* glyph=sdos_font_mask(&canvas_font,cp,font,(unsigned)len,(unsigned)pixels,&scratch);
                int x0=left<0?0:(int)left,y0=top<0?0:(int)top;
                int x1=left+pixels>s->w?s->w:(int)(left+pixels);
                int y1=top+pixels>s->h?s->h:(int)(top+pixels);
                for(int py=y0;py<y1;py++){
                    canvas_checkpoint((unsigned)(x1-x0));
                    unsigned row=glyph->rows[(unsigned)(py-top)*glyph->size/(unsigned)pixels];
                    for(int px=x0;px<x1;px++)
                        if(row&(1U<<((unsigned)(px-left)*glyph->size/(unsigned)pixels)))pixel(s,px,py,color,0);
                }
            }
            left+=pixels;
        }
        return 0;
    }
    if(!strcmp(op,"canvas-image")) {
        if(count!=17)return -1;struct Surface* src=find(integer(n[1]));if(!src)return -1;
        double a=n[10],b=n[11],c=n[12],d=n[13],e=n[14],f=n[15],det=a*d-b*c;if(!det||!n[8]||!n[9])return 0;
        double minx=s->w,miny=s->h,maxx=0,maxy=0;
        for(int i=0;i<4;i++){double x=n[6]+(i&1?n[8]:0),y=n[7]+(i&2?n[9]:0),px=a*x+c*y+e,py=b*x+d*y+f;if(px<minx)minx=px;if(px>maxx)maxx=px;if(py<miny)miny=py;if(py>maxy)maxy=py;}
        int x0=integer(fmax(0,minx)),x1=integer(fmin(s->w,maxx+1)),y0=integer(fmax(0,miny)),y1=integer(fmin(s->h,maxy+1));
        double alpha=fmax(0,fmin(1,n[16]));
        /* Most sprites are translated/scaled, not rotated. Compute sampling
           once per column/row rather than dividing for every output pixel. */
        if(b==0&&c==0&&src!=s) {
            int* columns=image_columns;
            for(int x=x0;x<x1;x++) {
                double px=((x+.5-e)*d)/det,u=(px-n[6])/n[8];
                int sx=integer(n[2]+u*n[4]);
                columns[x]=(u<0||u>=1||sx<0||sx>=src->w)?-1:sx;
            }
            for(int y=y0;y<y1;y++) {
                canvas_checkpoint((unsigned)(x1>x0?x1-x0:0));
                double py=((y+.5-f)*a)/det,v=(py-n[7])/n[9];
                int sy=integer(n[3]+v*n[5]);
                if(v<0||v>=1||sy<0||sy>=src->h)continue;
                const u32* in=src->pixels+sy*src->w;
                u32* out=s->pixels+y*s->w;
                for(int x=x0;x<x1;x++)if(columns[x]>=0) {
                    u32 color=in[columns[x]];
                    if(alpha==1&&(color>>24)==255&&!s->clip)out[x]=color;
                    else {color=(color&0xffffff)|((u32)((color>>24)*alpha)<<24);pixel(s,x,y,color,0);}
                }
            }
            return 0;
        }
        for(int y=y0;y<y1;y++)for(int x=x0;x<x1;x++) {
            if(x==x0)canvas_checkpoint((unsigned)(x1-x0));
            double px=((x+.5-e)*d-(y+.5-f)*c)/det,py=((y+.5-f)*a-(x+.5-e)*b)/det;
            double u=(px-n[6])/n[8],v=(py-n[7])/n[9];if(u<0||v<0||u>=1||v>=1)continue;
            int sx=integer(n[2]+u*n[4]),sy=integer(n[3]+v*n[5]);if(sx<0||sy<0||sx>=src->w||sy>=src->h)continue;
            u32 color=src->pixels[sy*src->w+sx];color=(color&0xffffff)|((u32)((color>>24)*alpha)<<24);pixel(s,x,y,color,0);
        }
        return 0;
    }
    return -1;
}
