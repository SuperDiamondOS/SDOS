#include "textdisp.h"
static u16 old[2000];static int valid;static u32 last_cursor;
static const u8 rgb[16][3]={
 {0,0,0},{0,0,170},{0,170,0},{0,170,170},{170,0,0},{170,0,170},{170,85,0},{170,170,170},
 {85,85,85},{85,85,255},{85,255,85},{85,255,255},{255,85,85},{255,85,255},{255,255,85},{255,255,255}};
u32 textdisp_api(void){return TEXTDISP_ABI;}
int textdisp_probe(const struct TextDisplayFrame* f) {
    return f && f->framebuffer && f->font && f->width>=640 && f->height>=400 && f->pitch>=f->width*4;
}
void textdisp_present(const struct TextDisplayFrame* f) {
    if(!textdisp_probe(f)||f->columns!=80||f->rows!=25)return;
    u32 palette[16];
    for(u32 i=0;i<16;i++)palette[i]=((u32)rgb[i][0]<<f->red_shift)|((u32)rgb[i][1]<<f->green_shift)|((u32)rgb[i][2]<<f->blue_shift);
    if(f->force||!valid)for(u32 y=0;y<f->height;y++) {
        volatile u32* row=(volatile u32*)(f->framebuffer+y*f->pitch);
        for(u32 x=0;x<f->width;x++)row[x]=palette[f->color>>4];
    }
    for(u32 i=0;i<2000;i++) {
        u16 cell=f->cells[i];
        if(!f->force&&valid&&old[i]==cell&&i!=f->cursor&&i!=last_cursor)continue;
        old[i]=cell;const u8* glyph=f->font+(cell&255)*32;
        for(u32 y=0;y<16;y++) {
            u8 bits=i==f->cursor&&y>=14?255:glyph[y];
            volatile u32* row=(volatile u32*)(f->framebuffer+(i/80*16+y)*f->pitch+i%80*32);
            for(u32 x=0;x<8;x++)row[x]=palette[bits&(128>>x)?(cell>>8)&15:(cell>>12)&15];
        }
    }
    valid=1;last_cursor=f->cursor;
}
