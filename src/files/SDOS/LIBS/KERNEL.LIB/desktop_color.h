#ifndef SDOS_DESKTOP_COLOR_H
#define SDOS_DESKTOP_COLOR_H
#include "types.h"
static inline void desk_rgb(u8 color,int* r,int* g,int* b){
    static const u8 base[16][3]={{0,0,0},{128,0,0},{0,128,0},{128,128,0},{0,0,128},{128,0,128},{0,128,128},{192,192,192},
        {128,128,128},{255,0,0},{0,255,0},{255,255,0},{0,0,255},{255,0,255},{0,255,255},{255,255,255}};
    static const u8 levels[]={0,95,135,175,215,255};
    if(color<16){*r=base[color][0];*g=base[color][1];*b=base[color][2];}
    else if(color>=232)*r=*g=*b=8+(color-232)*10;
    else{int c=color-16;*r=levels[c/36];*g=levels[(c/6)%6];*b=levels[c%6];}
}
static inline int desk_channel(int x){return x<48?0:x<115?1:x<155?2:x<195?3:x<235?4:5;}
static inline u8 desk_blend(u8 foreground,u8 background,int alpha){
    if(alpha==255)return foreground;
    if(!alpha)return background;
    int r,g,b,br,bg,bb;desk_rgb(foreground,&r,&g,&b);desk_rgb(background,&br,&bg,&bb);
    r=(r*alpha+br*(255-alpha)+127)/255;g=(g*alpha+bg*(255-alpha)+127)/255;b=(b*alpha+bb*(255-alpha)+127)/255;
    u8 cube=(u8)(16+36*desk_channel(r)+6*desk_channel(g)+desk_channel(b));
    desk_rgb(cube,&br,&bg,&bb);int error=(r-br)*(r-br)+(g-bg)*(g-bg)+(b-bb)*(b-bb);
    int gray=((r+g+b)/3-3)/10;if(gray<0)gray=0;if(gray>23)gray=23;
    int v=8+gray*10,ge=(r-v)*(r-v)+(g-v)*(g-v)+(b-v)*(b-v);
    return ge<error?(u8)(232+gray):cube;
}
#endif
