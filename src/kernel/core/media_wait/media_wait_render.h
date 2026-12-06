#ifndef SDOS_MEDIA_WAIT_RENDER_H
#define SDOS_MEDIA_WAIT_RENDER_H
#include "media_wait.h"
static inline const char* media_wait_message(u32 mask) {
    return (mask&3U)==3U?"SDOS_SYS AND SDOS_DATA DISCONNECTED. PLEASE RECONNECT THE DRIVE.":
        (mask&MEDIA_WAIT_SYS)?"SDOS_SYS DISCONNECTED. PLEASE RECONNECT THE DRIVE.":
        "SDOS_DATA DISCONNECTED. PLEASE RECONNECT THE DRIVE.";
}
static inline const char* media_wait_title(u32 mask) {
    return (mask&3U)==3U?"SDOS_SYS AND SDOS_DATA DISCONNECTED.":
        (mask&MEDIA_WAIT_SYS)?"SDOS_SYS DISCONNECTED.":"SDOS_DATA DISCONNECTED.";
}
/* Resident 5x7 capitals: rendering never depends on a font on missing media. */
static inline u8 media_wait_glyph(char c,int row) {
    static const u8 letters[26][7]={
        {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},
        {30,17,17,17,17,17,30},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
        {14,17,16,23,17,17,15},{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},
        {7,2,2,2,18,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},
        {30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},
        {15,16,16,14,1,1,30},{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},
        {17,17,17,17,17,10,4},{17,17,17,21,21,21,10},{17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4},{31,1,2,4,8,16,31}
    };
    if(c>='A'&&c<='Z')return letters[c-'A'][row];
    return c=='_'&&row==6?31:c=='.'&&row==6?4:0;
}
static inline void media_wait_draw8(volatile u8* pixels,int stride,int rows,
                                    int x,int y,int width,int height,u32 mask) {
    if(!pixels||stride<=0||rows<=0||x<0||y<0||x>=stride||y>=rows||width<=0||height<=0)return;
    if(width>stride-x)width=stride-x;
    if(height>rows-y)height=rows-y;
    for(int yy=0;yy<height;yy++)for(int xx=0;xx<width;xx++)pixels[(usize)(y+yy)*stride+x+xx]=1;
    const char* lines[2]={media_wait_title(mask),"PLEASE RECONNECT THE DRIVE."};
    int scale=width>=640&&height>=200?2:1,top=(height-24*scale)/2;
    if(top<0)top=0;
    for(int line=0;line<2;line++) {
        int length=0;while(lines[line][length])length++;
        int left=(width-length*6*scale)/2;if(left<0)left=0;
        for(int i=0;i<length;i++)for(int row=0;row<7;row++) {
            u8 bits=media_wait_glyph(lines[line][i],row);
            for(int col=0;col<5;col++)if(bits&(16U>>col))
                for(int dy=0;dy<scale;dy++)for(int dx=0;dx<scale;dx++) {
                    int px=left+(i*6+col)*scale+dx,py=top+(line*16+row)*scale+dy;
                    if(px<width&&py<height)pixels[(usize)(y+py)*stride+x+px]=15;
                }
        }
    }
}
static inline void media_wait_draw_text(volatile u16* cells,u32 mask) {
    const char* message=media_wait_message(mask);usize length=0;while(message[length])length++;
    for(usize i=0;i<2000;i++)cells[i]=0x1f20;
    usize start=12*80+(80-length)/2;
    for(usize i=0;i<length;i++)cells[start+i]=(u16)(0x1f00|(u8)message[i]);
}
#endif
