#include "textdisp.h"
#include "display_surface.h"
static struct DisplaySurface surface;
static display_present_fn flush;
static const u8* font;
static u16 previous[2000];static int valid;static u32 previous_cursor;
static const u32 palette[16]={0,0xaa,0xaa00,0xaaaa,0xaa0000,0xaa00aa,0xaa5500,0xaaaaaa,
    0x555555,0x5555ff,0x55ff55,0x55ffff,0xff5555,0xff55ff,0xffff55,0xffffff};
u32 textdisp_api(void){return TEXTDISP_ABI;}
int textdisp_bind(const struct DisplaySurface* s,display_present_fn present,const u8* glyphs) {
    if(!s||!s->pixels||s->width<640||s->height<400||s->pitch<s->width*4||!present||!glyphs)return -1;
    surface=*s;flush=present;font=glyphs;valid=0;return 0;
}
int textdisp_probe(const struct TextDisplayFrame* f){return f&&f->cells&&flush&&font;}
void textdisp_present(const struct TextDisplayFrame* f) {
    if(!textdisp_probe(f)||f->columns!=80||f->rows!=25)return;
    u32 left=surface.width,top=surface.height,right=0,bottom=0;
    if(!valid||f->force) {
        for(u32 y=0;y<surface.height;y++) {
            u32* row=(u32*)((u8*)surface.pixels+y*surface.pitch);
            for(u32 x=0;x<surface.width;x++)row[x]=palette[f->color>>4];
        }
        left=top=0;right=surface.width;bottom=surface.height;
    }
    for(u32 i=0;i<2000;i++) {
        u16 cell=f->cells[i];
        if(valid&&!f->force&&previous[i]==cell&&i!=f->cursor&&i!=previous_cursor)continue;
        u32 x=i%80*8,y=i/80*16;
        const u8* glyph=font+(cell&255)*32;
        for(u32 row=0;row<16;row++) {
            u8 bits=(i==f->cursor&&row>=14)?255:glyph[row];
            u32* p=(u32*)((u8*)surface.pixels+(y+row)*surface.pitch)+x;
            for(u32 col=0;col<8;col++)p[col]=palette[bits&(128U>>col)?(cell>>8)&15:cell>>12];
        }
        previous[i]=cell;
        if(x<left)left=x;if(y<top)top=y;if(x+8>right)right=x+8;if(y+16>bottom)bottom=y+16;
    }
    previous_cursor=f->cursor;
    valid=right>left&&bottom>top?flush(left,top,right-left,bottom-top)==0:1;
}
