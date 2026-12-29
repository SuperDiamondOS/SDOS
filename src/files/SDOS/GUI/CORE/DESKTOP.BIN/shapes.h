/* Shapes and pictures. With anti-aliasing (text_aa) their edges are blended into what is below. */
#include "browser_image.h"
/* The nearest colour of the palette: its cube of 6x6x6, or its greys. */
static u8 palette_near(int r,int g,int b){
    int high=r>g?r:g,low=r<g?r:g;if(b>high)high=b;if(b<low)low=b;
    if(high-low<12&&high>=8&&high<=233)return (u8)(232+(high-3)/10);
    int v[3]={r,g,b};for(int i=0;i<3;i++)v[i]=v[i]<48?0:v[i]<115?1:(v[i]-35)/40;
    return (u8)(16+36*v[0]+6*v[1]+v[2]);
}
/* Two colours half and half. A table: whole wallpapers use it. */
static u8 mix_table[256][256];
static void mix_prepare(void){
    static int ready;if(ready)return;
    for(int i=0;i<256;i++)for(int j=0;j<256;j++)mix_table[i][j]=desk_blend((u8)i,(u8)j,128);
    ready=1;
}
static void round_rect(struct GuiCanvas* c,int x,int y,int w,int h,int r,u8 color){
    if(r>w/2)r=w/2;
    if(r>h/2)r=h/2;
    gui_fill_rect_abs(c,x+r,y,w-2*r,h,color);gui_fill_rect_abs(c,x,y+r,r,h-2*r,color);gui_fill_rect_abs(c,x+w-r,y+r,r,h-2*r,color);
    for(int j=0;j<r;j++)for(int i=0;i<r;i++){
        int inside=0;       /* 4x4 points in this pixel, in units of 1/8 */
        for(int s=0;s<16;s++){int dx=8*(r-i)-2*(s%4)-1,dy=8*(r-j)-2*(s/4)-1;inside+=dx*dx+dy*dy<=64*r*r;}
        int alpha=inside*255/16;
        gui_cover_pixel(c,x+i,y+j,color,alpha);gui_cover_pixel(c,x+w-1-i,y+j,color,alpha);
        gui_cover_pixel(c,x+i,y+h-1-j,color,alpha);gui_cover_pixel(c,x+w-1-i,y+h-1-j,color,alpha);
    }
}
/* A star with four points: sqrt|x| + sqrt|y| <= sqrt(radius). */
static void star(struct GuiCanvas* c,int x,int y,int size,u8 color){
    int radius=size*4;
    for(int j=0;j<size;j++)for(int i=0;i<size;i++){
        int inside=0;
        for(int s=0;s<16;s++){
            int dx=gui_abs_int(8*i+2*(s%4)+1-radius),dy=gui_abs_int(8*j+2*(s/4)+1-radius),rest=radius-dx-dy;
            inside+=rest>=0&&4*dx*dy<=rest*rest;
        }
        gui_cover_pixel(c,x+i,y+j,color,inside*255/16);
    }
}
/* The start button: a light blue star in a dark blue square. */
static void start_icon(struct GuiCanvas* c,int x,int y,int size,int bright){
    int edge=size/12;gui_fill_rect_abs(c,x,y,size,size,bright?19:18);star(c,x+edge,y+edge,size-2*edge,bright?159:117);
}
/* A picture made as large as n fits, without steps, before it is needed. */
static void bitmap_enlarge(const struct KernelApi* a,struct BrowserBitmap* b,int n){
    int w=(int)b->width,h=(int)b->height,most=w>h?w:h;if(!b->pixels||most>=n||most<1)return;
    int dw=w*n/most,dh=h*n/most;if(dw<1)dw=1;
    if(dh<1)dh=1;
    u8 *pixels=a->mem_alloc((usize)dw*dh),*alpha=a->mem_alloc((usize)dw*dh);
    if(!pixels||!alpha){if(pixels)a->mem_free(pixels);if(alpha)a->mem_free(alpha);return;}
    for(int y=0;y<dh;y++)for(int x=0;x<dw;x++){
        /* Between the middles of four source pixels, in 1/256. */
        int sx=((2*x+1)*w*128)/dw-128,sy=((2*y+1)*h*128)/dh-128;if(sx<0)sx=0;
        if(sy<0)sy=0;
        int fx=sx&255,fy=sy&255,sum=0,rr=0,gg=0,bb=0;
        for(int k=0;k<4;k++){
            int i=(sx>>8)+(k&1),j=(sy>>8)+(k>>1);if(i>=w)i=w-1;
            if(j>=h)j=h-1;
            int weight=(k&1?fx:256-fx)*(k&2?fy:256-fy)>>4,q=(b->alpha?b->alpha[j*w+i]:255)*weight>>8,r,g,l;
            desk_rgb(b->pixels[j*w+i],&r,&g,&l);sum+=q;rr+=r*q;gg+=g*q;bb+=l*q;
        }
        pixels[y*dw+x]=sum?palette_near(rr/sum,gg/sum,bb/sum):0;sum=sum*256/4096;alpha[y*dw+x]=(u8)(sum>250?255:sum);
    }
    a->mem_free(b->pixels);if(b->alpha)a->mem_free(b->alpha);
    b->pixels=pixels;b->alpha=alpha;b->width=(u32)dw;b->height=(u32)dh;
}
static void paint_bitmap(struct GuiCanvas* c,const struct BrowserBitmap* b,int x,int y,int n){
    int w=(int)b->width,h=(int)b->height,most=w>h?w:h,dw=w*n/most,dh=h*n/most;x+=(n-dw)/2;y+=(n-dh)/2;
    for(int j=0;j<dh;j++)for(int i=0;i<dw;i++){usize p=(usize)(j*h/dh)*w+i*w/dw;gui_cover_pixel(c,x+i,y+j,b->pixels[p],b->alpha?b->alpha[p]:255);}
}
/* What a file without a picture of its own looks like. */
static void paint_folder(struct GuiCanvas* c,int x,int y,int n){
    int r=n/16;
    round_rect(c,x+n/16,y+n/8,n*7/16,n/4,r,172);round_rect(c,x+n/16,y+n*3/16,n*14/16,n*10/16,r,172);
    round_rect(c,x+n/16,y+n*5/16,n*14/16,n*9/16,r,221);
}
static void paint_sheet(struct GuiCanvas* c,int x,int y,int n){
    round_rect(c,x+n*3/16,y+n/16,n*10/16,n*14/16,n/16,231);
    for(int i=0;i<5;i++)gui_fill_rect_abs(c,x+n*5/16,y+n*(4+2*i)/16,n*(i==4?3:6)/16,n/24+1,110);
}
